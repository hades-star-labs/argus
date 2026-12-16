#include "plan_background.hpp"

#include "log.hpp"

#include <sys/resource.h>
#include <sys/syscall.h>
#include <thread>
#include <unistd.h>

namespace hades::pilot::plan_background {

void Task::Wait() const {
    while (!Completed()) ::hades::game::Sleep(std::chrono::milliseconds(10));
}

std::shared_ptr<Task> Start(std::vector<std::shared_ptr<game::Handle>> keep, std::shared_ptr<std::atomic<int>> cancel,
                            std::function<void(Task &)> work) {
    auto task = std::make_shared<Task>();
    task->keep_ = std::move(keep);
    game::GameThread([task, cancel, work = std::move(work)] {
        // Below the client's priority, as .NET's ThreadPriority.BelowNormal asks: a nicer value for this thread alone.
        setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 5);
        Task::State end = Task::State::Done;
        try {
            work(*task);
        } catch (const shipment_plan::Canceled &error) {
            if (cancel && cancel->load() != 0) {
                end = Task::State::Canceled;
            } else {
                task->Error = error.what();
                end = Task::State::Faulted;
            }
        } catch (const std::exception &error) {
            task->Error = error.what();
            end = Task::State::Faulted;
        }
        task->state_.store(end, std::memory_order_release);
    }).detach();
    return task;
}

shipment_plan::Result PlanWithRetries(game::Object *copy, int64_t playerId, const shipment_plan::DroneStaging *drone,
                                      const std::atomic<int> *cancel) {
    for (int most = shipment_plan::MaxShipments;; most -= 2) {
        try {
            return shipment_plan::Plan(copy, playerId, most, std::chrono::system_clock::now() + PlanTime, drone,
                                       cancel);
        } catch (const shipment_plan::Canceled &limit) {
            if ((cancel && cancel->load() != 0) || most <= 2) throw;
            // The failed search's table and queue are freed as it unwinds, before the next search measures its own.
            log::Line("LOCAL: the shipment plan for " + std::to_string(most) + " shipments " + limit.what() +
                      "; planning for " + std::to_string(most - 2));
        }
    }
}

std::shared_ptr<Task> PlanInBackground(game::Object *copy, int64_t playerId,
                                       std::optional<shipment_plan::DroneStaging> drone,
                                       std::shared_ptr<std::atomic<int>> cancel) {
    auto star = std::make_shared<game::Handle>(copy);
    return Start({star}, cancel, [star, playerId, drone, cancel](Task &task) {
        task.Result = PlanWithRetries(star->Get(), playerId, drone ? &*drone : nullptr, cancel.get());
    });
}

}  // namespace hades::pilot::plan_background
