// The replayed logins themselves: each gives the star and counter its job saw when it logged in
// (tooling/watcher-tests/FixtureTests.cs).
#include <doctest.h>

#include "fixture.hpp"
#include "game_names.hpp"
#include "home_star.hpp"

using namespace hades;
namespace names = hades::watcher::names;

TEST_CASE("Scan6LoginHasTheCounterItsDryRunPlannedFrom") {
    auto login = test::Load(test::Scan6);
    CHECK(names::HomeSolarSystemId(login.player) == names::SolarSystemId.Read<int64_t>(login.system));
    CHECK(watcher::home_star::Counter(login.system) == 481764769);
}

TEST_CASE("Scan5LoginHasTheCounterItsScanPlannedFrom") {
    auto login = test::Load(test::Scan5);
    CHECK(watcher::home_star::Counter(login.system) == 481764729);
}

TEST_CASE("BlueStarLoginIsNotTheHomeStar") {
    auto login = test::Load(test::InBlueStar);
    CHECK(names::HomeSolarSystemId(login.player) != names::SolarSystemId.Read<int64_t>(login.system));
}
