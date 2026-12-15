// The watcher's log, its PROBLEM and LOCAL markers, and how the callbacks report the client library's errors and
// exceptions and the end of a connection (tooling/watcher-tests/LoggingTests.cs).
#include <doctest.h>

#include "callbacks.hpp"
#include "log.hpp"

#include <filesystem>
#include <fstream>
#include <random>
#include <regex>
#include <sstream>

namespace {

namespace log = hades::watcher::log;
using hades::watcher::Callbacks;
namespace fs = std::filesystem;

// Each test logs to a folder of its own, and puts the log's folder back after.
struct LogFolder {
    fs::path folder;
    std::optional<std::string> saved = log::Folder();
    LogFolder() {
        std::random_device random;
        folder =
            fs::temp_directory_path() / ("watcher-tests-log-" + std::to_string(random()) + std::to_string(random()));
        fs::create_directories(folder);
        log::SetFolder(folder.string());
    }
    ~LogFolder() {
        log::SetFolder(saved);
        fs::remove_all(folder);
    }
    std::string Read(const char *name) const {
        std::ifstream file(folder / name);
        std::stringstream text;
        text << file.rdbuf();
        return text.str();
    }
};

bool Has(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

}  // namespace

TEST_CASE("EveryLineGoesToTheLogWithItsTimeInUtc") {
    LogFolder logs;
    log::Line("hello");
    CHECK(std::regex_match(logs.Read("watcher.log"), std::regex(R"(\d{4}-\d\d-\d\d \d\d:\d\d:\d\dZ hello\n)")));
    CHECK(logs.Read("problems.log") == "");
}

// A plan made only to be compared holds its lines back; a forecast inside it stays silent.
TEST_CASE("HeldLinesWaitForTheCallerAndQuietOnesAreDropped") {
    LogFolder logs;
    std::vector<std::string> held;
    {
        log::Hold hold(held);
        log::Line("no reachable finish on the counter asked for");
        {
            log::Quiet quiet;
            log::Line("speed-up: programming the Miner to mine hex 4, hex 7");
        }
    }
    log::Line("after");
    CHECK(held == std::vector<std::string>{"no reachable finish on the counter asked for"});
    CHECK_FALSE(Has(logs.Read("watcher.log"), "no reachable finish"));
    CHECK_FALSE(Has(logs.Read("watcher.log"), "speed-up"));
    CHECK(Has(logs.Read("watcher.log"), "after"));
}

TEST_CASE("ProblemsAlsoGoToTheProblemsLog") {
    LogFolder logs;
    log::Line("PROBLEM: the game skipped X as invalid");
    CHECK(Has(logs.Read("watcher.log"), "PROBLEM: the game skipped X as invalid"));
    CHECK(Has(logs.Read("problems.log"), "PROBLEM: the game skipped X as invalid"));
}

TEST_CASE("LocalHiccupsStayOutOfTheProblemsLog") {
    LogFolder logs;
    log::Line("LOCAL: the shipment plan for 16 shipments ran out of time; planning for 14");
    CHECK(Has(logs.Read("watcher.log"), "LOCAL:"));
    CHECK(logs.Read("problems.log") == "");
}

TEST_CASE("WithoutAFolderNothingIsWritten") {
    LogFolder logs;
    log::SetFolder(std::nullopt);
    log::Line("PROBLEM: nowhere to go");
    CHECK_FALSE(fs::exists(logs.folder / "watcher.log"));
}

TEST_CASE("ExceptionTextIsRecognisedByItsTypeName") {
    const std::pair<const char *, bool> cases[] = {
        {"System.ObjectDisposedException: Cannot access a disposed object.\nObject name: "
         "'System.Net.Sockets.NetworkStream'.\n   at Logic.TcpConnection.StartSendingMessage(LogicMessage msg)",
         true},
        {"System.Exception", true},
        {"System.IO.IOException: Broken pipe", true},
        {"Received solar system data [system id=1]", false},
        {"Exception handling is off", false},
        {"an Exception: in prose", false},
        {"", false},
    };
    for (auto [message, expected] : cases) {
        CAPTURE(message);
        CHECK(Callbacks::IsException(message) == expected);
    }
}

TEST_CASE("ClientLibraryErrorsAreProblems") {
    LogFolder logs;
    Callbacks(logs.folder.string()).DebugError("Unable to expand yellow star sector");
    CHECK(Has(logs.Read("problems.log"),
              "PROBLEM: the client library reported an error: Unable to expand yellow star sector"));
}

TEST_CASE("ClientLibraryExceptionsAreProblemsAndOtherMessagesAreNot") {
    LogFolder logs;
    Callbacks callbacks(logs.folder.string());
    callbacks.DebugLogMessage("System.ObjectDisposedException: Cannot access a disposed object.");
    callbacks.DebugLogMessage("an ordinary message");
    CHECK(Has(logs.Read("problems.log"),
              "PROBLEM: the client library logged an exception: "
              "System.ObjectDisposedException: Cannot access a disposed object."));
    CHECK_FALSE(Has(logs.Read("problems.log"), "an ordinary message"));
    CHECK(Has(logs.Read("watcher.log"), "an ordinary message"));
}

// A command the client refuses is one the watcher built wrong: its own error, LOCAL. A failed jump comes from the game.
TEST_CASE("ARefusedCommandIsLocalAndAFailedJumpAProblem") {
    LogFolder logs;
    Callbacks callbacks(logs.folder.string());
    callbacks.OnCommandFailed("TID_CMD_FAILED_SS");
    callbacks.OnShipJumpFailed(7);
    std::string problems = logs.Read("problems.log");
    CHECK(Has(logs.Read("watcher.log"), "LOCAL: the client refused a command:"));
    CHECK_FALSE(Has(problems, "the client refused a command"));
    CHECK(Has(problems, "PROBLEM: a ship's jump failed, code 7"));
}

TEST_CASE("TheFirstReasonForLosingTheConnectionIsKeptUntilReset") {
    LogFolder logs;
    Callbacks callbacks(logs.folder.string());
    callbacks.OnServerConnectionLost(106);
    callbacks.OnServerConnectionLost(-1);
    CHECK(callbacks.LostReason() == std::optional<int>(106));
    callbacks.Reset();
    CHECK_FALSE(callbacks.LostReason());
}
