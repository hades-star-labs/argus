// The viewer's orders (orders::Build) on recorded logins: each makes the game's own command for one of the account's
// own ships, which the tap's check for clicked commands passes, and anything else is refused with the reason.
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "messages.hpp"
#include "orders.hpp"
#include "rules.hpp"
#include "shipment_drone.hpp"
#include "tap.hpp"

#include <algorithm>
#include <string>

using namespace hades;
namespace names = hades::pilot::names;
namespace objects = hades::pilot::objects;
namespace orders = hades::pilot::orders;
namespace shipment_drone = hades::pilot::shipment_drone;
namespace tap = hades::pilot::tap;
using game::Object;
using Json = hades::pilot::service::Json;

namespace {

const game::FieldName SortedShips{names::LogicSolarSystem, "SortedShips"};
const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};

// The Quantum Star watch of 19 December 2026: the account's transport (61171) docked at its own gate (65), which holds
// four artifacts, 5655 to 5658.
const char *const QuantumWatch = "session-20261219-043337-qs-1";
constexpr int Transport = 61171, Gate = 65;

// The first of the account's ships by its kind's name, and the first ship of anyone else.
Object *OwnShip(const test::Login &login, const std::string &name) {
    int64_t me = test::PlayerId(login.player);
    for (Object *ship : objects::SortedValues(SortedShips.Read<Object *>(login.system))) {
        if (objects::Owner(ship) == me && objects::NameOfData(objects::ShipData(ship)) == name) return ship;
    }
    return nullptr;
}

Object *OthersShip(const test::Login &login) {
    int64_t me = test::PlayerId(login.player);
    for (Object *ship : objects::SortedValues(SortedShips.Read<Object *>(login.system))) {
        if (objects::Owner(ship) != me && objects::Owner(ship) != 0) return ship;
    }
    return nullptr;
}

// A planet of the star the ship is not at; in a star without one, an asteroid field.
Object *Elsewhere(const test::Login &login, Object *ship) {
    Object *other = nullptr;
    for (Object *item : objects::StaticObjects(login.system)) {
        if (objects::ObjectId(item) == objects::DockedObjectId(ship)) continue;
        if (game::IsA(item, LogicPlanet)) return item;
        if (!other && objects::TypeName(item) == "LogicAsteroidField") other = item;
    }
    return other;
}

}  // namespace

TEST_CASE("A move of the account's own transport in its home star is the client's own command") {
    auto login = test::Load(test::MineVisit20);
    Object *ship = OwnShip(login, "Transport");
    REQUIRE(ship);
    Object *to = Elsewhere(login, ship);
    REQUIRE(to);
    auto built = orders::Build(
        login.system, login.player,
        {{"kind", "move"}, {"star", "home"}, {"ship", objects::ObjectId(ship)}, {"to", objects::ObjectId(to)}});
    CHECK(built.Error == "");
    REQUIRE(built.Command.Get());
    CHECK(game::ShortClassOf(built.Command.Get()) == "LogicSetStaticObjectWaypointCommand");
    CHECK(built.Note.rfind("moving Transport", 0) == 0);
}

TEST_CASE("An order for a ship that is not the account's, or in another star, is refused") {
    auto login = test::Load(test::MineVisit20);
    Object *ship = OwnShip(login, "Transport");
    REQUIRE(ship);
    Object *to = Elsewhere(login, ship);
    REQUIRE(to);
    auto quantum = orders::Build(
        login.system, login.player,
        {{"kind", "move"}, {"star", "quantum"}, {"ship", objects::ObjectId(ship)}, {"to", objects::ObjectId(to)}});
    CHECK(quantum.Error == "the game is not in the Quantum Star now");
    CHECK_FALSE(quantum.Command.Get());
    auto unknown = orders::Build(login.system, login.player, {{"kind", "move"}, {"ship", 999999}, {"to", 1}});
    CHECK(unknown.Error == "no ship of the account's by that id in this star");
    auto other = orders::Build(login.system, login.player, {{"kind", "dance"}, {"ship", objects::ObjectId(ship)}});
    CHECK(other.Error == "the order is move, gate, load, jump, drone or rocket");
}

