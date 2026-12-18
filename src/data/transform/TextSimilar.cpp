#include "data/transform/TextSimilar.h"

#include <algorithm>
#include <cmath>

#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {
namespace {

Status bad(const std::string& why) { return Status(ErrorCode::InvalidArgument, "text: " + why); }

const ColumnInfo* find(const DatasetInfo& ds, const std::string& name) {
    const auto it = std::find_if(ds.columns.begin(), ds.columns.end(), [&](const ColumnInfo& c) { return c.name == name; });
    return it == ds.columns.end() ? nullptr : &*it;
}

}  // namespace

Status validateNearDupSpec(const NearDupSpec& s, const DatasetInfo& base) {
    if (!(s.threshold >= 0.5 && s.threshold <= 1.0)) return bad("the similarity must be 0.5 to 1");
    const ColumnInfo* c = find(base, s.column);
    if (!c) return bad("no column '" + s.column + "'");
    if (c->type != "VARCHAR") return bad("'" + s.column + "' is not a text column");
    return Status::ok();
}

Result<std::string> textRowsCopySql(const std::string& column, const DatasetInfo& base, const std::filesystem::path& parquet) {
    const ColumnInfo* c = find(base, column);
    if (!c) return bad("no column '" + column + "'");
    if (c->type != "VARCHAR") return bad("'" + column + "' is not a text column");
    return "COPY (SELECT rowid AS id, " + quoteIdentifier(column) + " AS text FROM " + base.relation + " WHERE " + quoteIdentifier(column) +
           " IS NOT NULL ORDER BY rowid) TO " + quoteLiteral(parquet.generic_string()) + " (FORMAT parquet)";
}

Result<std::string> nearDupSelectSql(const NearDupSpec& s, const DatasetInfo& base, const std::filesystem::path& output) {
    EDA_RETURN_IF_ERROR(validateNearDupSpec(s, base));
    const std::string keep = find(base, kNearDupColumn) ? "b.* EXCLUDE (" + quoteIdentifier(kNearDupColumn) + ")" : std::string("b.*");
    return "SELECT " + keep + ", CAST(m.near_dup_group AS INTEGER) AS " + quoteIdentifier(kNearDupColumn) + " FROM " + base.relation +
           " b LEFT JOIN read_parquet(" + quoteLiteral(output.generic_string()) + ") m ON m.id = b.rowid ORDER BY b.rowid";
}

Status validateLogTemplatesSpec(const LogTemplatesSpec& s, const DatasetInfo& base) {
    if (!(s.similarity >= 0.1 && s.similarity <= 0.9)) return bad("the similarity must be 0.1 to 0.9");
    if (s.params < 0 || s.params > 8) return bad("the parameters must be 0 to 8");
    const ColumnInfo* c = find(base, s.column);
    if (!c) return bad("no column '" + s.column + "'");
    if (c->type != "VARCHAR") return bad("'" + s.column + "' is not a text column");
    for (const auto& made : logTemplateColumns(8))
        if (made == s.column) return bad("'" + s.column + "' was made by the templates; choose the message column");
    return Status::ok();
}

std::vector<std::string> logTemplateColumns(int params) {
    std::vector<std::string> out{kTemplateIdColumn, "template"};
    for (int i = 1; i <= params; ++i) out.push_back("param_" + std::to_string(i));
    return out;
}

Result<std::string> logTemplatesSelectSql(const LogTemplatesSpec& s, const DatasetInfo& base, const std::filesystem::path& output) {
    EDA_RETURN_IF_ERROR(validateLogTemplatesSpec(s, base));
    std::string drop, cols;
    for (int i = 0; i < 8 + 2; ++i) {  // every column an earlier run may have made
        const std::string name = logTemplateColumns(8)[std::size_t(i)];
        if (find(base, name) && name != s.column) drop += (drop.empty() ? "" : ", ") + quoteIdentifier(name);
    }
    for (const auto& name : logTemplateColumns(s.params))
        cols += ", " + (name == kTemplateIdColumn ? "CAST(m.template_id AS INTEGER)" : "CAST(m." + quoteIdentifier(name) + " AS VARCHAR)") + " AS " +
                quoteIdentifier(name);
    return "SELECT " + (drop.empty() ? std::string("b.*") : "b.* EXCLUDE (" + drop + ")") + cols + " FROM " + base.relation + " b LEFT JOIN read_parquet(" +
           quoteLiteral(output.generic_string()) + ") m ON m.id = b.rowid ORDER BY b.rowid";
}

Status validateTextFieldsSpec(const TextFieldsSpec& s, const DatasetInfo& base) {
    const ColumnInfo* c = find(base, s.column);
    if (!c) return bad("no column '" + s.column + "'");
    if (c->type != "VARCHAR") return bad("'" + s.column + "' is not a text column");
    if (s.fields.empty()) return bad("no fields");
    if (s.maxRows < 1 || s.maxRows > 100000) return bad("the rows must be 1 to 100,000");
    for (const auto& [name, type] : s.fields) {
        if (find(base, name)) return bad("the dataset already has a column '" + name + "'");
        if (type != "text" && type != "number" && type != "date" && type != "yesno" && type != "category") return bad("unknown field type " + type);
    }
    return Status::ok();
}

Result<std::string> textFieldsInputSql(const TextFieldsSpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateTextFieldsSpec(s, base));
    const std::string t = quoteIdentifier(s.column);
    return "SELECT rowid AS id, CAST(" + t + " AS VARCHAR) AS text FROM " + base.relation + " WHERE " + t + " IS NOT NULL ORDER BY rowid LIMIT " +
           std::to_string(s.maxRows);
}

Result<std::string> textFieldsSelectSql(const TextFieldsSpec& s, const DatasetInfo& base, const std::filesystem::path& output) {
    EDA_RETURN_IF_ERROR(validateTextFieldsSpec(s, base));
    std::string cols;
    for (const auto& [name, type] : s.fields) {
        const std::string v = "f." + quoteIdentifier(name);
        const std::string typed = type == "number" ? "TRY_CAST(" + v + " AS DOUBLE)"
                                  : type == "date" ? "TRY_CAST(" + v + " AS DATE)"
                                  : type == "yesno" ? "TRY_CAST(" + v + " AS BOOLEAN)"
                                                    : "CAST(" + v + " AS VARCHAR)";
        cols += ", " + typed + " AS " + quoteIdentifier(name);
    }
    return "SELECT b.*" + cols + " FROM " + base.relation + " b LEFT JOIN read_parquet(" + quoteLiteral(output.generic_string()) +
           ") f ON f.id = b.rowid ORDER BY b.rowid";
}

}  // namespace eda::data::transform
