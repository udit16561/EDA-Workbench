#include "data/charts/EventMarkers.h"

#include <cstdio>
#include <limits>

namespace eda::data::charts {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

std::string num(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "CAST(%.17g AS DOUBLE)", v);
    return b;
}

std::string text(const std::string& column) { return "CAST(" + quoteIdentifier(column) + " AS VARCHAR)"; }

// epoch seconds; NULL for a missing or infinite time
std::string seconds(const std::string& column) {
    const std::string t = numericExpr(column, true);
    return "(CASE WHEN isfinite(" + t + ") THEN " + t + " END)";
}

bool isNull(DataChunk& c, std::uint64_t col, std::uint64_t row) {
    std::uint64_t* validity = duckdb_vector_get_validity(c.vector(col));
    return validity && !duckdb_validity_row_is_valid(validity, row);
}
double readDouble(DataChunk& c, std::uint64_t col, std::uint64_t row) {
    return isNull(c, col, row) ? kNaN : static_cast<const double*>(duckdb_vector_get_data(c.vector(col)))[row];
}
std::string readText(DataChunk& c, std::uint64_t col, std::uint64_t row) {
    if (isNull(c, col, row)) return {};
    auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(col)));
    return std::string(duckdb_string_t_data(&d[row]), duckdb_string_t_length(d[row]));
}

}  // namespace

Result<EventMatches> buildEventMatches(Connection& conn, const EventSpec& spec, const std::string& relation, const std::string& timeColumn,
                                       const std::string& entityColumn, const std::vector<std::string>& columns, const Filter& filter,
                                       const ExecuteOptions& exec) {
    if (spec.relation.empty() || spec.time.empty() || timeColumn.empty())
        return Status{ErrorCode::InvalidArgument, "event markers: a table and a time column are needed"};
    if (!(spec.tolerance >= 0)) return Status{ErrorCode::InvalidArgument, "event markers: the tolerance cannot be negative"};
    const bool byGroup = !spec.entity.empty() && !entityColumn.empty();
    const std::string noText = "CAST(NULL AS VARCHAR)";

    const std::string start = seconds(spec.time);
    std::string ev = "SELECT row_number() OVER () AS id, " + start + " AS t, ";
    ev += spec.end.empty() ? std::string("CAST(NULL AS DOUBLE)") : "CASE WHEN " + seconds(spec.end) + " > " + start + " THEN " + seconds(spec.end) + " END";
    ev += " AS t_end, " + (spec.label.empty() ? noText : "left(" + text(spec.label) + ", 200)") + " AS label, ";
    ev += (spec.entity.empty() ? noText : text(spec.entity)) + " AS entity FROM " + spec.relation + " WHERE " + start + " IS NOT NULL";
    if (byGroup && !filter.entityColumn.empty()) ev += " AND " + text(spec.entity) + " = " + quoteLiteral(filter.entityValue);

    // only the part of the series that an event can match
    const std::string key = byGroup ? text(entityColumn) : noText;
    const std::string rowTime = seconds(timeColumn);
    std::string bounds = rowTime + " <= (SELECT max(t) FROM eda_ev)";
    if (spec.tolerance > 0) bounds += " AND " + rowTime + " >= (SELECT min(t) FROM eda_ev) - " + num(spec.tolerance);
    const std::string rows = " FROM " + relation + whereSql(filter, bounds);

    // The eda_ names cannot hide a table of the user (a short name such as "s" could).
    // The join finds only the row's time, so equal times cannot make the result depend on the row
    // order; the values at that time are read afterwards.
    std::string sql = "WITH eda_ev AS MATERIALIZED (" + ev + "), eda_s AS (SELECT " + key + " AS k, " + rowTime + " AS st" + rows +
                      "), eda_m AS MATERIALIZED (SELECT ev.*, ";
    sql += spec.tolerance > 0 ? "CASE WHEN ev.t - s.st <= " + num(spec.tolerance) + " THEN s.st END" : std::string("s.st");
    sql += std::string(" AS row_t FROM eda_ev ev ASOF LEFT JOIN eda_s s ON ") + (byGroup ? "ev.entity = s.k AND " : "") + "ev.t >= s.st)";
    if (!columns.empty()) {
        sql += ", eda_hit AS (SELECT DISTINCT " + (byGroup ? std::string("entity") : noText) + " AS hk, row_t AS ht FROM eda_m WHERE row_t IS NOT NULL)";
        sql += ", eda_v AS (SELECT hk, ht";
        for (std::size_t i = 0; i < columns.size(); ++i) sql += ", avg(x" + std::to_string(i) + ") AS v" + std::to_string(i);
        sql += " FROM eda_hit hit JOIN (SELECT " + key + " AS k, " + rowTime + " AS st";
        for (std::size_t i = 0; i < columns.size(); ++i) sql += ", " + numericExpr(columns[i], false) + " AS x" + std::to_string(i);
        sql += rows + ") r ON r.st = hit.ht" + (byGroup ? " AND r.k = hit.hk" : "") + " GROUP BY hk, ht)";
    }
    sql += " SELECT m.*";
    for (std::size_t i = 0; i < columns.size(); ++i) sql += ", v.v" + std::to_string(i);
    sql += " FROM eda_m m";
    if (!columns.empty()) sql += std::string(" LEFT JOIN eda_v v ON v.ht = m.row_t") + (byGroup ? " AND v.hk = m.entity" : "");
    sql += " ORDER BY m.t, m.id";

    // the table name identifies its content, as for the time-series summaries
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : sql) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char name[64];
    std::snprintf(name, sizeof name, "eda_evt_%016llx", static_cast<unsigned long long>(h));
    EventMatches out;
    out.table = quoteIdentifier(name);
    out.columns = columns;
    EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE TABLE IF NOT EXISTS " + out.table + " AS " + sql, exec));
    return out;
}

