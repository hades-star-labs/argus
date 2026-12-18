// The pilot's hooks on the game's own methods where the game itself calls them, as in a live login: in the client's
// message handlers, its update and a star's tick, and on the client's connection and receive threads. Each hook is
// installed by the pilot's own Install, as its jobs do, and stays for the rest of the run; it acts only while a job has
// begun (home_live::Begin, tap::Begin).
#include <doctest.h>

#include "callbacks.hpp"
#include "fast_forward.hpp"
#include "fixture.hpp"
#include "gzip_read.hpp"
#include "home_live.hpp"
#include "home_star.hpp"
#include "log.hpp"
#include "mining.hpp"
#include "outcomes.hpp"
#include "game_names.hpp"
#include "messages.hpp"
#include "program.hpp"
#include "session.hpp"
#include "tap.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <netinet/in.h>
#include <random>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {

namespace game = hades::game;
namespace names = hades::pilot::names;
namespace messages = hades::pilot::messages;
namespace tap = hades::pilot::tap;
namespace program = hades::pilot::program;
namespace test = hades::test;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr auto Wait = 20s;

const game::ClassName ConnectionManager{"client_lib", "client_lib", "ServerConnectionManager"};
const game::FieldName Hostnames{ConnectionManager, "ServerHostnames"};
const game::FieldName ServerIndex{ConnectionManager, "ServerIndex"};
const game::FieldName FailResultCode{ConnectionManager, "FailResultCodeToDiplayToUser"};
const game::FieldName Established{ConnectionManager, "m_establishedConnection"};
const game::FieldName Manager{names::ClientApplication, "m_serverConnection"};
const game::FieldName IsRunning{names::ClientApplication, "m_isRunning"};
const game::ClassName ServerConnection{"client_lib", "client_lib", "ServerConnection"};
const game::MethodName SetEncryptionKey{ServerConnection, "SetEncryptionKey", 2};
const game::ClassName Encryption{"Logic", "Logic", "LogicSymmetricalEncryption"};
const game::MethodName NewEncryption{Encryption, ".ctor", {"System.Byte[]", "System.Byte[]"}};
const game::MethodName Encrypt{Encryption, "Encrypt", 1};
const game::MethodName Decrypt{Encryption, "Decrypt", 1};
const game::MethodName SendMessageToServer{names::ClientApplication, "SendMessageToServer", 1};
const game::MethodName Update{names::ClientApplication, "Update", 1};
const game::MethodName Shutdown{names::ClientApplication, "Shutdown", 0};
const game::FieldName NewAccountName{messages::RequestNewAccount.Class(), "requestedName"};
const game::FieldName DisconnectReason{messages::DisconnectForReason.Class(), "reason"};
const game::ClassName StringClass{"mscorlib", "System", "String"};

// Listens on the game's two ports on this machine, in place of the game's server.
struct Listener {
    std::vector<int> sockets;
    int peer = -1;

