#include "data/transform/Pca.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>

namespace eda::data::transform {
namespace {

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "principal components: " + msg}; }

// With an exponent DuckDB reads a DOUBLE; without one it would be a DECIMAL first.
std::string num(double v) {
    char b[40];
    std::snprintf(b, sizeof b, "(%.16e)", v);
    return b;
}

std::string value(const std::string& column) { return "CAST(" + quoteIdentifier(column) + " AS DOUBLE)"; }

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool allFinite(const std::vector<double>& v) {
    return std::all_of(v.begin(), v.end(), [](double x) { return std::isfinite(x); });
}

}  // namespace

bool isPcaColumnType(const std::string& t) {
    static const std::set<std::string> types{"TINYINT",   "SMALLINT", "INTEGER",   "BIGINT", "HUGEINT", "UTINYINT",
                                             "USMALLINT", "UINTEGER", "UBIGINT",   "UHUGEINT", "FLOAT", "DOUBLE"};
    return types.count(t) > 0 || t.rfind("DECIMAL", 0) == 0;
}

Status validatePcaColumns(const std::vector<std::string>& columns, const DatasetInfo& base) {
    if (columns.size() < 2) return bad("choose at least two number columns");
    if (columns.size() > kMaxPcaColumns) return bad("choose at most " + std::to_string(kMaxPcaColumns) + " columns");
    std::set<std::string> seen;
    for (const auto& name : columns) {
        if (!seen.insert(name).second) return bad("'" + name + "' is chosen twice");
        const auto it = std::find_if(base.columns.begin(), base.columns.end(), [&](const ColumnInfo& c) { return c.name == name; });
        if (it == base.columns.end()) return bad("no column '" + name + "'");
        if (!isPcaColumnType(it->type)) return bad("'" + name + "' is not a number column");
    }
    return Status::ok();
}

Status validatePcaSpec(const PcaSpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validatePcaColumns(s.columns, base));
    const std::size_t p = s.columns.size();
    if (s.center.size() != p || s.scale.size() != p) return bad("a center and a scale are needed for every column");
    if (!allFinite(s.center) || !allFinite(s.scale) || std::any_of(s.scale.begin(), s.scale.end(), [](double x) { return x <= 0; }))
        return bad("the centers must be numbers and the scales positive numbers");
    if (s.weights.empty() || s.weights.size() > p) return bad("choose 1 to " + std::to_string(p) + " components");
    for (const auto& w : s.weights) {
        if (w.size() != p || !allFinite(w)) return bad("every component needs a weight for every column");
    }
    for (std::size_t k = 1; k <= s.weights.size(); ++k) {
        const std::string name = "pc" + std::to_string(k);
        for (const auto& c : base.columns) {  // DuckDB's names ignore case
            if (lower(c.name) == name) return bad("the dataset already has a column '" + c.name + "' (use the earlier version)");
        }
    }
    return Status::ok();
}

Result<std::string> pcaSelectSql(const PcaSpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validatePcaSpec(s, base));
    std::string complete;
    for (const auto& c : s.columns) complete += (complete.empty() ? "isfinite(" : " AND isfinite(") + value(c) + ")";
    std::string sql = "SELECT *";
    for (std::size_t k = 0; k < s.weights.size(); ++k) {
        std::string sum;
        for (std::size_t j = 0; j < s.columns.size(); ++j) {
            if (j) sum += " + ";
            sum += "(" + value(s.columns[j]) + " - " + num(s.center[j]) + ") / " + num(s.scale[j]) + " * " + num(s.weights[k][j]);
        }
        sql += ", CASE WHEN " + complete + " THEN " + sum + " END AS pc" + std::to_string(k + 1);
    }
    return sql + " FROM " + base.relation;
}

}  // namespace eda::data::transform
