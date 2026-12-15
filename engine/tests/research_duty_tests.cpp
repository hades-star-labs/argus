// The shared research part of a login (ResearchDuty), stepped as the mining and scan jobs step it, on copies of scan 7's
// evening dry run: the research station full, both transports loaded with artifacts waiting for a slot, and the credit
// storage full. The server pays for collected research, so tests that need the payment play the server's part
// (Server): each artifact that leaves the finished slots pays its credits, up to the storage, as the game adds them
// (tooling/watcher-tests/ResearchDutyTests.cs).
#include <doctest.h>

#include "artifact_trip.hpp"
#include "fixture.hpp"
#include "game_access.hpp"
#include "game_objects.hpp"
#include "home_star.hpp"
#include "research_duty.hpp"
#include "rules.hpp"

#include <filesystem>
#include <fstream>
#include <random>

using namespace hades;
namespace objects = hades::watcher::objects;
namespace home_star = hades::watcher::home_star;
namespace utc = hades::watcher::utc;
using hades::watcher::ResearchDuty;

namespace {

constexpr double FirstFinished = 9622;
// Each queued artifact takes 3 hours once its research begins.
constexpr double SecondFinished = FirstFinished + 3 * 3600;
// Every artifact at the fixture's station is Red Star 6.
constexpr int Level = 6;
constexpr int Paid = ResearchDuty::DefaultPayout;
constexpr double Minutes5 = 5 * 60;

const game::ClassName LogicSpaceBuilding{"Logic", "Logic", "LogicSpaceBuilding"};
const game::ClassName LogicResearchComponent{"Logic", "Logic", "LogicResearchComponent"};
const game::MethodName HasFreeSlot{LogicResearchComponent, "HasFreeSlot", 0};
const game::MethodName ReadyToCollect{LogicResearchComponent, "GetNumItemsReadyToCollect", 0};
const game::ClassName ClaimRewards{"Logic", "Logic", "LogicCommandClaimResearchedArtifactRewards"};
const game::ClassName LogicArtifactDescription{"Logic", "Logic", "LogicArtifactDescription"};
const game::FieldName ArtifactLevelField{LogicArtifactDescription, "ModuleRSLevel_ZeroBased"};

game::Object *Station(game::Object *star, int64_t playerId) {
    game::Object *found = nullptr;
    for (game::Object *item : test::StaticObjects(star)) {
        if (!game::IsA(item, LogicSpaceBuilding) || objects::Owner(item) != playerId) continue;
        if (game::Object *research = test::Component(item, LogicResearchComponent)) {
            REQUIRE(!found);
            found = research;
        }
    }
    REQUIRE(found);
    return found;
}

int Ready(game::Object *star, int64_t playerId) { return game::Run<int>(ReadyToCollect, Station(star, playerId)); }

int ArtifactsAboard(game::Object *star, int64_t playerId) {
    int count = 0;
    for (game::Object *ship : test::Ships(star)) {
        if (objects::Owner(ship) != playerId) continue;
        for (game::Object *job : objects::ListItems(objects::CarriedJobs(ship), "carried jobs")) {
            count += objects::IsArtifactButNotRelic(job) ? 1 : 0;
        }
    }
    return count;
}

// Ships of the player's that carry shipments, with every slot of their hold free.
int EmptyTransports(game::Object *star, int64_t playerId) {
    int count = 0;
    for (game::Object *ship : test::Ships(star)) {
        if (objects::Owner(ship) != playerId) continue;
        auto [used, total] = objects::TradeCapacity(ship);
        count += total > 0 && used == 0 ? 1 : 0;
    }
    return count;
}

int Cap(const test::Login &login) { return test::MaxCredits(login.player); }
int Stored(const test::Login &login) { return test::StoredCredits(login.player); }

// The server's part of a collection on this star: each artifact that leaves the station's finished slots pays `each`.
std::function<void()> Server(game::Object *star, const test::Login &login, int each) {
    // Held by refs: the server runs on every tick, and the collector may move the station and the player between.
    game::Ref heldStation(Station(star, test::PlayerId(login.player)));
    auto ready = std::make_shared<int>(game::Run<int>(ReadyToCollect, heldStation.Get()));
    game::Ref heldPlayer = login.player;
    return [heldStation, ready, heldPlayer, each] {
        game::Object *station = heldStation.Get(), *player = heldPlayer.Get();
        int now = game::Run<int>(ReadyToCollect, station);
        if (now < *ready) test::PayResearch(player, (*ready - now) * each);
        *ready = now;
    };
}

// Ticks every star together, stepping the duty on the first and then the server, from `from` until limit or until
// `until` holds; returns the time reached.
double Play(ResearchDuty &duty, const test::Login &login, double from, double limit, const game::Refs &stars,
            const std::function<void()> &server = nullptr, int creditsComing = 0,
            const std::function<bool()> &until = nullptr) {
    int first = (int)(from * test::TicksPerSecond);
    for (int tick = first + 1; tick <= limit * test::TicksPerSecond; tick++) {
        for (game::Object *star : stars) test::Tick(star, 1);
        double now = tick / (double)test::TicksPerSecond;
        duty.Step(stars[0], login.player, utc::Seconds(now), creditsComing);
        if (server) server();
        if (until && until()) return now;
    }
    return limit;
}

int CountLines(const test::CapturedLog &log, const std::string &part) {
    int count = 0;
    for (const auto &line : log.Lines()) count += line.find(part) != std::string::npos ? 1 : 0;
    return count;
}

std::string TempFolder() {
    auto folder = std::filesystem::temp_directory_path() / ("research-payouts-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder);
    return folder.string();
}

std::vector<std::string> ReadLines(const std::string &path) {
    std::ifstream in(path);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) lines.push_back(line);
    return lines;
}

}  // namespace

