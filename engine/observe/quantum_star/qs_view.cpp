#include "qs_view.hpp"

#include "game_names.hpp"
#include "game_objects.hpp"

#include <atomic>
#include <map>
#include <mutex>
#include <set>

#include "utc.hpp"

namespace hades::pilot::qs_view {

namespace {

using game::Object;
using namespace objects;
using service::Json;

const game::FieldName QuantumStarField{names::LogicSolarSystem, "QuantumStar"};
const game::FieldName SystemLog{names::LogicSolarSystem, "SystemLog"};
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};

const game::ClassName InstanceData{"Logic", "Logic", "LogicQuantumStarInstanceData"};
const game::FieldName StarLevel{InstanceData, "StarLevel"};
const game::FieldName AllianceId{InstanceData, "AllianceID"};
const game::FieldName Gates{InstanceData, "m_lstGates"};
const game::FieldName NumDaysPerReveal{InstanceData, "NumDaysPerReveal"};
const game::FieldName TicksToReveal{InstanceData, "TicksRemainingUntilDarkNebulaAreaIsRevealed"};
const game::FieldName TicksToConceal{InstanceData, "TicksRemainingUntilDarkNebulaAreaIsConcealed"};
const game::FieldName HoursRushed{InstanceData, "NumHoursAlreadyRushed"};
const game::FieldName SupernovaTimestamp{InstanceData, "SupernovaTimestamp"};
const game::FieldName LastTotalHydro{InstanceData, "LastFlareupTotalHydro"};
const game::FieldName LastCollectedHydro{InstanceData, "LastFlareupCollectedHydro"};
const game::FieldName ShipmentMultiplier{InstanceData, "ShipmentValueMultiplierFP"};
const game::FieldName ShipmentsCollected{InstanceData, "ShipmentsCollectedOnLastFlareup"};
const game::FieldName BasesDestroyed{InstanceData, "CerberusBasesDestroyedCounter"};
const game::FieldName ShowIcePlanet{InstanceData, "ShowIcePlanetOnNextFlareup"};

const game::ClassName IncomingGate{"Logic", "Logic", "LogicQuantumStarIncomingGate"};
const game::FieldName GateObjectId{IncomingGate, "GateObjectID"};
const game::FieldName GateMember{IncomingGate, "Member"};
const game::FieldName GateBoosts{IncomingGate, "EnableQuantumBoostsDuringFlareup"};

const game::ClassName PlayerInfo{"Logic", "Logic", "LogicPlayerInfo"};
const game::FieldName InfoPlayerId{PlayerInfo, "PlayerID"};
const game::FieldName InfoPlayerName{PlayerInfo, "PlayerName"};

const game::ClassName LogEntry{"Logic", "Logic", "LogicStarSystemLogEntry"};
const game::ClassName LogEntryType{LogEntry, "LogEntryType"};
const game::FieldName EntryType{LogEntry, "EntryType"};
const game::FieldName EntryPlayer{LogEntry, "PlayerInfo"};
const game::FieldName EntryPlayer2{LogEntry, "PlayerInfo2"};
const game::FieldName EntryPlayerIdOld{LogEntry, "PlayerID_deprecated_use_info_if_available"};
const game::FieldName EntryTimestamp{LogEntry, "Timestamp"};
const game::FieldName EntryObjectId{LogEntry, "ObjectID"};
const game::FieldName EntryDataIdx{LogEntry, "DataIdx"};
const game::FieldName EntryPosition{LogEntry, "Position"};
const game::FieldName EntryChannel{LogEntry, "ChannelIdx"};

const game::ClassName StorageComponent{"Logic", "Logic", "LogicArtifactStorageComponent"};
const game::FieldName StoredArtifacts{StorageComponent, "m_lstStoredArtifacts"};
const game::FieldName MaxArtifacts{StorageComponent, "MaxArtifacts"};
const game::ClassName StoredArtifact{StorageComponent, "StoredArtifact"};
const game::FieldName StoredItem{StoredArtifact, "TransportItem"};
const game::FieldName StoredDisablePickup{StoredArtifact, "DisablePickup"};
const game::ClassName TransferComponent{"Logic", "Logic", "LogicArtifactTransferComponent"};
const game::FieldName TransferDeposit{TransferComponent, "HydrogenDeposit"};
const game::FieldName TransferAuto{TransferComponent, "AutoTransferEnabled"};
const game::ClassName BoostComponent{"Logic", "Logic", "LogicArtifact2xBoostComponent"};
const game::FieldName BoostMax{BoostComponent, "MaxArtifactsToBoost"};
const game::FieldName BoostCurrent{BoostComponent, "CurrentNumArtifactsBoosted"};

const game::ClassName TransportItem{"Logic", "Logic", "LogicTransportItem"};
const game::FieldName ItemArtifact{TransportItem, "Artifact"};
const game::FieldName ItemQuantumBoosted{TransportItem, "HasEverBeenQuantumBoosted"};
const game::FieldName ItemArtifactBoosted{TransportItem, "HasEverBeenAppliedArtifactBoost"};
const game::FieldName ItemQuantumCredits{TransportItem, "QuantumCreditReward"};
const game::FieldName ItemIsRelic{TransportItem, "IsRelic"};
const game::FieldName ItemOrigin{TransportItem, "ShipmentOriginPlayerId"};
const game::ClassName ArtifactDescription{"Logic", "Logic", "LogicArtifactDescription"};
const game::FieldName ArtifactModuleType{ArtifactDescription, "ModuleType"};
const game::FieldName ArtifactLevel{ArtifactDescription, "ModuleRSLevel_ZeroBased"};
const game::FieldName ArtifactYield{ArtifactDescription, "ArtifactYieldBonus"};
const game::FieldName ArtifactQuantum{ArtifactDescription, "QuantumData"};
const game::ClassName LogicModuleData{"Logic", "Logic", "LogicModuleData"};
const game::FieldName AllPlayers{names::LogicSolarSystem, "m_lstAllPlayersInThisSystem"};
const game::ClassName CerberusStation{"Logic", "Logic", "LogicCerberusStation"};
const game::FieldName StationHp{CerberusStation, "m_hp"};
const game::FieldName StationShield{CerberusStation, "m_shield"};
const game::FieldName StationVulnerableTo{CerberusStation, "VulnerableToPlayer"};
const game::FieldName ShipUpgradeLevel{LogicCapitalShip, "ShipUpgradeLevel"};
const game::FieldName LastDamager{LogicCapitalShip, "LastDamagerPlayerId"};
const game::FieldName DestroyedPendingJump{LogicCapitalShip, "DestroyedPendingJump"};
const game::FieldName InfoRSLevel{PlayerInfo, "RSLevel"};
const game::ClassName LogicDataTablesClass{"Logic", "Logic", "LogicDataTables"};
const game::MethodName RegularRedStarGenData{LogicDataTablesClass, "GetRegularRedStarGenData", 0};
const game::ClassName SolarSystemGenData{"Logic", "Logic", "LogicSolarSystemGenData"};
// Declared on LogicData, which the gen data extends.
const game::ClassName LogicDataClass{"Logic", "Logic", "LogicData"};
const game::MethodName GenNumLevels{LogicDataClass, "get_NumLevels", 0};
const game::FieldName QSJumpCostsT{SolarSystemGenData, "QSJumpCosts_T"};
const game::FieldName QSJumpCostsM{SolarSystemGenData, "QSJumpCosts_M"};
const game::FieldName QSJumpCostsB{SolarSystemGenData, "QSJumpCosts_B"};
const game::MethodName ShipApplyDamage{LogicCapitalShip, "ApplyDamage", 4};
const game::MethodName StationApplyDamage{CerberusStation, "ApplyDamage", 4};
const game::ClassName LogicComponent{"Logic", "Logic", "LogicComponent"};
const game::FieldName ComponentOwner{LogicComponent, "m_owner"};
const game::ClassName MiningComponent{"Logic", "Logic", "LogicMiningComponent"};
const game::MethodName MinerAddHydrogen{MiningComponent, "AddHydrogenFP3", 1};
const game::MethodName AddHydrogenFromMining{names::LogicSolarSystem, "AddHydrogenFromMiningToPlayer", 3};
// Hydrogen in thousandths (LogicEconomyManager.FuelFPUnit), as a Miner carries it.
constexpr int64_t FuelFPUnit = 1000;
const game::ClassName SlotTypes{LogicModuleData, "ModuleSlotType"};

Json Player(Object *info) {
    if (!info) return nullptr;
    return {{"id", InfoPlayerId.Read<int64_t>(info)}, {"name", game::Text(InfoPlayerName.Read<game::String *>(info))}};
}

Json Artifact(Object *item) {
    Object *artifact = ItemArtifact.Read<Object *>(item);
    Json json = {{"relic", ItemIsRelic.Read<bool>(item)},
                 {"quantumBoosted", ItemQuantumBoosted.Read<bool>(item)},
                 {"artifactBoosted", ItemArtifactBoosted.Read<bool>(item)},
                 {"quantumCredits", ItemQuantumCredits.Read<int>(item)},
                 {"origin", ItemOrigin.Read<int64_t>(item)}};
    if (artifact) {
        json["type"] = game::EnumName(SlotTypes, ArtifactModuleType.Read<int>(artifact));
        json["level"] = ArtifactLevel.Read<int>(artifact) + 1;
        json["yield"] = ArtifactYield.Read<int>(artifact);
        json["quantum"] = ArtifactQuantum.Read<Object *>(artifact) != nullptr;
    }
    return json;
}

Json Storage(Object *item) {
    Object *storage = Component(item, StorageComponent);
    if (!storage) return nullptr;
    Json artifacts = Json::array();
    auto *list = StoredArtifacts.Read<game::List<Object *> *>(storage);
    if (list) {
        for (Object *stored : ListItems(list, "stored artifacts")) {
            Object *transport = StoredItem.Read<Object *>(stored);
            Json one = transport ? Artifact(transport) : Json::object();
            one["disablePickup"] = StoredDisablePickup.Read<bool>(stored);
            artifacts.push_back(one);
        }
    }
    return {{"max", MaxArtifacts.Read<int>(storage)}, {"artifacts", artifacts}};
}

// A Dictionary<long, LogicPlayerInfo>'s values, read as objects::DictionaryGet reads its entries.
game::Refs PlayerInfos(Object *dictionary) {
    game::Refs values;
    for (const auto &[key, value] : game::DictionaryEntries<int64_t, Object *>(dictionary)) {
        if (value) values.push_back(value);
    }
    return values;
}

struct Known {
    std::string name;
    int rsLevel;
};

std::map<int64_t, Known> PlayerNames(Object *system) {
    std::map<int64_t, Known> names;
    for (Object *info : PlayerInfos(AllPlayers.Read<Object *>(system))) {
        names[InfoPlayerId.Read<int64_t>(info)] = {game::Text(InfoPlayerName.Read<game::String *>(info)),
                                                   InfoRSLevel.Read<uint8_t>(info)};
    }
    for (const auto &[player, level] : MemberRSLevels()) {
        auto known = names.find(player);
        if (known != names.end() && known->second.rsLevel < 1) known->second.rsLevel = level;
    }
    return names;
}

Json PlayerById(const std::map<int64_t, Known> &names, int64_t id) {
    if (id == 0) return nullptr;
    auto found = names.find(id);
    return {{"id", id}, {"name", found == names.end() ? Json() : Json(found->second.name)}};
}

}  // namespace

