#include "data/transform/Clusters.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>

#include "data/duckdb/DuckDb.h"
#include "data/transform/Pca.h"

namespace eda::data::transform {
namespace {

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "clusters: " + msg}; }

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

const char* clusterMethodId(ClusterMethod m) { return m == ClusterMethod::Mixture ? "mixture" : "kmeans"; }

Result<ClusterMethod> clusterMethodFrom(const std::string& id) {
    if (id == "kmeans") return ClusterMethod::KMeans;
    if (id == "mixture") return ClusterMethod::Mixture;
    return bad("unknown method '" + id + "' (kmeans or mixture)");
}

Status validateClusterColumns(const std::vector<std::string>& columns, const DatasetInfo& base) {
    if (columns.empty()) return bad("choose at least one number column");
    if (columns.size() > kMaxClusterColumns) return bad("choose at most " + std::to_string(kMaxClusterColumns) + " columns");
    std::set<std::string> seen;
    for (const auto& name : columns) {
        if (!seen.insert(name).second) return bad("'" + name + "' is chosen twice");
        const auto it = std::find_if(base.columns.begin(), base.columns.end(), [&](const ColumnInfo& c) { return c.name == name; });
        if (it == base.columns.end()) return bad("no column '" + name + "'");
        if (!isPcaColumnType(it->type)) return bad("'" + name + "' is not a number column");
    }
    return Status::ok();
}

Status validateClusterSpec(const ClusterSpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateClusterColumns(s.columns, base));
    const std::size_t p = s.columns.size(), k = s.centers.size();
    if (s.center.size() != p || s.scale.size() != p) return bad("a center and a scale are needed for every column");
    if (!allFinite(s.center) || !allFinite(s.scale) || std::any_of(s.scale.begin(), s.scale.end(), [](double x) { return x <= 0; }))
        return bad("the centers must be numbers and the scales positive numbers");
    if (k < std::size_t(kMinClusters) || k > std::size_t(kMaxClusters))
        return bad("choose " + std::to_string(kMinClusters) + " to " + std::to_string(kMaxClusters) + " clusters");
    for (const auto& c : s.centers)
        if (c.size() != p || !allFinite(c)) return bad("every cluster needs a centre value for every column");
    if (s.method == ClusterMethod::Mixture) {
        if (s.variances.size() != k || s.weights.size() != k) return bad("a mixture needs variances and a share for every cluster");
        for (const auto& v : s.variances)
            if (v.size() != p || !allFinite(v) || std::any_of(v.begin(), v.end(), [](double x) { return x <= 0; }))
                return bad("the variances must be positive numbers, one per column");
        if (!allFinite(s.weights) || std::any_of(s.weights.begin(), s.weights.end(), [](double x) { return x <= 0; }))
            return bad("the shares must be positive numbers");
    }
    const std::string second = s.method == ClusterMethod::Mixture ? "cluster_prob" : "cluster_distance";
    for (const auto& c : base.columns) {  // DuckDB's names ignore case
        if (lower(c.name) == "cluster" || lower(c.name) == second)
            return bad("the dataset already has a column '" + c.name + "' (use the earlier version)");
    }
    return Status::ok();
}

std::string clusterLabel(std::size_t i, std::size_t k) {
    std::string s = std::to_string(i + 1);
    const std::size_t width = std::to_string(k).size();
    return std::string(width > s.size() ? width - s.size() : 0, '0') + s;
}

