// Planning a scan's finish (scan::PlanScanFinish) on replayed logins. Scan 5's plan is checked against what the hex
// really became; scan 6's against the job's dry run from the same login.
#include <doctest.h>

#include "dotnet_format.hpp"
#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "scan_plan.hpp"

#include <cmath>
#include <map>
#include <regex>

using namespace hades;
namespace objects = hades::pilot::objects;
namespace home_star = hades::pilot::home_star;
namespace scan = hades::pilot::scan;
using game::Object;
using scan::ScanPlan;

namespace {

constexpr int Tps = test::TicksPerSecond;

const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName TicksForScout{LogicSectorScannerComponent, "m_ticksRemainingForScout"};
const game::FieldName ScanQ{LogicSectorScannerComponent, "m_sectorQ"};
const game::FieldName ScanR{LogicSectorScannerComponent, "m_sectorR"};
const game::MethodName FinishSectorReveal{LogicSectorScannerComponent, "FinishSectorReveal", 0};
const game::ClassName LogicCerberusStation{"Logic", "Logic", "LogicCerberusStation"};
const game::MethodName CreateNewRandom{pilot::names::LogicSolarSystem, "CreateNewRandom", 0};

std::pair<bool, bool> MinerKeptAtWork(std::optional<int> target, bool started, int counter,
                                      const std::vector<int> &stopped, int scanTicks, int earliestStart = 0,
                                      const std::optional<std::vector<int>> &mined = std::nullopt) {
    ScanPlan plan = scan::PlanMinedTo(target, [&](bool keepMining) {
        ScanPlan made;
        made.RollTicks = keepMining && mined ? *mined : stopped;
        made.Counter = counter;
        made.Started = started;
        made.Mining = keepMining;
        made.ScanTicks = scanTicks;
        made.EarliestStart = earliestStart;
        return made;
    });
    return {plan.Mining, plan.MiningToTarget};
}

struct Setup {
    test::Login login;
    Object *sector, *scanner;
    int scanTicks;
};

Setup Prepare(const char *session, int hex) {
    auto login = test::Load(session);
    auto [q, r] = test::Hex(hex);
    Object *sector = test::Sector(login.system, q, r);
    Object *scanner = test::AvailableScanner(login.system, test::PlayerId(login.player), sector);
    REQUIRE(scanner);
    return {login, sector, scanner, test::UnlockTime(sector, login.system) * Tps};
}

ScanPlan Plan(Object *system, Object *scanner, int hex, bool started, int scanTicks, int waitTicks, int budget,
              const std::optional<std::string> &want, std::optional<objects::Vector2> toward,
              std::optional<int> wantCounter, int earliestStart = 0) {
    return scan::PlanScanFinish(system, scanner, test::Hex(hex), started, scanTicks, waitTicks, budget, want, toward,
                                wantCounter, std::nullopt, std::nullopt, false, nullptr, earliestStart);
}

bool StartsWith(const std::string &text, const std::string &start) { return text.rfind(start, 0) == 0; }

// The copy with `rolls` draws taken and the scanner's reveal of the hex finished at once.
game::Handle Revealed(Object *system, Object *scanner, int q, int r, int rolls) {
    game::Handle copy(home_star::Copy(system));
    for (int i = 0; i < rolls; i++) game::Run<Object *>(CreateNewRandom, copy.Get());
    Object *component =
        test::Component(test::StaticObject(copy.Get(), objects::ObjectId(scanner)), LogicSectorScannerComponent);
    ScanQ.Write<int>(component, q);
    ScanR.Write<int>(component, r);
    game::Run<void>(FinishSectorReveal, component);
    return copy;
}

// The scan of the hex started on a copy and played until it runs; the copy, its scanner and the scan's ticks left.
struct Running {
    game::Handle copy;
    Object *scanner;
    int remaining;
};

Running StartOnCopy(const Setup &setup, int hex) {
    auto [q, r] = test::Hex(hex);
    game::Handle copy(home_star::Copy(setup.login.system));
    Object *scanner = test::StaticObject(copy.Get(), objects::ObjectId(setup.scanner));
    game::Handle command(test::NewUnlockSector(test::Sector(copy.Get(), q, r), scanner));
    REQUIRE(test::Sender(copy.Get(), setup.login.player)(command.Get()));
    test::Play(copy.Get(), 5, [](double) {}, [&] { return !home_star::ScannersScanning(copy.Get()).empty(); });
    REQUIRE(!home_star::ScannersScanning(copy.Get()).empty());
    int remaining = TicksForScout.Read<int>(test::Component(scanner, LogicSectorScannerComponent));
    return {std::move(copy), scanner, remaining};
}

}  // namespace

