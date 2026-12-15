// The cheapest shipment run in hydrogen for the account's transports in its home star, worked out exactly
// (watcher/ShipmentPlan.cs). Credits do not depend on the route (a delivery pays the shipment's ShipmentReward wherever
// it came from), while every leg flown costs hydrogen in proportion to its length, so the plan that spends the least
// hydrogen is the most efficient one. The rules the plan keeps, the drone's staging and the search are described in
// shipment_plan.cpp.
#pragma once

#include "game.hpp"
#include "game_objects.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace hades::watcher::shipment_plan {

constexpr int MaxShipments = 16;
constexpr int64_t MemoryLimit = 3LL << 30;
constexpr int64_t Unreachable = std::numeric_limits<int64_t>::max() / 4;

// The search gave up: past its deadline, cancelled, or at the memory limit (.NET's OperationCanceledException).
struct Canceled : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// A shipment the run moves: its id, where it waits (a node index) or the transport carrying it, where it goes, the
// slots it takes and what it pays. One put in the drone's reach (OnlyAtDestination) is never left anywhere else for a
// later run, which would split its group.
struct Shipment {
    int Uid, Origin, CarriedBy, Destination, Slots, Reward;
    bool OnlyAtDestination = false;
};

// One stop: the holder (a node), the shipments unloaded there for a later run, and those loaded there.
struct Stop {
    int Node = 0;
    std::vector<int> Unload;
    std::vector<int> Load;
};

struct Route {
    int TransportId = 0;
    std::vector<Stop> Stops;
    int64_t FuelFP3 = 0;
};

struct Result {
    game::Refs Nodes;
    std::vector<Shipment> Shipments;
    std::vector<Route> Routes;
    int64_t FuelFP3 = 0;
    int64_t LaterFuelFP3 = 0;
    int Delivered = 0;
    int Staged = 0;
    int DroneStaged = 0;
    int DroneRegrouped = 0;
    std::vector<int> DroneStagedUids;  // in the order added, each once
    int Credits = 0;
    int LeftForLater = 0;
    std::string Note;
};

// How shipments for the Shipment Drone are laid out in its reach (see DroneGroups in shipment_plan.cpp).
enum class DroneLayout { Spread, Grouped, Regrouped };

// The Shipment Drone's part in a run: the holders in its reach, whether to stage shipments there for it, how, the
// drone's hold, and the most of the reach's own shipments one run moves into groups.
struct DroneStaging {
    std::set<int> Reach;
    bool Stage = false;
    DroneLayout Layout = DroneLayout::Grouped;
    int Hold = std::numeric_limits<int>::max();
    int MaxMoves = 4;
};

// Transports a run may not use: the scan job's brake has the strategic artifact's (ArtifactBrake).
namespace reserved {
void Add(int shipId);
void Remove(int shipId);
bool Contains(int shipId);
int Count();
std::vector<int> All();
}  // namespace reserved

// The Rush module's hydrogen discount in percent for the ship's legs, in a home star; 0 without it.
int RushDiscount(game::Object *system, game::Object *ship);

// Distances between the nodes' docks and the first stop of the cheapest way between any two (next, -1 for none), as
// n by n tables, row first.
struct Paths {
    int Count = 0;
    std::vector<int64_t> Distance;
    std::vector<int> Next;
    int64_t D(int a, int b) const { return Distance[(size_t)a * Count + b]; }
    int N(int a, int b) const { return Next[(size_t)a * Count + b]; }
};
Paths FindPaths(game::Object *system, const game::Refs &nodes, const std::function<bool(int)> &through);

bool CarriesArtifact(game::Object *ship);

// The reason to fly (first), or none with the reason not to (second).
std::pair<std::optional<std::string>, std::optional<std::string>> Readiness(game::Object *system, int64_t playerId,
                                                                           const DroneStaging *drone = nullptr);

// maxShipments caps the run; past the deadline, or once cancel is set, the search gives up (Canceled).
Result Plan(game::Object *system, int64_t playerId, int maxShipments = MaxShipments,
            std::optional<std::chrono::system_clock::time_point> deadline = std::nullopt,
            const DroneStaging *drone = nullptr, const std::atomic<int> *cancel = nullptr);

}  // namespace hades::watcher::shipment_plan

namespace hades::watcher::shipment_drone {
// Work for the Shipment Drone: an ordinary shipment held in its reach and bound elsewhere in it.
bool IsWork(game::Object *holder, game::Object *job, const std::set<int> &reach);
}  // namespace hades::watcher::shipment_drone
