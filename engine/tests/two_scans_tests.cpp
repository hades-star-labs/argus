// Two scans at once on Argus's star at the scan 12 dry run: hex 13 scanned by the scanner in hex 12, and hex 18 planned
// for the scanner in hex 1. The game has no limit on scans at once (each scanner checks only that it is idle,
// LogicUnlockYellowStarSectorCommand.IsValidCommandForSolarSystem), gives a hex the lowest level idle scanner next to
// it (GetAvailableScannerToRevealSector), and draws a hex's sector type when its scan finishes, from the types not yet
// used.
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "home_star.hpp"
#include "scan_plan.hpp"

#include <algorithm>

using namespace hades;
namespace scan = hades::pilot::scan;
namespace home_star = hades::pilot::home_star;

namespace {

const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName TicksForScout{LogicSectorScannerComponent, "m_ticksRemainingForScout"};

struct Stars {
    test::Login login;
    game::Handle alone, withHex13;
    game::Object *scanner13;
};

// Both copies of the login played the same 5 s, one with the scan of hex 13 started in it.
Stars MakeStars() {
    auto login = test::Load(test::Scan12DryRun);
    game::Handle alone(home_star::Copy(login.system));
    game::Handle withHex13(home_star::Copy(login.system));
    auto [q, r] = test::Hex(13);
    game::Object *sector = test::Sector(withHex13.Get(), q, r);
    game::Object *scanner = test::AvailableScanner(withHex13.Get(), test::PlayerId(login.player), sector);
    test::SetCredits(login.player, test::UnlockCost(sector, withHex13.Get()) + 10000);
    game::Handle command(test::NewUnlockSector(sector, scanner));
    REQUIRE(test::Sender(withHex13.Get(), login.player)(command.Get()));
    test::Play(withHex13.Get(), 5, [](double) {}, [] { return false; });
    test::Play(alone.Get(), 5, [](double) {}, [] { return false; });
    REQUIRE(home_star::ScannersScanning(withHex13.Get()).size() == 1);
    REQUIRE(home_star::ScannersScanning(alone.Get()).empty());
    return {login, std::move(alone), std::move(withHex13), scanner};
}

}  // namespace

TEST_CASE("AScanOfHex13HoldsBackNoStartInHex18") {
    auto stars = MakeStars();
    game::Object *star = stars.withHex13.Get();
    int64_t player = test::PlayerId(stars.login.player);
    CHECK(test::HexOf(star, stars.scanner13) == 12);

    auto [q18, r18] = test::Hex(18);
    game::Object *hex18 = test::Sector(star, q18, r18);
    CHECK(scan::BusyScannerNextTo(star, player, hex18) == nullptr);
    game::Object *scanner18 = test::AvailableScanner(star, player, hex18);
    CHECK(test::HexOf(star, scanner18) == 1);

    // Hex 11 is next to hex 12, so a scan there would wait for the scanner in hex 12 to be idle.
    auto [q11, r11] = test::Hex(11);
    CHECK(scan::BusyScannerNextTo(star, player, test::Sector(star, q11, r11)) == stars.scanner13);
}

