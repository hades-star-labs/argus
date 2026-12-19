#include "artifact_trip.hpp"

#include "artifact_brake.hpp"
#include "game_names.hpp"
#include "shipment_drone.hpp"

#include <algorithm>
#include <stdexcept>

namespace hades::pilot::artifact_trip {

namespace {

using namespace objects;
using game::Object;
namespace plan = shipment_plan;

const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::FieldName ResearchItems{LogicResearchComponent, "m_lstResearchItems"};
const game::ClassName ResearchItem{LogicResearchComponent, "ResearchItem"};
const game::FieldName ResearchArtifact{ResearchItem, "Artifact"};
const game::MethodName HasTransportCapacity{LogicCapitalShip, "HasTransportCapacity", 1};
const game::FieldName ShipUpgradeLevel{LogicCapitalShip, "ShipUpgradeLevel"};
const game::ClassName LogicCapitalShipData{"Logic", "Logic", "LogicCapitalShipData"};
const game::FieldName JobCapacity{LogicCapitalShipData, "_JobCapacity"};
const game::ClassName ShipDesign{"Logic", "Logic", "LogicShipDesign"};
const game::FieldName DesignModules{ShipDesign, "Modules"};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName ModuleDataList{LogicDataTables, "m_lstModuleData"};
const game::ClassName LogicModuleData{"Logic", "Logic", "LogicModuleData"};
const game::FieldName ExtraTradeSlots{LogicModuleData, "ExtraTradeSlots"};
const game::MethodName GetTechManager{names::LogicHumanPlayer, "get_TechManager", 0};
const game::ClassName LogicTechManager{"Logic", "Logic", "LogicTechManager"};
const game::MethodName GetModuleBaseUnlockLevel{LogicTechManager, "GetModuleBaseUnlockLevel", 1};
const game::MethodName GetPlayerId{names::LogicPlayer, "get_Id", 0};

template <typename T>
std::vector<T> Items(game::List<T> *list, const char *what) {
    if (!list) throw std::invalid_argument(std::string("no list of ") + what);
    return std::vector<T>(list->items->m_Items, list->items->m_Items + list->size);
}

template <typename T>
T At(game::List<T> *list, int index, const char *what) {
    if (!list) throw std::invalid_argument(std::string("no list of ") + what);
    if (index < 0 || index >= list->size)
        throw std::out_of_range(std::string("no entry ") + std::to_string(index) + " in " + what);
    return list->items->m_Items[index];
}

int64_t PlayerId(Object *player) { return game::Run<int64_t>(GetPlayerId, player); }

game::Refs Holders(Object *system, int64_t playerId) {
    game::Refs holders;
    for (Object *item : StaticObjects(system)) {
        if (IsHolder(item, playerId)) holders.push_back(item);
    }
    return holders;
}

int Total(Object *ship) { return TradeCapacity(ship).second; }

bool HasCapacity(Object *ship, int slots) { return game::Run<bool>(HasTransportCapacity, ship, slots); }

// The artifacts on holders other than the strategic one.
game::Refs WaitingArtifacts(Object *system, int64_t playerId) {
    game::Refs waiting;
    for (auto &[holder, artifact] : OnHolders(system, playerId)) {
        if (!strategic_artifact::Is(artifact)) waiting.push_back(artifact);
    }
    return waiting;
}

int SmallestSlots(const game::Refs &jobs) {
    int smallest = SlotsUsed(jobs.at(0));
    for (Object *job : jobs) smallest = std::min(smallest, SlotsUsed(job));
    return smallest;
}

}  // namespace

Object *Station(Object *system, int64_t playerId) {
    for (Object *item : StaticObjects(system)) {
        if (IsStation(item, playerId)) return item;
    }
    return nullptr;
}

int FreeSlots(Object *station) {
    if (!station) return 0;
    Object *research = Component(station, LogicResearchComponent);
    if (!research) return 0;
    int free = 0;
    for (Object *item : Items(ResearchItems.Read<game::List<Object *> *>(research), "research items")) {
        if (!ResearchArtifact.Read<Object *>(item)) free++;
    }
    return free;
}

std::vector<std::pair<game::Ref, game::Ref>> OnHolders(Object *system, int64_t playerId) {
    std::vector<std::pair<game::Ref, game::Ref>> found;
    for (Object *holder : Holders(system, playerId)) {
        for (Object *job : Items(TradeJobs(holder), "shipments")) {
            if (IsArtifactButNotRelic(job)) found.push_back({holder, job});
        }
    }
    return found;
}

game::Refs Transports(Object *system, int64_t playerId) {
    game::Refs transports;
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
        int total = Total(ship);
        if (Owner(ship) == playerId && total > 0 && !IsDrone(ship) && !plan::reserved::Contains(ObjectId(ship)) &&
            !AtWhiteStarScanner(system, ship)) {
            transports.push_back(ship);
        }
    }
    return transports;
}

