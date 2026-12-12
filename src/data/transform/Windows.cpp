#include "data/transform/Windows.h"

#include <set>

#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {
namespace {

const ColumnInfo* findColumn(const DatasetInfo& base, const std::string& name) {
    for (const auto& c : base.columns) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

bool isTimeType(const std::string& t) { return t.rfind("TIMESTAMP", 0) == 0 || t == "DATE"; }

bool isNumericType(const std::string& t) {
    for (const char* p : {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT", "UINTEGER",
                          "UBIGINT", "FLOAT", "DOUBLE", "REAL"}) {
        if (t == p) return true;
    }
    return t.rfind("DECIMAL", 0) == 0;
}

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "time windows: " + msg}; }

std::string q(const std::string& s) { return quoteIdentifier(s); }

}  // namespace

Status validateWindowSpec(const WindowSpec& spec, const DatasetInfo& base) {
    if (spec.time.empty()) return bad("choose a time column");
    const ColumnInfo* t = findColumn(base, spec.time);
    if (!t) return bad("the dataset has no column '" + spec.time + "'");
    if (!isTimeType(t->type)) return bad("'" + spec.time + "' is " + t->type + ", not a timestamp or date");
    if (!spec.entity.empty()) {
        if (!findColumn(base, spec.entity)) return bad("the dataset has no column '" + spec.entity + "'");
        if (spec.entity == spec.time) return bad("the entity and the time column must differ");
    }
    if (spec.signalColumns.empty()) return bad("choose at least one signal");
    if (spec.signalColumns.size() > static_cast<std::size_t>(kMaxWindowSignals))
        return bad("at most " + std::to_string(kMaxWindowSignals) + " signals per step");
    std::set<std::string> seen;
    for (const auto& s : spec.signalColumns) {
        const ColumnInfo* c = findColumn(base, s);
        if (!c) return bad("the dataset has no column '" + s + "'");
        if (!isNumericType(c->type)) return bad("'" + s + "' is " + c->type + ", not numeric");
        if (s == spec.time || s == spec.entity) return bad("'" + s + "' is the time or entity column");
        if (!seen.insert(s).second) return bad("'" + s + "' is listed twice");
    }
    if (spec.length < 2) return bad("a window needs at least 2 rows");
    if (spec.length > kMaxWindowLength) return bad("a window has at most " + std::to_string(kMaxWindowLength) + " rows");
    if (spec.stride < 1) return bad("the stride must be at least 1 row");
    const int overlap = (spec.length + spec.stride - 1) / spec.stride;
    if (overlap > kMaxWindowOverlap)
        return bad("length / stride is " + std::to_string(overlap) + "; at most " + std::to_string(kMaxWindowOverlap) +
                   " overlapping windows per row (raise the stride)");
    // output names must not collide (e.g. a signal called "n_rows")
    std::set<std::string> out = {"window_index", "window_start", "window_end", "n_rows", "span_seconds"};
    if (!spec.entity.empty() && !out.insert(spec.entity).second) return bad("the entity column is called '" + spec.entity + "', a reserved output name");
    for (const auto& s : spec.signalColumns) {
        for (const char* suffix : {"_mean", "_min", "_max", "_std", "_nulls"}) {
            if (!out.insert(s + suffix).second) return bad("output column '" + s + suffix + "' would appear twice");
        }
    }
    return Status::ok();
}

Result<std::string> windowSelectSql(const WindowSpec& spec, const DatasetInfo& base) {
    if (Status st = validateWindowSpec(spec, base); !st.isOk()) return st;
    const std::string L = std::to_string(spec.length);
    const std::string S = std::to_string(spec.stride);
    const bool hasEntity = !spec.entity.empty();

    // Signals become __v0, __v1, ... inside the query so that any column name is safe.
    std::string inner = "SELECT " + std::string(hasEntity ? q(spec.entity) + " AS __e, " : "") + q(spec.time) + " AS __t";
    std::string order = q(spec.time);
    for (std::size_t i = 0; i < spec.signalColumns.size(); ++i) {
        inner += ", CAST(" + q(spec.signalColumns[i]) + " AS DOUBLE) AS __v" + std::to_string(i);
        order += ", " + q(spec.signalColumns[i]) + " NULLS LAST";  // deterministic order among equal timestamps
    }
    inner += ", row_number() OVER (" + std::string(hasEntity ? "PARTITION BY " + q(spec.entity) + " " : "") + "ORDER BY " + order +
             ") - 1 AS __rn FROM " + base.relation + " WHERE " + q(spec.time) + " IS NOT NULL" +
             (hasEntity ? " AND " + q(spec.entity) + " IS NOT NULL" : "");

    // Row r belongs to the windows k with k*S <= r <= k*S + L - 1.
    const std::string expanded = "SELECT o.*, unnest(range(greatest(0, CAST(ceil((__rn - " + L + " + 1) / " + S +
                                 ") AS BIGINT)), __rn // " + S + " + 1)) AS __k FROM (" + inner + ") AS o";

    std::string sel = "SELECT " + std::string(hasEntity ? "__e AS " + q(spec.entity) + ", " : "") +
                      "__k AS window_index, min(__t) AS window_start, max(__t) AS window_end, count(*) AS n_rows, "
                      "epoch(CAST(max(__t) AS TIMESTAMP)) - epoch(CAST(min(__t) AS TIMESTAMP)) AS span_seconds";
    for (std::size_t i = 0; i < spec.signalColumns.size(); ++i) {
        const std::string v = "__v" + std::to_string(i);
        const std::string& s = spec.signalColumns[i];
        sel += ", avg(" + v + ") AS " + q(s + "_mean") + ", min(" + v + ") AS " + q(s + "_min") + ", max(" + v + ") AS " +
               q(s + "_max") + ", stddev_samp(" + v + ") AS " + q(s + "_std") + ", count(*) - count(" + v + ") AS " +
               q(s + "_nulls");
    }
    sel += " FROM (" + expanded + ") AS x GROUP BY " + std::string(hasEntity ? "__e, " : "") + "__k HAVING count(*) = " + L +
           " ORDER BY " + std::string(hasEntity ? "__e, " : "") + "__k";
    return sel;
}

}  // namespace eda::data::transform
