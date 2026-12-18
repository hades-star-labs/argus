// The control link (control_link.hpp, protocol/README.md): each sample in protocol/samples answered as it says, and the
// link itself over a socket pair, asks answered in order and the pilot's log lines sent as events.
#include <doctest.h>

#include "control_link.hpp"
#include "log.hpp"
#include "service.hpp"
#include "service_parts.hpp"

#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace hades::pilot;
using service::Json;
namespace fs = std::filesystem;

namespace {

Json Sample(const std::string &name) {
    const char *folder = std::getenv("HADES_PROTOCOL");
    REQUIRE_MESSAGE(folder, "HADES_PROTOCOL names the protocol folder");
    std::ifstream in(fs::path(folder) / "samples" / (name + ".json"));
    REQUIRE_MESSAGE(in, "no sample " << name);
    return Json::parse(in);
}

// The same keys as the sample's, each holding the same kind of value.
void CheckShape(const Json &got, const Json &want) {
    REQUIRE(got.is_object());
    for (const auto &[key, value] : want.items()) {
        REQUIRE_MESSAGE(got.contains(key), "no " << key << " in " << got.dump());
        bool numbers = got.at(key).is_number() && value.is_number();
        CHECK_MESSAGE((numbers || got.at(key).type() == value.type()), key << " is " << got.at(key).type_name());
    }
}

// One line from the socket, waiting at most five seconds.
std::string ReadLine(int fd, std::string &buffer) {
    for (;;) {
        if (size_t end = buffer.find('\n'); end != std::string::npos) {
            std::string line = buffer.substr(0, end);
            buffer.erase(0, end + 1);
            return line;
        }
        pollfd wait{fd, POLLIN, 0};
        REQUIRE_MESSAGE(poll(&wait, 1, 5000) == 1, "nothing came on the link");
        char chunk[4096];
        ssize_t got = read(fd, chunk, sizeof chunk);
        REQUIRE(got > 0);
        buffer.append(chunk, (size_t)got);
    }
}

}  // namespace

TEST_CASE("TheControlLinksSamplesAreAnsweredAsTheySay") {
    for (const char *name : {"hello", "unknown", "not-an-ask"}) {
        Json sample = Sample(name);
        CHECK_MESSAGE(*service::link::Answer(sample.at("ask"), service::parts::ControlAnswer) == sample.at("answer"),
                      name);
    }
    Json stop = Sample("stop");
    service::SetTestStopping(false);
    CHECK(*service::link::Answer(stop.at("ask"), service::parts::ControlAnswer) == stop.at("answer"));
    CHECK_MESSAGE(service::TestStopping(), "stop ends the login under way");
    service::SetTestStopping(false);
    Json status = Sample("status");
    Json answer = *service::link::Answer(status.at("ask"), service::parts::ControlAnswer);
    CHECK(answer.at("id") == status.at("answer").at("id"));
    CheckShape(answer.at("answer"), status.at("answer").at("answer"));
    CheckShape(answer.at("answer").at("duties"), status.at("answer").at("answer").at("duties"));
}

// The driven service's answers (service_driven.cpp) that need no login: as the samples say, and work asked for while
// other work waits refused.
TEST_CASE("TheDrivenServiceAnswersAsTheSamplesSay") {
    auto answer = [](const Json &ask) { return service::link::Answer(ask, service::parts::DrivenAnswer); };
    for (const char *name : {"duties", "force-logged-out", "note", "scan-end", "stop-idle", "unknown"}) {
        Json sample = Sample(name);
        std::optional<Json> got = answer(sample.at("ask"));
        REQUIRE_MESSAGE(got, name);
        CHECK_MESSAGE(*got == sample.at("answer"), name << ": " << got->dump());
    }
    Json progress = Sample("progress");
    std::optional<Json> got = answer(progress.at("ask"));
    REQUIRE(got);
    CHECK(*got == progress.at("answer"));

    // Work is answered when it is over: nothing now. More work while it waits is refused.
    CHECK_FALSE(answer(Sample("visit").at("ask")));
    Json busy = Sample("busy");
    CHECK(*answer(busy.at("ask")) == busy.at("answer"));
    service::TestClearDrivenWork();
}

// The link is started once a process, so one test covers it.
TEST_CASE("TheControlLinkAnswersInOrderAndSendsTheLog") {
    int ends[2];
    REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, ends) == 0);
    service::link::Start(ends[1], service::parts::ControlAnswer);
    std::string asks = "{\"id\": 7, \"op\": \"hello\"}\nnot json\n\n{\"id\": 8, \"op\": \"dance\"}\n";
    REQUIRE(write(ends[0], asks.data(), asks.size()) == (ssize_t)asks.size());
    std::string buffer;
    std::vector<Json> answers;
    while (answers.size() < 3) {
        Json line = Json::parse(ReadLine(ends[0], buffer));
        if (!line.contains("event")) answers.push_back(line);
    }
    CHECK(answers[0] == Json{{"id", 7}, {"answer", {{"protocol", service::link::ProtocolVersion}}}});
    CHECK(answers[1] == Sample("not-an-ask").at("answer"));
    CHECK(answers[2] == Json::parse(R"({"id": 8, "error": "no operation dance"})"));

    log::Line("control link test: a line of the log");
    Json want = Sample("log-event");
    for (;;) {
        Json event = Json::parse(ReadLine(ends[0], buffer));
        CheckShape(event, want);
        if (event.at("line").get<std::string>().ends_with("control link test: a line of the log")) break;
    }
    close(ends[0]);
}
