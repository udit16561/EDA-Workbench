#include "analytics/Audit.h"
#include "data/catalog/Approx.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <set>
#include <functional>
#include <iterator>

#include <Eigen/Dense>

#include "analytics/Drift.h"
#include "analytics/StatSql.h"
#include "core/Status.h"

namespace eda::analytics::audit {

using data::Connection;
using data::ExecuteOptions;
using data::quoteIdentifier;
using data::quoteLiteral;
using stats::detail::fetch;
using stats::detail::Row;
namespace rules = data::rules;

namespace {

constexpr const char* kSample = "\"__eda_audit_sample\"";

std::string q(const std::string& c) { return quoteIdentifier(c); }

bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
bool isNumeric(const std::string& t) {
    static const std::set<std::string> k = {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT",
                                            "UINTEGER", "UBIGINT", "FLOAT", "DOUBLE", "REAL"};
    return k.count(t) > 0 || startsWith(t, "DECIMAL");
}
bool isFloat(const std::string& t) { return t == "FLOAT" || t == "DOUBLE" || t == "REAL" || startsWith(t, "DECIMAL"); }
bool isText(const std::string& t) { return t == "VARCHAR"; }
bool isTime(const std::string& t) { return startsWith(t, "TIMESTAMP") || t == "DATE"; }
std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string fmt(double v, int digits = 3) {
    if (!std::isfinite(v)) return "–";
    char b[48];
    if (std::abs(v) >= 1000 && std::abs(v) < 1e15 && v == std::floor(v)) {
        std::snprintf(b, sizeof b, "%.0f", v);
        std::string s = b, out;
        const int start = s[0] == '-' ? 1 : 0;
        for (std::size_t i = 0; i < s.size(); ++i) {
            out += s[i];
            const std::size_t left = s.size() - 1 - i;
            if (int(i) >= start && left > 0 && left % 3 == 0) out += ',';
        }
        return out;
    }
    std::snprintf(b, sizeof b, "%.*g", digits, v);
    return b;
}
// A number for SQL text: full precision, no thousands separators.
std::string sqlNum(double v) {
    char b[48];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}
std::string pct(double share) { return fmt(100.0 * share, share < 0.01 ? 2 : 3) + " %"; }

double severityWeight(const std::string& s) { return s == "critical" ? 15 : s == "warning" ? 5 : 0; }
double rankWeight(const std::string& s) { return s == "critical" ? 100 : s == "warning" ? 10 : 1; }

std::string ruleSeverity(const std::string& s) { return s == "error" ? "critical" : s == "warning" ? "warning" : "info"; }

// Existing rule kind -> (category, check).
std::pair<std::string, std::string> ruleCategory(const std::string& kind, bool hasTarget) {
    static const std::map<std::string, std::pair<std::string, std::string>> m = {
        {"duplicate_rows", {"structure", "duplicate_rows"}},
        {"constant_column", {"structure", "constant_columns"}},
        {"missing_values", {"completeness", "missing_per_column"}},
        {"sentinel_values", {"validity", "sentinels"}},
        {"out_of_range", {"validity", "ranges"}},
        {"mixed_types", {"validity", "mixed_types"}},
        {"inconsistent_categories", {"validity", "spelling_variants"}},
        {"timestamp_gap", {"consistency", "time_gaps"}},
        {"timestamp_duplicate", {"consistency", "time_duplicates"}},
        {"dst_anomaly", {"consistency", "time_zone_dst"}},
        {"high_cardinality", {"distributions", "high_cardinality"}},
        {"extreme_skew", {"distributions", "skew"}},
        {"high_correlation", {"relationships", "suspicious_pairs"}},
        {"correlation_drift", {"relationships", "relationship_drift"}},
        {"class_imbalance", {"target_leakage", "class_imbalance"}},
        {"label_inconsistency", {"target_leakage", "label_noise"}},
        {"doubtful_labels", {"target_leakage", "label_noise"}},
        {"flatline", {"time_series", "flat_runs"}},
        {"stuck_sensor", {"time_series", "stuck_values"}},
        {"text_outliers", {"text", "unusual_texts"}},
        {"near_duplicate_texts", {"text", "duplicate_texts"}},
    };
    if (kind == "id_or_leakage") return hasTarget ? std::pair<std::string, std::string>{"target_leakage", "leakage_suspects"}
                                                  : std::pair<std::string, std::string>{"structure", "id_like_columns"};
    const auto it = m.find(kind);
    return it == m.end() ? std::pair<std::string, std::string>{"validity", kind} : it->second;
}

// Rule action -> audit action (the rule's own Apply, recorded as suggestion.apply).
Action ruleAction(const rules::Suggestion& s) {
    Action a;
    if (s.action.empty() || s.action == "none") return a;
    a.op = "suggestion.apply";
    a.params = {{"action", s.action}, {"column", s.column}, {"kind", s.kind}};
    return a;
}

struct Ctx {
    Connection& conn;
    const data::DatasetInfo& info;
    const Options& opt;
    const ExecuteOptions& exec;
    rules::Roles roles;
    std::uint64_t rows = 0;
    std::string rel;           // the dataset
    std::string sample;        // the dataset or the sample table
    std::uint64_t sampleRows = 0;
    bool sampled = false;
    std::uint64_t sampleRowCount() const { return sampled ? sampleRows : rows; }  // rows of `sample`
    std::string med(const std::string& x, double p = 0.5) const { return data::approx::quantileSql(x, p, sampleRowCount()); }
    std::int64_t now = 0;
    std::vector<Finding>* out = nullptr;
    std::vector<std::string>* notApplicable = nullptr;

    std::vector<data::ColumnInfo> cols(int max) const {
        std::vector<data::ColumnInfo> c(info.columns.begin(), info.columns.begin() + std::min<std::size_t>(info.columns.size(), std::size_t(max)));
        return c;
    }
    Evidence ev(bool useSample, const std::string& method) const {
        Evidence e;
        e.rowsTotal = rows;
        e.rowsUsed = useSample ? sampleRows : rows;
        e.sampled = useSample && sampled;
        e.seed = e.sampled ? opt.seed : 0;
        e.method = method + (e.sampled ? " (reservoir sample of " + fmt(double(sampleRows)) + " rows, seed " + std::to_string(opt.seed) + ")" : "");
        return e;
    }
    void add(Finding f) {
        if (f.evidence.sampled) f.confidence = std::min(f.confidence, 0.9);
        for (const auto& c : f.columns)
            if (!roles.target.empty() && c == roles.target) f.relevance = std::max(f.relevance, 1.5);
        f.id = f.category + "/" + f.check;
        for (const auto& c : f.columns) f.id += "/" + c;
        out->push_back(std::move(f));
    }
};

Finding make(const std::string& cat, const std::string& check, const std::string& sev, std::vector<std::string> cols, std::string title) {
    Finding f;
    f.category = cat;
    f.check = check;
    f.severity = sev;
    f.columns = std::move(cols);
    f.title = std::move(title);
    return f;
}

// ------------------------------------------------------------------ structure

Status checkShape(Ctx& c) {
    const std::uint64_t n = c.rows, m = c.info.columns.size();
    if (n == 0 || m == 0) {
        Finding f = make("structure", "shape", "critical", {}, "The dataset is empty");
        f.evidence = c.ev(false, "row and column count");
        f.evidence.numbers = {{"rows", double(n)}, {"columns", double(m)}};
        f.evidence.text = fmt(double(n)) + " rows, " + fmt(double(m)) + " columns: nothing can be checked.";
        f.affectedShare = 1;
        c.add(std::move(f));
    } else if (n < 30) {
        Finding f = make("structure", "shape", "warning", {}, "Very few rows");
        f.evidence = c.ev(false, "row count");
        f.evidence.numbers = {{"rows", double(n)}, {"columns", double(m)}};
        f.evidence.text = "Only " + fmt(double(n)) + " rows: tests and models have little to learn from, and every result is uncertain.";
        f.affectedShare = 1;
        c.add(std::move(f));
    }
    return Status::ok();
}

// Text columns whose values are (almost all) numbers or dates.
Status checkInferredTypes(Ctx& c) {
    std::vector<std::string> text;
    for (const auto& col : c.cols(c.opt.maxColumns))
        if (isText(col.type)) text.push_back(col.name);
    if (text.empty()) return Status::ok();
    std::string sql = "SELECT ";
    for (std::size_t i = 0; i < text.size(); ++i) {
        const std::string v = "NULLIF(trim(" + q(text[i]) + "), '')";
        sql += (i ? ", " : "") + std::string("count(") + v + ")::DOUBLE, count(TRY_CAST(" + v + " AS DOUBLE))::DOUBLE, count(TRY_CAST(" + v +
               " AS TIMESTAMP))::DOUBLE";
    }
    sql += " FROM " + c.sample;
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql, 0, c.exec));
    if (rows.empty()) return Status::ok();
    const auto& v = rows[0].v;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const double filled = v[3 * i], num = v[3 * i + 1], ts = v[3 * i + 2];
        if (filled < 20) continue;
        const bool asNumber = num / filled >= 0.95, asTime = !asNumber && ts / filled >= 0.95;
        if (!asNumber && !asTime) continue;
        const double share = (asNumber ? num : ts) / filled;
        Finding f = make("structure", "inferred_types", "warning", {text[i]},
                         text[i] + " holds " + (asNumber ? std::string("numbers") : std::string("dates")) + " stored as text");
        f.evidence = c.ev(true, "TRY_CAST of the non-empty values to " + std::string(asNumber ? "DOUBLE" : "TIMESTAMP"));
        f.evidence.numbers = {{"values", filled}, {"convertible", asNumber ? num : ts}, {"share", share}};
        f.evidence.text = pct(share) + " of " + fmt(filled) + " values read as " + (asNumber ? "numbers" : "dates") +
                          "; as text they cannot be averaged, plotted on a scale or compared by size.";
        f.affectedShare = 1.0 / double(std::max<std::size_t>(1, c.info.columns.size()));
        f.confidence = share;
        c.add(std::move(f));
    }
    return Status::ok();
}

// Candidate keys: columns whose values are all present and all different. Key columns (id role)
// with repeated values: the same key on several rows.
Status checkKeys(Ctx& c) {
    std::vector<std::string> cand;
    for (const auto& col : c.cols(c.opt.maxColumns))
        if (!isFloat(col.type) && col.type != "BOOLEAN") cand.push_back(col.name);
    if (cand.empty() || c.rows == 0) return Status::ok();
    std::string sql = "SELECT ";
    for (std::size_t i = 0; i < cand.size(); ++i) sql += (i ? ", " : "") + std::string("count(") + q(cand[i]) + ")::DOUBLE, approx_count_distinct(" + q(cand[i]) + ")::DOUBLE";
    sql += " FROM " + c.rel;
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql, 0, c.exec));
    const auto& v = rows.at(0).v;
    const auto isId = [&](const std::string& col) { return std::find(c.roles.ids.begin(), c.roles.ids.end(), col) != c.roles.ids.end(); };
    for (std::size_t i = 0; i < cand.size(); ++i) {
        const double filled = v[2 * i], approx = v[2 * i + 1];
        double exact = -1;
        if (isId(cand[i]) && filled > 0) {  // an id column: count exactly, the approximate count can miss a few repeats
            EDA_ASSIGN_OR_RETURN(exact, data::queryDouble(c.conn, "SELECT count(DISTINCT " + q(cand[i]) + ")::DOUBLE FROM " + c.rel, c.exec));
        }
        if (filled < double(c.rows) || approx < 0.97 * filled || (exact >= 0 && exact < filled)) {
            if (!isId(cand[i]) || filled == 0) continue;
            // an id column with repeats: count exactly
            const std::string col = q(cand[i]);
            EDA_ASSIGN_OR_RETURN(auto r, fetch(c.conn, "SELECT count(*)::DOUBLE, coalesce(sum(n), 0)::DOUBLE FROM (SELECT count(*) AS n FROM " + c.rel +
                                                             " WHERE " + col + " IS NOT NULL GROUP BY " + col + " HAVING count(*) > 1)", 0, c.exec));
            const double keys = r.at(0).v[0], dupRows = r.at(0).v[1];
            if (keys == 0) continue;
            Finding f = make("structure", "duplicate_keys", "warning", {cand[i]}, "Repeated values in the key column " + cand[i]);
            f.evidence = c.ev(false, "GROUP BY the key, count > 1");
            f.evidence.numbers = {{"repeated_keys", keys}, {"rows", dupRows}};
            f.evidence.text = fmt(keys) + " key values occur on more than one row (" + fmt(dupRows) + " rows): joins on this key multiply rows.";
            f.affectedShare = dupRows / double(c.rows);
            f.predicateTemplate = col + " IN (SELECT " + col + " FROM {relation} GROUP BY " + col + " HAVING count(*) > 1)";
            f.action.op = "suggestion.apply";
            f.action.params = {{"action", "flag_rows"}, {"column", cand[i]}, {"kind", "duplicate_keys"}};
            c.add(std::move(f));
            continue;
        }
        // all present and (approximately) unique: confirm exactly
        double distinct = exact;
        if (distinct < 0) {
            EDA_ASSIGN_OR_RETURN(distinct, data::queryDouble(c.conn, "SELECT count(DISTINCT " + q(cand[i]) + ")::DOUBLE FROM " + c.rel, c.exec));
        }
        if (distinct != filled) continue;
        Finding f = make("structure", "candidate_keys", "info", {cand[i]}, cand[i] + " identifies every row");
        f.evidence = c.ev(false, "count(DISTINCT) = count(*)");
        f.evidence.numbers = {{"distinct", distinct}, {"rows", double(c.rows)}};
        f.evidence.text = "All " + fmt(double(c.rows)) + " values are present and different: a key for joins, never an input for a model.";
        f.affectedShare = 0;
        c.add(std::move(f));
    }
    return Status::ok();
}

