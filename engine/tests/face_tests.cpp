// Smiley faces in a sector's asteroid fields (home_star::Face, FaceScore, and the smile strategy, Smile and
// SmileScore), ranking finishes by them with --face (scan::RankScans, ChooseScan), and the dry run's candidates
// (scan::WriteCandidates).
#include <doctest.h>

#include "dotnet_random.hpp"
#include "fixture.hpp"
#include "game_access.hpp"
#include "game_names.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "scan_job.hpp"
#include "scan_plan.hpp"
#include <json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>

using namespace hades;
namespace objects = hades::pilot::objects;
namespace home_star = hades::pilot::home_star;
namespace scan = hades::pilot::scan;
using game::Object;
using Json = nlohmann::ordered_json;
using Option = hades::pilot::scan::ScanOption;

namespace {

constexpr int Tps = test::TicksPerSecond;
constexpr double Pi = 3.14159265358979323846;

const game::ClassName LogicSectorScannerComponent{"Logic", "Logic", "LogicSectorScannerComponent"};
const game::FieldName ScanQ{LogicSectorScannerComponent, "m_sectorQ"};
const game::FieldName ScanR{LogicSectorScannerComponent, "m_sectorR"};
const game::MethodName FinishSectorReveal{LogicSectorScannerComponent, "FinishSectorReveal", 0};
const game::MethodName CreateNewRandom{pilot::names::LogicSolarSystem, "CreateNewRandom", 0};
const game::ClassName LogicHexGridMap{"Logic", "Logic", "LogicHexGridMap"};
const game::FieldName GridSectors{LogicHexGridMap, "Sectors"};
const game::FieldName HexGridField{pilot::names::LogicSolarSystem, "HexGrid"};
const game::ClassName LogicSector{"Logic", "Logic", "LogicSector"};
const game::FieldName SortedBuildings{LogicSector, "SortedBuildings"};
const game::FieldName SortedAsteroidFields{LogicSector, "SortedAsteroidFields"};
const game::MethodName ExpandYellowStarSector{LogicSector, "ExpandYellowStarSector", 3};
const game::MethodName ExpandLowest{LogicSector, "ExpandYellowStarSectorWithLowestAvailableSectorData", 1};
const game::ClassName LogicRandom{"Logic", "Logic", "LogicRandom"};
const game::MethodName NewRandom{LogicRandom, ".ctor", 1};
const game::ClassName LogicDataTables{"Logic", "Logic", "LogicDataTables"};
const game::FieldName YellowStarSectors{LogicDataTables, "m_lstYellowStarSectors"};
const game::ClassName LogicData{"Logic", "Logic", "LogicData"};
const game::MethodName GetName{LogicData, "get_Name", 0};

// A temporary folder, removed when the test ends (FaceTests.Dispose).
struct Folder {
    std::filesystem::path path;
    Folder() {
        path = std::filesystem::temp_directory_path() / ("candidates" + std::to_string(std::random_device{}()));
        std::filesystem::create_directories(path);
    }
    ~Folder() { std::filesystem::remove_all(path); }
};

// As xUnit's Assert.Equal(expected, actual, precision): both rounded to that many decimals, half to even.
bool Near(double expected, double actual, int decimals) {
    double scale = std::pow(10.0, decimals);
    return std::nearbyint(expected * scale) == std::nearbyint(actual * scale);
}

// A face as home_star::FaceScore draws it: eyes 40 degrees either side of straight up, the mouth evenly along the
// bottom arc as wide as the score expects for its number of fields.
std::vector<double> PerfectFace(int mouth) {
    double width = std::clamp(30.0 + 20 * mouth, 100.0, 160.0);
    std::vector<double> face{-40, 40};
    for (int k = 0; k < mouth; k++) face.push_back(180 - width / 2 + width * k / (mouth - 1));
    return face;
}

std::vector<double> Shift(std::vector<double> angles, double by) {
    for (double &angle : angles) angle += by;
    return angles;
}

std::vector<double> Mirror(std::vector<double> angles) {
    for (double &angle : angles) angle = -angle;
    return angles;
}

double Score(const std::vector<double> &angles) { return home_star::FaceScore(angles).value(); }
double Smile(const std::vector<double> &angles) { return home_star::SmileScore(angles).value(); }

// The layouts that read as smiley faces, hexes 26 and 27 as revealed by scans 8 and 11, in whole degrees clockwise
// from straight up. Both are tilted about 45 degrees.
const std::vector<double> Hex26{92, 134, 181, 209, 281, 346}, Hex27{96, 196, 222, 237, 248, 266, 347};

game::Refs AllSectors(Object *system) {
    auto *sectors = GridSectors.Read<game::List<Object *> *>(HexGridField.Read<Object *>(system));
    game::Refs all;
    for (int i = 0; sectors && i < sectors->size; i++) {
        if (sectors->items->m_Items[i]) all.push_back(sectors->items->m_Items[i]);
    }
    return all;
}

struct Before {
    test::Login login;
    game::Handle star;
};

// Argus's star from the scan 7 dry run, with hex 12 revealed as the empty SL1_2 scan 7 aims for, so a reveal of hex 26
// at any counter is the base sector SL1_1 (the only type left at level 1), as scan 8's will be.
Before BeforeScan8() {
    auto login = test::Load(test::Scan7DryRun);
    game::Handle star(home_star::Copy(login.system));
    auto [q, r] = test::Hex(12);
    Object *empty = nullptr;
    for (Object *data :
         objects::ListItems(YellowStarSectors.Read<game::List<Object *> *>(objects::Tables()), "sectors")) {
        game::String *name = game::Run<game::String *>(GetName, data);
        if (name && game::Text(name) == "SL1_2") {
            empty = data;
            break;
        }
    }
    REQUIRE(empty);
    Object *random = LogicRandom.Get().CreateNewInstance();
    game::Run<void>(NewRandom, random, 1);
    game::Run<void>(ExpandYellowStarSector, test::Sector(star.Get(), q, r), star.Get(), empty, random);
    return {login, std::move(star)};
}

Object *FirstScanner(Object *star, int64_t playerId) {
    for (Object *sector : AllSectors(star)) {
        for (Object *building : objects::SortedValues(SortedBuildings.Read<Object *>(sector))) {
            if (objects::Owner(building) == playerId && test::Component(building, LogicSectorScannerComponent))
                return building;
        }
    }
    FAIL("no scanner");
    return nullptr;
}

scan::ScanPlan WriteCandidates(Object *star, Object *player, Object *scanner, scan::Hex target, int scanTicks,
                               int waitTicks, std::optional<objects::Vector2> toward, bool face,
                               const std::string &folder, bool smile = false) {
    auto plan =
        scan::PlanScanFinish(star, scanner, target, false, scanTicks, waitTicks, 0, std::nullopt, toward, std::nullopt,
                             std::nullopt, std::nullopt, face, nullptr, 0, std::nullopt, true, smile);
    scan::WriteCandidates(star, player, scanner, target, plan, face, folder);
    return plan;
}

Option Finish(int rolls, double distance, std::optional<double> face, int crystals = 0) {
    return Option{rolls, 0,        1000 + rolls, crystals == 0, crystals, "result " + std::to_string(rolls),
                  true,  distance, face};
}

Json ReadJson(const std::filesystem::path &path) {
    std::ifstream in(path);
    return Json::parse(in);
}

}  // namespace

