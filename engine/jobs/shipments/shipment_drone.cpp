#include "shipment_drone.hpp"

#include "game_names.hpp"
#include "home_star.hpp"

#include <algorithm>
#include <deque>
#include <set>
#include <stdexcept>

namespace hades::pilot::shipment_drone {

namespace {

using namespace objects;
using game::Object;

const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::MethodName GetSectorAtPosition{LogicHexGridMap, "GetSectorAtPosition", 1};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName SortedBuildings{LogicSector, "SortedBuildings"};
const game::MethodName HasCerberus{LogicSector, "HasCerberus", 0};
const game::MethodName IsWarpLane{LogicSpaceBuilding, "IsWarpLane", 0};
const game::ClassName Pathfinding{"Logic", "Logic", "LogicWarpLanePathfinding"};
const game::MethodName NewPathfinding{Pathfinding, ".ctor", 0};
const game::MethodName FindAllAccessibleSectorsFrom{Pathfinding, "FindAllAccessibleSectorsFrom", 2};
const game::MethodName FindDirectWarpLanePath{Pathfinding, "FindDirectWarpLanePath", 3};
const game::FieldName LinkedObjectId{LogicWarpLaneComponent, "m_linkedObjectId"};
const game::FieldName AIHandler{LogicCapitalShip, "AIHandler"};
const game::ClassName DroneAIHandler{"Logic", "Logic", "LogicShipmentDroneAIHandler"};
const game::MethodName GetDockedRootPosition{LogicCapitalShip, "GetDockedRootPosition", 0};
const game::ClassName LogicMoon{"Logic", "Logic", "LogicMoon"};
const game::FieldName OrbitingPlanetId{LogicMoon, "m_orbitingPlanetId"};
const game::ClassName ShipmentGeneration{"Logic", "Logic", "LogicShipmentGenerationComponent"};
const game::MethodName SecondsForNextJobsRefresh{ShipmentGeneration, "GetNumSecondsForNextJobsRefresh", 0};
const game::ClassName ActivateModule{"Logic", "Logic", "LogicCommandActivateModule"};
const game::MethodName NewActivateModule{ActivateModule, ".ctor", 3};
const game::MethodName PairModuleLevels{ActivateModule, "GetShipmentDronePairModuleLevels", 3};
const game::MethodName ActivationFuelCost{ActivateModule, "GetActivationFuelCost", 3};
const game::FieldName ShipmentComputerLevel{ActivateModule, "m_shipmentComputerLevel"};
const game::FieldName TradeBurstLevel{ActivateModule, "m_tradeBurstLevel"};
const game::ClassName LogicModuleData{"Logic", "Logic", "LogicModuleData"};
const game::FieldName DroneDeliveryBonus{LogicModuleData, "DroneDeliveryBonus"};
const game::FieldName WaypointShipmentRewardBonus{LogicModuleData, "WaypointShipmentRewardBonus"};
const game::FieldName TradeBurstShipmentBonus{LogicModuleData, "TradeBurstShipmentBonus"};
const game::MethodName GetSpawnedShip{LogicModuleData, "GetSpawnedShip", 1};
const game::MethodName GetStarType{names::LogicSolarSystem, "GetStarType", 0};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName ShipDataList{LogicDataTables, "m_lstShipData"};
const game::FieldName ModuleDataList{LogicDataTables, "m_lstModuleData"};
const game::ClassName LogicCapitalShipData{"Logic", "Logic", "LogicCapitalShipData"};
const game::FieldName JobCapacity{LogicCapitalShipData, "_JobCapacity"};

template <typename T>
std::vector<T> Items(game::List<T> *list, const char *what) {
    if (!list) throw std::invalid_argument(std::string("no list of ") + what);
    return std::vector<T>(list->items->m_Items, list->items->m_Items + list->size);
}

// List<T>[index], which throws ArgumentOutOfRangeException out of range.
template <typename T>
T At(game::List<T> *list, int index, const char *what) {
    if (!list) throw std::invalid_argument(std::string("no list of ") + what);
    if (index < 0 || index >= list->size)
        throw std::out_of_range(std::string("no entry ") + std::to_string(index) + " in " + what);
    return list->items->m_Items[index];
}

game::Refs Holders(Object *system, int64_t playerId) {
    game::Refs holders;
    for (Object *item : StaticObjects(system)) {
        if (Owner(item) == playerId && SupportsShipments(item) && !IsAsteroidField(item)) holders.push_back(item);
    }
    return holders;
}

Object *SectorAt(Object *system, Vector2 position) {
    return game::Run<Object *>(GetSectorAtPosition, HexGrid.Read<Object *>(system), position);
}

bool Contains(const game::Refs &items, Object *item) {
    return std::find(items.begin(), items.end(), item) != items.end();
}

std::pair<int, int> PairLevels(Object *player) {
    int computer = 0, burst = 0;
    game::RunStatic<void>(PairModuleLevels, player, &computer, &burst);
    return {computer, burst};
}

}  // namespace

Object *Module(Object *ship) {
    if (!ship) return nullptr;
    for (Object *module : SlotModules(ship)) {
        if (module && DroneDeliveryBonus.Read<Object *>(ModuleData(module))) return module;
    }
    return nullptr;
}

Object *Carrier(Object *system, int64_t playerId) {
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
        if (Owner(ship) == playerId && !IsDrone(ship) && Module(ship)) return ship;
    }
    return nullptr;
}