// Columns that another column determines completely: an exact copy, or a function of it (each
// value of A always comes with the same value of B).
Status checkDerivable(Ctx& c) {
    std::vector<data::ColumnInfo> cols;
    for (const auto& col : c.cols(c.opt.maxPairColumns))
        if (!startsWith(col.type, "STRUCT") && col.type.find('[') == std::string::npos && col.type != "BLOB") cols.push_back(col);
    if (cols.size() < 2 || c.sampleRows == 0) return Status::ok();
    // distinct counts per column and per pair over the sample; v1.5 Z1: in scans of at most 12 aggregates, so
    // the distinct sets held at once stay small (one scan of all 36+ needed them all together)
    std::vector<std::string> aggs;
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    for (std::size_t i = 0; i < cols.size(); ++i) aggs.push_back("count(DISTINCT " + q(cols[i].name) + ")::DOUBLE");
    for (std::size_t i = 0; i < cols.size(); ++i)
        for (std::size_t j = i + 1; j < cols.size(); ++j) {
            pairs.push_back({i, j});
            aggs.push_back("count(DISTINCT (" + q(cols[i].name) + ", " + q(cols[j].name) + "))::DOUBLE");
            const bool comparable = (isNumeric(cols[i].type) && isNumeric(cols[j].type)) || cols[i].type == cols[j].type;
            aggs.push_back(comparable ? "count(*) FILTER (WHERE " + q(cols[i].name) + " IS DISTINCT FROM " + q(cols[j].name) + ")::DOUBLE" : "-1::DOUBLE");
        }
    std::vector<double> v;
    constexpr std::size_t kPerScan = 12;
    for (std::size_t a0 = 0; a0 < aggs.size(); a0 += kPerScan) {
        std::string sql = "SELECT ";
        for (std::size_t a = a0; a < std::min(aggs.size(), a0 + kPerScan); ++a) sql += (a > a0 ? ", " : "") + aggs[a];
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql + " FROM " + c.sample, 0, c.exec));
        v.insert(v.end(), rows.at(0).v.begin(), rows.at(0).v.end());
    }
    const std::size_t n = cols.size();
    std::set<std::string> reported;
    for (std::size_t p = 0; p < pairs.size(); ++p) {
        const auto [i, j] = pairs[p];
        const double di = v[i], dj = v[j], dij = v[n + 2 * p], differ = v[n + 2 * p + 1];
        if (di < 2 || dj < 2) continue;  // constant columns are their own check
        const std::string& a = cols[i].name;
        const std::string& b = cols[j].name;
        if (differ == 0) {
            if (reported.count(b)) continue;
            reported.insert(b);
            Finding f = make("structure", "derivable_columns", "warning", {b, a}, b + " is an exact copy of " + a);
            f.evidence = c.ev(true, "rows where the two columns differ (IS DISTINCT FROM)");
            f.evidence.numbers = {{"rows_differing", 0}};
            f.evidence.text = "The two columns are equal in every row checked: keep one (" + a + ").";
            f.affectedShare = 1.0 / double(c.info.columns.size());
            f.action.op = "suggestion.apply";
            f.action.params = {{"action", "drop_column"}, {"column", b}, {"kind", "derivable_columns"}};
            c.add(std::move(f));
            continue;
        }
        // B determined by A (A has more distinct values and every A value has one B value), or the reverse
        const auto determined = [&](const std::string& by, double dBy, const std::string& col, double dCol) {
            if (reported.count(col) || dij != dBy || dCol >= dBy || dBy > 0.5 * double(c.sampleRows)) return;
            reported.insert(col);
            Finding f = make("structure", "derivable_columns", "info", {col, by}, col + " follows from " + by);
            f.evidence = c.ev(true, "count(DISTINCT (A, B)) = count(DISTINCT A)");
            f.evidence.numbers = {{"distinct_" + by, dBy}, {"distinct_pairs", dij}, {"distinct_" + col, dCol}};
            f.evidence.text = "Each of the " + fmt(dBy) + " values of " + by + " always comes with the same value of " + col +
                              ": " + col + " adds no information beyond " + by + ".";
            f.affectedShare = 1.0 / double(c.info.columns.size());
            f.confidence = 0.8;
            c.add(std::move(f));
        };
        determined(a, di, b, dj);
        determined(b, dj, a, di);
    }
    return Status::ok();
}

// ------------------------------------------------------------------ completeness

Status checkMissingRows(Ctx& c) {
    const auto cols = c.cols(c.opt.maxColumns);
    if (cols.size() < 2 || c.rows == 0) return Status::ok();
    std::string nulls;
    for (std::size_t i = 0; i < cols.size(); ++i) nulls += (i ? " + " : "") + std::string("(") + q(cols[i].name) + " IS NULL)::INTEGER";
    const double need = std::ceil(c.opt.rowMissingShare * double(cols.size()));
    const std::string pred = "(" + nulls + ") >= " + sqlNum(need);
    EDA_ASSIGN_OR_RETURN(double n, data::queryDouble(c.conn, "SELECT count(*)::DOUBLE FROM " + c.rel + " WHERE " + pred, c.exec));
    if (n == 0) return Status::ok();
    const double share = n / double(c.rows);
    Finding f = make("completeness", "missing_rows", share >= 0.05 ? "warning" : "info", {}, "Rows that are mostly empty");
    f.evidence = c.ev(false, "per row: number of NULL columns");
    f.evidence.numbers = {{"rows", n}, {"min_missing_columns", need}, {"columns", double(cols.size())}};
    f.evidence.text = fmt(n) + " rows (" + pct(share) + ") miss at least " + fmt(need) + " of " + fmt(double(cols.size())) + " values.";
    f.affectedShare = share;
    f.predicateTemplate = pred;
    f.action.op = "suggestion.apply";
    f.action.params = {{"action", "flag_rows"}, {"column", ""}, {"kind", "missing_rows"}};
    c.add(std::move(f));
    return Status::ok();
}

// Columns with missing values (first N), with their overall share.
eda::Result<std::vector<std::pair<std::string, double>>> missingColumns(Ctx& c, int max) {
    std::vector<std::pair<std::string, double>> out;
    const auto cols = c.cols(c.opt.maxColumns);
    if (cols.empty() || c.rows == 0) return out;
    std::string sql = "SELECT ";
    for (std::size_t i = 0; i < cols.size(); ++i) sql += (i ? ", " : "") + std::string("count(CASE WHEN ") + q(cols[i].name) + " IS NULL THEN 1 END)::DOUBLE";
    sql += " FROM " + c.rel;
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql, 0, c.exec));
    for (std::size_t i = 0; i < cols.size() && int(out.size()) < max; ++i)
        if (rows.at(0).v[i] > 0) out.push_back({cols[i].name, rows[0].v[i] / double(c.rows)});
    return out;
}

// Missing share per group or per month, against the overall share of the column.
Status checkMissingBySlice(Ctx& c, const std::vector<std::pair<std::string, double>>& missing, bool byTime) {
    const std::string& key = byTime ? c.roles.time : c.roles.entity;
    if (key.empty()) {
        c.notApplicable->push_back(std::string("completeness/") + (byTime ? "missing_by_period: no timestamp role" : "missing_by_group: no group role"));
        return Status::ok();
    }
    const std::string slice = byTime ? "strftime(date_trunc('month', " + q(key) + "), '%Y-%m')" : "CAST(" + q(key) + " AS VARCHAR)";
    for (const auto& [col, overall] : missing) {
        if (col == key) continue;
        const std::string sql = "SELECT " + slice + " AS k, count(*)::DOUBLE, (count(*) FILTER (WHERE " + q(col) + " IS NULL))::DOUBLE FROM " + c.rel +
                                " WHERE " + q(key) + " IS NOT NULL GROUP BY 1 ORDER BY 1";
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql, 1, c.exec));
        if (rows.size() < 2) continue;
        std::vector<std::string> high;
        double worst = 0, worstN = 0, affected = 0;
        std::string worstKey;
        for (const auto& r : rows) {
            const double n = r.v[0], m = r.v[1], share = n > 0 ? m / n : 0;
            if (n >= 10 && share >= overall + 0.2 && share >= 3 * overall) {
                high.push_back(r.k[0]);
                affected += m;
                if (share > worst) worst = share, worstN = n, worstKey = r.k[0];
            }
        }
        if (high.empty() || high.size() == rows.size()) continue;
        const std::string what = byTime ? "months" : "groups";
        Finding f = make("completeness", byTime ? "missing_by_period" : "missing_by_group", "warning", {col, key},
                         col + " is missing mostly in some " + what);
        f.evidence = c.ev(false, std::string("missing share of ") + col + " per " + (byTime ? "month of " : "value of ") + key);
        f.evidence.numbers = {{"overall_share", overall}, {"worst_share", worst}, {"slices", double(high.size())}, {"slices_total", double(rows.size())}};
        f.evidence.text = std::to_string(high.size()) + " of " + std::to_string(rows.size()) + " " + what + " miss far more often than the " + pct(overall) +
                          " overall; the worst, " + worstKey + ", misses " + pct(worst) + " of " + fmt(worstN) + " rows. Filling these with one value would hide a pattern.";
        f.affectedShare = affected / double(c.rows);
        f.confidence = 0.9;
        c.add(std::move(f));
    }
    return Status::ok();
}

// Columns that are missing in the same rows (Jaccard of the NULL rows), on the sample.
Status checkMissingTogether(Ctx& c, const std::vector<std::pair<std::string, double>>& missing) {
    std::vector<std::string> cols;
    for (const auto& [col, share] : missing)
        if (share >= 0.001 && int(cols.size()) < c.opt.maxPairColumns) cols.push_back(col);
    if (cols.size() < 2) return Status::ok();
    std::string sql = "SELECT ";
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    for (std::size_t i = 0; i < cols.size(); ++i)
        for (std::size_t j = i + 1; j < cols.size(); ++j) {
            sql += (pairs.empty() ? "" : ", ") + std::string("count(CASE WHEN ") + q(cols[i]) + " IS NULL AND " + q(cols[j]) + " IS NULL THEN 1 END)::DOUBLE, count(CASE WHEN " +
                   q(cols[i]) + " IS NULL OR " + q(cols[j]) + " IS NULL THEN 1 END)::DOUBLE";
            pairs.push_back({i, j});
        }
    sql += " FROM " + c.sample;
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql, 0, c.exec));
    for (std::size_t p = 0; p < pairs.size(); ++p) {
        const double both = rows.at(0).v[2 * p], any = rows[0].v[2 * p + 1];
        if (any < 10 || both / any < c.opt.missingTogether) continue;
        const auto& a = cols[pairs[p].first];
        const auto& b = cols[pairs[p].second];
        Finding f = make("completeness", "missing_together", "info", {a, b}, a + " and " + b + " are missing together");
        f.evidence = c.ev(true, "Jaccard index of the rows where each is NULL");
        f.evidence.numbers = {{"both_missing", both}, {"either_missing", any}, {"jaccard", both / any}};
        f.evidence.text = "In " + pct(both / any) + " of the " + fmt(any) + " rows where one is missing, the other is too: one cause (a source, a period, a device) explains both.";
        f.affectedShare = both / double(std::max<std::uint64_t>(1, c.sampleRows));
        f.confidence = 0.85;
        c.add(std::move(f));
    }
    return Status::ok();
}

// Missingness associated with another column or the target (a hint that values are not missing at random).
Status checkMissingNotAtRandom(Ctx& c, const std::vector<std::pair<std::string, double>>& missing) {
    std::vector<std::string> cats = c.roles.categories;
    if (!c.roles.entity.empty()) cats.insert(cats.begin(), c.roles.entity);
    std::vector<std::string> nums = c.roles.values;
    if (cats.empty() && nums.empty()) return Status::ok();
    int done = 0;
    for (const auto& [col, share] : missing) {
        if (share < 0.01 || share > 0.95 || done >= 8) continue;
        ++done;
        const std::string isNull = q(col) + " IS NULL";
        double best = 0;
        std::string bestCol, bestText;
        // categories: Cramér's V of (missing, level) on the sample, levels with >= 5 rows
        for (const auto& cat : cats) {
            if (cat == col || best >= 0.5) continue;
            const std::string sql = "SELECT CAST(" + q(cat) + " AS VARCHAR), count(*)::DOUBLE, (count(*) FILTER (WHERE " + isNull + "))::DOUBLE FROM " + c.sample +
                                    " WHERE " + q(cat) + " IS NOT NULL GROUP BY 1 HAVING count(*) >= 5 ORDER BY 2 DESC LIMIT 50";
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql, 1, c.exec));
            if (rows.size() < 2) continue;
            double n = 0, m = 0;
            for (const auto& r : rows) n += r.v[0], m += r.v[1];
            if (m == 0 || m == n) continue;
            const double p = m / n;
            double chi = 0, worst = 0;
            std::string worstLevel;
            for (const auto& r : rows) {
                const double e1 = r.v[0] * p, e0 = r.v[0] * (1 - p);
                chi += (r.v[1] - e1) * (r.v[1] - e1) / e1 + ((r.v[0] - r.v[1]) - e0) * ((r.v[0] - r.v[1]) - e0) / e0;
                const double s = r.v[1] / r.v[0];
                if (s > worst) worst = s, worstLevel = r.k[0];
            }
            const double v = std::sqrt(chi / n);  // min(r-1, c-1) = 1 for a 2-row table
            if (v > best) {
                best = v;
                bestCol = cat;
                bestText = col + " is missing in " + pct(worst) + " of rows where " + cat + " = " + worstLevel + " against " + pct(p) + " overall (Cramér's V " + fmt(v, 2) + ")";
            }
        }
        // numbers: standardised difference of the mean between rows with and without the value
        for (const auto& num : nums) {
            if (num == col || best >= 0.5) continue;
            const std::string sql = "SELECT avg(" + q(num) + ") FILTER (WHERE " + isNull + "), avg(" + q(num) + ") FILTER (WHERE NOT " + isNull + "), stddev_samp(" + q(num) +
                                    "), (count(" + q(num) + ") FILTER (WHERE " + isNull + "))::DOUBLE FROM " + c.sample;
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql, 0, c.exec));
            const auto& v = rows.at(0).v;
            if (!(v[2] > 0) || v[3] < 5 || !std::isfinite(v[0]) || !std::isfinite(v[1])) continue;
            const double d = std::abs(v[0] - v[1]) / v[2];
            const double asV = std::min(1.0, d / 2);  // d of 1 ~ V of 0.5 on the same scale of "strong"
            if (asV > best) {
                best = asV;
                bestCol = num;
                bestText = "Where " + col + " is missing, the mean of " + num + " is " + fmt(v[0]) + " against " + fmt(v[1]) + " (difference " + fmt(d, 2) + " standard deviations)";
            }
        }
        if (best < 0.2) continue;
        const bool target = !c.roles.target.empty() && bestCol == c.roles.target;
        Finding f = make("completeness", "missing_not_at_random", target || best >= 0.4 ? "warning" : "info", {col, bestCol},
                         col + " is not missing at random: it depends on " + bestCol);
        f.evidence = c.ev(true, "association of the missing indicator with other columns (Cramér's V; standardised mean difference)");
        f.evidence.numbers = {{"association", best}, {"missing_share", share}};
        f.evidence.text = bestText + ". Dropping these rows or filling one value would bias results; add a missing indicator.";
        f.affectedShare = share;
        f.confidence = 0.7;
        if (target) f.relevance = 2;
        c.add(std::move(f));
    }
    return Status::ok();
}

const std::vector<std::string>& placeholderTexts() {
    static const std::vector<std::string> p = {"na", "n/a", "n.a.", "-", "--", "null", "none", "nan", "?", "missing", "unknown", "#n/a", "nil", "empty", "(blank)"};
    return p;
}

Status checkPlaceholders(Ctx& c) {
    std::string list;
    for (const auto& p : placeholderTexts()) list += (list.empty() ? "" : ", ") + quoteLiteral(p);
    for (const auto& col : c.cols(c.opt.maxColumns)) {
        if (!isText(col.type)) continue;
        const std::string v = q(col.name);
        const std::string sql = "SELECT CASE WHEN trim(" + v + ") = '' THEN '' ELSE lower(trim(" + v + ")) END AS k, count(*)::DOUBLE FROM " + c.rel + " WHERE trim(" + v +
                                ") = '' OR lower(trim(" + v + ")) IN (" + list + ") GROUP BY 1 ORDER BY 2 DESC";
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql, 1, c.exec));
        if (rows.empty()) continue;
        double n = 0;
        std::string shown;
        std::vector<std::string> values;
        for (const auto& r : rows) {
            n += r.v[0];
            shown += (shown.empty() ? "" : ", ") + (r.k[0].empty() ? std::string("empty text") : "\"" + r.k[0] + "\"") + " " + fmt(r.v[0]);
        }
        // the exact spellings, for the cleaning step
        EDA_ASSIGN_OR_RETURN(auto exact, fetch(c.conn, "SELECT DISTINCT " + v + " FROM " + c.rel + " WHERE trim(" + v + ") = '' OR lower(trim(" + v + ")) IN (" + list +
                                                           ") ORDER BY 1 LIMIT 50", 1, c.exec));
        for (const auto& r : exact) values.push_back(r.k[0]);
        Finding f = make("completeness", "placeholders", "warning", {col.name}, "Placeholder texts in " + col.name + " stand for missing values");
        f.evidence = c.ev(false, "trimmed, lower-case values compared with a list of placeholders");
        f.evidence.numbers = {{"rows", n}};
        f.evidence.text = fmt(n) + " values look like a value but mean \"missing\": " + shown + ". Counts of missing values are too low until they become missing.";
        f.affectedShare = n / double(std::max<std::uint64_t>(1, c.rows));
        f.predicateTemplate = "trim(" + v + ") = '' OR lower(trim(" + v + ")) IN (" + list + ")";
        f.action.op = "clean.column";
        f.action.params = {{"action", "sentinel"}, {"column", col.name}};
        std::string vals;
        for (const auto& s : values) vals += (vals.empty() ? "" : "\x1f") + s;
        f.action.params["values"] = vals;  // unit-separated
        c.add(std::move(f));
    }
    return Status::ok();
}

