#include "data/transform/Join.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

namespace eda::data::transform {
namespace {

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "join: " + msg}; }
std::string q(const std::string& s) { return quoteIdentifier(s); }

const ColumnInfo* findColumn(const DatasetInfo& d, const std::string& name) {
    for (const auto& c : d.columns)
        if (c.name == name) return &c;
    return nullptr;
}

bool isFloat(const std::string& t) { return t == "DOUBLE" || t == "FLOAT" || t == "REAL"; }

// What a column holds, for comparing keys; "" = cannot be a key (lists, structs, ...).
std::string kindOf(const std::string& t) {
    if (t.ends_with("]")) return {};  // a list
    for (const char* p : {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT", "UINTEGER", "UBIGINT", "UHUGEINT"})
        if (t == p) return "a number";
    if (isFloat(t) || t.starts_with("DECIMAL")) return "a number";
    if (t == "VARCHAR" || t.starts_with("ENUM")) return "text";
    if (t == "TIMESTAMP WITH TIME ZONE") return "a time with a time zone";
    if (t.starts_with("TIMESTAMP")) return "a time without a time zone";
    if (t == "DATE") return "a date";
    if (t == "TIME") return "a time of day";
    if (t == "BOOLEAN") return "true or false";
    if (t == "UUID") return "a UUID";
    return {};
}

// DuckDB compares column names without case.
std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string thousands(std::uint64_t n) {
    std::string s = std::to_string(n), out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i && (s.size() - i) % 3 == 0) out += ',';
        out += s[i];
    }
    return out;
}

// "12 rows (3.4%) of orders"
std::string share(std::uint64_t n, const JoinSide& side, const DatasetInfo& d) {
    const double p = side.rows ? 100.0 * static_cast<double>(n) / static_cast<double>(side.rows) : 0.0;
    char pct[32];
    std::snprintf(pct, sizeof pct, "%.1f", p);
    return thousands(n) + (n == 1 ? " row (" : " rows (") + (p > 0 && p < 0.1 ? "under 0.1" : pct) + "%) of " + d.name;
}

bool pairAsDouble(const std::pair<std::string, std::string>& key, const DatasetInfo& left, const DatasetInfo& right) {
    return isFloat(findColumn(left, key.first)->type) || isFloat(findColumn(right, key.second)->type);
}

// Key `i` of one side. When one column of the pair is floating point, both are compared as DOUBLE
// and NaN is a missing key, so the preview and the join agree on which keys are equal.
std::string keySql(const JoinSpec& spec, std::size_t i, bool isLeft, const DatasetInfo& left, const DatasetInfo& right) {
    const std::string column = q(isLeft ? spec.keys[i].first : spec.keys[i].second);
    std::string sql = column;
    if (pairAsDouble(spec.keys[i], left, right)) {
        const std::string v = "CAST(" + column + " AS DOUBLE)";
        sql = "CASE WHEN isnan(" + v + ") THEN NULL ELSE " + v + " END";
    }
    return sql + " AS k" + std::to_string(i);
}

std::string onSql(std::size_t keys) {
    std::string on;
    for (std::size_t i = 0; i < keys; ++i) {
        const std::string k = "k" + std::to_string(i);
        on += (i ? " AND l." : "l.") + k + " = r." + k;
    }
    return on;
}

std::vector<std::string> joinWarnings(const JoinSpec& spec, const DatasetInfo& left, const DatasetInfo& right, const JoinPreview& p) {
    std::vector<std::string> w;
    if (p.matches == 0)
        w.push_back("No rows match. Check that these are the right key columns and that their values are written the same way.");
    if (p.cardinality == JoinCardinality::ManyToMany)
        w.push_back("Many-to-many: on both sides there are rows that match several rows, so rows can multiply. Often a key column is missing.");
    if (p.left.repeated > 0)
        w.push_back(share(p.left.repeated, p.left, left) + " match several rows of " + right.name +
                    " and appear more than once; sums and averages of their values count them each time.");
    const auto unmatched = [&](const JoinSide& side, const DatasetInfo& d, const DatasetInfo& other, bool keep) {
        const std::uint64_t n = side.rows - side.matched;
        if (n > 0) w.push_back(share(n, side, d) + " without a match: " + (keep ? "the columns of " + other.name + " are empty there." : "left out."));
    };
    unmatched(p.left, left, right, spec.type == "left" || spec.type == "full");
    unmatched(p.right, right, left, spec.type == "right" || spec.type == "full");
    if (p.left.missingKey > 0) w.push_back(share(p.left.missingKey, p.left, left) + " with a missing key, which never matches.");
    if (p.right.missingKey > 0) w.push_back(share(p.right.missingKey, p.right, right) + " with a missing key, which never matches.");
    for (const auto& key : spec.keys) {
        if (pairAsDouble(key, left, right))
            w.push_back(key.first + " = " + key.second +
                        " compares decimal numbers: they match only when they are exactly equal (whole numbers above 9,007,199,254,740,992 are rounded).");
    }
    return w;
}

