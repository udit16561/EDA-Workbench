#pragma once

#include <chrono>

namespace eda {

class Stopwatch {
public:
    using Clock = std::chrono::steady_clock;
    Stopwatch() : start_(Clock::now()) {}
    void restart() { start_ = Clock::now(); }
    double elapsedMs() const {
        return std::chrono::duration<double, std::milli>(Clock::now() - start_).count();
    }
    double elapsedSec() const { return elapsedMs() / 1000.0; }

private:
    Clock::time_point start_;
};

}  // namespace eda
