#include "data/charts/ChartData.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <limits>

namespace eda::data::charts {

namespace {

std::string num(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    return buf;
}

std::string thousands(std::uint64_t v) {
    std::string s = std::to_string(v), out;
    int n = 0;
    for (auto it = s.rbegin(); it != s.rend(); ++it) {
        if (n && n % 3 == 0) out.insert(out.begin(), ',');
        out.insert(out.begin(), *it);
        ++n;
    }
    return out;
}

double readDouble(DataChunk& c, std::uint64_t col, std::uint64_t row, bool* valid = nullptr) {
    duckdb_vector v = c.vector(col);
    std::uint64_t* validity = duckdb_vector_get_validity(v);
    const bool ok = !validity || duckdb_validity_row_is_valid(validity, row);
    if (valid) *valid = ok;
    if (!ok) return std::numeric_limits<double>::quiet_NaN();
    return static_cast<const double*>(duckdb_vector_get_data(v))[row];
}

std::string readText(DataChunk& c, std::uint64_t col, std::uint64_t row) {
    duckdb_vector v = c.vector(col);
    std::uint64_t* validity = duckdb_vector_get_validity(v);
    if (validity && !duckdb_validity_row_is_valid(validity, row)) return {};
    auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(v));
    return std::string(duckdb_string_t_data(&d[row]), duckdb_string_t_length(d[row]));
}

// Numbers and yes/no columns colour by their mean; anything else (text) by category.
bool meanColour(const std::string& type) {
    static const char* numeric[] = {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT", "UINTEGER",
                                    "UBIGINT", "UHUGEINT", "FLOAT", "DOUBLE", "BOOLEAN"};
    for (const char* n : numeric)
        if (type == n) return true;
    return type.rfind("DECIMAL", 0) == 0;
}

std::int64_t readInt(DataChunk& c, std::uint64_t col, std::uint64_t row) {
    duckdb_vector v = c.vector(col);
    std::uint64_t* validity = duckdb_vector_get_validity(v);
    if (validity && !duckdb_validity_row_is_valid(validity, row)) return 0;
    return static_cast<const std::int64_t*>(duckdb_vector_get_data(v))[row];
}

}  // namespace

std::string numericExpr(const std::string& column, bool time) {
    const std::string q = quoteIdentifier(column);
    if (time) return "CAST(epoch(" + q + ") AS DOUBLE)";
    const std::string x = "CAST(" + q + " AS DOUBLE)";
    return "(CASE WHEN isfinite(" + x + ") THEN " + x + " END)";
}

std::string bucketLabelSql(const std::string& bucket, const std::string& key) {
    if (bucket == "year") return "strftime(" + key + ", '%Y')";
    if (bucket == "quarter") return "strftime(" + key + ", '%Y') || '-Q' || CAST(quarter(" + key + ") AS VARCHAR)";
    if (bucket == "month") return "strftime(" + key + ", '%Y-%m')";
    if (bucket == "hour") return "strftime(" + key + ", '%Y-%m-%d %H:00')";
    return "strftime(" + key + ", '%Y-%m-%d')";  // day, week (its Monday)
}

std::string roseSectorSql(const std::string& column, int sectors) {
    const int n = sectors < 4 ? 4 : sectors > 72 ? 72 : sectors;
    const double width = 360.0 / n;
    const std::string x = numericExpr(column, false);
    const std::string d = "((((CASE WHEN isfinite(" + x + ") THEN " + x + " END)) % 360 + 360) % 360)";
    return "CAST(floor((" + d + " + " + num(width / 2) + ") / " + num(width) + ") AS BIGINT) % " + std::to_string(n);
}

