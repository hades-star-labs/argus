#include "shipment_plan.hpp"

#include "dotnet_collections.hpp"
#include "game_names.hpp"
#include "rules.hpp"
#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <numeric>
#include <tuple>

// The ships a plan leaves alone, the paths between holders, and whether a run is ready (shipment_plan.hpp).
namespace hades::pilot::shipment_plan {

namespace {

using namespace objects;
using game::Object;

const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::ClassName LogicModuleData{"Logic", "Logic", "LogicModuleData"};
const game::FieldName RushYSSpeedIncr{LogicModuleData, "RushYSSpeedIncr"};
const game::FieldName RushYSHydroDc{LogicModuleData, "RushYSHydroDc"};

game::Refs Ships(Object *system) { return SortedValues(SortedShips.Read<Object *>(system)); }

game::Refs Jobs(Object *holder) {
    auto *jobs = TradeJobs(holder);
    if (!jobs) throw std::invalid_argument("a holder has no list of shipments");
    return game::Refs(jobs->items->m_Items, jobs->items->m_Items + jobs->size);
}

game::Refs Carried(Object *ship) {
    auto *jobs = CarriedJobs(ship);
    return game::Refs(jobs->items->m_Items, jobs->items->m_Items + jobs->size);
}

game::Refs Holders(Object *system, int64_t playerId) {
    game::Refs holders;
    for (Object *item : StaticObjects(system)) {
        if (Owner(item) == playerId && SupportsShipments(item) && !IsAsteroidField(item)) holders.push_back(item);
    }
    return holders;
}

bool Movable(Object *system, int64_t playerId, Object *job) {
    int64_t restrict = RestrictPickup(job);
    return Artifact(job) == nullptr && !IsRelic(job) && (restrict == 0 || restrict == playerId) &&
           StaticObject(system, Destination(job)) != nullptr;
}

std::mutex reservedLock;
std::set<int> reservedShips;

}  // namespace

namespace reserved {
void Add(int shipId) {
    ::hades::game::LockGuard hold(reservedLock);
    reservedShips.insert(shipId);
}
void Remove(int shipId) {
    ::hades::game::LockGuard hold(reservedLock);
    reservedShips.erase(shipId);
}
bool Contains(int shipId) {
    ::hades::game::LockGuard hold(reservedLock);
    return reservedShips.count(shipId) > 0;
}
int Count() {
    ::hades::game::LockGuard hold(reservedLock);
    return (int)reservedShips.size();
}
std::vector<int> All() {
    ::hades::game::LockGuard hold(reservedLock);
    return std::vector<int>(reservedShips.begin(), reservedShips.end());
}
}  // namespace reserved

int RushDiscount(Object *system, Object *ship) {
    Object *rush = nullptr;
    for (Object *module : SlotModules(ship)) {
        if (module && RushYSSpeedIncr.Read<int>(ModuleData(module)) > 0) {
            rush = module;
            break;
        }
    }
    if (!IsYellowStar(system) || !rush) return 0;
    auto *discounts = RushYSHydroDc.Read<game::List<int> *>(ModuleData(rush));
    int level = ModuleLevel(rush);
    if (!discounts) throw std::invalid_argument("a Rush module has no hydrogen discounts");
    if (level < 0 || level >= discounts->size)
        throw std::out_of_range("a Rush module's level has no hydrogen discount");
    return discounts->items->m_Items[level];
}

// A leg's distance is the one flown on the route the game's client gives it (lane_route::AcceleratedPath): through the
// active warp lanes when they make it shorter, the jump between linked hubs free, and straight otherwise. A straight
// leg may not cross a hex no one has explored, so such a trip goes by way of other nodes, only those through allows.
Paths FindPaths(Object *system, const game::Refs &nodes, const std::function<bool(int)> &through) {
    int n = (int)nodes.size();
    Paths paths;
    paths.Count = n;
    paths.Distance.assign((size_t)n * n, 0);
    paths.Next.assign((size_t)n * n, 0);
    std::vector<Vector2> docks;
    for (Object *item : nodes) docks.push_back(DockPosition(item));
    auto at = [n](int a, int b) { return (size_t)a * n + b; };
    for (int a = 0; a < n; a++) {
        for (int b = 0; b < n; b++) {
            std::optional<game::Refs> lanes;
            if (a != b) lanes = lane_route::AcceleratedPath(system, nodes[a], nodes[b]);
            bool allowed = a == b || lanes || !PassesThroughEmptySector(system, docks[a], docks[b]);
            paths.Distance[at(a, b)] = a == b     ? 0
                                       : !allowed ? Unreachable
                                       : lanes    ? lane_route::Distance(docks[a], *lanes)
                                                  : Distance(docks[a], docks[b]);
            paths.Next[at(a, b)] = allowed ? b : -1;
        }
    }
    for (int k = 0; k < n; k++) {
        if (!through(k)) continue;
        for (int a = 0; a < n; a++) {
            for (int b = 0; b < n; b++) {
                if (paths.Distance[at(a, k)] + paths.Distance[at(k, b)] < paths.Distance[at(a, b)]) {
                    paths.Distance[at(a, b)] = paths.Distance[at(a, k)] + paths.Distance[at(k, b)];
                    paths.Next[at(a, b)] = paths.Next[at(a, k)];
                }
            }
        }
    }
    return paths;
}

bool CarriesArtifact(Object *ship) {
    for (Object *job : Carried(ship)) {
        if (IsArtifactButNotRelic(job) && !strategic_artifact::Is(job)) return true;
    }
    return false;
}

std::pair<std::optional<std::string>, std::optional<std::string>> Readiness(Object *system, int64_t playerId,
                                                                            const DroneStaging *drone) {
    game::Refs holders = Holders(system, playerId);
    int waiting = 0;
    for (Object *holder : holders) {
        for (Object *job : Jobs(holder)) {
            if (Movable(system, playerId, job) && !(drone && shipment_drone::IsWork(holder, job, drone->Reach))) {
                waiting += SlotsUsed(job);
            }
        }
    }
    int hold = 0;
    int withArtifacts = 0;
    for (Object *ship : Ships(system)) {
        if (Owner(ship) != playerId || IsDrone(ship) || ForWhiteStarOnly(system, ship)) continue;
        int total = TradeCapacity(ship).second;
        if (total > 0 && CarriesArtifact(ship)) {
            withArtifacts++;
            continue;
        }
        int strategic = 0;
        for (Object *job : Carried(ship)) {
            if (strategic_artifact::Is(job)) strategic += SlotsUsed(job);
        }
        hold = std::max(hold, total - strategic);
    }
    if (hold == 0 && withArtifacts > 0) {
        return {std::nullopt,
                "every transport carries an artifact for the research station (" + std::to_string(withArtifacts) + ")"};
    }
    int full = 0;
    for (Object *holder : holders) {
        if (objects::MaxShipments(holder) > 0 && ShipmentSlotsUsed(holder) >= objects::MaxShipments(holder)) full++;
    }
    if (full > 0) return {std::to_string(full) + " holder" + (full == 1 ? " is" : "s are") + " full", std::nullopt};
    if (hold > 0 && waiting >= hold) {
        return {std::to_string(waiting) + " slots of shipments wait, a full hold of " + std::to_string(hold),
                std::nullopt};
    }
    return {std::nullopt, std::to_string(waiting) + " slot" + (waiting == 1 ? "" : "s") +
                              " of shipments wait, under a hold of " + std::to_string(hold) +
                              ", and no holder is full"};
}

}  // namespace hades::pilot::shipment_plan
