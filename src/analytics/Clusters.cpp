#include "analytics/Clusters.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numeric>
#include <random>

#include "analytics/StatSql.h"
#include "data/catalog/Approx.h"

namespace eda::analytics {

namespace {

// 2,006 rather than 2006 in the warnings the dialogs show
std::string grouped(std::uint64_t n) {
    std::string s = std::to_string(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(std::size_t(i), ",");
    return s;
}

using data::transform::ClusterMethod;
using stats::detail::fetch;

constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kRegVariance = 1e-6;  // added to every mixture variance (scaled units), as scikit-learn's reg_covar

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "clusters: " + msg}; }

std::string num(const std::string& c) { return "CAST(" + data::quoteIdentifier(c) + " AS DOUBLE)"; }
std::string num_(double v) {  // a double as an exact SQL literal
    char b[40];
    std::snprintf(b, sizeof b, "%.17g", v);
    return std::string("CAST(") + b + " AS DOUBLE)";
}

// k-means++ starts (D² sampling), then Lloyd steps until nothing moves. An emptied cluster takes the
// row farthest from its centre.
ClusterFit kmeansOnce(const Eigen::MatrixXd& x, int k, std::mt19937_64& rng) {
    const Eigen::Index n = x.rows(), p = x.cols();
    ClusterFit f;
    f.k = k;
    f.centers.resize(k, p);
    std::uniform_int_distribution<Eigen::Index> any(0, n - 1);
    f.centers.row(0) = x.row(any(rng));
    Eigen::VectorXd d2 = (x.rowwise() - f.centers.row(0)).rowwise().squaredNorm();
    for (int c = 1; c < k; ++c) {
        const double total = d2.sum();
        Eigen::Index pick = 0;
        if (total > 0) {
            double r = std::uniform_real_distribution<double>(0, total)(rng);
            for (pick = 0; pick < n - 1; ++pick) {
                r -= d2(pick);
                if (r < 0) break;
            }
        } else {
            pick = any(rng);
        }
        f.centers.row(c) = x.row(pick);
        d2 = d2.cwiseMin((x.rowwise() - f.centers.row(c)).rowwise().squaredNorm());
    }
    f.labels.assign(std::size_t(n), -1);
    Eigen::VectorXd best(n);
    for (int iter = 0; iter < 300; ++iter) {
        bool moved = false;
        for (Eigen::Index i = 0; i < n; ++i) {
            Eigen::Index c = 0;
            best(i) = (f.centers.rowwise() - x.row(i)).rowwise().squaredNorm().minCoeff(&c);
            if (f.labels[std::size_t(i)] != int(c)) {
                f.labels[std::size_t(i)] = int(c);
                moved = true;
            }
        }
        if (!moved) break;
        Eigen::MatrixXd sum = Eigen::MatrixXd::Zero(k, p);
        std::vector<std::uint64_t> count(static_cast<std::size_t>(k), 0);
        for (Eigen::Index i = 0; i < n; ++i) {
            sum.row(f.labels[std::size_t(i)]) += x.row(i);
            ++count[std::size_t(f.labels[std::size_t(i)])];
        }
        for (int c = 0; c < k; ++c) {
            if (count[std::size_t(c)] > 0) {
                f.centers.row(c) = sum.row(c) / double(count[std::size_t(c)]);
            } else {
                Eigen::Index far = 0;
                best.maxCoeff(&far);
                f.centers.row(c) = x.row(far);
                best(far) = 0;
            }
        }
    }
    f.sizes.assign(std::size_t(k), 0);
    f.inertia = 0;
    for (Eigen::Index i = 0; i < n; ++i) {
        Eigen::Index c = 0;
        f.inertia += (f.centers.rowwise() - x.row(i)).rowwise().squaredNorm().minCoeff(&c);
        f.labels[std::size_t(i)] = int(c);
        ++f.sizes[std::size_t(c)];
    }
    return f;
}

// Per row and cluster: log(weight) + log N(x | mean, diagonal variance).
Eigen::MatrixXd logDensities(const Eigen::MatrixXd& x, const ClusterFit& f) {
    const Eigen::Index n = x.rows(), p = x.cols();
    Eigen::MatrixXd ll(n, f.k);
    for (int c = 0; c < f.k; ++c) {
        double constant = std::log(f.weights(c));
        for (Eigen::Index j = 0; j < p; ++j) constant -= 0.5 * std::log(kTwoPi * f.variances(c, j));
        const Eigen::RowVectorXd inv = f.variances.row(c).cwiseInverse();
        ll.col(c) = ((x.rowwise() - f.centers.row(c)).array().square().rowwise() * inv.array()).rowwise().sum().matrix() * -0.5;
        ll.col(c).array() += constant;
    }
    return ll;
}

}  // namespace

