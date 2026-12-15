// The home star through the time nobody was logged in, written down from a recorded session's rebuild
// (tooling/watcher-tests/FastForwardTimelineTests.cs), on a 6.625 recording: the C# test's own, AfterAnHourAway, is a
// 6.600 recording 6.625 cannot read.
#include <doctest.h>

#include "fast_forward.hpp"
#include "fixture.hpp"
#include "game_names.hpp"
#include "gzip_read.hpp"
#include "home_star.hpp"
#include "service_state.hpp"

#include <filesystem>
#include <fstream>
#include <random>

using namespace hades;
namespace fs = std::filesystem;

TEST_CASE("ARecordedLoginsTimeAwayIsWrittenStepByStep") {
    REQUIRE(test::Available(test::AwayOn6625));
    auto login = test::Load(test::AwayOn6625);
    fs::path copy = fs::temp_directory_path() / ("fastforward-" + std::to_string(std::random_device{}())) / test::AwayOn6625;
    fs::create_directories(copy);
    for (const auto &entry : fs::directory_iterator(fs::path(test::Watcher()) / test::AwayOn6625)) {
        if (entry.is_regular_file()) fs::copy_file(entry.path(), copy / entry.path().filename());
    }
    std::vector<std::string> kept =
        watcher::fast_forward::Write(copy.string(), watcher::names::SolarSystemId.Read<int64_t>(login.system));
    REQUIRE(kept.size() == 1);
    auto timeline = watcher::service::Json::parse(test::Gunzip(kept[0]));
    int64_t saved = timeline.at("saved"), arrived = timeline.at("arrived");
    CHECK(timeline.at("seconds").get<int64_t>() * 1000 == arrived - saved);
    std::vector<int64_t> times;
    for (const auto &state : timeline.at("states")) times.push_back(state.at("at"));
    CHECK(times.front() == saved);
    CHECK(times.back() == arrived);
    for (size_t i = 1; i < times.size(); i++) CHECK_MESSAGE(times[i - 1] < times[i], "the states run forward in time");
    CHECK(timeline.at("steps").get<int>() >= (int)times.size() - 2);
    // The last state is the star as the client had it after its own fast-forward.
    CHECK(watcher::home_star::Counter(login.system) == timeline.at("states").back().at("home").at("counter"));
    CHECK(!timeline.at("sectors").empty());
}

// The `fastforward` mode also writes capture's rebuild- and replay- files for each visit, which capture's own rebuild
// (6.600) cannot write for a 6.625 recording.
TEST_CASE("ARecordedLoginsRebuildAndReplayAreWritten") {
    REQUIRE(test::Available(test::AwayOn6625));
    auto login = test::Load(test::AwayOn6625);
    fs::path copy = fs::temp_directory_path() / ("fastforward-" + std::to_string(std::random_device{}())) / test::AwayOn6625;
    fs::create_directories(copy);
    for (const auto &entry : fs::directory_iterator(fs::path(test::Watcher()) / test::AwayOn6625)) {
        if (entry.is_regular_file()) fs::copy_file(entry.path(), copy / entry.path().filename());
    }
    int64_t star = watcher::names::SolarSystemId.Read<int64_t>(login.system);
    watcher::fast_forward::Write(copy.string(), star, true);
    std::vector<fs::path> rebuilds, replays;
    for (const auto &entry : fs::directory_iterator(copy)) {
        std::string name = entry.path().filename().string();
        if (name.rfind("rebuild-" + std::to_string(star), 0) == 0) rebuilds.push_back(entry.path());
        if (name.rfind("replay-" + std::to_string(star), 0) == 0) replays.push_back(entry.path());
    }
    REQUIRE(!rebuilds.empty());
    CHECK(rebuilds.size() == replays.size());
    for (const fs::path &path : rebuilds) {
        std::ifstream in(path);
        auto rebuild = watcher::service::Json::parse(in);
        CHECK(rebuild.at("star") == star);
        CHECK(rebuild.at("clientChecksums").at("matched") == rebuild.at("clientChecksums").at("compared"));
        CHECK(rebuild.at("ran").size() == rebuild.at("commands").get<size_t>());
        CHECK(rebuild.contains("survivors"));
    }
    for (const fs::path &path : replays) {
        std::ifstream in(path);
        auto replay = watcher::service::Json::parse(in);
        CHECK(!replay.at("frames").empty());
        CHECK(!replay.at("ships").empty());
        for (const auto &event : replay.at("events")) {
            if (event.at("kind") == "command") CHECK(event.at("command").is_string());
        }
    }
    fs::remove_all(copy.parent_path());
}
