#include "analytics/Anomalies.h"
#include "data/catalog/Approx.h"

#include <Eigen/Dense>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "analytics/StatSql.h"
#include "data/duckdb/DuckDb.h"

namespace eda::analytics {
namespace {

// 2,006 rather than 2006 in the warnings the dialogs show
std::string grouped(std::uint64_t n) {
    std::string s = std::to_string(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(std::size_t(i), ",");
    return s;
}

using data::transform::AnomalyMethod;
using stats::detail::fetch;

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "anomalies: " + msg}; }

std::string num(const std::string& c) { return "CAST(" + data::quoteIdentifier(c) + " AS DOUBLE)"; }

// A DOUBLE literal with every digit (std::to_string keeps 6 decimals).
std::string lit(double v) {
    char b[40];
    std::snprintf(b, sizeof b, "(%.17e)", v);
    return b;
}

constexpr double kMadToSd = 1.4826;  // the MAD of a normal distribution times this is its standard deviation

}  // namespace

Result<AnomalyFit> fitAnomalies(data::Connection& conn, const data::DatasetInfo& base, const AnomalyFitOptions& o, const data::ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(data::transform::validateAnomalyColumns(o.columns, base));
    if (!(o.contamination >= data::transform::kMinContamination && o.contamination <= data::transform::kMaxContamination))
        return bad("the share of anomalies must be 0.1% to 20%");
    AnomalyFit f;
    auto& s = f.spec;
    s.method = o.method;
    s.contamination = o.contamination;
    std::string rows = base.relation;
    if (!o.trainColumn.empty()) {
        const bool has = std::any_of(base.columns.begin(), base.columns.end(), [&](const data::ColumnInfo& c) { return c.name == o.trainColumn; });
        if (!has) return bad("no split column '" + o.trainColumn + "'");
        rows = "(SELECT * FROM " + base.relation + " WHERE " + data::quoteIdentifier(o.trainColumn) + " = 'train')";
        f.trainOnly = true;
    }

    // 1. Per column: values that differ (a constant column says nothing).
    std::string sql = "SELECT count(*)::DOUBLE";
    for (const auto& c : o.columns) {
        // CASE, not FILTER: every FILTER buffers all inputs of the query (memory grows with the columns squared)
        const std::string usable = "CASE WHEN isfinite(" + num(c) + ") THEN " + num(c) + " END";
        sql += ", count(" + usable + ")::DOUBLE, min(" + usable + "), max(" + usable + ")";
    }
    EDA_ASSIGN_OR_RETURN(auto r1, fetch(conn, sql + " FROM " + rows, 0, exec));
    if (r1.empty()) return Status{ErrorCode::Internal, "anomalies: no counts"};
    const auto& ranges = r1[0].v;
    f.rows = static_cast<std::uint64_t>(ranges[0]);
    std::string constant;
    for (std::size_t i = 0; i < o.columns.size(); ++i) {
        if (ranges[1 + 3 * i] == 0) return bad("'" + o.columns[i] + "' has no values" + (f.trainOnly ? " in the train split" : "") + "; leave it out");
        if (ranges[2 + 3 * i] == ranges[3 + 3 * i]) {
            constant += (constant.empty() ? "'" : ", '") + o.columns[i] + "'";
            continue;
        }
        s.columns.push_back(o.columns[i]);
    }
    if (!constant.empty()) f.warnings.push_back("Left out, because all their values are the same: " + constant + ".");
    if (s.columns.empty()) return bad("at least one column with different values is needed");

    // 2. The scaling over the complete rows: median and MAD (robust z) or mean and standard deviation.
    std::string where;
    for (const auto& c : s.columns) where += (where.empty() ? " WHERE isfinite(" : " AND isfinite(") + num(c) + ")";
    const std::string complete = "(SELECT * FROM " + rows + where + ")";
    sql = "SELECT count(*)::DOUBLE";
    for (const auto& c : s.columns)
        sql += ", " + data::approx::medianSql(num(c), base.rowCount) + ", avg(" + num(c) + "), stddev_samp(" + num(c) + ")";
    EDA_ASSIGN_OR_RETURN(auto r2, fetch(conn, sql + " FROM " + complete, 0, exec));
    const auto& m = r2[0].v;
    f.usedRows = static_cast<std::uint64_t>(m[0]);
    if (f.usedRows < 10) return bad("only " + std::to_string(f.usedRows) + " rows have a value in every chosen column (10 are needed)");
    std::vector<double> mad(s.columns.size(), 0.0);
    if (o.method == AnomalyMethod::RobustZ) {
        sql = "SELECT 0.0::DOUBLE";
        for (std::size_t i = 0; i < s.columns.size(); ++i)
            sql += ", " + data::approx::medianSql("abs(" + num(s.columns[i]) + " - " + lit(m[1 + 3 * i]) + ")", base.rowCount);
        EDA_ASSIGN_OR_RETURN(auto r3, fetch(conn, sql + " FROM " + complete, 0, exec));
        for (std::size_t i = 0; i < s.columns.size(); ++i) mad[i] = r3[0].v[1 + i];
    }
    bool sdFallback = false;
    for (std::size_t i = 0; i < s.columns.size(); ++i) {
        const double median = m[1 + 3 * i], mean = m[2 + 3 * i], sd = m[3 + 3 * i];
        double scale = o.method == AnomalyMethod::RobustZ ? kMadToSd * mad[i] : sd;
        if (!(scale > 0) && o.method == AnomalyMethod::RobustZ) {  // half the rows share one value
            scale = sd;
            sdFallback = true;
        }
        if (!(scale > 0) || !std::isfinite(scale))
            return bad("'" + s.columns[i] + "' has only one value in the rows where every chosen column has one; leave it out");
        s.center.push_back(o.method == AnomalyMethod::RobustZ ? median : mean);
        s.scale.push_back(scale);
    }
    if (sdFallback) f.warnings.push_back("In some columns at least half of the rows share one value; they are scaled by the standard deviation.");
    if (f.usedRows < f.rows)
        f.warnings.push_back(grouped(f.rows - f.usedRows) + " of " + grouped(f.rows) +
                             " rows have a missing value in a chosen column; they get no score.");

    // 3. Mahalanobis: the inverse of the correlation matrix (made invertible when columns repeat each other).
    if (o.method == AnomalyMethod::Mahalanobis) {
        const std::size_t p = s.columns.size();
        Eigen::MatrixXd r = Eigen::MatrixXd::Identity(Eigen::Index(p), Eigen::Index(p));
        if (p > 1) {
            sql = "SELECT 0.0::DOUBLE";
            for (std::size_t i = 0; i < p; ++i)
                for (std::size_t j = i + 1; j < p; ++j) sql += ", coalesce(corr(" + num(s.columns[i]) + ", " + num(s.columns[j]) + "), 0.0)";
            EDA_ASSIGN_OR_RETURN(auto r4, fetch(conn, sql + " FROM " + complete, 0, exec));
            std::size_t k = 1;
            for (std::size_t i = 0; i < p; ++i)
                for (std::size_t j = i + 1; j < p; ++j, ++k) r(Eigen::Index(i), Eigen::Index(j)) = r(Eigen::Index(j), Eigen::Index(i)) = r4[0].v[k];
        }
        Eigen::SelfAdjointEigenSolver<Eigen::MatrixXd> eig(r);
        if (eig.eigenvalues().minCoeff() < 1e-6) {
            r += 1e-3 * Eigen::MatrixXd::Identity(r.rows(), r.cols());
            f.warnings.push_back("Some columns almost repeat each other; the distance treats them as slightly independent.");
        }
        const Eigen::MatrixXd prec = r.inverse();
        s.precision.assign(p, std::vector<double>(p));
        for (std::size_t i = 0; i < p; ++i)
            for (std::size_t j = 0; j < p; ++j) s.precision[i][j] = 0.5 * (prec(Eigen::Index(i), Eigen::Index(j)) + prec(Eigen::Index(j), Eigen::Index(i)));
    }

    // 4. The threshold: the (1 - contamination) quantile of the fitted rows' scores.
    const std::string score = data::transform::anomalyScoreOfListSql(s, "__eda_z");
    EDA_ASSIGN_OR_RETURN(auto r5, fetch(conn, "SELECT " + data::approx::quantileSql(score, 1.0 - o.contamination, base.rowCount) + " FROM (SELECT " +
                                                  data::transform::anomalyZListSql(s) + " AS __eda_z FROM " + complete + ")",
                                        0, exec));
    s.threshold = std::max(0.0, r5[0].v[0]);
    if (!std::isfinite(s.threshold)) return bad("no scores could be computed");
    EDA_ASSIGN_OR_RETURN(auto r6, fetch(conn, "SELECT (count(*) FILTER (WHERE " + score + " > " + lit(s.threshold) + "))::DOUBLE FROM (SELECT " +
                                                  data::transform::anomalyZListSql(s) + " AS __eda_z FROM " + complete + ")",
                                        0, exec));
    f.flagged = static_cast<std::uint64_t>(r6[0].v[0]);
    return f;
}

