// The home star viewer's document (home_view::State), on recorded logins (tooling/watcher-tests/HomeViewTests.cs).
#include <doctest.h>

#include "fixture.hpp"
#include "game_objects.hpp"
#include "home_view.hpp"

#include <vector>

using namespace hades;
using watcher::service::Json;

TEST_CASE("AWarpLaneHubCarriesItsLinkAndTimeLeft") {
    // The login of 28 November 2026 at 22:54Z: hubs 849 (hex 1) and 850 (hex 2) linked to each other with 847,231
    // activation ticks left, and hubs 865 (hex 1) and 864 (hex 6) never linked.
    auto login = test::Load(test::HoldersFull);
    Json buildings = watcher::home_view::State(login.system, login.player, 0).at("buildings");
    auto lane = [&](int id) {
        for (const Json &building : buildings) {
            if (building.at("id") == id) return building.at("lane").get<std::vector<int>>();
        }
        FAIL("no building " << id);
        return std::vector<int>{};
    };
    static const game::ClassName LogicGlobals{"Logic", "Logic", "LogicGlobals"};
    static const game::FieldName ActivationHours{LogicGlobals, "WarpLaneActivationTimeHrs"};
    int total = ActivationHours.Read<int>(watcher::objects::Globals()) * 3600;
    CHECK(lane(849) == std::vector<int>{850, 847231 / test::TicksPerSecond, total});
    CHECK(lane(850) == std::vector<int>{849, 847231 / test::TicksPerSecond, total});
    CHECK(lane(865) == std::vector<int>{-1, -1, total});
    CHECK(lane(864) == std::vector<int>{-1, -1, total});
    for (const Json &building : buildings) {
        if (building.at("name") != "WarpLaneHub") CHECK(building.at("lane").is_null());
    }
}
