#include "rules.hpp"

#include "dotnet_format.hpp"
#include "game_names.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace hades::pilot {

namespace {

using namespace objects;
using game::Object;

const game::ClassName StringClass{"mscorlib", "System", "String"};
const game::MethodName Trim{StringClass, "Trim", {}};
const game::MethodName StringEquals{
    StringClass, "Equals", {"System.String", "System.String", "System.StringComparison"}};
const game::ClassName StringComparison{"mscorlib", "System", "StringComparison"};
const game::FieldName OrdinalIgnoreCase{StringComparison, "OrdinalIgnoreCase"};

const game::FieldName LinkedObjectId{LogicWarpLaneComponent, "m_linkedObjectId"};
const game::FieldName LastLinkedObjectId{LogicWarpLaneComponent, "m_lastLinkedObjectId"};
const game::FieldName ActivationTicksRemaining{LogicWarpLaneComponent, "m_activationTicksRemaining"};
const game::ClassName LinkWarpGateHubs{"Logic", "Logic", "LogicCommandLinkWarpGateHubs"};
const game::MethodName NewLink{LinkWarpGateHubs, ".ctor", 2};
const game::MethodName LinkFuelCost{LinkWarpGateHubs, "GetFuelCost", 2};

const game::MethodName GetShipDesignLibrary{names::LogicHumanPlayer, "get_ShipDesignLibrary", 0};
const game::ClassName ShipDesignLibrary{"Logic", "Logic", "LogicPlayerShipDesignLibrary"};
const game::FieldName CustomShipDesigns{ShipDesignLibrary, "CustomShipDesigns"};
const game::ClassName ShipDesign{"Logic", "Logic", "LogicShipDesign"};
const game::FieldName CustomName{ShipDesign, "CustomName"};
const game::FieldName ShipDataIdx{ShipDesign, "ShipDataIdx"};
const game::FieldName Modules{ShipDesign, "Modules"};
const game::FieldName ModulesSlotIndex{ShipDesign, "ModulesSlotIndex"};
const game::FieldName ModulesQuantumTypes{ShipDesign, "ModulesQuantumTypes"};

const game::MethodName IsRushActive{LogicCapitalShip, "IsRushActive", 3};
const game::MethodName IsCorporationFlagship{LogicCapitalShip, "IsCorporationFlagship", 0};
const game::MethodName GetDockedRootPosition{LogicCapitalShip, "GetDockedRootPosition", 0};
const game::MethodName GetDockPosition{LogicStaticObject, "GetDockPosition", 1};
const game::ClassName WaypointCommand{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::MethodName NewWaypointCommand{WaypointCommand, ".ctor", 3};
const game::FieldName CompositeWaypoints{WaypointCommand, "compositeWaypoints"};
const game::MethodName FuelFromCustomOrigin{WaypointCommand, "GetFuelCostFP3FromCustomOrigin", 8};
const game::MethodName FuelFromEndOfRoute{WaypointCommand, "GetFuelCostFP3_FromEndOfRouteToNewWaypoint", 5};
const game::MethodName PassesEmptySector{WaypointCommand, "PassesThroughEmptySector", 3};
const game::MethodName CheckValidityWaypointIndependent{WaypointCommand, "CheckValidity_WaypointIndependent", 2};
const game::ClassName Globals{"Logic", "Logic", "LogicGlobals"};
const game::FieldName MaxWaypointsWS{Globals, "MaxWaypointsWS"};
const game::FieldName MaxWaypoints{Globals, "MaxWaypoints"};
const game::FieldName WarpLaneAutoPath{Globals, "WarpLaneAutoPath"};
const game::FieldName CValidateRouteES{Globals, "CValidateRouteES"};
const game::ClassName WarpLanePathfindingClient{"Assembly-CSharp", "", "WarpLanePathfinding"};
const game::MethodName NewPathfinding{WarpLanePathfindingClient, ".ctor", 0};
const game::MethodName FindAcceleratedPath{WarpLanePathfindingClient, "FindAcceleratedPath", 3};
const game::ClassName WarpLanePathfinding{"Logic", "Logic", "LogicWarpLanePathfinding"};
const game::MethodName CalculateFuelUseFP3ForPath{WarpLanePathfinding, "CalculateFuelUseFP3ForPath", 4};

std::vector<int> IntList(game::List<int> *list) {
    if (!list) throw std::invalid_argument("a list the game compares is null");
    return std::vector<int>(list->items->m_Items, list->items->m_Items + list->size);
}

}  // namespace

// ---- StrategicArtifact ----------------------------------------------------------------------------------------------

namespace strategic_artifact {

bool Is(Object *item) { return item && IsArtifactButNotRelic(item) && ArtifactLevel(item) == 0; }

bool Aboard(Object *ship) {
    if (!ship) return false;
    game::List<Object *> *jobs = CarriedJobs(ship);
    for (int i = 0; jobs && i < jobs->size; i++) {
        if (Is(jobs->items->m_Items[i])) return true;
    }
    return false;
}

namespace {
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::FieldName TradeJobs{LogicStaticObject, "m_lstTradeJobs"};
const game::FieldName ResearchItems{LogicResearchComponent, "m_lstResearchItems"};
const game::ClassName ResearchItem{LogicResearchComponent, "ResearchItem"};
const game::FieldName ResearchArtifact{ResearchItem, "Artifact"};
}  // namespace

Place Find(Object *system, int64_t playerId) {
    Place place;
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
        if (Owner(ship) == playerId && Aboard(ship)) {
            place.ship = ship;
            return place;
        }
    }
    game::Refs items = StaticObjects(system);
    for (Object *candidate : items) {
        if (Owner(candidate) != playerId) continue;
        auto *jobs = TradeJobs.Read<game::List<Object *> *>(candidate);
        for (int i = 0; jobs && i < jobs->size; i++) {
            if (Is(jobs->items->m_Items[i])) {
                place.holder = candidate;
                return place;
            }
        }
    }
    for (Object *building : items) {
        if (!game::IsA(building, LogicSpaceBuilding) || Owner(building) != playerId) continue;
        Object *research = Component(building, LogicResearchComponent);
        if (!research) continue;
        auto *slots = ResearchItems.Read<game::List<Object *> *>(research);
        if (!slots) throw std::invalid_argument("a research station has no list of research items");
        for (int i = 0; i < slots->size; i++) {
            if (Is(ResearchArtifact.Read<Object *>(slots->items->m_Items[i]))) {
                place.station = building;
                return place;
            }
        }
    }
    return place;
}

bool AtResearchStation(Object *system, Object *ship) {
    if (!ship) return false;
    Object *building = StaticObject(system, DockedObjectId(ship));
    return game::IsA(building, LogicSpaceBuilding) && Owner(building) == Owner(ship) &&
           Data(building) == ResearchStationData();
}

}  // namespace strategic_artifact