std::string categoryLabelSql(const std::string& column, const std::string& kind) {
    const std::string c = quoteIdentifier(column);
    if (kind.empty()) return "CAST(" + c + " AS VARCHAR)";
    if (kind == "number") {
        const std::string x = numericExpr(column, false);
        return "CAST((CASE WHEN isfinite(" + x + ") THEN " + x + " END) AS VARCHAR)";
    }
    if (kind.rfind("sectors:", 0) == 0) return "CAST(" + roseSectorSql(column, std::atoi(kind.c_str() + 8)) + " AS VARCHAR)";
    if (kind == "hour" || kind == "day" || kind == "week" || kind == "month" || kind == "quarter" || kind == "year")
        return bucketLabelSql(kind, "date_trunc('" + kind + "', " + c + ")");
    return "CAST(" + c + " AS VARCHAR)";
}

std::string whereSql(const Filter& f, const std::string& extra) {
    std::string w;
    auto add = [&](const std::string& cond) { w += (w.empty() ? " WHERE " : " AND ") + cond; };
    for (const auto& r : f.ranges)  // the plain value: a finite range leaves out NaN and infinity anyway
        add((r.time ? numericExpr(r.column, true) : "CAST(" + quoteIdentifier(r.column) + " AS DOUBLE)") + " BETWEEN " + num(r.lo) + " AND " + num(r.hi));
    for (const auto& v : f.values) {
        if (v.values.empty()) continue;
        std::string in;
        for (const auto& x : v.values) in += (in.empty() ? "" : ", ") + quoteLiteral(x);
        add(categoryLabelSql(v.column, v.kind) + " IN (" + in + ")");
    }
    if (!f.entityColumn.empty()) add("CAST(" + quoteIdentifier(f.entityColumn) + " AS VARCHAR) = " + quoteLiteral(f.entityValue));
    if (!extra.empty()) add(extra);
    return w;
}

Result<ColumnRange> columnRange(Connection& conn, const std::string& relation, const std::string& column, bool time,
                                const Filter& filter, const ExecuteOptions& exec) {
    const std::string x = numericExpr(column, time);
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, "SELECT min(" + x + "), max(" + x + "), count(" + x + ") FROM " + relation + whereSql(filter), exec));
    EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
    ColumnRange r;
    if (!c.valid() || c.size() != 1) return r;
    r.lo = readDouble(c, 0, 0);
    r.hi = readDouble(c, 1, 0);
    r.count = static_cast<std::uint64_t>(readInt(c, 2, 0));
    if (std::isnan(r.lo)) r.lo = r.hi = 0;
    return r;
}

Result<TimeSeriesData> timeSeries(Connection& conn, const std::string& relation, const std::string& timeColumn,
                                  const std::vector<std::string>& columns, double t0, double t1, int buckets,
                                  const Filter& filter, const ExecuteOptions& exec) {
    TimeSeriesData out;
    out.t0 = t0;
    out.t1 = t1;
    if (columns.empty() || buckets <= 0 || !(t1 > t0)) return out;
    const double w = (t1 - t0) / buckets;
    const std::string t = numericExpr(timeColumn, true);
    // the last row (t == t1) belongs to the last bucket, not to an extra one
    std::string sel = "SELECT LEAST(" + std::to_string(buckets - 1) + ", CAST(floor((" + t + " - " + num(t0) + ") / " + num(w) + ") AS BIGINT)) AS b, count(*)";
    for (const auto& c : columns) {
        const std::string v = numericExpr(c, false);
        sel += ", min(" + v + "), max(" + v + "), avg(" + v + ")";
    }
    sel += " FROM " + relation + whereSql(filter, t + " >= " + num(t0) + " AND " + t + " <= " + num(t1)) + " GROUP BY 1 ORDER BY 1";
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sel, exec));
    out.series.resize(columns.size());
    for (std::size_t i = 0; i < columns.size(); ++i) out.series[i].name = columns[i];
    std::uint64_t buckOut = 0;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            const auto b = readInt(c, 0, r);
            const auto n = static_cast<std::uint64_t>(readInt(c, 1, r));
            out.info.rowsIn += n;
            ++buckOut;
            const double tb = t0 + double(std::min<std::int64_t>(b, buckets - 1)) * w;
            for (std::size_t i = 0; i < columns.size(); ++i) {
                bool ok = true;
                const double mn = readDouble(c, 2 + i * 3, r, &ok);
                if (!ok) continue;  // all values NULL in this bucket: a gap
                auto& s = out.series[i];
                s.t.push_back(tb);
                s.min.push_back(mn);
                s.max.push_back(readDouble(c, 3 + i * 3, r));
                s.mean.push_back(readDouble(c, 4 + i * 3, r));
            }
        }
    }
    out.info.pointsOut = buckOut;
    out.info.reduced = out.info.rowsIn > buckOut;
    out.info.method = out.info.reduced ? "min/max envelope of " + thousands(out.info.rowsIn) + " rows in " + thousands(buckOut) + " buckets"
                                       : "all " + thousands(out.info.rowsIn) + " rows";
    return out;
}

