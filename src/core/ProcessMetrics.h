#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>

namespace eda {

struct MemorySnapshot {
    std::uint64_t workingSetBytes = 0;      // resident memory (RSS)
    std::uint64_t peakWorkingSetBytes = 0;  // OS-tracked peak RSS for the process lifetime
    std::uint64_t privateBytes = 0;         // committed private memory
    std::uint64_t peakPrivateBytes = 0;
};

struct CpuTimes {
    double userSec = 0.0;
    double kernelSec = 0.0;
};

MemorySnapshot currentMemory();
CpuTimes currentCpuTimes();

struct SystemInfo {
    std::string osName;
    std::string cpuName;
    unsigned physicalCores = 0;
    unsigned logicalCores = 0;
    std::uint64_t totalRamBytes = 0;
    std::uint64_t availableRamBytes = 0;
    std::string compiler;
};

SystemInfo querySystemInfo();
std::string formatBytes(std::uint64_t bytes);

// Samples working set (and optionally a directory's total size, used for
// DuckDB spill files) on a background thread so short peaks inside a scenario
// are captured without relying on the lifetime-wide OS peak counter.
class PeakSampler {
public:
    explicit PeakSampler(std::chrono::milliseconds interval = std::chrono::milliseconds(20),
                         std::filesystem::path watchDir = {});
    ~PeakSampler();
    PeakSampler(const PeakSampler&) = delete;
    PeakSampler& operator=(const PeakSampler&) = delete;

    void stop();
    std::uint64_t peakWorkingSet() const { return peakWs_.load(); }
    std::uint64_t peakDirBytes() const { return peakDir_.load(); }

private:
    void sampleOnce();
    std::chrono::milliseconds interval_;
    std::filesystem::path watchDir_;
    std::atomic<bool> running_{true};
    std::atomic<std::uint64_t> peakWs_{0};
    std::atomic<std::uint64_t> peakDir_{0};
    std::thread thread_;
};

std::uint64_t directorySizeBytes(const std::filesystem::path& dir);

}  // namespace eda
