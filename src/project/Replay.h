#pragma once
// v1.1d: replays a recipe without a window (EDAWorkbench.exe --run recipe.json --input <folder>
// --out <folder>): every enabled step runs in recipe order, each dataset is written as Parquet, and
// run.json lists the sources, the datasets with their checksums, and what the user should know.
//
// Same input data, same app version => same checksums, whatever the folder and the number of threads:
//  * A checksum covers the column names, types, row count and values, not the row order.
//  * Imports run in parallel (DuckDB keeps the file order). Derived steps run on one thread, because
//    the last digits of a parallel average depend on how the rows were split. Averages may
//    therefore differ in the last digits from those the app's window computed.
//  * Text groups come from the Python worker (fixed seed); another CPU may give other groups.
// Like opening a project, this runs the conditions stored in the recipe: only use recipes you trust.
// Source files are only read. Blocking: run it outside the GUI thread.

#include <QJsonObject>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"
#include "project/Recipe.h"
#include "workers/TextGroupJob.h"

namespace eda::project {

inline constexpr const char* kRunFile = "run.json";

struct ReplayOptions {
    std::filesystem::path recipe;   // recipe.json (sources.json next to it) or the project folder
    std::filesystem::path input;    // sources are looked up here by file name; empty = the recorded paths
    std::filesystem::path out;      // must not exist or be empty
    std::filesystem::path workDir;  // short-lived files (converted sheets, worker jobs)
    std::string appVersion;
    workers::TextGroupConfig textGroups;
    // Tests replace the worker run (empty = run the worker).
    std::function<Result<workers::TextGroupSummary>(const workers::TextGroupJob&, const CancellationToken*)> textGroupRunner;
    std::function<Result<workers::LabelIssuesSummary>(const workers::LabelIssuesJob&, const CancellationToken*)> labelIssuesRunner;
    std::function<Result<workers::PackClusterSummary>(const workers::PackClusterJob&, const CancellationToken*)> packClusterRunner;  // v1.2 U1
    std::function<Result<workers::PackAnomalySummary>(const workers::PackAnomalyJob&, const CancellationToken*)> packAnomalyRunner;  // v1.2 U2
    std::function<Result<workers::PackMapSummary>(const workers::PackMapJob&, const CancellationToken*)> packMapRunner;  // v1.2 U3
    std::function<Result<workers::NearDupSummary>(const workers::NearDupJob&, const CancellationToken*)> nearDupRunner;  // v1.2 U4d
    std::function<Result<workers::LogTemplatesSummary>(const workers::LogTemplatesJob&, const CancellationToken*)> logTemplatesRunner;  // v1.2 U5
    // Recipe export (RecipeExport.h): after each step, the statements that made its dataset, in order.
    std::function<void(const RecipeStep&, const data::DatasetInfo&, const std::vector<std::string>&)> onStep;
};

// The content checksum (SHA-256, hex) of a table or view; see above.
Result<std::string> datasetChecksum(data::Connection& conn, const std::string& relation, const data::ExecuteOptions& exec = {});

// Runs the recipe and returns the content of run.json. When a step fails, run.json is written too
// (status "failed", with the error) and the error is returned. Nothing is written when the recipe or
// a source cannot be read, or when `out` is in use. `db` must not be used by anyone else meanwhile.
Result<QJsonObject> replayRecipe(const std::shared_ptr<data::Database>& db, const ReplayOptions& options,
                                 const CancellationToken* token = nullptr);

}  // namespace eda::project
