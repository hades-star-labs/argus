// What a session writes beside two of the messages it records (tooling/capture/SystemExport.cs and PlayerExport.cs).
//
// - A star (LogicMessageSolarSystemData), loaded the way the client loads it (Compression.Decompress, then
//   LogicSolarSystem.LoadFromFB): <base>.fb, the decompressed save data, for decoding again later, and <base>.json,
//   every sector with its planets and moons, buildings, ships with their fitted modules, Cerberus bases (data row,
//   level, HP, the player a Quantum base is assigned to, its server-made weapons) and Cerberus wave (the ships of each
//   stage). Planet and building levels are the game's zero-based upgrade level plus one, as the game shows them.
// - The player's own record (LogicMessageFullPlayerUpdate), loaded the way the client loads it
//   (LogicHumanPlayer.LoadFromFB): <base>.json, level, influence, economy, Red Star progress, every module's research
//   (level, blueprints, Dark and Light Quantum levels), ship design levels, research in progress and the linked
//   Quantum Star. Contact details and notification settings are left out.
//
// Either writes <base>.error.txt instead when the message cannot be read. Both JSON files are indented by two spaces,
// as System.Text.Json writes them with WriteIndented.
#pragma once

#include "game.hpp"
#include "service_state.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace hades::watcher::session_export {

void TryWriteSystem(const std::vector<uint8_t> &plain, const std::string &basePath);
void TryWritePlayer(const std::vector<uint8_t> &plain, const std::string &basePath);

// The descriptions themselves, for the bridge's parity check.
service::Json DescribeSystem(int64_t systemId, const std::vector<uint8_t> &saved);
service::Json DescribePlayer(hades::game::Object *player);

}  // namespace hades::watcher::session_export