bool isTimeKind(const std::string& kind) {
    return kind == "a time with a time zone" || kind == "a time without a time zone" || kind == "a date";
}

Status validateAsOf(const JoinSpec& spec, const DatasetInfo& left, const DatasetInfo& right) {
    const AsOfSpec& a = *spec.asof;
    if (spec.type != "left" && spec.type != "inner") return bad("a join by time keeps all rows of the dataset (left) or only those with a match (inner)");
    if (spec.keys.size() + 1 > static_cast<std::size_t>(kMaxJoinKeys)) return bad("at most " + std::to_string(kMaxJoinKeys - 1) + " pairs of key columns besides the time");
    if (a.direction != "backward" && a.direction != "forward") return bad("unknown direction '" + a.direction + "'");
    if (!(a.toleranceSeconds >= 0) || !std::isfinite(a.toleranceSeconds)) return bad("the time limit cannot be negative");
    const ColumnInfo* l = findColumn(left, a.leftTime);
    const ColumnInfo* r = findColumn(right, a.rightTime);
    if (!l) return bad(left.name + " has no column '" + a.leftTime + "'");
    if (!r) return bad(right.name + " has no column '" + a.rightTime + "'");
    for (const ColumnInfo* c : {l, r})
        if (!isTimeKind(kindOf(c->type))) return bad("'" + c->name + "' (" + c->type + ") is not a date or time");
    if (kindOf(l->type) != kindOf(r->type))
        return bad("'" + a.leftTime + "' is " + kindOf(l->type) + ", but '" + a.rightTime + "' is " + kindOf(r->type) +
                   "; the two must be the same kind (import one of them again with a time zone, or without)");
    JoinSpec eq = spec;  // the equality keys follow the rules of any join
    eq.asof.reset();
    eq.type = "left";
    if (eq.keys.empty()) return Status::ok();
    return validateJoinSpec(eq, left, right);
}

std::string duration(double seconds) {
    seconds = std::abs(seconds);
    char b[48];
    if (seconds < 90) std::snprintf(b, sizeof b, "%.0f s", seconds);
    else if (seconds < 5400) std::snprintf(b, sizeof b, "%.0f min", seconds / 60);
    else if (seconds < 172800) std::snprintf(b, sizeof b, "%.1f h", seconds / 3600);
    else std::snprintf(b, sizeof b, "%.1f days", seconds / 86400);
    std::string out = b;
    const auto dot = out.find(".0 ");
    if (dot != std::string::npos) out.erase(dot, 2);
    return out;
}

// One side of an as-of join: the row position rn, all columns c0.., the equality keys k0.. and the time kt.
std::string asofSide(const JoinSpec& spec, const DatasetInfo& d, bool isLeft, const DatasetInfo& left, const DatasetInfo& right, bool allColumns) {
    std::string sql = "SELECT row_number() OVER () AS rn";
    if (allColumns)
        for (std::size_t i = 0; i < d.columns.size(); ++i) sql += ", " + q(d.columns[i].name) + " AS c" + std::to_string(i);
    for (std::size_t i = 0; i < spec.keys.size(); ++i) sql += ", " + keySql(spec, i, isLeft, left, right);
    return sql + ", " + q(isLeft ? spec.asof->leftTime : spec.asof->rightTime) + " AS kt FROM " + d.relation;
}