Result<ClusterSample> loadClusterSample(data::Connection& conn, const data::DatasetInfo& base, const ClusterSampleOptions& o,
                                        const data::ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(data::transform::validateClusterColumns(o.columns, base));
    ClusterSample s;
    s.robust = o.robust;
    std::string rows = base.relation;
    if (!o.trainColumn.empty()) {
        const bool has = std::any_of(base.columns.begin(), base.columns.end(), [&](const data::ColumnInfo& c) { return c.name == o.trainColumn; });
        if (!has) return bad("no split column '" + o.trainColumn + "'");
        rows = "(SELECT * FROM " + base.relation + " WHERE " + data::quoteIdentifier(o.trainColumn) + " = 'train')";
        s.trainOnly = true;
    }

    // 1. Per column: whether it has values that differ (a constant column says nothing).
    std::string sql = "SELECT count(*)::DOUBLE";
    for (const auto& c : o.columns) {
        // CASE, not FILTER: every FILTER buffers all inputs of the query (memory grows with the columns squared)
        const std::string usable = "CASE WHEN isfinite(" + num(c) + ") THEN " + num(c) + " END";
        sql += ", count(" + usable + ")::DOUBLE, min(" + usable + "), max(" + usable + ")";
    }
    EDA_ASSIGN_OR_RETURN(auto r1, fetch(conn, sql + " FROM " + rows, 0, exec));
    if (r1.empty()) return Status{ErrorCode::Internal, "clusters: no counts"};
    const auto& ranges = r1[0].v;
    s.rows = static_cast<std::uint64_t>(ranges[0]);
    std::string constant;
    for (std::size_t i = 0; i < o.columns.size(); ++i) {
        if (ranges[1 + 3 * i] == 0) return bad("'" + o.columns[i] + "' has no values" + (s.trainOnly ? " in the train split" : "") + "; leave it out");
        if (ranges[2 + 3 * i] == ranges[3 + 3 * i]) {
            constant += (constant.empty() ? "'" : ", '") + o.columns[i] + "'";
            continue;
        }
        s.columns.push_back(o.columns[i]);
    }
    if (!constant.empty()) s.warnings.push_back("Left out, because all their values are the same: " + constant + ".");
    if (s.columns.empty()) return bad("at least one column with different values is needed");

    // 2. The scaling, over all complete rows.
    std::string where;
    for (const auto& c : s.columns) where += (where.empty() ? " WHERE isfinite(" : " AND isfinite(") + num(c) + ")";
    sql = "SELECT count(*)::DOUBLE";
    for (const auto& c : s.columns) {
        if (o.robust)
            sql += ", " + data::approx::medianSql(num(c), base.rowCount) + ", " + data::approx::quantileSql(num(c), 0.75, base.rowCount) + " - " +
                   data::approx::quantileSql(num(c), 0.25, base.rowCount) + ", stddev_samp(" + num(c) + ")";
        else
            sql += ", avg(" + num(c) + "), stddev_samp(" + num(c) + "), stddev_samp(" + num(c) + ")";
    }
    EDA_ASSIGN_OR_RETURN(auto r2, fetch(conn, sql + " FROM " + rows + where, 0, exec));
    const auto& m = r2[0].v;
    s.usedRows = static_cast<std::uint64_t>(m[0]);
    if (s.usedRows < 3) return bad("only " + std::to_string(s.usedRows) + " rows have a value in every chosen column");
    for (std::size_t i = 0; i < s.columns.size(); ++i) {
        double scale = m[2 + 3 * i];
        if (!(scale > 0)) scale = m[3 + 3 * i];  // robust: half the rows share one value; use the standard deviation
        if (!(scale > 0) || !std::isfinite(scale) || !std::isfinite(m[1 + 3 * i]))
            return bad("'" + s.columns[i] + "' has only one value in the rows where every chosen column has one; leave it out");
        s.center.push_back(m[1 + 3 * i]);
        s.scale.push_back(scale);
    }
    if (s.usedRows < s.rows)
        s.warnings.push_back(grouped(s.rows - s.usedRows) + " of " + grouped(s.rows) +
                             " rows have a missing value in a chosen column; they get no cluster.");

    // 3. The fixed sample (sorted, so the fit does not depend on the scan order).
    std::string cols;
    for (std::size_t i = 0; i < s.columns.size(); ++i) cols += (i ? ", " : "") + num(s.columns[i]);
    std::string sample = "SELECT " + cols + " FROM " + rows + where;
    s.completeRowsSql = sample;
    if (s.usedRows > o.maxRows)
        sample = "SELECT * FROM (" + sample + ") USING SAMPLE reservoir(" + std::to_string(o.maxRows) + " ROWS) REPEATABLE (" + std::to_string(o.seed) + ")";
    EDA_ASSIGN_OR_RETURN(auto r3, fetch(conn, "SELECT * FROM (" + sample + ") ORDER BY ALL", 0, exec));
    const auto p = Eigen::Index(s.columns.size());
    s.x.resize(Eigen::Index(r3.size()), p);
    for (std::size_t i = 0; i < r3.size(); ++i)
        for (Eigen::Index j = 0; j < p; ++j) s.x(Eigen::Index(i), j) = (r3[i].v[std::size_t(j)] - s.center[std::size_t(j)]) / s.scale[std::size_t(j)];
    if (s.usedRows > o.maxRows)
        s.warnings.push_back("Fitted on a fixed sample of " + std::to_string(o.maxRows) + " of the " + std::to_string(s.usedRows) +
                             " rows; every row gets a cluster.");
    return s;
}