bool IsHolder(Object *item, int64_t playerId) {
    return item && Owner(item) == playerId && SupportsShipments(item) && !IsAsteroidField(item);
}

int BestHold(Object *ship, Object *player) {
    int hold = Total(ship);
    Object *shipments = miner_loadout::Saved(player, ship, shipment_drone::ShipmentsLoadout);
    return shipments ? std::max(hold, HoldIn(ship, shipments, player)) : hold;
}

bool OneCanBeTaken(Object *system, Object *player) {
    int64_t playerId = PlayerId(player);
    game::Refs waiting = WaitingArtifacts(system, playerId);
    if (waiting.empty() || SlotsForTrips(system, playerId) <= 0) return false;
    int smallest = SmallestSlots(waiting);
    for (Object *ship : Transports(system, playerId)) {
        if (!strategic_artifact::Aboard(ship) && BestHold(ship, player) >= smallest) return true;
    }
    return false;
}

bool Idle(Object *ship) {
    Object *travel = TravelComponent(ship);
    if (DockedObjectId(ship) < 0 || !travel || IsTravelling(travel) || IsPreparingToDepart(travel)) return false;
    auto *route = Waypoints(ship);
    if (!route) throw std::invalid_argument("a transport's travel has no list of waypoints");
    return route->size == 0;
}

int SlotsForTrips(Object *system, int64_t playerId) {
    Object *station = Station(system, playerId);
    if (!station) return 0;
    int stationId = ObjectId(station);
    int claimed = 0;
    for (Object *ship : Transports(system, playerId)) {
        bool bound = DockedObjectId(ship) == stationId;
        if (!bound && TravelComponent(ship)) {
            auto *route = Waypoints(ship);
            if (!route) throw std::invalid_argument("a transport's travel has no list of waypoints");
            for (int i = 0; i < route->size && !bound; i++) {
                bound = FinalWaypointObjectId(route->items->m_Items[i]) == stationId;
            }
        }
        if (bound) claimed += ArtifactsAboard(ship);
    }
    return FreeSlots(station) - claimed;
}

int HoldIn(Object *ship, Object *design, Object *player) {
    int hold =
        At(JobCapacity.Read<game::List<int> *>(ShipData(ship)), ShipUpgradeLevel.Read<int>(ship), "job capacity");
    auto *modules = ModuleDataList.Read<game::List<Object *> *>(Tables());
    Object *tech = game::Run<Object *>(GetTechManager, player);
    for (int index : Items(DesignModules.Read<game::List<int> *>(design), "design modules")) {
        auto *extra = ExtraTradeSlots.Read<game::List<int> *>(At(modules, index, "module data"));
        int level = game::Run<int>(GetModuleBaseUnlockLevel, tech, index);
        hold += level >= 0 && extra && level < extra->size ? extra->items->m_Items[level] : 0;
    }
    return hold;
}

std::optional<std::pair<game::Ref, game::Ref>> BiggerHold(Object *system, Object *player) {
    int64_t playerId = PlayerId(player);
    game::Refs waiting = WaitingArtifacts(system, playerId);
    if (waiting.empty() || SlotsForTrips(system, playerId) <= 0) return std::nullopt;
    game::Refs empty;
    for (Object *ship : Transports(system, playerId)) {
        if (Idle(ship) && CarriedJobs(ship)->size == 0) empty.push_back(ship);
    }
    for (Object *ship : empty) {
        for (Object *job : waiting) {
            if (HasCapacity(ship, SlotsUsed(job))) return std::nullopt;
        }
    }
    Object *droneOut = shipment_drone::Live(system, playerId) ? shipment_drone::Carrier(system, playerId) : nullptr;
    int smallest = SmallestSlots(waiting);
    game::Refs free;
    for (Object *ship : empty) {
        if (ship != droneOut && miner_loadout::CanChange(ship)) free.push_back(ship);
    }
    std::stable_sort(free.begin(), free.end(), [](Object *a, Object *b) { return ObjectId(a) < ObjectId(b); });
    for (Object *ship : free) {
        Object *design = miner_loadout::Saved(player, ship, shipment_drone::ShipmentsLoadout);
        if (design && !miner_loadout::Wears(ship, design) && HoldIn(ship, design, player) >= smallest) {
            return std::pair<game::Ref, game::Ref>{ship, design};
        }
    }
    return std::nullopt;
}