TEST_CASE("TheFixtureHasAFullStationTransportsWaitingWithArtifactsAndFullCredits") {
    auto login = test::Load(test::Scan7Evening);
    int64_t player = test::PlayerId(login.player);
    game::Object *station = Station(login.system, player);
    CHECK(!game::Run<bool>(HasFreeSlot, station));
    CHECK(game::Run<int>(ReadyToCollect, station) == 0);
    // One artifact fills a transport's whole hold of 5.
    CHECK(ArtifactsAboard(login.system, player) == 2);
    CHECK(EmptyTransports(login.system, player) == 0);
    CHECK(Cap(login) == 37000);
    CHECK(Stored(login) == Cap(login));
}

TEST_CASE("CollectingLetsATransportHandOverAnArtifactAndLeavesTheCounterAlone") {
    test::CapturedLog log;
    auto login = test::Load(test::Scan7Evening);
    test::SetCredits(login.player, Cap(login) - 2 * Paid);
    game::Handle collected(home_star::Copy(login.system));
    game::Handle untouched(home_star::Copy(login.system));
    game::Refs stars{collected.Get(), untouched.Get()};
    auto server = Server(collected.Get(), login, Paid);
    int64_t player = test::PlayerId(login.player);
    std::vector<game::Handle> sent;
    ResearchDuty duty(test::Sender(collected.Get(), login.player, &sent), false);

    double before = FirstFinished - Minutes5;
    Play(duty, login, 0, before, stars, server);
    CHECK(sent.empty());
    CHECK(!duty.Pending());

    double after = FirstFinished + Minutes5;
    Play(duty, login, before, after, stars, server);
    REQUIRE(sent.size() == 1);
    CHECK(game::IsA(sent[0].Get(), ClaimRewards));
    CHECK(log.Contains("collecting 1 finished research at the research station"));
    CHECK(log.Contains("the research paid " + std::to_string(Paid) + " credits"));
    CHECK(!log.Contains("PROBLEM"));
    CHECK(!duty.Pending());
    CHECK(duty.CreditsOnTheWay() == 0);
    CHECK(Stored(login) == Cap(login) - Paid);
    CHECK(Ready(collected.Get(), player) == 0);
    CHECK(ArtifactsAboard(collected.Get(), player) == 1);
    CHECK(EmptyTransports(collected.Get(), player) == 1);
    CHECK(Ready(untouched.Get(), player) == 1);
    CHECK(ArtifactsAboard(untouched.Get(), player) == 2);
    CHECK(EmptyTransports(untouched.Get(), player) == 0);
    CHECK(home_star::Counter(collected.Get()) == home_star::Counter(untouched.Get()));

    // The next artifact finishes 3 hours on. Its payment fits exactly, filling the storage, which loses nothing; the
    // counters still agree after it is collected too.
    double later = SecondFinished + Minutes5;
    Play(duty, login, after, later, stars, server);
    CHECK(sent.size() == 2);
    CHECK(log.Contains("the research paid " + std::to_string(Paid) + " credits and filled the credit storage"));
    CHECK(Stored(login) == Cap(login));
    CHECK(ArtifactsAboard(collected.Get(), player) == 0);
    CHECK(EmptyTransports(collected.Get(), player) == 2);
    CHECK(EmptyTransports(untouched.Get(), player) == 0);
    CHECK(home_star::Counter(collected.Get()) == home_star::Counter(untouched.Get()));
}