int JumpCost(int shipDataIndex, int rsLevel) {
    Object *gen = game::Run<Object *>(RegularRedStarGenData, Tables());
    int levels = game::Run<int>(GenNumLevels, gen);
    int level = rsLevel < 1 ? 1 : rsLevel > levels ? levels - 1 : rsLevel;
    const game::FieldName &costs = shipDataIndex == 0 ? QSJumpCostsT : shipDataIndex == 1 ? QSJumpCostsM : QSJumpCostsB;
    return ListAt(costs.Read<game::List<int> *>(gen), level, "Quantum Star jump costs");
}

namespace {

// A ship a player jumps: a Transport, Miner or Battleship (capital_ships rows 0 to 2), not a drone.
bool Jumpable(Object *ship) {
    if (Owner(ship) == 0 || IsDrone(ship)) return false;
    int index = DataIndex(ShipData(ship));
    return index >= 0 && index <= 2;
}

std::string ShipName(Object *ship) { return NameOfData(ShipData(ship)).value_or("?"); }

std::string Components(Object *item) {
    static const game::FieldName List{LogicGameObject, "m_lstComponents"};
    std::string names;
    auto *list = List.Read<game::List<Object *> *>(item);
    if (!list) return names;
    for (Object *component : ListItems(list, "components")) {
        if (!component) continue;
        if (!names.empty()) names += ",";
        names += game::ClassOf(component);
    }
    return names;
}

}  // namespace

