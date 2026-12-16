// What the layer checks before calling the game on NativeAOT, where a game exception that reaches this program's
// frames stops the process (layer-aot/game.hpp): a call on no object is refused as the game would refuse it, as a
// GameException, and the game's code never runs.
#include <doctest.h>
#include "fixture.hpp"

using namespace hades;
using game::Object;

TEST_SUITE("aot guards") {
    TEST_CASE("A game method called on no object is refused as a NullReferenceException, and the process goes on") {
        auto receive = test::ClientApplication.Get().GetMethod("ReceiveMessage", 1).cast<void>();
        try {
            game::Invoke([&] { receive[(Object *)nullptr]((Object *)nullptr); });
            FAIL("no exception");
        } catch (const game::GameException &error) {
            CHECK(error.className == "System.NullReferenceException");
        }
        CHECK(game::NewString("still running") != nullptr);
    }
}
