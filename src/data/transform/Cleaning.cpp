#include "data/transform/Cleaning.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>

namespace eda::data::transform {
namespace {

constexpr char kSep = '\x1f';  // unit separator between values returned in one string
const std::string kSepLit = std::string("'") + kSep + "'";

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "clean column: " + msg}; }
std::string q(const std::string& s) { return quoteIdentifier(s); }

const ColumnInfo* findColumn(const DatasetInfo& base, const std::string& name) {
    for (const auto& c : base.columns)
        if (c.name == name) return &c;
    return nullptr;
}

bool isNumericType(const std::string& t) {
    for (const char* p : {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT", "UINTEGER", "UBIGINT", "FLOAT", "DOUBLE", "REAL"})
        if (t == p) return true;
    return t.rfind("DECIMAL", 0) == 0;
}

std::string num(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}
std::string shown(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.4g", v);
    return b;
}
std::string thousands(std::uint64_t n) {
    std::string s = std::to_string(n), out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i && (s.size() - i) % 3 == 0) out += ',';
        out += s[i];
    }
    return out;
}

bool parseNumber(const std::string& s, double& out) {
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && end != s.c_str() && *end == '\0' && std::isfinite(out);
}

// value in base unit = x * scale + offset
struct Unit {
    const char* kind;
    const char* name;
    double scale, offset;
};
const Unit kUnits[] = {
    {"temperature", "°C", 1, 0},
    {"temperature", "°F", 5.0 / 9.0, -160.0 / 9.0},
    {"temperature", "K", 1, -273.15},
    {"speed", "m/s", 1, 0},
    {"speed", "km/h", 1 / 3.6, 0},
    {"speed", "mph", 0.44704, 0},
    {"speed", "knots", 1852.0 / 3600.0, 0},
    {"power", "W", 0.001, 0},
    {"power", "kW", 1, 0},
    {"power", "MW", 1000, 0},
    {"length", "mm", 0.001, 0},
    {"length", "cm", 0.01, 0},
    {"length", "m", 1, 0},
    {"length", "km", 1000, 0},
    {"length", "in", 0.0254, 0},
    {"length", "ft", 0.3048, 0},
    {"length", "mi", 1609.344, 0},
    {"mass", "g", 0.001, 0},
    {"mass", "kg", 1, 0},
    {"mass", "t", 1000, 0},
    {"mass", "lb", 0.45359237, 0},
    {"pressure", "Pa", 1, 0},
    {"pressure", "hPa", 100, 0},
    {"pressure", "kPa", 1000, 0},
    {"pressure", "bar", 100000, 0},
    {"pressure", "psi", 6894.757293168, 0},
    {"angle", "deg", 1, 0},
    {"angle", "rad", 180.0 / 3.14159265358979323846, 0},
    {"duration", "s", 1, 0},
    {"duration", "min", 60, 0},
    {"duration", "h", 3600, 0},
    {"duration", "day", 86400, 0},
    {"share", "fraction", 1, 0},
    {"share", "%", 0.01, 0},
};

const Unit* findUnit(const std::string& name) {
    for (const auto& u : kUnits)
        if (name == u.name) return &u;
    return nullptr;
}

// The expression that turns a value x (a SQL expression) of unit `from` into unit `to`: x * a + b.
std::string unitExpr(const std::string& x, const Unit& from, const Unit& to) {
    const double a = from.scale / to.scale, b = (from.offset - to.offset) / to.scale;
    return "(CAST(" + x + " AS DOUBLE) * (" + num(a) + ") + (" + num(b) + "))";
}

std::string numberList(const std::vector<std::string>& values, bool numeric) {
    std::string out;
    for (const auto& v : values) {
        double d = 0;
        out += (out.empty() ? "" : ", ") + (numeric && parseNumber(v, d) ? num(d) : quoteLiteral(v));
    }
    return out;
}

// SQL: is the value of column c a listed sentinel? (NULL is not)
std::string sentinelPredicate(const CleanSpec& s, const ColumnInfo& col) {
    const bool numeric = isNumericType(col.type);
    return (numeric ? "CAST(" + q(s.column) + " AS DOUBLE)" : "CAST(" + q(s.column) + " AS VARCHAR)") + " IN (" + numberList(s.values, numeric) + ")";
}

std::string outlierPredicate(const CleanSpec& s, const std::string& x) {
    if (s.method == "zscore") return "abs(" + x + " - st.m) > " + num(s.k) + " * st.sd";
    return "(" + x + " < st.q1 - " + num(s.k) + " * (st.q3 - st.q1) OR " + x + " > st.q3 + " + num(s.k) + " * (st.q3 - st.q1))";
}

