// A player's home star as the watcher reads it (tooling/capture/HomeStar.cs): its hex numbers, and, with the live
// view, its random counter and what each sector is.
//
// Hex numbers follow the home star map: ring 1 is 1 to 6, ring 2 is 7 to 18 and ring 3 is 19 to 36, each counted
// clockwise from the hex straight above the star, with the hexes where LogicSector.GetCenterPosition places them
// (world y up, as the client draws the map). A home star holds every hex within 3 of the star.
#pragma once

#include "game_objects.hpp"

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hades::watcher::home_star {

namespace game = hades::game;
using game::Object;
using objects::Vector2;
using Hex = std::pair<int, int>;

// 0 for a hex outside a home star.
int Number(int q, int r);
std::optional<Hex> Cell(int number);

// The sector table rows the star's revealed sectors use, which a reveal's draw passes over
// (LogicSector.ExpandYellowStarSectorWithLowestAvailableSectorData).
std::set<int> SectorsInUse(Object *system);
// The random counter (LogicSolarSystem.m_planetGenerationSeed): it goes up by one at every CreateNewRandom, and the
// draw that follows is seeded with it. A scan draws once when it finishes, so what a sector becomes depends only on
// the counter then.
int Counter(Object *system);
game::Refs ScannersScanning(Object *system);
std::string SectorType(Object *sector);
game::Refs Planets(Object *system, int q, int r);
// The point a planet in hex (q, r) is steered toward: the centre of one other hex; the corner the hex shares with two
// others, where three hexes that all touch meet, at the average of their centres (none when they do not all touch);
// or, for three hexes or more, the average of their centres.
std::optional<Vector2> Toward(Object *system, int q, int r, const std::vector<Hex> &hexes);
// The position of the star's first planet of a type, or none.
std::optional<Vector2> PlanetPosition(Object *system, const std::string &planetType);
// The Blue Star anomaly's position when it is in hex (q, r), or none.
std::optional<Vector2> AnomalyIn(Object *system, int q, int r);
// The position of a Cerberus base in hex (q, r), or none.
std::optional<Vector2> BaseIn(Object *system, int q, int r);
// The distance to a point from the hex's planet of that type (any planet with no type), or, when the hex holds no
// such planet, from its Blue Star anomaly, or else its Cerberus base; none when it holds none of them.
std::optional<double> TargetDistance(Object *system, int q, int r, const std::optional<std::string> &planetType,
                                     Vector2 target);
// The sector's type, then where its planets and its first asteroid field sit against the sector's centre.
std::string Revealed(Object *system, int q, int r);
// How far the hex's asteroid fields are from a smiley face around its centre (FaceScore); none when the hex holds a
// planet or FaceScore has none.
std::optional<double> Face(Object *system, int q, int r);
std::optional<double> FaceScore(const std::vector<double> &angles);
std::optional<double> Smile(Object *system, int q, int r);
std::optional<double> SmileScore(const std::vector<double> &angles);
// The star saved with its server-only fields and loaded into a new one, at the same subtick, with a listener as the
// client gives every star.
Object *Copy(Object *system);
// Sends a command to a copy of the star as the client and then the server would (Program.CopySender in
// watcher/MiningDuty.cs): the client's checks (ClientApplication.SendClientCommand), the server's preparation
// (ServerInit, which fills in what only the server knows, such as a loadout's module levels from the player's record),
// then the command scheduled for the copy's next tick. The commands change only the copy. The copy and the player must
// outlive the sender.
std::function<bool(Object *command)> CopySender(Object *copy, Object *player);

}  // namespace hades::watcher::home_star
