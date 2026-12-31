#include "data/rules/Rules.h"
#include "data/catalog/Approx.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <set>

#include "core/Stopwatch.h"
#include "data/charts/ChartData.h"
#include "data/rules/RulesInternal.h"

namespace eda::data::rules {

using namespace detail;

namespace {

std::string pct(std::uint64_t a, std::uint64_t b) { return b ? fmt(100.0 * double(a) / double(b), 2) + " %" : "0 %"; }

std::string tExpr(const Roles& r) { return "CAST(epoch(" + q(r.time) + ") AS DOUBLE)"; }
std::string part(const Roles& r) { return r.entity.empty() ? std::string() : "PARTITION BY " + q(r.entity) + " "; }

// Rows of (string, double...) for per-entity findings: first column cast to VARCHAR, others DOUBLE.
struct NamedRow {
    std::string name;
    std::vector<double> v;
};
Result<std::vector<NamedRow>> rows(Connection& conn, const std::string& sql, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, exec));
    std::vector<NamedRow> out;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            NamedRow nr;
            auto* s = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(0)));
            std::uint64_t* v0 = duckdb_vector_get_validity(c.vector(0));
            if (!v0 || duckdb_validity_row_is_valid(v0, r)) nr.name.assign(duckdb_string_t_data(&s[r]), duckdb_string_t_length(s[r]));
            for (std::uint64_t i = 1; i < c.columnCount(); ++i) {
                duckdb_vector v = c.vector(i);
                std::uint64_t* validity = duckdb_vector_get_validity(v);
                nr.v.push_back(validity && !duckdb_validity_row_is_valid(validity, r) ? std::numeric_limits<double>::quiet_NaN()
                                                                                      : static_cast<const double*>(duckdb_vector_get_data(v))[r]);
            }
            out.push_back(std::move(nr));
        }
    }
    return out;
}

std::string idOf(const std::string& kind, const std::string& rel, const std::string& col, const std::string& extra) {
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : kind + "|" + rel + "|" + col + "|" + extra) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char b[40];
    std::snprintf(b, sizeof b, "sg_%016llx", static_cast<unsigned long long>(h));
    return b;
}

// rowid-based predicate from a subquery yielding rowids
std::string rowidIn(const std::string& sub) { return "rowid IN (" + sub + ")"; }

}  // namespace

std::string defaultFlagColumn(const std::string& kind, const std::string& column) {
    std::string c = "flag_" + kind + (column.empty() ? std::string() : "_" + column);
    for (auto& ch : c) {
        if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_') ch = '_';
    }
    return c;
}

std::string bindPredicate(const std::string& t, const std::string& relation) {
    std::string out = t;
    for (std::size_t p = out.find("{relation}"); p != std::string::npos; p = out.find("{relation}", p + relation.size()))
        out.replace(p, 10, relation);
    return out;
}

Result<std::string> applySelectSql(const std::string& action, const std::string& predicateOrTemplate, const std::string& column,
                                   const std::string& flagColumn, const DatasetInfo& base) {
    const std::string predicate = bindPredicate(predicateOrTemplate, base.relation);
    if (action == "drop_duplicates") return "SELECT DISTINCT * FROM " + base.relation;
    if (action == "drop_column") {
        if (column.empty()) return Status{ErrorCode::InvalidArgument, "drop_column needs a column"};
        if (base.columns.size() < 2) return Status{ErrorCode::InvalidArgument, "the only column cannot be removed"};
        return "SELECT * EXCLUDE (" + q(column) + ") FROM " + base.relation;
    }
    if (predicate.empty()) return Status{ErrorCode::InvalidArgument, "suggestion has no row predicate"};
    const std::string rel = base.relation;
    if (action == "flag_rows") {
        const std::string fc = flagColumn.empty() ? std::string("flag") : flagColumn;
        return "SELECT *, coalesce((" + predicate + "), false) AS " + q(fc) + " FROM " + rel;
    }
    if (action == "set_null_where") {
        if (column.empty()) return Status{ErrorCode::InvalidArgument, "set_null_where needs a column"};
        return "SELECT * REPLACE (CASE WHEN coalesce((" + predicate + "), false) THEN NULL ELSE " + q(column) + " END AS " + q(column) + ") FROM " + rel;
    }
    if (action == "dedupe_keys") {
        const std::string fc = flagColumn.empty() ? std::string("flag_conflicting_duplicate") : flagColumn;
        return "SELECT *, coalesce((" + predicate + "), false) AS " + q(fc) + " FROM (SELECT DISTINCT * FROM " + rel + ") AS " + rel;
    }
    return Status{ErrorCode::InvalidArgument, "unknown suggestion action '" + action + "'"};
}

const std::vector<std::string>& ruleKinds() {
    static const std::vector<std::string> k = {
        "missing_values", "sentinel_values", "flatline", "stuck_sensor", "out_of_range", "timestamp_gap", "timestamp_duplicate",
        "dst_anomaly", "correlation_drift", "duplicate_rows", "constant_column", "high_cardinality", "mixed_types",
        "inconsistent_categories", "extreme_skew", "high_correlation", "class_imbalance", "id_or_leakage", "text_outliers", "near_duplicate_texts",
        "label_inconsistency", "doubtful_labels"};
    return k;
}

namespace {

constexpr std::array<std::pair<ColumnRole, const char*>, 8> kRoleNames = {{{ColumnRole::None, "none"},
                                                                          {ColumnRole::Timestamp, "timestamp"},
                                                                          {ColumnRole::Group, "group"},
                                                                          {ColumnRole::Target, "target"},
                                                                          {ColumnRole::Measure, "measure"},
                                                                          {ColumnRole::Category, "category"},
                                                                          {ColumnRole::Text, "text"},
                                                                          {ColumnRole::Id, "id"}}};

bool isTimeType(const std::string& t) { return t.rfind("TIMESTAMP", 0) == 0 || t == "DATE"; }
bool isWholeNumber(const std::string& t) { return t.find("INT") != std::string::npos; }

// Words of a column name in lower case: "Customer_ID", "customerId" and "customer id" -> customer, id.
std::set<std::string> nameWords(const std::string& name) {
    std::set<std::string> out;
    std::string word;
    char prev = 0;
    for (char ch : name) {
        const auto u = static_cast<unsigned char>(ch);
        const bool camel = std::isupper(u) && std::islower(static_cast<unsigned char>(prev));
        if ((!std::isalnum(u) || camel) && !word.empty()) {
            out.insert(word);
            word.clear();
        }
        if (std::isalnum(u)) word += char(std::tolower(u));
        prev = ch;
    }
    if (!word.empty()) out.insert(word);
    return out;
}

ColumnRole detectRole(const ColumnInfo& c, const ColumnProfiles* profiles) {
    if (isTimeType(c.type)) return ColumnRole::Timestamp;
    const bool number = isNumericType(c.type), whole = isWholeNumber(c.type), text = c.type == "VARCHAR";
    if (!number && !text) return c.type == "BOOLEAN" || c.type.rfind("ENUM", 0) == 0 ? ColumnRole::Category : c.type == "UUID" ? ColumnRole::Id : ColumnRole::None;
    const std::set<std::string> words = nameWords(c.name);
    const auto named = [&](std::initializer_list<const char*> list) {
        return std::any_of(list.begin(), list.end(), [&](const char* w) { return words.count(w) > 0; });
    };
    if (text || whole) {
        for (const char* k : {"turbine", "wtg", "device", "asset", "machine", "station", "entity"})
            if (has(c.name, k)) return ColumnRole::Group;
        if (named({"group", "site", "sensor", "unit", "source"}) && !(whole && words.size() > 1 && !words.count("id"))) return ColumnRole::Group;
    }
    const std::string l = lower(c.name);
    if (l == "target" || l == "label" || l == "class" || l == "outcome" || l == "y") return ColumnRole::Target;
    if ((text || whole) && named({"id", "uuid", "guid"})) return ColumnRole::Id;
    if (number) return whole && named({"status", "state", "code", "category", "type", "flag"}) ? ColumnRole::Category : ColumnRole::Measure;
    const ColumnProfile* p = nullptr;
    if (profiles)
        for (const auto& cp : profiles->columns)
            if (cp.name == c.name) p = &cp;
    if (!p) return named({"text", "message", "comment", "comments", "description", "note", "notes", "review"}) ? ColumnRole::Text : ColumnRole::Category;
    if (p->looksLikeText) return ColumnRole::Text;
    const double filled = double(profiles->sampledRows) * (1.0 - p->nullShare);
    return filled >= 20 && double(p->distinct) >= 0.9 * filled ? ColumnRole::Id : ColumnRole::Category;  // the distinct count is approximate
}

}  // namespace

const char* toString(ColumnRole role) {
    for (const auto& [r, name] : kRoleNames)
        if (r == role) return name;
    return "none";
}

