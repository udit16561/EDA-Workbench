#include "data/transform/Anomalies.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>

#include "data/duckdb/DuckDb.h"
#include "data/transform/Pca.h"

namespace eda::data::transform {
namespace {

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "anomalies: " + msg}; }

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

bool allFinite(const std::vector<double>& v) {
    return std::all_of(v.begin(), v.end(), [](double x) { return std::isfinite(x); });
}

}  // namespace

const char* anomalyMethodId(AnomalyMethod m) { return m == AnomalyMethod::Mahalanobis ? "mahalanobis" : "robust_z"; }

Result<AnomalyMethod> anomalyMethodFrom(const std::string& id) {
    if (id == "robust_z") return AnomalyMethod::RobustZ;
    if (id == "mahalanobis") return AnomalyMethod::Mahalanobis;
    return bad("unknown method '" + id + "' (robust_z or mahalanobis)");
}

Status validateAnomalyColumns(const std::vector<std::string>& columns, const DatasetInfo& base) {
    if (columns.empty()) return bad("choose at least one number column");
    if (columns.size() > kMaxAnomalyColumns) return bad("choose at most " + std::to_string(kMaxAnomalyColumns) + " columns");
    std::set<std::string> seen;
    for (const auto& name : columns) {
        if (!seen.insert(name).second) return bad("'" + name + "' is chosen twice");
        const auto it = std::find_if(base.columns.begin(), base.columns.end(), [&](const ColumnInfo& c) { return c.name == name; });
        if (it == base.columns.end()) return bad("no column '" + name + "'");
        if (!isPcaColumnType(it->type)) return bad("'" + name + "' is not a number column");
    }
    return Status::ok();
}

Status validateAnomalySpec(const AnomalySpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateAnomalyColumns(s.columns, base));
    const std::size_t p = s.columns.size();
    if (s.center.size() != p || s.scale.size() != p) return bad("a center and a scale are needed for every column");
    if (!allFinite(s.center) || !allFinite(s.scale) || std::any_of(s.scale.begin(), s.scale.end(), [](double x) { return x <= 0; }))
        return bad("the centers must be numbers and the scales positive numbers");
    if (s.method == AnomalyMethod::Mahalanobis) {
        if (s.precision.size() != p) return bad("the Mahalanobis distance needs a matrix of " + std::to_string(p) + " x " + std::to_string(p) + " numbers");
        for (const auto& row : s.precision)
            if (row.size() != p || !allFinite(row)) return bad("the Mahalanobis distance needs a matrix of numbers, one row per column");
        for (std::size_t i = 0; i < p; ++i)
            if (!(s.precision[i][i] > 0)) return bad("the matrix must have positive numbers on its diagonal");
    }
    if (!std::isfinite(s.threshold) || s.threshold < 0) return bad("the threshold must be a number of 0 or more");
    if (!(s.contamination >= kMinContamination && s.contamination <= kMaxContamination))
        return bad("the share of anomalies must be 0.1% to 20%");
    for (const auto& c : base.columns) {  // DuckDB's names ignore case
        if (lower(c.name) == "anomaly_score" || lower(c.name) == "is_anomaly")
            return bad("the dataset already has a column '" + c.name + "' (use the earlier version)");
    }
    return Status::ok();
}

std::string anomalyZListSql(const AnomalySpec& s) {
    std::string complete, list = "[";
    for (std::size_t j = 0; j < s.columns.size(); ++j) {
        const std::string v = "CAST(" + quoteIdentifier(s.columns[j]) + " AS DOUBLE)";
        complete += (j ? " AND isfinite(" : "isfinite(") + v + ")";
        list += (j ? ", (" : "(") + v + " - " + num(s.center[j]) + ") / " + num(s.scale[j]);
    }
    return "CASE WHEN " + complete + " THEN " + list + "] END";
}