Object *Live(Object *system, int64_t playerId) {
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
        if (Owner(ship) == playerId && IsDrone(ship) && game::IsA(AIHandler.Read<Object *>(ship), DroneAIHandler))
            return ship;
    }
    return nullptr;
}

Object *SectorOf(Object *system, Object *item) { return SectorAt(system, Position(item)); }

game::Refs Sectors(Object *system, Object *from) {
    Object *finder = Pathfinding.Get().CreateNewInstance();
    game::Run<void>(NewPathfinding, finder);
    auto *all = game::Run<game::List<Object *> *>(FindAllAccessibleSectorsFrom, finder, system, from);
    game::Refs sectors;
    for (Object *sector : Items(all, "accessible sectors")) {
        if (sector == from) {
            sectors.push_back(sector);
            continue;
        }
        if (game::Run<bool>(HasCerberus, sector)) continue;
        Object *direct = Pathfinding.Get().CreateNewInstance();
        game::Run<void>(NewPathfinding, direct);
        if (game::Run<Object *>(FindDirectWarpLanePath, direct, system, from, sector)) sectors.push_back(sector);
    }
    return sectors;
}

game::Refs SectorsLinked(Object *system, Object *from, int64_t playerId, const std::vector<Pair> *leftOut) {
    auto first = warp_lanes::FirstPair(system, playerId);
    auto ends = [&](Object *hub) {
        game::Refs found;
        Object *lane = warp_lanes::Lane(hub);
        if (Object *linked = StaticObject(system, lane ? LinkedObjectId.Read<int>(lane) : -1)) found.push_back(linked);
        if (first && (hub == first->first || hub == first->second)) {
            found.push_back(hub == first->first ? first->second : first->first);
        }
        return found;
    };
    auto counts = [&](Object *hub, Object *end) {
        if (warp_lanes::IsActive(warp_lanes::Lane(hub))) return true;
        if (!warp_lanes::IsLinkable(system, playerId, hub, end)) return false;
        if (!leftOut) return true;
        return std::none_of(leftOut->begin(), leftOut->end(), [&](const Pair &pair) {
            return (pair.first == hub && pair.second == end) || (pair.first == end && pair.second == hub);
        });
    };
    game::Refs reached{from};
    std::deque<game::Ref> queue{game::Ref(from)};
    while (!queue.empty()) {
        Object *sector = queue.front();
        queue.pop_front();
        for (Object *hub : SortedValues(SortedBuildings.Read<Object *>(sector))) {
            if (!game::Run<bool>(IsWarpLane, hub)) continue;
            for (Object *end : ends(hub)) {
                Object *to = SectorAt(system, Position(end));
                if (to && !Contains(reached, to) && counts(hub, end)) {
                    reached.push_back(to);
                    queue.push_back(to);
                }
            }
        }
    }
    game::Refs allowed;
    for (Object *sector : reached) {
        if (sector == from || !game::Run<bool>(HasCerberus, sector)) allowed.push_back(sector);
    }
    return allowed;
}