Result<HistogramData> histogram(Connection& conn, const std::string& relation, const std::string& column, bool time, int bins,
                                const Filter& filter, const std::optional<Filter>& selection, const ExecuteOptions& exec) {
    HistogramData out;
    EDA_ASSIGN_OR_RETURN(ColumnRange cr, columnRange(conn, relation, column, time, filter, exec));
    out.lo = cr.lo;
    out.hi = cr.hi > cr.lo ? cr.hi : cr.lo + 1;
    out.counts.assign(std::size_t(bins), 0);
    if (cr.count == 0) return out;
    const std::string x = numericExpr(column, time);
    const double w = (out.hi - out.lo) / bins;
    std::string sel = "SELECT LEAST(" + std::to_string(bins - 1) + ", CAST(floor((" + x + " - " + num(out.lo) + ") / " + num(w) +
                      ") AS BIGINT)) AS b, count(*)";
    if (selection) {
        std::string cond = whereSql(*selection);
        cond = cond.empty() ? "true" : cond.substr(7);  // strip " WHERE "
        sel += ", count(*) FILTER (WHERE " + cond + ")";
        out.selected.assign(std::size_t(bins), 0);
    }
    sel += " FROM " + relation + whereSql(filter, x + " IS NOT NULL") + " GROUP BY 1";
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sel, exec));
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            const auto b = readInt(c, 0, r);
            if (b < 0 || b >= bins) continue;
            out.counts[std::size_t(b)] = static_cast<std::uint64_t>(readInt(c, 1, r));
            if (selection) out.selected[std::size_t(b)] = static_cast<std::uint64_t>(readInt(c, 2, r));
        }
    }
    out.info.rowsIn = cr.count;
    out.info.pointsOut = std::uint64_t(bins);
    out.info.reduced = true;
    out.info.method = "all " + thousands(cr.count) + " values in " + std::to_string(bins) + " bins";
    return out;
}

