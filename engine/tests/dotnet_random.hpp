// System.Random with a seed, as .NET 6 and later make it (Net5CompatSeedImpl: Knuth's subtractive generator), so a test
// seeded as its C# original draws the same numbers.
#pragma once

#include <climits>
#include <cstdlib>

namespace hades::test {

class DotNetRandom {
public:
    explicit DotNetRandom(int seed) {
        int subtraction = seed == INT_MIN ? INT_MAX : std::abs(seed);
        int mj = Seed - subtraction;
        seeds_[55] = mj;
        int mk = 1, ii = 0;
        for (int i = 1; i < 55; i++) {
            if ((ii += 21) >= 55) ii -= 55;
            seeds_[ii] = mk;
            mk = mj - mk;
            if (mk < 0) mk += Big;
            mj = seeds_[ii];
        }
        for (int k = 1; k < 5; k++) {
            for (int i = 1; i < 56; i++) {
                int n = i + 30;
                if (n >= 55) n -= 55;
                seeds_[i] -= seeds_[1 + n];
                if (seeds_[i] < 0) seeds_[i] += Big;
            }
        }
    }

    // Random.Next(maxValue): from 0 up to but not including maxValue.
    int Next(int maxValue) { return (int)(Sample() * maxValue); }

private:
    static constexpr int Big = INT_MAX;
    static constexpr int Seed = 161803398;

    double Sample() { return InternalSample() * (1.0 / Big); }

    int InternalSample() {
        int next = next_ + 1 >= 56 ? 1 : next_ + 1;
        int nextp = nextp_ + 1 >= 56 ? 1 : nextp_ + 1;
        int value = seeds_[next] - seeds_[nextp];
        if (value == Big) value--;
        if (value < 0) value += Big;
        seeds_[next] = value;
        next_ = next;
        nextp_ = nextp;
        return value;
    }

    int seeds_[56] = {};
    int next_ = 0, nextp_ = 21;
};

}  // namespace hades::test
