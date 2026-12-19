#include "callbacks.hpp"

#include <atomic>
#include "callbacks_glue.hpp"

#include "game_names.hpp"
#include "log.hpp"
#include "outcomes.hpp"

#include <fstream>

namespace hades::pilot {

namespace {

const game::ClassName SolarSystemListener{"Logic", "Logic", "LogicSolarSystemListener"};
const game::FieldName Listener{names::LogicSolarSystem, "Listener"};
const game::MethodName SetKeepAlive{names::ClientApplication, "SetKeepAlive", 1};
const game::ClassName CorpStarsStatus{"Logic", "Logic", "LogicMessageCorpStarsStatusUpdate"};
const game::FieldName StatusQuantumStar{CorpStarsStatus, "QuantumStarId"};
const game::FieldName StatusWhiteStars{CorpStarsStatus, "MatchedStarIds"};
const game::ClassName SimpleInfo{"Logic", "Logic", "LogicMessageSimpleInfo"};
const game::ClassName InfoType{SimpleInfo, "InfoType"};
const game::ClassName ModeManager{"client_lib", "client_lib", "ModeManager"};
const game::FieldName ApplicationModeManager{names::ClientApplication, "m_modeManager"};
const game::MethodName CancelTransition{ModeManager, "CancelTransition", 0};
const game::ClassName ClientLog{"client_lib", "client_lib", "ClientLog"};
const game::FieldName ClientLogProvider{ClientLog, "m_provider"};

Callbacks *active = nullptr;

// Calls from the game. A C++ exception must not reach the game's frames.
template <typename F>
void Guarded(const char *what, F &&code) {
    try {
        if (active) code(*active);
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: the watcher's ") + what + " failed: " + error.what());
    }
}

game::Handle gameCallbacks;
game::Handle consoleLog;

}  // namespace

namespace callbacks_glue {

void OnServerConnectionLost(int reason) {
    Guarded("onServerConnectionLost", [&](Callbacks &c) { c.OnServerConnectionLost(reason); });
}
void ReloadGame() {
    Guarded("ReloadGame", [&](Callbacks &c) { c.ReloadGame(); });
}
void OnPlayerLoggedIn() {
    Guarded("OnPlayerLoggedIn", [&](Callbacks &c) { c.OnPlayerLoggedIn(); });
}
void OnSolarSystemDataReceived(game::Object *system) {
    Guarded("OnSolarSystemDataReceived", [&](Callbacks &c) { c.OnSolarSystemDataReceived(system); });
}
void OnWhiteStarSearchStatusRetrieved(game::Object *message) {
    Guarded("OnWhiteStarSearchStatusRetrieved", [&](Callbacks &c) { c.OnWhiteStarSearchStatusRetrieved(message); });
}
void SaveCSVFile(game::String *fileName, game::String *data) {
    Guarded("SaveCSVFile", [&](Callbacks &c) { c.SaveCsvFile(game::Text(fileName), game::Text(data)); });
}
void OnSimpleInfoReceived(int type, bool error, game::String *tid) {
    Guarded("OnSimpleInfoReceived",
            [&](Callbacks &c) { c.OnSimpleInfoReceived(game::EnumName(InfoType, type), error, game::Text(tid)); });
}
void OnCommandFailed(game::String *tid) {
    Guarded("OnCommandFailed", [&](Callbacks &c) { c.OnCommandFailed(game::Text(tid)); });
}
void OnShipJumpFailed(int failCode) {
    Guarded("OnShipJumpFailed", [&](Callbacks &c) { c.OnShipJumpFailed(failCode); });
}
void DebugLogMessage(game::String *message) {
    Guarded("debug_logMessage", [&](Callbacks &c) { c.DebugLogMessage(game::Text(message)); });
}
void DebugError(game::String *message) {
    Guarded("debug_error", [&](Callbacks &c) { c.DebugError(game::Text(message)); });
}
void ClientLog(game::String *message) {
    try {
        Callbacks::ClientLogLine(game::Text(message));
    } catch (const std::exception &) {
    }
}

}  // namespace callbacks_glue

void Callbacks::Use() {
    active = this;
    if (!gameCallbacks) {
        gameCallbacks = game::Handle(callbacks_glue::NewGameCallbacks());
        consoleLog = game::Handle(callbacks_glue::NewConsoleLog());
    }
    names::CallbacksInstance.Write(nullptr, gameCallbacks.Get());
    ClientLogProvider.Write(nullptr, consoleLog.Get());
}

Callbacks::~Callbacks() {
    if (active == this) active = nullptr;
}

std::optional<int> Callbacks::LostReason() const {
    ::hades::game::LockGuard g(lock_);
    return lostReason_;
}
bool Callbacks::ReloadRequested() const {
    ::hades::game::LockGuard g(lock_);
    return reloadRequested_;
}
bool Callbacks::LoggedIn() const {
    ::hades::game::LockGuard g(lock_);
    return loggedIn_;
}
int Callbacks::StarsLoaded() const {
    ::hades::game::LockGuard g(lock_);
    return starsLoaded_;
}
int64_t Callbacks::QuantumStarId() const {
    ::hades::game::LockGuard g(lock_);
    return quantumStarId_;
}
std::vector<int64_t> Callbacks::WhiteStarIds() const {
    ::hades::game::LockGuard g(lock_);
    return whiteStarIds_;
}
bool Callbacks::StatusReceived() const {
    ::hades::game::LockGuard g(lock_);
    return statusReceived_;
}
bool Callbacks::VisitRefused() const {
    ::hades::game::LockGuard g(lock_);
    return visitRefused_;
}
void Callbacks::SetVisitRefused(bool refused) {
    ::hades::game::LockGuard g(lock_);
    visitRefused_ = refused;
}
std::optional<std::string> Callbacks::LinkRefusal() const {
    ::hades::game::LockGuard g(lock_);
    return linkRefusal_;
}

void Callbacks::Reset() {
    ::hades::game::LockGuard g(lock_);
    lostReason_.reset();
    reloadRequested_ = false;
    loggedIn_ = false;
    starsLoaded_ = 0;
    quantumStarId_ = 0;
    whiteStarIds_.clear();
    statusReceived_ = false;
    visitRefused_ = false;
    linkRefusal_.reset();
}

void Callbacks::OnServerConnectionLost(int reason) {
    ::hades::game::LockGuard g(lock_);
    if (!lostReason_) lostReason_ = reason;
}

void Callbacks::ReloadGame() {
    ::hades::game::LockGuard g(lock_);
    reloadRequested_ = true;
}

void Callbacks::OnPlayerLoggedIn() {
    {
        ::hades::game::LockGuard g(lock_);
        loggedIn_ = true;
    }
    log::Line("logged in");
}

void Callbacks::OnSolarSystemDataReceived(game::Object *system) {
    // The game's client gives every star a listener (ClientSolarSystem), and some star logic runs only with one.
    Listener.Write(system, SolarSystemListener.Get().CreateNewObjectParameters());
    // ModeManager stops keepalives while a star loads when the globals table says so; the game's front end starts
    // them again once the star is in.
    game::Object *app = names::ApplicationInstance.Read<game::Object *>(nullptr);
    game::Invoke([&] { SetKeepAlive.As<void>()[app](true); });
    {
        ::hades::game::LockGuard g(lock_);
        starsLoaded_++;
    }
    log::Line("star " + std::to_string(names::SolarSystemId.Read<int64_t>(system)) + " loaded at subtick " +
              std::to_string(names::CurrentSubtick(system)));
}

namespace {
std::atomic<int64_t> lastQuantumStar{0};
}  // namespace

int64_t LastQuantumStarId() { return lastQuantumStar.load(); }

void Callbacks::OnWhiteStarSearchStatusRetrieved(game::Object *message) {
    int64_t star = StatusQuantumStar.Read<int64_t>(message);
    lastQuantumStar = star;
    std::vector<int64_t> white;
    if (auto *ids = StatusWhiteStars.Read<game::Array<int64_t> *>(message)) {
        for (int i = 0; i < (int)ids->capacity; i++) {
            if (ids->m_Items[i] != 0) white.push_back(ids->m_Items[i]);
        }
    }
    bool changed, whiteChanged;
    {
        ::hades::game::LockGuard g(lock_);
        changed = !statusReceived_ || star != quantumStarId_;
        whiteChanged = !statusReceived_ || white != whiteStarIds_;
        statusReceived_ = true;
        quantumStarId_ = star;
        whiteStarIds_ = white;
    }
    if (changed) {
        log::Line(star == 0 ? "the corporation has no Quantum Star"
                            : "the corporation's Quantum Star is " + std::to_string(star));
    }
    if (whiteChanged && !white.empty()) {
        std::string ids;
        for (int64_t id : white) ids += (ids.empty() ? "" : ", ") + std::to_string(id);
        log::Line("the corporation's White Star" + std::string(white.size() == 1 ? " is " : "s are ") + ids);
    }
}

void Callbacks::SaveCsvFile(const std::string &fileName, const std::string &data) {
    bool plainName = fileName.find('/') == std::string::npos && fileName.find('\\') == std::string::npos &&
                     fileName != "." && fileName != "..";
    if (!plainName || fileName.size() < 4 || fileName.compare(fileName.size() - 4, 4, ".csv") != 0) {
        log::Line("refused a table from the server with the name " + fileName);
        return;
    }
    std::ofstream(tables_ + "/" + fileName, std::ios::binary) << data;
    log::Line("table " + fileName + " replaced by the server's");
}

void Callbacks::OnSimpleInfoReceived(const std::string &type, bool error, const std::string &tid) {
    if (type == "DeviceLinkCodeNotFound" || type == "AccountAlreadyLinked" || type == "MustLoginBeforeAccountLink" ||
        type == "ErrorGeneratingDeviceCode" || type == "GenericServerError") {
        ::hades::game::LockGuard g(lock_);
        linkRefusal_ = type;
    } else if (type == "SolarSystemFailedToLoad") {
        SetVisitRefused(true);
        game::Object *app = names::ApplicationInstance.Read<game::Object *>(nullptr);
        if (game::Object *modes = app ? ApplicationModeManager.Read<game::Object *>(app) : nullptr) {
            game::Invoke([&] { CancelTransition.As<void>()[modes](); });
        }
    }
    log::Line(std::string(error ? "PROBLEM: " : "") + "server info " + type + (error ? " (error)" : "") + " " + tid);
}

void Callbacks::OnCommandFailed(const std::string &tid) {
    log::Line("LOCAL: the client refused a command: " + outcomes::Text(tid));
}

void Callbacks::OnShipJumpFailed(int failCode) {
    log::Line("PROBLEM: a ship's jump failed, code " + std::to_string(failCode));
}

void Callbacks::DebugLogMessage(const std::string &message) {
    log::Line(IsException(message) ? "PROBLEM: the client library logged an exception: " + message : message);
}

void Callbacks::DebugError(const std::string &message) {
    log::Line("PROBLEM: the client library reported an error: " + message);
}

bool Callbacks::IsException(const std::string &message) {
    std::string first = message.substr(0, message.find('\n'));
    std::string type = first.substr(0, first.find(':'));
    // As .NET's Trim, for the white space ASCII has.
    auto start = type.find_first_not_of(" \t\r\v\f");
    auto end = type.find_last_not_of(" \t\r\v\f");
    type = start == std::string::npos ? "" : type.substr(start, end - start + 1);
    const std::string suffix = "Exception";
    return type.size() >= suffix.size() && type.compare(type.size() - suffix.size(), suffix.size(), suffix) == 0 &&
           type.find(' ') == std::string::npos;
}

void Callbacks::ClientLogLine(const std::string &message) {
    std::string first = message.substr(0, message.find('\n'));
    // As .NET's TrimEnd, for the white space ASCII has.
    first.erase(first.find_last_not_of(" \t\r\v\f") + 1);
    log::Line(first.rfind("Logged in", 0) == 0 ? "Logged in" : first, true);
}

}  // namespace hades::pilot