// The bins of density() coloured by a text column: rows per bin and category first, then per bin the
// category with the most rows (ties: the lower index, the first by name), so the colours never depend
// on the scan order.
static Result<DensityData> densityByCategory(Connection& conn, const std::string& relation, const std::string& ex, const std::string& ey,
                                             int nx, int ny, const std::string& colorColumn, const Filter& filter,
                                             const std::optional<Filter>& selection, const ExecuteOptions& exec, DensityData out) {
    const std::string where = whereSql(filter, ex + " IS NOT NULL AND " + ey + " IS NOT NULL");
    const std::string v = "CAST(" + quoteIdentifier(colorColumn) + " AS VARCHAR)";
    EDA_ASSIGN_OR_RETURN(QueryResult top, execute(conn, "SELECT " + v + " AS v FROM " + relation + where + " AND " + v +
                                                            " IS NOT NULL GROUP BY v ORDER BY count(*) DESC, v LIMIT " +
                                                            std::to_string(kDensityCategories + 1),
                                                      exec));
    std::vector<std::string> names;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, top.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) names.push_back(readText(c, 0, r));
    }
    const bool other = names.size() > std::size_t(kDensityCategories);
    if (other) names.resize(kDensityCategories);
    std::sort(names.begin(), names.end());
    std::string cat = "CASE WHEN " + v + " IS NULL THEN NULL";
    for (std::size_t i = 0; i < names.size(); ++i) cat += " WHEN " + v + " = " + quoteLiteral(names[i]) + " THEN " + std::to_string(i);
    cat += " ELSE " + std::to_string(names.size()) + " END";
    out.categories = names;
    if (other) out.categories.push_back("Other");
    const double wx = (out.x1 - out.x0) / nx, wy = (out.y1 - out.y0) / ny;
    std::string inner = "SELECT LEAST(" + std::to_string(nx - 1) + ", CAST(floor((" + ex + " - " + num(out.x0) + ") / " + num(wx) +
                        ") AS BIGINT)) AS ix, LEAST(" + std::to_string(ny - 1) + ", CAST(floor((" + ey + " - " + num(out.y0) + ") / " +
                        num(wy) + ") AS BIGINT)) AS iy, " + cat + " AS cat, count(*) AS n";
    if (selection) {
        std::string cond = whereSql(*selection);
        cond = cond.empty() ? "true" : cond.substr(7);
        inner += ", count(*) FILTER (WHERE " + cond + ") AS s";
    } else {
        inner += ", CAST(0 AS BIGINT) AS s";
    }
    inner += " FROM " + relation + where + " GROUP BY ix, iy, cat";
    const std::string sel = "SELECT ix, iy, CAST(sum(n) AS BIGINT), CAST(arg_max(cat, n * 64 - cat) FILTER (WHERE cat IS NOT NULL) AS DOUBLE), "
                            "CAST(sum(s) AS BIGINT) FROM (" + inner + ") GROUP BY ix, iy";
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sel, exec));
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            DensityBin b;
            b.ix = int(readInt(c, 0, r));
            b.iy = int(readInt(c, 1, r));
            b.count = static_cast<std::uint64_t>(readInt(c, 2, r));
            bool ok = true;
            const double k = readDouble(c, 3, r, &ok);
            b.category = ok && !std::isnan(k) ? int(k) : -1;
            b.selected = static_cast<std::uint64_t>(readInt(c, 4, r));
            out.info.rowsIn += b.count;
            out.bins.push_back(b);
        }
    }
    out.info.pointsOut = out.bins.size();
    out.info.reduced = true;
    out.info.method = "2-D bins of all " + thousands(out.info.rowsIn) + " points (" + std::to_string(nx) + "x" + std::to_string(ny) + ")";
    return out;
}

