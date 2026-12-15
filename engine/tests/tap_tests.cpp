// The allow list (tooling/watcher-tests/TapTests.cs): which game commands each job may send, and the checks on each
// command in the account's home star (RefusedHomeStarCommand: null when it may go, otherwise why not).
#include <doctest.h>

#include "artifact_trip.hpp"
#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "lanes.hpp"
#include "loadouts.hpp"
#include "messages.hpp"
#include "rules.hpp"
#include "shipment_drone.hpp"
#include "shipment_run.hpp"
#include "tap.hpp"

#include <algorithm>
#include <set>

namespace {

namespace game = hades::game;
namespace tap = hades::watcher::tap;
namespace names = hades::watcher::names;
namespace test = hades::test;
namespace objects = hades::watcher::objects;
namespace home_star = hades::watcher::home_star;
namespace artifact_trip = hades::watcher::artifact_trip;
namespace shipment_drone = hades::watcher::shipment_drone;
namespace miner_loadout = hades::watcher::miner_loadout;
namespace lane_route = hades::watcher::lane_route;
using hades::watcher::ShipmentRun;
using game::Object;
using Commands = tap::Commands;

const game::FieldName CommandPlayer{names::LogicCommand, "m_playerId"};
const game::MethodName IsValidForPlayer{names::LogicCommand, "IsValidCommandForPlayer", 1};
const game::FieldName RequestedCommand{hades::watcher::messages::AddCommand.Class(), "RequestedCommand"};
const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::ClassName GameObject{"Logic", "Logic", "LogicGameObject"};
const game::FieldName OwnerPlayerId{GameObject, "OwnerPlayerId"};
const game::ClassName FleetDepartNow{"Logic", "Logic", "LogicCommandFleetDepartNow"};
const game::MethodName NewFleetDepartNow{FleetDepartNow, ".ctor", 1};

// Each test leaves the job's commands as it found them.
struct KeepJobCommands {
    Commands saved = tap::HomeStarCommandTypes();
    ~KeepJobCommands() { tap::SetHomeStarCommandTypes(saved); }
};

std::set<std::string> Set(const Commands &commands) { return {commands.begin(), commands.end()}; }

bool Subset(const Commands &of, const Commands &part) {
    auto all = Set(of);
    return std::all_of(part.begin(), part.end(), [&](const std::string &name) { return all.count(name) > 0; });
}

bool Contains(const Commands &commands, const std::string &name) {
    return std::find(commands.begin(), commands.end(), name) != commands.end();
}

// As the allow list sees a command: the client has stamped it with the player's id and checked it against the player
// first (ClientApplication.SendClientCommand), which some commands' own checks rely on (m_passedPlayerValidation).
std::optional<std::string> Refused(game::Object *command) {
    game::Object *app = names::ApplicationInstance.Read<game::Object *>(nullptr);
    game::Object *player = names::LocalPlayer.Read<game::Object *>(app);
    CommandPlayer.Write(command, names::PlayerId(player));
    game::CallVirtual<bool>(command, IsValidForPlayer, player);
    game::Object *message = hades::watcher::messages::AddCommand.Class().Get().CreateNewObjectParameters();
    RequestedCommand.Write(message, command);
    return tap::RefusedHomeStarCommand(message);
}

game::Handle DepartNow(Object *ship) {
    Object *command = FleetDepartNow.Get().CreateNewInstance();
    game::Handle handle(command);
    game::Invoke([&] { NewFleetDepartNow.As<void>()[command](ship); });
    return handle;
}

std::optional<std::string> Refused(const game::Handle &command) { return Refused(command.Get()); }

const game::ClassName LogicCapitalShip{"Logic", "Logic", "LogicCapitalShip"};
const game::MethodName IsRushActive{LogicCapitalShip, "IsRushActive", 3};
const game::ClassName WaypointCommand{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::MethodName NewWaypoint{WaypointCommand, ".ctor", 3};
const game::MethodName FuelFromEndOfRoute{WaypointCommand, "GetFuelCostFP3_FromEndOfRouteToNewWaypoint", 5};
const game::MethodName ExecuteForSolarSystem{names::LogicCommand, "ExecuteForSolarSystem", 1};
const game::ClassName LoadJob{"Logic", "Logic", "LogicLoadJobOnFleetCommand"};
const game::MethodName NewLoad{LoadJob, ".ctor", 2};
const game::ClassName UnloadJob{"Logic", "Logic", "LogicUnloadJobFromFleetCommand"};
const game::MethodName NewUnload{UnloadJob, ".ctor", 2};
const game::FieldName UnloadUids{UnloadJob, "m_jobUids"};
const game::ClassName LogicAsteroidField{"Logic", "Logic", "LogicAsteroidField"};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::ClassName LogicSpaceBuilding{"Logic", "Logic", "LogicSpaceBuilding"};
const game::ClassName LinkHubs{"Logic", "Logic", "LogicCommandLinkWarpGateHubs"};
const game::MethodName LinkFuelCost{LinkHubs, "GetFuelCost", 2};
const game::ClassName UnlinkHub{"Logic", "Logic", "LogicCommandUnlinkWarpGateHub"};
const game::MethodName NewUnlink{UnlinkHub, ".ctor", 1};
const game::ClassName CreditsCostCommand{"Logic", "Logic", "LogicCreditsCostCommand"};
const game::MethodName CreditCost{CreditsCostCommand, "get_CreditCost", 0};
const game::ClassName LogicHumanPlayer{"Logic", "Logic", "LogicHumanPlayer"};
const game::MethodName EconomyManager{LogicHumanPlayer, "get_EconomyManager", 0};
const game::MethodName TechManager{LogicHumanPlayer, "get_TechManager", 0};
const game::ClassName LogicEconomyManager{"Logic", "Logic", "LogicEconomyManager"};
const game::MethodName StoredFuelInt{LogicEconomyManager, "get_StoredFuelInt", 0};
const game::ClassName LogicTechManager{"Logic", "Logic", "LogicTechManager"};
const game::MethodName BaseUnlockLevel{LogicTechManager, "GetModuleBaseUnlockLevel", 1};
const game::ClassName ActivateModule{"Logic", "Logic", "LogicCommandActivateModule"};
const game::MethodName NewActivateModule{ActivateModule, ".ctor", 3};
const game::ClassName PremiumCostCommand{"Logic", "Logic", "LogicPremiumCurrencyCostCommand"};
const game::FieldName PremiumCost{PremiumCostCommand, "m_premiumCurrencyCost"};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName ModuleDataList{LogicDataTables, "m_lstModuleData"};
const game::ClassName LogicModuleData{"Logic", "Logic", "LogicModuleData"};
const game::FieldName SlotType{LogicModuleData, "SlotType"};
const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
const game::MethodName DataIndex{LogicData, "get_DataIndex", 0};
const game::MethodName DataNameMethod{LogicData, "get_Name", 0};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::FieldName HexGridField{names::LogicSolarSystem, "HexGrid"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SortedBuildings{LogicSector, "SortedBuildings"};
const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
constexpr int MiningSlot = 1;  // LogicModuleData.ModuleSlotType.Mining

std::string NameOf(Object *data) {
    game::String *name = game::Run<game::String *>(DataNameMethod, data);
    return name ? game::Text(name) : "";
}

game::Handle Waypoint(Object *system, Object *ship, Object *holder) {
    int fuel = 0, discount = 0;
    game::Run<bool>(IsRushActive, ship, system, objects::ObjectId(holder), &discount);
    game::RunStatic<bool>(FuelFromEndOfRoute, ship, holder, (uint8_t)0, &fuel, discount);
    Object *command = WaypointCommand.Get().CreateNewInstance();
    game::Handle handle(command);
    game::Run<void>(NewWaypoint, command, ship, holder, fuel);
    CommandPlayer.Write<int64_t>(command, objects::Owner(ship));
    return handle;
}

bool ValidLeg(Object *system, Object *player, Object *ship, Object *to) {
    game::Handle leg = Waypoint(system, ship, to);
    return objects::IsValidForPlayer(leg.Get(), player) &&
           objects::IsValidForSolarSystem(leg.Get(), system, names::PlayerId(player));
}

void Execute(const game::Handle &command, Object *system) {
    game::CallVirtual<void>(command.Get(), ExecuteForSolarSystem, system);
}

game::Handle JobCommand(const game::ClassName &type, const game::MethodName &ctor, Object *ship, Object *holder) {
    Object *command = type.Get().CreateNewInstance();
    game::Handle handle(command);
    game::Run<void>(ctor, command, ship, holder);
    return handle;
}

game::Handle Link(Object *hub, Object *other) { return game::Handle(test::NewLink(hub, other)); }

struct Picked {
    test::Login login;
    Object *transport, *miner, *holder;
};

Picked Ships() {
    auto login = test::Load(test::MineVisit);
    Object *system = login.system;
    int64_t playerId = names::PlayerId(login.player);
    Object *miner = nullptr, *transport = nullptr, *holder = nullptr;
    for (Object *ship : test::Ships(system)) {
        if (objects::Owner(ship) != playerId) continue;
        bool mining = test::Component(ship, objects::LogicMiningComponent) != nullptr;
        if (!miner && mining) miner = ship;
        if (!transport && objects::TradeCapacity(ship).second > 0 && !objects::IsDrone(ship) && !mining) transport = ship;
    }
    REQUIRE(miner);
    REQUIRE(transport);
    // A holder the transport can fly to directly: the game's own leg cost exists (no unexplored hex on the way).
    for (Object *item : test::StaticObjects(system)) {
        if (objects::Owner(item) == playerId && objects::SupportsShipments(item) && !game::IsA(item, LogicAsteroidField) &&
            objects::ObjectId(item) != objects::DockedObjectId(transport) && ValidLeg(system, login.player, transport, item)) {
            holder = item;
            break;
        }
    }
    REQUIRE(holder);
    return {login, transport, miner, holder};
}

const std::string WaypointRefused =
    "only the account's own transports may fly, to its own holders of shipments, or with an artifact, but never the "
    "strategic one, to its research station; and for a scan that mines, its own Miners to its own buildings";

const std::string LoadoutRefused =
    "only one of the account's own Miners may change loadout, to its saved Mining or Red Star loadout, or one of its "
    "transports, to its saved Shipment Drone or Shipments loadout";

const std::string LinkRefused =
    "only a warp lane between two of the account's own hubs may be linked, a lapsed one still linked to each other or "
    "the only two never linked, on stored hydrogen";

struct Carrier {
    test::Login login;
    Object *transport, *station;
};

// A transport carrying an artifact (scan 7's evening dry run), flown from the research station to a planet so that the
// station is a leg away, and the station.
Carrier ArtifactCarrier() {
    auto login = test::Load(test::Scan7Evening);
    Object *system = login.system;
    int64_t playerId = names::PlayerId(login.player);
    Object *transport = nullptr, *planet = nullptr;
    for (Object *ship : artifact_trip::Transports(system, playerId)) {
        if (artifact_trip::ArtifactsAboard(ship) > 0) {
            transport = ship;
            break;
        }
    }
    REQUIRE(transport);
    for (Object *item : test::StaticObjects(system)) {
        if (game::IsA(item, LogicPlanet) && objects::Owner(item) == playerId &&
            ValidLeg(system, login.player, transport, item)) {
            planet = item;
            break;
        }
    }
    REQUIRE(planet);
    Execute(Waypoint(system, transport, planet), system);
    Object *travel = objects::TravelComponent(transport);
    auto arrived = [&] {
        auto *waypoints = objects::Waypoints(transport);
        return objects::DockedObjectId(transport) == objects::ObjectId(planet) && !objects::IsTravelling(travel) &&
               (!waypoints || waypoints->size == 0);
    };
    for (int tick = 0; tick < 30 * 60 * test::TicksPerSecond && !arrived(); tick++) test::Tick(system, 1);
    REQUIRE(objects::DockedObjectId(transport) == objects::ObjectId(planet));
    return {login, transport, artifact_trip::Station(system, playerId)};
}

Object *FirstArtifactJob(Object *ship) {
    for (Object *job : test::Jobs(objects::CarriedJobs(ship))) {
        if (objects::IsArtifactButNotRelic(job)) return job;
    }
    FAIL("no artifact aboard");
    return nullptr;
}

const game::ClassName LogicArtifactDescription{"Logic", "Logic", "LogicArtifactDescription"};
const game::FieldName ArtifactLevel{LogicArtifactDescription, "ModuleRSLevel_ZeroBased"};

std::string ShipTypeName(Object *ship) { return NameOf(objects::ShipData(ship)); }

game::Handle Refit(Object *ship, Object *design) { return game::Handle(test::NewRefit(ship, design)); }

}  // namespace

TEST_CASE("ShipmentCommandsAreTheTransportCommandsDepartNowAndTheDroneLaunch") {
    CHECK(tap::ShipmentCommands == Commands{"LogicSetStaticObjectWaypointCommand", "LogicCommandFleetDepartNow",
                                            "LogicLoadJobOnFleetCommand", "LogicUnloadJobFromFleetCommand",
                                            "LogicCommandActivateModule", "LogicCommandReplaceShipModulesFromDesign"});
}

TEST_CASE("MiningJobMayProgramBoostChangeLoadoutCollectAndRunShipmentsAndNothingElse") {
    Commands expected{"LogicCommandSetMinerProgram", "LogicCommandActivateModule",
                      "LogicCommandClaimResearchedArtifactRewards", "LogicCommandReplaceShipModulesFromDesign",
                      "LogicCommandLinkWarpGateHubs"};
    expected.insert(expected.end(), tap::ShipmentCommands.begin(), tap::ShipmentCommands.end());
    Commands mine = tap::MineCommands;
    std::sort(expected.begin(), expected.end());
    std::sort(mine.begin(), mine.end());
    CHECK(mine == expected);
}

TEST_CASE("ResearchCollectionIsTheClaimCommandOnly") {
    CHECK(tap::ResearchCommands == Commands{"LogicCommandClaimResearchedArtifactRewards"});
    CHECK(Subset(tap::MineCommands, tap::ResearchCommands));
}

// Rule 8 (the user's request of 28 November 2026): a job that runs shipments may link a lapsed warp lane again for the
// drone; a scan job without shipments may not.
TEST_CASE("LaneLinkingIsTheLinkCommandOnlyForJobsThatRunShipments") {
    CHECK(tap::LaneCommands == Commands{"LogicCommandLinkWarpGateHubs"});
    CHECK(Subset(tap::MineCommands, tap::LaneCommands));
    CHECK(Subset(tap::ScanJobCommands(true, false), tap::LaneCommands));
    CHECK_FALSE(Contains(tap::ScanJobCommands(false, true), "LogicCommandLinkWarpGateHubs"));
    CHECK_FALSE(Contains(tap::MineCommands, "LogicCommandRelinkAllWarpGateHubs"));
    CHECK_FALSE(Contains(tap::MineCommands, "LogicCommandUnlinkWarpGateHub"));
}

TEST_CASE("ScanJobMayStartAndSpeedUpAScanOnly") {
    CHECK(tap::ScanCommands == Commands{"LogicUnlockYellowStarSectorCommand", "LogicCommandSpeedUpSectorUnlock"});
}

TEST_CASE("AScanJobSendsTheMinersCommandsOnlyWhenItMines") {
    // Always the brake's transport commands (ArtifactBrake), whether or not it runs shipments or mines.
    Commands plain = tap::ScanCommands;
    plain.insert(plain.end(), tap::ResearchCommands.begin(), tap::ResearchCommands.end());
    plain.insert(plain.end(), tap::BrakeCommands.begin(), tap::BrakeCommands.end());
    CHECK(Set(plain) == Set(tap::ScanJobCommands(false, false)));
    CHECK(Subset(tap::ScanJobCommands(false, true), tap::MinerCommands));
    CHECK(Subset(tap::ScanJobCommands(true, false), tap::ShipmentCommands));
    CHECK_FALSE(Contains(tap::ScanJobCommands(true, false), "LogicCommandSetMinerProgram"));
    CHECK(Subset(tap::MineCommands, tap::MinerCommands));
    CHECK(Contains(tap::ScanJobCommands(false, true), tap::MinerStop));
    CHECK_FALSE(Contains(tap::ScanJobCommands(true, false), tap::MinerStop));
    CHECK_FALSE(Contains(tap::MineCommands, tap::MinerStop));
}

TEST_CASE("ACommandOutsideTheJobsListIsRefused") {
    KeepJobCommands keep;
    auto picked = Ships();
    tap::SetHomeStarCommandTypes(tap::ScanCommands);
    auto refused = Refused(Waypoint(picked.login.system, picked.transport, picked.holder));
    REQUIRE(refused);
    CHECK(refused->find("is not a command this job may send") != std::string::npos);
}

// Only the lane's own hubs, lapsed and still linked to each other, on stored hydrogen (lanes.hpp's Lane builds it).
TEST_CASE("OnlyALapsedLaneOfTheAccountsMayBeLinkedAgain") {
    KeepJobCommands keep;
    auto lane = test::Lane();
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(Link(lane.hub, lane.other)) == LinkRefused);
    test::Lapse(lane.login.system, lane.hub, lane.other);
    CHECK(!Refused(Link(lane.hub, lane.other)));
    test::SetHydrogen(lane.login.player, game::RunStatic<int>(LinkFuelCost, lane.hub, lane.other) - 1);
    CHECK(Refused(Link(lane.hub, lane.other)) == LinkRefused);
    test::SetHydrogen(lane.login.player, 5000);
    Object *unlink = UnlinkHub.Get().CreateNewInstance();
    game::Handle held(unlink);
    game::Run<void>(NewUnlink, unlink, lane.hub);
    Execute(held, lane.login.system);
    CHECK(Refused(Link(lane.hub, lane.other)) == LinkRefused);
}

// The only two of the account's hubs never linked may be linked for the first time, on stored hydrogen; with a third
// never linked, none may.
TEST_CASE("TheOnlyTwoHubsNeverLinkedMayBeLinked") {
    KeepJobCommands keep;
    auto login = test::Load(test::MineVisit);
    int64_t playerId = names::PlayerId(login.player);
    Object *hub = test::Hub(login.system, playerId, 1);
    Object *other = test::Hub(login.system, playerId, 2);
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    test::SetHydrogen(login.player, 5000);
    CHECK(!Refused(Link(hub, other)));
    test::SetHydrogen(login.player, game::RunStatic<int>(LinkFuelCost, hub, other) - 1);
    CHECK(Refused(Link(hub, other)));
    test::SetHydrogen(login.player, 5000);
    test::Hub(login.system, playerId, 3);
    CHECK(Refused(Link(hub, other)));
}

// The server would make up a shortfall in crystals, so a command the stored credits or hydrogen do not cover is
// refused. At the 29 November 06:46Z login the account held 79,098 credits: hex 14's scan (80,000) may not start, hex
// 9's (2,000) may.
TEST_CASE("ACommandTheStoresDoNotCoverIsRefused") {
    KeepJobCommands keep;
    auto login = test::Load(test::LanesActive);
    Object *system = login.system;
    auto sector = [&](int hex) {
        auto cell = home_star::Cell(hex);
        REQUIRE(cell);
        return test::Sector(system, cell->first, cell->second);
    };
    tap::SetHomeStarCommandTypes(tap::ScanCommands);
    game::Handle scan14(test::NewUnlockSector(sector(14), test::StaticObject(system, 852)));
    int cost = game::Run<int>(CreditCost, scan14.Get());
    int storedCredits = test::StoredCredits(login.player);
    CHECK_MESSAGE(cost > storedCredits, cost << " against " << storedCredits << " stored");
    CHECK(Refused(scan14) ==
          "a command the stored credits do not cover is never sent: the server would make up the rest in crystals");
    game::Handle scan9(test::NewUnlockSector(sector(9), test::StaticObject(system, 46)));
    CHECK(!Refused(scan9));

    tap::SetHomeStarCommandTypes(tap::MineCommands);
    Object *transport = test::Ship(system, 333);
    Object *station = nullptr;
    int64_t playerId = names::PlayerId(login.player);
    for (Object *item : test::StaticObjects(system)) {
        if (objects::Owner(item) == playerId && ShipmentRun::Describe(system, item) == "TradingStation in hex 3") {
            REQUIRE(!station);
            station = item;
        }
    }
    REQUIRE(station);
    auto move = lane_route::For(transport, station);
    REQUIRE(move);
    int stored = game::Run<int>(StoredFuelInt, game::Run<Object *>(EconomyManager, login.player));
    struct Restore {
        Object *player;
        int stored;
        ~Restore() { test::SetHydrogen(player, stored); }
    } restore{login.player, stored};
    CHECK(!Refused(move->Command));
    test::SetHydrogen(login.player, 1);
    CHECK(Refused(move->Command) ==
          "a command the stored hydrogen does not cover is never sent: the server would make up the rest in crystals");
}

TEST_CASE("OwnTransportMayFlyToOwnHolder") {
    KeepJobCommands keep;
    auto picked = Ships();
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(!Refused(Waypoint(picked.login.system, picked.transport, picked.holder)));
}

// A scan that keeps the Miner at work (--mining yes) may stop it by flying it to one of the account's own buildings that
// is not a planet (MiningDuty.Stop); no other job may, and no Miner may fly to a planet.
TEST_CASE("OnlyAScanThatMinesMayFlyTheMinerToOneOfItsBuildings") {
    KeepJobCommands keep;
    auto picked = Ships();
    Object *system = picked.login.system;
    int64_t playerId = names::PlayerId(picked.login.player);
    auto at = objects::Position(picked.miner);
    Object *building = nullptr;
    int64_t nearest = 0;
    for (Object *item : test::StaticObjects(system)) {
        if (!game::IsA(item, LogicSpaceBuilding) || objects::Owner(item) != playerId) continue;
        if (!ValidLeg(system, picked.login.player, picked.miner, item)) continue;
        auto position = objects::Position(item);
        int64_t dx = position.x - at.x, dy = position.y - at.y, distance = dx * dx + dy * dy;
        if (!building || distance < nearest) {
            building = item;
            nearest = distance;
        }
    }
    REQUIRE(building);
    tap::SetHomeStarCommandTypes(tap::ScanJobCommands(true, true));
    CHECK(!Refused(Waypoint(system, picked.miner, building)));
    CHECK(Refused(Waypoint(system, picked.miner, picked.holder)) == WaypointRefused);
    tap::SetHomeStarCommandTypes(tap::ScanJobCommands(true, false));
    CHECK(Refused(Waypoint(system, picked.miner, building)) == WaypointRefused);
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(Waypoint(system, picked.miner, building)) == WaypointRefused);
}

