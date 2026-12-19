#include "program.hpp"
#include "program_parts.hpp"

#include "callbacks.hpp"
#include "callbacks_glue.hpp"
#include "game.hpp"
#include "game_names.hpp"
#include "home_live.hpp"
#include "fast_forward.hpp"
#include "mining.hpp"
#include "rebuild.hpp"
#include "scan_job.hpp"
#include "log.hpp"
#include "messages.hpp"
#include "outcomes.hpp"
#include "session.hpp"
#include "tap.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>

namespace hades::pilot::program {

namespace parts {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr Seconds LinkWait = 60s;
constexpr Seconds LinkStarWait = 20s;
constexpr Seconds VisitRetry = 2min;
constexpr Seconds VisitRetryAfterRefusal = 10min;
constexpr Seconds VisitTimeout = 1min;
constexpr Seconds StatusWait = 20s;
constexpr Seconds StatusAskEvery = 15min;
constexpr Seconds ReportEvery = 1min;
constexpr Seconds MaintenanceWait = 5min;
constexpr Seconds LongestWait = 10min;

std::atomic<bool> stopping{false};
std::atomic<bool> shutdown{false};

void Stop(int) {
    shutdown = true;
    stopping = true;
}

const game::ClassName AccountProvider{"client_lib", "client_lib", "AccountInfoProvider"};
const game::MethodName HasAccountInfo{AccountProvider, "hasAccountInfo", 1};
const game::ClassName FolderAccounts{"client_lib", "client_lib", "CustomFolderAccountInfoProvider"};
const game::MethodName NewFolderAccounts{FolderAccounts, ".ctor", 1};
const game::MethodName GetAccountId{FolderAccounts, "getAccountId", 1};
const game::MethodName GetPassword{FolderAccounts, "getPassword", 1};
const game::MethodName SaveAccountInfo{FolderAccounts, "saveAccountInfo", 3};
const game::MethodName NewApplication{names::ClientApplication, ".ctor", 2};
const game::FieldName CurrentAccountProvider{names::ClientApplication, "CurrentAccountInfoProvider"};
const game::FieldName AppPlatform{names::ClientApplication, "AppPlatform"};
const game::FieldName AppLocale{names::ClientApplication, "AppLocale"};
const game::MethodName ConnectToServer{names::ClientApplication, "ConnectToGameServer", 2};
const game::MethodName SendMessageToServer{names::ClientApplication, "SendMessageToServer", 1};
const game::MethodName Update{names::ClientApplication, "Update", 1};
const game::MethodName Shutdown{names::ClientApplication, "Shutdown", 0};
const game::FieldName PendingAccount{names::ClientApplication, "PendingAccount"};
const game::FieldName PendingAccountName{names::ClientApplication, "PendingAccountName"};
const game::FieldName ApplicationModeManager{names::ClientApplication, "m_modeManager"};
const game::FieldName InTransition{names::ClientApplication, "m_inTransition"};
const game::ClassName ModeManager{"client_lib", "client_lib", "ModeManager"};
const game::MethodName VisitSystem{ModeManager, "visitSystem", 1};
const game::MethodName CancelTransition{ModeManager, "CancelTransition", 0};
const game::ClassName Account{"Logic", "Logic", "LogicAccount"};
const game::FieldName AccountId{Account, "m_Id"};
const game::FieldName AccountPassword{Account, "m_password"};
const game::ClassName Platform{"Logic", "Logic", "LogicPlatform"};
const game::MethodName PlatformAndroid{Platform, "get_Android", 0};
const game::FieldName LoginId{messages::RequestLogin.Class(), "Id"};
const game::FieldName LoginLocale{messages::RequestLogin.Class(), "locale"};
const game::FieldName LoginPassword{messages::RequestLogin.Class(), "Password"};
const game::FieldName LoginPlatform{messages::RequestLogin.Class(), "Platform"};
const game::FieldName NewAccountName{messages::RequestNewAccount.Class(), "requestedName"};
const game::FieldName NewAccountLocale{messages::RequestNewAccount.Class(), "locale"};
const game::FieldName NewAccountPlatform{messages::RequestNewAccount.Class(), "Platform"};
const game::FieldName LinkCode{messages::LinkToDeviceWithCode.Class(), "Code"};
const game::ClassName CsvHashes{"Logic", "Logic", "CsvHashes"};
const game::MethodName OverallMd5{CsvHashes, "get_OverallMD5", 0};
const game::ClassName DataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName DataTablesInstance{DataTables, "Instance"};
const game::FieldName DefaultNames{DataTables, "m_lstPlayerDefaultNamesData"};
const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
const game::MethodName DataName{LogicData, "get_Name", 0};
const game::ClassName ResultCodes{messages::LoginResult.Class(), "ResultCodes"};
const game::FieldName UnknownAccount{ResultCodes, "LoginFailed_UnknownAccount"};
const game::FieldName VersionTooOld{ResultCodes, "LoginFailed_VersionTooOld"};
const game::FieldName InternalServerError{ResultCodes, "LoginFailed_InternalServerError"};
const game::FieldName AccountBanned{ResultCodes, "LoginFailed_AccountBanned"};
const game::FieldName CsvMismatch{ResultCodes, "LoginFailed_CsvMismatch"};
const game::FieldName ServerMaintenance{ResultCodes, "LoginFailed_ServerMaintenance"};
const game::FieldName VersionTooNew{ResultCodes, "LoginFailed_VersionTooNew"};
const game::ClassName StringClass{"mscorlib", "System", "String"};
const game::MethodName Substring{StringClass, "Substring", {"System.Int32", "System.Int32"}};

// System.Guid's 16 bytes, as the runtime keeps one in a field or passes one by value.
struct GuidValue {
    std::array<uint8_t, 16> bytes;
};

GuidValue ToGuid(const std::string &text) {
    std::optional<tap::Guid> guid = tap::ParseGuid(text);
    if (!guid) throw std::invalid_argument("an account's password is not a GUID");
    return {guid->bytes};
}

// What the client calls once it has connected or its social login has failed, on its connection thread. Set for one
// connection at a time, and holding no game object.
std::mutex connectionLock;
std::function<void()> onSocialLoginFailed;
std::function<void(int)> onConnected;

template <typename F>
void Guarded(const char *what, F &&code) {
    try {
        code();
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: ") + what + " failed: " + error.what());
    }
}

game::Object *NewApp(const std::string &state) {
    game::Object *app = names::ClientApplication.Get().CreateNewInstance();
    game::Invoke([&] { NewApplication.As<void>()[app](false, game::NewString(state)); });
    return app;
}

game::Object *NewAccounts(const std::string &folder) {
    game::Object *accounts = FolderAccounts.Get().CreateNewInstance();
    game::Invoke([&] { NewFolderAccounts.As<void>()[accounts](game::NewString(folder)); });
    return accounts;
}

bool HasAccount(game::Object *accounts) {
    return game::Call([&] { return HasAccountInfo.As<bool>()[accounts](0); });
}

std::string Password(game::Object *accounts) {
    return game::Text(game::Call([&] { return GetPassword.As<game::String *>()[accounts](0); }));
}

void Send(game::Object *app, game::Object *message) {
    game::Invoke([&] { SendMessageToServer.As<void>()[app](message); });
}

game::Object *NewMessage(const messages::MessageClass &type) {
    game::Object *message = type.Class().Get().CreateNewObjectParameters();
    if (!message) throw std::runtime_error("could not make a " + type.Class().Describe());
    return message;
}

game::Object *LoginRequest(game::Object *accounts, int serverIndex) {
    game::Object *request = NewMessage(messages::RequestLogin);
    LoginId.Write(request, game::Call([&] { return GetAccountId.As<int64_t>()[accounts](serverIndex); }));
    game::String *password = game::Call([&] { return GetPassword.As<game::String *>()[accounts](serverIndex); });
    LoginPassword.Write(request, ToGuid(game::Text(password)));
    LoginLocale.Write(request, AppLocale.Read<game::String *>(nullptr));
    LoginPlatform.Write(request, AppPlatform.Read<uint8_t>(nullptr));
    return request;
}

// Connects; `connected` sends the first message once the connection is up.
void Connect(game::Object *app, Callbacks &callbacks, std::function<void(int)> connected) {
    program::ConnectToGameServer(
        app, [&callbacks] { callbacks.OnServerConnectionLost(SocialLoginFailed); }, std::move(connected));
}

// Connects, then logs in as the game's standalone build does once connected
// (LoginFlow_NonSteamStandalone.OnConnectionToServerSucceeded).
void ConnectAndLogIn(game::Object *app, game::Object *accounts, Callbacks &callbacks) {
    Connect(app, callbacks, [app, accounts](int serverIndex) { Send(app, LoginRequest(accounts, serverIndex)); });
}

// The game's goodbye when it closes itself after inactivity (Game.UpdateInactivityTimer), then the connection
// thread's end. The game never says goodbye once the server has ended the login (Game.OnLostConnection sets
// m_connectionLost), so callers skip Leave when the callbacks hold a LostReason.
void ShutDown(game::Object *app) {
    game::Invoke([&] { Shutdown.As<void>()[app](); });
    EndConnection();
}

void Leave(game::Object *app) {
    Send(app, NewMessage(messages::ClientRequestsDisconnect));
    ::hades::game::Sleep(500ms);
    ShutDown(app);
}

// By the wall clock: a monotonic clock stops while the computer sleeps, which would put a wait's end off by the time
// asleep. Forever when `time` is nullopt.
std::atomic<bool> drones{true};
std::atomic<bool> miningOn{true};
std::atomic<bool> research{true};
std::atomic<ShipmentDuty *> activeShipping{nullptr};

bool SendCommand(game::Object *app, game::Object *command) {
    static const game::MethodName SendClientCommand{names::ClientApplication, "SendClientCommand", 2};
    return game::Run<bool>(SendClientCommand, app, command, false);
}

void Wait(std::optional<Seconds> time) {
    auto until = std::chrono::system_clock::now() +
                 std::chrono::duration_cast<std::chrono::system_clock::duration>(time.value_or(Seconds(0)));
    while (!stopping && (!time || std::chrono::system_clock::now() < until)) ::hades::game::Sleep(200ms);
}

std::string UtcNow(const char *format) {
    std::time_t now = std::time(nullptr);
    std::tm utc{};
    gmtime_r(&now, &utc);
    char text[64];
    std::strftime(text, sizeof text, format, &utc);
    return text;
}

std::string ReadText(const std::string &path) {
    std::ifstream file(path);
    std::stringstream text;
    text << file.rdbuf();
    std::string value = text.str();
    value.erase(value.find_last_not_of(" \t\r\n") + 1);
    return value;
}

// A name from the game's list of default player names, cut as LoginFlow_NonSteamStandalone.StartNewGame cuts it.
std::string DefaultName() {
    game::Object *tables = DataTablesInstance.Read<game::Object *>(nullptr);
    auto list = DefaultNames.Read<game::List<game::Object *> *>(tables);
    if (!list || list->size <= 0) throw std::runtime_error("the data tables hold no default player names");
    std::random_device seed;
    std::uniform_int_distribution<int> pick(0, list->size - 1);
    game::Object *entry = list->items->m_Items[pick(seed)];
    game::String *name = game::Call([&] { return DataName.As<game::String *>()[entry](); });
    if (name && name->length >= 16) {
        name = game::Call([&] { return Substring.As<game::String *>()[name](0, 15); });
    }
    return game::Text(name);
}

int Link(const std::string &state, const std::string &code, Callbacks &callbacks) {
    std::string loginFile = state + "/login.info";
    // As the game's link dialog reads a code (LinkDeviceDialog.OnSubmitCodeClicked).
    std::string cleaned;
    for (char c : code) {
        if (c != ' ') cleaned += (char)std::tolower((unsigned char)c);
    }
    // The game links a client with no account only with a Steam login ticket (LoginFlow_Steam.
    // RetrieveExistingGameWithCode); without one the server answers GenericServerError. So the pilot links as a
    // logged-in client does (LinkDeviceDialog.OnSubmitCodeClicked), from a spare account of its own. The spare is made
    // once, as the standalone build starts a new game (LoginFlow_NonSteamStandalone.StartNewGame), and its login is
    // kept in <state>/spare for later attempts.
    std::string spareFolder = state + "/spare";
    fs::create_directories(spareFolder);
    // A first attempt can end with the server sending newer data tables, after which the client starts again.
    for (int attempt = 1; attempt <= 3 && !stopping; attempt++) {
        callbacks.Reset();
        game::Handle app(NewApp(state));
        game::Handle accounts(NewAccounts(state));
        game::Handle spare(NewAccounts(spareFolder));
        // hasAccountInfo also reads login.info, which saveAccountInfo needs to have done before it can write it.
        if (HasAccount(accounts.Get())) {
            log::Line(loginFile + " already holds an account; remove it to link another");
            return 1;
        }
        bool spareExists = HasAccount(spare.Get());
        // ClientApplication.OnLoggedIn saves the account it logs in to with this provider.
        CurrentAccountProvider.Write(nullptr, spare.Get());
        log::Line(spareExists ? "logging in to the spare account" : "making the spare account");
        game::Object *appObject = app.Get(), *spareObject = spare.Get();
        Connect(app.Get(), callbacks, [appObject, spareObject, spareExists](int serverIndex) {
            if (spareExists) {
                Send(appObject, LoginRequest(spareObject, serverIndex));
                return;
            }
            game::Object *request = NewMessage(messages::RequestNewAccount);
            NewAccountLocale.Write(request, AppLocale.Read<game::String *>(nullptr));
            NewAccountPlatform.Write(request, AppPlatform.Read<uint8_t>(nullptr));
            NewAccountName.Write(request, game::NewString(DefaultName()));
            Send(appObject, request);
        });
        Ticker ticker(app.Get());
        std::optional<std::string> failure;
        bool linked = false, codeSent = false;
        std::optional<Seconds> loggedInAt;
        while (!linked && !failure && !callbacks.ReloadRequested() && !stopping) {
            ticker.Step();
            if (callbacks.LoggedIn() && !loggedInAt) loggedInAt = ticker.Elapsed();
            // A code sent as soon as the login result arrives is answered MustLoginBeforeAccountLink; the game's link
            // dialog is reached from a loaded star, so the code waits for the account's star to load.
            if (!codeSent && loggedInAt &&
                (callbacks.StarsLoaded() > 0 || ticker.Elapsed() - *loggedInAt > LinkStarWait)) {
                game::Object *request = NewMessage(messages::LinkToDeviceWithCode);
                LinkCode.Write(request, game::NewString(cleaned));
                Send(app.Get(), request);
                codeSent = true;
            }
            // The server answers with the account the code belongs to (LogicMessageFoundOtherBoundAccount). The game
            // saves it once the player agrees to switch (ClientApplication.SwitchToPendingAccount); here it goes to
            // login.info, and the spare's login stays in its own folder.
            if (game::Object *found = PendingAccount.Read<game::Object *>(app.Get())) {
                int64_t id = AccountId.Read<int64_t>(found);
                GuidValue password = AccountPassword.Read<GuidValue>(found);
                game::Invoke([&] { SaveAccountInfo.As<void>()[accounts.Get()](0, id, password); });
                std::string name = game::Text(PendingAccountName.Read<game::String *>(app.Get()));
                PendingAccount.Write<game::Object *>(app.Get(), nullptr);
                log::Line("the code belongs to " + name);
                linked = true;
            } else if (auto refusal = callbacks.LinkRefusal()) {
                failure = "the server refused: " + *refusal;
            } else if (auto reason = callbacks.LostReason()) {
                failure = "the connection ended: " + Describe(reason);
            } else if (ticker.Elapsed() > LinkWait) {
                failure = "no answer from the server within " + std::to_string((int)LinkWait.count()) + " s";
            }
            ::hades::game::Sleep(5ms);
        }
        if (!callbacks.LostReason()) {
            Leave(app.Get());
        } else {
            ShutDown(app.Get());
        }
        if (linked) {
            log::Line("linked: " + loginFile + " holds the account");
            return 0;
        }
        if (failure) {
            log::Line(*failure);
            return 1;
        }
        if (callbacks.ReloadRequested()) log::Line("trying again with the server's data tables");
    }
    return 1;
}

// A rebuild only matches the client's checksums on the tables the client ran, and the server changes tables without
// a game update. So each set the client runs is copied to <out>/tables/<checksum>/csv, named by the checksum the client
// gives the server (CsvHashes), and the folder is returned relative to <out>, ready for rebuild's --data.
std::string KeepTables(const std::string &state, const std::string &outFolder) {
    game::Object *hashes = CsvHashes.Get().CreateNewObjectParameters();
    std::vector<uint8_t> md5 = game::Bytes(game::Call([&] { return OverallMd5.As<game::ByteArray *>()[hashes](); }));
    std::string checksum;
    for (uint8_t byte : md5) {
        char hex[3];
        std::snprintf(hex, sizeof hex, "%02x", byte);
        checksum += hex;
    }
    std::string folder = "tables/" + checksum;
    fs::path copy = fs::path(outFolder) / folder / "csv";
    if (!fs::exists(copy)) {
        fs::path partial = copy.string() + ".partial";
        fs::create_directories(partial);
        for (const auto &entry : fs::directory_iterator(fs::path(state) / "csv")) {
            if (entry.path().extension() == ".csv") {
                fs::copy_file(entry.path(), partial / entry.path().filename(), fs::copy_options::overwrite_existing);
            }
        }
        fs::rename(partial, copy);
    }
    return folder;
}

// One connection, recorded in a session folder of its own. Returns the reason it ended, or nullopt when the pilot
// stopped it or the client restarted for new data tables; `ended` says which of the three happened.
enum class Ended { Stopped, Reload, Lost };

std::pair<Ended, std::optional<int>> Watch(const std::string &state, const std::string &outFolder, int number,
                                           int64_t starOverride, Callbacks &callbacks) {
    callbacks.Reset();
    game::Handle app(NewApp(state));
    game::Handle accounts(NewAccounts(state));
    CurrentAccountProvider.Write(nullptr, accounts.Get());
    if (!HasAccount(accounts.Get())) {
        log::Line(state + "/login.info holds no account the client can read");
        return {Ended::Lost, 1};
    }
    std::string tables = KeepTables(state, outFolder);
    Session session(outFolder + "/session-" + UtcNow("%Y%m%d-%H%M%S") + "-" + std::to_string(number));
    session.Note("watcher; data tables in " + tables);
    tap::Begin(&session, Password(accounts.Get()));
    home_live::Begin(app.Get(), outFolder, "watcher, " + fs::path(session.Folder()).filename().string());
    log::Line("connecting; recording to " + session.Folder());
    ConnectAndLogIn(app.Get(), accounts.Get(), callbacks);

    Ticker ticker(app.Get());
    std::optional<Seconds> loggedInAt, lastVisit, lastAsk;
    Seconds lastReport{0};
    while (!stopping && !callbacks.LostReason() && !callbacks.ReloadRequested()) {
        ticker.Step();
        Seconds now = ticker.Elapsed();
        if (callbacks.LoggedIn() && !loggedInAt) loggedInAt = now;
        int64_t target = starOverride != 0 ? starOverride : callbacks.QuantumStarId();
        game::Object *current = names::CurrentSolarSystem.Read<game::Object *>(app.Get());
        game::Object *modes = ApplicationModeManager.Read<game::Object *>(app.Get());
        bool inTransition = InTransition.Read<bool>(app.Get());
        bool settled = callbacks.StarsLoaded() > 0 && modes && !inTransition;
        Seconds retry = callbacks.VisitRefused() ? VisitRetryAfterRefusal : VisitRetry;
        int64_t currentId = current ? names::SolarSystemId.Read<int64_t>(current) : 0;
        if (settled && target != 0 && (!current || currentId != target) && (!lastVisit || now - *lastVisit > retry)) {
            callbacks.SetVisitRefused(false);
            lastVisit = now;
            session.Note("opening star " + std::to_string(target));
            log::Line("opening star " + std::to_string(target));
            game::Invoke([&] { VisitSystem.As<void>()[modes](target); });
        } else if (inTransition && (!lastVisit || now - *lastVisit > VisitTimeout)) {
            game::Invoke([&] { CancelTransition.As<void>()[modes](); });
            callbacks.SetVisitRefused(true);
            log::Line("star " + std::to_string(target) + " did not open within " +
                      std::to_string((int)VisitTimeout.count()) + " s");
        }
        bool needStatus = starOverride == 0 && (!callbacks.StatusReceived() || callbacks.QuantumStarId() == 0);
        if (needStatus && loggedInAt && now - *loggedInAt > StatusWait &&
            (!lastAsk || now - *lastAsk > StatusAskEvery)) {
            lastAsk = now;
            Send(app.Get(), NewMessage(messages::AskForWhiteStarStatus));
        }
        if (now - lastReport > ReportEvery) {
            lastReport = now;
            log::Line(current ? "in star " + std::to_string(currentId) + " at subtick " +
                                    std::to_string(names::CurrentSubtick(current)) + "; " +
                                    std::to_string(session.Count()) + " messages recorded"
                              : "no star yet; " + std::to_string(session.Count()) + " messages recorded");
        }
        ::hades::game::Sleep(5ms);
    }

    std::optional<int> reason = callbacks.LostReason();
    session.Note(stopping  ? "watcher stopped"
                 : !reason ? "client restarting for new data tables"
                           : "connection lost: " + Describe(reason));
    if (stopping) {
        Leave(app.Get());
    } else {
        ShutDown(app.Get());
    }
    home_live::End();
    tap::End();
    session.Close();
    if (stopping) return {Ended::Stopped, std::nullopt};
    return {reason ? Ended::Lost : Ended::Reload, reason};
}

int Run(const std::string &state, const std::string &outFolder, int64_t star, Callbacks &callbacks) {
    fs::path stoppedFile = fs::path(state) / "stopped";
    if (!fs::exists(fs::path(state) / "login.info")) {
        log::Line(state + "/login.info is missing: link an account first");
        return 1;
    }
    int failures = 0;
    for (int number = 1; !stopping; number++) {
        if (fs::exists(stoppedFile)) {
            log::Line("not connecting: " + ReadText(stoppedFile) + " (remove " + stoppedFile.string() +
                      " to connect again)");
            Wait(std::nullopt);
            break;
        }
        auto [ended, reason] = Watch(state, outFolder, number, star, callbacks);
        if (stopping) break;
        if (ended == Ended::Reload) {
            log::Line("connecting again with the server's data tables");
            continue;
        }
        if (IsFinal(reason)) {
            std::ofstream(stoppedFile) << UtcNow("%Y-%m-%d %H:%M:%S") << "Z " << Describe(reason) << "\n";
            continue;
        }
        failures = callbacks.LoggedIn() ? 0 : failures + 1;
        Seconds wait = IsMaintenance(reason) ? MaintenanceWait
                                             : Seconds(std::min(5 * std::pow(2.0, failures), LongestWait.count()));
        log::Line("connection ended (" + Describe(reason) + "); connecting again in " +
                  std::to_string((int)wait.count()) + " s");
        Wait(wait);
    }
    log::Line("stopped");
    return 0;
}

struct Codes {
    int unknownAccount, versionTooOld, internalServerError, accountBanned, csvMismatch, serverMaintenance,
        versionTooNew;
};

const Codes &ResultCode() {
    static const Codes codes{
        UnknownAccount.Constant<int>(), VersionTooOld.Constant<int>(), InternalServerError.Constant<int>(),
        AccountBanned.Constant<int>(),  CsvMismatch.Constant<int>(),   ServerMaintenance.Constant<int>(),
        VersionTooNew.Constant<int>(),
    };
    return codes;
}

// A login refusal no retry cures: an account the server does not know, a client version it will not take, a ban.
bool IsRefusal(std::optional<int> reason) {
    const Codes &c = ResultCode();
    return reason && (*reason == c.unknownAccount || *reason == c.versionTooOld || *reason == c.accountBanned ||
                      *reason == c.versionTooNew);
}

}  // namespace parts

using namespace parts;

}  // namespace hades::pilot::program