// A transport docked at the station hands every artifact it carries to a free slot, so no research is collected while
// one carries the strategic artifact (a level 1 artifact, strategic_artifact): collecting would free the slot.
TEST_CASE("NoResearchIsCollectedWhileTheStrategicArtifactWaitsAtTheStation") {
    test::CapturedLog log;
    auto login = test::Load(test::Scan7Evening);
    test::SetCredits(login.player, Cap(login) - 2 * Paid);
    game::Handle star(home_star::Copy(login.system));
    int64_t player = test::PlayerId(login.player);
    game::Object *carrier = nullptr;
    for (game::Object *ship : watcher::artifact_trip::Transports(star.Get(), player)) {
        if (watcher::artifact_trip::ArtifactsAboard(ship) > 0) {
            carrier = ship;
            break;
        }
    }
    REQUIRE(carrier);
    for (game::Object *job : objects::ListItems(objects::CarriedJobs(carrier), "carried jobs")) {
        if (objects::IsArtifactButNotRelic(job)) {
            ArtifactLevelField.Write<int>(objects::Artifact(job), 0);
            break;
        }
    }
    CHECK(watcher::strategic_artifact::AtResearchStation(star.Get(), carrier));
    std::vector<game::Handle> sent;
    ResearchDuty duty(test::Sender(star.Get(), login.player, &sent), false);

    Play(duty, login, 0, FirstFinished + Minutes5, {star.Get()}, Server(star.Get(), login, Paid));
    CHECK(sent.empty());
    CHECK(!duty.Pending());
    CHECK(Ready(star.Get(), player) == 1);
    CHECK(watcher::strategic_artifact::Aboard(carrier));
    CHECK(log.Contains("the strategic artifact is aboard transport " + std::to_string(objects::ObjectId(carrier)) +
                       " at the research station"));
}

TEST_CASE("DryRunNotesTheResearchOnceAndSendsNothing") {
    test::CapturedLog log;
    auto login = test::Load(test::Scan7Evening);
    test::SetCredits(login.player, 0);
    game::Handle star(home_star::Copy(login.system));
    std::vector<game::Handle> sent;
    ResearchDuty duty(test::Sender(star.Get(), login.player, &sent), true);
    Play(duty, login, 0, FirstFinished + Minutes5, {star.Get()});
    CHECK(sent.empty());
    CHECK(!duty.Pending());
    CHECK(CountLines(log, "would collect 1 finished research at the research station (dry run)") == 1);
}

TEST_CASE("ResearchWaitsWhileItsCreditsWouldNotFit") {
    test::CapturedLog log;
    auto login = test::Load(test::Scan7Evening);
    game::Handle star(home_star::Copy(login.system));
    game::Refs stars{star.Get()};
    auto server = Server(star.Get(), login, Paid);
    std::vector<game::Handle> sent;
    ResearchDuty duty(test::Sender(star.Get(), login.player, &sent), false);

    double held = FirstFinished + Minutes5;
    Play(duty, login, 0, held, stars, server);
    CHECK(sent.empty());
    CHECK(!duty.Pending());
    CHECK(Ready(star.Get(), test::PlayerId(login.player)) == 1);
    std::string note = "holding 1 finished research: it would bring " + std::to_string(Paid) +
                       " credits, and the credit storage (" + std::to_string(Cap(login)) + ") has room for 0";
    CHECK(CountLines(log, note) == 1);

    // One credit short of the payment: still held.
    test::SetCredits(login.player, Cap(login) - Paid + 1);
    double stillHeld = held + Minutes5;
    Play(duty, login, held, stillHeld, stars, server);
    CHECK(sent.empty());

    // Room for exactly the payment: collected.
    test::SetCredits(login.player, Cap(login) - Paid);
    Play(duty, login, stillHeld, stillHeld + Minutes5, stars, server);
    REQUIRE(sent.size() == 1);
    CHECK(game::IsA(sent[0].Get(), ClaimRewards));
    CHECK(Ready(star.Get(), test::PlayerId(login.player)) == 0);
    CHECK(Stored(login) == Cap(login));
    CHECK(!log.Contains("PROBLEM"));
}

