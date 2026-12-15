// The home star through the time nobody was logged in, as the game itself works it out at the next login
// (watcher/FastForwardTimeline.cs). The server keeps an empty star still; the client fast-forwards the save it is sent
// over the seconds since (LogicSolarSystem.FastForwardSystem), in steps that each end at the next thing due in the
// star: a holder's shipment, an asteroid field's regrowth, research or a scan finishing (GetMaxFastForwardTime). Hooks
// on the game's methods write the star down after each step, at the time that step reaches: the save's time (the
// arrival less the seconds fast-forwarded) plus the seconds fast-forwarded so far. At most one step is kept per five
// minutes, and always the save itself and the arrival, so a long absence stays small.
//
// Two sources, the same hooks:
// - live: the client's own fast-forward of the local player's home star as the service logs in (ExpectLive), so the
//   states are the game's by definition;
// - a recorded session (Offline, then Written): its visits rebuilt on the tables the session names, the caller
//   dropping a visit's states when the client's checksums differ from the rebuild's.
//
// Each fast-forward is written to <session>/fastforward-<star id>-<arrival, Unix seconds>.json.gz: {star, saved and
// arrived (Unix ms), seconds, steps, sectors (each hex's axial cell and centre, as the replay gives them), states: [{at
// (Unix ms), home (home_view::State, without the player, whose economy the star does not hold)}]}. The metrics backfill
// (tooling/dev/metrics/backfill.py) charts them as filled in.
#pragma once

#include "utc.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace hades::watcher::fast_forward {

void Install();

// The live client's next fast-forward of its player's home star goes to this session folder; none stops it. The
// player is asked as the fast-forward begins.
void ExpectLive(std::optional<std::string> sessionFolder, std::function<std::optional<int64_t>()> localPlayer);

// A rebuild's visits still to fast-forward on this thread, each with the folder to write to, when the client arrived
// and its index among the session's visits; Written then gives the file written for each such visit and stops it.
struct OfflineVisit {
    std::string folder;
    utc::Time arrived;
    int visit;
};
void Offline(std::vector<OfflineVisit> visits);
std::map<int, std::string> Written();

// A recorded session's visits to a star rebuilt (rebuild.cpp) and their time away written down; the files kept, those
// of visits whose client checksums all matched the rebuild or that had none to compare.
// With `files`, the rebuild also writes each visit's rebuild- and replay- files (rebuild::Run's `write`).
std::vector<std::string> Write(const std::string &sessionFolder, int64_t starId, bool files = false);

}  // namespace hades::watcher::fast_forward