// Fixed order: the largest cluster first, so "1" is the biggest group.
void orderBySize(ClusterFit& f) {
    const int k = f.k;
    std::vector<int> order(static_cast<std::size_t>(k)), rank(static_cast<std::size_t>(k));
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return f.sizes[std::size_t(a)] > f.sizes[std::size_t(b)]; });
    const ClusterFit was = f;
    for (int c = 0; c < k; ++c) {
        const int from = order[std::size_t(c)];
        rank[std::size_t(from)] = c;
        f.centers.row(c) = was.centers.row(from);
        f.sizes[std::size_t(c)] = was.sizes[std::size_t(from)];
        if (f.variances.rows() == k) f.variances.row(c) = was.variances.row(from);
        if (f.weights.size() == k) f.weights(c) = was.weights(from);
    }
    for (auto& l : f.labels) l = rank[std::size_t(l)];
}

ClusterFit fitKMeans(const Eigen::MatrixXd& x, int k, std::uint64_t seed, int starts) {
    std::mt19937_64 rng(seed);
    ClusterFit best;
    for (int s = 0; s < std::max(1, starts); ++s) {
        ClusterFit f = kmeansOnce(x, k, rng);
        if (s == 0 || f.inertia < best.inertia) best = std::move(f);
    }
    orderBySize(best);
    return best;
}

Status refineKMeansOnAllRows(data::Connection& conn, const ClusterSample& sample, ClusterFit& fit, int passes,
                             const data::ExecuteOptions& exec) {
    if (fit.method != data::transform::ClusterMethod::KMeans || fit.k < 1 || sample.completeRowsSql.empty()) return Status::ok();
    if (sample.usedRows <= std::uint64_t(sample.x.rows())) return Status::ok();  // the sample is every row already
    const auto p = sample.columns.size();
    std::string z;  // scaled columns z0..z(p-1), as loadClusterSample's sample has them in this order
    for (std::size_t j = 0; j < p; ++j)
        z += (j ? ", " : "") + std::string("(\"#") + std::to_string(j + 1) + "\" - " + num_(sample.center[j]) + ") / " + num_(sample.scale[j]) + " AS z" + std::to_string(j);
    for (int pass = 0; pass < passes; ++pass) {
        std::string d;
        for (int c = 0; c < fit.k; ++c) {
            std::string sq;
            for (std::size_t j = 0; j < p; ++j)
                sq += (j ? " + " : "") + std::string("(z") + std::to_string(j) + " - " + num_(fit.centers(c, Eigen::Index(j))) + ")^2";
            d += (c ? ", " : "") + sq;
        }
        std::string sql = "SELECT cl::DOUBLE, count(*)::DOUBLE, sum(dm)";
        for (std::size_t j = 0; j < p; ++j) sql += ", avg(z" + std::to_string(j) + ")";
        sql += " FROM (SELECT *, list_min(dl) AS dm, list_position(dl, list_min(dl)) - 1 AS cl FROM (SELECT *, [" + d + "] AS dl FROM (SELECT " +
               z + " FROM (SELECT * FROM (" + sample.completeRowsSql + ") AS src(";
        for (std::size_t j = 0; j < p; ++j) sql += (j ? ", " : "") + std::string("\"#") + std::to_string(j + 1) + "\"";
        sql += "))))) GROUP BY cl ORDER BY cl";
        EDA_ASSIGN_OR_RETURN(auto rows, stats::detail::fetch(conn, sql, 0, exec));
        fit.inertia = 0;
        std::fill(fit.sizes.begin(), fit.sizes.end(), 0);
        for (const auto& r : rows) {
            const int c = int(r.v[0]);
            if (c < 0 || c >= fit.k) continue;
            fit.sizes[std::size_t(c)] = std::uint64_t(r.v[1]);
            fit.inertia += r.v[2];
            for (std::size_t j = 0; j < p; ++j) fit.centers(c, Eigen::Index(j)) = r.v[3 + j];  // an empty cluster keeps its centre
        }
    }
    for (Eigen::Index i = 0; i < sample.x.rows(); ++i) {
        Eigen::Index best = 0;
        (fit.centers.rowwise() - sample.x.row(i)).rowwise().squaredNorm().minCoeff(&best);
        fit.labels[std::size_t(i)] = int(best);
    }
    orderBySize(fit);
    return Status::ok();
}

