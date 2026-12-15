// What capture's C# recorder and exports wrote for some recordings (HADES_GOLDEN, ~/hades-captures/watcher-golden,
// kept by the temporary bridge's parity checks before it went), and a comparison of JSON value by value.
#pragma once

#include <json.hpp>

#include <optional>
#include <string>

namespace hades::test {

using Ordered = nlohmann::ordered_json;

// The folder, or none when HADES_GOLDEN is not set.
std::optional<std::string> Golden();
std::string ReadText(const std::string &path);
// The first difference between two JSON documents, as "$.frames[3].x: 12 against 13"; none when they agree. Keys
// must come in the same order, and numbers agree by value (System.Text.Json writes 12 where the C++ writes 12.0).
std::optional<std::string> Difference(const std::string &path, const Ordered &expected, const Ordered &actual);

}  // namespace hades::test
