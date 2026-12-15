// The replay recorder (replay::Recorder) over the same ticks as capture's C# recorder (capture/Replay.cs) wrote for
// them, compared value by value (golden.hpp). These replace the temporary bridge's ReplayParity check, which ran both
// side by side and kept the C# recorder's JSON.
#include <doctest.h>

#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "golden.hpp"
#include "replay.hpp"

#include <filesystem>

using namespace hades;
namespace names = hades::watcher::names;

namespace {

const game::FieldName PlayerName{names::LogicPlayer, "Name"};

void Check(const std::string &fixture, int seconds, bool trim) {
    CAPTURE(fixture);
    CAPTURE(seconds);
    CAPTURE(trim);
    auto golden = test::Golden();
    REQUIRE_MESSAGE(golden, "HADES_GOLDEN is not set");
    std::string file = *golden + "/replay-" + fixture + "-" + std::to_string(seconds) + "-" + (trim ? "trimmed" : "whole") +
                       ".json";
    REQUIRE_MESSAGE(std::filesystem::exists(file), file);
    auto login = test::Load(fixture);
    game::Object *system = login.system;
    auto *name = PlayerName.Read<game::String *>(login.player);
    watcher::replay::Recorder recorder(system, test::CurrentSubtick(system), test::PlayerId(login.player),
                                       name ? std::optional<std::string>(game::Text(name)) : std::nullopt);
    for (int tick = 0; tick < seconds * test::TicksPerSecond; tick++) {
        test::Tick(system, 1);
        recorder.Sample();
    }
    if (trim) recorder.KeepFramesFrom(recorder.Now() - 60);
    auto actual = test::Ordered::parse(recorder.ToJson(names::SolarSystemId.Read<int64_t>(system)).dump());
    auto expected = test::Ordered::parse(test::ReadText(file));
    auto difference = test::Difference("$", expected, actual);
    CHECK_MESSAGE(!difference, difference.value_or(""));
}

}  // namespace

TEST_CASE("TheRecorderWritesWhatCapturesCSharpRecorderDid") {
    Check(test::MineVisit, 600, true);
    Check(test::InBlueStar, 900, true);
    Check(test::LanesActive, 300, true);
    Check(test::InBlueStar, 240, false);
    Check(test::MineVisit, 180, false);
    Check(test::Scan12DryRun, 180, false);
}
