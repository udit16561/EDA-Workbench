#include "analytics/StatEngine.h"
#include "analytics/StatSql.h"
#include "data/catalog/Approx.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

namespace eda::analytics::stats {

using data::Connection;
using data::DataChunk;
using data::ExecuteOptions;
using data::QueryResult;
using data::quoteIdentifier;
using data::quoteLiteral;

namespace detail {

Result<std::vector<Row>> fetch(Connection& conn, const std::string& sql, std::size_t keys, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(QueryResult qr, data::execute(conn, sql, exec));
    std::vector<Row> rows;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        const std::uint64_t cols = c.columnCount();
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            Row row;
            for (std::uint64_t j = 0; j < cols; ++j) {
                duckdb_vector vec = c.vector(j);
                std::uint64_t* val = duckdb_vector_get_validity(vec);
                const bool ok = !val || duckdb_validity_row_is_valid(val, r);
                if (j < keys) {
                    auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(vec));
                    row.k.push_back(ok ? std::string(duckdb_string_t_data(&d[r]), duckdb_string_t_length(d[r])) : "");
                } else {
                    row.v.push_back(ok ? static_cast<const double*>(duckdb_vector_get_data(vec))[r] : kNaN);
                }
            }
            rows.push_back(std::move(row));
        }
    }
    return rows;
}

}  // namespace detail

using detail::fetch;
using detail::Row;

namespace {

constexpr double kLargeN = 5000;
constexpr double kAutocorrWarn = 0.3;
constexpr std::size_t kMaxLevels = 50;

Status invalid(const std::string& m) { return {ErrorCode::InvalidArgument, m}; }

// 3 significant digits; whole numbers from 1,000 to 10 million instead of exponents (1234, not 1.23e+03).
std::string g3(double v) {
    char b[32];
    const double a = std::abs(v);
    if (a >= 1000 && a < 1e7) std::snprintf(b, sizeof b, "%.0f", v);
    else std::snprintf(b, sizeof b, "%.3g", v);
    return b;
}
std::string thousands(double v) {
    std::string s = std::to_string(static_cast<long long>(v)), out;
    int n = 0;
    for (auto it = s.rbegin(); it != s.rend(); ++it) {
        if (n && n % 3 == 0 && *it != '-') out.insert(out.begin(), ',');
        out.insert(out.begin(), *it);
        ++n;
    }
    return out;
}

std::string num(const std::string& c) { return "CAST(" + quoteIdentifier(c) + " AS DOUBLE)"; }
std::string str(const std::string& c) { return "CAST(" + quoteIdentifier(c) + " AS VARCHAR)"; }
std::string finite(const std::string& c) { return "isfinite(" + num(c) + ")"; }

Result<std::vector<double>> fetchOne(Connection& conn, const std::string& sql, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, sql, 0, exec));
    if (rows.size() != 1) return Status{ErrorCode::Internal, "expected one row"};
    return rows[0].v;
}

std::string inList(const std::vector<std::string>& levels) {
    std::string s;
    for (const auto& l : levels) s += (s.empty() ? "" : ", ") + quoteLiteral(l);
    return s;
}

// The two levels a two-sample test compares: spec.levels, or the only two present.
Result<std::vector<std::string>> twoLevels(Connection& conn, const TestSpec& s, const std::string& where,
                                           const ExecuteOptions& exec) {
    if (s.group.empty()) return invalid("choose a group column");
    if (s.levels.size() == 2) return s.levels;
    if (!s.levels.empty()) return invalid("choose exactly two groups");
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT DISTINCT " + str(s.group) + " AS g FROM " + s.relation + " WHERE " +
                                                    str(s.group) + " IS NOT NULL AND " + where + " ORDER BY g LIMIT 3",
                                          1, exec));
    if (rows.size() != 2)
        return invalid("'" + s.group + "' has " + (rows.size() > 2 ? "more than two" : std::to_string(rows.size())) +
                       " groups: choose the two to compare");
    return std::vector<std::string>{rows[0].k[0], rows[1].k[0]};
}

