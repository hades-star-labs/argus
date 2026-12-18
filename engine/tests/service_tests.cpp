// The service (service.hpp): its login policy, its saved requests, and its API and viewer answering over HTTP in
// process.
#include <doctest.h>

#include "service.hpp"
#include "service_state.hpp"

#include <httplib.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

namespace service = hades::pilot::service;
namespace policy = hades::pilot::service::policy;
namespace utc = hades::pilot::utc;
using utc::Minutes;
using utc::Time;

namespace {

namespace fs = std::filesystem;

const Time Now = std::chrono::sys_days(std::chrono::year(2026) / 11 / 18);

Time At(double minutes) { return Now + Minutes(minutes); }

// A new empty folder under the system's temporary folder, as Directory.CreateTempSubdirectory makes one.
fs::path TempFolder(const std::string &prefix) {
    std::random_device seed;
    for (;;) {
        fs::path folder = fs::temp_directory_path() / (prefix + std::to_string(seed()));
        if (fs::create_directory(folder)) return folder;
    }
}

}  // namespace

TEST_CASE("AScanTakesTheLoginBackFiveMinutesBeforeTheNextRollOrFifteenBeforeTheFinish") {
    std::vector<Time> rolls{At(-3), At(40), At(90)};
    CHECK(policy::ScanReturn(rolls, At(180), Now) == At(35));
    // The finish comes first when no roll is due before it.
    CHECK(policy::ScanReturn({}, At(60), Now) == At(45));
    // A lead already past means now.
    CHECK(policy::ScanReturn({At(2)}, At(180), Now) == Now);
    // A start planned before the next roll brings it back 5 minutes before the start, so the start is not missed.
    CHECK(policy::ScanReturn(rolls, At(180), Now, At(20)) == At(15));
    CHECK(policy::ScanReturn(rolls, At(180), Now, At(-20)) == At(35));
    // Taken before its first plan, a scan knows no roll, start or finish: back NoPlanReturn from now, not never.
    CHECK(policy::ScanReturn({}, std::nullopt, Now) == Now + policy::NoPlanReturn);
}

TEST_CASE("ThePhonesWindowsCloseWhenTheServiceWouldComeBack") {
    std::vector<Time> points{At(-3), At(40), At(48), At(90)};
    auto windows = policy::PhoneWindows(points, At(180), Now, Minutes(10));
    // Now to 5 minutes before the roll at 40; the 8 minutes after it leave 3, too short; after 48 to 5 before 90; after
    // 90 to 15 before the finish.
    std::vector<std::pair<Time, Time>> expected{{Now, At(35)}, {At(48), At(85)}, {At(90), At(165)}};
    CHECK(windows == expected);
    // Each closes where ScanReturn brings the service back for a phone login at its opening.
    for (auto [opens, closes] : windows) CHECK(policy::ScanReturn(points, At(180), opens) == closes);
    // None without a finish, and none opening within 15 minutes of it.
    CHECK(policy::PhoneWindows(points, std::nullopt, Now, Minutes(10)).empty());
    CHECK(policy::PhoneWindows({}, At(10), Now, utc::Ticks(0)).empty());
}

TEST_CASE("APauseEndsEarlyOnlyDuringAScan") {
    std::vector<Time> rolls{At(20)};
    CHECK(policy::PauseEnd(At(30), true, rolls, At(120), Now) == At(15));
    CHECK(policy::PauseEnd(At(30), false, rolls, At(120), Now) == At(30));
    CHECK(policy::PauseEnd(At(10), true, rolls, At(120), Now) == At(10));
}

TEST_CASE("AVisitComesSoonerWhenResearchFinishes") {
    utc::Ticks hour = Minutes(60);
    CHECK(policy::NextVisit(Now, hour, At(25)) == At(25));
    CHECK(policy::NextVisit(Now, hour, At(90)) == At(60));
    CHECK(policy::NextVisit(Now, hour, At(-5)) == At(60));
    CHECK(policy::NextVisit(Now, hour, std::nullopt) == At(60));
}

TEST_CASE("TheNextLoginIsThePlannedOneAfterAnyPauseAndNoneWhileIdleOrLoggedIn") {
    Time planned = At(40);
    Time none{};
    CHECK(policy::NextLogin(false, false, false, none, std::nullopt, planned, Now) == planned);
    CHECK(policy::NextLogin(false, false, false, none, At(90), planned, Now) == At(90));
    CHECK(policy::NextLogin(false, false, false, none, At(10), planned, Now) == planned);
    CHECK(policy::NextLogin(false, false, true, At(10), std::nullopt, planned, Now) == At(10));
    CHECK_FALSE(policy::NextLogin(true, false, false, none, std::nullopt, planned, Now));
    CHECK_FALSE(policy::NextLogin(false, true, false, none, std::nullopt, planned, Now));
}

