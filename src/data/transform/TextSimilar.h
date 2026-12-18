#pragma once
// v1.2 U4d: the `text.neardup` recipe step. Near-duplicate texts found by the AI pack on the stored
// MiniLM embeddings (python_label_worker/similar_job.py): the texts go to the worker as Parquet (id =
// rowid, text), and its Parquet (id, near_dup_group) is joined back by rowid, also on replay (never
// computed again: exported code reads the Parquet copy, rule #59). Running it again on a dataset that
// has near_dup_group replaces the column. U4e (search) sends the same Parquet. Qt-free.

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"

namespace eda::data::transform {

inline constexpr const char* kNearDupColumn = "near_dup_group";

struct NearDupSpec {
    std::string column;
    double threshold = 0.95;  // cosine similarity, 0.5 to 1
};
Status validateNearDupSpec(const NearDupSpec& spec, const DatasetInfo& base);
// COPY of the rows with a text: id (rowid), text, ordered by rowid. `column` must be a text column.
Result<std::string> textRowsCopySql(const std::string& column, const DatasetInfo& base, const std::filesystem::path& parquet);
// Every base row and column (an earlier near_dup_group left out), then near_dup_group from the worker.
Result<std::string> nearDupSelectSql(const NearDupSpec& spec, const DatasetInfo& base, const std::filesystem::path& output);

// v1.2 U5: the `log.templates` step. Drain3 templates of a message column found by the AI pack
// (python_label_worker/log_job.py), joined back by rowid like near_dup_group: template_id (1 = the most
// rows), template, param_1 .. param_k (text). Earlier template columns are replaced.
inline constexpr const char* kTemplateIdColumn = "template_id";
struct LogTemplatesSpec {
    std::string column;
    double similarity = 0.4;  // 0.1 to 0.9
    int params = 4;           // 0 to 8
};
Status validateLogTemplatesSpec(const LogTemplatesSpec& spec, const DatasetInfo& base);
std::vector<std::string> logTemplateColumns(int params);  // template_id, template, param_1 ..
Result<std::string> logTemplatesSelectSql(const LogTemplatesSpec& spec, const DatasetInfo& base, const std::filesystem::path& output);

// v1.2 U4f: the `text.fields` step. The Assistant's field values are stored as Parquet (id = rowid, one
// text column per field) when the step is made, and joined back by rowid, also on replay (rule #59: a
// model's answers are never asked again for the same rows). Each field gets its type: number DOUBLE,
// date DATE, yesno BOOLEAN, text and category VARCHAR. Rows after the first `maxRows` texts stay empty.
inline constexpr int kDefaultFieldRows = 5000;
struct TextFieldsSpec {
    std::string column;
    std::vector<std::pair<std::string, std::string>> fields;  // name, type (text | number | date | yesno | category)
    int maxRows = kDefaultFieldRows;
};
Status validateTextFieldsSpec(const TextFieldsSpec& spec, const DatasetInfo& base);
// The first maxRows rows with a text: id (rowid), text, ordered by rowid.
Result<std::string> textFieldsInputSql(const TextFieldsSpec& spec, const DatasetInfo& base);
Result<std::string> textFieldsSelectSql(const TextFieldsSpec& spec, const DatasetInfo& base, const std::filesystem::path& output);

}  // namespace eda::data::transform
