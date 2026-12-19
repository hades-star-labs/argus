// The pilot on the game's NativeAOT build.
//   argus-pilot names --library <so> --index <names.tsv>
//       the names the linked pilot code declares that the build lacks, one per line
//   argus-pilot fastforward --library <so> --index <names.tsv> --in <session folder> [--star <id>]
//       each visit's time away fast-forwarded, rebuilt and checked against the client's
//       checksums, its fastforward-, rebuild- and replay- files written into the session folder
//   argus-pilot fastforward --library <so> --index <names.tsv> --in <session folder> [--star <id>] --ahead <minutes>
//       the star's last visit rebuilt (by default the session's last star), then played on with no new orders: its
//       losses by side, recorded and ahead
//   argus-pilot selftest --library <so> --index <names.tsv> --tables <folder holding csv/> --scratch <folder>
//       what logging in needs, without connecting: the game's MD5 (the tables' checksum against the folder's name), AES
//       and RSA (crypto.hpp), delegates and the pilot's own classes (callbacks_aot.cpp), the client's own constructor,
//       and the account store on an empty folder
//   argus-pilot <another mode> --library <so> --index <names.tsv> [its options]
//       see program.hpp, with the game's cryptography on OpenSSL
#include "callbacks.hpp"
#include "callbacks_glue.hpp"
#include "crypto.hpp"
#include "fast_forward.hpp"
#include "game.hpp"
#include "modes.hpp"
#include "program.hpp"
#include "program_parts.hpp"
#include "messages.hpp"
#include "rebuild.hpp"
#include "ws_watch.hpp"
#include "tap.hpp"

#include <openssl/evp.h>
#include <openssl/sha.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace hades;
namespace fs = std::filesystem;

void Stage(const char *what) {
    if (getenv("HADES_AOT_TRACE")) std::cerr << "[stage] " << what << std::endl;
}

const game::ClassName LogicTime{"Logic", "Logic", "LogicTime"};
const game::MethodName SetTimestamp{LogicTime, "Client_SetCurrentTimestamp", 1};
const game::ClassName LogicCallbacks{"Logic", "Logic", "LogicCallbacks"};
const game::FieldName CallbacksInstance{LogicCallbacks, "Instance"};
const game::ClassName LogicConfig{"Logic", "Logic", "LogicConfig"};
const game::MethodName ConfigInitialize{LogicConfig, "initialize", {"System.Boolean", "System.String"}};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::MethodName NewDataTables{LogicDataTables, ".ctor", 0};

// The logic set up with the tables in folder, as the client's ClientApplication constructor does it, without the
// constructor itself: that also hashes the tables with MD5, which on Android is Java's (JNI), not here. The
// callbacks are a plain LogicCallbacks, which the logic skips calling (its overrides come later). The constructor of
// LogicDataTables sets LogicDataTables.Instance; the returned object is it.
game::Object *NewApp(const std::string &folder) {
    Stage("time");
    game::RunStatic<void>(SetTimestamp, (int)(std::time(nullptr) - 946684800));
    Stage("config");
    game::RunStatic<void>(ConfigInitialize, false, game::NewString(folder));
    Stage("callbacks");
    game::Object *callbacks = LogicCallbacks.Get().CreateNewInstance();
    CallbacksInstance.Write(nullptr, callbacks);
    Stage("tables");
    game::Object *tables = LogicDataTables.Get().CreateNewInstance();
    game::Run<void>(NewDataTables, tables);
    return tables;
}

