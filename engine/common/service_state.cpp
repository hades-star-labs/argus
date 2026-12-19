#include "service_state.hpp"

#include <algorithm>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace hades::pilot::service {

namespace {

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

std::string Text(const Json &json) { return json.dump(2); }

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

}  // namespace policy

}  // namespace hades::pilot::service
