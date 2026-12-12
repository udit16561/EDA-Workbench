#include "data/transform/LabelIssues.h"

#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {
namespace {

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "label check: " + msg}; }

bool hasColumn(const DatasetInfo& base, const std::string& name) {
    for (const auto& c : base.columns) {
        if (c.name == name) return true;
    }
    return false;
}

}  // namespace

Result<std::string> labelIssuesInputCopySql(const DatasetInfo& base, const std::string& textColumn, const std::string& labelColumn,
                                            const std::string& groupColumn, const std::filesystem::path& parquet) {
    for (const std::string* c : {&textColumn, &labelColumn}) {
        if (!hasColumn(base, *c)) return bad("no column '" + *c + "'");
    }
    if (!groupColumn.empty() && !hasColumn(base, groupColumn)) return bad("no column '" + groupColumn + "'");
    const std::string t = "trim(CAST(" + quoteIdentifier(textColumn) + " AS VARCHAR))";
    const std::string l = "trim(CAST(" + quoteIdentifier(labelColumn) + " AS VARCHAR))";
    const std::string g = groupColumn.empty() ? "" : ", CAST(" + quoteIdentifier(groupColumn) + " AS VARCHAR) AS \"group\"";
    return "COPY (SELECT rowid AS id, " + t + " AS text, " + l + " AS label" + g + " FROM " + base.relation + " WHERE " + t + " <> '' AND " + l +
           " <> '' ORDER BY rowid) TO " + quoteLiteral(parquet.generic_string()) + " (FORMAT parquet)";
}

Result<std::string> labelIssuesSelectSql(const DatasetInfo& base, const std::filesystem::path& issues) {
    for (const char* c : {kLabelIssue, kLabelQuality, kLabelSuggested}) {
        if (hasColumn(base, c)) return bad("the dataset already has a column '" + std::string(c) + "' (check the labels of the earlier version)");
    }
    return "SELECT b.*, i.issue AS label_issue, i.quality AS label_quality, i.suggested AS label_suggested FROM " + base.relation +
           " b LEFT JOIN read_parquet(" + quoteLiteral(issues.generic_string()) + ") i ON i.id = b.rowid ORDER BY b.rowid";
}

}  // namespace eda::data::transform