TEST_CASE("APerfectFaceScoresNothing") {
    for (int mouth : {3, 4, 6, 10}) {
        CAPTURE(mouth);
        CHECK(Near(0, Score(PerfectFace(mouth)), 6));
    }
}

TEST_CASE("AMirroredFaceScoresTheSame") {
    auto face = Shift(PerfectFace(4), 7);
    CHECK(Near(Score(face), Score(Mirror(face)), 6));
}

TEST_CASE("ATiltedFaceStillReadsAsOneAndAnUpsideDownOneDoesNot") {
    double tilted = Score(Shift(PerfectFace(4), 10));
    CHECK(tilted >= 1);
    CHECK(tilted <= 25);
    CHECK(Score(Shift(PerfectFace(4), 180)) > 25);
}

// A field just beside an eye spoils the face: it either joins the mouth far from its arc or crowds the eye.
TEST_CASE("AFieldBesideAnEyeCosts") {
    auto face = PerfectFace(4);
    face.push_back(48);
    CHECK(Score(face) > 25);
}

TEST_CASE("FewerThanFiveFieldsOrNoneEitherSideOfStraightUpHaveNoFace") {
    CHECK(!home_star::FaceScore({-40, 40, 150, 180}));
    CHECK(!home_star::FaceScore({10, 40, 120, 150, 170}));
}