// ------------------------------------------------------------------ validity

Status checkRareCategories(Ctx& c) {
    std::vector<std::string> cats = c.roles.categories;
    if (!c.roles.entity.empty()) cats.push_back(c.roles.entity);
    for (const auto& cat : cats) {
        const std::string sql = "SELECT CAST(" + q(cat) + " AS VARCHAR), count(*)::DOUBLE FROM " + c.rel + " WHERE " + q(cat) + " IS NOT NULL GROUP BY 1";
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql, 1, c.exec));
        if (rows.size() < 3 || int(rows.size()) > c.opt.rules.manyCategories) continue;
        double total = 0;
        for (const auto& r : rows) total += r.v[0];
        std::vector<std::string> rare;
        double rareRows = 0;
        for (const auto& r : rows)
            if (r.v[0] / total < c.opt.rareCategoryShare || r.v[0] <= 2) rare.push_back(r.k[0]), rareRows += r.v[0];
        if (rare.empty() || rare.size() * 2 > rows.size()) continue;
        std::string shown;
        for (std::size_t i = 0; i < rare.size() && i < 5; ++i) shown += (i ? ", " : "") + std::string("\"") + rare[i] + "\"";
        Finding f = make("validity", "rare_categories", "info", {cat}, std::to_string(rare.size()) + " rare values in " + cat);
        f.evidence = c.ev(false, "share of each level");
        f.evidence.numbers = {{"rare_levels", double(rare.size())}, {"levels", double(rows.size())}, {"rows", rareRows}};
        f.evidence.text = shown + (rare.size() > 5 ? ", …" : "") + ": " + fmt(rareRows) + " rows in all. Typos, or too rare to learn from; group them as \"other\" or check them.";
        f.affectedShare = rareRows / total;
        std::string in;
        for (const auto& r : rare) in += (in.empty() ? "" : ", ") + quoteLiteral(r);
        f.predicateTemplate = "CAST(" + q(cat) + " AS VARCHAR) IN (" + in + ")";
        f.confidence = 0.8;
        c.add(std::move(f));
    }
    return Status::ok();
}

Status checkDates(Ctx& c) {
    for (const auto& col : c.cols(c.opt.maxColumns)) {
        const std::string v = q(col.name);
        if (isTime(col.type)) {
            const std::string pred = "CAST(" + v + " AS TIMESTAMP) > to_timestamp(" + std::to_string(c.now) + ")::TIMESTAMP";
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT count(*)::DOUBLE, CAST(max(" + v + ") AS VARCHAR) FROM " + c.rel + " WHERE " + pred, 0, c.exec));
            (void)rows;
            EDA_ASSIGN_OR_RETURN(auto r2, fetch(c.conn, "SELECT CAST(max(" + v + ") AS VARCHAR), count(*) FILTER (WHERE " + pred + ")::DOUBLE FROM " + c.rel, 1, c.exec));
            const double n = r2.at(0).v[0];
            if (n == 0) continue;
            Finding f = make("validity", "future_dates", "warning", {col.name}, "Dates in the future in " + col.name);
            f.evidence = c.ev(false, "values after the time of the audit");
            f.evidence.numbers = {{"rows", n}};
            f.evidence.text = fmt(n) + " values lie after now (latest " + r2[0].k[0] + "): a wrong year, a time zone or a placeholder date.";
            f.affectedShare = n / double(std::max<std::uint64_t>(1, c.rows));
            f.predicateTemplate = pred;
            f.action.op = "suggestion.apply";
            f.action.params = {{"action", "flag_rows"}, {"column", col.name}, {"kind", "future_dates"}};
            c.add(std::move(f));
        } else if (isText(col.type)) {
            const std::string t = "NULLIF(trim(" + v + "), '')";
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT count(" + t + ")::DOUBLE, count(TRY_CAST(" + t + " AS TIMESTAMP))::DOUBLE, count(TRY_CAST(" + t +
                                                              " AS DOUBLE))::DOUBLE FROM " + c.sample, 0, c.exec));
            const double filled = rows.at(0).v[0], ok = rows[0].v[1], num = rows[0].v[2];
            // mostly dates (at least half), but some values do not read as one
            if (filled < 20 || ok < 0.5 * filled || ok == filled || num > 0.5 * filled) continue;
            const std::string pred = t + " IS NOT NULL AND TRY_CAST(" + t + " AS TIMESTAMP) IS NULL";
            EDA_ASSIGN_OR_RETURN(auto bad, fetch(c.conn, "SELECT " + v + ", count(*)::DOUBLE FROM " + c.rel + " WHERE " + pred + " GROUP BY 1 ORDER BY 2 DESC LIMIT 3", 1, c.exec));
            EDA_ASSIGN_OR_RETURN(double n, data::queryDouble(c.conn, "SELECT count(*)::DOUBLE FROM " + c.rel + " WHERE " + pred, c.exec));
            std::string shown;
            for (const auto& r : bad) shown += (shown.empty() ? "" : ", ") + std::string("\"") + r.k[0] + "\"";
            Finding f = make("validity", "invalid_dates", "warning", {col.name}, "Values in " + col.name + " that are not dates");
            f.evidence = c.ev(false, "TRY_CAST to TIMESTAMP of a column that is mostly dates");
            f.evidence.numbers = {{"rows", n}, {"date_share", ok / filled}};
            f.evidence.text = fmt(n) + " values do not read as a date, e.g. " + shown + ", while " + pct(ok / filled) + " of the column does.";
            f.affectedShare = n / double(std::max<std::uint64_t>(1, c.rows));
            f.predicateTemplate = pred;
            f.action.op = "suggestion.apply";
            f.action.params = {{"action", "set_null_where"}, {"column", col.name}, {"kind", "invalid_dates"}};
            c.add(std::move(f));
        }
    }
    return Status::ok();
}

// Negative values in numbers that cannot be negative, recognised by the column name.
bool cannotBeNegative(const std::string& name) {
    const std::string n = lower(name);
    static const std::vector<std::string> words = {"count", "qty", "quantity", "age", "price", "amount", "duration", "length", "weight", "height", "distance",
                                                   "size", "area", "volume", "visits", "views", "clicks", "orders", "items", "units", "salary", "income", "cost"};
    for (const auto& w : words) {
        const std::size_t p = n.find(w);
        if (p == std::string::npos) continue;
        const bool startOk = p == 0 || !std::isalpha(static_cast<unsigned char>(n[p - 1]));
        const std::size_t e = p + w.size();
        const bool endOk = e == n.size() || !std::isalpha(static_cast<unsigned char>(n[e])) || n[e] == 's';
        if (startOk && endOk) return true;
    }
    return false;
}

Status checkNegatives(Ctx& c) {
    for (const auto& col : c.cols(c.opt.maxColumns)) {
        if (!isNumeric(col.type) || !cannotBeNegative(col.name)) continue;
        if (c.opt.rules.limits.count(col.name)) continue;  // the user's limits decide (ranges)
        const std::string pred = q(col.name) + " < 0";
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT count(*) FILTER (WHERE " + pred + ")::DOUBLE, min(" + q(col.name) + ")::DOUBLE FROM " + c.rel, 0, c.exec));
        const double n = rows.at(0).v[0];
        if (n == 0) continue;
        Finding f = make("validity", "negative_values", "warning", {col.name}, "Negative values in " + col.name);
        f.evidence = c.ev(false, "values below 0 in a column whose name says it cannot be negative");
        f.evidence.numbers = {{"rows", n}, {"min", rows[0].v[1]}};
        f.evidence.text = fmt(n) + " values are below 0 (lowest " + fmt(rows[0].v[1]) + "). Set a minimum in Project settings if negatives are valid here.";
        f.affectedShare = n / double(std::max<std::uint64_t>(1, c.rows));
        f.predicateTemplate = pred;
        f.confidence = 0.7;  // by name only
        f.action.op = "suggestion.apply";
        f.action.params = {{"action", "set_null_where"}, {"column", col.name}, {"kind", "negative_values"}};
        c.add(std::move(f));
    }
    return Status::ok();
}

// ------------------------------------------------------------------ consistency

// Pairs of columns whose names say start/end: the end must not come before the start.
Status checkStartEnd(Ctx& c) {
    static const std::vector<std::pair<std::string, std::string>> words = {{"start", "end"}, {"begin", "end"}, {"from", "to"}, {"start", "stop"},
                                                                         {"start", "finish"}, {"open", "close"}, {"min", "max"}, {"lower", "upper"}};
    const auto cols = c.cols(c.opt.maxColumns);
    std::set<std::string> done;
    for (const auto& a : cols)
        for (const auto& b : cols) {
            if (a.name == b.name || done.count(a.name + "|" + b.name)) continue;
            const bool comparable = (isTime(a.type) && isTime(b.type)) || (isNumeric(a.type) && isNumeric(b.type));
            if (!comparable) continue;
            const std::string la = lower(a.name), lb = lower(b.name);
            bool pair = false;
            for (const auto& [s, e] : words) {
                const std::size_t pa = la.find(s), pb = lb.find(e);
                if (pa == std::string::npos || pb == std::string::npos) continue;
                // the rest of the names is the same ("start_date" / "end_date", "price_min" / "price_max")
                std::string ra = la, rb = lb;
                ra.erase(pa, s.size());
                rb.erase(pb, e.size());
                if (ra == rb) pair = true;
            }
            if (!pair) continue;
            done.insert(a.name + "|" + b.name);
            const std::string pred = q(b.name) + " < " + q(a.name);
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT count(*) FILTER (WHERE " + pred + ")::DOUBLE, count(*) FILTER (WHERE " + q(a.name) + " IS NOT NULL AND " +
                                                              q(b.name) + " IS NOT NULL)::DOUBLE FROM " + c.rel, 0, c.exec));
            const double n = rows.at(0).v[0], both = rows[0].v[1];
            if (n == 0) continue;
            Finding f = make("consistency", "cross_field", "warning", {a.name, b.name}, b.name + " comes before " + a.name + " in some rows");
            f.evidence = c.ev(false, "rows where the end value is below the start value");
            f.evidence.numbers = {{"rows", n}, {"rows_with_both", both}};
            f.evidence.text = fmt(n) + " of " + fmt(both) + " rows with both values have " + b.name + " < " + a.name + ": swapped fields or a wrong unit.";
            f.affectedShare = n / double(std::max<std::uint64_t>(1, c.rows));
            f.predicateTemplate = pred;
            f.action.op = "suggestion.apply";
            f.action.params = {{"action", "flag_rows"}, {"column", b.name}, {"kind", "cross_field"}};
            c.add(std::move(f));
        }
    // part <= total: a column named like a total, and other numbers that are almost always at most it
    for (const auto& t : cols) {
        const std::string lt = lower(t.name);
        if (!isNumeric(t.type) || (lt.find("total") == std::string::npos && lt.find("sum") == std::string::npos)) continue;
        for (const auto& p : cols) {
            if (p.name == t.name || !isNumeric(p.type)) continue;
            const std::string pred = q(p.name) + " > " + q(t.name);
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT count(*) FILTER (WHERE " + pred + ")::DOUBLE, count(*) FILTER (WHERE " + q(p.name) + " IS NOT NULL AND " +
                                                              q(t.name) + " IS NOT NULL AND " + q(p.name) + " <> 0)::DOUBLE FROM " + c.rel, 0, c.exec));
            const double n = rows.at(0).v[0], both = rows[0].v[1];
            // a part: at most the total in at least 99 % of rows, but not in all
            if (n == 0 || both < 20 || n > 0.01 * both) continue;
            Finding f = make("consistency", "cross_field", "warning", {p.name, t.name}, p.name + " is larger than " + t.name + " in a few rows");
            f.evidence = c.ev(false, "rows where the part exceeds the total");
            f.evidence.numbers = {{"rows", n}, {"rows_with_both", both}};
            f.evidence.text = "In " + pct(1 - n / both) + " of rows " + p.name + " is at most " + t.name + ", but in " + fmt(n) + " rows it is larger.";
            f.affectedShare = n / double(std::max<std::uint64_t>(1, c.rows));
            f.predicateTemplate = pred;
            f.confidence = 0.7;
            c.add(std::move(f));
        }
    }
    return Status::ok();
}

// Rows that are not in time order within their group (file order).
Status checkTimeOrder(Ctx& c) {
    if (c.roles.time.empty()) {
        c.notApplicable->push_back("consistency/time_order: no timestamp role");
        return Status::ok();
    }
    const std::string part = c.roles.entity.empty() ? "" : "PARTITION BY " + q(c.roles.entity) + " ";
    const std::string t = q(c.roles.time);
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT count(*) FILTER (WHERE prev > " + t + ")::DOUBLE FROM (SELECT " + t + ", lag(" + t + ") OVER (" + part +
                                                      "ORDER BY \"__eda_row\") AS prev FROM (SELECT *, row_number() OVER () AS \"__eda_row\" FROM " + c.rel + "))", 0, c.exec));
    const double n = rows.at(0).v[0];
    if (n == 0) return Status::ok();
    Finding f = make("consistency", "time_order", "info", {c.roles.time}, "Rows are not in time order" + std::string(c.roles.entity.empty() ? "" : " within " + c.roles.entity));
    f.evidence = c.ev(false, "rows whose time is before the previous row's (file order" + std::string(c.roles.entity.empty() ? "" : ", per group") + ")");
    f.evidence.numbers = {{"rows", n}};
    f.evidence.text = fmt(n) + " rows step back in time. Lags, rolling windows and time splits must sort by " + c.roles.time + " first (the app does).";
    f.affectedShare = n / double(std::max<std::uint64_t>(1, c.rows));
    c.add(std::move(f));
    return Status::ok();
}

