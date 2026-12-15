// The watcher's log (tooling/watcher/WatcherCallbacks.cs, Log). Every line goes to standard output with its time in
// UTC, and, once a mode has set a folder, to watcher.log there; a line holding "PROBLEM:" also goes to problems.log.
// Problems are trouble talking to the server or the client library; the watcher's own errors carry "LOCAL:" instead
// (outcomes.hpp).
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hades::watcher::log {

void Line(const std::string &text, bool fromClient = false);

// The recordings folder, or none: a container's own log goes with the container.
void SetFolder(std::optional<std::string> folder);
std::optional<std::string> Folder();

// How many lines the watcher has logged, and those numbered from `since` on that are still kept, with the number of
// the last, for the service's API. The client library's own lines are not counted.
int Count();
std::pair<int, std::vector<std::string>> Since(int since);

// While one is open on a thread, that thread's lines are dropped: a forecast run on a copy of the star would otherwise
// log what the copy does as if the watcher had done it.
class Quiet {
public:
    Quiet();
    ~Quiet();
    Quiet(const Quiet &) = delete;
    Quiet &operator=(const Quiet &) = delete;
};

// While one is open on a thread, that thread's lines go to `into` instead, for the caller to log or drop once it knows
// which of several tries it keeps. A Quiet inside it still drops them.
class Hold {
public:
    explicit Hold(std::vector<std::string> &into);
    ~Hold();
    Hold(const Hold &) = delete;
    Hold &operator=(const Hold &) = delete;

private:
    std::vector<std::string> *outer_;
};

// Where each line goes in place of standard output, with whether it came from the client library; null for standard
// output. The temporary bridge sends lines to .NET's Console and the C# live view, as the C# Log does.
// Receives each of the pilot's own lines (not the client library's), stamped, besides the sink: the home star view's
// status panel registers one (home_live.cpp).
using Listener = void (*)(const std::string &line);
void SetListener(Listener listener);
using Sink = void (*)(const char *line, bool fromClient);
void SetSink(Sink sink);

// The time now as the log writes it: 2026-12-14 09:30:00Z.
std::string Now();

}  // namespace hades::watcher::log
