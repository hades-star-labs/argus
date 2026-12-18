// A Miner as the game holds it, read for the home view and the mining job: whether it is at work, its program, and a
// line a player would read.
#pragma once

#include <string>
#include <vector>

#include "game_objects.hpp"

namespace hades::pilot::objects {

// Mining, or on its way somewhere, so still working through its program.
bool MinerBusy(game::Object *miner);
// A Miner as a player would read it: where it is, what it is doing (mining a hex, on its way to one or to a planet,
// or waiting for orders), the hydrogen aboard against its hold, and its program.
std::string DescribeMiner(game::Object *system, game::Object *miner);
// The hex numbers of the Miner's program.
std::vector<int> ProgramHexes(game::Object *miner);

}  // namespace hades::pilot::objects
