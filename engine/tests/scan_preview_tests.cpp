// The next scan of the scan plan (scan_preview.cpp), on Argus as recorded on 17 November 2026 at 18:35 NZ: scans 5 and 6
// done, and scan 7's scan of hex 12 under way, so the next is scan 8, the Cerberus base in hex 26 with scanner 4 built
// in hex 12 first (~/hades-captures/argus-plan/schedule.md) (tooling/watcher-tests/ScanPreviewTests.cs).
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "home_star.hpp"
#include "scan_preview.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>

using namespace hades;
using watcher::service::Json;
namespace home_star = hades::watcher::home_star;
namespace scan_preview = hades::watcher::scan_preview;
namespace utc = hades::watcher::utc;

namespace {

// The plan's first five scans, as schedule.json holds them.
const char *const Schedule = R"([["A", 4, 3, 3], ["P", 7, 1, null], ["E", 12, 3, null], ["B", 26, 4, 12], ["P", 8, 1, null]])";

Json Preview(const test::Login &login, const std::string &schedule,
             const std::optional<scan_preview::Planned> &planned = std::nullopt) {
    auto folder = std::filesystem::temp_directory_path() / ("plan-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "schedule.json") << schedule;
    return scan_preview::Next(login.system, login.player, folder.string(), planned);
}

std::vector<std::string> Names(const Json &rows, const char *field = nullptr) {
    std::vector<std::string> names;
    for (const Json &row : rows) names.push_back(field ? row.at(field).get<std::string>() : row.get<std::string>());
    return names;
}

}  // namespace

TEST_CASE("TheNextScanSkipsExploredHexesAndTheOneBeingScanned") {
    Json next = Preview(test::Load(test::DroneEvening), Schedule);
    CHECK(next.at("scan") == 8);
    CHECK(next.at("hex") == 26);
    CHECK(next.at("type") == "base");
}

TEST_CASE("ItNamesWhatTheScanCanRevealAndTheScannerToBuildFirst") {
    Json next = Preview(test::Load(test::DroneEvening), Schedule);
    // Level 1's planet row went to hex 7; its base and empty rows are left, and hex 12's scan has not taken one yet.
    CHECK(Names(next.at("rows"), "name") == std::vector<std::string>{"SL1_1"});
    CHECK(Names(next.at("others")) == std::vector<std::string>{"SL1_2"});
    CHECK(next.at("rows")[0].at("bases") == 1);
    const Json &scanner = next.at("scanner");
    CHECK(scanner.at("level") == 4);
    CHECK(scanner.at("hex") == 12);
    CHECK(scanner.at("state") == "build");
    CHECK(scanner.at("cost") == 40000);
    CHECK(next.at("scanCost") == 40000);
    CHECK(next.at("scanSeconds") == 36 * 3600);
}

TEST_CASE("PlanetUpgradesRaiseTheCapToTheLargestPayment") {
    Json next = Preview(test::Load(test::DroneEvening), Schedule);
    int cap = next.at("creditCap"), needed = next.at("storageNeeded");
    CHECK(needed == 40000);
    int added = 0;
    for (const Json &upgrade : next.at("upgrades")) added += upgrade.at("storage").get<int>();
    int remaining = next.at("shortAfterUpgrades");
    CHECK(remaining == std::max(0, needed - cap - added));
    CHECK_MESSAGE((cap >= needed || added > 0 || remaining > 0), "a cap below the payment needs upgrades or says what is short");
}

TEST_CASE("TheLayoutIsTheGamesRevealAtTheCounterNow") {
    auto login = test::Load(test::DroneEvening);
    Json layout = Preview(login, Schedule).at("layout");
    CHECK(layout.at("counter") == home_star::Counter(login.system));
    // Whichever level 1 row the counter draws, it has asteroid fields and a Cerberus group, all inside hex 26.
    CHECK(!layout.at("asteroids").empty());
    CHECK(!layout.at("ships").empty());
    for (const char *kind : {"asteroids", "ships", "bases"}) {
        for (const Json &item : layout.at(kind)) {
            CHECK(watcher::objects::HexAt(login.system, {item.at("x").get<int>(), item.at("y").get<int>()}) == 26);
        }
    }
    // The live star is untouched: the copy took the roll.
    auto cell = *home_star::Cell(26);
    CHECK(test::SectorDataIndex(test::Sector(login.system, cell.first, cell.second)) == -1);
    CHECK(layout.at("counter") == home_star::Counter(login.system));
}

// With the scan job's plan for the hex, the layout is the plan's: scan 8's, queued on 18 November 2026 for counter
// 481765119, the Cerberus base 124 from hex 26's centre (the dry run's "Cerberus base 124 at -157 degrees").
TEST_CASE("ThePlannedScanIsShownAsThePlanRevealsIt") {
    auto login = test::Load(test::IdleMiner);
    utc::Time finish = *utc::ParseIso("2026-11-20T03:11:57Z");
    Json next = Preview(login, Schedule, scan_preview::Planned{26, 481765119, finish, false});
    const Json &layout = next.at("layout");
    CHECK(layout.at("counter") == 481765119);
    CHECK(layout.at("planned") == true);
    CHECK(next.at("planned").at("counter") == 481765119);
    CHECK(next.at("planned").at("finish") == utc::UnixMilliseconds(finish));
    auto cell = *home_star::Cell(26);
    auto centre = test::Centre(login.system, test::Sector(login.system, cell.first, cell.second));
    REQUIRE(layout.at("bases").size() == 1);
    const Json &station = layout.at("bases")[0];
    double distance = std::sqrt(std::pow(station.at("x").get<int>() - centre.x, 2) + std::pow(station.at("y").get<int>() - centre.y, 2));
    CHECK(std::nearbyint(distance) == 124);
    CHECK_MESSAGE(home_star::Counter(login.system) < 481765119, "the live star keeps its counter");
}

TEST_CASE("NoPlanOrNothingLeftGivesNoPreview") {
    auto login = test::Load(test::DroneEvening);
    CHECK(scan_preview::Next(login.system, login.player, std::nullopt).is_null());
    CHECK(Preview(login, R"([["P", 7, 1, null]])").is_null());
}