std::string outlierStats(const CleanSpec& s, const std::string& rel) {
    const std::string x = "CAST(" + q(s.column) + " AS DOUBLE)";
    const std::string ok = "(CASE WHEN isfinite(" + x + ") THEN " + x + " END)";
    return "(SELECT quantile_cont(" + ok + ", 0.25) AS q1, quantile_cont(" + ok + ", 0.75) AS q3, avg(" + ok + ") AS m, stddev_samp(" + ok + ") AS sd FROM " + rel + ") AS st";
}

}  // namespace

std::string outlierColumnName(const std::string& column) { return column + "_outlier"; }

const std::vector<UnitGroup>& unitGroups() {
    static const std::vector<UnitGroup> groups = [] {
        std::vector<UnitGroup> out;
        for (const auto& u : kUnits) {
            if (out.empty() || out.back().kind != u.kind) out.push_back({u.kind, {}});
            out.back().units.push_back(u.name);
        }
        return out;
    }();
    return groups;
}

Status validateCleanSpec(const CleanSpec& s, const DatasetInfo& base) {
    if (s.column.empty()) return bad("choose a column");
    const ColumnInfo* col = findColumn(base, s.column);
    if (!col) return bad("the dataset has no column '" + s.column + "'");
    const bool numeric = isNumericType(col->type), text = col->type == "VARCHAR";
    if (s.action == "sentinel") {
        if (!numeric && !text) return bad("'" + s.column + "' is " + col->type + ", not a number or a text");
        if (s.values.empty()) return bad("list at least one value to treat as missing");
        if (s.values.size() > std::size_t(kMaxSentinels)) return bad("at most " + std::to_string(kMaxSentinels) + " values");
        double d = 0;
        for (const auto& v : s.values)
            if (numeric && !parseNumber(v, d)) return bad("'" + v + "' is not a number");
        return Status::ok();
    }
    if (s.action == "unit") {
        if (!numeric) return bad("'" + s.column + "' is " + col->type + ", not numeric");
        const Unit* a = findUnit(s.fromUnit);
        const Unit* b = findUnit(s.toUnit);
        if (!a) return bad("choose the unit the values are in now");
        if (!b) return bad("choose the unit to convert to");
        if (std::string(a->kind) != b->kind) return bad("'" + s.fromUnit + "' (" + a->kind + ") cannot be converted to '" + s.toUnit + "' (" + b->kind + ")");
        if (a == b) return bad("the two units are the same");
        return Status::ok();
    }
    if (s.action == "outlier_flag") {
        if (!numeric) return bad("'" + s.column + "' is " + col->type + ", not numeric");
        if (s.method != "iqr" && s.method != "zscore") return bad("the method is iqr or zscore");
        if (!(s.k > 0) || !std::isfinite(s.k)) return bad("the factor must be a positive number");
        if (findColumn(base, outlierColumnName(s.column))) return bad("the dataset already has a column '" + outlierColumnName(s.column) + "'");
        return Status::ok();
    }
    if (s.action == "spelling") {
        if (!text) return bad("'" + s.column + "' is " + col->type + ", not a text");
        if (s.mapping.empty()) return bad("list at least one spelling to replace");
        if (s.mapping.size() > std::size_t(kMaxSpellings)) return bad("at most " + std::to_string(kMaxSpellings) + " spellings");
        std::set<std::string> from;
        for (const auto& [a, b] : s.mapping) {
            if (!from.insert(a).second) return bad("'" + a + "' is listed twice");
            if (a == b) return bad("'" + a + "' is replaced by itself");
        }
        return Status::ok();
    }
    if (s.action == "mask") {
        if (s.method != "pseudonym" && s.method != "redact") return bad("the method is pseudonym or redact");
        return Status::ok();
    }
    return bad("unknown action '" + s.action + "'");
}

namespace {
std::string maskExpr(const CleanSpec& s, const std::string& c) {
    const std::string hidden = s.method == "redact" ? std::string("'***'") : "'id_' || left(md5(CAST(" + c + " AS VARCHAR)), 12)";
    return "CASE WHEN " + c + " IS NULL THEN NULL ELSE " + hidden + " END";
}
}  // namespace