// ---- WarpLanes ------------------------------------------------------------------------------------------------------

namespace warp_lanes {

Object *Lane(Object *item) { return item ? Component(item, LogicWarpLaneComponent) : nullptr; }

bool IsLapsedPair(int64_t playerId, Object *hub, Object *other) {
    if (!game::IsA(hub, LogicSpaceBuilding) || !game::IsA(other, LogicSpaceBuilding)) return false;
    if (ObjectId(hub) == ObjectId(other) || Owner(hub) != playerId || Owner(other) != playerId) return false;
    if (IsUnderConstruction(hub) || IsUnderConstruction(other)) return false;
    Object *first = Lane(hub), *second = Lane(other);
    if (!first || ActivationTicksRemaining.Read<int>(first) >= 0) return false;
    if (!second || ActivationTicksRemaining.Read<int>(second) >= 0) return false;
    return LinkedObjectId.Read<int>(first) == ObjectId(other) && LinkedObjectId.Read<int>(second) == ObjectId(hub);
}

std::optional<std::pair<game::Ref, game::Ref>> FirstPair(Object *system, int64_t playerId) {
    game::Refs never;
    for (Object *item : StaticObjects(system)) {
        if (!game::IsA(item, LogicSpaceBuilding) || Owner(item) != playerId || IsUnderConstruction(item)) continue;
        Object *lane = Lane(item);
        if (lane && LinkedObjectId.Read<int>(lane) == -1 && LastLinkedObjectId.Read<int>(lane) == -1 &&
            ActivationTicksRemaining.Read<int>(lane) < 0) {
            never.push_back(item);
        }
    }
    std::stable_sort(never.begin(), never.end(), [](Object *a, Object *b) { return ObjectId(a) < ObjectId(b); });
    if (never.size() != 2) return std::nullopt;
    return std::pair{never[0], never[1]};
}

bool GameLinks(Object *system, int64_t playerId, Object *hub, Object *other) {
    if (!hub || !other) return false;
    Object *link = LinkWarpGateHubs.Get().CreateNewInstance();
    game::Run<void>(NewLink, link, hub, other);
    return IsValidForSolarSystem(link, system, playerId);
}

bool IsLinkable(Object *system, int64_t playerId, Object *hub, Object *other) {
    bool pair = IsLapsedPair(playerId, hub, other);
    if (!pair) {
        auto first = FirstPair(system, playerId);
        pair = first &&
               ((hub == first->first && other == first->second) || (hub == first->second && other == first->first));
    }
    return pair && GameLinks(system, playerId, hub, other);
}

bool IsActive(Object *lane) { return lane && ActivationTicksRemaining.Read<int>(lane) > 0; }

std::vector<Pair> Lapsed(Object *system, int64_t playerId) {
    std::vector<Pair> pairs;
    for (Object *hub : StaticObjects(system)) {
        if (!game::IsA(hub, LogicSpaceBuilding) || Owner(hub) != playerId || !Lane(hub)) continue;
        Object *other = StaticObject(system, LinkedObjectId.Read<int>(Lane(hub)));
        if (!game::IsA(other, LogicSpaceBuilding)) continue;
        if (ObjectId(hub) < ObjectId(other) && IsLapsedPair(playerId, hub, other)) pairs.emplace_back(hub, other);
    }
    return pairs;
}

std::vector<Pair> Linkable(Object *system, int64_t playerId) {
    std::vector<Pair> all = Lapsed(system, playerId);
    if (auto first = FirstPair(system, playerId)) all.push_back(*first);
    std::vector<Pair> linkable;
    for (const Pair &pair : all) {
        if (GameLinks(system, playerId, pair.first, pair.second)) linkable.push_back(pair);
    }
    return linkable;
}

int Cost(const std::vector<Pair> &pairs) {
    int total = 0;
    for (const Pair &pair : pairs) total += game::RunStatic<int>(LinkFuelCost, pair.first, pair.second);
    return total;
}

namespace {
std::string DescribeHub(Object *system, Object *hub) {
    return "hub " + std::to_string(ObjectId(hub)) + " in hex " + std::to_string(HexAt(system, Position(hub)));
}
}  // namespace

std::string Describe(Object *system, const Pair &pair) {
    return "the warp lane between " + DescribeHub(system, pair.first) + " and " + DescribeHub(system, pair.second);
}

}  // namespace warp_lanes