int FastForwardSession(const std::string &sessionFolder, std::optional<int64_t> starId,
                       std::optional<double> aheadMinutes) {
    std::ifstream index(fs::path(sessionFolder) / "index.tsv");
    std::string note;
    std::getline(index, note);
    std::getline(index, note);
    size_t at = note.find("tables/");
    if (!index || at == std::string::npos) {
        std::cout << "no tables named in " << sessionFolder << "/index.tsv" << std::endl;
        return 2;
    }
    std::string named = note.substr(at, note.find_first_of(" ;", at) - at);
    std::string trimmed = sessionFolder.substr(0, sessionFolder.find_last_not_of('/') + 1);
    std::string tables = (fs::path(trimmed).parent_path() / named).string();
    game::Handle app(NewApp(tables));
    Stage("first star");
    // A look ahead is at the last star the session opened (a White Star watch's), a fast-forward at its first.
    int64_t star = starId         ? *starId
                   : aheadMinutes ? pilot::rebuild::LastStar(sessionFolder)
                                  : pilot::rebuild::FirstStar(sessionFolder);
    if (star == 0) {
        std::cout << "no star in " << sessionFolder << std::endl;
        return 2;
    }
    if (aheadMinutes) {
        Stage("look ahead");
        return pilot::ws_watch::LookAhead(sessionFolder, star, *aheadMinutes, std::cout) ? 0 : 1;
    }
    Stage("fast-forward");
    std::vector<std::string> kept = pilot::fast_forward::Write(sessionFolder, star, true);
    if (kept.empty()) {
        std::cout << "no time away kept (none to fast-forward, or the checksums did not all match)" << std::endl;
    } else {
        std::cout << "kept";
        for (const std::string &file : kept) std::cout << " " << fs::path(file).filename().string();
        std::cout << std::endl;
    }
    return 0;
}

std::string Hex(const std::vector<uint8_t> &bytes) {
    std::string text;
    for (uint8_t byte : bytes) {
        char two[3];
        std::snprintf(two, sizeof two, "%02x", byte);
        text += two;
    }
    return text;
}

std::vector<uint8_t> FromHex(const std::string &text) {
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i + 1 < text.size(); i += 2) bytes.push_back((uint8_t)std::stoi(text.substr(i, 2), nullptr, 16));
    return bytes;
}

const game::ClassName Md5Helper{"Logic", "Logic", "MD5Helper"};
const game::MethodName Calculate32BitHash{Md5Helper, "Calculate32BitHash", 1};
const game::ClassName SymmetricalEncryption{"Logic", "Logic", "LogicSymmetricalEncryption"};
const game::MethodName NewEncryption{SymmetricalEncryption, ".ctor", {"System.Byte[]", "System.Byte[]"}};
const game::MethodName Encrypt{SymmetricalEncryption, "Encrypt", 1};
const game::MethodName Decrypt{SymmetricalEncryption, "Decrypt", 1};
const game::ClassName ActionClass{"mscorlib", "System", "Action"};
const game::MethodName ActionInvoke{ActionClass, "Invoke", 0};
const game::ClassName ClientLogClass{"client_lib", "client_lib", "ClientLog"};
const game::MethodName LogMessage{ClientLogClass, "logMessage", 1};
const game::ClassName CsvHashes{"Logic", "Logic", "CsvHashes"};
const game::MethodName OverallMd5{CsvHashes, "get_OverallMD5", 0};

// With HADES_AOT_TRACE: each table file the game opens.
const game::ClassName StreamTextFileReader{"Logic", "Logic", "StreamTextFileReader"};
const game::MethodName ReaderOpen{StreamTextFileReader, "open", 1};
void *originalOpen;
void OpenTrace(game::Object *self, game::String *name) {
    std::cerr << "[open] " << game::Text(name) << std::endl;
    [[clang::musttail]] return reinterpret_cast<void (*)(game::Object *, game::String *)>(originalOpen)(self, name);
}

int checks = 0, failed = 0;
void Check(const std::string &what, bool ok, const std::string &detail = "") {
    checks++;
    failed += !ok;
    std::cout << (ok ? "ok   " : "FAIL ") << what << (detail.empty() ? "" : ": " + detail) << std::endl;
}

std::atomic<int> actionCalls{0}, intCalls{0}, lastInt{0};
void ActionThunk(game::Object *) { actionCalls++; }
void IntThunk(game::Object *, int value) {
    intCalls++;
    lastInt = value;
}

