// GUI responsiveness while the ML worker hangs, crashes or trains (offscreen Qt).
#include <gtest/gtest.h>

#include <QApplication>
#include <QElapsedTimer>

#include "support/TestUtil.h"
#include "ui/JobController.h"
#include "ui/MetricsMonitor.h"
#include "workers/WorkerProcess.h"

using namespace eda;
using namespace eda::ui;
using namespace eda::workers;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

struct Fixture : ::testing::Test {
    void SetUp() override {
        python = test::setting("EDA_WORKER_PYTHON", EDA_TEST_WORKER_PYTHON_DEFAULT);
        if (!fs::exists(python)) GTEST_SKIP() << "worker venv missing: " << python;
        jobs = std::make_shared<JobManager>(JobManagerConfig{1, 1});
        controller = std::make_unique<JobController>(jobs);
    }
    void TearDown() override {
        if (jobs) jobs->shutdown();
    }
    // Runs `code` in a worker-like child process on the background lane while the GUI
    // event loop spins; returns the job's final snapshot and the GUI lag statistics.
    JobSnapshot runAndMeasure(const std::wstring& code, std::chrono::milliseconds timeout, int cancelAfterMs,
                              UiLagProbe& probe) {
        auto dir = std::make_shared<test::TempDir>("wui");
        const fs::path py = python;
        const JobId id = controller->submit("worker-ui", JobLane::Background, [=](JobContext& ctx) -> Status {
            ProcessSpec s;
            s.executable = py;
            s.args = {L"-I", L"-c", code};
            s.stdoutPath = dir->path() / "out.log";
            s.stderrPath = dir->path() / "err.log";
            s.timeout = timeout;
            s.token = &ctx.token();
            EDA_ASSIGN_OR_RETURN(ProcessOutcome o, runProcess(s));
            if (o.end == ProcessEnd::Cancelled) return Status::cancelled("worker cancelled");
            if (o.end == ProcessEnd::TimedOut) return Status(ErrorCode::Internal, "worker timed out");
            return o.exitCode == 0 ? Status::ok() : Status(ErrorCode::Internal, "worker exit " + std::to_string(o.exitCode));
        });
        probe.reset();
        probe.start();
        QElapsedTimer t;
        t.start();
        bool cancelled = false;
        while (!(jobs->snapshot(id) && isTerminal(jobs->snapshot(id)->state)) && t.elapsed() < 60000) {
            if (cancelAfterMs >= 0 && !cancelled && t.elapsed() > cancelAfterMs) {
                controller->cancel(id);  // issued from the GUI thread
                cancelled = true;
            }
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        probe.stop();
        const auto snap = *jobs->snapshot(id);
        std::printf("[ worker-ui ] state=%s run=%.0f ms cancel_latency=%.1f ms | GUI lag p50=%.2f p95=%.2f p99=%.2f "
                    "max=%.2f ms (%d samples)\n",
                    toString(snap.state), snap.runMs, snap.cancelLatencyMs, probe.percentileLagMs(0.5),
                    probe.percentileLagMs(0.95), probe.percentileLagMs(0.99), probe.maxLagMs(), probe.sampleCount());
        EXPECT_GE(probe.sampleCount(), 300) << "too few lag samples for a meaningful percentile";
        return snap;
    }
    std::string python;
    std::shared_ptr<JobManager> jobs;
    std::unique_ptr<JobController> controller;
};

}  // namespace

TEST_F(Fixture, HungWorkerIsCancelledFromTheGuiAndGuiStaysResponsive) {
    UiLagProbe probe(5, 20000);
    const auto snap = runAndMeasure(L"import time; time.sleep(600)", 120s, 1500, probe);
    EXPECT_EQ(snap.state, JobState::Cancelled);
    EXPECT_LT(snap.cancelLatencyMs, 1000.0);
    EXPECT_LT(probe.percentileLagMs(0.95), 50.0);
}

TEST_F(Fixture, HungWorkerHitsTheDedicatedTwoSecondTimeout) {
    UiLagProbe probe(5, 20000);
    const auto snap = runAndMeasure(L"import time; time.sleep(600)", 2s, -1, probe);
    EXPECT_EQ(snap.state, JobState::Failed);
    EXPECT_NE(snap.error.find("timed out"), std::string::npos);
    EXPECT_LT(probe.percentileLagMs(0.95), 50.0);
}

TEST_F(Fixture, CrashingWorkerIsReportedAndGuiStaysResponsive) {
    UiLagProbe probe(5, 20000);
    // Hard crash: access violation inside the interpreter (no Python exception handling possible).
    // The worker lives ~2 s first so the lag probe collects enough samples (an immediate crash ends in ~120 ms).
    const auto snap = runAndMeasure(L"import ctypes, time; time.sleep(2); ctypes.string_at(0)", 60s, -1, probe);
    EXPECT_EQ(snap.state, JobState::Failed);
    EXPECT_LT(probe.percentileLagMs(0.95), 50.0);
}

TEST_F(Fixture, CpuBusyWorkerDoesNotStarveTheGui) {
    UiLagProbe probe(5, 20000);
    const auto snap = runAndMeasure(
        L"import numpy as np, time\nt=time.time()\nwhile time.time()-t < 3: np.linalg.svd(np.random.rand(300,300))", 60s, -1, probe);
    EXPECT_EQ(snap.state, JobState::Completed);
    EXPECT_LT(probe.percentileLagMs(0.95), 50.0);
}

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
