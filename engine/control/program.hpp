// The watcher's modes (tooling/watcher/Program.cs). A headless game client: the game's own ClientApplication
// (client_lib) and Logic, driven without Unity, with the allow list (tap.hpp) limiting what it may send.
//   watcher link --state <folder> --code <link code>
//   watcher run --state <folder> --out <folder> [--star <star id>]
// "run" logs in as the account in <state>/login.info, opens the corporation's Quantum Star (or --star) and records
// the connection both ways, decrypted, in a session folder under --out, in the capture tool's format, so rebuild,
// decode and the viewer read it like a proxy recording. When the server ends a connection (it ends every login 6 hours
// in) the watcher logs in again, in a new session folder.
// "link" writes <state>/login.info from a Link Device code the game shows on the account to watch. It links from a
// spare account of its own, made on the first link and kept in <state>/spare.
// <state>/csv holds the data tables the client runs on; the server replaces any that differ from its own at login.
// A reason not to connect again (the account in use on another device, refused or banned, a game update) is written to
// <state>/stopped, and while that file exists "run" waits without connecting.
// The other modes of the C# watcher (scan, mine, home, serve, fastforward) come with their own parts of the port.
#pragma once

#include "game.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace hades::watcher::program {

// onServerConnectionLost's reason for a failed social login; the game's own codes are listed in Describe.
inline constexpr int SocialLoginFailed = -3;


// ClientApplication.ConnectToGameServer, with this program's code in place of the game's two callbacks, which the
// client calls on its connection thread. One connection at a time: EndConnection drops them.
void ConnectToGameServer(hades::game::Object *app, std::function<void()> onSocialLoginFailed,
                         std::function<void(int)> onConnected);
void EndConnection();

// A reason connecting again would not help, or would take the account from whoever is playing it.
bool IsFinal(std::optional<int> reason);
// Maintenance, as a login result or a disconnect reason (100 plus 7).
bool IsMaintenance(std::optional<int> reason);
// Login result codes (LogicMessageLoginResult.ResultCodes), 100 plus a LogicMessageDisconnectForReason reason, and
// network failures, as the game's connection dialog reads them.
std::string Describe(std::optional<int> reason);

}  // namespace hades::watcher::program
