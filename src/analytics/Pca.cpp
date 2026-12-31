#include "analytics/Pca.h"

#include <Eigen/Dense>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace eda::analytics {

namespace {

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "principal components: " + msg}; }

std::string num(const std::string& c) { return "CAST(" + data::quoteIdentifier(c) + " AS DOUBLE)"; }

std::string percent(double part, double all) {
    const double v = 100 * part / all;
    if (v < 0.1) return "Less than 0.1%";
    char b[16];
    std::snprintf(b, sizeof b, v < 10 ? "%.1f%%" : "%.0f%%", v);
    return b;
}

// One row of DOUBLE values (NULL -> NaN).
Result<std::vector<double>> fetchRow(data::Connection& conn, const std::string& sql, const data::ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(data::QueryResult qr, data::execute(conn, sql, exec));
    EDA_ASSIGN_OR_RETURN(data::DataChunk c, qr.fetchChunk());
    if (!c.valid() || c.size() != 1) return Status{ErrorCode::Internal, "principal components: expected one row"};
    std::vector<double> row;
    for (std::uint64_t j = 0; j < c.columnCount(); ++j) {
        duckdb_vector vec = c.vector(j);
        std::uint64_t* validity = duckdb_vector_get_validity(vec);
        const bool ok = !validity || duckdb_validity_row_is_valid(validity, 0);
        row.push_back(ok ? static_cast<const double*>(duckdb_vector_get_data(vec))[0] : std::numeric_limits<double>::quiet_NaN());
    }
    return row;
}

}  // namespace

