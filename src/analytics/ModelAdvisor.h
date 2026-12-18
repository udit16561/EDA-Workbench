#pragma once
// v1.3b: the model advisor without its window. The user confirms five things (target, task, time,
// groups, validation); nothing is inspected, exported or compared before that. How models are tested
// follows from the confirmed time and group columns and cannot be weakened. DuckDB checks the inputs
// on all usable rows; the worker (workers/ModelCompare.h) compares the models on at most
// kMaxCompareRows rows. Qt-free; run inside a job.

#include <cstdint>
#include <limits>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/rules/Rules.h"

namespace eda::analytics {

inline constexpr std::uint64_t kMaxCompareRows = 50000;
inline constexpr std::size_t kMaxModelInputs = 60;
inline constexpr std::uint64_t kMaxClasses = 50;

enum class ModelTask { Classification, Regression };
const char* toString(ModelTask task);  // classification, regression

enum class Confirmation { Target, Task, Time, Groups, Validation };
inline constexpr Confirmation kConfirmations[] = {Confirmation::Target, Confirmation::Task, Confirmation::Time, Confirmation::Groups,
                                                  Confirmation::Validation};
const char* toString(Confirmation c);  // target, task, time, groups, validation

enum class ModelValidation { Random, Chronological, Group, ChronologicalGroup };
const char* toString(ModelValidation v);  // random, chronological, group, chronological_group

struct AdvisorPlan {
    std::string target;
    ModelTask task = ModelTask::Regression;
    std::string time;   // "" = the order of the rows does not matter
    std::string group;  // "" = the rows do not belong to groups the model has to be tested on as a whole
    int folds = 5;      // 2 to 10
    std::set<Confirmation> confirmed;
    // v1.2 U1: columns of a Discover step (cluster, cluster_distance, cluster_prob) that was fitted on
    // the train split only (the recipe step says so); without it they count as made from all rows.
    std::set<std::string> trainFitted;
};
// The only way to test this plan: with time always on later rows, with groups always on new groups.
ModelValidation validationFor(const AdvisorPlan& plan);
// An error naming what is not confirmed yet, or a plan that cannot be used for this dataset.
Status checkPlan(const AdvisorPlan& plan, const data::DatasetInfo& base);

// What the target looks like, to propose the task (before anything is confirmed).
struct TargetFacts {
    std::uint64_t rows = 0, usable = 0, distinct = 0;
    bool number = false;
    ModelTask proposed = ModelTask::Regression;
    std::string reason;
    std::vector<std::pair<std::string, std::uint64_t>> classes;  // largest first, at most kMaxClasses
};
bool isTargetType(const std::string& type);  // numbers, text, true/false
Result<TargetFacts> inspectTarget(data::Connection& conn, const data::DatasetInfo& base, const std::string& column,
                                  const data::ExecuteOptions& exec = {});

struct ModelInput {
    std::string column;
    bool number = true;     // otherwise a category
    bool allowed = true;    // false: cannot be chosen, see `note`
    bool proposed = true;   // chosen at first
    bool suspicious = false;  // may give away the target
    std::string note;
    double missingShare = 0;
    std::uint64_t distinct = 0;  // approximate
    double correlation = std::numeric_limits<double>::quiet_NaN();  // with a numeric target
};

struct AdvisorFacts {
    std::uint64_t rows = 0, usable = 0;  // usable: with a target and, when chosen, a time and a group
    std::uint64_t groups = 0, times = 0;
    std::uint64_t largestClass = 0, smallestClass = 0;  // rows; classification only
    std::vector<ModelInput> inputs;  // every column except the target, the time and the group
    std::string otherTime, otherGroup;  // detected, but the user said that they do not matter
    std::uint64_t comparedRows() const { return usable < kMaxCompareRows ? usable : kMaxCompareRows; }
};
// Needs all five confirmations.
Result<AdvisorFacts> inspectInputs(data::Connection& conn, const data::DatasetInfo& base, const data::rules::Roles& roles,
                                   const AdvisorPlan& plan, const data::ExecuteOptions& exec = {});

enum class AuditLevel { Passed, Note, Warning };
struct AuditItem {
    AuditLevel level = AuditLevel::Passed;
    std::string title, detail;
};
// The leakage audit before the comparison: what is left out or looks wrong.
std::vector<AuditItem> auditInputs(const AdvisorPlan& plan, const AdvisorFacts& facts, const std::vector<std::string>& chosen);

// One card per model that is compared, with the numbers it is suggested for and its limits.
struct ModelSuggestion {
    std::string id;     // the worker's name: baseline, linear, random_forest, gradient_boosting
    std::string title;
    std::vector<std::string> evidence, caveats;
};
std::vector<ModelSuggestion> suggestModels(const AdvisorPlan& plan, const AdvisorFacts& facts, const std::vector<std::string>& chosen);
std::string modelTitle(const std::string& id, ModelTask task);

// The chosen inputs as the worker gets them: f0, f1, ... (their own names could be y, t or g).
struct CompareInput {
    std::string column;
    bool number = true;
};
Result<std::vector<CompareInput>> compareInputs(const AdvisorPlan& plan, const data::DatasetInfo& base, const AdvisorFacts& facts,
                                                const std::vector<std::string>& chosen);
// COPY ... TO parquet: y, t, g, f0, f1, ...; a fixed sample when there are more than kMaxCompareRows rows.
std::string compareCopySql(const AdvisorPlan& plan, const data::DatasetInfo& base, const std::vector<CompareInput>& inputs,
                           const std::filesystem::path& parquet);

// ---- results (from the worker) ------------------------------------------------------------------
struct ComparisonFold {
    int fold = 0;
    std::uint64_t trainRows = 0, testRows = 0, sharedRows = 0, repeatedRows = 0, unseenClassRows = 0;
    std::int64_t trainUntil = 0, testFrom = 0, testUntil = 0;  // microseconds since 1970; with time only
    std::uint64_t trainRowsNotBeforeTest = 0;
    std::uint64_t trainGroups = 0, testGroups = 0, sharedGroups = 0;  // with groups only
};
struct ComparedModel {
    std::string id;
    std::vector<double> test, train;  // the metric per fold
    std::vector<double> testAuc;      // two classes: ROC AUC per fold (empty from an older worker)
};
struct ModelComparison {
    ModelTask task = ModelTask::Regression;
    ModelValidation validation = ModelValidation::Random;
    std::string metric;  // balanced_accuracy or mae
    bool higherIsBetter = false;
    std::uint64_t rows = 0;
    std::vector<ComparisonFold> folds;
    std::vector<std::string> skipped;    // "Fold 1: too few rows"
    std::vector<ComparedModel> models;   // the baseline first, then from simple to complex
    std::vector<std::pair<std::string, double>> alone;  // input -> score of a small tree on it alone (r2 or balanced accuracy)
    std::vector<std::pair<std::string, double>> aloneAuc;  // two classes: input -> ROC AUC of that tree (empty from an older worker)
};
double mean(const std::vector<double>& v);
double standardDeviation(const std::vector<double>& v);  // sample; 0 for fewer than two values

// The simplest model within one standard error of the best one. "baseline" means that no model is
// clearly better than guessing.
struct Recommendation {
    std::string model;  // an id
    std::string text;
};
Recommendation recommend(const ModelComparison& c);
// The leakage audit after the comparison, from the numbers measured in the folds.
std::vector<AuditItem> auditComparison(const ModelComparison& c);

}  // namespace eda::analytics
