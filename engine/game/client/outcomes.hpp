// What became of every command the watcher sends, and what the game tells the player (tooling/watcher/Outcomes.cs).
// The client never runs its own commands at once: it sends them and runs each at the tick the server schedules it for,
// where the game checks it again and skips it silently when it no longer holds (LogicCommandManager.ExecuteCommand).
// So for each command sent (Sent, from the allow list):
// - at its tick, the log says whether the game ran it or skipped it, with the game's reason when it gives one;
// - one the server has not scheduled within ScheduleWait is a problem.
// Notices the star sends the player (LogicSolarSystem.SendSolarSystemNotification: a Miner needing orders, storage
// full) are logged as they come. Problems go to the log with "PROBLEM:" in front: only trouble talking to the server or
// the client library (a command the server did not schedule or skipped, the server ending a login, its error notices,
// the client library's errors and exceptions; the user's rule). The watcher's own errors carry "LOCAL:" instead: a
// command the client refuses or will not send because the watcher built it wrong, an effect its checks did not see, a
// plan out of date or over its time, a late window, a stalled process.
#pragma once

#include "game.hpp"

#include <string>

namespace hades::watcher::outcomes {

namespace game = hades::game;

// Hooks the game's command execution and notices. Once per process, before the client connects.
void Install();
// A command the allow list let through.
void Sent(game::Object *command);
// From the watcher's loop: commands the server has not scheduled in time.
void Check();
// A new connection: what was pending on the last one is dropped.
void Reset();
// A text id as the game shows it, with the id.
std::string Text(const std::string &tid);
// A command's class without "Logic", and its type: "CommandFleetDepartNow (type 12)".
std::string Describe(game::Object *command);

}  // namespace hades::watcher::outcomes