TEST_CASE("APlanForHex18TakesOnlyFinishesBeforeHex13IsRevealed") {
    auto stars = MakeStars();
    game::Object *alone = stars.alone.Get(), *withHex13 = stars.withHex13.Get();
    int64_t player = test::PlayerId(stars.login.player);
    auto [q, r] = test::Hex(18);
    game::Object *hex18 = test::Sector(alone, q, r);
    game::Object *scanner = test::AvailableScanner(alone, player, hex18);
    int scanTicks = test::UnlockTime(hex18, alone) * test::TicksPerSecond;
    int waitTicks = 48 * 3600 * test::TicksPerSecond;
    auto toward = home_star::PlanetPosition(alone, "desert_lv1");

    auto planAlone = scan::PlanScanFinish(alone, scanner, {q, r}, false, scanTicks, waitTicks, 0,
                                          std::string("lava_lv2"), toward, std::nullopt);
    game::Object *scannerWith = test::StaticObject(withHex13, pilot::objects::ObjectId(scanner));
    auto planWith = scan::PlanScanFinish(withHex13, scannerWith, {q, r}, false, scanTicks, waitTicks, 0,
                                         std::string("lava_lv2"), toward, std::nullopt);

    game::Object *scanner13 = test::StaticObject(withHex13, pilot::objects::ObjectId(stars.scanner13));
    int reveal = TicksForScout.Read<int>(test::Component(scanner13, LogicSectorScannerComponent));
    int cut = reveal - scan::MarginTicks();
    CHECK(reveal >= 35 * 3600 * test::TicksPerSecond);
    CHECK(reveal <= 37 * 3600 * test::TicksPerSecond);
    CHECK(std::any_of(planAlone.Options.begin(), planAlone.Options.end(),
                      [&](const auto &option) { return option.FinishTick > cut; }));
    for (const auto &option : planWith.Options) CHECK(option.FinishTick <= cut);
    // Up to hex 13's reveal, the scan there changes nothing the plan for hex 18 sees: every window that closes on a
    // roll before it is the same. The reveal is a roll of its own, so the window it closes ends there.
    int rollsBefore = (int)std::count_if(planAlone.RollTicks.begin(), planAlone.RollTicks.end(),
                                         [&](int tick) { return tick < reveal; });
    REQUIRE((int)planWith.RollTicks.size() >= rollsBefore);
    CHECK(
        std::equal(planAlone.RollTicks.begin(), planAlone.RollTicks.begin() + rollsBefore, planWith.RollTicks.begin()));
    std::vector<scan::ScanOption> before, beforeWith;
    for (const auto &option : planAlone.Options)
        if (option.Rolls < rollsBefore) before.push_back(option);
    for (const auto &option : planWith.Options)
        if (option.Rolls < rollsBefore) beforeWith.push_back(option);
    CHECK(before == beforeWith);
    CHECK(std::any_of(planWith.Options.begin(), planWith.Options.end(),
                      [](const auto &option) { return option.HasWanted; }));
}

// Scan 12's job asked to start hex 13 alongside (--alongside 13), on the dry run's login with hex 13 not yet scanned.
TEST_CASE("Hex13StartsAlongsideOnlyWhenSettledLaterAndPaidFor") {
    auto login = test::Load(test::Scan12DryRun);
    game::Object *star = login.system;
    auto hex13 = test::Hex(13), hex18 = test::Hex(18);
    int hour = 3600 * test::TicksPerSecond;
    const std::string lava = "SL3_0, lava_lv2; lava_lv2 1813 at -25 degrees";
    test::SetCredits(login.player, 41500);
    auto held = [&](const std::optional<std::string> &result, std::optional<int> finish, bool started) {
        return scan::AlongsideStart(star, login.player, hex13, hex18, result, finish, started, 1500).second;
    };
    auto contains = [](const std::optional<std::string> &text, const std::string &part) {
        return text && text->find(part) != std::string::npos;
    };

    auto [scanner, why] = scan::AlongsideStart(star, login.player, hex13, hex18, lava, 34 * hour, false, 1500);
    CHECK(!why);
    REQUIRE(scanner);
    CHECK(test::HexOf(star, scanner) == 12);

    // Hex 18 empty would leave the level's planet for hex 13.
    CHECK(contains(held(std::string("SL3_1, no planet"), 34 * hour, false), "could still become SL3_0"));
    // Hex 13 takes 36 h, so it must start 1 h or more after a finish 35 h away.
    CHECK(contains(held(lava, 35 * hour + 1, false), "would reveal"));
    CHECK(!held(lava, 35 * hour, false));
    CHECK(contains(held(std::nullopt, std::nullopt, false), "no plan"));
    test::SetCredits(login.player, 41499);
    CHECK(contains(held(lava, 34 * hour, false), "credits"));
    // Once this scan has started, its own cost is spent and no longer kept back.
    test::SetCredits(login.player, 40000);
    CHECK(!held(lava, 34 * hour, true));
}