// A unit change inside a column: values in two orders of magnitude far apart (e.g. metres and millimetres).
Status checkScaleBreak(Ctx& c) {
    for (const auto& col : c.cols(c.opt.maxColumns)) {
        if (!isNumeric(col.type)) continue;
        const std::string v = q(col.name);
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT CAST(floor(log10(abs(" + v + "))) AS VARCHAR), count(*)::DOUBLE FROM " + c.sample + " WHERE " + v +
                                                          " IS NOT NULL AND " + v + " <> 0 AND isfinite(" + v + "::DOUBLE) GROUP BY 1", 1, c.exec));
        if (rows.size() < 2) continue;
        std::vector<std::pair<int, double>> dec;
        double total = 0;
        for (const auto& r : rows) dec.push_back({std::stoi(r.k[0]), r.v[0]}), total += r.v[0];
        std::sort(dec.begin(), dec.end());
        // two populated groups separated by at least two empty decades, each with >= 1 % of the values
        for (std::size_t i = 1; i < dec.size(); ++i) {
            if (dec[i].first - dec[i - 1].first < 3) continue;
            double low = 0, high = 0;
            for (const auto& [d, n] : dec) (d <= dec[i - 1].first ? low : high) += n;
            if (low < 0.01 * total || high < 0.01 * total) continue;
            const double factor = std::pow(10.0, dec[i].first - dec[i - 1].first);
            Finding f = make("consistency", "unit_mix", "warning", {col.name}, col.name + " mixes two scales (a factor of about " + fmt(factor) + ")");
            f.evidence = c.ev(true, "orders of magnitude (log10) of the non-zero values");
            f.evidence.numbers = {{"values_low", low}, {"values_high", high}, {"factor", factor}};
            f.evidence.text = fmt(low) + " values are around 10^" + std::to_string(dec[i - 1].first) + " and " + fmt(high) + " around 10^" + std::to_string(dec[i].first) +
                              ", with nothing in between: probably two units (convert with Clean a column → Convert units).";
            f.affectedShare = std::min(low, high) / total;
            f.confidence = 0.7;
            f.action.op = "clean.column";
            f.action.params = {{"action", "unit"}, {"column", col.name}};
            c.add(std::move(f));
            break;
        }
    }
    return Status::ok();
}

// ------------------------------------------------------------------ distributions

struct Moments {
    double n = 0, mean = 0, sd = 0, skew = 0, kurt = 0, zeros = 0, median = 0, mad = 0, q1 = 0, q3 = 0;
};

Status checkDistributions(Ctx& c) {
    std::vector<std::string> nums;
    for (const auto& col : c.cols(c.opt.maxColumns))
        if (isNumeric(col.type) && col.name != c.roles.time) nums.push_back(col.name);
    for (const auto& col : nums) {
        const std::string v = "CASE WHEN isfinite(" + q(col) + "::DOUBLE) THEN " + q(col) + "::DOUBLE END";
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT count(x)::DOUBLE, avg(x), stddev_samp(x), skewness(x), kurtosis(x), count(*) FILTER (WHERE x = 0)::DOUBLE, "
                                                          + c.med("x") + ", " + c.med("x", 0.25) + ", " + c.med("x", 0.75) + " FROM (SELECT " + v + " AS x FROM " + c.sample + ")", 0, c.exec));
        Moments m;
        const auto& r = rows.at(0).v;
        m.n = r[0], m.mean = r[1], m.sd = r[2], m.skew = r[3], m.kurt = r[4], m.zeros = r[5], m.median = r[6], m.q1 = r[7], m.q3 = r[8];
        if (m.n < 50 || !(m.sd > 0)) continue;
        // heavy tails (excess kurtosis)
        if (std::isfinite(m.kurt) && m.kurt > 10) {
            Finding f = make("distributions", "heavy_tails", "info", {col}, col + " has heavy tails");
            f.evidence = c.ev(true, "excess kurtosis");
            f.evidence.numbers = {{"kurtosis", m.kurt}, {"skewness", m.skew}};
            f.evidence.text = "Excess kurtosis " + fmt(m.kurt) + " (normal: 0): rare extreme values dominate the mean and the variance; prefer medians and robust scaling.";
            f.affectedShare = 0.01;
            f.confidence = 0.9;
            c.add(std::move(f));
        }
        // multimodality: Sarle's bimodality coefficient
        if (std::isfinite(m.skew) && std::isfinite(m.kurt) && m.n > 100) {
            const double n = m.n;
            const double bc = (m.skew * m.skew + 1) / (m.kurt + 3 * (n - 1) * (n - 1) / ((n - 2) * (n - 3)));
            if (bc > 0.6 && m.zeros < 0.3 * m.n) {
                Finding f = make("distributions", "multimodal", "info", {col}, col + " has more than one peak");
                f.evidence = c.ev(true, "bimodality coefficient (Sarle), > 0.555 suggests two or more groups");
                f.evidence.numbers = {{"bimodality_coefficient", bc}};
                f.evidence.text = "Bimodality coefficient " + fmt(bc, 2) + ": the values look like a mix of groups (machines, products, regimes). A histogram per group shows which.";
                f.affectedShare = 0.01;
                f.confidence = 0.6;
                c.add(std::move(f));
            }
        }
        // zero inflation
        const double zshare = m.zeros / m.n;
        if (zshare >= 0.3 && zshare < 0.98) {
            Finding f = make("distributions", "zero_inflation", "info", {col}, pct(zshare) + " of " + col + " is exactly 0");
            f.evidence = c.ev(true, "share of exact zeros");
            f.evidence.numbers = {{"zero_share", zshare}};
            f.evidence.text = "A spike at 0 next to a spread of other values: often \"no event\" or a missing value written as 0. Models may need a separate \"is zero\" input.";
            f.affectedShare = zshare;
            f.confidence = 0.8;
            c.add(std::move(f));
        }
        // outliers: robust z (MAD) and the IQR fence, per group when there is a group role
        const std::string grp = c.roles.entity.empty() || c.roles.entity == col ? "" : q(c.roles.entity);
        const std::string x = "CASE WHEN isfinite(" + q(col) + "::DOUBLE) THEN " + q(col) + "::DOUBLE END";
        const std::string g = grp.empty() ? "''" : "coalesce(CAST(" + grp + " AS VARCHAR), '')";
        // medians and quartiles per group by GROUP BY (window medians are slow on millions of rows), then the MAD
        const std::string sql = "WITH s AS (SELECT " + x + " AS x, " + g + " AS g FROM " + c.sample + "), "
                                "st AS (SELECT g, " + c.med("x") + " AS med, " + c.med("x", 0.25) + " AS lo, " + c.med("x", 0.75) + " AS hi FROM s WHERE x IS NOT NULL GROUP BY g), "
                                "d AS (SELECT s.x, st.* FROM s JOIN st USING (g) WHERE s.x IS NOT NULL), "
                                "md AS (SELECT g, " + c.med("abs(x - med)") + " AS mad FROM d GROUP BY g) "
                                "SELECT count(*)::DOUBLE, count(*) FILTER (WHERE mad > 0 AND abs(x - med) / (1.4826 * mad) > 3.5)::DOUBLE, "
                                "count(*) FILTER (WHERE x < lo - 3 * (hi - lo) OR x > hi + 3 * (hi - lo))::DOUBLE FROM d JOIN md USING (g)";
        EDA_ASSIGN_OR_RETURN(auto o, fetch(c.conn, sql, 0, c.exec));
        const double total = o.at(0).v[0], robust = o[0].v[1], iqr = o[0].v[2];
        const double share = total > 0 ? std::max(robust, iqr) / total : 0;
        if (share >= 0.005) {
            Finding f = make("distributions", "outliers", share >= 0.02 ? "warning" : "info", {col}, "Outliers in " + col + (grp.empty() ? "" : " (per " + c.roles.entity + ")"));
            f.evidence = c.ev(true, std::string("robust z (median, MAD) > 3.5 and outside Q1 − 3·IQR … Q3 + 3·IQR") + (grp.empty() ? "" : ", per group"));
            f.evidence.numbers = {{"robust_z_rows", robust}, {"iqr_rows", iqr}, {"rows", total}};
            f.evidence.text = fmt(robust) + " values (robust z > 3.5) and " + fmt(iqr) + " values (outside 3 × IQR) of " + fmt(total) + " lie far from the rest" +
                              (grp.empty() ? "" : " of their group") + ". Check them before removing: they may be the events that matter.";
            f.affectedShare = share;
            f.action.op = "clean.column";
            f.action.params = {{"action", "outlier_flag"}, {"column", col}, {"method", "iqr"}, {"k", "3"}};
            c.add(std::move(f));
        }
    }
    // rare categories as a share of the column (many small levels)
    std::vector<std::string> cats = c.roles.categories;
    for (const auto& cat : cats) {
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT count(*)::DOUBLE, count(*) FILTER (WHERE n < 0.01 * t)::DOUBLE, sum(n) FILTER (WHERE n < 0.01 * t)::DOUBLE FROM (SELECT count(*) AS n, sum(count(*)) OVER () AS t FROM " +
                                                          c.rel + " WHERE " + q(cat) + " IS NOT NULL GROUP BY " + q(cat) + ")", 0, c.exec));
        const double levels = rows.at(0).v[0], small = rows[0].v[1], smallRows = rows[0].v[2];
        if (levels < 5 || small < 3 || !std::isfinite(smallRows)) continue;
        EDA_ASSIGN_OR_RETURN(double total, data::queryDouble(c.conn, "SELECT count(" + q(cat) + ")::DOUBLE FROM " + c.rel, c.exec));
        const double share = smallRows / std::max(1.0, total);
        if (share < 0.05) continue;
        Finding f = make("distributions", "rare_category_share", "info", {cat}, pct(share) + " of " + cat + " is in rare levels");
        f.evidence = c.ev(false, "levels under 1 % of the rows");
        f.evidence.numbers = {{"rare_levels", small}, {"levels", levels}, {"share", share}};
        f.evidence.text = fmt(small) + " of " + fmt(levels) + " levels each hold under 1 % of rows, together " + pct(share) + ": group them as \"other\" before one-hot encoding.";
        f.affectedShare = share;
        f.confidence = 0.9;
        c.add(std::move(f));
    }
    return Status::ok();
}

// ------------------------------------------------------------------ relationships

