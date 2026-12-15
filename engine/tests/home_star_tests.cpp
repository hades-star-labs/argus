// The home star helpers the scan job relies on (home_star.cpp, from capture/HomeStar.cs): hex numbering, the counter,
// copies, aiming and what a revealed hex holds (tooling/watcher-tests/HomeStarTests.cs).
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "home_star.hpp"

#include <cmath>
#include <set>

using namespace hades;
namespace home_star = hades::watcher::home_star;
using hades::watcher::home_star::Hex;

namespace {

const game::MethodName CreateNewRandom{watcher::names::LogicSolarSystem, "CreateNewRandom", 0};

int Ring(Hex cell) {
    auto [q, r] = cell;
    return std::max(std::abs(q), std::max(std::abs(r), std::abs(q + r)));
}

Hex CellOf(int number) { return *home_star::Cell(number); }

watcher::objects::Vector2 CentreOf(game::Object *system, int number) {
    auto [q, r] = test::Hex(number);
    return test::Centre(system, test::Sector(system, q, r));
}

double Between(watcher::objects::Vector2 a, watcher::objects::Vector2 b) {
    return std::sqrt(std::pow(a.x - b.x, 2) + std::pow(a.y - b.y, 2));
}

}  // namespace

TEST_CASE("HexesOneToThirtySixRoundTripAndAreDistinct") {
    std::set<Hex> cells;
    for (int number = 1; number <= 36; number++) {
        Hex cell = CellOf(number);
        cells.insert(cell);
        CHECK(home_star::Number(cell.first, cell.second) == number);
    }
    CHECK(cells.size() == 36);
}

TEST_CASE("HexesAreNumberedRingByRing") {
    for (int number = 1; number <= 6; number++) CHECK(Ring(CellOf(number)) == 1);
    for (int number = 7; number <= 18; number++) CHECK(Ring(CellOf(number)) == 2);
    for (int number = 19; number <= 36; number++) CHECK(Ring(CellOf(number)) == 3);
}

TEST_CASE("NumbersOutsideTheStarHaveNoHexAndTheStarHasNoNumber") {
    CHECK(!home_star::Cell(0));
    CHECK(!home_star::Cell(37));
    CHECK(!home_star::Cell(-1));
    CHECK(home_star::Number(0, 0) == 0);
}

TEST_CASE("CounterRisesByOneForEachDraw") {
    auto login = test::Load(test::Scan6);
    game::Handle copy(home_star::Copy(login.system));
    int before = home_star::Counter(copy.Get());
    game::Run<game::Object *>(CreateNewRandom, copy.Get());
    game::Run<game::Object *>(CreateNewRandom, copy.Get());
    CHECK(home_star::Counter(copy.Get()) == before + 2);
}

TEST_CASE("ACopyIsIndependentOfTheStarItCameFrom") {
    auto login = test::Load(test::Scan6);
    int counter = home_star::Counter(login.system);
    game::Handle copy(home_star::Copy(login.system));
    CHECK(home_star::Counter(copy.Get()) == counter);
    CHECK(test::CurrentSubtick(copy.Get()) == test::CurrentSubtick(login.system));
    game::Run<game::Object *>(CreateNewRandom, copy.Get());
    test::Tick(copy.Get(), 100);
    CHECK(home_star::Counter(login.system) == counter);
    CHECK(test::CurrentSubtick(copy.Get()) != test::CurrentSubtick(login.system));
}

TEST_CASE("AimingAtOneHexIsItsCentre") {
    auto login = test::Load(test::Scan6);
    auto centre = CentreOf(login.system, 1);
    auto [q, r] = test::Hex(4);
    auto aim = home_star::Toward(login.system, q, r, {test::Hex(1)});
    REQUIRE(aim);
    CHECK(aim->x == centre.x);
    CHECK(aim->y == centre.y);
}

TEST_CASE("AimingAtTwoHexesIsTheCornerAllThreeShare") {
    auto login = test::Load(test::Scan6);
    // Two hexes that touch hex 4 and each other: the three meet at one corner.
    auto touch = [](int a, int b) {
        Hex one = CellOf(a), other = CellOf(b);
        return Ring({one.first - other.first, one.second - other.second}) == 1;
    };
    int first = 0, second = 0;
    for (int n = 1; n <= 36 && !first; n++) if (touch(4, n)) first = n;
    for (int n = 1; n <= 36 && !second; n++) if (n != first && touch(4, n) && touch(first, n)) second = n;
    auto [q, r] = test::Hex(4);
    auto aim = home_star::Toward(login.system, q, r, {test::Hex(first), test::Hex(second)});
    REQUIRE(aim);
    std::vector<double> distances;
    for (int number : {first, 4, second}) distances.push_back(Between(*aim, CentreOf(login.system, number)));
    for (double distance : distances) CHECK(std::abs(distance - distances[0]) <= 1.5);
}

TEST_CASE("AimingAtTwoHexesWithNoSharedCornerGivesNothing") {
    auto login = test::Load(test::Scan6);
    auto [q, r] = test::Hex(4);
    CHECK(!home_star::Toward(login.system, q, r, {test::Hex(1), test::Hex(19)}));
    // Hexes 3 and 5 each touch hex 4 but not each other.
    CHECK(!home_star::Toward(login.system, q, r, {test::Hex(3), test::Hex(5)}));
}

TEST_CASE("AimingAtThreeHexesIsTheAverageOfTheirCentres") {
    auto login = test::Load(test::Scan6);
    auto [q, r] = test::Hex(4);
    auto aim = home_star::Toward(login.system, q, r, {test::Hex(3), test::Hex(4), test::Hex(5)});
    REQUIRE(aim);
    double x = 0, y = 0;
    for (int number : {3, 4, 5}) {
        auto centre = CentreOf(login.system, number);
        x += centre.x / 3.0;
        y += centre.y / 3.0;
    }
    CHECK(std::abs(aim->x - x) <= 1.0);
    CHECK(std::abs(aim->y - y) <= 1.0);
}

TEST_CASE("Hex4HoldsTheBlueStarAnomalyWhereScan5PutIt") {
    auto login = test::Load(test::Scan6);
    auto [q, r] = test::Hex(4);
    CHECK(home_star::Revealed(login.system, q, r).rfind("SL0_4, no planet, Blue Star anomaly; Blue Star anomaly 2725 at 88 degrees", 0) == 0);
    auto anomaly = home_star::AnomalyIn(login.system, q, r);
    REQUIRE(anomaly);
    CHECK(std::nearbyint(Between(*anomaly, CentreOf(login.system, 4))) == 2725);
}

TEST_CASE("NoScannerIsScanningWhenNoScanRuns") {
    auto login = test::Load(test::Scan6);
    CHECK(home_star::ScannersScanning(login.system).empty());
}
