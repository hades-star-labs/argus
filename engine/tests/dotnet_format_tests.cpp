// Numbers written as .NET writes them (watcher/dotnet_format.cpp). Each expectation was measured in .NET 10
// (mcr.microsoft.com/dotnet/sdk:10.0.402-noble, invariant culture) on 15 December 2026.
#include <doctest.h>

#include "dotnet_format.hpp"

#include <string>

using hades::watcher::dotnet::Format;
using hades::watcher::dotnet::Whole;

TEST_CASE("Numbers are written as .NET's custom formats write them") {
    struct Case {
        double value;
        const char *oneOptional, *twoOptional, *oneFixed, *whole;
    };
    const Case cases[] = {
        {0, "0", "0", "0.0", "0"},
        {-0.0, "-0", "-0", "-0.0", "-0"},
        {0.04, "0", "0.04", "0.0", "0"},
        {-0.04, "-0", "-0.04", "-0.0", "-0"},
        {0.05, "0.1", "0.05", "0.1", "0"},
        {-0.05, "-0.1", "-0.05", "-0.1", "-0"},
        {0.15, "0.2", "0.15", "0.2", "0"},
        {0.25, "0.3", "0.25", "0.3", "0"},
        {1.25, "1.3", "1.25", "1.3", "1"},
        {2.45, "2.5", "2.45", "2.5", "2"},
        {9.95, "10", "9.95", "10.0", "10"},
        {99.95, "100", "99.95", "100.0", "100"},
        {12.3456, "12.3", "12.35", "12.3", "12"},
        {-12.3456, "-12.3", "-12.35", "-12.3", "-12"},
        {0.005, "0", "0.01", "0.0", "0"},
        {0.015, "0", "0.02", "0.0", "0"},
        {1.005, "1", "1.01", "1.0", "1"},
        {123.45, "123.5", "123.45", "123.5", "123"},
        {1e-20, "0", "0", "0.0", "0"},
        {1234567.85, "1234567.9", "1234567.85", "1234567.9", "1234568"},
        {0.49999999999999994, "0.5", "0.5", "0.5", "1"},
        {5.55, "5.6", "5.55", "5.6", "6"},
        {7.0, "7", "7", "7.0", "7"},
        {7.1, "7.1", "7.1", "7.1", "7"},
        {0.95, "1", "0.95", "1.0", "1"},
    };
    for (const Case &c : cases) {
        CAPTURE(c.value);
        CHECK(Format(c.value, 1, true) == c.oneOptional);
        CHECK(Format(c.value, 2, true) == c.twoOptional);
        CHECK(Format(c.value, 1, false) == c.oneFixed);
        CHECK(Whole(c.value) == c.whole);
    }
}