std::optional<ColumnRole> roleFromString(const std::string& s) {
    for (const auto& [r, name] : kRoleNames)
        if (s == name) return r;
    return std::nullopt;
}

bool roleAllowed(ColumnRole role, const std::string& type) {
    switch (role) {
        case ColumnRole::Timestamp: return isTimeType(type);
        case ColumnRole::Measure: return isNumericType(type);
        case ColumnRole::Text: return type == "VARCHAR";
        case ColumnRole::Group:
        case ColumnRole::Target:
        case ColumnRole::Category: return type.find('[') == std::string::npos && type.rfind("STRUCT", 0) != 0 && type.rfind("MAP", 0) != 0;
        default: return true;
    }
}

ColumnRole Roles::of(const std::string& column) const {
    for (const auto& [name, role] : columns)
        if (name == column) return role;
    return ColumnRole::None;
}

Roles detectRoles(const DatasetInfo& info, const ColumnProfiles* profiles) { return resolveRoles(info, {}, profiles); }

Roles resolveRoles(const DatasetInfo& info, const RoleOverrides& overrides, const ColumnProfiles* profiles) {
    Roles r;
    std::vector<bool> chosen;
    for (const auto& c : info.columns) {
        const auto it = overrides.find(c.name);
        chosen.push_back(it != overrides.end() && roleAllowed(it->second, c.type));
        r.columns.push_back({c.name, chosen.back() ? it->second : detectRole(c, profiles)});
    }
    // The time axis, the group and the target are one column each: a chosen one wins, else the first.
    const auto pick = [&](ColumnRole role) {
        std::string name;
        for (const bool wanted : {true, false})
            for (std::size_t i = 0; i < r.columns.size() && name.empty(); ++i)
                if (chosen[i] == wanted && r.columns[i].second == role) name = r.columns[i].first;
        return name;
    };
    r.time = pick(ColumnRole::Timestamp);
    r.entity = pick(ColumnRole::Group);
    r.target = pick(ColumnRole::Target);
    for (std::size_t i = 0; i < r.columns.size(); ++i) {
        auto& [name, role] = r.columns[i];
        const std::string& type = info.columns[i].type;
        if (role == ColumnRole::Group && name != r.entity) role = ColumnRole::Category;
        if (role == ColumnRole::Target && name != r.target) role = isNumericType(type) ? ColumnRole::Measure : ColumnRole::Category;
        if (role == ColumnRole::Measure || (role == ColumnRole::Target && isNumericType(type))) r.values.push_back(name);
        else if (role == ColumnRole::Category || role == ColumnRole::Target) r.categories.push_back(name);
        else if (role == ColumnRole::Text) r.texts.push_back(name);
        else if (role == ColumnRole::Id) r.ids.push_back(name);
    }
    return r;
}

