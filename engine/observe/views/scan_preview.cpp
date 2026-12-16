// What the next scan needs follows the game's own rules:
// - a new scanner is the next level of its kind (SeparateBuildingPerLevel), at the cost, build time and Red Star level
//   of the scanners already built (LogicSolarSystem's build check, RSLevelReq); the Red Star level is the home star's
//   Red Star scanner's (GetOwnerPlayerBuilding(GetRedStarScanner()));
// - the scan costs and takes its scanner level's SectorUnlockCost and SectorUnlockTime;
// - a planet found is colonised at its planet type's ColonizeCost;
// - each payment must fit the credit cap, so the cap must reach the largest; planet upgrades raise it, each by its next
//   level's storage (GetBCStorageForPlanet), cheapest storage per credit first among those the Red Star level allows
//   (GetRsLevelRequiredForPlanetUpgrade);
// - what the scan reveals is a row of yellow_star_sectors at the lowest level with rows unused in the star
//   (LogicYellowStarSectorData.GetRandomYellowStarSectorAtLowestUnusedLevel); among several, the random counter
//   decides.
#include "scan_preview.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "replay.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <tuple>

namespace hades::pilot::scan_preview {

namespace {

using game::Object;
using namespace objects;
using service::Json;

constexpr int FirstScan = 5;

const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName ScanSectorQ{LogicSectorScannerComponent, "m_sectorQ"};
const game::FieldName ScanSectorR{LogicSectorScannerComponent, "m_sectorR"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::FieldName OwnerPlayerId{names::LogicSolarSystem, "OwnerPlayerId"};
const game::FieldName SolarSystemId{names::LogicSolarSystem, "SolarSystemID"};
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::FieldName SortedStaticObjects{names::LogicSolarSystem, "SortedStaticObjects"};
const game::MethodName GetOwnerPlayerBuilding{names::LogicSolarSystem, "GetOwnerPlayerBuilding", 2};
const game::MethodName CreateNewRandom{names::LogicSolarSystem, "CreateNewRandom", 0};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::MethodName GetSector{LogicHexGridMap, "GetSector", 2};
const game::MethodName GetClosestCell{LogicHexGridMap, "GetClosestCell", 1};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName SortedBuildings{LogicSector, "SortedBuildings"};
const game::MethodName IsVisibleByPlayer{LogicSector, "IsVisibleByPlayer", 1};
const game::MethodName ExpandSector{LogicSector, "ExpandYellowStarSectorWithLowestAvailableSectorData", 1};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::MethodName GetRedStarScanner{LogicDataTables, "GetRedStarScanner", 0};
const game::MethodName GetPlanetByName{LogicDataTables, "GetPlanetByName", 1};
const game::FieldName PlanetLevelsTable{LogicDataTables, "m_planetLevelsTable"};
const game::FieldName YellowStarSectors{LogicDataTables, "m_lstYellowStarSectors"};
const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
const game::MethodName GetNumLevels{LogicData, "get_NumLevels", 0};
const game::ClassName LogicSpaceBuildingData{"Logic", "Logic", "LogicSpaceBuildingData"};
const game::FieldName SeparateBuildingPerLevel{LogicSpaceBuildingData, "SeparateBuildingPerLevel"};
const game::FieldName Costs{LogicSpaceBuildingData, "m_costs"};
const game::FieldName ConstructionTimeSeconds{LogicSpaceBuildingData, "m_ConstructionTimeSeconds"};
const game::FieldName RSLevelReq{LogicSpaceBuildingData, "RSLevelReq"};
const game::FieldName SectorUnlockCost{LogicSpaceBuildingData, "SectorUnlockCost"};
const game::FieldName SectorUnlockTime{LogicSpaceBuildingData, "SectorUnlockTime"};
const game::ClassName LogicBuySpaceBuildingCommand{"Logic", "Logic", "LogicBuySpaceBuildingCommand"};
const game::MethodName NumSimilarBuildings{LogicBuySpaceBuildingCommand, "GetNumSimilarBuildingsInSolarSystem", 3};
const game::MethodName BuildingCost{LogicBuySpaceBuildingCommand, "GetBuildingCost", 3};
const game::MethodName BuildingConstructionTime{LogicBuySpaceBuildingCommand, "GetBuildingConstructionTime", 4};
const game::MethodName RemainingBuildSeconds{LogicSpaceBuilding, "GetRemainingConstructionOrUpgradeTimeInSeconds", 0};
const game::MethodName BuildingUpgradeLevel{LogicSpaceBuilding, "get_UpgradeLevel", 0};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::MethodName PlanetUpgradeLevel{LogicPlanet, "get_UpgradeLevel", 0};
const game::FieldName TicksLeftToColonizeOrUpgrade{LogicPlanet, "m_ticksLeftToColonizeOrUpgrade"};
const game::MethodName GetPlanetData{LogicPlanet, "getPlanetData", 0};
const game::MethodName GetPlanetSize{LogicPlanet, "get_PlanetSize", 0};
const game::ClassName LogicPlanetData{"Logic", "Logic", "LogicPlanetData"};
const game::FieldName ColonizeCost{LogicPlanetData, "ColonizeCost"};
const game::FieldName PlanetAppearanceModels{LogicPlanetData, "AppearanceModels"};
const game::ClassName LogicGlobals{"Logic", "Logic", "LogicGlobals"};
const game::MethodName RsLevelForPlanetUpgrade{LogicGlobals, "GetRsLevelRequiredForPlanetUpgrade", 1};
const game::MethodName BCStorageForPlanet{LogicGlobals, "GetBCStorageForPlanet", 2};
const game::MethodName CostForPlanetUpgrade{LogicGlobals, "GetCostForPlanetUpgrade", 1};
const game::MethodName PlanetUpgradeTime{LogicGlobals, "GetPlanetUpgradeTime", 1};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::FieldName MaxBCStorage{LogicEconomyManager, "MaxBCStorage"};
const game::ClassName LogicYellowStarSectorData{"Logic", "Logic", "LogicYellowStarSectorData"};
const game::MethodName GetPlanetTypes{LogicYellowStarSectorData, "get_PlanetTypes", 0};
const game::FieldName NumMoons{LogicYellowStarSectorData, "NumMoons"};
const game::FieldName AsteroidsMax{LogicYellowStarSectorData, "AsteroidsMax"};
const game::FieldName HydrogenPerDay{LogicYellowStarSectorData, "HydrogenPerDay"};
const game::FieldName NumBases{LogicYellowStarSectorData, "NumBases"};
const game::FieldName BaseType{LogicYellowStarSectorData, "BaseType"};
const game::FieldName SectorBSAnomaly{LogicYellowStarSectorData, "BSAnomaly"};
const game::FieldName Weight{LogicYellowStarSectorData, "Weight"};
const game::FieldName MinScannerLevel{LogicYellowStarSectorData, "MinScannerLevel"};
const game::ClassName LogicCerberusStationData{"Logic", "Logic", "LogicCerberusStationData"};
const game::FieldName StationModel{LogicCerberusStationData, "Model"};
const game::ClassName LogicCerberusStation{"Logic", "Logic", "LogicCerberusStation"};
const game::ClassName LogicMoon{"Logic", "Logic", "LogicMoon"};
const game::MethodName GetMoonSize{LogicMoon, "get_MoonSize", 0};
const game::ClassName LogicAsteroidField{"Logic", "Logic", "LogicAsteroidField"};
const game::MethodName HydroRemainingFP3{LogicAsteroidField, "HydroQuantityRemainingFP3ForPlayer", 1};
const game::FieldName ShipUpgradeLevel{LogicCapitalShip, "ShipUpgradeLevel"};
const game::ClassName LogicCapitalShipData{"Logic", "Logic", "LogicCapitalShipData"};
const game::FieldName ShipModels{LogicCapitalShipData, "Models"};
const game::FieldName ModelScale{LogicCapitalShipData, "ModelScale"};

std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return text;
}

Json Text(const std::optional<std::string> &text) { return text ? Json(*text) : Json(); }

Object *Grid(Object *system) { return HexGrid.Read<Object *>(system); }
Object *SectorAt(Object *system, int q, int r) { return game::Run<Object *>(GetSector, Grid(system), q, r); }
Object *CellAt(Object *system, Vector2 position) { return game::Run<Object *>(GetClosestCell, Grid(system), position); }
int NumberOf(Object *sector) { return home_star::Number(SectorQ.Read<int>(sector), SectorR.Read<int>(sector)); }
Object *Scanner(Object *building) { return Component(building, LogicSectorScannerComponent); }

game::Refs Buildings(Object *system) {
    game::Refs buildings;
    for (Object *sector : ListItems(GridSectors.Read<game::List<Object *> *>(Grid(system)), "sectors")) {
        if (!sector) continue;
        for (Object *building : SortedValues(SortedBuildings.Read<Object *>(sector))) buildings.push_back(building);
    }
    return buildings;
}

std::vector<std::string> PlanetTypes(Object *row) {
    return Strings(game::CallVirtual<game::Array<game::String *> *>(row, GetPlanetTypes));
}

Object *PlanetData(Object *planet) { return game::Run<Object *>(GetPlanetData, planet); }
Object *PlanetByName(const std::string &name) {
    return game::Run<Object *>(GetPlanetByName, Tables(), game::NewString(name));
}

// The schedule as last read, kept until the file's write time changes.
std::mutex scheduleLock;
std::optional<std::string> cachedPath;
std::filesystem::file_time_type cachedTime;
std::optional<std::vector<Json>> schedule;

// File.GetLastWriteTimeUtc gives a fixed time for a file that does not exist, so a missing file is read once.
std::optional<std::vector<Json>> Schedule(const std::string &path) {
    ::hades::game::LockGuard guard(scheduleLock);
    std::error_code error;
    auto written = std::filesystem::last_write_time(path, error);
    if (error) written = std::filesystem::file_time_type::min();
    if (!cachedPath || path != *cachedPath || written != cachedTime) {
        schedule.reset();
        if (std::filesystem::exists(path, error)) {
            std::ifstream file(path);
            std::stringstream text;
            text << file.rdbuf();
            Json json = Json::parse(text.str(), nullptr, false);
            if (json.is_discarded() || !json.is_array()) return std::nullopt;
            std::vector<Json> entries;
            for (const auto &entry : json) {
                if (!entry.is_array()) return std::nullopt;
                entries.push_back(entry);
            }
            schedule = entries;
        }
        cachedPath = path;
        cachedTime = written;
    }
    return schedule;
}

// The game's choice of rows for the next scan: a fixed row (weight 100) first in table order, else every unused row
// at the lowest MinScannerLevel with any unused.
game::Refs Candidates(const std::set<int> &used) {
    game::Refs rows;
    for (Object *row : ListItems(YellowStarSectors.Read<game::List<Object *> *>(Tables()), "yellow star sectors")) {
        if (used.count(DataIndex(row))) continue;
        if (Weight.Read<int>(row) >= 100) return {row};
        if (rows.empty() || MinScannerLevel.Read<int>(rows[0]) == MinScannerLevel.Read<int>(row)) rows.push_back(row);
    }
    return rows;
}

std::string Kind(Object *row) {
    return SectorBSAnomaly.Read<bool>(row) ? "A"
           : !PlanetTypes(row).empty()     ? "P"
           : NumBases.Read<int>(row) > 0   ? "B"
                                           : "E";
}

// The layout last made, and what it was made for.
std::mutex layoutLock;
std::tuple<int64_t, int, int, int> layoutKey{0, 0, 0, 0};
Json layout;

// What the hex would hold if it were revealed with the star's random counter at `revealAt`, the scan job's planned
// counter, or where it is now: the game's own reveal (LogicSector.ExpandYellowStarSectorWithLowestAvailableSectorData)
// run on a copy of the star, its counter first rolled on to `revealAt`. Made again only when the counter shown, the
// hex or the star's objects change.
Json Layout(Object *system, int hex, std::optional<int> revealAt) {
    int now = home_star::Counter(system);
    int counter = revealAt && *revealAt > now ? *revealAt : now;
    auto key = std::tuple{SolarSystemId.Read<int64_t>(system), hex, counter, (int)StaticObjects(system).size()};
    ::hades::game::LockGuard guard(layoutLock);
    if (key == layoutKey) return layout;
    layoutKey = key;
    layout = Json();
    auto cell = home_star::Cell(hex).value();
    game::Handle copy(home_star::Copy(system));
    for (int roll = now; roll < counter; roll++) game::Run<Object *>(CreateNewRandom, copy.Get());
    std::set<int> staticsBefore, shipsBefore;
    for (Object *item : StaticObjects(copy.Get())) staticsBefore.insert(ObjectId(item));
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(copy.Get()))) shipsBefore.insert(ObjectId(ship));
    game::Run<void>(ExpandSector, SectorAt(copy.Get(), cell.first, cell.second), copy.Get());
    game::Refs added;
    for (Object *item : StaticObjects(copy.Get())) {
        if (!staticsBefore.count(ObjectId(item))) added.push_back(item);
    }
    int64_t owner = OwnerPlayerId.Read<int64_t>(system);
    Json planets = Json::array(), moons = Json::array(), asteroids = Json::array(), bases = Json::array();
    for (Object *item : added) {
        Vector2 at = Position(item);
        if (game::IsA(item, LogicPlanet)) {
            planets.push_back({{"x", at.x},
                               {"y", at.y},
                               {"model", Text(replay::PlanetModel(item))},
                               {"size", game::Run<int>(GetPlanetSize, item)}});
        }
    }
    for (Object *item : added) {
        Vector2 at = Position(item);
        if (game::IsA(item, LogicMoon))
            moons.push_back({{"x", at.x}, {"y", at.y}, {"size", game::Run<int>(GetMoonSize, item)}});
    }
    for (Object *item : added) {
        Vector2 at = Position(item);
        if (game::IsA(item, LogicAsteroidField)) {
            asteroids.push_back(
                {{"x", at.x}, {"y", at.y}, {"hydro", game::Run<int>(HydroRemainingFP3, item, owner) / FuelFPUnit()}});
        }
    }
    for (Object *item : added) {
        Vector2 at = Position(item);
        if (game::IsA(item, LogicCerberusStation)) {
            Object *data = Data(item);
            std::optional<std::string> model;
            if (data && game::IsA(data, LogicCerberusStationData)) {
                auto *text = StationModel.Read<game::String *>(data);
                if (text) model = game::Text(text);
            }
            bases.push_back({{"x", at.x}, {"y", at.y}, {"model", Text(model)}, {"name", Text(NameOfData(data))}});
        }
    }
    Json ships = Json::array();
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(copy.Get()))) {
        if (shipsBefore.count(ObjectId(ship))) continue;
        Object *data = ShipData(ship);
        int level = std::max(0, ShipUpgradeLevel.Read<int>(ship));
        auto models = ListItems(ShipModels.Read<game::List<game::String *> *>(data), "ship models");
        Vector2 at = Position(ship);
        Json model = models.empty() ? Json() : Json(game::Text(models[std::min(level, (int)models.size() - 1)]));
        ships.push_back({{"x", at.x},
                         {"y", at.y},
                         {"name", Text(NameOfData(data))},
                         {"level", level + 1},
                         {"model", model},
                         {"scale", ModelScale.Read<int>(data)}});
    }
    layout = {{"counter", counter}, {"planned", counter != now}, {"planets", planets},
              {"moons", moons},     {"asteroids", asteroids},    {"bases", bases},
              {"ships", ships}};
    return layout;
}

