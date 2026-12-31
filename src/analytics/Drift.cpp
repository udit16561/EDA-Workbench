#include "analytics/Drift.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <map>

#include "analytics/StatEngine.h"
#include "analytics/StatSql.h"
#include "data/catalog/Approx.h"

namespace eda::analytics::drift {

using data::Connection;
using data::ExecuteOptions;
using data::quoteIdentifier;
using data::quoteLiteral;
using stats::detail::fetch;

namespace {

constexpr double kLargeN = 5000;  // as the Statistics tab
constexpr double kMaxListedDistinct = 100;  // more levels: free text or identifiers, new / missing levels are not listed

// Locale-independent, round-trip literal for SQL.
std::string lit(double v) {
    char b[40];
    auto r = std::to_chars(b, b + sizeof b, v);
    return "CAST(" + std::string(b, r.ptr) + " AS DOUBLE)";
}
std::string g3(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.3g", v);
    return b;
}

// Finite values of the column as f (NULL otherwise), and the column itself as c0.
std::string finiteRel(const std::string& rel, const std::string& col) {
    const std::string x = "CAST(" + quoteIdentifier(col) + " AS DOUBLE)";
    return "(SELECT CASE WHEN isfinite(" + x + ") THEN " + x + " END AS f FROM " + rel + ")";
}
std::string both(const std::string& a, const std::string& b, const std::string& expr) {
    return "(SELECT 'a' AS src, " + expr + " FROM " + a + " UNION ALL SELECT 'b' AS src, " + expr + " FROM " + b + ")";
}

// rows, missing (NULL) of one column.
Result<std::vector<double>> missing(Connection& conn, const std::string& rel, const std::string& col, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT count(*)::DOUBLE, (count(*) - count(" + quoteIdentifier(col) + "))::DOUBLE FROM " + rel, 0, exec));
    return rows.at(0).v;
}

struct Moments {
    double n = 0, mean = kNaN, var = kNaN, median = kNaN, min = kNaN, max = kNaN;
    std::vector<double> deciles;
};
Result<Moments> moments(Connection& conn, const std::string& fr, bool withDeciles, const ExecuteOptions& exec) {
    // v1.5 L1: exact quantiles hold every value in memory DuckDB does not count; the t-digest above the limit
    EDA_ASSIGN_OR_RETURN(auto n, fetch(conn, "SELECT count(*)::DOUBLE FROM " + fr, 0, exec));
    const auto total = std::uint64_t(n.at(0).v[0]);
    std::string sql = "SELECT count(f)::DOUBLE, avg(f), var_samp(f), " + data::approx::medianSql("f", total) + ", min(f), max(f)";
    if (withDeciles)
        for (int i = 1; i < kPsiBins; ++i) sql += ", " + data::approx::quantileSql("f", double(i) / kPsiBins, total);
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, sql + " FROM " + fr, 0, exec));
    const auto& v = rows.at(0).v;
    Moments m{v[0], v[1], v[2], v[3], v[4], v[5], {}};
    for (std::size_t i = 6; i < v.size(); ++i) m.deciles.push_back(v[i]);
    return m;
}

// Count per bin of A and of B; `binExpr` maps f to 0..bins-1.
Result<std::pair<std::vector<double>, std::vector<double>>> binCounts(Connection& conn, const std::string& frA, const std::string& frB,
                                                                     const std::string& binExpr, std::size_t bins, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT src, (" + binExpr + ")::DOUBLE AS bin, count(*)::DOUBLE FROM " +
                                                    both(frA, frB, "f") + " WHERE f IS NOT NULL GROUP BY ALL",
                                          1, exec));
    std::vector<double> a(bins, 0), b(bins, 0);
    for (const auto& r : rows) {
        const auto i = std::size_t(std::clamp(r.v[0], 0.0, double(bins - 1)));
        (r.k[0] == "a" ? a : b)[i] += r.v[1];
    }
    return std::make_pair(a, b);
}

