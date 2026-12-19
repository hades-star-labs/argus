// The pilot's service state, shared by the scan's side (service.cpp) and the work argus-service asks for
// (service_driven.cpp).
#pragma once

#include "callbacks.hpp"
#include "scan_plan.hpp"
#include "service_state.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace hades::pilot::service::parts {

extern std::recursive_mutex lock;
// The scan under way, which the scan job fills as it goes (holding ::hades::pilot::scan::progressLock while it does;
// readers hold it too).
extern std::shared_ptr<::hades::pilot::scan::ScanProgress> scan;
// The last scan once it is over, for its alerts, until another scan is asked for or cancelled.
extern std::shared_ptr<::hades::pilot::scan::ScanProgress> lastScan;
extern std::atomic<bool> inGame;
// What needs doing, for the metrics' alerts row, and the scan's room to steer (service.cpp). Called with the lock held.
Json Alerts();
Json Steering(Time now);

// One stretch of a scan, from logging in until the scan is over or the login is taken: the scan job's result, why the
// connection ended, whether the hex is revealed, and whether the service asked it to end (stopping).
struct ScanStretched {
    int result = 0;
    std::optional<int> stopReason;
    bool revealed = false;
    bool interrupted = false;
};
ScanStretched ScanStretch(const std::string &state, const std::string &outFolder, const ScanSettings &settings,
                          bool shipments, const std::shared_ptr<::hades::pilot::scan::ScanProgress> &progress,
                          bool dryRun, Callbacks &callbacks);

// The answer to an operation of the control link (control_link.hpp) other than hello: status, as GET /api/status
// gives it, and stop, which ends the login under way. Anything else is refused.
// The driven service's answer (service_driven.cpp): progress, duties, stop, force, note and scan-end at once, and the
// work (visit, scan, watch) later, when it is over.
std::optional<Json> DrivenAnswer(const std::string &op, const Json &ask);

}  // namespace hades::pilot::service::parts
