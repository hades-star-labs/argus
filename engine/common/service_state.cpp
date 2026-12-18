#include "service_state.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace hades::pilot::service {

namespace {

namespace fs = std::filesystem;

[[noreturn]] void Wrong(const std::string &name) { throw std::invalid_argument("\"" + name + "\" has the wrong type"); }

// System.Text.Json's rules for each kind of value: a bool only from true or false, an int only from a whole number
// in range, a string only from a string; null only where the property is nullable.
bool ReadBool(const Json &value, const std::string &name) {
    if (!value.is_boolean()) Wrong(name);
    return value.get<bool>();
}

int ReadInt(const Json &value, const std::string &name) {
    if (!value.is_number_integer()) Wrong(name);
    if (value.is_number_unsigned()) {
        uint64_t number = value.get<uint64_t>();
        if (number > (uint64_t)std::numeric_limits<int>::max()) Wrong(name);
        return (int)number;
    }
    int64_t number = value.get<int64_t>();
    if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max()) Wrong(name);
    return (int)number;
}

std::optional<int> ReadOptionalInt(const Json &value, const std::string &name) {
    if (value.is_null()) return std::nullopt;
    return ReadInt(value, name);
}

std::optional<std::string> ReadOptionalString(const Json &value, const std::string &name) {
    if (value.is_null()) return std::nullopt;
    if (!value.is_string()) Wrong(name);
    return value.get<std::string>();
}

std::optional<Time> ReadOptionalTime(const Json &value, const std::string &name) {
    if (value.is_null()) return std::nullopt;
    if (!value.is_string()) Wrong(name);
    std::optional<Time> time = utc::ParseIso(value.get<std::string>());
    if (!time) Wrong(name);
    return time;
}

}  // namespace

Json ToJson(const ScanSettings &s) {
    Json json = Json::object();
    json["hex"] = s.Hex;
    if (s.Want) json["want"] = *s.Want;
    if (s.Toward) json["toward"] = *s.Toward;
    json["wait"] = s.Wait;
    json["maxCrystals"] = s.MaxCrystals;
    if (s.Counter) json["counter"] = *s.Counter;
    json["face"] = s.Face;
    json["smile"] = s.Smile;
    json["allowPlanetArtifacts"] = s.AllowPlanetArtifacts;
    json["mining"] = s.Mining;
    json["dryRun"] = s.DryRun;
    if (s.Alongside) json["alongside"] = *s.Alongside;
    if (s.Candidates) json["candidates"] = s.Candidates;
    return json;
}

ScanSettings ScanSettingsFrom(const Json &json) {
    if (!json.is_object()) throw std::invalid_argument("a scan's settings are not an object");
    ScanSettings s;
    for (const auto &[name, value] : json.items()) {
        if (name == "hex")
            s.Hex = ReadInt(value, name);
        else if (name == "want")
            s.Want = ReadOptionalString(value, name);
        else if (name == "toward") {
            if (value.is_null()) {
                s.Toward = std::nullopt;
            } else {
                if (!value.is_array()) Wrong(name);
                std::vector<std::string> toward;
                for (const Json &item : value) {
                    if (item.is_null())
                        toward.emplace_back();  // a null element reads as null in C#
                    else if (item.is_string())
                        toward.push_back(item.get<std::string>());
                    else
                        Wrong(name);
                }
                s.Toward = toward;
            }
        } else if (name == "wait")
            s.Wait = ReadInt(value, name);
        else if (name == "maxCrystals")
            s.MaxCrystals = ReadInt(value, name);
        else if (name == "counter")
            s.Counter = ReadOptionalInt(value, name);
        else if (name == "face")
            s.Face = ReadBool(value, name);
        else if (name == "smile")
            s.Smile = ReadBool(value, name);
        else if (name == "allowPlanetArtifacts")
            s.AllowPlanetArtifacts = ReadBool(value, name);
        else if (name == "mining")
            s.Mining = ReadBool(value, name);
        else if (name == "dryRun")
            s.DryRun = ReadBool(value, name);
        else if (name == "alongside")
            s.Alongside = ReadOptionalInt(value, name);
        else if (name == "candidates")
            s.Candidates = ReadInt(value, name);
    }
    return s;
}

