#pragma once
// C1: exports a recipe as Python code (File > Export recipe as code…): recipe.py and recipe.ipynb,
// which make every dataset of the recipe again with DuckDB and pandas and compare each dataset's
// checksum with the app's (Replay.h).
//
// The recipe is replayed first; the code then runs exactly the SQL statements that made each
// dataset, with the source files as variables, so the same input files give the same checksums.
// Steps that only the app can do (Excel sheets, JSON/database/document imports, text groups, label
// checks) are not recomputed: their result is saved in data/ next to the code and read from there.
// Blocking: run it outside the GUI thread.

#include <QJsonObject>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"
#include "project/Replay.h"

namespace eda::project {

inline constexpr const char* kRecipeScriptFile = "recipe.py";
inline constexpr const char* kRecipeNotebookFile = "recipe.ipynb";

struct RecipeExportOptions {
    ReplayOptions replay;       // recipe, input, workDir (must be new or empty), appVersion, workers; out is ignored
    std::filesystem::path out;  // must not exist or be empty
    std::string title;          // shown at the top of the code, e.g. the project name
};

struct RecipeExportResult {
    int datasets = 0;                    // datasets the code makes
    std::vector<std::string> fromFiles;  // names of those read from data/ instead of recomputed
    QJsonObject run;                     // the app's run (run.json): the checksums the code is compared with
};

// The ops whose datasets the code recomputes with the app's SQL.
bool exportedAsSql(const std::string& op);

Result<RecipeExportResult> exportRecipeCode(const std::shared_ptr<data::Database>& db, const RecipeExportOptions& options,
                                            const CancellationToken* token = nullptr);

}  // namespace eda::project
