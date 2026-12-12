// Worker resilience: memory budgeting, staged cancellation (graceful vs forced),
// job identity, schema-version compatibility and native input validation.
#include <gtest/gtest.h>

#include <windows.h>

#include <QCoreApplication>

#include <atomic>
#include <chrono>
#include <set>
#include <thread>

#include "data/arrow/ArrowIpc.h"
#include "data/synthetic/SyntheticScada.h"
#include "support/TestUtil.h"
#include "workers/WorkerClient.h"

using namespace eda;
using namespace eda::workers;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

constexpr std::uint64_t MiB = 1ull << 20;

WorkerConfig workerConfig(const fs::path& jobsRoot) {
    WorkerConfig c;
    c.python = test::setting("EDA_WORKER_PYTHON", EDA_TEST_WORKER_PYTHON_DEFAULT);
    c.workerSrc = test::setting("EDA_WORKER_SRC", EDA_TEST_WORKER_SRC_DEFAULT);
    c.jobsRoot = jobsRoot;
    c.timeout = 300s;
    c.memory.heavy.maxBytes = lowSpecProfile().workerHeavyMaxBytes;  // low-spec profile: 1.5 GB
    return c;
}

#define REQUIRE_WORKER(cfg)                                                                  \
    do {                                                                                     \
        const auto a__ = checkAvailability(cfg);                                             \
        if (!a__.available) GTEST_SKIP() << "worker environment unavailable: " << a__.reason; \
    } while (0)

struct ScopedEnv {
    std::wstring name;
    ScopedEnv(const wchar_t* n, const wchar_t* v) : name(n) { SetEnvironmentVariableW(n, v); }
    ~ScopedEnv() { SetEnvironmentVariableW(name.c_str(), nullptr); }
};

class Resilience : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        dir_ = new test::TempDir("wres");
        auto f = test::openMemoryDb(2);
        data::synthetic::ScadaSpec spec;
        spec.rows = 10000;
        spec.turbines = 5;
        ASSERT_TRUE(data::synthetic::generateAll(f.conn, spec).isOk());
        ASSERT_TRUE(data::exportToIpcFile(f.conn, data::StreamSource::query(
            "SELECT ts, wind_speed, rotor_rpm, power_kw FROM scada WHERE power_kw IS NOT NULL"), data()).isOk());
    }
    static void TearDownTestSuite() { delete dir_; }
    static fs::path data() { return dir_->path() / "scada.arrow"; }
    static WorkerJob job(const std::string& id, const std::string& model = "ridge") {
        return {id, data(), "regression", "power_kw", {"wind_speed"}, "ts", model};
    }
    static WorkerResult cancelAfter(const WorkerConfig& cfg, const WorkerJob& j, std::chrono::milliseconds after) {
        CancellationToken token;
        std::thread t([&] {
            std::this_thread::sleep_for(after);
            token.requestCancel();
        });
        auto r = runWorkerJob(cfg, j, &token);
        t.join();
        EXPECT_TRUE(r.isOk());
        return r.isOk() ? *r : WorkerResult{};
    }
    // Cancels as soon as the job has written its temp result (".tmp-" under a directory named after
    // the job), or at `cap`. A fixed delay raced worker start-up under parallel test load.
    static WorkerResult cancelWhenTempResultExists(const WorkerConfig& cfg, const WorkerJob& j, std::chrono::milliseconds cap) {
        CancellationToken token;
        std::atomic<bool> done{false};
        std::thread t([&] {
            const auto deadline = std::chrono::steady_clock::now() + cap;
            while (!done && std::chrono::steady_clock::now() < deadline) {
                std::error_code ec;
                for (fs::recursive_directory_iterator it(cfg.jobsRoot, ec), end; !ec && it != end; it.increment(ec)) {
                    const auto name = it->path().filename().string();
                    if (name.find(".tmp-") != std::string::npos && it->path().parent_path().filename().string().find(j.jobId) != std::string::npos) {
                        token.requestCancel();
                        return;
                    }
                }
                std::this_thread::sleep_for(20ms);
            }
            token.requestCancel();
        });
        auto r = runWorkerJob(cfg, j, &token);
        done = true;
        t.join();
        EXPECT_TRUE(r.isOk());
        return r.isOk() ? *r : WorkerResult{};
    }
    static test::TempDir* dir_;
};
test::TempDir* Resilience::dir_ = nullptr;

}  // namespace

