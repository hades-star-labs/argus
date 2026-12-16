// A recorded home star in the game's own client: loaded through its handlers, ticked, and hooked as the game runs it.
#include <doctest.h>

#include "fixture.hpp"

#include <atomic>

using namespace hades;
using test::game::Object;

namespace {

std::atomic<Object *> watched{nullptr};
std::atomic<long> watchedTicks{0};
std::atomic<long> otherTicks{0};

void (*originalTick)(Object *, const game::MethodInfo *);
// Tick takes only its object.
void TickHook(Object *system, const game::MethodInfo *method) {
    if (system == watched.load())
        watchedTicks++;
    else
        otherTicks++;
    originalTick(system, method);
}

}  // namespace

TEST_CASE("A recorded star loads through the client's own handlers, which call our override") {
    REQUIRE(test::Available(test::MineVisit20));
    int before = test::Callbacks().systems;
    auto login = test::Load(test::MineVisit20);
    REQUIRE(login.system);
    REQUIRE(login.player);
    CHECK(test::Callbacks().systems == before + 1);
    CHECK(test::Callbacks().lastSystem == login.system);
    CHECK(test::Callbacks().startups >= 1);
    auto state = test::State(login.system);
    CHECK(state.counter == 481767872);
    CHECK(state.subtick == 0);
    CHECK(state.checksum == -1440972403);
}

// The figures the game's own C# build gave for the same 6 hours.
TEST_CASE("A recorded star ticks 6 hours to the bridge's counter, checksum and rolls") {
    auto login = test::Load(test::MineVisit20);
    auto before = test::State(login.system);
    test::Tick(login.system, 6L * 3600 * test::TicksPerSecond);
    auto after = test::State(login.system);
    CHECK(after.counter == 481767933);
    CHECK(after.subtick == 432000);
    CHECK(after.checksum == -1405193605);
    CHECK(after.counter - before.counter == 61);
}

// In suite "own hooks": the layer allows one hook per method, and the pilot's live view (home_live) hooks Tick too.
TEST_CASE("A hook on Tick sees the game's own Update tick the star" * doctest::test_suite("own hooks")) {
    auto login = test::Load(test::MineVisit20);
    static bool hooked = false;
    if (!hooked) {
        game::Hook(test::SystemTick, TickHook, originalTick);
        hooked = true;
    }
    watched = login.system;
    watchedTicks = 0;
    otherTicks = 0;
    int from = test::State(login.system).subtick;
    // The client ticks its star up to the last checkpoint the server acknowledged.
    test::AcknowledgedCheckpoint.Write(login.app, from + 20);
    auto update = test::ApplicationUpdate.As<void>();
    game::Invoke([&] {
        for (int call = 0; call < 4; call++) update[login.app](0.5f);
    });
    watched = nullptr;
    CHECK(test::State(login.system).subtick == from + 20);
    CHECK(watchedTicks == 20);
    CHECK(otherTicks == 0);
}
