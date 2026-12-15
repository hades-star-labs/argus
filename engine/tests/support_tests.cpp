// The pieces around the jobs: the plan lines a dry run prints (which scripts match), the background shipment planner,
// the copy of the data tables kept with the recordings, and the game's text for a refusal
// (tooling/watcher-tests/SupportTests.cs).
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "home_star.hpp"
#include "outcomes.hpp"
#include "plan_background.hpp"
#include "program_parts.hpp"
#include "scan_plan.hpp"
#include "shipment_plan.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <regex>
#include <sstream>
#include <thread>

using namespace hades;
namespace fs = std::filesystem;
namespace scan = hades::watcher::scan;
namespace home_star = hades::watcher::home_star;

namespace {

std::string ReadAll(const fs::path &path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

}  // namespace

TEST_CASE("PlanLinesMarkTheChosenFinishAndSayHowItFinishes") {
    auto login = test::Load(test::Scan5);
    test::CapturedLog log;
    auto [q, r] = test::Hex(4);
    test::Object *sector = test::Sector(login.system, q, r);
    test::Object *scanner = test::AvailableScanner(login.system, test::PlayerId(login.player), sector);
    auto toward = home_star::Toward(login.system, q, r, {test::Hex(3), test::Hex(4), test::Hex(5)});
    scan::ScanPlan plan = scan::PlanScanFinish(login.system, scanner, {q, r}, false,
                                               test::UnlockTime(sector, login.system) * test::TicksPerSecond,
                                               30 * 60 * test::TicksPerSecond, 0, std::nullopt, toward, std::nullopt);
    scan::LogPlan(plan, std::string("the middle of hexes 3, 4, 5"));
    auto lines = log.Lines();
    CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string &line) {
        return std::regex_search(line, std::regex(R"(Z plan from counter 481764729: \d+ rolls ahead, the first at \d\d:\d\d:\d\dZ$)"));
    }));
    std::vector<std::string> chosen;
    for (const auto &line : lines) {
        if (std::regex_search(line, std::regex(R"(^\S+ \S+ +\* finish)"))) chosen.push_back(line);
    }
    REQUIRE(chosen.size() == 1);
    CHECK(std::regex_search(chosen[0], std::regex(R"(after 32 rolls: start \d\d:\d\d:\d\dZ, finishes by itself, 425 from the middle of hexes 3, 4, 5: SL0_4, no planet, Blue Star anomaly; Blue Star anomaly 2725 at 88 degrees)")));
}

TEST_CASE("BackgroundPlanGivesTheSamePlanAsPlanningDirectly") {
    auto login = test::Load(test::MineVisit);
    test::CapturedLog log;
    game::Handle directCopy(home_star::Copy(login.system));
    auto direct = watcher::shipment_plan::Plan(directCopy.Get(), test::PlayerId(login.player));
    auto background = watcher::plan_background::PlanInBackground(home_star::Copy(login.system), test::PlayerId(login.player));
    auto started = std::chrono::steady_clock::now();
    while (!background->Completed() && std::chrono::steady_clock::now() - started < std::chrono::minutes(2)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    REQUIRE(background->Completed());
    REQUIRE(background->Now() == watcher::plan_background::Task::State::Done);
    CHECK(direct.FuelFP3 == background->Result.FuelFP3);
    CHECK(direct.Delivered == background->Result.Delivered);
    CHECK(!log.Contains("LOCAL:"));
}

// A plan stopped once its login has ended tries no smaller plan.
TEST_CASE("AStoppedBackgroundPlanEndsCancelledWithoutPlanningFewer") {
    auto login = test::Load(test::MineVisit);
    test::CapturedLog log;
    auto cancel = std::make_shared<std::atomic<int>>(1);
    auto background = watcher::plan_background::PlanInBackground(home_star::Copy(login.system),
                                                                  test::PlayerId(login.player), std::nullopt, cancel);
    auto started = std::chrono::steady_clock::now();
    while (!background->Completed() && std::chrono::steady_clock::now() - started < std::chrono::minutes(1)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(background->Completed());
    CHECK(background->Canceled());
    CHECK(!log.Contains("LOCAL:"));
}

TEST_CASE("TablesAreKeptOnceUnderTheirChecksum") {
    test::Load(test::Scan6);
    fs::path root = fs::temp_directory_path() / ("watcher-tests-tables-" + std::to_string(std::random_device{}()));
    fs::path state = root / "state", recordings = root / "recordings";
    fs::create_directories(state / "csv");
    std::ofstream(state / "csv" / "globals.csv") << "Name,Value\n";
    std::string folder = watcher::program::parts::KeepTables(state.string(), recordings.string());
    CHECK(std::regex_match(folder, std::regex("^tables/[0-9a-f]{32}$")));
    fs::path kept = recordings / folder / "csv" / "globals.csv";
    CHECK(fs::exists(kept));
    std::ofstream(state / "csv" / "globals.csv", std::ios::trunc) << "changed\n";
    CHECK(watcher::program::parts::KeepTables(state.string(), recordings.string()) == folder);
    CHECK(ReadAll(kept) == "Name,Value\n");
    CHECK(!fs::exists(recordings / folder / "csv.partial"));
    fs::remove_all(root);
}

TEST_CASE("RefusalsReadInTheGamesWordsWithTheirId") {
    test::Load(test::Scan6);
    CHECK(watcher::outcomes::Text("TID_CMD_FAILED_SS") == "Star System Command Failed (TID_CMD_FAILED_SS)");
    CHECK(watcher::outcomes::Text("TID_NOT_A_REAL_ID") == "TID_NOT_A_REAL_ID");
}
