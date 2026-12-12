#pragma once
// Phase U (docs/LABEL_AND_IMPROVE.md §2-3): the `text.groups` recipe step, data side. The label
// worker (python_label_worker) reads `id, text` from a Parquet and writes `id, x, y, cluster,
// outlier`; these helpers build the export and the SELECT of the new dataset version: every base
// row plus text_map_x, text_map_y (the 2-D map), text_group (-1 = no group; NULL = empty text) and
// text_outlier. Row identity is the base table's rowid. Qt-free; run inside a job.

#include <filesystem>
#include <string>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"

namespace eda::data::transform {

inline constexpr const char* kTextGroupColumn = "text_group";
inline constexpr const char* kTextMapX = "text_map_x";
inline constexpr const char* kTextMapY = "text_map_y";

// COPY (rowid AS id, <column> AS text) of the non-empty texts to `parquet`.
Result<std::string> textInputCopySql(const DatasetInfo& base, const std::string& column, const std::filesystem::path& parquet);
// The base rows in rowid order, left-joined with the worker output `groups`.
Result<std::string> textGroupsSelectSql(const DatasetInfo& base, const std::filesystem::path& groups);

inline constexpr const char* kTextLabelColumn = "text_label";

// v1.0 item 4c, `label.cluster`: the base rows with text_label = `label` where text_group = `group`
// (an empty label clears it); other rows keep their label. The base must have text_group.
Result<std::string> labelGroupSelectSql(const DatasetInfo& base, int group, const std::string& label);
// COPY of the labelled rows as CSV `row_key,label_set,label,author,time` (row_key = rowid).
Result<std::string> labelsCsvCopySql(const DatasetInfo& base, const std::string& time, const std::filesystem::path& csv);
// COPY of every non-empty text as Label Studio tasks (a JSON array, text only): data {text, row_key,
// text_group}; labelled rows carry one annotation with a `choices` result (from_name "label").
Result<std::string> labelStudioCopySql(const DatasetInfo& base, const std::string& textColumn, const std::filesystem::path& json);

}  // namespace eda::data::transform
