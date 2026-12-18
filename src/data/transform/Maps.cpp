#include "data/transform/Maps.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>

#include "data/duckdb/DuckDb.h"
#include "data/transform/Clusters.h"
#include "data/transform/Pca.h"

namespace eda::data::transform {
namespace {

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "map: " + msg}; }

// With an exponent DuckDB reads a DOUBLE; without one it would be a DECIMAL first.
std::string num(double v) {
    char b[40];
    std::snprintf(b, sizeof b, "(%.16e)", v);
    return b;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

const char* packMapMethodId(PackMapMethod m) { return m == PackMapMethod::Tsne ? "tsne" : "umap"; }

Result<PackMapMethod> packMapMethodFrom(const std::string& id) {
    if (id == "umap") return PackMapMethod::Umap;
    if (id == "tsne") return PackMapMethod::Tsne;
    return bad("unknown method '" + id + "' (umap or tsne)");
}

Status validateMapColumns(const std::vector<std::string>& columns, const DatasetInfo& base) {
    if (columns.size() < 2) return bad("choose at least two number columns");
    if (columns.size() > kMaxMapColumns) return bad("choose at most " + std::to_string(kMaxMapColumns) + " columns");
    std::set<std::string> seen;
    for (const auto& name : columns) {
        if (!seen.insert(name).second) return bad("'" + name + "' is chosen twice");
        const auto it = std::find_if(base.columns.begin(), base.columns.end(), [&](const ColumnInfo& c) { return c.name == name; });
        if (it == base.columns.end()) return bad("no column '" + name + "'");
        if (!isPcaColumnType(it->type)) return bad("'" + name + "' is not a number column");
    }
    return Status::ok();
}

Status validatePackMapSpec(const PackMapSpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateMapColumns(s.columns, base));
    const std::size_t p = s.columns.size();
    if (s.center.size() != p || s.scale.size() != p) return bad("a center and a scale are needed for every column");
    const auto finite = [](const std::vector<double>& v) { return std::all_of(v.begin(), v.end(), [](double x) { return std::isfinite(x); }); };
    if (!finite(s.center) || !finite(s.scale) || std::any_of(s.scale.begin(), s.scale.end(), [](double x) { return x <= 0; }))
        return bad("the centers must be numbers and the scales positive numbers");
    if (s.neighbors < 2 || s.neighbors > 200) return bad("the neighbours must be 2 to 200");
    if (!(s.perplexity >= 2 && s.perplexity <= 100)) return bad("the perplexity must be 2 to 100");
    if (s.trainOnly && std::none_of(base.columns.begin(), base.columns.end(), [](const ColumnInfo& c) { return c.name == kSplitColumn; }))
        return bad("no split column to fit on the train rows");
    for (const auto& c : base.columns) {  // DuckDB's names ignore case
        if (lower(c.name) == "map_x" || lower(c.name) == "map_y")
            return bad("the dataset already has a column '" + c.name + "' (use the earlier version)");
    }
    return Status::ok();
}

Result<std::string> packMapInputCopySql(const PackMapSpec& s, const DatasetInfo& base, const std::filesystem::path& parquet) {
    EDA_RETURN_IF_ERROR(validatePackMapSpec(s, base));
    std::string cols, complete;
    for (std::size_t j = 0; j < s.columns.size(); ++j) {
        const std::string v = "CAST(" + quoteIdentifier(s.columns[j]) + " AS DOUBLE)";
        complete += (j ? " AND isfinite(" : "isfinite(") + v + ")";
        cols += ", (" + v + " - " + num(s.center[j]) + ") / " + num(s.scale[j]) + " AS x" + std::to_string(j);
    }
    const std::string fit = s.trainOnly ? "coalesce(CAST(" + quoteIdentifier(kSplitColumn) + " AS VARCHAR) = 'train', false)" : "true";
    return "COPY (SELECT rowid AS id, " + fit + " AS fit" + cols + " FROM " + base.relation + " WHERE " + complete + " ORDER BY rowid) TO " +
           quoteLiteral(parquet.generic_string()) + " (FORMAT parquet)";
}

Result<std::string> packMapSelectSql(const PackMapSpec& s, const DatasetInfo& base, const std::filesystem::path& output) {
    EDA_RETURN_IF_ERROR(validatePackMapSpec(s, base));
    // NaN (no place) becomes NULL, so charts and models see a missing value
    return "SELECT b.*, CASE WHEN isfinite(m.map_x) THEN CAST(m.map_x AS DOUBLE) END AS map_x, CASE WHEN isfinite(m.map_y) THEN "
           "CAST(m.map_y AS DOUBLE) END AS map_y FROM " + base.relation + " b LEFT JOIN read_parquet(" + quoteLiteral(output.generic_string()) +
           ") m ON m.id = b.rowid ORDER BY b.rowid";
}

}  // namespace eda::data::transform
