// A day's scan started and then left offline: the server does not run the home star while nobody is logged in, and at
// the next login the client plays the gap with the game's catch-up (LogicSolarSystem.FastForwardSystem), in which a
// running scan counts down and, once its time is up, reveals the hex at whatever counter that step has
// (LogicSectorScannerComponent.FastForwardTime). These tests play that on Argus's star from the scan 7 dry run, with
// the game's own logic and the scan job's own planner (scan::PlanScanFinish), as the job would after logging in late.
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "scan_plan.hpp"
#include "utc.hpp"

#include <algorithm>
#include <iostream>

using namespace hades;
namespace scan = hades::pilot::scan;
namespace home_star = hades::pilot::home_star;
namespace utc = hades::pilot::utc;

namespace {

constexpr int Tps = test::TicksPerSecond;
const utc::Time DryRunLogout = *utc::ParseIso("2026-11-15T20:23:17Z");
// 18:00 NZ on 16 November 2026, when the computer is back on power.
const utc::Time FirstLogin = *utc::ParseIso("2026-11-16T05:00:00Z");
constexpr double BeforeStart = 10;
constexpr double StayAfterStart = 30;

const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName TicksForScout{LogicSectorScannerComponent, "m_ticksRemainingForScout"};

int Remaining(game::Object *scanner) {
    return TicksForScout.Read<int>(test::Component(scanner, LogicSectorScannerComponent));
}

// As C#'s ToString("ddd HH:mm:ss") of the time 13 hours on.
std::string Nz(utc::Time time) {
    std::time_t seconds =
        std::chrono::duration_cast<std::chrono::seconds>((time + utc::Minutes(13 * 60)).time_since_epoch()).count();
    std::tm parts{};
    gmtime_r(&seconds, &parts);
    char text[32];
    std::strftime(text, sizeof text, "%a %H:%M:%S", &parts);
    return std::string(text) + " NZ";
}

struct Started {
    test::Login login;
    game::Handle star;
    game::Object *scanner;
    utc::Time logout;
};

// The dry run's star at its logout, offline to the 18:00 login, the scan of hex 12 started, 30 s logged in, logged
// out. Returns the star at that logout, its scanner, and the time of the logout.
Started StartedThenOffline() {
    auto login = test::Load(test::Scan7DryRun);
    auto [q, r] = test::Hex(12);
    game::Handle star(home_star::Copy(login.system));
    test::Tick(star.Get(), 8 * Tps);
    test::FastForward(star.Get(),
                      (int)std::chrono::duration_cast<std::chrono::seconds>(FirstLogin - DryRunLogout).count());
    std::cout << "login " << Nz(FirstLogin) << ": counter " << home_star::Counter(star.Get()) << " after the catch-up"
              << std::endl;
    test::Play(star.Get(), BeforeStart, [](double) {}, [] { return false; });

    game::Object *sector = test::Sector(star.Get(), q, r);
    game::Object *scanner = test::AvailableScanner(star.Get(), test::PlayerId(login.player), sector);
    int cost = test::UnlockCost(sector, star.Get());
    // Argus had 7,090 credits at the dry run; the scenario assumes it has the scan's cost by then.
    test::AddCredits(login.player, std::max(0, cost - test::StoredCredits(login.player)), 0);
    game::Handle command(test::NewUnlockSector(sector, scanner));
    REQUIRE(test::Sender(star.Get(), login.player)(command.Get()));
    test::Play(star.Get(), 5, [](double) {}, [&] { return !home_star::ScannersScanning(star.Get()).empty(); });
    REQUIRE(home_star::ScannersScanning(star.Get()).size() == 1);
    test::Play(star.Get(), StayAfterStart, [](double) {}, [] { return false; });
    utc::Time logout = FirstLogin + utc::Seconds(BeforeStart + StayAfterStart);
    int left = Remaining(scanner);
    std::cout << "scan of hex 12 started for " << cost << " credits; logged out " << Nz(logout) << " with "
              << left / Tps << " s to go, finishing by itself " << Nz(logout + utc::Seconds(left / (double)Tps))
              << std::endl;
    return {login, std::move(star), scanner, logout};
}

struct Late {
    Started started;
    utc::Time lateLogin;
    scan::ScanPlan plan;
};

// The star at a login `hoursBefore` the scan's own finish, after the offline gap since the start, and the job's plan
// there.
Late LateLogin(int hoursBefore, const std::optional<std::string> &keepResult = std::nullopt) {
    Started started = StartedThenOffline();
    game::Object *star = started.star.Get();
    auto [q, r] = test::Hex(12);
    int gap = Remaining(started.scanner) / Tps - hoursBefore * 3600;
    test::FastForward(star, gap);
    utc::Time lateLogin = started.logout + utc::Seconds(gap);

    // The catch-up left the scan running, with the time it had less the gap.
    CHECK(test::SectorDataIndex(test::Sector(star, q, r)) == -1);
    int remaining = Remaining(started.scanner);
    CHECK(remaining >= hoursBefore * 3600 * Tps - Tps);
    CHECK(remaining <= hoursBefore * 3600 * Tps + Tps);

    scan::ScanPlan plan =
        scan::PlanScanFinish(star, started.scanner, {q, r}, true, remaining, 0, scan::RescueCrystals,
                             std::string(scan::EmptySector), std::nullopt, std::nullopt, std::nullopt, keepResult);
    std::cout << "late login " << Nz(lateLogin) << ", " << hoursBefore << " h before the finish: counter "
              << plan.Counter << ", " << plan.Options.size() << " windows within " << scan::RescueCrystals
              << " crystals" << std::endl;
    auto options = plan.Options;
    std::stable_sort(options.begin(), options.end(),
                     [](const auto &a, const auto &b) { return a.FinishTick > b.FinishTick; });
    for (const auto &option : options) {
        std::cout << "  " << (plan.Chosen == option ? "*" : " ") << " finish "
                  << Nz(lateLogin + utc::Seconds(option.FinishTick / (double)Tps)) << ", counter "
                  << plan.Counter + option.Rolls << ", " << option.Crystals << " crystals"
                  << (option.LeftAlone ? ", by itself" : "") << ": " << option.Result << std::endl;
    }
    return {std::move(started), lateLogin, plan};
}

// Plays the star to the chosen finish, speeds the scan up there unless it finishes by itself, and returns the reveal.
std::string CarryOut(const test::Login &login, game::Object *star, game::Object *scanner,
                     const scan::ScanOption &chosen) {
    auto [q, r] = test::Hex(12);
    int finish = test::CurrentSubtick(star) + chosen.FinishTick;
    test::Play(
        star, chosen.FinishTick / (double)Tps + 1, [](double) {}, [&] { return test::CurrentSubtick(star) >= finish; });
    if (!chosen.LeftAlone) {
        CHECK(test::SpeedUpCost(scanner) == chosen.Crystals);
        game::Handle command(test::NewSpeedUpUnlock(scanner));
        CHECK(test::Sender(star, login.player)(command.Get()));
    }
    test::Play(star, 30, [](double) {}, [&] { return test::SectorDataIndex(test::Sector(star, q, r)) >= 0; });
    std::string revealed = home_star::Revealed(star, q, r);
    std::cout << "  revealed: " << revealed << std::endl;
    return revealed;
}

void LateLoginCase(int hoursBefore, bool emptyInReach) {
    Late late = LateLogin(hoursBefore);
    const auto &plan = late.plan;
    CHECK(plan.Counter == 481764834);
    CHECK(std::any_of(plan.Options.begin(), plan.Options.end(), [](const auto &option) { return option.HasWanted; }) ==
          emptyInReach);
    REQUIRE(plan.Chosen);
    const auto &chosen = *plan.Chosen;
    CHECK((chosen.Result.rfind("SL1_2, no planet", 0) == 0) == emptyInReach);
    int least = INT32_MAX;
    for (const auto &option : plan.Options) {
        if (option.HasWanted == chosen.HasWanted) least = std::min(least, option.Crystals);
    }
    CHECK(chosen.Crystals == least);
    CHECK(CarryOut(late.started.login, late.started.star.Get(), late.started.scanner, chosen) == chosen.Result);
}

}  // namespace

