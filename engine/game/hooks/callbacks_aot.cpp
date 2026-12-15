// The game's callbacks on NativeAOT (callbacks_glue.hpp). The compiler saw every class of the game, so a call such as
// LogicCallbacks.Instance.onServerConnectionLost(reason) is compiled as "if Instance is a plain LogicCallbacks, the
// default (nothing); else the front end's UnityCallbacks code, inlined" (66253: 296 such sites; none goes through the
// vtable, and the defaults are never called). A class of the watcher's own (the layer's NewDerived) is therefore never
// called, and any object but a plain LogicCallbacks runs Unity's front end. So LogicCallbacks.Instance stays a plain
// LogicCallbacks, and the watcher hooks the game's own methods that make each call, reading what the call would pass:
//   onServerConnectionLost  ServerConnectionManager.updateFromMainThread (a connection error), ClientApplication.Update
//                           (no checkpoint in 30 s; seen one frame later), ClientApplication.TryNextServerIfPossible
//                           (the final login failure), LogicMessageDisconnectForReasonHandler
//   ReloadGame              LogicMessageRestartAppHandler, ClientApplication.OnCsvDownloaded (the last table)
//   OnPlayerLoggedIn        LogicMessageFullPlayerUpdateHandler (the first one, which makes the local player)
//   OnSolarSystemDataReceived  the client log's "Received solar system data" line, the handler's last step before it
//   OnWhiteStarSearchStatusRetrieved, SaveCSVFile, OnSimpleInfoReceived  their message handlers
// Each hook does its part first, then jumps to the game's method (a tail call: no frame of this program stays between
// the game's frames, which a game exception could not pass). Not reached on NativeAOT: OnCommandFailed,
// OnShipJumpFailed, debug_logMessage and debug_error, which the watcher only logs.
// The client library's log (ClientLog.logMessage) calls its provider's log only for the front end's provider class,
// ClientLogBridge+Provider, else Unity's: the provider is one of those, its log hooked.
#include "callbacks_glue.hpp"

#include "game_names.hpp"
#include "log.hpp"
#include "tap.hpp"

#include <string>

