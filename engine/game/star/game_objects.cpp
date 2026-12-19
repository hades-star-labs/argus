#include "game_objects.hpp"

#include "game_names.hpp"
#include "home_star.hpp"

#include <stdexcept>

namespace hades::pilot::objects {

const game::ClassName LogicGameObject{"Logic", "Logic", "LogicGameObject"};
const game::ClassName LogicStaticObject{"Logic", "Logic", "LogicStaticObject"};
const game::ClassName LogicSpaceBuilding{"Logic", "Logic", "LogicSpaceBuilding"};
const game::ClassName LogicCapitalShip{"Logic", "Logic", "LogicCapitalShip"};
const game::ClassName LogicMiningComponent{"Logic", "Logic", "LogicMiningComponent"};
const game::ClassName LogicResearchComponent{"Logic", "Logic", "LogicResearchComponent"};
const game::ClassName LogicWarpLaneComponent{"Logic", "Logic", "LogicWarpLaneComponent"};
const game::ClassName LogicWaypointTravelComponent{"Logic", "Logic", "LogicWaypointTravelComponent"};
const game::ClassName LogicCommandSetMinerProgram{"Logic", "Logic", "LogicCommandSetMinerProgram"};

namespace {

const game::FieldName ObjectIdField{LogicGameObject, "ObjectID"};
const game::FieldName OwnerField{LogicGameObject, "OwnerPlayerId"};
const game::MethodName GetData{LogicGameObject, "get_Data", 0};
const game::FieldName Components{LogicGameObject, "m_lstComponents"};
const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
const game::MethodName GetDataIndex{LogicData, "get_DataIndex", 0};

const game::FieldName SortedStaticObjectsField{names::LogicSolarSystem, "SortedStaticObjects"};
const game::FieldName HexGridField{names::LogicSolarSystem, "HexGrid"};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::MethodName GetClosestCell{LogicHexGridMap, "GetClosestCell", 1};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::MethodName GetPosition{LogicGameObject, "GetPosition", 0};
const game::MethodName GetCapitalShip{names::LogicSolarSystem, "GetCapitalShipByObjectId", 1};
const game::MethodName GetStaticObject{names::LogicSolarSystem, "GetStaticObjectByObjectId", 1};
const game::MethodName YellowStar{names::LogicSolarSystem, "IsYellowStar", 0};
const game::MethodName RedStar{names::LogicSolarSystem, "IsRedStar", 0};
const game::MethodName WhiteStar{names::LogicSolarSystem, "IsWhiteStar", 0};

const game::MethodName GetCapitalShipData{LogicCapitalShip, "GetCapitalShipData", 0};
const game::ClassName LogicCapitalShipData{"Logic", "Logic", "LogicCapitalShipData"};
const game::FieldName IsDroneField{LogicCapitalShipData, "IsDrone"};
const game::MethodName GetTradeJobCapacity{LogicCapitalShip, "GetTradeJobCapacity", 2};
const game::FieldName CarriedJobsField{LogicCapitalShip, "m_lstCarriedJobs"};
const game::MethodName FindModuleMethod{LogicCapitalShip, "FindModule", 1};
const game::MethodName GetTravel{LogicCapitalShip, "GetWaypointTravelComponent", 0};
const game::FieldName WaypointsField{LogicWaypointTravelComponent, "m_waypoints"};
const game::ClassName LogicWaypoint{"Logic", "Logic", "LogicWaypoint"};
const game::MethodName GetFinalWaypointObjectId{LogicWaypoint, "get_FinalWaypointObjectId", 0};
const game::MethodName GetNextPosition{LogicWaypoint, "get_NextPosition", 0};
const game::MethodName GetFinalPosition{LogicWaypoint, "get_FinalPosition", 0};

// A method of a struct takes the value's address as its `this`.
template <typename R>
R OnValue(const game::MethodName &method, const void *value) {
    return game::RunOnValue<R>(method, value);
}
const game::MethodName GetDockedObjectId{LogicCapitalShip, "get_DockedObjectID", 0};
const game::FieldName ShipSystemField{LogicCapitalShip, "m_solarSystem"};

const game::MethodName SupportsShipmentsMethod{LogicStaticObject, "SupportsShipments", 0};
const game::MethodName IsUnderConstructionMethod{LogicSpaceBuilding, "IsUnderConstruction", 0};

const game::ClassName LogicTransportItem{"Logic", "Logic", "LogicTransportItem"};
const game::MethodName IsArtifactButNotRelicMethod{LogicTransportItem, "IsArtifactButNotRelic", 0};
const game::FieldName ArtifactField{LogicTransportItem, "Artifact"};
const game::FieldName ShipmentUidField{LogicTransportItem, "ShipmentUID"};
const game::ClassName LogicArtifactDescription{"Logic", "Logic", "LogicArtifactDescription"};
const game::FieldName ArtifactLevelField{LogicArtifactDescription, "ModuleRSLevel_ZeroBased"};

const game::ClassName LogicModule{"Logic", "Logic", "LogicModule"};
const game::FieldName ModuleDataField{LogicModule, "m_data"};

const game::FieldName TradeJobsField{LogicStaticObject, "m_lstTradeJobs"};
const game::FieldName RewardField{LogicTransportItem, "ShipmentReward"};
const game::FieldName DestinationField{LogicTransportItem, "ShipmentDestinationObjectId"};
const game::FieldName ResourceTypeField{LogicTransportItem, "ShipmentResourceType"};
const game::FieldName IsRelicField{LogicTransportItem, "IsRelic"};
const game::FieldName RestrictPickupField{LogicTransportItem, "RestrictPickupToPlayerId"};
const game::MethodName GetSlotsUsed{LogicTransportItem, "GetSlotsUsed", 0};
const game::MethodName GetMaxShipments{LogicGameObject, "GetMaxShipments", 0};
const game::MethodName GetCurrentShipmentSlotsUsed{LogicGameObject, "GetCurrentShipmentSlotsUsed", 0};
const game::ClassName UnloadJob{"Logic", "Logic", "LogicUnloadJobFromFleetCommand"};
const game::MethodName GetFreeOutpostCapacity{UnloadJob, "GetFreeOutpostCapacity", 1};
const game::ClassName LogicAsteroidField{"Logic", "Logic", "LogicAsteroidField"};
const game::ClassName LogicMoon{"Logic", "Logic", "LogicMoon"};
const game::MethodName GetDockPositionMethod{LogicStaticObject, "GetDockPosition", 1};
const game::ClassName LogicVector2{"Logic", "Logic", "LogicVector2"};
const game::MethodName VectorDistance{LogicVector2, "distance", 2};
const game::ClassName WaypointCommand{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::MethodName PassesThroughEmptySectorMethod{WaypointCommand, "PassesThroughEmptySector", 3};
const game::MethodName GetFuelUsePer5000Distance{WaypointCommand, "GetFuelUsePer5000Distance", 2};
const game::MethodName IsTravellingMethod{LogicWaypointTravelComponent, "IsTravelling", 0};
const game::MethodName IsPreparingToDepartMethod{LogicWaypointTravelComponent, "IsPreparingToDepart", 0};
const game::FieldName ModuleSlotsField{LogicCapitalShip, "ModuleSlots"};
const game::ClassName LogicModuleSlot{"Logic", "Logic", "LogicModuleSlot"};
const game::FieldName SlotModuleField{LogicModuleSlot, "Module"};
const game::FieldName ModuleLevelField{LogicModule, "ZeroBasedUpgradeLevel"};

const game::MethodName GetEconomy{names::LogicHumanPlayer, "get_EconomyManager", 0};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::MethodName GetStoredBC{LogicEconomyManager, "get_StoredBC", 0};
const game::MethodName GetStoredFuelFP3{LogicEconomyManager, "get_StoredFuelFP3", 0};

const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName TablesInstance{LogicDataTables, "Instance"};
const game::FieldName GlobalsField{LogicDataTables, "Globals"};
const game::MethodName GetResearchStation{LogicDataTables, "GetResearchStation", 0};

const game::MethodName ValidForSolarSystem{names::LogicCommand, "IsValidCommandForSolarSystem", 2};
const game::MethodName ValidForPlayer{names::LogicCommand, "IsValidCommandForPlayer", 1};

}  // namespace

int ObjectId(Object *item) { return ObjectIdField.Read<int>(item); }
int64_t Owner(Object *item) { return OwnerField.Read<int64_t>(item); }
Object *Data(Object *item) { return game::Run<Object *>(GetData, item); }
int DataIndex(Object *data) { return game::Run<int>(GetDataIndex, data); }

Object *Component(Object *item, const game::ClassName &type) {
    auto *list = Components.Read<game::List<Object *> *>(item);
    if (!list) return nullptr;
    game::ClassInfo *wanted = type.Info();
    for (int i = 0; i < list->size; i++) {
        Object *component = list->items->m_Items[i];
        if (component && component->klass == wanted) return component;
    }
    return nullptr;
}

game::Refs SortedValues(Object *sorted) {
    if (!sorted) throw std::invalid_argument("a sorted list is null");
    return game::SortedListValues(sorted);
}

game::Refs StaticObjects(Object *system) { return SortedValues(SortedStaticObjectsField.Read<Object *>(system)); }

Vector2 Position(Object *item) { return game::Run<Vector2>(GetPosition, item); }

int HexAt(Object *system, Vector2 position) {
    Object *sector = game::Run<Object *>(GetClosestCell, HexGridField.Read<Object *>(system), position);
    if (!sector) throw std::invalid_argument("no sector near a position");
    return home_star::Number(SectorQ.Read<int>(sector), SectorR.Read<int>(sector));
}

Object *Ship(Object *system, int id) { return game::Run<Object *>(GetCapitalShip, system, id); }
Object *StaticObject(Object *system, int id) { return game::Run<Object *>(GetStaticObject, system, id); }
bool IsYellowStar(Object *system) { return game::Run<bool>(YellowStar, system); }
bool IsRedStar(Object *system) { return game::Run<bool>(RedStar, system); }
bool IsWhiteStar(Object *system) { return game::Run<bool>(WhiteStar, system); }

Object *ShipData(Object *ship) { return game::Run<Object *>(GetCapitalShipData, ship); }
bool IsDrone(Object *ship) { return IsDroneField.Read<bool>(ShipData(ship)); }

std::pair<int, int> TradeCapacity(Object *ship) {
    int used = 0, total = 0;
    game::Run<void>(GetTradeJobCapacity, ship, &used, &total);
    return {used, total};
}

game::List<Object *> *CarriedJobs(Object *ship) {
    auto *jobs = CarriedJobsField.Read<game::List<Object *> *>(ship);
    if (!jobs) throw std::invalid_argument("a ship has no list of carried jobs");
    return jobs;
}
Object *FindModule(Object *ship, int moduleId) { return game::Run<Object *>(FindModuleMethod, ship, moduleId); }
Object *TravelComponent(Object *ship) { return game::Run<Object *>(GetTravel, ship); }

void CheckWaypointSize() {
    static const bool sized = [] {
        int32_t size = game::ValueSize(LogicWaypoint);
        if (size != (int32_t)sizeof(Waypoint)) {
            throw game::LayerError("LogicWaypoint is " + std::to_string(size) + " bytes, not " +
                                   std::to_string(sizeof(Waypoint)));
        }
        return true;
    }();
    (void)sized;
}

game::List<Waypoint> *Waypoints(Object *ship) {
    CheckWaypointSize();
    Object *travel = TravelComponent(ship);
    return travel ? WaypointsField.Read<game::List<Waypoint> *>(travel) : nullptr;
}

int FinalWaypointObjectId(const Waypoint &waypoint) { return OnValue<int>(GetFinalWaypointObjectId, &waypoint); }
Vector2 FinalPosition(const Waypoint &waypoint) { return OnValue<Vector2>(GetFinalPosition, &waypoint); }
Vector2 NextPosition(const Waypoint &waypoint) { return OnValue<Vector2>(GetNextPosition, &waypoint); }

int DockedObjectId(Object *ship) { return game::Run<int>(GetDockedObjectId, ship); }
Object *ShipSystem(Object *ship) { return ShipSystemField.Read<Object *>(ship); }

bool SupportsShipments(Object *item) { return game::CallVirtual<bool>(item, SupportsShipmentsMethod); }
bool IsUnderConstruction(Object *building) { return game::Run<bool>(IsUnderConstructionMethod, building); }

bool IsArtifactButNotRelic(Object *item) { return game::Run<bool>(IsArtifactButNotRelicMethod, item); }
Object *Artifact(Object *item) { return ArtifactField.Read<Object *>(item); }
int ShipmentUid(Object *item) { return ShipmentUidField.Read<int>(item); }
int ArtifactLevel(Object *item) { return ArtifactLevelField.Read<int>(Artifact(item)); }

Object *ModuleData(Object *module) { return ModuleDataField.Read<Object *>(module); }

Object *Economy(Object *player) { return game::Run<Object *>(GetEconomy, player); }
int StoredCredits(Object *player) { return game::Run<int>(GetStoredBC, Economy(player)); }
int StoredHydrogenFP3(Object *player) { return game::Run<int>(GetStoredFuelFP3, Economy(player)); }

Object *Tables() { return TablesInstance.Read<Object *>(nullptr); }
Object *Globals() { return GlobalsField.Read<Object *>(Tables()); }
Object *ResearchStationData() { return game::Run<Object *>(GetResearchStation, Tables()); }

bool IsValidForSolarSystem(Object *command, Object *system, int64_t playerId) {
    return game::CallVirtual<bool>(command, ValidForSolarSystem, system, playerId);
}
bool IsValidForPlayer(Object *command, Object *player) {
    return game::CallVirtual<bool>(command, ValidForPlayer, player);
}

game::List<Object *> *TradeJobs(Object *holder) { return TradeJobsField.Read<game::List<Object *> *>(holder); }
int Reward(Object *item) { return RewardField.Read<int>(item); }
int Destination(Object *item) { return DestinationField.Read<int>(item); }
int ResourceType(Object *item) { return ResourceTypeField.Read<int>(item); }
bool IsRelic(Object *item) { return IsRelicField.Read<bool>(item); }
int64_t RestrictPickup(Object *item) { return RestrictPickupField.Read<int64_t>(item); }
int SlotsUsed(Object *item) { return game::Run<int>(GetSlotsUsed, item); }
int MaxShipments(Object *holder) { return game::CallVirtual<int>(holder, GetMaxShipments); }
int ShipmentSlotsUsed(Object *holder) { return game::CallVirtual<int>(holder, GetCurrentShipmentSlotsUsed); }
int FreeOutpostCapacity(Object *holder) { return game::RunStatic<int>(GetFreeOutpostCapacity, holder); }
bool IsAsteroidField(Object *item) { return game::IsA(item, LogicAsteroidField); }
bool IsMoon(Object *item) { return game::IsA(item, LogicMoon); }
Vector2 DockPosition(Object *item) { return game::Run<Vector2>(GetDockPositionMethod, item, (uint8_t)0); }
int Distance(Vector2 from, Vector2 to) { return game::RunStatic<int>(VectorDistance, from, to); }
bool PassesThroughEmptySector(Object *system, Vector2 from, Vector2 to) {
    return game::RunStatic<bool>(PassesThroughEmptySectorMethod, system, from, to);
}
int FuelUsePer5000Distance(Object *ship) { return game::RunStatic<int>(GetFuelUsePer5000Distance, ship, false); }
int FuelFPUnit() {
    static const game::FieldName unit{LogicEconomyManager, "FuelFPUnit"};
    return unit.Read<int>(nullptr);
}
bool IsTravelling(Object *travel) { return game::Run<bool>(IsTravellingMethod, travel); }
bool IsPreparingToDepart(Object *travel) { return game::Run<bool>(IsPreparingToDepartMethod, travel); }
game::Refs SlotModules(Object *ship) {
    game::Refs modules;
    auto *slots = ModuleSlotsField.Read<game::List<Object *> *>(ship);
    for (int i = 0; slots && i < slots->size; i++) {
        Object *slot = slots->items->m_Items[i];
        if (!slot) throw std::invalid_argument("a ship has an empty entry in its module slots");
        modules.push_back(SlotModuleField.Read<Object *>(slot));
    }
    return modules;
}
int ModuleLevel(Object *module) { return ModuleLevelField.Read<int>(module); }

Object *NewIntList(const std::vector<int> &values) { return game::NewIntList(values); }

game::List<Object *> *NewGameObjectList() { return game::NewList(LogicGameObject); }

std::optional<int64_t> AllianceOf(Object *system, int64_t playerId) {
    static const game::FieldName AllPlayers{names::LogicSolarSystem, "m_lstAllPlayersInThisSystem"};
    static const game::ClassName LogicPlayerInfo{"Logic", "Logic", "LogicPlayerInfo"};
    static const game::FieldName InfoAllianceId{LogicPlayerInfo, "AllianceID"};
    if (playerId == 0) return std::nullopt;
    auto info = DictionaryGet<int64_t, Object *>(AllPlayers.Read<Object *>(system), playerId);
    if (!info || !*info) return std::nullopt;
    return InfoAllianceId.Read<int64_t>(*info);
}

Object *HydroRocket(Object *ship) {
    for (Object *module : SlotModules(ship)) {
        if (module && NameOfData(ModuleData(module)) == std::optional<std::string>("HydroRocket")) return module;
    }
    return nullptr;
}

bool ForWhiteStarOnly(Object *system, Object *ship) {
    static const game::FieldName WhiteStarOnly{LogicCapitalShip, "IsWSOnlyShip"};
    if (WhiteStarOnly.Read<bool>(ship)) return true;
    int docked = DockedObjectId(ship);
    Object *at = docked >= 0 ? StaticObject(system, docked) : nullptr;
    return at && DataName(at) == std::optional<std::string>("WhiteStarScanner");
}

std::optional<std::string> DataName(Object *item) {
    static const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
    static const game::MethodName GetPlanetData{LogicPlanet, "getPlanetData", 0};
    static const game::ClassName LogicDataClass{"Logic", "Logic", "LogicData"};
    static const game::MethodName GetName{LogicDataClass, "get_Name", 0};
    Object *data = game::IsA(item, LogicPlanet) ? game::Run<Object *>(GetPlanetData, item) : Data(item);
    if (!data) return std::nullopt;
    game::String *name = game::Run<game::String *>(GetName, data);
    if (!name) return std::nullopt;
    return game::Text(name);
}

std::string TypeName(Object *item) {
    std::string name = game::ClassOf(item);
    size_t dot = name.rfind('.');
    return dot == std::string::npos ? name : name.substr(dot + 1);
}

std::vector<std::string> Strings(game::Array<game::String *> *array) {
    std::vector<std::string> items;
    for (size_t i = 0; array && i < array->capacity; i++)
        items.push_back(array->m_Items[i] ? game::Text(array->m_Items[i]) : "");
    return items;
}

std::optional<std::string> NameOfData(Object *data) {
    static const game::ClassName LogicDataClass{"Logic", "Logic", "LogicData"};
    static const game::MethodName GetName{LogicDataClass, "get_Name", 0};
    if (!data) return std::nullopt;
    auto *name = game::Run<game::String *>(GetName, data);
    if (!name) return std::nullopt;
    return game::Text(name);
}

}  // namespace hades::pilot::objects
