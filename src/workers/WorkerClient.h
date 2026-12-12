#pragma once

// Native client for the optional Python ML worker.
//
// Contract: parameters travel in a JSON manifest (schemas/worker_manifest.schema.json,
// written with QJsonDocument so values are always escaped and never reach a command
// line); data travels as an Arrow IPC / Parquet file; the worker answers with a result
// file that must satisfy schemas/worker_result.schema.json. Only the final, atomically
// renamed result file is ever read; temp files, partial output and results of
// cancelled / timed-out / killed workers are never accepted.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"
#include "workers/ResourceBudget.h"
#include "workers/WorkerProcess.h"

namespace eda::workers {

struct WorkerConfig {
    std::filesystem::path python;      // e.g. python_worker/.venv/Scripts/python.exe
    std::filesystem::path workerSrc;   // python_worker/src (PYTHONPATH)
    std::filesystem::path jobsRoot;    // per-job working directories are created below this
    std::chrono::milliseconds timeout{std::chrono::minutes(10)};   // per job, configurable
    std::chrono::milliseconds cancelGracePeriod{std::chrono::seconds(3)};
    MemoryPolicy memory;                                           // reserve + per-profile limits
    WorkloadProfile defaultProfile = WorkloadProfile::LightEda;
    std::chrono::milliseconds memoryWait{0};  // > 0: defer (poll) up to this long for memory instead of rejecting
    int threadsPerWorker = 1;                 // OMP/MKL/OpenBLAS threads (avoid oversubscription)
    bool keepArtifactsOnSuccess = false;      // failed jobs always keep their directory for diagnosis
};

struct WorkerAvailability {
    bool available = false;
    std::string reason;
};
WorkerAvailability checkAvailability(const WorkerConfig& config);

struct WorkerJob {
    std::string jobId;  // optional; a unique id is generated when empty
    std::filesystem::path dataPath;
    std::string task;   // classification | regression
    std::string target;
    std::vector<std::string> features;
    std::string timeColumn;
    std::string model;
    double validationFraction = 0.2;
    int seed = 42;
    WorkloadProfile profile = WorkloadProfile::LightEda;
};

struct WorkerResult {
    // status: "ok" | "error" (reported by the worker), or a native-side outcome:
    // "rejected_insufficient_memory" | "timeout" | "cancelled" | "crashed" |
    // "memory_limit_exceeded" | "invalid_result" | "invalid_input"
    std::string status;
    std::string errorKind, errorMessage;
    int workerExitCode = -1;
    std::string jobId, modelName, task;
    std::int64_t rows = 0, features = 0, trainRows = 0, validationRows = 0;
    std::map<std::string, double> trainMetrics, validationMetrics, baselineMetrics;
    std::string baselineName;
    std::map<std::string, std::string> versions;
    std::map<std::string, double> timingsMs;
    double startupOverheadMs = -1;     // process wall time minus worker-reported total (interpreter + imports)
    bool trainBeforeValidation = false;
    std::string resultJson;            // raw, validated result (empty unless a result was accepted)
    BudgetDecision budget;
    std::filesystem::path jobDir, stdoutLog, stderrLog;
    bool jobDirRemoved = false;
    ProcessOutcome process;

    bool ok() const { return status == "ok"; }
};

// Returns an error Status only for native-side failures that make the attempt
// impossible (unsafe job id, cannot create the job directory, cannot start Python).
// Worker errors, rejection, timeouts, cancellation and invalid results are reported in WorkerResult.
Result<WorkerResult> runWorkerJob(const WorkerConfig& config, const WorkerJob& job, const CancellationToken* token = nullptr);

// Says what is wrong with a result document (its text, the expected job id); empty = valid.
using ResultValidator = std::function<std::string(const std::string&, const std::string&)>;

// Lower-level entry (tests, ModelCompare): runs the worker on a raw manifest text. `validate` replaces
// validateResultDocument for other kinds of jobs.
// `cancelFile` (if not empty) must be the manifest's cancel_file value.
Result<WorkerResult> runWorkerManifest(const WorkerConfig& config, const std::string& jobId, const std::string& manifestJson,
                                       const CancellationToken* token = nullptr,
                                       WorkloadProfile profile = WorkloadProfile::LightEda,
                                       const std::filesystem::path& jobDirOverride = {},
                                       const ResultValidator& validate = {});

std::string makeJobId(const std::string& prefix = "job");

// Validates a result document against the schema contract (schema_version 1).
// Returns an empty string when valid, otherwise the first violation.
std::string validateResultDocument(const std::string& json, const std::string& expectedJobId);
// Only what every result has in common: version, job id, status, exit code and error.
std::string validateResultEnvelope(const std::string& json, const std::string& expectedJobId);

}  // namespace eda::workers
