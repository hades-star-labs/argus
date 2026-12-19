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

private:
    struct Seen;
    std::map<int, std::shared_ptr<Seen>> alive_;
    std::map<std::string, std::map<std::string, int>> tally_;
};

// A loss as a log line, without names: "theirs lost Battleship 7 (jumped out), last hit by ours".
std::string Describe(const Loss &loss);

qs_watch::Ended Watch(const std::string &state, const std::string &outFolder, int number, utc::Time until,
                      Callbacks &callbacks);

}  // namespace hades::pilot::ws_watch
