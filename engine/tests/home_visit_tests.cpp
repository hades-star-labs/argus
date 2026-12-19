// A login that settles outside its home star goes home (parts::HomeVisit) by the game's star map visit
// (ModeManager.visitSystem), as the Quantum Star watch opens its star. A recorded login has no mode manager (the game's
// front end makes it during a live login), so here the visit is not made: the helper leaves a home login alone, and in
// another star without the means to visit it gives up at once, for the job to say the client is not in its home star.
// The login after the viewer's Quantum Star watch of 19 December 2026 landed in the Quantum Star, where the server had
// kept the account.
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "program_parts.hpp"

#include <chrono>

using namespace hades;
namespace names = hades::pilot::names;
namespace parts = hades::pilot::program::parts;
using std::chrono::seconds;

TEST_CASE("A login at home stays, and one elsewhere with no star map to visit by gives up") {
    auto home = test::Load(test::MineVisit20);
    parts::HomeVisit stays;
    CHECK_FALSE(stays.Underway(home.app, home.system, home.player, seconds(10)));

    const char *const landedInTheQuantumStar = "session-20261219-043522-mine-6";
    if (!test::Available(landedInTheQuantumStar)) return;
    auto away = test::Load(landedInTheQuantumStar);
    REQUIRE(names::SolarSystemId.Read<int64_t>(away.system) != names::HomeSolarSystemId(away.player));
    parts::HomeVisit visit;
    CHECK_FALSE(visit.Underway(away.app, away.system, away.player, seconds(10)));
}
