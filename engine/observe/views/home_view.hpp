// What the home star viewer (viewer/home.html) shows of a player's home star beside the replay: the
// player's resources and level as the game's HUD reads them, each hex as explored, scannable or not, the buildings with
// their construction and scan timers, the planets, moons and buildings with the shipments on them, and the hydrogen
// left in each asteroid field. The pilot writes it while it is in the account's home star (home_live.cpp).
//
// The document is {"live", "updated", "source", "status", "home", "nextScan", "levers", "replay"}: whether a client is
// in the star now, when it was written (Unix milliseconds), what wrote it, recent lines of the pilot's log, this state,
// the next scan of the account's scan plan when the writer has one (scan_preview.cpp), which of the scan counter's
// levers is in use, and the replay recorder's JSON, whose clock "home.t" shares.
#pragma once

#include "game.hpp"
#include "replay.hpp"
#include "service_state.hpp"

#include <string>
#include <vector>

namespace hades::pilot::home_view {

service::Json State(game::Object *system, game::Object *player, double seconds);

// levers: such as {"speedUp": true}, for the viewer's labels; null for none. controls: what the viewer's orders may
// name (orders::Controls).
std::string Document(bool live, int64_t updatedMs, const std::string &source, const std::vector<std::string> &status,
                     game::Object *system, game::Object *player, const replay::Recorder &replay, int64_t starId,
                     const service::Json &nextScan = nullptr, const service::Json &levers = nullptr,
                     const service::Json &controls = nullptr);

}  // namespace hades::pilot::home_view