TEST_CASE("MinerMayNotFlyAShipmentLeg") {
    KeepJobCommands keep;
    auto picked = Ships();
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(Waypoint(picked.login.system, picked.miner, picked.holder)) == WaypointRefused);
}

TEST_CASE("MinerMayNotLoadShipments") {
    KeepJobCommands keep;
    auto picked = Ships();
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(JobCommand(LoadJob, NewLoad, picked.miner, picked.holder)) ==
          "only the account's own transports may load, at its own holders");
}

TEST_CASE("OwnTransportMayDepartNowOnALegToOwnHolder") {
    KeepJobCommands keep;
    auto picked = Ships();
    Execute(Waypoint(picked.login.system, picked.transport, picked.holder), picked.login.system);
    CHECK(objects::IsPreparingToDepart(objects::TravelComponent(picked.transport)));
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(!Refused(DepartNow(picked.transport)));
}

TEST_CASE("TransportWithNoLegMayNotDepartNow") {
    KeepJobCommands keep;
    auto picked = Ships();
    auto *waypoints = objects::Waypoints(picked.transport);
    CHECK((!waypoints || waypoints->size == 0));
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(DepartNow(picked.transport)) ==
          "only the account's own transports may depart now, on a leg to its own holders of shipments or, with an "
          "artifact, its research station");
}