// n, mean, var, skew of `value` per group (restricted to `levels` when given), in `levels` order.
Result<std::vector<GroupMoments>> moments(Connection& conn, const TestSpec& s, const std::vector<std::string>& levels,
                                          const ExecuteOptions& exec) {
    if (s.group.empty()) return invalid("choose a group column");
    std::string sql = "SELECT g, count(v)::DOUBLE, avg(v)::DOUBLE, var_samp(v)::DOUBLE, skewness(v)::DOUBLE FROM (SELECT " +
                      str(s.group) + " AS g, " + num(s.value) + " AS v FROM " + s.relation + " WHERE " + finite(s.value) +
                      " AND " + str(s.group) + " IS NOT NULL";
    if (!levels.empty()) sql += " AND " + str(s.group) + " IN (" + inList(levels) + ")";
    sql += ") GROUP BY g ORDER BY g LIMIT " + std::to_string(kMaxLevels + 1);
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, sql, 1, exec));
    if (rows.size() > kMaxLevels) return invalid("'" + s.group + "' has more than 50 groups");
    std::vector<GroupMoments> g;
    for (const auto& r : rows) g.push_back({r.k[0], r.v[0], r.v[1], std::isnan(r.v[2]) ? 0.0 : r.v[2], r.v[3]});
    if (!levels.empty()) {
        std::vector<GroupMoments> ordered;
        for (const auto& l : levels)
            for (const auto& x : g)
                if (x.level == l) ordered.push_back(x);
        if (ordered.size() != levels.size()) return invalid("a chosen group has no values");
        g = ordered;
    }
    return g;
}

// Mid-rank sums per group of the pooled sample (mean field = rank sum), plus Σ(t³ − t) over ties.
Result<std::pair<std::vector<GroupMoments>, double>> rankSums(Connection& conn, const TestSpec& s,
                                                              const std::vector<std::string>& levels,
                                                              const ExecuteOptions& exec) {
    std::string v = "SELECT " + str(s.group) + " AS g, " + num(s.value) + " AS x FROM " + s.relation + " WHERE " +
                    finite(s.value) + " AND " + str(s.group) + " IS NOT NULL";
    if (!levels.empty()) v += " AND " + str(s.group) + " IN (" + inList(levels) + ")";
    const std::string with = "WITH v AS (" + v + "), t AS (SELECT x, count(*)::DOUBLE AS c FROM v GROUP BY x), "
                             "r AS (SELECT x, c, sum(c) OVER (ORDER BY x ROWS UNBOUNDED PRECEDING) - (c - 1) / 2 AS mr FROM t) ";
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, with + "SELECT v.g, count(*)::DOUBLE, sum(r.mr)::DOUBLE FROM v JOIN r USING (x) "
                                                       "GROUP BY v.g ORDER BY v.g LIMIT " + std::to_string(kMaxLevels + 1),
                                          1, exec));
    if (rows.size() > kMaxLevels) return invalid("'" + s.group + "' has more than 50 groups");
    EDA_ASSIGN_OR_RETURN(auto ties, fetchOne(conn, with + "SELECT coalesce(sum(c * c * c - c), 0)::DOUBLE FROM t", exec));
    std::vector<GroupMoments> g;
    for (const auto& r : rows) g.push_back({r.k[0], r.v[0], r.v[1], 0});
    if (!levels.empty()) {
        std::vector<GroupMoments> ordered;
        for (const auto& l : levels)
            for (const auto& x : g)
                if (x.level == l) ordered.push_back(x);
        if (ordered.size() != levels.size()) return invalid("a chosen group has no values");
        g = ordered;
    }
    return std::pair{g, ties[0]};
}

std::string pairWhere(const TestSpec& s) { return finite(s.value) + " AND " + finite(s.value2); }

Result<TestResult> correlationTest(Connection& conn, const TestSpec& s, bool spearman, const ExecuteOptions& exec) {
    if (s.value2.empty()) return invalid("choose a second numeric column");
    const std::string v = "SELECT " + num(s.value) + " AS x, " + num(s.value2) + " AS y FROM " + s.relation + " WHERE " + pairWhere(s);
    std::string sql;
    if (spearman)
        sql = "WITH v AS (" + v + ") SELECT count(*)::DOUBLE, corr(rx, ry)::DOUBLE FROM (SELECT "
              "rank() OVER (ORDER BY x) + (count(*) OVER (PARTITION BY x) - 1) / 2 AS rx, "
              "rank() OVER (ORDER BY y) + (count(*) OVER (PARTITION BY y) - 1) / 2 AS ry FROM v)";
    else
        sql = "SELECT count(*)::DOUBLE, corr(x, y)::DOUBLE FROM (" + v + ")";
    EDA_ASSIGN_OR_RETURN(auto r, fetchOne(conn, sql, exec));
    return correlation(r[0], r[1], spearman);
}