Result<std::string> clusterSelectSql(const ClusterSpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateClusterSpec(s, base));
    const std::size_t p = s.columns.size(), k = s.centers.size();
    std::vector<std::string> z;
    std::string complete;
    for (std::size_t j = 0; j < p; ++j) {
        const std::string v = "CAST(" + quoteIdentifier(s.columns[j]) + " AS DOUBLE)";
        complete += (complete.empty() ? "isfinite(" : " AND isfinite(") + v + ")";
        z.push_back("((" + v + " - " + num(s.center[j]) + ") / " + num(s.scale[j]) + ")");
    }
    // One number per cluster: the squared distance (k-means) or the log-likelihood (mixture).
    std::string list = "[";
    for (std::size_t c = 0; c < k; ++c) {
        std::string term;
        if (s.method == ClusterMethod::Mixture) {
            double constant = std::log(s.weights[c]);
            for (std::size_t j = 0; j < p; ++j) constant -= 0.5 * std::log(2 * 3.14159265358979323846 * s.variances[c][j]);
            term = num(constant);
            for (std::size_t j = 0; j < p; ++j)
                term += " - " + num(0.5 / s.variances[c][j]) + " * power(" + z[j] + " - " + num(s.centers[c][j]) + ", 2)";
        } else {
            for (std::size_t j = 0; j < p; ++j) term += (j ? " + power(" : "power(") + z[j] + " - " + num(s.centers[c][j]) + ", 2)";
        }
        list += (c ? ", " : "") + term;
    }
    list += "]";
    const std::string width = std::to_string(std::to_string(k).size());
    const bool mixture = s.method == ClusterMethod::Mixture;
    const std::string best = mixture ? "list_max(__eda_c)" : "list_min(__eda_c)";
    std::string sql = "SELECT * EXCLUDE (__eda_c), lpad(CAST(list_position(__eda_c, " + best + ") AS VARCHAR), " + width + ", '0') AS cluster, ";
    sql += mixture ? "1.0 / list_sum(list_transform(__eda_c, lambda x: exp(x - list_max(__eda_c)))) AS cluster_prob"
                   : "sqrt(greatest(list_min(__eda_c), 0.0)) AS cluster_distance";
    return sql + " FROM (SELECT *, CASE WHEN " + complete + " THEN " + list + " END AS __eda_c FROM " + base.relation + ")";
}

const char* packClusterMethodId(PackClusterMethod m) {
    return m == PackClusterMethod::Agglomerative ? "agglomerative" : m == PackClusterMethod::Dbscan ? "dbscan" : "hdbscan";
}

Result<PackClusterMethod> packClusterMethodFrom(const std::string& id) {
    if (id == "hdbscan") return PackClusterMethod::Hdbscan;
    if (id == "agglomerative") return PackClusterMethod::Agglomerative;
    if (id == "dbscan") return PackClusterMethod::Dbscan;
    return bad("unknown method '" + id + "' (hdbscan, agglomerative or dbscan)");
}

Status validatePackClusterSpec(const PackClusterSpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateClusterColumns(s.columns, base));
    const std::size_t p = s.columns.size();
    if (s.center.size() != p || s.scale.size() != p) return bad("a center and a scale are needed for every column");
    if (!allFinite(s.center) || !allFinite(s.scale) || std::any_of(s.scale.begin(), s.scale.end(), [](double x) { return x <= 0; }))
        return bad("the centers must be numbers and the scales positive numbers");
    if (s.method == PackClusterMethod::Agglomerative && (s.k < kMinClusters || s.k > kMaxClusters))
        return bad("choose " + std::to_string(kMinClusters) + " to " + std::to_string(kMaxClusters) + " clusters");
    if (s.minClusterSize < 0 || s.minClusterSize > 1000000) return bad("the smallest cluster must be 0 (automatic) to 1,000,000 rows");
    if (!std::isfinite(s.eps) || s.eps < 0) return bad("the radius (eps) must be 0 (automatic) or a positive number");
    if (s.minSamples < 0 || s.minSamples > 100000) return bad("the neighbours of a core row must be 0 (automatic) to 100,000");
    if (s.trainOnly && std::none_of(base.columns.begin(), base.columns.end(), [](const ColumnInfo& c) { return c.name == kSplitColumn; }))
        return bad("no split column to fit on the train rows");
    const std::string second = s.method == PackClusterMethod::Hdbscan ? "cluster_prob" : "cluster_distance";
    for (const auto& c : base.columns) {  // DuckDB's names ignore case
        if (lower(c.name) == "cluster" || lower(c.name) == second)
            return bad("the dataset already has a column '" + c.name + "' (use the earlier version)");
    }
    return Status::ok();
}

Result<std::string> packClusterInputCopySql(const PackClusterSpec& s, const DatasetInfo& base, const std::filesystem::path& parquet) {
    EDA_RETURN_IF_ERROR(validatePackClusterSpec(s, base));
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

Result<std::string> packClusterSelectSql(const PackClusterSpec& s, const DatasetInfo& base, const std::filesystem::path& output) {
    EDA_RETURN_IF_ERROR(validatePackClusterSpec(s, base));
    const std::string second = s.method == PackClusterMethod::Hdbscan ? "cluster_prob" : "cluster_distance";
    return "SELECT b.*, CAST(c.cluster AS VARCHAR) AS cluster, CAST(c." + second + " AS DOUBLE) AS " + second + " FROM " + base.relation +
           " b LEFT JOIN read_parquet(" + quoteLiteral(output.generic_string()) + ") c ON c.id = b.rowid ORDER BY b.rowid";
}

}  // namespace eda::data::transform
