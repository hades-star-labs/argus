// Moves made as the game's client makes them (lane_route): through the active warp lanes where they make a leg shorter,
// costed as the server charges the path it is sent (tooling/watcher-tests/LaneRouteTests.cs).
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "home_star.hpp"
#include "rules.hpp"
#include "shipment_plan.hpp"
#include "shipment_run.hpp"
#include "tap.hpp"

using namespace hades;
namespace objects = hades::watcher::objects;
namespace lane_route = hades::watcher::lane_route;
namespace home_star = hades::watcher::home_star;
namespace shipment_plan = hades::watcher::shipment_plan;
namespace tap = hades::watcher::tap;
namespace utc = hades::watcher::utc;
using hades::watcher::ShipmentRun;

namespace {

const game::ClassName LogicCapitalShip{"Logic", "Logic", "LogicCapitalShip"};
const game::MethodName IsRushActive{LogicCapitalShip, "IsRushActive", 3};
const game::MethodName DockedRootPosition{LogicCapitalShip, "GetDockedRootPosition", 0};
const game::ClassName Waypoint{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::MethodName FuelToNewWaypoint{Waypoint, "GetFuelCostFP3_FromEndOfRouteToNewWaypoint", 5};
const game::MethodName PassesThroughEmptySector{Waypoint, "PassesThroughEmptySector", 3};
const game::MethodName NewWaypoint{Waypoint, ".ctor", 3};
const game::FieldName CompositeWaypoints{Waypoint, "compositeWaypoints"};
const game::ClassName Pathfinding{"Logic", "Logic", "LogicWarpLanePathfinding"};
const game::MethodName FuelForPath{Pathfinding, "CalculateFuelUseFP3ForPath", 4};
const game::ClassName LogicWarpLaneComponent{"Logic", "Logic", "LogicWarpLaneComponent"};
const game::MethodName LaneFastForward{LogicWarpLaneComponent, "FastForwardTime", 1};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName ExploredByPlayers{LogicSector, "ExploredByPlayers"};
const game::FieldName PlayerIdField{watcher::names::LogicCommand, "m_playerId"};

// Restores the allow list's home star commands when a test ends (LaneRouteTests.Dispose).
struct SavedTypes {
    tap::Commands saved = tap::HomeStarCommandTypes();
    ~SavedTypes() { tap::SetHomeStarCommandTypes(saved); }
};

game::Object *Owned(const test::Login &login, const std::string &description) {
    game::Object *found = nullptr;
    int count = 0;
    for (game::Object *item : test::StaticObjects(login.system)) {
        if (objects::Owner(item) == test::PlayerId(login.player) && ShipmentRun::Describe(login.system, item) == description) {
            found = item;
            count++;
        }
    }
    REQUIRE(count == 1);
    return found;
}

int Discount(game::Object *ship, game::Object *system, game::Object *destination) {
    int discount = 0;
    game::Run<bool>(IsRushActive, ship, system, objects::ObjectId(destination), &discount);
    return discount;
}

int StraightFuel(game::Object *system, game::Object *ship, game::Object *destination) {
    int fuel = 0;
    game::RunStatic<bool>(FuelToNewWaypoint, ship, destination, (uint8_t)0, &fuel, Discount(ship, system, destination));
    return fuel;
}

std::vector<int> Composite(game::Object *command) {
    auto *list = CompositeWaypoints.Read<game::List<int> *>(command);
    return list ? objects::ListItems(list, "composite waypoints") : std::vector<int>{};
}

// A List<LogicStaticObject> of the path's hubs, as CalculateFuelUseFP3ForPath takes it.
game::Object *PathList(const game::Refs &path) {
    static const game::ClassName GenericList{"mscorlib", "System.Collections.Generic", "List`1"};
    static const game::ClassName LogicStaticObject{"Logic", "Logic", "LogicStaticObject"};
    BNM::Class type = GenericList.Get().GetGeneric({LogicStaticObject.Get()});
    game::Object *list = type.CreateNewObjectParameters();
    auto add = type.GetMethod("Add", 1).cast<void>();
    for (game::Object *item : path) game::Invoke([&] { add[list](item); });
    return list;
}

game::Object *Moon(const test::Login &login) {
    return test::StaticObject(login.system, objects::DockedObjectId(test::Ship(login.system, 333)));
}

}  // namespace

// Transport 333 at a moon in hex 1 to the trading station in hex 3 goes by the lane from hex 1 to hex 2, for less than
// the straight leg, and the server's check of the move (its cost against the path) passes.
TEST_CASE("TheClientsMoveGoesThroughTheLaneWhereItIsShorter") {
    auto login = test::Load(test::LanesActive);
    game::Object *transport = test::Ship(login.system, 333);
    game::Object *station = Owned(login, "TradingStation in hex 3");
    auto move = lane_route::For(transport, station);
    REQUIRE(move);
    CHECK(Composite(move->Command.Get()) == std::vector<int>{865, 850, objects::ObjectId(station)});
    REQUIRE(move->Path);
    game::Object *path = PathList(*move->Path);
    CHECK(game::RunStatic<int>(FuelForPath, transport, path, -1, Discount(transport, login.system, station)) == move->FuelFP3);
    int straight = StraightFuel(login.system, transport, station);
    CHECK_MESSAGE(move->FuelFP3 < straight, move->FuelFP3 << " through the lane against " << straight << " straight");
    CHECK(lane_route::Describe(login.system, move->Path) == "the warp lane from hex 1 to hex 2");
    PlayerIdField.Write<int64_t>(move->Command.Get(), test::PlayerId(login.player));
    CHECK((objects::IsValidForPlayer(move->Command.Get(), login.player) &&
           objects::IsValidForSolarSystem(move->Command.Get(), login.system, test::PlayerId(login.player))));
}

// A leg no lane shortens is the plain move it always was: no hubs, the straight leg's hydrogen.
TEST_CASE("ALegNoLaneShortensIsStraight") {
    auto login = test::Load(test::LanesActive);
    game::Object *transport = test::Ship(login.system, 250);
    game::Object *moon = Moon(login);
    auto move = lane_route::For(transport, moon);
    REQUIRE(move);
    CHECK(!move->Path);
    CHECK(CompositeWaypoints.Read<game::Object *>(move->Command.Get()) == nullptr);
    CHECK(move->FuelFP3 == StraightFuel(login.system, transport, moon));
}

// The client sends no straight move across a hex no one has explored (CValidateRouteES); with no lane around it, there
// is no move. A clear straight leg is still a move. Transport 333 at a moon in hex 1 flies to the trading station in
// hex 13 straight through the centre and hex 4 once the lanes have lapsed. With hex 4 unexplored, the client sends no
// move.
TEST_CASE("NoMoveCrossesAnUnexploredHex") {
    auto login = test::Load(test::LanesActive);
    game::Object *system = login.system;
    for (game::Object *item : test::StaticObjects(system)) {
        if (game::Object *lane = watcher::warp_lanes::Lane(item)) {
            game::CallVirtual<void>(lane, LaneFastForward, 17 * 3600);
        }
    }
    game::Object *transport = test::Ship(system, 333);
    game::Object *station = Owned(login, "TradingStation in hex 13");
    auto clear = lane_route::For(transport, station);
    REQUIRE(clear);
    CHECK(!clear->Path);
    auto [q, r] = test::Hex(4);
    ExploredByPlayers.Write<game::Object *>(test::Sector(system, q, r), nullptr);
    CHECK(game::RunStatic<bool>(PassesThroughEmptySector, system,
                                game::CallVirtual<objects::Vector2>(transport, DockedRootPosition),
                                objects::DockPosition(station)));
    CHECK(!lane_route::For(transport, station));
}

// The allow list sends only the client's move: the straight leg where the client takes the lane is refused.
TEST_CASE("AStraightMoveWhereTheClientTakesTheLaneIsRefused") {
    SavedTypes saved;
    auto login = test::Load(test::LanesActive);
    tap::SetHomeStarCommandTypes(tap::MineCommands);
    game::Object *transport = test::Ship(login.system, 333);
    game::Object *station = Owned(login, "TradingStation in hex 3");
    game::Handle straight(Waypoint.Get().CreateNewInstance());
    game::Run<void>(NewWaypoint, straight.Get(), transport, station, StraightFuel(login.system, transport, station));
    CHECK_MESSAGE((objects::IsValidForPlayer(straight.Get(), login.player) &&
                   objects::IsValidForSolarSystem(straight.Get(), login.system, test::PlayerId(login.player))),
                  "the server would take the straight leg");
    CHECK(!tap::IsClientMove(login.system, straight.Get()));
    auto move = lane_route::For(transport, station);
    REQUIRE(move);
    CHECK(tap::IsClientMove(login.system, move->Command.Get()));
}

// The planner costs a leg by the client's route: through the lane where it is shorter, never more than straight.
TEST_CASE("ThePlannerCostsALegByTheClientsRoute") {
    auto login = test::Load(test::LanesActive);
    game::Object *moon = Moon(login);
    game::Object *station = Owned(login, "TradingStation in hex 3");
    auto paths = shipment_plan::FindPaths(login.system, {moon, station}, [](int) { return true; });
    auto path = lane_route::AcceleratedPath(login.system, moon, station);
    REQUIRE(path);
    CHECK(paths.D(0, 1) == lane_route::Distance(objects::DockPosition(moon), *path));
    CHECK(paths.D(0, 1) < objects::Distance(objects::DockPosition(moon), objects::DockPosition(station)));
}

// A run planned and flown offline with the lanes active sends every leg as the client would, through the lanes where
// they are shorter, and the server's check takes each one. The full run of 16 has legs to and from hex 2.
TEST_CASE("TheRunFliesItsLegsThroughTheLanes") {
    auto login = test::Load(test::LanesActive);
    game::Handle copy(home_star::Copy(login.system));
    game::Handle planCopy(home_star::Copy(copy.Get()));
    auto plan = shipment_plan::Plan(planCopy.Get(), test::PlayerId(login.player), shipment_plan::MaxShipments);
    REQUIRE(!plan.Routes.empty());
    std::vector<game::Handle> sent;
    std::vector<std::string> lines;
    ShipmentRun run(plan, test::Sender(copy.Get(), login.player, &sent), [] { return utc::Seconds(1); },
                    [&lines](const std::string &line) { lines.push_back(line); }, utc::Ticks::zero());
    test::Play(copy.Get(), 20 * 60, [&](double seconds) { run.Step(copy.Get(), utc::Seconds(seconds)); },
               [&] { return run.Done(); });

    CHECK_MESSAGE(run.Done(), "the run finished within 20 minutes");
    for (const auto &line : lines) {
        CHECK_MESSAGE((line.rfind("LOCAL:", 0) != 0 && line.find("PROBLEM:") == std::string::npos), line);
    }
    CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string &line) {
        return line.find(" through the warp lane from hex ") != std::string::npos;
    }));
    CHECK(std::any_of(sent.begin(), sent.end(), [](const game::Handle &command) {
        return game::IsA(command.Get(), Waypoint) && CompositeWaypoints.Read<game::Object *>(command.Get()) != nullptr;
    }));
}
