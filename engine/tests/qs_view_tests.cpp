// The Quantum Star document (qs_view::State), on the recorder's live check of 14 December 2026: the corporation's
// Quantum Star between flare-ups.
#include <doctest.h>

#include "fixture.hpp"
#include "qs_view.hpp"
#include "qs_watch.hpp"
#include "utc.hpp"

#include <cstdlib>
#include <iostream>

using namespace hades;
using pilot::service::Json;

TEST_CASE("TheQuantumStarIsReadWithItsGatesAndLog") {
    auto login = test::LoadStar(test::QuantumStar6625, 1);
    REQUIRE(pilot::qs_view::IsQuantumStar(login.system));
    Json state = pilot::qs_view::State(login.system, true);
    // HADES_QS_DUMP prints the whole document, for finding how the star's parts appear.
    if (std::getenv("HADES_QS_DUMP")) std::cout << state.dump(1) << std::endl;
    CHECK(state.at("star") == 5277473504165888LL);
    CHECK(state.at("gates").size() > 0);
    // Gates without a member are free slots.
    for (const Json &gate : state.at("gates")) {
        if (!gate.at("player").is_null()) CHECK(gate.at("player").at("name").is_string());
    }
}

TEST_CASE("AHomeStarIsNoQuantumStar") {
    auto login = test::Load(test::QuantumStar6625);
    CHECK_FALSE(pilot::qs_view::IsQuantumStar(login.system));
    CHECK(pilot::qs_view::State(login.system).is_null());
}

TEST_CASE("TheFlareUpsLogIsKeptWholePastTheGamesCap") {
    auto entry = [](int time, int object) {
        return Json{{"type", "QS_CerbBaseDestroyed"},
                    {"time", time},
                    {"player", {{"id", 7}, {"name", "a"}}},
                    {"player2", nullptr},
                    {"object", object},
                    {"data", 0}};
    };
    Json first = Json::array({entry(1, 10), entry(2, 11)});
    // The game dropped entry 1 and added 3; the copy keeps all three, in order.
    Json kept = pilot::qs_watch::MergeLog(pilot::qs_watch::MergeLog(Json::array(), first),
                                          Json::array({entry(2, 11), entry(3, 12)}));
    REQUIRE(kept.size() == 3);
    CHECK(kept[0].at("time") == 1);
    CHECK(kept[2].at("time") == 3);
}

TEST_CASE("AnEntryReadAgainASecondLaterIsKeptOnce") {
    auto boost = [](int time) {
        return Json{{"type", "QS_IcePlanetArtifactBoosted"},
                    {"time", time},
                    {"player", {{"id", 7}, {"name", "a"}}},
                    {"player2", nullptr},
                    {"object", 3},
                    {"data", 10}};
    };
    // Two alike boosts in one read are two; read again after a reload, each a second later, they are still two.
    Json kept = pilot::qs_watch::MergeLog(Json::array(), Json::array({boost(100), boost(101), boost(500)}));
    REQUIRE(kept.size() == 3);
    kept = pilot::qs_watch::MergeLog(kept, Json::array({boost(101), boost(102), boost(501), boost(900)}));
    REQUIRE(kept.size() == 4);
    CHECK(kept[0].at("time") == 101);
    CHECK(kept[1].at("time") == 102);
    CHECK(kept[2].at("time") == 501);
    CHECK(kept[3].at("time") == 900);
}

TEST_CASE("AFlareUpIsNamedByTheHourItEnds") {
    Json between = {{"timers", {{"ticksToConceal", 0}}}};
    CHECK_FALSE(pilot::qs_watch::FlareKey(between, pilot::utc::Now()).has_value());
    // 2026-12-15 00:00:00Z plus 10 h 20 min: the end at 10:20 rounds to 10.
    auto midnight = pilot::utc::FromUnixMilliseconds(1797292800000LL);
    Json during = {{"timers", {{"ticksToConceal", (10 * 3600 + 20 * 60) * 20}}}};
    CHECK(*pilot::qs_watch::FlareKey(during, midnight) == "20261215-10");
    // Read a minute later the end is the same hour.
    Json later = {{"timers", {{"ticksToConceal", (10 * 3600 + 19 * 60) * 20}}}};
    CHECK(*pilot::qs_watch::FlareKey(later, midnight + pilot::utc::Minutes(1)) == "20261215-10");
}

