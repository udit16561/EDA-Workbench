#include "core/JobManager.h"
#include "core/SafeText.h"

#include <algorithm>
#include <new>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "core/Logger.h"

namespace eda {

namespace {
using Clock = std::chrono::steady_clock;
double msBetween(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}
}  // namespace

const char* toString(JobState s) noexcept {
    switch (s) {
        case JobState::Queued: return "Queued";
        case JobState::Running: return "Running";
        case JobState::Cancelling: return "Cancelling";
        case JobState::Completed: return "Completed";
        case JobState::Failed: return "Failed";
        case JobState::Cancelled: return "Cancelled";
    }
    return "Unknown";
}

const char* toString(JobLane l) noexcept {
    return l == JobLane::Interactive ? "interactive" : l == JobLane::Assistant ? "assistant" : "background";
}

struct JobManager::Job {
    JobId id = 0;
    std::string name;
    JobLane lane = JobLane::Background;
    JobFn fn;
    JobCallback onFinished;
    CancellationToken token;
    JobState state = JobState::Queued;
    ProgressUpdate progress;
    std::string error;
    Clock::time_point submitted{}, started{}, finished{}, cancelRequested{}, lastProgressNotify{};
    bool hasStarted = false, hasFinished = false, cancelWhileRunning = false;
    // Set after the terminal event reached listeners; waiters and history trimming key on it,
    // so waitFor()/waitIdle() never return before the Completed/Failed/Cancelled callback ran.
    bool finishDelivered = false;
    std::shared_ptr<PauseGate> pause = std::make_shared<PauseGate>();
};

void PauseGate::set(bool paused) {
    {
        std::lock_guard lock(mutex_);
        paused_ = paused;
    }
    cv_.notify_all();
}

bool PauseGate::paused() const {
    std::lock_guard lock(mutex_);
    return paused_;
}

void PauseGate::wait(const CancellationToken& token) const {
    std::unique_lock lock(mutex_);
    // Cancellation does not signal this gate, so poll it.
    while (paused_ && !token.isCancelled()) cv_.wait_for(lock, std::chrono::milliseconds(100));
}

struct JobManager::Lane {
    std::deque<std::shared_ptr<Job>> queue;
    std::condition_variable cv;
    std::vector<std::thread> threads;
};

JobManager::JobManager(JobManagerConfig config)
    : config_(config), interactive_(std::make_unique<Lane>()), background_(std::make_unique<Lane>()), assistant_(std::make_unique<Lane>()) {
    const unsigned ni = std::max(1u, config_.interactiveThreads);
    const unsigned nb = std::max(1u, config_.backgroundThreads);
    for (unsigned i = 0; i < ni; ++i) interactive_->threads.emplace_back([this] { workerLoop(*interactive_); });
    for (unsigned i = 0; i < nb; ++i) background_->threads.emplace_back([this] { workerLoop(*background_); });
    for (unsigned i = 0; i < std::max(1u, config_.assistantThreads); ++i)
        assistant_->threads.emplace_back([this] {
#ifdef _WIN32
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);  // AI calls yield to data jobs
#endif
            workerLoop(*assistant_);
        });
    logInfo("jobs", "Job manager started",
            {field("interactive_threads", static_cast<int>(ni)), field("background_threads", static_cast<int>(nb))});
}

JobManager::~JobManager() { shutdown(); }

JobManager::Lane& JobManager::laneFor(JobLane l) {
    return l == JobLane::Interactive ? *interactive_ : l == JobLane::Assistant ? *assistant_ : *background_;
}

JobId JobManager::submit(std::string name, JobLane lane, JobFn fn, JobCallback onFinished) {
    auto job = std::make_shared<Job>();
    job->name = std::move(name);
    job->lane = lane;
    job->fn = std::move(fn);
    job->onFinished = std::move(onFinished);
    job->submitted = Clock::now();
    JobSnapshot snap;
    bool rejected = false;
    {
        std::lock_guard lock(mutex_);
        job->id = nextId_++;
        jobs_.push_back(job);
        if (stopping_) {
            rejected = true;
        } else {
            laneFor(lane).queue.push_back(job);
            snap = snapshotLocked(*job);
        }
    }
    if (rejected) {
        finish(job, JobState::Cancelled, "Job manager is shutting down");
        return job->id;
    }
    laneFor(lane).cv.notify_one();
    notify(snap, {});
    return job->id;
}

