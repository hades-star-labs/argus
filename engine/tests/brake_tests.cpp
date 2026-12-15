// The strategic artifact as the scan counter's brake (artifact_brake), on the login of 18 November 2026 at 14:21 NZ
// with the strategic artifact aboard transport 333 (tooling/watcher-tests/BrakeTests.cs).
#include <doctest.h>

#include "artifact_brake.hpp"
#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "home_star.hpp"
#include "rules.hpp"
#include "scan_plan.hpp"

#include <map>
#include <random>
#include <set>

using namespace hades;
namespace artifact_brake = hades::watcher::artifact_brake;
namespace objects = hades::watcher::objects;
namespace home_star = hades::watcher::home_star;
namespace scan = hades::watcher::scan;
namespace utc = hades::watcher::utc;

namespace {

constexpr int Tps = test::TicksPerSecond;
constexpr int Ticks = 6 * 3600 * Tps;
// How long after it is sent a command runs, at the most the scan job allows the server (MarginTicks, 10 s).
constexpr int ServerDelayTicks = 10 * Tps;

const game::ClassName LogicPlanet{"Logic", "Logic", "LogicPlanet"};
const game::ClassName LogicShipmentGenerationComponent{"Logic", "Logic", "LogicShipmentGenerationComponent"};
const game::FieldName TicksForNext{LogicShipmentGenerationComponent, "m_ticksForNextShipment"};
const game::ClassName UnloadJob{"Logic", "Logic", "LogicUnloadJobFromFleetCommand"};
const game::ClassName LoadJob{"Logic", "Logic", "LogicLoadJobOnFleetCommand"};
const game::FieldName UnloadUids{UnloadJob, "m_jobUids"};
const game::FieldName LoadUids{LoadJob, "m_jobUids"};

game::Refs Planets(const test::Login &login) {
    game::Refs planets;
    int64_t player = test::PlayerId(login.player);
    for (game::Object *item : test::StaticObjects(login.system)) {
        if (game::IsA(item, LogicPlanet) && objects::Owner(item) == player &&
            test::Component(item, LogicShipmentGenerationComponent)) {
            planets.push_back(item);
        }
    }
    return planets;
}

struct LiveRun {
    std::vector<int> rolls;
    std::unique_ptr<artifact_brake::Duty> duty;
};

// The star played on with the brake sending its commands to it, each run ServerDelayTicks after it is sent, as the
// server would schedule it at the latest; the tick of each roll, and the duty.
LiveRun Live(const test::Login &login, const artifact_brake::Plan &plan, utc::Time from,
             std::vector<game::Handle> *sent = nullptr) {
    int64_t player = test::PlayerId(login.player);
    auto send = test::ServerSender(login.system, login.player, ServerDelayTicks, sent);
    std::mt19937_64 random{std::random_device{}()};
    auto pause = [&random] { return utc::Seconds(1 + std::uniform_real_distribution<double>(0, 1)(random) * 2); };
    LiveRun run;
    run.duty = std::make_unique<artifact_brake::Duty>(plan, send, pause, [](const std::string &) {});
    for (int tick = 1; tick <= Ticks; tick++) {
        int before = home_star::Counter(login.system);
        test::Tick(login.system, 1);
        for (int roll = before; roll < home_star::Counter(login.system); roll++) run.rolls.push_back(tick);
        if (tick % Tps == 0) {
            run.duty->Step(login.system, player, utc::Seconds(tick / Tps), from + utc::Seconds(tick / (double)Tps));
        }
    }
    return run;
}

std::vector<int> Forecast(const test::Login &login, const std::optional<artifact_brake::Plan> &brake = std::nullopt) {
    scan::Braking braking;
    if (brake) braking = std::make_pair(*brake, login.player);
    return scan::ForecastRolls(login.system, Ticks, nullptr, braking);
}

int CountUids(const std::vector<game::Handle> &sent, const game::ClassName &type, const game::FieldName &uids) {
    int count = 0;
    for (const auto &command : sent) {
        if (game::IsA(command.Get(), type)) {
            count += (int)objects::ListItems(uids.Read<game::List<int> *>(command.Get()), "job uids").size();
        }
    }
    return count;
}

int CountOf(const std::vector<game::Handle> &sent, const game::ClassName &type) {
    int count = 0;
    for (const auto &command : sent) count += game::IsA(command.Get(), type) ? 1 : 0;
    return count;
}

}  // namespace

