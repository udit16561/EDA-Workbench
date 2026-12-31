// Unit tests: JobManager lifecycle, lanes, cancellation, failure isolation.
#include <gtest/gtest.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#include "core/JobManager.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace std::chrono_literals;

namespace {
JobState stateOf(JobManager& m, JobId id) { return m.snapshot(id)->state; }
}  // namespace

TEST(JobManager, CompletesAndReportsProgress) {
    JobManager m;
    std::mutex mu;
    std::vector<JobSnapshot> seen;
    m.setListener([&](const JobSnapshot& s) {
        std::lock_guard l(mu);
        seen.push_back(s);
    });
    const JobId id = m.submit("work", JobLane::Background, [](JobContext& ctx) {
        for (int i = 1; i <= 5; ++i) {
            ctx.reportProgress({i / 5.0, std::uint64_t(i), 5, "step"});
            std::this_thread::sleep_for(60ms);  // > throttle so updates are delivered
        }
        return Status::ok();
    });
    ASSERT_TRUE(m.waitFor(id, 5s));
    EXPECT_EQ(stateOf(m, id), JobState::Completed);
    std::lock_guard l(mu);
    bool sawRunning = false, sawProgress = false;
    for (const auto& s : seen) {
        sawRunning |= s.state == JobState::Running;
        sawProgress |= s.progress.fraction > 0.0;
    }
    EXPECT_TRUE(sawRunning);
    EXPECT_TRUE(sawProgress);
    EXPECT_EQ(seen.back().state, JobState::Completed);
}

// v1.5 Z5: a slow AI call runs in its own lane: data jobs never wait for it, and it can be cancelled.
TEST(JobManager, ASlowAiCallNeverHoldsUpADataJob) {
    JobManager m;
    std::atomic<bool> aiStarted{false};
    const JobId ai = m.submit("slow model", JobLane::Assistant, [&](JobContext& ctx) {
        aiStarted = true;
        while (!ctx.isCancelled()) std::this_thread::sleep_for(5ms);
        return Status::cancelled();
    });
    ASSERT_TRUE(test::waitUntil([&] { return aiStarted.load(); }, 2s));
    const JobId data = m.submit("data job", JobLane::Background, [](JobContext&) { return Status::ok(); });
    ASSERT_TRUE(m.waitFor(data, 2s));
    EXPECT_EQ(stateOf(m, data), JobState::Completed);
    EXPECT_EQ(m.snapshot(ai)->lane, JobLane::Assistant);
    EXPECT_STREQ(toString(JobLane::Assistant), "assistant");
    m.cancel(ai);
    ASSERT_TRUE(m.waitFor(ai, 2s));
    EXPECT_EQ(stateOf(m, ai), JobState::Cancelled);
}

TEST(JobManager, PausedJobHoldsAtItsBatchBoundaryAndResumesOrCancels) {
    JobManager m;
    std::atomic<int> batches{0};
    const JobId id = m.submit("batches", JobLane::Background, [&](JobContext& ctx) {
        for (int i = 0; i < 400; ++i) {
            ctx.waitIfPaused();
            if (ctx.isCancelled()) return Status::cancelled();
            ++batches;
            std::this_thread::sleep_for(2ms);
        }
        return Status::ok();
    });
    ASSERT_TRUE(test::waitUntil([&] { return batches.load() > 3; }, 2s));
    EXPECT_TRUE(m.pause(id));
    EXPECT_TRUE(m.snapshot(id)->paused);
    std::this_thread::sleep_for(50ms);  // let the batch in flight finish
    const int held = batches.load();
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(batches.load(), held);  // nothing ran while paused
    EXPECT_TRUE(m.resume(id));
    ASSERT_TRUE(m.waitFor(id, 10s));
    EXPECT_EQ(stateOf(m, id), JobState::Completed);
    EXPECT_EQ(batches.load(), 400);
    EXPECT_FALSE(m.snapshot(id)->paused);
    EXPECT_FALSE(m.pause(id));  // terminal

    // Cancelling a paused job releases it.
    const JobId id2 = m.submit("paused then cancelled", JobLane::Background, [&](JobContext& ctx) {
        for (;;) {
            ctx.waitIfPaused();
            if (ctx.isCancelled()) return Status::cancelled();
            std::this_thread::sleep_for(1ms);
        }
    });
    ASSERT_TRUE(test::waitUntil([&] { return stateOf(m, id2) == JobState::Running; }, 2s));
    EXPECT_TRUE(m.pause(id2));
    EXPECT_TRUE(m.cancel(id2));
    ASSERT_TRUE(m.waitFor(id2, 2s));
    EXPECT_EQ(stateOf(m, id2), JobState::Cancelled);
}