// With --mining yes and a counter to steer to, the Miner stops once the counter reaches the target in time without
// it: a running scan by its finish left alone, one not started by its earliest finish plus an hour (MinerStopSlack).
TEST_CASE("TheMinerStopsOnceTheCounterReachesTheTargetInTimeWithoutIt") {
    std::vector<int> rolls{100, 200, 300};
    CHECK(!MinerKeptAtWork(12, true, 10, rolls, 250).first);
    CHECK(MinerKeptAtWork(13, true, 10, rolls, 250).first);
    int hour = 3600 * Tps;
    std::vector<int> later{100, hour + 150, hour + 400};
    CHECK(!MinerKeptAtWork(12, false, 10, later, 100, 100).first);
    CHECK(MinerKeptAtWork(13, false, 10, later, 100, 100).first);
    CHECK(MinerKeptAtWork(std::nullopt, true, 10, rolls, 250).first);
}

// When the Miner kept at work to the end would bring the target in time and stopped now it would not, it works only
// until it can stop: the job then waits for that rather than taking the plan's own choice (seen in the dry run of 18
// November 2026, where the Miner at work to the end carried the counter past the target before any finish).
TEST_CASE("TheMinerWorksTowardsItsStopWhenMiningToTheEndWouldReachTheTarget") {
    std::vector<int> stopped{100, 300, 500};
    std::vector<int> mined{50, 100, 150, 200, 300, 400, 500};
    CHECK(MinerKeptAtWork(13, true, 10, stopped, 250, 0, mined) == std::make_pair(true, true));
    CHECK(MinerKeptAtWork(20, true, 10, stopped, 250, 0, mined) == std::make_pair(true, false));
    CHECK(MinerKeptAtWork(12, true, 10, stopped, 350, 0, mined) == std::make_pair(false, false));
}

TEST_CASE("Scan5PlanIsWhatHex4BecameADayLater") {
    auto setup = Prepare(test::Scan5, 4);
    auto [q, r] = test::Hex(4);
    auto toward = home_star::Toward(setup.login.system, q, r, {test::Hex(3), test::Hex(4), test::Hex(5)});
    auto plan = Plan(setup.login.system, setup.scanner, 4, false, setup.scanTicks, 30 * 60 * Tps, 0, std::nullopt,
                     toward, std::nullopt);
    CHECK(plan.Counter == 481764729);
    REQUIRE(plan.Chosen);
    CHECK(plan.Chosen->Rolls == 32);
    CHECK(plan.Chosen->LeftAlone);
    // A day's scan cannot wait for its last roll: it starts at once and the rolls fall while it runs.
    CHECK(plan.Chosen->StartTick == 0);
    CHECK(plan.Chosen->Crystals == 0);
    REQUIRE(plan.Chosen->Distance);
    CHECK(std::nearbyint(*plan.Chosen->Distance) == 425);
    // The reveal of 15 November 2026 07:30:15Z logged exactly this as what hex 4 became.
    CHECK(
        plan.Chosen->Result ==
        "SL0_4, no planet, Blue Star anomaly; Blue Star anomaly 2725 at 88 degrees; first asteroid 1798 at 14 degrees");
}

