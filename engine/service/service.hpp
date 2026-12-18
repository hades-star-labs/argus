// `serve --state <folder> --out <folder> [--viewer <folder>] [--api <port>] [--view <port>] [--plan <folder>]
// [--dry-run yes] [--idle yes]`: the pilot as one long-running service for the home account's home star. It takes
// requests over an HTTP API (--api, default 7300) and serves the live home star viewer (--view, default 7200, from the
// files in --viewer). `argus service` is its client. With --control <fd>, argus-service, which runs it, drives it over
// the control link on that descriptor too (protocol/README.md).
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
// The allow list (tap.hpp) bounds everything it sends.
#pragma once

#include "callbacks.hpp"
#include "utc.hpp"

#include <optional>
#include <string>

namespace hades::pilot::service {

// With controlFd, the service is also driven over the control link on that descriptor (control_link.hpp).
int Serve(const std::string &state, const std::string &outFolder, const std::string &viewerFolder, int apiPort,
          int viewPort, bool dryRun, bool idle, Callbacks &callbacks, std::optional<int> controlFd = std::nullopt);

// `serve --driven yes --control <fd>` (service_driven.cpp): no loop of its own; each piece of work is asked for over
// the control link, which argus-service drives.
int Driven(const std::string &state, const std::string &outFolder, bool dryRun, Callbacks &callbacks, int controlFd);

inline constexpr int DefaultApiPort = 7300;
inline constexpr int DefaultViewPort = 7200;

// For the tests: the HTTP sides alone on a state folder, and the flags the API sets.
void TestServeHttp(const std::string &state, const std::string &viewer, const std::string &outFolder, int apiPort,
                   int viewPort);
bool TestStopping();
// Drops a piece of work the driven service was asked for, which no loop runs in the tests.
void TestClearDrivenWork();
void SetTestStopping(bool value);
bool TestHolding();
void SetTestHolding(bool value);
void SetTestNextLogin(utc::Time value);

}  // namespace hades::pilot::service