// A right row that shares group and time with an earlier one is dropped (which of them would be matched is not defined).
std::string asofRight(const JoinSpec& spec, const std::string& all) {
    std::string part;
    for (std::size_t i = 0; i < spec.keys.size(); ++i) part += "k" + std::to_string(i) + ", ";
    return "SELECT * FROM " + all + " QUALIFY row_number() OVER (PARTITION BY " + part + "kt ORDER BY rn) = 1";
}

std::string asofOn(const JoinSpec& spec) {
    std::string on = spec.keys.empty() ? "" : onSql(spec.keys.size()) + " AND ";
    return on + (spec.asof->direction == "forward" ? "l.kt <= r.kt" : "l.kt >= r.kt");
}

bool asofIsDate(const JoinSpec& spec, const DatasetInfo& left) { return findColumn(left, spec.asof->leftTime)->type == "DATE"; }

// Seconds from the matched row to the row (negative for "forward").
std::string asofGap(bool dates) { return dates ? "(CAST(l.kt - r.kt AS DOUBLE) * 86400)" : "(epoch(l.kt) - epoch(r.kt))"; }

std::string asofOk(const JoinSpec& spec, bool dates) {
    std::string ok = "r.rn IS NOT NULL";
    if (spec.asof->toleranceSeconds > 0) {
        char b[64];
        std::snprintf(b, sizeof b, "%.17g", spec.asof->toleranceSeconds);
        ok += " AND abs(" + asofGap(dates) + ") <= " + b;
    }
    return ok;
}

Result<std::string> asofSelectSql(const JoinSpec& spec, const DatasetInfo& left, const DatasetInfo& right) {
    const bool dates = asofIsDate(spec, left);
    const std::string ok = asofOk(spec, dates);
    std::set<std::string> taken;
    std::string out;
    for (std::size_t i = 0; i < left.columns.size(); ++i) {
        out += (i ? ", l.c" : "l.c") + std::to_string(i) + " AS " + q(left.columns[i].name);
        taken.insert(lower(left.columns[i].name));
    }
    for (std::size_t j = 0; j < right.columns.size(); ++j) {
        std::string name = right.columns[j].name;
        if (std::any_of(spec.keys.begin(), spec.keys.end(), [&](const auto& k) { return k.second == name; })) continue;
        while (!taken.insert(lower(name)).second) name += "_right";
        out += ", CASE WHEN " + ok + " THEN r.c" + std::to_string(j) + " END AS " + q(name);
    }
    return "SELECT " + out + " FROM (" + asofSide(spec, left, true, left, right, true) + ") AS l ASOF LEFT JOIN (" +
           asofRight(spec, "(" + asofSide(spec, right, false, left, right, true) + ")") + ") AS r ON " + asofOn(spec) +
           (spec.type == "inner" ? " WHERE " + ok : std::string()) + " ORDER BY l.rn";
}

