#include "core/HostSizing.h"

#include <algorithm>

namespace eda {

namespace {
constexpr std::uint64_t kMiB = 1024ull * 1024ull;
constexpr std::uint64_t kGiB = 1024ull * kMiB;
// Windows reports ~7.7 GiB on an "8 GB" PC; anything up to 8.5 GiB counts as an 8 GB machine.
constexpr std::uint64_t kLowMemoryCeiling = 8 * kGiB + kGiB / 2;
}  // namespace

std::string HostSizing::duckdbMemoryLimit() const { return std::to_string(duckdbMemoryBytes / kMiB) + "MiB"; }

HostSizing sizeForHost(unsigned physicalCores, std::uint64_t totalRamBytes) {
    HostSizing s;
    s.lowMemoryHost = totalRamBytes > 0 && totalRamBytes <= kLowMemoryCeiling;
    s.profile = s.lowMemoryHost ? "auto-low-memory" : "auto";

    s.duckdbThreads = std::max(1, static_cast<int>(physicalCores) - 1);
    std::uint64_t mem = std::max<std::uint64_t>(kGiB, totalRamBytes / 10 * 4);
    std::uint64_t worker = std::clamp<std::uint64_t>(totalRamBytes / 5, 3 * kGiB / 2, 32 * kGiB);

    if (s.lowMemoryHost) {
        s.duckdbThreads = std::min(s.duckdbThreads, 2);
        mem = std::min<std::uint64_t>(mem, 3 * kGiB);
        worker = 3 * kGiB / 2;
    }
    s.duckdbMemoryBytes = mem;
    s.workerHeavyMaxBytes = worker;
    return s;
}

HostSizing lowSpecProfile() {
    HostSizing s;
    s.duckdbThreads = 2;
    s.duckdbMemoryBytes = 3 * kGiB;
    s.workerHeavyMaxBytes = 3 * kGiB / 2;
    s.lowMemoryHost = true;
    s.profile = "low-spec";
    return s;
}

}  // namespace eda