// ---------------------------------------------------------------- memory budgeting
TEST(ResourceBudget, GrantsCapsAndRejectsFromAvailableMemory) {
    MemoryPolicy pol;  // reserve 768 MiB phys / 1 GiB commit; light 384..1024 MiB; heavy 1..4 GiB
    SystemMemory plenty{8192 * MiB, 6000 * MiB, 16384 * MiB, 12000 * MiB};
    auto d = computeBudget(WorkloadProfile::HeavyMl, pol, plenty);
    EXPECT_TRUE(d.allowed);
    EXPECT_EQ(d.budgetBytes, 4096 * MiB) << "capped at the heavy profile maximum";

    SystemMemory tight{8192 * MiB, 1300 * MiB, 16384 * MiB, 9000 * MiB};
    d = computeBudget(WorkloadProfile::LightEda, pol, tight);
    EXPECT_TRUE(d.allowed);
    EXPECT_EQ(d.budgetBytes, 532 * MiB) << "1300 available - 768 reserve";
    d = computeBudget(WorkloadProfile::HeavyMl, pol, tight);
    EXPECT_FALSE(d.allowed) << "heavy profile needs >= 1 GiB of headroom";
    EXPECT_NE(d.reason.find("job not started"), std::string::npos);

    SystemMemory commitStarved{8192 * MiB, 6000 * MiB, 16384 * MiB, 1200 * MiB};
    d = computeBudget(WorkloadProfile::LightEda, pol, commitStarved);
    EXPECT_FALSE(d.allowed) << "commit headroom (1200 - 1024 = 176 MiB) is the binding constraint";

    const auto live = querySystemMemory();
    EXPECT_GT(live.totalPhysical, 0u);
    EXPECT_GT(live.availableCommit, 0u);
    std::printf("  live: available physical %.0f MiB, available commit %.0f MiB -> light budget %.0f MiB, heavy %s\n",
                double(live.availablePhysical) / MiB, double(live.availableCommit) / MiB,
                double(computeBudget(WorkloadProfile::LightEda, pol, live).budgetBytes) / MiB,
                computeBudget(WorkloadProfile::HeavyMl, pol, live).allowed ? "granted" : "would be rejected");
}

TEST_F(Resilience, InsufficientMemoryRejectsWithoutStartingAProcess) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    cfg.memory.reservePhysicalBytes = querySystemMemory().totalPhysical;  // nothing can ever be granted
    auto r = runWorkerJob(cfg, job("t-nomem"));
    ASSERT_TRUE(r.isOk());
    EXPECT_EQ(r->status, "rejected_insufficient_memory");
    EXPECT_FALSE(r->budget.allowed);
    EXPECT_EQ(r->process.elapsedMs, 0.0) << "no worker process may be started";
    std::printf("  rejection reason: %s\n", r->errorMessage.c_str());
}

TEST_F(Resilience, DeferralWaitsThenRejectsWhenMemoryNeverFreesUp) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    cfg.memory.reservePhysicalBytes = querySystemMemory().totalPhysical;
    cfg.memoryWait = 1500ms;
    const auto t0 = std::chrono::steady_clock::now();
    auto r = runWorkerJob(cfg, job("t-defer"));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ASSERT_TRUE(r.isOk());
    EXPECT_EQ(r->status, "rejected_insufficient_memory");
    EXPECT_GE(ms, 1400.0) << "job should have been deferred for the configured wait";
}

TEST_F(Resilience, MemoryExhaustionInsideTheBudgetIsAStructuredError) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    // Far below what the ML stack needs. 120 MiB was not: a LightGBM fit on this fixture peaked at
    // 118 MiB and succeeded (observed 2026-11-24), so the OOM path was never exercised.
    cfg.memory.light = {32 * MiB, 64 * MiB};
    auto r = runWorkerJob(cfg, job("t-oom", "lightgbm"));
    ASSERT_TRUE(r.isOk());
    std::printf("  status=%s kind=%s exit=%d peak_job=%.0f MiB budget=%.0f MiB\n", r->status.c_str(), r->errorKind.c_str(),
                r->workerExitCode, double(r->process.peakJobMemoryBytes) / MiB, double(r->budget.budgetBytes) / MiB);
    const bool structured = (r->status == "error" && r->errorKind == "out_of_memory") || r->status == "memory_limit_exceeded";
    EXPECT_TRUE(structured) << r->status << " / " << r->errorKind << ": " << r->errorMessage;
    EXPECT_LE(r->process.peakJobMemoryBytes, r->budget.budgetBytes + 8 * MiB) << "Job Object limit not enforced";
    EXPECT_TRUE(r->resultJson.empty() || r->errorKind == "out_of_memory");
}