TEST_CASE("OnlyWhatFitsIsCollectedOneArtifactAtATime") {
    test::CapturedLog log;
    auto login = test::Load(test::Scan7Evening);
    game::Handle star(home_star::Copy(login.system));
    game::Refs stars{star.Get()};
    auto server = Server(star.Get(), login, Paid);
    std::vector<game::Handle> sent;
    ResearchDuty duty(test::Sender(star.Get(), login.player, &sent), false);

    double twoReady = SecondFinished + Minutes5;
    Play(duty, login, 0, twoReady, stars, server);
    CHECK(sent.empty());
    CHECK(Ready(star.Get(), test::PlayerId(login.player)) == 2);
    CHECK(log.Contains("holding 2 finished research: it would bring " + std::to_string(2 * Paid) + " credits"));

    test::SetCredits(login.player, Cap(login) - Paid - 2800);
    Play(duty, login, twoReady, twoReady + Minutes5, stars, server);
    REQUIRE(sent.size() == 1);
    CHECK(game::IsA(sent[0].Get(), ClaimRewards));
    CHECK(log.Contains("collecting 1 of 2 finished research at the research station (the credit storage has room for no more)"));
    CHECK(Ready(star.Get(), test::PlayerId(login.player)) == 1);
    CHECK(Stored(login) == Cap(login) - 2800);
    CHECK(log.Contains("holding 1 finished research: it would bring " + std::to_string(Paid) +
                       " credits, and the credit storage (" + std::to_string(Cap(login)) + ") has room for 2800"));
    CHECK(!duty.Pending());
}

TEST_CASE("APaymentIsMeasuredAndKeptForItsRedStarLevel") {
    test::CapturedLog log;
    auto login = test::Load(test::Scan7Evening);
    game::Handle star(home_star::Copy(login.system));
    game::Refs stars{star.Get()};
    std::string state = TempFolder();
    std::string file = (std::filesystem::path(state) / ResearchDuty::PayoutsFile).string();
    auto send = test::Sender(star.Get(), login.player);
    ResearchDuty duty(send, false, state);
    CHECK(duty.Payout(Level) == Paid);

    test::SetCredits(login.player, Cap(login) - 20000);
    double after = FirstFinished + Minutes5;
    Play(duty, login, 0, after, stars, Server(star.Get(), login, 6500));
    CHECK(log.Contains("the research paid 6500 credits"));
    CHECK(duty.Payout(Level) == 6500);
    CHECK(ReadLines(file) == std::vector<std::string>{std::to_string(Level) + " 6500"});
    CHECK(ResearchDuty(send, false, state).Payout(Level) == 6500);
    // A level with no payment measured takes the most measured for any level.
    CHECK(duty.Payout(Level + 1) == 6500);
    CHECK(ResearchDuty(send, false).Payout(Level) == Paid);

    // A payment the storage cut short is no measure of the payout.
    test::SetCredits(login.player, Cap(login) - 7000);
    Play(duty, login, after, SecondFinished + Minutes5, stars, Server(star.Get(), login, 9000));
    CHECK(log.Contains("the research paid 7000 credits and filled the credit storage"));
    CHECK(duty.Payout(Level) == 6500);
    CHECK(ReadLines(file) == std::vector<std::string>{std::to_string(Level) + " 6500"});
    std::filesystem::remove_all(state);
}

TEST_CASE("CreditsOnTheWayCountAgainstTheRoom") {
    test::CapturedLog log;
    auto login = test::Load(test::Scan7Evening);
    game::Handle star(home_star::Copy(login.system));
    game::Refs stars{star.Get()};
    std::vector<game::Handle> sent;
    ResearchDuty duty(test::Sender(star.Get(), login.player, &sent), false);
    test::SetCredits(login.player, Cap(login) - 8000);

    // A shipment run's 2,000 on the way leave room for 6,000.
    double held = FirstFinished + Minutes5;
    Play(duty, login, 0, held, stars, nullptr, 2000);
    CHECK(sent.empty());
    CHECK(log.Contains("holding 1 finished research: it would bring " + std::to_string(Paid) +
                       " credits, and the credit storage (" + std::to_string(Cap(login)) +
                       ") has room for 6000 with 2000 on the way"));

    // Once the run is over it is collected, and its payment is on the way until it shows. Offline the server pays
    // nothing, so it never does.
    double collected = Play(duty, login, held, held + Minutes5, stars, nullptr, 0, [&] { return !sent.empty(); });
    CHECK(sent.size() == 1);
    CHECK(duty.CreditsOnTheWay() == Paid);
    CHECK(duty.Pending());
    Play(duty, login, collected, collected + 40, stars);
    CHECK(duty.CreditsOnTheWay() == 0);
    CHECK(!duty.Pending());
    CHECK(log.Contains("no credits showed within 30 s of collecting the research"));
}