// Pearson and Spearman for number pairs, Cramér's V for category pairs, the correlation ratio (eta)
// for number-category pairs; all on the sample. Stored in Result::associations.
Status checkRelationships(Ctx& c, std::vector<Association>& out) {
    std::vector<std::string> nums, cats;
    for (const auto& v : c.roles.values)
        if (int(nums.size()) < 16) nums.push_back(v);
    for (const auto& v : c.roles.categories)
        if (int(cats.size()) < 8) cats.push_back(v);
    if (!c.roles.entity.empty() && int(cats.size()) < 8) cats.push_back(c.roles.entity);
    if (!c.roles.target.empty() && std::find(nums.begin(), nums.end(), c.roles.target) == nums.end() &&
        std::find(cats.begin(), cats.end(), c.roles.target) == cats.end())
        cats.push_back(c.roles.target);
    const std::string S = c.sample;
    // number pairs: one scan for Pearson, one for Spearman (ranks)
    if (nums.size() >= 2) {
        std::string pear = "SELECT ", ranks = "SELECT ", spear = "SELECT ";
        std::vector<std::pair<std::size_t, std::size_t>> pairs;
        for (std::size_t i = 0; i < nums.size(); ++i)
            ranks += (i ? ", " : "") + std::string("rank() OVER (ORDER BY ") + q(nums[i]) + ") AS r" + std::to_string(i) + ", " + q(nums[i]) + " IS NULL AS n" +
                     std::to_string(i);
        for (std::size_t i = 0; i < nums.size(); ++i)
            for (std::size_t j = i + 1; j < nums.size(); ++j) {
                pear += (pairs.empty() ? "" : ", ") + std::string("corr(") + q(nums[i]) + "::DOUBLE, " + q(nums[j]) + "::DOUBLE)";
                spear += (pairs.empty() ? "" : ", ") + std::string("corr(CASE WHEN NOT n") + std::to_string(i) + " AND NOT n" + std::to_string(j) + " THEN r" + std::to_string(i) +
                         " END, r" + std::to_string(j) + ")";  // CASE, not FILTER: see Rules.cpp, missing_values
                pairs.push_back({i, j});
            }
        EDA_ASSIGN_OR_RETURN(auto p, fetch(c.conn, pear + " FROM " + S, 0, c.exec));
        EDA_ASSIGN_OR_RETURN(auto s, fetch(c.conn, spear + " FROM (" + ranks + " FROM " + S + ")", 0, c.exec));
        for (std::size_t k = 0; k < pairs.size(); ++k) {
            out.push_back({nums[pairs[k].first], nums[pairs[k].second], "pearson", p.at(0).v[k]});
            out.push_back({nums[pairs[k].first], nums[pairs[k].second], "spearman", s.at(0).v[k]});
        }
    }
    // category pairs: Cramér's V
    for (std::size_t i = 0; i < cats.size(); ++i)
        for (std::size_t j = i + 1; j < cats.size(); ++j) {
            const std::string a = "CAST(" + q(cats[i]) + " AS VARCHAR)", b = "CAST(" + q(cats[j]) + " AS VARCHAR)";
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT " + a + ", " + b + ", count(*)::DOUBLE FROM " + S + " WHERE " + a + " IS NOT NULL AND " + b +
                                                              " IS NOT NULL GROUP BY 1, 2", 2, c.exec));
            std::map<std::string, double> ra, rb;
            double n = 0;
            for (const auto& r : rows) ra[r.k[0]] += r.v[0], rb[r.k[1]] += r.v[0], n += r.v[0];
            if (n < 20 || ra.size() < 2 || rb.size() < 2 || ra.size() > 200 || rb.size() > 200) continue;
            std::map<std::pair<std::string, std::string>, double> obs;
            for (const auto& r : rows) obs[{r.k[0], r.k[1]}] = r.v[0];
            double chi = 0;
            for (const auto& [x, nx] : ra)
                for (const auto& [y, ny] : rb) {
                    const double e = nx * ny / n;
                    const auto it = obs.find({x, y});
                    const double o = it == obs.end() ? 0 : it->second;
                    chi += (o - e) * (o - e) / e;
                }
            const double k = double(std::min(ra.size(), rb.size()) - 1);
            out.push_back({cats[i], cats[j], "cramers_v", std::sqrt(chi / (n * k))});
        }
    // number-category: correlation ratio
    for (const auto& num : nums)
        for (const auto& cat : cats) {
            if (num == cat) continue;
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT CAST(" + q(cat) + " AS VARCHAR), count(" + q(num) + ")::DOUBLE, avg(" + q(num) + "::DOUBLE), var_pop(" +
                                                              q(num) + "::DOUBLE) FROM " + S + " WHERE " + q(cat) + " IS NOT NULL AND " + q(num) +
                                                              " IS NOT NULL GROUP BY 1", 1, c.exec));
            if (rows.size() < 2 || rows.size() > 200) continue;
            double n = 0, sum = 0;
            for (const auto& r : rows) n += r.v[0], sum += r.v[0] * r.v[1];
            const double mean = sum / n;
            double between = 0, within = 0;
            for (const auto& r : rows) between += r.v[0] * (r.v[1] - mean) * (r.v[1] - mean), within += r.v[0] * (std::isfinite(r.v[2]) ? r.v[2] : 0);
            if (between + within <= 0) continue;
            out.push_back({num, cat, "correlation_ratio", std::sqrt(between / (between + within))});
        }
    // redundant pairs: keep the one with fewer missing values (then the one closer to the target)
    std::map<std::string, double> missing;
    {
        std::vector<std::string> all = nums;
        all.insert(all.end(), cats.begin(), cats.end());
        std::string sql = "SELECT ";
        for (std::size_t i = 0; i < all.size(); ++i) sql += (i ? ", " : "") + std::string("count(CASE WHEN ") + q(all[i]) + " IS NULL THEN 1 END)::DOUBLE";
        if (!all.empty()) {
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sql + " FROM " + S, 0, c.exec));
            for (std::size_t i = 0; i < all.size(); ++i) missing[all[i]] = rows.at(0).v[i];
        }
    }
    const auto toTarget = [&](const std::string& col) {
        double best = 0;
        for (const auto& a : out)
            if ((a.a == col && a.b == c.roles.target) || (a.b == col && a.a == c.roles.target)) best = std::max(best, std::abs(a.value));
        return best;
    };
    std::set<std::string> reported;
    for (const auto& a : std::vector<Association>(out)) {
        if (!std::isfinite(a.value) || a.method == "pearson" || a.a == c.roles.target || a.b == c.roles.target) continue;
        const double v = std::abs(a.value);
        if (v < 0.9 || (a.method == "spearman" && v > 0.98)) continue;  // above 0.98 the data check already reports the pair
        if (!reported.insert(a.a + "|" + a.b).second) continue;
        std::string keep = a.a, drop = a.b, why = "it has fewer missing values";
        if (missing[a.b] < missing[a.a]) std::swap(keep, drop);
        else if (missing[a.a] == missing[a.b]) {
            if (!c.roles.target.empty() && toTarget(a.b) > toTarget(a.a)) std::swap(keep, drop), why = "it is closer to the target";
            else why = c.roles.target.empty() ? "it comes first" : "it is at least as close to the target";
        }
        const std::string label = a.method == "spearman" ? "Spearman rho = " : a.method == "cramers_v" ? "Cramér's V = " : "eta = ";
        Finding f = make("relationships", "redundant_pairs", "info", {drop, keep}, drop + " repeats " + keep);
        f.evidence = c.ev(true, a.method == "spearman" ? "Spearman rank correlation" : a.method == "cramers_v" ? "Cramér's V" : "correlation ratio (eta)");
        f.evidence.numbers = {{a.method, a.value}};
        f.evidence.text = label + fmt(a.value, 3) + ": the two carry almost the same information. Keep " + keep + " (" + why + ").";
        f.affectedShare = 1.0 / double(std::max<std::size_t>(1, c.info.columns.size()));
        f.confidence = 0.8;
        f.action.op = "suggestion.apply";
        f.action.params = {{"action", "drop_column"}, {"column", drop}, {"kind", "redundant_pairs"}};
        c.add(std::move(f));
    }
    // multicollinearity: variance inflation factors of the numeric inputs (target left out)
    std::vector<std::string> inputs;
    for (const auto& n : nums)
        if (n != c.roles.target) inputs.push_back(n);
    if (inputs.size() >= 3) {
        const auto k = Eigen::Index(inputs.size());
        Eigen::MatrixXd R = Eigen::MatrixXd::Identity(k, k);
        bool ok = true;
        for (const auto& a : out) {
            if (a.method != "pearson") continue;
            const auto ia = std::find(inputs.begin(), inputs.end(), a.a), ib = std::find(inputs.begin(), inputs.end(), a.b);
            if (ia == inputs.end() || ib == inputs.end()) continue;
            if (!std::isfinite(a.value)) ok = false;
            R(ia - inputs.begin(), ib - inputs.begin()) = R(ib - inputs.begin(), ia - inputs.begin()) = a.value;
        }
        Eigen::FullPivLU<Eigen::MatrixXd> lu(R);
        if (ok && lu.isInvertible()) {
            const Eigen::MatrixXd inv = lu.inverse();
            std::vector<std::pair<double, std::string>> high;
            for (Eigen::Index i = 0; i < k; ++i)
                if (inv(i, i) > 10) high.push_back({inv(i, i), inputs[std::size_t(i)]});
            std::sort(high.rbegin(), high.rend());
            if (!high.empty()) {
                std::vector<std::string> cols;
                std::string shown;
                for (const auto& [vif, name] : high) cols.push_back(name), shown += (shown.empty() ? "" : ", ") + name + " " + fmt(vif, 3);
                Finding f = make("relationships", "multicollinearity", "warning", cols, std::to_string(high.size()) + " inputs are explained by the others");
                f.evidence = c.ev(true, "variance inflation factor from the inverse Pearson correlation matrix");
                f.evidence.numbers = {{"max_vif", high[0].first}, {"inputs", double(k)}};
                f.evidence.text = "VIF above 10: " + shown + ". Linear models get unstable coefficients; drop or combine some of them.";
                f.affectedShare = double(high.size()) / double(std::max<std::size_t>(1, c.info.columns.size()));
                f.confidence = 0.9;
                c.add(std::move(f));
            }
        } else if (ok) {
            Finding f = make("relationships", "multicollinearity", "warning", inputs, "Some inputs are exact combinations of others");
            f.evidence = c.ev(true, "the Pearson correlation matrix of the inputs is singular");
            f.evidence.text = "At least one numeric input is a linear combination of others (VIF is infinite): drop it before fitting a linear model.";
            f.affectedShare = 1.0 / double(std::max<std::size_t>(1, c.info.columns.size()));
            c.add(std::move(f));
        }
    }
    // mutual information with the target (deciles for numbers, levels for categories)
    if (!c.roles.target.empty()) {
        const std::string t = c.roles.target;
        const bool tNum = std::find(nums.begin(), nums.end(), t) != nums.end();
        const auto binned = [&](const std::string& col, bool number) {
            return number ? "CAST(ntile(10) OVER (ORDER BY " + q(col) + ") AS VARCHAR)" : "CAST(" + q(col) + " AS VARCHAR)";
        };
        std::vector<std::pair<double, std::string>> mi;
        std::vector<std::string> cands = nums;
        cands.insert(cands.end(), cats.begin(), cats.end());
        for (const auto& col : cands) {
            if (col == t) continue;
            const bool num = std::find(nums.begin(), nums.end(), col) != nums.end();
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT x, y, count(*)::DOUBLE FROM (SELECT " + binned(col, num) + " AS x, " + binned(t, tNum) + " AS y FROM (SELECT * FROM " + S +
                                                              " WHERE " + q(col) + " IS NOT NULL AND " + q(t) + " IS NOT NULL)) GROUP BY 1, 2", 2, c.exec));
            std::map<std::string, double> px, py;
            double n = 0;
            for (const auto& r : rows) px[r.k[0]] += r.v[0], py[r.k[1]] += r.v[0], n += r.v[0];
            if (n < 20 || px.size() > 500) continue;
            double m = 0;
            for (const auto& r : rows) m += r.v[0] / n * std::log(r.v[0] * n / (px[r.k[0]] * py[r.k[1]]));
            mi.push_back({m, col});
            out.push_back({col, t, "mutual_information", m});
        }
        std::sort(mi.rbegin(), mi.rend());
        if (!mi.empty()) {
            std::vector<std::string> cols;
            std::string shown;
            for (std::size_t i = 0; i < mi.size() && i < 5; ++i) cols.push_back(mi[i].second), shown += (i ? ", " : "") + mi[i].second + " " + fmt(mi[i].first, 2);
            Finding f = make("relationships", "target_information", "info", cols, "Inputs that tell most about " + t);
            f.evidence = c.ev(true, "mutual information (nats) with the target; numbers in deciles");
            f.evidence.numbers = {{"top_mutual_information", mi[0].first}};
            f.evidence.text = "Most informative: " + shown + ". Mutual information also sees relationships that are not straight lines.";
            f.affectedShare = 0;
            f.relevance = 1.5;
            f.confidence = 0.8;
            c.add(std::move(f));
        }
    }
    return Status::ok();
}


// ------------------------------------------------------------------ target and leakage

bool numericColumn(const Ctx& c, const std::string& col) {
    for (const auto& x : c.info.columns)
        if (x.name == col) return isNumeric(x.type);
    return false;
}
std::string typeOfCol(const Ctx& c, const std::string& col) {
    for (const auto& x : c.info.columns)
        if (x.name == col) return x.type;
    return {};
}

Status checkTarget(Ctx& c, const std::vector<Association>& assoc) {
    const std::string& t = c.roles.target;
    if (t.empty()) {
        c.notApplicable->push_back("target_leakage: no target role (set one in Project settings → Columns)");
        return Status::ok();
    }
    // task type
    EDA_ASSIGN_OR_RETURN(auto dr, fetch(c.conn, "SELECT count(DISTINCT " + q(t) + ")::DOUBLE, count(" + q(t) + ")::DOUBLE FROM " + c.rel, 0, c.exec));
    const double distinct = dr.at(0).v[0], filled = dr[0].v[1];
    const bool num = numericColumn(c, t);
    const bool classification = !num || (!isFloat(typeOfCol(c, t)) && distinct <= 20);
    {
        Finding f = make("target_leakage", "task_type", "info", {t}, std::string(classification ? "Classification" : "Regression") + " target: " + t);
        f.evidence = c.ev(false, "type and number of distinct values of the target");
        f.evidence.numbers = {{"distinct", distinct}, {"filled", filled}};
        f.evidence.text = t + " has " + fmt(distinct) + " distinct values" + (num ? " (numbers)" : "") + ": " +
                          (classification ? "predicting a class. Splits keep the class shares (stratified) unless time or groups decide." : "predicting a number.");
        f.affectedShare = 0;
        f.relevance = 1.5;
        c.add(std::move(f));
    }
    if (filled < double(c.rows)) {
        Finding f = make("target_leakage", "target_missing", "warning", {t}, "The target is missing in " + fmt(double(c.rows) - filled) + " rows");
        f.evidence = c.ev(false, "NULL target values");
        f.evidence.numbers = {{"rows", double(c.rows) - filled}};
        f.evidence.text = "Rows without a target cannot be used for training or testing; they are left out of the pipeline.";
        f.affectedShare = (double(c.rows) - filled) / double(c.rows);
        f.relevance = 2;
        f.predicateTemplate = q(t) + " IS NULL";
        c.add(std::move(f));
    }
    // target drift over time and groups: class share or mean per slice against the whole table
    const std::string tv = classification ? "(CAST(" + q(t) + " AS VARCHAR) = (SELECT CAST(" + q(t) + " AS VARCHAR) FROM " + c.rel + " WHERE " + q(t) +
                                                " IS NOT NULL GROUP BY 1 ORDER BY count(*) DESC LIMIT 1))::DOUBLE"
                                          : q(t) + "::DOUBLE";
    for (const auto& [key, byTime] : std::vector<std::pair<std::string, bool>>{{c.roles.time, true}, {c.roles.entity, false}}) {
        if (key.empty() || key == t) continue;
        const std::string slice = byTime ? "strftime(date_trunc('month', " + q(key) + "), '%Y-%m')" : "CAST(" + q(key) + " AS VARCHAR)";
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT " + slice + ", count(*)::DOUBLE, avg(" + tv + ") FROM " + c.rel + " WHERE " + q(t) + " IS NOT NULL AND " + q(key) +
                                                          " IS NOT NULL GROUP BY 1 HAVING count(*) >= 30 ORDER BY 1", 1, c.exec));
        if (rows.size() < 2) continue;
        EDA_ASSIGN_OR_RETURN(auto all, fetch(c.conn, "SELECT avg(" + tv + "), stddev_samp(" + tv + ") FROM " + c.rel + " WHERE " + q(t) + " IS NOT NULL", 0, c.exec));
        const double mean = all.at(0).v[0], sd = all[0].v[1];
        double worst = 0;
        std::string worstKey;
        for (const auto& r : rows) {
            const double d = classification ? std::abs(r.v[1] - mean) : (sd > 0 ? std::abs(r.v[1] - mean) / sd : 0);
            if (d > worst) worst = d, worstKey = r.k[0];
        }
        const double limit = classification ? 0.2 : 0.5;
        if (worst < limit) continue;
        Finding f = make("target_leakage", "target_drift", byTime ? "warning" : "info", {t, key},
                         t + " changes " + (byTime ? "over time" : "between groups of " + key));
        f.evidence = c.ev(false, classification ? "share of the most frequent class per " + std::string(byTime ? "month" : "group")
                                                : "mean of the target per " + std::string(byTime ? "month" : "group") + ", in standard deviations");
        f.evidence.numbers = {{"largest_change", worst}, {"slices", double(rows.size())}};
        f.evidence.text = std::string("In ") + worstKey + " the target differs from the whole table by " + (classification ? pct(worst) + " in class share" : fmt(worst, 2) + " standard deviations") +
                          (byTime ? ". A model trained on old rows may not fit new ones: validate on the latest period." : ". Validate with groups kept apart (GroupKFold).");
        f.affectedShare = 0.1;
        f.relevance = 2;
        f.confidence = 0.8;
        c.add(std::move(f));
    }
    // leakage: an input almost equal to the target
    for (const auto& a : assoc) {
        if (a.method == "pearson" || a.method == "mutual_information" || !std::isfinite(a.value)) continue;
        if (a.a != t && a.b != t) continue;
        const std::string& other = a.a == t ? a.b : a.a;
        if (std::abs(a.value) < 0.98) continue;
        Finding f = make("target_leakage", "leakage_suspects", "critical", {other, t}, other + " gives the target away");
        f.evidence = c.ev(true, a.method == "spearman" ? "Spearman correlation with the target" : a.method == "cramers_v" ? "Cramér's V with the target" : "correlation ratio with the target");
        f.evidence.numbers = {{a.method, a.value}};
        f.evidence.text = "Association " + fmt(a.value, 3) + " with " + t + ": it is either the target in another form or known only after the outcome. Leave it out of the inputs.";
        f.affectedShare = 1;
        f.relevance = 2;
        f.confidence = 0.85;
        f.action.op = "suggestion.apply";
        f.action.params = {{"action", "drop_column"}, {"column", other}, {"kind", "leakage_suspects"}};
        c.add(std::move(f));
    }
    // leakage: a time column that is mostly after the row's own time (known after the outcome)
    if (!c.roles.time.empty())
        for (const auto& col : c.cols(c.opt.maxColumns)) {
            if (!isTime(col.type) || col.name == c.roles.time) continue;
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT count(*) FILTER (WHERE CAST(" + q(col.name) + " AS TIMESTAMP) > CAST(" + q(c.roles.time) +
                                                              " AS TIMESTAMP))::DOUBLE, count(*) FILTER (WHERE " + q(col.name) + " IS NOT NULL AND " + q(c.roles.time) +
                                                              " IS NOT NULL)::DOUBLE FROM " + c.rel, 0, c.exec));
            const double later = rows.at(0).v[0], both = rows[0].v[1];
            if (both < 20 || later < 0.5 * both) continue;
            Finding f = make("target_leakage", "leakage_suspects", "warning", {col.name, c.roles.time}, col.name + " is recorded after " + c.roles.time);
            f.evidence = c.ev(false, "rows where the column's time is later than the row's time");
            f.evidence.numbers = {{"later_share", later / both}};
            f.evidence.text = "In " + pct(later / both) + " of rows " + col.name + " lies after " + c.roles.time + ": anything derived from it is not known when a prediction is made.";
            f.affectedShare = 1.0 / double(c.info.columns.size());
            f.relevance = 2;
            f.confidence = 0.7;
            c.add(std::move(f));
        }
    // leakage: identifiers whose first or last characters encode the target
    std::vector<std::string> ids = c.roles.ids;
    for (const auto& id : ids) {
        if (!classification || id == t) continue;
        for (const char* side : {"left", "right"})
            for (int k = 1; k <= 3; ++k) {
                const std::string part = std::string(side) + "(CAST(" + q(id) + " AS VARCHAR), " + std::to_string(k) + ")";
                EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT " + part + ", CAST(" + q(t) + " AS VARCHAR), count(*)::DOUBLE FROM " + c.sample + " WHERE " + q(id) + " IS NOT NULL AND " +
                                                                  q(t) + " IS NOT NULL GROUP BY 1, 2", 2, c.exec));
                std::map<std::string, std::pair<double, double>> perPart;  // part -> (rows, rows of its top class)
                std::map<std::string, std::map<std::string, double>> cnt;
                double n = 0;
                for (const auto& r : rows) cnt[r.k[0]][r.k[1]] += r.v[0], n += r.v[0];
                if (cnt.size() < 2 || cnt.size() > 200 || n < 50) continue;
                double pure = 0;
                std::set<std::string> classes;
                for (const auto& [p, m] : cnt) {
                    double top = 0, sum = 0;
                    for (const auto& [cl, v] : m) top = std::max(top, v), sum += v, classes.insert(cl);
                    pure += top;
                }
                if (classes.size() < 2 || pure / n < 0.98) continue;
                Finding f = make("target_leakage", "leakage_suspects", "critical", {id, t}, "The " + std::string(side) + " " + std::to_string(k) + " characters of " + id + " give the target away");
                f.evidence = c.ev(true, "class purity of the identifier's prefix or suffix");
                f.evidence.numbers = {{"purity", pure / n}, {"parts", double(cnt.size())}};
                f.evidence.text = "Knowing these characters of " + id + " predicts " + t + " in " + pct(pure / n) + " of rows: the identifier was made from the outcome. Never use it as an input.";
                f.affectedShare = 1;
                f.relevance = 2;
                f.confidence = 0.85;
                c.add(std::move(f));
                k = 4;  // one finding per side
            }
    }
    // the same inputs on several rows: they end up on both sides of a split
    {
        std::vector<std::string> in;
        for (const auto& col : c.cols(c.opt.maxColumns))
            if (col.name != t && col.name != c.roles.time && std::find(ids.begin(), ids.end(), col.name) == ids.end()) in.push_back(q(col.name));
        if (!in.empty()) {
            std::string list;
            for (const auto& x : in) list += (list.empty() ? "" : ", ") + x;
            EDA_ASSIGN_OR_RETURN(double rep, data::queryDouble(c.conn, "SELECT coalesce(sum(n), 0)::DOUBLE FROM (SELECT count(*) AS n FROM " + c.sample + " GROUP BY " + list + " HAVING count(*) > 1)", c.exec));
            const double share = rep / double(std::max<std::uint64_t>(1, c.sampleRows));
            if (share >= 0.01) {
                Finding f = make("target_leakage", "repeated_inputs", "warning", {}, "The same inputs appear on several rows");
                f.evidence = c.ev(true, "rows whose input columns (all but the target, the time and ids) repeat");
                f.evidence.numbers = {{"rows", rep}, {"share", share}};
                f.evidence.text = pct(share) + " of rows share all their inputs with another row. A random split puts copies in training and test and inflates the score: split by group or time, or remove duplicates first.";
                f.affectedShare = share;
                f.relevance = 1.5;
                c.add(std::move(f));
            }
        }
    }
    return Status::ok();
}