bool IsQuantumStar(Object *system) { return system && QuantumStarField.Read<Object *>(system) != nullptr; }

Json State(Object *system, bool objects) {
    Object *data = QuantumStarField.Read<Object *>(system);
    if (!data) return nullptr;
    Json json;
    json["star"] = names::SolarSystemId.Read<int64_t>(system);
    json["subtick"] = names::CurrentSubtick(system);
    json["level"] = StarLevel.Read<int>(data);
    json["alliance"] = AllianceId.Read<int64_t>(data);
    json["timers"] = {{"ticksToReveal", TicksToReveal.Read<int>(data)},
                      {"ticksToConceal", TicksToConceal.Read<int>(data)},
                      {"daysPerReveal", NumDaysPerReveal.Read<int>(data)},
                      {"hoursRushed", HoursRushed.Read<int>(data)},
                      {"supernova", SupernovaTimestamp.Read<int>(data)}};
    json["counters"] = {{"lastTotalHydro", LastTotalHydro.Read<int64_t>(data)},
                        {"lastCollectedHydro", LastCollectedHydro.Read<int64_t>(data)},
                        {"shipmentMultiplierFP", ShipmentMultiplier.Read<int>(data)},
                        {"shipmentsCollected", ShipmentsCollected.Read<int>(data)},
                        {"basesDestroyed", BasesDestroyed.Read<int>(data)},
                        {"showIcePlanet", ShowIcePlanet.Read<bool>(data)}};

    Json gates = Json::array();
    if (auto *list = Gates.Read<game::List<Object *> *>(data)) {
        for (Object *gate : ListItems(list, "Quantum Star gates")) {
            int id = GateObjectId.Read<int>(gate);
            Json one = {{"id", id},
                        {"player", Player(GateMember.Read<Object *>(gate))},
                        {"boosts", GateBoosts.Read<bool>(gate)}};
            if (Object *item = StaticObject(system, id)) {
                one["storage"] = Storage(item);
                if (Object *transfer = Component(item, TransferComponent)) {
                    one["transfer"] = {{"hydrogenDeposit", TransferDeposit.Read<int>(transfer)},
                                       {"auto", TransferAuto.Read<bool>(transfer)}};
                }
            }
            gates.push_back(one);
        }
    }
    json["gates"] = gates;

    Json ice = nullptr;
    for (Object *item : StaticObjects(system)) {
        if (Object *boost = Component(item, BoostComponent)) {
            ice = {
                {"id", ObjectId(item)}, {"max", BoostMax.Read<int>(boost)}, {"boosted", BoostCurrent.Read<int>(boost)}};
            break;
        }
    }
    json["icePlanet"] = ice;

    // The players in the star now, and each base with the player it is set against.
    Json players = Json::array();
    // Each player with the Red Star level their jumps are charged at (JumpCost).
    for (Object *info : PlayerInfos(AllPlayers.Read<Object *>(system))) {
        Json player = Player(info);
        int level = InfoRSLevel.Read<uint8_t>(info);
        if (level < 1) {
            auto levels = MemberRSLevels();
            auto found = levels.find(InfoPlayerId.Read<int64_t>(info));
            if (found != levels.end()) level = found->second;
        }
        player["rsLevel"] = level;
        players.push_back(player);
    }
    json["players"] = players;
    Json bases = Json::array();
    for (Object *item : StaticObjects(system)) {
        if (!game::IsA(item, CerberusStation)) continue;
        bases.push_back({{"id", ObjectId(item)},
                         {"name", NameOfData(Data(item)).value_or("")},
                         {"hp", StationHp.Read<int>(item)},
                         {"shield", StationShield.Read<int>(item)},
                         {"vulnerableTo", Player(StationVulnerableTo.Read<Object *>(item))}});
    }
    json["bases"] = bases;
    // Cerberus ships alive, by type.
    std::map<std::string, int> cerberus;
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
        if (Owner(ship) == 0) cerberus[ShipName(ship)]++;
    }
    json["cerberus"] = cerberus;

    Json log = Json::array();
    if (auto *list = SystemLog.Read<game::List<Object *> *>(system)) {
        for (Object *entry : ListItems(list, "the star's log")) {
            Object *first = EntryPlayer.Read<Object *>(entry);
            Json player = Player(first);
            if (!first) player = {{"id", EntryPlayerIdOld.Read<int64_t>(entry)}, {"name", nullptr}};
            log.push_back({{"type", game::EnumName(LogEntryType, EntryType.Read<int>(entry))},
                           {"time", EntryTimestamp.Read<int>(entry)},
                           {"player", player},
                           {"player2", Player(EntryPlayer2.Read<Object *>(entry))},
                           {"object", EntryObjectId.Read<int>(entry)},
                           {"data", EntryDataIdx.Read<int>(entry)},
                           {"position", {EntryPosition.Read<Vector2>(entry).x, EntryPosition.Read<Vector2>(entry).y}},
                           {"channel", EntryChannel.Read<uint8_t>(entry)}});
        }
    }
    json["log"] = log;

    if (objects) {
        Json statics = Json::array();
        for (Object *item : StaticObjects(system)) {
            statics.push_back({{"id", ObjectId(item)},
                               {"class", game::ClassOf(item)},
                               {"owner", Owner(item)},
                               {"components", Components(item)}});
        }
        for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
            statics.push_back({{"id", ObjectId(ship)},
                               {"class", game::ClassOf(ship)},
                               {"owner", Owner(ship)},
                               {"components", Components(ship)}});
        }
        json["objects"] = statics;
    }
    return json;
}