Result<TestResult> normalityTest(Connection& conn, const TestSpec& s, const ExecuteOptions& exec) {
    const std::string v = "SELECT " + num(s.value) + " AS x FROM " + s.relation + " WHERE " + finite(s.value);
    EDA_ASSIGN_OR_RETURN(auto m, fetchOne(conn, "WITH v AS (" + v + "), m AS (SELECT avg(x) AS mu FROM v) SELECT count(*)::DOUBLE, "
                                                "avg((x - mu) ^ 2)::DOUBLE, avg((x - mu) ^ 3)::DOUBLE, avg((x - mu) ^ 4)::DOUBLE FROM v, m",
                                          exec));
    EDA_ASSIGN_OR_RETURN(TestResult r, dagostinoK2(m[0], m[1], m[2], m[3]));
    // Q-Q: up to 100 sample quantiles against standard normal quantiles
    const int k = static_cast<int>(std::min(100.0, m[0]));
    std::string probs;
    for (int i = 0; i < k; ++i) {
        const double p = (i + 0.5) / k;
        probs += (i ? ", " : "") + std::to_string(p);
        r.qqTheoretical.push_back(normalQuantile(p));
    }
    // v1.5 L1: above data::approx::kExactQuantileRows the t-digest (bounded memory; a Q-Q plot needs no more)
    const std::string qf = data::approx::exactQuantiles(std::uint64_t(m[0])) ? "quantile_cont(x, [" : "approx_quantile(x, [";
    EDA_ASSIGN_OR_RETURN(auto q, fetch(conn, "SELECT unnest(q)::DOUBLE FROM (SELECT " + qf + probs + "]) AS q FROM (" + v + "))", 0, exec));
    for (const auto& row : q) r.qqSample.push_back(row.v[0]);
    if (r.qqSample.size() != r.qqTheoretical.size()) return Status{ErrorCode::Internal, "Q-Q quantiles missing"};
    return r;
}

