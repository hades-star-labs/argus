#include "control_link.hpp"

#include "log.hpp"

#include <unistd.h>

#include <cerrno>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

namespace hades::pilot::service::link {

namespace {

std::mutex lock;
std::condition_variable ready;
// Lines to write, each with whether it is an event, which may be dropped.
std::deque<std::pair<std::string, bool>> queued;
size_t events = 0;
int dropped = 0;
bool started = false;

void Queue(std::string line, bool event) {
    {
        std::lock_guard guard(lock);
        if (!started) return;
        if (event && events >= QueueLongest) {
            dropped++;
            return;
        }
        if (event) events++;
        queued.emplace_back(std::move(line), event);
    }
    ready.notify_one();
}

void LogEvent(const std::string &line) { Queue(Json{{"event", "log"}, {"line", line}}.dump(), true); }

bool WriteAll(int fd, const std::string &text) {
    size_t done = 0;
    while (done < text.size()) {
        ssize_t written = ::write(fd, text.data() + done, text.size() - done);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return false;
        done += (size_t)written;
    }
    return true;
}

void Writer(int fd) {
    for (;;) {
        std::string line;
        {
            std::unique_lock guard(lock);
            ready.wait(guard, [] { return !queued.empty() || dropped > 0; });
            if (dropped > 0 && events < QueueLongest) {
                line = Json{{"event", "dropped"}, {"lines", dropped}}.dump();
                dropped = 0;
            } else {
                auto [text, event] = std::move(queued.front());
                queued.pop_front();
                if (event) events--;
                line = std::move(text);
            }
        }
        if (!WriteAll(fd, line + "\n")) {
            log::Line("LOCAL: the control link could not be written; it is closed");
            return;
        }
    }
}

void Reader(int fd, const Handler &handle) {
    std::string buffer;
    char chunk[4096];
    for (;;) {
        ssize_t got = ::read(fd, chunk, sizeof chunk);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) {
            log::Line("the control link was closed by the service");
            return;
        }
        buffer.append(chunk, (size_t)got);
        for (size_t end; (end = buffer.find('\n')) != std::string::npos;) {
            std::string line = buffer.substr(0, end);
            buffer.erase(0, end + 1);
            if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
            Json ask;
            try {
                ask = Json::parse(line);
            } catch (const Json::exception &) {
                ask = nullptr;
            }
            if (std::optional<Json> answer = Answer(ask, handle)) Queue(answer->dump(), false);
        }
    }
}

}  // namespace

std::optional<Json> Answer(const Json &ask, const Handler &handle) {
    if (!ask.is_object() || !ask.contains("id") || !ask.at("id").is_number_integer()) {
        return Json{{"id", nullptr}, {"error", "an ask is an object with a numeric id"}};
    }
    Json answer = {{"id", ask.at("id")}};
    std::string op = ask.contains("op") && ask.at("op").is_string() ? ask.at("op").get<std::string>() : "";
    try {
        if (op == "hello") {
            answer["answer"] = {{"protocol", ProtocolVersion}};
        } else {
            std::optional<Json> given = handle(op, ask);
            if (!given) return std::nullopt;
            answer["answer"] = std::move(*given);
        }
    } catch (const std::exception &error) {
        answer.erase("answer");
        answer["error"] = error.what();
    }
    return answer;
}

void Reply(const Json &id, const Json &answer) { Queue(Json{{"id", id}, {"answer", answer}}.dump(), false); }

void Refuse(const Json &id, const std::string &why) { Queue(Json{{"id", id}, {"error", why}}.dump(), false); }

void Start(int fd, Handler handle) {
    {
        std::lock_guard guard(lock);
        if (started) throw std::logic_error("the control link is started already");
        started = true;
    }
    log::AddListener(LogEvent);
    std::thread(Writer, fd).detach();
    std::thread(Reader, fd, std::move(handle)).detach();
}

}  // namespace hades::pilot::service::link