TEST_CASE("ARestartIsSafeWithNoRollWithinTenMinutes") {
    CHECK(policy::SafeToRestart({At(11), At(-1)}, Now));
    CHECK_FALSE(policy::SafeToRestart({At(9)}, Now));
    CHECK(policy::SafeToRestart({}, Now));
}

TEST_CASE("RequestsSurviveARestartAndADamagedFileGivesTheDefaults") {
    fs::path folder = TempFolder("service-");
    std::string path = (folder / "service.json").string();
    service::ServiceRequests asked;
    service::ScanSettings scan;
    scan.Hex = 26;
    scan.Toward = std::vector<std::string>{"26"};
    scan.Face = true;
    scan.Smile = true;
    scan.MaxCrystals = 10;
    scan.Mining = true;
    asked.Scan = scan;
    asked.Mining = false;
    asked.PausedUntil = Now;
    asked.Save(path);
    service::ServiceRequests read = service::ServiceRequests::Load(path);
    REQUIRE(read.Scan);
    CHECK(read.Scan->Hex == 26);
    CHECK(read.Scan->Toward == std::vector<std::string>{"26"});
    CHECK(read.Scan->Face);
    CHECK(read.Scan->Smile);
    CHECK(read.Scan->Mining);
    CHECK_FALSE(read.Mining);
    CHECK(read.Shipments);
    CHECK(read.PausedUntil == Now);
    std::ofstream(path, std::ios::trunc) << "{ not json";
    service::ServiceRequests fallback = service::ServiceRequests::Load(path);
    CHECK_FALSE(fallback.Scan);
    CHECK(fallback.Mining);
    fs::remove_all(folder);
}

TEST_CASE("ADryRunsCandidateCountIsKeptAndLeftOutWhenNotGiven") {
    service::ScanSettings scan;
    scan.Hex = 28;
    CHECK_FALSE(service::ToJson(scan).contains("candidates"));
    scan.Candidates = 30;
    CHECK(service::ScanSettingsFrom(service::ToJson(scan)).Candidates == 30);
}

// The C# service's own file reads as it wrote it, and is written back the same, byte for byte.
TEST_CASE("TheCSharpServicesFileCarriesOver") {
    const std::string written = R"({
  "scan": {
    "hex": 26,
    "toward": [
      "26"
    ],
    "wait": 0,
    "maxCrystals": 10,
    "face": true,
    "smile": false,
    "allowPlanetArtifacts": false,
    "mining": true,
    "dryRun": false
  },
  "mining": true,
  "shipments": true,
  "drones": true,
  "research": true,
  "reserve": 2,
  "pausedUntil": "2026-11-30T06:59:34.6647905Z",
  "nextVisit": "2026-12-07T21:22:28Z"
})";
    service::ServiceRequests read = service::ServiceRequestsFrom(service::Json::parse(written));
    CHECK(utc::Iso(*read.PausedUntil) == "2026-11-30T06:59:34.6647905Z");
    CHECK(service::Text(service::ToJson(read)) == written);
}

namespace {

int FreePort() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    REQUIRE(bind(fd, (sockaddr *)&address, sizeof address) == 0);
    socklen_t length = sizeof address;
    getsockname(fd, (sockaddr *)&address, &length);
    close(fd);
    return ntohs(address.sin_port);
}

std::string Body(const service::Json &json) { return json.dump(); }

service::ServiceRequests Saved(const fs::path &state) {
    return service::ServiceRequests::Load((state / "service.json").string());
}

// Clears the flags the API sets when the test ends, as the C# test's finally does.
struct ResetFlags {
    ~ResetFlags() {
        service::SetTestStopping(false);
        service::SetTestHolding(false);
    }
};

}  // namespace

