#include "core/ProcessMetrics.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <intrin.h>
#include <psapi.h>
#endif

namespace eda {

#ifdef _WIN32
MemorySnapshot currentMemory() {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    MemorySnapshot s;
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        s.workingSetBytes = pmc.WorkingSetSize;
        s.peakWorkingSetBytes = pmc.PeakWorkingSetSize;
        s.privateBytes = pmc.PrivateUsage;
        s.peakPrivateBytes = pmc.PeakPagefileUsage;
    }
    return s;
}

static double fileTimeToSec(const FILETIME& ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return static_cast<double>(u.QuadPart) / 1e7;  // 100 ns units
}

CpuTimes currentCpuTimes() {
    FILETIME create, exitT, kernel, user;
    CpuTimes t;
    if (GetProcessTimes(GetCurrentProcess(), &create, &exitT, &kernel, &user)) {
        t.userSec = fileTimeToSec(user);
        t.kernelSec = fileTimeToSec(kernel);
    }
    return t;
}

static std::string cpuBrand() {
    int regs[4] = {0};
    char brand[49] = {0};
    __cpuid(regs, 0x80000000);
    if (static_cast<unsigned>(regs[0]) < 0x80000004) return "unknown";
    for (int i = 0; i < 3; ++i) {
        __cpuid(regs, 0x80000002 + i);
        std::memcpy(brand + i * 16, regs, sizeof(regs));
    }
    std::string s(brand);
    s.erase(0, s.find_first_not_of(' '));
    return s;
}

static unsigned physicalCoreCount() {
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    std::vector<char> buf(len);
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore,
                                          reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data()), &len))
        return 0;
    unsigned cores = 0;
    for (DWORD off = 0; off < len;) {
        auto* info = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data() + off);
        if (info->Relationship == RelationProcessorCore) ++cores;
        off += info->Size;
    }
    return cores;
}

static std::string osVersion() {
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    OSVERSIONINFOW vi{};
    vi.dwOSVersionInfoSize = sizeof(vi);
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        if (auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))) fn(&vi);
    }
    char buf[96];
    std::snprintf(buf, sizeof(buf), "Windows %lu.%lu build %lu", vi.dwMajorVersion, vi.dwMinorVersion,
                  vi.dwBuildNumber);
    return buf;
}

SystemInfo querySystemInfo() {
    SystemInfo info;
    info.osName = osVersion();
    info.cpuName = cpuBrand();
    info.physicalCores = physicalCoreCount();
    info.logicalCores = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        info.totalRamBytes = ms.ullTotalPhys;
        info.availableRamBytes = ms.ullAvailPhys;
    }
#ifdef _MSC_FULL_VER
    info.compiler = "MSVC " + std::to_string(_MSC_FULL_VER);
#endif
    return info;
}
#else
MemorySnapshot currentMemory() { return {}; }
CpuTimes currentCpuTimes() { return {}; }
SystemInfo querySystemInfo() {
    SystemInfo info;
    info.osName = "non-Windows (metrics not implemented)";
    info.logicalCores = std::thread::hardware_concurrency();
    return info;
}
#endif

std::string formatBytes(std::uint64_t bytes) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double v = static_cast<double>(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 4) {
        v /= 1024.0;
        ++u;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), u == 0 ? "%.0f %s" : "%.1f %s", v, units[u]);
    return buf;
}

std::uint64_t directorySizeBytes(const std::filesystem::path& dir) {
    std::error_code ec;
    if (dir.empty() || !std::filesystem::exists(dir, ec)) return 0;
    std::uint64_t total = 0;
    for (auto it = std::filesystem::recursive_directory_iterator(dir, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (it->is_regular_file(ec)) total += it->file_size(ec);
    }
    return total;
}

PeakSampler::PeakSampler(std::chrono::milliseconds interval, std::filesystem::path watchDir)
    : interval_(interval), watchDir_(std::move(watchDir)) {
    sampleOnce();
    thread_ = std::thread([this] {
        while (running_.load()) {
            std::this_thread::sleep_for(interval_);
            sampleOnce();
        }
    });
}

PeakSampler::~PeakSampler() { stop(); }

void PeakSampler::stop() {
    if (running_.exchange(false) && thread_.joinable()) thread_.join();
    sampleOnce();
}

void PeakSampler::sampleOnce() {
    const auto ws = currentMemory().workingSetBytes;
    std::uint64_t prev = peakWs_.load();
    while (ws > prev && !peakWs_.compare_exchange_weak(prev, ws)) {
    }
    if (!watchDir_.empty()) {
        const auto d = directorySizeBytes(watchDir_);
        std::uint64_t pd = peakDir_.load();
        while (d > pd && !peakDir_.compare_exchange_weak(pd, d)) {
        }
    }
}

}  // namespace eda