// ------------------------------------------------------------------ time series

// A regular series per measure: the mean per time bucket (all groups together), at most 2,000 points.
struct Series {
    std::vector<double> t, v;
    double width = 0;  // seconds per bucket
};

eda::Result<Series> bucketed(Ctx& c, const std::string& col, double width) {
    Series s;
    s.width = width;
    const std::string sec = "epoch(CAST(" + q(c.roles.time) + " AS TIMESTAMP))";
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, "SELECT floor(" + sec + " / " + sqlNum(width) + ") * " + sqlNum(width) + " AS b, avg(" + q(col) + "::DOUBLE) FROM " + c.rel + " WHERE " +
                                                      q(col) + " IS NOT NULL AND isfinite(" + q(col) + "::DOUBLE) AND " + q(c.roles.time) + " IS NOT NULL GROUP BY 1 ORDER BY 1", 0, c.exec));
    for (const auto& r : rows) s.t.push_back(r.v[0]), s.v.push_back(r.v[1]);
    return s;
}

double acf(const std::vector<double>& v, std::size_t lag) {
    const std::size_t n = v.size();
    if (lag >= n) return 0;
    double m = 0;
    for (double x : v) m += x;
    m /= double(n);
    double num = 0, den = 0;
    for (std::size_t i = 0; i < n; ++i) den += (v[i] - m) * (v[i] - m);
    for (std::size_t i = lag; i < n; ++i) num += (v[i] - m) * (v[i - lag] - m);
    return den > 0 ? num / den : 0;
}

// Augmented Dickey-Fuller t statistic (constant, p lags) by least squares.
double adfStat(const std::vector<double>& y, int p) {
    const int n = int(y.size());
    if (n < p + 20) return std::nan("");
    const int rows = n - p - 1;
    Eigen::MatrixXd X(rows, 2 + p);
    Eigen::VectorXd Y(rows);
    for (int i = 0; i < rows; ++i) {
        const int t = i + p + 1;
        Y(i) = y[t] - y[t - 1];
        X(i, 0) = 1;
        X(i, 1) = y[t - 1];
        for (int j = 1; j <= p; ++j) X(i, 1 + j) = y[t - j] - y[t - j - 1];
    }
    const Eigen::MatrixXd XtX = X.transpose() * X;
    Eigen::FullPivLU<Eigen::MatrixXd> lu(XtX);
    if (!lu.isInvertible()) return std::nan("");
    const Eigen::VectorXd b = lu.solve(X.transpose() * Y);
    const Eigen::VectorXd e = Y - X * b;
    const double s2 = e.squaredNorm() / double(rows - (2 + p));
    const double se = std::sqrt(s2 * lu.inverse()(1, 1));
    return se > 0 ? b(1) / se : std::nan("");
}

// KPSS level statistic with a Bartlett long-run variance.
double kpssStat(const std::vector<double>& y) {
    const std::size_t n = y.size();
    if (n < 20) return std::nan("");
    double m = 0;
    for (double x : y) m += x;
    m /= double(n);
    std::vector<double> e(n);
    for (std::size_t i = 0; i < n; ++i) e[i] = y[i] - m;
    double s = 0, sum = 0;
    for (std::size_t i = 0; i < n; ++i) s += e[i], sum += s * s;
    const int L = int(std::floor(4 * std::pow(double(n) / 100.0, 0.25)));
    double lr = 0;
    for (std::size_t i = 0; i < n; ++i) lr += e[i] * e[i];
    for (int l = 1; l <= L; ++l) {
        double g = 0;
        for (std::size_t i = std::size_t(l); i < n; ++i) g += e[i] * e[i - std::size_t(l)];
        lr += 2 * (1 - double(l) / double(L + 1)) * g;
    }
    lr /= double(n);
    return lr > 0 ? sum / (double(n) * double(n) * lr) : std::nan("");
}

std::string duration(double seconds) {
    if (seconds >= 86400 * 2) return fmt(seconds / 86400, 3) + " days";
    if (seconds >= 3600 * 2) return fmt(seconds / 3600, 3) + " hours";
    if (seconds >= 120) return fmt(seconds / 60, 3) + " minutes";
    return fmt(seconds, 3) + " seconds";
}

Status checkTimeSeries(Ctx& c) {
    if (c.roles.time.empty()) {
        c.notApplicable->push_back("time_series: no timestamp role");
        return Status::ok();
    }
    const std::string sec = "epoch(CAST(" + q(c.roles.time) + " AS TIMESTAMP))";
    const std::string part = c.roles.entity.empty() ? "" : "PARTITION BY " + q(c.roles.entity) + " ";
    // frequency and regularity (per group)
    EDA_ASSIGN_OR_RETURN(auto fr, fetch(c.conn, "SELECT " + c.med("d") + ", count(*) FILTER (WHERE d = m)::DOUBLE / count(*), count(*)::DOUBLE, min(s), max(s) FROM (SELECT d, s, " + (data::approx::exactQuantiles(c.sampleRowCount()) ? "median(d)" : "approx_quantile(d::DOUBLE, 0.5)") + " OVER () AS m FROM (SELECT " +
                                                    sec + " - lag(" + sec + ") OVER (" + part + "ORDER BY " + q(c.roles.time) + ") AS d, " + sec + " AS s FROM " + c.sample +
                                                    ") WHERE d IS NOT NULL AND d > 0)", 0, c.exec));
    const double step = fr.at(0).v[0], regular = fr[0].v[1], gaps = fr[0].v[2], t0 = fr[0].v[3], t1 = fr[0].v[4];
    if (!(step > 0)) return Status::ok();
    {
        Finding f = make("time_series", "frequency", regular >= 0.9 ? "info" : "warning", {c.roles.time},
                         regular >= 0.9 ? "One row every " + duration(step) : "Irregular time steps (usually " + duration(step) + ")");
        f.evidence = c.ev(true, "median and share of the intervals between consecutive rows" + std::string(c.roles.entity.empty() ? "" : " of a group"));
        f.evidence.numbers = {{"median_interval_s", step}, {"regular_share", regular}, {"intervals", gaps}};
        f.evidence.text = pct(regular) + " of the intervals are exactly " + duration(step) + "." +
                          (regular >= 0.9 ? "" : " Resample to a fixed step (Data → Make time windows…) before lags or rolling features.");
        f.affectedShare = regular >= 0.9 ? 0 : 1 - regular;
        f.confidence = 0.9;
        c.add(std::move(f));
    }
    // per measure on a bucketed series
    // whole multiples of the row interval, at most about 5,000 points (periods and lags come out in whole steps)
    const double width = step * std::max(1.0, std::ceil((t1 - t0) / 5000.0 / step));
    int done = 0;
    std::vector<std::string> measures;
    for (const auto& m : c.roles.values)
        if (m != c.roles.target && done++ < 6) measures.push_back(m);
    Series target;
    if (!c.roles.target.empty() && numericColumn(c, c.roles.target)) {
        EDA_ASSIGN_OR_RETURN(target, bucketed(c, c.roles.target, width));
        measures.insert(measures.begin(), c.roles.target);
    }
    for (const auto& m : measures) {
        if (c.exec.token && c.exec.token->isCancelled()) return Status::cancelled();
        EDA_ASSIGN_OR_RETURN(Series s, bucketed(c, m, width));
        const std::size_t n = s.v.size();
        if (n < 50) continue;
        // stationarity: ADF + KPSS
        const int p = std::min(12, int(std::floor(12 * std::pow(double(n) / 100.0, 0.25))));
        const double adf = adfStat(s.v, p), kpss = kpssStat(s.v);
        const bool adfStationary = adf < -2.86, kpssStationary = kpss < 0.463;  // 5 % critical values (constant)
        if (std::isfinite(adf) && std::isfinite(kpss) && !(adfStationary && kpssStationary)) {
            const bool both = !adfStationary && !kpssStationary;
            Finding f = make("time_series", "stationarity", both ? "warning" : "info", {m}, m + (both ? " is not stationary" : " may not be stationary"));
            f.evidence = c.ev(false, "ADF (constant, " + std::to_string(p) + " lags; 5 % critical value −2.86) and KPSS (level; 5 % critical value 0.463) on the mean per " +
                                         duration(width) + " (" + fmt(double(n)) + " points)");
            f.evidence.numbers = {{"adf", adf}, {"kpss", kpss}, {"points", double(n)}};
            f.evidence.text = "ADF " + fmt(adf, 3) + (adfStationary ? " (stationary)" : " (unit root not rejected)") + ", KPSS " + fmt(kpss, 3) +
                              (kpssStationary ? " (stationary)" : " (level not stable)") + ". Use differences or a trend term, and time-ordered validation.";
            f.affectedShare = 0.05;
            f.confidence = both ? 0.85 : 0.6;
            c.add(std::move(f));
        }
        // autocorrelation and seasonality (detrended by a linear fit)
        std::vector<double> d = s.v;
        {
            double mt = 0, mv = 0;
            for (std::size_t i = 0; i < n; ++i) mt += double(i), mv += d[i];
            mt /= double(n), mv /= double(n);
            double sxy = 0, sxx = 0;
            for (std::size_t i = 0; i < n; ++i) sxy += (double(i) - mt) * (d[i] - mv), sxx += (double(i) - mt) * (double(i) - mt);
            const double slope = sxx > 0 ? sxy / sxx : 0;
            for (std::size_t i = 0; i < n; ++i) d[i] -= slope * (double(i) - mt);
        }
        const double r1 = acf(d, 1);
        if (r1 > 0.5) {
            Finding f = make("time_series", "autocorrelation", "info", {m}, m + " is strongly autocorrelated");
            f.evidence = c.ev(false, "lag-1 autocorrelation of the mean per " + duration(width));
            f.evidence.numbers = {{"lag1_acf", r1}};
            f.evidence.text = "Lag-1 autocorrelation " + fmt(r1, 2) + ": neighbouring rows are not independent, so tests on rows overstate significance and random splits leak. Test on hourly or daily means; split by time.";
            f.affectedShare = 0.05;
            f.confidence = 0.9;
            c.add(std::move(f));
        }
        std::size_t bestLag = 0;
        double best = 0.3;
        for (std::size_t lag = 2; lag < std::min<std::size_t>(n / 3, 400); ++lag) {
            const double a = acf(d, lag);
            if (a > best && a > acf(d, lag - 1) && a >= acf(d, lag + 1)) best = a, bestLag = lag;
        }
        if (bestLag) {
            Finding f = make("time_series", "seasonality", "info", {m}, m + " repeats every " + duration(double(bestLag) * width));
            f.evidence = c.ev(false, "highest autocorrelation peak of the detrended mean per " + duration(width));
            f.evidence.numbers = {{"period_s", double(bestLag) * width}, {"acf", best}};
            f.evidence.text = "Autocorrelation " + fmt(best, 2) + " at a lag of " + duration(double(bestLag) * width) + ": add seasonal features (hour, weekday) or a seasonal-naive baseline.";
            f.affectedShare = 0;
            f.confidence = 0.8;
            c.add(std::move(f));
        }
        // trend: Spearman of the value against time
        {
            std::vector<std::size_t> idx(n);
            for (std::size_t i = 0; i < n; ++i) idx[i] = i;
            std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return s.v[a] < s.v[b]; });
            std::vector<double> rank(n);
            for (std::size_t r = 0; r < n; ++r) rank[idx[r]] = double(r);
            double sd2 = 0;
            for (std::size_t i = 0; i < n; ++i) sd2 += (rank[i] - double(i)) * (rank[i] - double(i));
            const double rho = 1 - 6 * sd2 / (double(n) * (double(n) * double(n) - 1));
            if (std::abs(rho) >= 0.5) {
                Finding f = make("time_series", "trend", "info", {m}, m + (rho > 0 ? " rises" : " falls") + " over time");
                f.evidence = c.ev(false, "Spearman correlation of the mean per " + duration(width) + " with time");
                f.evidence.numbers = {{"spearman", rho}};
                f.evidence.text = "Spearman ρ " + fmt(rho, 2) + " with time: later rows differ from earlier ones, so validate on the latest period.";
                f.affectedShare = 0;
                f.confidence = 0.85;
                c.add(std::move(f));
            }
        }
        // change points: binary segmentation on the mean (depth 3, at least 20 points per side)
        {
            std::vector<std::size_t> cps;
            std::vector<double> prefix(n + 1, 0);
            for (std::size_t i = 0; i < n; ++i) prefix[i + 1] = prefix[i] + s.v[i];
            std::function<void(std::size_t, std::size_t, int)> seg = [&](std::size_t a, std::size_t b, int depth) {
                if (depth == 0 || b - a < 40) return;
                double tot = 0, tot2 = 0;
                for (std::size_t i = a; i < b; ++i) tot += s.v[i], tot2 += s.v[i] * s.v[i];
                const double nn = double(b - a), var = (tot2 - tot * tot / nn) / (nn - 1);
                if (!(var > 0)) return;
                double bestT = 0;
                std::size_t at = 0;
                for (std::size_t k = a + 20; k + 20 <= b; ++k) {
                    const double left = prefix[k] - prefix[a];
                    const double n1 = double(k - a), n2 = double(b - k);
                    const double tStat = std::abs(left / n1 - (tot - left) / n2) / std::sqrt(var * (1 / n1 + 1 / n2));
                    if (tStat > bestT) bestT = tStat, at = k;
                }
                if (bestT < 8) return;  // a shift of the mean much larger than the noise
                cps.push_back(at);
                seg(a, at, depth - 1);
                seg(at, b, depth - 1);
            };
            seg(0, n, 3);
            if (!cps.empty()) {
                std::sort(cps.begin(), cps.end());
                std::string when;
                for (std::size_t i = 0; i < cps.size() && i < 3; ++i) {
                    const std::time_t tt = std::time_t(s.t[cps[i]]);
                    char b[32];
                    std::tm tm{};
#ifdef _WIN32
                    gmtime_s(&tm, &tt);
#else
                    gmtime_r(&tt, &tm);
#endif
                    std::strftime(b, sizeof b, "%Y-%m-%d %H:%M", &tm);
                    when += (i ? ", " : "") + std::string(b);
                }
                Finding f = make("time_series", "change_points", "warning", {m}, m + " shifts level " + std::to_string(cps.size()) + (cps.size() == 1 ? " time" : " times"));
                f.evidence = c.ev(false, "binary segmentation of the mean per " + duration(width) + " (t > 8, at least 20 points per side)");
                f.evidence.numbers = {{"change_points", double(cps.size())}};
                f.evidence.text = "The level changes at " + when + " (UTC): a new device, setting or process. Check the events there; models may need the regime as an input.";
                f.affectedShare = 0.05;
                f.confidence = 0.75;
                c.add(std::move(f));
            }
        }
        // lagged association with the target
        if (!target.v.empty() && m != c.roles.target) {
            std::map<double, double> tv;
            for (std::size_t i = 0; i < target.t.size(); ++i) tv[target.t[i]] = target.v[i];
            const auto corrAt = [&](int lag) {
                double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, k = 0;
                for (std::size_t i = 0; i < n; ++i) {
                    const auto it = tv.find(s.t[i] + double(lag) * width);
                    if (it == tv.end()) continue;
                    const double x = s.v[i], y = it->second;
                    sx += x, sy += y, sxx += x * x, syy += y * y, sxy += x * y, ++k;
                }
                if (k < 30) return 0.0;
                const double cov = sxy - sx * sy / k, vx = sxx - sx * sx / k, vy = syy - sy * sy / k;
                return vx > 0 && vy > 0 ? cov / std::sqrt(vx * vy) : 0.0;
            };
            const double r0 = corrAt(0);
            int bestK = 0;
            double bestR = std::abs(r0);
            for (int k = 1; k <= 24; ++k) {
                const double r = std::abs(corrAt(k));
                if (r > bestR) bestR = r, bestK = k;
            }
            if (bestK > 0 && bestR >= 0.3 && bestR >= std::abs(r0) + 0.1) {
                Finding f = make("time_series", "lagged_target", "info", {m, c.roles.target}, m + " leads " + c.roles.target + " by " + duration(double(bestK) * width));
                f.evidence = c.ev(false, "correlation of the measure with the target " + std::to_string(bestK) + " steps later (mean per " + duration(width) + ")");
                f.evidence.numbers = {{"lag_s", double(bestK) * width}, {"r_lagged", bestR}, {"r_same_time", r0}};
                f.evidence.text = "Correlation " + fmt(bestR, 2) + " with the target " + duration(double(bestK) * width) + " later, against " + fmt(r0, 2) +
                                  " at the same time: a lag feature (past values only) should help.";
                f.affectedShare = 0;
                f.relevance = 1.5;
                f.confidence = 0.75;
                c.add(std::move(f));
            }
        }
    }
    return Status::ok();
}

