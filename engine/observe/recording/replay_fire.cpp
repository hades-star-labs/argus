#include "replay.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"

#include <algorithm>
#include <cmath>

// What a recorded ship or station can fire, how far and how hard (Recorder, replay.hpp).
namespace hades::pilot::replay {

namespace {

using namespace objects;

const game::ClassName LogicTime{"Logic", "Logic", "LogicTime"};
const game::FieldName TicksPerSecondField{LogicTime, "TicksPerSecond"};
const game::FieldName TicksPerDamageFrame{LogicTime, "TicksPerDamageFrame"};
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::FieldName SortedProjectiles{names::LogicSolarSystem, "SortedProjectiles"};
const game::FieldName AllObjects{names::LogicSolarSystem, "AllObjects"};
const game::FieldName HexGrid{names::LogicSolarSystem, "HexGrid"};
const game::FieldName QuantumStar{names::LogicSolarSystem, "QuantumStar"};
const game::FieldName BlueStarStats{names::LogicSolarSystem, "BlueStarStats"};
const game::FieldName SolarSystemGenLevel{names::LogicSolarSystem, "SolarSystemGenLevel"};
const game::FieldName PlatinumStarIndex{names::LogicSolarSystem, "PlatinumStarIndex"};
const game::MethodName GetStarType{names::LogicSolarSystem, "GetStarType", 0};
const game::MethodName GetGameObjectById{names::LogicSolarSystem, "GetGameObjectById", 1};
const game::ClassName LogicSolarSystemGenData{"Logic", "Logic", "LogicSolarSystemGenData"};
const game::FieldName DestroyersToSpawn{LogicSolarSystemGenData, "DestroyersToSpawn"};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName EdgeSize{LogicHexGridMap, "EdgeSize"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SortedPlanetsAndMoons{LogicSector, "SortedPlanetsAndMoons"};
const game::MethodName IsVisibleByPlayer{LogicSector, "IsVisibleByPlayer", 1};
const game::MethodName GetCenterPosition{LogicSector, "GetCenterPosition", 1};
const game::MethodName GetSectorRSPlanetLevel{LogicSector, "GetSectorRSPlanetLevel", 0};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::FieldName AppearanceVariation{LogicPlanet, "AppearanceVariation"};
const game::ClassName LogicPlanetData{"Logic", "Logic", "LogicPlanetData"};
const game::ClassName LogicAsteroidField{"Logic", "Logic", "LogicAsteroidField"};
const game::FieldName CreditStats{LogicAsteroidField, "CreditStats"};
const game::ClassName LogicCerberusStation{"Logic", "Logic", "LogicCerberusStation"};
const game::FieldName CustomWeaponModules{LogicCerberusStation, "m_lstCustomWeaponModules"};
const game::FieldName CustomWeaponsCombat{LogicCerberusStation, "m_lstCustomWeaponsCombatComponents"};
const game::FieldName VulnerableToPlayer{LogicCerberusStation, "VulnerableToPlayer"};
const game::MethodName StationTargetId{LogicCerberusStation, "get_TargetId", 0};
const game::ClassName LogicCerberusStationData{"Logic", "Logic", "LogicCerberusStationData"};
const game::ClassName LogicSpaceBuildingData{"Logic", "Logic", "LogicSpaceBuildingData"};
const game::FieldName PrefabModel{LogicSpaceBuildingData, "PrefabModel"};
const game::ClassName LogicPlayerInfo{"Logic", "Logic", "LogicPlayerInfo"};
const game::ClassName LogicQuantumStarInstanceData{"Logic", "Logic", "LogicQuantumStarInstanceData"};
const game::MethodName IsInFlareup{LogicQuantumStarInstanceData, "IsInFlareup", 0};
const game::ClassName LogicQuantumStarIncomingGate{"Logic", "Logic", "LogicQuantumStarIncomingGate"};
const game::ClassName LogicGlobals{"Logic", "Logic", "LogicGlobals"};
const game::FieldName DNExpeditionTime{LogicGlobals, "DNExpeditionTime"};
const game::FieldName PlatinumStars{LogicGlobals, "PlatinumStars"};
const game::FieldName AsteroidDisplaySizes{LogicGlobals, "AsteroidDisplaySizes"};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::MethodName GetBaseDestroyer{LogicDataTables, "GetBaseDestroyer", 0};
const game::MethodName GetDarkDestroyer{LogicDataTables, "GetDarkDestroyer", 0};
const game::ClassName LogicStarData{"Logic", "Logic", "LogicStarData"};
const game::ClassName LogicStar{"Logic", "Logic", "LogicStar"};
const game::FieldName ShipUpgradeLevel{LogicCapitalShip, "ShipUpgradeLevel"};
const game::FieldName ModuleSlots{LogicCapitalShip, "ModuleSlots"};
const game::FieldName AIHandler{LogicCapitalShip, "AIHandler"};
const game::MethodName GetInstalledShieldModule{LogicCapitalShip, "GetInstalledShieldModule", 0};
const game::MethodName ShipIsDisabled{LogicCapitalShip, "IsDisabled", 0};
const game::MethodName IsStealthed{LogicCapitalShip, "IsStealthed", 0};
const game::MethodName IsInvulnerable{LogicCapitalShip, "IsInvulnerable", 0};
const game::MethodName IsDoingSetup{LogicCapitalShip, "IsDoingSetup", 0};
const game::MethodName GetWeaponModule{LogicCapitalShip, "GetWeaponModule", 1};
const game::MethodName GetDockedRootPosition{LogicCapitalShip, "GetDockedRootPosition", 0};
const game::MethodName ObjectIsDisabled{LogicGameObject, "IsDisabled", 0};
const game::ClassName LogicCapitalShipData{"Logic", "Logic", "LogicCapitalShipData"};
const game::FieldName ModelScale{LogicCapitalShipData, "ModelScale"};
const game::ClassName LogicModuleSlot{"Logic", "Logic", "LogicModuleSlot"};
const game::FieldName SlotModule{LogicModuleSlot, "Module"};
const game::FieldName SlotType{LogicModuleSlot, "SlotType"};
const game::ClassName LogicModule{"Logic", "Logic", "LogicModule"};
const game::FieldName ModuleDataField{LogicModule, "m_data"};
const game::FieldName ZeroBasedUpgradeLevel{LogicModule, "ZeroBasedUpgradeLevel"};
const game::FieldName ShieldLifeRemaining{LogicModule, "ShieldLifeRemaining"};
const game::MethodName LightUpgradeLevel{LogicModule, "get_LightUpgradeLevel", 0};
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
const game::ClassName LogicProjectile{"Logic", "Logic", "LogicProjectile"};
const game::MethodName GetProjectileData{LogicProjectile, "GetProjectileData", 0};
const game::ClassName LogicProjectileData{"Logic", "Logic", "LogicProjectileData"};
const game::FieldName DisableTime{LogicProjectileData, "DisableTime"};
const game::FieldName DamageRange{LogicProjectileData, "DamageRange"};
const game::MethodName DamageWhenNeutralized{
    LogicProjectileData, "GetDamageWhenNeutralized", {"System.Int32", "Logic.LogicSolarSystem"}};
const game::FieldName ImpactFX{LogicProjectileData, "ImpactFX"};
const game::FieldName DestroyedFX{LogicProjectileData, "DestroyedFX"};
const game::ClassName CustomMovementClass{LogicWaypointTravelComponent, "LogicTravelComponentCustomMovement"};
const game::FieldName CurrentAngle{CustomMovementClass, "CurrentAngle"};
const game::ClassName LogicShipSpawner{"Logic", "Logic", "LogicShipSpawner"};
const game::FieldName ShipsToSpawn{LogicShipSpawner, "ShipsToSpawn"};
const game::FieldName SpawnPositions{LogicShipSpawner, "SpawnPositions"};
const game::ClassName LogicBlueStarMissionStats{"Logic", "Logic", "LogicBlueStarMissionStats"};
const game::ClassName LogicClientGlobals{"Logic", "Logic", "LogicClientGlobals"};

Object *ModuleDataOf(Object *module) { return ModuleDataField.Read<Object *>(module); }
int ModuleLevelOf(Object *module) { return ZeroBasedUpgradeLevel.Read<int>(module); }
bool IsLeap(Object *data) { return game::Run<bool>(GetIsLeap, data); }

std::optional<std::vector<int>> IntItems(game::List<int> *list) {
    if (!list) return std::nullopt;
    return ListItems(list, "numbers");
}

}  // namespace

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

}  // namespace hades::pilot::replay