Result<AnomalyProfile> profileAnomalies(data::Connection& conn, const data::DatasetInfo& scored, const std::vector<std::string>& columns,
                                        std::size_t topN, const data::ExecuteOptions& exec) {
    AnomalyProfile out;
    EDA_ASSIGN_OR_RETURN(auto counts, fetch(conn, "SELECT count(*)::DOUBLE, count(anomaly_score)::DOUBLE, (count(*) FILTER (WHERE is_anomaly))::DOUBLE FROM " +
                                                      scored.relation,
                                            0, exec));
    out.rows = std::uint64_t(counts[0].v[0]);
    out.scored = std::uint64_t(counts[0].v[1]);
    out.flagged = std::uint64_t(counts[0].v[2]);
    // the robust scale of every column over the scored rows: the reasons are in its units
    std::vector<double> median(columns.size(), 0.0), scale(columns.size(), 1.0);
    if (!columns.empty()) {
        std::string sql = "SELECT 0.0::DOUBLE";
        for (const auto& c : columns) sql += ", " + data::approx::medianSql(num(c), scored.rowCount) + ", stddev_samp(" + num(c) + ")";
        EDA_ASSIGN_OR_RETURN(auto r, fetch(conn, sql + " FROM " + scored.relation + " WHERE anomaly_score IS NOT NULL", 0, exec));
        sql = "SELECT 0.0::DOUBLE";
        for (std::size_t i = 0; i < columns.size(); ++i) {
            median[i] = r[0].v[1 + 2 * i];
            sql += ", " + data::approx::medianSql("abs(" + num(columns[i]) + " - " + lit(median[i]) + ")", scored.rowCount);
        }
        EDA_ASSIGN_OR_RETURN(auto mad, fetch(conn, sql + " FROM " + scored.relation + " WHERE anomaly_score IS NOT NULL", 0, exec));
        for (std::size_t i = 0; i < columns.size(); ++i) {
            const double robust = kMadToSd * mad[0].v[1 + i], sd = r[0].v[2 + 2 * i];
            scale[i] = robust > 0 && std::isfinite(robust) ? robust : sd > 0 && std::isfinite(sd) ? sd : 1.0;
        }
    }
    std::string cols;
    for (const auto& c : columns) cols += ", " + num(c);
    EDA_ASSIGN_OR_RETURN(auto top, fetch(conn, "SELECT CAST(rowid AS VARCHAR), anomaly_score, CASE WHEN is_anomaly THEN 1.0 ELSE 0.0 END::DOUBLE" + cols + " FROM " +
                                                   scored.relation + " WHERE anomaly_score IS NOT NULL ORDER BY anomaly_score DESC, rowid LIMIT " +
                                                   std::to_string(topN),
                                         1, exec));
    for (const auto& r : top) {
        AnomalyProfile::Row row;
        row.rowid = std::stoull(r.k[0]);
        row.score = r.v[0];
        row.flagged = r.v[1] > 0.5;
        std::vector<AnomalyProfile::Reason> all;
        for (std::size_t i = 0; i < columns.size(); ++i) {
            const double v = r.v[2 + i];
            if (std::isfinite(v)) all.push_back({columns[i], v, (v - median[i]) / scale[i]});
        }
        std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return std::abs(a.z) > std::abs(b.z); });
        all.resize(std::min<std::size_t>(all.size(), 3));
        row.reasons = std::move(all);
        out.top.push_back(std::move(row));
    }
    return out;
}

}  // namespace eda::analytics
