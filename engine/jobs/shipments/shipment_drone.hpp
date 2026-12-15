// The account's Shipment Drone in its home star (watcher/ShipmentDrone.cs, the user's strategy of 17 November 2026). A
// transport with the Shipment Drone module launches a drone (LogicCommandActivateModule, as the game's module button
// sends it). The drone delivers by itself, one destination at a time, up to its hold, the shipments waiting in its
// reach: its own sector and those a warp lane links to it. Its deliveries pay the drone's bonus and Trade Burst's.
//
// The drone's work is the shipments at a holder in its reach that are bound for another holder in its reach. A launch
// waits until a holder in the reach is one shipment short of full and its planet's shipment timer fires before the
// next check, which would fill it. It launches only on spare hydrogen and when the credit storage has room for the
// payout.
#pragma once

#include "game.hpp"
#include "rules.hpp"
#include "shipment_plan.hpp"

#include <chrono>
#include <utility>
#include <vector>

namespace hades::watcher::shipment_drone {

// How far ahead a check looks for a planet's firing: the jobs check about every hour.
constexpr std::chrono::seconds Horizon{70 * 60};
constexpr std::chrono::seconds LaunchWait{30};

using Pair = warp_lanes::Pair;
using Work = std::vector<std::pair<game::Ref, game::Ref>>;  // (holder, job)

game::Object *Module(game::Object *ship);
// The account's transport with a Shipment Drone module.
game::Object *Carrier(game::Object *system, int64_t playerId);
game::Object *Live(game::Object *system, int64_t playerId);
game::Object *SectorOf(game::Object *system, game::Object *item);
// The sectors a drone in this one works, as LogicTransportAutomation.IsSectorAllowed.
game::Refs Sectors(game::Object *system, game::Object *from);
// The sectors a drone launched in this one works once the lanes the watcher may link are linked, but for those left
// out (none when leftOut is null).
game::Refs SectorsLinked(game::Object *system, game::Object *from, int64_t playerId,
                                          const std::vector<Pair> *leftOut = nullptr);
// The lanes the watcher may link that a drone launched in this sector needs linked for its work.
std::vector<Pair> LinksFor(game::Object *system, int64_t playerId, game::Object *from, const Work &work);
// The holders a drone works.
game::Refs Reach(game::Object *system, int64_t playerId);
Work WorkIn(const game::Refs &reach);
game::Object *PlanetOf(game::Object *system, game::Object *holder);
int SecondsToFiring(game::Object *planet);
// A holder in the reach one shipment short of full (or fuller) whose planet fires within the horizon; null when none.
game::Object *AboutToFill(game::Object *system, const game::Refs &reach);
// The launch as the game's button sends it; an empty handle when the player lacks the drone's paired modules.
game::Handle Launch(game::Object *carrier, game::Object *target, game::Object *player);
// The carrier's way to the target as a route ShipmentRun flies; no route when there is no way.
shipment_plan::Result MoveTo(game::Object *system, int64_t playerId, game::Object *carrier, game::Object *target);
// The most a drone carries on one trip; 0 without the module.
int Hold(game::Object *system, game::Object *carrier);
int LaunchHydrogen(game::Object *system, game::Object *carrier);
// At most what the drone pays for this work: the rewards with its bonus and Trade Burst's on every delivery.
int Payout(game::Object *carrier, game::Object *player, const game::Refs &work);

}  // namespace hades::watcher::shipment_drone
