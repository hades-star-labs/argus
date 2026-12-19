// The pilot's live view of its account's home star, for the home star viewer. While the client is in its own home star,
// a replay recorder (replay.cpp) follows the star tick by tick, from a hook on LogicSolarSystem.Tick. The scan job
// ticks copies of the star too (home_star::Copy), which the hook tells apart by reference and leaves alone. About once
// a second <out>/live/home.json is rewritten whole (home_view.cpp): the last KeptSeconds of the replay, the player's
// resources, the star's buildings, scans and hexes, and the pilot's latest log lines. When a connection ends the file
// stays, marked not live, until the next one writes it.
//
// While the client is in a Quantum Star instead, a second recorder follows that star, and <out>/live/qs-view.json is
// written the same way: the replay and the log's lines, with no home state.
//
// It only reads the client's state: it sends nothing and changes nothing in the star.
#pragma once

#include "game.hpp"
#include "scan_preview.hpp"
#include "service_state.hpp"

#include <functional>
#include <optional>
#include <string>

namespace hades::pilot::home_live {

void Install();

// A new connection: what the viewer names as the file's source, such as the scan job and its session folder.
void Begin(game::Object *app, const std::string &outFolder, const std::string &source,
           std::optional<std::string> sessionFolder = std::nullopt);

// A line of the pilot's log, kept for the viewer's status panel.
void Note(const std::string &line);

// From the pilot's loop: writes the file when a second has passed since the last write.
void Flush();

// The connection is over: the file is written once more, not live, and kept, with what it last held. The same document
// goes into the login's session folder as home-<star id>.json, as capture's rebuild writes it there, for the metrics
// backfill to chart the star as each login ended.
void End();

// Writes the last document again, not live, with the log's latest lines, such as when a job's next visit is due.
void Rewrite();

// The scan plan's folder (serve --plan), for the document's next scan; none for none.
void SetPlanFolder(std::optional<std::string> folder);
std::optional<std::string> PlanFolder();

// A scan keeps the Miner at work to speed the counter up (the scan job's --mining yes), for the viewer's label.
void SetSpeedingUp(bool speedingUp);
bool SpeedingUp();

// The scan job's latest plan, for the preview to show its hex as the plan reveals it; none with no scan planned.
void SetPlannedScan(std::optional<scan_preview::Planned> planned);

// What the viewer may order in a star for its player (orders::Controls), given by the code that carries the orders out,
// which sits above this view; without it the documents carry no controls.
using ControlsSource = std::function<service::Json(game::Object *system, game::Object *player)>;
// Called once, at the program's start.
void SetControlsSource(ControlsSource source);
std::optional<scan_preview::Planned> PlannedScan();

}  // namespace hades::pilot::home_live