TEST_CASE("In the Quantum Star, the account's transport loads and unloads at its gate and moves") {
    if (!test::Available(QuantumWatch)) return;
    auto login = test::LoadStar(QuantumWatch, 1);
    auto load =
        orders::Build(login.system, login.player,
                      {{"kind", "gate"}, {"star", "quantum"}, {"ship", Transport}, {"gate", Gate}, {"load", 5655}});
    CHECK(load.Error == "");
    REQUIRE(load.Command.Get());
    CHECK(game::ShortClassOf(load.Command.Get()) == "LogicCommandLoadOrUnloadQSArtifact");
    CHECK(load.Note == "loading artifact 5655 at gate 65 with Transport 61171");

    // Nothing aboard to unload.
    auto unload = orders::Build(login.system, login.player,
                                {{"kind", "gate"}, {"ship", Transport}, {"gate", Gate}, {"unload", 5655}});
    CHECK(unload.Error == "artifact 5655 is not aboard");
    auto missing = orders::Build(login.system, login.player,
                                 {{"kind", "gate"}, {"ship", Transport}, {"gate", Gate}, {"load", 2017}});
    CHECK(missing.Error == "artifact 2017 is not in that gate");

    Object *planet = Elsewhere(login, objects::Ship(login.system, Transport));
    REQUIRE(planet);
    auto move =
        orders::Build(login.system, login.player,
                      {{"kind", "move"}, {"star", "quantum"}, {"ship", Transport}, {"to", objects::ObjectId(planet)}});
    CHECK(move.Error == "");
    CHECK(move.Command.Get());

    auto nothing = orders::Build(login.system, login.player, {{"kind", "gate"}, {"ship", Transport}, {"gate", Gate}});
    CHECK(nothing.Error == "nothing to load or unload");

    Object *other = OthersShip(login);
    REQUIRE(other);
    auto theirs = orders::Build(login.system, login.player,
                                {{"kind", "gate"}, {"ship", objects::ObjectId(other)}, {"gate", Gate}, {"load", 5656}});
    CHECK(theirs.Error == "no ship of the account's by that id in this star");

    auto home =
        orders::Build(login.system, login.player,
                      {{"kind", "gate"}, {"star", "home"}, {"ship", Transport}, {"gate", Gate}, {"load", 5655}});
    CHECK(home.Error == "the game is not in the home star now");
}