std::vector<double> shares(const std::vector<double>& counts) {
    double n = 0;
    for (double c : counts) n += c;
    std::vector<double> s(counts.size(), 0);
    if (n > 0)
        for (std::size_t i = 0; i < counts.size(); ++i) s[i] = counts[i] / n;
    return s;
}

Status numeric(Connection& conn, const std::string& relA, const std::string& relB, ColumnDrift& d, const ExecuteOptions& exec) {
    const std::string fa = finiteRel(relA, d.column), fb = finiteRel(relB, d.column);
    EDA_ASSIGN_OR_RETURN(Moments a, moments(conn, fa, true, exec));
    EDA_ASSIGN_OR_RETURN(Moments b, moments(conn, fb, false, exec));
    d.meanA = a.mean, d.meanB = b.mean, d.medianA = a.median, d.medianB = b.median;
    if (a.n < 1 || b.n < 1) {
        d.note = a.n < 1 ? "no numeric values in A" : "no numeric values in B";
        return Status::ok();
    }
    // KS: the largest gap between the two empirical distribution functions, over the distinct values.
    EDA_ASSIGN_OR_RETURN(auto ks, fetch(conn,
                                        "WITH v AS " + both(fa, fb, "f") + ", g AS (SELECT f, count(*) FILTER (WHERE src = 'a')::DOUBLE AS ca, "
                                        "count(*) FILTER (WHERE src = 'b')::DOUBLE AS cb FROM v WHERE f IS NOT NULL GROUP BY f), "
                                        "c AS (SELECT sum(ca) OVER w / " + lit(a.n) + " - sum(cb) OVER w / " + lit(b.n) +
                                            " AS d FROM g WINDOW w AS (ORDER BY f ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW)) "
                                        "SELECT coalesce(max(abs(d)), 0)::DOUBLE FROM c",
                                        0, exec));
    EDA_ASSIGN_OR_RETURN(auto t, stats::ksTwoSample(a.n, b.n, std::min(1.0, ks.at(0).v[0])));
    d.test = t.test, d.statName = t.statName, d.statistic = t.statistic, d.p = t.p;
    if (a.n >= 2 && b.n >= 2) {
        const double pooled = std::sqrt(((a.n - 1) * a.var + (b.n - 1) * b.var) / (a.n + b.n - 2));
        d.effectName = "Cohen's d";
        d.effect = pooled > 0 ? (b.mean - a.mean) / pooled : kNaN;
        d.effectSize = stats::magnitude(d.effectName, d.effect);
    }
    // PSI over the deciles of A (repeated edges merged): bin i = number of edges <= f.
    std::vector<double> edges;
    for (double e : a.deciles)
        if (std::isfinite(e) && (edges.empty() || e > edges.back())) edges.push_back(e);
    std::string bin = "CASE";
    for (std::size_t i = 0; i < edges.size(); ++i) bin += " WHEN f < " + lit(edges[i]) + " THEN " + std::to_string(i);
    bin += " ELSE " + std::to_string(edges.size()) + " END";
    if (edges.empty()) bin = "0";
    EDA_ASSIGN_OR_RETURN(auto pc, binCounts(conn, fa, fb, bin, edges.size() + 1, exec));
    d.psi = psi(shares(pc.first), shares(pc.second));
    d.psiLevel = psiLevel(d.psi);
    // Shared equal-width bins for the small overlaid histograms.
    d.histLo = std::min(a.min, b.min);
    d.histHi = std::max(a.max, b.max);
    const double w = d.histHi - d.histLo;
    const int bins = w > 0 ? kHistBins : 1;
    const std::string hb = w > 0 ? "least(" + std::to_string(bins - 1) + ", floor((f - " + lit(d.histLo) + ") / " + lit(w) + " * " +
                                       std::to_string(bins) + "))"
                                 : "0";
    EDA_ASSIGN_OR_RETURN(auto hc, binCounts(conn, fa, fb, hb, std::size_t(bins), exec));
    const auto sa = shares(hc.first), sb = shares(hc.second);
    for (int i = 0; i < bins; ++i) {
        const double lo = d.histLo + w * i / bins, hi = d.histLo + w * (i + 1) / bins;
        d.histogram.push_back({"[" + g3(lo) + ", " + g3(hi) + (i + 1 == bins ? "]" : ")"), sa[std::size_t(i)], sb[std::size_t(i)]});
    }
    return Status::ok();
}