TEST(JobManager, FailureAndExceptionsAreContained) {
    JobManager m;
    const JobId a = m.submit("fails", JobLane::Background, [](JobContext&) { return Status(ErrorCode::IoError, "boom"); });
    const JobId b = m.submit("throws", JobLane::Background, [](JobContext&) -> Status { throw std::runtime_error("kaput"); });
    const JobId c = m.submit("ok after", JobLane::Background, [](JobContext&) { return Status::ok(); });
    ASSERT_TRUE(m.waitFor(c, 5s));
    EXPECT_EQ(stateOf(m, a), JobState::Failed);
    EXPECT_NE(m.snapshot(a)->error.find("boom"), std::string::npos);
    EXPECT_EQ(stateOf(m, b), JobState::Failed);
    EXPECT_NE(m.snapshot(b)->error.find("kaput"), std::string::npos);
    EXPECT_EQ(stateOf(m, c), JobState::Completed);
}

TEST(JobManager, CancelRunningJobCooperativelyAndMeasuresLatency) {
    JobManager m;
    std::atomic<bool> started{false};
    const JobId id = m.submit("loop", JobLane::Background, [&](JobContext& ctx) {
        started = true;
        while (!ctx.isCancelled()) std::this_thread::sleep_for(1ms);
        return Status::cancelled();
    });
    ASSERT_TRUE(test::waitUntil([&] { return started.load(); }, 2s));
    EXPECT_TRUE(m.cancel(id));
    ASSERT_TRUE(m.waitFor(id, 2s));
    const auto s = *m.snapshot(id);
    EXPECT_EQ(s.state, JobState::Cancelled);
    EXPECT_GE(s.cancelLatencyMs, 0.0);
    EXPECT_LT(s.cancelLatencyMs, 500.0);
    EXPECT_FALSE(m.cancel(id));  // terminal
}

TEST(JobManager, CancelQueuedJobNeverRuns) {
    JobManager m;  // 1 background thread
    std::atomic<bool> release{false};
    std::atomic<bool> secondRan{false};
    const JobId blocker = m.submit("blocker", JobLane::Background, [&](JobContext&) {
        while (!release) std::this_thread::sleep_for(1ms);
        return Status::ok();
    });
    const JobId queued = m.submit("queued", JobLane::Background, [&](JobContext&) {
        secondRan = true;
        return Status::ok();
    });
    EXPECT_EQ(stateOf(m, queued), JobState::Queued);
    EXPECT_TRUE(m.cancel(queued));
    EXPECT_EQ(stateOf(m, queued), JobState::Cancelled);
    release = true;
    ASSERT_TRUE(m.waitFor(blocker, 2s));
    m.waitIdle();
    EXPECT_FALSE(secondRan.load());
}

TEST(JobManager, InteractiveLaneIsNotBlockedByBackgroundWork) {
    JobManager m(JobManagerConfig{1, 1});
    std::atomic<bool> release{false};
    const JobId bg = m.submit("long background", JobLane::Background, [&](JobContext&) {
        while (!release) std::this_thread::sleep_for(1ms);
        return Status::ok();
    });
    // Occupy the background lane first; on a loaded machine its thread may not have started yet.
    ASSERT_TRUE(test::waitUntil([&] { return stateOf(m, bg) == JobState::Running; }, 5s));
    const JobId fg = m.submit("page fetch", JobLane::Interactive, [](JobContext&) { return Status::ok(); });
    EXPECT_TRUE(m.waitFor(fg, 2s)) << "interactive job queued behind background job";
    EXPECT_EQ(stateOf(m, bg), JobState::Running);
    release = true;
    m.waitIdle();
}

TEST(JobManager, BoundedConcurrencyPerLane) {
    JobManager m(JobManagerConfig{1, 2});
    std::atomic<int> running{0}, peak{0};
    std::vector<JobId> ids;
    for (int i = 0; i < 8; ++i) {
        ids.push_back(m.submit("w", JobLane::Background, [&](JobContext&) {
            const int now = ++running;
            int p = peak.load();
            while (now > p && !peak.compare_exchange_weak(p, now)) {
            }
            std::this_thread::sleep_for(15ms);
            --running;
            return Status::ok();
        }));
    }
    m.waitIdle();
    EXPECT_EQ(peak.load(), 2);
}

TEST(JobManager, OnFinishedCallbackAndShutdownCancelsEverything) {
    std::atomic<int> finished{0};
    std::atomic<bool> started{false};
    {
        JobManager m;
        m.submit("runs until cancelled", JobLane::Background, [&](JobContext& ctx) {
            started = true;
            while (!ctx.isCancelled()) std::this_thread::sleep_for(1ms);
            return Status::cancelled();
        }, [&](const JobSnapshot& s) { if (s.state == JobState::Cancelled) ++finished; });
        m.submit("never starts", JobLane::Background, [](JobContext&) { return Status::ok(); },
                 [&](const JobSnapshot& s) { if (s.state == JobState::Cancelled) ++finished; });
        ASSERT_TRUE(test::waitUntil([&] { return started.load(); }, 2s));
    }  // destructor: shutdown
    EXPECT_EQ(finished.load(), 2);
}

TEST(JobManager, HistoryIsBounded) {
    JobManagerConfig cfg;
    cfg.historyLimit = 10;
    JobManager m(cfg);
    for (int i = 0; i < 50; ++i) m.submit("j", JobLane::Interactive, [](JobContext&) { return Status::ok(); });
    m.waitIdle();
    EXPECT_LE(m.snapshots().size(), 10u);
}