Json Describe(Object *system, Object *player, const game::Refs &buildings, int number, const std::string &type, int hex,
              int scannerLevel, std::optional<int> buildHex, const std::optional<Planned> &scanPlan) {
    int64_t owner = OwnerPlayerId.Read<int64_t>(system);
    Object *globals = Globals();
    game::Refs scanners;
    for (Object *building : buildings) {
        if (Scanner(building) && Owner(building) == owner) scanners.push_back(building);
    }
    Object *scannerData = nullptr;
    for (Object *scanner : scanners) {
        Object *data = Data(scanner);
        if (data && game::IsA(data, LogicSpaceBuildingData)) {
            scannerData = data;
            break;
        }
    }
    Object *redStarScanner =
        game::Run<Object *>(GetOwnerPlayerBuilding, system, game::Run<Object *>(GetRedStarScanner, Tables()), false);
    int redStarLevel = redStarScanner ? game::Run<int>(BuildingUpgradeLevel, redStarScanner) + 1 : 0;
    Object *economy = Economy(player);
    int numLevels = scannerData ? game::Run<int>(GetNumLevels, scannerData) : 1;

    // The scanner that runs the scan: one of the plan's level in buildHex, or already built.
    Json scanner;
    int buildCost = 0;
    if (buildHex && scannerData) {
        int site = *buildHex;
        Object *there = nullptr;
        for (Object *building : scanners) {
            if (NumberOf(CellAt(system, Position(building))) == site) {
                there = building;
                break;
            }
        }
        // A new scanner's level, cost and build time as the game's build command works them out
        // (LogicBuySpaceBuildingCommand: each scanner built makes the next one a level higher).
        int step = there ? std::min(scannerLevel - 1, numLevels - 1)
                   : SeparateBuildingPerLevel.Read<bool>(scannerData)
                       ? std::min(numLevels - 1, game::RunStatic<int>(NumSimilarBuildings, scannerData, system, owner))
                       : 0;
        std::string state = !there ? "build" : IsUnderConstruction(there) ? "building" : "built";
        buildCost = !there ? game::RunStatic<int>(BuildingCost, scannerData, system, owner) : 0;
        int cost = !there ? buildCost : ListAt(Costs.Read<game::List<int> *>(scannerData), step, "scanner costs");
        int seconds = !there
                          ? game::RunStatic<int>(BuildingConstructionTime, scannerData, system, owner, false)
                          : ListAt(ConstructionTimeSeconds.Read<game::List<int> *>(scannerData), step, "build times");
        int secondsLeft = there && IsUnderConstruction(there) ? game::Run<int>(RemainingBuildSeconds, there) : 0;
        scanner = {{"level", step + 1},
                   {"hex", site},
                   {"state", state},
                   {"cost", cost},
                   {"seconds", seconds},
                   {"secondsLeft", secondsLeft},
                   {"redStarLevel", ListAt(RSLevelReq.Read<game::List<int> *>(scannerData), step, "Red Star levels")}};
    }
    int scanStep = std::min(scannerLevel - 1, numLevels - 1);
    int scanCost =
        scannerData ? ListAt(SectorUnlockCost.Read<game::List<int> *>(scannerData), scanStep, "scan costs") : 0;
    int scanSeconds =
        scannerData ? ListAt(SectorUnlockTime.Read<game::List<int> *>(scannerData), scanStep, "scan times") : 0;

    // The rows the scan can reveal, those of the planned type first.
    game::Refs candidates = Candidates(home_star::SectorsInUse(system));
    game::Refs planned;
    Json others = Json::array();
    for (Object *row : candidates) {
        if (Kind(row) == type) planned.push_back(row);
    }
    for (Object *row : candidates) {
        if (Kind(row) != type) others.push_back(Text(NameOfData(row)));
    }
    int colonise = 0;
    if (type == "P") {
        for (Object *row : planned) {
            for (const std::string &name : PlanetTypes(row)) {
                Object *planet = PlanetByName(name);
                colonise = std::max(colonise, planet ? ColonizeCost.Read<int>(planet) : 0);
            }
        }
    }

    // The credit cap the largest payment needs, and the planet upgrades that reach it.
    int storageNeeded = std::max({buildCost, scanCost, colonise});
    int creditCap = MaxBCStorage.Read<int>(economy);
    int shortBy = std::max(0, storageNeeded - creditCap);
    game::Refs planets;
    for (Object *item : StaticObjects(system)) {
        if (game::IsA(item, LogicPlanet) && Owner(item) == owner) planets.push_back(item);
    }
    objects::RefMap<int> levels;
    for (Object *planet : planets) {
        levels[planet] =
            game::Run<int>(PlanetUpgradeLevel, planet) + (TicksLeftToColonizeOrUpgrade.Read<int>(planet) > 0 ? 1 : 0);
    }
    int levelCount = PlanetLevelsTable.Read<game::List<Object *> *>(Tables())->size;
    auto storage = [&](int level, Object *planet) {
        return game::Run<int>(BCStorageForPlanet, globals, level, PlanetData(planet));
    };
    Json upgrades = Json::array();
    while (shortBy > 0) {
        Object *best = nullptr;
        double bestRatio = 0;
        for (Object *planet : planets) {
            int next = levels[planet] + 1;
            int required = game::Run<int>(RsLevelForPlanetUpgrade, globals, next);
            if (next >= levelCount || (required > 0 && required > redStarLevel)) continue;
            int gain = storage(next, planet) - storage(levels[planet], planet);
            double ratio = gain / (double)std::max(1, game::Run<int>(CostForPlanetUpgrade, globals, next));
            if (gain > 0 && ratio > bestRatio) {
                best = planet;
                bestRatio = ratio;
            }
        }
        if (!best) break;
        int to = levels[best] + 1;
        int gained = storage(to, best) - storage(levels[best], best);
        upgrades.push_back({{"planet", Text(NameOfData(PlanetData(best)))},
                            {"hex", NumberOf(CellAt(system, Position(best)))},
                            {"from", levels[best] + 1},
                            {"to", to + 1},
                            {"cost", game::Run<int>(CostForPlanetUpgrade, globals, to)},
                            {"seconds", game::Run<int>(PlanetUpgradeTime, globals, to)},
                            {"storage", gained}});
        shortBy -= gained;
        levels[best] = to;
    }

    Json rows = Json::array();
    for (Object *row : planned) {
        std::vector<std::string> types = PlanetTypes(row);
        int moons = 0;
        if (auto *counts = NumMoons.Read<game::Array<int> *>(row)) {
            for (size_t i = 0; i < counts->capacity; i++) moons += counts->m_Items[i];
        }
        Object *baseType = BaseType.Read<Object *>(row);
        std::optional<std::string> baseModel;
        if (baseType) {
            if (auto *model = StationModel.Read<game::String *>(baseType)) baseModel = game::Text(model);
        }
        std::optional<std::string> planetModel;
        for (const std::string &name : types) {
            Object *planet = PlanetByName(name);
            auto models =
                Strings(planet ? PlanetAppearanceModels.Read<game::Array<game::String *> *>(planet) : nullptr);
            if (!models.empty()) {
                planetModel = Lower(models[0]);
                break;
            }
        }
        rows.push_back({{"name", Text(NameOfData(row))},
                        {"planets", types},
                        {"moons", moons},
                        {"asteroids", AsteroidsMax.Read<int>(row)},
                        {"hydrogenPerDay", HydrogenPerDay.Read<int>(row)},
                        {"bases", NumBases.Read<int>(row)},
                        {"baseModel", Text(baseModel)},
                        {"planetModel", Text(planetModel)}});
    }
    std::string typeName = type == "P"   ? "planet"
                           : type == "B" ? "base"
                           : type == "E" ? "empty"
                           : type == "A" ? "anomaly"
                                         : type;
    Json plannedJson;
    if (scanPlan) {
        plannedJson = {{"counter", scanPlan->Counter},
                       {"started", scanPlan->Started},
                       {"finish", scanPlan->FinishAt ? Json(utc::UnixMilliseconds(*scanPlan->FinishAt)) : Json()}};
    }
    return {{"scan", number},
            {"hex", hex},
            {"type", typeName},
            {"rows", rows},
            {"others", others},
            {"scanner", scanner},
            {"scannerLevel", scannerLevel},
            {"scanCost", scanCost},
            {"scanSeconds", scanSeconds},
            {"colonise", colonise},
            {"credits", StoredCredits(player)},
            {"creditCap", creditCap},
            {"redStarLevel", redStarLevel},
            {"storageNeeded", storageNeeded},
            {"upgrades", upgrades},
            {"shortAfterUpgrades", std::max(0, shortBy)},
            {"layout", Layout(system, hex, scanPlan ? std::optional(scanPlan->Counter) : std::nullopt)},
            {"planned", plannedJson}};
}

}  // namespace