// With the scanner still being built, no option starts before it is done: a finish by itself comes no sooner than that
// plus the scan's time, and a speed-up starts the scan then.
TEST_CASE("NoOptionStartsBeforeTheScannerIsReady") {
    auto setup = Prepare(test::Scan6, 7);
    int ready = 3 * 3600 * Tps;
    auto plan = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 720 * 60 * Tps, 100, std::nullopt,
                     std::nullopt, std::nullopt, ready);
    REQUIRE(!plan.Options.empty());
    for (const auto &option : plan.Options) {
        CHECK_MESSAGE(option.StartTick.value_or(0) >= ready,
                      "start " << option.StartTick.value_or(-1) << " before " << ready);
        if (option.LeftAlone) CHECK(option.FinishTick >= ready + setup.scanTicks);
        if (!option.LeftAlone) CHECK(option.StartTick == ready);
        CHECK(option.FinishTick >= ready);
    }
}

// Scanner 4 on 18 November 2026 (00:15Z), the hex 26 scan's scanner, was still being built: the game offers no idle
// scanner next to hex 26, and the job finds the one being built with its time left.
TEST_CASE("TheScannerBeingBuiltNextToTheHexIsFound") {
    auto login = test::Load(test::IdleMiner);
    auto [q, r] = test::Hex(26);
    Object *sector = test::Sector(login.system, q, r);
    int64_t playerId = test::PlayerId(login.player);
    CHECK(test::AvailableScanner(login.system, playerId, sector) == nullptr);
    auto found = scan::ScannerBeingBuilt(login.system, playerId, sector);
    REQUIRE(found);
    auto [building, seconds] = *found;
    CHECK(test::HexOf(login.system, building) == 12);
    CHECK(seconds >= 37000);
    CHECK(seconds <= 38000);
    // The game prices a scan only from an idle scanner; finished, scanner 4 takes 36 h and 40,000 credits for hex 26.
    CHECK(test::UnlockTime(sector, login.system) == 0);
    CHECK(scan::ScanTimeAndCost(login.system, sector, building) == std::make_pair(36 * 3600 * Tps, 40000));
    CHECK_MESSAGE(objects::IsUnderConstruction(building), "the copy alone is finished");
}

TEST_CASE("Scan6CandidatesMatchTheDryRun") {
    auto setup = Prepare(test::Scan6, 7);
    auto plan = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 720 * 60 * Tps, 0,
                     std::string("gas_lv1"), std::nullopt, std::nullopt);
    CHECK(plan.Counter == 481764769);
    CHECK(plan.RollTicks.size() == 27);
    std::map<int, std::string> byRolls;
    for (const auto &option : plan.Options) {
        REQUIRE(byRolls.count(option.Rolls) == 0);
        byRolls[option.Rolls] = option.Result;
    }
    CHECK(byRolls.at(0) == "SL1_2, no planet; first asteroid 1915 at 70 degrees");
    CHECK(byRolls.at(1) == "SL1_0, gas_lv1; gas_lv1 435 at 81 degrees; first asteroid 2727 at 116 degrees");
    CHECK(byRolls.at(2) == "SL1_0, gas_lv1; gas_lv1 980 at -59 degrees; first asteroid 2844 at -62 degrees");
    CHECK(std::regex_match(
        byRolls.at(3),
        std::regex(
            R"(^SL1_1, no planet, 1 Cerberus base; Cerberus base 1253 at -?\d+ degrees; first asteroid 1863 at 11 degrees$)")));
    CHECK(byRolls.at(9) == "SL1_0, gas_lv1; gas_lv1 325 at -89 degrees; first asteroid 2069 at 116 degrees");
    CHECK(byRolls.at(17) == "SL1_0, gas_lv1; gas_lv1 444 at -151 degrees; first asteroid 2023 at -148 degrees");
    CHECK(byRolls.at(23) == "SL1_0, gas_lv1; gas_lv1 282 at 69 degrees; first asteroid 2505 at 150 degrees");
}

