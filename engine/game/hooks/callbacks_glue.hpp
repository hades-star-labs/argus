// How the game reaches Callbacks (callbacks.hpp): an object of a class of the watcher's own deriving from
// Logic.LogicCallbacks, in LogicCallbacks.Instance, and one deriving from client_lib.ClientLog.ClientLogProvider, in
// ClientLog.m_provider. Each build of the game needs its own way to make a class (callbacks_bnm.cpp through BNM on
// IL2CPP, watcher-aot/callbacks_aot.cpp through the layer's NewDerived on NativeAOT); both pass the game's calls to
// the functions here, which hand them to the active Callbacks (callbacks.cpp).
#pragma once

#include "game.hpp"

namespace hades::watcher::callbacks_glue {

namespace game = hades::game;

// Made once, by the build's own code.
game::Object *NewGameCallbacks();
game::Object *NewConsoleLog();

// The game's calls, as LogicCallbacks declares them (the parameters the watcher has no use for left out).
void OnServerConnectionLost(int reason);
void ReloadGame();
void OnPlayerLoggedIn();
void OnSolarSystemDataReceived(game::Object *system);
void OnWhiteStarSearchStatusRetrieved(game::Object *message);
void SaveCSVFile(game::String *fileName, game::String *data);
void OnSimpleInfoReceived(int type, bool error, game::String *tid);
void OnCommandFailed(game::String *tid);
void OnShipJumpFailed(int failCode);
void DebugLogMessage(game::String *message);
void DebugError(game::String *message);
// ClientLogProvider.log.
void ClientLog(game::String *message);

// The allow list's gate (tap.hpp): hooks the one method every outgoing message passes through in this build, which
// sends a message only when tap::MaySend allows it. Once; tap::Install calls it.
void GateSending();

// ClientApplication.ConnectToGameServer's two delegates, made by the build's own code: a System.Action calling
// SocialLoginFailed and a System.Action`1<System.Int32> calling Connected, both of program.cpp.
struct ConnectionDelegates {
    game::Object *socialLoginFailed;
    game::Object *connected;
};
ConnectionDelegates NewConnectionDelegates();
void SocialLoginFailed();
void Connected(int serverIndex);

}  // namespace hades::watcher::callbacks_glue