Result<DensityData> density(Connection& conn, const std::string& relation, const std::string& x, bool xTime, const std::string& y,
                            bool yTime, int nx, int ny, const std::string& colorColumn, const Filter& filter,
                            const std::optional<Filter>& selection, const ExecuteOptions& exec) {
    DensityData out;
    out.nx = nx;
    out.ny = ny;
    EDA_ASSIGN_OR_RETURN(ColumnRange rx, columnRange(conn, relation, x, xTime, filter, exec));
    EDA_ASSIGN_OR_RETURN(ColumnRange ry, columnRange(conn, relation, y, yTime, filter, exec));
    out.x0 = rx.lo;
    out.x1 = rx.hi > rx.lo ? rx.hi : rx.lo + 1;
    out.y0 = ry.lo;
    out.y1 = ry.hi > ry.lo ? ry.hi : ry.lo + 1;
    const std::string ex = numericExpr(x, xTime), ey = numericExpr(y, yTime);
    const double wx = (out.x1 - out.x0) / nx, wy = (out.y1 - out.y0) / ny;
    out.hasColor = !colorColumn.empty();
    if (out.hasColor) {
        auto type = queryString(conn, "SELECT typeof(" + quoteIdentifier(colorColumn) + ") FROM " + relation + " LIMIT 1", exec);
        if (type.isOk() && !meanColour(*type)) {
            return densityByCategory(conn, relation, ex, ey, nx, ny, colorColumn, filter, selection, exec, out);
        }
    }
    std::string sel = "SELECT LEAST(" + std::to_string(nx - 1) + ", CAST(floor((" + ex + " - " + num(out.x0) + ") / " + num(wx) +
                      ") AS BIGINT)) AS ix, LEAST(" + std::to_string(ny - 1) + ", CAST(floor((" + ey + " - " + num(out.y0) + ") / " +
                      num(wy) + ") AS BIGINT)) AS iy, count(*)";
    // a typed DOUBLE: a bare 0.0 literal is DECIMAL(2,1) in DuckDB (16-bit storage), which must not be read as double
    sel += out.hasColor ? ", avg(" + numericExpr(colorColumn, false) + ")" : ", CAST(0 AS DOUBLE)";
    if (selection) {
        std::string cond = whereSql(*selection);
        cond = cond.empty() ? "true" : cond.substr(7);
        sel += ", count(*) FILTER (WHERE " + cond + ")";
    }
    sel += " FROM " + relation + whereSql(filter, ex + " IS NOT NULL AND " + ey + " IS NOT NULL") + " GROUP BY ix, iy";
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sel, exec));
    bool first = true;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            DensityBin b;
            b.ix = int(readInt(c, 0, r));
            b.iy = int(readInt(c, 1, r));
            b.count = static_cast<std::uint64_t>(readInt(c, 2, r));
            bool ok = true;
            b.colorMean = readDouble(c, 3, r, &ok);
            if (!ok || std::isnan(b.colorMean)) b.colorMean = 0;
            if (selection) b.selected = static_cast<std::uint64_t>(readInt(c, 4, r));
            if (out.hasColor && ok) {
                out.colorMin = first ? b.colorMean : std::min(out.colorMin, b.colorMean);
                out.colorMax = first ? b.colorMean : std::max(out.colorMax, b.colorMean);
                first = false;
            }
            out.info.rowsIn += b.count;
            out.bins.push_back(b);
        }
    }
    out.info.pointsOut = out.bins.size();
    out.info.reduced = true;
    out.info.method = "2-D bins of all " + thousands(out.info.rowsIn) + " points (" + std::to_string(nx) + "x" + std::to_string(ny) + ")";
    return out;
}

Result<CorrelationData> correlation(Connection& conn, const std::string& relation, const std::vector<std::string>& columns,
                                    std::uint64_t sampleRows, const Filter& filter, const ExecuteOptions& exec) {
    CorrelationData out;
    out.columns = columns;
    const std::size_t n = columns.size();
    out.r.assign(n * n, std::numeric_limits<double>::quiet_NaN());
    if (n == 0) return out;
    EDA_ASSIGN_OR_RETURN(std::uint64_t rows, countRows(conn, relation, filter, exec));
    const bool sampled = rows > sampleRows;
    const std::string src = "(SELECT * FROM " + relation + whereSql(filter) + ")" +
                            (sampled ? " USING SAMPLE " + std::to_string(sampleRows) + " ROWS (reservoir, 7)" : std::string());
    std::string sel = "SELECT 0";
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j) sel += ", corr(" + numericExpr(columns[i], false) + ", " + numericExpr(columns[j], false) + ")";
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sel + " FROM " + src, exec));
    EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
    std::uint64_t k = 1;
    for (std::size_t i = 0; i < n; ++i) {
        out.r[i * n + i] = 1.0;
        for (std::size_t j = i + 1; j < n; ++j) {
            const double v = (c.valid() && c.size() == 1) ? readDouble(c, k, 0) : std::numeric_limits<double>::quiet_NaN();
            ++k;
            out.r[i * n + j] = out.r[j * n + i] = v;
        }
    }
    out.info.rowsIn = sampled ? sampleRows : rows;
    out.info.pointsOut = n * n;
    out.info.reduced = sampled;
    out.info.method = sampled ? "Pearson r on a sample of " + thousands(sampleRows) + " of " + thousands(rows) + " rows"
                              : "Pearson r on all " + thousands(rows) + " rows";
    return out;
}