Result<EventMarkers> eventMarkers(Connection& conn, const EventMatches& matches, double t0, double t1, int maxMarkers,
                                  const ExecuteOptions& exec) {
    EventMarkers out;
    if (matches.table.empty() || maxMarkers <= 0 || !(t1 > t0)) return out;
    const std::string from = " FROM " + matches.table + " WHERE t <= " + num(t1) + " AND coalesce(t_end, t) >= " + num(t0);
    {
        EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(count(row_t) AS DOUBLE)" + from, exec));
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid() || c.size() != 1) return out;
        out.events = static_cast<std::uint64_t>(readDouble(c, 0, 0));
        out.matched = static_cast<std::uint64_t>(readDouble(c, 1, 0));
    }
    out.grouped = out.events > static_cast<std::uint64_t>(maxMarkers);

    const std::size_t n = matches.columns.size();
    // a bucket of one event keeps that event's details (min() of one value is that value)
    const auto one = [&](const std::string& col) { return out.grouped ? "CASE WHEN count(*) = 1 THEN min(" + col + ") END" : col; };
    std::string sql = "SELECT " + one("label") + ", " + one("entity") + ", " + (out.grouped ? "min(t)" : "t") + " AS first_t, " + one("t_end") + ", " +
                      (out.grouped ? "CAST(count(*) AS DOUBLE), CAST(count(row_t) AS DOUBLE)"
                                   : "CAST(1 AS DOUBLE), CAST(CASE WHEN row_t IS NULL THEN 0 ELSE 1 END AS DOUBLE)") +
                      ", " + one("row_t");
    for (std::size_t i = 0; i < n; ++i) sql += ", " + one("v" + std::to_string(i));
    sql += from;
    if (out.grouped)
        sql += " GROUP BY LEAST(" + std::to_string(maxMarkers - 1) + ", CAST(floor((greatest(t, " + num(t0) + ") - " + num(t0) + ") / " +
               num((t1 - t0) / maxMarkers) + ") AS BIGINT)) ORDER BY first_t";
    else
        sql += " ORDER BY t, id";
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, exec));
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            EventMarker m;
            m.label = readText(c, 0, r);
            m.entity = readText(c, 1, r);
            m.t = readDouble(c, 2, r);
            m.end = readDouble(c, 3, r);
            m.count = static_cast<std::uint64_t>(readDouble(c, 4, r));
            m.matched = static_cast<std::uint64_t>(readDouble(c, 5, r));
            m.rowTime = readDouble(c, 6, r);
            for (std::size_t i = 0; i < n; ++i) m.values.push_back(readDouble(c, 7 + i, r));
            out.markers.push_back(std::move(m));
        }
    }
    return out;
}

}  // namespace eda::data::charts