Result<JoinPreview> previewAsOf(Connection& conn, const JoinSpec& spec, const DatasetInfo& left, const DatasetInfo& right, const ExecuteOptions& exec) {
    const bool dates = asofIsDate(spec, left);
    std::string complete = "kt IS NOT NULL";
    for (std::size_t i = 0; i < spec.keys.size(); ++i) complete += " AND k" + std::to_string(i) + " IS NOT NULL";
    const std::string ok = asofOk(spec, dates);
    const std::string sql =
        "WITH __l AS MATERIALIZED (" + asofSide(spec, left, true, left, right, false) + "), __ra AS MATERIALIZED (" +
        asofSide(spec, right, false, left, right, false) + "), __r AS MATERIALIZED (" + asofRight(spec, "__ra") +
        "), __m AS MATERIALIZED (SELECT r.rn AS rrn, " + asofGap(dates) + " AS gap, (" + ok + ") AS ok FROM __l l ASOF JOIN __r r ON " +
        asofOn(spec) + ") SELECT concat_ws(',', (SELECT count(*) FROM __l), (SELECT count(*) FROM __ra), "
        "(SELECT count(*) FROM __l WHERE " + complete + "), (SELECT count(*) FROM __ra WHERE " + complete + "), "
        "(SELECT count(*) FROM __r WHERE " + complete + "), count(*), count(*) FILTER (ok), count(DISTINCT rrn) FILTER (ok), "
        "coalesce(median(gap), 0), coalesce(max(abs(gap)), 0)) FROM __m";
    EDA_ASSIGN_OR_RETURN(std::string text, queryString(conn, sql, exec));
    unsigned long long v[8] = {};
    double median = 0, widest = 0;
    if (sscanf_s(text.c_str(), "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%lf,%lf", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &median,
                 &widest) != 10)
        return Status{ErrorCode::Internal, "join preview: unexpected result '" + text + "'"};
    // v: left rows, right rows, left complete, right complete, right used-able (after ties), candidates, matched, right rows used
    JoinPreview p;
    p.left = {v[0], v[0] - v[2], v[6], 0};
    p.right = {v[1], v[1] - v[3], v[7], 0};
    p.matches = v[6];
    p.resultRows = spec.type == "inner" ? v[6] : v[0];
    p.medianGapSeconds = median;
    p.cardinality = v[6] == 0 ? JoinCardinality::NoMatch : v[7] < v[6] ? JoinCardinality::ManyToOne : JoinCardinality::OneToOne;
    const double tol = spec.asof->toleranceSeconds;
    std::vector<std::string>& w = p.warnings;
    if (p.matches == 0)
        w.push_back("No row of " + left.name + " has a row of " + right.name + (spec.asof->direction == "forward" ? " at or after it" : " at or before it") +
                    (tol > 0 ? " within " + duration(tol) : std::string()) +
                    ". Check the time columns, their time zones and the time limit.");
    else if (p.left.rows > p.left.matched)
        w.push_back(share(p.left.rows - p.left.matched, p.left, left) + " without a match: " +
                    (spec.type == "inner" ? "left out." : "the columns of " + right.name + " are empty there."));
    if (p.left.missingKey > 0) w.push_back(share(p.left.missingKey, p.left, left) + " with a missing time or key, which never matches.");
    if (p.right.missingKey > 0) w.push_back(share(p.right.missingKey, p.right, right) + " with a missing time or key, which is never used.");
    if (v[3] > v[4]) w.push_back(share(v[3] - v[4], p.right, right) + " have the same time (and key) as an earlier row and are not used.");
    if (p.matches > 0 && tol == 0 && widest > 86400)
        w.push_back("There is no time limit, so some rows are matched to a row up to " + duration(widest) + " away. Set a time limit to avoid that.");
    const double gap = std::abs(median), rest = std::fmod(gap, 1800.0);
    if (p.matches > 0 && gap >= 1800 && (rest <= 60 || rest >= 1740))
        w.push_back("The matched row is typically " + duration(gap) + " away, a round number of half hours. A difference in time zones between the two datasets looks like this.");
    for (const auto& [d, column] : {std::pair{&left, spec.asof->leftTime}, std::pair{&right, spec.asof->rightTime}}) {
        EDA_ASSIGN_OR_RETURN(std::vector<std::string> notes, diagnoseTimeColumn(conn, *d, column, exec));
        for (auto& n : notes) w.push_back(std::move(n));
    }
    return p;
}

}  // namespace

bool joinKeyTypesMatch(const std::string& leftType, const std::string& rightType) {
    const std::string kind = kindOf(leftType);
    return !kind.empty() && kind == kindOf(rightType);
}

Status validateJoinSpec(const JoinSpec& spec, const DatasetInfo& left, const DatasetInfo& right) {
    if (spec.asof) return validateAsOf(spec, left, right);
    if (spec.type != "inner" && spec.type != "left" && spec.type != "right" && spec.type != "full")
        return bad("unknown kind of join '" + spec.type + "'");
    if (spec.keys.empty()) return bad("choose at least one pair of key columns");
    if (spec.keys.size() > static_cast<std::size_t>(kMaxJoinKeys)) return bad("at most " + std::to_string(kMaxJoinKeys) + " pairs of key columns");
    std::set<std::string> seenLeft, seenRight;
    for (const auto& [a, b] : spec.keys) {
        const ColumnInfo* l = findColumn(left, a);
        const ColumnInfo* r = findColumn(right, b);
        if (!l) return bad(left.name + " has no column '" + a + "'");
        if (!r) return bad(right.name + " has no column '" + b + "'");
        if (!seenLeft.insert(a).second) return bad("'" + a + "' of " + left.name + " is used twice");
        if (!seenRight.insert(b).second) return bad("'" + b + "' of " + right.name + " is used twice");
        for (const ColumnInfo* c : {l, r})
            if (kindOf(c->type).empty()) return bad("'" + c->name + "' (" + c->type + ") cannot be a key");
        if (!joinKeyTypesMatch(l->type, r->type))
            return bad("'" + a + "' is " + kindOf(l->type) + ", but '" + b + "' is " + kindOf(r->type) +
                       "; import one of them again with the type of the other");
    }
    return Status::ok();
}