// Level 1's rows: SL1_0 the gas planet, SL1_1 a Cerberus base, SL1_2 empty.
TEST_CASE("WantEmptyHoldsOnlyTheSectorWithNoPlanetBaseOrAnomaly") {
    auto setup = Prepare(test::Scan6, 7);
    auto plan = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 720 * 60 * Tps, 0,
                     std::string(scan::EmptySector), std::nullopt, std::nullopt);
    CHECK(std::any_of(plan.Options.begin(), plan.Options.end(),
                      [](const auto &o) { return StartsWith(o.Result, "SL1_0,"); }));
    CHECK(std::any_of(plan.Options.begin(), plan.Options.end(),
                      [](const auto &o) { return StartsWith(o.Result, "SL1_1,"); }));
    for (const auto &option : plan.Options) CHECK(StartsWith(option.Result, "SL1_2, no planet;") == option.HasWanted);
    REQUIRE(plan.Chosen);
    CHECK(StartsWith(plan.Chosen->Result, "SL1_2, no planet;"));
}

// A base row has no planet: aimed at the hex's own centre, the distance is the Cerberus base's, read here from the
// game's objects rather than through home_star, and the plan line says where the base sits.
TEST_CASE("BaseIsAimedAtAndDescribedWhenTheHexHasNoPlanet") {
    auto setup = Prepare(test::Scan6, 7);
    auto [q, r] = test::Hex(7);
    auto centre = test::Centre(setup.login.system, test::Sector(setup.login.system, q, r));
    auto plan = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 720 * 60 * Tps, 0, std::nullopt,
                     centre, std::nullopt);
    auto withBase = std::find_if(plan.Options.begin(), plan.Options.end(), [](const auto &o) { return o.Rolls == 3; });
    REQUIRE(withBase != plan.Options.end());
    CHECK(StartsWith(withBase->Result, "SL1_1, no planet, 1 Cerberus base; Cerberus base "));
    game::Handle copy = Revealed(setup.login.system, setup.scanner, q, r, 3);
    game::Refs stations;
    for (Object *item : test::StaticObjects(copy.Get())) {
        if (game::IsA(item, LogicCerberusStation)) stations.push_back(item);
    }
    REQUIRE(stations.size() == 1);
    auto position = objects::Position(stations[0]);
    double dx = position.x - centre.x, dy = position.y - centre.y;
    double expected = std::sqrt(dx * dx + dy * dy);
    REQUIRE(withBase->Distance);
    // As xUnit's Assert.Equal with a precision of 3: both rounded to 3 decimals, half to even.
    CHECK(std::nearbyint(*withBase->Distance * 1000) == std::nearbyint(expected * 1000));
    CHECK(withBase->Result.find("; Cerberus base " + pilot::dotnet::Whole(expected) + " at ") != std::string::npos);
    for (const auto &option : plan.Options) {
        if (StartsWith(option.Result, "SL1_2,")) CHECK(!option.Distance);
    }
}

TEST_CASE("CounterValuesBetweenRollsThreeSecondsApartAreOutOfReach") {
    auto setup = Prepare(test::Scan6, 7);
    auto plan = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 720 * 60 * Tps, 0, std::nullopt,
                     std::nullopt, std::nullopt);
    std::set<int> reached;
    for (const auto &option : plan.Options) reached.insert(option.Rolls);
    for (int narrow : {5, 12, 19, 25}) CHECK(reached.count(narrow) == 0);
    // Every option finishes with MarginTicks clear of the rolls on both sides.
    for (const auto &option : plan.Options) {
        if (option.Rolls > 0) {
            CHECK_MESSAGE(option.FinishTick - plan.RollTicks[option.Rolls - 1] >= scan::MarginTicks(),
                          "finish " << option.Rolls << " too close to the roll before");
        }
        if (option.Rolls < (int)plan.RollTicks.size()) {
            CHECK_MESSAGE(plan.RollTicks[option.Rolls] - option.FinishTick >= scan::MarginTicks(),
                          "finish " << option.Rolls << " too close to the roll after");
        }
    }
}