Result<TestResult> dispatch(Connection& conn, const TestSpec& s, const ExecuteOptions& exec) {
    const std::string& t = s.test;
    if (isNumericTest(t) && s.value.empty()) return invalid("choose a numeric column");
    if (t == "welch_t") {
        EDA_ASSIGN_OR_RETURN(auto lv, twoLevels(conn, s, finite(s.value), exec));
        EDA_ASSIGN_OR_RETURN(auto g, moments(conn, s, lv, exec));
        return welchT(g[0], g[1]);
    }
    if (t == "mann_whitney") {
        EDA_ASSIGN_OR_RETURN(auto lv, twoLevels(conn, s, finite(s.value), exec));
        EDA_ASSIGN_OR_RETURN(auto rs, rankSums(conn, s, lv, exec));
        EDA_ASSIGN_OR_RETURN(TestResult r, mannWhitney(rs.first[0].n, rs.first[1].n, rs.first[0].mean, rs.second));
        r.groups = rs.first;  // n only
        return r;
    }
    if (t == "anova" || t == "welch_anova" || t == "tukey_hsd") {
        EDA_ASSIGN_OR_RETURN(auto g, moments(conn, s, s.levels, exec));
        return t == "anova" ? oneWayAnova(g) : t == "welch_anova" ? welchAnova(g) : tukeyHsd(g);
    }
    if (t == "kruskal") {
        EDA_ASSIGN_OR_RETURN(auto rs, rankSums(conn, s, s.levels, exec));
        EDA_ASSIGN_OR_RETURN(TestResult r, kruskal(rs.first, rs.second));
        r.groups = rs.first;
        return r;
    }
    if (t == "paired_t") {
        if (s.value2.empty()) return invalid("choose the second measurement column");
        EDA_ASSIGN_OR_RETURN(auto m, fetchOne(conn, "SELECT count(*)::DOUBLE, avg(d)::DOUBLE, var_samp(d)::DOUBLE, skewness(d)::DOUBLE FROM (SELECT " +
                                                        num(s.value) + " - " + num(s.value2) + " AS d FROM " + s.relation + " WHERE " + pairWhere(s) + ")",
                                              exec));
        EDA_ASSIGN_OR_RETURN(TestResult r, pairedT(m[0], m[1], m[2]));
        r.groups = {{"differences", m[0], m[1], m[2], m[3]}};
        return r;
    }
    if (t == "pearson" || t == "spearman") return correlationTest(conn, s, t == "spearman", exec);
    if (t == "normality") return normalityTest(conn, s, exec);
    if (t == "z_mean") {
        EDA_ASSIGN_OR_RETURN(auto m, fetchOne(conn, "SELECT count(*)::DOUBLE, avg(" + num(s.value) + ")::DOUBLE, skewness(" + num(s.value) +
                                                        ")::DOUBLE FROM " + s.relation + " WHERE " + finite(s.value),
                                              exec));
        EDA_ASSIGN_OR_RETURN(TestResult r, zMean(m[0], m[1], s.sigma, s.mu0));
        r.groups = {{s.value, m[0], m[1], s.sigma * s.sigma, m[2]}};
        return r;
    }
    // categorical tests
    if (s.outcome.empty()) return invalid("choose a category column");
    const std::string notNull = str(s.outcome) + " IS NOT NULL";
    if (t == "chi2_gof" || t == "z_prop_1") {
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT " + str(s.outcome) + " AS o, count(*)::DOUBLE FROM " + s.relation + " WHERE " +
                                                        notNull + " GROUP BY o ORDER BY o LIMIT " + std::to_string(kMaxLevels + 1),
                                              1, exec));
        if (rows.size() > kMaxLevels) return invalid("'" + s.outcome + "' has more than 50 categories");
        if (t == "chi2_gof") {
            std::vector<double> obs;
            for (const auto& r : rows) obs.push_back(r.v[0]);
            EDA_ASSIGN_OR_RETURN(TestResult r, chi2Gof(obs));
            for (const auto& row : rows) r.groups.push_back({row.k[0], row.v[0], 0, 0});
            return r;
        }
        if (s.success.empty()) return invalid("choose the category that counts as a success");
        double x = 0, n = 0;
        for (const auto& r : rows) {
            n += r.v[0];
            if (r.k[0] == s.success) x = r.v[0];
        }
        return zProportion1(x, n, s.p0);
    }
    if (t == "z_prop_2") {
        if (s.success.empty()) return invalid("choose the category that counts as a success");
        EDA_ASSIGN_OR_RETURN(auto lv, twoLevels(conn, s, notNull, exec));
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT " + str(s.group) + " AS g, count(*)::DOUBLE, count(*) FILTER (WHERE " + str(s.outcome) +
                                                        " = " + quoteLiteral(s.success) + ")::DOUBLE FROM " + s.relation + " WHERE " + notNull +
                                                        " AND " + str(s.group) + " IN (" + inList(lv) + ") GROUP BY g",
                                              1, exec));
        std::map<std::string, std::pair<double, double>> by;
        for (const auto& r : rows) by[r.k[0]] = {r.v[1], r.v[0]};
        const auto a = by[lv[0]], b = by[lv[1]];
        EDA_ASSIGN_OR_RETURN(TestResult r, zProportion2(a.first, a.second, b.first, b.second));
        r.groups = {{lv[0], a.second, a.first / a.second, 0}, {lv[1], b.second, b.first / b.second, 0}};
        return r;
    }
    if (t == "chi2_independence") {
        if (s.group.empty()) return invalid("choose a second category column");
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT " + str(s.group) + " AS a, " + str(s.outcome) + " AS b, count(*)::DOUBLE FROM " +
                                                        s.relation + " WHERE " + notNull + " AND " + str(s.group) + " IS NOT NULL GROUP BY a, b",
                                              2, exec));
        std::map<std::string, std::size_t> ra, cb;
        for (const auto& r : rows) {
            ra.emplace(r.k[0], 0);
            cb.emplace(r.k[1], 0);
        }
        if (ra.size() > kMaxLevels || cb.size() > kMaxLevels) return invalid("a column has more than 50 categories");
        std::size_t i = 0;
        for (auto& [k, v] : ra) v = i++;
        i = 0;
        for (auto& [k, v] : cb) v = i++;
        std::vector<std::vector<double>> table(ra.size(), std::vector<double>(cb.size(), 0));
        for (const auto& r : rows) table[ra[r.k[0]]][cb[r.k[1]]] = r.v[0];
        return chi2Independence(table);
    }
    return invalid("unknown test '" + t + "'");
}