// More ships than any fight destroys between two steps a few hundred ms apart.
constexpr size_t MassVanish = 20;

Json KillTracker::Step(Object *system, std::optional<int64_t> at) {
    Json events = Json::array();
    int64_t star = names::SolarSystemId.Read<int64_t>(system);
    // A new star (the client reloaded it) starts afresh: its ships are new objects.
    if (star != star_) {
        alive_.clear();
        star_ = star;
        baseline_ = true;
    }
    std::map<int64_t, Known> names = PlayerNames(system);
    int64_t now = at ? *at : utc::UnixSeconds(utc::Now());
    std::set<int> seen;
    auto cost = [&](Object *ship) -> Json {
        auto known = names.find(Owner(ship));
        // The server fills in only the logged-in player's Red Star level in the star's player list (0 for the rest,
        // seen on 14 December 2026): a cost at an unknown level would be wrong, so it is left out.
        if (known == names.end() || known->second.rsLevel < 1) return nullptr;
        return JumpCost(DataIndex(ShipData(ship)), known->second.rsLevel);
    };
    bool baseline = baseline_;
    baseline_ = false;
    for (Object *ship : SortedValues(SortedShips.Read<Object *>(system))) {
        int id = ObjectId(ship);
        seen.insert(id);
        bool destroyed = DestroyedPendingJump.Read<bool>(ship);
        int64_t lastDamager = LastDamager.Read<int64_t>(ship);
        auto found = alive_.find(id);
        if (found == alive_.end()) {
            alive_[id] = {ShipName(ship), ShipUpgradeLevel.Read<int>(ship) + 1, Owner(ship), lastDamager, destroyed};
            if (!baseline && !destroyed && Jumpable(ship)) {
                events.push_back({{"kind", "jump"},
                                  {"time", now},
                                  {"ship", alive_[id].name},
                                  {"level", alive_[id].level},
                                  {"owner", PlayerById(names, Owner(ship))},
                                  {"by", nullptr},
                                  {"cost", cost(ship)}});
            }
            continue;
        }
        Seen &before = found->second;
        if (destroyed && !before.destroyed && before.owner != 0 && Jumpable(ship)) {
            events.push_back({{"kind", "loss"},
                              {"time", now},
                              {"ship", before.name},
                              {"level", before.level},
                              {"owner", PlayerById(names, before.owner)},
                              {"by", PlayerById(names, lastDamager)}});
        }
        if (!destroyed && before.destroyed && Jumpable(ship)) {
            events.push_back({{"kind", "refresh"},
                              {"time", now},
                              {"ship", before.name},
                              {"level", before.level},
                              {"owner", PlayerById(names, before.owner)},
                              {"by", nullptr},
                              {"cost", cost(ship)}});
        }
        before.destroyed = destroyed;
        before.lastDamager = lastDamager;
    }
    // The server replacing the star (the flare-up's start, LogicCommandServerReplaceSystemData) takes every ship at
    // once: no kills there, only a fresh start.
    size_t vanished = 0;
    for (const auto &[id, ship] : alive_) vanished += seen.count(id) ? 0 : 1;
    if (vanished > MassVanish) {
        for (auto it = alive_.begin(); it != alive_.end();)
            it = seen.count(it->first) ? std::next(it) : alive_.erase(it);
        // The ships of the new star come over the next steps: present, not jumped.
        baseline_ = true;
        return Json::array();
    }
    for (auto it = alive_.begin(); it != alive_.end();) {
        if (seen.count(it->first)) {
            ++it;
            continue;
        }
        const Seen &gone = it->second;
        // A ship no player damaged left some other way.
        if (gone.owner == 0 && gone.lastDamager != 0) {
            events.push_back({{"kind", "kill"},
                              {"time", now},
                              {"ship", gone.name},
                              {"level", gone.level},
                              {"owner", nullptr},
                              {"by", PlayerById(names, gone.lastDamager)}});
        }
        it = alive_.erase(it);
    }
    return events;
}