// Rule 8 (the user's request of 17 November 2026): a transport carrying an artifact may fly to the account's own
// research station, which takes the artifact.
TEST_CASE("ATransportCarryingAnArtifactMayFlyAndDepartNowToTheResearchStation") {
    KeepJobCommands keep;
    auto carrier = ArtifactCarrier();
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    game::Handle leg = Waypoint(carrier.login.system, carrier.transport, carrier.station);
    CHECK(!Refused(leg));
    Execute(leg, carrier.login.system);
    CHECK(objects::IsPreparingToDepart(objects::TravelComponent(carrier.transport)));
    CHECK(!Refused(DepartNow(carrier.transport)));
}

TEST_CASE("ATransportWithNoArtifactMayNotFlyToTheResearchStation") {
    KeepJobCommands keep;
    auto picked = Ships();
    CHECK(artifact_trip::ArtifactsAboard(picked.transport) == 0);
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    Object *station = artifact_trip::Station(picked.login.system, names::PlayerId(picked.login.player));
    CHECK(Refused(Waypoint(picked.login.system, picked.transport, station)) == WaypointRefused);
}

// The brake parks only the strategic artifact: unloading any other artifact onto a holder, where it would stop that
// planet's rolls, is refused; the strategic one may go.
TEST_CASE("OnlyTheStrategicArtifactMayBeUnloadedOntoAHolder") {
    KeepJobCommands keep;
    auto carrier = ArtifactCarrier();
    Object *planet = test::StaticObject(carrier.login.system, objects::DockedObjectId(carrier.transport));
    Object *artifact = FirstArtifactJob(carrier.transport);
    tap::SetHomeStarCommandTypes(tap::ScanJobCommands(false, false));
    auto unload = [&] {
        game::Handle command = JobCommand(UnloadJob, NewUnload, carrier.transport, planet);
        UnloadUids.Write<Object *>(command.Get(), objects::NewIntList({objects::ShipmentUid(artifact)}));
        return command;
    };
    CHECK(Refused(unload()) ==
          "the only artifact the watcher may unload onto a holder is the strategic one, as the scan's brake");
    ArtifactLevel.Write<int>(objects::Artifact(artifact), 0);
    CHECK(!Refused(unload()));
}

