#include "log.hpp"

#include <array>
#include <atomic>

#include <ctime>
#include <deque>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>

namespace hades::pilot::log {

namespace {

constexpr size_t RecentKept = 2000;

std::mutex lock;
std::deque<std::string> recent;
int firstRecent = 0;
std::optional<std::string> folder;

Sink sink = nullptr;

thread_local int quiet = 0;
thread_local std::vector<std::string> *held = nullptr;

void Append(const std::string &path, const std::string &line) {
    std::ofstream file(path, std::ios::app);
    file << line << '\n';
}

}  // namespace

std::string Now() {
    std::time_t now = std::time(nullptr);
    std::tm utc{};
    gmtime_r(&now, &utc);
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%d %H:%M:%SZ", &utc);
    return text;
}

namespace {
std::array<std::atomic<Listener>, MaxListeners> listeners{};
}  // namespace

void AddListener(Listener to) {
    for (auto &slot : listeners) {
        Listener empty = nullptr;
        if (slot.compare_exchange_strong(empty, to)) return;
    }
    throw std::logic_error("the log has room for no more listeners");
}

void Line(const std::string &text, bool fromClient) {
    if (quiet > 0) return;
    if (held) {
        held->push_back(text);
        return;
    }
    std::string line = Now() + " " + text;
    if (!fromClient) {
        for (auto &slot : listeners) {
            if (Listener to = slot.load()) to(line);
        }
    }
    std::lock_guard guard(lock);
    if (sink) {
        sink(line.c_str(), fromClient);
    } else {
        std::cout << line << std::endl;
    }
    if (!fromClient) {
        recent.push_back(line);
        if (recent.size() > RecentKept) {
            recent.pop_front();
            firstRecent++;
        }
    }
    if (!folder) return;
    Append(*folder + "/watcher.log", line);
    if (text.find("PROBLEM:") != std::string::npos) Append(*folder + "/problems.log", line);
}

void SetSink(Sink to) {
    std::lock_guard guard(lock);
    sink = to;
}

void SetFolder(std::optional<std::string> to) {
    std::lock_guard guard(lock);
    folder = std::move(to);
}

std::optional<std::string> Folder() {
    std::lock_guard guard(lock);
    return folder;
}

int Count() {
    std::lock_guard guard(lock);
    return firstRecent + (int)recent.size();
}

std::pair<int, std::vector<std::string>> Since(int since) {
    std::lock_guard guard(lock);
    int from = std::max(since, firstRecent) - firstRecent;
    return {firstRecent + (int)recent.size() - 1,
            {recent.begin() + std::min<size_t>(from, recent.size()), recent.end()}};
}

Quiet::Quiet() { quiet++; }
Quiet::~Quiet() { quiet--; }

Hold::Hold(std::vector<std::string> &into) : outer_(held) { held = &into; }
Hold::~Hold() { held = outer_; }

}  // namespace hades::pilot::log
