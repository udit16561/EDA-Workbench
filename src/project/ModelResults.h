#pragma once
// v1.1 C5: model advisor results in the project (advisor.json): what was confirmed, the inputs, the
// scores of every fold, the suggested model and the leakage audit, with the recipe output id of the
// dataset. No trained model is saved. The file is read strictly: wrong types or sizes refuse it.

#include <QJsonArray>
#include <QJsonObject>

#include <filesystem>
#include <string>
#include <vector>

#include "analytics/ModelAdvisor.h"
#include "core/Status.h"
#include "project/Recipe.h"

namespace eda::project {

inline constexpr int kMaxModelResults = 500;

// One advisor.json entry. `datasetOutput` is the recipe output id of the dataset ("" = not recorded).
QJsonObject modelResultJson(const analytics::AdvisorPlan& plan, const analytics::AdvisorFacts& facts, const std::vector<std::string>& inputs,
                            const analytics::ModelComparison& result, const std::string& dataset, const std::string& datasetOutput,
                            const std::string& timeUtc, const std::string& appVersion);
Status checkModelResult(const QJsonObject& entry);

// The saved entries; empty when there is no file. An error when the file or one entry is not valid.
Result<QJsonArray> readModelResults(const std::filesystem::path& projectDir);
// Checks every entry first. A file that cannot be read is never overwritten.
Status writeModelResults(const std::filesystem::path& projectDir, const QJsonArray& results);

// How the dataset version of a result relates to the version a report summarises ("" = not recorded).
enum class VersionState { Same, Outdated, OtherDataset, Unknown };
VersionState versionState(const Recipe& recipe, const std::string& resultOutput, const std::string& currentOutput);

}  // namespace eda::project