namespace hades::watcher::callbacks_glue {

namespace {

using game::Object;
using game::String;

const game::ClassName LogicCallbacks{"Logic", "Logic", "LogicCallbacks"};
const game::ClassName ClientLogBridge{"", "", "ClientLogBridge"};
const game::ClassName BridgeProvider{ClientLogBridge, "Provider"};
const game::MethodName BridgeLog{BridgeProvider, "log", 1};

const game::ClassName Manager{"client_lib", "client_lib", "ServerConnectionManager"};
const game::MethodName UpdateFromMainThread{Manager, "updateFromMainThread", 0};
const game::MethodName CanTryNextServer{Manager, "CanTryNextServer", 0};
const game::FieldName NotifyConnectionError{Manager, "m_notifyConnectionError"};
const game::FieldName FailResultCode{Manager, "FailResultCodeToDiplayToUser"};
const game::FieldName ServerIndex{Manager, "ServerIndex"};

const game::MethodName AppUpdate{names::ClientApplication, "Update", 1};
const game::MethodName TryNextServer{names::ClientApplication, "TryNextServerIfPossible", 1};
const game::MethodName OnCsvDownloaded{names::ClientApplication, "OnCsvDownloaded", 0};
const game::FieldName LoggedInAccount{names::ClientApplication, "m_loggedInAccount"};
const game::FieldName TimeoutTimer{names::ClientApplication, "m_timeoutTimer"};
const game::FieldName RemainingCsv{names::ClientApplication, "m_remainingCSV"};
const game::FieldName LocalPlayer{names::ClientApplication, "m_localPlayer"};

const game::ClassName DisconnectHandler{"client_lib", "client_lib", "LogicMessageDisconnectForReasonHandler"};
const game::ClassName RestartHandler{"client_lib", "client_lib", "LogicMessageRestartAppHandler"};
const game::ClassName FullPlayerHandler{"client_lib", "client_lib", "LogicMessageFullPlayerUpdateHandler"};
const game::ClassName StatusHandler{"client_lib", "client_lib", "LogicMessageWhiteStarSearchStatusUpdateHandler"};
const game::ClassName CsvHandler{"client_lib", "client_lib", "LogicMessageCsvFileHandler"};
const game::ClassName InfoHandler{"client_lib", "client_lib", "LogicMessageSimpleInfoHandler"};
const game::MethodName HandleDisconnect{DisconnectHandler, "HandleMessage", 1};
const game::MethodName HandleRestart{RestartHandler, "HandleMessage", 1};
const game::MethodName HandleFullPlayer{FullPlayerHandler, "HandleMessage", 1};
const game::MethodName HandleStatus{StatusHandler, "HandleMessage", 1};
const game::MethodName HandleCsv{CsvHandler, "HandleMessage", 1};
const game::MethodName HandleInfo{InfoHandler, "HandleMessage", 1};

const game::ClassName Disconnect{"Logic", "Logic", "LogicMessageDisconnectForReason"};
const game::FieldName DisconnectReason{Disconnect, "reason"};
const game::ClassName CsvFile{"Logic", "Logic", "LogicMessageCsvFile"};
const game::FieldName CsvName{CsvFile, "filename"};
const game::FieldName CsvData{CsvFile, "data"};
const game::FieldName CsvCodepage{CsvFile, "codepage"};
const game::ClassName SimpleInfo{"Logic", "Logic", "LogicMessageSimpleInfo"};
const game::FieldName InfoType{SimpleInfo, "SimpleInfoType"};
const game::FieldName InfoError{SimpleInfo, "IsError"};
const game::FieldName InfoTid{SimpleInfo, "TID"};

const game::ClassName DataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName DataTablesInstance{DataTables, "Instance"};
const game::FieldName Globals{DataTables, "Globals"};
const game::ClassName LogicGlobals{"Logic", "Logic", "LogicGlobals"};
const game::FieldName CompressCsvUpdates{LogicGlobals, "CompressCSVUpdates"};
const game::ClassName Compression{"Logic", "Logic", "Compression"};
const game::MethodName Decompress{Compression, "Decompress", 2};
const game::ClassName Encoding{"mscorlib", "System.Text", "Encoding"};
const game::MethodName GetEncoding{Encoding, "GetEncoding", {"System.Int32"}};
const game::MethodName GetString{Encoding, "GetString", {"System.Byte[]"}};

// The game's methods, as hooked: where each hook jumps on.
void *originalLog, *originalUpdateFromMainThread, *originalUpdate, *originalTryNext, *originalCsvDownloaded,
    *originalDisconnect, *originalRestart, *originalFullPlayer, *originalStatus, *originalCsv, *originalInfo;

// The hooks' own parts: a C++ exception stops here.
template <typename F> void Part(const char *what, F &&code) {
    try {
        code();
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: the watcher's hook on ") + what + " failed: " + error.what());
    }
}

Object *App() { return names::ApplicationInstance.Read<Object *>(nullptr); }

void LogHook(Object *, String *message) {
    ClientLog(message);
    Part("the client log", [&] {
        // LogicMessageSolarSystemDataHandler's last line before OnSolarSystemDataReceived, the star now loaded.
        if (game::Text(message).rfind("Received solar system data [", 0) != 0) return;
        Object *app = App();
        if (Object *system = app ? names::CurrentSolarSystem.Read<Object *>(app) : nullptr) {
            OnSolarSystemDataReceived(system);
        }
    });
}

void UpdateFromMainThreadHook(Object *manager) {
    Part("updateFromMainThread", [&] {
        if (NotifyConnectionError.Read<uint8_t>(manager)) OnServerConnectionLost(FailResultCode.Read<int32_t>(nullptr));
    });
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *)>(originalUpdateFromMainThread)(manager);
}

void UpdateHook(Object *app, float dt) {
    Part("ClientApplication.Update", [&] {
        if (LoggedInAccount.Read<Object *>(app) && TimeoutTimer.Read<float>(app) < 0) OnServerConnectionLost(-1);
    });
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *, float)>(originalUpdate)(app, dt);
}

// As the method decides: the final failure unless another server is left and the code is 7; the code reported is
// FailResultCodeToDiplayToUser as the method sets it.
void TryNextHook(Object *app, int resultCode) {
    Part("TryNextServerIfPossible", [&] {
        int reason = FailResultCode.Read<int32_t>(nullptr);
        if (game::RunStatic<bool>(CanTryNextServer)) {
            if (resultCode == 7) return;
            if (resultCode == 2) {
                if (ServerIndex.Read<int32_t>(nullptr) == 0) reason = resultCode;
            } else if (resultCode == 6 || reason == -1) {
                reason = resultCode;
            }
        }
        OnServerConnectionLost(reason);
    });
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *, int)>(originalTryNext)(app, resultCode);
}

void CsvDownloadedHook(Object *app) {
    Part("OnCsvDownloaded", [&] {
        if (RemainingCsv.Read<int32_t>(app) == 1) ReloadGame();
    });
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *)>(originalCsvDownloaded)(app);
}

void DisconnectHook(Object *handler, Object *message) {
    Part("the disconnect handler", [&] {
        int reason = DisconnectReason.Read<int32_t>(message);
        if (reason != 5 || ServerIndex.Read<int32_t>(nullptr) != 0) OnServerConnectionLost(100 + reason);
    });
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *, Object *)>(originalDisconnect)(handler, message);
}

void RestartHook(Object *handler, Object *message) {
    Part("the restart handler", [] { ReloadGame(); });
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *, Object *)>(originalRestart)(handler, message);
}