Status category(Connection& conn, const std::string& relA, const std::string& relB, ColumnDrift& d, const ExecuteOptions& exec) {
    const std::string v = both(relA, relB, "CAST(" + quoteIdentifier(d.column) + " AS VARCHAR) AS lvl");
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn,
                                          "WITH v AS (SELECT * FROM " + v + " WHERE lvl IS NOT NULL), "
                                          "t AS (SELECT lvl FROM v GROUP BY lvl ORDER BY count(*) DESC, lvl LIMIT " + std::to_string(kMaxLevels) + ") "
                                          "SELECT CASE WHEN lvl IN (SELECT lvl FROM t) THEN lvl ELSE " + quoteLiteral(kOtherLevel) +
                                              " END AS l, count(*) FILTER (WHERE src = 'a')::DOUBLE, count(*) FILTER (WHERE src = 'b')::DOUBLE "
                                          "FROM v GROUP BY l ORDER BY l = " + quoteLiteral(kOtherLevel) + ", l",
                                          1, exec));
    std::vector<double> ca, cb;
    for (const auto& r : rows) {
        ca.push_back(r.v[0]);
        cb.push_back(r.v[1]);
    }
    const auto sa = shares(ca), sb = shares(cb);
    for (std::size_t i = 0; i < rows.size(); ++i) d.histogram.push_back({rows[i].k[0], sa[i], sb[i]});
    double na = 0, nb = 0;
    for (double c : ca) na += c;
    for (double c : cb) nb += c;
    if (na < 1 || nb < 1) {
        d.note = na < 1 ? "no values in A" : "no values in B";
        return Status::ok();
    }
    d.psi = psi(sa, sb);
    d.psiLevel = psiLevel(d.psi);
    if (rows.size() < 2) {
        d.note = "one category only";
        return Status::ok();
    }
    EDA_ASSIGN_OR_RETURN(auto t, stats::chi2Independence({ca, cb}));
    d.test = t.test, d.statName = t.statName, d.statistic = t.statistic, d.df = t.df, d.p = t.p;
    d.effectName = t.effectName, d.effect = t.effect, d.effectSize = t.effectSize;
    return Status::ok();
}

// Levels only in B (new) or only in A (missing in B), over all levels, not only the charted ones.
Status levelChanges(Connection& conn, const std::string& relA, const std::string& relB, ColumnDrift& d, const ExecuteOptions& exec) {
    const std::string v = both(relA, relB, "CAST(" + quoteIdentifier(d.column) + " AS VARCHAR) AS lvl");
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn,
                                          "WITH c AS (SELECT lvl, count(*) FILTER (WHERE src = 'a')::DOUBLE AS ca, "
                                          "count(*) FILTER (WHERE src = 'b')::DOUBLE AS cb FROM " + v + " WHERE lvl IS NOT NULL GROUP BY lvl) "
                                          "SELECT CASE WHEN ca = 0 THEN 'new' WHEN cb = 0 THEN 'gone' ELSE 'both' END AS k, lvl, ca, cb FROM c "
                                          "ORDER BY k, ca + cb DESC, lvl",
                                          2, exec));
    double na = 0, nb = 0;
    for (const auto& r : rows) {
        na += r.v[0];
        nb += r.v[1];
    }
    if (double(rows.size()) > kMaxListedDistinct) {
        if (d.note.empty()) d.note = "more than 100 different values: new and missing categories are not listed";
        return Status::ok();
    }
    for (const auto& r : rows) {
        if (r.k[0] == "new") {
            if (d.newLevels.size() < kMaxListedLevels) d.newLevels.push_back(r.k[1]);
            ++d.newLevelCount;
            d.newShareB += nb > 0 ? r.v[1] / nb : 0;
        } else if (r.k[0] == "gone") {
            if (d.goneLevels.size() < kMaxListedLevels) d.goneLevels.push_back(r.k[1]);
            ++d.goneLevelCount;
            d.goneShareA += na > 0 ? r.v[0] / na : 0;
        }
    }
    return Status::ok();
}