// The station takes every artifact aboard a docked transport, so a transport carrying the strategic artifact (a level
// 1 artifact, strategic_artifact) may never fly there, whatever else it carries.
TEST_CASE("ATransportCarryingTheStrategicArtifactMayNotFlyToTheResearchStation") {
    KeepJobCommands keep;
    auto carrier = ArtifactCarrier();
    ArtifactLevel.Write<int>(objects::Artifact(FirstArtifactJob(carrier.transport)), 0);
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(Waypoint(carrier.login.system, carrier.transport, carrier.station)) == WaypointRefused);
}

// Rule 8 (the user's request of 17 November 2026): either job may launch the Shipment Drone of the account's own
// transport at its own holder; the scan job may activate no other module.
TEST_CASE("TheShipmentDroneMayBeLaunchedAndTheScanJobMayNotBoostAMiner") {
    KeepJobCommands keep;
    auto login = test::Load(test::DroneEvening);
    Object *system = login.system;
    int64_t playerId = names::PlayerId(login.player);
    test::SetHydrogen(login.player, 5000);
    // Two centre holders with shipments, as the game requires for a launch there.
    auto reach = shipment_drone::Reach(system, playerId);
    REQUIRE(reach.size() >= 2);
    auto shipments = [](Object *holder) {
        game::Refs found;
        for (Object *job : test::Jobs(objects::TradeJobs(holder))) {
            if (!objects::Artifact(job)) found.push_back(job);
        }
        return found;
    };
    Object *edge = nullptr;
    for (Object *item : test::StaticObjects(system)) {
        if (objects::Owner(item) == playerId && shipments(item).size() >= 2 &&
            std::find(reach.begin(), reach.end(), item) == reach.end()) {
            edge = item;
            break;
        }
    }
    REQUIRE(edge);
    auto moving = shipments(edge);
    for (int i = 0; i < 2; i++) {
        game::Handle job(moving[i]);
        test::RemoveJob(objects::TradeJobs(edge), job.Get());
        test::AddJob(objects::TradeJobs(reach[i]), job.Get());
    }
    Object *carrier = shipment_drone::Carrier(system, playerId);
    REQUIRE(carrier);
    Commands types = tap::ScanCommands;
    types.insert(types.end(), tap::ResearchCommands.begin(), tap::ResearchCommands.end());
    types.insert(types.end(), tap::ShipmentCommands.begin(), tap::ShipmentCommands.end());
    tap::SetHomeStarCommandTypes(types);
    game::Handle launch = shipment_drone::Launch(carrier, reach[0], login.player);
    REQUIRE(launch);
    CHECK(!Refused(launch));

    Object *miner = nullptr;
    for (Object *ship : test::Ships(system)) {
        if (objects::Owner(ship) == playerId && test::Component(ship, objects::LogicMiningComponent)) {
            miner = ship;
            break;
        }
    }
    REQUIRE(miner);
    Object *module = nullptr;
    for (Object *item : objects::SlotModules(miner)) {
        if (item) {
            module = item;
            break;
        }
    }
    REQUIRE(module);
    Object *boost = ActivateModule.Get().CreateNewInstance();
    game::Handle held(boost);
    game::Run<void>(NewActivateModule, boost, miner, module, (Object *)nullptr);
    CHECK(Refused(held) == "only the Shipment Drone of one of the account's own transports, or for the mining job an "
                           "unlocked mining speed module on one of its own Miners, may be activated");
}

