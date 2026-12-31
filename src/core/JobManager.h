#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Progress.h"
#include "core/Status.h"

namespace eda {

using JobId = std::uint64_t;

enum class JobState { Queued, Running, Cancelling, Completed, Failed, Cancelled };
const char* toString(JobState s) noexcept;
inline bool isTerminal(JobState s) noexcept {
    return s == JobState::Completed || s == JobState::Failed || s == JobState::Cancelled;
}

// Separate bounded lanes keep short interactive work (grid page fetches) from
// queueing behind long background work (imports, exports, benchmarks).
// v1.5 Z5: Assistant = AI calls: their own thread at below-normal priority, so a slow model never holds a
// data job's thread and data jobs never wait on a model.
enum class JobLane { Interactive, Background, Assistant };
const char* toString(JobLane l) noexcept;

// Pause switch shared by a job and its manager: the job calls wait() between
// batches (JobContext::waitIfPaused), which returns at once unless paused, and
// also returns when the job is cancelled.
class PauseGate {
public:
    void set(bool paused);
    bool paused() const;
    void wait(const CancellationToken& token) const;

private:
    mutable std::mutex mutex_;
    mutable std::condition_variable cv_;
    bool paused_ = false;
};

struct JobSnapshot {
    JobId id = 0;
    std::string name;
    JobLane lane = JobLane::Background;
    JobState state = JobState::Queued;
    ProgressUpdate progress;
    std::string error;          // set for Failed (and the reason for Cancelled)
    double queuedMs = 0.0;      // time spent waiting for a worker
    double runMs = 0.0;         // execution time so far / total
    double cancelLatencyMs = -1.0;  // cancel request -> terminal state (running jobs only)
    bool paused = false;            // running but held at its next batch boundary
};

class JobContext {
public:
    JobContext(JobId id, CancellationToken token, std::function<void(const ProgressUpdate&)> report,
               std::shared_ptr<const PauseGate> pause = {})
        : id_(id), token_(std::move(token)), report_(std::move(report)), pause_(std::move(pause)) {}
    JobId id() const { return id_; }
    const CancellationToken& token() const { return token_; }
    bool isCancelled() const { return token_.isCancelled(); }
    void reportProgress(const ProgressUpdate& p) const { report_(p); }
    ProgressFn progressFn() const { return report_; }
    // Call between batches: blocks while the job is paused (returns when resumed or cancelled).
    void waitIfPaused() const {
        if (pause_) pause_->wait(token_);
    }

private:
    JobId id_;
    CancellationToken token_;
    std::function<void(const ProgressUpdate&)> report_;
    std::shared_ptr<const PauseGate> pause_;
};

using JobFn = std::function<Status(JobContext&)>;
using JobCallback = std::function<void(const JobSnapshot&)>;

struct JobManagerConfig {
    unsigned interactiveThreads = 1;
    unsigned backgroundThreads = 1;
    unsigned assistantThreads = 1;
    std::size_t historyLimit = 256;  // finished jobs retained for the UI
    std::chrono::milliseconds progressThrottle{50};
};

// Bounded thread-pool job manager. Qt-free so it is unit-testable; the UI
// adapts its callbacks onto the GUI thread (see ui/JobController).
//
// Listener and onFinished callbacks are invoked on worker threads (or on the
// cancelling thread for jobs cancelled while queued) without internal locks held.
class JobManager {
public:
    explicit JobManager(JobManagerConfig config = {});
    ~JobManager();  // cancels everything and joins workers
    JobManager(const JobManager&) = delete;
    JobManager& operator=(const JobManager&) = delete;

    JobId submit(std::string name, JobLane lane, JobFn fn, JobCallback onFinished = {});
    bool cancel(JobId id);
    void cancelAll();
    // Pause holds a running job at its next waitIfPaused() call; jobs that never call it
    // simply run on. Both return false for unknown or finished jobs.
    bool pause(JobId id);
    bool resume(JobId id);

    std::optional<JobSnapshot> snapshot(JobId id) const;
    std::vector<JobSnapshot> snapshots() const;
    std::size_t activeCount() const;

    bool waitFor(JobId id, std::chrono::milliseconds timeout);
    void waitIdle();

    void setListener(JobCallback listener);
    void shutdown();

private:
    struct Job;
    struct Lane;

    void workerLoop(Lane& lane);
    void runJob(const std::shared_ptr<Job>& job);
    void finish(const std::shared_ptr<Job>& job, JobState state, std::string error);
    void notify(const JobSnapshot& snap, const JobCallback& extra);
    JobSnapshot snapshotLocked(const Job& job) const;
    void trimHistoryLocked();
    Lane& laneFor(JobLane l);

    JobManagerConfig config_;
    mutable std::mutex mutex_;
    std::condition_variable doneCv_;
    std::vector<std::shared_ptr<Job>> jobs_;  // submission order
    std::unique_ptr<Lane> interactive_;
    std::unique_ptr<Lane> background_;
    std::unique_ptr<Lane> assistant_;
    JobCallback listener_;
    JobId nextId_ = 1;
    bool stopping_ = false;
};

}  // namespace eda