// ------------------------------------------------------------------ text

// Script of a UTF-8 code point: Latin, Cyrillic, Greek, Arabic, Hebrew, Devanagari, CJK, other.
const char* scriptOf(std::uint32_t cp) {
    if (cp < 0x250) return "Latin";
    if (cp >= 0x370 && cp < 0x400) return "Greek";
    if (cp >= 0x400 && cp < 0x530) return "Cyrillic";
    if (cp >= 0x590 && cp < 0x600) return "Hebrew";
    if (cp >= 0x600 && cp < 0x700) return "Arabic";
    if (cp >= 0x900 && cp < 0x980) return "Devanagari";
    if ((cp >= 0x3040 && cp < 0x30FF) || (cp >= 0x4E00 && cp < 0x9FFF) || (cp >= 0xAC00 && cp < 0xD7AF)) return "CJK";
    return "other";
}

Status checkText(Ctx& c) {
    std::vector<std::string> texts = c.roles.texts;
    if (texts.empty()) {
        c.notApplicable->push_back("text: no free-text column");
        return Status::ok();
    }
    for (const auto& col : texts) {
        const std::string v = q(col);
        EDA_ASSIGN_OR_RETURN(auto st, fetch(c.conn, "SELECT count(*)::DOUBLE, count(*) FILTER (WHERE " + v + " IS NULL OR trim(" + v + ") = '')::DOUBLE, avg(length(" + v + "))::DOUBLE, "
                                                        + data::approx::quantileSql("length(" + v + ")", 0.95, c.rows) + ", count(*) FILTER (WHERE length(trim(" + v + ")) BETWEEN 1 AND 3)::DOUBLE, "
                                                        "count(DISTINCT lower(trim(" + v + ")))::DOUBLE, count(" + v + ") FILTER (WHERE trim(" + v + ") <> '')::DOUBLE FROM " + c.rel, 0, c.exec));
        const auto& r = st.at(0).v;
        const double n = r[0], empty = r[1], avgLen = r[2], p95 = r[3], tiny = r[4], distinct = r[5], filled = r[6];
        if (filled == 0) continue;
        {
            Finding f = make("text", "length", "info", {col}, col + ": " + fmt(avgLen, 3) + " characters on average");
            f.evidence = c.ev(false, "length of the texts");
            f.evidence.numbers = {{"mean_length", avgLen}, {"p95_length", p95}, {"empty", empty}, {"very_short", tiny}};
            f.evidence.text = "Mean " + fmt(avgLen, 3) + ", 95th percentile " + fmt(p95, 3) + " characters; " + fmt(empty) + " empty and " + fmt(tiny) + " with 1-3 characters.";
            f.affectedShare = 0;
            c.add(std::move(f));
        }
        const double dupShare = filled > 0 ? 1 - distinct / filled : 0;
        if (dupShare >= 0.05) {
            Finding f = make("text", "duplicate_texts", dupShare >= 0.3 ? "warning" : "info", {col}, pct(dupShare) + " of the texts in " + col + " are repeats");
            f.evidence = c.ev(false, "texts equal after trimming and lower case");
            f.evidence.numbers = {{"repeat_share", dupShare}, {"distinct", distinct}};
            f.evidence.text = fmt(distinct) + " different texts in " + fmt(filled) + " rows: templates or copied messages; text models learn them by heart.";
            f.affectedShare = dupShare;
            c.add(std::move(f));
        }
        if (tiny + empty >= 0.2 * n) {
            Finding f = make("text", "empty_texts", "warning", {col}, pct((tiny + empty) / n) + " of " + col + " is empty or almost empty");
            f.evidence = c.ev(false, "texts that are empty or 1-3 characters long");
            f.evidence.numbers = {{"rows", tiny + empty}};
            f.evidence.text = "These rows carry no text to learn from; text features will be zero for them.";
            f.affectedShare = (tiny + empty) / n;
            c.add(std::move(f));
        }
        // language hint: scripts of the letters in a sample of 2,000 texts
        EDA_ASSIGN_OR_RETURN(auto sample, fetch(c.conn, "SELECT left(" + v + ", 400) FROM " + c.sample + " WHERE " + v + " IS NOT NULL LIMIT 2000", 1, c.exec));
        std::map<std::string, double> scripts;
        double letters = 0;
        for (const auto& row : sample) {
            const std::string& s = row.k[0];
            for (std::size_t i = 0; i < s.size();) {
                const unsigned char b0 = static_cast<unsigned char>(s[i]);
                std::uint32_t cp = b0;
                std::size_t len = 1;
                if (b0 >= 0xF0 && i + 3 < s.size()) cp = ((b0 & 7u) << 18) | ((s[i + 1] & 0x3Fu) << 12) | ((s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3Fu), len = 4;
                else if (b0 >= 0xE0 && i + 2 < s.size()) cp = ((b0 & 0xFu) << 12) | ((s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3Fu), len = 3;
                else if (b0 >= 0xC0 && i + 1 < s.size()) cp = ((b0 & 0x1Fu) << 6) | (s[i + 1] & 0x3Fu), len = 2;
                i += len;
                if (cp < 0x80 && !std::isalpha(static_cast<int>(cp))) continue;
                if (cp >= 0x80 && cp < 0xC0) continue;
                scripts[scriptOf(cp)] += 1, letters += 1;
            }
        }
        if (letters >= 100) {
            std::vector<std::pair<double, std::string>> sorted;
            for (const auto& [k, n2] : scripts) sorted.push_back({n2 / letters, k});
            std::sort(sorted.rbegin(), sorted.rend());
            const bool mixed = sorted.size() > 1 && sorted[1].first >= 0.1;
            Finding f = make("text", "language_hint", mixed ? "warning" : "info", {col},
                             col + (mixed ? " mixes scripts (" + sorted[0].second + ", " + sorted[1].second + ")" : " is written in " + sorted[0].second + " script"));
            f.evidence = c.ev(true, "Unicode script of the letters in up to 2,000 texts");
            f.evidence.numbers = {{"main_script_share", sorted[0].first}};
            f.evidence.text = pct(sorted[0].first) + " of letters are " + sorted[0].second + (mixed ? ", " + pct(sorted[1].first) + " " + sorted[1].second + ": several languages; the MiniLM model of the AI pack reads English best." : ".");
            f.affectedShare = mixed ? sorted[1].first : 0;
            f.confidence = 0.7;
            c.add(std::move(f));
        }
    }
    // the groups of "Group similar texts…", when they exist
    bool hasGroups = false;
    for (const auto& col : c.info.columns) hasGroups = hasGroups || col.name == "text_group";
    if (hasGroups) {
        EDA_ASSIGN_OR_RETURN(auto g, fetch(c.conn, "SELECT count(DISTINCT text_group)::DOUBLE, max(n)::DOUBLE / sum(n), sum(n) FILTER (WHERE text_group < 0)::DOUBLE / sum(n) FROM (SELECT text_group, count(*) AS n FROM " +
                                                       c.rel + " GROUP BY 1)", 0, c.exec));
        const auto& r = g.at(0).v;
        Finding f = make("text", "text_groups", "info", {"text_group"}, fmt(r[0]) + " groups of similar texts");
        f.evidence = c.ev(false, "text_group of Group similar texts… (MiniLM, UMAP, HDBSCAN)");
        f.evidence.numbers = {{"groups", r[0]}, {"largest_share", r[1]}, {"ungrouped_share", std::isfinite(r[2]) ? r[2] : 0}};
        f.evidence.text = "The largest group holds " + pct(r[1]) + " of the texts" + (std::isfinite(r[2]) && r[2] > 0 ? "; " + pct(r[2]) + " belong to no group" : "") + ".";
        f.affectedShare = 0;
        c.add(std::move(f));
    } else {
        c.notApplicable->push_back("text/text_groups: run Data → Group similar texts… (AI pack)");
    }
    return Status::ok();
}

// ------------------------------------------------------------------ privacy

bool luhn(const std::string& digits) {
    int sum = 0;
    bool dbl = false;
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
        int d = *it - '0';
        if (dbl) d = d * 2 > 9 ? d * 2 - 9 : d * 2;
        sum += d;
        dbl = !dbl;
    }
    return digits.size() >= 13 && sum % 10 == 0;
}

}  // namespace

const std::vector<PrivacyPattern>& privacyPatterns() {
    static const std::vector<PrivacyPattern> kinds = {
        {"email", "e-mail addresses", "[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}"},
        // international (+ or 00) or the (###) ###-#### form; plain digit groups are too often amounts or references
        {"phone", "phone numbers", "(^|[^0-9])((\\+|00)[1-9][0-9 ().-]{7,14}[0-9]|\\(?[0-9]{3}\\)?[ .-][0-9]{3}[ .-][0-9]{4})([^0-9]|$)"},
        {"ip", "IP addresses", "(^|[^0-9.])([0-9]{1,3}\\.){3}[0-9]{1,3}([^0-9.]|$)"},
        {"iban", "bank account numbers (IBAN)", "(^|[^A-Z0-9])[A-Z]{2}[0-9]{2}[A-Z0-9]{11,30}([^A-Z0-9]|$)"},
        {"national_id", "ID numbers (###-##-####)", "(^|[^0-9])[0-9]{3}-[0-9]{2}-[0-9]{4}([^0-9]|$)"},
        {"card", "payment card numbers", "(^|[^0-9])([0-9][ -]?){12,18}[0-9]([^0-9]|$)"},
    };
    return kinds;
}

namespace {

Status checkPrivacy(Ctx& c) {
    const auto& kinds = privacyPatterns();
    for (const auto& col : c.cols(c.opt.maxColumns)) {
        if (!isText(col.type)) continue;
        const std::string v = q(col.name);
        std::string sel = "SELECT count(" + v + ")::DOUBLE";
        for (const auto& k : kinds) sel += ", count(*) FILTER (WHERE regexp_matches(" + v + ", " + quoteLiteral(k.regex) + "))::DOUBLE";
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(c.conn, sel + " FROM " + c.sample, 0, c.exec));
        const auto& r = rows.at(0).v;
        const double filled = r[0];
        if (filled < 5) continue;
        std::vector<std::string> found;
        double worst = 0;
        std::string worstKey;
        for (std::size_t i = 0; i < kinds.size(); ++i) {
            double n = r[i + 1];
            if (kinds[i].key == "card" && n > 0) {
                // only numbers that pass the Luhn check count as card numbers
                EDA_ASSIGN_OR_RETURN(auto vals, fetch(c.conn, "SELECT regexp_replace(regexp_extract(" + v + ", " + quoteLiteral("([0-9][ -]?){12,18}[0-9]") + "), '[^0-9]', '', 'g') FROM " +
                                                                  c.sample + " WHERE regexp_matches(" + v + ", " + quoteLiteral(kinds[i].regex) + ") LIMIT 200", 1, c.exec));
                double ok = 0;
                for (const auto& x : vals) ok += luhn(x.k[0]);
                n = vals.empty() ? 0 : n * ok / double(vals.size());
            }
            if (n >= std::max(1.0, 0.01 * filled)) {
                found.push_back(kinds[i].label);
                if (n > worst) worst = n, worstKey = kinds[i].key;
            }
        }
        const std::string ln = lower(col.name);
        const bool nameColumn = ln == "name" || ln.find("first_name") != std::string::npos || ln.find("last_name") != std::string::npos ||
                                ln.find("surname") != std::string::npos || ln.find("full_name") != std::string::npos || ln.find("customer_name") != std::string::npos ||
                                ln.find("contact_name") != std::string::npos;
        if (found.empty() && !nameColumn) continue;
        std::string what;
        for (std::size_t i = 0; i < found.size(); ++i) what += (i ? ", " : "") + found[i];
        if (nameColumn) what += (what.empty() ? "" : ", ") + std::string("personal names (by the column name)");
        const double share = worst / filled;
        Finding f = make("privacy", "personal_data", "warning", {col.name}, col.name + " holds personal data");
        f.evidence = c.ev(true, "regular expressions for e-mail, phone, IP, IBAN, ID and card numbers (Luhn); name columns by name. No value is shown.");
        f.evidence.numbers = {{"matching_share", share}};
        f.evidence.text = "Looks like " + what + (worst > 0 ? " (" + pct(share) + " of values)" : "") +
                          ". Mask the column before exporting data, sharing a report or asking the Assistant about it.";
        f.affectedShare = nameColumn && worst == 0 ? 1 : share;
        f.confidence = nameColumn && worst == 0 ? 0.6 : 0.85;
        f.action.op = "clean.column";
        f.action.params = {{"action", "mask"}, {"column", col.name}, {"method", "pseudonym"}, {"kind", worstKey.empty() ? "name" : worstKey}};
        c.add(std::move(f));
    }
    return Status::ok();
}

