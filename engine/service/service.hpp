// `serve --state <folder> --out <folder> [--viewer <folder>] [--api <port>] [--view <port>] [--plan <folder>]
// [--dry-run yes] [--idle yes]`: the watcher as one long-running service for the watching account's home star
// (tooling/watcher/Service.cs and ServiceHttp.cs). It takes requests over an HTTP API (--api, default 7300) and serves
// the live home star viewer (--view, default 7200, from the files in --viewer). `watch.sh` is its client.
//
// What it does, by what it has been asked (ServiceRequests, kept in <state>/service.json):
// - Outside a scan it visits: logs in, works as a mining visit does (mine_job.cpp: the Miner, shipment runs, artifact
//   trips, the Shipment Drone, research, each as its duty switch allows) and logs out. The mining switch counts at
//   once: a visit under way gives the Miner no further program once it is off. The next visit comes about an hour on,
//   or sooner when research finishes (policy::NextVisit).
// - With a scan asked for it holds the login as the scan job does (scan_job.cpp), until the hex is revealed: no mining
//   unless the scan was asked for with --mining yes, when the scan job keeps the Miner at work itself, and the scan's
//   own rules for artifacts. When the account is taken, by the phone or a pause, it logs back in 5 minutes before the
//   next planned roll or 15 before the finish (policy::ScanReturn). The reveal ends the scan, and visits go on.
// - A pause logs out now and stays out until it ends; during a scan it ends early, in time for the next roll.
// - --dry-run sends nothing that changes the game; --idle never logs in (the API and the viewer only).
// Root CLAUDE.md rule 8 and the allow list (tap.hpp) bound everything it sends.
#pragma once

#include "callbacks.hpp"
#include "utc.hpp"

#include <string>

namespace hades::watcher::service {

int Serve(const std::string &state, const std::string &outFolder, const std::string &viewerFolder, int apiPort,
          int viewPort, bool dryRun, bool idle, Callbacks &callbacks);

inline constexpr int DefaultApiPort = 7300;
inline constexpr int DefaultViewPort = 7200;

// For the tests (tooling/watcher-tests/TestAccess.cs): the HTTP sides alone on a state folder, and the flags the API
// sets.
void TestServeHttp(const std::string &state, const std::string &viewer, const std::string &outFolder, int apiPort,
                   int viewPort);
bool TestStopping();
void SetTestStopping(bool value);
bool TestHolding();
void SetTestHolding(bool value);
void SetTestNextLogin(utc::Time value);

}  // namespace hades::watcher::service