    explicit Listener(std::initializer_list<int> ports) {
        for (int port : ports) {
            int listening = socket(AF_INET, SOCK_STREAM, 0);
            int on = 1;
            setsockopt(listening, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_port = htons(port);
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (bind(listening, (sockaddr *)&address, sizeof address) != 0 || listen(listening, 4) != 0) {
                close(listening);
                throw std::runtime_error("cannot listen on port " + std::to_string(port));
            }
            sockets.push_back(listening);
        }
    }

    ~Listener() {
        if (peer >= 0) close(peer);
        for (int listening : sockets) close(listening);
    }

    void Accept() {
        std::vector<pollfd> waits;
        for (int listening : sockets) waits.push_back({listening, POLLIN, 0});
        if (game::PollFor(waits.data(), waits.size(), Wait) <= 0)
            throw std::runtime_error("the client did not connect");
        for (auto &wait : waits) {
            if (wait.revents & POLLIN) {
                peer = game::RetryOnSignal([&] { return accept(wait.fd, nullptr, nullptr); });
                return;
            }
        }
    }

    void ReadExactly(uint8_t *into, size_t count) {
        while (count > 0) {
            pollfd wait{peer, POLLIN, 0};
            if (game::PollFor(&wait, 1, Wait) <= 0) throw std::runtime_error("the client sent nothing");
            ssize_t got = game::RetryOnSignal([&] { return read(peer, into, count); });
            if (got <= 0) throw std::runtime_error("the client closed the connection");
            into += got;
            count -= got;
        }
    }

    // A message on the wire (TcpConnection.GetSendStream): its length as a ushort, or 0xffff and then the length as
    // an int, then its bytes.
    std::vector<uint8_t> ReadFrame() {
        uint8_t head[4];
        ReadExactly(head, 2);
        size_t length = head[0] | head[1] << 8;
        if (length == 0xffff) {
            ReadExactly(head, 4);
            length = head[0] | head[1] << 8 | head[2] << 16 | (size_t)head[3] << 24;
        }
        std::vector<uint8_t> body(length);
        ReadExactly(body.data(), length);
        return body;
    }

    void WriteFrame(const std::vector<uint8_t> &body) {
        std::vector<uint8_t> frame{(uint8_t)(body.size() & 0xff), (uint8_t)(body.size() >> 8)};
        frame.insert(frame.end(), body.begin(), body.end());
        ssize_t written = game::RetryOnSignal([&] { return write(peer, frame.data(), frame.size()); });
        if (written != (ssize_t)frame.size()) throw std::runtime_error("could not write to the client");
    }
};

std::vector<uint8_t> RandomBytes(size_t count) {
    std::random_device random;
    std::vector<uint8_t> bytes(count);
    for (auto &byte : bytes) byte = (uint8_t)random();
    return bytes;
}

std::string RandomGuid() {
    auto bytes = RandomBytes(16);
    std::string text;
    for (size_t i = 0; i < 16; i++) {
        char hex[3];
        std::snprintf(hex, sizeof hex, "%02x", bytes[i]);
        text += hex;
        if (i == 3 || i == 5 || i == 7 || i == 9) text += "-";
    }
    return text;
}

game::Object *NewMessage(const messages::MessageClass &type) { return type.Class().Get().CreateNewObjectParameters(); }

void Send(game::Object *app, game::Object *message) {
    game::Invoke([&] { SendMessageToServer.As<void>()[app](message); });
}

std::vector<std::string> Lines(const fs::path &path) {
    std::ifstream file(path);
    std::vector<std::string> lines;
    for (std::string line; std::getline(file, line);) lines.push_back(line);
    return lines;
}

bool AnyLine(const std::vector<std::string> &lines, const std::function<bool(const std::string &)> &match) {
    return std::any_of(lines.begin(), lines.end(), match);
}

std::function<bool(const std::string &)> Contains(std::string part) {
    return [part](const std::string &line) { return line.find(part) != std::string::npos; };
}

}  // namespace