TEST_CASE("EachPlanetsTimerFiresWhenTheScheduleSays") {
    auto login = test::Load(test::StrategicAboard);
    int ticks = 3 * 3600 * Tps;
    std::map<int, std::vector<int>> expected;
    for (game::Object *planet : Planets(login)) expected[objects::ObjectId(planet)] = artifact_brake::Firings(planet, ticks);
    CHECK(std::any_of(expected.begin(), expected.end(), [](const auto &pair) { return !pair.second.empty(); }));
    game::Handle copy(home_star::Copy(login.system));
    auto timer = [&](int id) {
        return TicksForNext.Read<int>(test::Component(test::StaticObject(copy.Get(), id), LogicShipmentGenerationComponent));
    };
    std::map<int, std::vector<int>> seen;
    std::map<int, int> last;
    for (const auto &[id, firings] : expected) {
        seen[id];
        last[id] = timer(id);
    }
    for (int tick = 1; tick <= ticks; tick++) {
        test::Tick(copy.Get(), 1);
        for (const auto &[id, firings] : expected) {
            int now = timer(id);
            if (now > last[id]) seen[id].push_back(tick);
            last[id] = now;
        }
    }
    CHECK(expected == seen);
}

TEST_CASE("TheBrakeTakesOutExactlyTheSurplusAndPutsTheArtifactBack") {
    auto login = test::Load(test::StrategicAboard);
    // The plan's times are the wall clock's, as the forecast's copy keeps them.
    utc::Time from = utc::Now();
    auto plan = artifact_brake::Choose(login.system, login.player, 1, Ticks, from);
    REQUIRE(plan);
    CHECK(plan->Firings() == 1);
    auto alone = Forecast(login);
    auto forecast = Forecast(login, plan);

    LiveRun live = Live(login, *plan, from);
    CHECK_MESSAGE(live.duty->Done(), "the brake finished");
    CHECK(!live.duty->Failed());
    CHECK(live.rolls.size() == alone.size() - 1);
    CHECK(forecast == live.rolls);
    game::Object *transport = test::Ship(login.system, plan->TransportId);
    CHECK_MESSAGE(watcher::strategic_artifact::Aboard(transport), "the strategic artifact is back aboard");
    REQUIRE(plan->Parks.size() == 1);
    CHECK(objects::DockedObjectId(transport) == plan->Parks[0].PlanetId);
}

// A command runs up to ServerDelayTicks after it is sent. The brake waits to see each of its moves happen, so the
// unload that parks the artifact and the load that picks it up again are each sent once (19 November 2026: the load
// was sent twice live, a second apart).
TEST_CASE("EachMoveOfTheBrakeIsSentOnceThoughItsCommandRunsLate") {
    auto login = test::Load(test::StrategicAboard);
    utc::Time from = utc::Now();
    auto plan = artifact_brake::Choose(login.system, login.player, 1, Ticks, from);
    REQUIRE(plan);
    std::vector<game::Handle> sent;
    LiveRun live = Live(login, *plan, from, &sent);
    CHECK_MESSAGE(live.duty->Done(), "the brake finished");
    CHECK(!live.duty->Failed());
    CHECK(CountOf(sent, UnloadJob) == 1);
    CHECK(CountOf(sent, LoadJob) == 1);
}

