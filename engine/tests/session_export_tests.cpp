// What a session writes beside a star's data and the player's record (session_export), compared with what capture's C#
// exports wrote for the same recorded messages: the JSON value by value (golden.hpp), the star's .fb byte for byte.
#include <doctest.h>

#include "fixture.hpp"
#include "golden.hpp"
#include "messages.hpp"
#include "session_export.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>

using namespace hades;
namespace fs = std::filesystem;

namespace {

void Check(const std::string &fixture) {
    CAPTURE(fixture);
    auto golden = test::Golden();
    REQUIRE_MESSAGE(golden, "HADES_GOLDEN is not set");
    // The recording's own data tables, which the descriptions read, as a login to it loads them.
    test::Load(fixture);
    fs::path scratch = fs::temp_directory_path() / ("session-export-" + std::to_string(std::random_device{}()));
    fs::create_directories(scratch);
    std::vector<fs::path> bins;
    for (const auto &entry : fs::directory_iterator(fs::path(test::Watcher()) / fixture)) {
        if (entry.path().extension() == ".bin") bins.push_back(entry.path());
    }
    std::sort(bins.begin(), bins.end());
    int compared = 0;
    for (const fs::path &bin : bins) {
        std::ifstream in(bin, std::ios::binary);
        std::vector<uint8_t> plain((std::istreambuf_iterator<char>(in)), {});
        int type = pilot::messages::TypeOf(plain);
        std::string kind = type == pilot::messages::SolarSystemData.Type()   ? "system"
                           : type == pilot::messages::FullPlayerUpdate.Type() ? "player"
                                                                                : "";
        if (kind.empty()) continue;
        std::string name = bin.stem().string();
        CAPTURE(name);
        std::string ours = (scratch / (name + "-" + kind)).string();
        if (kind == "system") {
            pilot::session_export::TryWriteSystem(plain, ours);
        } else {
            pilot::session_export::TryWritePlayer(plain, ours);
        }
        CHECK_MESSAGE(!fs::exists(ours + ".error.txt"), test::ReadText(ours + ".error.txt"));
        std::string kept = *golden + "/export-" + fixture + "-" + name + "-" + kind;
        REQUIRE_MESSAGE(fs::exists(kept + ".json"), kept);
        auto expected = test::Ordered::parse(test::ReadText(kept + ".json"));
        auto actual = test::Ordered::parse(test::ReadText(ours + ".json"));
        auto difference = test::Difference("$", expected, actual);
        CHECK_MESSAGE(!difference, difference.value_or(""));
        if (kind == "system") CHECK(test::ReadText(kept + ".fb") == test::ReadText(ours + ".fb"));
        compared++;
    }
    CHECK(compared == 2);
    fs::remove_all(scratch);
}

}  // namespace

TEST_CASE("TheExportsWriteWhatCapturesCSharpExportsDid") {
    for (const char *fixture : {test::MineVisit, test::InBlueStar, test::LanesActive, test::Scan12DryRun, test::HoldersFull,
                                test::StrategicAboard}) {
        Check(fixture);
    }
}