// ---------------------------------------------------------------- cancellation stages
TEST_F(Resilience, CancellationDuringDataReadingIsGraceful) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    ScopedEnv hooks(L"EDA_WORKER_ENABLE_TEST_HOOKS", L"1"), delays(L"EDA_WORKER_TEST_DELAYS", L"load:30");
    const auto r = cancelAfter(cfg, job("t-cancel-load"), 4000ms);  // after interpreter start-up, inside 'load'
    std::printf("  load-stage cancel: %s/%s graceful=%d latency %.0f ms\n", r.status.c_str(), r.errorKind.c_str(),
                int(r.process.cancelGraceful), r.process.cancelLatencyMs);
    EXPECT_EQ(r.status, "cancelled");
    EXPECT_TRUE(r.process.cancelGraceful) << "worker should observe the cancel request file";
    EXPECT_EQ(r.process.exitCode, 6u);
    EXPECT_TRUE(r.resultJson.empty()) << "a cancelled job's result must never be accepted";
}

TEST_F(Resilience, CancellationDuringModelFittingIsForcedThroughTheJobObject) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    cfg.cancelGracePeriod = 1s;
    ScopedEnv hooks(L"EDA_WORKER_ENABLE_TEST_HOOKS", L"1"), delays(L"EDA_WORKER_TEST_DELAYS", L"fit:40");
    const auto r = cancelAfter(cfg, job("t-cancel-fit"), 8000ms);  // inside the non-interruptible fit
    std::printf("  fit-stage cancel: forced=%d latency %.0f ms\n", int(r.process.cancelForced), r.process.cancelLatencyMs);
    EXPECT_EQ(r.status, "cancelled");
    EXPECT_TRUE(r.process.cancelForced);
    EXPECT_EQ(r.process.exitCode, 130u) << "terminated through the Job Object";
    EXPECT_LT(r.process.cancelLatencyMs, 1000.0 + 2000.0);
    EXPECT_FALSE(fs::exists(r.jobDir / "manifest.json.result.json"));
    EXPECT_TRUE(r.resultJson.empty());
}

TEST_F(Resilience, CancellationDuringResultWritingNeverPublishesAPartialResult) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    cfg.cancelGracePeriod = 500ms;
    // Writing stalls between the temp file and the atomic rename.
    ScopedEnv hooks(L"EDA_WORKER_ENABLE_TEST_HOOKS", L"1"), delays(L"EDA_WORKER_TEST_DELAYS", L"write:40");
    const auto r = cancelWhenTempResultExists(cfg, job("t-cancel-write"), 30000ms);
    EXPECT_EQ(r.status, "cancelled");
    EXPECT_FALSE(fs::exists(r.jobDir / "manifest.json.result.json")) << "the final result must not exist";
    bool tmpSeen = false;
    for (const auto& e : fs::directory_iterator(r.jobDir)) tmpSeen |= e.path().filename().string().find(".tmp-") != std::string::npos;
    EXPECT_TRUE(tmpSeen) << "precondition: the temp result was written before cancellation";
    EXPECT_TRUE(r.resultJson.empty());
}

// ---------------------------------------------------------------- identity, versions, inputs
TEST(WorkerIntegrity, JobIdsAreUnique) {
    std::set<std::string> ids;
    for (int i = 0; i < 2000; ++i) ids.insert(makeJobId());
    EXPECT_EQ(ids.size(), 2000u);
}

TEST(WorkerIntegrity, NewerResultSchemaVersionIsRejected) {
    const std::string v2 = R"({"schema_version":2,"job_id":"j","status":"ok","exit_code":0,"worker":{},"versions":{}})";
    const std::string why = validateResultDocument(v2, "j");
    EXPECT_NE(why.find("unsupported schema_version 2"), std::string::npos) << why;
}

TEST_F(Resilience, SameJobIdTwiceUsesDistinctDirectories) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    cfg.keepArtifactsOnSuccess = true;
    auto a = runWorkerJob(cfg, job("t-same"));
    auto b = runWorkerJob(cfg, job("t-same"));
    ASSERT_TRUE(a.isOk() && b.isOk());
    EXPECT_EQ(a->status, "ok");
    EXPECT_EQ(b->status, "ok");
    EXPECT_NE(a->jobDir, b->jobDir);
}

TEST_F(Resilience, NativeInputValidationRejectsBadPathsBeforeStartingPython) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    test::writeText(dir_->path() / "data.csv", "a\n1\n");
    for (const fs::path& p : {fs::path("relative.arrow"), dir_->path() / "data.csv", dir_->path() / "missing.arrow",
                              dir_->path() / "jobs"}) {
        WorkerJob j{"t-input", p, "regression", "power_kw", {"wind_speed"}, "ts", "ridge"};
        auto r = runWorkerJob(cfg, j);
        ASSERT_TRUE(r.isOk());
        EXPECT_EQ(r->status, "invalid_input") << p;
        EXPECT_EQ(r->errorKind, "invalid_input_path");
        EXPECT_EQ(r->process.elapsedMs, 0.0) << "no worker started for " << p;
    }
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