std::string pts(double share) {
    char b[32];
    std::snprintf(b, sizeof b, "%.1f%%", share * 100);
    return b;
}

}  // namespace

double psi(const std::vector<double>& a, const std::vector<double>& b) {
    double s = 0;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        const double x = std::max(a[i], kPsiFloor), y = std::max(b[i], kPsiFloor);
        s += (y - x) * std::log(y / x);
    }
    return s;
}

std::string psiLevel(double v) {
    if (std::isnan(v)) return {};
    return v < 0.1 ? "stable" : v < 0.25 ? "moderate" : "large";
}

Result<DriftResult> compare(Connection& conn, const std::string& relA, const std::vector<data::ColumnInfo>& colsA, const std::string& relB,
                            const std::vector<data::ColumnInfo>& colsB, const ExecuteOptions& exec) {
    DriftResult out;
    EDA_ASSIGN_OR_RETURN(auto ra, fetch(conn, "SELECT count(*)::DOUBLE FROM " + relA, 0, exec));
    EDA_ASSIGN_OR_RETURN(auto rb, fetch(conn, "SELECT count(*)::DOUBLE FROM " + relB, 0, exec));
    out.rowsA = ra.at(0).v[0];
    out.rowsB = rb.at(0).v[0];
    std::vector<std::string> order;
    std::map<std::string, std::pair<std::string, std::string>> types;
    for (const auto& c : colsA) {
        order.push_back(c.name);
        types[c.name].first = c.type;
    }
    for (const auto& c : colsB) {
        if (!types.count(c.name)) order.push_back(c.name);
        types[c.name].second = c.type;
    }
    for (const auto& name : order) {
        if (exec.token && exec.token->isCancelled()) return Status::cancelled();
        ColumnDrift d;
        d.column = name;
        d.typeA = types[name].first;
        d.typeB = types[name].second;
        d.rowsA = out.rowsA;
        d.rowsB = out.rowsB;
        if (d.typeB.empty() || d.typeA.empty()) {
            d.change = d.typeB.empty() ? "only in A" : "only in B";
            EDA_ASSIGN_OR_RETURN(auto m, missing(conn, d.typeB.empty() ? relA : relB, name, exec));
            (d.typeB.empty() ? d.missingA : d.missingB) = m[0] > 0 ? m[1] / m[0] : kNaN;
            d.kind = "other";
            d.score = 1e9;
            setVerdict(d);
            out.columns.push_back(std::move(d));
            continue;
        }
        EDA_ASSIGN_OR_RETURN(auto ma, missing(conn, relA, name, exec));
        EDA_ASSIGN_OR_RETURN(auto mb, missing(conn, relB, name, exec));
        d.missingA = ma[0] > 0 ? ma[1] / ma[0] : kNaN;
        d.missingB = mb[0] > 0 ? mb[1] / mb[0] : kNaN;
        const auto ka = stats::kindOf(d.typeA), kb = stats::kindOf(d.typeB);
        if (d.typeA != d.typeB) d.change = "type changed";
        if (ka == stats::ColumnKind::Numeric && kb == stats::ColumnKind::Numeric) {
            d.kind = "numeric";
            EDA_RETURN_IF_ERROR(numeric(conn, relA, relB, d, exec));
        } else if (ka != stats::ColumnKind::None && kb != stats::ColumnKind::None) {
            d.kind = "category";
            EDA_RETURN_IF_ERROR(category(conn, relA, relB, d, exec));
            EDA_RETURN_IF_ERROR(levelChanges(conn, relA, relB, d, exec));
        } else {
            d.kind = "other";
            d.note = "no test for this type; only the missing values are compared";
        }
        d.score = (d.change.empty() ? 0 : 1e9) + (std::isnan(d.psi) ? -1 : d.psi);
        setVerdict(d);
        out.columns.push_back(std::move(d));
    }
    std::stable_sort(out.columns.begin(), out.columns.end(), [](const ColumnDrift& x, const ColumnDrift& y) { return x.score > y.score; });
    if (out.rowsA + out.rowsB >= kLargeN)
        out.warnings.push_back("With many rows even tiny differences get p < 0.05: judge drift by the PSI and the effect size.");
    return out;
}

