// The service's state, shared by its loop (service.cpp) and its HTTP sides (service_http.cpp), as one partial class
// shares it in C#.
#pragma once

#include "scan_plan.hpp"
#include "service_state.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace hades::pilot::service::parts {

inline const Ticks HoldLongest = utc::Minutes(10);

extern std::recursive_mutex lock;
extern ServiceRequests requests;
extern std::string requestsPath;
// The scan under way, which the scan job fills as it goes (holding ::hades::pilot::scan::progressLock while it does;
// readers hold it too).
extern std::shared_ptr<::hades::pilot::scan::ScanProgress> scan;
// The last scan once it is over, for its alerts, until another scan is asked for or cancelled.
extern std::shared_ptr<::hades::pilot::scan::ScanProgress> lastScan;
extern Time nextLogin;
extern std::string activity;
extern std::atomic<bool> inGame;
extern std::atomic<bool> holding;
// A hold for an update lapses at this time if no restart came.
extern Time holdUntil;
extern std::atomic<int> changes;
extern std::atomic<bool> idle;

// The next login, kept in service.json as well, so a restarted service logs in when this one would have. Called with
// the lock held or not.
void LoginAt(Time when);
// A request changed: saved, and the loop woken; with interrupt, the login under way ends too.
void ChangeRequests(const std::function<void(ServiceRequests &)> &change, bool interrupt);
void StartHttp(int apiPort, int viewPort, const std::string &viewerFolder, const std::string &outFolder);
// The answer to an operation of the control link (control_link.hpp) other than hello: status, as GET /api/status
// gives it, and stop, which ends the login under way. Anything else is refused.
Json ControlAnswer(const std::string &op, const Json &ask);

}  // namespace hades::pilot::service::parts
