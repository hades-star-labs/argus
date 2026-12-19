// A watch-only visit to the corporation's White Star: logged in with no command allowed, the White Star opened and its
// messages recorded until the time is up.
#pragma once

#include "callbacks.hpp"
#include "qs_watch.hpp"
#include "utc.hpp"

#include <string>

namespace hades::pilot::ws_watch {

// The first White Star the corporation's status names (Callbacks::WhiteStarIds) is opened; with none, the login waits
// for one until the time is up. How it ended, as a Quantum Star watch's (flareOver and timers unused).
qs_watch::Ended Watch(const std::string &state, const std::string &outFolder, int number, utc::Time until,
                      Callbacks &callbacks);

}  // namespace hades::pilot::ws_watch