// ---- MinerLoadout ---------------------------------------------------------------------------------------------------

namespace miner_loadout {

Object *Saved(Object *player, Object *ship, const std::string &name) {
    Object *library = game::Run<Object *>(GetShipDesignLibrary, player);
    auto *designs = CustomShipDesigns.Read<game::List<Object *> *>(library);
    int shipType = DataIndex(Data(ship));
    game::String *wanted = game::NewString(name);
    int ignoringCase = OrdinalIgnoreCase.Constant<int>();
    for (int i = 0; designs && i < designs->size; i++) {
        Object *design = designs->items->m_Items[i];
        if (ShipDataIdx.Read<int>(design) != shipType) continue;
        auto *custom = CustomName.Read<game::String *>(design);
        if (!custom) throw std::invalid_argument("a saved loadout has no name");
        game::String *trimmed = game::Run<game::String *>(Trim, (Object *)custom);
        if (game::RunStatic<bool>(StringEquals, trimmed, wanted, ignoringCase)) return design;
    }
    return nullptr;
}

bool Same(Object *one, Object *other) {
    if (!one || !other) return false;
    auto *nameOne = CustomName.Read<game::String *>(one), *nameOther = CustomName.Read<game::String *>(other);
    // String's == compares ordinally, null equal to null.
    bool sameName = (!nameOne && !nameOther) || (nameOne && nameOther && game::Text(nameOne) == game::Text(nameOther));
    return sameName && ShipDataIdx.Read<int>(one) == ShipDataIdx.Read<int>(other) &&
           IntList(Modules.Read<game::List<int> *>(one)) == IntList(Modules.Read<game::List<int> *>(other)) &&
           IntList(ModulesSlotIndex.Read<game::List<int> *>(one)) ==
               IntList(ModulesSlotIndex.Read<game::List<int> *>(other)) &&
           IntList(ModulesQuantumTypes.Read<game::List<int> *>(one)) ==
               IntList(ModulesQuantumTypes.Read<game::List<int> *>(other));
}

namespace {
const game::MethodName MatchesShip{ShipDesign, "MatchesShip", 1};
const game::ClassName ReplaceModules{"Logic", "Logic", "LogicCommandReplaceShipModulesFromDesign"};
const game::MethodName IsValidCommandForShip{ReplaceModules, "IsValidCommandForShip", 1};
const game::MethodName IsTravelling{LogicWaypointTravelComponent, "IsTravelling", 0};
const game::MethodName IsPreparingToDepart{LogicWaypointTravelComponent, "IsPreparingToDepart", 0};

}  // namespace

bool Wears(Object *ship, Object *design) { return design && game::Run<bool>(MatchesShip, design, ship); }

bool CanChange(Object *ship) {
    Object *travel = TravelComponent(ship);
    return game::RunStatic<bool>(IsValidCommandForShip, ship) && !game::Run<bool>(IsTravelling, travel) &&
           !game::Run<bool>(IsPreparingToDepart, travel);
}

Choice BeforeWork(Object *player, Object *miner, bool owed) {
    Object *mining = Saved(player, miner, Mining);
    Object *redStar = Saved(player, miner, RedStar);
    if (!mining || !redStar) {
        return {Step::None, nullptr,
                std::string("no saved loadout called \"") + (mining ? RedStar : Mining) +
                    "\" for the Miner, so it works in the fit it has"};
    }
    if (Wears(miner, mining)) return {Step::None, nullptr, std::string("the Miner wears the ") + Mining + " loadout"};
    if (Wears(miner, redStar)) return {Step::Wear, mining, std::string("the Miner wears the ") + RedStar + " loadout"};
    return {owed ? Step::Forget : Step::None, nullptr,
            "the Miner's fit is neither saved loadout, so it is left as it is"};
}

Choice AfterWork(Object *player, Object *miner, bool owed) {
    if (!owed) return {Step::None, nullptr, std::nullopt};
    Object *mining = Saved(player, miner, Mining);
    Object *redStar = Saved(player, miner, RedStar);
    if (!redStar) {
        return {Step::Forget, nullptr,
                std::string("no saved loadout called \"") + RedStar + "\" to put back on the Miner"};
    }
    if (Wears(miner, redStar)) {
        return {Step::Forget, nullptr, std::string("the Miner already wears the ") + RedStar + " loadout"};
    }
    if (Wears(miner, mining)) return {Step::Restore, redStar, "the Miner's work is over"};
    return {
        Step::Forget, nullptr,
        std::string("the Miner's fit changed since it was put in the ") + Mining + " loadout, so it is left as it is"};
}

std::set<int> Owed(const std::string &state) {
    std::set<int> owed;
    std::ifstream file(state + "/" + OwedFile);
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (auto id = dotnet::ParseInt(line)) owed.insert(*id);
    }
    return owed;
}

