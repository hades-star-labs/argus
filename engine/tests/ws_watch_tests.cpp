#include <doctest.h>

#include "callbacks.hpp"
#include "fixture.hpp"

using namespace hades;

TEST_CASE("The corporation's status names its White Stars, beside its Quantum Star") {
    const std::string session = "session-20261219-075337-scan-1";
    if (!test::Available(session)) return;
    game::Object *status = test::Unpack(test::Read(test::Watcher() + "/" + session, 20035));
    pilot::Callbacks callbacks(test::Tables());
    callbacks.OnWhiteStarSearchStatusRetrieved(status);
    CHECK(callbacks.QuantumStarId() == 5277473504165888);
    // One White Star under way for the corporation on 19 December 2026.
    CHECK(callbacks.WhiteStarIds() == std::vector<int64_t>{5680958766776320});
}