TEST_CASE("HexesTwentySixAndTwentySevenSmileWhereTheUprightFaceSeesNone") {
    CHECK(Near(0, Smile(Hex27), 6));
    // Hex 26's mouth comes within 72 degrees of an eye, 3 inside SmileClear.
    CHECK(Near(3, Smile(Hex26), 6));
    CHECK(Score(Hex26) > 25);
    CHECK(Score(Hex27) > 25);
}

// Eight fields all round the centre with a gap only between the eyes: the mouth's corners reach up beside the eyes.
TEST_CASE("ARingOfFieldsAroundTheCentreIsNoSmile") { CHECK(Smile({44, 101, 133, 165, 218, 231, 263, 320}) > 50); }

TEST_CASE("ASmileTiltedUpToSixtyDegreesScoresTheSameAndBeyondThatItIsNone") {
    // Hex 27's face is tilted 41.5 degrees right: 30 back leaves it 11.5 right, 25 on takes it to 66.5.
    CHECK(Near(Smile(Hex27), Smile(Shift(Hex27, -30)), 6));
    CHECK(Smile(Shift(Hex27, 25)) > 50);
    CHECK(Smile(Shift(Hex27, 180)) > 50);
}

TEST_CASE("AMirroredSmileScoresTheSame") {
    CHECK(Near(Smile(Hex26), Smile(Mirror(Hex26)), 6));
    CHECK(Near(Smile(Hex27), Smile(Mirror(Hex27)), 6));
}

TEST_CASE("FewerThanFiveFieldsHaveNoSmile") { CHECK(!home_star::SmileScore({0, 90, 180, 270})); }

// Hexes 26 and 27 in a recorded login after both reveals, read from the star as the planner reads a revealed hex.
TEST_CASE("TheRecordedHexesTwentySixAndTwentySevenSmileAndAPlanetHexHasNone") {
    Object *star = test::Load(test::HoldersFull).system;
    for (int hex : {26, 27}) {
        auto [q, r] = test::Hex(hex);
        auto smile = home_star::Smile(star, q, r);
        REQUIRE(smile);
        CHECK(*smile >= 0);
        CHECK(*smile <= 5);
    }
    auto [gasQ, gasR] = test::Hex(7);
    CHECK(!home_star::Smile(star, gasQ, gasR));
}