// Offline, the counter all but stops (the catch-up rolls a full holder no more), so what the scan can become is decided
// by the rolls between the late login and the scan's own finish. An hour before, none comes: the finish gives the base,
// and no speed-up can change it. Three or eight hours before, it finishes by itself on an empty hex.
TEST_CASE("WhatALateLoginCanReachDependsOnTheRollsLeftBeforeTheFinish") {
    SUBCASE("1 hour before") { LateLoginCase(1, false); }
    SUBCASE("3 hours before") { LateLoginCase(3, true); }
    SUBCASE("8 hours before") { LateLoginCase(8, true); }
}

// A location chosen from the late login's list that needs crystals: the scan wants an empty sector, and any empty
// sector keeps the plan whatever its asteroid fields, so the job takes the cheapest empty finish instead of paying for
// that one, and it reveals an empty sector.
TEST_CASE("AnEmptySectorScanDoesNotPayForTheChosenLayout") {
    std::optional<scan::ScanOption> pick;
    {
        Late first = LateLogin(3);
        for (const auto &option : first.plan.Options) {
            if (option.HasWanted && option.Crystals > 0 && (!pick || option.Crystals < pick->Crystals)) pick = option;
        }
    }
    REQUIRE(pick);
    Late late = LateLogin(3, pick->Result);
    int cheapest = INT32_MAX;
    for (const auto &option : late.plan.Options) {
        if (option.HasWanted) cheapest = std::min(cheapest, option.Crystals);
    }
    CHECK(cheapest < pick->Crystals);
    REQUIRE(late.plan.Chosen);
    CHECK(late.plan.Chosen->HasWanted);
    CHECK(late.plan.Chosen->Crystals == cheapest);
    CHECK(CarryOut(late.started.login, late.started.star.Get(), late.started.scanner, *late.plan.Chosen)
              .rfind("SL1_2, no planet", 0) == 0);
}

// Logged in only after the finish: the catch-up reveals the hex itself, at the counter its step has, with no choice.
TEST_CASE("LoggingInAfterTheFinishLetsTheCatchUpRevealTheHex") {
    Started started = StartedThenOffline();
    auto [q, r] = test::Hex(12);
    int gap = Remaining(started.scanner) / Tps + 600;
    test::FastForward(started.star.Get(), gap);
    CHECK(test::SectorDataIndex(test::Sector(started.star.Get(), q, r)) >= 0);
    std::cout << "late login " << Nz(started.logout + utc::Seconds(gap))
              << ", 10 min after the finish: the catch-up revealed " << home_star::Revealed(started.star.Get(), q, r)
              << std::endl;
}
