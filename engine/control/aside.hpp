// Work on a copy of the star on a thread of its own, for the scan job's planning.
#pragma once

#include "game.hpp"
#include "scan_plan.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <memory>

#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace hades::pilot::scan {

using namespace std::chrono_literals;

// Any work on a copy of the star, on a thread of its own below the client's priority (ScanJob.Aside). Dropped, it is
// stopped at the copy's next tick and waited for (scan::PlanStopped), so no work outlives the login that started it.
template <typename T>
class Aside {
public:
    template <typename F>
    explicit Aside(F make) : stop_(std::make_shared<std::atomic<bool>>(false)) {
        auto promise = std::make_shared<std::promise<T>>();
        result_ = promise->get_future();
        game::GameThread([promise, stop = stop_, make = std::move(make)]() mutable {
            setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);
            scan::SetPlanStop(stop.get());
            try {
                promise->set_value(make());
            } catch (...) {
                promise->set_exception(std::current_exception());
            }
            scan::SetPlanStop(nullptr);
        }).detach();
    }
    Aside(const Aside &) = delete;
    Aside &operator=(const Aside &) = delete;
    ~Aside() {
        *stop_ = true;
        while (!Completed()) game::Sleep(1ms);
    }
    // Once Get has taken the result the work is over, and the future holds no state to ask.
    bool Completed() const { return !result_.valid() || result_.wait_for(0s) == std::future_status::ready; }
    // Throws what the work threw. Waits as the layer waits (game::Sleep), not blocked in native code.
    T Get() {
        while (!Completed()) game::Sleep(1ms);
        return result_.get();
    }

private:
    std::shared_ptr<std::atomic<bool>> stop_;
    std::future<T> result_;
};

}  // namespace hades::pilot::scan