Json ToJson(const ServiceRequests &r) {
    Json json = Json::object();
    if (r.Scan) json["scan"] = ToJson(*r.Scan);
    json["mining"] = r.Mining;
    json["shipments"] = r.Shipments;
    json["drones"] = r.Drones;
    json["research"] = r.Research;
    json["reserve"] = r.Reserve;
    if (r.PausedUntil) json["pausedUntil"] = utc::Iso(*r.PausedUntil);
    if (r.NextVisit) json["nextVisit"] = utc::Iso(*r.NextVisit);
    if (r.QuantumUntil) json["quantumUntil"] = utc::Iso(*r.QuantumUntil);
    if (r.FlareStart) json["flareStart"] = utc::Iso(*r.FlareStart);
    if (r.FlareEnd) json["flareEnd"] = utc::Iso(*r.FlareEnd);
    if (r.FlareReadAt) json["flareReadAt"] = utc::Iso(*r.FlareReadAt);
    return json;
}

ServiceRequests ServiceRequestsFrom(const Json &json) {
    if (!json.is_object()) throw std::invalid_argument("the requests are not an object");
    ServiceRequests r;
    for (const auto &[name, value] : json.items()) {
        if (name == "scan")
            r.Scan = value.is_null() ? std::nullopt : std::optional(ScanSettingsFrom(value));
        else if (name == "mining")
            r.Mining = ReadBool(value, name);
        else if (name == "shipments")
            r.Shipments = ReadBool(value, name);
        else if (name == "drones")
            r.Drones = ReadBool(value, name);
        else if (name == "research")
            r.Research = ReadBool(value, name);
        else if (name == "reserve")
            r.Reserve = ReadInt(value, name);
        else if (name == "pausedUntil")
            r.PausedUntil = ReadOptionalTime(value, name);
        else if (name == "nextVisit")
            r.NextVisit = ReadOptionalTime(value, name);
        else if (name == "quantumUntil")
            r.QuantumUntil = ReadOptionalTime(value, name);
        else if (name == "flareStart")
            r.FlareStart = ReadOptionalTime(value, name);
        else if (name == "flareEnd")
            r.FlareEnd = ReadOptionalTime(value, name);
        else if (name == "flareReadAt")
            r.FlareReadAt = ReadOptionalTime(value, name);
    }
    return r;
}

std::string Text(const Json &json) { return json.dump(2); }

ServiceRequests ServiceRequests::Load(const std::string &path) {
    if (!fs::exists(path)) return {};
    try {
        std::ifstream file(path);
        std::stringstream text;
        text << file.rdbuf();
        Json json = Json::parse(text.str());
        // A file holding null reads as no requests (JsonSerializer.Deserialize gives null).
        return json.is_null() ? ServiceRequests{} : ServiceRequestsFrom(json);
    } catch (const nlohmann::json::exception &) {
        return {};
    } catch (const std::invalid_argument &) {
        return {};
    }
}

void ServiceRequests::Save(const std::string &path) const {
    std::string temp = path + ".new";
    {
        std::ofstream file(temp, std::ios::trunc);
        file << Text(ToJson(*this));
        if (!file) throw std::runtime_error("could not write " + temp);
    }
    fs::rename(temp, path);
}

