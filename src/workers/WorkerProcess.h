#pragma once

// Child-process runner for the optional ML worker (Win32, Qt-free).
//
// Safety properties:
//  - No shell: the command line is built from an argv vector with Windows
//    argv quoting (CommandLineToArgvW rules); manifest values never reach it.
//  - The child starts SUSPENDED, is assigned to a Job Object with
//    KILL_ON_JOB_CLOSE (and an optional memory cap), then resumed, so every
//    process it spawns is inside the job and is terminated with it.
//  - stdout and stderr are redirected to separate files; stdin is NUL.
//  - Waiting polls in 50 ms slices for cancellation and timeout, so a hung or
//    crashed worker can never block the caller indefinitely.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"

namespace eda::workers {

struct ProcessSpec {
    std::filesystem::path executable;
    std::vector<std::wstring> args;          // argv[1..]; quoted safely
    std::filesystem::path workingDirectory;
    std::vector<std::pair<std::wstring, std::wstring>> environment;  // added/overridden variables
    std::filesystem::path stdoutPath;
    std::filesystem::path stderrPath;
    std::chrono::milliseconds timeout{std::chrono::minutes(10)};
    std::uint64_t memoryLimitBytes = 0;      // 0 = no Job Object memory cap
    const CancellationToken* token = nullptr;
    // Cancellation is two-step. 1) graceful: if cancelRequestFile is set, it is created
    // and the child gets `gracePeriod` to notice it and exit on its own; 2) forced: the
    // Job Object is terminated (child + all descendants). Without a request file the
    // forced step happens immediately.
    std::filesystem::path cancelRequestFile;
    std::chrono::milliseconds gracePeriod{std::chrono::seconds(3)};
};

enum class ProcessEnd { Exited, TimedOut, Cancelled };
const char* toString(ProcessEnd e) noexcept;

struct ProcessOutcome {
    ProcessEnd end = ProcessEnd::Exited;
    std::uint32_t exitCode = 0;
    double elapsedMs = 0.0;
    std::uint64_t peakJobMemoryBytes = 0;      // PeakJobMemoryUsed: peak commit of the whole job (all processes)
    std::uint64_t peakProcessMemoryBytes = 0;  // PeakProcessMemoryUsed: largest single process in the job
    std::uint32_t processesInJob = 0;          // total processes ever created in the job
    bool cancelGraceful = false;               // child exited by itself after the cancel request
    bool cancelForced = false;                 // Job Object terminated after the grace period
    double cancelLatencyMs = -1.0;             // cancel request -> process gone
};

// Fails only if the process cannot be started; timeouts and cancellation are outcomes.
Result<ProcessOutcome> runProcess(const ProcessSpec& spec);

// A long-running child (the assistant's llama-server): the same launch rules as runProcess (no
// shell, suspended start, Job Object with KILL_ON_JOB_CLOSE and the optional memory cap, only the
// standard handles inherited) plus BelowNormal priority. `timeout`, `token` and the cancel file of
// the spec are not used: the owner calls stop(), and the destructor stops the whole job.
class BackgroundProcess {
public:
    BackgroundProcess() = default;
    ~BackgroundProcess();
    BackgroundProcess(const BackgroundProcess&) = delete;
    BackgroundProcess& operator=(const BackgroundProcess&) = delete;

    Status start(const ProcessSpec& spec);
    bool running() const;
    void stop();
    std::uint32_t pid() const { return pid_; }
    std::uint64_t peakJobMemoryBytes() const;  // peak commit of the job so far

private:
    void* job_ = nullptr;
    void* proc_ = nullptr;
    std::uint32_t pid_ = 0;
};

// Quotes one argument so CommandLineToArgvW / the MSVC CRT parse it back verbatim.
std::wstring quoteArgument(const std::wstring& arg);
std::wstring buildCommandLine(const std::filesystem::path& exe, const std::vector<std::wstring>& args);

}  // namespace eda::workers
