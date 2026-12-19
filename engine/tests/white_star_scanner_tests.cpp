#include <doctest.h>

#include "artifact_trip.hpp"
#include "fixture.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"

#include <algorithm>

using namespace hades;
namespace objects = hades::pilot::objects;

namespace {
// Argus's home star with Battleship 2199, Transport 2200 and Miner 2201 docked at the White Star Scanner (19 December
// 2026, 06:29Z).
const std::string ScannerFleet = "session-20261219-062908-scan-1";

bool Has(const game::Refs &ships, int id) {
    return std::any_of(ships.begin(), ships.end(), [&](game::Object *ship) { return objects::ObjectId(ship) == id; });
}
}  // namespace

TEST_CASE("Ships committed to the White Star search are left out of the jobs' transports") {
    if (!test::Available(ScannerFleet)) return;
    auto login = test::Load(ScannerFleet);
    int64_t me = pilot::names::PlayerId(login.player);
    CHECK(objects::AtWhiteStarScanner(login.system, objects::Ship(login.system, 2200)));
    CHECK(objects::AtWhiteStarScanner(login.system, objects::Ship(login.system, 2201)));
    CHECK_FALSE(objects::AtWhiteStarScanner(login.system, objects::Ship(login.system, 1126)));
    game::Refs transports = pilot::artifact_trip::Transports(login.system, me);
    CHECK_FALSE(Has(transports, 2200));
    CHECK(Has(transports, 1126));
}
