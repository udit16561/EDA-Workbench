#pragma once

// Resource defaults derived from the detected hardware (applied at app startup).
//
//   DuckDB threads : physical cores - 1 (at least 1)
//   DuckDB memory  : about 40% of RAM (at least 1 GiB)
//   ML worker      : heavy-profile cap of 20% of RAM, clamped to [1.5 GiB, 32 GiB]
//
// Low-memory machines (<= 8 GiB installed, which Windows reports as ~7.7 GiB) get lower limits so
// the OS, the GUI and one worker still fit: DuckDB 2 threads at most and 3 GiB, worker 1.5 GiB.
// These are exactly the values of the "low-spec" profile (lowSpecProfile()), which the
// performance budgets are generated under, so a budget describes what the app really does on
// the minimum supported PC (4 cores / 8 GB, no GPU).
//
// Command-line options (--threads, --memory-limit) still override the result.

#include <cstdint>
#include <string>

namespace eda {

struct HostSizing {
    int duckdbThreads = 1;
    std::uint64_t duckdbMemoryBytes = 0;
    std::uint64_t workerHeavyMaxBytes = 0;
    bool lowMemoryHost = false;
    std::string profile;  // "auto", "auto-low-memory" or "low-spec"
    std::string duckdbMemoryLimit() const;  // DuckDB setting value, e.g. "3072MiB"
};

// Pure function of the detected hardware (unit-tested with synthetic machines).
HostSizing sizeForHost(unsigned physicalCores, std::uint64_t totalRamBytes);

// The minimum-spec PC the budgets are written for: DuckDB threads=2, memory_limit=3GB,
// worker budget 1.5 GB, independent of the machine it runs on.
HostSizing lowSpecProfile();

}  // namespace eda
