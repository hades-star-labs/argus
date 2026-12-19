// `serve --state <folder> --out <folder> --control <fd> [--plan <folder>] [--dry-run yes]`: the pilot as the
// service's worker for the home account's home star. argus-service runs it, keeps the requests and decides when to log
// in (internal/scheduler), and asks over the control link on that descriptor (protocol/README.md) for each piece of
// work, which the pilot does on its main thread, one at a time:
// - a visit: logs in, works as a mining visit does (mine_job.cpp: the Miner, shipment runs, artifact trips, the
//   Shipment Drone, research, each as its duty switch allows) and logs out. The mining switch counts at once: a visit
//   under way gives the Miner no further program once it is off.
// - a scan stretch: holds the login as the scan job does (scan_job.cpp) until the hex is revealed or the login is
//   taken; the scan's progress is kept across stretches until the service says the scan is over.
// - a Quantum Star watch, or a read of its flare-up timers (qs_watch.cpp).
// --dry-run sends nothing that changes the game. The allow list (tap.hpp) bounds everything it sends.
#pragma once

#include "callbacks.hpp"

#include <string>

namespace hades::pilot::service {

int Serve(const std::string &state, const std::string &outFolder, bool dryRun, Callbacks &callbacks, int controlFd);

// For the tests: whether a stop was asked for, and dropping work no loop runs there.
bool TestStopping();
void SetTestStopping(bool value);
void TestClearDrivenWork();

}  // namespace hades::pilot::service