TEST_CASE("BetweenFlareUpsTheStarHasNoBasesAndTheTrackerSeesNoKills") {
    auto login = test::LoadStar(test::QuantumStar6625, 1);
    Json state = pilot::qs_view::State(login.system);
    CHECK(state.at("bases").empty());
    CHECK(state.at("players").is_array());
    pilot::qs_view::KillTracker tracker;
    CHECK(tracker.Step(login.system).empty());
    test::Tick(login.system, 20 * 60);
    CHECK(tracker.Step(login.system).empty());
}

TEST_CASE("AJumpCostsWhatTheGameChargesThePlayerForItsShipType") {
    test::LoadStar(test::QuantumStar6625, 1);
    using pilot::qs_view::JumpCost;
    // 6.625's solar_system_gen_data, RedStar entry: a level 0 row (the tutorial) with no costs, then #RS1 to #RS12 with
    // QSJumpCosts_T 1000 and _M 1200 throughout, _B 1000, 1000, 1000, 1600, 3000, 5500, 7200, 9600, 14000, 16800,
    // 25600, 36000. The user is RS11 and pays 25,600 for a Battleship.
    CHECK(JumpCost(0, 7) == 1000);
    CHECK(JumpCost(1, 7) == 1200);
    CHECK(JumpCost(2, 11) == 25600);
    CHECK(JumpCost(2, 10) == 16800);
    CHECK(JumpCost(2, 4) == 1600);
    // Below 1 counts as 1.
    CHECK(JumpCost(2, 0) == 1000);
    CHECK(JumpCost(2, 12) == 36000);
}

// A phone login of 3 November 2026 that opened the corporation screen: the server's LogicMessageAllianceInfo, loaded by
// the client, gives each member's Red Star level. The session is in the recordings' top folder, so run with
// HADES_RECORDINGS=~/hades-captures; it is skipped where it is missing.
TEST_CASE("TheCorporationsMembersGiveTheirRedStarLevels") {
    const std::string session = "session-20261103-034403-1";
    if (!test::Available(session)) {
        MESSAGE("skipped: " << session << " is not in the recordings folder");
        return;
    }
    pilot::qs_view::InstallAllianceHook();
    auto login = test::Load(session);
    // Through the client, as live: the hook on the message's handler reads it.
    test::Deliver(login, session, 20014);
    auto levels = pilot::qs_view::MemberRSLevels();
    MESSAGE(levels.size() << " members with a Red Star level");
    REQUIRE(levels.size() > 5);
    for (const auto &[player, level] : levels) {
        CHECK(player > 0);
        CHECK(level >= 1);
        CHECK(level <= 12);
    }
}

TEST_CASE("ThePlayerRegisterKeepsEveryPlayerAndTheirLastKnownLevel") {
    Json first = pilot::qs_watch::MergePlayers(
        Json(),
        Json::array({{{"id", 7}, {"name", "Ann"}, {"rsLevel", 0}}, {{"id", 8}, {"name", "Bo"}, {"rsLevel", 11}}}), 100);
    CHECK(first.at("7").at("name") == "Ann");
    CHECK_FALSE(first.at("7").contains("rsLevel"));
    CHECK(first.at("8").at("rsLevel") == 11);
    // Ann renamed and her level learnt; Bo's level unknown this time keeps 11; Bo not seen keeps lastSeen.
    Json second = pilot::qs_watch::MergePlayers(
        first,
        Json::array({{{"id", 7}, {"name", "Anna"}, {"rsLevel", 10}}, {{"id", 8}, {"name", "Bo"}, {"rsLevel", 0}}}),
        200);
    CHECK(second.at("7").at("name") == "Anna");
    CHECK(second.at("7").at("names") == Json::array({"Ann", "Anna"}));
    CHECK(second.at("7").at("rsLevel") == 10);
    CHECK(second.at("7").at("firstSeen") == 100);
    CHECK(second.at("8").at("rsLevel") == 11);
    CHECK(second.at("8").at("rsLevelAt") == 100);
    CHECK(second.at("8").at("lastSeen") == 200);
}
