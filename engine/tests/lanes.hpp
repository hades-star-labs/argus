// Warp lanes for tests (tooling/watcher-tests/LaneTests.cs): no recorded star had a lane at first, so Hub makes one hub
// as the game's purchase does (LogicBuySpaceBuildingCommand, a WarpLaneHub building), finished, and Build links a pair
// with the game's own command.
#pragma once

#include "fixture.hpp"

#include <utility>

namespace hades::test {

// LogicDataTables.Globals.WarpLaneActivationTimeHrs, in seconds.
int LaneActiveSeconds();
// The star's sector for a hex number.
game::Object *SectorOfHex(game::Object *system, int hex);
// One of the player's hubs in the hex, built and never linked.
game::Object *Hub(game::Object *system, int64_t playerId, int hex);
// The account's lane between the two hexes, linked and active.
std::pair<game::Ref, game::Ref> Build(const Login &login, int fromHex, int toHex);
struct LaneStar {
    Login login;
    game::Ref hub, other;
};
// The mining visit's star with the lane between hexes 1 (the centre) and 2.
LaneStar Lane();
// The lane's activation run out, as the server's catch-up runs it for each hub (LogicWarpLaneComponent.FastForwardTime).
void Lapse(game::Object *system, game::Object *hub, game::Object *other);
// A new LogicCommandLinkWarpGateHubs between the two hubs.
game::Object *NewLink(game::Object *hub, game::Object *other);

}  // namespace hades::test