void setVerdict(ColumnDrift& d) {
    if (!d.change.empty()) {
        d.verdict = "changed";
        d.reason = d.change == "type changed" ? "type changed: " + d.typeA + " → " + d.typeB
                   : d.change == "only in A"  ? "only in the reference (before)"
                                              : "only in the compared data (after)";
        return;
    }
    std::vector<std::string> large, some;
    if (!std::isnan(d.psi) && d.psi >= 0.25) large.push_back("PSI " + g3(d.psi) + " (large)");
    else if (!std::isnan(d.psi) && d.psi >= 0.1) some.push_back("PSI " + g3(d.psi) + " (moderate)");
    if (!std::isnan(d.missingA) && !std::isnan(d.missingB)) {
        const double moved = std::abs(d.missingB - d.missingA);
        const std::string m = "missing values " + pts(d.missingA) + " → " + pts(d.missingB);
        if (moved >= 0.10) large.push_back(m);
        else if (moved >= 0.02) some.push_back(m);
    }
    if (d.newShareB >= 0.05) large.push_back("new categories hold " + pts(d.newShareB) + " of B");
    else if (d.newLevelCount > 0 || d.goneLevelCount > 0)
        some.push_back(g3(d.newLevelCount) + " new, " + g3(d.goneLevelCount) + " missing categor" +
                       (d.newLevelCount + d.goneLevelCount == 1 ? "y" : "ies"));
    if (d.effectSize == "medium" || d.effectSize == "large") some.push_back(d.effectName + " = " + g3(d.effect) + " (" + d.effectSize + ")");
    const auto join = [](const std::vector<std::string>& v) {
        std::string s;
        for (const auto& x : v) s += (s.empty() ? "" : "; ") + x;
        return s;
    };
    if (!large.empty()) {
        d.verdict = "drift";
        large.insert(large.end(), some.begin(), some.end());
        d.reason = join(large);
    } else if (!some.empty()) {
        d.verdict = "moderate";
        d.reason = join(some);
    } else {
        d.verdict = "stable";
        d.reason = d.kind == "other" ? "only the missing values can be compared" : "no change above the thresholds";
    }
}

Slice timeSlice(const std::string& column, const std::string& at) { return {column, true, at, {}}; }
Slice valueSlice(const std::string& column, const std::string& value) { return {column, false, {}, value}; }

std::pair<std::string, std::string> sliceRelations(const std::string& rel, const Slice& a, const Slice& b) {
    const auto where = [&](const Slice& s, bool before) {
        const std::string c = quoteIdentifier(s.column);
        if (s.time) return "CAST(" + c + " AS TIMESTAMP) " + (before ? "< " : ">= ") + "CAST(" + quoteLiteral(s.at) + " AS TIMESTAMP)";
        return "CAST(" + c + " AS VARCHAR) = " + quoteLiteral(s.value);
    };
    return {"(SELECT * FROM " + rel + " WHERE " + where(a, true) + ")", "(SELECT * FROM " + rel + " WHERE " + where(b, false) + ")"};
}

