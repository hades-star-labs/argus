// The scan job's mining (mining::MiningDuty, --mining yes) and the plan's forecast of it (scan::ForecastRolls), over a
// scan's 36 hours from a login with the Miner idle and the star almost mined out.
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "log.hpp"
#include "mining.hpp"
#include "scan_plan.hpp"

#include <filesystem>
#include <iostream>
#include <random>

using namespace hades;
namespace objects = hades::pilot::objects;
namespace mining = hades::pilot::mining;
namespace home_star = hades::pilot::home_star;
namespace scan = hades::pilot::scan;
namespace utc = hades::pilot::utc;

namespace {

constexpr int Tps = test::TicksPerSecond;
constexpr int ScanTicks = 36 * 3600 * Tps;
// How long after it is sent a command runs, at the most the scan job allows the server (MarginTicks, 10 s).
constexpr int ServerDelayTicks = 10 * Tps;

const game::ClassName LogicMiningComponent{"Logic", "Logic", "LogicMiningComponent"};
const game::MethodName GetIsMining{LogicMiningComponent, "get_IsMining", 0};
const game::FieldName CarriedHydrogenFP3{LogicMiningComponent, "CarriedHydrogenFP3"};
const game::ClassName LogicSpaceBuilding{"Logic", "Logic", "LogicSpaceBuilding"};
const game::ClassName LogicAsteroidField{"Logic", "Logic", "LogicAsteroidField"};
const game::ClassName SetMinerProgram{"Logic", "Logic", "LogicCommandSetMinerProgram"};

std::string TempFolder() {
    auto folder = std::filesystem::temp_directory_path() / ("mining-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder);
    return folder.string();
}

// Ticks the star, stepping the duty once a second with the seconds from `offset`; stops early once `until` says so.
void Run(game::Object *system, game::Object *player, mining::MiningDuty &duty, int ticks, int offset = 0,
         const std::function<bool()> &until = nullptr) {
    for (int tick = 1; tick <= ticks && !(until && until()); tick++) {
        test::Tick(system, 1);
        if (tick % Tps == 0) duty.Step(system, player, utc::Seconds(offset + tick / Tps));
    }
}

// The star played on with the duty sending its commands to it, after its own pauses, each run ServerDelayTicks after it
// is sent, as the server would schedule it at the latest; the tick of each roll.
std::vector<int> Live(const test::Login &login, int ticks, bool more = true) {
    mining::MiningDuty duty(test::ServerSender(login.system, login.player, ServerDelayTicks), TempFolder());
    duty.SetMore(more);
    std::vector<int> rolls;
    for (int tick = 1; tick <= ticks; tick++) {
        int before = home_star::Counter(login.system);
        test::Tick(login.system, 1);
        for (int roll = before; roll < home_star::Counter(login.system); roll++) rolls.push_back(tick);
        if (tick % Tps == 0) duty.Step(login.system, login.player, utc::Seconds(tick / Tps));
    }
    return rolls;
}

game::Object *Miner(const test::Login &login) {
    for (game::Object *ship : test::Ships(login.system)) {
        if (objects::Owner(ship) == test::PlayerId(login.player) && test::Component(ship, LogicMiningComponent))
            return ship;
    }
    FAIL("no Miner");
    return nullptr;
}

// The login with the Miner given a program for the rolls and played on until it is mining with hydrogen aboard.
test::Login Busy() {
    auto login = test::Load(test::IdleMiner);
    auto send = test::Sender(login.system, login.player);
    for (const auto &[ship, sectors] : mining::PlanMining(login.system, login.player, true, true)) {
        game::Handle command(test::NewMinerProgram(ship, sectors));
        REQUIRE(send(command.Get()));
    }
    game::Object *component = test::Component(Miner(login), LogicMiningComponent);
    auto busy = [&] {
        return game::Run<bool>(GetIsMining, component) &&
               CarriedHydrogenFP3.Read<int>(component) >= 5 * objects::FuelFPUnit();
    };
    for (int tick = 0; tick < 3600 * Tps && !busy(); tick++) test::Tick(login.system, 1);
    REQUIRE_MESSAGE(game::Run<bool>(GetIsMining, component), "the Miner is mining");
    return login;
}

int CountOf(const std::vector<game::Handle> &sent, const game::ClassName &type) {
    int count = 0;
    for (const auto &command : sent) count += game::IsA(command.Get(), type) ? 1 : 0;
    return count;
}

}  // namespace

TEST_CASE("TheForecastRollsWhenTheDutySendingToTheStarDoes") {
    auto login = test::Load(test::IdleMiner);
    auto forecast = scan::ForecastRolls(login.system, ScanTicks, login.player);
    CHECK(forecast == Live(login, ScanTicks));
}

// Stopped, the Miner flies to one of the account's own buildings, not a planet, and stays there idle for a day.
TEST_CASE("AStoppedMinerStaysIdleAtOneOfTheAccountsBuildings") {
    auto login = Busy();
    game::Object *miner = Miner(login);
    mining::MiningDuty duty(test::Sender(login.system, login.player), TempFolder());
    duty.SetMore(false);
    auto stopped = [&](const std::string &when) {
        CHECK_MESSAGE(!mining::MinerBusy(miner), "the Miner is idle " << when);
        game::Object *at = test::StaticObject(login.system, objects::DockedObjectId(miner));
        CHECK_MESSAGE((at && game::IsA(at, LogicSpaceBuilding) && objects::Owner(at) == test::PlayerId(login.player)),
                      "the Miner is at one of the account's buildings " << when << ", not "
                                                                        << (at ? test::TypeName(at) : "nothing"));
    };
    Run(login.system, login.player, duty, 10 * 60 * Tps);
    stopped("after 10 minutes");
    Run(login.system, login.player, duty, 24 * 3600 * Tps - 10 * 60 * Tps, 10 * 60);
    stopped("after a day");
}

// A new login builds a new duty, which orders nothing until the login's first plan sets More: a Miner the plan had
// stopped is not set to work again in the meantime, and a Miner at work is not stopped.
TEST_CASE("ANewDutyOrdersNothingUntilAPlanSaysWhetherTheMinerWorks") {
    auto idle = test::Load(test::IdleMiner);
    std::vector<game::Handle> sent;
    mining::MiningDuty duty(test::Sender(idle.system, idle.player, &sent), TempFolder());
    Run(idle.system, idle.player, duty, 10 * 60 * Tps);
    CHECK(sent.empty());
    CHECK(!mining::MinerBusy(Miner(idle)));
    duty.SetMore(true);
    Run(idle.system, idle.player, duty, 10 * 60 * Tps, 600, [&] { return CountOf(sent, SetMinerProgram) > 0; });
    CHECK(CountOf(sent, SetMinerProgram) > 0);

    auto busy = Busy();
    std::vector<game::Handle> busySent;
    mining::MiningDuty unsteered(test::Sender(busy.system, busy.player, &busySent), TempFolder());
    Run(busy.system, busy.player, unsteered, 5 * 60 * Tps);
    CHECK(busySent.empty());
}

TEST_CASE("TheForecastWithTheMinerStoppedRollsWhenTheDutyStoppingItDoes") {
    auto login = Busy();
    auto forecast = scan::ForecastRolls(login.system, ScanTicks, login.player, std::nullopt, false);
    CHECK(forecast == Live(login, ScanTicks, false));
}

// Stopping the Miner takes away the rolls more mining would bring: no more than leaving it to finish its program, and
// fewer than keeping it at work.
TEST_CASE("AStoppedMinerRollsNoMoreThanOneLeftToItsProgram") {
    auto login = Busy();
    size_t stopped = scan::ForecastRolls(login.system, ScanTicks, login.player, std::nullopt, false).size();
    size_t program = scan::ForecastRolls(login.system, ScanTicks).size();
    size_t kept = scan::ForecastRolls(login.system, ScanTicks, login.player).size();
    std::cout << "36 h: " << stopped << " rolls stopped, " << program << " left to its program, " << kept
              << " kept at work" << std::endl;
    CHECK_MESSAGE((stopped <= program && stopped < kept),
                  stopped << " stopped, " << program << " left to its program, " << kept << " kept at work");
}

TEST_CASE("KeepingTheMinerAtWorkKeepsTheRegrowthRollsComing") {
    auto login = test::Load(test::IdleMiner);
    size_t without = scan::ForecastRolls(login.system, ScanTicks).size();
    size_t with = scan::ForecastRolls(login.system, ScanTicks, login.player).size();
    std::cout << "36 h: " << with << " rolls with the Miner at work, " << without << " without" << std::endl;
    CHECK_MESSAGE(with > without, with << " rolls with the Miner at work, " << without << " without");
}

// A full hydrogen storage stops the mining job's Miner, but not a scan's: the scan needs the rolls, and the hydrogen
// over the cap is lost.
TEST_CASE("AScanKeepsMiningWithTheHydrogenStorageFull") {
    auto login = test::Load(test::IdleMiner);
    test::SetHydrogen(login.player, test::MaxHydrogen(login.player));
    CHECK(mining::PlanMining(login.system, login.player).empty());
    CHECK(!mining::PlanMining(login.system, login.player, true).empty());
    size_t without = scan::ForecastRolls(login.system, ScanTicks).size();
    size_t with = scan::ForecastRolls(login.system, ScanTicks, login.player).size();
    CHECK_MESSAGE(with > without, with << " rolls with the Miner at work on a full storage, " << without << " without");
}

TEST_CASE("TheForecastChangesNothingButItsCopyAndLogsNothing") {
    auto login = test::Load(test::IdleMiner);
    auto miners = [&] {
        std::string text;
        for (game::Object *ship : test::Ships(login.system)) {
            if (!test::Component(ship, LogicMiningComponent)) continue;
            if (!text.empty()) text += "; ";
            text += mining::DescribeMiner(login.system, ship) + " [";
            bool first = true;
            for (game::Object *module : objects::SlotModules(ship)) {
                text += (first ? "" : ", ") + test::ModuleName(module);
                first = false;
            }
            text += "]";
        }
        return text;
    };
    auto fields = [&] {
        int count = 0;
        for (game::Object *item : test::StaticObjects(login.system))
            count += game::IsA(item, LogicAsteroidField) ? 1 : 0;
        return count;
    };
    int counter = home_star::Counter(login.system);
    int subtick = test::CurrentSubtick(login.system);
    int fieldCount = fields();
    std::string minersBefore = miners();
    int credits = test::StoredCredits(login.player);
    int64_t hydrogen = objects::StoredHydrogenFP3(login.player);
    int lines = pilot::log::Count();

    scan::ForecastRolls(login.system, 6 * 3600 * Tps, login.player);

    CHECK(home_star::Counter(login.system) == counter);
    CHECK(test::CurrentSubtick(login.system) == subtick);
    CHECK(fields() == fieldCount);
    CHECK(miners() == minersBefore);
    CHECK(test::StoredCredits(login.player) == credits);
    CHECK(objects::StoredHydrogenFP3(login.player) == hydrogen);
    CHECK(pilot::log::Count() == lines);
}

// The game runs a program some ticks after the client sends it, so a check just after the send still finds the Miner
// waiting for orders: it is not given the same program again while it has the time to set off.
TEST_CASE("AMinerJustProgrammedIsNotProgrammedAgainBeforeItCanSetOff") {
    auto idle = test::Load(test::IdleMiner);
    std::vector<game::Handle> sent;
    // Sent but not yet run, as the server's schedule leaves it for a while.
    auto held = [&](game::Object *command) {
        sent.emplace_back(command);
        return true;
    };
    mining::MiningDuty duty(held, TempFolder());
    duty.SetMore(true);
    // One clock: the duty is stepped once a second until the program is sent, then for 50 seconds more.
    int seconds = 0, sentAt = -1;
    for (int tick = 1; tick <= 11 * 60 * Tps; tick++) {
        test::Tick(idle.system, 1);
        if (tick % Tps != 0) continue;
        seconds = tick / Tps;
        duty.Step(idle.system, idle.player, utc::Seconds(seconds));
        if (sentAt < 0 && CountOf(sent, SetMinerProgram) > 0) sentAt = seconds;
        if (sentAt >= 0 && seconds >= sentAt + 50) break;
    }
    REQUIRE(sentAt >= 0);
    CHECK(CountOf(sent, SetMinerProgram) == 1);
}