// "(SELECT entity, group, bucket, avg(value) AS value ... GROUP BY ALL)"
Result<std::string> meansRelation(const TestSpec& s) {
    if (s.means != "hour" && s.means != "day") return invalid("means must be 'hour' or 'day'");
    if (s.timeColumn.empty()) return invalid("needs a time column to build hourly or daily means");
    if (!isNumericTest(s.test)) return invalid("means per entity apply to tests on numeric columns");
    std::vector<std::string> keys;
    for (const auto& k : {s.entityColumn, s.group})
        if (!k.empty() && std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
    std::string sel = "SELECT ";
    for (const auto& k : keys) sel += quoteIdentifier(k) + ", ";
    sel += "date_trunc(" + quoteLiteral(s.means) + ", " + quoteIdentifier(s.timeColumn) + ") AS " + quoteIdentifier(s.timeColumn);
    for (const auto& v : {s.value, s.value2})
        if (!v.empty()) sel += ", avg(" + num(v) + ") FILTER (WHERE " + finite(v) + ") AS " + quoteIdentifier(v);
    return "(" + sel + " FROM " + s.relation + " GROUP BY ALL)";
}

std::string level(const TestResult& r, std::size_t i) { return i < r.groups.size() ? r.groups[i].level : "?"; }

std::string describeSentence(const TestSpec& s, const TestResult& r) {
    const bool sig = r.p < kAlpha;
    const std::string p = " (" + formatP(r.p) + ")";
    const std::string eff = r.effectName.empty() || std::isnan(r.effect) ? "" : "; the effect is " + r.effectSize + " (" + r.effectName + " = " + g3(r.effect) + ")";
    const std::string& t = r.test;
    if (t == "welch_t" || t == "z_mean" || t == "paired_t") {
        if (t == "paired_t")
            return sig ? s.value + " is on average " + g3(std::abs(r.groups[0].mean)) + (r.groups[0].mean > 0 ? " higher" : " lower") + " than " + s.value2 + p + eff + "."
                       : "No clear difference between " + s.value + " and " + s.value2 + p + ".";
        if (t == "z_mean")
            return sig ? "Mean " + s.value + " (" + g3(r.groups[0].mean) + ") differs from " + g3(s.mu0) + p + eff + "."
                       : "Mean " + s.value + " (" + g3(r.groups[0].mean) + ") is consistent with " + g3(s.mu0) + p + ".";
        const auto& a = r.groups[0];
        const auto& b = r.groups[1];
        return sig ? "Mean " + s.value + " is " + (a.mean > b.mean ? "higher" : "lower") + " in " + a.level + " (" + g3(a.mean) + ") than in " + b.level + " (" + g3(b.mean) + ")" + p + eff + "."
                   : "No clear difference in mean " + s.value + " between " + a.level + " (" + g3(a.mean) + ") and " + b.level + " (" + g3(b.mean) + ")" + p + ".";
    }
    if (t == "mann_whitney")
        return sig ? s.value + " tends to be " + (r.effect > 0 ? "higher" : "lower") + " in " + level(r, 0) + " than in " + level(r, 1) + p + eff + "."
                   : "No clear difference in " + s.value + " between " + level(r, 0) + " and " + level(r, 1) + p + ".";
    if (t == "anova" || t == "welch_anova" || t == "kruskal") {
        const std::string what = t == "kruskal" ? s.value : "mean " + s.value;
        const std::string k = std::to_string(r.groups.size());
        return sig ? "At least one of the " + k + " groups of " + s.group + " differs in " + what + p + eff + "."
                   : "No clear difference in " + what + " between the " + k + " groups of " + s.group + p + ".";
    }
    if (t == "tukey_hsd") {
        int m = 0;
        const PairRow* best = nullptr;
        for (const auto& pr : r.pairs) {
            if (pr.p < kAlpha) ++m;
            if (!best || pr.p < best->p) best = &pr;
        }
        std::string out = std::to_string(m) + " of " + std::to_string(r.pairs.size()) + " pairs of " + s.group + " differ in mean " + s.value + " (adjusted p < 0.05)";
        if (m && best) out += "; the clearest is " + best->a + " vs " + best->b + " (difference " + g3(best->diff) + ")";
        return out + ".";
    }
    if (t == "chi2_independence")
        return sig ? s.outcome + " depends on " + s.group + p + eff + "." : "No clear association between " + s.outcome + " and " + s.group + p + ".";
    if (t == "chi2_gof")
        return sig ? "The categories of " + s.outcome + " are not equally common" + p + eff + "."
                   : "The categories of " + s.outcome + " are consistent with equal shares" + p + ".";
    if (t == "z_prop_1") {
        const std::string share = "The share of " + s.outcome + " = " + s.success + " (95% CI " + g3(r.ciLow) + " to " + g3(r.ciHigh) + ")";
        return sig ? share + " differs from " + g3(s.p0) + p + "." : share + " is consistent with " + g3(s.p0) + p + ".";
    }
    if (t == "z_prop_2") {
        const std::string sh = "The share of " + s.outcome + " = " + s.success + " is " + g3(r.groups[0].mean) + " in " + level(r, 0) + " and " + g3(r.groups[1].mean) + " in " + level(r, 1);
        return sh + (sig ? "; the difference is unlikely to be chance" : "; the difference could be chance") + p + ".";
    }
    if (t == "pearson" || t == "spearman") {
        const std::string kind = t == "pearson" ? "linear" : "monotonic";
        return sig ? s.value + " and " + s.value2 + (r.statistic > 0 ? " rise together" : " move in opposite directions") + " (" + r.statName + " = " + g3(r.statistic) + ", " + r.effectSize + ")" + p + "."
                   : "No clear " + kind + " relation between " + s.value + " and " + s.value2 + p + ".";
    }
    if (t == "normality")
        return sig ? s.value + " does not look normally distributed" + p + "; check the Q-Q plot."
                   : "No evidence that " + s.value + " departs from a normal distribution" + p + ".";
    return {};
}

void addAssumptions(TestResult& r) {
    const std::string& t = r.test;
    if (t == "welch_t" || t == "anova" || t == "welch_anova" || t == "tukey_hsd" || t == "paired_t" || t == "z_mean") {
        bool ok = true;
        std::string bad;
        for (const auto& g : r.groups)
            if (g.n < 30 && !(std::abs(g.skew) < 1)) {
                ok = false;
                bad = g.level;
            }
        r.checks.push_back({"Roughly normal or n ≥ 30 per group", ok, ok ? "each group" : "'" + bad + "' is small and skewed: consider a rank test"});
    }
    if (t == "anova" || t == "tukey_hsd") {
        double lo = 1e300, hi = 0;
        for (const auto& g : r.groups) {
            lo = std::min(lo, g.var);
            hi = std::max(hi, g.var);
        }
        const double ratio = lo > 0 ? hi / lo : 1e300;
        r.checks.push_back({"Similar variances", ratio < 4, "largest / smallest variance = " + g3(ratio) + (ratio < 4 ? "" : ": prefer Welch's ANOVA")});
    }
    if (t == "mann_whitney" || t == "kruskal") {
        double m = 1e300;
        for (const auto& g : r.groups) m = std::min(m, g.n);
        r.checks.push_back({"At least 8 values per group", m >= 8, "smallest group " + thousands(m) + " (normal approximation)"});
    }
    if (t == "pearson") r.checks.push_back({"Linear relation", true, "check the scatter plot for curves and outliers"});
}

}  // namespace