Result<std::vector<AdversarialInput>> adversarialInputs(Connection& conn, const std::string& relA, const DriftResult& drift,
                                                        const std::string& sliceColumn, const ExecuteOptions& exec) {
    std::vector<const ColumnDrift*> cand;
    for (const auto& d : drift.columns)
        if (d.change.empty() && d.column != sliceColumn && (d.kind == "numeric" || d.kind == "category") && cand.size() < kMaxModelInputs)
            cand.push_back(&d);
    std::vector<AdversarialInput> out;
    if (cand.empty()) return out;
    std::string sql = "SELECT count(*)::DOUBLE";
    for (const auto* d : cand) sql += ", count(DISTINCT " + quoteIdentifier(d->column) + ")::DOUBLE";  // exact: an estimate misses small tables
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, sql + " FROM " + relA, 0, exec));  // the reference alone: A and B may share ids
    const auto& v = rows.at(0).v;
    for (std::size_t i = 0; i < cand.size(); ++i) {
        const auto& d = *cand[i];
        const bool whole = d.kind == "category" || d.typeA.find("INT") != std::string::npos;
        if (whole && v[0] > 0 && v[i + 1] >= 0.95 * v[0]) continue;  // an identifier: it tells rows apart, not the data
        out.push_back({d.column, d.kind == "numeric"});
    }
    return out;
}

std::string adversarialCopySql(const std::string& relA, const std::string& relB, const std::vector<AdversarialInput>& inputs,
                               const std::filesystem::path& parquet) {
    std::string cols;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const std::string c = quoteIdentifier(inputs[i].column);
        cols += ", " +
                (inputs[i].number ? "CASE WHEN isfinite(TRY_CAST(" + c + " AS DOUBLE)) THEN TRY_CAST(" + c + " AS DOUBLE) END"
                                  : "CAST(" + c + " AS VARCHAR)") +
                " AS f" + std::to_string(i);
    }
    // The sample depends only on the position of a row, so it is the same every time.
    const auto side = [&](const std::string& rel, const char* y) {
        return "(SELECT '" + std::string(y) + "' AS y" + cols + " FROM (SELECT *, row_number() OVER () AS __n FROM " + rel +
               ") ORDER BY hash(__n), __n LIMIT " + std::to_string(kAdversarialRowsPerSide) + ")";
    };
    return "COPY (" + side(relA, "a") + " UNION ALL " + side(relB, "b") + ") TO " + data::sqlPath(parquet) + " (FORMAT parquet)";
}

std::string adversarialVerdict(double auc) {
    if (std::isnan(auc)) return {};
    return auc < 0.6 ? "cannot tell apart" : auc < 0.75 ? "somewhat" : auc < 0.9 ? "clearly" : "almost perfectly";
}

Result<Adversarial> summariseAdversarial(const ModelComparison& c) {
    Adversarial a;
    a.rows = c.rows;
    a.folds = int(c.folds.size());
    for (const auto& m : c.models) {
        if (m.id == "baseline") continue;
        if (m.testAuc.empty() || m.testAuc.size() != c.folds.size())
            return Status(ErrorCode::NotFound,
                          "this AI pack cannot measure how well a model tells the datasets apart: replace it with the one that belongs to this "
                          "version.");
        const double auc = mean(m.testAuc);
        if (std::isnan(a.auc) || auc > a.auc) a.auc = auc, a.model = m.id;
    }
    if (std::isnan(a.auc)) return Status(ErrorCode::Internal, "no model was compared");
    a.separating = c.aloneAuc;
    std::stable_sort(a.separating.begin(), a.separating.end(), [](const auto& x, const auto& y) { return x.second > y.second; });
    if (a.separating.size() > 5) a.separating.resize(5);
    a.verdict = adversarialVerdict(a.auc);
    return a;
}

}  // namespace eda::analytics::drift