Result<Pyramid> buildPyramid(Connection& conn, const std::string& relation, const std::string& timeColumn, const std::string& column,
                             double t0, double t1, int buckets, const Filter& filter, const ExecuteOptions& exec) {
    Pyramid p;
    p.column = column;
    p.t0 = t0;
    p.buckets = buckets;
    p.width = (t1 - t0) / buckets;
    // the table name identifies its content (relation, columns, range, filter)
    const std::string key = relation + "|" + timeColumn + "|" + column + "|" + num(t0) + "|" + num(t1) + "|" + std::to_string(buckets) + "|" +
                            whereSql(filter);
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : key) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char name[64];
    std::snprintf(name, sizeof name, "eda_pyr_%016llx", static_cast<unsigned long long>(h));
    p.table = quoteIdentifier(name);
    const std::string t = numericExpr(timeColumn, true), v = numericExpr(column, false);
    const std::string sql = "CREATE TABLE IF NOT EXISTS " + p.table + " AS SELECT LEAST(" + std::to_string(buckets - 1) + ", CAST(floor((" + t +
                            " - " + num(t0) + ") / " + num(p.width) + ") AS BIGINT)) AS b, min(" + v + ") AS mn, max(" + v + ") AS mx, sum(" + v +
                            ") AS sm, count(" + v + ") AS cnt, count(*) AS rows FROM " + relation + whereSql(filter, t + " IS NOT NULL") +
                            " GROUP BY 1 ORDER BY 1";
    EDA_RETURN_IF_ERROR(executeStatement(conn, sql, exec));
    return p;
}

Result<Pyramid> coarsenPyramid(Connection& conn, const Pyramid& fine, int factor, const ExecuteOptions& exec) {
    Pyramid p = fine;
    p.width = fine.width * factor;
    p.buckets = fine.buckets / factor;
    std::string base = fine.table;
    if (base.size() > 2 && base.front() == '"') base = base.substr(1, base.size() - 2);
    p.table = quoteIdentifier(base + "_c" + std::to_string(p.buckets));
    const std::string f = std::to_string(factor);
    EDA_RETURN_IF_ERROR(executeStatement(conn,
                                         "CREATE TABLE IF NOT EXISTS " + p.table + " AS SELECT b // " + f + " AS b, min(mn) AS mn, max(mx) AS mx, "
                                         "sum(sm) AS sm, CAST(sum(cnt) AS BIGINT) AS cnt, CAST(sum(rows) AS BIGINT) AS rows FROM " +
                                             fine.table + " GROUP BY 1 ORDER BY 1",
                                         exec));
    return p;
}