// The client connects, by its own connection thread, to a listener on this machine in place of the game's server. What
// it sends goes through the allow list on that thread: the handshake and a keepalive pass, a new account's request is
// dropped. What the listener sends back is decrypted on the client's receive thread and recorded, then handled by the
// client's own handlers: a failed social login, which calls the pilot's callback given to ConnectToGameServer, then the
// server turning the client away, which the client answers by trying the next server, and the pilot ends the connection
// there instead. Past the handshake the connection takes a key made here, as the client does from the server's answer,
// so the listener reads and writes the client's messages without the client's startup key.
TEST_CASE("TheClientsOwnSendsAndReceivesGoThroughTheTap") {
    if (!test::Available(test::MineVisit)) return;
    auto login = test::Load(test::MineVisit);
    game::Object *app = login.app;
    fs::path folder = fs::temp_directory_path() / ("patches-" + RandomGuid());
    fs::create_directories(folder);
    game::Handle savedCallbacks(names::CallbacksInstance.Read<game::Object *>(nullptr));
    hades::pilot::Callbacks callbacks(folder.string());
    ConnectionManager.Initialise();
    game::Handle savedHostnames(Hostnames.Read<game::Object *>(nullptr));
    hades::pilot::Session session((folder / "session").string());
    tap::Install(tap::WatchTypes());
    std::atomic<bool> socialLoginFailed{false};
    {
        Listener listener{13990, 25565};
        auto restore = [&] {
            tap::End();
            game::Invoke([&] { Shutdown.As<void>()[app](); });
            program::EndConnection();
            IsRunning.Write(app, true);
            session.Close();
            Hostnames.Write(nullptr, savedHostnames.Get());
            names::CallbacksInstance.Write(nullptr, savedCallbacks.Get());
        };
        try {
            callbacks.Use();
            auto hostnames = StringClass.Get().NewArray<game::Object *>(3);
            for (size_t i = 0; i < 3; i++) game::SetElement(hostnames, i, (game::Object *)game::NewString("127.0.0.1"));
            Hostnames.Write(nullptr, (game::Object *)hostnames);
            tap::Begin(&session, RandomGuid());
            program::ConnectToGameServer(app, [&] { socialLoginFailed = true; }, [](int) {});
            listener.Accept();
            // The handshake's request, under the client's startup key: read and dropped unopened.
            listener.ReadFrame();

            game::Object *manager = Manager.Read<game::Object *>(app);
            game::Object *established = nullptr;
            for (int wait = 0; wait < 500 && !established; wait++) {
                established = Established.Read<game::Object *>(manager);
                if (!established) std::this_thread::sleep_for(10ms);
            }
            REQUIRE(established);
            auto key = RandomBytes(32), iv = RandomBytes(16);
            game::Invoke([&] { SetEncryptionKey.As<void>()[established](game::NewBytes(key), game::NewBytes(iv)); });
            game::Object *cipher = Encryption.Get().CreateNewInstance();
            game::Invoke([&] { NewEncryption.As<void>()[cipher](game::NewBytes(key), game::NewBytes(iv)); });
            game::Handle heldCipher(cipher);
            auto encrypt = [&](const std::vector<uint8_t> &plain) {
                return game::Bytes(
                    game::Call([&] { return Encrypt.As<game::ByteArray *>()[cipher](game::NewBytes(plain)); }));
            };
            auto decrypt = [&](const std::vector<uint8_t> &sealed) {
                return game::Bytes(
                    game::Call([&] { return Decrypt.As<game::ByteArray *>()[cipher](game::NewBytes(sealed)); }));
            };

            game::Object *newAccount = NewMessage(messages::RequestNewAccount);
            NewAccountName.Write(newAccount, game::NewString("patch tests"));
            Send(app, newAccount);
            Send(app, NewMessage(messages::KeepAlive));
            CHECK(messages::TypeOf(decrypt(listener.ReadFrame())) == messages::KeepAlive.Type());

            listener.WriteFrame(encrypt(hades::pilot::messages::Pack(NewMessage(messages::SocialLoginFailed))));
            game::Object *disconnect = NewMessage(messages::DisconnectForReason);
            DisconnectReason.Write(disconnect, 5);
            listener.WriteFrame(encrypt(hades::pilot::messages::Pack(disconnect)));
            auto started = std::chrono::steady_clock::now();
            while (!callbacks.LostReason() && std::chrono::steady_clock::now() - started < Wait) {
                game::Invoke([&] { Update.As<void>()[app](0.02f); });
                std::this_thread::sleep_for(10ms);
            }
            CHECK_MESSAGE(socialLoginFailed, "the client called the watcher's callback");
            CHECK(callbacks.LostReason() == std::optional<int>(7));
            CHECK(ServerIndex.Read<int>(nullptr) == 0);
            CHECK(FailResultCode.Read<int>(nullptr) == -1);
        } catch (...) {
            restore();
            throw;
        }
        restore();
    }
    auto index = Lines(folder / "session" / "index.tsv");
    CHECK(AnyLine(index, Contains("\tclient\t" + std::to_string(messages::RequestConnection.Type()) + "\t")));
    CHECK(AnyLine(index, [&](const std::string &line) {
        return line == "# blocked outgoing " + std::to_string(messages::RequestNewAccount.Type()) +
                           " LogicMessageRequestNewAccount: not on the allow list";
    }));
    CHECK(AnyLine(index, Contains("\tclient\t" + std::to_string(messages::KeepAlive.Type()) + "\t")));
    CHECK(AnyLine(index, Contains("\tserver\t" + std::to_string(messages::SocialLoginFailed.Type()) + "\t")));
    CHECK(AnyLine(index, Contains("\tserver\t" + std::to_string(messages::DisconnectForReason.Type()) + "\t")));
    fs::remove_all(folder);
}

// A job's login: home_live::Begin, then the star arriving. The client fast-forwards the time away in its own handler of
// the star, step by step, and fast_forward writes each step down; the client's update ticks the star, which home_live
// follows.
TEST_CASE("TheClientsFastForwardAndTicksReachTheLiveView") {
    REQUIRE(test::Available(test::AfterAnHourAway));
    auto first = test::Load(test::AfterAnHourAway);
    fs::path folder = fs::temp_directory_path() / ("patches-" + RandomGuid());
    fs::path session = folder / "session";
    fs::create_directories(session);
    hades::pilot::home_live::Install();
    hades::pilot::fast_forward::Install();
    hades::pilot::home_live::Begin(first.app, folder.string(), "patch tests", session.string());
    struct EndLive {
        ~EndLive() { hades::pilot::home_live::End(); }
    } endLive;
    auto login = test::Load(test::AfterAnHourAway);
    CHECK(login.app == first.app);
    std::vector<fs::path> written;
    std::string prefix = "fastforward-" + std::to_string(names::SolarSystemId.Read<int64_t>(login.system)) + "-";
    for (const auto &entry : fs::directory_iterator(session)) {
        std::string name = entry.path().filename().string();
        if (name.rfind(prefix, 0) == 0 && name.size() > 8 && name.compare(name.size() - 8, 8, ".json.gz") == 0) {
            written.push_back(entry.path());
        }
    }
    REQUIRE(written.size() == 1);
    auto timeline = hades::pilot::service::Json::parse(test::Gunzip(written[0]));
    CHECK(timeline.at("seconds") == 3989);
    CHECK_MESSAGE(timeline.at("steps").get<int>() > 0, "the fast-forward's steps were seen");
    CHECK(hades::pilot::home_star::Counter(login.system) == timeline.at("states").back().at("home").at("counter"));

    // The server's checkpoint, which lets the client tick a second on.
    int subtick = names::CurrentSubtick(login.system);
    test::AcknowledgedCheckpoint.Write(login.app, subtick + test::TicksPerSecond);
    game::Invoke([&] { Update.As<void>()[login.app](1.0f); });
    CHECK_MESSAGE(names::CurrentSubtick(login.system) > subtick, "the client's update ticked the star");
    hades::pilot::home_live::Flush();
    CHECK_MESSAGE(fs::exists(folder / "live" / "home.json"), "the live view followed the client's ticks");
}