ClusterFit fitMixture(const Eigen::MatrixXd& x, int k, std::uint64_t seed) {
    const Eigen::Index n = x.rows(), p = x.cols();
    ClusterFit f = fitKMeans(x, k, seed, 2);
    f.method = ClusterMethod::Mixture;
    f.variances = Eigen::MatrixXd::Constant(k, p, kRegVariance);
    f.weights = Eigen::VectorXd::Zero(k);
    for (Eigen::Index i = 0; i < n; ++i) {
        const int c = f.labels[std::size_t(i)];
        f.variances.row(c) += (x.row(i) - f.centers.row(c)).array().square().matrix();
        f.weights(c) += 1;
    }
    for (int c = 0; c < k; ++c) {
        const double m = std::max(f.weights(c), 1.0);
        f.variances.row(c) = (f.variances.row(c).array() / m).max(kRegVariance).matrix();
        f.weights(c) = std::max(f.weights(c), 1.0) / double(n);
    }
    f.weights /= f.weights.sum();
    double previous = -std::numeric_limits<double>::infinity();
    f.converged = false;
    for (int iter = 0; iter < 200; ++iter) {
        // E: responsibilities (log-sum-exp per row)
        Eigen::MatrixXd ll = logDensities(x, f);
        const Eigen::VectorXd top = ll.rowwise().maxCoeff();
        Eigen::MatrixXd resp = (ll.colwise() - top).array().exp().matrix();
        const Eigen::VectorXd sum = resp.rowwise().sum();
        f.logLikelihood = (top.array() + sum.array().log()).sum();
        resp = resp.array().colwise() / sum.array();
        if (std::abs(f.logLikelihood - previous) / double(n) < 1e-3) {  // scikit-learn's tol, per row
            f.converged = true;
            break;
        }
        previous = f.logLikelihood;
        // M: shares, means, variances
        const Eigen::VectorXd nk = resp.colwise().sum().transpose().array() + 10 * std::numeric_limits<double>::epsilon();
        f.weights = nk / double(n);
        f.centers = (resp.transpose() * x).array().colwise() / nk.array();
        const Eigen::MatrixXd ex2 = (resp.transpose() * x.array().square().matrix()).array().colwise() / nk.array();
        f.variances = (ex2.array() - f.centers.array().square()).max(0.0) + kRegVariance;
    }
    // Hard labels, sizes, and BIC (k means + k*p variances + k-1 shares).
    const Eigen::MatrixXd ll = logDensities(x, f);
    f.sizes.assign(std::size_t(k), 0);
    for (Eigen::Index i = 0; i < n; ++i) {
        Eigen::Index c = 0;
        ll.row(i).maxCoeff(&c);
        f.labels[std::size_t(i)] = int(c);
        ++f.sizes[std::size_t(c)];
    }
    const double params = double(k) * 2 * double(p) + double(k - 1);
    f.bic = -2 * f.logLikelihood + params * std::log(double(n));
    orderBySize(f);
    return f;
}

