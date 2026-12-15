// A warp lane of the account's (the user's requests of 28 November 2026): the Shipment Drone's reach takes in the
// sector a lane links while the lane is active, and plans with a lapsed lane of the player's as linked, since a launch
// whose work needs it links it again first (shipment_drone::LinksFor, warp_lanes) (tooling/watcher-tests/LaneTests.cs).
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "lanes.hpp"
#include "rules.hpp"
#include "shipment_drone.hpp"

#include <algorithm>

using namespace hades;
namespace objects = hades::watcher::objects;
namespace warp_lanes = hades::watcher::warp_lanes;
namespace shipment_drone = hades::watcher::shipment_drone;
namespace home_star = hades::watcher::home_star;
using test::SectorOfHex;

namespace {

const game::ClassName UnlinkHub{"Logic", "Logic", "LogicCommandUnlinkWarpGateHub"};
const game::MethodName NewUnlink{UnlinkHub, ".ctor", 1};
const game::MethodName ExecuteForSolarSystem{UnlinkHub, "ExecuteForSolarSystem", 1};
const game::ClassName LogicWarpLaneComponent{"Logic", "Logic", "LogicWarpLaneComponent"};
const game::FieldName LastLinked{LogicWarpLaneComponent, "m_lastLinkedObjectId"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName ExploredByPlayers{LogicSector, "ExploredByPlayers"};
const game::ClassName Waypoint{"Logic", "Logic", "LogicSetStaticObjectWaypointCommand"};
const game::MethodName PassesThroughEmptySector{Waypoint, "PassesThroughEmptySector", 3};

bool Contains(const game::Refs &items, game::Object *item) {
    return std::find(items.begin(), items.end(), item) != items.end();
}

// A shipment somewhere in the star bound for a holder in the hex, as drone work at the given holder.
shipment_drone::Work WorkFor(game::Object *system, int64_t playerId, game::Object *at, int toHex) {
    for (game::Object *item : test::StaticObjects(system)) {
        if (objects::Owner(item) != playerId) continue;
        auto *jobs = objects::TradeJobs(item);
        if (!jobs) continue;
        for (game::Object *job : objects::ListItems(jobs, "trade jobs")) {
            if (objects::Artifact(job)) continue;
            game::Object *to = test::StaticObject(system, objects::Destination(job));
            if (to && shipment_drone::SectorOf(system, to) == SectorOfHex(system, toHex)) return {{at, job}};
        }
    }
    FAIL("no shipment bound for hex " << toHex);
    return {};
}

game::Object *CentreHolder(game::Object *system, int64_t playerId) {
    for (game::Object *item : shipment_drone::Reach(system, playerId)) {
        if (shipment_drone::SectorOf(system, item) == SectorOfHex(system, 1)) return item;
    }
    FAIL("no holder in the centre");
    return nullptr;
}

bool Link(const test::Login &login, game::Object *hub, game::Object *other) {
    game::Handle link(test::NewLink(hub, other));
    return test::Sender(login.system, login.player)(link.Get());
}

std::vector<warp_lanes::Pair> One(game::Object *hub, game::Object *other) { return {{hub, other}}; }

}  // namespace

TEST_CASE("TheDroneReachesTheLinkedSectorOnlyWhileTheLaneIsActive") {
    auto lane = test::Lane();
    game::Object *system = lane.login.system;
    int64_t player = test::PlayerId(lane.login.player);
    CHECK(Contains(shipment_drone::Sectors(system, SectorOfHex(system, 1)), SectorOfHex(system, 2)));
    // With the lane active, the search with lapsed lanes counted is the game's own.
    CHECK(shipment_drone::Sectors(system, SectorOfHex(system, 1)) ==
          shipment_drone::SectorsLinked(system, SectorOfHex(system, 1), player));
    test::Lapse(system, lane.hub, lane.other);
    CHECK(!Contains(shipment_drone::Sectors(system, SectorOfHex(system, 1)), SectorOfHex(system, 2)));
    CHECK(Contains(shipment_drone::SectorsLinked(system, SectorOfHex(system, 1), player), SectorOfHex(system, 2)));
    auto reach = shipment_drone::Reach(system, player);
    CHECK(std::any_of(reach.begin(), reach.end(), [&](game::Object *item) {
        return shipment_drone::SectorOf(system, item) == SectorOfHex(system, 2);
    }));
}

// Linking costs hydrogen, so a launch links the lane only when its work reaches the sector the lane links.
TEST_CASE("ALaunchNeedsTheLaneOnlyWhenItsWorkReachesTheLinkedSector") {
    auto lane = test::Lane();
    game::Object *system = lane.login.system;
    int64_t player = test::PlayerId(lane.login.player);
    test::Lapse(system, lane.hub, lane.other);
    game::Object *centre = CentreHolder(system, player);
    game::Object *from = SectorOfHex(system, 1);
    CHECK(shipment_drone::LinksFor(system, player, from, WorkFor(system, player, centre, 1)).empty());
    CHECK(shipment_drone::LinksFor(system, player, from, WorkFor(system, player, centre, 2)) == One(lane.hub, lane.other));
    // Nothing to link while the lane is active.
    test::SetHydrogen(lane.login.player, 5000);
    CHECK(Link(lane.login, lane.hub, lane.other));
    test::Tick(system, 2);
    CHECK(shipment_drone::LinksFor(system, player, from, WorkFor(system, player, centre, 2)).empty());
}

// The game's unlink clears the link and leaves the last one; a lane the player unlinked is neither planned with nor
// linked again.
TEST_CASE("ALaneThePlayerUnlinkedIsLeftAlone") {
    auto lane = test::Lane();
    game::Object *system = lane.login.system;
    int64_t player = test::PlayerId(lane.login.player);
    game::Handle unlink(UnlinkHub.Get().CreateNewInstance());
    game::Run<void>(NewUnlink, unlink.Get(), lane.hub);
    game::CallVirtual<void>(unlink.Get(), ExecuteForSolarSystem, system);
    CHECK(LastLinked.Read<int>(warp_lanes::Lane(lane.hub)) == objects::ObjectId(lane.other));
    CHECK(warp_lanes::Lapsed(system, player).empty());
    CHECK(!warp_lanes::FirstPair(system, player));
    CHECK(!Contains(shipment_drone::SectorsLinked(system, SectorOfHex(system, 1), player), SectorOfHex(system, 2)));
}

// The only two of the player's hubs never linked (the user's rule of 29 November 2026): their pairing is plain, so the
// drone plans with them as linked and a launch whose work needs the sector links them.
TEST_CASE("TheOnlyTwoHubsNeverLinkedAreLinkedLikeALapsedLane") {
    auto login = test::Load(test::MineVisit);
    game::Object *system = login.system;
    int64_t player = test::PlayerId(login.player);
    game::Object *hub = test::Hub(system, player, 1);
    game::Object *other = test::Hub(system, player, 2);
    auto pair = warp_lanes::FirstPair(system, player);
    REQUIRE(pair);
    auto [first, second] = *pair;
    std::vector<int> ids{objects::ObjectId(hub), objects::ObjectId(other)};
    std::sort(ids.begin(), ids.end());
    CHECK(ids == std::vector<int>{objects::ObjectId(first), objects::ObjectId(second)});
    CHECK(warp_lanes::IsLinkable(system, player, other, hub));
    CHECK(!Contains(shipment_drone::Sectors(system, SectorOfHex(system, 1)), SectorOfHex(system, 2)));
    CHECK(Contains(shipment_drone::SectorsLinked(system, SectorOfHex(system, 1), player), SectorOfHex(system, 2)));
    game::Object *centre = CentreHolder(system, player);
    game::Object *from = SectorOfHex(system, 1);
    CHECK(shipment_drone::LinksFor(system, player, from, WorkFor(system, player, centre, 1)).empty());
    CHECK(shipment_drone::LinksFor(system, player, from, WorkFor(system, player, centre, 2)) == One(first, second));
}

// The game refuses a link whose line crosses a hex no one has explored (LogicCommandLinkWarpGateHubs), so such a pair is
// neither linked nor counted in the drone's reach.
TEST_CASE("APairWhoseLineCrossesAnUnexploredHexIsNotLinked") {
    // The 29 November star, whose own four hubs are linked: two new hubs in hexes 7 and 4 are its only two never linked,
    // and the line between them runs through hex 1 and the centre.
    auto login = test::Load(test::LanesActive);
    game::Object *system = login.system;
    int64_t player = test::PlayerId(login.player);
    game::Object *hub = test::Hub(system, player, 7);
    game::Object *other = test::Hub(system, player, 4);
    CHECK_MESSAGE(warp_lanes::IsLinkable(system, player, hub, other), "linkable while every hex between is explored");
    ExploredByPlayers.Write<game::Object *>(SectorOfHex(system, 1), nullptr);
    CHECK(game::RunStatic<bool>(PassesThroughEmptySector, system, objects::DockPosition(hub), objects::DockPosition(other)));
    CHECK(warp_lanes::FirstPair(system, player));
    CHECK(!warp_lanes::IsLinkable(system, player, hub, other));
    CHECK(warp_lanes::Linkable(system, player).empty());
    CHECK(!Contains(shipment_drone::SectorsLinked(system, SectorOfHex(system, 7), player), SectorOfHex(system, 4)));
}

// With three hubs never linked, which two make a lane is the player's choice: none is planned with or linked.
TEST_CASE("ThreeHubsNeverLinkedAreLeftAlone") {
    auto login = test::Load(test::MineVisit);
    game::Object *system = login.system;
    int64_t player = test::PlayerId(login.player);
    game::Object *hub = test::Hub(system, player, 1);
    game::Object *other = test::Hub(system, player, 2);
    test::Hub(system, player, 3);
    CHECK(!warp_lanes::FirstPair(system, player));
    CHECK(!warp_lanes::IsLinkable(system, player, hub, other));
    CHECK(warp_lanes::Linkable(system, player).empty());
    CHECK(!Contains(shipment_drone::SectorsLinked(system, SectorOfHex(system, 1), player), SectorOfHex(system, 2)));
}

// A link draws nothing from the star's random counter, so a scan's plan keeps: the same ticks with and without it.
TEST_CASE("ALinkRollsNothing") {
    auto lane = test::Lane();
    test::Lapse(lane.login.system, lane.hub, lane.other);
    game::Handle without(home_star::Copy(lane.login.system));
    test::SetHydrogen(lane.login.player, 5000);
    CHECK(Link(lane.login, lane.hub, lane.other));
    test::Play(lane.login.system, 5, [](double) {}, [] { return false; });
    test::Play(without.Get(), 5, [](double) {}, [] { return false; });
    CHECK(warp_lanes::IsActive(warp_lanes::Lane(lane.hub)));
    CHECK(home_star::Counter(without.Get()) == home_star::Counter(lane.login.system));
}
