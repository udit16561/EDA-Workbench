#pragma once
// AI week part 3 (W3b): pipeline runs in the project (pipelines.json): the card that was run (as the
// worker got it), the worker's result, the dataset version and the time. No trained model is saved.
// Read strictly: an entry with wrong types refuses the file, which is then never overwritten.

#include <QJsonArray>
#include <QJsonObject>

#include <filesystem>
#include <string>

#include "core/Status.h"

namespace eda::project {

inline constexpr const char* kPipelinesFile = "pipelines.json";
inline constexpr int kMaxPipelineResults = 200;

QJsonObject pipelineResultJson(const std::string& cardJson, const QJsonObject& result, const std::string& dataset, const std::string& datasetOutput,
                               const std::string& timeUtc, const std::string& appVersion);
Status checkPipelineResult(const QJsonObject& entry);
Result<QJsonArray> readPipelineResults(const std::filesystem::path& projectDir);  // empty when there is no file
Status appendPipelineResult(const std::filesystem::path& projectDir, const QJsonObject& entry);  // keeps the newest kMaxPipelineResults

}  // namespace eda::project
