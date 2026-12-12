#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace eda {

struct ProgressUpdate {
    // Fraction in [0, 1]; negative means "indeterminate" (engine cannot estimate).
    double fraction = -1.0;
    std::uint64_t rowsProcessed = 0;
    std::uint64_t rowsTotal = 0;  // 0 = unknown
    std::string stage;           // short human-readable phase, e.g. "Scanning CSV"
};

// Called from worker threads; implementations must be thread-safe and cheap.
using ProgressFn = std::function<void(const ProgressUpdate&)>;

}  // namespace eda
