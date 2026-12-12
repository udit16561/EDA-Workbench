#pragma once

// Resource-aware memory budgeting for worker processes.
//
// A cap derived from *installed* RAM does not guarantee stability (other
// processes may already use most of it). The budget is therefore computed at
// launch time from what is *available now*:
//
//   headroom = min(available_physical - reserve_physical,
//                  available_commit   - reserve_commit)
//   budget   = min(profile.max, headroom * headroomFraction)
//   allowed  = budget >= profile.min
//
// available_physical = free + standby pages (what Windows can hand out without
// paging); available_commit = remaining commit charge (RAM + page file), which is
// what the Job Object memory limit counts. The budget is applied as the Job
// Object's JobMemoryLimit, so the worker and all its children together can never
// commit more than it; exceeding it fails allocations inside the worker (Python
// MemoryError -> structured "out_of_memory" result) instead of exhausting the system.

#include <cstdint>
#include <string>

namespace eda::workers {

enum class WorkloadProfile { LightEda, HeavyMl };
const char* toString(WorkloadProfile p) noexcept;

struct ProfileLimits {
    std::uint64_t minBytes;  // below this the job is not started
    std::uint64_t maxBytes;  // never grant more than this
};

struct MemoryPolicy {
    std::uint64_t reservePhysicalBytes = 768ull << 20;  // Windows + desktop app headroom
    std::uint64_t reserveCommitBytes = 1024ull << 20;
    double headroomFraction = 1.0;                      // share of the headroom one worker may take
    ProfileLimits light{384ull << 20, 1024ull << 20};   // EDA helpers, small fits
    ProfileLimits heavy{1024ull << 20, 4096ull << 20};  // gradient boosting / DL on larger data
    const ProfileLimits& limits(WorkloadProfile p) const { return p == WorkloadProfile::LightEda ? light : heavy; }
};

struct SystemMemory {
    std::uint64_t totalPhysical = 0, availablePhysical = 0;
    std::uint64_t totalCommit = 0, availableCommit = 0;
};
SystemMemory querySystemMemory();

struct BudgetDecision {
    bool allowed = false;
    std::uint64_t budgetBytes = 0;
    std::string reason;  // human-readable explanation (always set)
    SystemMemory snapshot;
};

// Pure function (deterministic, unit-tested).
BudgetDecision computeBudget(WorkloadProfile profile, const MemoryPolicy& policy, const SystemMemory& now);

}  // namespace eda::workers
