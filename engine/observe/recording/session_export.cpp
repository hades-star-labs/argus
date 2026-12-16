#include "session_export.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"
#include "rebuild.hpp"

#include <algorithm>
#include <fstream>

namespace hades::pilot::session_export {

namespace {

using game::Object;
using service::Json;

// LogicTime.CONST_TicksPerSecond, which C# code has compiled in.
int TicksPerSecondConstant() {
    static const game::ClassName LogicTime{"Logic", "Logic", "LogicTime"};
    static const game::FieldName Constant{LogicTime, "CONST_TicksPerSecond"};
    static const int value = Constant.Constant<int>();
    return value;
}

const game::ClassName SolarSystemData{"Logic", "Logic", "LogicMessageSolarSystemData"};
const game::FieldName SnapshotStar{SolarSystemData, "m_solarSystemId"};
const game::FieldName SnapshotBinary{SolarSystemData, "m_solarSystemBinaryCompressed"};
const game::ClassName FullPlayerUpdate{"Logic", "Logic", "LogicMessageFullPlayerUpdate"};
const game::FieldName FullPlayerId{FullPlayerUpdate, "m_playerId"};
const game::FieldName FullPlayerBinary{FullPlayerUpdate, "m_playerBinary"};
const game::ClassName Compression{"Logic", "Logic", "Compression"};
const game::MethodName Decompress{Compression, "Decompress", 2};
const game::ClassName ByteBuffer{"Logic", "FlatBuffers", "ByteBuffer"};
const game::MethodName NewByteBuffer{ByteBuffer, ".ctor", {"System.Byte[]"}};

// The star.
const game::MethodName NewSolarSystem{names::LogicSolarSystem, ".ctor", {"System.Int64"}};
const game::MethodName SystemLoadFromFB{names::LogicSolarSystem, "LoadFromFB", {"FlatBuffers.ByteBuffer"}};
const game::FieldName QuantumStar{names::LogicSolarSystem, "QuantumStar"};
const game::FieldName CustomStarType{names::LogicSolarSystem, "CustomStarType"};
const game::FieldName GenLevel{names::LogicSolarSystem, "SolarSystemGenLevel"};
const game::MethodName IsDarkRedStar{names::LogicSolarSystem, "get_IsDarkRedStar", 0};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::MethodName CurrentActualTick{names::LogicSolarSystem, "get_CurrentActualTick", 0};
const game::FieldName RedStarStats{names::LogicSolarSystem, "RedStarStats"};
const game::ClassName LogicRedStarMissionStats{"Logic", "Logic", "LogicRedStarMissionStats"};
const game::FieldName DestroyerSpawnTicks{LogicRedStarMissionStats, "m_destroyerSpawnTicks"};
const game::FieldName DestroyersSpawned{LogicRedStarMissionStats, "m_numDestroyersSpawnedSoFar"};
const game::FieldName RandomMapSpawns{LogicRedStarMissionStats, "m_lstRandomMapSpawns"};
const game::ClassName LogicQuantumStarInstanceData{"Logic", "Logic", "LogicQuantumStarInstanceData"};
const game::FieldName QuantumStarLevel{LogicQuantumStarInstanceData, "StarLevel"};
const game::FieldName QuantumAlliance{LogicQuantumStarInstanceData, "AllianceID"};
const game::FieldName QuantumGates{LogicQuantumStarInstanceData, "CachedGatesByOwnerPlayerID"};
const game::ClassName LogicQuantumStarIncomingGate{"Logic", "Logic", "LogicQuantumStarIncomingGate"};
const game::FieldName GateMember{LogicQuantumStarIncomingGate, "Member"};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName EdgeSize{LogicHexGridMap, "EdgeSize"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName SectorDataIndex{LogicSector, "SectorDataIndex"};
const game::MethodName RSPlanetLevel{LogicSector, "GetSectorRSPlanetLevel", 0};
const game::FieldName SectorPlanets{LogicSector, "SortedPlanetsAndMoons"};
const game::FieldName SectorBuildings{LogicSector, "SortedBuildings"};
const game::FieldName SectorShips{LogicSector, "SortedShips"};
const game::FieldName SectorStations{LogicSector, "SortedCerberusStations"};
const game::FieldName ScheduledSpawns{LogicSector, "m_lstScheduledSpawns"};
const game::FieldName SectorWave{LogicSector, "Wave"};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::MethodName PlanetUpgradeLevel{LogicPlanet, "get_UpgradeLevel", 0};
const game::ClassName LogicSpaceBuilding{"Logic", "Logic", "LogicSpaceBuilding"};
const game::MethodName BuildingUpgradeLevel{LogicSpaceBuilding, "get_UpgradeLevel", 0};
const game::ClassName LogicCapitalShip{"Logic", "Logic", "LogicCapitalShip"};
const game::FieldName ShipUpgradeLevel{LogicCapitalShip, "ShipUpgradeLevel"};
const game::MethodName CurrentHP{LogicCapitalShip, "get_CurrentHP", 0};
const game::MethodName MaxHP{LogicCapitalShip, "get_MaxHP", 0};
const game::ClassName LogicModule{"Logic", "Logic", "LogicModule"};
const game::MethodName DarkUpgradeLevel{LogicModule, "get_DarkUpgradeLevel", 0};
const game::MethodName LightUpgradeLevel{LogicModule, "get_LightUpgradeLevel", 0};
const game::ClassName LogicCerberusStation{"Logic", "Logic", "LogicCerberusStation"};
const game::FieldName StationHp{LogicCerberusStation, "m_hp"};
const game::FieldName StationShield{LogicCerberusStation, "m_shield"};
const game::FieldName VulnerableTo{LogicCerberusStation, "VulnerableToPlayer"};
const game::FieldName StationWeapons{LogicCerberusStation, "m_lstCustomWeaponModules"};
const game::ClassName LogicCerberusStationData{"Logic", "Logic", "LogicCerberusStationData"};
const game::FieldName StationDisplayLevel{LogicCerberusStationData, "DisplayLevel"};
const game::FieldName StationMaxHP{LogicCerberusStationData, "MaxHP"};
const game::FieldName StationMaxShield{LogicCerberusStationData, "MaxShield"};
const game::ClassName LogicCerberusWave{"Logic", "Logic", "LogicCerberusWave"};
const game::FieldName WaveId{LogicCerberusWave, "WaveID"};
const game::FieldName WaveReset{LogicCerberusWave, "ResetPeriodTicks"};
const game::FieldName WaveShips{LogicCerberusWave, "ShipsToSpawnPerStage"};
const game::FieldName WaveStorms{LogicCerberusWave, "StormsToSpawnPerStage"};
const game::ClassName LogicDynamicSpawnInfo{"Logic", "Logic", "LogicDynamicSpawnInfo"};
const game::FieldName SpawnTick{LogicDynamicSpawnInfo, "m_tickToSpawn"};
const game::FieldName SpawnShips{LogicDynamicSpawnInfo, "m_shipsToSpawn"};
const game::FieldName SpawnFromCentre{LogicDynamicSpawnInfo, "m_distanceFromSectorCenter"};
const game::FieldName SpawnMinRange{LogicDynamicSpawnInfo, "m_minRange"};
const game::FieldName SpawnMaxRange{LogicDynamicSpawnInfo, "m_maxRange"};
const game::FieldName SpawnDelay{LogicDynamicSpawnInfo, "m_spawnDelay"};
const game::ClassName LogicPlayerInfo{"Logic", "Logic", "LogicPlayerInfo"};
const game::FieldName InfoId{LogicPlayerInfo, "PlayerID"};
const game::FieldName InfoName{LogicPlayerInfo, "PlayerName"};
const game::FieldName InfoAlliance{LogicPlayerInfo, "AllianceID"};
const game::FieldName InfoXp{LogicPlayerInfo, "PlayerXP"};
const game::FieldName InfoInfluence{LogicPlayerInfo, "InfluencePoints"};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName ShipDataList{LogicDataTables, "m_lstShipData"};
const game::FieldName ModuleDataList{LogicDataTables, "m_lstModuleData"};

// The player.
const game::ClassName LogicHumanPlayer{"Logic", "Logic", "LogicHumanPlayer"};
const game::MethodName NewHumanPlayer{LogicHumanPlayer, ".ctor", 0};
const game::MethodName PlayerLoadFromFB{LogicHumanPlayer, "LoadFromFB", 2};
const game::MethodName SetId{names::LogicPlayer, "set_Id", 1};
const game::MethodName TechManager{LogicHumanPlayer, "get_TechManager", 0};
const game::MethodName EconomyManager{LogicHumanPlayer, "get_EconomyManager", 0};
const game::MethodName XPManager{LogicHumanPlayer, "get_XPManager", 0};
const game::MethodName RedStarManager{LogicHumanPlayer, "get_RedStarManager", 0};
const game::FieldName Influence{LogicHumanPlayer, "InfluencePoints"};
const game::FieldName MaxInfluence{LogicHumanPlayer, "MaxInfluenceReached"};
const game::FieldName AllianceId{LogicHumanPlayer, "AllianceId"};
const game::FieldName BlueStarFragments{LogicHumanPlayer, "BlueStarFragments"};
const game::FieldName WSSeasonWins{LogicHumanPlayer, "WSSeasonWins"};
const game::FieldName WhiteStarAccess{LogicHumanPlayer, "HasAccessToWhiteStars"};
const game::FieldName BlueStarAccess{LogicHumanPlayer, "HasAccessToBlueStars"};
const game::FieldName QuantumStarAccess{LogicHumanPlayer, "HasAccessToQuantumStars"};
const game::FieldName LinkedQuantumStar{LogicHumanPlayer, "m_currentlyLinkedQuantumStar"};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::MethodName StoredBC{LogicEconomyManager, "get_StoredBC", 0};
const game::FieldName MaxBCStorage{LogicEconomyManager, "MaxBCStorage"};
const game::FieldName BCPerHour{LogicEconomyManager, "TotalBCChangePerHr"};
const game::MethodName StoredFuelInt{LogicEconomyManager, "get_StoredFuelInt", 0};
const game::MethodName MaxFuelStorageInt{LogicEconomyManager, "get_MaxFuelStorageInt", 0};
const game::FieldName FuelPerHour{LogicEconomyManager, "TotalFuelChangePerHr"};
const game::FieldName PlanetsColonized{LogicEconomyManager, "TotalPlanetsColonized"};
const game::FieldName MaxFleetSlots{LogicEconomyManager, "MaxFleetSlots"};
const game::ClassName LogicXPManager{"Logic", "Logic", "LogicXPManager"};
const game::MethodName GetLevel{LogicXPManager, "GetLevel", 0};
const game::ClassName LogicStarManager{"Logic", "Logic", "LogicStarManager"};
const game::FieldName MaxStarLevel{LogicStarManager, "MaxStarLevel"};
const game::FieldName CurrentStarLevel{LogicStarManager, "CurrentStarLevel"};
const game::FieldName IsDarkRS{LogicStarManager, "IsDarkRS"};
const game::FieldName Searching{LogicStarManager, "Searching"};
const game::ClassName LogicTechManager{"Logic", "Logic", "LogicTechManager"};
const game::FieldName ModuleInfos{LogicTechManager, "m_moduleInfos"};
const game::MethodName CloneShipLevels{LogicTechManager, "CloneUnlockedShipLevels", 0};
const game::FieldName ShipBeingUpgraded{LogicTechManager, "CurrentShipBeingUpgraded"};
const game::FieldName UpgradeTarget{LogicTechManager, "CurrentUpgradeLevelTarget"};
const game::FieldName DesignSecondsLeft{LogicTechManager, "SecondsLeftForCurrentDesignUpgrade"};
const game::MethodName ResearchSlotAt{LogicTechManager, "GetResearchSlotAtIndex", 1};
const game::ClassName LogicResearchSlot{"Logic", "Logic", "LogicResearchSlot"};
const game::FieldName SlotModule{LogicResearchSlot, "ModuleUnderResearch"};
const game::FieldName SlotMode{LogicResearchSlot, "UpgradeMode"};
const game::FieldName SlotSecondsLeft{LogicResearchSlot, "m_secondsRemainingForUpgrade"};
const game::ClassName LinkedQuantumStarInfo{"Logic", "Logic", "LogicPlayerLinkedQuantumStarInfo"};
const game::FieldName LinkedName{LinkedQuantumStarInfo, "StarName"};
const game::FieldName LinkedBattleship{LinkedQuantumStarInfo, "SentBattleship"};
const game::FieldName LinkedTransport{LinkedQuantumStarInfo, "SentTransport"};
const game::FieldName LinkedMiner{LinkedQuantumStarInfo, "SentMiner"};

Json Name(const std::optional<std::string> &name) { return name ? Json(*name) : Json(); }

Json TextOrNull(game::String *text) { return text ? Json(game::Text(text)) : Json(); }

game::Refs Items(Object *list) {
    if (!list) return {};
    return objects::ListItems(reinterpret_cast<game::List<Object *> *>(list), "a list");
}

std::vector<int> Ints(Object *list) {
    if (!list) return {};
    return objects::ListItems(reinterpret_cast<game::List<int> *>(list), "a list of numbers");
}

// A Dictionary<K, V>'s live entries in their order, read as .NET lays them out (objects::DictionaryGet).
template <typename K, typename V>
std::vector<std::pair<game::Stored<K>, game::Stored<V>>> Entries(Object *dictionary) {
    return game::DictionaryEntries<K, V>(dictionary);
}

std::string ShipDataName(int index) {
    auto *list = ShipDataList.Read<game::List<Object *> *>(objects::Tables());
    return objects::NameOfData(objects::ListAt(list, index, "ship data")).value_or("");
}

Json Spawn(Object *spawn) {
    Json ships = Json::array();
    for (int index : Ints(SpawnShips.Read<Object *>(spawn))) ships.push_back(ShipDataName(index));
    return {{"seconds", SpawnTick.Read<int>(spawn) / TicksPerSecondConstant()},
            {"ships", ships},
            {"fromCentre", SpawnFromCentre.Read<int>(spawn)},
            {"spread", Json::array({SpawnMinRange.Read<int>(spawn), SpawnMaxRange.Read<int>(spawn)})},
            // LogicShipSpawner takes this in seconds: the warning shows that long before the ships arrive.
            {"delaySeconds", SpawnDelay.Read<int>(spawn)}};
}

Json Spawns(Object *list) {
    if (!list) return nullptr;
    Json spawns = Json::array();
    for (Object *spawn : Items(list)) spawns.push_back(Spawn(spawn));
    return spawns;
}

Json Player(Object *info) {
    if (!info) return nullptr;
    return {{"id", InfoId.Read<int64_t>(info)},
            {"name", TextOrNull(InfoName.Read<game::String *>(info))},
            {"allianceId", InfoAlliance.Read<int64_t>(info)},
            {"xp", InfoXp.Read<int>(info)},
            {"influence", InfoInfluence.Read<int>(info)}};
}

// A sector's first planet can be a moon, which has no Red Star level.
int PlanetLevel(Object *sector) {
    try {
        return game::Run<int>(RSPlanetLevel, sector);
    } catch (const std::exception &) {
        return -1;
    }
}

Json Sector(Object *sector) {
    Json planets = Json::array(), buildings = Json::array(), ships = Json::array(), bases = Json::array();
    for (Object *body : objects::SortedValues(SectorPlanets.Read<Object *>(sector))) {
        planets.push_back(
            {{"name", Name(objects::NameOfData(objects::Data(body)))},
             {"level", game::IsA(body, LogicPlanet) ? Json(game::Run<int>(PlanetUpgradeLevel, body) + 1) : Json()},
             {"owner", objects::Owner(body)}});
    }
    for (Object *building : objects::SortedValues(SectorBuildings.Read<Object *>(sector))) {
        buildings.push_back({{"name", Name(objects::NameOfData(objects::Data(building)))},
                             {"level", game::Run<int>(BuildingUpgradeLevel, building) + 1},
                             {"owner", objects::Owner(building)}});
    }
    for (Object *ship : objects::SortedValues(SectorShips.Read<Object *>(sector))) {
        Json modules;
        static const game::FieldName ModuleSlots{LogicCapitalShip, "ModuleSlots"};
        if (ModuleSlots.Read<Object *>(ship)) {
            modules = Json::array();
            for (Object *module : objects::SlotModules(ship)) {
                if (!module) continue;
                modules.push_back({{"name", Name(objects::NameOfData(objects::ModuleData(module)))},
                                   {"level", objects::ModuleLevel(module) + 1},
                                   {"dark", game::Run<int>(DarkUpgradeLevel, module)},
                                   {"light", game::Run<int>(LightUpgradeLevel, module)}});
            }
        }
        ships.push_back({{"name", Name(objects::NameOfData(objects::ShipData(ship)))},
                         {"owner", objects::Owner(ship)},
                         {"level", ShipUpgradeLevel.Read<int>(ship) + 1},
                         {"hp", game::Run<int>(CurrentHP, ship)},
                         {"maxHp", game::Run<int>(MaxHP, ship)},
                         {"modules", modules}});
    }
    for (Object *station : objects::SortedValues(SectorStations.Read<Object *>(sector))) {
        Object *data = objects::Data(station);
        bool cerberus = data && game::IsA(data, LogicCerberusStationData);
        Json weapons;
        if (Object *list = StationWeapons.Read<Object *>(station)) {
            weapons = Json::array();
            for (Object *module : Items(list)) {
                weapons.push_back({{"name", Name(objects::NameOfData(objects::ModuleData(module)))},
                                   {"level", objects::ModuleLevel(module) + 1}});
            }
        }
        bases.push_back({{"name", Name(objects::NameOfData(data))},
                         {"level", cerberus ? Json(StationDisplayLevel.Read<int>(data)) : Json()},
                         {"hp", StationHp.Read<int>(station)},
                         {"shield", StationShield.Read<int>(station)},
                         {"maxHp", cerberus ? Json(StationMaxHP.Read<int>(data)) : Json()},
                         {"maxShield", cerberus ? Json(StationMaxShield.Read<int>(data)) : Json()},
                         {"vulnerableTo", Player(VulnerableTo.Read<Object *>(station))},
                         {"weapons", weapons}});
    }
    Json wave;
    if (Object *found = SectorWave.Read<Object *>(sector)) {
        Json stages;
        if (Object *list = WaveShips.Read<Object *>(found)) {
            stages = Json::array();
            for (Object *stage : Items(list)) {
                Json names = Json::array();
                for (int index : Ints(stage)) names.push_back(ShipDataName(index));
                stages.push_back(names);
            }
        }
        Json storms;
        if (Object *list = WaveStorms.Read<Object *>(found)) storms = Ints(list);
        wave = {{"id", WaveId.Read<int>(found)},
                {"resetSeconds", WaveReset.Read<int>(found) / TicksPerSecondConstant()},
                {"stages", stages},
                {"storms", storms}};
    }
    Json scheduled = Spawns(ScheduledSpawns.Read<Object *>(sector));
    if (ships.empty() && bases.empty() && wave.is_null() && planets.empty() && buildings.empty() &&
        scheduled.is_null()) {
        return nullptr;
    }
    return {{"q", SectorQ.Read<int>(sector)},
            {"r", SectorR.Read<int>(sector)},
            {"index", SectorDataIndex.Read<int>(sector)},
            {"planetLevel", PlanetLevel(sector)},
            {"planets", planets},
            {"buildings", buildings},
            {"ships", ships},
            {"bases", bases},
            {"scheduledSpawns", scheduled},
            {"wave", wave}};
}

void WriteText(const std::string &path, const std::string &text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
}

}  // namespace

Json DescribeSystem(int64_t systemId, const std::vector<uint8_t> &saved) {
    Object *system = names::LogicSolarSystem.Get().CreateNewInstance();
    game::Handle held(system);
    game::Run<void>(NewSolarSystem, system, systemId);
    Object *buffer = ByteBuffer.Get().CreateNewInstance();
    game::Run<void>(NewByteBuffer, buffer, game::NewBytes(saved));
    game::Run<void>(SystemLoadFromFB, system, buffer);
    Object *grid = HexGrid.Read<Object *>(system);
    Json redStar;
    if (Object *stats = RedStarStats.Read<Object *>(system)) {
        Json destroyers;
        if (auto *ticks = DestroyerSpawnTicks.Read<game::Array<int> *>(stats)) {
            destroyers = Json::array();
            for (int i = 0; i < (int)ticks->capacity; i++)
                destroyers.push_back(ticks->m_Items[i] / TicksPerSecondConstant());
        }
        redStar = {{"destroyerSeconds", destroyers},
                   {"destroyersSpawned", DestroyersSpawned.Read<int>(stats)},
                   {"randomMapSpawns", Spawns(RandomMapSpawns.Read<Object *>(stats))}};
    }
    Json quantum;
    if (Object *star = QuantumStar.Read<Object *>(system)) {
        Json gates;
        if (Object *cached = QuantumGates.Read<Object *>(star)) {
            gates = Json::array();
            for (const auto &[owner, gate] : Entries<int64_t, Object *>(cached))
                gates.push_back(Player(GateMember.Read<Object *>(gate)));
        }
        quantum = {{"starLevel", QuantumStarLevel.Read<int>(star)},
                   {"allianceId", QuantumAlliance.Read<int64_t>(star)},
                   {"gates", gates}};
    }
    Json sectors;
    if (grid) {
        sectors = Json::array();
        for (Object *sector : Items(GridSectors.Read<Object *>(grid))) {
            if (!sector) continue;
            Json described = Sector(sector);
            if (!described.is_null()) sectors.push_back(described);
        }
    }
    return {{"id", systemId},
            {"starType", CustomStarType.Read<uint8_t>(system)},
            {"level", GenLevel.Read<int>(system)},
            {"darkRedStar", game::Run<bool>(IsDarkRedStar, system)},
            {"edge", grid ? Json(EdgeSize.Read<int>(grid)) : Json()},
            // The server's spawn schedule as the star holds it, in seconds of the star's own clock (CurrentActualTick):
            // Destroyers launched from the star, and "random map spawns" sent to a sector picked by GhostsSpawnWeight.
            {"clockSeconds", game::Run<int>(CurrentActualTick, system) / TicksPerSecondConstant()},
            {"redStar", redStar},
            {"quantum", quantum},
            {"sectors", sectors}};
}

Json DescribePlayer(Object *player) {
    Object *tables = objects::Tables();
    Object *tech = game::Run<Object *>(TechManager, player);
    Object *economy = game::Run<Object *>(EconomyManager, player);
    auto *moduleData = ModuleDataList.Read<game::List<Object *> *>(tables);
    auto *shipData = ShipDataList.Read<game::List<Object *> *>(tables);
    auto moduleName = [&](int index) {
        return index >= 0 && index < moduleData->size
                   ? objects::NameOfData(moduleData->items->m_Items[index]).value_or("")
                   : "module " + std::to_string(index);
    };
    auto shipName = [&](int index) {
        return index >= 0 && index < shipData->size ? objects::NameOfData(shipData->items->m_Items[index]).value_or("")
                                                    : "ship " + std::to_string(index);
    };
    // LogicTechManager.ModuleStatus, a struct held in the dictionary by value; its blueprint counts are kept in
    // ten-thousandths (BaseBlueprintsCollected => BaseBlueprintsCollected_FP / 10000).
    struct ModuleStatus {
        int32_t BaseDeprecated, BaseFP, Level, Dark, DarkFP, Light, LightFP;
    };
    std::vector<std::pair<std::string, ModuleStatus>> statuses;
    for (const auto &[index, status] : Entries<int, ModuleStatus>(ModuleInfos.Read<Object *>(tech))) {
        statuses.emplace_back(moduleName(index), status);
    }
    // OrderBy with the default comparer, which with the pilot's invariant globalization compares ordinally.
    std::stable_sort(statuses.begin(), statuses.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    Json modules = Json::array();
    for (const auto &[name, status] : statuses) {
        modules.push_back({{"name", name},
                           {"level", status.Level},
                           {"blueprints", status.BaseFP / 10000},
                           {"dark", status.Dark},
                           {"darkBlueprints", status.DarkFP / 10000},
                           {"light", status.Light},
                           {"lightBlueprints", status.LightFP / 10000}});
    }
    Json designLevels = Json::object();
    for (const auto &[index, level] : Entries<int, int>(game::Run<Object *>(CloneShipLevels, tech))) {
        designLevels[shipName(index)] = level;
    }
    int upgrading = ShipBeingUpgraded.Read<int>(tech);
    Json designUpgrade;
    if (upgrading >= 0) {
        designUpgrade = {{"ship", shipName(upgrading)},
                         {"toLevel", UpgradeTarget.Read<int>(tech)},
                         {"secondsLeft", DesignSecondsLeft.Read<int>(tech)}};
    }
    Json research = Json::array();
    for (int i = 0; i < 2; i++) {
        Object *slot = game::Run<Object *>(ResearchSlotAt, tech, i);
        if (!slot) continue;
        Object *module = SlotModule.Read<Object *>(slot);
        research.push_back({{"module", module ? Name(objects::NameOfData(module)) : Json()},
                            {"mode", SlotMode.Read<int>(slot)},
                            {"secondsLeft", SlotSecondsLeft.Read<int>(slot)}});
    }
    Json linked;
    if (Object *star = LinkedQuantumStar.Read<Object *>(player)) {
        linked = {{"name", TextOrNull(LinkedName.Read<game::String *>(star))},
                  {"sentBattleship", LinkedBattleship.Read<bool>(star)},
                  {"sentTransport", LinkedTransport.Read<bool>(star)},
                  {"sentMiner", LinkedMiner.Read<bool>(star)}};
    }
    Object *stars = game::Run<Object *>(RedStarManager, player);
    return {{"level", game::Run<int>(GetLevel, game::Run<Object *>(XPManager, player))},
            {"influence", Influence.Read<int>(player)},
            {"maxInfluence", MaxInfluence.Read<int>(player)},
            {"allianceId", AllianceId.Read<int64_t>(player)},
            {"blueStarFragments", BlueStarFragments.Read<int>(player)},
            {"whiteStarSeasonWins", WSSeasonWins.Read<int>(player)},
            {"access",
             {{"whiteStars", WhiteStarAccess.Read<bool>(player)},
              {"blueStars", BlueStarAccess.Read<bool>(player)},
              {"quantumStars", QuantumStarAccess.Read<bool>(player)}}},
            {"economy",
             {{"credits", game::Run<int>(StoredBC, economy)},
              {"maxCredits", MaxBCStorage.Read<int>(economy)},
              {"creditsPerHour", BCPerHour.Read<int>(economy)},
              {"hydrogen", game::Run<int>(StoredFuelInt, economy)},
              {"maxHydrogen", game::Run<int>(MaxFuelStorageInt, economy)},
              {"hydrogenPerHour", FuelPerHour.Read<int>(economy)},
              {"planetsColonized", PlanetsColonized.Read<int>(economy)},
              {"maxFleetSlots", MaxFleetSlots.Read<int>(economy)}}},
            {"redStars",
             {{"highestLevel", MaxStarLevel.Read<int>(stars)},
              {"currentLevel", CurrentStarLevel.Read<uint8_t>(stars)},
              {"darkRedStar", IsDarkRS.Read<bool>(stars)},
              {"searching", Searching.Read<bool>(stars)}}},
            {"modules", modules},
            {"shipDesignLevels", designLevels},
            {"shipDesignUpgrade", designUpgrade},
            {"research", research},
            {"linkedQuantumStar", linked}};
}

void TryWriteSystem(const std::vector<uint8_t> &plain, const std::string &basePath) {
    try {
        Object *message = rebuild::Unpack(plain);
        if (!message || !game::IsA(message, SolarSystemData)) throw std::runtime_error("not a star's data");
        game::Handle held(message);
        game::ByteArray *saved = nullptr;
        game::RunStatic<void>(Decompress, SnapshotBinary.Read<game::ByteArray *>(message), &saved);
        std::vector<uint8_t> bytes = game::Bytes(saved);
        {
            std::ofstream file(basePath + ".fb", std::ios::binary | std::ios::trunc);
            file.write((const char *)bytes.data(), (std::streamsize)bytes.size());
        }
        WriteText(basePath + ".json", DescribeSystem(SnapshotStar.Read<int64_t>(message), bytes).dump(2));
    } catch (const std::exception &error) {
        WriteText(basePath + ".error.txt", error.what());
    }
}

void TryWritePlayer(const std::vector<uint8_t> &plain, const std::string &basePath) {
    try {
        Object *message = rebuild::Unpack(plain);
        if (!message || !game::IsA(message, FullPlayerUpdate)) throw std::runtime_error("not a player record");
        game::Handle held(message);
        Object *player = LogicHumanPlayer.Get().CreateNewInstance();
        game::Handle heldPlayer(player);
        game::Run<void>(NewHumanPlayer, player);
        game::Run<void>(SetId, player, FullPlayerId.Read<int64_t>(message));
        Object *buffer = ByteBuffer.Get().CreateNewInstance();
        game::Run<void>(NewByteBuffer, buffer, FullPlayerBinary.Read<game::ByteArray *>(message));
        game::Run<void>(PlayerLoadFromFB, player, buffer, (int32_t)2147483647);
        WriteText(basePath + ".json", DescribePlayer(player).dump(2));
    } catch (const std::exception &error) {
        WriteText(basePath + ".error.txt", error.what());
    }
}

}  // namespace hades::pilot::session_export
