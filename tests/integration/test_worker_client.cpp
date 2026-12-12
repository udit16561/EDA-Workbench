// Native worker client: process reliability, result contract, real worker jobs.
// Requires the worker venv; worker-dependent tests SKIP (reported) when it is missing.
#include <gtest/gtest.h>

#include <windows.h>
#include <shellapi.h>  // CommandLineToArgvW (excluded by WIN32_LEAN_AND_MEAN)

#include <QCoreApplication>

#include <chrono>
#include <fstream>
#include <thread>

#include "data/arrow/ArrowIpc.h"
#include "data/samples/Samples.h"
#include "data/synthetic/SyntheticScada.h"
#include "support/TestUtil.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <optional>

#include "project/PipelineExport.h"

#include "workers/ModelCompare.h"
#include "workers/PipelineRun.h"
#include "workers/WorkerCheck.h"
#include "workers/WorkerClient.h"

using namespace eda;
using namespace eda::workers;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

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

ProcessSpec pythonSpec(const WorkerConfig& c, const fs::path& dir, const std::wstring& code) {
    ProcessSpec s;
    s.executable = c.python;
    s.args = {L"-I", L"-c", code};
    s.workingDirectory = dir;
    s.stdoutPath = dir / "out.log";
    s.stderrPath = dir / "err.log";
    return s;
}

bool processAlive(DWORD pid) {
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    const bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return alive;
}

}  // namespace

// ---------------------------------------------------------------- argv quoting
TEST(WorkerProcess, ArgumentQuotingFollowsWindowsRules) {
    EXPECT_EQ(quoteArgument(L"plain"), L"plain");
    EXPECT_EQ(quoteArgument(L""), L"\"\"");
    EXPECT_EQ(quoteArgument(L"a b"), L"\"a b\"");
    EXPECT_EQ(quoteArgument(L"say \"hi\""), L"\"say \\\"hi\\\"\"");
    EXPECT_EQ(quoteArgument(L"C:\\dir with space\\"), L"\"C:\\dir with space\\\\\"");
    // Round trip through the OS parser for hostile strings.
    for (const std::wstring s : {L"a\"b", L"x\\\\\"y", L"& calc.exe &", L"\"; rm -rf / ; \"", L"tab\there", L"ü✓ path\\"}) {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW((L"prog " + quoteArgument(s)).c_str(), &argc);
        ASSERT_EQ(argc, 2);
        EXPECT_EQ(std::wstring(argv[1]), s);
        LocalFree(argv);
    }
}

// ---------------------------------------------------------------- process control
TEST(WorkerProcess, SeparateStdoutAndStderrAndExitCode) {
    test::TempDir dir("wp");
    auto cfg = workerConfig(dir.path());
    REQUIRE_WORKER(cfg);
    auto o = runProcess(pythonSpec(cfg, dir.path(), L"import sys; print('to-out'); print('to-err', file=sys.stderr); sys.exit(7)"));
    ASSERT_TRUE(o.isOk()) << o.status().toString();
    EXPECT_EQ(o->end, ProcessEnd::Exited);
    EXPECT_EQ(o->exitCode, 7u);
    EXPECT_NE(test::readBinary(dir / "out.log").find("to-out"), std::string::npos);
    EXPECT_EQ(test::readBinary(dir / "out.log").find("to-err"), std::string::npos);
    EXPECT_NE(test::readBinary(dir / "err.log").find("to-err"), std::string::npos);
}

TEST(WorkerProcess, TimeoutKillsWorkerAndItsGrandchild) {
    test::TempDir dir("wp");
    auto cfg = workerConfig(dir.path());
    REQUIRE_WORKER(cfg);
    // The worker spawns a grandchild that would outlive it, records its PID, then hangs.
    const fs::path pidFile = dir / "grandchild.pid";
    auto spec = pythonSpec(cfg, dir.path(),
                           L"import subprocess, sys, time; p = subprocess.Popen([sys.executable, '-c', 'import time; "
                           L"time.sleep(600)']); open(r'" + pidFile.wstring() + L"', 'w').write(str(p.pid)); time.sleep(600)");
    spec.timeout = 4s;  // dedicated failure scenario: short timeout on purpose
    auto o = runProcess(spec);
    ASSERT_TRUE(o.isOk());
    EXPECT_EQ(o->end, ProcessEnd::TimedOut);
    EXPECT_GE(o->processesInJob, 2u);
    ASSERT_TRUE(fs::exists(pidFile)) << "grandchild was not started within the timeout";
    const DWORD pid = static_cast<DWORD>(std::stoul(test::readBinary(pidFile)));
    std::this_thread::sleep_for(300ms);
    EXPECT_FALSE(processAlive(pid)) << "grandchild survived the worker's termination";
}