Result<std::string> cleanSelectSql(const CleanSpec& s, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateCleanSpec(s, base));
    const ColumnInfo& col = *findColumn(base, s.column);
    const std::string rel = base.relation, c = q(s.column);
    if (s.action == "sentinel")
        return "SELECT * REPLACE (CASE WHEN coalesce(" + sentinelPredicate(s, col) + ", false) THEN NULL ELSE " + c + " END AS " + c + ") FROM " + rel;
    if (s.action == "unit")
        return "SELECT * REPLACE (" + unitExpr(c, *findUnit(s.fromUnit), *findUnit(s.toUnit)) + " AS " + c + ") FROM " + rel;
    if (s.action == "outlier_flag") {
        const std::string x = "CAST(t." + c + " AS DOUBLE)";
        return "SELECT t.*, coalesce(isfinite(" + x + ") AND " + outlierPredicate(s, x) + ", false) AS " + q(outlierColumnName(s.column)) + " FROM " + rel +
               " AS t CROSS JOIN " + outlierStats(s, rel);
    }
    if (s.action == "mask") return "SELECT * REPLACE (" + maskExpr(s, c) + " AS " + c + ") FROM " + rel;
    std::string cases;
    for (const auto& [a, b] : s.mapping) cases += " WHEN " + quoteLiteral(a) + " THEN " + quoteLiteral(b);
    return "SELECT * REPLACE (CASE " + c + cases + " ELSE " + c + " END AS " + c + ") FROM " + rel;
}

Result<CleanCounts> cleanCounts(Connection& conn, const CleanSpec& s, const DatasetInfo& base, const ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(validateCleanSpec(s, base));
    const ColumnInfo& col = *findColumn(base, s.column);
    const std::string rel = base.relation, c = q(s.column);
    CleanCounts out;
    EDA_ASSIGN_OR_RETURN(std::int64_t rows, queryInt64(conn, "SELECT count(*) FROM " + rel, exec));
    out.rows = std::uint64_t(rows);
    if (s.action == "sentinel") {
        EDA_ASSIGN_OR_RETURN(std::int64_t missing, queryInt64(conn, "SELECT count(*) FROM " + rel + " WHERE " + c + " IS NULL", exec));
        EDA_ASSIGN_OR_RETURN(std::int64_t hit, queryInt64(conn, "SELECT count(*) FROM " + rel + " WHERE coalesce(" + sentinelPredicate(s, col) + ", false)", exec));
        out.affected = std::uint64_t(hit);
        out.before = thousands(std::uint64_t(missing)) + " missing";
        out.after = thousands(std::uint64_t(missing + hit)) + " missing";
    } else if (s.action == "unit") {
        const std::string x = "CAST(" + c + " AS DOUBLE)", ok = "isfinite(" + x + ")";
        const std::string conv = unitExpr(c, *findUnit(s.fromUnit), *findUnit(s.toUnit));
        EDA_ASSIGN_OR_RETURN(std::int64_t n, queryInt64(conn, "SELECT count(*) FROM " + rel + " WHERE " + ok, exec));
        out.affected = std::uint64_t(n);
        const auto range = [&](const std::string& e) {
            return queryString(conn, "SELECT coalesce(CAST(min(" + e + ") AS VARCHAR) || " + kSepLit + " || CAST(max(" + e + ") AS VARCHAR), '') FROM " + rel + " WHERE " + ok, exec);
        };
        const auto text = [&](const std::string& r, const std::string& unit) {
            const auto p = r.find(kSep);
            if (p == std::string::npos) return std::string("no values");
            return shown(std::atof(r.substr(0, p).c_str())) + " to " + shown(std::atof(r.substr(p + 1).c_str())) + " " + unit;
        };
        EDA_ASSIGN_OR_RETURN(std::string b, range(x));
        EDA_ASSIGN_OR_RETURN(std::string a, range(conv));
        out.before = text(b, s.fromUnit);
        out.after = text(a, s.toUnit);
    } else if (s.action == "outlier_flag") {
        const std::string x = "CAST(t." + c + " AS DOUBLE)";
        EDA_ASSIGN_OR_RETURN(std::int64_t hit, queryInt64(conn, "SELECT count(*) FROM " + rel + " AS t CROSS JOIN " + outlierStats(s, rel) + " WHERE isfinite(" + x +
                                                                    ") AND " + outlierPredicate(s, x),
                                                          exec));
        out.affected = std::uint64_t(hit);
        out.before = "no flag column";
        out.after = thousands(out.affected) + " of " + thousands(out.rows) + " rows flagged in \"" + outlierColumnName(s.column) + "\"";
    } else if (s.action == "mask") {
        EDA_ASSIGN_OR_RETURN(std::int64_t n, queryInt64(conn, "SELECT count(" + c + ") FROM " + rel, exec));
        out.affected = std::uint64_t(n);
        out.before = thousands(out.affected) + " values visible";
        out.after = thousands(out.affected) + (s.method == "redact" ? " values hidden" : " values replaced by codes");
    } else {
        std::string cases;
        for (const auto& [a, b] : s.mapping) cases += " WHEN " + quoteLiteral(a) + " THEN " + quoteLiteral(b);
        const std::string mapped = "CASE " + c + cases + " ELSE " + c + " END";
        EDA_ASSIGN_OR_RETURN(std::int64_t hit, queryInt64(conn, "SELECT count(*) FROM " + rel + " WHERE " + mapped + " IS DISTINCT FROM " + c, exec));
        EDA_ASSIGN_OR_RETURN(std::int64_t before, queryInt64(conn, "SELECT count(DISTINCT " + c + ") FROM " + rel, exec));
        EDA_ASSIGN_OR_RETURN(std::int64_t after, queryInt64(conn, "SELECT count(DISTINCT " + mapped + ") FROM " + rel, exec));
        out.affected = std::uint64_t(hit);
        out.before = thousands(std::uint64_t(before)) + " different values";
        out.after = thousands(std::uint64_t(after)) + " different values";
    }
    return out;
}

