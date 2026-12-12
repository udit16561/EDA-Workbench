#pragma once
// v1.2e: the `label.issues` recipe step, data side (docs/LABEL_AND_IMPROVE.md §5). The label worker
// (python_label_worker/issues_job.py, Cleanlab 2.9.0) reads `id, text, label[, group]` from a
// Parquet and writes `id, issue, quality, suggested`; these helpers build the export and the SELECT
// of the new dataset version: every base row plus label_issue (true = the label looks wrong; NULL =
// not checked), label_quality (0 to 1, low = doubtful) and label_suggested. Labels are never changed.
// Row identity is the base table's rowid. Qt-free; run inside a job.

#include <filesystem>
#include <string>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"

namespace eda::data::transform {

inline constexpr const char* kLabelIssue = "label_issue";
inline constexpr const char* kLabelQuality = "label_quality";
inline constexpr const char* kLabelSuggested = "label_suggested";

// COPY (rowid AS id, text, label[, group]) of the rows that have both a text and a label to `parquet`.
// `group` may be empty (stratified folds); otherwise whole groups are held out together.
Result<std::string> labelIssuesInputCopySql(const DatasetInfo& base, const std::string& textColumn, const std::string& labelColumn,
                                            const std::string& groupColumn, const std::filesystem::path& parquet);
// The base rows in rowid order, left-joined with the worker output.
Result<std::string> labelIssuesSelectSql(const DatasetInfo& base, const std::filesystem::path& issues);

}  // namespace eda::data::transform