// The Quantum Star watch's login: the client in the corporation's Quantum Star. Its ticks reach the Quantum Star's own
// live view, written with the star's replay, and leave the home star's alone.
TEST_CASE("TheQuantumStarsTicksReachItsOwnLiveView") {
    REQUIRE(test::Available(test::QuantumStar6625));
    auto login = test::LoadStar(test::QuantumStar6625, 1);
    REQUIRE(names::CurrentSolarSystem.Read<game::Object *>(login.app) == login.system);
    fs::path folder = fs::temp_directory_path() / ("patches-" + RandomGuid());
    fs::create_directories(folder);
    hades::pilot::home_live::Install();
    hades::pilot::home_live::Begin(login.app, folder.string(), "patch tests", std::nullopt);
    struct EndLive {
        ~EndLive() { hades::pilot::home_live::End(); }
    } endLive;
    int subtick = names::CurrentSubtick(login.system);
    test::AcknowledgedCheckpoint.Write(login.app, subtick + test::TicksPerSecond);
    game::Invoke([&] { Update.As<void>()[login.app](1.0f); });
    REQUIRE_MESSAGE(names::CurrentSubtick(login.system) > subtick, "the client's update ticked the star");
    hades::pilot::home_live::Flush();
    REQUIRE_MESSAGE(fs::exists(folder / "live" / "qs-view.json"), "the Quantum Star's view followed its ticks");
    CHECK_FALSE(fs::exists(folder / "live" / "home.json"));
    std::ifstream in(folder / "live" / "qs-view.json");
    auto document = hades::pilot::service::Json::parse(in);
    CHECK(document.at("live") == true);
    CHECK(document.at("replay").at("statics").size() > 0);
    CHECK(document.at("replay").at("frames").size() > 0);
    CHECK_FALSE(document.contains("home"));
}

// At a tick the game runs a command the pilot sent, and later tells the player something (a Miner needing orders,
// hydrogen full, a shipment); outcomes logs both.
TEST_CASE("TheGamesOwnTicksRunCommandsAndSendNoticesToOutcomes") {
    namespace log = hades::pilot::log;
    REQUIRE(test::Available(test::MineVisit));
    auto login = test::Load(test::MineVisit);
    hades::pilot::outcomes::Install();
    auto plans = hades::pilot::mining::PlanMining(login.system, login.player);
    REQUIRE(!plans.empty());
    auto [miner, sectors] = plans.front();
    int lines = log::Count();
    std::vector<int> cells;
    static const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
    static const game::FieldName Q{LogicSector, "q"}, R{LogicSector, "r"};
    for (game::Object *sector : sectors) {
        cells.push_back(Q.Read<int>(sector));
        cells.push_back(R.Read<int>(sector));
    }
    static const game::ClassName SetMinerProgram{"Logic", "Logic", "LogicCommandSetMinerProgram"};
    static const game::MethodName NewSetMinerProgram{SetMinerProgram, ".ctor", 2};
    game::Handle program(SetMinerProgram.Get().CreateNewInstance());
    game::Run<void>(NewSetMinerProgram, program.Get(), miner, hades::pilot::objects::NewIntList(cells));
    REQUIRE_MESSAGE(test::Sender(login.system, login.player)(program.Get()), "the game accepts the program");
    int seen = lines;
    test::Play(
        login.system, 6 * 3600, [](double) {},
        [&] {
            if (log::Count() == seen) return false;
            seen = log::Count();
            auto logged = log::Since(lines).second;
            return AnyLine(logged, Contains("game notice: "));
        });
    auto logged = log::Since(lines).second;
    static const game::MethodName GetCommandType{names::LogicCommand, "GetCommandType", 0};
    int type = game::CallVirtual<int>(program.Get(), GetCommandType);
    CHECK(AnyLine(logged, Contains("the game ran CommandSetMinerProgram (type " + std::to_string(type) + ")")));
    CHECK(AnyLine(logged, Contains("game notice: ")));
}