const std::vector<std::string>& testIds() {
    static const std::vector<std::string> ids = {"welch_t", "paired_t", "mann_whitney", "anova", "welch_anova",
                                                 "kruskal", "tukey_hsd", "chi2_independence", "chi2_gof", "z_prop_1",
                                                 "z_prop_2", "z_mean", "pearson", "spearman", "normality"};
    return ids;
}

bool isNumericTest(const std::string& t) {
    return !(t == "chi2_independence" || t == "chi2_gof" || t == "z_prop_1" || t == "z_prop_2");
}

std::string formatEffect(double v) { return std::isnan(v) ? "n/a" : g3(v); }

std::string formatP(double p) {
    if (std::isnan(p)) return "p = n/a";
    if (p < 0.001) return "p < 0.001";
    char b[32];
    std::snprintf(b, sizeof b, "p = %.3f", p);
    return b;
}

Result<std::vector<std::string>> levels(Connection& conn, const std::string& relation, const std::string& column, int limit,
                                        const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT DISTINCT " + str(column) + " AS l FROM " + relation + " WHERE " + quoteIdentifier(column) +
                                                    " IS NOT NULL ORDER BY l LIMIT " + std::to_string(limit),
                                          1, exec));
    std::vector<std::string> out;
    for (const auto& r : rows) out.push_back(r.k[0]);
    return out;
}

ColumnKind kindOf(const std::string& type) {
    std::string t = type;
    std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    if (t.find('[') != std::string::npos || t.find("STRUCT") != std::string::npos || t.find("MAP") != std::string::npos ||
        t.find("TIME") != std::string::npos || t.find("DATE") != std::string::npos || t.find("INTERVAL") != std::string::npos)
        return ColumnKind::None;
    for (const char* n : {"INT", "DOUBLE", "FLOAT", "DECIMAL", "REAL", "NUMERIC"})
        if (t.find(n) != std::string::npos) return ColumnKind::Numeric;
    return ColumnKind::Category;  // VARCHAR, BOOLEAN, ENUM, UUID
}

