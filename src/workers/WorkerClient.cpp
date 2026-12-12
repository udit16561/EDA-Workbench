#include "workers/WorkerClient.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>

#include "core/Logger.h"

namespace eda::workers {

namespace fs = std::filesystem;

namespace {

std::atomic<std::uint64_t> g_seq{0};
constexpr const char* kCancelFileName = "cancel.request";

std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool safeJobId(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    return std::all_of(id.begin(), id.end(),
                       [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_'; });
}

std::map<std::string, double> numbers(const QJsonObject& o) {
    std::map<std::string, double> m;
    for (auto it = o.begin(); it != o.end(); ++it)
        if (it.value().isDouble()) m[it.key().toStdString()] = it.value().toDouble();
    return m;
}

std::int64_t epochMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

fs::path uniqueJobDir(const WorkerConfig& c, const std::string& jobId) {
    return c.jobsRoot / ("job-" + jobId + "-" + std::to_string(epochMs()) + "-" + std::to_string(g_seq++));
}

// Waits (polling, cancellable) until the profile's memory budget can be granted or `wait` expires.
BudgetDecision acquireBudget(const WorkerConfig& c, WorkloadProfile profile, const CancellationToken* token) {
    const auto deadline = std::chrono::steady_clock::now() + c.memoryWait;
    for (;;) {
        BudgetDecision d = computeBudget(profile, c.memory, querySystemMemory());
        if (d.allowed || std::chrono::steady_clock::now() >= deadline || (token && token->isCancelled())) return d;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
}

}  // namespace

std::string makeJobId(const std::string& prefix) {
    return prefix + "-" + std::to_string(epochMs()) + "-" + std::to_string(g_seq++);
}

WorkerAvailability checkAvailability(const WorkerConfig& c) {
    std::error_code ec;
    if (c.python.empty() || !fs::is_regular_file(c.python, ec))
        return {false, "Python worker environment not found (" + c.python.string() +
                           "). Create it with scripts/install_dependencies.ps1 -Stage python. "
                           "All native features remain available."};
    if (c.workerSrc.empty() || !fs::is_regular_file(c.workerSrc / "eda_worker" / "__main__.py", ec))
        return {false, "Worker sources not found at " + c.workerSrc.string()};
    return {true, {}};
}

std::string validateResultEnvelope(const std::string& json, const std::string& expectedJobId) {
    QJsonParseError perr{};
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(json), &perr);
    if (perr.error != QJsonParseError::NoError) return "result is not valid JSON: " + perr.errorString().toStdString();
    if (!doc.isObject()) return "result is not a JSON object";
    const QJsonObject r = doc.object();
    for (const char* k : {"schema_version", "job_id", "status", "exit_code", "worker", "versions"})
        if (!r.contains(k)) return std::string("missing required key '") + k + "'";
    if (r["schema_version"].toInt(-1) != 1)
        return "unsupported schema_version " + std::to_string(r["schema_version"].toInt(-1)) + " (this build understands 1)";
    const QString status = r["status"].toString();
    // Schema: job_id may be null when the worker could not read it (unparseable/missing manifest).
    // Accept that only for error results; the file comes from this job's own directory.
    const bool unknownIdError = r["job_id"].isNull() && status == "error";
    if (!unknownIdError && r["job_id"].toString().toStdString() != expectedJobId)
        return "job_id does not match the submitted job";
    const int code = r["exit_code"].toInt(-1);
    if (!std::set<int>{0, 2, 3, 4, 5, 6}.count(code)) return "exit_code outside the documented set";
    if (status == "ok") {
        if (code != 0) return "status ok with non-zero exit_code";
    } else if (status == "error") {
        const QJsonObject e = r["error"].toObject();
        if (!e["kind"].isString() || !e["message"].isString()) return "error result lacks error.kind / error.message";
    } else {
        return "status must be 'ok' or 'error'";
    }
    return {};
}

std::string validateResultDocument(const std::string& json, const std::string& expectedJobId) {
    if (std::string why = validateResultEnvelope(json, expectedJobId); !why.empty()) return why;
    const QJsonObject r = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
    if (r["status"].toString() == "ok") {
        for (const char* k : {"model", "data", "split", "metrics", "baseline", "leakage_checks", "timings_ms"})
            if (!r[k].isObject()) return std::string("ok result lacks object '") + k + "'";
        if (r["model"].toObject()["preprocessing_fit_on"].toString() != "train")
            return "preprocessing must be fitted on the training split only";
        const QJsonObject metrics = r["metrics"].toObject();
        if (!metrics["train"].isObject() || !metrics["validation"].isObject()) return "metrics.train / metrics.validation missing";
        const QString kind = r["split"].toObject()["kind"].toString();
        if (kind != "chronological" && kind != "shuffled") return "invalid split.kind";
        for (const char* k : {"load", "fit", "predict", "total"})
            if (!r["timings_ms"].toObject()[k].isDouble()) return std::string("timings_ms.") + k + " missing";
    }
    return {};
}

Result<WorkerResult> runWorkerManifest(const WorkerConfig& config, const std::string& jobId, const std::string& manifestJson,
                                       const CancellationToken* token, WorkloadProfile profile,
                                       const fs::path& jobDirOverride, const ResultValidator& validate) {
    if (!safeJobId(jobId)) return Status(ErrorCode::InvalidArgument, "job id must be 1-64 chars of [A-Za-z0-9_-]");
    const auto avail = checkAvailability(config);
    if (!avail.available) return Status(ErrorCode::NotFound, avail.reason);

    WorkerResult res;
    res.jobId = jobId;
    res.budget = acquireBudget(config, profile, token);
    if (!res.budget.allowed) {
        // Rejected before anything is started: structured, never a crash.
        res.status = "rejected_insufficient_memory";
        res.errorKind = "insufficient_memory";
        res.errorMessage = res.budget.reason;
        logWarn("worker", "Worker job rejected: insufficient memory", {field("job_id", jobId), field("reason", res.budget.reason)});
        return res;
    }

    res.jobDir = jobDirOverride.empty() ? uniqueJobDir(config, jobId) : jobDirOverride;
    std::error_code ec;
    if (fs::exists(res.jobDir, ec) && !fs::is_empty(res.jobDir, ec) && !fs::exists(res.jobDir / "manifest.json"))
        return Status(ErrorCode::InvalidArgument, "job directory already in use: " + res.jobDir.string());
    fs::create_directories(res.jobDir, ec);
    if (ec) return Status(ErrorCode::IoError, "cannot create worker job directory: " + ec.message());
    const fs::path manifest = res.jobDir / "manifest.json";
    const fs::path resultPath = res.jobDir / "manifest.json.result.json";
    if (!fs::exists(manifest)) {
        std::ofstream f(manifest, std::ios::binary);
        f << manifestJson;
        if (!f) return Status(ErrorCode::IoError, "cannot write manifest " + manifest.string());
    }
    res.stdoutLog = res.jobDir / "worker.stdout.log";
    res.stderrLog = res.jobDir / "worker.stderr.log";

    ProcessSpec spec;
    spec.executable = config.python;
    // Fixed argv; the only variable part is our own manifest path.
    spec.args = {L"-X", L"utf8", L"-m", L"eda_worker", L"--job", manifest.wstring()};
    spec.workingDirectory = res.jobDir;
    const std::wstring threads = std::to_wstring(std::max(1, config.threadsPerWorker));
    spec.environment = {{L"PYTHONPATH", config.workerSrc.wstring()},
                        {L"PYTHONDONTWRITEBYTECODE", L"1"},
                        {L"PYTHONUNBUFFERED", L"1"},
                        {L"OMP_NUM_THREADS", threads},
                        {L"OPENBLAS_NUM_THREADS", threads},
                        {L"MKL_NUM_THREADS", threads}};
    spec.stdoutPath = res.stdoutLog;
    spec.stderrPath = res.stderrLog;
    spec.timeout = config.timeout;
    spec.memoryLimitBytes = res.budget.budgetBytes;
    spec.token = token;
    spec.cancelRequestFile = res.jobDir / kCancelFileName;
    spec.gracePeriod = config.cancelGracePeriod;

    EDA_ASSIGN_OR_RETURN(res.process, runProcess(spec));
    res.workerExitCode = static_cast<int>(res.process.exitCode);
    const bool nearLimit = res.budget.budgetBytes > 0 &&
                           double(res.process.peakJobMemoryBytes) >= 0.97 * double(res.budget.budgetBytes);

    if (res.process.end == ProcessEnd::TimedOut) {
        res.status = "timeout";
        res.errorMessage = "worker exceeded the " + std::to_string(config.timeout.count()) + " ms timeout; job terminated";
    } else if (res.process.end == ProcessEnd::Cancelled) {
        // Whatever the worker may have written, a cancelled job's result is never accepted.
        res.status = "cancelled";
        res.errorKind = res.process.cancelForced ? "forced" : "graceful";
        res.errorMessage = res.process.cancelForced ? "cancelled; worker did not stop within the grace period and was terminated"
                                                    : "cancelled; worker acknowledged the cancel request";
    } else if (!fs::is_regular_file(resultPath, ec)) {
        res.status = nearLimit ? "memory_limit_exceeded" : "crashed";
        res.errorMessage = "worker exited with code " + std::to_string(res.workerExitCode) + " without a result file" +
                           (nearLimit ? " after reaching its memory budget" : "");
    } else {
        const std::string json = readFile(resultPath);
        const std::string why = validate ? validate(json, jobId) : validateResultDocument(json, jobId);
        const QJsonObject r = why.empty() ? QJsonDocument::fromJson(QByteArray::fromStdString(json)).object() : QJsonObject{};
        if (!why.empty()) {
            res.status = "invalid_result";
            res.errorMessage = why;
        } else if (r["exit_code"].toInt() != res.workerExitCode) {
            res.status = "invalid_result";
            res.errorMessage = "process exit code differs from the result's exit_code";
        } else {
            res.resultJson = json;
            res.status = r["status"].toString().toStdString();
            const QJsonObject e = r["error"].toObject();
            res.errorKind = e["kind"].toString().toStdString();
            res.errorMessage = e["message"].toString().toStdString();
            if (res.errorKind == "out_of_memory") res.errorMessage += " (budget " + res.budget.reason + ")";
            const QJsonObject model = r["model"].toObject(), data = r["data"].toObject(), split = r["split"].toObject();
            res.modelName = model["name"].toString().toStdString();
            res.task = model["task"].toString().toStdString();
            res.rows = data["rows"].toInteger();
            res.features = data["n_features"].toInteger();
            res.trainRows = split["train_rows"].toInteger();
            res.validationRows = split["validation_rows"].toInteger();
            res.trainMetrics = numbers(r["metrics"].toObject()["train"].toObject());
            res.validationMetrics = numbers(r["metrics"].toObject()["validation"].toObject());
            res.baselineName = r["baseline"].toObject()["name"].toString().toStdString();
            res.baselineMetrics = numbers(r["baseline"].toObject()["validation"].toObject());
            res.timingsMs = numbers(r["timings_ms"].toObject());
            if (res.timingsMs.count("total")) res.startupOverheadMs = res.process.elapsedMs - res.timingsMs["total"];
            res.trainBeforeValidation = r["leakage_checks"].toObject()["train_strictly_before_validation"].toBool();
            const QJsonObject v = r["versions"].toObject();
            for (auto it = v.begin(); it != v.end(); ++it) res.versions[it.key().toStdString()] = it.value().toString().toStdString();
        }
    }
    // Clean up only successful jobs (unless asked to keep them); failures keep logs for diagnosis.
    if (res.ok() && !config.keepArtifactsOnSuccess) {
        fs::remove_all(res.jobDir, ec);
        res.jobDirRemoved = !ec;
    }
    Logger::instance().log(res.ok() ? LogLevel::Info : LogLevel::Warn, "worker", "Worker job finished",
                           {field("job_id", jobId), field("status", res.status), field("error_kind", res.errorKind),
                            field("exit_code", res.workerExitCode),
                            field("ms", res.process.elapsedMs), field("startup_overhead_ms", res.startupOverheadMs),
                            field("budget_bytes", res.budget.budgetBytes),
                            field("peak_job_memory", res.process.peakJobMemoryBytes),
                            field("peak_process_memory", res.process.peakProcessMemoryBytes),
                            field("job_dir", res.jobDir.generic_string())});
    return res;
}

Result<WorkerResult> runWorkerJob(const WorkerConfig& config, const WorkerJob& job, const CancellationToken* token) {
    const std::string jobId = job.jobId.empty() ? makeJobId() : job.jobId;
    if (!safeJobId(jobId)) return Status(ErrorCode::InvalidArgument, "job id must be 1-64 chars of [A-Za-z0-9_-]");

    // Native-side input validation: never start Python for a job that cannot run.
    WorkerResult pre;
    pre.jobId = jobId;
    std::error_code ec;
    std::string ext = job.dataPath.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    static const std::set<std::string> allowed = {".arrow", ".ipc", ".feather", ".parquet", ".pq"};
    if (!job.dataPath.is_absolute()) pre.errorMessage = "data path must be absolute";
    else if (!allowed.count(ext)) pre.errorMessage = "unsupported data file type '" + ext + "'";
    else if (!fs::is_regular_file(job.dataPath, ec)) pre.errorMessage = "data file not found: " + job.dataPath.string();
    else if (!std::ifstream(job.dataPath, std::ios::binary)) pre.errorMessage = "data file not readable: " + job.dataPath.string();
    if (!pre.errorMessage.empty()) {
        pre.status = "invalid_input";
        pre.errorKind = "invalid_input_path";
        return pre;
    }

    const fs::path jobDir = uniqueJobDir(config, jobId);
    QJsonObject m;
    m["manifest_version"] = 1;
    m["job_id"] = QString::fromStdString(jobId);
    m["data_path"] = QString::fromStdWString(job.dataPath.wstring());
    m["task"] = QString::fromStdString(job.task);
    m["target"] = QString::fromStdString(job.target);
    m["model"] = QString::fromStdString(job.model);
    m["validation_fraction"] = job.validationFraction;
    m["seed"] = job.seed;
    m["cancel_file"] = QString::fromStdWString((jobDir / kCancelFileName).wstring());
    if (!job.timeColumn.empty()) m["time_column"] = QString::fromStdString(job.timeColumn);
    if (!job.features.empty()) {
        QJsonArray f;
        for (const auto& s : job.features) f.append(QString::fromStdString(s));
        m["features"] = f;
    }
    return runWorkerManifest(config, jobId, QJsonDocument(m).toJson(QJsonDocument::Indented).toStdString(), token,
                             job.profile, jobDir);
}

}  // namespace eda::workers