// One test, since the service's state is the process's own: a scan asked for, refused twice over, cancelled; a pause;
// the duties; the viewer's page and its live document, 204 once the page has it.
TEST_CASE("TheApiAndTheViewerAnswer") {
    ResetFlags reset;
    fs::path state = TempFolder("service-state-");
    fs::path viewer = TempFolder("service-viewer-");
    fs::path captures = TempFolder("service-out-");
    std::ofstream(viewer / "home.html") << "<!doctype html><title>Home Star</title>";
    fs::create_directories(viewer / "art");
    std::ofstream(viewer / "art" / "play.png", std::ios::binary) << std::string("\x89PNG", 4);
    int api = FreePort(), view = FreePort();
    service::TestServeHttp(state.string(), viewer.string(), captures.string(), api, view);
    httplib::Client client("127.0.0.1", api);
    const char *json = "application/json";

    auto status = client.Get("/api/status");
    REQUIRE(status);
    CHECK(status->status == 200);
    CHECK(status->body.find("\"duties\"") != std::string::npos);

    CHECK(client.Post("/api/scan", Body({{"hex", 40}}), json)->status == 400);
    CHECK(client.Post("/api/scan", Body({{"hex", 26}, {"toward", {"26"}}, {"face", true}, {"dryRun", true}}), json)
              ->status == 202);
    CHECK_MESSAGE(service::TestStopping(), "asking for a scan ends the login under way");
    REQUIRE(Saved(state).Scan);
    CHECK(Saved(state).Scan->Hex == 26);
    CHECK(client.Post("/api/scan", Body({{"hex", 27}}), json)->status == 409);
    CHECK(client.Delete("/api/scan")->status == 200);
    CHECK(!Saved(state).Scan);
    CHECK(client.Delete("/api/scan")->status == 404);

    auto pause = client.Post("/api/pause", Body({{"minutes", 30}}), json);
    REQUIRE(pause);
    CHECK(pause->status == 200);
    auto until = utc::ParseIso(service::Json::parse(pause->body).at("pausedUntil").get<std::string>());
    REQUIRE(until);
    CHECK(*until >= utc::Now() + Minutes(29));
    CHECK(*until <= utc::Now() + Minutes(31));
    CHECK(client.Delete("/api/pause")->status == 200);
    CHECK(!Saved(state).PausedUntil);

    CHECK(client.Post("/api/duties", Body({{"mining", false}}), json)->status == 200);
    auto saved = Saved(state);
    CHECK(!saved.Mining);
    CHECK(saved.Shipments);

    httplib::Client page("127.0.0.1", view);
    // The overlay's buttons, on the viewer's port: logged out, they log in now; mining is refused during a scan.
    CHECK(page.Post("/api/force", Body({{"action", "dance"}}), json)->status == 400);
    auto force = page.Post("/api/force", Body({{"action", "shipments"}}), json);
    REQUIRE(force);
    CHECK(force->status == 202);
    CHECK(force->body.find("logging in now") != std::string::npos);
    auto nextVisit = Saved(state).NextVisit;
    REQUIRE(nextVisit);
    CHECK(*nextVisit >= utc::Now() - Minutes(1));
    CHECK(*nextVisit <= utc::Now());
    CHECK(client.Post("/api/scan", Body({{"hex", 26}}), json)->status == 202);
    CHECK(page.Post("/api/force", Body({{"action", "mining"}}), json)->status == 409);
    CHECK(page.Post("/api/force", Body({{"action", "artifacts"}}), json)->status == 202);
    CHECK(client.Delete("/api/scan")->status == 200);
    // A scan asked for with --mining yes keeps the Miner at work itself, so a forced mining visit is still refused.
    CHECK(client.Post("/api/scan", Body({{"hex", 26}, {"mining", true}}), json)->status == 202);
    REQUIRE(Saved(state).Scan);
    CHECK(Saved(state).Scan->Mining);
    auto minedScan = page.Post("/api/force", Body({{"action", "mining"}}), json);
    REQUIRE(minedScan);
    CHECK(minedScan->status == 409);
    CHECK(minedScan->body.find("keeps the Miner at work itself") != std::string::npos);
    CHECK(client.Delete("/api/scan")->status == 200);

    // A POST with no length is refused by the listener (411) and does nothing.
    {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(api);
        REQUIRE(connect(fd, (sockaddr *)&address, sizeof address) == 0);
        std::string request = "POST /api/update-ready HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
        REQUIRE(write(fd, request.data(), request.size()) == (ssize_t)request.size());
        std::string answer;
        char buffer[4096];
        for (ssize_t read = 0; (read = ::read(fd, buffer, sizeof buffer)) > 0;) answer.append(buffer, read);
        close(fd);
        CHECK(answer.rfind("HTTP/1.1 411", 0) == 0);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(!service::TestHolding());

    // A login due (the cancelled scan asked for one now) is a visit about to start: not ready.
    auto due = client.Post("/api/update-ready", "", "text/plain");
    REQUIRE(due);
    CHECK(!service::Json::parse(due->body).at("ready").get<bool>());
    CHECK(!service::TestHolding());
    service::SetTestNextLogin(utc::Now() + Minutes(30));

    // Nothing due, planned or flying: ready at once, and the service holds its logins.
    auto ready = client.Post("/api/update-ready", "", "text/plain");
    REQUIRE(ready);
    CHECK(ready->status == 200);
    CHECK(service::Json::parse(ready->body).at("ready").get<bool>());
    CHECK(service::TestHolding());

    auto index = page.Get("/");
    REQUIRE(index);
    CHECK(index->body.find("Home Star") != std::string::npos);
    CHECK(page.Get("/art/play.png")->status == 200);
    CHECK(page.Get("/art/..%2Fhome.png")->status == 404);
    CHECK(page.Get("/api/home")->body.find("\"none\"") != std::string::npos);
    fs::create_directories(captures / "live");
    std::ofstream(captures / "live" / "home.json") << "{\"live\":true}";
    auto home = page.Get("/api/home");
    REQUIRE(home);
    CHECK(home->status == 200);
    std::string mtime = home->get_header_value("X-Home-Mtime");
    CHECK(home->get_header_value("X-Home-File") == "home.json");
    CHECK(page.Get("/api/home?file=home.json&mtime=" + mtime)->status == 204);
}