void FullPlayerHook(Object *handler, Object *message) {
    Part("the full player update handler", [] {
        Object *app = App();
        if (app && !LocalPlayer.Read<Object *>(app)) OnPlayerLoggedIn();
    });
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *, Object *)>(originalFullPlayer)(handler, message);
}

void StatusHook(Object *handler, Object *message) {
    Part("the corporation stars status handler", [&] { OnWhiteStarSearchStatusRetrieved(message); });
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *, Object *)>(originalStatus)(handler, message);
}

// The table as the handler decodes it: decompressed when the globals say so, in the message's code page.
void CsvHook(Object *handler, Object *message) {
    Part("the table handler", [&] {
        game::ByteArray *data = CsvData.Read<game::ByteArray *>(message);
        Object *tables = DataTablesInstance.Read<Object *>(nullptr);
        Object *globals = tables ? Globals.Read<Object *>(tables) : nullptr;
        if (globals && CompressCsvUpdates.Read<uint8_t>(globals)) {
            game::ByteArray *output = nullptr;
            game::RunStatic<void>(Decompress, data, &output);
            data = output;
        }
        Object *encoding = game::RunStatic<Object *>(GetEncoding, CsvCodepage.Read<int32_t>(message));
        String *text = game::Run<String *>(GetString, encoding, data);
        SaveCSVFile(CsvName.Read<String *>(message), text);
    });
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *, Object *)>(originalCsv)(handler, message);
}

void InfoHook(Object *handler, Object *message) {
    Part("the simple info handler", [&] {
        OnSimpleInfoReceived(InfoType.Read<int32_t>(message), InfoError.Read<uint8_t>(message) != 0,
                             InfoTid.Read<String *>(message));
    });
    [[clang::musttail]] return reinterpret_cast<void (*)(Object *, Object *)>(originalInfo)(handler, message);
}

// The send gate. TcpConnection.SendMessage, IL2CPP's gate, is inlined into its callers here (66253: no call to it
// remains). Every message's bytes are made by GetSendStream (its one caller, StartSendingMessage, is itself called
// from every send path); a null from it drops the message and the client goes on to the next. The plain bytes of an
// allowed message are recorded where they are encrypted (crypto.cpp), as messages::Pack has no BinaryWriter here.
const game::ClassName TcpConnection{"Logic", "Logic", "TcpConnection"};
const game::MethodName GetSendStream{TcpConnection, "GetSendStream", 1};
void *originalGetSendStream;

game::ByteArray *SendStreamHook(Object *connection, Object *message) {
    if (!tap::MaySend(message, false)) return nullptr;
    [[clang::musttail]] return reinterpret_cast<game::ByteArray *(*)(Object *, Object *)>(originalGetSendStream)(connection,
                                                                                                             message);
}

void SocialLoginFailedThunk(Object *) { SocialLoginFailed(); }
void ConnectedThunk(Object *, int serverIndex) { Connected(serverIndex); }

}  // namespace

// A plain LogicCallbacks, for the game's defaults; the hooks, once.
game::Object *NewGameCallbacks() {
    static bool hooked = false;
    if (!hooked) {
        hooked = true;
        game::HookAddress(UpdateFromMainThread, (void *)UpdateFromMainThreadHook, &originalUpdateFromMainThread);
        game::HookAddress(AppUpdate, (void *)UpdateHook, &originalUpdate);
        game::HookAddress(TryNextServer, (void *)TryNextHook, &originalTryNext);
        game::HookAddress(OnCsvDownloaded, (void *)CsvDownloadedHook, &originalCsvDownloaded);
        game::HookAddress(HandleDisconnect, (void *)DisconnectHook, &originalDisconnect);
        game::HookAddress(HandleRestart, (void *)RestartHook, &originalRestart);
        game::HookAddress(HandleFullPlayer, (void *)FullPlayerHook, &originalFullPlayer);
        game::HookAddress(HandleStatus, (void *)StatusHook, &originalStatus);
        game::HookAddress(HandleCsv, (void *)CsvHook, &originalCsv);
        game::HookAddress(HandleInfo, (void *)InfoHook, &originalInfo);
    }
    return LogicCallbacks.Get().CreateNewObjectParameters();
}

// The front end's provider class, its log the watcher's (the hook does not go on to the game's).
game::Object *NewConsoleLog() {
    static bool hooked = false;
    if (!hooked) {
        hooked = true;
        game::HookAddress(BridgeLog, (void *)LogHook, &originalLog);
    }
    return BridgeProvider.Get().CreateNewInstance();
}

void GateSending() { game::HookAddress(GetSendStream, (void *)SendStreamHook, &originalGetSendStream); }

ConnectionDelegates NewConnectionDelegates() {
    return {game::NewDelegate("System.Action", (void *)SocialLoginFailedThunk),
            game::NewDelegate("System.Action`1<System.Int32>", (void *)ConnectedThunk)};
}

}  // namespace hades::watcher::callbacks_glue