int SelfTest(const std::string &tables, const std::string &scratch) {
    pilot::crypto::Install();
    if (getenv("HADES_AOT_TRACE")) game::HookAddress(ReaderOpen, (void *)OpenTrace, &originalOpen);
    fs::create_directories(scratch);
    static pilot::Callbacks callbacks(scratch);
    Stage("callbacks");
    callbacks.Use();
    Check("the pilot's LogicCallbacks and ClientLogProvider made", true);
    game::RunStatic<void>(LogMessage, game::NewString("selftest: the client log reaches the pilot"));
    Check("ClientLog.logMessage ran (its line above, if the log reaches the pilot)", true);

    Stage("md5");
    std::vector<uint8_t> abc = pilot::crypto::Md5({'a', 'b', 'c'});
    Check("MD5 of abc", Hex(abc) == "900150983cd24fb0d6963f7d28e17f72", Hex(abc));
    int32_t hash = game::RunStatic<int32_t>(Calculate32BitHash, game::NewString("abc"));
    int32_t expected = (int32_t)(abc[0] | abc[1] << 8 | abc[2] << 16 | (uint32_t)abc[3] << 24);
    Check("the game's Calculate32BitHash through the hook", hash == expected, std::to_string(hash));

    Stage("aes");
    std::vector<uint8_t> key = FromHex("2b7e151628aed2a6abf7158809cf4f3c"),
                         iv = FromHex("000102030405060708090a0b0c0d0e0f");
    std::vector<uint8_t> plain = FromHex("6bc1bee22e409f96e93d7e117393172a");
    std::vector<uint8_t> cipher = pilot::crypto::Aes(true, key, iv, plain);
    Check("AES-128-CBC, SP 800-38A F.2.1 block 1", Hex(cipher).substr(0, 32) == "7649abac8119b246cee98e9b12e9197d",
          Hex(cipher));
    game::Object *encryption = SymmetricalEncryption.Get().CreateNewInstance();
    game::Run<void>(NewEncryption, encryption, game::NewBytes(key), game::NewBytes(iv));
    std::vector<uint8_t> byGame = game::Bytes(game::Run<game::ByteArray *>(Encrypt, encryption, game::NewBytes(plain)));
    Check("the game's Encrypt through the hook", byGame == cipher, Hex(byGame));
    std::vector<uint8_t> back = game::Bytes(game::Run<game::ByteArray *>(Decrypt, encryption, game::NewBytes(byGame)));
    Check("the game's Decrypt through the hook", back == plain, Hex(back));

    Stage("rsa");
    std::vector<uint8_t> blob = pilot::crypto::NewKeyBlob();
    Check("RSA public key blob",
          blob.size() == 148 && blob[0] == 6 && blob[1] == 2 && blob[8] == 'R' && blob[11] == '1',
          std::to_string(blob.size()) + " bytes");
    std::vector<uint8_t> session = FromHex("00112233445566778899aabbccddeeff");
    Check("RSA PKCS#1 v1.5 round trip", pilot::crypto::DecryptWithKey(pilot::crypto::EncryptToKey(session)) == session);

    Stage("delegates");
    game::Object *action = game::NewDelegate("System.Action", (void *)ActionThunk);
    game::Run<void>(ActionInvoke, action);
    Check("System.Action to the pilot's code, through Action.Invoke", actionCalls == 1);
    game::Object *withInt = game::NewDelegate("System.Action`1<System.Int32>", (void *)IntThunk);
    auto *fields = reinterpret_cast<void **>(withInt);
    {
        game::Entered inside;
        reinterpret_cast<void (*)(void *, int)>(fields[3])(fields[2], 42);
    }
    Check("System.Action`1<int> to the pilot's code", intCalls == 1 && lastInt == 42);
    pilot::callbacks_glue::ConnectionDelegates connection = pilot::callbacks_glue::NewConnectionDelegates();
    Check("the connection's delegates made", connection.socialLoginFailed && connection.connected);

    Stage("client");
    game::Handle app(pilot::program::parts::NewApp(tables));
    Check("ClientApplication's own constructor", app.Get() != nullptr);
    game::Object *hashes = CsvHashes.Get().CreateNewObjectParameters();
    std::string checksum = Hex(game::Bytes(game::Run<game::ByteArray *>(OverallMd5, hashes)));
    std::string folder = fs::path(tables.substr(0, tables.find_last_not_of('/') + 1)).filename().string();
    Check("the tables' checksum (CsvHashes) is the folder's name", checksum == folder, checksum);

    Stage("handlers");
    // The game's handlers with messages made here, the pilot's hooks on them (callbacks_aot.cpp).
    {
        const game::ClassName infoHandler{"client_lib", "client_lib", "LogicMessageSimpleInfoHandler"};
        const game::MethodName handleInfo{infoHandler, "HandleMessage", 1};
        const game::ClassName info{"Logic", "Logic", "LogicMessageSimpleInfo"};
        const game::FieldName infoTid{info, "TID"};
        game::Object *message = info.Get().CreateNewObjectParameters();
        infoTid.Write(message, game::NewString("TID_SELFTEST"));
        game::Run<void>(handleInfo, infoHandler.Get().CreateNewInstance(), message);
        Check("the simple info handler reached the pilot (its line above)", true);

        const game::ClassName disconnectHandler{"client_lib", "client_lib", "LogicMessageDisconnectForReasonHandler"};
        const game::MethodName handleDisconnect{disconnectHandler, "HandleMessage", 1};
        const game::ClassName disconnect{"Logic", "Logic", "LogicMessageDisconnectForReason"};
        const game::FieldName reason{disconnect, "reason"};
        game::Object *bye = disconnect.Get().CreateNewObjectParameters();
        reason.Write(bye, 3);
        game::Run<void>(handleDisconnect, disconnectHandler.Get().CreateNewInstance(), bye);
        Check("the disconnect handler: connection lost, reason 103", callbacks.LostReason() == 103,
              callbacks.LostReason() ? std::to_string(*callbacks.LostReason()) : "none");

        const game::ClassName restartHandler{"client_lib", "client_lib", "LogicMessageRestartAppHandler"};
        const game::MethodName handleRestart{restartHandler, "HandleMessage", 1};
        game::Run<void>(handleRestart, restartHandler.Get().CreateNewInstance(), (game::Object *)nullptr);
        Check("the restart handler: reload requested", callbacks.ReloadRequested());
    }

    Stage("send gate");
    // The allow list's gate (callbacks_aot.cpp) on the game's own GetSendStream, with a connection that has no socket
    // open and no encryption yet: refused, nothing comes back; allowed, the message's bytes.
    {
        const game::ClassName tcp{"Logic", "Logic", "TcpConnection"};
        const game::MethodName getSendStream{tcp, "GetSendStream", 1};
        game::Object *connection = tcp.Get().CreateNewInstance();
        game::Object *ask = pilot::program::parts::NewMessage(pilot::messages::AskForWhiteStarStatus);
        pilot::tap::Install({});
        game::ByteArray *refused = game::Run<game::ByteArray *>(getSendStream, connection, ask);
        Check("the send gate refuses a message off the allow list", refused == nullptr);
        pilot::tap::Install({pilot::messages::AskForWhiteStarStatus.Type()});
        game::ByteArray *allowed = game::Run<game::ByteArray *>(getSendStream, connection, ask);
        std::vector<uint8_t> bytes = game::Bytes(allowed);
        int type = bytes.size() >= 4 ? (bytes[2] << 8 | bytes[3]) : -1;
        Check("the send gate lets an allowed message through",
              allowed && (type == pilot::messages::AskForWhiteStarStatus.Type() ||
                          (bytes[3] << 8 | bytes[2]) == pilot::messages::AskForWhiteStarStatus.Type()),
              std::to_string(bytes.size()) + " bytes: " +
                  Hex(std::vector<uint8_t>(bytes.begin(), bytes.begin() + std::min<size_t>(bytes.size(), 8))));
        // The game frames the plain message with its length (2 bytes); messages::Pack (game::PackWith) is that message.
        std::vector<uint8_t> packed = pilot::messages::Pack(ask);
        Check("messages::Pack is the game's own packing",
              bytes.size() > 2 && packed == std::vector<uint8_t>(bytes.begin() + 2, bytes.end()), Hex(packed));
    }

    Stage("int list");
    {
        auto *list = reinterpret_cast<game::List<int32_t> *>(game::NewIntList({7, 11, 13}));
        bool same = list && list->size == 3 && list->items && list->items->capacity == 3 &&
                    list->items->m_Items[0] == 7 && list->items->m_Items[2] == 13;
        Check("NewIntList", same, game::ClassOf(list));
    }

    Stage("accounts");
    fs::path empty = fs::path(scratch) / "no-account";
    fs::create_directories(empty);
    game::Handle accounts(pilot::program::parts::NewAccounts(empty.string()));
    Check("the account store on a folder with no login", !pilot::program::parts::HasAccount(accounts.Get()));

    std::cout << checks - failed << "/" << checks << " checks passed" << std::endl;
    return failed ? 1 : 0;
}

}  // namespace