Json Next(Object *system, Object *player, const std::optional<std::string> &planFolder,
          const std::optional<Planned> &planned) {
    if (!planFolder || !system || !player) return Json();
    auto entries = Schedule((std::filesystem::path(*planFolder) / "schedule.json").string());
    if (!entries) return Json();
    int64_t owner = OwnerPlayerId.Read<int64_t>(system);
    game::Refs buildings = Buildings(system);
    std::set<int> scanning;
    for (Object *building : home_star::ScannersScanning(system)) {
        Object *scan = Scanner(building);
        scanning.insert(home_star::Number(ScanSectorQ.Read<int>(scan), ScanSectorR.Read<int>(scan)));
    }
    for (size_t index = 0; index < entries->size(); index++) {
        const Json &entry = (*entries)[index];
        int hex = entry.at(1).get<int>();
        auto cell = home_star::Cell(hex);
        Object *sector = cell ? SectorAt(system, cell->first, cell->second) : nullptr;
        bool plannedHere = planned && planned->Hex == hex;
        if (!sector || game::Run<bool>(IsVisibleByPlayer, sector, owner) || (scanning.count(hex) && !plannedHere))
            continue;
        std::optional<int> buildHex;
        if (entry.size() > 3 && entry.at(3).is_number()) buildHex = entry.at(3).get<int>();
        return Describe(system, player, buildings, FirstScan + (int)index, entry.at(0).get<std::string>(), hex,
                        entry.at(2).get<int>(), buildHex, plannedHere ? planned : std::nullopt);
    }
    return Json();
}

}  // namespace hades::pilot::scan_preview