// What the client calls once it has connected or its social login has failed, on its connection thread.
namespace hades::pilot::callbacks_glue {

void SocialLoginFailed() {
    std::function<void()> handler;
    {
        ::hades::game::LockGuard guard(program::parts::connectionLock);
        handler = program::parts::onSocialLoginFailed;
    }
    if (handler) program::parts::Guarded("the social login callback", handler);
}

void Connected(int serverIndex) {
    std::function<void(int)> handler;
    {
        ::hades::game::LockGuard guard(program::parts::connectionLock);
        handler = program::parts::onConnected;
    }
    if (handler) program::parts::Guarded("the login after connecting", [&] { handler(serverIndex); });
}

}  // namespace hades::pilot::callbacks_glue

namespace hades::pilot::program {

void ConnectToGameServer(game::Object *app, std::function<void()> socialLoginFailed,
                         std::function<void(int)> connected) {
    {
        ::hades::game::LockGuard guard(connectionLock);
        onSocialLoginFailed = std::move(socialLoginFailed);
        onConnected = std::move(connected);
    }
    callbacks_glue::ConnectionDelegates delegates = callbacks_glue::NewConnectionDelegates();
    game::Invoke([&] { ConnectToServer.As<void>()[app](delegates.socialLoginFailed, delegates.connected); });
}

void EndConnection() {
    ::hades::game::LockGuard guard(connectionLock);
    onSocialLoginFailed = nullptr;
    onConnected = nullptr;
}

bool IsMaintenance(std::optional<int> reason) {
    return reason && (*reason == ResultCode().serverMaintenance || *reason == 107);
}

bool IsFinal(std::optional<int> reason) {
    return IsRefusal(reason) || (reason && (*reason == 103 || *reason == SocialLoginFailed));
}

std::string Describe(std::optional<int> reason) {
    if (!reason) return "no reason given";
    int r = *reason;
    const Codes &c = ResultCode();
    if (r == SocialLoginFailed) return "social login failed";
    if (r == -2 || r == -1) return "no connection to the server";
    if (r == c.unknownAccount) return "the server knows no such account";
    if (r == c.versionTooOld) return "the client is older than the server";
    if (r == c.internalServerError) return "server error";
    if (r == c.accountBanned) return "the account is banned";
    if (r == c.csvMismatch) return "the data tables differ from the server's";
    if (r == c.serverMaintenance || r == 107) return "server maintenance";
    if (r == c.versionTooNew) return "the client is newer than the server";
    if (r == 102) return "disconnected for inactivity";
    if (r == 103) return "the account logged in on another device";
    if (r == 104) return "out of sync with the server";
    if (r == 109) return "the server is under heavy load";
    if (r == 110) return "the server ends every login after 6 hours";
    if (r >= 100) return "disconnected by the server, reason " + std::to_string(r - 100);
    return "code " + std::to_string(r);
}

namespace {
const game::FieldName ApplicationModeManager{names::ClientApplication, "m_modeManager"};
const game::FieldName ApplicationInTransition{names::ClientApplication, "m_inTransition"};
const game::ClassName ModeManager{"client_lib", "client_lib", "ModeManager"};
const game::MethodName VisitSystem{ModeManager, "visitSystem", 1};
constexpr Seconds HomeVisitRetry = std::chrono::minutes(1);
constexpr int HomeVisits = 3;
}  // namespace

bool parts::HomeVisit::Underway(game::Object *app, game::Object *system, game::Object *player, Seconds now) {
    int64_t home = names::HomeSolarSystemId(player);
    if (names::SolarSystemId.Read<int64_t>(system) == home) return false;
    game::Object *modes = ApplicationModeManager.Read<game::Object *>(app);
    if (ApplicationInTransition.Read<bool>(app)) return true;
    if (last_ && now - *last_ < HomeVisitRetry) return true;
    if (!modes || visits_ >= HomeVisits) return false;
    visits_++;
    last_ = now;
    log::Line("the client is in star " + std::to_string(names::SolarSystemId.Read<int64_t>(system)) +
              ", not its home star; opening the home star");
    game::Invoke([&] { VisitSystem.As<void>()[modes](home); });
    return true;
}

}  // namespace hades::pilot::program