Result<std::vector<std::pair<std::string, std::string>>> suggestSpellings(Connection& conn, const DatasetInfo& base, const std::string& column,
                                                                        const ExecuteOptions& exec) {
    const ColumnInfo* col = findColumn(base, column);
    if (!col || col->type != "VARCHAR") return bad("'" + column + "' is not a text column");
    const std::string c = q(column);
    // the same grouping as the check "Different spellings": case, spaces, - and _ do not matter
    const std::string ranked = "SELECT v, k, row_number() OVER (PARTITION BY k ORDER BY n DESC, v) AS rn FROM (SELECT " + c +
                               " AS v, count(*) AS n, regexp_replace(lower(trim(" + c + ")), '[\\s_-]+', ' ', 'g') AS k FROM " + base.relation + " WHERE trim(" + c +
                               ") <> '' GROUP BY 1)";
    EDA_ASSIGN_OR_RETURN(std::string joined,
                         queryString(conn, "SELECT coalesce(string_agg(a.v || " + kSepLit + " || b.v, " + kSepLit +
                                               " ORDER BY a.k, a.v), '') FROM (" + ranked + ") a JOIN (" + ranked + ") b ON a.k = b.k AND b.rn = 1 WHERE a.rn > 1 LIMIT " +
                                               std::to_string(kMaxSpellings),
                                           exec));
    std::vector<std::string> parts;
    for (std::size_t from = 0; !joined.empty() && from <= joined.size();) {
        const auto p = joined.find(kSep, from);
        parts.push_back(joined.substr(from, p == std::string::npos ? std::string::npos : p - from));
        if (p == std::string::npos) break;
        from = p + 1;
    }
    std::vector<std::pair<std::string, std::string>> out;
    for (std::size_t i = 0; i + 1 < parts.size() && out.size() < std::size_t(kMaxSpellings); i += 2) out.push_back({parts[i], parts[i + 1]});
    return out;
}

Result<std::vector<std::string>> suggestSentinels(Connection& conn, const DatasetInfo& base, const std::string& column, const ExecuteOptions& exec) {
    const ColumnInfo* col = findColumn(base, column);
    if (!col) return bad("the dataset has no column '" + column + "'");
    const bool numeric = isNumericType(col->type);
    if (!numeric && col->type != "VARCHAR") return std::vector<std::string>();
    const std::string c = q(column);
    std::string sql;
    if (numeric)
        sql = "SELECT coalesce(string_agg(CAST(v AS VARCHAR), " + kSepLit + " ORDER BY n DESC), '') FROM (SELECT CAST(" + c + " AS DOUBLE) AS v, count(*) AS n FROM " +
              base.relation + " WHERE CAST(" + c + " AS DOUBLE) IN (-9999, -999, 9999, 65535, 32767, -32768) GROUP BY 1)";
    else
        sql = "SELECT coalesce(string_agg(v, " + kSepLit + " ORDER BY n DESC), '') FROM (SELECT " + c + " AS v, count(*) AS n FROM " + base.relation +
              " WHERE lower(trim(" + c + ")) IN ('n/a', '#n/a', 'null', 'nan', 'missing', '?', '-', '--') GROUP BY 1)";
    EDA_ASSIGN_OR_RETURN(std::string joined, queryString(conn, sql, exec));
    std::vector<std::string> out;
    for (std::size_t from = 0; !joined.empty() && from <= joined.size();) {
        const auto p = joined.find(kSep, from);
        out.push_back(joined.substr(from, p == std::string::npos ? std::string::npos : p - from));
        if (p == std::string::npos) break;
        from = p + 1;
    }
    return out;
}

}  // namespace eda::data::transform
