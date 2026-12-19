#include <doctest.h>

#include "callbacks.hpp"
#include "fixture.hpp"
#include <filesystem>
#include <sstream>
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

// Played on past its recording with no new orders, the watch's White Star loses nothing more in ten minutes: the
// look ahead reports the recorded losses, then the ships by side ahead.
TEST_CASE("ALookAheadPlaysTheWhiteStarOnWithNoNewOrders") {
    REQUIRE(test::Available(test::WhiteStarWatch));
    auto login = test::Load(test::WhiteStarWatch);
    std::string folder = (std::filesystem::path(test::Watcher()) / test::WhiteStarWatch).string();
    std::ostringstream out;
    CHECK(pilot::ws_watch::LookAhead(folder, 5680958766776320, 10, out));
    std::string text = out.str();
    CHECK(text.find("recorded 0:05:42  theirs lost ChainRayDrone 14 (expired)") != std::string::npos);
    CHECK(text.find("ahead    0:14:57  in the star: Cerberus 7, ours 13, theirs 28") != std::string::npos);
    CHECK(text.find("lost in all: theirs: 1 expired, 2 jumped") != std::string::npos);
    CHECK(text.find("lost ahead: none") != std::string::npos);
}