namespace {

struct Tally {
    int64_t toCerberus = 0, toBases = 0, received = 0;
    // Hydrogen: minedFP in thousandths; uploaded by a Hydrogen Upload module, delivered to a planet.
    int64_t minedFP = 0, uploaded = 0, delivered = 0;
};
std::mutex damageLock;
std::map<int64_t, Tally> damage;
std::atomic<bool> counting{false};

using ApplyDamageCode = int (*)(Object *, int, Object *, int, bool, const game::MethodInfo *);
ApplyDamageCode originalShipDamage;
ApplyDamageCode originalStationDamage;
using AddHydrogenCode = void (*)(Object *, int, const game::MethodInfo *);
AddHydrogenCode originalMinerAddHydrogen;
using AddFromMiningCode = void (*)(Object *, int64_t, int, int, const game::MethodInfo *);
AddFromMiningCode originalAddFromMining;

// A Miner's take from a hydrogen field, which the game also adds to the star's LastFlareupCollectedHydro.
void MinerAddHydrogenHook(Object *miner, int amount, const game::MethodInfo *method) {
    originalMinerAddHydrogen(miner, amount, method);
    if (!counting || amount <= 0) return;
    try {
        Object *ship = ComponentOwner.Read<Object *>(miner);
        int64_t player = ship ? Owner(ship) : 0;
        if (player > 0) {
            ::hades::game::LockGuard guard(damageLock);
            damage[player].minedFP += amount;
        }
    } catch (...) {
    }
}

// Hydrogen handed to a player: by a Hydrogen Upload module (no planet, -1) or a Miner at the player's planet.
void AddFromMiningHook(Object *system, int64_t player, int amount, int planet, const game::MethodInfo *method) {
    originalAddFromMining(system, player, amount, planet, method);
    if (!counting || amount <= 0 || player <= 0) return;
    try {
        ::hades::game::LockGuard guard(damageLock);
        (planet < 0 ? damage[player].uploaded : damage[player].delivered) += amount;
    } catch (...) {
    }
}

// The game's own code calls these, on the thread running the client's update. Nothing thrown here may reach it.
int ShipDamageHook(Object *ship, int amount, Object *dealer, int weapon, bool ignoreShields,
                   const game::MethodInfo *method) {
    int taken = originalShipDamage(ship, amount, dealer, weapon, ignoreShields, method);
    if (!counting || taken <= 0) return taken;
    try {
        int64_t victim = Owner(ship);
        int64_t by = dealer ? Owner(dealer) : 0;
        ::hades::game::LockGuard guard(damageLock);
        if (by > 0 && victim == 0) damage[by].toCerberus += taken;
        if (by == 0 && victim > 0) damage[victim].received += taken;
    } catch (...) {
    }
    return taken;
}

int StationDamageHook(Object *station, int amount, Object *dealer, int weapon, bool ignoreShields,
                      const game::MethodInfo *method) {
    int before = 0;
    try {
        before = StationHp.Read<int>(station) + StationShield.Read<int>(station);
    } catch (...) {
    }
    int result = originalStationDamage(station, amount, dealer, weapon, ignoreShields, method);
    if (!counting) return result;
    try {
        int lost = before - std::max(0, StationHp.Read<int>(station)) - StationShield.Read<int>(station);
        int64_t by = dealer ? Owner(dealer) : 0;
        if (by > 0 && lost > 0) {
            ::hades::game::LockGuard guard(damageLock);
            damage[by].toBases += lost;
        }
    } catch (...) {
    }
    return result;
}

}  // namespace

