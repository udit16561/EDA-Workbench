#pragma once
// AI week part 3 (W3c): a pipeline run as files a data scientist can run without the app: the data the
// worker got (data.parquet), the card and inputs (card.json, inputs.json), the app's scores
// (expected.json), the pipeline code (pipeline_core.py, the worker's own file, unchanged),
// run_pipeline.py and pipeline.ipynb. Both rerun the card with the same seed and check that every
// cross-validation and holdout score equals the app's within 1e-6.

#include <QJsonObject>

#include <filesystem>
#include <string>
#include <vector>

#include "analytics/Pipeline.h"
#include "core/Status.h"

namespace eda::project {

inline constexpr double kReproduceTolerance = 1e-6;

struct PipelineExport {
    std::filesystem::path folder;  // created; existing files of these names are replaced
    std::string cardJson;          // analytics::pipeline::toJson of the card that was run
    std::vector<analytics::pipeline::DataInput> inputs;
    std::filesystem::path data;    // the parquet file the worker read (copied)
    QJsonObject result;            // the worker's result of that run
};

// The written files, in the order above.
Result<std::vector<std::filesystem::path>> exportPipelineCode(const PipelineExport& e);

// The source of pipeline_core.py built into the app (empty if it is missing from the build).
std::string pipelineCoreSource();

}  // namespace eda::project
