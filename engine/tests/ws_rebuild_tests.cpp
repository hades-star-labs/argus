// A rebuilt White Star visit tells how each ship left the star and which side each player is on.
#include <doctest.h>

#include "fast_forward.hpp"
#include "fixture.hpp"
#include "rebuild.hpp"
#include "service_state.hpp"

#include <filesystem>
#include <fstream>
#include <map>
#include <random>

using namespace hades;
namespace fs = std::filesystem;
using pilot::rebuild::HowLost;
using pilot::rebuild::LastSeen;

TEST_CASE("AShipGoneIsDestroyedJumpedOrExpired") {
    CHECK(HowLost({.Hull = 0}) == "destroyed");
    CHECK(HowLost({.Hull = 500, .DestroyedPendingJump = true}) == "destroyed");
    CHECK(HowLost({.Hull = 9000, .Jumping = true}) == "jumped");
    CHECK(HowLost({.Hull = 0, .Jumping = true}) == "destroyed");
    CHECK(HowLost({.Hull = 3000, .Drone = true, .DroneLifetimeTicks = 0}) == "expired");
    CHECK(HowLost({.Hull = 3000, .Drone = true, .DroneLifetimeTicks = 400}) == "destroyed");
    // The last hit and the removal fall in one tick, so a ship last seen whole and not leaving was destroyed.
    CHECK(HowLost({.Hull = 4000}) == "destroyed");
}

TEST_CASE("TheWhiteStarWatchsRebuildSortsItsLossesAndSides") {
    REQUIRE(test::Available(test::WhiteStarWatch));
    // The login first, as the game it loads into holds the data the White Star's ships are read with.
    auto login = test::Load(test::WhiteStarWatch);
    constexpr int64_t WhiteStar = 5680958766776320;
    fs::path copy =
        fs::temp_directory_path() / ("ws-rebuild-" + std::to_string(std::random_device{}())) / test::WhiteStarWatch;
    fs::create_directories(copy);
    for (const auto &entry : fs::directory_iterator(fs::path(test::Watcher()) / test::WhiteStarWatch)) {
        std::string name = entry.path().filename().string();
        if (entry.is_regular_file() && name.rfind("rebuild-", 0) != 0 && name.rfind("replay-", 0) != 0)
            fs::copy_file(entry.path(), copy / name);
    }
    pilot::fast_forward::Write(copy.string(), WhiteStar, true);
    std::ifstream rebuildIn(copy / ("rebuild-" + std::to_string(WhiteStar) + ".json"));
    auto rebuild = pilot::service::Json::parse(rebuildIn);
    REQUIRE(rebuild.at("clientChecksums").at("matched") == rebuild.at("clientChecksums").at("compared"));
    std::ifstream replayIn(copy / ("replay-" + std::to_string(WhiteStar) + ".json"));
    auto replay = pilot::service::Json::parse(replayIn);

    // Nothing was destroyed: two Battleships jumped out, at full hull, and a ChainRay drone ran out its time.
    std::map<std::string, int> how;
    for (const auto &event : replay.at("events")) {
        if (event.at("kind") != "lost") continue;
        std::string kind = event.at("how");
        how[replay.at("ships").at(std::to_string(event.at("ship").get<int>())).at("name").get<std::string>() + " " +
            kind]++;
    }
    CHECK(how == std::map<std::string, int>{{"Battleship jumped", 2}, {"ChainRayDrone expired", 1}});
    for (const auto &loss : rebuild.at("losses")) CHECK(loss.contains("how"));

    // Every player with ships here is on one of the two sides, the account's corporation or the other.
    std::map<std::string, int> players, ships;
    for (const auto &player : replay.at("players")) {
        if (player.at("kind") == "player" && player.contains("side")) players[player.at("side")]++;
    }
    for (const auto &[id, ship] : replay.at("ships").items()) {
        const auto &owner = replay.at("players").at(ship.at("owner").get<size_t>());
        if (owner.at("kind") != "player") continue;
        REQUIRE_MESSAGE(owner.contains("side"), "ship " << id << " has an owner with no side");
        ships[owner.at("side")]++;
    }
    CHECK(players == std::map<std::string, int>{{"ours", 6}, {"theirs", 10}});
    CHECK(ships == std::map<std::string, int>{{"ours", 13}, {"theirs", 31}});
    fs::remove_all(copy.parent_path());
}