TEST_CASE("WantedPlanetAimedAtTheDesertPlanetChoosesTheNearestGasFinish") {
    auto setup = Prepare(test::Scan6, 7);
    auto desert = home_star::PlanetPosition(setup.login.system, "desert_lv1");
    auto plan = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 720 * 60 * Tps, 0,
                     std::string("gas_lv1"), desert, std::nullopt);
    REQUIRE(plan.Chosen);
    CHECK(plan.Chosen->Rolls == 2);
    REQUIRE(plan.Chosen->Distance);
    CHECK(std::nearbyint(*plan.Chosen->Distance) == 5612);
}

TEST_CASE("AskedCounterChoosesThatFinish") {
    auto setup = Prepare(test::Scan6, 7);
    auto plan = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 300 * 60 * Tps, 0,
                     std::string("gas_lv1"), std::nullopt, 481764778);
    REQUIRE(plan.Chosen);
    CHECK(plan.Chosen->Rolls == 9);
    CHECK(plan.Chosen->Result == "SL1_0, gas_lv1; gas_lv1 325 at -89 degrees; first asteroid 2069 at 116 degrees");
    // Finished in the middle of counter 9's window, between roll 9 and roll 10 less MarginTicks either side, so a roll
    // a little early or late leaves the result alone; started after roll 9 has come, so no roll the result needs falls
    // during the one minute scan.
    int earliest = plan.RollTicks[8] + scan::MarginTicks();
    int latest = plan.RollTicks[9] - scan::MarginTicks();
    CHECK(plan.Chosen->FinishTick == earliest + (latest - earliest) / 2);
    CHECK(plan.Chosen->StartTick == plan.Chosen->FinishTick - setup.scanTicks);
    CHECK_MESSAGE(plan.Chosen->StartTick.value_or(-1) >= earliest, "started once roll 9 has come");
}

TEST_CASE("ShortScansStartAfterTheLastRollTheirResultNeedsWhenTheWindowAllows") {
    auto setup = Prepare(test::Scan6, 7);
    int waitTicks = 720 * 60 * Tps;
    auto plan = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, waitTicks, 0, std::nullopt,
                     std::nullopt, std::nullopt);
    int checkedOptions = 0;
    for (const auto &option : plan.Options) {
        if (!option.LeftAlone || option.Rolls <= 0) continue;
        int lastRoll = plan.RollTicks[option.Rolls - 1];
        int latest =
            option.Rolls < (int)plan.RollTicks.size() ? plan.RollTicks[option.Rolls] - scan::MarginTicks() : INT32_MAX;
        if ((int64_t)lastRoll + scan::MarginTicks() + setup.scanTicks <=
            std::min<int64_t>(latest, (int64_t)waitTicks + setup.scanTicks)) {
            CHECK_MESSAGE(option.StartTick.value_or(-1) >= lastRoll + scan::MarginTicks(),
                          "the finish after " << option.Rolls << " rolls starts before its last roll has come");
            checkedOptions++;
        }
    }
    CHECK(checkedOptions > 10);
}

TEST_CASE("AskedCounterBeyondTheWindowChoosesNothing") {
    auto setup = Prepare(test::Scan6, 7);
    auto plan = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 300 * 60 * Tps, 0, std::nullopt,
                     std::nullopt, 481764800);
    CHECK(!plan.Options.empty());
    CHECK(!plan.Chosen);
}

TEST_CASE("WantedPlanetNoFinishGivesChoosesNothingBeforeTheStart") {
    auto setup = Prepare(test::Scan6, 7);
    auto plan = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 60 * 60 * Tps, 0,
                     std::string("ice_variation1"), std::nullopt, std::nullopt);
    CHECK(!plan.Options.empty());
    for (const auto &option : plan.Options) CHECK(!option.HasWanted);
    CHECK(!plan.Chosen);
}