TEST(WorkerProcess, CancellationIsPrompt) {
    test::TempDir dir("wp");
    auto cfg = workerConfig(dir.path());
    REQUIRE_WORKER(cfg);
    CancellationToken token;
    auto spec = pythonSpec(cfg, dir.path(), L"import time; time.sleep(600)");
    spec.token = &token;
    std::thread canceller([&] {
        std::this_thread::sleep_for(800ms);
        token.requestCancel();
    });
    const auto t0 = std::chrono::steady_clock::now();
    auto o = runProcess(spec);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    canceller.join();
    ASSERT_TRUE(o.isOk());
    EXPECT_EQ(o->end, ProcessEnd::Cancelled);
    EXPECT_LT(ms, 800 + 1000);
}

TEST(WorkerProcess, MissingExecutableIsAnErrorNotACrash) {
    ProcessSpec s;
    s.executable = "Z:/no/such/python.exe";
    auto o = runProcess(s);
    EXPECT_FALSE(o.isOk());
}

// ---------------------------------------------------------------- result contract
TEST(WorkerResultContract, RejectsPartialOrInconsistentDocuments) {
    const std::string ok = R"({"schema_version":1,"job_id":"j1","status":"ok","exit_code":0,
        "worker":{"version":"0","python":"3.13","pid":1},"versions":{},
        "model":{"name":"ridge","task":"regression","preprocessing_fit_on":"train"},
        "data":{"format":"arrow","rows":10,"columns":2,"features":["a"],"target":"y"},
        "split":{"kind":"chronological","train_rows":8,"validation_rows":2},
        "metrics":{"train":{"mae":1},"validation":{"mae":2}},"baseline":{"name":"train_mean","validation":{"mae":3}},
        "leakage_checks":{},"timings_ms":{"load":1,"fit":1,"predict":1,"total":3}})";
    EXPECT_EQ(validateResultDocument(ok, "j1"), "");
    EXPECT_NE(validateResultDocument(ok.substr(0, ok.size() / 2), "j1"), "") << "truncated (partial) file accepted";
    EXPECT_NE(validateResultDocument(ok, "other-job"), "") << "result for another job accepted";
    std::string badCode = ok;
    badCode.replace(badCode.find("\"exit_code\":0"), 13, "\"exit_code\":3");
    EXPECT_NE(validateResultDocument(badCode, "j1"), "");
    std::string leak = ok;
    leak.replace(leak.find("\"preprocessing_fit_on\":\"train\""), 30, "\"preprocessing_fit_on\":\"all!\"");
    EXPECT_NE(validateResultDocument(leak, "j1"), "") << "preprocessing fitted on all data accepted";
    const std::string errNoObject = R"({"schema_version":1,"job_id":"j1","status":"error","exit_code":2,
        "worker":{},"versions":{}})";
    EXPECT_NE(validateResultDocument(errNoObject, "j1"), "") << "error result without error object accepted";
}

// ---------------------------------------------------------------- real worker jobs
class WorkerJobs : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        dir_ = new test::TempDir("wjobs");
        auto f = test::openMemoryDb(2);
        data::synthetic::ScadaSpec spec;
        spec.rows = 10000;
        spec.turbines = 5;
        ASSERT_TRUE(data::synthetic::generateAll(f.conn, spec).isOk());
        const std::string sel = "SELECT ts, wind_speed, rotor_rpm, power_kw FROM scada WHERE power_kw IS NOT NULL";
        ASSERT_TRUE(data::exportToIpcFile(f.conn, data::StreamSource::query(sel), dir_->path() / fs::path(u8"in put ü.arrow")).isOk());
    }
    static void TearDownTestSuite() { delete dir_; }
    static test::TempDir* dir_;
};
test::TempDir* WorkerJobs::dir_ = nullptr;