bool JobManager::cancel(JobId id) {
    std::shared_ptr<Job> job;
    bool wasQueued = false;
    JobSnapshot snap;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(jobs_.begin(), jobs_.end(), [id](const auto& j) { return j->id == id; });
        if (it == jobs_.end() || isTerminal((*it)->state) || (*it)->state == JobState::Cancelling) return false;
        job = *it;
        if (job->state == JobState::Queued) {
            auto& q = laneFor(job->lane).queue;
            q.erase(std::remove(q.begin(), q.end(), job), q.end());
            wasQueued = true;
        } else {
            job->state = JobState::Cancelling;
            job->cancelRequested = Clock::now();
            job->cancelWhileRunning = true;
            snap = snapshotLocked(*job);
        }
    }
    job->token.requestCancel();  // runs interrupt callbacks (e.g. duckdb_interrupt)
    if (wasQueued) {
        finish(job, JobState::Cancelled, "Cancelled before start");
    } else {
        notify(snap, {});
    }
    logInfo("jobs", "Cancel requested", {field("job_id", static_cast<std::int64_t>(id)), field("queued", wasQueued ? "true" : "false")});
    return true;
}

bool JobManager::pause(JobId id) {
    JobSnapshot snap;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(jobs_.begin(), jobs_.end(), [id](const auto& j) { return j->id == id; });
        if (it == jobs_.end() || isTerminal((*it)->state) || (*it)->state == JobState::Cancelling) return false;
        (*it)->pause->set(true);
        snap = snapshotLocked(**it);
    }
    notify(snap, {});
    return true;
}

bool JobManager::resume(JobId id) {
    JobSnapshot snap;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(jobs_.begin(), jobs_.end(), [id](const auto& j) { return j->id == id; });
        if (it == jobs_.end() || isTerminal((*it)->state)) return false;
        (*it)->pause->set(false);
        snap = snapshotLocked(**it);
    }
    notify(snap, {});
    return true;
}

void JobManager::cancelAll() {
    std::vector<JobId> ids;
    {
        std::lock_guard lock(mutex_);
        for (const auto& j : jobs_)
            if (!isTerminal(j->state)) ids.push_back(j->id);
    }
    for (JobId id : ids) cancel(id);
}

void JobManager::workerLoop(Lane& lane) {
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock lock(mutex_);
            lane.cv.wait(lock, [&] { return stopping_ || !lane.queue.empty(); });
            if (lane.queue.empty()) return;  // stopping
            job = lane.queue.front();
            lane.queue.pop_front();
        }
        runJob(job);
    }
}

void JobManager::runJob(const std::shared_ptr<Job>& job) {
    JobSnapshot snap;
    {
        std::lock_guard lock(mutex_);
        if (job->state != JobState::Queued) return;  // cancelled between pop and run
        job->state = JobState::Running;
        job->started = Clock::now();
        job->hasStarted = true;
        snap = snapshotLocked(*job);
    }
    notify(snap, {});

    auto report = [this, job](const ProgressUpdate& p) {
        JobSnapshot s;
        {
            std::lock_guard lock(mutex_);
            job->progress = p;
            const auto now = Clock::now();
            if (now - job->lastProgressNotify < config_.progressThrottle) return;
            job->lastProgressNotify = now;
            s = snapshotLocked(*job);
        }
        notify(s, {});
    };
    JobContext ctx(job->id, job->token, report, job->pause);

    Status status;
    try {
        status = job->fn(ctx);
    } catch (const std::bad_alloc&) {
        status = Status(ErrorCode::OutOfMemory, "Out of memory while running job");
    } catch (const std::exception& e) {
        status = Status(ErrorCode::Internal, std::string("Unhandled exception: ") + e.what());
    } catch (...) {
        status = Status(ErrorCode::Internal, "Unhandled non-standard exception");
    }

    if (status.isOk()) {
        finish(job, JobState::Completed, {});
    } else if (status.isCancelled()) {
        finish(job, JobState::Cancelled, status.message());
    } else {
        finish(job, JobState::Failed, status.toString());
    }
}

void JobManager::finish(const std::shared_ptr<Job>& job, JobState state, std::string error) {
    JobSnapshot snap;
    {
        std::lock_guard lock(mutex_);
        job->state = state;
        job->error = std::move(error);
        job->finished = Clock::now();
        job->hasFinished = true;
        job->fn = nullptr;  // release captured resources promptly
        snap = snapshotLocked(*job);
    }
    const LogLevel lvl = state == JobState::Failed ? LogLevel::Error : LogLevel::Info;
    Logger::instance().log(lvl, "jobs", "Job finished",
                           {field("job_id", static_cast<std::int64_t>(snap.id)),
                            field("name", snap.name.substr(0, snap.name.find(": "))),  // after it: titles that can name a value of the data
                            field("state", toString(state)), field("run_ms", snap.runMs),
                            field("queued_ms", snap.queuedMs), field("cancel_latency_ms", snap.cancelLatencyMs),
                            field("error", snap.error.empty() ? std::string() : logSafeError(snap.error))});
    notify(snap, job->onFinished);
    {
        std::lock_guard lock(mutex_);
        job->finishDelivered = true;
        trimHistoryLocked();
    }
    doneCv_.notify_all();
}

