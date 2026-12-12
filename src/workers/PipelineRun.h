#pragma once
// AI week part 3 (W3b): runs a pipeline card (analytics/Pipeline.h) in the ML worker
// (eda_worker.pipeline). The worker checks the five confirmations again and that the card's validation
// fits the data; a result is accepted only when its folds never share rows or groups and, with time,
// never train on rows after the test rows. The result is kept as JSON (pipelines.json in the project).

#include <QJsonObject>

#include <filesystem>
#include <string>
#include <vector>

#include "analytics/Pipeline.h"
#include "core/CancellationToken.h"
#include "workers/WorkerClient.h"

namespace eda::workers {

// Empty when cards can be run; otherwise the reason (for a locked action).
std::string pipelineUnavailableReason(const WorkerConfig& config);

struct PipelineJob {
    analytics::pipeline::Card card;
    std::vector<analytics::pipeline::DataInput> inputs;  // f0, f1, ... in the data file
    std::filesystem::path dataPath;                      // written by analytics::pipeline::copySql
};
std::string pipelineManifest(const PipelineJob& job, const std::string& jobId, const std::filesystem::path& cancelFile);

struct PipelineOutcome {
    QJsonObject result;     // the worker's "pipeline" object
    std::string chosen;     // model id
    std::string metric;
    double holdout = 0;     // the chosen model's primary metric on the holdout rows
};
Result<PipelineOutcome> parsePipeline(const std::string& json, const std::string& jobId, const PipelineJob& job);
Result<PipelineOutcome> runPipeline(const WorkerConfig& config, const PipelineJob& job, const CancellationToken* token = nullptr);

}  // namespace eda::workers