Result<std::string> joinSelectSql(const JoinSpec& spec, const DatasetInfo& left, const DatasetInfo& right) {
    if (Status st = validateJoinSpec(spec, left, right); !st.isOk()) return st;
    if (spec.asof) return asofSelectSql(spec, left, right);
    // Inside the query the columns are c0, c1, ..., the keys k0, k1, ... and the row position rn, so
    // any column name is safe. The position is not rowid: linked datasets are views and have none.
    const auto side = [&](const DatasetInfo& d, bool isLeft) {
        std::string sql = "(SELECT row_number() OVER () AS rn";
        for (std::size_t i = 0; i < d.columns.size(); ++i) sql += ", " + q(d.columns[i].name) + " AS c" + std::to_string(i);
        for (std::size_t i = 0; i < spec.keys.size(); ++i) sql += ", " + keySql(spec, i, isLeft, left, right);
        return sql + " FROM " + d.relation + ")";
    };
    const bool rightOnlyRows = spec.type == "right" || spec.type == "full";
    std::set<std::string> taken;
    std::string out;
    for (std::size_t i = 0; i < left.columns.size(); ++i) {
        const std::string& name = left.columns[i].name;
        std::string value = "l.c" + std::to_string(i);
        for (const auto& [a, b] : spec.keys) {
            if (!rightOnlyRows || a != name) continue;
            for (std::size_t j = 0; j < right.columns.size(); ++j)
                if (right.columns[j].name == b) value = "CASE WHEN l.rn IS NULL THEN r.c" + std::to_string(j) + " ELSE " + value + " END";
        }
        out += (i ? ", " : "") + value + " AS " + q(name);
        taken.insert(lower(name));
    }
    for (std::size_t j = 0; j < right.columns.size(); ++j) {
        std::string name = right.columns[j].name;
        if (std::any_of(spec.keys.begin(), spec.keys.end(), [&](const auto& k) { return k.second == name; })) continue;
        while (!taken.insert(lower(name)).second) name += "_right";
        out += ", r.c" + std::to_string(j) + " AS " + q(name);
    }
    const std::string kind = spec.type == "inner" ? "INNER" : spec.type == "left" ? "LEFT" : spec.type == "right" ? "RIGHT" : "FULL";
    return "SELECT " + out + " FROM " + side(left, true) + " AS l " + kind + " JOIN " + side(right, false) + " AS r ON " +
           onSql(spec.keys.size()) + " ORDER BY l.rn NULLS LAST, r.rn NULLS LAST";
}

