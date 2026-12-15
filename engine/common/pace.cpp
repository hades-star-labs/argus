#include "pace.hpp"

#include <mutex>
#include <random>

namespace hades::watcher::pace {

utc::Ticks HumanPause(Range range) {
    static std::mutex lock;
    static std::mt19937_64 random{std::random_device{}()};
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    double draw;
    {
        std::lock_guard hold(lock);  // a few instructions, no game code: a plain lock
        draw = (unit(random) + unit(random)) / 2;
    }
    return utc::Seconds(range.Low + (range.High - range.Low) * draw);
}

}  // namespace hades::watcher::pace
