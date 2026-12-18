#pragma once
// The local assistant runtime (docs/AI_FEATURES.md §6.2): the pinned llama-server (llama.cpp CPU
// build) with the pinned Qwen3-4B Q4_K_M GGUF, as a separate process.
//  * Starts on first use, stops after `idleStop` without a request (an internal watcher thread
//    calls stopIfIdle) and with the app.
//  * BelowNormal priority, in a Job Object with a commit limit (BackgroundProcess).
//  * Bound to 127.0.0.1 on a free port, with a random API key per start; requests never use a proxy.
//  * --no-repack: weights are used from the memory-mapped file (Spike C: 3.0 GB working set and
//    0.8 GB private, against 4.7 GB with repacking).
//  * Refuses to start with less than `minFreeBytes` of available physical memory, so it never
//    competes with a running worker job on an 8 GB PC.
// Qt-free (WinHTTP); thread-safe (one request at a time).

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

#include "assistant/AiProvider.h"
#include "workers/WorkerProcess.h"

namespace eda::assistant {

struct AssistantConfig {
    std::filesystem::path llamaDir;   // folder with llama-server.exe
    std::filesystem::path model;      // the GGUF file
    std::uint64_t modelBytes = 0;     // expected size (registry); 0 = not checked
    int threads = 4;
    int contextTokens = 4096;
    std::uint64_t commitLimitBytes = 2ull << 30;  // Job Object limit (private memory; the mapped model is not commit)
    std::uint64_t minFreeBytes = 3300ull << 20;   // available physical memory needed to start
    std::chrono::seconds idleStop{300};
    std::chrono::seconds startTimeout{180};
    std::chrono::seconds requestTimeout{300};
    std::filesystem::path logDir;     // llama-server stdout/stderr
};

// The registry entry of the shipped model (python_fm_worker/models.lock.json, key qwen3-4b-q4km).
inline constexpr const char* kModelRepo = "Qwen/Qwen3-4B-GGUF";
inline constexpr const char* kModelRevision = "bc640142c66e1fdd12af0bd68f40445458f3869b";
inline constexpr const char* kModelFile = "Qwen3-4B-Q4_K_M.gguf";
inline constexpr std::uint64_t kModelBytes = 2497280256ull;
inline constexpr const char* kLlamaBuild = "b12329";

// Default locations under a tools root (install_dependencies.ps1 -Stage llama / -Stage models).
AssistantConfig defaultAssistantConfig(const std::filesystem::path& toolsRoot);

struct AssistantAvailability {
    bool available = false;
    std::string reason;  // why not (shown as the 🔒 tooltip), or what is used
};
// Files only (cheap): llama-server.exe exists, the model exists with the expected size.
AssistantAvailability checkAvailability(const AssistantConfig& config);

class LlamaServer final : public AiProvider {
public:
    explicit LlamaServer(AssistantConfig config);
    // For the security tests: where the running server listens, and its key (a new one for every start).
    int port() const { return port_; }
    const std::string& apiKey() const { return key_; }
    ~LlamaServer() override;

    Result<ChatReply> chat(const ChatRequest& request, const CancellationToken* token) override;
    ProviderKind kind() const override { return ProviderKind::Local; }
    std::string label() const override { return "Local"; }
    std::string model() const override { return kModelFile; }
    // Starts the server if it is not running and waits until it answers /health.
    Status ensureStarted(const CancellationToken* token);
    void stop();
    // Stops the server when the last request is older than idleStop. Call from a timer.
    void stopIfIdle();
    bool running() const;
    std::uint64_t peakMemoryBytes() const;  // peak commit of the server's job since it started
    const AssistantConfig& config() const { return config_; }

private:
    Result<ChatReply> post(const ChatRequest& request, const CancellationToken* token);

    AssistantConfig config_;
    mutable std::mutex mutex_;
    // Calls stopIfIdle() every few seconds, off the caller's (GUI) thread.
    std::thread idleWatcher_;
    std::mutex idleMutex_;
    std::condition_variable idleCv_;
    bool shuttingDown_ = false;
    workers::BackgroundProcess process_;
    int port_ = 0;
    std::string key_;
    std::chrono::steady_clock::time_point lastUse_{};
};

}  // namespace eda::assistant