std::vector<Advice> advise(ColumnKind value, ColumnKind other, int levels, bool paired) {
    using K = ColumnKind;
    if (value == K::Category && other == K::Numeric) std::swap(value, other);
    if (value == K::Numeric && other == K::None)
        return {{"normality", "One numeric column: check whether it is normally distributed (with a Q-Q plot)."},
                {"z_mean", "Compare its mean with a reference value, when the true standard deviation is known."}};
    if (value == K::Numeric && other == K::Numeric) {
        std::vector<Advice> a = {{"pearson", "Two numeric columns: does one rise with the other (straight-line relation)?"},
                                 {"spearman", "Same question for any monotonic relation; robust to outliers and skew."},
                                 {"paired_t", "The two columns measure the same thing on the same rows (before/after, sensor A/B)."}};
        if (paired) std::rotate(a.begin(), a.begin() + 2, a.end());
        return a;
    }
    if (value == K::Numeric && other == K::Category) {
        if (levels == 2)
            return {{"welch_t", "Two groups: compare their means; Welch's test does not assume equal variances."},
                    {"mann_whitney", "Two groups, skewed values or outliers: compares ranks instead of means."}};
        return {{"welch_anova", "Three or more groups: compare their means without assuming equal variances."},
                {"anova", "The classic one-way ANOVA, when the groups have similar variances."},
                {"kruskal", "Skewed values or outliers: compares ranks instead of means."},
                {"tukey_hsd", "Which pairs of groups differ, with p-values adjusted for many comparisons."},
                {"welch_t", "Compare two chosen groups only."},
                {"mann_whitney", "Compare the ranks of two chosen groups only."}};
    }
    if (value == K::Category && other == K::None)
        return {{"chi2_gof", "One category column: are all categories equally common?"},
                {"z_prop_1", "Is the share of one category different from a reference proportion?"}};
    if (value == K::Category && other == K::Category) {
        std::vector<Advice> a = {{"chi2_independence", "Two category columns: does one depend on the other?"}};
        a.push_back({"z_prop_2", levels == 2 ? "Compare the share of one category between the two groups."
                                             : "Compare the share of one category between two chosen groups."});
        return a;
    }
    return {};
}

std::string testTitle(const std::string& t) {
    static const std::map<std::string, std::string> titles = {
        {"welch_t", "Welch two-sample t-test"}, {"paired_t", "Paired t-test"}, {"mann_whitney", "Mann-Whitney U test"},
        {"anova", "One-way ANOVA"}, {"welch_anova", "Welch's ANOVA"}, {"kruskal", "Kruskal-Wallis H test"},
        {"tukey_hsd", "Tukey HSD (all pairs)"}, {"chi2_independence", "Chi-square test of independence"},
        {"chi2_gof", "Chi-square goodness of fit"}, {"z_prop_1", "One-sample z-test for a proportion"},
        {"z_prop_2", "Two-sample z-test for proportions"}, {"z_mean", "z-test for a mean (known sigma)"},
        {"pearson", "Pearson correlation"}, {"spearman", "Spearman rank correlation"},
        {"normality", "Normality test (D'Agostino-Pearson) + Q-Q plot"}};
    const auto it = titles.find(t);
    return it == titles.end() ? t : it->second;
}

std::vector<NextStep> nextSteps(const TestSpec& spec, const TestResult& r) {
    auto failed = [&r](const std::string& label) {
        for (const auto& c : r.checks)
            if (c.label == label && !c.ok) return true;
        return false;
    };
    const std::string& t = r.test;
    std::vector<NextStep> out;
    auto add = [&out](std::string test, std::string means, std::string reason) {
        for (const auto& s : out)
            if (s.test == test && s.means == means) return;
        if (out.size() < 3) out.push_back({std::move(test), std::move(means), std::move(reason)});
    };
    if (failed("Independent rows") && spec.means.empty())
        add(t, "hour", "Consecutive rows are related, so p is too small: repeat " + testTitle(t) + " on hourly means" +
                           (spec.entityColumn.empty() ? "" : " per " + spec.entityColumn) + ".");
    if ((t == "anova" || t == "welch_anova") && r.p < kAlpha && r.groups.size() >= 3)
        add("tukey_hsd", spec.means, "The groups differ: Tukey HSD shows which pairs differ.");
    if (failed("Roughly normal or n ≥ 30 per group")) {
        if (t == "welch_t") add("mann_whitney", spec.means, "A group is small and skewed: the Mann-Whitney U test does not assume normality.");
        if (t == "anova" || t == "welch_anova" || t == "tukey_hsd")
            add("kruskal", spec.means, "A group is small and skewed: the Kruskal-Wallis test does not assume normality.");
    }
    if (failed("Similar variances") && (t == "anova" || t == "tukey_hsd"))
        add("welch_anova", spec.means, "The variances differ: Welch's ANOVA does not assume equal variances.");
    if (t == "pearson") add("spearman", spec.means, "Spearman's rank correlation also catches monotonic curves and is robust to outliers.");
    return out;
}

