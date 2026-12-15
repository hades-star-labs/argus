#include "golden.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace hades::test {

std::optional<std::string> Golden() {
    const char *value = std::getenv("HADES_GOLDEN");
    return value && *value ? std::optional<std::string>(value) : std::nullopt;
}

std::string ReadText(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

namespace {

std::string Short(const Ordered &value) {
    std::string text = value.dump();
    return text.size() > 300 ? text.substr(0, 300) + "..." : text;
}

const char *Kind(const Ordered &value) {
    if (value.is_number()) return "Number";
    if (value.is_object()) return "Object";
    if (value.is_array()) return "Array";
    if (value.is_string()) return "String";
    if (value.is_boolean()) return value.get<bool>() ? "True" : "False";
    return "Null";
}

bool SameNumber(const Ordered &a, const Ordered &b) {
    if (a.is_number_integer() && b.is_number_integer()) {
        if (a.is_number_unsigned() || b.is_number_unsigned()) return a.get<uint64_t>() == b.get<uint64_t>();
        return a.get<int64_t>() == b.get<int64_t>();
    }
    return a.get<double>() == b.get<double>();
}

}  // namespace

std::optional<std::string> Difference(const std::string &path, const Ordered &expected, const Ordered &actual) {
    if (std::string(Kind(expected)) != Kind(actual)) {
        return path + ": " + Kind(expected) + " " + Short(expected) + " against " + Kind(actual) + " " + Short(actual);
    }
    if (expected.is_object()) {
        std::string ours, theirs;
        for (auto it = expected.begin(); it != expected.end(); ++it) ours += (ours.empty() ? "" : ",") + it.key();
        for (auto it = actual.begin(); it != actual.end(); ++it) theirs += (theirs.empty() ? "" : ",") + it.key();
        if (ours != theirs) return path + ": keys [" + ours + "] against [" + theirs + "]";
        for (auto it = expected.begin(); it != expected.end(); ++it) {
            if (auto found = Difference(path + "." + it.key(), it.value(), actual.at(it.key()))) return found;
        }
        return std::nullopt;
    }
    if (expected.is_array()) {
        if (expected.size() != actual.size()) {
            return path + ": " + std::to_string(expected.size()) + " items against " + std::to_string(actual.size()) + ": " +
                   Short(expected) + " against " + Short(actual);
        }
        for (size_t i = 0; i < expected.size(); i++) {
            if (auto found = Difference(path + "[" + std::to_string(i) + "]", expected[i], actual[i])) return found;
        }
        return std::nullopt;
    }
    if (expected.is_number()) {
        return SameNumber(expected, actual) ? std::nullopt
                                            : std::optional<std::string>(path + ": " + expected.dump() + " against " +
                                                                         actual.dump());
    }
    return expected == actual ? std::nullopt
                              : std::optional<std::string>(path + ": " + expected.dump() + " against " + actual.dump());
}

}  // namespace hades::test