plan::Result Gather(Object *system, Object *player) {
    int64_t playerId = PlayerId(player);
    plan::Result none;
    none.Note = "no level 1 artifact to gather";
    std::vector<std::pair<game::Ref, game::Ref>> waiting;
    for (auto &entry : OnHolders(system, playerId)) {
        if (strategic_artifact::Is(entry.second)) waiting.push_back(entry);
    }
    if (waiting.empty() || plan::reserved::Count() > 0) return none;
    Object *ship = artifact_brake::BlockShip(system, playerId);
    if (!ship) {
        game::Refs candidates;
        for (Object *candidate : Transports(system, playerId)) {
            if (Idle(candidate) && !shipment_drone::Module(candidate)) candidates.push_back(candidate);
        }
        std::stable_sort(candidates.begin(), candidates.end(), [](Object *a, Object *b) {
            int holdA = Total(a), holdB = Total(b);
            return holdA != holdB ? holdA > holdB : ObjectId(a) < ObjectId(b);
        });
        ship = candidates.empty() ? nullptr : candidates[0];
    }
    if (!ship || !Idle(ship)) return none;
    int room = Total(ship);
    for (Object *job : Items(CarriedJobs(ship), "carried jobs")) room -= SlotsUsed(job);
    std::vector<std::pair<game::Ref, int>> visits;
    for (auto &[holder, artifact] : waiting) {
        if (SlotsUsed(artifact) <= room) {
            room -= SlotsUsed(artifact);
            visits.push_back({holder, ShipmentUid(artifact)});
        }
    }
    if (visits.empty()) return none;
    auto route = artifact_brake::Route(system, playerId, ship, visits, false);
    return route ? *route : none;
}

std::optional<std::string> WhyNotAllTaken(Object *system, Object *player) {
    int64_t playerId = PlayerId(player);
    auto all = OnHolders(system, playerId);
    bool strategic =
        std::any_of(all.begin(), all.end(), [](auto &item) { return strategic_artifact::Is(item.second); });
    if (strategic && Gather(system, player).Routes.empty()) {
        return "a level 1 artifact waits on a planet or moon, and no transport has room to gather it onto the block "
               "ship";
    }
    game::Refs waiting;
    for (auto &[holder, artifact] : all) {
        if (!strategic_artifact::Is(artifact)) waiting.push_back(artifact);
    }
    if (waiting.empty()) return std::nullopt;
    int slots = SlotsForTrips(system, playerId);
    if (slots < (int)waiting.size()) {
        return "the research station has " + std::to_string(std::max(slots, 0)) + " slot" + (slots == 1 ? "" : "s") +
               " free for " + std::to_string(waiting.size());
    }
    int largest = 0;
    for (Object *job : waiting) largest = std::max(largest, SlotsUsed(job));
    for (Object *ship : Transports(system, playerId)) {
        if (strategic_artifact::Aboard(ship)) continue;
        int hold = Total(ship);
        Object *shipments = miner_loadout::Saved(player, ship, shipment_drone::ShipmentsLoadout);
        if (hold >= largest || (shipments && HoldIn(ship, shipments, player) >= largest)) return std::nullopt;
    }
    return "no transport's hold takes " + std::to_string(largest) + " slots, as fitted or in its saved " +
           shipment_drone::ShipmentsLoadout + " loadout";
}