namespace {

// The corporation's members from LogicMessageAllianceInfo, the answer to LogicMessageAskForAllianceInfo (the
// corporation screen asks for it): their player infos carry the Red Star level the star's own player list leaves 0. The
// client hands the alliance only to its screen, so the hook on the message's handler loads the message's AllianceData
// itself, as the game does: LogicAllianceSaveData.GetRootAsLogicAllianceSaveData, then LogicAlliance.LoadFromFB.
const game::ClassName AllianceInfoMessage{"Logic", "Logic", "LogicMessageAllianceInfo"};
const game::FieldName AllianceData{AllianceInfoMessage, "AllianceData"};
const game::ClassName AllianceInfoHandler{"client_lib", "client_lib", "LogicMessageAllianceInfoHandler"};
const game::MethodName HandleAllianceInfo{AllianceInfoHandler, "HandleMessage", 1};
const game::ClassName ByteBuffer{"Logic", "FlatBuffers", "ByteBuffer"};
const game::MethodName NewByteBuffer{ByteBuffer, ".ctor", {"System.Byte[]"}};
const game::ClassName AllianceSaveData{"Logic", "Logic", "LogicAllianceSaveData"};
const game::MethodName GetRootAsAlliance{
    AllianceSaveData, "GetRootAsLogicAllianceSaveData", {"FlatBuffers.ByteBuffer"}};
const game::ClassName Alliance{"Logic", "Logic", "LogicAlliance"};
const game::MethodName NewAlliance{Alliance, ".ctor", 0};
const game::FieldName AllianceMembers{Alliance, "m_lstMembers"};
const game::MethodName AllianceLoad{Alliance, "LoadFromFB", 1};
const game::ClassName AllianceMember{"Logic", "Logic", "LogicAllianceMember"};
const game::FieldName MemberInfo{AllianceMember, "PlayerInfo"};

// A FlatBuffers table struct (FlatBuffers.Table, its buffer and position), as GetRootAsAlliance returns it and
// LoadFromFB takes it: 16 bytes passed in two registers, never read here. Opaque, because the builds lay it out
// differently: IL2CPP {position, buffer}, NativeAOT {buffer, position} (a struct holding a reference puts it first).
struct FlatTable {
    alignas(8) uint8_t bytes[16];
};

std::mutex levelsLock;
std::map<int64_t, int> levels;

using HandleCode = void (*)(Object *, Object *, const game::MethodInfo *);
HandleCode originalHandleAllianceInfo;

void HandleAllianceInfoHook(Object *handler, Object *message, const game::MethodInfo *method) {
    try {
        ReadAllianceInfo(message);
    } catch (...) {
    }
    originalHandleAllianceInfo(handler, message, method);
}

}  // namespace