// ------------------------------------------------------------------ drift

Status checkDrift(Ctx& c) {
    if (c.opt.compareRelation.empty()) {
        c.notApplicable->push_back("drift: no second dataset or version chosen");
        return Status::ok();
    }
    EDA_ASSIGN_OR_RETURN(auto d, drift::compare(c.conn, c.opt.compareRelation, c.opt.compareColumns, c.rel, c.info.columns, c.exec));
    for (const auto& col : d.columns) {
        const bool structural = !col.change.empty();
        const bool large = std::isfinite(col.psi) && col.psi >= 0.25;
        const bool moderate = std::isfinite(col.psi) && col.psi >= 0.1;
        const bool tested = std::isfinite(col.p) && col.p < 0.001 && (col.effectSize == "medium" || col.effectSize == "large");
        if (!structural && !large && !moderate && !tested) continue;
        Finding f = make("drift", structural ? "schema_change" : "distribution_shift", structural || large || tested ? "warning" : "info", {col.column},
                         structural ? col.column + ": " + col.change : col.column + " shifted against " + c.opt.compareName);
        f.evidence = c.ev(false, "two-sample KS (numbers) or chi-square (categories), PSI over deciles of the reference, effect size");
        f.evidence.rowsUsed = std::uint64_t(col.rowsB);
        f.evidence.numbers = {{"psi", col.psi}, {"p", col.p}, {"effect", col.effect}};
        f.evidence.text = structural ? "The column is " + col.change + " compared with " + c.opt.compareName + "."
                                     : "PSI " + fmt(col.psi, 3) + " (" + col.psiLevel + ")" + (std::isfinite(col.p) ? ", " + col.statName + " p = " + fmt(col.p, 3) : "") +
                                           (std::isfinite(col.effect) ? ", " + col.effectName + " " + fmt(col.effect, 3) + " (" + col.effectSize + ")" : "") +
                                           ". A model trained on " + c.opt.compareName + " may not fit these rows.";
        f.affectedShare = structural ? 1 : std::min(1.0, std::isfinite(col.psi) ? col.psi : 0.1);
        f.confidence = 0.9;
        c.add(std::move(f));
    }
    for (const auto& w : d.warnings) c.notApplicable->push_back("drift: " + w);
    return Status::ok();
}

}  // namespace

const std::vector<std::string>& categories() {
    static const std::vector<std::string> c = {"structure", "completeness", "validity", "consistency", "distributions", "relationships",
                                               "target_leakage", "time_series", "text", "privacy", "drift"};
    return c;
}

const std::vector<std::pair<std::string, std::string>>& checks() {
    static const std::vector<std::pair<std::string, std::string>> c = {
        {"structure", "shape"}, {"structure", "inferred_types"}, {"structure", "candidate_keys"}, {"structure", "duplicate_keys"},
        {"structure", "duplicate_rows"}, {"structure", "id_like_columns"}, {"structure", "constant_columns"}, {"structure", "derivable_columns"},
        {"completeness", "missing_per_column"}, {"completeness", "missing_rows"}, {"completeness", "missing_by_group"},
        {"completeness", "missing_by_period"}, {"completeness", "missing_together"}, {"completeness", "missing_not_at_random"},
        {"completeness", "placeholders"},
        {"validity", "ranges"}, {"validity", "sentinels"}, {"validity", "mixed_types"}, {"validity", "rare_categories"},
        {"validity", "spelling_variants"}, {"validity", "invalid_dates"}, {"validity", "future_dates"}, {"validity", "negative_values"},
        {"consistency", "cross_field"}, {"consistency", "time_order"}, {"consistency", "time_gaps"}, {"consistency", "time_duplicates"},
        {"consistency", "time_zone_dst"}, {"consistency", "unit_mix"},
        {"distributions", "skew"}, {"distributions", "heavy_tails"}, {"distributions", "multimodal"}, {"distributions", "zero_inflation"},
        {"distributions", "outliers"}, {"distributions", "high_cardinality"}, {"distributions", "rare_category_share"},
        {"relationships", "association_matrix"}, {"relationships", "target_information"}, {"relationships", "multicollinearity"},
        {"relationships", "redundant_pairs"}, {"relationships", "suspicious_pairs"}, {"relationships", "relationship_drift"},
        {"target_leakage", "task_type"}, {"target_leakage", "target_missing"}, {"target_leakage", "class_imbalance"}, {"target_leakage", "target_drift"},
        {"target_leakage", "leakage_suspects"}, {"target_leakage", "repeated_inputs"}, {"target_leakage", "label_noise"},
        {"time_series", "frequency"}, {"time_series", "stationarity"}, {"time_series", "autocorrelation"}, {"time_series", "seasonality"},
        {"time_series", "trend"}, {"time_series", "change_points"}, {"time_series", "lagged_target"}, {"time_series", "flat_runs"}, {"time_series", "stuck_values"},
        {"text", "length"}, {"text", "duplicate_texts"}, {"text", "empty_texts"}, {"text", "language_hint"}, {"text", "text_groups"},
        {"text", "unusual_texts"},
        {"privacy", "personal_data"},
        {"drift", "schema_change"}, {"drift", "distribution_shift"},
    };
    return c;
}

// Severity first (any critical above any warning above any information), then the share of rows it
// affects (times its relevance) and its confidence.
double rankScore(const Finding& f) {
    return rankWeight(f.severity) * (0.5 + 0.5 * std::min(1.0, std::max(f.affectedShare, 0.0) * f.relevance)) * std::clamp(f.confidence, 0.5, 1.0);
}

double healthScore(const std::vector<Finding>& findings) {
    std::map<std::string, double> perCategory;
    for (const auto& f : findings)
        perCategory[f.category] += severityWeight(f.severity) * (0.25 + 0.75 * std::clamp(f.affectedShare, 0.0, 1.0)) * std::clamp(f.confidence, 0.0, 1.0);
    double penalty = 0;
    for (const auto& [cat, p] : perCategory) penalty += std::min(p, 40.0);
    return std::max(0.0, std::round(100.0 - penalty));
}

eda::Result<Result> run(Connection& conn, const data::DatasetInfo& info, const Options& options, const ExecuteOptions& exec, const Progress& progress) {
    const auto start = std::chrono::steady_clock::now();
    Result out;
    out.dataset = info.name;
    out.columns = info.columns.size();
    Ctx c{conn, info, options, exec};
    c.out = &out.findings;
    c.notApplicable = &out.notApplicable;
    c.rel = info.relation;
    c.roles = rules::resolveRoles(info, options.rules.roles);
    c.now = options.nowEpochSeconds ? options.nowEpochSeconds : std::int64_t(std::time(nullptr));
    EDA_ASSIGN_OR_RETURN(double n, data::queryDouble(conn, "SELECT count(*)::DOUBLE FROM " + c.rel, exec));
    c.rows = out.rows = std::uint64_t(n);
    const auto want = [&](const std::string& cat) {
        return options.onlyCategories.empty() || std::find(options.onlyCategories.begin(), options.onlyCategories.end(), cat) != options.onlyCategories.end();
    };
    // The sample for the scans that need one: all rows when the table is small enough.
    if (c.rows > options.sampleRows) {
        EDA_RETURN_IF_ERROR(data::executeStatement(conn, "CREATE OR REPLACE TEMP TABLE " + std::string(kSample) + " AS SELECT * FROM " + c.rel + " USING SAMPLE reservoir(" +
                                                             std::to_string(options.sampleRows) + " ROWS) REPEATABLE (" + std::to_string(options.seed) + ")", exec));
        c.sample = kSample;
        c.sampleRows = options.sampleRows;
        c.sampled = true;
    } else {
        c.sample = c.rel;
        c.sampleRows = c.rows;
    }
    struct Cleanup {
        Connection& conn;
        bool on;
        ~Cleanup() {
            if (on) (void)data::executeStatement(conn, "DROP TABLE IF EXISTS " + std::string(kSample));
        }
    } cleanup{conn, c.sampled};

    // Steps in run order; the fraction is the share of steps done.
    std::vector<std::pair<std::string, std::function<Status()>>> steps;
    std::vector<std::pair<std::string, double>> missing;
    rules::RuleRun ruleRun;
    steps.push_back({"rules", [&]() -> Status {
                         if (options.precomputedRules) {
                             ruleRun = *options.precomputedRules;
                         } else {
                             auto r = rules::runRules(conn, info, options.rules, exec);
                             if (!r) return r.status();
                             ruleRun = std::move(*r);
                         }
                         const bool hasTarget = !c.roles.target.empty();
                         for (const auto& s : ruleRun.suggestions) {
                             const auto [cat, check] = ruleCategory(s.kind, hasTarget);
                             if (!want(cat)) continue;
                             Finding f = make(cat, check, ruleSeverity(s.severity), s.column.empty() ? std::vector<std::string>{} : std::vector<std::string>{s.column}, s.title);
                             f.evidence = c.ev(false, "data check " + s.kind);
                             f.evidence.rowsUsed = s.rowsUsed ? s.rowsUsed : c.rows;
                             f.evidence.numbers = {{"rows_affected", double(s.rowsAffected)}};
                             f.evidence.text = s.evidence;
                             f.affectedShare = s.rowsUsed ? double(s.rowsAffected) / double(s.rowsUsed) : c.rows ? double(s.rowsAffected) / double(c.rows) : 0;
                             f.predicateTemplate = s.predicateTemplate == rules::kWholeColumn ? "" : s.predicateTemplate;
                             f.action = ruleAction(s);
                             c.add(std::move(f));
                             out.findings.back().id += "/" + s.id;  // several findings of one rule and column stay apart
                         }
                         for (const auto& na : ruleRun.notApplicable) out.notApplicable.push_back("rules/" + na);
                         return Status::ok();
                     }});
    if (want("structure")) {
        steps.push_back({"structure", [&] { return checkShape(c); }});
        steps.push_back({"structure", [&] { return checkInferredTypes(c); }});
        steps.push_back({"structure", [&] { return checkKeys(c); }});
        steps.push_back({"structure", [&] { return checkDerivable(c); }});
    }
    std::size_t missingStep = SIZE_MAX;  // the step that finds the missing-value columns later steps read
    if (want("completeness")) {
        missingStep = steps.size();
        steps.push_back({"completeness", [&]() -> Status {
                             auto m = missingColumns(c, 24);
                             if (!m) return m.status();
                             missing = std::move(*m);
                             return checkMissingRows(c);
                         }});
        steps.push_back({"completeness", [&] { return checkMissingBySlice(c, missing, false); }});
        steps.push_back({"completeness", [&] { return checkMissingBySlice(c, missing, true); }});
        steps.push_back({"completeness", [&] { return checkMissingTogether(c, missing); }});
        steps.push_back({"completeness", [&] { return checkMissingNotAtRandom(c, missing); }});
        steps.push_back({"completeness", [&] { return checkPlaceholders(c); }});
    }
    if (want("validity")) {
        steps.push_back({"validity", [&] { return checkRareCategories(c); }});
        steps.push_back({"validity", [&] { return checkDates(c); }});
        steps.push_back({"validity", [&] { return checkNegatives(c); }});
    }
    if (want("consistency")) {
        steps.push_back({"consistency", [&] { return checkStartEnd(c); }});
        steps.push_back({"consistency", [&] { return checkTimeOrder(c); }});
        steps.push_back({"consistency", [&] { return checkScaleBreak(c); }});
    }
    if (want("distributions")) steps.push_back({"distributions", [&] { return checkDistributions(c); }});
    if (want("relationships") || want("target_leakage")) steps.push_back({"relationships", [&] { return checkRelationships(c, out.associations); }});
    if (want("target_leakage")) steps.push_back({"target_leakage", [&] { return checkTarget(c, out.associations); }});
    if (want("time_series")) steps.push_back({"time_series", [&] { return checkTimeSeries(c); }});
    if (want("text")) steps.push_back({"text", [&] { return checkText(c); }});
    if (want("privacy")) steps.push_back({"privacy", [&] { return checkPrivacy(c); }});
    if (want("drift")) steps.push_back({"drift", [&] { return checkDrift(c); }});
    out.stepsTotal = int(steps.size());
    const std::size_t resumed = options.resumeFrom ? std::size_t(std::clamp(options.resumeStepsDone, 0, int(steps.size()))) : 0;
    if (options.resumeFrom) {  // v1.5 Z1b: the finished steps' results come from the checkpoint
        out.findings = options.resumeFrom->findings;
        out.notApplicable = options.resumeFrom->notApplicable;
        out.categoriesRun = options.resumeFrom->categoriesRun;
        out.associations = options.resumeFrom->associations;
        out.stepsDone = int(resumed);
    }
    for (std::size_t i = 0; i < steps.size(); ++i) {
        if (exec.token && exec.token->isCancelled()) {
            out.complete = false;
            break;
        }
        if (i < resumed) {
            if (i == missingStep && c.rows > 0) {  // later completeness steps read these columns
                auto m = missingColumns(c, 24);
                if (!m) return m.status();
                missing = std::move(*m);
            }
            continue;
        }
        if (options.waitIfPaused) options.waitIfPaused();
        if (exec.token && exec.token->isCancelled()) {
            out.complete = false;
            break;
        }
        if (c.rows == 0 && steps[i].first != "structure") {  // an empty table: the shape says it all
            out.stepsDone = int(i + 1);
            continue;
        }
        const auto stepStart = std::chrono::steady_clock::now();
        Status st = steps[i].second();
        out.stepMs.push_back({steps[i].first + " #" + std::to_string(i), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stepStart).count()});
        if (!st.isOk()) {
            if (st.code() == ErrorCode::Cancelled) {
                out.complete = false;
                break;
            }
            return st;
        }
        const std::string& cat = steps[i].first;
        if (cat != "rules" && std::find(out.categoriesRun.begin(), out.categoriesRun.end(), cat) == out.categoriesRun.end()) out.categoriesRun.push_back(cat);
        out.stepsDone = int(i + 1);
        if (options.onCheckpoint) options.onCheckpoint(out.stepsDone, out);
        if (progress) progress(cat, double(i + 1) / double(steps.size()), out.findings);
    }
    for (auto& f : out.findings) f.score = rankScore(f);
    std::stable_sort(out.findings.begin(), out.findings.end(), [](const Finding& a, const Finding& b) { return a.score > b.score; });
    // one finding per id (two rules can describe the same thing): keep the higher ranked
    std::set<std::string> seen;
    out.findings.erase(std::remove_if(out.findings.begin(), out.findings.end(), [&](const Finding& f) { return !seen.insert(f.id).second; }), out.findings.end());
    out.healthScore = healthScore(out.findings);
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return out;
}

}  // namespace eda::analytics::audit