// With --face smile each finish's face is home_star::Smile of the hex it reveals.
TEST_CASE("WithSmileEachFinishCarriesTheSmileOfItsReveal") {
    Folder folder;
    auto before = BeforeScan8();
    Object *star = before.star.Get();
    auto [q, r] = test::Hex(26);
    Object *scanner = FirstScanner(star, test::PlayerId(before.login.player));
    auto plan = WriteCandidates(star, before.login.player, scanner, {q, r}, 3600 * Tps, 6 * 3600 * Tps, std::nullopt,
                                true, folder.path.string(), true);
    CHECK_MESSAGE(plan.Options.size() > 1, "more than one finish to compare");
    CHECK(std::any_of(plan.Options.begin(), plan.Options.end(),
                      [](const Option &option) { return option.Face.has_value(); }));
    for (const auto &option : plan.Options) {
        game::Handle copy(home_star::Copy(star));
        for (int roll = 0; roll < option.Rolls; roll++) game::Run<Object *>(CreateNewRandom, copy.Get());
        Object *component =
            test::Component(test::StaticObject(copy.Get(), objects::ObjectId(scanner)), LogicSectorScannerComponent);
        ScanQ.Write<int>(component, q);
        ScanR.Write<int>(component, r);
        game::Run<void>(FinishSectorReveal, component);
        CHECK(home_star::Smile(copy.Get(), q, r) == option.Face);
    }
}

TEST_CASE("ABaseSectorHasAFaceAndAPlanetSectorHasNone") {
    auto before = BeforeScan8();
    Object *star = before.star.Get();
    auto [q, r] = test::Hex(26);
    Object *sector = test::Sector(star, q, r);
    game::Run<void>(ExpandLowest, sector, star);
    CHECK(home_star::SectorType(sector).rfind("SL1_1,", 0) == 0);
    CHECK(objects::SortedValues(SortedAsteroidFields.Read<Object *>(sector)).size() == 6);
    CHECK(home_star::Face(star, q, r));

    auto [gasQ, gasR] = test::Hex(7);
    CHECK(!home_star::Planets(star, gasQ, gasR).empty());
    CHECK(!home_star::Face(star, gasQ, gasR));
}

// The face reads the fields' directions from the sector's centre with world y up, as the client draws the map.
TEST_CASE("TheFaceIsReadWithWorldYUp") {
    auto before = BeforeScan8();
    Object *star = before.star.Get();
    auto [q, r] = test::Hex(26);
    Object *sector = test::Sector(star, q, r);
    game::Run<void>(ExpandLowest, sector, star);
    auto centre = test::Centre(star, sector);
    std::vector<double> angles;
    for (Object *field : objects::SortedValues(SortedAsteroidFields.Read<Object *>(sector))) {
        auto position = objects::Position(field);
        angles.push_back(std::atan2((double)(position.x - centre.x), (double)(position.y - centre.y)) * 180 / Pi);
    }
    double up = Score(angles);
    auto face = home_star::Face(star, q, r);
    REQUIRE(face);
    CHECK(Near(up, *face, 6));
}

// The aim wins: the nearest base and anything within FaceBand of it count as centred, and the face decides among them.
TEST_CASE("WithFaceTheBestFaceAmongTheCentredWins") {
    std::vector<Option> options{Finish(1, 100, 30), Finish(2, 100 + scan::FaceBand - 1, 10),
                                Finish(3, 100 + scan::FaceBand + 1, 2)};
    CHECK(scan::ChooseScan(options, std::nullopt, true, std::nullopt)->Rolls == 1);
    CHECK(scan::ChooseScan(options, std::nullopt, true, std::nullopt, std::nullopt, std::nullopt, true)->Rolls == 2);
}

TEST_CASE("WithFaceTheFaceComesBeforeCrystalsAndAMissingFaceComesLast") {
    std::vector<Option> options{Finish(1, 100, std::nullopt), Finish(2, 120, 12, 20), Finish(3, 130, 20)};
    std::vector<int> order;
    for (const auto &option : scan::RankScans(options, true)) order.push_back(option.Rolls);
    CHECK(order == std::vector<int>{2, 3, 1});
}

// A started scan keeps the result it was started for, whatever face another finish has.
TEST_CASE("AStartedScanKeepsItsResultWhateverTheFaces") {
    std::vector<Option> options{Finish(1, 100, 30), Finish(2, 110, 5)};
    auto chosen =
        scan::ChooseScan(options, std::nullopt, false, std::nullopt, std::nullopt, std::string("result 1"), true);
    REQUIRE(chosen);
    CHECK(chosen->Rolls == 1);
}