TEST_F(WorkerJobs, RegressionJobReturnsValidatedResultAndCleansUp) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    WorkerJob job{"t-reg", dir_->path() / fs::path(u8"in put ü.arrow"), "regression", "power_kw", {"wind_speed", "rotor_rpm"}, "ts", "ridge"};
    auto r = runWorkerJob(cfg, job);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->status, "ok") << r->errorKind << ": " << r->errorMessage << " (logs in " << r->jobDir << ")";
    EXPECT_EQ(r->modelName, "ridge");
    EXPECT_GT(r->rows, 9000);
    EXPECT_EQ(r->features, 2);
    EXPECT_TRUE(r->trainBeforeValidation);
    ASSERT_TRUE(r->validationMetrics.count("mae") && r->baselineMetrics.count("mae"));
    EXPECT_LT(r->validationMetrics["mae"], r->baselineMetrics["mae"]);
    EXPECT_TRUE(r->trainMetrics.count("mae"));
    EXPECT_TRUE(r->versions.count("sklearn"));
    EXPECT_TRUE(r->jobDirRemoved) << "successful job directory not cleaned up";
    std::printf("  worker process %.0f ms, worker-reported total %.0f ms, start-up overhead %.0f ms, "
                "peak job memory %.0f MiB, peak process memory %.0f MiB, budget %.0f MiB\n",
                r->process.elapsedMs, r->timingsMs["total"], r->startupOverheadMs,
                double(r->process.peakJobMemoryBytes) / 1048576.0, double(r->process.peakProcessMemoryBytes) / 1048576.0,
                double(r->budget.budgetBytes) / 1048576.0);
    EXPECT_GT(r->startupOverheadMs, 0.0);
}

TEST_F(WorkerJobs, HostileManifestValuesNeverReachAShell) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    const fs::path marker = dir_->path() / "pwned.txt";
    // If any value were interpolated into a shell command, this would create the marker file.
    WorkerJob job{"t-hostile", dir_->path() / fs::path(u8"in put ü.arrow"), "regression",
                  "x\" & echo pwned > \"" + marker.string() + "\" & \"", {"wind_speed"}, "ts", "ridge"};
    auto r = runWorkerJob(cfg, job);
    ASSERT_TRUE(r.isOk());
    EXPECT_EQ(r->status, "error");
    EXPECT_EQ(r->errorKind, "unknown_column");  // treated as a (nonexistent) column name, nothing else
    EXPECT_FALSE(fs::exists(marker));
    EXPECT_FALSE(r->jobDirRemoved) << "failed jobs keep their directory for diagnosis";
    EXPECT_TRUE(fs::exists(r->stdoutLog) && fs::exists(r->stderrLog));
    EXPECT_TRUE(fs::is_empty(r->jobDir) == false);
    for (const auto& e : fs::directory_iterator(r->jobDir))
        EXPECT_EQ(e.path().string().find(".tmp-"), std::string::npos) << "temporary result left behind";
}

TEST_F(WorkerJobs, InvalidManifestAndBadJobIdAreHandled) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    auto r = runWorkerManifest(cfg, "t-badjson", "{ not json");
    ASSERT_TRUE(r.isOk());
    EXPECT_EQ(r->status, "error");
    EXPECT_EQ(r->errorKind, "invalid_json");
    EXPECT_EQ(r->workerExitCode, 2);
    EXPECT_FALSE(runWorkerManifest(cfg, "../escape", "{}").isOk()) << "path-like job ids must be rejected";
}

TEST_F(WorkerJobs, ConfigurableTimeoutAppliesToRealJobs) {
    auto cfg = workerConfig(dir_->path() / "jobs");
    REQUIRE_WORKER(cfg);
    cfg.timeout = 1ms * 50;  // far below interpreter start-up: the real job must time out cleanly
    WorkerJob job{"t-timeout", dir_->path() / fs::path(u8"in put ü.arrow"), "regression", "power_kw", {"wind_speed"}, "ts", "ridge"};
    auto r = runWorkerJob(cfg, job);
    ASSERT_TRUE(r.isOk());
    EXPECT_EQ(r->status, "timeout");
    EXPECT_TRUE(r->resultJson.empty()) << "no result may be accepted from a terminated worker";
}

TEST(WorkerAvailability, MissingEnvironmentDisablesFeatureWithReason) {
    WorkerConfig c;
    c.python = "Z:/missing/python.exe";
    const auto a = checkAvailability(c);
    EXPECT_FALSE(a.available);
    EXPECT_NE(a.reason.find("native features remain available"), std::string::npos);
}