std::map<int64_t, int> ReadAllianceInfo(Object *message) {
    auto *bytes = message ? AllianceData.Read<game::ByteArray *>(message) : nullptr;
    if (!bytes) return {};
    Object *buffer = ByteBuffer.Get().CreateNewInstance();
    NewByteBuffer.As<void>()[buffer](bytes);
    FlatTable table = GetRootAsAlliance.As<FlatTable>()(buffer);
    Object *alliance = Alliance.Get().CreateNewInstance();
    NewAlliance.As<void>()[alliance]();
    AllianceLoad.As<void>()[alliance](table);
    std::map<int64_t, int> found;
    for (Object *member : ListItems(AllianceMembers.Read<game::List<Object *> *>(alliance), "alliance members")) {
        Object *info = member ? MemberInfo.Read<Object *>(member) : nullptr;
        if (info && InfoRSLevel.Read<uint8_t>(info) > 0)
            found[InfoPlayerId.Read<int64_t>(info)] = InfoRSLevel.Read<uint8_t>(info);
    }
    ::hades::game::LockGuard guard(levelsLock);
    for (const auto &[player, level] : found) levels[player] = level;
    return found;
}

void InstallAllianceHook() {
    static std::once_flag once;
    std::call_once(once, [] { game::Hook(HandleAllianceInfo, HandleAllianceInfoHook, originalHandleAllianceInfo); });
}