namespace {

// More level 1 artifacts aboard the strategic artifact's transport, as the game's own debug command makes them
// (LogicDebugCommand.AddArtifact), one hold slot each as the server's are.
void AddLevelOneArtifacts(game::Object *star, game::Object *ship, int count) {
    static const game::ClassName LogicArtifactDescription{"Logic", "Logic", "LogicArtifactDescription"};
    static const game::MethodName NewArtifact{LogicArtifactDescription, ".ctor", 0};
    static const game::FieldName ModuleType{LogicArtifactDescription, "ModuleType"};
    static const game::FieldName SlotsUsed{LogicArtifactDescription, "TransportSlotsUsed"};
    static const game::FieldName Level{LogicArtifactDescription, "ModuleRSLevel_ZeroBased"};
    static const game::ClassName LogicTransportItem{"Logic", "Logic", "LogicTransportItem"};
    static const game::MethodName NewItem{LogicTransportItem, ".ctor", 0};
    static const game::FieldName ItemArtifact{LogicTransportItem, "Artifact"};
    static const game::FieldName ItemUid{LogicTransportItem, "ShipmentUID"};
    static const game::FieldName TradeJobManager{watcher::names::LogicSolarSystem, "m_tradeJobManager"};
    static const game::ClassName LogicTradeJobManager{"Logic", "Logic", "LogicTradeJobManager"};
    static const game::MethodName NextJobUid{LogicTradeJobManager, "GetNextJobUID", 0};
    static const game::ClassName List{"mscorlib", "System.Collections.Generic", "List`1"};
    for (int i = 0; i < count; i++) {
        game::Object *artifact = LogicArtifactDescription.Get().CreateNewInstance();
        game::Run<void>(NewArtifact, artifact);
        ModuleType.Write<int>(artifact, 0);  // ModuleSlotType.Trade
        SlotsUsed.Write<int>(artifact, 1);
        Level.Write<int>(artifact, 0);
        game::Object *item = LogicTransportItem.Get().CreateNewInstance();
        game::Run<void>(NewItem, item);
        ItemArtifact.Write(item, artifact);
        ItemUid.Write<int>(item, game::Run<int>(NextJobUid, TradeJobManager.Read<game::Object *>(star)));
        auto *carried = (game::Object *)objects::CarriedJobs(ship);
        auto add = List.Get().GetGeneric({LogicTransportItem.Get()}).GetMethod("Add", 1).cast<void>();
        game::Invoke([&] { add[carried](item); });
    }
}

}  // namespace

// The block ship (the user's request of 20 November 2026): with four level 1 artifacts aboard, a surplus one planet's
// firings take out only later is taken out sooner over several planets at once, exactly, each move sent once though
// its command runs late, and every artifact back aboard at the end.
TEST_CASE("TheBlockShipTakesASurplusOutSoonerOverSeveralPlanets") {
    auto login = test::Load(test::StrategicAboard);
    utc::Time from = utc::Now();
    constexpr int Surplus = 3;
    auto one = artifact_brake::Choose(login.system, login.player, Surplus, Ticks, from);
    game::Object *transport = artifact_brake::BlockShip(login.system, test::PlayerId(login.player));
    REQUIRE(transport);
    AddLevelOneArtifacts(login.system, transport, 3);
    auto plan = artifact_brake::Choose(login.system, login.player, Surplus, Ticks, from);
    REQUIRE(plan);
    CHECK(plan->Firings() == Surplus);
    CHECK_MESSAGE(plan->Parks.size() >= 2, plan->Parks.size() << " park");
    std::set<int> planets;
    for (const auto &park : plan->Parks) planets.insert(park.PlanetId);
    CHECK(planets.size() == plan->Parks.size());
    CHECK((!one || plan->PickupAt < one->PickupAt));
    auto alone = Forecast(login);
    auto forecast = Forecast(login, plan);

    std::vector<game::Handle> sent;
    LiveRun live = Live(login, *plan, from, &sent);
    CHECK_MESSAGE(live.duty->Done(), "the brake finished");
    CHECK(!live.duty->Failed());
    CHECK(live.rolls.size() == alone.size() - Surplus);
    CHECK(forecast == live.rolls);
    CHECK(CountUids(sent, UnloadJob, UnloadUids) == (int)plan->Parks.size());
    CHECK(CountUids(sent, LoadJob, LoadUids) == (int)plan->Parks.size());
    int aboard = 0;
    for (game::Object *item : objects::ListItems(objects::CarriedJobs(transport), "carried jobs")) {
        aboard += watcher::strategic_artifact::Is(item) ? 1 : 0;
    }
    CHECK(aboard == 4);
}

TEST_CASE("NoBrakeFitsWhenTheSurplusOutrunsThePlanetsFirings") {
    auto login = test::Load(test::StrategicAboard);
    CHECK(!artifact_brake::Choose(login.system, login.player, 50, Ticks, utc::Now()));
    CHECK(!artifact_brake::Choose(login.system, login.player, 1, 60 * Tps, utc::Now()));
}