Result<RuleRun> runRules(Connection& conn, const DatasetInfo& info, const RuleOptions& o, const ExecuteOptions& exec) {
    Stopwatch sw;
    RuleRun out;
    const std::string rel = info.relation;
    const bool rowids = info.mode == StorageMode::Imported;  // window rules mark rows by rowid
    EDA_ASSIGN_OR_RETURN(std::int64_t total64, queryInt64(conn, "SELECT count(*) FROM " + rel, exec));
    const std::uint64_t total = std::uint64_t(total64);
    if (total == 0) return out;
    EDA_ASSIGN_OR_RETURN(const ColumnProfiles profile, profileColumns(conn, info, 1, 100000, exec));
    const Roles r = resolveRoles(info, o.roles, &profile);
    const energy::Columns ec = energy::columns(info, o.energy);
    const auto typeOf = [&](const std::string& name) {
        for (const auto& c : info.columns)
            if (c.name == name) return c.type;
        return std::string();
    };
    const auto distinctOf = [&](const std::string& name) -> std::uint64_t {
        for (const auto& p : profile.columns)
            if (p.name == name) return p.distinct;
        return 0;
    };
    std::vector<std::string> cols = r.values;
    if (int(cols.size()) > o.maxColumns) cols.resize(std::size_t(o.maxColumns));
    std::vector<std::string> strings;  // VARCHAR columns
    for (const auto& c : info.columns)
        if (c.type == "VARCHAR" && int(strings.size()) < o.maxColumns) strings.push_back(c.name);
    std::set<std::string> odd;  // columns with placeholder values: their skewness and correlation say nothing
    const std::string order = r.time.empty() ? std::string("rowid") : q(r.time);
    auto na = [&](const std::string& kind, const std::string& why) { out.notApplicable.push_back(kind + ": " + why); };
    std::vector<Suggestion>& S = out.suggestions;
    // Rows a window rule flagged, kept once (final polish F3): predicate -> temp table (t = time). The
    // evidence pass reads them instead of evaluating the window query again; dropped on every exit.
    std::map<std::string, std::string> flaggedRows;
    struct DropFlagged {
        Connection& conn;
        std::map<std::string, std::string>& tables;
        ~DropFlagged() {
            for (const auto& [predicate, table] : tables) (void)executeStatement(conn, "DROP TABLE IF EXISTS " + table);
        }
    } dropFlagged{conn, flaggedRows};

    Stopwatch lapClock;  // per-rule times (RuleRun::stepMs)
    const auto lap = [&](const char* name) {
        out.stepMs.emplace_back(name, lapClock.elapsedMs());
        if (o.onStep) o.onStep(name, out.stepMs.back().second);
        lapClock.restart();
    };
    out.stepMs.emplace_back("count_and_profile", sw.elapsedMs());
    // 1. missing_values ---------------------------------------------------------------------
    {
        std::string sel = "SELECT CAST(0 AS DOUBLE)";  // typed: a bare 0.0 is DECIMAL in DuckDB
        std::vector<std::string> all = cols;
        for (const auto& c : info.columns)
            if (int(all.size()) < 2 * o.maxColumns && std::find(r.values.begin(), r.values.end(), c.name) == r.values.end()) all.push_back(c.name);
        const auto missing = [&](const std::string& c) {
            const std::string type = typeOf(c);
            if (type == "VARCHAR") return "(" + q(c) + " IS NULL OR trim(" + q(c) + ") = '')";
            if (!isNumericType(type)) return "(" + q(c) + " IS NULL)";
            return "(" + q(c) + " IS NULL OR isnan(" + x(c) + ") OR isinf(" + x(c) + "))";
        };
        // CASE, not FILTER, in one-per-column counts: every FILTER buffers all inputs of the query (columns squared)
        for (const auto& c : all) sel += ", CAST(count(CASE WHEN " + missing(c) + " THEN 1 END) AS DOUBLE)";
        EDA_ASSIGN_OR_RETURN(auto v, row(conn, sel + " FROM " + rel, exec));
        for (std::size_t i = 0; i < all.size() && i + 1 < v.size(); ++i) {
            const auto n = std::uint64_t(v[i + 1]);
            if (n == 0) continue;
            const std::string c = all[i];
            const std::string pred = missing(c);
            const bool number = isNumericType(typeOf(c));
            // longest run of consecutive missing values (per entity, in time order)
            double longest = 0;
            if (!r.time.empty()) {
                const std::string runs = "SELECT CAST(max(n) AS DOUBLE) FROM (SELECT count(*) AS n FROM (SELECT m, sum(chg) OVER (" + part(r) +
                                         "ORDER BY " + order + ") AS g" + (r.entity.empty() ? "" : ", " + q(r.entity) + " AS e") +
                                         " FROM (SELECT " + (r.entity.empty() ? "" : q(r.entity) + ", ") + order + ", " + pred +
                                         " AS m, CASE WHEN " + pred + " IS DISTINCT FROM lag(" + pred + ") OVER (" + part(r) + "ORDER BY " +
                                         order + ") THEN 1 ELSE 0 END AS chg FROM " + rel + ")) WHERE m GROUP BY " +
                                         (r.entity.empty() ? "" : "e, ") + "g)";
                EDA_ASSIGN_OR_RETURN(auto lr, row(conn, runs, exec));
                if (!lr.empty() && !std::isnan(lr[0])) longest = lr[0];
            }
            const double share = double(n) / double(total);
            if (share <= o.missingShare && longest <= 6) continue;
            Suggestion s;
            s.kind = "missing_values";
            s.column = c;
            s.severity = share > 0.05 ? "warning" : "info";
            s.title = "Missing values in " + c;
            s.evidence = thousands(n) + " of " + thousands(total) + " rows (" + pct(n, total) + (number ? ") are empty, NaN or infinite" : ") are empty") +
                         (longest > 0 ? "; the longest run is " + thousands(std::uint64_t(longest)) + " consecutive rows" : "") + ".";
            s.action = "flag_rows";
            s.predicate = pred;
            S.push_back(s);
        }
    }

    lap("missing_values");
    // 2. sentinel_values ----------------------------------------------------------------------
    {
        const std::string set = "(-9999, -999, 9999, 65535, 32767, -32768)";
        std::string sel = "SELECT CAST(0 AS DOUBLE)";  // typed: a bare 0.0 is DECIMAL in DuckDB
        for (const auto& c : cols) sel += ", CAST(count(CASE WHEN " + x(c) + " IN " + set + " THEN 1 END) AS DOUBLE)";
        EDA_ASSIGN_OR_RETURN(auto v, row(conn, sel + " FROM " + rel, exec));
        for (std::size_t i = 0; i < cols.size() && i + 1 < v.size(); ++i) {
            const std::string c = cols[i];
            const auto n = std::uint64_t(v[i + 1]);
            if (n > 0) {
                Suggestion s;
                s.kind = "sentinel_values";
                s.column = c;
                s.severity = "warning";
                s.title = "Sentinel values in " + c;
                s.evidence = thousands(n) + " rows hold a typical \"no data\" code (-9999, -999, 9999, 65535, 32767 or -32768).";
                s.action = "set_null_where";
                s.predicate = "(" + x(c) + " IN " + set + ")";
                S.push_back(s);
                odd.insert(c);
                continue;
            }
            // one value covering > 5 % of rows and lying outside the 1-99 % quantile band
            const std::string mode = "SELECT CAST(v AS DOUBLE), CAST(n AS DOUBLE), CAST(p01 AS DOUBLE), CAST(p99 AS DOUBLE) FROM (SELECT " +
                                     x(c) + " AS v, count(*) AS n FROM " + rel + " WHERE " + q(c) + " IS NOT NULL GROUP BY 1 ORDER BY 2 DESC LIMIT 1), (SELECT " +
                                     approx::quantileSql(x(c), 0.01, total) + " AS p01, " + approx::quantileSql(x(c), 0.99, total) + " AS p99 FROM " + rel + ")";
            EDA_ASSIGN_OR_RETURN(auto m, row(conn, mode, exec));
            if (m.size() == 4 && !std::isnan(m[0]) && m[1] > 0.05 * double(total) && (m[0] < m[2] || m[0] > m[3])) {
                Suggestion s;
                s.kind = "sentinel_values";
                s.column = c;
                s.severity = "warning";
                s.title = "Suspicious repeated value in " + c;
                s.evidence = "The value " + fmt(m[0], 3) + " covers " + pct(std::uint64_t(m[1]), total) + " of rows and lies outside the 1–99 % range (" +
                             fmt(m[2], 2) + " – " + fmt(m[3], 2) + ").";
                s.action = "set_null_where";
                s.predicate = "(" + x(c) + " = " + num(m[0]) + ")";
                S.push_back(s);
                odd.insert(c);
            }
        }
        // placeholder texts
        const std::string words = "('n/a', '#n/a', 'null', 'nan', 'missing', '?', '-', '--')";
        sel = "SELECT CAST(0 AS DOUBLE)";
        for (const auto& c : strings) sel += ", CAST(count(CASE WHEN lower(trim(" + q(c) + ")) IN " + words + " THEN 1 END) AS DOUBLE)";
        EDA_ASSIGN_OR_RETURN(auto w, row(conn, sel + " FROM " + rel, exec));
        for (std::size_t i = 0; i < strings.size() && i + 1 < w.size(); ++i) {
            if (w[i + 1] == 0) continue;
            Suggestion s;
            s.kind = "sentinel_values";
            s.column = strings[i];
            s.severity = "warning";
            s.title = "Placeholder texts in " + strings[i];
            s.evidence = thousands(std::uint64_t(w[i + 1])) + " rows hold a text that usually means \"no value\" (such as N/A, null, ? or -).";
            s.action = "set_null_where";
            s.predicate = "(lower(trim(" + q(strings[i]) + ")) IN " + words + ")";
            S.push_back(s);
        }
    }

    lap("sentinel_values");
    // 3. flatline ------------------------------------------------------------------------------
    std::vector<std::string> longFlat;  // candidates for rule 4
    if (r.time.empty() || !rowids) {
        na("flatline", r.time.empty() ? "no time column" : "dataset is linked (view): import it as a table");
    } else {
        // Candidates: not positions or spread channels (legitimately constant for long periods, found on
        // real data), and at least 20 distinct values (codes and set-points are legitimately constant).
        std::vector<std::string> cand;
        for (const auto& c : cols)
            if (!has(c, "position") && !has(c, "standard deviation") && !has(c, "std")) cand.push_back(c);
        std::vector<std::string> flat;
        if (!cand.empty()) {
            std::string sql = "SELECT ";
            for (std::size_t i = 0; i < cand.size(); ++i) sql += (i ? ", " : "") + std::string("CAST(approx_count_distinct(") + q(cand[i]) + ") AS DOUBLE)";
            EDA_ASSIGN_OR_RETURN(auto d, row(conn, sql + " FROM " + rel, exec));
            for (std::size_t i = 0; i < cand.size() && i < d.size(); ++i)
                if (d[i] >= 20) flat.push_back(cand[i]);
        }
        // A row is in a run of at least K identical consecutive values exactly when the equal values
        // right before it and right after it (each counted up to K - 1) add up to K - 1 or more. That
        // needs one sort (lag/lead over one window) instead of three per column (next track N3); the
        // run lengths are then counted on the few flagged rows only. Ties in time are ordered by rowid,
        // so the card, Show rows and the recipe select the same rows.
        const int K = o.flatlineIntervals;
        const std::string ent = r.entity.empty() ? std::string() : "e, ";
        const std::string window = " WINDOW w AS (" + std::string(r.entity.empty() ? "" : "PARTITION BY e ") + "ORDER BY t, rid)";
        const auto flagExpr = [&](const std::string& c, const std::string& v) {
            std::string around;
            for (const char* fn : {"lag", "lead"}) {
                std::string chain;
                for (int j = 1; j < K; ++j) {
                    chain += (j > 1 ? " * " : "") + std::string("CAST(coalesce(") + fn + "(" + v + ", " + std::to_string(j) + ") OVER w = " + v + ", false) AS INT)";
                    around += "(" + chain + ") + ";
                }
            }
            // a value of 0 usually means "off" or "nothing happened", not a stuck sensor; a domain pack
            // can name a column that also has a legitimate upper plateau
            return "(" + around + "1 >= " + std::to_string(K) + " AND " + v + " IS NOT NULL AND " + v + " <> 0 AND isfinite(" + v + ")" +
                   (c == ec.power ? " AND " + v + " < (SELECT 0.98 * " + approx::quantileSql(x(c), 0.999, total) + " FROM " + rel + ")" : std::string()) + ")";
        };
        const std::string source = "SELECT rowid AS rid, " + (r.entity.empty() ? std::string() : q(r.entity) + " AS e, ") + q(r.time) + " AS t";
        constexpr std::size_t kBatch = 8;  // columns per sort: bounds the width of the sorted rows
        for (std::size_t b0 = 0; b0 < flat.size(); b0 += kBatch) {
            const std::size_t b1 = std::min(flat.size(), b0 + kBatch);
            std::string inner = source, outer = "SELECT rid, " + ent + "t, row_number() OVER w AS pos", any;
            for (std::size_t i = b0; i < b1; ++i) {
                const std::string v = "v" + std::to_string(i - b0), f = "f" + std::to_string(i - b0);
                inner += ", " + x(flat[i]) + " AS " + v;
                outer += ", " + v + ", " + flagExpr(flat[i], v) + " AS " + f;
                any += (any.empty() ? "" : " OR ") + f;
            }
            const std::string base = "eda_rules_flat_base";
            flaggedRows["\x01" + base] = base;  // dropped on every exit; never a predicate
            EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE OR REPLACE TEMP TABLE " + base + " AS SELECT * FROM (" + outer + " FROM (" + inner +
                                                           " FROM " + rel + ")" + window + ") WHERE " + any, exec));
            for (std::size_t i = b0; i < b1; ++i) {
                const std::string& c = flat[i];
                const std::string v = "v" + std::to_string(i - b0), f = "f" + std::to_string(i - b0);
                // the rows of one run are consecutive flagged rows (pos + 1) with the same value
                const std::string wp = " WINDOW wp AS (" + std::string(r.entity.empty() ? "" : "PARTITION BY e ") + "ORDER BY pos)";
                const std::string runs = "SELECT rid, t, count(*) OVER (PARTITION BY " + ent + "g) AS n FROM (SELECT rid, " + ent + "t, sum(nw) OVER wp AS g FROM (SELECT rid, " +
                                         ent + "t, pos, CASE WHEN pos - lag(pos) OVER wp = 1 AND " + v + " = lag(" + v + ") OVER wp THEN 0 ELSE 1 END AS nw FROM " +
                                         base + " WHERE " + f + wp + ")" + wp + ")";
                const std::string flagged = "SELECT rid FROM (SELECT rid, " + flagExpr(c, "v") + " AS f FROM (" + source + ", " + x(c) + " AS v FROM " + rel + ")" +
                                            window + ") WHERE f";
                // the flagged rows are kept once: their rows feed the count here and the evidence pass below
                const std::string table = "eda_rules_flat_" + std::to_string(flaggedRows.size());
                flaggedRows[rowidIn(flagged)] = table;
                EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE OR REPLACE TEMP TABLE " + table + " AS " + runs, exec));
                EDA_ASSIGN_OR_RETURN(auto st, row(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(max(n) AS DOUBLE) FROM " + table, exec));
                if (st.empty() || std::isnan(st[0]) || st[0] == 0) continue;
                if (st[1] >= o.stuckIntervals) longFlat.push_back(c);
                Suggestion s;
                s.kind = "flatline";
                s.column = c;
                s.severity = "warning";
                s.title = "Flatlined values in " + c;
                s.evidence = thousands(std::uint64_t(st[0])) + " rows sit in runs of at least " + std::to_string(o.flatlineIntervals) +
                             " identical consecutive values (longest " + thousands(std::uint64_t(st[1])) + ").";
                s.action = "flag_rows";
                s.predicate = rowidIn(flagged);
                S.push_back(s);
            }
            (void)executeStatement(conn, "DROP TABLE IF EXISTS " + base);
        }
    }

    lap("flatline");
    // 4. stuck_sensor (constant while the column it usually follows keeps changing) ----------------
    bool related = cols.size() >= 2;
    charts::CorrelationData cor;
    if (related) {
        auto result = charts::correlation(conn, rel, cols, 200000, {}, exec);
        if (result) cor = std::move(*result);
        else if (result.status().code() == ErrorCode::Cancelled) return result.status();
        else {  // e.g. infinite values: DuckDB refuses to correlate them; the other checks still run
            related = false;
            na("high_correlation", result.status().message());
        }
    }
    const auto corr = [&](std::size_t a, std::size_t b) { return cor.r[a * cor.columns.size() + b]; };
    if (r.time.empty() || !rowids || !related) {
        na("stuck_sensor", r.time.empty() ? "no time column" : !rowids ? "dataset is linked (view)" : "needs two measures");
    } else {
        for (const auto& c : longFlat) {
            const auto ci = std::size_t(std::find(cor.columns.begin(), cor.columns.end(), c) - cor.columns.begin());
            if (ci == cor.columns.size()) continue;
            std::string partner;
            double best = 0.6;
            for (std::size_t j = 0; j < cor.columns.size(); ++j) {
                if (j != ci && std::abs(corr(ci, j)) > best) {  // false for NaN
                    best = std::abs(corr(ci, j));
                    partner = cor.columns[j];
                }
            }
            if (partner.empty()) continue;
            const std::string w = "OVER (" + part(r) + "ORDER BY " + q(r.time) + " ROWS BETWEEN " + std::to_string(o.stuckIntervals - 1) +
                                  " PRECEDING AND CURRENT ROW)";
            const std::string sub = "SELECT rowid AS rid, count(" + finite(c) + ") " + w + " AS n, max(" + finite(c) + ") " + w + " - min(" + finite(c) + ") " + w +
                                    " AS span, stddev_samp(" + finite(partner) + ") " + w + " AS sp FROM " + rel;
            const std::string cond = "n = " + std::to_string(o.stuckIntervals) + " AND span = 0 AND sp > (SELECT 0.05 * stddev_samp(" + finite(partner) +
                                     ") FROM " + rel + ")";
            EDA_ASSIGN_OR_RETURN(auto st, row(conn, "SELECT CAST(count(*) AS DOUBLE) FROM (" + sub + ") WHERE " + cond, exec));
            if (st.empty() || st[0] == 0) continue;
            Suggestion s;
            s.kind = "stuck_sensor";
            s.column = c;
            s.severity = "error";
            s.title = c + " looks stuck while " + partner + " varies";
            s.evidence = thousands(std::uint64_t(st[0])) + " rows end a window of " + std::to_string(o.stuckIntervals) + " intervals in which " + c +
                         " did not change although " + partner + " did; the two usually move together (correlation " + fmt(best, 2) + ").";
            s.action = "flag_rows";
            s.predicate = rowidIn("SELECT rid FROM (" + sub + ") WHERE " + cond);
            S.push_back(s);
        }
    }

    lap("stuck_sensor");
    // 5. out_of_range (the user's limits, else a domain pack's, else the unit in the column name) --
    for (const auto& c : cols) {
        double lo = -std::numeric_limits<double>::infinity(), hi = std::numeric_limits<double>::infinity();
        std::string why;
        const std::string l = lower(c);
        const bool fahrenheit = l.find("\xc2\xb0" "f") != std::string::npos || l.find("\xc2\xba" "f") != std::string::npos || l.find("(f)") != std::string::npos;
        const auto user = o.limits.find(c);
        if (user != o.limits.end()) {
            lo = user->second.first;
            hi = user->second.second;
            if (!std::isfinite(lo) && !std::isfinite(hi)) continue;
            why = std::isfinite(lo) && std::isfinite(hi) ? "your limits " + fmt(lo, 2) + " to " + fmt(hi, 2)
                  : std::isfinite(lo)                    ? "your lower limit " + fmt(lo, 2)
                                                         : "your upper limit " + fmt(hi, 2);
        } else if (energy::limits(c, o.energy, lo, hi, why)) {
        } else if (l.find("direction") != std::string::npos) { lo = -360; hi = 360; why = "angle −360–360°, from the column name"; }
        else if (l.find("latitude") != std::string::npos) { lo = -90; hi = 90; why = "latitude −90–90°, from the column name"; }
        else if (l.find("longitude") != std::string::npos) { lo = -180; hi = 360; why = "longitude −180–360°, from the column name"; }
        else if (nameWords(c).count("temp") || nameWords(c).count("temperature")) {
            // no upper limit (an oven is not outdoor air); nothing is colder than absolute zero
            lo = fahrenheit ? -459.67 : -273.15;
            why = fahrenheit ? "not below absolute zero, −459.67 °F" : "not below absolute zero, −273.15 °C";
        } else if (l.find("rpm") != std::string::npos) { lo = 0; why = "speed ≥ 0 rpm, from the column name"; }
        if (why.empty()) continue;
        std::string cond = "(";
        // finite(): for DuckDB NaN is above every number, but it is a missing value
        if (std::isfinite(lo)) cond += finite(c) + " < " + num(lo);
        if (std::isfinite(lo) && std::isfinite(hi)) cond += " OR ";
        if (std::isfinite(hi)) cond += finite(c) + " > " + num(hi);
        cond += ")";
        EDA_ASSIGN_OR_RETURN(auto v, row(conn, "SELECT CAST(count(*) AS DOUBLE) FROM " + rel + " WHERE " + cond, exec));
        if (v.empty() || v[0] == 0) continue;
        Suggestion s;
        s.kind = "out_of_range";
        s.column = c;
        s.severity = "warning";
        s.title = (user != o.limits.end() ? "Values outside your limits in " : "Physically impossible values in ") + c;
        s.evidence = thousands(std::uint64_t(v[0])) + " rows lie outside the allowed range (" + why + ").";
        s.action = "set_null_where";
        s.predicate = cond;
        S.push_back(s);
    }

    lap("out_of_range");
    // 6. timestamp_gap / 7. timestamp_duplicate ---------------------------------------------------
    if (r.time.empty() || !rowids) {
        na("timestamp_gap", r.time.empty() ? "no time column" : "dataset is linked (view)");
        na("timestamp_duplicate", r.time.empty() ? "no time column" : "dataset is linked (view)");
    } else {
        const std::string diffs = "SELECT rowid AS rid, " + tExpr(r) + " - lag(" + tExpr(r) + ") OVER (" + part(r) + "ORDER BY " + q(r.time) +
                                  ") AS d FROM " + rel;
        EDA_ASSIGN_OR_RETURN(auto cad, row(conn, "SELECT CAST(mode(d) AS DOUBLE) FROM (" + diffs + ") WHERE d > 0", exec));
        const double cadence = cad.empty() ? 0 : cad[0];
        double regular = 0;
        if (cadence > 0 && !std::isnan(cadence)) {
            EDA_ASSIGN_OR_RETURN(auto reg, row(conn, "SELECT CAST(avg(CASE WHEN abs(d - " + num(cadence) + ") <= " + num(cadence * 0.01) +
                                                         " THEN 1.0 ELSE 0.0 END) AS DOUBLE) FROM (" + diffs + ") WHERE d > 0",
                                                 exec));
            regular = reg.empty() || std::isnan(reg[0]) ? 0 : reg[0];
        }
        if (regular < 0.5) {
            na("timestamp_gap", "the time stamps have no regular interval");
        } else {
            const std::string cond = "d > " + num(cadence * 1.5);
            EDA_ASSIGN_OR_RETURN(auto g, row(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(max(d) AS DOUBLE), CAST(sum(d / " + num(cadence) + " - 1) AS DOUBLE) FROM (" +
                                                       diffs + ") WHERE " + cond,
                                             exec));
            if (!g.empty() && g[0] > 0) {
                Suggestion s;
                s.kind = "timestamp_gap";
                s.column = r.time;
                s.severity = g[1] > cadence * 144 ? "warning" : "info";
                s.title = "Gaps in the time series";
                s.evidence = thousands(std::uint64_t(g[0])) + " gaps against the usual interval of " + fmt(cadence / 60.0, 1) +
                             " min; about " + thousands(std::uint64_t(g[2])) + " intervals are missing, the longest gap is " + fmt(g[1] / 3600.0, 1) +
                             " h. The flagged rows are the first rows after each gap.";
                s.action = "flag_rows";
                s.predicate = rowidIn("SELECT rid FROM (" + diffs + ") WHERE " + cond);
                S.push_back(s);
            }
        }
        const std::string keys = (r.entity.empty() ? std::string() : q(r.entity) + ", ") + q(r.time);
        std::string all, xkeys, on;
        for (std::size_t i = 0; i < info.columns.size(); ++i) all += (i ? ", x." : "x.") + q(info.columns[i].name);
        for (const std::string& k : r.entity.empty() ? std::vector<std::string>{r.time} : std::vector<std::string>{r.entity, r.time}) {
            xkeys += (xkeys.empty() ? "x." : ", x.") + q(k);
            on += (on.empty() ? "x." : " AND x.") + q(k) + " IS NOT DISTINCT FROM d." + q(k);
        }
        // v1.5 Z1: the row text is built for the duplicated keys only (a semi join), not for every key: at
        // 100M rows the per-key distinct sets of all keys did not fit the 8 GB profile
        EDA_ASSIGN_OR_RETURN(auto dup, row(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(sum(n) AS DOUBLE), CAST(count(*) FILTER (WHERE k > 1) AS DOUBLE) FROM (SELECT count(*) AS n, count(DISTINCT CAST(row(" +
                                                     all + ") AS VARCHAR)) AS k FROM " + rel + " AS x SEMI JOIN (SELECT " + keys + " FROM " + rel + " GROUP BY " + keys +
                                                     " HAVING count(*) > 1) AS d ON " + on + " GROUP BY " + xkeys + ")",
                                         exec));
        if (!dup.empty() && dup[0] > 0 && dup[1] > 0.5 * double(total)) {
            na("timestamp_duplicate", "most rows share a time stamp with another row: not one time series (choose a group column in Project settings)");
        } else if (!dup.empty() && dup[0] > 0) {
            Suggestion s;
            s.kind = "timestamp_duplicate";
            s.column = r.time;
            s.severity = "warning";
            s.title = "Duplicate time stamps";
            s.evidence = thousands(std::uint64_t(dup[0])) + " (" + (r.entity.empty() ? "time" : "group, time") + ") keys occur more than once (" +
                         thousands(std::uint64_t(dup[1])) + " rows); " + thousands(std::uint64_t(dup[2])) + " of them have conflicting values.";
            s.action = "dedupe_keys";
            s.predicate = "(" + keys + ") IN (SELECT " + keys + " FROM " + rel + " GROUP BY " + keys + " HAVING count(*) > 1)";
            S.push_back(s);
        }
    }

    lap("timestamp_gap");
    // 8. dst_anomaly ------------------------------------------------------------------------------
    if (r.time.empty() || (o.dstSpring.empty() && o.dstAutumn.empty())) {
        na("dst_anomaly", r.time.empty() ? "no time column" : "no time zone set in Project settings");
    } else {
        std::uint64_t springMissing = 0, autumnDup = 0;
        std::string pred;
        // only transitions inside the data's time range (the settings list decades of them)
        EDA_ASSIGN_OR_RETURN(auto span, row(conn, "SELECT min(t), max(t) FROM (SELECT " + tExpr(r) + " AS t FROM " + rel + ")", exec));
        const double t0 = span.size() == 2 ? span[0] : 0, t1 = span.size() == 2 ? span[1] : -1;
        const auto inData = [&](double a, double b) { return b + 3600 > t0 && a - 3600 < t1; };
        for (const auto& [a, b] : o.dstSpring) {
            if (!inData(a, b)) continue;
            // local-time data skips the non-existent hour: no rows there although the hours around have rows
            EDA_ASSIGN_OR_RETURN(auto v, row(conn, "SELECT CAST(count(*) FILTER (WHERE t >= " + num(a) + " AND t < " + num(b) + ") AS DOUBLE), CAST(count(*) FILTER (WHERE t >= " +
                                                   num(a - 3600) + " AND t < " + num(a) + ") AS DOUBLE) FROM (SELECT " + tExpr(r) + " AS t FROM " + rel + ")",
                                             exec));
            if (v.size() == 2 && v[0] == 0 && v[1] > 0) {
                ++springMissing;
                pred += (pred.empty() ? "" : " OR ") + std::string("(" + tExpr(r) + " >= " + num(a - 3600) + " AND " + tExpr(r) + " < " + num(b + 3600) + ")");
            }
        }
        for (const auto& [a, b] : o.dstAutumn) {
            if (!inData(a, b)) continue;
            EDA_ASSIGN_OR_RETURN(auto v, row(conn, "SELECT CAST(count(*) FILTER (WHERE t >= " + num(a) + " AND t < " + num(b) + ") AS DOUBLE), CAST(count(*) FILTER (WHERE t >= " +
                                                   num(a - 3600) + " AND t < " + num(a) + ") AS DOUBLE) FROM (SELECT " + tExpr(r) + " AS t FROM " + rel + ")",
                                             exec));
            if (v.size() == 2 && v[1] > 0 && v[0] > 1.5 * v[1]) {
                ++autumnDup;
                pred += (pred.empty() ? "" : " OR ") + std::string("(" + tExpr(r) + " >= " + num(a) + " AND " + tExpr(r) + " < " + num(b) + ")");
            }
        }
        if (springMissing + autumnDup > 0) {
            Suggestion s;
            s.kind = "dst_anomaly";
            s.column = r.time;
            s.severity = "warning";
            s.title = "Time stamps look like local time with daylight saving";
            s.evidence = std::to_string(springMissing) + (springMissing == 1 ? " spring change" : " spring changes") + " with a missing hour and " +
                         std::to_string(autumnDup) + (autumnDup == 1 ? " autumn change" : " autumn changes") +
                         " with a doubled hour in the project time zone. Convert to UTC before aligning.";
            s.action = "flag_rows";
            s.predicate = "(" + pred + ")";
            S.push_back(s);
        }
    }

    lap("dst_anomaly");
    // 9. correlation_drift (weekly correlation of each group with the median of all groups) ---------
    if (r.entity.empty() || r.time.empty() || cols.empty()) {
        na("correlation_drift", "needs a group, a time and a measure column");
    } else {
        std::vector<std::string> drift = cols;  // the target or a domain pack's main column first
        for (const std::string& first : {r.target, ec.power}) {
            const auto it = std::find(drift.begin(), drift.end(), first);
            if (it != drift.end()) std::rotate(drift.begin(), it, it + 1);
        }
        if (int(drift.size()) > o.maxDriftColumns) drift.resize(std::size_t(o.maxDriftColumns));
        for (const auto& c : drift) {
            const std::string weekly =
                "WITH med AS (SELECT " + q(r.time) + " AS t, " + approx::medianSql(finite(c), total) + " AS m FROM " + rel + " GROUP BY 1 HAVING count(DISTINCT " + q(r.entity) + ") > 1), "
                "wk AS (SELECT CAST(d." + q(r.entity) + " AS VARCHAR) AS e, date_trunc('week', d." + q(r.time) + ") AS w, corr(CASE WHEN isfinite(CAST(d." + q(c) + " AS DOUBLE)) THEN CAST(d." + q(c) +
                " AS DOUBLE) END, med.m) AS c, count(*) AS n FROM " + rel + " d JOIN med ON d." + q(r.time) + " = med.t GROUP BY 1, 2 HAVING count(*) >= 100), "
                "base AS (SELECT e, median(c) AS b FROM wk GROUP BY e HAVING median(c) >= 0.5), "  // below that the groups do not move together
                "drift AS (SELECT wk.e, wk.w, wk.c, base.b, (wk.c < base.b - " + num(o.driftDelta) + ") AS low FROM wk JOIN base USING (e)), "
                "runs AS (SELECT e, w, c, b, low, (low AND (lag(low) OVER (PARTITION BY e ORDER BY w) OR lead(low) OVER (PARTITION BY e ORDER BY w))) AS flagged FROM drift) ";
            EDA_ASSIGN_OR_RETURN(auto ents, rows(conn, weekly + "SELECT e, CAST(count(*) AS DOUBLE), CAST(min(c) AS DOUBLE), CAST(any_value(b) AS DOUBLE) FROM runs WHERE flagged GROUP BY e ORDER BY e LIMIT 20", exec));
            for (const auto& e : ents) {
                Suggestion s;
                s.kind = "correlation_drift";
                s.column = c;
                s.entity = e.name;
                s.severity = "info";
                s.title = r.entity + " " + e.name + ": " + c + " drifts from the other groups";
                s.evidence = std::to_string(int(e.v[0])) + " weeks in which the correlation of " + c + " with the median of all groups fell by more than " +
                             fmt(o.driftDelta, 1) + " below this group's usual " + fmt(e.v[2], 2) + " (lowest " + fmt(e.v[1], 2) +
                             "). Worth a look; nothing is filtered automatically.";
                s.action = "flag_rows";
                s.predicate = "(CAST(" + q(r.entity) + " AS VARCHAR) = " + quoteLiteral(e.name) + " AND date_trunc('week', " + q(r.time) + ") IN (" +
                              weekly + "SELECT w FROM runs WHERE flagged AND e = " + quoteLiteral(e.name) + "))";
                S.push_back(s);
            }
        }
    }

    lap("correlation_drift");
    // 10. duplicate_rows ----------------------------------------------------------------------------
    {
        std::string all;
        for (std::size_t i = 0; i < info.columns.size(); ++i) all += (i ? ", " : "") + q(info.columns[i].name);
        EDA_ASSIGN_OR_RETURN(auto d, row(conn, "SELECT CAST(count(*) - count(DISTINCT hash(" + all + ")) AS DOUBLE) FROM " + rel, exec));
        if (info.columns.size() < 2) {
            na("duplicate_rows", "only one column");
        } else if (!d.empty() && d[0] > 0) {
            Suggestion s;
            s.kind = "duplicate_rows";
            s.severity = "warning";
            s.title = "Duplicate rows";
            s.evidence = thousands(std::uint64_t(d[0])) + " rows (" + pct(std::uint64_t(d[0]), total) +
                         ") repeat an earlier row exactly, in every column. The affected rows include the first one of each set.";
            s.action = "drop_duplicates";
            s.predicate = "(hash(" + all + ") IN (SELECT hash(" + all + ") FROM " + rel + " GROUP BY 1 HAVING count(*) > 1))";
            S.push_back(s);
        }
    }

    const auto columnCard = [&](const char* kind, const std::string& column, const std::string& title, const std::string& evidence,
                                const char* action = "none", const char* severity = "info") {
        Suggestion s;
        s.kind = kind;
        s.column = column;
        s.severity = severity;
        s.title = title;
        s.evidence = evidence;
        s.action = action;
        s.predicate = kWholeColumn;
        S.push_back(s);
    };

    lap("duplicate_rows");
    // 11. constant_column ---------------------------------------------------------------------------
    std::set<std::string> constant;
    if (total < 20) {
        na("constant_column", "fewer than 20 rows");
    } else {
        int checked = 0;
        for (const auto& c : info.columns) {
            const auto d = distinctOf(c.name);
            if (d == 0 || d > 20 || checked++ >= 2 * o.maxColumns) continue;  // 0 = empty column (missing values)
            EDA_ASSIGN_OR_RETURN(auto top, rows(conn, "SELECT CAST(" + q(c.name) + " AS VARCHAR), CAST(count(*) AS DOUBLE), CAST(sum(count(*)) OVER () AS DOUBLE) FROM " +
                                                          rel + " WHERE " + q(c.name) + " IS NOT NULL GROUP BY 1 ORDER BY 2 DESC, 1 LIMIT 1",
                                                exec));
            if (top.empty() || top[0].v[1] < 20 || top[0].v[0] < o.constantShare * top[0].v[1]) continue;
            constant.insert(c.name);
            const bool all = top[0].v[0] == top[0].v[1];
            columnCard("constant_column", c.name, c.name + (all ? " has only one value" : " is almost constant"),
                       (all ? "All " : thousands(std::uint64_t(top[0].v[0])) + " of ") + thousands(std::uint64_t(top[0].v[1])) + " filled rows hold the value \"" +
                           top[0].name.substr(0, 40) + "\", so the column says little about differences between rows.",
                       all ? "drop_column" : "none");
        }
    }

    lap("constant_column");
    // 12. high_cardinality --------------------------------------------------------------------------
    for (const auto& c : r.categories) {
        const auto d = distinctOf(c);
        if (typeOf(c) != "VARCHAR" || d <= std::uint64_t(o.manyCategories)) continue;
        columnCard("high_cardinality", c, c + " has many categories",
                   "About " + thousands(d) + " different values" + (profile.sampled ? " in a sample of " + thousands(profile.sampledRows) + " rows" : "") +
                       ". Charts and tests by this column get very small groups; consider merging rare values, or give the column the role text or id.");
    }

    lap("high_cardinality");
    // 13. mixed_types -------------------------------------------------------------------------------
    for (const auto& c : strings) {
        const std::string v = "nullif(trim(" + q(c) + "), '')";
        const std::string isNum = "TRY_CAST(" + v + " AS DOUBLE) IS NOT NULL", isTime = "TRY_CAST(" + v + " AS TIMESTAMP) IS NOT NULL";
        EDA_ASSIGN_OR_RETURN(auto n, row(conn, "SELECT CAST(count(" + v + ") AS DOUBLE), CAST(count(*) FILTER (WHERE " + isNum + ") AS DOUBLE), CAST(count(*) FILTER (WHERE " +
                                                   isTime + ") AS DOUBLE) FROM " + rel,
                                         exec));
        if (n.size() != 3 || n[0] < 20) continue;
        const bool numbers = n[1] >= n[2];
        const double typed = numbers ? n[1] : n[2];
        if (typed < 0.5 * n[0] || typed == n[0]) continue;
        Suggestion s;
        s.kind = "mixed_types";
        s.column = c;
        s.severity = "warning";
        s.title = c + " mixes " + (numbers ? "numbers" : "dates") + " and text";
        s.evidence = thousands(std::uint64_t(typed)) + " values are " + (numbers ? "numbers" : "dates") + " but " + thousands(std::uint64_t(n[0] - typed)) +
                     " are not, so the whole column was read as text. Check those values at the source.";
        s.action = "flag_rows";
        s.predicate = "(" + v + " IS NOT NULL AND " + (numbers ? "TRY_CAST(" + v + " AS DOUBLE)" : "TRY_CAST(" + v + " AS TIMESTAMP)") + " IS NULL)";
        S.push_back(s);
    }

    lap("mixed_types");
    // 14. inconsistent_categories ("North", "north ", "NORTH") ---------------------------------------
    for (const auto& c : strings) {
        const bool category = c == r.entity || std::find(r.categories.begin(), r.categories.end(), c) != r.categories.end();
        if (!category || distinctOf(c) > 1000) continue;
        const std::string ranked = "SELECT v, n, k, row_number() OVER (PARTITION BY k ORDER BY n DESC, v) AS rn, count(*) OVER (PARTITION BY k) AS variants FROM (SELECT " +
                                   q(c) + " AS v, count(*) AS n, regexp_replace(lower(trim(" + q(c) + ")), '[\\s_-]+', ' ', 'g') AS k FROM " + rel +
                                   " WHERE trim(" + q(c) + ") <> '' GROUP BY 1)";
        EDA_ASSIGN_OR_RETURN(auto v, rows(conn, "SELECT string_agg('\"' || v || '\"', ', ' ORDER BY k, rn), CAST(count(DISTINCT k) AS DOUBLE) FROM (" + ranked +
                                                    ") WHERE variants > 1",
                                         exec));
        if (v.empty() || v[0].v[0] == 0) continue;
        std::string examples = v[0].name;
        if (examples.size() > 120) {
            std::size_t end = examples.rfind(", ", 120);
            examples = examples.substr(0, end == std::string::npos ? 0 : end) + ", …";
        }
        Suggestion s;
        s.kind = "inconsistent_categories";
        s.column = c;
        s.severity = "warning";
        s.title = "Different spellings in " + c;
        s.evidence = thousands(std::uint64_t(v[0].v[0])) + (v[0].v[0] == 1 ? " category is" : " categories are") +
                     " written in several ways that differ only in case, spaces, - or _: " + examples + ". The affected rows use a less common spelling.";
        s.action = "flag_rows";
        s.predicate = "(" + q(c) + " IN (SELECT v FROM (" + ranked + ") WHERE rn > 1))";
        S.push_back(s);
    }

    lap("inconsistent_categories");
    // 15. extreme_skew --------------------------------------------------------------------------------
    for (const auto& c : cols) {
        if (odd.count(c) || constant.count(c) || distinctOf(c) < 10) continue;
        EDA_ASSIGN_OR_RETURN(auto v, row(conn, "SELECT CAST(avg(power((v - m) / nullif(sd, 0), 3)) AS DOUBLE), CAST(any_value(med) AS DOUBLE), CAST(max(v) AS DOUBLE), CAST(min(v) AS DOUBLE) FROM (SELECT " +
                                                   x(c) + " AS v FROM " + rel + " WHERE isfinite(" + x(c) + ")), (SELECT avg(" + x(c) + ") AS m, stddev_pop(" + x(c) +
                                                   ") AS sd, " + approx::medianSql(x(c), total) + " AS med FROM " + rel + " WHERE isfinite(" + x(c) + "))",
                                         exec));
        if (v.size() != 4 || !(std::abs(v[0]) > o.skewness)) continue;
        columnCard("extreme_skew", c, c + " is extremely skewed",
                   "Skewness " + fmt(v[0], 1) + ": half of the values are " + (v[0] > 0 ? "at most " : "at least ") + fmt(v[1], 2) + " but the " +
                       (v[0] > 0 ? "largest is " + fmt(v[2], 2) : "smallest is " + fmt(v[3], 2)) +
                       ". The mean is misleading; use the median, a rank test or a log scale.");
    }

    lap("extreme_skew");
    // 16. high_correlation (also: a measure that almost equals a numeric target) ------------------------
    int pairs = 0;
    for (std::size_t a = 0; related && a < cor.columns.size(); ++a) {
        for (std::size_t b = a + 1; b < cor.columns.size(); ++b) {
            const std::string &ca = cor.columns[a], &cb = cor.columns[b];
            if (!(std::abs(corr(a, b)) >= o.highCorrelation) || odd.count(ca) || odd.count(cb)) continue;
            const bool target = ca == r.target || cb == r.target;
            if (!target && pairs++ >= 10) continue;
            const std::string sample = cor.info.reduced ? " (from a sample)" : "";
            if (target) {
                const std::string& feature = ca == r.target ? cb : ca;
                columnCard("id_or_leakage", feature, feature + " may give away the target",
                           "Its correlation with the target " + r.target + " is " + fmt(corr(a, b), 3) + sample +
                               ". Check that it is known before the target is; otherwise leave it out of models.",
                           "none", "warning");
            } else {
                columnCard("high_correlation", ca, ca + " and " + cb + " carry the same information",
                           "Their correlation is " + fmt(corr(a, b), 3) + sample + ". One of the two is usually enough.");
            }
        }
    }

    lap("high_correlation");
    // 17. class_imbalance / 18. id_or_leakage -----------------------------------------------------------
    const auto classes = distinctOf(r.target);
    const bool classTarget = !r.target.empty() && classes >= 2 && classes <= 20;
    if (!classTarget) {
        na("class_imbalance", r.target.empty() ? "no target column" : "the target is not a class (2 to 20 values)");
    } else {
        EDA_ASSIGN_OR_RETURN(auto n, rows(conn, "SELECT CAST(" + q(r.target) + " AS VARCHAR), CAST(count(*) AS DOUBLE) FROM " + rel + " WHERE " + q(r.target) +
                                                    " IS NOT NULL GROUP BY 1 ORDER BY 2 DESC, 1",
                                         exec));
        if (n.size() >= 2 && n.front().v[0] >= o.imbalanceRatio * n.back().v[0]) {
            Suggestion s;
            s.kind = "class_imbalance";
            s.column = r.target;
            s.severity = "warning";
            s.title = "Unbalanced classes in " + r.target;
            s.evidence = "The largest class \"" + n.front().name + "\" has " + thousands(std::uint64_t(n.front().v[0])) + " rows, the smallest \"" + n.back().name +
                         "\" only " + thousands(std::uint64_t(n.back().v[0])) +
                         ". Accuracy alone is misleading; compare the classes separately. The affected rows are the smallest class.";
            s.action = "none";
            s.predicate = "(CAST(" + q(r.target) + " AS VARCHAR) = " + quoteLiteral(n.back().name) + ")";
            S.push_back(s);
        }
        int checked = 0;
        for (const auto& c : info.columns) {
            const auto role = r.of(c.name);
            const bool candidate = role == ColumnRole::Category || role == ColumnRole::Measure;
            const auto d = distinctOf(c.name);
            if (!candidate || constant.count(c.name) || d < classes || d * 5 > total || d > 1000 || checked++ >= o.maxColumns) continue;
            EDA_ASSIGN_OR_RETURN(auto m, row(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(count(*) FILTER (WHERE k > 1) AS DOUBLE) FROM (SELECT count(DISTINCT " + q(r.target) +
                                                       ") AS k FROM " + rel + " WHERE " + q(c.name) + " IS NOT NULL AND " + q(r.target) +
                                                       " IS NOT NULL GROUP BY " + q(c.name) + ")",
                                             exec));
            const bool given = std::any_of(S.begin(), S.end(), [&](const Suggestion& s) { return s.kind == "id_or_leakage" && s.column == c.name; });
            if (m.size() != 2 || m[0] < 2 || m[1] > 0 || given) continue;
            columnCard("id_or_leakage", c.name, c.name + " may give away the target",
                       "Each of its " + thousands(std::uint64_t(m[0])) + " values belongs to exactly one value of the target " + r.target +
                           ". Check that it is known before the target is; otherwise leave it out of models.",
                       "none", "warning");
        }
    }
    for (const auto& c : info.columns) {
        const auto role = r.of(c.name);
        const bool counter = role == ColumnRole::Measure && isWholeNumber(c.type);  // 1, 2, 3, … without gaps
        if (total < 100 || (role != ColumnRole::Id && !counter) || distinctOf(c.name) * 10 < profile.sampledRows * 9) continue;
        EDA_ASSIGN_OR_RETURN(auto u, row(conn, "SELECT CAST(count(" + q(c.name) + ") AS DOUBLE), CAST(count(DISTINCT " + q(c.name) + ") AS DOUBLE)" +
                                                   (counter ? ", CAST(max(" + q(c.name) + ") AS DOUBLE) - CAST(min(" + q(c.name) + ") AS DOUBLE) + 1" : std::string()) +
                                                   " FROM " + rel,
                                         exec));
        if (u.size() < 2 || u[0] != double(total) || u[1] != u[0] || (counter && u[2] != u[0])) continue;
        columnCard("id_or_leakage", c.name, c.name + " identifies single rows",
                   "All " + thousands(total) + " values are different" + (counter ? " and count up without gaps" : "") +
                       ". Good for joining tables, but leave it out of models and tests: it cannot generalise.");
    }

    lap("class_imbalance");
    // 19. text_outliers (v1.2d): the texts least like any group, from the worker's outlier score -----------
    if (typeOf("text_outlier").empty() || !isNumericType(typeOf("text_outlier"))) {
        na("text_outliers", "the texts are not grouped yet");
    } else {
        const std::string sc = "CAST(text_outlier AS DOUBLE)";
        const std::uint64_t k = std::min<std::uint64_t>(500, std::max<std::uint64_t>(1, total / 100));
        EDA_ASSIGN_OR_RETURN(auto t, row(conn, "SELECT CAST(min(s) AS DOUBLE), CAST(count(*) AS DOUBLE), CAST(max(s) AS DOUBLE) FROM (SELECT " + sc + " AS s FROM " + rel +
                                                   " WHERE isfinite(" + sc + ") AND " + sc + " > 0 ORDER BY 1 DESC LIMIT " + std::to_string(k) + ")",
                                         exec));
        if (t.size() == 3 && t[1] >= 1) {
            Suggestion s;
            s.kind = "text_outliers";
            s.column = "text_outlier";
            s.severity = "info";
            s.title = "Texts unlike all groups";
            s.evidence = "The " + thousands(std::uint64_t(t[1])) + " texts with the highest outlier score (from " + fmt(t[0], 3) + " to " + fmt(t[2], 3) +
                         ", at most 1% of the rows) fit none of the groups well. They may be mistakes, rare cases or a group of their own; look at them before using the groups.";
            s.action = "flag_rows";
            s.predicate = "(isfinite(" + sc + ") AND " + sc + " >= " + num(t[0]) + ")";
            S.push_back(s);
        }
    }

    lap("text_outliers");
    // 20. near_duplicate_texts (v1.2d): the same text up to case, spaces and punctuation ---------------------
    {
        int checked = 0;
        for (const auto& c : r.texts) {
            if (typeOf(c) != "VARCHAR" || checked++ >= o.maxColumns) continue;
            const std::string key = "regexp_replace(lower(trim(" + q(c) + ")), '[^[:alnum:]]+', ' ', 'g')";
            const std::string dup = "SELECT " + key + " AS k FROM " + rel + " WHERE length(" + key + ") >= 8 GROUP BY 1 HAVING count(*) > 1";
            EDA_ASSIGN_OR_RETURN(auto v, row(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(sum(n) AS DOUBLE) FROM (SELECT count(*) AS n FROM " + rel + " WHERE " + key +
                                                       " IN (" + dup + ") GROUP BY " + key + ")",
                                             exec));
            if (v.size() != 2 || !(v[0] >= 1)) continue;
            // texts written the same way in every copy are exact duplicates; the card is about copies that differ
            EDA_ASSIGN_OR_RETURN(auto differ, row(conn, "SELECT CAST(count(*) AS DOUBLE) FROM (SELECT " + key + " AS k FROM " + rel + " WHERE " + key + " IN (" + dup +
                                                            ") GROUP BY 1 HAVING count(DISTINCT " + q(c) + ") > 1)",
                                                  exec));
            const bool differs = !differ.empty() && differ[0] >= 1;
            Suggestion s;
            s.kind = "near_duplicate_texts";
            s.column = c;
            s.severity = "info";
            s.title = "Repeated texts in " + c;
            s.evidence = thousands(std::uint64_t(v[0])) + (v[0] == 1 ? " text occurs" : " texts occur") + " more than once (" + thousands(std::uint64_t(v[1])) +
                         " rows" + (differs ? ", some written a little differently: case, spaces or punctuation" : "") +
                         "). Copies count twice in groups, labels and tests; check whether they are the same event.";
            s.action = "flag_rows";
            s.predicate = "(" + key + " IN (" + dup + "))";
            S.push_back(s);
        }
        if (r.texts.empty()) na("near_duplicate_texts", "no text column");
    }

    lap("near_duplicate_texts");
    // 21. label_inconsistency (v1.2d): a label that differs from the majority label of its text group ---------
    {
        const std::string lab = !typeOf("final_label").empty() ? "final_label" : !typeOf("text_label").empty() ? "text_label" : "";
        if (lab.empty() || typeOf("text_group").empty() || !isNumericType(typeOf("text_group"))) {
            na("label_inconsistency", "no labels on grouped texts");
        } else {
            const std::string l = "CAST(" + q(lab) + " AS VARCHAR)";
            const std::string maj = "SELECT text_group AS g, " + l + " AS l FROM " + rel + " WHERE text_group >= 0 AND " + q(lab) + " IS NOT NULL GROUP BY text_group, " + l +
                                    " QUALIFY count(*) * 2 > sum(count(*)) OVER (PARTITION BY text_group) AND sum(count(*)) OVER (PARTITION BY text_group) >= 3";
            const std::string pred = "(text_group >= 0 AND " + q(lab) + " IS NOT NULL AND text_group IN (SELECT g FROM (" + maj + ")) AND (text_group, " + l +
                                     ") NOT IN (SELECT g, l FROM (" + maj + ")))";
            EDA_ASSIGN_OR_RETURN(auto v, row(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(count(DISTINCT text_group) AS DOUBLE) FROM " + rel + " WHERE " + pred, exec));
            if (v.size() == 2 && v[0] >= 1) {
                Suggestion s;
                s.kind = "label_inconsistency";
                s.column = lab;
                s.severity = "warning";
                s.title = "Labels unlike their group in " + lab;
                s.evidence = thousands(std::uint64_t(v[0])) + (v[0] == 1 ? " row has" : " rows have") + " another label than most labelled rows of their text group (" +
                             thousands(std::uint64_t(v[1])) + (v[1] == 1 ? " group" : " groups") +
                             "). Look at them in Data > Review labels…; the labels are not changed.";
                s.action = "flag_rows";
                s.predicate = pred;
                S.push_back(s);
            }
        }
    }

    lap("label_inconsistency");
    // 22. doubtful_labels (v1.2e): rows the label check (Data > Check labels…) marks as probably mislabelled ---
    {
        if (typeOf("label_issue") != "BOOLEAN") {
            na("doubtful_labels", "the labels are not checked yet");
        } else {
            EDA_ASSIGN_OR_RETURN(auto v, row(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(0 AS DOUBLE) FROM " + rel + " WHERE label_issue", exec));
            if (v.size() == 2 && v[0] >= 1) {
                Suggestion s;
                s.kind = "doubtful_labels";
                s.column = "label_issue";
                s.severity = "warning";
                s.title = "Labels that look wrong";
                s.evidence = thousands(std::uint64_t(v[0])) + (v[0] == 1 ? " label looks" : " labels look") +
                             " wrong to the label check (a model that did not see the row prefers another label). Look at them in Data > Review labels…; the labels are not changed.";
                s.action = "flag_rows";
                s.predicate = "(label_issue IS TRUE)";
                S.push_back(s);
            }
        }
    }

    lap("doubtful_labels");
    // domain packs -----------------------------------------------------------------------------------
    EDA_RETURN_IF_ERROR(energy::run(conn, info, o.energy, out, exec));

    // common evidence: affected rows, period, timeline ----------------------------------------------
    double t0 = 0, t1 = 0;
    if (!r.time.empty()) {
        EDA_ASSIGN_OR_RETURN(auto tr, row(conn, "SELECT min(" + tExpr(r) + "), max(" + tExpr(r) + ") FROM " + rel, exec));
        if (tr.size() == 2) {
            t0 = tr[0];
            t1 = tr[1];
        }
    }
    for (auto& s : S) {
        s.rowsUsed = total;
        s.predicateTemplate = s.predicate;
        for (std::size_t p = s.predicateTemplate.find(rel); p != std::string::npos; p = s.predicateTemplate.find(rel, p + 10))
            s.predicateTemplate.replace(p, rel.size(), "{relation}");
        const bool wholeColumn = s.predicate == kWholeColumn;
        s.id = idOf(s.kind, "", s.column, wholeColumn ? s.title : s.entity + "|" + s.predicateTemplate);
        if (wholeColumn) {
            s.rowsAffected = total;
            continue;
        }
        if (r.time.empty()) {
            EDA_ASSIGN_OR_RETURN(auto c, row(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(0 AS DOUBLE) FROM " + rel + " WHERE " + s.predicate, exec));
            if (!c.empty()) s.rowsAffected = std::uint64_t(c[0]);
            continue;
        }
        // One pass over the matching rows (test week T2): a row-set predicate (flatline: rowid IN a window
        // query) is evaluated once for the count, the period and the timeline. Rows: (text, count, kind),
        // kind 1 = first time, 2 = last time, 0 = a timeline bucket.
        const int nb = o.timelineBuckets;
        const bool timeline = t1 > t0;
        const double w = timeline ? (t1 - t0) / nb : 0;
        const auto kept = flaggedRows.find(s.predicate);
        const std::string matching = kept != flaggedRows.end()
                                         ? "SELECT t, CAST(epoch(t) AS DOUBLE) AS te FROM " + kept->second
                                         : "SELECT " + q(r.time) + " AS t, " + tExpr(r) + " AS te FROM " + rel + " WHERE " + s.predicate;
        std::string sql = "WITH m AS MATERIALIZED (" + matching + ") SELECT CAST(min(t) AS VARCHAR), CAST(count(*) AS DOUBLE), CAST(1 AS DOUBLE) FROM m"
                          " UNION ALL SELECT CAST(max(t) AS VARCHAR), CAST(count(*) AS DOUBLE), CAST(2 AS DOUBLE) FROM m";
        if (timeline)
            sql += " UNION ALL SELECT CAST(LEAST(" + std::to_string(nb - 1) + ", CAST(floor((te - " + num(t0) + ") / " + num(w) +
                   ") AS BIGINT)) AS VARCHAR), CAST(count(*) AS DOUBLE), CAST(0 AS DOUBLE) FROM m GROUP BY 1";
        EDA_ASSIGN_OR_RETURN(auto ev, rows(conn, sql, exec));
        if (timeline) s.timeline.assign(std::size_t(nb), 0);
        for (const auto& e : ev) {
            if (e.v.size() != 2) continue;
            if (e.v[1] == 1) {
                s.rowsAffected = std::uint64_t(e.v[0]);
                s.timeFrom = e.name;
            } else if (e.v[1] == 2) {
                s.timeTo = e.name;
            } else if (timeline) {
                const int k = std::atoi(e.name.c_str());
                if (k >= 0 && k < nb) s.timeline[std::size_t(k)] = std::uint64_t(e.v[0]);
            }
        }
    }
    // dedupe (one per id), most severe first
    {
        std::vector<Suggestion> uniq;
        for (auto& sg : S) {
            if (std::none_of(uniq.begin(), uniq.end(), [&](const Suggestion& u) { return u.id == sg.id; })) uniq.push_back(std::move(sg));
        }
        S = std::move(uniq);
    }
    std::sort(S.begin(), S.end(), [](const Suggestion& a, const Suggestion& b) {
        auto rank = [](const std::string& s) { return s == "error" ? 0 : s == "warning" ? 1 : 2; };
        return rank(a.severity) != rank(b.severity) ? rank(a.severity) < rank(b.severity) : a.rowsAffected > b.rowsAffected;
    });
    lap("energy_pack_and_evidence");
    out.ms = sw.elapsedMs();
    return out;
}

}  // namespace eda::data::rules