Result<PcaFit> fitPca(data::Connection& conn, const data::DatasetInfo& base, const std::vector<std::string>& columns, bool standardize,
                      const data::ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(data::transform::validatePcaColumns(columns, base));
    PcaFit fit;
    fit.standardized = standardize;

    // 1. Per column: the usable values, and whether they differ. A constant column says nothing.
    std::string sql = "SELECT count(*)::DOUBLE";
    for (const auto& c : columns) {
        // CASE, not FILTER: every FILTER buffers all inputs of the query (memory grows with the columns squared)
        const std::string usable = "CASE WHEN isfinite(" + num(c) + ") THEN " + num(c) + " END";
        sql += ", count(" + usable + ")::DOUBLE, min(" + usable + "), max(" + usable + ")";
    }
    EDA_ASSIGN_OR_RETURN(std::vector<double> ranges, fetchRow(conn, sql + " FROM " + base.relation, exec));
    fit.rows = static_cast<std::uint64_t>(ranges[0]);
    std::string constant, worst;
    double fewest = ranges[0];
    for (std::size_t i = 0; i < columns.size(); ++i) {
        const double count = ranges[1 + 3 * i];
        if (count == 0) return bad("'" + columns[i] + "' has no values; leave it out");
        if (ranges[2 + 3 * i] == ranges[3 + 3 * i]) {
            constant += (constant.empty() ? "'" : ", '") + columns[i] + "'";
            continue;
        }
        fit.columns.push_back(columns[i]);
        if (count < fewest) {
            fewest = count;
            worst = columns[i];
        }
    }
    if (!constant.empty()) fit.warnings.push_back("Left out, because all their values are the same: " + constant + ".");
    const std::size_t p = fit.columns.size();
    if (p < 2) return bad("at least two columns with different values are needed");

    // 2. Means and covariances, all over the same complete rows (otherwise the matrix could have
    // negative variances).
    std::string where;
    for (const auto& c : fit.columns) where += (where.empty() ? " WHERE isfinite(" : " AND isfinite(") + num(c) + ")";
    sql = "SELECT count(*)::DOUBLE";
    for (const auto& c : fit.columns) sql += ", avg(" + num(c) + "), min(" + num(c) + "), max(" + num(c) + ")";
    for (std::size_t i = 0; i < p; ++i) {
        for (std::size_t j = i; j < p; ++j) sql += ", covar_samp(" + num(fit.columns[i]) + ", " + num(fit.columns[j]) + ")";
    }
    EDA_ASSIGN_OR_RETURN(std::vector<double> m, fetchRow(conn, sql + " FROM " + base.relation + where, exec));
    fit.usedRows = static_cast<std::uint64_t>(m[0]);
    if (fit.usedRows < 3) {
        return bad("only " + std::to_string(fit.usedRows) + " rows have a value in every chosen column" +
                   (worst.empty() ? std::string() : "; '" + worst + "' has the most missing values"));
    }
    const auto n = static_cast<Eigen::Index>(p);
    Eigen::MatrixXd cov(n, n);
    std::size_t at = 1 + 3 * p;
    for (Eigen::Index i = 0; i < n; ++i) {
        for (Eigen::Index j = i; j < n; ++j) cov(i, j) = cov(j, i) = m[at++];
    }
    for (std::size_t i = 0; i < p; ++i) {
        const double variance = cov(Eigen::Index(i), Eigen::Index(i));
        if (m[2 + 3 * i] == m[3 + 3 * i] || !(variance > 0))
            return bad("'" + fit.columns[i] + "' has only one value in the rows where every chosen column has one; leave it out");
        fit.mean.push_back(m[1 + 3 * i]);
        fit.sd.push_back(std::sqrt(variance));
    }
    if (standardize) {
        for (Eigen::Index i = 0; i < n; ++i) {
            for (Eigen::Index j = 0; j < n; ++j) cov(i, j) = i == j ? 1.0 : cov(i, j) / fit.sd[std::size_t(i)] / fit.sd[std::size_t(j)];
        }
    }
    if (!cov.allFinite()) return bad("the values are too large to compute with");
    const Eigen::SelfAdjointEigenSolver<Eigen::MatrixXd> solver(cov);
    if (solver.info() != Eigen::Success) return Status{ErrorCode::Internal, "principal components: the computation did not converge"};

    // 3. Largest first (Eigen sorts ascending), with a fixed sign.
    const double total = cov.trace(), largest = solver.eigenvalues()(n - 1);
    for (Eigen::Index k = n - 1; k >= 0; --k) {
        const double lambda = solver.eigenvalues()(k);
        if (!(lambda > largest * 1e-10)) break;  // only rounding is left
        Eigen::VectorXd w = solver.eigenvectors().col(k);
        const double top = w.cwiseAbs().maxCoeff();
        for (Eigen::Index j = 0; j < n; ++j) {
            if (std::abs(w(j)) < top * (1 - 1e-9)) continue;  // of equally large weights, the first decides
            if (w(j) < 0) w = -w;
            break;
        }
        std::vector<double> weights, correlations;
        for (Eigen::Index j = 0; j < n; ++j) {
            weights.push_back(w(j));
            const double r = w(j) * std::sqrt(lambda) / (standardize ? 1.0 : fit.sd[std::size_t(j)]);
            correlations.push_back(std::clamp(r, -1.0, 1.0));
        }
        fit.variance.push_back(lambda);
        fit.share.push_back(lambda / total);
        fit.weights.push_back(std::move(weights));
        fit.correlations.push_back(std::move(correlations));
    }
    double kept = 0;
    while (fit.suggested < fit.share.size() && kept < 0.8) kept += fit.share[fit.suggested++];
    fit.suggested = std::min(std::clamp<std::size_t>(fit.suggested, 2, 10), fit.share.size());

    // 4. What the reader should know.
    if (fit.usedRows < fit.rows) {
        std::string text = percent(double(fit.rows - fit.usedRows), double(fit.rows)) +
                           " of the rows have a missing value in a chosen column; they are not used and get no scores.";
        if (!worst.empty()) text += " '" + worst + "' has the most missing values.";
        fit.warnings.push_back(text);
    }
    if (fit.usedRows < 5 * p) {
        fit.warnings.push_back("Only " + std::to_string(fit.usedRows) + " rows for " + std::to_string(p) +
                               " columns: other rows may give other components.");
    }
    if (fit.share.size() < p)
        fit.warnings.push_back("There are fewer components than columns, because some columns follow exactly from the others (or there are too few rows).");
    if (!standardize) {
        const auto [lo, hi] = std::minmax_element(fit.sd.begin(), fit.sd.end());
        if (*hi > 10 * *lo) {
            fit.warnings.push_back("'" + fit.columns[std::size_t(hi - fit.sd.begin())] +
                                   "' varies much more than other columns, so it dominates the result. Use a common scale unless all columns have "
                                   "the same unit.");
        }
    }
    return fit;
}

data::transform::PcaSpec pcaSpec(const PcaFit& fit, std::size_t components) {
    data::transform::PcaSpec s;
    s.columns = fit.columns;
    s.center = fit.mean;
    s.scale = fit.standardized ? fit.sd : std::vector<double>(fit.columns.size(), 1.0);
    s.weights.assign(fit.weights.begin(), fit.weights.begin() + std::ptrdiff_t(std::min(components, fit.weights.size())));
    return s;
}

}  // namespace eda::analytics