namespace {

const game::ClassName LoadJob{"Logic", "Logic", "LogicLoadJobOnFleetCommand"};
const game::MethodName NewLoadJob{LoadJob, ".ctor", 2};
const game::FieldName LoadJobUids{LoadJob, "m_jobUids"};
const game::FieldName LoadPassed{LoadJob, "m_passedPlayerValidation"};
const game::FieldName CommandPlayer{names::LogicCommand, "m_playerId"};
const game::FieldName ErrorTid{names::LogicCommand, "ErrorTID"};
const game::ClassName Waypoint{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::FieldName WaypointPassed{Waypoint, "m_passedPlayerValidation"};
const game::MethodName ExecuteForSolarSystem{names::LogicCommand, "ExecuteForSolarSystem", 1};

// A flare-up's Quantum Star: the fire planet (qs1, 50628) holds a credit shipment for each player, pickup restricted to
// that player, and a Cerberus wave is under way. Player 1's transport (27787) is at their gate; their shipment is
// 2072170933, the account's 1001535752.
const char *const FlareUp = "session-20261218-093000-qs-63";
constexpr int FirePlanet = 50628, PlayerOnesTransport = 27787;
constexpr int64_t PlayerOne = 5322576798482432;
constexpr int PlayerOnesCredits = 2072170933, AccountsCredits = 1001535752;

std::string LoadRefusal(Object *system, Object *ship, Object *planet, int uid, int64_t player) {
    game::Handle load(LoadJob.Get().CreateNewInstance());
    game::Run<void>(NewLoadJob, load.Get(), ship, planet);
    LoadJobUids.Write(load.Get(), objects::NewIntList({uid}));
    CommandPlayer.Write<int64_t>(load.Get(), player);
    LoadPassed.Write<bool>(load.Get(), true);
    if (objects::IsValidForSolarSystem(load.Get(), system, player)) return "";
    game::String *why = ErrorTid.Read<game::String *>(load.Get());
    std::string reason = why ? game::Text(why) : "";
    return reason.empty() ? "refused" : reason;
}

}  // namespace

TEST_CASE("A fire planet's credits load as a shipment onto a transport there, held back while a Cerberus wave is on") {
    if (!test::Available(FlareUp)) return;
    auto login = test::LoadStar(FlareUp, 1);
    Object *ship = objects::Ship(login.system, PlayerOnesTransport);
    Object *planet = objects::StaticObject(login.system, FirePlanet);
    REQUIRE(ship);
    REQUIRE(planet);
    CHECK(objects::DataName(planet) == "qs1");

    // The transport goes to the planet by the client's route.
    auto move = hades::pilot::lane_route::For(ship, planet);
    REQUIRE(move);
    CommandPlayer.Write<int64_t>(move->Command.Get(), PlayerOne);
    WaypointPassed.Write<bool>(move->Command.Get(), true);
    REQUIRE(objects::IsValidForSolarSystem(move->Command.Get(), login.system, PlayerOne));
    game::CallVirtual<void>(move->Command.Get(), ExecuteForSolarSystem, login.system);
    for (long ticks = 0; objects::DockedObjectId(ship) != FirePlanet && ticks < test::TicksPerSecond * 600L;
         ticks += 20)
        test::Tick(login.system, 20);
    REQUIRE(objects::DockedObjectId(ship) == FirePlanet);

    CHECK(LoadRefusal(login.system, ship, planet, PlayerOnesCredits, PlayerOne) == "TID_SHIPMENT_QS_CERB_WAVE_ACTIVE");
    // Another player's shipment is refused, its pickup being theirs alone.
    CHECK(LoadRefusal(login.system, ship, planet, AccountsCredits, PlayerOne) == "refused");
}

TEST_CASE("The controls name the account's ships, its gate's artifacts and the credits waiting for it") {
    if (!test::Available(QuantumWatch)) return;
    auto login = test::LoadStar(QuantumWatch, 1);
    Json controls = orders::Controls(login.system, login.player);
    CHECK(controls["star"] == "quantum");
    REQUIRE(controls["ships"].size() == 1);
    CHECK(controls["ships"][0]["id"] == Transport);
    CHECK(controls["ships"][0]["kind"] == "Transport");
    CHECK(controls["ships"][0]["docked"] == Gate);
    REQUIRE(controls["gates"].size() == 1);
    CHECK(controls["gates"][0]["id"] == Gate);
    std::vector<int> uids;
    for (const Json &artifact : controls["gates"][0]["artifacts"]) uids.push_back(artifact["uid"].get<int>());
    CHECK(uids == std::vector<int>{5655, 5656, 5658, 5657});
    CHECK(controls["gates"][0]["artifacts"][0].contains("type"));
    CHECK(controls["shipments"].empty());

    if (!test::Available(FlareUp)) return;
    auto flare = test::LoadStar(FlareUp, 1);
    Json during = orders::Controls(flare.system, flare.player);
    REQUIRE(during["shipments"].size() == 1);
    CHECK(during["shipments"][0]["holder"] == FirePlanet);
    CHECK(during["shipments"][0]["uid"] == AccountsCredits);
    CHECK(during["shipments"][0]["quantumCredits"] == 95721);
    CHECK(during["shipments"][0]["slots"] == 5);
}

namespace {
const game::FieldName RequestedCommand{hades::pilot::messages::AddCommand.Class(), "RequestedCommand"};

game::Object *AddCommand(game::Object *command) {
    game::Object *message = hades::pilot::messages::AddCommand.Class().Get().CreateNewObjectParameters();
    RequestedCommand.Write(message, command);
    return message;
}
}  // namespace

TEST_CASE("A clicked command passes the send gate once when the client sends it, in the Quantum Star too") {
    if (!test::Available(QuantumWatch)) return;
    auto login = test::LoadStar(QuantumWatch, 1);
    tap::SetHomeStarCommandTypes({});
    auto built =
        orders::Build(login.system, login.player,
                      {{"kind", "gate"}, {"star", "quantum"}, {"ship", Transport}, {"gate", Gate}, {"load", 5655}});
    REQUIRE(built.Command.Get());
    game::Handle message(AddCommand(built.Command.Get()));

    // Not clicked for: the jobs' rules refuse it.
    CHECK_FALSE(tap::MaySend(message.Get(), false));
    CHECK(tap::ClickedOutcome(built.Command.Get()) == tap::ClickedState::Lapsed);

    // Clicked for: waiting until the client sends it, which passes once.
    tap::AllowClicked(built.Command.Get());
    CHECK(tap::ClickedOutcome(built.Command.Get()) == tap::ClickedState::Waiting);
    CHECK(tap::MaySend(message.Get(), false));
    CHECK_FALSE(tap::MaySend(message.Get(), false));
    CHECK(tap::ClickedOutcome(built.Command.Get()) == tap::ClickedState::Sent);
    CHECK(tap::ClickedOutcome(built.Command.Get()) == tap::ClickedState::Lapsed);
}

TEST_CASE("A ship at its gate in the Quantum Star may jump home, through the game's own stargate command") {
    if (!test::Available(QuantumWatch)) return;
    auto login = test::LoadStar(QuantumWatch, 1);
    auto jump = orders::Build(login.system, login.player, {{"kind", "jump"}, {"star", "quantum"}, {"ship", Transport}});
    INFO(jump.Error);
    REQUIRE(jump.Command.Get());
    CHECK(game::ShortClassOf(jump.Command.Get()) == "LogicCommandActivateStargate");
    CHECK(jump.Note == "jumping Transport 61171 home from QSMemberGate 65");
    Json controls = orders::Controls(login.system, login.player);
    REQUIRE(controls["ships"][0].contains("jump"));
    CHECK(controls["ships"][0]["jump"]["to"] == "home");
    MESSAGE("hydrogen " << controls["ships"][0]["jump"]["hydrogen"]);

    // The send gate passes it once clicked for.
    tap::SetHomeStarCommandTypes({});
    game::Handle message(AddCommand(jump.Command.Get()));
    CHECK_FALSE(tap::MaySend(message.Get(), false));
    tap::AllowClicked(jump.Command.Get());
    CHECK(tap::MaySend(message.Get(), false));
    CHECK(tap::ClickedOutcome(jump.Command.Get()) == tap::ClickedState::Sent);
}

TEST_CASE("A jump from the home star waits until the Quantum Star is known") {
    auto login = test::Load(test::MineVisit20);
    Object *ship = OwnShip(login, "Transport");
    REQUIRE(ship);
    auto jump = orders::Build(login.system, login.player, {{"kind", "jump"}, {"ship", objects::ObjectId(ship)}});
    CHECK_FALSE(jump.Command.Get());
    CHECK((jump.Error == "the corporation's Quantum Star is not known yet" ||
           jump.Error.find("is not at a gate") != std::string::npos ||
           jump.Error.find("the game does not take it") == 0));
}

TEST_CASE("The shipment drone is launched from its carrier toward the clicked holder, and only from its carrier") {
    auto login = test::Load(test::DroneEvening);
    Object *system = login.system;
    int64_t me = names::PlayerId(login.player);
    test::SetHydrogen(login.player, 5000);
    // Two centre holders with shipments, as the game requires for a launch there (as the tap tests set it up).
    auto reach = shipment_drone::Reach(system, me);
    REQUIRE(reach.size() >= 2);
    auto shipments = [](Object *holder) {
        game::Refs found;
        for (Object *job : test::Jobs(objects::TradeJobs(holder))) {
            if (!objects::Artifact(job)) found.push_back(job);
        }
        return found;
    };
    Object *edge = nullptr;
    for (Object *item : objects::StaticObjects(system)) {
        if (objects::Owner(item) == me && shipments(item).size() >= 2 &&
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
    Object *carrier = shipment_drone::Carrier(system, me);
    REQUIRE(carrier);
    int carrierId = objects::ObjectId(carrier);

    Json controls = orders::Controls(system, login.player);
    bool offered = false;
    for (const Json &ship : controls["ships"]) {
        if (ship["id"] == carrierId) offered = ship.contains("drone");
        if (ship["id"] != carrierId) CHECK_FALSE(ship.contains("drone"));
    }
    CHECK(offered);

    auto launch = orders::Build(system, login.player,
                                {{"kind", "drone"}, {"ship", carrierId}, {"to", objects::ObjectId(reach[0])}});
    INFO(launch.Error);
    REQUIRE(launch.Command.Get());
    CHECK(game::ShortClassOf(launch.Command.Get()) == "LogicCommandActivateModule");
    CHECK(launch.Note.find("launching the shipment drone from Transport " + std::to_string(carrierId)) == 0);

    Object *other = nullptr;
    for (Object *ship : objects::SortedValues(SortedShips.Read<Object *>(system))) {
        if (objects::Owner(ship) == me && ship != carrier && !objects::IsDrone(ship)) {
            other = ship;
            break;
        }
    }
    REQUIRE(other);
    auto refused =
        orders::Build(system, login.player,
                      {{"kind", "drone"}, {"ship", objects::ObjectId(other)}, {"to", objects::ObjectId(reach[0])}});
    CHECK_FALSE(refused.Command.Get());
    CHECK(refused.Error.find("does not carry the shipment drone") != std::string::npos);

    // The send gate passes the clicked launch once, with no job's command types allowed.
    tap::SetHomeStarCommandTypes({});
    game::Handle message(AddCommand(launch.Command.Get()));
    CHECK_FALSE(tap::MaySend(message.Get(), false));
    tap::AllowClicked(launch.Command.Get());
    CHECK(tap::MaySend(message.Get(), false));
    CHECK_FALSE(tap::MaySend(message.Get(), false));
}

TEST_CASE("A Miner's rocket is fired at the clicked ship through the game's own module command, only when clicked") {
    if (!test::Available(QuantumWatch)) return;
    auto login = test::LoadStar(QuantumWatch, 1);
    int64_t me = names::PlayerId(login.player);
    // None of the account's ships carries a rocket in this recording: one of another player's rocket Miners is made the
    // account's, in this loaded copy only.
    static const game::FieldName OwnerPlayerId{objects::LogicGameObject, "OwnerPlayerId"};
    Object *miner = objects::Ship(login.system, 53188);
    REQUIRE(miner);
    REQUIRE(objects::HydroRocket(miner));
    OwnerPlayerId.Write<int64_t>(miner, me);
    static const game::FieldName CarriedHydrogen{objects::LogicMiningComponent, "CarriedHydrogenFP3"};
    Object *mining = test::Component(miner, objects::LogicMiningComponent);
    REQUIRE(mining);
    const int aboard = CarriedHydrogen.Read<int>(mining);
    Object *enemy = nullptr;
    for (Object *ship : objects::SortedValues(SortedShips.Read<Object *>(login.system))) {
        if (objects::Owner(ship) != me && objects::Owner(ship) != 0 && !objects::IsDrone(ship)) {
            enemy = ship;
            break;
        }
    }
    REQUIRE(enemy);

    Json controls = orders::Controls(login.system, login.player);
    bool offered = false;
    for (const Json &ship : controls["ships"]) {
        if (ship["id"] == 53188) offered = ship.contains("rocket");
    }
    CHECK(offered);

    auto rocket =
        orders::Build(login.system, login.player,
                      {{"kind", "rocket"}, {"star", "quantum"}, {"ship", 53188}, {"to", objects::ObjectId(enemy)}});
    INFO(rocket.Error);
    MESSAGE("rocket: " << (rocket.Command.Get() ? rocket.Note : rocket.Error));
    if (rocket.Command.Get()) {
        CHECK(game::ShortClassOf(rocket.Command.Get()) == "LogicCommandActivateModule");
        CHECK(rocket.Note.find("firing the rocket of Miner 53188 at ") == 0);
        tap::SetHomeStarCommandTypes({});
        game::Handle message(AddCommand(rocket.Command.Get()));
        CHECK_FALSE(tap::MaySend(message.Get(), false));
        tap::AllowClicked(rocket.Command.Get());
        CHECK(tap::MaySend(message.Get(), false));
        CHECK_FALSE(tap::MaySend(message.Get(), false));
    }

    Object *plain = OwnShip(login, "Transport");
    REQUIRE(plain);
    auto none =
        orders::Build(login.system, login.player,
                      {{"kind", "rocket"}, {"ship", objects::ObjectId(plain)}, {"to", objects::ObjectId(enemy)}});
    CHECK(none.Error.find("has no Miner rocket") != std::string::npos);
}
