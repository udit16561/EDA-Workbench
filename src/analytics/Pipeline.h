#pragma once
// AI week part 3: the pipeline builder ("on demand, prepare a pipeline"). From the confirmed plan of
// the model advisor (target, task, time, groups, validation), the facts about the inputs and the
// latest data audit, rules make a pipeline card: one step per decision, each with its reason and the
// audit findings it answers. Nothing here trains a model: the worker runs the card (W3b) and it is
// exported as a scikit-learn Pipeline (W3c). The validation follows from the plan and cannot be
// weakened. Qt-free.

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "analytics/Audit.h"
#include "analytics/ModelAdvisor.h"

namespace eda::analytics::pipeline {

inline constexpr int kSchemaVersion = 1;
inline constexpr std::size_t kOneHotMaxLevels = 15;  // more levels: frequency or target encoding
inline constexpr std::uint64_t kSmallRows = 1000;     // fewer rows: simple models, a variance warning

enum class Budget { Quick, Thorough };
const char* toString(Budget b);  // quick, thorough

// One decision of the card.
struct Step {
    std::string stage;   // cleaning | imputation | encoding | scaling | features | selection | tuning | explainability
    std::string kind;    // what it does, e.g. median, most_frequent, missing_indicator, ffill_in_group, one_hot,
                         // frequency, target_encoding_cv, standard_scaler, robust_scaler, date_parts, lags, rolling_mean,
                         // tfidf, minilm, ratio, drop, mutual_information_top_k, optuna, permutation_importance, shap,
                         // apply_finding
    std::vector<std::string> columns;
    std::map<std::string, std::string> params;
    std::string reason;                 // one sentence
    std::vector<std::string> findings;  // audit finding ids it answers
    bool linearOnly = false;            // only in the pipelines of models that need it (scaling)
};

struct Candidate {
    std::string id;     // dummy, linear, random_forest, extra_trees, hist_gradient_boosting, lightgbm, xgboost, catboost, seasonal_naive
    std::string title;
    bool available = true;  // false: its library is not installed (the card says so; it is skipped)
    std::string reason;
};

struct Validation {
    ModelValidation kind = ModelValidation::Random;
    std::string splitter;   // StratifiedKFold | KFold | GroupKFold | TimeSeriesSplit | GroupTimeSeriesSplit
    int folds = 5;
    std::uint64_t gap = 0;  // rows (time order) left out between training and test rows
    double holdoutShare = 0.2;  // reserved before any fitting: the latest rows, other groups, or a stratified share
    std::string holdout;    // how the holdout is chosen, in words
    std::string reason;
};

struct Card {
    int schemaVersion = kSchemaVersion;
    AdvisorPlan plan;
    Budget budget = Budget::Quick;
    std::vector<std::string> inputs;    // the columns going into the pipeline (after drops)
    std::vector<std::string> dropped;   // left out, each with a step saying why
    std::vector<Step> steps;            // in pipeline order
    std::vector<Candidate> candidates;  // the dummy baseline first
    Validation validation;
    std::vector<std::string> metrics;   // the first one decides; e.g. average_precision, f1_macro, balanced_accuracy / mae, rmse, mape_safe
    std::vector<std::string> warnings;  // e.g. small n, imbalance, no audit yet
    std::uint64_t rowLimit = 0;         // rows the worker compares (a fixed sample above it)
    std::uint64_t memoryMb = 1536;      // worker memory budget
    int timeLimitS = 300;               // wall-clock budget
    int tuningTrials = 0;               // Optuna trials per model (0 = defaults, no tuning)
    int seed = 20261203;
};

struct Libraries {  // what the worker environment can run
    bool lightgbm = false, xgboost = false, catboost = false, optuna = false, shap = false, minilm = false;
};

struct Request {
    AdvisorPlan plan;                    // all five confirmations
    AdvisorFacts facts;                  // inspectInputs() of the same plan
    std::vector<std::string> chosen;     // the inputs the user kept in the advisor
    const audit::Result* audit = nullptr;  // the latest audit of the dataset (nullptr: none yet)
    std::vector<std::string> acceptedFindings;  // audit finding ids whose actions the user accepted
    std::vector<std::pair<std::string, std::string>> ratios;  // numerator, denominator: only when asked
    std::vector<std::string> textColumns;  // free-text inputs
    std::vector<std::string> timeColumns;  // date/time inputs (date parts)
    Libraries libraries;
    Budget budget = Budget::Quick;
};

// Needs a plan that passed checkPlan(). Deterministic: the same request gives the same card.
eda::Result<Card> build(const Request& request);

std::string toJson(const Card& card);  // the manifest the worker runs (worker_pipeline_manifest.schema.json)

// The data the worker reads: y, t (time, microseconds), g (group), then the inputs as f0, f1, ... with
// their type (number, category, text, time). At most card.rowLimit usable rows, a fixed sample by row position.
struct DataInput {
    std::string column;
    std::string type;  // number | category | text | time
};
std::vector<DataInput> dataInputs(const Card& card, const Request& request);
std::string copySql(const Card& card, const data::DatasetInfo& base, const std::vector<DataInput>& inputs, const std::filesystem::path& parquet);

}  // namespace eda::analytics::pipeline
