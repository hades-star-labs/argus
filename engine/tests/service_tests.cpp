// The scan's rules and settings the pilot keeps (service_state.hpp): when the service comes back for a scan, the
// phone's windows, and a scan's settings as the service sends them. The service's other rules and its requests are
// tested in Go (internal/scheduler, internal/state).
#include <doctest.h>

#include "service_state.hpp"

namespace service = hades::pilot::service;
namespace policy = hades::pilot::service::policy;
namespace utc = hades::pilot::utc;
using utc::Minutes;
using utc::Time;

namespace {

const Time Now = std::chrono::sys_days(std::chrono::year(2026) / 11 / 18);

Time At(double minutes) { return Now + Minutes(minutes); }

}  // namespace

TEST_CASE("AScanTakesTheLoginBackFiveMinutesBeforeTheNextRollOrFifteenBeforeTheFinish") {
    std::vector<Time> rolls{At(-3), At(40), At(90)};
    CHECK(policy::ScanReturn(rolls, At(180), Now) == At(35));
    // The finish comes first when no roll is due before it.
    CHECK(policy::ScanReturn({}, At(60), Now) == At(45));
    // A lead already past means now.
    CHECK(policy::ScanReturn({At(2)}, At(180), Now) == Now);
    // A start planned before the next roll brings it back 5 minutes before the start, so the start is not missed.
    CHECK(policy::ScanReturn(rolls, At(180), Now, At(20)) == At(15));
    CHECK(policy::ScanReturn(rolls, At(180), Now, At(-20)) == At(35));
    // Taken before its first plan, a scan knows no roll, start or finish: back NoPlanReturn from now, not never.
    CHECK(policy::ScanReturn({}, std::nullopt, Now) == Now + policy::NoPlanReturn);
}

TEST_CASE("ThePhonesWindowsCloseWhenTheServiceWouldComeBack") {
    std::vector<Time> points{At(-3), At(40), At(48), At(90)};
    auto windows = policy::PhoneWindows(points, At(180), Now, Minutes(10));
    // Now to 5 minutes before the roll at 40; the 8 minutes after it leave 3, too short; after 48 to 5 before 90; after
    // 90 to 15 before the finish.
    std::vector<std::pair<Time, Time>> expected{{Now, At(35)}, {At(48), At(85)}, {At(90), At(165)}};
    CHECK(windows == expected);
    // Each closes where ScanReturn brings the service back for a phone login at its opening.
    for (auto [opens, closes] : windows) CHECK(policy::ScanReturn(points, At(180), opens) == closes);
    // None without a finish, and none opening within 15 minutes of it.
    CHECK(policy::PhoneWindows(points, std::nullopt, Now, Minutes(10)).empty());
    CHECK(policy::PhoneWindows({}, At(10), Now, utc::Ticks(0)).empty());
}

TEST_CASE("ADryRunsCandidateCountIsKeptAndLeftOutWhenNotGiven") {
    service::ScanSettings scan;
    scan.Hex = 28;
    CHECK_FALSE(service::ToJson(scan).contains("candidates"));
    scan.Candidates = 30;
    CHECK(service::ScanSettingsFrom(service::ToJson(scan)).Candidates == 30);
}