// The chooser and the candidates agree: before a start, the choice is the first of the ranking, with and without faces.
TEST_CASE("TheChoiceIsTheFirstOfTheRanking") {
    for (bool face : {false, true}) {
        CAPTURE(face);
        test::DotNetRandom random(7);
        for (int trial = 0; trial < 200; trial++) {
            std::vector<Option> options;
            for (int rolls = 1; rolls <= 12; rolls++) {
                // In the order C# evaluates the constructor's arguments.
                Option option;
                option.Rolls = rolls;
                option.StartTick = rolls * 10;
                option.FinishTick = 2000 + random.Next(1000);
                option.LeftAlone = random.Next(2) == 0;
                option.Crystals = random.Next(4) * 5;
                option.Result = "result " + std::to_string(rolls);
                option.HasWanted = random.Next(4) > 0;
                if (random.Next(3) != 0) option.Distance = random.Next(2000);
                if (random.Next(4) != 0) option.Face = random.Next(60);
                options.push_back(option);
            }
            std::vector<Option> wanted;
            for (const auto &option : options) {
                if (option.HasWanted) wanted.push_back(option);
            }
            if (wanted.empty()) continue;
            auto chosen = scan::ChooseScan(options, std::nullopt, true, std::nullopt, std::nullopt, std::nullopt, face);
            REQUIRE(chosen);
            CHECK(scan::RankScans(wanted, face).at(0) == *chosen);
            CHECK(scan::RankScans(options, face).at(0) == *chosen);
        }
    }
}

// A dry run's candidates for scan 8 aimed at hex 26's own centre: the best finishes in ranking order, each a viewer
// document of the star with hex 26 explored as the base sector, the first being the job's choice.
TEST_CASE("TheDryRunWritesTheBestFinishesAsViewerDocuments") {
    Folder folder;
    auto before = BeforeScan8();
    Object *star = before.star.Get();
    auto [q, r] = test::Hex(26);
    Object *scanner = FirstScanner(star, test::PlayerId(before.login.player));
    auto centre = test::Centre(star, test::Sector(star, q, r));
    auto plan = WriteCandidates(star, before.login.player, scanner, {q, r}, 3600 * Tps, 6 * 3600 * Tps, centre, true,
                                folder.path.string());

    Json index = ReadJson(folder.path / "index.json");
    CHECK(index.at("hex") == 26);
    CHECK(index.at("centre").at("x") == centre.x);
    CHECK(index.at("centre").at("y") == centre.y);
    const Json &candidates = index.at("candidates");
    auto ranked = scan::RankScans(plan.Options, true);
    CHECK(candidates.size() == std::min<size_t>(scan::CandidatesShown, plan.Options.size()));
    REQUIRE_MESSAGE(candidates.size() > 1, "more than one finish to choose from");
    for (size_t i = 0; i < candidates.size(); i++) CHECK(candidates[i].at("counter") == plan.Counter + ranked[i].Rolls);
    CHECK(candidates[0].at("chosen") == true);
    REQUIRE(plan.Chosen);
    CHECK(candidates[0].at("result") == plan.Chosen->Result);
    for (size_t i = 1; i < candidates.size(); i++) CHECK(candidates[i].at("chosen") == false);

    for (const Json &candidate : candidates) {
        Json document = ReadJson(folder.path / candidate.at("file").get<std::string>());
        CHECK(document.at("source") == "candidate");
        CHECK(document.at("live") == false);
        const Json *hex26 = nullptr;
        int found = 0;
        for (const Json &sector : document.at("home").at("sectors")) {
            if (sector[2] == 26) {
                hex26 = &sector;
                found++;
            }
        }
        REQUIRE(found == 1);
        CHECK((*hex26)[3] == 2);
        CHECK((*hex26)[4].get<std::string>().rfind("SL1_1,", 0) == 0);
        CHECK(document.at("replay").at("statics").size() > 0);
    }
}
