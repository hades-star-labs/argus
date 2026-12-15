// The next scan of the account's scan plan, for the home star viewer's dimmed preview of it and the requirements shown
// when it is clicked (tooling/watcher/ScanPreview.cs). The plan is the schedule in the --plan folder: schedule.json
// lists the scans from scan 5 on as [type, hex, scanner level, hex a new scanner is built in first, or null], the type
// P for a planet, B a Cerberus base, E empty and A the Blue Star anomaly. The next scan is the first whose hex is
// neither explored nor being scanned. What it needs follows the game's own rules (see scan_preview.cpp).
#pragma once

#include "game.hpp"
#include "service_state.hpp"
#include "utc.hpp"

#include <optional>
#include <string>

namespace hades::watcher::scan_preview {

// The scan job's plan for a hex: the counter it finishes on, when, and whether it has started.
struct Planned {
    int Hex = 0;
    int Counter = 0;
    std::optional<utc::Time> FinishAt;
    bool Started = false;
};

// planned: the scan job's latest plan. Its hex stays the next scan while it is being scanned, and is shown as the plan
// reveals it rather than at the counter now. Null JSON for none.
service::Json Next(game::Object *system, game::Object *player, const std::optional<std::string> &planFolder,
                   const std::optional<Planned> &planned = std::nullopt);

}  // namespace hades::watcher::scan_preview
