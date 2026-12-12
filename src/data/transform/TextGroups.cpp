#include "data/transform/TextGroups.h"
#include "core/SafeText.h"

#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {
namespace {

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "text groups: " + msg}; }

bool hasColumn(const DatasetInfo& base, const std::string& name) {
    for (const auto& c : base.columns) {
        if (c.name == name) return true;
    }
    return false;
}

}  // namespace

Result<std::string> textInputCopySql(const DatasetInfo& base, const std::string& column, const std::filesystem::path& parquet) {
    if (!hasColumn(base, column)) return bad("no column '" + column + "'");
    const std::string t = "trim(CAST(" + quoteIdentifier(column) + " AS VARCHAR))";
    return "COPY (SELECT rowid AS id, " + t + " AS text FROM " + base.relation + " WHERE " + t + " <> '' ORDER BY rowid) TO " +
           quoteLiteral(parquet.generic_string()) + " (FORMAT parquet)";
}

Result<std::string> textGroupsSelectSql(const DatasetInfo& base, const std::filesystem::path& groups) {
    for (const char* c : {kTextMapX, kTextMapY, kTextGroupColumn, "text_outlier"}) {
        if (hasColumn(base, c)) return bad("the dataset already has a column '" + std::string(c) + "' (group the original dataset)");
    }
    return "SELECT b.*, g.x AS text_map_x, g.y AS text_map_y, g.cluster AS text_group, g.outlier AS text_outlier FROM " +
           base.relation + " b LEFT JOIN read_parquet(" + quoteLiteral(groups.generic_string()) +
           ") g ON g.id = b.rowid ORDER BY b.rowid";
}


Result<std::string> labelGroupSelectSql(const DatasetInfo& base, int group, const std::string& label) {
    if (!hasColumn(base, kTextGroupColumn)) return bad("group the texts first (no column 'text_group')");
    const std::string value = label.empty() ? "NULL::VARCHAR" : quoteLiteral(label);
    const std::string expr = "CASE WHEN text_group = " + std::to_string(group) + " THEN " + value;
    if (hasColumn(base, kTextLabelColumn))
        return "SELECT * REPLACE (" + expr + " ELSE text_label END AS text_label) FROM " + base.relation + " ORDER BY rowid";
    return "SELECT *, " + expr + " END AS text_label FROM " + base.relation + " ORDER BY rowid";
}

Result<std::string> labelsCsvCopySql(const DatasetInfo& base, const std::string& time, const std::filesystem::path& csv) {
    if (!hasColumn(base, kTextLabelColumn)) return bad("no labels yet (label a group first)");
    return "COPY (SELECT rowid AS row_key, 'text_label' AS label_set, " + csvTextSql("text_label") + " AS label, 'user' AS author, " + quoteLiteral(time) +
           " AS time FROM " + base.relation + " WHERE text_label IS NOT NULL ORDER BY rowid) TO " + quoteLiteral(csv.generic_string()) +
           " (FORMAT csv, HEADER true)";
}

Result<std::string> labelStudioCopySql(const DatasetInfo& base, const std::string& textColumn, const std::filesystem::path& json) {
    if (!hasColumn(base, textColumn)) return bad("no column '" + textColumn + "'");
    if (!hasColumn(base, kTextGroupColumn)) return bad("group the texts first (no column 'text_group')");
    const std::string t = "trim(CAST(" + quoteIdentifier(textColumn) + " AS VARCHAR))";
    const std::string label = hasColumn(base, kTextLabelColumn) ? "text_label" : "NULL::VARCHAR";
    return "COPY (SELECT {'text': " + t + ", 'row_key': rowid, 'text_group': text_group} AS data, CASE WHEN " + label +
           " IS NULL THEN [] ELSE [{'result': [{'from_name': 'label', 'to_name': 'text', 'type': 'choices', 'value': {'choices': [" + label +
           "]}}]}] END AS annotations FROM " + base.relation + " WHERE " + t + " <> '' ORDER BY rowid) TO " +
           quoteLiteral(json.generic_string()) + " (FORMAT json, ARRAY true)";
}

}  // namespace eda::data::transform