int main(int argc, char **argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty() || args.size() % 2 == 0) {
        std::cerr << "usage: argus-pilot <mode> --library <so> --index <names.tsv> [options]" << std::endl;
        return 2;
    }
    std::map<std::string, std::string> options;
    for (size_t i = 1; i + 1 < args.size(); i += 2) options[args[i]] = args[i + 1];
    try {
        game::Start(options["--library"], options["--index"]);
        // This thread works with the game's objects from here on: in managed mode for good (runtime/game.hpp).
        game::Entered life;
        if (args[0] == "names") {
            for (const std::string &name : game::MissingNames()) std::cout << name << "\n";
            std::cout << game::MissingNames().size() << " names missing" << std::endl;
            return 0;
        }
        if (args[0] == "peek") {  // dev: words of the library at --at (hex, comma-separated), after startup
            std::stringstream list(options["--at"]);
            for (std::string at; std::getline(list, at, ',');) {
                auto *words = reinterpret_cast<uint64_t *>(game::Base() + std::stoull(at, nullptr, 16));
                std::printf("%s:", at.c_str());
                for (int i = 0; i < 16; i++) {
                    uint64_t w = words[i];
                    uintptr_t b = game::Base();
                    if (w >= b && w < b + 0x4000000)
                        std::printf(" @%llx", (unsigned long long)(w - b));
                    else
                        std::printf(" %llx", (unsigned long long)w);
                }
                std::printf("\n");
            }
            return 0;
        }
        if (args[0] == "keycheck" || args[0] == "keyscan") {
            // The client's startup encryption, read from a ServerConnection the game builds (CurrentEncryption's key
            // and IV), never printed. keycheck prints a fingerprint (SHA-256 of key then IV, first 12 hex digits) to
            // compare builds; keyscan --path <folder> lists files holding the key or IV, raw, in hex or in base64, and
            // exits 1 if any does.
            static const game::ClassName Connection{"client_lib", "client_lib", "ServerConnection"};
            static const game::MethodName Constructor{
                Connection, ".ctor", {"client_lib.ServerConnectionManager", "System.Int32"}};
            static const game::ClassName Tcp{"Logic", "Logic", "TcpConnection"};
            static const game::FieldName Current{Tcp, "CurrentEncryption"};
            static const game::ClassName Encryption{"Logic", "Logic", "LogicSymmetricalEncryption"};
            static const game::FieldName Key{Encryption, "Key"};
            static const game::FieldName Iv{Encryption, "IV"};
            game::Object *connection = Connection.Get().CreateNewInstance();
            Constructor.As<void>()[connection]((game::Object *)nullptr, 0);
            game::Object *encryption = Current.Read<game::Object *>(connection);
            std::vector<uint8_t> key = game::Bytes(Key.Read<game::ByteArray *>(encryption));
            std::vector<uint8_t> iv = game::Bytes(Iv.Read<game::ByteArray *>(encryption));
            if (args[0] == "keyscan") {
                std::vector<std::string> needles;
                for (const std::vector<uint8_t> *value : {&key, &iv}) {
                    std::string raw(value->begin(), value->end()), lower, upper;
                    for (uint8_t b : *value) {
                        char two[3];
                        std::snprintf(two, 3, "%02x", b);
                        lower += two;
                        std::snprintf(two, 3, "%02X", b);
                        upper += two;
                    }
                    unsigned char b64[64];
                    int n = EVP_EncodeBlock(b64, value->data(), (int)value->size());
                    needles.insert(needles.end(), {raw, lower, upper, std::string((char *)b64, n)});
                }
                int hits = 0, files = 0, skipped = 0;
                std::error_code error;
                namespace fs = std::filesystem;
                for (fs::recursive_directory_iterator it(options["--path"], error), end; it != end;
                     it.increment(error)) {
                    if (error) {
                        skipped++;
                        error.clear();
                        it.disable_recursion_pending();
                        continue;
                    }
                    const fs::directory_entry &entry = *it;
                    if (!entry.is_regular_file(error)) continue;
                    std::ifstream in(entry.path(), std::ios::binary);
                    std::string data((std::istreambuf_iterator<char>(in)), {});
                    files++;
                    for (const std::string &needle : needles) {
                        if (data.find(needle) != std::string::npos) {
                            std::printf("KEY %s\n", entry.path().c_str());
                            hits++;
                            break;
                        }
                    }
                }
                std::printf("keyscan: %d of %d files hold the startup key or IV (%d entries unreadable)\n", hits, files,
                            skipped);
                std::fflush(nullptr);
                _exit(hits || skipped ? 1 : 0);
            }
            std::vector<uint8_t> both = key;
            both.insert(both.end(), iv.begin(), iv.end());
            unsigned char digest[SHA256_DIGEST_LENGTH];
            SHA256(both.data(), both.size(), digest);
            char hex[13];
            for (int i = 0; i < 6; i++) std::snprintf(hex + 2 * i, 3, "%02x", digest[i]);
            std::printf("startup encryption fingerprint %s (key %zu bytes, IV %zu bytes)\n", hex, key.size(),
                        iv.size());
            std::fflush(nullptr);
            _exit(0);
        }
        if (args[0] == "selftest") {
            for (const std::string &name : game::MissingNames()) std::cerr << "missing: " << name << "\n";
            int result = SelfTest(options["--tables"], options["--scratch"]);
            std::fflush(nullptr);
            _exit(result);
        }
        if (args[0] == "fastforward" && !options.count("--state")) {
            for (const std::string &name : game::MissingNames()) std::cerr << "missing: " << name << "\n";
            std::optional<int64_t> star;
            if (options.count("--star")) star = std::stoll(options["--star"]);
            std::optional<double> ahead;
            if (options.count("--ahead")) ahead = std::stod(options["--ahead"]);
            return FastForwardSession(options["--in"], star, ahead);
        }
        // The modes of program.hpp.
        std::vector<std::string> forwarded{args[0]};
        for (size_t i = 1; i + 1 < args.size(); i += 2) {
            if (args[i] == "--library" || args[i] == "--index") continue;
            forwarded.push_back(args[i]);
            forwarded.push_back(args[i + 1]);
        }
        pilot::crypto::Install();
        int result = pilot::program::Main(forwarded);
        std::fflush(nullptr);
        // Game threads may still run; the process ends without tearing the runtime down.
        _exit(result);
    } catch (const std::exception &error) {
        std::cerr << "stopped: " << error.what() << std::endl;
        return 1;
    }
}
