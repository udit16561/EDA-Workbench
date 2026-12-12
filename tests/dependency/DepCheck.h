#pragma once
// Tiny helpers shared by the standalone dependency checks. Each check is its own
// executable, prints "[PASS]/[FAIL] <what>" lines and returns 0 only if all passed.
#include <cstdio>
#include <cstdlib>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

namespace depcheck {

inline int& failures() {
    static int n = 0;
    return n;
}

inline void check(bool ok, const std::string& what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++failures();
}

// Peak working set of this process so far, in MiB (0 if unavailable).
inline double peakWorkingSetMiB() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) return double(pmc.PeakWorkingSetSize) / 1048576.0;
#endif
    return 0.0;
}

inline int finish(const char* name) {
    std::printf("== %s: %s (%d failure%s), peak working set %.1f MiB\n", name, failures() ? "FAILED" : "OK", failures(),
                failures() == 1 ? "" : "s", peakWorkingSetMiB());
    return failures() ? 1 : 0;
}

// Output directory for artifacts consumed by other checks (e.g. the Python worker).
inline std::string artifactDir() {
    const char* d = std::getenv("EDA_DEPCHECK_OUT");
    return d && *d ? d : ".";
}

}  // namespace depcheck