std::vector<Pair> LinksFor(Object *system, int64_t playerId, Object *from, const Work &work) {
    objects::RefSet worked;
    for (auto &[holder, job] : work) {
        for (Object *item : {holder.Get(), StaticObject(system, Destination(job))}) {
            if (!item) continue;
            if (Object *sector = SectorOf(system, item)) worked.insert(sector);
        }
    }
    game::Refs linkedList = SectorsLinked(system, from, playerId);
    objects::RefSet linked(linkedList.begin(), linkedList.end());
    std::vector<Pair> needed;
    for (const Pair &pair : warp_lanes::Linkable(system, playerId)) {
        std::vector<Pair> leftOut{pair};
        game::Refs withoutList = SectorsLinked(system, from, playerId, &leftOut);
        objects::RefSet without(withoutList.begin(), withoutList.end());
        if (std::any_of(worked.begin(), worked.end(),
                        [&](Object *sector) { return linked.count(sector) && !without.count(sector); })) {
            needed.push_back(pair);
        }
    }
    return needed;
}

game::Refs Reach(Object *system, int64_t playerId) {
    game::Refs holders = Holders(system, playerId);
    Object *drone = Live(system, playerId);
    game::Refs starts;
    if (drone) {
        starts.push_back(SectorAt(system, game::Run<Vector2>(GetDockedRootPosition, drone)));
    } else {
        for (Object *item : holders) {
            Object *sector = SectorOf(system, item);
            if (!Contains(starts, sector)) starts.push_back(sector);
        }
    }
    starts.erase(std::remove(starts.begin(), starts.end(), nullptr), starts.end());
    auto number = [](Object *sector) {
        return home_star::Number(SectorQ.Read<int>(sector), SectorR.Read<int>(sector));
    };
    std::stable_sort(starts.begin(), starts.end(), [&](Object *a, Object *b) { return number(a) < number(b); });
    game::Refs best;
    for (Object *start : starts) {
        game::Refs sectorList = drone ? Sectors(system, start) : SectorsLinked(system, start, playerId);
        objects::RefSet sectors(sectorList.begin(), sectorList.end());
        game::Refs reach;
        for (Object *item : holders) {
            if (sectors.count(SectorOf(system, item))) reach.push_back(item);
        }
        if (reach.size() > best.size()) best = reach;
    }
    return best;
}

Work WorkIn(const game::Refs &reach) {
    std::set<int> ids;
    for (Object *item : reach) ids.insert(ObjectId(item));
    Work work;
    for (Object *holder : reach) {
        for (Object *job : Items(TradeJobs(holder), "shipments")) {
            if (IsWork(holder, job, ids)) work.push_back({holder, job});
        }
    }
    return work;
}

Object *PlanetOf(Object *system, Object *holder) {
    return game::IsA(holder, LogicMoon) ? StaticObject(system, OrbitingPlanetId.Read<int>(holder)) : holder;
}

int SecondsToFiring(Object *planet) {
    if (!planet) return std::numeric_limits<int>::max();
    Object *generation = Component(planet, ShipmentGeneration);
    return generation ? game::Run<int>(SecondsForNextJobsRefresh, generation) : std::numeric_limits<int>::max();
}

Object *AboutToFill(Object *system, const game::Refs &reach) {
    for (Object *holder : reach) {
        int most = MaxShipments(holder);
        if (most > 0 && ShipmentSlotsUsed(holder) >= most - 1 &&
            SecondsToFiring(PlanetOf(system, holder)) <= Horizon.count()) {
            return holder;
        }
    }
    return nullptr;
}