void SetOwed(const std::string &state, int minerId, bool owed) {
    std::set<int> all = Owed(state);
    if (owed ? !all.insert(minerId).second : all.erase(minerId) == 0) return;
    std::string file = state + "/" + OwedFile;
    if (all.empty()) {
        std::remove(file.c_str());
        return;
    }
    std::ofstream out(file, std::ios::trunc);
    for (int id : all) out << id << '\n';
    if (!out) throw std::runtime_error("could not write " + file);
}

}  // namespace miner_loadout

// ---- ArtifactTrip ---------------------------------------------------------------------------------------------------

namespace artifact_trip {

bool IsStation(Object *item, int64_t playerId) {
    return game::IsA(item, LogicSpaceBuilding) && Owner(item) == playerId && Data(item) == ResearchStationData() &&
           Component(item, LogicResearchComponent) != nullptr;
}

int ArtifactsAboard(Object *ship) {
    game::List<Object *> *jobs = CarriedJobs(ship);
    int count = 0;
    for (int i = 0; jobs && i < jobs->size; i++) {
        if (IsArtifactButNotRelic(jobs->items->m_Items[i])) count++;
    }
    return count;
}

}  // namespace artifact_trip

// ---- LaneRoute ------------------------------------------------------------------------------------------------------

namespace lane_route {

std::optional<Move> For(Object *ship, Object *destination) {
    Object *system = ShipSystem(ship);
    int discount = 0;
    if (IsYellowStar(system) || IsRedStar(system)) {
        game::Run<bool>(IsRushActive, ship, system, ObjectId(destination), &discount);
    }
    // The client's predicted waypoints are the ship's own once the commands it sent have run.
    game::List<Waypoint> *waypoints = Waypoints(ship);
    int count = waypoints ? waypoints->size : 0;
    Object *globals = objects::Globals();
    int most = IsWhiteStar(system) ? MaxWaypointsWS.Read<int>(globals) : MaxWaypoints.Read<int>(globals);
    if (count >= most) return std::nullopt;
    int fuel = 0;
    Object *from;
    bool failed;
    const Waypoint *last = count > 0 ? &waypoints->items->m_Items[count - 1] : nullptr;
    if (last) {
        from = StaticObject(system, FinalWaypointObjectId(*last));
        Vector2 at = FinalPosition(*last);
        failed = !game::RunStatic<bool>(FuelFromCustomOrigin, ship, at, (Object *)nullptr, destination, (uint8_t)0,
                                        &fuel, true, discount);
    } else {
        from = StaticObject(system, DockedObjectId(ship));
        failed = !game::RunStatic<bool>(FuelFromEndOfRoute, ship, destination, (uint8_t)0, &fuel, discount);
    }
    bool flagship = game::Run<bool>(IsCorporationFlagship, ship);
    if (flagship) fuel = 0;
    if (failed) return std::nullopt;
    Object *path = nullptr;
    std::vector<int> pathIds;
    game::Refs pathObjects;
    if (WarpLaneAutoPath.Read<bool>(globals) && IsYellowStar(system)) {
        Object *start = from ? from : StaticObject(system, DockedObjectId(ship));
        if (start) {
            Object *finder = WarpLanePathfindingClient.Get().CreateNewInstance();
            game::Run<void>(NewPathfinding, finder);
            Object *found = game::Run<Object *>(FindAcceleratedPath, finder, system, start, destination);
            auto *list = (game::List<Object *> *)found;
            if (list && list->size < 100) {
                path = found;
                int first = -1;
                if (last && list->size > 0) {
                    Vector2 at = FinalPosition(*last);
                    game::RunStatic<bool>(FuelFromCustomOrigin, ship, at, (Object *)nullptr, list->items->m_Items[0],
                                          (uint8_t)0, &first, true, discount);
                }
                fuel = game::RunStatic<int>(CalculateFuelUseFP3ForPath, ship, found, first, discount);
                for (int i = 0; i < list->size; i++) {
                    pathIds.push_back(ObjectId(list->items->m_Items[i]));
                    pathObjects.push_back(list->items->m_Items[i]);
                }
            }
        }
    }
    // The client sends no move whose straight leg crosses a hex no one has explored, and none the game's own ship check
    // refuses. A flagship's move is a different command, which the pilot never sends.
    bool validate = CValidateRouteES.Read<bool>(globals);
    if (!path && validate) {
        Vector2 origin = last ? FinalPosition(*last) : game::CallVirtual<Vector2>(ship, GetDockedRootPosition);
        Vector2 dock = game::Run<Vector2>(GetDockPosition, destination, (uint8_t)0);
        if (game::RunStatic<bool>(PassesEmptySector, system, origin, dock)) return std::nullopt;
    }
    if (flagship) return std::nullopt;
    Move move;
    move.Command = game::Handle(WaypointCommand.Get().CreateNewInstance());
    Object *command = move.Command.Get();
    game::Run<void>(NewWaypointCommand, command, ship, destination, fuel);
    if (path) {
        CompositeWaypoints.Write(command, game::NewIntList(pathIds));
    } else {
        // As the C# object initializer does after the constructor: no hubs is a null list.
        CompositeWaypoints.Write(command, (Object *)nullptr);
    }
    if (validate && !game::Run<bool>(CheckValidityWaypointIndependent, command, ship, Owner(ship))) return std::nullopt;
    move.FuelFP3 = fuel;
    if (path) move.Path = pathObjects;
    return move;
}

namespace {
const game::MethodName IsActiveWarpLaneSegment{LogicWaypointTravelComponent, "IsActiveWarpLaneSegment", 2};
const game::ClassName LogicVector2Class{"Logic", "Logic", "LogicVector2"};
const game::MethodName VectorDistance{LogicVector2Class, "distance", 2};

bool Jumps(Object *from, Object *to) { return game::RunStatic<bool>(IsActiveWarpLaneSegment, ObjectId(from), to); }

Vector2 Dock(Object *item) { return game::Run<Vector2>(GetDockPosition, item, (uint8_t)0); }
}  // namespace

int64_t Distance(Vector2 from, const game::Refs &path) {
    if (path.empty()) throw std::out_of_range("a path with no stops has no distance");
    int64_t total = game::RunStatic<int>(VectorDistance, from, Dock(path[0]));
    for (size_t i = 1; i < path.size(); i++) {
        if (!Jumps(path[i - 1], path[i]))
            total += game::RunStatic<int>(VectorDistance, Dock(path[i - 1]), Dock(path[i]));
    }
    return total;
}

std::optional<std::string> Describe(Object *system, const std::optional<game::Refs> &path) {
    if (!path) return std::nullopt;
    std::string jumps;
    for (size_t i = 1; i < path->size(); i++) {
        if (!Jumps((*path)[i - 1], (*path)[i])) continue;
        if (!jumps.empty()) jumps += " and ";
        jumps += "the warp lane from hex " + std::to_string(HexAt(system, Position((*path)[i - 1]))) + " to hex " +
                 std::to_string(HexAt(system, Position((*path)[i])));
    }
    return jumps.empty() ? std::nullopt : std::optional(jumps);
}

std::optional<game::Refs> AcceleratedPath(Object *system, Object *start, Object *end) {
    Object *finder = WarpLanePathfindingClient.Get().CreateNewInstance();
    game::Run<void>(NewPathfinding, finder);
    auto *found = (game::List<Object *> *)game::Run<Object *>(FindAcceleratedPath, finder, system, start, end);
    if (!found) return std::nullopt;
    return game::Refs(found->items->m_Items, found->items->m_Items + found->size);
}

}  // namespace lane_route

}  // namespace hades::pilot