// Rule 8 allows Depart Now only on the account's own transports, as part of a shipment leg.
TEST_CASE("MinerMayNotDepartNow") {
    KeepJobCommands keep;
    auto picked = Ships();
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(DepartNow(picked.miner)));
}

// Rule 8: the mining job may put the account's own Miner in its saved Mining or Red Star loadout, and nothing else.
TEST_CASE("MinerMayChangeToItsSavedMiningAndRedStarLoadouts") {
    KeepJobCommands keep;
    auto saved = test::Saved();
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(!Refused(Refit(saved.miner, saved.mining)));
    CHECK(!Refused(Refit(saved.miner, saved.redStar)));
}

TEST_CASE("ScanJobMayNotChangeALoadout") {
    KeepJobCommands keep;
    auto saved = test::Saved();
    tap::SetHomeStarCommandTypes(tap::ScanCommands);
    auto refused = Refused(Refit(saved.miner, saved.mining));
    REQUIRE(refused);
    CHECK(refused->find("is not a command this job may send") != std::string::npos);
}

// A scan job that runs shipments may put a transport in its Shipment Drone loadout, but without mining it may not
// change the Miner's loadout.
TEST_CASE("AScanJobWithoutMiningMayNotChangeTheMinersLoadout") {
    KeepJobCommands keep;
    auto saved = test::Saved();
    tap::SetHomeStarCommandTypes(tap::ScanJobCommands(true, false));
    CHECK(Refused(Refit(saved.miner, saved.mining)) == LoadoutRefused);
    tap::SetHomeStarCommandTypes(tap::ScanJobCommands(true, true));
    CHECK(!Refused(Refit(saved.miner, saved.mining)));
}