Result<JoinPreview> previewJoin(Connection& conn, const JoinSpec& spec, const DatasetInfo& left, const DatasetInfo& right,
                                const ExecuteOptions& exec) {
    if (Status st = validateJoinSpec(spec, left, right); !st.isOk()) return st;
    if (spec.asof) return previewAsOf(conn, spec, left, right, exec);
    // Rows per key on each side; rows with a missing key are not in it.
    const auto side = [&](const DatasetInfo& d, bool isLeft) {
        std::string keys, names, present;
        for (std::size_t i = 0; i < spec.keys.size(); ++i) {
            const std::string k = "k" + std::to_string(i);
            keys += (i ? ", " : "") + keySql(spec, i, isLeft, left, right);
            names += (i ? ", " : "") + k;
            present += (i ? " AND " : "") + k + " IS NOT NULL";
        }
        return "(SELECT " + names + ", count(*) AS n FROM (SELECT " + keys + " FROM " + d.relation + ") WHERE " + present + " GROUP BY " +
               names + ")";
    };
    // The names of the CTEs must not hide a table. The number of pairs is cut off at 10^18, so that it fits.
    const std::string sql =
        "WITH __join_left AS MATERIALIZED " + side(left, true) + ", __join_right AS MATERIALIZED " + side(right, false) +
        ", __join_pairs AS (SELECT l.n AS ln, r.n AS rn FROM __join_left l JOIN __join_right r ON " + onSql(spec.keys.size()) +
        ") SELECT concat_ws(',', (SELECT count(*) FROM " + left.relation + "), (SELECT count(*) FROM " + right.relation +
        "), (SELECT coalesce(sum(n), 0) FROM __join_left), (SELECT coalesce(sum(n), 0) FROM __join_right), coalesce(sum(ln), 0), coalesce(sum(rn), 0), "
        "coalesce(sum(ln) FILTER (rn > 1), 0), coalesce(sum(rn) FILTER (ln > 1), 0), "
        "least(coalesce(sum(CAST(ln AS HUGEINT) * rn), 0), 1000000000000000000::HUGEINT)) FROM __join_pairs";
    EDA_ASSIGN_OR_RETURN(std::string text, queryString(conn, sql, exec));
    unsigned long long v[9] = {};
    if (sscanf_s(text.c_str(), "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7],
                 &v[8]) != 9)
        return Status{ErrorCode::Internal, "join preview: unexpected result '" + text + "'"};
    JoinPreview p;
    p.left = {v[0], v[0] - v[2], v[4], v[6]};
    p.right = {v[1], v[1] - v[3], v[5], v[7]};
    p.matches = v[8];
    p.resultRows = p.matches;
    if (spec.type == "left" || spec.type == "full") p.resultRows += p.left.rows - p.left.matched;
    if (spec.type == "right" || spec.type == "full") p.resultRows += p.right.rows - p.right.matched;
    if (p.matches > 0) {
        const bool leftRepeats = p.left.repeated > 0, rightRepeats = p.right.repeated > 0;
        p.cardinality = leftRepeats && rightRepeats ? JoinCardinality::ManyToMany
                        : leftRepeats               ? JoinCardinality::OneToMany
                        : rightRepeats              ? JoinCardinality::ManyToOne
                                                    : JoinCardinality::OneToOne;
    }
    p.warnings = joinWarnings(spec, left, right, p);
    return p;
}

Result<std::vector<std::string>> diagnoseTimeColumn(Connection& conn, const DatasetInfo& d, const std::string& column, const ExecuteOptions& exec) {
    const ColumnInfo* c = findColumn(d, column);
    if (!c || kindOf(c->type) != "a time without a time zone") return std::vector<std::string>{};
    // Distinct stamps in order; the usual step is the median. In local time a clock change makes one
    // step exactly one hour longer (spring: an hour is skipped).
    const std::string col = q(column);
    const std::string sql =
        "WITH s AS (SELECT DISTINCT epoch(" + col + ") AS t FROM " + d.relation + " WHERE " + col +
        " IS NOT NULL), d AS (SELECT t - lag(t) OVER (ORDER BY t) AS step FROM s), m AS (SELECT median(step) AS m FROM d) "
        "SELECT concat_ws(',', coalesce(any_value(m.m), 0), count(*) FILTER (WHERE d.step = m.m + 3600)) FROM d, m";
    EDA_ASSIGN_OR_RETURN(std::string text, queryString(conn, sql, exec));
    double usual = 0;
    unsigned long long jumps = 0;
    if (sscanf_s(text.c_str(), "%lf,%llu", &usual, &jumps) != 2) return Status{ErrorCode::Internal, "time check: unexpected result '" + text + "'"};
    std::vector<std::string> out;
    if (usual > 0 && usual <= 3600 && jumps > 0)
        out.push_back(d.name + ": " + column + " has no time zone, and in " + thousands(jumps) + (jumps == 1 ? " place" : " places") +
                      " the step is exactly one hour longer than the usual " + duration(usual) +
                      ". That is what the clock change to summer time looks like in local time (it could also be a gap in the data). "
                      "Matching it with times in UTC would be an hour off for part of the year.");
    return out;
}

}  // namespace eda::data::transform