game::Handle Launch(Object *carrier, Object *target, Object *player) {
    Object *module = Module(carrier);
    auto [computer, burst] = PairLevels(player);
    if (!module || computer < 0 || burst < 0) return game::Handle();
    Object *launch = ActivateModule.Get().CreateNewInstance();
    game::Handle kept(launch);
    game::Run<void>(NewActivateModule, launch, carrier, module, target);
    ShipmentComputerLevel.Write<int>(launch, computer);
    TradeBurstLevel.Write<int>(launch, burst);
    return kept;
}

shipment_plan::Result MoveTo(Object *system, int64_t playerId, Object *carrier, Object *target) {
    game::Refs nodes = Holders(system, playerId);
    int holders = (int)nodes.size();
    Object *dock = StaticObject(system, DockedObjectId(carrier));
    if (dock && !Contains(nodes, dock)) nodes.push_back(dock);
    shipment_plan::Result result;
    result.Nodes = nodes;
    auto indexOf = [&](int id) {
        for (size_t i = 0; i < nodes.size(); i++) {
            if (ObjectId(nodes[i]) == id) return (int)i;
        }
        return -1;
    };
    int start = indexOf(DockedObjectId(carrier));
    int end = indexOf(ObjectId(target));
    shipment_plan::Paths paths = shipment_plan::FindPaths(system, nodes, [&](int node) { return node < holders; });
    if (start < 0 || end < 0 || paths.D(start, end) >= shipment_plan::Unreachable) {
        result.Note = "no way there";
        return result;
    }
    shipment_plan::Route route;
    route.TransportId = ObjectId(carrier);
    route.FuelFP3 = paths.D(start, end) * FuelUsePer5000Distance(carrier) * FuelFPUnit() / 5000;
    for (int node = start; node != end;) {
        node = paths.N(node, end);
        shipment_plan::Stop stop;
        stop.Node = node;
        route.Stops.push_back(stop);
    }
    result.Routes.push_back(route);
    result.FuelFP3 = route.FuelFP3;
    return result;
}

int Hold(Object *system, Object *carrier) {
    Object *module = Module(carrier);
    if (!module) return 0;
    int spawned = game::Run<int>(GetSpawnedShip, ModuleData(module), game::Run<int>(GetStarType, system));
    if (spawned < 0) return 0;
    auto *shipData = ShipDataList.Read<game::List<Object *> *>(Tables());
    auto *capacity = JobCapacity.Read<game::List<int> *>(At(shipData, spawned, "ship data"));
    if (!capacity) throw std::invalid_argument("a ship's data has no job capacity");
    return At(capacity, std::min(ModuleLevel(module), capacity->size - 1), "job capacity");
}

int LaunchHydrogen(Object *system, Object *carrier) {
    Object *module = Module(carrier);
    return module ? game::RunStatic<int>(ActivationFuelCost, carrier, module, system) : 0;
}

int Payout(Object *carrier, Object *player, const game::Refs &work) {
    Object *module = Module(carrier);
    auto [computer, burst] = PairLevels(player);
    if (!module || computer < 0 || burst < 0) return 0;
    auto *modules = ModuleDataList.Read<game::List<Object *> *>(Tables());
    int percent =
        At(DroneDeliveryBonus.Read<game::List<int> *>(ModuleData(module)), ModuleLevel(module), "drone bonuses") +
        At(WaypointShipmentRewardBonus.Read<game::List<int> *>(At(modules, 1, "module data")), computer,
           "Shipment Computer bonuses") +
        At(TradeBurstShipmentBonus.Read<game::List<int> *>(At(modules, 102, "module data")), burst,
           "Trade Burst bonuses");
    int total = 0;
    for (Object *job : work) total += Reward(job) * (100 + percent) / 100;
    return total;
}

}  // namespace hades::pilot::shipment_drone