KDistance kDistance(const Eigen::MatrixXd& x, int k, std::uint64_t maxRows, std::uint64_t seed) {
    KDistance out;
    const auto n = std::size_t(x.rows());
    std::vector<std::size_t> idx(n);
    std::iota(idx.begin(), idx.end(), 0);
    if (n > maxRows) {
        std::mt19937_64 rng(seed);
        std::shuffle(idx.begin(), idx.end(), rng);
        idx.resize(maxRows);
    }
    const std::size_t m = idx.size();
    if (m < 2) return out;
    out.k = std::clamp(k, 1, int(m) - 1);
    Eigen::MatrixXd sub(Eigen::Index(m), x.cols());
    for (std::size_t i = 0; i < m; ++i) sub.row(Eigen::Index(i)) = x.row(Eigen::Index(idx[i]));
    out.distances.resize(m);
    std::vector<double> d(m);
    for (std::size_t i = 0; i < m; ++i) {
        const Eigen::VectorXd row = (sub.rowwise() - sub.row(Eigen::Index(i))).rowwise().squaredNorm();
        for (std::size_t j = 0; j < m; ++j) d[j] = row(Eigen::Index(j));
        // d[i] = 0 is the row itself: the k-th nearest other row is at position k
        std::nth_element(d.begin(), d.begin() + out.k, d.end());
        out.distances[i] = std::sqrt(d[std::size_t(out.k)]);
    }
    std::sort(out.distances.begin(), out.distances.end());
    const double lo = out.distances.front(), hi = out.distances.back();
    if (hi > lo) {
        double best = -1;
        for (std::size_t i = 0; i < m; ++i) {
            const double gap = double(i) / double(m - 1) - (out.distances[i] - lo) / (hi - lo);
            if (gap > best) best = gap, out.knee = i;
        }
    } else {
        out.knee = m - 1;
    }
    out.eps = out.distances[out.knee] > 0 ? out.distances[out.knee] : 1e-9;
    return out;
}

double silhouette(const Eigen::MatrixXd& x, const std::vector<int>& labels, int k, std::uint64_t maxRows, std::uint64_t seed, std::uint64_t* used) {
    const auto n = std::size_t(x.rows());
    std::vector<std::size_t> idx(n);
    std::iota(idx.begin(), idx.end(), 0);
    if (n > maxRows) {
        std::mt19937_64 rng(seed);
        std::shuffle(idx.begin(), idx.end(), rng);
        idx.resize(maxRows);
    }
    if (used) *used = idx.size();
    const std::size_t m = idx.size();
    Eigen::MatrixXd sub(Eigen::Index(m), x.cols());
    for (std::size_t i = 0; i < m; ++i) sub.row(Eigen::Index(i)) = x.row(Eigen::Index(idx[i]));
    std::vector<std::uint64_t> count(static_cast<std::size_t>(k), 0);
    for (std::size_t i = 0; i < m; ++i) ++count[std::size_t(labels[idx[i]])];
    double total = 0;
    std::vector<double> sum(static_cast<std::size_t>(k));
    for (std::size_t i = 0; i < m; ++i) {
        std::fill(sum.begin(), sum.end(), 0.0);
        const Eigen::VectorXd d = (sub.rowwise() - sub.row(Eigen::Index(i))).rowwise().norm();
        for (std::size_t j = 0; j < m; ++j) sum[std::size_t(labels[idx[j]])] += d(Eigen::Index(j));
        const int own = labels[idx[i]];
        if (count[std::size_t(own)] < 2) continue;  // a single row counts 0, as in scikit-learn
        const double a = sum[std::size_t(own)] / double(count[std::size_t(own)] - 1);
        double b = std::numeric_limits<double>::infinity();
        for (int c = 0; c < k; ++c)
            if (c != own && count[std::size_t(c)] > 0) b = std::min(b, sum[std::size_t(c)] / double(count[std::size_t(c)]));
        if (std::isfinite(b) && std::max(a, b) > 0) total += (b - a) / std::max(a, b);
    }
    return m ? total / double(m) : 0;
}

