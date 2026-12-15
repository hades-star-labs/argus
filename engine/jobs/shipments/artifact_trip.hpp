// Trips that take artifacts to the account's research station in its home star, planned as routes a ShipmentRun flies
// (watcher/ArtifactTrip.cs). A transport docked at the station hands each artifact it carries to a free research slot
// by itself (LogicCapitalShip.DeliverArtifacts), so every trip ends with the transport docked there:
// - an idle transport carrying an artifact, docked anywhere else, flies to the station;
// - with fromHolders, an idle empty transport flies to an artifact waiting on one of the account's holders of
//   shipments, loads it and flies on to the station.
// Trips take only as many artifacts as the station has slots free for, after the artifacts already aboard transports
// docked there or bound there. The strategic artifact is never taken, and a transport carrying it never flies to the
// station. With whenFull and no slot free, one artifact on a holder is picked up all the same, and its transport waits
// at the station until a slot frees.
//
// An artifact on a planet, or on one of its moons, stops the planet making shipments, and the planet's shipment timer
// then skips its roll of the star's counter, so the scan job plans again whenever the artifacts on holders change.
// Legs go round unexplored hexes by way of other holders, and only holders: the allow list admits no other stop but
// the station, and that only for a transport carrying an artifact (tap.cpp).
#pragma once

#include "game.hpp"
#include "rules.hpp"
#include "shipment_plan.hpp"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hades::watcher::artifact_trip {

game::Object *Station(game::Object *system, int64_t playerId);
// Research slots holding no artifact (LogicResearchComponent.HasFreeSlot); 0 without a station.
int FreeSlots(game::Object *station);
// The artifacts waiting on the account's own holders of shipments, as (holder, artifact).
std::vector<std::pair<game::Ref, game::Ref>> OnHolders(game::Object *system, int64_t playerId);
game::Refs Transports(game::Object *system, int64_t playerId);
bool IsHolder(game::Object *item, int64_t playerId);
// The hold a transport would have for an artifact: as fitted, or in the player's saved Shipments loadout when larger.
int BestHold(game::Object *ship, game::Object *player);
// An artifact other than the strategic one waits on a holder with a research slot free for it, and a transport not
// carrying the strategic artifact has a hold that takes it, as fitted or in the saved Shipments loadout.
bool OneCanBeTaken(game::Object *system, game::Object *player);
bool Idle(game::Object *ship);
// Slots the station has free for trips: free slots less the artifacts aboard transports docked there or bound there.
int SlotsForTrips(game::Object *system, int64_t playerId);
// The hold a transport would have in a loadout.
int HoldIn(game::Object *ship, game::Object *design, game::Object *player);
// For artifacts no idle empty transport's hold takes as fitted: a transport free to change with the saved Shipments
// loadout, as (ship, design); none, also while the research station has no slot for a trip.
std::optional<std::pair<game::Ref, game::Ref>> BiggerHold(game::Object *system, game::Object *player);
// Level 1 artifacts waiting on the account's holders, gathered onto the block ship and never taken to the research
// station; no route when nothing waits or fits.
shipment_plan::Result Gather(game::Object *system, game::Object *player);
// Why trips cannot take every artifact waiting on the account's holders where it goes; none when they can.
std::optional<std::string> WhyNotAllTaken(game::Object *system, game::Object *player);
shipment_plan::Result Plan(game::Object *system, int64_t playerId, bool fromHolders, bool whenFull);

}  // namespace hades::watcher::artifact_trip