TEST(WorkerIntegrationCheck, EndToEndFromNativeExportToValidatedResults) {
    test::TempDir dir("wcheck");
    auto cfg = workerConfig(dir.path());
    REQUIRE_WORKER(cfg);
    auto f = test::openMemoryDb(2);
    auto rep = runWorkerIntegrationCheck(f.db, cfg);
    ASSERT_TRUE(rep.isOk()) << rep.status().toString();
    for (const auto& s : rep->steps) std::printf("  [%s] %s  %s\n", s.passed ? "PASS" : "FAIL", s.name.c_str(), s.detail.c_str());
    EXPECT_TRUE(rep->passed);
    EXPECT_EQ(rep->jobs.size(), 2u);
}

// ---------------------------------------------------------------- model comparison (v1.3b)
namespace {

struct Compared {
    analytics::AdvisorFacts facts;
    analytics::ModelComparison result;
};

// Everything the model advisor does after the five confirmations: inspect, export, compare.
Compared compareModels(const WorkerConfig& cfg, const std::string& select, analytics::AdvisorPlan plan, const std::vector<std::string>& extra = {}) {
    Compared out;
    test::TempDir dir("compare");
    auto f = test::openMemoryDb();
    data::DatasetCatalog catalog;
    const auto t = catalog.createDerived(f.conn, data::DatasetInfo{}, "t", select);
    EXPECT_TRUE(t.isOk()) << t.status().toString();
    for (auto c : analytics::kConfirmations) plan.confirmed.insert(c);
    auto facts = analytics::inspectInputs(f.conn, *t, data::rules::detectRoles(*t), plan);
    EXPECT_TRUE(facts.isOk()) << facts.status().toString();
    if (!facts) return out;
    out.facts = *facts;
    std::vector<std::string> chosen = extra;
    for (const auto& i : facts->inputs)
        if (i.proposed) chosen.push_back(i.column);
    CompareJob job{plan, {}, dir / "data.parquet"};
    auto inputs = analytics::compareInputs(plan, *t, *facts, chosen);
    EXPECT_TRUE(inputs.isOk()) << inputs.status().toString();
    if (!inputs) return out;
    job.inputs = *inputs;
    const Status copied = data::executeStatement(f.conn, analytics::compareCopySql(plan, *t, job.inputs, job.dataPath));
    EXPECT_TRUE(copied.isOk()) << copied.toString();
    const auto start = std::chrono::steady_clock::now();
    auto r = runModelComparison(cfg, job);
    EXPECT_TRUE(r.isOk()) << r.status().toString();
    if (r) out.result = *r;
    std::printf("  %llu rows, %zu inputs, %zu folds: %.1f s\n  %s\n", static_cast<unsigned long long>(out.result.rows), job.inputs.size(),
                out.result.folds.size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(),
                analytics::recommend(out.result).text.c_str());
    return out;
}

bool warns(const analytics::ModelComparison& c, const std::string& title) {
    for (const auto& i : analytics::auditComparison(c))
        if (i.level == analytics::AuditLevel::Warning && i.title.find(title) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST(ModelComparisonWorker, FindsTheLeakInTheCustomersSample) {
    test::TempDir dir("compare-customers");
    const auto cfg = workerConfig(dir.path());
    REQUIRE_WORKER(cfg);
    const std::string customers = data::samples::sampleSql(data::samples::Sample::Customers);
    const analytics::AdvisorPlan plan{"outcome", analytics::ModelTask::Classification, "signup_date", "", 5, {}};
    const auto honest = compareModels(cfg, customers, plan);
    ASSERT_EQ(honest.result.models.size(), 4u);
    EXPECT_EQ(honest.result.validation, analytics::ModelValidation::Chronological);
    EXPECT_FALSE(warns(honest.result, "alone predicts the target"));
    // Somebody ticks the column that the advisor left out: the scores are too good, and the audit says why.
    const auto leaking = compareModels(cfg, customers, plan, {"cancel_form"});
    ASSERT_EQ(leaking.result.models.size(), 4u);
    EXPECT_GT(analytics::mean(leaking.result.models[1].test), 0.99);
    EXPECT_TRUE(warns(leaking.result, "'cancel_form' alone predicts the target"));
}

TEST(ModelComparisonWorker, TestsNewMachinesOnLaterRows) {
    test::TempDir dir("compare-sensors");
    const auto cfg = workerConfig(dir.path());
    REQUIRE_WORKER(cfg);
    const auto c = compareModels(cfg, data::samples::sampleSql(data::samples::Sample::Sensors),
                                 {"flow_l_min", analytics::ModelTask::Regression, "ts", "machine", 5, {}});
    ASSERT_GE(c.result.folds.size(), 2u);
    for (const auto& f : c.result.folds) {
        EXPECT_LT(f.trainUntil, f.testFrom);
        EXPECT_GE(f.testGroups, 1u);
        EXPECT_EQ(f.sharedGroups, 0u);
    }
    EXPECT_FALSE(warns(c.result, "Every test group is new"));
}

// The largest comparison (50,000 rows) with many inputs, in the memory of the smallest supported PC.
TEST(ModelComparisonWorker, TheLargestComparisonFitsIntoTheSmallestPc) {
    test::TempDir dir("compare-large");
    const auto cfg = workerConfig(dir.path());
    REQUIRE_WORKER(cfg);
    std::string select = "SELECT i AS row_no, TIMESTAMP '2024-01-01' + INTERVAL (i) MINUTE AS ts, 'c' || hash(i, 99) % 30 AS kind";
    for (int k = 0; k < 30; ++k) select += ", (hash(i, " + std::to_string(k) + ") % 1000000) / 1e6 AS x" + std::to_string(k);
    const auto c = compareModels(cfg, "SELECT * EXCLUDE (row_no), 3 * x0 + x1 * x2 + x3 AS y FROM (" + select + " FROM range(200000) r(i))",
                                 {"y", analytics::ModelTask::Regression, "ts", "", 5, {}});
    EXPECT_EQ(c.result.rows, analytics::kMaxCompareRows);
    EXPECT_EQ(c.result.folds.size(), 5u);
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);  // QJsonDocument needs no event loop, but keep Qt initialised
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

// AI week part 3 (W3b): a pipeline card built by the rules runs in the worker on each built-in sample:
// time order (customers), time and groups (machine sensors), random folds with a text input (tickets).
namespace {

struct CardRun {
    analytics::pipeline::Card card;
    std::optional<PipelineOutcome> outcome;
    bool reproduced = false;  // the exported script gave the same scores
};

CardRun runCard(const WorkerConfig& cfg, data::samples::Sample sample, analytics::AdvisorPlan plan, std::vector<std::string> textCols = {},
                std::vector<std::string> timeCols = {}) {
    CardRun out;
    test::TempDir dir("pipeline-run");
    auto f = test::openMemoryDb();
    data::DatasetCatalog catalog;
    const auto t = catalog.createDerived(f.conn, data::DatasetInfo{}, "t", data::samples::sampleSql(sample));
    EXPECT_TRUE(t.isOk()) << t.status().toString();
    for (auto c : analytics::kConfirmations) plan.confirmed.insert(c);
    auto facts = analytics::inspectInputs(f.conn, *t, data::rules::detectRoles(*t), plan);
    EXPECT_TRUE(facts.isOk()) << facts.status().toString();
    if (!facts) return out;
    analytics::pipeline::Request rq;
    rq.plan = plan;
    rq.facts = *facts;
    for (const auto& i : facts->inputs)
        if (i.proposed || std::find(textCols.begin(), textCols.end(), i.column) != textCols.end()) rq.chosen.push_back(i.column);
    rq.textColumns = textCols;
    rq.timeColumns = timeCols;
    auto card = analytics::pipeline::build(rq);
    EXPECT_TRUE(card.isOk()) << card.status().toString();
    if (!card) return out;
    out.card = *card;
    PipelineJob job{*card, analytics::pipeline::dataInputs(*card, rq), dir / "data.parquet"};
    const Status copied = data::executeStatement(f.conn, analytics::pipeline::copySql(*card, *t, job.inputs, job.dataPath));
    EXPECT_TRUE(copied.isOk()) << copied.toString();
    const auto start = std::chrono::steady_clock::now();
    auto r = runPipeline(cfg, job);
    EXPECT_TRUE(r.isOk()) << r.status().toString();
    if (r) out.outcome = *r;
    // W3c: the exported script and notebook reproduce every score of this run within 1e-6
    if (r) {
        project::PipelineExport e{dir / "export", analytics::pipeline::toJson(*card), job.inputs, job.dataPath, r->result};
        auto files = project::exportPipelineCode(e);
        EXPECT_TRUE(files.isOk()) << files.status().toString();
        if (files) {
            QProcess py;
            py.setWorkingDirectory(QString::fromStdWString(e.folder.wstring()));
            py.start(QString::fromStdWString(cfg.python.wstring()), {QStringLiteral("-I"), QStringLiteral("run_pipeline.py")});
            EXPECT_TRUE(py.waitForFinished(600000));
            const QByteArray outText = py.readAllStandardOutput() + py.readAllStandardError();
            EXPECT_EQ(py.exitCode(), 0) << outText.toStdString();
            out.reproduced = py.exitCode() == 0;
            // the notebook's code cells, run in order
            QFile nb(QString::fromStdWString((e.folder / "pipeline.ipynb").wstring()));
            EXPECT_TRUE(nb.open(QIODevice::ReadOnly));
            QString code;
            for (const QJsonValue c : QJsonDocument::fromJson(nb.readAll()).object()["cells"].toArray())
                if (c.toObject()["cell_type"].toString() == "code")
                    for (const QJsonValue l : c.toObject()["source"].toArray()) code += l.toString();
            QFile cells(QString::fromStdWString((e.folder / "notebook_cells.py").wstring()));
            EXPECT_TRUE(cells.open(QIODevice::WriteOnly));
            cells.write(code.toUtf8());
            cells.close();
            QProcess nbRun;
            nbRun.setWorkingDirectory(QString::fromStdWString(e.folder.wstring()));
            nbRun.start(QString::fromStdWString(cfg.python.wstring()), {QStringLiteral("-I"), QStringLiteral("notebook_cells.py")});
            EXPECT_TRUE(nbRun.waitForFinished(600000));
            EXPECT_EQ(nbRun.exitCode(), 0) << (nbRun.readAllStandardOutput() + nbRun.readAllStandardError()).toStdString();
        }
    }
    std::printf("  %s: chosen %s, holdout %s %.4f, %.1f s\n", t->name.c_str(), r ? r->chosen.c_str() : "-", r ? r->metric.c_str() : "-", r ? r->holdout : 0.0,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    return out;
}

}  // namespace

TEST(PipelineWorker, RunsTheCardOnTheThreeSamples) {
    test::TempDir dir("pipeline-samples");
    const auto cfg = workerConfig(dir.path());
    REQUIRE_WORKER(cfg);
    const auto customers = runCard(cfg, data::samples::Sample::Customers,
                                   analytics::AdvisorPlan{"outcome", analytics::ModelTask::Classification, "signup_date", "", 5, {}});
    ASSERT_TRUE(customers.outcome.has_value());
    EXPECT_EQ(customers.card.validation.splitter, "TimeSeriesSplit");
    EXPECT_EQ(customers.outcome->result["validation"].toString(), "chronological");
    EXPECT_TRUE(std::isfinite(customers.outcome->holdout));
    const auto sensors = runCard(cfg, data::samples::Sample::Sensors,
                                 analytics::AdvisorPlan{"flow_l_min", analytics::ModelTask::Regression, "ts", "machine", 5, {}});
    ASSERT_TRUE(sensors.outcome.has_value());
    EXPECT_EQ(sensors.outcome->result["validation"].toString(), "chronological_group");
    bool lags = false;
    for (const QJsonValue v : sensors.outcome->result["features"].toArray()) lags = lags || v.toString().contains("__lag1");
    EXPECT_TRUE(lags) << "lags for data in time";
    const auto tickets = runCard(cfg, data::samples::Sample::Tickets,
                                 analytics::AdvisorPlan{"priority", analytics::ModelTask::Classification, "", "", 5, {}}, {"message"});
    ASSERT_TRUE(tickets.outcome.has_value());
    EXPECT_EQ(tickets.outcome->result["validation"].toString(), "random");
    // within the low-spec budget
    for (const auto* r : {&customers, &sensors, &tickets}) {
        EXPECT_LT(r->outcome->result["seconds"].toDouble(), r->card.timeLimitS);
        EXPECT_TRUE(r->reproduced) << "exported .py reproduces the scores within 1e-6";
    }
}