plan::Result Plan(Object *system, int64_t playerId, bool fromHolders, bool whenFull) {
    plan::Result result;
    Object *station = Station(system, playerId);
    if (!station) {
        result.Note = "no research station";
        return result;
    }
    game::Refs nodes = Holders(system, playerId);
    int holderCount = (int)nodes.size();
    nodes.push_back(station);
    auto nodeOf = [&](int objectId) {
        for (size_t i = 0; i < nodes.size(); i++) {
            if (ObjectId(nodes[i]) == objectId) return (int)i;
        }
        if (Object *found = StaticObject(system, objectId)) {
            nodes.push_back(found);
            return (int)nodes.size() - 1;
        }
        return -1;
    };
    game::Refs transports;
    for (Object *ship : Transports(system, playerId)) {
        if (Idle(ship)) transports.push_back(ship);
    }
    for (Object *ship : transports) nodeOf(DockedObjectId(ship));
    int stationNode = nodeOf(ObjectId(station));
    plan::Paths paths = plan::FindPaths(system, nodes, [&](int node) { return node < holderCount; });
    result.Nodes = nodes;

    // The stops from one node to another: the holders passed on the way, then the last.
    auto way = [&](int from, int to) {
        std::vector<plan::Stop> stops;
        for (int node = from; node != to;) {
            node = paths.N(node, to);
            plan::Stop stop;
            stop.Node = node;
            stops.push_back(stop);
        }
        return stops;
    };
    auto fuel = [](Object *ship, int64_t length) {
        return length * FuelUsePer5000Distance(ship) * FuelFPUnit() / 5000;
    };

    int slots = SlotsForTrips(system, playerId);
    std::set<int> used;
    // Artifacts already aboard, nearest the station first.
    game::Refs carrying;
    for (Object *ship : transports) {
        if (ArtifactsAboard(ship) > 0 && DockedObjectId(ship) != ObjectId(station) &&
            !strategic_artifact::Aboard(ship)) {
            carrying.push_back(ship);
        }
    }
    std::stable_sort(carrying.begin(), carrying.end(), [&](Object *a, Object *b) {
        return paths.D(nodeOf(DockedObjectId(a)), stationNode) < paths.D(nodeOf(DockedObjectId(b)), stationNode);
    });
    for (Object *ship : carrying) {
        int start = nodeOf(DockedObjectId(ship));
        if (slots < ArtifactsAboard(ship) || paths.D(start, stationNode) >= plan::Unreachable) continue;
        slots -= ArtifactsAboard(ship);
        used.insert(ObjectId(ship));
        plan::Route route;
        route.TransportId = ObjectId(ship);
        route.Stops = way(start, stationNode);
        route.FuelFP3 = fuel(ship, paths.D(start, stationNode));
        result.Routes.push_back(route);
    }

    // Artifacts on holders: the cheapest pairing of an empty transport and an artifact first, each transport once.
    if (fromHolders) {
        int take = slots > 0 ? slots : whenFull ? 1 : 0;
        std::vector<std::pair<game::Ref, game::Ref>> waiting;
        for (auto &entry : OnHolders(system, playerId)) {
            if (!strategic_artifact::Is(entry.second)) waiting.push_back(entry);
        }
        struct Pairing {
            game::Ref Ship;
            std::pair<game::Ref, game::Ref> Item;
            int Start, At;
            int64_t Length;
        };
        while (take > 0 && !waiting.empty()) {
            // Only an empty transport fetches, so never the strategic artifact's, which could not take the artifact on.
            std::vector<Pairing> pairs;
            for (Object *ship : transports) {
                if (used.count(ObjectId(ship)) || CarriedJobs(ship)->size != 0 || strategic_artifact::Aboard(ship))
                    continue;
                for (auto &item : waiting) {
                    if (!HasCapacity(ship, SlotsUsed(item.second))) continue;
                    int start = nodeOf(DockedObjectId(ship)), at = nodeOf(ObjectId(item.first));
                    int64_t length =
                        paths.D(start, at) >= plan::Unreachable || paths.D(at, stationNode) >= plan::Unreachable
                            ? plan::Unreachable
                            : paths.D(start, at) + paths.D(at, stationNode);
                    if (length < plan::Unreachable) pairs.push_back({ship, item, start, at, length});
                }
            }
            std::stable_sort(pairs.begin(), pairs.end(), [](const Pairing &a, const Pairing &b) {
                return a.Length != b.Length ? a.Length < b.Length
                                            : ShipmentUid(a.Item.second) < ShipmentUid(b.Item.second);
            });
            if (pairs.empty()) break;
            const Pairing &best = pairs[0];
            std::vector<plan::Stop> stops = way(best.Start, best.At);
            if (stops.empty()) {
                plan::Stop stop;
                stop.Node = best.At;
                stops.push_back(stop);
            }
            stops.back().Load.push_back(ShipmentUid(best.Item.second));
            for (plan::Stop &stop : way(best.At, stationNode)) stops.push_back(stop);
            plan::Route route;
            route.TransportId = ObjectId(best.Ship);
            route.Stops = stops;
            route.FuelFP3 = fuel(best.Ship, best.Length);
            result.Routes.push_back(route);
            used.insert(ObjectId(best.Ship));
            waiting.erase(std::find(waiting.begin(), waiting.end(), best.Item));
            take--;
        }
    }
    result.Nodes = nodes;
    for (const plan::Route &route : result.Routes) result.FuelFP3 += route.FuelFP3;
    if (result.Routes.empty()) result.Note = "no artifact to take to the research station";
    return result;
}

}  // namespace hades::pilot::artifact_trip