TEST_CASE("PlanningLeavesTheLiveStarAlone") {
    auto setup = Prepare(test::Scan6, 7);
    Object *system = setup.login.system;
    int counter = home_star::Counter(system);
    int subtick = test::CurrentSubtick(system);
    Plan(system, setup.scanner, 7, false, setup.scanTicks, 120 * 60 * Tps, 0, std::string("gas_lv1"), std::nullopt,
         std::nullopt);
    CHECK(home_star::Counter(system) == counter);
    CHECK(test::CurrentSubtick(system) == subtick);
    auto [q, r] = test::Hex(7);
    CHECK_MESSAGE(test::SectorDataIndex(test::Sector(system, q, r)) < 0, "hex 7 is still unexplored");
}

TEST_CASE("PlanningTwiceGivesTheSamePlan") {
    auto setup = Prepare(test::Scan6, 7);
    auto first = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 240 * 60 * Tps, 0,
                      std::string("gas_lv1"), std::nullopt, std::nullopt);
    auto second = Plan(setup.login.system, setup.scanner, 7, false, setup.scanTicks, 240 * 60 * Tps, 0,
                       std::string("gas_lv1"), std::nullopt, std::nullopt);
    CHECK(first.RollTicks == second.RollTicks);
    CHECK(first.Options == second.Options);
}

// A day's scan already running, with no plan kept (the job began after the start) and 100 crystals to spend: it keeps
// what the scan becomes if left alone, though the aim (where a sped-up finish puts the Blue Star anomaly) is nearer.
TEST_CASE("StartedScanWithNoPlanKeptKeepsItsOwnFinishForNothing") {
    auto setup = Prepare(test::Scan5, 4);
    auto [q, r] = test::Hex(4);
    auto running = StartOnCopy(setup, 4);
    Object *copy = running.copy.Get();

    auto unaimed = Plan(copy, running.scanner, 4, true, running.remaining, 0, scan::RescueCrystals, std::nullopt,
                        std::nullopt, std::nullopt);
    auto paid = std::find_if(unaimed.Options.begin(), unaimed.Options.end(),
                             [](const auto &o) { return !o.LeftAlone && o.Crystals > 0; });
    REQUIRE(paid != unaimed.Options.end());
    game::Handle revealed = Revealed(copy, running.scanner, q, r, paid->Rolls);
    auto aim = home_star::AnomalyIn(revealed.Get(), q, r);
    REQUIRE(aim);

    auto plan = Plan(copy, running.scanner, 4, true, running.remaining, 0, scan::RescueCrystals, std::nullopt, aim,
                     std::nullopt);
    CHECK(std::any_of(plan.Options.begin(), plan.Options.end(),
                      [&](const auto &o) { return o.Rolls == paid->Rolls && o.Distance && *o.Distance < 1; }));
    REQUIRE(plan.Chosen);
    CHECK(plan.Chosen->LeftAlone);
    CHECK(plan.Chosen->Crystals == 0);
    REQUIRE(plan.Chosen->Distance);
    CHECK(*plan.Chosen->Distance > scan::DistanceTolerance);
}

TEST_CASE("AStartedOneMinuteScanCanFinishAnyMomentForNothing") {
    auto setup = Prepare(test::Scan6, 7);
    auto running = StartOnCopy(setup, 7);
    auto plan = Plan(running.copy.Get(), running.scanner, 7, true, running.remaining, 0, 0, std::nullopt, std::nullopt,
                     std::nullopt);
    REQUIRE(!plan.Options.empty());
    for (const auto &option : plan.Options) {
        CHECK(!option.StartTick);
        CHECK(option.Crystals == 0);
    }
    CHECK(test::UnlockTime(setup.sector, setup.login.system) == setup.scanTicks / Tps);
}