void JobManager::notify(const JobSnapshot& snap, const JobCallback& extra) {
    JobCallback listener;
    {
        std::lock_guard lock(mutex_);
        listener = listener_;
    }
    // Callbacks must never take down a worker thread.
    try {
        if (listener) listener(snap);
        if (extra) extra(snap);
    } catch (const std::exception& e) {
        logError("jobs", "Job callback threw", {field("job_id", static_cast<std::int64_t>(snap.id)), field("what", logSafeError(e.what()))});
    } catch (...) {
        logError("jobs", "Job callback threw a non-standard exception");
    }
}

JobSnapshot JobManager::snapshotLocked(const Job& job) const {
    JobSnapshot s;
    s.id = job.id;
    s.name = job.name;
    s.lane = job.lane;
    s.state = job.state;
    s.progress = job.progress;
    s.error = job.error;
    const auto now = Clock::now();
    s.queuedMs = msBetween(job.submitted, job.hasStarted ? job.started : (job.hasFinished ? job.finished : now));
    if (job.hasStarted) s.runMs = msBetween(job.started, job.hasFinished ? job.finished : now);
    if (job.cancelWhileRunning && job.hasFinished) s.cancelLatencyMs = msBetween(job.cancelRequested, job.finished);
    s.paused = !isTerminal(job.state) && job.pause->paused();
    return s;
}

void JobManager::trimHistoryLocked() {
    std::size_t terminal = 0;
    for (const auto& j : jobs_)
        if (j->finishDelivered) ++terminal;
    for (auto it = jobs_.begin(); terminal > config_.historyLimit && it != jobs_.end();) {
        if ((*it)->finishDelivered) {
            it = jobs_.erase(it);
            --terminal;
        } else {
            ++it;
        }
    }
}

std::optional<JobSnapshot> JobManager::snapshot(JobId id) const {
    std::lock_guard lock(mutex_);
    for (const auto& j : jobs_)
        if (j->id == id) return snapshotLocked(*j);
    return std::nullopt;
}

std::vector<JobSnapshot> JobManager::snapshots() const {
    std::lock_guard lock(mutex_);
    std::vector<JobSnapshot> out;
    out.reserve(jobs_.size());
    for (const auto& j : jobs_) out.push_back(snapshotLocked(*j));
    return out;
}

std::size_t JobManager::activeCount() const {
    std::lock_guard lock(mutex_);
    return static_cast<std::size_t>(
        std::count_if(jobs_.begin(), jobs_.end(), [](const auto& j) { return !isTerminal(j->state); }));
}

bool JobManager::waitFor(JobId id, std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    return doneCv_.wait_for(lock, timeout, [&] {
        auto it = std::find_if(jobs_.begin(), jobs_.end(), [id](const auto& j) { return j->id == id; });
        return it == jobs_.end() || (*it)->finishDelivered;
    });
}

void JobManager::waitIdle() {
    std::unique_lock lock(mutex_);
    doneCv_.wait(lock, [&] {
        return std::all_of(jobs_.begin(), jobs_.end(), [](const auto& j) { return j->finishDelivered; });
    });
}

void JobManager::setListener(JobCallback listener) {
    std::lock_guard lock(mutex_);
    listener_ = std::move(listener);
}

void JobManager::shutdown() {
    std::vector<std::shared_ptr<Job>> queued;
    std::vector<std::shared_ptr<Job>> running;
    {
        std::lock_guard lock(mutex_);
        if (stopping_) return;
        stopping_ = true;
        for (Lane* lane : {interactive_.get(), background_.get(), assistant_.get()}) {
            for (auto& j : lane->queue) queued.push_back(j);
            lane->queue.clear();
        }
        for (const auto& j : jobs_)
            if (j->state == JobState::Running) {
                j->state = JobState::Cancelling;
                j->cancelRequested = Clock::now();
                j->cancelWhileRunning = true;
                running.push_back(j);
            }
        listener_ = nullptr;  // owner (e.g. UI) may already be tearing down
    }
    for (auto& j : running) j->token.requestCancel();
    for (auto& j : queued) {
        j->token.requestCancel();
        finish(j, JobState::Cancelled, "Cancelled at shutdown");
    }
    for (Lane* lane : {interactive_.get(), background_.get(), assistant_.get()}) {
        lane->cv.notify_all();
        for (auto& t : lane->threads)
            if (t.joinable()) t.join();
    }
    logInfo("jobs", "Job manager stopped");
}

}  // namespace eda
