#pragma once
// v1.3b: compares the models of the model advisor in the ML worker (eda_worker.compare). Needs the five
// confirmations (the worker checks them again) and accepts a result only when it belongs to the plan and
// its measured folds do not mix training and test rows. schemas/worker_compare_*.schema.json.

#include <filesystem>
#include <string>
#include <vector>

#include "analytics/ModelAdvisor.h"
#include "workers/WorkerClient.h"

namespace eda::workers {

// Empty when models can be compared; otherwise the reason (for a locked action).
std::string modelCompareUnavailableReason(const WorkerConfig& config);
// Uses the worker in the AI pack next to the exe (TextGroupJob.h) when the pack has it: replaces python
// and workerSrc of `config`.
bool useAiPackWorker(const std::filesystem::path& appDir, WorkerConfig& config);

struct CompareJob {
    analytics::AdvisorPlan plan;
    std::vector<analytics::CompareInput> inputs;  // in the order of f0, f1, ... in the data file
    std::filesystem::path dataPath;               // written by analytics::compareCopySql
    int seed = 42;
};
std::string compareManifest(const CompareJob& job, const std::string& jobId, const std::filesystem::path& cancelFile);
// A result that does not fit the job is an error; so is an error reported by the worker.
Result<analytics::ModelComparison> parseComparison(const std::string& json, const std::string& jobId, const CompareJob& job);
Result<analytics::ModelComparison> runModelComparison(const WorkerConfig& config, const CompareJob& job, const CancellationToken* token = nullptr);

}  // namespace eda::workers
