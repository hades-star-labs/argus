// Numbers written as .NET writes them, for text the C++ watcher must give exactly as the C# watcher gave it.
#pragma once

#include <optional>
#include <string>

namespace hades::watcher::dotnet {

// double.ToString with a custom format of a whole part "0" and `decimals` places after the point, each "#" (optional,
// trailing zeros dropped, and the point with them) or each "0" (kept): "0", "0.#", "0.##", "0.0". The value is cut to
// 15 significant digits, then rounded half away from zero, a negative value keeping its sign even when it rounds to
// 0 ("-0").
std::string Format(double value, int decimals, bool optional);

// double.ToString("0").
inline std::string Whole(double value) { return Format(value, 0, false); }

// int.TryParse with the default style: white space either side, an optional sign, decimal digits.
std::optional<int> ParseInt(std::string text);

}  // namespace hades::watcher::dotnet
