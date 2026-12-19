#include <doctest.h>

#include "callbacks.hpp"
#include "fixture.hpp"
#include <filesystem>
#include "rebuild.hpp"
#include "ws_watch.hpp"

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

// The watch follows the star tick by tick as the rebuild plays the visit: the same three ships gone, each with how it
// left and its side, none destroyed.
TEST_CASE("TheWatchReportsEachShipLostWithItsSide") {
    REQUIRE(test::Available(test::WhiteStarWatch));
    auto login = test::Load(test::WhiteStarWatch);
    std::string folder = (std::filesystem::path(test::Watcher()) / test::WhiteStarWatch).string();
    std::optional<int64_t> ours = pilot::rebuild::OurAlliance(folder);
    REQUIRE(ours);
    pilot::ws_watch::LossWatch watch;
    std::vector<std::string> lines;
    pilot::rebuild::Run(
        folder, 5680958766776320,
        [&](game::Object *system, size_t, double) {
            for (const auto &loss : watch.Look(system, ours)) lines.push_back(pilot::ws_watch::Describe(loss));
        },
        false);
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].rfind("theirs lost ChainRayDrone ", 0) == 0);
    CHECK(lines[0].find("(expired)") != std::string::npos);
    CHECK(lines[1].rfind("theirs lost Battleship 7 (jumped out)", 0) == 0);
    CHECK(lines[2].rfind("theirs lost Battleship 6 (jumped out)", 0) == 0);
    CHECK(watch.Tally() == "theirs: 1 expired, 2 jumped");
}