Result<double> lag1Autocorrelation(Connection& conn, const std::string& relation, const std::string& value,
                                   const std::string& timeColumn, const std::string& entityColumn, const ExecuteOptions& exec) {
    if (timeColumn.empty()) return kNaN;
    const std::string part = entityColumn.empty() ? "" : "PARTITION BY " + quoteIdentifier(entityColumn) + " ";
    EDA_ASSIGN_OR_RETURN(auto r, fetchOne(conn, "SELECT corr(v, lv)::DOUBLE FROM (SELECT v, lag(v) OVER (" + part + "ORDER BY t) AS lv FROM (SELECT " +
                                                    (entityColumn.empty() ? "" : quoteIdentifier(entityColumn) + ", ") + quoteIdentifier(timeColumn) +
                                                    " AS t, " + num(value) + " AS v FROM " + relation + " WHERE " + finite(value) + "))",
                                          exec));
    return r[0];
}

Result<TestResult> runTest(Connection& conn, const TestSpec& spec, const ExecuteOptions& exec) {
    TestSpec s = spec;
    std::string note = "rows";
    if (!s.means.empty()) {
        EDA_ASSIGN_OR_RETURN(s.relation, meansRelation(spec));
        note = std::string(s.means == "hour" ? "hourly" : "daily") + " means" + (s.entityColumn.empty() ? "" : " per " + s.entityColumn);
    }
    EDA_ASSIGN_OR_RETURN(TestResult r, dispatch(conn, s, exec));
    r.dataNote = note;
    addAssumptions(r);
    if (r.n >= kLargeN && r.test != "normality")
        r.checks.push_back({"Large sample", false, thousands(r.n) + " values: even a tiny difference is 'significant'; judge by the effect size"});
    if (r.n >= kLargeN && r.test == "normality")
        r.checks.push_back({"Large sample", false, thousands(r.n) + " values: tiny departures are 'significant'; judge by the Q-Q plot"});
    if (s.means.empty() && isNumericTest(s.test) && !s.timeColumn.empty()) {
        EDA_ASSIGN_OR_RETURN(double ac, lag1Autocorrelation(conn, s.relation, s.value, s.timeColumn, s.entityColumn, exec));
        if (!std::isnan(ac))
            r.checks.push_back({"Independent rows", ac < kAutocorrWarn,
                                "lag-1 autocorrelation " + g3(ac) + (ac < kAutocorrWarn ? "" : ": consecutive rows are related, so p is too small; test on hourly or daily means")});
    }
    r.sentence = describeSentence(s, r);
    return r;
}

Result<std::vector<DescRow>> describe(Connection& conn, const std::string& relation, const std::vector<std::string>& columns,
                                      const std::string& group, const ExecuteOptions& exec) {
    std::vector<DescRow> out;
    // v1.5 L1: exact quartiles hold every value in memory DuckDB does not count; the t-digest above the limit
    EDA_ASSIGN_OR_RETURN(auto n, fetchOne(conn, "SELECT count(*)::DOUBLE FROM " + relation, exec));
    const auto total = std::uint64_t(n[0]);
    const auto quart = [&](double p) { return data::approx::quantileSql("v", p, total); };
    for (const auto& c : columns) {
        const std::string g = group.empty() ? "''" : str(group);
        const std::string sql =
            "SELECT g, count(v)::DOUBLE, (count(*) - count(v))::DOUBLE, avg(v)::DOUBLE, stddev_samp(v)::DOUBLE, min(v)::DOUBLE, "
            + quart(0.25) + ", " + quart(0.5) + ", " + quart(0.75) + ", max(v)::DOUBLE, "
            "skewness(v)::DOUBLE, kurtosis(v)::DOUBLE FROM (SELECT " + g + " AS g, CASE WHEN " + finite(c) + " THEN " + num(c) +
            " END AS v FROM " + relation + (group.empty() ? "" : " WHERE " + str(group) + " IS NOT NULL") +
            ") GROUP BY g ORDER BY g LIMIT " + std::to_string(kMaxLevels);
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, sql, 1, exec));
        for (const auto& r : rows)
            out.push_back({c, r.k[0], r.v[0], r.v[1], r.v[2], r.v[3], r.v[4], r.v[5], r.v[6], r.v[7], r.v[8], r.v[9], r.v[10]});
    }
    return out;
}

}  // namespace eda::analytics::stats
