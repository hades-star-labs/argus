#include "replay.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"

#include <algorithm>
#include <cmath>

namespace hades::pilot::replay {

namespace {

using namespace objects;

// Each ship in a frame is [id, x, y, hp, shield, flags, target]; target is the first object its weapon is firing at as
// the client draws it (ShipFire), or -1. Flag bits: disabled (EMP and similar), Solitude active, stealthed, shield
// knocked out, invulnerable (a Cerberus ship sharing its sector with its stealth cover ship).
constexpr int FlagDisabled = 1, FlagSolitude = 2, FlagStealthed = 4, FlagShieldDown = 8, FlagInvulnerable = 16;
// LogicTime.CONST_TicksPerSecond.
constexpr int ConstTicksPerSecond = 20;

const game::ClassName LogicTime{"Logic", "Logic", "LogicTime"};
const game::FieldName TicksPerSecondField{LogicTime, "TicksPerSecond"};
const game::FieldName TicksPerDamageFrame{LogicTime, "TicksPerDamageFrame"};
const game::FieldName CurrentSubtick{names::LogicSolarSystem, "m_currentSubtick"};
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::FieldName SortedProjectiles{names::LogicSolarSystem, "SortedProjectiles"};
const game::FieldName AllObjects{names::LogicSolarSystem, "AllObjects"};
const game::FieldName AreaShieldsField{names::LogicSolarSystem, "m_lstSortedAreaShields"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::FieldName QuantumStar{names::LogicSolarSystem, "QuantumStar"};
const game::FieldName BlueStarStats{names::LogicSolarSystem, "BlueStarStats"};
const game::FieldName AllPlayers{names::LogicSolarSystem, "m_lstAllPlayersInThisSystem"};
const game::FieldName SolarSystemGenLevel{names::LogicSolarSystem, "SolarSystemGenLevel"};
const game::FieldName PlatinumStarIndex{names::LogicSolarSystem, "PlatinumStarIndex"};
const game::FieldName StarField{names::LogicSolarSystem, "m_star"};
const game::MethodName GetStarType{names::LogicSolarSystem, "GetStarType", 0};
const game::MethodName GetIsDarkRedStar{names::LogicSolarSystem, "get_IsDarkRedStar", 0};
const game::MethodName GetGameObjectById{names::LogicSolarSystem, "GetGameObjectById", 1};
const game::MethodName GetGenData{names::LogicSolarSystem, "GetSolarSystemGenData", 0};
const game::ClassName LogicSolarSystemGenData{"Logic", "Logic", "LogicSolarSystemGenData"};
const game::FieldName DestroyersToSpawn{LogicSolarSystemGenData, "DestroyersToSpawn"};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::FieldName EdgeSize{LogicHexGridMap, "EdgeSize"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SectorQ{LogicSector, "q"};
const game::FieldName SectorR{LogicSector, "r"};
const game::FieldName SortedPlanetsAndMoons{LogicSector, "SortedPlanetsAndMoons"};
const game::MethodName IsVisibleByPlayer{LogicSector, "IsVisibleByPlayer", 1};
const game::MethodName GetCenterPosition{LogicSector, "GetCenterPosition", 1};
const game::MethodName GetSectorRSPlanetLevel{LogicSector, "GetSectorRSPlanetLevel", 0};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::MethodName GetPlanetData{LogicPlanet, "getPlanetData", 0};
const game::MethodName GetPlanetSize{LogicPlanet, "get_PlanetSize", 0};
const game::FieldName AppearanceVariation{LogicPlanet, "AppearanceVariation"};
const game::FieldName PlanetHealth{LogicPlanet, "m_healthFP"};
const game::ClassName LogicPlanetData{"Logic", "Logic", "LogicPlanetData"};
const game::FieldName PlanetAppearanceModels{LogicPlanetData, "AppearanceModels"};
const game::FieldName PlanetMaxHealth{LogicPlanetData, "MaxHealth"};
const game::ClassName LogicAsteroidField{"Logic", "Logic", "LogicAsteroidField"};
const game::MethodName HydroRemainingFP3{LogicAsteroidField, "HydroQuantityRemainingFP3ForPlayer", 1};
const game::FieldName CreditStats{LogicAsteroidField, "CreditStats"};
const game::ClassName LogicCerberusStation{"Logic", "Logic", "LogicCerberusStation"};
const game::FieldName CustomWeaponModules{LogicCerberusStation, "m_lstCustomWeaponModules"};
const game::FieldName CustomWeaponsCombat{LogicCerberusStation, "m_lstCustomWeaponsCombatComponents"};
const game::FieldName VulnerableToPlayer{LogicCerberusStation, "VulnerableToPlayer"};
const game::MethodName StationTargetId{LogicCerberusStation, "get_TargetId", 0};
const game::FieldName StationHp{LogicCerberusStation, "m_hp"};
const game::FieldName StationShield{LogicCerberusStation, "m_shield"};
const game::ClassName LogicCerberusStationData{"Logic", "Logic", "LogicCerberusStationData"};
const game::FieldName StationModel{LogicCerberusStationData, "Model"};
const game::FieldName StationMaxHP{LogicCerberusStationData, "MaxHP"};
const game::FieldName StationMaxShield{LogicCerberusStationData, "MaxShield"};
const game::FieldName StationDisplayLevel{LogicCerberusStationData, "DisplayLevel"};
const game::FieldName StationAttackRange{LogicCerberusStationData, "AttackRange"};
const game::ClassName LogicSpaceBuildingData{"Logic", "Logic", "LogicSpaceBuildingData"};
const game::FieldName PrefabModel{LogicSpaceBuildingData, "PrefabModel"};
const game::ClassName LogicPlayerInfo{"Logic", "Logic", "LogicPlayerInfo"};
const game::FieldName InfoPlayerId{LogicPlayerInfo, "PlayerID"};
const game::FieldName InfoPlayerName{LogicPlayerInfo, "PlayerName"};
const game::ClassName LogicQuantumStarInstanceData{"Logic", "Logic", "LogicQuantumStarInstanceData"};
const game::FieldName CachedGates{LogicQuantumStarInstanceData, "CachedGatesByObjectID"};
const game::MethodName IsInFlareup{LogicQuantumStarInstanceData, "IsInFlareup", 0};
const game::FieldName UntilConcealed{LogicQuantumStarInstanceData, "TicksRemainingUntilDarkNebulaAreaIsConcealed"};
const game::FieldName UntilRevealed{LogicQuantumStarInstanceData, "TicksRemainingUntilDarkNebulaAreaIsRevealed"};
const game::ClassName LogicQuantumStarIncomingGate{"Logic", "Logic", "LogicQuantumStarIncomingGate"};
const game::FieldName GateMember{LogicQuantumStarIncomingGate, "Member"};
const game::FieldName GateBoost{LogicQuantumStarIncomingGate, "EnableQuantumBoostsDuringFlareup"};
const game::ClassName LogicGlobals{"Logic", "Logic", "LogicGlobals"};
const game::FieldName DNExpeditionTime{LogicGlobals, "DNExpeditionTime"};
const game::FieldName PlatinumStars{LogicGlobals, "PlatinumStars"};
const game::FieldName AsteroidDisplaySizes{LogicGlobals, "AsteroidDisplaySizes"};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::MethodName GetBaseDestroyer{LogicDataTables, "GetBaseDestroyer", 0};
const game::MethodName GetDarkDestroyer{LogicDataTables, "GetDarkDestroyer", 0};
const game::ClassName LogicStarData{"Logic", "Logic", "LogicStarData"};
const game::FieldName StarAppearanceModels{LogicStarData, "AppearanceModels"};
const game::ClassName LogicStar{"Logic", "Logic", "LogicStar"};
const game::FieldName StarAppearance{LogicStar, "Appearance"};
const game::FieldName ShipUpgradeLevel{LogicCapitalShip, "ShipUpgradeLevel"};
const game::FieldName ModuleSlots{LogicCapitalShip, "ModuleSlots"};
const game::FieldName AIHandler{LogicCapitalShip, "AIHandler"};
const game::MethodName GetMaxHP{LogicCapitalShip, "get_MaxHP", 0};
const game::MethodName GetCurrentHP{LogicCapitalShip, "get_CurrentHP", 0};
const game::MethodName GetInstalledShieldModule{LogicCapitalShip, "GetInstalledShieldModule", 0};
const game::MethodName ShipIsDisabled{LogicCapitalShip, "IsDisabled", 0};
const game::MethodName IsSolitudeActive{LogicCapitalShip, "client_IsSolitudeActive", 0};
const game::MethodName IsStealthed{LogicCapitalShip, "IsStealthed", 0};
const game::MethodName IsInvulnerable{LogicCapitalShip, "IsInvulnerable", 0};
const game::MethodName IsDoingSetup{LogicCapitalShip, "IsDoingSetup", 0};
const game::MethodName GetWeaponModule{LogicCapitalShip, "GetWeaponModule", 1};
const game::MethodName GetDockedRootPosition{LogicCapitalShip, "GetDockedRootPosition", 0};
const game::MethodName RoughTravelSeconds{LogicCapitalShip, "GetRoughEstimatedTimeToTravelDistanceInSeconds", 2};
const game::MethodName ObjectIsDisabled{LogicGameObject, "IsDisabled", 0};
const game::ClassName LogicCapitalShipData{"Logic", "Logic", "LogicCapitalShipData"};
const game::FieldName ShipModels{LogicCapitalShipData, "Models"};
const game::FieldName ModelScale{LogicCapitalShipData, "ModelScale"};
const game::FieldName ShipIsDrone{LogicCapitalShipData, "IsDrone"};
const game::ClassName LogicModuleSlot{"Logic", "Logic", "LogicModuleSlot"};
const game::FieldName SlotModule{LogicModuleSlot, "Module"};
const game::FieldName SlotType{LogicModuleSlot, "SlotType"};
const game::ClassName LogicModule{"Logic", "Logic", "LogicModule"};
const game::FieldName ModuleOwner{LogicModule, "m_owner"};
const game::FieldName ModuleDataField{LogicModule, "m_data"};
const game::FieldName CommandPlayer{names::LogicCommand, "m_playerId"};
const game::FieldName ZeroBasedUpgradeLevel{LogicModule, "ZeroBasedUpgradeLevel"};
const game::FieldName ShieldLifeRemaining{LogicModule, "ShieldLifeRemaining"};
const game::FieldName DisableShieldTicks{LogicModule, "DisableShieldTicksRemaining"};
const game::MethodName LightUpgradeLevel{LogicModule, "get_LightUpgradeLevel", 0};
const game::FieldName PrepTicks{LogicModule, "ActivationPrepTicksRemaining"};
const game::FieldName EffectTimer{LogicModule, "ActiveEffectTimer"};
const game::FieldName CooldownTimer{LogicModule, "ActivateCooldownTimer"};
const game::FieldName ActivationTargetId{LogicModule, "ActivationTargetId"};
const game::FieldName ActivationPosition{LogicModule, "ActivationPosition"};
const game::MethodName LeapMoveTarget{LogicModule, "LeapGetStaticObjectMoveTarget", 0};
const game::MethodName GetQuantumData{LogicModule, "GetQuantumData", 0};
const game::FieldName LinkInfo{LogicModule, "m_linkInfo"};
const game::ClassName LogicWeaponLinkInfo{"Logic", "Logic", "LogicWeaponLinkInfo"};
const game::FieldName OutgoingLinkedTarget{LogicWeaponLinkInfo, "OutgoingLinkedWeaponTargetID"};
const game::ClassName LogicModuleData{"Logic", "Logic", "LogicModuleData"};
const game::ClassName SlotTypes{LogicModuleData, "ModuleSlotType"};
const game::FieldName WeaponSlot{SlotTypes, "Weapon"};
const game::MethodName GetShieldStrength{LogicModuleData, "GetShieldStrength", 2};
const game::MethodName GetEffectRadius{
    LogicModuleData, "GetEffectRadius", {"System.Int32", "Logic.LogicSolarSystem", "System.Int32"}};
const game::FieldName IsTeleport{LogicModuleData, "IsTeleport"};
const game::MethodName IsDispatch{LogicModuleData, "IsDispatch", 0};
const game::MethodName GetIsLeap{LogicModuleData, "get_IsLeap", 0};
const game::FieldName IsDestiny{LogicModuleData, "IsDestiny"};
const game::FieldName LeapAOERange{LogicModuleData, "LeapAOERange"};
const game::FieldName DispatchAOERange{LogicModuleData, "WSDispatchAOERange"};
const game::FieldName AutoActivateHealth{LogicModuleData, "AutoActivateHealth"};
const game::MethodName PrepSeconds{
    LogicModuleData, "GetSimpleActivationPrepInSeconds", {"Logic.LogicSolarSystem", "System.Int32"}};
const game::MethodName EffectDurationX10{LogicModuleData,
                                         "GetEffectDurationx10",
                                         {"System.Int32", "Logic.LogicSolarSystem", "Logic.LogicModuleQuantumStatus"}};
const game::MethodName ActivationDelay{LogicModuleData,
                                       "GetActivationDelay",
                                       {"System.Int32", "Logic.LogicSolarSystem", "Logic.LogicModuleQuantumStatus"}};
const game::FieldName IsAlphaShield{LogicModuleData, "IsAlphaShield"};
const game::FieldName AOEOnDestroy{LogicModuleData, "ApplyAOEDamageOnDestroy"};
const game::FieldName IsProjectileWeapon{LogicModuleData, "IsProjectileWeapon"};
const game::FieldName IsPulse{LogicModuleData, "IsPulse"};
const game::FieldName SyncedProjectile{LogicModuleData, "derived_ShowLogicSyncedProjectileOnClient"};
const game::ClassName LogicCombatComponent{"Logic", "Logic", "LogicCombatComponent"};
const game::MethodName AddAllValidTargets{LogicCombatComponent,
                                          "client_AddAllValidTargets",
                                          {"System.Collections.Generic.List<Logic.LogicGameObject>", "System.Int32"}};
const game::FieldName TargetIds{LogicCombatComponent, "TargetIds"};
const game::FieldName FrameCounters{LogicCombatComponent, "FrameCountersPerTarget"};
const game::MethodName GetWeaponRange{LogicCombatComponent, "GetWeaponRange", 2};
const game::ClassName LogicBomberAIHandler{"Logic", "Logic", "LogicBomberAIHandler"};
const game::MethodName CenterSectorToFireAt{LogicBomberAIHandler, "GetCenterSectorToFireAt", 0};
const game::ClassName LogicProjectile{"Logic", "Logic", "LogicProjectile"};
const game::MethodName GetProjectileData{LogicProjectile, "GetProjectileData", 0};
const game::FieldName ProjectileLevel{LogicProjectile, "m_projectileLevel"};
const game::FieldName ProjectileHealth{LogicProjectile, "m_health"};
const game::FieldName OwnerIsBot{LogicProjectile, "OwnerIsBlueStarBot"};
const game::FieldName SingleTarget{LogicProjectile, "SingleTargetObjectID"};
const game::FieldName Exploded{LogicProjectile, "m_exploded"};
const game::MethodName ProjectileTravel{LogicProjectile, "GetWaypointTravelComponent", 0};
const game::ClassName LogicProjectileData{"Logic", "Logic", "LogicProjectileData"};
const game::MethodName ProjectileHP{LogicProjectileData, "GetHP", 2};
const game::FieldName DisableTime{LogicProjectileData, "DisableTime"};
const game::FieldName DamageRange{LogicProjectileData, "DamageRange"};
const game::MethodName DamageWhenNeutralized{
    LogicProjectileData, "GetDamageWhenNeutralized", {"System.Int32", "Logic.LogicSolarSystem"}};
const game::FieldName DamageRangeNeutralized{LogicProjectileData, "DamageRangeWhenNeutralized"};
const game::FieldName ImpactFX{LogicProjectileData, "ImpactFX"};
const game::FieldName DestroyedFX{LogicProjectileData, "DestroyedFX"};
const game::FieldName CustomMovement{LogicWaypointTravelComponent, "m_customMovement"};
const game::FieldName TravelWaypoints{LogicWaypointTravelComponent, "m_waypoints"};
const game::MethodName RemainingTicksToDepart{LogicWaypointTravelComponent, "GetRemainingTicksToDepart", 0};
const game::ClassName CustomMovementClass{LogicWaypointTravelComponent, "LogicTravelComponentCustomMovement"};
const game::FieldName CurrentAngle{CustomMovementClass, "CurrentAngle"};
const game::ClassName LogicShipSpawner{"Logic", "Logic", "LogicShipSpawner"};
const game::FieldName ShipsToSpawn{LogicShipSpawner, "ShipsToSpawn"};
const game::FieldName SpawnPositions{LogicShipSpawner, "SpawnPositions"};
const game::FieldName SpawnerRadius{LogicShipSpawner, "m_maxRadius"};
const game::FieldName TicksForSpawn{LogicShipSpawner, "TicksRemainingForSpawn"};
const game::ClassName LogicBlueStarMissionStats{"Logic", "Logic", "LogicBlueStarMissionStats"};
const game::MethodName CurrentKillRadius{LogicBlueStarMissionStats, "GetCurrentKillRadius", 0};
const game::FieldName PeriodTimer{LogicBlueStarMissionStats, "m_periodTimer"};
const game::FieldName KillRadiusReduction{LogicBlueStarMissionStats, "KillRadiusReductionPerPeriod"};
const game::ClassName LogicClientGlobals{"Logic", "Logic", "LogicClientGlobals"};
const game::FieldName MovePadding{LogicClientGlobals, "MoveDisplayTimesPaddingInSec"};

// Math.Round(value, 2), halves to even.
double Round2(double value) { return std::nearbyint(value * 100) / 100; }

Json Optional(const std::optional<int> &value) { return value ? Json(*value) : Json(); }
Json Optional(const std::optional<double> &value) { return value ? Json(*value) : Json(); }
Json Optional(const std::optional<std::string> &value) { return value ? Json(*value) : Json(); }

std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return text;
}

std::optional<std::string> TextOf(game::String *text) {
    if (!text) return std::nullopt;
    return game::Text(text);
}

Object *ModuleDataOf(Object *module) { return ModuleDataField.Read<Object *>(module); }
int ModuleLevelOf(Object *module) { return ZeroBasedUpgradeLevel.Read<int>(module); }
bool IsLeap(Object *data) { return game::Run<bool>(GetIsLeap, data); }

// The ship's installed modules in slot order (ModuleSlots where Module is set), none for no slots.
std::optional<game::Refs> Modules(Object *ship) {
    auto *slots = ModuleSlots.Read<game::List<Object *> *>(ship);
    if (!slots) return std::nullopt;
    game::Refs modules;
    for (Object *slot : ListItems(slots, "module slots")) {
        if (Object *module = SlotModule.Read<Object *>(slot)) modules.push_back(module);
    }
    return modules;
}

std::optional<std::vector<int>> IntItems(game::List<int> *list) {
    if (!list) return std::nullopt;
    return ListItems(list, "numbers");
}

// The modules that draw a line to their target while charging (ClientCapitalShip.NotifyModuleInPrep).
bool DrawsTargetLine(Object *data) {
    return IsTeleport.Read<bool>(data) || game::Run<bool>(IsDispatch, data) || IsLeap(data) ||
           IsDestiny.Read<bool>(data);
}

game::Refs Sectors(Object *system) {
    game::Refs sectors;
    for (Object *sector :
         ListItems(GridSectors.Read<game::List<Object *> *>(HexGrid.Read<Object *>(system)), "sectors")) {
        if (sector) sectors.push_back(sector);
    }
    return sectors;
}

bool LevelHasDestroyers(Object *system) {
    try {
        return game::Call([&] {
            Object *data = game::Run<Object *>(GetGenData, system);
            auto *destroyers = data ? DestroyersToSpawn.Read<game::List<int> *>(data) : nullptr;
            int level = SolarSystemGenLevel.Read<int>(system);
            return destroyers && level < destroyers->size && destroyers->items->m_Items[level] > 0;
        });
    } catch (const std::exception &) {
        return false;
    }
}

std::optional<std::pair<double, double>> FlareupWindow(Object *system) {
    Object *quantum = QuantumStar.Read<Object *>(system);
    double ticks = ConstTicksPerSecond;
    if (!quantum) return std::nullopt;
    if (game::Run<bool>(IsInFlareup, quantum)) return std::pair{0.0, UntilConcealed.Read<int>(quantum) / ticks};
    int revealed = UntilRevealed.Read<int>(quantum);
    if (revealed > 0) {
        double start = revealed / ticks;
        return std::pair{start, start + DNExpeditionTime.Read<int>(Globals())};
    }
    return std::nullopt;
}

// A Red Star sector's planet level, or none; a sector whose first body is a moon has none.
std::optional<int> PlanetLevel(Object *sector) {
    if (SortedValues(SortedPlanetsAndMoons.Read<Object *>(sector)).empty()) return std::nullopt;
    try {
        int level = game::Call([&] { return game::Run<int>(GetSectorRSPlanetLevel, sector); });
        return level > 0 ? std::optional(level) : std::nullopt;
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

// The star's prefab under Stars/, as ClientStar.CreateStar picks it: a Red Star's by its level, a home star's by its
// appearance, or the Globals PlatinumStars entry its PlatinumStarIndex names.
std::optional<std::string> StarModel(Object *system) {
    Object *star = StarField.Read<Object *>(system);
    Object *data = star ? Data(star) : nullptr;
    auto models =
        Strings(data && game::IsA(data, LogicStarData) ? StarAppearanceModels.Read<game::Array<game::String *> *>(data)
                                                       : nullptr);
    if (models.empty()) return std::nullopt;
    if (IsRedStar(system)) {
        return models[std::clamp(SolarSystemGenLevel.Read<int>(system), 0, (int)models.size() - 1)];
    }
    if (IsYellowStar(system) && models.size() > 1) {
        auto *platinumArray = PlatinumStars.Read<game::Array<game::String *> *>(Globals());
        auto platinum = Strings(platinumArray);
        int index = PlatinumStarIndex.Read<int>(system);
        if (index >= 0 && platinumArray && index < (int)platinum.size()) return platinum[index];
        int appearance = StarAppearance.Read<int>(star);
        return appearance >= 0 && appearance < (int)models.size() ? models[appearance] : models[0];
    }
    return models[0];
}

}  // namespace

std::optional<std::string> PlanetModel(Object *item) {
    if (!item || !game::IsA(item, LogicPlanet)) return std::nullopt;
    Object *data = game::Run<Object *>(GetPlanetData, item);
    auto models = Strings(data ? PlanetAppearanceModels.Read<game::Array<game::String *> *>(data) : nullptr);
    if (models.empty()) return std::nullopt;
    int variation = AppearanceVariation.Read<uint8_t>(item);
    return Lower(models[variation < (int)models.size() ? variation : 0]);
}

Recorder::Recorder(Object *system, int startSubtick, int64_t localPlayerId, std::optional<std::string> localName)
    : system_(system),
      systemHandle_(system),
      startSubtick_(startSubtick),
      localPlayerId_(localPlayerId),
      localName_(std::move(localName)) {
    flareup_ = FlareupWindow(system);
    for (Object *item : StaticObjects(system)) statics_.push_back(Describe(item, std::nullopt));
    for (const auto &item : statics_) staticIds_.insert(item.id);
}

void Recorder::Lost(int shipId, int64_t lastDamager) {
    Json by = lastDamager == 0 ? Json() : Json(Owner(lastDamager, lastDamager == localPlayerId_ ? "me" : "player"));
    events_.push_back({{"t", Seconds()}, {"kind", "lost"}, {"ship", shipId}, {"by", by}});
}

void Recorder::Command(Object *command, bool ran) {
    // LogicCommandActivateModule, LogicSetStaticObjectWaypointCommand and the like, without the Logic and Command
    // parts.
    std::string name = game::ClassOf(command);
    name = name.substr(name.find_last_of('.') + 1);
    auto strip = [&](const std::string &part, bool front) {
        if (name.size() < part.size()) return;
        if (front && name.compare(0, part.size(), part) == 0) name = name.substr(part.size());
        if (!front && name.compare(name.size() - part.size(), part.size(), part) == 0)
            name.resize(name.size() - part.size());
    };
    strip("Logic", true);
    strip("Command", true);
    strip("Command", false);
    int64_t player = CommandPlayer.Read<int64_t>(command);
    std::optional<int> fleet = game::IntFieldOf(command, "m_fleetId");
    std::optional<int> moduleId = game::IntFieldOf(command, "m_moduleId");
    Object *ship = fleet ? objects::Ship(system_, *fleet) : nullptr;
    Object *module = ship && moduleId ? objects::FindModule(ship, *moduleId) : nullptr;
    std::optional<std::string> moduleName = module ? objects::NameOfData(objects::ModuleData(module)) : std::nullopt;
    events_.push_back(
        {{"t", Seconds()},
         {"kind", "command"},
         {"command", name},
         {"owner", player == 0 ? Json() : Json(Owner(player, player == localPlayerId_ ? "me" : "player"))},
         {"ship", fleet ? Json(*fleet) : Json()},
         {"module", moduleName ? Json(*moduleName) : Json()},
         {"ran", ran}});
}

double Recorder::Seconds() const {
    return Round2((CurrentSubtick.Read<int>(system_) - startSubtick_) / (double)ConstTicksPerSecond);
}

Recorder::StaticObject Recorder::Describe(Object *item, std::optional<double> appeared) {
    Vector2 position = Position(item);
    bool isField = game::IsA(item, LogicAsteroidField);
    bool isStation = game::IsA(item, LogicCerberusStation);
    Object *data = Data(item);
    Object *stationData = isStation && data && game::IsA(data, LogicCerberusStationData) ? data : nullptr;
    StaticObject described;
    described.id = ObjectId(item);
    std::string kind = TypeName(item);
    for (size_t at; (at = kind.find("Logic")) != std::string::npos;) kind.erase(at, 5);
    described.kind = kind;
    described.name = NameOfData(data);
    described.x = position.x;
    described.y = position.y;
    // A base's prefab under CerberusStations/ (cerberus_stations Model), and a building's under spacebuildings/
    // (spacebuildings PrefabModel).
    described.model = PlanetModel(item);
    if (!described.model && stationData) described.model = TextOf(StationModel.Read<game::String *>(stationData));
    if (!described.model && game::IsA(item, LogicSpaceBuilding) && data && game::IsA(data, LogicSpaceBuildingData)) {
        if (auto prefab = TextOf(PrefabModel.Read<game::String *>(data))) described.model = Lower(*prefab);
    }
    if (isField) {
        described.hydro = game::Run<int>(HydroRemainingFP3, item, localPlayerId_) / FuelFPUnit();
        described.credit = CreditStats.Read<Object *>(item) != nullptr;
    }
    if (game::IsA(item, LogicPlanet)) {
        Object *planetData = game::Run<Object *>(GetPlanetData, item);
        if (planetData && PlanetMaxHealth.Read<int>(planetData) > 0)
            described.maxHp = PlanetMaxHealth.Read<int>(planetData) * 10000;
        described.healthBar = LevelHasDestroyers(system_);
        described.size = game::Run<int>(GetPlanetSize, item);
    }
    if (stationData) {
        described.baseHp = StationMaxHP.Read<int>(stationData);
        described.baseShield = StationMaxShield.Read<int>(stationData);
        described.level = StationDisplayLevel.Read<int>(stationData);
        described.range = StationAttackRange.Read<int>(stationData);
    }
    if (isStation) {
        if (auto *weapons = CustomWeaponModules.Read<game::List<Object *> *>(item)) {
            std::vector<std::string> names;
            for (Object *module : ListItems(weapons, "station weapons"))
                names.push_back(NameOfData(ModuleDataOf(module)).value_or(""));
            described.weapons = names;
        }
        if (Object *target = VulnerableToPlayer.Read<Object *>(item)) {
            int64_t id = InfoPlayerId.Read<int64_t>(target);
            described.vulnerableTo = Owner(id, id == localPlayerId_ ? "me" : "player");
        }
    }
    if (Object *gate = MemberGate(item)) {
        if (Object *linked = GateMember.Read<Object *>(gate)) {
            int64_t id = InfoPlayerId.Read<int64_t>(linked);
            described.member = Owner(id, id == localPlayerId_ ? "me" : "player");
        }
        described.boost = GateBoost.Read<bool>(gate);
    }
    described.appeared = appeared;
    return described;
}

Object *Recorder::MemberGate(Object *item) const {
    Object *quantum = QuantumStar.Read<Object *>(system_);
    Object *gates = quantum ? CachedGates.Read<Object *>(quantum) : nullptr;
    return DictionaryGet<int32_t, Object *>(gates, ObjectId(item)).value_or(nullptr);
}

// Cerberus and the Blue Star bot both have owner 0, so the kind is part of the key.
int Recorder::Owner(int64_t playerId, const std::string &kind) {
    std::string key = std::to_string(playerId) + ":" + kind;
    if (auto found = ownerIndex_.find(key); found != ownerIndex_.end()) return found->second;
    std::string name;
    if (kind == "me" && localName_) {
        name = *localName_;
    } else if (kind == "cerberus") {
        name = "Cerberus";
    } else if (kind == "bot") {
        name = "Blue Star bot";
    } else {
        auto info = DictionaryGet<int64_t, Object *>(AllPlayers.Read<Object *>(system_), playerId);
        auto known = info && *info ? TextOf(InfoPlayerName.Read<game::String *>(*info)) : std::nullopt;
        name = known && !known->empty() ? *known : "player " + std::to_string(playerId);
    }
    int index = (int)players_.size();
    ownerIndex_[key] = index;
    players_.push_back({{"name", name}, {"kind", kind}});
    return index;
}

std::string Recorder::Kind(Object *owned, const std::optional<std::string> &dataName) const {
    int64_t owner = objects::Owner(owned);
    if (owner == 0) return dataName == std::optional<std::string>("BlueStarBot") ? "bot" : "cerberus";
    return owner == localPlayerId_ ? "me" : "player";
}

// Each area shield in force: [ship id, index into the ship's modules, strength left in percent, 1 while knocked out].
Json Recorder::AreaShields() const {
    Json rows = Json::array();
    Object *shields = AreaShieldsField.Read<Object *>(system_);
    if (!shields) return rows;
    for (Object *module : SortedValues(shields)) {
        Object *ship = ModuleOwner.Read<Object *>(module);
        if (!ship || !game::IsA(ship, LogicCapitalShip)) continue;
        int index = -1;
        if (auto modules = Modules(ship)) {
            auto found = std::find(modules->begin(), modules->end(), module);
            index = found == modules->end() ? -1 : (int)(found - modules->begin());
        }
        int full = game::Run<int>(GetShieldStrength, ModuleDataOf(module), ModuleLevelOf(module),
                                  game::Run<int>(GetStarType, system_));
        int left = full > 0 ? (int)std::nearbyint(100.0 * ShieldLifeRemaining.Read<int>(module) / full) : 0;
        rows.push_back({ObjectId(ship), index, left, DisableShieldTicks.Read<int>(module) > 0 ? 1 : 0});
    }
    return rows;
}

void Recorder::TrackHidden() {
    for (Object *sector : Sectors(system_)) {
        bool isHidden = !game::Run<bool>(IsVisibleByPlayer, sector, localPlayerId_);
        int q = SectorQ.Read<int>(sector), r = SectorR.Read<int>(sector);
        auto open = std::find_if(hidden_.begin(), hidden_.end(),
                                 [&](const HiddenSpan &span) { return !span.to && span.q == q && span.r == r; });
        if (isHidden && open == hidden_.end()) {
            hidden_.push_back({q, r, Seconds(), std::nullopt});
        } else if (!isHidden && open != hidden_.end()) {
            open->to = Seconds();
        }
    }
}

// A tick of the client's heading for each ship (ClientCapitalShip.Update and Refresh): it aims along the first leg of
// its route, an orbiting ship along its orbit at once, a ship with no route at 35 degrees; it turns toward that at 600
// degrees a second, snapping within half a degree, and a ship first seen starts facing its aim.
void Recorder::Turn() {
    const float turnPerTick = 600.0f / ConstTicksPerSecond;
    std::set<int> present;
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system_))) {
        int id = ObjectId(ship);
        present.insert(id);
        Object *travel = TravelComponent(ship);
        float target = 35.0f;
        Object *movement = travel ? CustomMovement.Read<Object *>(travel) : nullptr;
        bool orbit = movement != nullptr;
        auto *waypoints = travel ? TravelWaypoints.Read<game::List<Waypoint> *>(travel) : nullptr;
        if (orbit) {
            target = (float)(90 + CurrentAngle.Read<int>(movement) / 10000);
        } else if (waypoints && waypoints->size > 0) {
            Vector2 from = game::CallVirtual<Vector2>(ship, GetDockedRootPosition);
            Vector2 to = NextPosition(waypoints->items->m_Items[0]);
            target = (float)(int)(std::atan2((double)(to.y - from.y), (double)(to.x - from.x)) * 180 / M_PI);
        }
        auto found = headings_.find(id);
        if (found == headings_.end() || orbit) {
            headings_[id] = target;
            continue;
        }
        float current = found->second;
        float delta = std::fmod(std::fmod(target - current, 360.0f) + 540.0f, 360.0f) - 180.0f;
        headings_[id] = std::fabs(delta) <= turnPerTick || std::fabs(delta) < 0.5f
                            ? target
                            : current + (float)((delta > 0) - (delta < 0)) * turnPerTick;
    }
    for (auto it = headings_.begin(); it != headings_.end();)
        it = present.count(it->first) ? std::next(it) : headings_.erase(it);
}

void Recorder::TrackLanding(Object *rocket) {
    Object *travel = game::Run<Object *>(ProjectileTravel, rocket);
    auto *waypoints = travel ? TravelWaypoints.Read<game::List<Waypoint> *>(travel) : nullptr;
    Object *data = game::Run<Object *>(GetProjectileData, rocket);
    if (!waypoints || waypoints->size == 0 || !data || SingleTarget.Read<int>(rocket) != -1) return;
    Vector2 landing = FinalPosition(waypoints->items->m_Items[waypoints->size - 1]);
    int id = ObjectId(rocket);
    auto found = rocketPaths_.find(id);
    if (found == rocketPaths_.end()) {
        int level = ProjectileLevel.Read<int>(rocket);
        auto disable = IntItems(DisableTime.Read<game::List<int> *>(data));
        auto range = IntItems(DamageRange.Read<game::List<int> *>(data));
        bool disables = disable && level < (int)disable->size() && (*disable)[level] > 0;
        RocketPath path;
        if (!disables && range && level < (int)range->size()) path.area = (*range)[level];
        found = rocketPaths_.emplace(id, path).first;
        rocketPathOrder_.push_back(id);
    }
    auto &to = found->second.to;
    if (to.empty() || std::get<1>(to.back()) != landing.x || std::get<2>(to.back()) != landing.y) {
        to.emplace_back(Seconds(), landing.x, landing.y);
    }
}

// A rocket's end as the client shows it (LogicProjectile.DestroyProjectile): one that lands plays its ImpactFX and,
// when it deals area damage, the area ring at its DamageRange; one shot down plays its DestroyedFX and the ring at its
// DamageRangeWhenNeutralized when it still deals damage then. Each end is an event of kind "rocket".
void Recorder::TrackRockets() {
    std::set<int> present;
    for (Object *rocket : SortedValues(SortedProjectiles.Read<Object *>(system_))) {
        int id = ObjectId(rocket);
        present.insert(id);
        rocketsSeen_[id] = game::Handle(rocket);
    }
    std::vector<int> gone;
    for (const auto &[id, rocket] : rocketsSeen_) {
        if (!present.count(id)) gone.push_back(id);
    }
    for (int id : gone) {
        game::Handle kept = std::move(rocketsSeen_[id]);
        rocketsSeen_.erase(id);
        Object *rocket = kept.Get();
        Object *data = game::Run<Object *>(GetProjectileData, rocket);
        if (!data || !Exploded.Read<bool>(rocket)) continue;
        int level = ProjectileLevel.Read<int>(rocket);
        int single = SingleTarget.Read<int>(rocket);
        Object *travel = game::Run<Object *>(ProjectileTravel, rocket);
        auto *waypoints = travel ? TravelWaypoints.Read<game::List<Waypoint> *>(travel) : nullptr;
        bool dartMissed = single != -1 && !game::Run<Object *>(GetGameObjectById, system_, single) && waypoints &&
                          waypoints->size > 0;
        bool landed = ProjectileHealth.Read<int>(rocket) > 0 && !dartMissed;
        auto disable = IntItems(DisableTime.Read<game::List<int> *>(data));
        auto range = IntItems(DamageRange.Read<game::List<int> *>(data));
        auto neutralRange = IntItems(DamageRangeNeutralized.Read<game::List<int> *>(data));
        std::optional<int> area;
        if (landed) {
            bool disables = disable && level < (int)disable->size() && (*disable)[level] > 0;
            if (single == -1 && !disables && range && level < (int)range->size()) area = (*range)[level];
        } else if (game::Run<int>(DamageWhenNeutralized, data, level, system_) > 0 && neutralRange &&
                   level < (int)neutralRange->size() && (*neutralRange)[level] > 0) {
            area = (*neutralRange)[level];
        }
        auto fx = TextOf((landed ? ImpactFX : DestroyedFX).Read<game::String *>(data));
        Vector2 position = Position(rocket);
        int owner = Owner(objects::Owner(rocket), OwnerIsBot.Read<bool>(rocket) ? "bot" : Kind(rocket, std::nullopt));
        events_.push_back({{"t", Seconds()},
                           {"kind", "rocket"},
                           {"rocket", id},
                           {"fx", fx ? Json(Lower(*fx)) : Json()},
                           {"x", position.x},
                           {"y", position.y},
                           {"area", Optional(area)},
                           {"owner", owner}});
    }
}

// The threat circle a module shows while charging, and its radius: Destiny's and Vengeance's round the ship at the
// effect radius, Leap's and Dispatch's at the target at their area's radius; null for any other.
Json Recorder::Threat(Object *module) const {
    Object *data = ModuleDataOf(module);
    int radius = game::Run<int>(GetEffectRadius, data, ModuleLevelOf(module), system_,
                                game::Run<int>(LightUpgradeLevel, module));
    if (IsTeleport.Read<bool>(data)) return Json();
    if (IsDestiny.Read<bool>(data)) return {{"kind", "destiny"}, {"radius", radius}};
    if (IsLeap(data)) return {{"kind", "leap"}, {"radius", LeapAOERange.Read<int>(data)}};
    if (game::Run<bool>(IsDispatch, data)) return {{"kind", "dispatch"}, {"radius", DispatchAOERange.Read<int>(data)}};
    return AutoActivateHealth.Read<int>(data) > 0 ? Json{{"kind", "vengeance"}, {"radius", radius}} : Json();
}

// A module's full activation prep, effect and cooldown in ticks, the totals ModuleButton2 fills its bar against.
Json Recorder::ModuleTimes(Object *module) const {
    Object *data = ModuleDataOf(module);
    int level = ModuleLevelOf(module);
    Object *quantum = game::Run<Object *>(GetQuantumData, module);
    int perSecond = TicksPerSecondField.Read<int>(nullptr);
    return {game::Run<int>(PrepSeconds, data, system_, level) * perSecond,
            game::Run<int>(EffectDurationX10, data, level, system_, quantum) * perSecond / 10,
            game::Run<int>(ActivationDelay, data, level, system_, quantum) * perSecond};
}

// Where a charging module's line goes, as NotifyModuleInPrep finds it: a static target's dock, Leap's move target,
// else the activation position; none for a Leap without a target or a module with no position.
std::optional<std::pair<int, int>> Recorder::PrepTarget(Object *module) const {
    Object *data = ModuleDataOf(module);
    Object *target = game::Run<Object *>(GetGameObjectById, system_, ActivationTargetId.Read<int>(module));
    Vector2 at = ActivationPosition.Read<Vector2>(module);
    if (!target && (IsLeap(data) || (at.x == 0 && at.y == 0))) return std::nullopt;
    if (IsLeap(data) && target) {
        Object *moveTo = objects::StaticObject(system_, game::Run<int>(LeapMoveTarget, module));
        at = moveTo ? DockPosition(moveTo) : Position(target);
    }
    if (target && game::IsA(target, LogicStaticObject)) at = DockPosition(target);
    return std::pair{at.x, at.y};
}

std::vector<std::vector<int>> Recorder::ShipFire(Object *ship) const {
    std::vector<std::vector<int>> rows;
    if (game::CallVirtual<bool>(ship, ShipIsDisabled) || game::Run<bool>(IsDoingSetup, ship)) return rows;
    Object *data = Data(ship);
    if (data == game::Run<Object *>(GetBaseDestroyer, Tables()) ||
        data == game::Run<Object *>(GetDarkDestroyer, Tables())) {
        int docked = DockedObjectId(ship);
        if (docked != -1) rows.push_back({ObjectId(ship), docked, -1, -2});
        return rows;
    }
    Object *weapon = game::CallVirtual<Object *>(ship, GetWeaponModule, (int8_t)-1);
    if (!weapon) return rows;
    Object *weaponData = ModuleDataOf(weapon);
    if (IsProjectileWeapon.Read<bool>(weaponData) || IsPulse.Read<bool>(weaponData)) return rows;
    Object *link = LinkInfo.Read<Object *>(weapon);
    int linked = link ? OutgoingLinkedTarget.Read<int>(link) : -1;
    if (linked != -1) {
        rows.push_back({ObjectId(ship), linked, -1, -1});
        return rows;
    }
    Object *combat = Component(ship, LogicCombatComponent);
    if (!combat) return rows;
    auto *targets = NewGameObjectList();
    game::Run<void>(AddAllValidTargets, combat, targets, DockedObjectId(ship));
    auto ids = IntItems(TargetIds.Read<game::List<int> *>(combat));
    auto counters = IntItems(FrameCounters.Read<game::List<int> *>(combat));
    for (Object *target : ListItems(targets, "targets")) {
        int ticks = -1;
        if (SyncedProjectile.Read<bool>(weaponData)) {
            int slot = -1;
            if (ids) {
                auto found = std::find(ids->begin(), ids->end(), ObjectId(target));
                slot = found == ids->end() ? -1 : (int)(found - ids->begin());
            }
            int counter = slot >= 0 && counters && slot < (int)counters->size() ? (*counters)[slot] : INT32_MAX;
            // The counter reads int.MaxValue from the tick the bullet lands until the next is fired.
            ticks = counter == INT32_MAX ? 0 : counter;
        }
        rows.push_back({ObjectId(ship), ObjectId(target), ticks, -1});
    }
    return rows;
}

// A base with fitted weapons targets with each weapon's own combat component; one without fires at a single target.
std::vector<std::vector<int>> Recorder::StationFire(Object *station) const {
    std::vector<std::vector<int>> rows;
    if (game::CallVirtual<bool>(station, ObjectIsDisabled)) return rows;
    auto *combats = CustomWeaponsCombat.Read<game::List<Object *> *>(station);
    if (!combats) {
        int target = game::Run<int>(StationTargetId, station);
        if (target != -1) rows.push_back({ObjectId(station), target, -1, -1});
        return rows;
    }
    auto *weapons = CustomWeaponModules.Read<game::List<Object *> *>(station);
    for (int index = 0; index < combats->size; index++) {
        Object *weapon = weapons ? ListAt(weapons, index, "station weapons") : nullptr;
        if (!weapon) continue;
        Object *weaponData = ModuleDataOf(weapon);
        if (IsProjectileWeapon.Read<bool>(weaponData) || IsPulse.Read<bool>(weaponData)) continue;
        Object *combat = combats->items->m_Items[index];
        if (!combat) continue;
        auto *targets = NewGameObjectList();
        game::Run<void>(AddAllValidTargets, combat, targets, -1);
        auto ids = IntItems(TargetIds.Read<game::List<int> *>(combat));
        auto counters = IntItems(FrameCounters.Read<game::List<int> *>(combat));
        for (Object *target : ListItems(targets, "targets")) {
            int ticks = -1;
            if (SyncedProjectile.Read<bool>(weaponData)) {
                int slot = -1;
                if (ids) {
                    auto found = std::find(ids->begin(), ids->end(), ObjectId(target));
                    slot = found == ids->end() ? -1 : (int)(found - ids->begin());
                }
                int counter = slot >= 0 && counters && slot < (int)counters->size() ? (*counters)[slot] : INT32_MAX;
                ticks = counter == INT32_MAX ? 0 : counter;
            }
            rows.push_back({ObjectId(station), ObjectId(target), ticks, index});
        }
    }
    return rows;
}

// The longest reach of the ship's weapon modules, as the client's attack range ring shows it; none for none.
std::optional<int> Recorder::WeaponRange(Object *ship) const {
    auto *slots = ModuleSlots.Read<game::List<Object *> *>(ship);
    if (!slots) return std::nullopt;
    int weaponSlot = WeaponSlot.Constant<int>();
    std::optional<int> most;
    for (Object *slot : ListItems(slots, "module slots")) {
        Object *module = SlotModule.Read<Object *>(slot);
        if (SlotType.Read<int>(slot) != weaponSlot || !module) continue;
        int range = game::RunStatic<int>(GetWeaponRange, module, system_);
        if (range > 0) most = std::max(most.value_or(range), range);
    }
    return most;
}

int Recorder::ShieldMax(Object *ship) const {
    Object *shield = game::Run<Object *>(GetInstalledShieldModule, ship);
    if (!shield || IsAlphaShield.Read<bool>(ModuleDataOf(shield))) return 0;
    return game::Run<int>(GetShieldStrength, ModuleDataOf(shield), ModuleLevelOf(shield),
                          game::Run<int>(GetStarType, system_));
}

// The damage radius of a ship that blows up when destroyed (a Destroyer), or none.
std::optional<int> Recorder::BlastRadius(Object *ship) const {
    auto *slots = ModuleSlots.Read<game::List<Object *> *>(ship);
    if (!slots) return std::nullopt;
    std::optional<int> most;
    for (Object *slot : ListItems(slots, "module slots")) {
        Object *module = SlotModule.Read<Object *>(slot);
        if (!module || !AOEOnDestroy.Read<bool>(ModuleDataOf(module))) continue;
        int radius = game::Run<int>(GetEffectRadius, ModuleDataOf(module), ModuleLevelOf(module), system_,
                                    game::Run<int>(LightUpgradeLevel, module));
        most = std::max(most.value_or(radius), radius);
    }
    return most;
}

void Recorder::Sample() {
    objects::CheckWaypointSize();
    Turn();
    TrackRockets();
    if ((CurrentSubtick.Read<int>(system_) - startSubtick_) % FrameTicks != 0) return;
    // What the weapons draw this frame (ShipFire, StationFire).
    Json fire = Json::array();
    Json shipRows = Json::array();
    game::Refs ships = SortedValues(SortedShips.Read<Object *>(system_));
    for (Object *ship : ships) {
        Object *data = ShipData(ship);
        int id = ObjectId(ship);
        if (!shipIds_.count(id)) {
            shipIds_.insert(id);
            int upgrade = ShipUpgradeLevel.Read<int>(ship);
            int level = std::max(0, upgrade);
            auto models = ListItems(ShipModels.Read<game::List<game::String *> *>(data), "ship models");
            auto name = NameOfData(data);
            auto modules = Modules(ship);
            Json moduleNames, timers, radii, levels, threats, lines;
            if (modules) {
                moduleNames = timers = radii = levels = threats = lines = Json::array();
                for (Object *module : *modules) {
                    Object *moduleData = ModuleDataOf(module);
                    moduleNames.push_back(NameOfData(moduleData).value_or(""));
                    timers.push_back(ModuleTimes(module));
                    radii.push_back(game::Run<int>(GetEffectRadius, moduleData, ModuleLevelOf(module), system_,
                                                   game::Run<int>(LightUpgradeLevel, module)));
                    levels.push_back(ModuleLevelOf(module) + 1);
                    threats.push_back(Threat(module));
                    lines.push_back(DrawsTargetLine(moduleData));
                }
            }
            Json bound;
            Object *handler = AIHandler.Read<Object *>(ship);
            if (handler && game::IsA(handler, LogicBomberAIHandler)) {
                if (Object *sector = game::Run<Object *>(CenterSectorToFireAt, handler)) {
                    bound = {SectorQ.Read<int>(sector), SectorR.Read<int>(sector)};
                }
            }
            ships_.push_back(
                {id,
                 {{"name", Optional(name)},
                  {"level", upgrade + 1},
                  {"owner", Owner(objects::Owner(ship), Kind(ship, name))},
                  {"model",
                   models.empty() ? Json() : Json(game::Text(models[std::min(level, (int)models.size() - 1)]))},
                  {"scale", ModelScale.Read<int>(data)},
                  {"drone", ShipIsDrone.Read<bool>(data)},
                  {"maxHp", game::Run<int>(GetMaxHP, ship)},
                  {"maxShield", ShieldMax(ship)},
                  {"range", Optional(WeaponRange(ship))},
                  {"modules", moduleNames},
                  {"timers", timers},
                  {"radii", radii},
                  {"levels", levels},
                  {"threats", threats},
                  {"lines", lines},
                  {"label", Json()},
                  {"bound", bound},
                  {"blast", Optional(BlastRadius(ship))}}});
        }
        Object *shield = game::Run<Object *>(GetInstalledShieldModule, ship);
        int flags = (game::CallVirtual<bool>(ship, ShipIsDisabled) ? FlagDisabled : 0) |
                    (game::Run<bool>(IsSolitudeActive, ship) ? FlagSolitude : 0) |
                    (game::Run<bool>(IsStealthed, ship) ? FlagStealthed : 0) |
                    (shield && DisableShieldTicks.Read<int>(shield) > 0 ? FlagShieldDown : 0) |
                    (game::Run<bool>(IsInvulnerable, ship) ? FlagInvulnerable : 0);
        Vector2 position = Position(ship);
        // Alpha Shield's strength is a fixed 999999 that damage never lowers, so its row carries 0.
        int shieldLeft =
            !shield || IsAlphaShield.Read<bool>(ModuleDataOf(shield)) ? 0 : ShieldLifeRemaining.Read<int>(shield);
        auto shots = ShipFire(ship);
        for (const auto &shot : shots) fire.push_back(shot);
        std::vector<int> row{id,
                             position.x,
                             position.y,
                             game::Run<int>(GetCurrentHP, ship),
                             shieldLeft,
                             flags,
                             !shots.empty() && shots[0][3] == -1 ? shots[0][1] : -1};
        // A ship's route when it has waypoints: the ticks until it departs (-1 once moving), the travel time the
        // client prints on the first leg while it waits, then the x and y of each point the route passes.
        Object *travel = TravelComponent(ship);
        auto *waypoints = travel ? TravelWaypoints.Read<game::List<Waypoint> *>(travel) : nullptr;
        if (waypoints && waypoints->size > 0) {
            bool waiting = IsPreparingToDepart(travel);
            Waypoint first = waypoints->items->m_Items[0];
            row.push_back(waiting ? game::Run<int>(RemainingTicksToDepart, travel) : -1);
            int shown = 0;
            if (waiting) {
                int distance = Distance(Position(ship), NextPosition(first));
                shown = MovePadding.Read<uint8_t>(nullptr) +
                        game::Run<int>(RoughTravelSeconds, ship, distance, FinalWaypointObjectId(first));
            }
            row.push_back(shown);
            row.push_back(NextPosition(first).x);
            row.push_back(NextPosition(first).y);
            for (int i = 0; i < waypoints->size; i++) {
                Vector2 final = FinalPosition(waypoints->items->m_Items[i]);
                if (final.x != row[row.size() - 2] || final.y != row[row.size() - 1]) {
                    row.push_back(final.x);
                    row.push_back(final.y);
                }
            }
        }
        shipRows.push_back(row);
    }
    Json moduleRows = Json::array();
    for (Object *ship : ships) {
        int index = 0;
        for (Object *module : Modules(ship).value_or(game::Refs{})) {
            int prep = PrepTicks.Read<int>(module), effect = EffectTimer.Read<int>(module),
                cooldown = CooldownTimer.Read<int>(module);
            if (prep > 0 || effect > 0 || cooldown > 0) {
                std::vector<int> row{ObjectId(ship), index, prep, effect, cooldown};
                if (prep > 0 && DrawsTargetLine(ModuleDataOf(module))) {
                    if (auto at = PrepTarget(module)) {
                        row.push_back(at->first);
                        row.push_back(at->second);
                    }
                }
                moduleRows.push_back(row);
            }
            index++;
        }
    }
    Json rockets = Json::array();
    int starType = game::Run<int>(GetStarType, system_);
    for (Object *rocket : SortedValues(SortedProjectiles.Read<Object *>(system_))) {
        Vector2 position = Position(rocket);
        Object *data = game::Run<Object *>(GetProjectileData, rocket);
        int health = ProjectileHealth.Read<int>(rocket);
        // Health and its full value as ClientProjectile.UpdateHealthBar takes it: the level's HP, or the health if
        // higher.
        int full = std::max(data ? game::Run<int>(ProjectileHP, data, ProjectileLevel.Read<int>(rocket), starType) : 0,
                            health);
        int owner = Owner(objects::Owner(rocket), OwnerIsBot.Read<bool>(rocket) ? "bot" : Kind(rocket, std::nullopt));
        rockets.push_back({ObjectId(rocket), Optional(NameOfData(data)), position.x, position.y, owner, health, full});
        TrackLanding(rocket);
    }
    for (auto &item : statics_) {
        if (!item.gone && !objects::StaticObject(system_, item.id)) item.gone = Seconds();
    }
    for (Object *item : StaticObjects(system_)) {
        int id = ObjectId(item);
        if (staticIds_.count(id)) continue;
        statics_.push_back(Describe(item, Seconds()));
        staticIds_.insert(id);
    }
    game::Refs all = SortedValues(AllObjects.Read<Object *>(system_));
    std::set<int> allIds;
    for (Object *item : all) allIds.insert(ObjectId(item));
    for (auto &spawner : spawners_) {
        if (!spawner.gone && !allIds.count(spawner.id)) spawner.gone = Seconds();
    }
    for (Object *found : all) {
        if (!game::IsA(found, LogicShipSpawner) || spawnerIds_.count(ObjectId(found))) continue;
        Vector2 at = Position(found);
        auto *toSpawn = ShipsToSpawn.Read<game::List<Object *> *>(found);
        auto *places = SpawnPositions.Read<game::List<Vector2> *>(found);
        Json coming = Json::array();
        for (int i = 0; toSpawn && i < toSpawn->size; i++) {
            Object *data = toSpawn->items->m_Items[i];
            Vector2 place = places && i < places->size ? places->items->m_Items[i] : at;
            auto models = ListItems(ShipModels.Read<game::List<game::String *> *>(data), "ship models");
            coming.push_back({Optional(NameOfData(data)), models.empty() ? Json() : Json(game::Text(models[0])),
                              ModelScale.Read<int>(data), place.x, place.y});
        }
        Spawner spawner;
        spawner.id = ObjectId(found);
        spawner.x = at.x;
        spawner.y = at.y;
        spawner.radius = SpawnerRadius.Read<int>(found);
        spawner.appeared = Seconds();
        spawner.spawnsAt = Round2(Seconds() + TicksForSpawn.Read<int>(found) / (double)ConstTicksPerSecond);
        spawner.ships = coming;
        spawners_.push_back(spawner);
        spawnerIds_.insert(spawner.id);
    }
    Object *blueStar = BlueStarStats.Read<Object *>(system_);
    Json zone;
    if (blueStar) {
        zone = {game::Run<int>(CurrentKillRadius, blueStar), PeriodTimer.Read<int>(blueStar) / ConstTicksPerSecond,
                KillRadiusReduction.Read<int>(blueStar)};
    }
    // Damaged planets only; a planet missing here is at full hull.
    Json planets = Json::array();
    for (Object *item : StaticObjects(system_)) {
        if (!game::IsA(item, LogicPlanet)) continue;
        Object *data = game::Run<Object *>(GetPlanetData, item);
        int most = data ? PlanetMaxHealth.Read<int>(data) : 0;
        int health = PlanetHealth.Read<int>(item);
        if (most > 0 && health < most * 10000) planets.push_back({ObjectId(item), health});
    }
    // Cerberus bases: [id, hull, shield, then the ids of what its weapons are firing at].
    Json bases = Json::array();
    for (Object *item : StaticObjects(system_)) {
        if (!game::IsA(item, LogicCerberusStation)) continue;
        auto shots = StationFire(item);
        std::vector<int> row{ObjectId(item), StationHp.Read<int>(item), StationShield.Read<int>(item)};
        for (const auto &shot : shots) {
            fire.push_back(shot);
            if (std::find(row.begin() + 3, row.end(), shot[1]) == row.end()) row.push_back(shot[1]);
        }
        bases.push_back(row);
    }
    Json shields = AreaShields();
    TrackHidden();
    double now = Seconds();
    frameTimes_.push_back(now);
    Json headings = Json::array();
    for (Object *ship : ships) {
        auto found = headings_.find(ObjectId(ship));
        headings.push_back({ObjectId(ship), (int)std::nearbyint(found != headings_.end() ? found->second : 35.0f)});
    }
    frames_.push_back({{"t", now},
                       {"ships", shipRows},
                       {"rockets", rockets},
                       {"zone", zone},
                       {"planets", planets.empty() ? Json() : planets},
                       {"modules", moduleRows.empty() ? Json() : moduleRows},
                       {"fire", fire.empty() ? Json() : fire},
                       {"headings", headings},
                       {"bases", bases.empty() ? Json() : bases},
                       {"shields", shields.empty() ? Json() : shields}});
}

void Recorder::KeepFramesFrom(double seconds) {
    auto first = std::find_if(frameTimes_.begin(), frameTimes_.end(), [&](double time) { return time >= seconds; });
    int drop = std::min((int)(first - frameTimes_.begin()), (int)frames_.size() - 1);
    if (drop > 0) {
        frames_.erase(frames_.begin(), frames_.begin() + drop);
        frameTimes_.erase(frameTimes_.begin(), frameTimes_.begin() + drop);
    }
}

Json Recorder::ToJson(int64_t starId) const {
    Object *grid = HexGrid.Read<Object *>(system_);
    Json sectors = Json::array();
    for (Object *sector : Sectors(system_)) {
        Vector2 centre = game::Run<Vector2>(GetCenterPosition, sector, grid);
        sectors.push_back({{"q", SectorQ.Read<int>(sector)},
                           {"r", SectorR.Read<int>(sector)},
                           {"x", centre.x},
                           {"y", centre.y},
                           {"level", Optional(PlanetLevel(sector))}});
    }
    Json statics = Json::array();
    for (const auto &item : statics_) {
        statics.push_back({{"id", item.id},
                           {"kind", item.kind},
                           {"name", Optional(item.name)},
                           {"x", item.x},
                           {"y", item.y},
                           {"model", Optional(item.model)},
                           {"hydro", Optional(item.hydro)},
                           {"credit", item.credit},
                           {"maxHp", Optional(item.maxHp)},
                           {"healthBar", item.healthBar},
                           {"size", Optional(item.size)},
                           {"baseHp", Optional(item.baseHp)},
                           {"baseShield", Optional(item.baseShield)},
                           {"level", Optional(item.level)},
                           {"range", Optional(item.range)},
                           {"weapons", item.weapons ? Json(*item.weapons) : Json()},
                           {"vulnerableTo", Optional(item.vulnerableTo)},
                           {"member", Optional(item.member)},
                           {"boost", item.boost ? Json(*item.boost) : Json()},
                           {"appeared", Optional(item.appeared)},
                           {"gone", Optional(item.gone)}});
    }
    Json spawners = Json::array();
    for (const auto &spawner : spawners_) {
        spawners.push_back({{"id", spawner.id},
                            {"x", spawner.x},
                            {"y", spawner.y},
                            {"radius", spawner.radius},
                            {"appeared", spawner.appeared},
                            {"spawnsAt", spawner.spawnsAt},
                            {"gone", Optional(spawner.gone)},
                            {"ships", spawner.ships}});
    }
    Json ships = Json::object();
    for (const auto &[id, ship] : ships_) ships[std::to_string(id)] = ship;
    Json hidden = Json::array();
    for (const auto &span : hidden_) hidden.push_back({span.q, span.r, span.from, Optional(span.to)});
    Json paths = Json::object();
    for (int id : rocketPathOrder_) {
        const RocketPath &path = rocketPaths_.at(id);
        Json to = Json::array();
        for (const auto &[at, x, y] : path.to) to.push_back({at, x, y});
        paths[std::to_string(id)] = {{"area", Optional(path.area)}, {"to", to}};
    }
    auto *sizes = AsteroidDisplaySizes.Read<game::Array<int> *>(Globals());
    Json asteroidSizes;
    if (sizes) asteroidSizes = std::vector<int>(sizes->m_Items, sizes->m_Items + sizes->capacity);
    return {{"star", std::to_string(starId)},
            {"title", Json()},
            {"dark", game::Run<bool>(GetIsDarkRedStar, system_)},
            {"starType", std::to_string(game::Run<int>(GetStarType, system_))},
            {"level", SolarSystemGenLevel.Read<int>(system_)},
            {"starModel", Optional(StarModel(system_))},
            {"ticksPerSecond", ConstTicksPerSecond},
            {"damageFrameTicks", TicksPerDamageFrame.Read<int>(nullptr)},
            {"frameTicks", FrameTicks},
            {"edge", EdgeSize.Read<int>(grid)},
            {"asteroidSizes", asteroidSizes},
            {"sectors", sectors},
            {"statics", statics},
            {"spawners", spawners},
            {"players", players_},
            {"ships", ships},
            {"frames", frames_},
            {"events", events_},
            {"supernova", Json()},
            {"flareup", flareup_ ? Json{flareup_->first, flareup_->second} : Json()},
            {"hiddenSectors", hidden},
            {"rocketPaths", paths}};
}

}  // namespace hades::pilot::replay
