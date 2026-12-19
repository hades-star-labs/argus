#include "home_view.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "miner.hpp"
#include "rules.hpp"

#include <cmath>

namespace hades::pilot::home_view {

namespace {

using game::Object;
using namespace objects;
using service::Json;

// A sector as the client draws it (ClientSector.RefreshFillColor): hidden, hidden with an idle scanner next to it that
// could reveal it (LogicSector.CanBeUnlocked, a lighter outline), or explored.
constexpr int Hidden = 0, Scannable = 1, Explored = 2;
constexpr int ConstTicksPerSecond = 20;

const game::ClassName LogicTime{"Logic", "Logic", "LogicTime"};
const game::FieldName TicksPerSecondField{LogicTime, "TicksPerSecond"};
const game::FieldName OwnerPlayerId{names::LogicSolarSystem, "OwnerPlayerId"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::FieldName BSAnomaly{names::LogicSolarSystem, "BSAnomaly"};
const game::MethodName PlayerHasAccess{names::LogicSolarSystem, "PlayerHasAccess", 1};
const game::MethodName FirstPlayerWithAccess{names::LogicSolarSystem, "GetFirstPlayerWithAccess", 0};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::MethodName GetClosestCell{LogicHexGridMap, "GetClosestCell", 1};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName SortedBuildings{LogicSector, "SortedBuildings"};
const game::MethodName IsVisibleByPlayer{LogicSector, "IsVisibleByPlayer", 1};
const game::MethodName CanBeUnlocked{LogicSector, "CanBeUnlocked", 2};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::MethodName GetPlanetData{LogicPlanet, "getPlanetData", 0};
const game::MethodName PlanetUpgradeLevel{LogicPlanet, "get_UpgradeLevel", 0};
const game::ClassName LogicMoon{"Logic", "Logic", "LogicMoon"};
const game::MethodName GetMoonSize{LogicMoon, "get_MoonSize", 0};
const game::FieldName OrbitingPlanetId{LogicMoon, "m_orbitingPlanetId"};
const game::MethodName GetOrbitComponent{LogicMoon, "GetOrbitComponent", 0};
const game::ClassName LogicOrbitComponent{"Logic", "Logic", "LogicOrbitComponent"};
const game::MethodName OrbitCenter{LogicOrbitComponent, "get_OrbitCenter", 0};
const game::MethodName OrbitRadius{LogicOrbitComponent, "get_OrbitRadius", 0};
const game::MethodName RotationAngle{LogicOrbitComponent, "get_RotationAngle", 0};
const game::MethodName PeriodInSeconds{LogicOrbitComponent, "get_PeriodInSeconds", 0};
const game::ClassName LogicAsteroidField{"Logic", "Logic", "LogicAsteroidField"};
const game::MethodName HydroRemainingInteger{LogicAsteroidField, "client_HydroQuantityRemainingIntegerForPlayer", 1};
const game::FieldName CarriedHydrogen{LogicMiningComponent, "CarriedHydrogenFP3"};
const game::MethodName TotalHydroCapacity{LogicMiningComponent, "GetTotalHydroCapacityFP3", 0};
const game::FieldName CarriedJobs{LogicCapitalShip, "m_lstCarriedJobs"};
const game::FieldName AIHandler{LogicCapitalShip, "AIHandler"};
const game::FieldName DroneLifetimeTicks{LogicCapitalShip, "m_droneLifetimeTicks"};
const game::MethodName GetTradeJobCapacity{LogicCapitalShip, "GetTradeJobCapacity", 2};
const game::ClassName LogicShipmentDroneAIHandler{"Logic", "Logic", "LogicShipmentDroneAIHandler"};
const game::FieldName HydroOnBoard{LogicShipmentDroneAIHandler, "m_hydroOnBoard"};
const game::ClassName LogicTransportItem{"Logic", "Logic", "LogicTransportItem"};
const game::FieldName ItemArtifactField{LogicTransportItem, "Artifact"};
const game::FieldName EverBoosted{LogicTransportItem, "HasEverBeenAppliedArtifactBoost"};
const game::MethodName IsPaidCrystalShipment{LogicTransportItem, "IsPaidCrystalShipment", 0};
const game::ClassName LogicArtifactDescription{"Logic", "Logic", "LogicArtifactDescription"};
const game::FieldName ArtifactModuleType{LogicArtifactDescription, "ModuleType"};
const game::FieldName ArtifactRSLevel{LogicArtifactDescription, "ModuleRSLevel_ZeroBased"};
const game::FieldName CreditResearchReward{LogicArtifactDescription, "CreditResearchReward"};
const game::FieldName TimeToResearch{LogicArtifactDescription, "TimeToResearchInSec"};
const game::ClassName LogicModuleData{"Logic", "Logic", "LogicModuleData"};
const game::ClassName SlotTypes{LogicModuleData, "ModuleSlotType"};
const game::FieldName JobRefreshEnabled{LogicStaticObject, "m_jobRefreshEnabled"};
const game::MethodName CanGenerateNow{LogicStaticObject, "CanGenerateShipmentsNow", 0};
const game::MethodName CanGenerateForArtifacts{LogicStaticObject, "CanGenerateShipmentsBecauseOfArtifacts", 0};
const game::ClassName LogicSpaceBuildingData{"Logic", "Logic", "LogicSpaceBuildingData"};
const game::FieldName SectorUnlockTime{LogicSpaceBuildingData, "SectorUnlockTime"};
const game::MethodName BuildingUpgradeLevel{LogicSpaceBuilding, "get_UpgradeLevel", 0};
const game::MethodName RemainingBuildSeconds{LogicSpaceBuilding, "GetRemainingConstructionOrUpgradeTimeInSeconds", 0};
const game::MethodName TotalBuildSeconds{LogicSpaceBuilding, "GetTotalTimeToConstructOrUpgradeToNextLevel", 0};
const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName ScanSectorQ{LogicSectorScannerComponent, "m_sectorQ"};
const game::FieldName ScanSectorR{LogicSectorScannerComponent, "m_sectorR"};
const game::FieldName TicksForScout{LogicSectorScannerComponent, "m_ticksRemainingForScout"};
const game::FieldName LinkedObjectId{LogicWarpLaneComponent, "m_linkedObjectId"};
const game::FieldName ActivationTicks{LogicWarpLaneComponent, "m_activationTicksRemaining"};
const game::ClassName LogicGlobals{"Logic", "Logic", "LogicGlobals"};
const game::FieldName WarpLaneActivationHrs{LogicGlobals, "WarpLaneActivationTimeHrs"};
const game::MethodName ItemUnderResearch{LogicResearchComponent, "GetItemUnderResearch", 0};
const game::FieldName ResearchItems{LogicResearchComponent, "m_lstResearchItems"};
const game::ClassName ResearchItem{LogicResearchComponent, "ResearchItem"};
const game::FieldName ResearchArtifact{ResearchItem, "Artifact"};
const game::FieldName TicksLeft{ResearchItem, "ticksLeft"};
const game::FieldName UnderResearch{ResearchItem, "isUnderResearch"};
const game::FieldName ReadyToCollect{ResearchItem, "readyToCollect"};
const game::FieldName PlayerName{names::LogicPlayer, "Name"};
const game::MethodName GetPlayerId{names::LogicPlayer, "get_Id", 0};
const game::MethodName GetXPManager{names::LogicHumanPlayer, "get_XPManager", 0};
const game::MethodName GetPremiumCurrency{names::LogicHumanPlayer, "get_PremiumCurrency", 0};
const game::FieldName AllianceLevel{names::LogicHumanPlayer, "AllianceLevel"};
const game::ClassName LogicXPManager{"Logic", "Logic", "LogicXPManager"};
const game::MethodName GetLevel{LogicXPManager, "GetLevel", 0};
const game::MethodName XPForLevel{LogicXPManager, "GetXPForLevel", 1};
const game::MethodName GetXP{LogicXPManager, "get_XP", 0};
const game::ClassName LogicAlliance{"Logic", "Logic", "LogicAlliance"};
const game::MethodName ModifyPassiveIncome{LogicAlliance, "ModifyPassiveIncomeAmount", 2};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::FieldName MaxBCStorage{LogicEconomyManager, "MaxBCStorage"};
const game::MethodName StoredFuelInt{LogicEconomyManager, "get_StoredFuelInt", 0};
const game::MethodName MaxFuelStorageInt{LogicEconomyManager, "get_MaxFuelStorageInt", 0};
const game::FieldName TotalBCPerHour{LogicEconomyManager, "TotalBCChangePerHr"};
const game::FieldName TotalFuelPerHour{LogicEconomyManager, "TotalFuelChangePerHr"};
const game::MethodName SecondsToHourlyDrop{LogicEconomyManager, "Client_GetSecondsRemainingForHourlyDrop", 0};
const game::FieldName ShipSlotsUsed{LogicEconomyManager, "ShipSlotsUsed"};
const game::FieldName MaxFleetSlots{LogicEconomyManager, "MaxFleetSlots"};
const game::FieldName ShipUpgradeLevel{LogicCapitalShip, "ShipUpgradeLevel"};

Object *Grid(Object *system) { return HexGrid.Read<Object *>(system); }
int NumberAt(Object *system, Vector2 position) {
    Object *cell = game::Run<Object *>(GetClosestCell, Grid(system), position);
    return home_star::Number(SectorQ.Read<int>(cell), SectorR.Read<int>(cell));
}
game::Refs Sectors(Object *system) {
    game::Refs sectors;
    for (Object *sector : ListItems(GridSectors.Read<game::List<Object *> *>(Grid(system)), "sectors")) {
        if (sector) sectors.push_back(sector);
    }
    return sectors;
}
Json Optional(const std::optional<std::string> &text) { return text ? Json(*text) : Json(); }
int TicksPerSecond() { return TicksPerSecondField.Read<int>(nullptr); }

// The shipments a planet, moon or building shows on its ring (ShipmentsInfoRing.UpdateShipmentIcons), as [how many,
// the most it holds, 1 when one is a paid crystal shipment, 1 when it cannot make more now], or null when it shows no
// ring: only the viewing player's own, while they make shipments. A shipment counts when the viewer may pick it up and
// it carries credits, or is a paid crystal shipment, and no artifact.
Json Shipments(Object *system, Object *holder, int64_t viewer) {
    if (!JobRefreshEnabled.Read<bool>(holder) || Owner(holder) != viewer) return Json();
    int most = IsRedStar(system) ? 4 : MaxShipments(holder);
    if (most <= 0) return Json();
    int64_t picker =
        game::Run<bool>(PlayerHasAccess, system, viewer) ? viewer : game::Run<int64_t>(FirstPlayerWithAccess, system);
    int count = 0;
    bool crystal = false;
    for (Object *job : ListItems(TradeJobs(holder), "shipments")) {
        int64_t restrict = RestrictPickup(job);
        if ((restrict != 0 &&restrict != picker) || ItemArtifactField.Read<Object *>(job)) continue;
        if (Reward(job) > 0 && ResourceType(job) == 0) {
            count++;
        } else if (game::Run<bool>(IsPaidCrystalShipment, job)) {
            count++;
            crystal = true;
        }
    }
    bool blocked =
        !game::CallVirtual<bool>(holder, CanGenerateNow) || !game::CallVirtual<bool>(holder, CanGenerateForArtifacts);
    return {count, most, crystal ? 1 : 0, blocked ? 1 : 0};
}

// A research station's slots and one row per artifact in them: [state, seconds left, Red Star level, module type,
// credit reward, research time in seconds], the state 0 queued, 1 under research, 2 ready to collect.
Json Research(Object *building) {
    Object *research = Component(building, LogicResearchComponent);
    if (!research) return Json();
    auto items = ListItems(ResearchItems.Read<game::List<Object *> *>(research), "research items");
    Json rows = Json::array();
    for (Object *item : items) {
        Object *job = ResearchArtifact.Read<Object *>(item);
        if (!job) continue;
        Object *artifact = ItemArtifactField.Read<Object *>(job);
        int state = ReadyToCollect.Read<bool>(item) ? 2 : UnderResearch.Read<bool>(item) ? 1 : 0;
        int researchTime = artifact ? TimeToResearch.Read<int>(artifact) : 0;
        int secondsLeft = state == 2   ? 0
                          : state == 1 ? std::max(TicksLeft.Read<int>(item), 0) / ConstTicksPerSecond
                                       : researchTime;
        rows.push_back({state, secondsLeft, (artifact ? ArtifactRSLevel.Read<int>(artifact) : -1) + 1,
                        artifact ? Json(game::EnumName(SlotTypes, ArtifactModuleType.Read<int>(artifact))) : Json(),
                        artifact ? CreditResearchReward.Read<int>(artifact) : 0, researchTime});
    }
    return {{"slots", (int)items.size()}, {"items", rows}};
}

// A building's level, whether it is at work, and its timers as the client fills its bar: construction [seconds left,
// seconds in all, the level it finishes at], a scan [hex, seconds left, seconds in all], and a warp lane hub's lane
// [the hub it is linked to, seconds left, seconds in all], the first two -1 for none.
Json Building(Object *system, Object *building, int64_t viewer) {
    Object *data = Data(building);
    if (data && !game::IsA(data, LogicSpaceBuildingData)) data = nullptr;
    Object *scanner = Component(building, LogicSectorScannerComponent);
    Object *lane = Component(building, LogicWarpLaneComponent);
    Object *research = Component(building, LogicResearchComponent);
    int level = game::Run<int>(BuildingUpgradeLevel, building);
    int scanSeconds = 3600;
    if (data && level >= 0) {
        auto *times = SectorUnlockTime.Read<game::List<int> *>(data);
        if (!times) throw std::invalid_argument("no list of scan times");
        if (level < times->size) scanSeconds = times->items->m_Items[level];
    }
    Json construction, scan, laneRow;
    if (IsUnderConstruction(building)) {
        construction = {game::Run<int>(RemainingBuildSeconds, building), game::Run<int>(TotalBuildSeconds, building),
                        level + 2};
    }
    int scoutTicks = scanner ? TicksForScout.Read<int>(scanner) : -1;
    if (scanner && scoutTicks >= 0) {
        scan = {home_star::Number(ScanSectorQ.Read<int>(scanner), ScanSectorR.Read<int>(scanner)),
                scoutTicks / TicksPerSecond(), scanSeconds};
    }
    if (lane) {
        int activation = ActivationTicks.Read<int>(lane);
        laneRow = {LinkedObjectId.Read<int>(lane), activation >= 0 ? activation / ConstTicksPerSecond : -1,
                   WarpLaneActivationHrs.Read<int>(Globals()) * 3600};
    }
    bool working = (scanner && scoutTicks > 0) || (research && game::Run<Object *>(ItemUnderResearch, research));
    return {{"id", ObjectId(building)},
            {"name", Optional(NameOfData(data))},
            {"level", level + 1},
            {"hex", NumberAt(system, Position(building))},
            {"construction", construction},
            {"scan", scan},
            {"working", working},
            {"shipments", Shipments(system, building, viewer)},
            {"research", Research(building)},
            {"lane", laneRow}};
}

// Where the strategic artifact is: aboard a ship, parked on a holder, or missing; the object it is on, that object's
// hex, and whether it is a ship docked at the research station, which would take it.
Json Strategic(Object *system, int64_t viewer) {
    auto place = strategic_artifact::Find(system, viewer);
    Object *on = place.ship ? place.ship : place.holder ? place.holder : place.station;
    return {
        {"where", place.ship      ? "ship"
                  : place.holder  ? "holder"
                  : place.station ? "station"
                                  : "missing"},
        {"id", on ? Json(ObjectId(on)) : Json()},
        {"hex", on ? Json(NumberAt(system, Position(on))) : Json()},
        {"atResearchStation", place.station != nullptr || strategic_artifact::AtResearchStation(system, place.ship)}};
}

// The HUD's numbers: the level and the share of it done, credits and hydrogen against their storage, the hourly
// income and the seconds to its next payment, crystals and ship slots.
Json Player(Object *player) {
    Object *xp = game::Run<Object *>(GetXPManager, player);
    int level = game::Run<int>(GetLevel, xp);
    int from = game::RunStatic<int>(XPForLevel, level), to = game::RunStatic<int>(XPForLevel, level + 1);
    Object *economy = Economy(player);
    int alliance = AllianceLevel.Read<int>(player);
    auto *name = PlayerName.Read<game::String *>(player);
    // Math.Round(value, 4), halves to even.
    double share =
        to > from ? std::nearbyint((game::Run<int>(GetXP, xp) - from) / (double)(to - from) * 10000) / 10000 : 1.0;
    return {
        {"name", name ? Json(game::Text(name)) : Json()},
        {"level", level + 1},
        {"xp", share},
        {"credits", StoredCredits(player)},
        {"creditCap", MaxBCStorage.Read<int>(economy)},
        {"hydrogen", game::Run<int>(StoredFuelInt, economy)},
        {"hydrogenCap", game::Run<int>(MaxFuelStorageInt, economy)},
        {"creditsPerHour", game::RunStatic<int>(ModifyPassiveIncome, TotalBCPerHour.Read<int>(economy), alliance)},
        {"hydrogenPerHour", game::RunStatic<int>(ModifyPassiveIncome, TotalFuelPerHour.Read<int>(economy), alliance)},
        {"nextIncomeSeconds", game::Run<int>(SecondsToHourlyDrop, economy)},
        {"crystals", game::Run<int>(GetPremiumCurrency, player)},
        {"ships", ShipSlotsUsed.Read<int>(economy)},
        {"shipSlots", MaxFleetSlots.Read<int>(economy)}};
}

}  // namespace

Json State(Object *system, Object *player, double seconds) {
    int64_t owner = OwnerPlayerId.Read<int64_t>(system);
    int64_t viewer = player ? game::Run<int64_t>(GetPlayerId, player) : owner;
    game::Refs sectors = Sectors(system);
    game::Refs buildings;
    for (Object *sector : sectors) {
        for (Object *building : SortedValues(SortedBuildings.Read<Object *>(sector))) buildings.push_back(building);
    }
    Json sectorRows = Json::array();
    for (Object *sector : sectors) {
        int q = SectorQ.Read<int>(sector), r = SectorR.Read<int>(sector);
        int state = game::Run<bool>(IsVisibleByPlayer, sector, owner)       ? Explored
                    : game::Run<bool>(CanBeUnlocked, sector, system, owner) ? Scannable
                                                                            : Hidden;
        sectorRows.push_back({q, r, home_star::Number(q, r), state, home_star::SectorType(sector)});
    }
    Json buildingRows = Json::array();
    for (Object *building : buildings) buildingRows.push_back(Building(system, building, viewer));
    Object *anomaly = BSAnomaly.Read<Object *>(system);
    Json anomalyAt;
    if (anomaly) anomalyAt = {Position(anomaly).x, Position(anomaly).y};
    game::Refs statics = StaticObjects(system);
    Json planets = Json::array(), moons = Json::array(), asteroids = Json::array();
    for (Object *planet : statics) {
        if (!game::IsA(planet, LogicPlanet)) continue;
        planets.push_back({{"id", ObjectId(planet)},
                           {"name", Optional(NameOfData(game::Run<Object *>(GetPlanetData, planet)))},
                           {"level", game::Run<int>(PlanetUpgradeLevel, planet) + 1},
                           {"owned", Owner(planet) != 0},
                           {"hex", NumberAt(system, Position(planet))},
                           {"shipments", Shipments(system, planet, viewer)}});
    }
    // A moon goes round its planet (LogicOrbitComponent): its angle in whole degrees moves 359 a period, and it sits at
    // the centre plus the radius at that angle, anticlockwise.
    for (Object *moon : statics) {
        if (!game::IsA(moon, LogicMoon)) continue;
        Object *orbit = game::Run<Object *>(GetOrbitComponent, moon);
        Vector2 centre = game::Run<Vector2>(OrbitCenter, orbit);
        moons.push_back({{"id", ObjectId(moon)},
                         {"x", Position(moon).x},
                         {"y", Position(moon).y},
                         {"size", game::Run<int>(GetMoonSize, moon)},
                         {"planet", OrbitingPlanetId.Read<int>(moon)},
                         {"centre", {centre.x, centre.y}},
                         {"radius", game::Run<int>(OrbitRadius, orbit)},
                         {"angle", game::Run<int>(RotationAngle, orbit)},
                         {"period", game::Run<int>(PeriodInSeconds, orbit)},
                         {"shipments", Shipments(system, moon, viewer)}});
    }
    for (Object *field : statics) {
        if (game::IsA(field, LogicAsteroidField))
            asteroids.push_back({ObjectId(field), game::Run<int>(HydroRemainingInteger, field, viewer)});
    }
    game::Refs ships = SortedValues(SortedShips.Read<Object *>(system));
    Json miners = Json::array(), cargo = Json::array(), artifacts = Json::array(), drones = Json::array();
    for (Object *miner : ships) {
        if (Owner(miner) != viewer) continue;
        Object *mining = Component(miner, LogicMiningComponent);
        if (!mining) continue;
        miners.push_back({{"id", ObjectId(miner)},
                          {"text", objects::DescribeMiner(system, miner)},
                          {"program", objects::ProgramHexes(miner)},
                          {"busy", objects::MinerBusy(miner)},
                          {"hydrogen",
                           {CarriedHydrogen.Read<int>(mining) / FuelFPUnit(),
                            game::Run<int>(TotalHydroCapacity, mining) / FuelFPUnit()}}});
    }
    for (Object *ship : ships) {
        if (Owner(ship) != viewer) continue;
        int used = 0, total = 0;
        game::Run<void>(GetTradeJobCapacity, ship, &used, &total);
        int shipments = 0;
        for (Object *job : ListItems(CarriedJobs.Read<game::List<Object *> *>(ship), "carried jobs")) {
            if (!ItemArtifactField.Read<Object *>(job)) shipments++;
        }
        if (total > 0) cargo.push_back({ObjectId(ship), used, total, shipments});
    }
    for (Object *ship : ships) {
        if (Owner(ship) != viewer) continue;
        for (Object *job : ListItems(CarriedJobs.Read<game::List<Object *> *>(ship), "carried jobs")) {
            if (!IsArtifactButNotRelic(job)) continue;
            artifacts.push_back({ObjectId(ship), ArtifactModuleType.Read<int>(ItemArtifactField.Read<Object *>(job)),
                                 SlotsUsed(job), EverBoosted.Read<bool>(job) ? 1 : 0,
                                 strategic_artifact::Is(job) ? 1 : 0});
        }
    }
    for (Object *ship : ships) {
        Object *handler = AIHandler.Read<Object *>(ship);
        if (Owner(ship) != viewer || !handler || !game::IsA(handler, LogicShipmentDroneAIHandler)) continue;
        drones.push_back(
            {ObjectId(ship), HydroOnBoard.Read<int>(handler), DroneLifetimeTicks.Read<int>(ship) / TicksPerSecond()});
    }
    return {{"t", seconds},
            {"counter", home_star::Counter(system)},
            {"player", player ? Player(player) : Json()},
            {"sectors", sectorRows},
            {"buildings", buildingRows},
            {"anomaly", anomalyAt},
            {"planets", planets},
            {"moons", moons},
            {"asteroids", asteroids},
            {"miners", miners},
            {"cargo", cargo},
            {"artifacts", artifacts},
            {"strategic", Strategic(system, viewer)},
            {"drones", drones}};
}

std::string Document(bool live, int64_t updatedMs, const std::string &source, const std::vector<std::string> &status,
                     Object *system, Object *player, const replay::Recorder &replay, int64_t starId,
                     const Json &nextScan, const Json &levers, const Json &controls) {
    Json document = {{"live", live},
                     {"updated", updatedMs},
                     {"source", source},
                     {"status", status},
                     {"home", State(system, player, replay.Now())},
                     {"nextScan", nextScan},
                     {"levers", levers},
                     {"controls", controls},
                     {"replay", replay.ToJson(starId)}};
    return document.dump();
}

}  // namespace hades::pilot::home_view
