// The parts of the watcher's game rules the allow list's checks use (tap.cpp), each in a namespace named after the
// C# class it ports: capture/StrategicArtifact.cs, and watcher/WarpLanes.cs, MinerLoadout.cs, ShipmentDrone.cs,
// ArtifactTrip.cs and LaneRoute.cs. The rest of each comes with the duty that uses it.
#pragma once

#include "game_objects.hpp"

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace hades::watcher {

namespace game = hades::game;

// The strategic artifact: a Red Star level 1 artifact the user keeps aboard one of the watching account's transports
// for good, to be parked on a planet when the scan counter should roll less (capture/StrategicArtifact.cs).
namespace strategic_artifact {
bool Is(game::Object *item);
bool Aboard(game::Object *ship);
// Where it is: aboard one of the player's ships, parked on one of the player's holders of shipments (a planet or
// moon), or in a slot of the player's research station, which researches it in its turn; all null when it is in none.
struct Place {
    game::Ref ship, holder, station;
    bool Missing() const { return !ship && !holder && !station; }
};
Place Find(game::Object *system, int64_t playerId);
// The ship is docked at the player's own research station, where a free slot would take the artifact.
bool AtResearchStation(game::Object *system, game::Object *ship);
}  // namespace strategic_artifact

// The account's warp lanes (watcher/WarpLanes.cs).
namespace warp_lanes {
game::Object *Lane(game::Object *item);
// Linking these two hubs links again a lane of the player's that has lapsed: both the player's own and built, each
// still linked to the other, both lapsed.
bool IsLapsedPair(int64_t playerId, game::Object *hub, game::Object *other);
// The only two of the player's built hubs that have never been linked, the lower object ID first.
std::optional<std::pair<game::Ref, game::Ref>> FirstPair(game::Object *system, int64_t playerId);
// The watcher may link these two hubs: a lapsed lane of the player's or its first pair, either way round, that the
// game itself would link.
bool IsLinkable(game::Object *system, int64_t playerId, game::Object *hub, game::Object *other);
// The game's own check of the link (LogicCommandLinkWarpGateHubs.IsValidCommandForSolarSystem).
bool GameLinks(game::Object *system, int64_t playerId, game::Object *hub, game::Object *other);
using Pair = std::pair<game::Ref, game::Ref>;
bool IsActive(game::Object *lane);
// What the watcher may link: the player's lapsed lanes and its first pair, each once, the lower object ID first.
std::vector<Pair> Linkable(game::Object *system, int64_t playerId);
// The player's lapsed lanes, each pair once, the hub with the lower object ID first.
std::vector<Pair> Lapsed(game::Object *system, int64_t playerId);
int Cost(const std::vector<Pair> &pairs);
std::string Describe(game::Object *system, const Pair &pair);
}  // namespace warp_lanes

// The Miner's two saved loadouts (watcher/MinerLoadout.cs).
namespace miner_loadout {
inline const char *const Mining = "Mining";
inline const char *const RedStar = "Red Star";
// The player's saved loadout called `name` for the ship's type, the names compared as the game compares them
// (trimmed, in any case), or null.
game::Object *Saved(game::Object *player, game::Object *ship, const std::string &name);
// The same loadout: name, ship type, and each module in the same slot with the same quantum type.
bool Same(game::Object *one, game::Object *other);
inline const char *const OwedFile = "loadout-owed";
enum class Step { None, Wear, Restore, Forget };
// The ship holds exactly the loadout's modules, each in its slot (the game's own LogicShipDesign.MatchesShip).
bool Wears(game::Object *ship, game::Object *design);
// The game would change the ship's loadout now (LogicCommandReplaceShipModulesFromDesign.IsValidCommandForSolarSystem).
bool CanChange(game::Object *ship);
struct Choice {
    Step step;
    game::Ref design;  // null unless Wear or Restore
    std::optional<std::string> why;
};
// Before a Miner works: Wear (the Mining loadout) when it wears the Red Star loadout. Forget when a restore was owed
// and its fit is now neither loadout, since the player changed it.
Choice BeforeWork(game::Object *player, game::Object *miner, bool owed);
// After the work, for a Miner owed a restore: Restore (the Red Star loadout) while it still wears the Mining loadout;
// otherwise Forget, since the fit has changed since.
Choice AfterWork(game::Object *player, game::Object *miner, bool owed);
// The Miners (by object ID) owed the Red Star loadout, from the state folder.
std::set<int> Owed(const std::string &state);
void SetOwed(const std::string &state, int minerId, bool owed);
}  // namespace miner_loadout

// The Shipment Drone's loadouts on a transport (watcher/ShipmentDrone.cs).
namespace shipment_drone {
inline const char *const Loadout = "Shipment Drone";
inline const char *const ShipmentsLoadout = "Shipments";
}  // namespace shipment_drone

// Artifacts taken to the research station (watcher/ArtifactTrip.cs).
namespace artifact_trip {
bool IsStation(game::Object *item, int64_t playerId);
int ArtifactsAboard(game::Object *ship);
}  // namespace artifact_trip

// A move as the game's client makes it in a home star (watcher/LaneRoute.cs).
namespace lane_route {
// A move's waypoint command, its hydrogen and the hubs it passes through (none for a straight flight).
struct Move {
    game::Handle Command;
    int FuelFP3 = 0;
    std::optional<game::Refs> Path;
};
// None when the client would send no move (the destination is where the ship already is or already ends its route).
std::optional<Move> For(game::Object *ship, game::Object *destination);
// The distance flown on a path from a position: every leg but the jumps between linked hubs, which cost nothing.
int64_t Distance(objects::Vector2 from, const game::Refs &path);
// The lanes a path jumps, as "the warp lane from hex a to hex b", for the log; none for no path or no jump.
std::optional<std::string> Describe(game::Object *system, const std::optional<game::Refs> &path);
// The client's own search (Client/WarpLanePathfinding.cs, in Assembly-CSharp.dll); none for none.
std::optional<game::Refs> AcceleratedPath(game::Object *system, game::Object *start,
                                                           game::Object *end);
}  // namespace lane_route

}  // namespace hades::watcher