namespace policy {

Time ScanReturn(const std::vector<Time> &rollsAt, std::optional<Time> finishAt, Time now, std::optional<Time> startAt) {
    const Time never = Time::max();
    Time back = finishAt ? *finishAt - RevealLead : never;
    if (startAt && *startAt > now && *startAt - RollLead < back) back = *startAt - RollLead;
    std::optional<Time> nextRoll;
    for (Time roll : rollsAt) {
        if (roll > now && (!nextRoll || roll < *nextRoll)) nextRoll = roll;
    }
    if (nextRoll && *nextRoll - RollLead < back) back = *nextRoll - RollLead;
    if (back == never) back = now + NoPlanReturn;
    return back < now ? now : back;
}

std::vector<std::pair<Time, Time>> PhoneWindows(const std::vector<Time> &points, std::optional<Time> finishAt, Time now,
                                                Ticks shortest) {
    std::vector<Time> ahead;
    for (Time point : points) {
        if (point > now && std::find(ahead.begin(), ahead.end(), point) == ahead.end()) ahead.push_back(point);
    }
    std::sort(ahead.begin(), ahead.end());
    std::vector<std::pair<Time, Time>> windows;
    if (!finishAt) return windows;
    std::vector<Time> openings{now};
    openings.insert(openings.end(), ahead.begin(), ahead.end());
    for (Time opens : openings) {
        if (!(opens < *finishAt - RevealLead)) continue;
        Time closes = ScanReturn(ahead, finishAt, opens);
        if (closes - opens >= shortest) windows.emplace_back(opens, closes);
    }
    return windows;
}

Time PauseEnd(Time until, bool scanning, const std::vector<Time> &rollsAt, std::optional<Time> finishAt, Time now,
              std::optional<Time> startAt) {
    if (!scanning) return until;
    Time back = ScanReturn(rollsAt, finishAt, now, startAt);
    return back < until ? back : until;
}

Time NextVisit(Time now, Ticks regular, std::optional<Time> researchDone) {
    Time next = now + regular;
    return researchDone && *researchDone > now && *researchDone < next ? *researchDone : next;
}

std::optional<Time> FlarePeekDue(std::optional<Time> start, std::optional<Time> end, std::optional<Time> readAt,
                                 Time now) {
    if (!start || !end || !readAt || *end <= now) return now;
    if (*start <= now) return std::nullopt;
    Ticks away = *start - now;
    Ticks every = away > utc::Minutes(36 * 60)  ? utc::Minutes(12 * 60)
                  : away > utc::Minutes(6 * 60) ? utc::Minutes(180)
                                                : utc::Minutes(60);
    Time due = *readAt + every;
    return due < now ? now : due;
}

std::pair<Time, Time> FlareFromTimers(int ticksToReveal, int ticksToConceal, Time now) {
    constexpr double TicksPerSecond = 20;
    if (ticksToConceal > 0) {
        Time end = now + utc::Seconds(ticksToConceal / TicksPerSecond);
        return {end - FlareLength, end};
    }
    Time start = now + utc::Seconds(ticksToReveal / TicksPerSecond);
    return {start, start + FlareLength};
}

bool InFlarePrep(std::optional<Time> start, Time now) {
    return start && now >= *start - FlarePrepLead && now < *start - FlareWatchLead;
}

bool FlareWatchDue(std::optional<Time> start, std::optional<Time> end, Time now) {
    return start && end && now >= *start - FlareWatchLead && now < *end;
}

Time FlareNextVisit(Time regular, std::optional<Time> start, Time now) {
    if (!start || *start <= now) return regular;
    Time last = *start - FlareLastVisit;
    Time watch = *start - FlareWatchLead;
    Time next = regular;
    if (last > now && last < next) next = last;
    if (next > watch) next = watch;
    return next;
}

bool SafeToRestart(const std::vector<Time> &rollsAt, Time now) {
    return std::none_of(rollsAt.begin(), rollsAt.end(),
                        [&](Time roll) { return roll > now && roll - now < UpdateMargin; });
}

std::optional<Time> NextLogin(bool idle, bool inGame, bool holding, Time holdUntil, std::optional<Time> pausedUntil,
                              Time planned, Time now) {
    if (idle || inGame) return std::nullopt;
    if (holding) return holdUntil;
    return pausedUntil && *pausedUntil > now && *pausedUntil > planned ? *pausedUntil : planned;
}

}  // namespace policy

}  // namespace hades::pilot::service
