#pragma once
// v1.1 C4: validation rules in the project (validation.json, next to recipe.json) and their use by
// `--run`: after the replay, every dataset that has rules (matched by name) is checked in the
// Parquet file the run wrote; run.json gets a "validation" entry per checked dataset. Rules for a
// dataset the recipe does not make count as a failure (a check that silently does not run is worse).
// Blocking: run it outside the GUI thread.

#include <QJsonArray>
#include <QJsonObject>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "analytics/Validation.h"
#include "core/Status.h"
#include "data/duckdb/DuckDb.h"

namespace eda::project {

inline constexpr int kRunValidationFailed = 4;  // --run exit code when a validation rule fails

// validation.json "rule_sets" entry <-> RuleSet. fromJson validates (validateRules).
QJsonObject toJson(const analytics::validation::RuleSet& rules);
Result<analytics::validation::RuleSet> ruleSetFromJson(const QJsonObject& o);
// The project's rule sets (validation.json "rule_sets"); empty when there are none.
QJsonArray readValidationRules(const std::filesystem::path& projectDir);
Status writeValidationRules(const std::filesystem::path& projectDir, const QJsonArray& ruleSets);

// The rule set for `dataset`, or none.
std::optional<analytics::validation::RuleSet> ruleSetFor(const QJsonArray& ruleSets, const std::string& dataset);

struct RunValidation {
    int checked = 0;  // datasets checked
    int failed = 0;   // of those, with a failure (and rule sets whose dataset the recipe does not make)
    std::vector<std::string> lines;  // one per failure, for the console
};

// Checks the datasets of `run` (run.json content; its "datasets" files are in `out`) and adds
// "validation" to `run`. Writes nothing; the caller saves run.json.
Result<RunValidation> validateRun(const std::shared_ptr<data::Database>& db, const std::filesystem::path& out, QJsonObject& run,
                                  const QJsonArray& ruleSets, const data::ExecuteOptions& exec = {});

}  // namespace eda::project
