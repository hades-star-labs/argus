#include "tap.hpp"

#include "callbacks_glue.hpp"

#include "game_names.hpp"
#include "log.hpp"
#include "messages.hpp"
#include "outcomes.hpp"
#include "rules.hpp"

#include <algorithm>
#include <cctype>
#include <memory>
#include <mutex>

namespace hades::pilot::tap {

namespace {

std::set<int> ConnectionTypes() {
    using namespace messages;
    // Connecting and staying connected: the handshake, keepalives, the data tables the server says differ, and
    // leaving.
    return {RequestConnection.Type(), KeepAlive.Type(), RequestCsv.Type(), ClientRequestsDisconnect.Type()};
}

Commands Concat(std::initializer_list<const Commands *> lists) {
    Commands all;
    for (const Commands *list : lists) all.insert(all.end(), list->begin(), list->end());
    return all;
}

}  // namespace

std::set<int> LinkTypes() {
    using namespace messages;
    std::set<int> types = ConnectionTypes();
    types.insert(
        {RequestNewAccount.Type(), RequestLogin.Type(), ValidateClientTurn.Type(), LinkToDeviceWithCode.Type()});
    return types;
}

std::set<int> WatchTypes() {
    using namespace messages;
    std::set<int> types = ConnectionTypes();
    types.insert(
        {RequestLogin.Type(), ValidateClientTurn.Type(), VisitSolarSystem.Type(), AskForWhiteStarStatus.Type()});
    return types;
}

std::set<int> QuantumWatchTypes() {
    std::set<int> types = WatchTypes();
    // The corporation's member list, read only, for the members' Red Star levels (qs_view::MemberRSLevels).
    types.insert(messages::AskForAllianceInfo.Type());
    return types;
}

const Commands ScanCommands{"LogicUnlockYellowStarSectorCommand", "LogicCommandSpeedUpSectorUnlock"};
const Commands ShipmentCommands{
    "LogicSetStaticObjectWaypointCommand", "LogicCommandFleetDepartNow", "LogicLoadJobOnFleetCommand",
    "LogicUnloadJobFromFleetCommand",      "LogicCommandActivateModule", "LogicCommandReplaceShipModulesFromDesign",
};
const Commands ResearchCommands{"LogicCommandClaimResearchedArtifactRewards"};
const Commands LaneCommands{"LogicCommandLinkWarpGateHubs"};
const Commands MinerCommands{"LogicCommandSetMinerProgram", "LogicCommandActivateModule",
                             "LogicCommandReplaceShipModulesFromDesign"};
const Commands MineCommands = Concat({&MinerCommands, &ResearchCommands, &LaneCommands, &ShipmentCommands});
const std::string MinerStop = "MinerStop";
const Commands BrakeCommands{"LogicSetStaticObjectWaypointCommand", "LogicCommandFleetDepartNow",
                             "LogicLoadJobOnFleetCommand", "LogicUnloadJobFromFleetCommand"};

Commands ScanJobCommands(bool shipments, bool mining) {
    Commands none, minerAndStop = MinerCommands;
    minerAndStop.push_back(MinerStop);
    Commands shipmentAndLanes = Concat({&ShipmentCommands, &LaneCommands});
    Commands all = Concat({&ScanCommands, &ResearchCommands, &BrakeCommands, shipments ? &shipmentAndLanes : &none,
                           mining ? &minerAndStop : &none});
    Commands distinct;
    for (const auto &name : all) {
        if (std::find(distinct.begin(), distinct.end(), name) == distinct.end()) distinct.push_back(name);
    }
    return distinct;
}

namespace {

// Every command a list names, checked at start like any other game name.
struct CommandClasses {
    Commands names;
    std::vector<std::unique_ptr<game::ClassName>> classes;
    CommandClasses() {
        Commands scan = ScanJobCommands(true, true);
        for (const auto &name : Concat({&scan, &MineCommands})) {
            if (name != MinerStop && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        }
        // The names are all in place before any class keeps a pointer to one.
        for (const auto &name : names)
            classes.push_back(std::make_unique<game::ClassName>("Logic", "Logic", name.c_str()));
    }
};
// After the lists above, which it reads.
const CommandClasses commandClasses;

const game::ClassName Encryption{"Logic", "Logic", "LogicSymmetricalEncryption"};
const game::MethodName Decrypt{Encryption, "Decrypt", 1};
const game::MethodName TryNextServerIfPossible{names::ClientApplication, "TryNextServerIfPossible", 1};
const game::FieldName RequestedCommand{messages::AddCommand.Class(), "RequestedCommand"};

std::mutex lock;
std::set<int> allowed;
Commands homeStarCommandTypes;
// The commands the user clicked for (AllowClicked): one send each of a command of that class for that ship, until sent
// or ClickedWait has passed. The client sends a command it is given during a later update, so the allowance waits for
// it.
struct Clicked {
    std::string type;
    int ship;
    std::chrono::steady_clock::time_point until;
    bool sent = false;
};
std::vector<Clicked> clicked;
Recorder *session = nullptr;
std::vector<std::vector<uint8_t>> secrets;

using DecryptCode = game::ByteArray *(*)(game::Object *, game::ByteArray *);
DecryptCode originalDecrypt;
using TryNextCode = void (*)(game::Object *, int);
TryNextCode originalTryNext;

Recorder *Current() {
    ::hades::game::LockGuard guard(lock);
    return session;
}

void Record(const std::string &sender, const std::vector<uint8_t> &plain, int wireBytes) {
    Recorder *current;
    std::vector<std::vector<uint8_t>> searched;
    {
        ::hades::game::LockGuard guard(lock);
        current = session;
        searched = secrets;
    }
    if (!current) return;
    int type = messages::TypeOf(plain);
    if (!current->Withholds(type)) {
        for (const auto &secret : searched) {
            if (std::search(plain.begin(), plain.end(), secret.begin(), secret.end()) != plain.end()) {
                current->Note(sender + " message " + std::to_string(type) + " not recorded: it holds the password");
                return;
            }
        }
    }
    current->Record(sender, plain, wireBytes);
}

}  // namespace

std::optional<std::pair<std::string, int>> ClickedKey(game::Object *command);

bool MaySend(game::Object *message, bool record) {
    try {
        int type = messages::TypeOf(message);
        std::optional<std::string> refused;
        if (type == messages::AddCommand.Type()) {
            game::Object *command = RequestedCommand.Read<game::Object *>(message);
            // A clicked command passed RefusedClickedCommand when the order was made, just before the client was given
            // it; here it is only matched to its allowance.
            std::optional<std::pair<std::string, int>> key = command ? ClickedKey(command) : std::nullopt;
            bool isClicked = false;
            if (key) {
                auto now = std::chrono::steady_clock::now();
                ::hades::game::LockGuard guard(lock);
                for (Clicked &entry : clicked) {
                    if (!entry.sent && now < entry.until && entry.type == key->first && entry.ship == key->second) {
                        entry.sent = isClicked = true;
                        break;
                    }
                }
            }
            if (!isClicked) refused = RefusedHomeStarCommand(message);
        } else {
            ::hades::game::LockGuard guard(lock);
            if (!allowed.count(type)) refused = "not on the allow list";
        }
        if (refused) {
            std::string text =
                "blocked outgoing " + std::to_string(type) + " " + game::ShortClassOf(message) + ": " + *refused;
            log::Line(text);
            if (Recorder *current = Current()) current->Note(text);
            return false;
        }
        if (type == messages::AddCommand.Type()) outcomes::Sent(RequestedCommand.Read<game::Object *>(message));
        if (record) RecordSent(messages::Pack(message));
        return true;
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: an outgoing message was dropped: the allow list could not check it: ") +
                  error.what());
        return false;
    }
}

void RecordSent(const std::vector<uint8_t> &plain) {
    // AES-CBC with PKCS7 padding always adds 1 to 16 bytes, up to the next whole block.
    Record("client", plain, (int)(plain.size() / 16 + 1) * 16);
}

namespace {

// The game's connection thread calls these. Nothing thrown here may reach it.

game::ByteArray *DecryptHook(game::Object *encryption, game::ByteArray *cipher) {
    game::ByteArray *plain = originalDecrypt(encryption, cipher);
    try {
        if (plain) Record("server", game::Bytes(plain), cipher ? (int)cipher->capacity : 0);
    } catch (const std::exception &error) {
        log::Line(std::string("LOCAL: a received message was not recorded: ") + error.what());
    }
    return plain;
}

// Reads only the result code: the game's caller leaves something other than the application where `this` would be. The
// game's own retry does not run; the pilot connects again itself.
void TryNextHook(game::Object *, int resultCode) { callbacks_glue::OnServerConnectionLost(resultCode); }

}  // namespace

void SetHomeStarCommandTypes(Commands types) {
    ::hades::game::LockGuard guard(lock);
    homeStarCommandTypes = std::move(types);
}

Commands HomeStarCommandTypes() {
    ::hades::game::LockGuard guard(lock);
    return homeStarCommandTypes;
}

std::set<int> Allowed() {
    ::hades::game::LockGuard guard(lock);
    return allowed;
}

void Install(std::set<int> types) {
    {
        ::hades::game::LockGuard guard(lock);
        allowed = std::move(types);
    }
    static std::once_flag once;
    std::call_once(once, [] {
        callbacks_glue::GateSending();
        game::Hook(Decrypt, DecryptHook, originalDecrypt);
        game::Hook(TryNextServerIfPossible, TryNextHook, originalTryNext);
    });
}

void Begin(Recorder *to, const std::string &password) {
    std::optional<Guid> guid = ParseGuid(password);
    if (!guid) throw std::invalid_argument("the account's password is not a GUID");
    std::vector<std::vector<uint8_t>> searched{
        {guid->bytes.begin(), guid->bytes.end()},
        {guid->d.begin(), guid->d.end()},
        {guid->n.begin(), guid->n.end()},
    };
    {
        ::hades::game::LockGuard guard(lock);
        session = to;
        secrets = std::move(searched);
    }
    outcomes::Reset();
}

void End() {
    ::hades::game::LockGuard guard(lock);
    session = nullptr;
    secrets.clear();
}

namespace {

using namespace objects;
using game::Object;

const game::ClassName PremiumCostCommand{"Logic", "Logic", "LogicPremiumCurrencyCostCommand"};
const game::FieldName PremiumCost{PremiumCostCommand, "m_premiumCurrencyCost"};
const game::ClassName SpeedUpSectorUnlock{"Logic", "Logic", "LogicCommandSpeedUpSectorUnlock"};
const game::ClassName ActivateModule{"Logic", "Logic", "LogicCommandActivateModule"};
const game::FieldName ActivatedShip{ActivateModule, "m_fleetId"};
const game::FieldName ActivatedModule{ActivateModule, "m_moduleId"};
const game::FieldName ActivatedTarget{ActivateModule, "m_targetObjectId"};
const game::ClassName ReplaceModules{"Logic", "Logic", "LogicCommandReplaceShipModulesFromDesign"};
const game::FieldName RefitShip{ReplaceModules, "m_fleetId"};
const game::FieldName RefitDesign{ReplaceModules, "m_design"};
const game::ClassName WaypointCommand{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::FieldName WaypointShip{WaypointCommand, "m_fleetId"};
const game::FieldName WaypointObject{WaypointCommand, "m_staticObjectId"};
const game::FieldName CompositeWaypoints{WaypointCommand, "compositeWaypoints"};
const game::ClassName DepartNow{"Logic", "Logic", "LogicCommandFleetDepartNow"};
const game::FieldName DepartShip{DepartNow, "m_fleetId"};
const game::ClassName LoadJob{"Logic", "Logic", "LogicLoadJobOnFleetCommand"};
const game::FieldName LoadShip{LoadJob, "m_fleetId"};
const game::FieldName LoadHolder{LoadJob, "m_outpostId"};
const game::ClassName UnloadJob{"Logic", "Logic", "LogicUnloadJobFromFleetCommand"};
const game::FieldName UnloadShip{UnloadJob, "m_fleetId"};
const game::FieldName UnloadHolder{UnloadJob, "m_outpostId"};
const game::FieldName UnloadJobUids{UnloadJob, "m_jobUids"};
const game::ClassName ClaimResearch{"Logic", "Logic", "LogicCommandClaimResearchedArtifactRewards"};
const game::ClassName LinkHubs{"Logic", "Logic", "LogicCommandLinkWarpGateHubs"};
const game::FieldName LinkSource{LinkHubs, "m_sourceObjectId"};
const game::FieldName LinkTarget{LinkHubs, "m_targetObjectId"};
const game::ClassName CreditsCostCommand{"Logic", "Logic", "LogicCreditsCostCommand"};
const game::MethodName CreditCost{CreditsCostCommand, "get_CreditCost", 0};
const game::ClassName HydrogenCostCommand{"Logic", "Logic", "LogicHydrogenFPCostCommand"};
const game::FieldName HydrogenCost{HydrogenCostCommand, "m_hydrogenCostFP3"};
const game::ClassName ModuleData{"Logic", "Logic", "LogicModuleData"};
const game::FieldName SlotType{ModuleData, "SlotType"};
const game::ClassName SlotTypes{ModuleData, "ModuleSlotType"};
const game::FieldName MiningSlot{SlotTypes, "Mining"};
const game::MethodName HasMiningSpeedModifier{ModuleData, "HasMiningSpeedModifier", 0};
const game::FieldName DroneDeliveryBonus{ModuleData, "DroneDeliveryBonus"};
const game::MethodName GetTechManager{names::LogicHumanPlayer, "get_TechManager", 0};
const game::ClassName TechManager{"Logic", "Logic", "LogicTechManager"};
const game::MethodName ModuleBaseUnlockLevel{TechManager, "GetModuleBaseUnlockLevel", 1};

// The speed-up cap of a scan.
constexpr int MaxSpeedUpCrystals = 100;

bool Holds(const Commands &types, const std::string &name) {
    return std::find(types.begin(), types.end(), name) != types.end();
}

std::vector<int> Ids(game::List<int> *list) {
    if (!list) return {};
    return std::vector<int>(list->items->m_Items, list->items->m_Items + list->size);
}

// A link of two of the player's own hubs the pilot may link (WarpLanes.IsLinkable), as the game would run it, paid from
// stored hydrogen: the game makes up a shortfall in crystals.
bool IsLaneLink(Object *system, Object *player, Object *link) {
    int64_t id = names::PlayerId(player);
    Object *hub = StaticObject(system, LinkSource.Read<int>(link));
    Object *other = StaticObject(system, LinkTarget.Read<int>(link));
    return warp_lanes::IsLinkable(system, id, hub, other) &&
           StoredHydrogenFP3(player) >= HydrogenCost.Read<int>(link) && IsValidForSolarSystem(link, system, id);
}

// A module the game would activate now on one of the player's own Miners, in its Mining slot, that speeds mining, and
// that the player has unlocked.
bool IsMiningSpeedModule(Object *system, Object *player, Object *activate) {
    int64_t id = names::PlayerId(player);
    Object *ship = Ship(system, ActivatedShip.Read<int>(activate));
    Object *module = ship ? FindModule(ship, ActivatedModule.Read<int>(activate)) : nullptr;
    if (!ship || Owner(ship) != id || !Component(ship, LogicMiningComponent) || !module) return false;
    Object *data = objects::ModuleData(module);
    if (SlotType.Read<int>(data) != MiningSlot.Constant<int>() || !game::Run<bool>(HasMiningSpeedModifier, data)) {
        return false;
    }
    Object *tech = game::Run<Object *>(GetTechManager, player);
    return game::Run<int>(ModuleBaseUnlockLevel, tech, DataIndex(data)) >= 0 &&
           IsValidForSolarSystem(activate, system, id);
}

// A Shipment Drone launched from one of the player's own transports (not a drone) at one of the player's own holders
// of shipments, as the game would run it.
bool IsShipmentDroneLaunch(Object *system, Object *player, Object *activate) {
    int64_t id = names::PlayerId(player);
    Object *ship = Ship(system, ActivatedShip.Read<int>(activate));
    Object *module = ship ? FindModule(ship, ActivatedModule.Read<int>(activate)) : nullptr;
    Object *target = StaticObject(system, ActivatedTarget.Read<int>(activate));
    return ship && Owner(ship) == id && !IsDrone(ship) && module &&
           DroneDeliveryBonus.Read<Object *>(objects::ModuleData(module)) != nullptr && target && Owner(target) == id &&
           SupportsShipments(target) && IsValidForSolarSystem(activate, system, id);
}

// One of the player's own ships (not a drone) changed to one of its saved loadouts for it, unchanged, as the game
// would run it: a Miner to Mining or Red Star, for a job that may program a Miner, a transport to Shipment Drone or
// Shipments.
bool IsOwnSavedLoadout(Object *system, Object *player, Object *refit, const Commands &types) {
    int64_t id = names::PlayerId(player);
    Object *ship = Ship(system, RefitShip.Read<int>(refit));
    Object *design = RefitDesign.Read<Object *>(refit);
    if (!ship || Owner(ship) != id || IsDrone(ship)) return false;
    int hold = TradeCapacity(ship).second;
    std::vector<std::string> loadouts;
    if (Component(ship, LogicMiningComponent)) {
        if (Holds(types, "LogicCommandSetMinerProgram")) loadouts = {miner_loadout::Mining, miner_loadout::RedStar};
    } else if (hold > 0) {
        loadouts = {shipment_drone::Loadout, shipment_drone::ShipmentsLoadout};
    }
    bool saved = std::any_of(loadouts.begin(), loadouts.end(), [&](const std::string &name) {
        return miner_loadout::Same(miner_loadout::Saved(player, ship, name), design);
    });
    return saved && IsValidForPlayer(refit, player) && IsValidForSolarSystem(refit, system, id);
}

// An unload that would leave an artifact other than a level 1 one on a holder, where it would stop that planet's rolls:
// the pilot parks only level 1 artifacts (ArtifactBrake).
bool UnloadsOtherArtifact(Object *system, Object *unload) {
    Object *ship = Ship(system, UnloadShip.Read<int>(unload));
    auto *uids = UnloadJobUids.Read<game::List<int> *>(unload);
    if (!ship || !uids) return false;
    std::vector<int> unloaded = Ids(uids);
    game::List<Object *> *jobs = CarriedJobs(ship);
    for (int i = 0; jobs && i < jobs->size; i++) {
        Object *job = jobs->items->m_Items[i];
        if (std::find(unloaded.begin(), unloaded.end(), ShipmentUid(job)) != unloaded.end() &&
            IsArtifactButNotRelic(job) && !strategic_artifact::Is(job)) {
            return true;
        }
    }
    return false;
}

// A ship of the player's that carries shipments (a transport) and one of the player's own holders of shipments.
bool IsOwnTransport(Object *system, Object *player, int shipId, int holderId) {
    int64_t id = names::PlayerId(player);
    Object *ship = Ship(system, shipId);
    Object *holder = StaticObject(system, holderId);
    if (!ship || !holder || Owner(ship) != id || Owner(holder) != id || !SupportsShipments(holder)) return false;
    return TradeCapacity(ship).second > 0 && !IsDrone(ship);
}

}  // namespace

// The move the game's client would send for the same ship and destination (LaneRoute.For): the same hubs, or none,
// and the same hydrogen.
bool IsClientMove(Object *system, Object *waypoint) {
    Object *ship = Ship(system, WaypointShip.Read<int>(waypoint));
    Object *destination = StaticObject(system, WaypointObject.Read<int>(waypoint));
    std::optional<lane_route::Move> move =
        ship && destination ? lane_route::For(ship, destination) : std::optional<lane_route::Move>();
    return move && move->FuelFP3 == HydrogenCost.Read<int>(waypoint) &&
           Ids(CompositeWaypoints.Read<game::List<int> *>(move->Command.Get())) ==
               Ids(CompositeWaypoints.Read<game::List<int> *>(waypoint));
}

namespace {

// One of the player's own holders of shipments for one of its transports, or its own research station for one of its
// transports carrying an artifact, which hands the artifact over there.
bool IsTransportStop(Object *system, Object *player, int shipId, int objectId) {
    if (IsOwnTransport(system, player, shipId, objectId)) return true;
    int64_t id = names::PlayerId(player);
    Object *ship = Ship(system, shipId);
    Object *station = StaticObject(system, objectId);
    if (!ship || !station || Owner(ship) != id || IsDrone(ship) || !artifact_trip::IsStation(station, id)) {
        return false;
    }
    // The station takes every artifact aboard a docked transport, so one carrying the strategic artifact never goes.
    return TradeCapacity(ship).second > 0 && artifact_trip::ArtifactsAboard(ship) > 0 &&
           !strategic_artifact::Aboard(ship);
}

// One of the player's own Miners (not a drone) and one of the player's own buildings that is not a planet.
bool IsMinerStop(Object *system, Object *player, int shipId, int objectId) {
    int64_t id = names::PlayerId(player);
    Object *ship = Ship(system, shipId);
    if (!ship || Owner(ship) != id || IsDrone(ship) || !Component(ship, LogicMiningComponent)) return false;
    Object *building = StaticObject(system, objectId);
    return game::IsA(building, LogicSpaceBuilding) && Owner(building) == id;
}

// One of the player's transports with a route whose every stop is one it may fly to (IsTransportStop).
bool IsOwnShipmentLeg(Object *system, Object *player, int shipId) {
    Object *ship = Ship(system, shipId);
    game::List<Waypoint> *route = ship ? Waypoints(ship) : nullptr;
    if (!route || route->size == 0) return false;
    for (int i = 0; i < route->size; i++) {
        int stop = FinalWaypointObjectId(route->items->m_Items[i]);
        if (!IsTransportStop(system, player, shipId, stop)) return false;
    }
    return true;
}

// The command's own checks, in the order listed: the first that fails gives its refusal. A command whose class is none
// of these passes.
std::optional<std::string> CommandRefusal(Object *command, Object *system, Object *player, const Commands &types) {
    int64_t id = names::PlayerId(player);
    if (game::IsA(command, SpeedUpSectorUnlock) && PremiumCost.Read<int>(command) > MaxSpeedUpCrystals) {
        return "a speed-up of " + std::to_string(PremiumCost.Read<int>(command)) + " crystals is over the cap";
    }
    if (game::IsA(command, LogicCommandSetMinerProgram) && !IsValidForSolarSystem(command, system, id)) {
        return "the program does not name one of the account's own Miners in its home star";
    }
    if (game::IsA(command, ActivateModule) && !IsShipmentDroneLaunch(system, player, command) &&
        !(Holds(types, "LogicCommandSetMinerProgram") && IsMiningSpeedModule(system, player, command))) {
        return "only the Shipment Drone of one of the account's own transports, or for the mining job an unlocked "
               "mining speed module on one of its own Miners, may be activated";
    }
    if (game::IsA(command, ReplaceModules) && !IsOwnSavedLoadout(system, player, command, types)) {
        return std::string("only one of the account's own Miners may change loadout, to its saved ") +
               miner_loadout::Mining + " or " + miner_loadout::RedStar + " loadout, or one of its transports, to its " +
               "saved " + shipment_drone::Loadout + " or " + shipment_drone::ShipmentsLoadout + " loadout";
    }
    if (game::IsA(command, WaypointCommand)) {
        int shipId = WaypointShip.Read<int>(command), objectId = WaypointObject.Read<int>(command);
        if (!(IsTransportStop(system, player, shipId, objectId) ||
              (Holds(types, MinerStop) && IsMinerStop(system, player, shipId, objectId))) ||
            !IsValidForSolarSystem(command, system, id)) {
            return "only the account's own transports may fly, to its own holders of shipments, or with an artifact, "
                   "but never the strategic one, to its research station; and for a scan that mines, its own Miners "
                   "to its own buildings";
        }
        if (!IsClientMove(system, command)) {
            return "a move goes by the route the game's client gives it, through the active warp lanes when they make "
                   "it shorter, at that route's hydrogen";
        }
    }
    if (game::IsA(command, DepartNow) && (!IsOwnShipmentLeg(system, player, DepartShip.Read<int>(command)) ||
                                          !IsValidForSolarSystem(command, system, id))) {
        return "only the account's own transports may depart now, on a leg to its own holders of shipments or, with "
               "an artifact, its research station";
    }
    if (game::IsA(command, LoadJob) &&
        !IsOwnTransport(system, player, LoadShip.Read<int>(command), LoadHolder.Read<int>(command))) {
        return "only the account's own transports may load, at its own holders";
    }
    if (game::IsA(command, UnloadJob)) {
        if (!IsOwnTransport(system, player, UnloadShip.Read<int>(command), UnloadHolder.Read<int>(command))) {
            return "only the account's own transports may unload, at its own holders";
        }
        if (UnloadsOtherArtifact(system, command)) {
            return "the only artifact the watcher may unload onto a holder is the strategic one, as the scan's brake";
        }
    }
    // The game checks the station is the player's and each slot claimed is finished, so a paid rush never passes.
    if (game::IsA(command, ClaimResearch) && !IsValidForSolarSystem(command, system, id)) {
        return "only finished research at the account's own research station may be collected";
    }
    if (game::IsA(command, LinkHubs) && !IsLaneLink(system, player, command)) {
        return "only a warp lane between two of the account's own hubs may be linked, a lapsed one still linked to "
               "each other or the only two never linked, on stored hydrogen";
    }
    // Last, so a command's own refusal is the one given. The server makes up a shortfall in crystals, and the client
    // refuses nothing for it.
    if (game::IsA(command, CreditsCostCommand) && game::Run<int>(CreditCost, command) > StoredCredits(player)) {
        return "a command the stored credits do not cover is never sent: the server would make up the rest in "
               "crystals";
    }
    if (game::IsA(command, HydrogenCostCommand) && HydrogenCost.Read<int>(command) > StoredHydrogenFP3(player)) {
        return "a command the stored hydrogen does not cover is never sent: the server would make up the rest in "
               "crystals";
    }
    return std::nullopt;
}

}  // namespace

std::optional<std::string> RefusedHomeStarCommand(game::Object *message) {
    game::Object *command =
        game::IsA(message, messages::AddCommand.Class()) ? RequestedCommand.Read<game::Object *>(message) : nullptr;
    if (!command) return "no command";
    std::string name = game::ShortClassOf(command);
    Commands types = HomeStarCommandTypes();
    if (std::find(types.begin(), types.end(), name) == types.end()) {
        return name + " is not a command this job may send";
    }
    game::Object *app = names::ApplicationInstance.Read<game::Object *>(nullptr);
    game::Object *system = app ? names::CurrentSolarSystem.Read<game::Object *>(app) : nullptr;
    game::Object *player = app ? names::LocalPlayer.Read<game::Object *>(app) : nullptr;
    if (!system || !player || names::SolarSystemId.Read<int64_t>(system) != names::HomeSolarSystemId(player)) {
        return "not in its own home star";
    }
    return CommandRefusal(command, system, player, types);
}

namespace {
const game::ClassName QSArtifactCommand{"Logic", "Logic", "LogicCommandLoadOrUnloadQSArtifact"};
const game::FieldName QSArtifactTransport{QSArtifactCommand, "m_transportId"};
const game::FieldName ErrorTid{names::LogicCommand, "ErrorTID"};
const game::ClassName StargateCommand{"Logic", "Logic", "LogicCommandActivateStargate"};
const game::FieldName StargateShips{StargateCommand, "m_ships"};

// The one ship a stargate jump carries, -1 for none or more than one.
int StargateShip(game::Object *command) {
    auto *ships = StargateShips.Read<game::List<int> *>(command);
    return ships && ships->size == 1 ? ships->items->m_Items[0] : -1;
}
}  // namespace

std::optional<std::pair<std::string, int>> ClickedKey(game::Object *command) {
    if (game::IsA(command, WaypointCommand))
        return std::pair{"LogicSetStaticObjectWaypointCommand", WaypointShip.Read<int>(command)};
    if (game::IsA(command, QSArtifactCommand))
        return std::pair{"LogicCommandLoadOrUnloadQSArtifact", QSArtifactTransport.Read<int>(command)};
    if (game::IsA(command, LoadJob)) return std::pair{"LogicLoadJobOnFleetCommand", LoadShip.Read<int>(command)};
    if (game::IsA(command, StargateCommand)) return std::pair{"LogicCommandActivateStargate", StargateShip(command)};
    if (game::IsA(command, ActivateModule))
        return std::pair{"LogicCommandActivateModule", ActivatedShip.Read<int>(command)};
    return std::nullopt;
}

void AllowClicked(game::Object *command) {
    std::optional<std::pair<std::string, int>> key = ClickedKey(command);
    if (!key) throw std::invalid_argument(game::ShortClassOf(command) + " is not a command the viewer may send");
    auto now = std::chrono::steady_clock::now();
    ::hades::game::LockGuard guard(lock);
    std::erase_if(clicked, [&](const Clicked &entry) { return now >= entry.until; });
    clicked.push_back({key->first, key->second, now + ClickedWait});
}

ClickedState ClickedOutcome(game::Object *command) {
    std::optional<std::pair<std::string, int>> key = ClickedKey(command);
    if (!key) return ClickedState::Lapsed;
    auto now = std::chrono::steady_clock::now();
    ::hades::game::LockGuard guard(lock);
    for (auto it = clicked.begin(); it != clicked.end(); ++it) {
        if (it->type != key->first || it->ship != key->second) continue;
        if (it->sent) {
            clicked.erase(it);
            return ClickedState::Sent;
        }
        if (now >= it->until) {
            clicked.erase(it);
            return ClickedState::Lapsed;
        }
        return ClickedState::Waiting;
    }
    return ClickedState::Lapsed;
}

std::optional<std::string> RefusedClickedCommand(game::Object *command) {
    game::Object *app = names::ApplicationInstance.Read<game::Object *>(nullptr);
    game::Object *system = app ? names::CurrentSolarSystem.Read<game::Object *>(app) : nullptr;
    game::Object *player = app ? names::LocalPlayer.Read<game::Object *>(app) : nullptr;
    if (!system || !player) return "not in a star";
    int64_t id = names::PlayerId(player);
    int shipId;
    if (game::IsA(command, WaypointCommand)) {
        shipId = WaypointShip.Read<int>(command);
    } else if (game::IsA(command, QSArtifactCommand)) {
        shipId = QSArtifactTransport.Read<int>(command);
    } else if (game::IsA(command, LoadJob)) {
        shipId = LoadShip.Read<int>(command);
    } else if (game::IsA(command, StargateCommand)) {
        shipId = StargateShip(command);
    } else if (game::IsA(command, ActivateModule)) {
        shipId = ActivatedShip.Read<int>(command);
        Object *rocketShip = Ship(system, shipId);
        Object *rocket = rocketShip ? HydroRocket(rocketShip) : nullptr;
        bool isRocket = rocket && FindModule(rocketShip, ActivatedModule.Read<int>(command)) == rocket;
        if (!isRocket && !IsShipmentDroneLaunch(system, player, command))
            return "of the modules, only the shipment drone's launch and the Miner rocket";
    } else {
        return game::ShortClassOf(command) + " is not a command the viewer may send";
    }
    Object *ship = Ship(system, shipId);
    if (!ship || Owner(ship) != id) return "only the account's own ships";
    if (!IsValidForSolarSystem(command, system, id)) {
        // The game's own reason, a text id such as TID_SHIPMENT_QS_CERB_WAVE_ACTIVE, when it gives one.
        game::String *why = ErrorTid.Read<game::String *>(command);
        std::string reason = why ? game::Text(why) : "";
        return "the game does not take it in this star now" + (reason.empty() ? "" : " (" + reason + ")");
    }
    if (game::IsA(command, WaypointCommand) && !IsClientMove(system, command)) {
        return "a move goes by the route the game's client gives it, at that route's hydrogen";
    }
    if (game::IsA(command, CreditsCostCommand) && game::Run<int>(CreditCost, command) > StoredCredits(player)) {
        return "the stored credits do not cover it, and the server would make up the rest in crystals";
    }
    if (game::IsA(command, HydrogenCostCommand) && HydrogenCost.Read<int>(command) > StoredHydrogenFP3(player)) {
        return "the stored hydrogen does not cover it, and the server would make up the rest in crystals";
    }
    if (game::IsA(command, PremiumCostCommand) && PremiumCost.Read<int>(command) > 0) return "it costs crystals";
    return std::nullopt;
}

std::optional<Guid> ParseGuid(const std::string &text) {
    std::string hex;
    std::string trimmed = text;
    if (trimmed.size() >= 2 &&
        ((trimmed.front() == '{' && trimmed.back() == '}') || (trimmed.front() == '(' && trimmed.back() == ')'))) {
        trimmed = trimmed.substr(1, trimmed.size() - 2);
    }
    bool hyphens = trimmed.size() == 36;
    if (!hyphens && trimmed.size() != 32) return std::nullopt;
    for (size_t i = 0; i < trimmed.size(); i++) {
        char c = trimmed[i];
        if (hyphens && (i == 8 || i == 13 || i == 18 || i == 23)) {
            if (c != '-') return std::nullopt;
            continue;
        }
        if (!std::isxdigit((unsigned char)c)) return std::nullopt;
        hex += (char)std::tolower((unsigned char)c);
    }
    std::array<uint8_t, 16> ordered{};
    for (size_t i = 0; i < 16; i++) ordered[i] = (uint8_t)std::stoi(hex.substr(i * 2, 2), nullptr, 16);
    Guid guid;
    // .NET keeps the first three groups as little-endian integers.
    static constexpr int order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    for (size_t i = 0; i < 16; i++) guid.bytes[i] = ordered[order[i]];
    guid.n = hex;
    guid.d = hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" +
             hex.substr(20);
    return guid;
}

}  // namespace hades::pilot::tap
