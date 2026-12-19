// One star's visits rebuilt from a recorded session, as far as the `fastforward` mode needs them (ReadVisits and Run):
// each visit's snapshot set up as the client sets it up, the time away fast-forwarded on the way (where
// fast_forward.cpp's hook writes it down), then every command the server confirmed for the star run at its subtick up
// to the visit's last checkpoint, with the client's checksums compared at their ticks. Asked to (Run's `write`, the
// `fastforward` mode), it writes capture's rebuild- and replay- files for each visit; capture's shipments- and home-
// files are not ported (the service writes home- itself).
#pragma once

#include "game.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace hades::pilot::rebuild {

namespace game = hades::game;

// A message's plain bytes (a ushort type, then the game's own Package output) read back into the game's message, or
// null for a type the game does not make.
game::Object *Unpack(const std::vector<uint8_t> &plain);

// One stay of the client in the star: the snapshot it got on arriving, and what it received until it left.
struct Visit {
    game::Object *Snapshot = nullptr;
    std::vector<std::pair<int, game::Object *>> Commands;  // subtick, command
    std::map<int, int> ClientChecksums;                    // subtick, checksum
    int LastCheckpoint = 0;
    // When the client arrived, in seconds of the session.
    double ArrivalSeconds = 0;
    bool Present = false;
    // Messages of the visit the recording lost: listed but not decrypted, missing or cut short (a recording is best
    // effort). A rebuild with gaps may differ from the client's for want of them.
    int Gaps = 0;
};

// Each visit to the star in a session, in order, and the local player's id. The game objects are held by the session
// reader for the life of the process (a GC handle each), as the mode runs once.
std::pair<std::vector<Visit>, int64_t> ReadVisits(const std::string &sessionFolder, int64_t starId);

// When a session began, in seconds since 1970: its folder is session-<yyyyMMdd>-<HHmmss>-<n> in UTC; 0 for a folder
// named otherwise.
double SessionStart(const std::string &sessionFolder);

// Called once a visit's star is set up and after each tick of it: the star, the visit's number (from 1) and the time
// in seconds of the session (the visit's arrival plus the ticks run).
using Step = std::function<void(game::Object *system, size_t visit, double sessionSeconds)>;

// Rebuilds each visit; for each in order, whether the client's checksums all matched the rebuild: none when none fell
// inside the rebuilt ticks, such as a session whose client sent none. With `write`, each visit also writes capture's
// rebuild-<star><suffix>.json and replay-<star><suffix>.json into the session folder (the suffix empty for a single
// visit, else -1, -2 and so on), as `capture.sh rebuild` does for sessions it can read.
// After the recorded ticks, a visit may be played on for Seconds more with no new orders, OnTick called after each
// tick as Step is: a look ahead at what the star does by itself. The files `write` writes hold only the recorded ticks.
struct Ahead {
    double Seconds = 0;
    Step OnTick;
};

std::vector<std::optional<bool>> Run(const std::string &sessionFolder, int64_t starId, const Step &step = {},
                                     bool write = false, const Ahead &ahead = {});

// The star of the session's first snapshot, or 0.
// The star of a session's last snapshot, such as the White Star a watch opened after the home star; 0 for none.
int64_t LastStar(const std::string &sessionFolder);
int64_t FirstStar(const std::string &sessionFolder);

// A ship as the rebuild saw it on the last tick it was in the star.
struct LastSeen {
    int Hull = 0;
    bool Jumping = false;               // JumpStatus set, or PendingJump
    bool DestroyedPendingJump = false;  // destroyed, and jumping home as the game sends some destroyed ships
    bool Drone = false;
    int DroneLifetimeTicks = 0;
};

// How a ship that is gone from the star left it: "destroyed" (its hull at 0 or the game's DestroyedPendingJump),
// "jumped" (a jump under way), "expired" (a drone at the end of its lifetime), and otherwise "destroyed", as the last
// hit and the removal fall in one tick, after the ship was last seen.
std::string HowLost(const LastSeen &seen);
// A ship as it is now, for HowLost should it be gone on a later tick.
LastSeen See(game::Object *ship);
// A ship's kind and level, as the rebuild names it: "Battleship 7".
std::string Label(game::Object *ship);

// The recording account's corporation, from the player file the recording kept at login (<n>-player.json); none
// without one.
std::optional<int64_t> OurAlliance(const std::string &sessionFolder);

}  // namespace hades::pilot::rebuild
