// A watch-only visit to the corporation's White Star: logged in with no command allowed, the White Star opened and its
// messages recorded until the time is up.
#pragma once

#include "callbacks.hpp"
#include "qs_watch.hpp"
#include "utc.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

namespace hades::pilot::ws_watch {

// The first White Star the corporation's status names (Callbacks::WhiteStarIds) is opened; with none, the login waits
// for one until the time is up. How it ended, as a Quantum Star watch's (flareOver and timers unused).
// A ship gone from the star: its label, its owner's side ("ours", "theirs", "Cerberus" or "unknown"), how it left
// (rebuild::HowLost: destroyed, jumped or expired) and the side of the player who hit it last, if any.
struct Loss {
    std::string Ship;
    std::string Side;
    std::string How;
    std::optional<std::string> HitBy;
};

// The star's ships followed from one look to the next: each one gone since is a Loss. Sides are told by each owner's
// corporation against ourAlliance (the account's).
class LossWatch {
public:
    std::vector<Loss> Look(game::Object *system, std::optional<int64_t> ourAlliance);
    // The losses so far by side and kind, as a line: "ours: 1 destroyed; theirs: 2 jumped, 1 expired".
    std::string Tally() const;
    // The ships in the star at the last look, by side.
    std::map<std::string, int> Present() const;

private:
    struct Seen;
    std::map<int, std::shared_ptr<Seen>> alive_;
    std::map<std::string, std::map<std::string, int>> tally_;
};

// A recorded White Star visit rebuilt, then played on `minutes` past its recording with no new orders: what the star
// does by itself. Writes each loss in the recording and ahead, with its time from the recording's start, the ships by
// side every 10 minutes ahead when they have changed, and the tallies. Returns false when the rebuild's checksums did
// not all match.
bool LookAhead(const std::string &sessionFolder, int64_t starId, double minutes, std::ostream &out);

// A loss as a log line, without names: "theirs lost Battleship 7 (jumped out), last hit by ours".
std::string Describe(const Loss &loss);

qs_watch::Ended Watch(const std::string &state, const std::string &outFolder, int number, utc::Time until,
                      Callbacks &callbacks);

}  // namespace hades::pilot::ws_watch