int64_t AllianceOf(Object *system) {
    Object *data = QuantumStarField.Read<Object *>(system);
    return data ? AllianceId.Read<int64_t>(data) : 0;
}

std::map<int64_t, int> MemberRSLevels() {
    ::hades::game::LockGuard guard(levelsLock);
    return levels;
}

void InstallDamageHooks() {
    static std::once_flag once;
    std::call_once(once, [] {
        game::Hook(ShipApplyDamage, ShipDamageHook, originalShipDamage);
        game::Hook(StationApplyDamage, StationDamageHook, originalStationDamage);
        game::Hook(MinerAddHydrogen, MinerAddHydrogenHook, originalMinerAddHydrogen);
        game::Hook(AddHydrogenFromMining, AddFromMiningHook, originalAddFromMining);
    });
}

void Count(bool on) { counting = on; }

Json TakeDamage() {
    std::map<int64_t, Tally> taken;
    {
        ::hades::game::LockGuard guard(damageLock);
        taken.swap(damage);
        // A part of a unit of hydrogen waits for the rest.
        for (auto &[player, tally] : taken) {
            if (tally.minedFP % FuelFPUnit) damage[player].minedFP = tally.minedFP % FuelFPUnit;
        }
    }
    Json json = Json::object();
    for (const auto &[player, tally] : taken) {
        json[std::to_string(player)] = {
            {"toCerberus", tally.toCerberus},     {"toBases", tally.toBases},
            {"received", tally.received},         {"hydrogenMined", tally.minedFP / FuelFPUnit},
            {"hydrogenUploaded", tally.uploaded}, {"hydrogenDelivered", tally.delivered}};
    }
    return json;
}

}  // namespace hades::pilot::qs_view
