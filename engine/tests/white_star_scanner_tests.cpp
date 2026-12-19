#include <doctest.h>

#include "artifact_trip.hpp"
#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "shipment_plan.hpp"

#include <algorithm>

using namespace hades;
using hades::game::Object;
namespace objects = hades::pilot::objects;

namespace {
// Argus's home star with its White Star-only Battleship 2199, Transport 2200 and Miner 2201 docked at the White Star
// Scanner (19 December 2026, 06:29Z).
const std::string ScannerFleet = "session-20261219-062908-scan-1";

bool Has(const game::Refs &ships, int id) {
    return std::any_of(ships.begin(), ships.end(), [&](game::Object *ship) { return objects::ObjectId(ship) == id; });
}
}  // namespace

TEST_CASE("White Star-only ships, docked at the White Star Scanner, are left out of the jobs' transports") {
    if (!test::Available(ScannerFleet)) return;
    auto login = test::Load(ScannerFleet);
    int64_t me = pilot::names::PlayerId(login.player);
    CHECK(objects::ForWhiteStarOnly(login.system, objects::Ship(login.system, 2200)));
    CHECK(objects::ForWhiteStarOnly(login.system, objects::Ship(login.system, 2201)));
    CHECK_FALSE(objects::ForWhiteStarOnly(login.system, objects::Ship(login.system, 1126)));
    // Every other ship of the account's is for any star.
    for (Object *ship : test::Ships(login.system)) {
        int id = objects::ObjectId(ship);
        if (objects::Owner(ship) == me && id != 2199 && id != 2200 && id != 2201)
            CHECK_FALSE(objects::ForWhiteStarOnly(login.system, ship));
    }
    CHECK(objects::ForWhiteStarOnly(login.system, objects::Ship(login.system, 2199)));
    game::Refs transports = pilot::artifact_trip::Transports(login.system, me);
    CHECK_FALSE(Has(transports, 2200));
    CHECK(Has(transports, 1126));
}

TEST_CASE("The shipment plan uses no White Star-only transport") {
    if (!test::Available(ScannerFleet)) return;
    auto login = test::Load(ScannerFleet);
    int64_t me = pilot::names::PlayerId(login.player);
    // The account's other transports held back, as when they are out on runs: Transport 2200 at the scanner is left.
    namespace reserved = pilot::shipment_plan::reserved;
    std::vector<int> held;
    for (Object *ship : pilot::artifact_trip::Transports(login.system, me)) {
        reserved::Add(objects::ObjectId(ship));
        held.push_back(objects::ObjectId(ship));
    }
    auto plan = pilot::shipment_plan::Plan(login.system, me, 15, std::nullopt, nullptr, nullptr);
    for (int id : held) reserved::Remove(id);
    for (const auto &route : plan.Routes) CHECK(route.TransportId != 2200);
}
