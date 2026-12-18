// The service's Quantum Star watch: a watch-only login that opens the corporation's Quantum Star and stays, writing the
// star's document (qs_view) to <out>/live/qs.json every minute and keeping a running copy of the star's log per
// flare-up in <out>/qs/, since the game keeps only the last 400 entries.
#pragma once

#include "callbacks.hpp"
#include "service_state.hpp"
#include "utc.hpp"

#include <optional>
#include <string>

namespace hades::pilot::qs_watch {

struct Ended {
    // The reason the connection was lost, if it was.
    std::optional<int> lost;
    // The client restarted for the server's data tables: connect again at once.
    bool reload = false;
    // A flare-up was seen under way and has ended.
    bool flareOver = false;
    // The star's timers at the last document written, and when: ticksToReveal and ticksToConceal.
    std::optional<std::pair<int, int>> timers;
    std::optional<utc::Time> timersAt;
};

// With `peek`, the login leaves as soon as it has written one document: a read of the flare-up's timers.
Ended Watch(const std::string &state, const std::string &outFolder, int number, utc::Time until, Callbacks &callbacks,
            bool peek = false);

// The register of every player the watch has seen (qs/players.json), by id: name, every name seen, first and last
// seen (Unix s), and the Red Star level when known (rsLevel, last read at rsLevelAt, that value since rsLevelSince).
// players are the document's ({id, name, rsLevel}); a level of 0 (unknown) keeps the one known.
service::Json MergePlayers(const service::Json &kept, const service::Json &players, int64_t now);

// The running copy of a flare-up's log: the entries of `log` (qs_view's) not already in `kept`, added in order. An
// entry of `log` is a reading of a kept one when its type, players, object and data are the same and its time is the
// same or a second away: read again after a reload, the game gives some entries a second later. Each kept entry
// stands for one entry of a read and takes that read's time, so two alike entries in one read stay two.
service::Json MergeLog(const service::Json &kept, const service::Json &log);

// The flare-up a document belongs to, as the UTC hour nearest its end (yyyymmdd-hh), or none between flare-ups.
std::optional<std::string> FlareKey(const service::Json &document, utc::Time now);

}  // namespace hades::pilot::qs_watch