Result<TimeSeriesData> timeSeriesFromPyramids(Connection& conn, const std::vector<Pyramid>& pyramids, double t0, double t1, int buckets,
                                              const ExecuteOptions& exec) {
    TimeSeriesData out;
    out.t0 = t0;
    out.t1 = t1;
    if (pyramids.empty() || buckets <= 0 || !(t1 > t0)) return out;
    const double w = (t1 - t0) / buckets;
    std::uint64_t rows = 0, outBuckets = 0;
    for (const auto& p : pyramids) {
        Series s;
        s.name = p.column;
        // bucket start of each summary row, re-bucketed to the requested width
        const std::string tb = "(" + num(p.t0) + " + b * " + num(p.width) + ")";
        const long long bLo = static_cast<long long>(std::floor((t0 - p.t0) / p.width));
        const long long bHi = static_cast<long long>(std::ceil((t1 - p.t0) / p.width));
        const std::string sql = "SELECT LEAST(" + std::to_string(buckets - 1) + ", CAST(floor((" + tb + " - " + num(t0) + ") / " + num(w) +
                                ") AS BIGINT)) AS k, min(mn), max(mx), sum(sm) / NULLIF(sum(cnt), 0), CAST(sum(rows) AS BIGINT) FROM " + p.table +
                                " WHERE b BETWEEN " + std::to_string(bLo) + " AND " + std::to_string(bHi) + " GROUP BY k ORDER BY k";
        EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, exec));
        std::uint64_t r = 0, nb = 0;
        for (;;) {
            EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
            if (!c.valid()) break;
            for (std::uint64_t i = 0; i < c.size(); ++i) {
                const auto k = readInt(c, 0, i);
                r += static_cast<std::uint64_t>(readInt(c, 4, i));
                ++nb;
                bool ok = true;
                const double mn = readDouble(c, 1, i, &ok);
                if (!ok || k < 0) continue;
                s.t.push_back(t0 + double(k) * w);
                s.min.push_back(mn);
                s.max.push_back(readDouble(c, 2, i));
                s.mean.push_back(readDouble(c, 3, i));
            }
        }
        rows = std::max(rows, r);
        outBuckets = std::max(outBuckets, nb);
        out.series.push_back(std::move(s));
    }
    out.info.rowsIn = rows;
    out.info.pointsOut = outBuckets;
    out.info.reduced = true;
    out.info.method = "min/max envelope of " + thousands(rows) + " rows in " + thousands(outBuckets) + " buckets (from a summary)";
    return out;
}

Result<std::vector<std::uint64_t>> binCounts(Connection& conn, const std::string& relation, const std::string& column, bool time, int bins,
                                             double lo, double hi, const Filter& where, const ExecuteOptions& exec) {
    std::vector<std::uint64_t> out(std::size_t(bins), 0);
    const std::string x = numericExpr(column, time);
    const double w = (hi - lo) / bins;
    const std::string sql = "SELECT LEAST(" + std::to_string(bins - 1) + ", CAST(floor((" + x + " - " + num(lo) + ") / " + num(w) +
                            ") AS BIGINT)) AS b, count(*) FROM " + relation + whereSql(where, x + " IS NOT NULL") + " GROUP BY 1";
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, exec));
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            const auto b = readInt(c, 0, r);
            if (b >= 0 && b < bins) out[std::size_t(b)] = static_cast<std::uint64_t>(readInt(c, 1, r));
        }
    }
    return out;
}

Result<std::vector<DensityBin>> densitySelected(Connection& conn, const std::string& relation, const DensityData& base, const std::string& x,
                                                bool xTime, const std::string& y, bool yTime, const Filter& where, const ExecuteOptions& exec) {
    std::vector<DensityBin> out;
    const std::string ex = numericExpr(x, xTime), ey = numericExpr(y, yTime);
    const double wx = (base.x1 - base.x0) / base.nx, wy = (base.y1 - base.y0) / base.ny;
    const std::string sql = "SELECT LEAST(" + std::to_string(base.nx - 1) + ", CAST(floor((" + ex + " - " + num(base.x0) + ") / " + num(wx) +
                            ") AS BIGINT)) AS ix, LEAST(" + std::to_string(base.ny - 1) + ", CAST(floor((" + ey + " - " + num(base.y0) + ") / " +
                            num(wy) + ") AS BIGINT)) AS iy, count(*) FROM " + relation +
                            whereSql(where, ex + " IS NOT NULL AND " + ey + " IS NOT NULL") + " GROUP BY ix, iy";
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, exec));
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            DensityBin b;
            b.ix = int(readInt(c, 0, r));
            b.iy = int(readInt(c, 1, r));
            b.selected = static_cast<std::uint64_t>(readInt(c, 2, r));
            out.push_back(b);
        }
    }
    return out;
}

Result<std::uint64_t> countRows(Connection& conn, const std::string& relation, const Filter& filter, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(std::int64_t n, queryInt64(conn, "SELECT count(*) FROM " + relation + whereSql(filter), exec));
    return static_cast<std::uint64_t>(n);
}

}  // namespace eda::data::charts