std::string anomalyScoreOfListSql(const AnomalySpec& s, const std::string& z) {
    if (s.method == AnomalyMethod::RobustZ) return "list_max(list_transform(" + z + ", lambda x: abs(x)))";
    // sqrt(z' P z) = sqrt(<z, [<z, P_1>, .., <z, P_p>]>)
    std::string pz = "[";
    for (std::size_t i = 0; i < s.precision.size(); ++i) {
        std::string row = "[";
        for (std::size_t j = 0; j < s.precision[i].size(); ++j) row += (j ? ", " : "") + num(s.precision[i][j]);
        pz += (i ? ", " : "") + std::string("list_inner_product(") + z + ", " + row + "]::DOUBLE[])";
    }
    // a row with a missing value has no z list: no score (DuckDB refuses a list holding NULLs)
    return "CASE WHEN " + z + " IS NOT NULL THEN sqrt(greatest(list_inner_product(" + z + ", " + pz + "]::DOUBLE[]), 0.0)) END";
}

Result<std::string> anomalySelectSql(const AnomalySpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateAnomalySpec(s, base));
    return "SELECT * EXCLUDE (__eda_z, __eda_s), __eda_s AS anomaly_score, __eda_s > " + num(s.threshold) + " AS is_anomaly FROM (SELECT *, " +
           anomalyScoreOfListSql(s, "__eda_z") + " AS __eda_s FROM (SELECT *, " + anomalyZListSql(s) + " AS __eda_z FROM " + base.relation + "))";
}

const char* packAnomalyMethodId(PackAnomalyMethod m) { return m == PackAnomalyMethod::Lof ? "lof" : "isolation_forest"; }

Result<PackAnomalyMethod> packAnomalyMethodFrom(const std::string& id) {
    if (id == "isolation_forest") return PackAnomalyMethod::IsolationForest;
    if (id == "lof") return PackAnomalyMethod::Lof;
    return bad("unknown method '" + id + "' (isolation_forest or lof)");
}

Status validatePackAnomalySpec(const PackAnomalySpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateAnomalyColumns(s.columns, base));
    const std::size_t p = s.columns.size();
    if (s.center.size() != p || s.scale.size() != p) return bad("a center and a scale are needed for every column");
    if (!allFinite(s.center) || !allFinite(s.scale) || std::any_of(s.scale.begin(), s.scale.end(), [](double x) { return x <= 0; }))
        return bad("the centers must be numbers and the scales positive numbers");
    if (!(s.contamination >= kMinContamination && s.contamination <= kMaxContamination)) return bad("the share of anomalies must be 0.1% to 20%");
    if (s.trainOnly && std::none_of(base.columns.begin(), base.columns.end(), [](const ColumnInfo& c) { return c.name == "split"; }))
        return bad("no split column to fit on the train rows");
    for (const auto& c : base.columns) {
        if (lower(c.name) == "anomaly_score" || lower(c.name) == "is_anomaly")
            return bad("the dataset already has a column '" + c.name + "' (use the earlier version)");
    }
    return Status::ok();
}

Result<std::string> packAnomalyInputCopySql(const PackAnomalySpec& s, const DatasetInfo& base, const std::filesystem::path& parquet) {
    EDA_RETURN_IF_ERROR(validatePackAnomalySpec(s, base));
    std::string cols, complete;
    for (std::size_t j = 0; j < s.columns.size(); ++j) {
        const std::string v = "CAST(" + quoteIdentifier(s.columns[j]) + " AS DOUBLE)";
        complete += (j ? " AND isfinite(" : "isfinite(") + v + ")";
        cols += ", (" + v + " - " + num(s.center[j]) + ") / " + num(s.scale[j]) + " AS x" + std::to_string(j);
    }
    const std::string fit = s.trainOnly ? "coalesce(CAST(" + quoteIdentifier("split") + " AS VARCHAR) = 'train', false)" : "true";
    return "COPY (SELECT rowid AS id, " + fit + " AS fit" + cols + " FROM " + base.relation + " WHERE " + complete + " ORDER BY rowid) TO " +
           quoteLiteral(parquet.generic_string()) + " (FORMAT parquet)";
}

Result<std::string> packAnomalySelectSql(const PackAnomalySpec& s, const DatasetInfo& base, const std::filesystem::path& output) {
    EDA_RETURN_IF_ERROR(validatePackAnomalySpec(s, base));
    return "SELECT b.*, CAST(a.anomaly_score AS DOUBLE) AS anomaly_score, CAST(a.is_anomaly AS BOOLEAN) AS is_anomaly FROM " + base.relation +
           " b LEFT JOIN read_parquet(" + quoteLiteral(output.generic_string()) + ") a ON a.id = b.rowid ORDER BY b.rowid";
}

}  // namespace eda::data::transform