KScan scanK(const Eigen::MatrixXd& x, ClusterMethod method, std::uint64_t seed) {
    KScan out;
    const int top = int(std::min<Eigen::Index>(data::transform::kMaxClusters, x.rows() - 1));
    double bestScore = 0;
    for (int k = data::transform::kMinClusters; k <= top; ++k) {
        const ClusterFit f = method == ClusterMethod::Mixture ? fitMixture(x, k, seed) : fitKMeans(x, k, seed, 3);
        double inertia = 0;
        for (Eigen::Index i = 0; i < x.rows(); ++i) inertia += (x.row(i) - f.centers.row(f.labels[std::size_t(i)])).squaredNorm();
        const double s = silhouette(x, f.labels, k, 2000, seed, &out.silhouetteRows);
        out.k.push_back(k);
        out.inertia.push_back(inertia);
        out.silhouette.push_back(s);
        out.bic.push_back(method == ClusterMethod::Mixture ? f.bic : std::numeric_limits<double>::quiet_NaN());
        const double score = method == ClusterMethod::Mixture ? -f.bic : s;
        if (out.suggested == 0 || score > bestScore) {
            bestScore = score;
            out.suggested = k;
        }
    }
    return out;
}

data::transform::ClusterSpec clusterSpec(const ClusterSample& sample, const ClusterFit& fit) {
    data::transform::ClusterSpec s;
    s.method = fit.method;
    s.columns = sample.columns;
    s.center = sample.center;
    s.scale = sample.scale;
    for (int c = 0; c < fit.k; ++c) {
        std::vector<double> centre;
        for (Eigen::Index j = 0; j < fit.centers.cols(); ++j) centre.push_back(fit.centers(c, j));
        s.centers.push_back(std::move(centre));
        if (fit.method == ClusterMethod::Mixture) {
            std::vector<double> v;
            for (Eigen::Index j = 0; j < fit.variances.cols(); ++j) v.push_back(fit.variances(c, j));
            s.variances.push_back(std::move(v));
            s.weights.push_back(fit.weights(c));
        }
    }
    return s;
}

Result<ClusterProfile> profileClusters(data::Connection& conn, const data::DatasetInfo& clustered, const std::vector<std::string>& columns,
                                       const std::string& clusterColumn, const data::ExecuteOptions& exec) {
    if (columns.empty()) return bad("no columns to profile");
    const std::string cl = data::quoteIdentifier(clusterColumn);
    std::string aggs;
    for (const auto& c : columns) aggs += ", avg(" + num(c) + "), " + data::approx::medianSql(num(c), clustered.rowCount) + ", stddev_samp(" + num(c) + ")";
    ClusterProfile out;
    out.medianApprox = !data::approx::exactQuantiles(clustered.rowCount);
    EDA_ASSIGN_OR_RETURN(auto all, fetch(conn, "SELECT count(*)::DOUBLE, (count(*) FILTER (WHERE " + cl + " IS NULL))::DOUBLE" + aggs +
                                                   " FROM " + clustered.relation, 0, exec));
    out.rows = std::uint64_t(all[0].v[0]);
    out.unassigned = std::uint64_t(all[0].v[1]);
    // The overall numbers: over the rows that have a cluster.
    EDA_ASSIGN_OR_RETURN(auto in, fetch(conn, "SELECT count(*)::DOUBLE" + aggs + " FROM " + clustered.relation + " WHERE " + cl + " IS NOT NULL", 0, exec));
    for (std::size_t j = 0; j < columns.size(); ++j)
        out.columns.push_back({columns[j], in[0].v[1 + 3 * j], in[0].v[3 + 3 * j], in[0].v[2 + 3 * j]});
    const double assigned = in[0].v[0];
    EDA_ASSIGN_OR_RETURN(auto per, fetch(conn, "SELECT CAST(" + cl + " AS VARCHAR), count(*)::DOUBLE" + aggs + " FROM " + clustered.relation + " WHERE " + cl +
                                                   " IS NOT NULL GROUP BY 1 ORDER BY 1",
                                         1, exec));
    for (const auto& r : per) {
        ClusterProfile::Cluster c;
        c.label = r.k[0];
        c.size = std::uint64_t(r.v[0]);
        c.share = assigned > 0 ? r.v[0] / assigned : 0;
        for (std::size_t j = 0; j < columns.size(); ++j) {
            c.mean.push_back(r.v[1 + 3 * j]);
            c.median.push_back(r.v[2 + 3 * j]);
            const double sd = out.columns[j].sd;
            c.diff.push_back(sd > 0 && std::isfinite(sd) ? (c.mean.back() - out.columns[j].mean) / sd : 0.0);
        }
        std::vector<std::size_t> order(columns.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return std::abs(c.diff[a]) > std::abs(c.diff[b]); });
        for (std::size_t j : order)
            if (c.distinguishing.size() < 3 && std::abs(c.diff[j]) >= 0.2) c.distinguishing.push_back(j);
        out.clusters.push_back(std::move(c));
    }
    return out;
}

}  // namespace eda::analytics