// A loadout the player has not saved under either name, or a saved one changed since, is refused.
TEST_CASE("ALoadoutNotSavedUnderEitherNameIsRefused") {
    KeepJobCommands keep;
    auto saved = test::Saved();
    Object *other = test::Design(saved.miner, "Other", {"MiningBoost", "ArtifactBoost"});
    game::Handle heldOther(other);
    test::AddDesign(saved.login.player, other);
    Object *changed = test::Design(saved.miner, miner_loadout::Mining, {"MiningBoost", "ArtifactBoost"});
    game::Handle heldChanged(changed);
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(Refit(saved.miner, other)) == LoadoutRefused);
    CHECK(Refused(Refit(saved.miner, changed)) == LoadoutRefused);
    CHECK(!Refused(Refit(saved.miner, saved.mining)));
}

// Only unlocked modules are ever used: the game's own check refuses a saved loadout holding a locked one.
TEST_CASE("ASavedLoadoutWithALockedModuleIsRefused") {
    KeepJobCommands keep;
    auto saved = test::Saved();
    Object *tech = game::Run<Object *>(TechManager, saved.login.player);
    Object *locked = nullptr;
    for (Object *data : objects::ListItems(ModuleDataList.Read<game::List<Object *> *>(objects::Tables()), "modules")) {
        if (SlotType.Read<int>(data) == MiningSlot &&
            game::Run<int>(BaseUnlockLevel, tech, game::Run<int>(DataIndex, data)) < 0) {
            locked = data;
            break;
        }
    }
    REQUIRE(locked);
    test::RemoveDesigns(saved.login.player,
                        [](Object *design) { return test::DesignName(design) == miner_loadout::Mining; });
    Object *withLocked = test::Design(saved.miner, miner_loadout::Mining, {"MiningBoost", NameOf(locked)});
    game::Handle held(withLocked);
    test::AddDesign(saved.login.player, withLocked);
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(Refit(saved.miner, withLocked)) == LoadoutRefused);
}

