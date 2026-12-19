// What the replay viewer draws, sampled from a star as it ticks (the members the pilot uses): the hex map and static
// objects once, the ship spawners as they come and go, then a frame every FrameTicks ticks holding each ship and rocket
// in flight, and an event log of the rockets' ends. Owners are written as indexes into the players list, because player
// IDs are 64-bit and lose precision as JavaScript numbers. The capture tool and the harness keep the C# recorder, with
// the members for rebuilt and simulated runs (commands, losses, notes, marks and rewinds), which the pilot does not
// use.
#pragma once

#include "game.hpp"
#include "service_state.hpp"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hades::pilot::replay {

using game::Object;
using service::Json;

constexpr int FrameTicks = 5;

// A planet's look: its AppearanceModels entry at AppearanceVariation, as ClientPlanet loads it; none for anything else.
std::optional<std::string> PlanetModel(Object *item);

class Recorder {
public:
    Recorder(Object *system, int startSubtick, int64_t localPlayerId, std::optional<std::string> localName);

    // Call once a tick.
    void Sample();
    // Forgets the frames before a time, keeping the last one, so a recorder left running holds a window of the latest
    // frames.
    void KeepFramesFrom(double seconds);
    // For a rebuilt match (rebuild.cpp), as capture's recorder: a ship gone, how (destroyed, jumped or expired, as
    // rebuild::HowLost tells), with the player who damaged it last (0: none), and a command the server confirmed, with
    // whether it ran.
    void Lost(int shipId, int64_t lastDamager, const std::string &how);
    // The recording account's corporation, for a star it has no ships in: each player is then marked as on its side
    // ("ours") or not ("theirs").
    void SetOurAlliance(int64_t allianceId) { ourAlliance_ = allianceId; }
    void Command(Object *command, bool ran);
    // The replay's clock: seconds since recording started.
    double Now() const { return Seconds(); }
    // The replay as the C# recorder's Json gives it.
    Json ToJson(int64_t starId) const;

private:
    struct StaticObject {
        int id = 0;
        std::string kind;
        std::optional<std::string> name;
        int x = 0, y = 0;
        std::optional<std::string> model;
        std::optional<int> hydro;
        bool credit = false;
        std::optional<int> maxHp;
        bool healthBar = false;
        std::optional<int> size, baseHp, baseShield, level, range;
        std::optional<std::vector<std::string>> weapons;
        std::optional<int> vulnerableTo, member;
        std::optional<bool> boost;
        std::optional<double> appeared, gone;
    };
    struct Spawner {
        int id = 0, x = 0, y = 0, radius = 0;
        double appeared = 0, spawnsAt = 0;
        std::optional<double> gone;
        Json ships;
    };
    struct RocketPath {
        std::optional<int> area;
        std::vector<std::tuple<double, int, int>> to;
    };
    struct HiddenSpan {
        int q = 0, r = 0;
        double from = 0;
        std::optional<double> to;
    };

    double Seconds() const;
    StaticObject Describe(Object *item, std::optional<double> appeared);
    int Owner(int64_t playerId, const std::string &kind);
    std::optional<int64_t> AllianceOf(int64_t playerId) const;
    std::string Kind(Object *owned, const std::optional<std::string> &dataName) const;
    Object *MemberGate(Object *item) const;
    Json AreaShields() const;
    void TrackHidden();
    void Turn();
    void TrackLanding(Object *rocket);
    void TrackRockets();
    Json Threat(Object *module) const;
    Json ModuleTimes(Object *module) const;
    std::optional<std::pair<int, int>> PrepTarget(Object *module) const;
    std::vector<std::vector<int>> ShipFire(Object *ship) const;
    std::vector<std::vector<int>> StationFire(Object *station) const;
    std::optional<int> WeaponRange(Object *ship) const;
    int ShieldMax(Object *ship) const;
    std::optional<int> BlastRadius(Object *ship) const;

    game::Ref system_;
    game::Handle systemHandle_;
    int startSubtick_;
    int64_t localPlayerId_;
    std::optional<std::string> localName_;
    Json players_ = Json::array();
    std::optional<int64_t> ourAlliance_;
    std::map<std::string, int> ownerIndex_;
    std::vector<std::pair<int, Json>> ships_;
    std::set<int> shipIds_;
    std::vector<Json> frames_;
    std::vector<double> frameTimes_;
    std::vector<Json> events_;
    std::map<int, float> headings_;
    std::map<int, game::Handle> rocketsSeen_;
    std::map<int, RocketPath> rocketPaths_;
    std::vector<int> rocketPathOrder_;
    std::vector<StaticObject> statics_;
    std::set<int> staticIds_;
    std::vector<Spawner> spawners_;
    std::set<int> spawnerIds_;
    std::vector<HiddenSpan> hidden_;
    std::optional<std::pair<double, double>> flareup_;
};

}  // namespace hades::pilot::replay
