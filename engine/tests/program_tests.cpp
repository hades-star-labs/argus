// The watcher's settings and small helpers (tooling/watcher-tests/ProgramTests.cs): which ends of a connection stop a
// job, the pauses of a person's length, and the limits on planning and visits.
#include <doctest.h>

#include <numeric>
#include <vector>
#include "shipment_plan.hpp"
#include "scan_plan.hpp"
#include "program_parts.hpp"
#include "plan_background.hpp"
#include "pace.hpp"

#include "program.hpp"

namespace program = hades::watcher::program;

TEST_CASE("OnlyFinalReasonsStopAJob") {
    const std::pair<int, bool> cases[] = {{1, true},    {2, true},  {4, true},    {7, true},  {103, true},
                                          {106, false}, {6, false}, {107, false}, {-1, false}};
    for (auto [reason, final] : cases) {
        CAPTURE(reason);
        CHECK(program::IsFinal(reason) == final);
    }
}

TEST_CASE("AFailedSocialLoginIsFinal") {
    CHECK(program::IsFinal(program::SocialLoginFailed));
    CHECK_FALSE(program::IsFinal(std::nullopt));
}

TEST_CASE("TheSixHourCutIsDescribed") { CHECK(program::Describe(110) == "the server ends every login after 6 hours"); }

TEST_CASE("PausesStayWithinTheirRangeAndCentreOnItsMiddle") {
    namespace pace = hades::watcher::pace;
    auto [low, high] = pace::BeforeOrder;
    std::vector<double> seconds;
    for (int i = 0; i < 20000; i++) {
        seconds.push_back(std::chrono::duration<double>(pace::HumanPause(pace::BeforeOrder)).count());
    }
    for (double value : seconds) {
        CHECK(value >= low);
        CHECK(value <= high);
    }
    double average = std::accumulate(seconds.begin(), seconds.end(), 0.0) / seconds.size();
    // To one decimal place, as xunit's Assert.Equal(expected, actual, 1) rounds both.
    CHECK(std::round((low + high) / 2 * 10) == std::round(average * 10));
}

TEST_CASE("PausesAreTheQuickerOnesAskedFor") {
    namespace pace = hades::watcher::pace;
    CHECK(pace::LookAround.Low == 1.0);
    CHECK(pace::LookAround.High == 4.0);
    CHECK(pace::BeforeOrder.Low == 0.5);
    CHECK(pace::BeforeOrder.High == 2.5);
    CHECK(pace::StayAfter.Low == 5.0);
    CHECK(pace::StayAfter.High == 20.0);
}

TEST_CASE("AShipmentPlanMayTakeHalfAnHourAndAVisitHasRoomForIt") {
    namespace parts = hades::watcher::program::parts;
    CHECK(hades::watcher::plan_background::PlanTime == std::chrono::minutes(30));
    CHECK(parts::MineVisitLimit > std::chrono::duration_cast<hades::watcher::utc::Ticks>(hades::watcher::plan_background::PlanTime));
    CHECK(hades::watcher::shipment_plan::MemoryLimit == (3LL << 30));
}

TEST_CASE("AOnceVisitEndsBeforeTheServersSixHourCut") {
    CHECK(hades::watcher::program::parts::OnceVisitLimit < hades::watcher::utc::Minutes(360));
}

TEST_CASE("ScanChecksBeforeTheStartAndWaitsForAWantedPlanet") {
    namespace scan = hades::watcher::scan;
    CHECK(scan::PreStartCheckTicks() == 5 * 20);
    CHECK(scan::WantReplanEvery == hades::watcher::utc::Minutes(10));
    CHECK(scan::MaxSpeedUpCrystals == 100);
    CHECK(scan::RescueCrystals == 100);
}