TEST_CASE("ATransportMayNotChangeLoadout") {
    KeepJobCommands keep;
    auto saved = test::Saved();
    int64_t playerId = names::PlayerId(saved.login.player);
    Object *transport = nullptr;
    for (Object *ship : test::Ships(saved.login.system)) {
        if (objects::Owner(ship) == playerId && ShipTypeName(ship) == "Transport") {
            transport = ship;
            break;
        }
    }
    REQUIRE(transport);
    Object *cargo = test::Design(transport, miner_loadout::Mining, {"TransportCapacity"});
    game::Handle held(cargo);
    test::AddDesign(saved.login.player, cargo);
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(Refit(transport, cargo)) == LoadoutRefused);
}

// Rule 8: a speed-up of at most MaxSpeedUpCrystals. The cost a command carries is what the server charges.
TEST_CASE("SpeedUpUpToTheCapPassesAndAboveItIsRefused") {
    KeepJobCommands keep;
    auto login = test::Load(test::MineVisit);
    int64_t playerId = names::PlayerId(login.player);
    Object *scanner = nullptr;
    auto *sectors = GridSectors.Read<game::List<Object *> *>(HexGridField.Read<Object *>(login.system));
    for (int i = 0; sectors && i < sectors->size && !scanner; i++) {
        Object *sector = sectors->items->m_Items[i];
        if (!sector) continue;
        for (Object *building : objects::SortedValues(SortedBuildings.Read<Object *>(sector))) {
            if (objects::Owner(building) == playerId && test::Component(building, LogicSectorScannerComponent)) {
                scanner = building;
                break;
            }
        }
    }
    REQUIRE(scanner);
    auto speedUp = [&](int crystals) {
        game::Handle command(test::NewSpeedUpUnlock(scanner));
        PremiumCost.Write<int>(command.Get(), crystals);
        return command;
    };
    tap::SetHomeStarCommandTypes(tap::ScanCommands);
    CHECK(!Refused(speedUp(100)));
    CHECK(Refused(speedUp(101)) == "a speed-up of 101 crystals is over the cap");
}

TEST_CASE("NothingMayBeSentOutsideTheHomeStar") {
    KeepJobCommands keep;
    auto picked = Ships();
    game::Handle held(picked.transport);
    // The client now in the Blue Star; the home star check comes before any check on the ship.
    test::Load(test::InBlueStar);
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    CHECK(Refused(DepartNow(held.Get())) == std::optional<std::string>("not in its own home star"));
}

// The password is searched for in every message as .NET writes it: Guid.ToByteArray keeps the first three groups as
// little-endian integers.
TEST_CASE("APasswordsBytesAndTextsAreAsDotNetWritesThem") {
    auto guid = tap::ParseGuid("{00112233-4455-6677-8899-AABBCCDDEEFF}");
    REQUIRE(guid);
    std::array<uint8_t, 16> bytes{0x33, 0x22, 0x11, 0x00, 0x55, 0x44, 0x77, 0x66,
                                  0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    CHECK(guid->bytes == bytes);
    CHECK(guid->d == "00112233-4455-6677-8899-aabbccddeeff");
    CHECK(guid->n == "00112233445566778899aabbccddeeff");
    CHECK(tap::ParseGuid("00112233445566778899aabbccddeeff"));
    CHECK_FALSE(tap::ParseGuid("not a guid"));
}
