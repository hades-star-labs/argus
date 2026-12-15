// A shipment plan worked out on its own thread (PlanInBackground in watcher/MineJob.cs), so the client keeps ticking
// and answering the server: with shipment_plan::MaxShipments, and two fewer each time a search runs past PlanTime or
// shipment_plan::MemoryLimit. A developed star's plan takes from several minutes up to half an hour. Once the cancel
// flag is set it stops with no smaller plan and the task ends cancelled.
#pragma once

#include "game.hpp"
#include "shipment_plan.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hades::watcher::plan_background {

constexpr std::chrono::minutes PlanTime{30};

// A plan under way on its own thread. Its result, error and refit are written before the state leaves Running and
// read only after.
class Task {
public:
    enum class State { Running, Done, Faulted, Canceled };

    State Now() const { return state_.load(std::memory_order_acquire); }
    bool Completed() const { return Now() != State::Running; }
    bool Faulted() const { return Now() == State::Faulted; }
    bool Canceled() const { return Now() == State::Canceled; }
    // Blocks until the plan is over.
    void Wait() const;

    shipment_plan::Result Result;
    std::string Error;
    // The run chosen in another loadout: the transport and the loadout to put on it before the run flies.
    std::optional<std::pair<int, std::shared_ptr<game::Handle>>> Refit;

private:
    friend std::shared_ptr<Task> Start(std::vector<std::shared_ptr<game::Handle>> keep,
                                       std::shared_ptr<std::atomic<int>> cancel, std::function<void(Task &)> work);
    std::atomic<State> state_{State::Running};
    // The star copies the plan reads and its nodes come from, kept from the collector while the task lives.
    std::vector<std::shared_ptr<game::Handle>> keep_;
};

// Runs `work` on a new attached thread below the client's priority. `keep` stays alive with the task. A
// shipment_plan::Canceled thrown once `cancel` is set ends the task cancelled; any other exception faults it.
std::shared_ptr<Task> Start(std::vector<std::shared_ptr<game::Handle>> keep, std::shared_ptr<std::atomic<int>> cancel,
                            std::function<void(Task &)> work);

// The search with the retries above, on the calling thread; throws shipment_plan::Canceled once cancel is set.
shipment_plan::Result PlanWithRetries(game::Object *copy, int64_t playerId, const shipment_plan::DroneStaging *drone,
                                      const std::atomic<int> *cancel);

std::shared_ptr<Task> PlanInBackground(game::Object *copy, int64_t playerId,
                                       std::optional<shipment_plan::DroneStaging> drone = std::nullopt,
                                       std::shared_ptr<std::atomic<int>> cancel = nullptr);

}  // namespace hades::watcher::plan_background
