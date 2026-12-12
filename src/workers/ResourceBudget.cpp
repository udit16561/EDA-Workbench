#include "workers/ResourceBudget.h"

#include <algorithm>
#include <cstdio>

#ifdef _WIN32
#include <windows.h>
#endif

namespace eda::workers {

const char* toString(WorkloadProfile p) noexcept { return p == WorkloadProfile::LightEda ? "light-eda" : "heavy-ml"; }

SystemMemory querySystemMemory() {
    SystemMemory m;
#ifdef _WIN32
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        m.totalPhysical = ms.ullTotalPhys;
        m.availablePhysical = ms.ullAvailPhys;
        m.totalCommit = ms.ullTotalPageFile;    // commit limit (RAM + page files)
        m.availableCommit = ms.ullAvailPageFile;
    }
#endif
    return m;
}

namespace {
std::string mib(std::uint64_t b) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.0f MiB", double(b) / 1048576.0);
    return buf;
}
std::uint64_t minusOrZero(std::uint64_t a, std::uint64_t b) { return a > b ? a - b : 0; }
}  // namespace

BudgetDecision computeBudget(WorkloadProfile profile, const MemoryPolicy& policy, const SystemMemory& now) {
    BudgetDecision d;
    d.snapshot = now;
    const ProfileLimits& lim = policy.limits(profile);
    const std::uint64_t physHead = minusOrZero(now.availablePhysical, policy.reservePhysicalBytes);
    const std::uint64_t commitHead = minusOrZero(now.availableCommit, policy.reserveCommitBytes);
    const auto headroom = static_cast<std::uint64_t>(double(std::min(physHead, commitHead)) *
                                                     std::clamp(policy.headroomFraction, 0.0, 1.0));
    d.budgetBytes = std::min(lim.maxBytes, headroom);
    d.allowed = d.budgetBytes >= lim.minBytes;
    d.reason = std::string(toString(profile)) + ": available physical " + mib(now.availablePhysical) + " (reserve " +
               mib(policy.reservePhysicalBytes) + "), available commit " + mib(now.availableCommit) + " (reserve " +
               mib(policy.reserveCommitBytes) + ") -> budget " + mib(d.budgetBytes) +
               (d.allowed ? " (granted)" : ", below the profile minimum " + mib(lim.minBytes) + ": job not started");
    return d;
}

}  // namespace eda::workers
