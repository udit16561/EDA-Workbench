#include "data/charts/CategoryCharts.h"
#include "data/catalog/Approx.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>

namespace eda::data::charts {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

std::string num(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}
std::string q(const std::string& c) { return quoteIdentifier(c); }
std::string text(const std::string& c) { return "CAST(" + q(c) + " AS VARCHAR)"; }
std::string finite(const std::string& c) {  // the value as DOUBLE, NULL when it is NaN or infinite
    const std::string x = numericExpr(c, false);
    return "(CASE WHEN isfinite(" + x + ") THEN " + x + " END)";
}

// Rows of (VARCHAR x texts, DOUBLE x numbers); a NULL text is marked, a NULL number is NaN.
struct Row {
    std::vector<std::string> s;
    std::vector<bool> null;
    std::vector<double> v;
};
Result<std::vector<Row>> fetch(Connection& conn, const std::string& sql, std::uint64_t texts, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, exec));
    std::vector<Row> out;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
        if (!c.valid()) break;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            Row row;
            for (std::uint64_t i = 0; i < c.columnCount(); ++i) {
                duckdb_vector vec = c.vector(i);
                std::uint64_t* validity = duckdb_vector_get_validity(vec);
                const bool null = validity && !duckdb_validity_row_is_valid(validity, r);
                if (i < texts) {
                    auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(vec));
                    row.s.push_back(null ? std::string() : std::string(duckdb_string_t_data(&d[r]), duckdb_string_t_length(d[r])));
                    row.null.push_back(null);
                } else {
                    row.v.push_back(null ? kNaN : static_cast<const double*>(duckdb_vector_get_data(vec))[r]);
                }
            }
            out.push_back(std::move(row));
        }
    }
    return out;
}

Result<std::vector<double>> numbers(Connection& conn, const std::string& sql, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, sql, 0, exec));
    return rows.empty() ? std::vector<double>() : rows[0].v;
}

std::uint64_t count(double v) { return std::isnan(v) || v < 0 ? 0 : std::uint64_t(v); }

void describe(SamplingInfo& info, std::uint64_t rowsIn, std::uint64_t pointsOut, const std::string& method) {
    info.rowsIn = rowsIn;
    info.pointsOut = pointsOut;
    info.reduced = true;
    info.method = method;
}

// "(SELECT category, value FROM ... )" of the `top` groups with the most rows.
std::string topGroups(const std::string& relation, const std::string& group, const std::string& where, int top) {
    return "SELECT " + text(group) + " AS g FROM " + relation + " WHERE " + q(group) + " IS NOT NULL AND " + where +
           " GROUP BY 1 ORDER BY count(*) DESC, 1 LIMIT " + std::to_string(top);
}

Result<std::uint64_t> distinctGroups(Connection& conn, const std::string& relation, const std::string& group, const std::string& where,
                                     const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(std::int64_t n, queryInt64(conn, "SELECT count(DISTINCT " + text(group) + ") FROM " + relation + " WHERE " + where, exec));
    return std::uint64_t(n);
}

}  // namespace

Result<BarData> categoryBars(Connection& conn, const std::string& relation, const std::string& category, const std::string& value, int top,
                             const ExecuteOptions& exec) {
    BarData out;
    const std::string mean = value.empty() ? "CAST(NULL AS DOUBLE)" : "CAST(avg(" + finite(value) + ") AS DOUBLE)";
    EDA_ASSIGN_OR_RETURN(auto totals, numbers(conn, "SELECT CAST(count(*) AS DOUBLE), CAST(count(DISTINCT " + text(category) +
                                                        ") + max(CASE WHEN " + q(category) + " IS NULL THEN 1 ELSE 0 END) AS DOUBLE) FROM " + relation,
                                              exec));
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT " + text(category) + ", CAST(count(*) AS DOUBLE), " + mean + " FROM " + relation +
                                                    " GROUP BY 1 ORDER BY 2 DESC, 1 LIMIT " + std::to_string(top),
                                          1, exec));
    std::uint64_t listed = 0;
    for (const auto& r : rows) {
        out.bars.push_back({r.s[0], r.null[0], count(r.v[0]), r.v[1]});
        listed += out.bars.back().rows;
    }
    const std::uint64_t total = totals.empty() ? 0 : count(totals[0]), categories = totals.size() < 2 ? 0 : count(totals[1]);
    out.otherRows = total - listed;
    out.otherCategories = categories > rows.size() ? categories - rows.size() : 0;
    describe(out.info, total, out.bars.size(),
             "all rows" + (out.otherCategories ? ", " + std::to_string(out.bars.size()) + " of " + std::to_string(categories) + " categories" : std::string()));
    return out;
}

Result<BoxData> boxByGroup(Connection& conn, const std::string& relation, const std::string& value, const std::string& group, int top, int bins,
                           const ExecuteOptions& exec, std::uint64_t relationRows) {
    BoxData out;
    const std::string v = finite(value);
    const std::string where = v + " IS NOT NULL";
    const std::string g = group.empty() ? "''" : text(group);
    const std::string data = "SELECT " + g + " AS g, " + v + " AS v FROM " + relation + " WHERE " + where +
                             (group.empty() ? std::string() : " AND " + g + " IN (" + topGroups(relation, group, where, top) + ")");
    EDA_ASSIGN_OR_RETURN(
        auto rows,
        fetch(conn,
              "WITH d AS (" + data + "), b AS (SELECT g, " + approx::quantileSql("v", 0.25, relationRows) + " AS q1, " + approx::medianSql("v", relationRows) + " AS m, " +
                  approx::quantileSql("v", 0.75, relationRows) + " AS q3 FROM d GROUP BY g) "
              "SELECT g, CAST(count(*) AS DOUBLE), CAST(any_value(q1) AS DOUBLE), CAST(any_value(m) AS DOUBLE), CAST(any_value(q3) AS DOUBLE), "
              "CAST(min(v) FILTER (WHERE v >= q1 - 1.5 * (q3 - q1)) AS DOUBLE), CAST(max(v) FILTER (WHERE v <= q3 + 1.5 * (q3 - q1)) AS DOUBLE), "
              "CAST(count(*) FILTER (WHERE v < q1 - 1.5 * (q3 - q1) OR v > q3 + 1.5 * (q3 - q1)) AS DOUBLE), "
              "CAST(min(v) AS DOUBLE), CAST(max(v) AS DOUBLE), CAST(avg(v) AS DOUBLE) FROM d JOIN b USING (g) GROUP BY g ORDER BY g",
              1, exec));
    std::uint64_t used = 0;
    std::map<std::string, std::size_t> index;
    for (const auto& r : rows) {
        Box b;
        b.group = r.s[0];
        b.rows = count(r.v[0]);
        b.q1 = r.v[1];
        b.median = r.v[2];
        b.q3 = r.v[3];
        b.whiskerLow = r.v[4];
        b.whiskerHigh = r.v[5];
        b.outliers = count(r.v[6]);
        b.min = r.v[7];
        b.max = r.v[8];
        b.mean = r.v[9];
        b.density.assign(std::size_t(bins), 0.0);
        out.lo = out.boxes.empty() ? b.min : std::min(out.lo, b.min);
        out.hi = out.boxes.empty() ? b.max : std::max(out.hi, b.max);
        used += b.rows;
        index[b.group] = out.boxes.size();
        out.boxes.push_back(std::move(b));
    }
    if (!out.boxes.empty()) {
        const double width = out.hi > out.lo ? (out.hi - out.lo) / bins : 1.0;
        EDA_ASSIGN_OR_RETURN(auto shape, fetch(conn, "WITH d AS (" + data + ") SELECT g, CAST(least(" + std::to_string(bins - 1) + ", floor((v - (" +
                                                         num(out.lo) + ")) / " + num(width) + ")) AS DOUBLE), CAST(count(*) AS DOUBLE) FROM d GROUP BY 1, 2",
                                               1, exec));
        for (const auto& r : shape) {
            Box& b = out.boxes[index[r.s[0]]];
            b.density[std::size_t(std::clamp(int(r.v[0]), 0, bins - 1))] = r.v[1] / double(b.rows);
        }
    }
    if (!group.empty()) {
        EDA_ASSIGN_OR_RETURN(std::uint64_t groups, distinctGroups(conn, relation, group, where, exec));
        out.otherGroups = groups - out.boxes.size();
    }
    describe(out.info, used, out.boxes.size(),
             "all values" + (out.otherGroups ? " of the " + std::to_string(out.boxes.size()) + " largest of " +
                                                   std::to_string(out.boxes.size() + out.otherGroups) + " groups"
                                             : std::string()));
    if (!approx::exactQuantiles(relationRows)) out.info.method += "; quartiles ≈ (t-digest, ±0.5 percentile points)";
    return out;
}

Result<CrosstabData> crosstab(Connection& conn, const std::string& relation, const std::string& rowColumn, const std::string& columnColumn, int top,
                              const ExecuteOptions& exec) {
    CrosstabData out;
    const std::string where = q(rowColumn) + " IS NOT NULL AND " + q(columnColumn) + " IS NOT NULL";
    EDA_ASSIGN_OR_RETURN(auto rowNames, fetch(conn, topGroups(relation, rowColumn, where, top), 1, exec));
    EDA_ASSIGN_OR_RETURN(auto columnNames, fetch(conn, topGroups(relation, columnColumn, where, top), 1, exec));
    std::map<std::string, std::size_t> rowIndex, columnIndex;
    for (const auto& r : rowNames) {
        rowIndex[r.s[0]] = out.rows.size();
        out.rows.push_back(r.s[0]);
    }
    for (const auto& r : columnNames) {
        columnIndex[r.s[0]] = out.columns.size();
        out.columns.push_back(r.s[0]);
    }
    out.counts.assign(out.rows.size() * out.columns.size(), 0);
    out.rowTotals.assign(out.rows.size(), 0);
    // columns that are not listed are folded into NULL, so the result is at most top x (top + 1) rows
    EDA_ASSIGN_OR_RETURN(auto cells, fetch(conn, "SELECT " + text(rowColumn) + ", CASE WHEN " + text(columnColumn) + " IN (" +
                                                     topGroups(relation, columnColumn, where, top) + ") THEN " + text(columnColumn) +
                                                     " END, CAST(count(*) AS DOUBLE) FROM " + relation + " WHERE " + where + " AND " + text(rowColumn) +
                                                     " IN (" + topGroups(relation, rowColumn, where, top) + ") GROUP BY 1, 2",
                                           2, exec));
    std::uint64_t listed = 0;
    for (const auto& c : cells) {
        const std::size_t i = rowIndex[c.s[0]];
        out.rowTotals[i] += count(c.v[0]);
        if (c.null[1]) continue;
        out.counts[i * out.columns.size() + columnIndex[c.s[1]]] = count(c.v[0]);
        listed += count(c.v[0]);
    }
    EDA_ASSIGN_OR_RETURN(std::int64_t total, queryInt64(conn, "SELECT count(*) FROM " + relation + " WHERE " + where, exec));
    out.otherRows = std::uint64_t(total) - listed;
    describe(out.info, std::uint64_t(total), out.counts.size(),
             "all rows with both values" + (out.otherRows ? "; " + std::to_string(out.otherRows) + " rows are in categories not shown" : std::string()));
    return out;
}

Result<ScatterMatrixData> scatterMatrix(Connection& conn, const std::string& relation, const std::vector<std::string>& columns,
                                        std::uint64_t sampleRows, const ExecuteOptions& exec) {
    ScatterMatrixData out;
    out.columns = columns;
    out.values.resize(columns.size());
    out.lo.assign(columns.size(), kNaN);
    out.hi.assign(columns.size(), kNaN);
    if (columns.empty()) return out;
    EDA_ASSIGN_OR_RETURN(std::int64_t total, queryInt64(conn, "SELECT count(*) FROM " + relation, exec));
    std::string sel;
    for (const auto& c : columns) sel += (sel.empty() ? "SELECT " : ", ") + finite(c);
    const bool sampled = std::uint64_t(total) > sampleRows;
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, sel + " FROM " + relation +
                                                    (sampled ? " USING SAMPLE " + std::to_string(sampleRows) + " ROWS (reservoir, 7)" : std::string()),
                                          0, exec));
    for (const auto& r : rows)
        for (std::size_t i = 0; i < columns.size(); ++i) {
            const double v = r.v[i];
            out.values[i].push_back(v);
            if (std::isnan(v)) continue;
            out.lo[i] = std::isnan(out.lo[i]) ? v : std::min(out.lo[i], v);
            out.hi[i] = std::isnan(out.hi[i]) ? v : std::max(out.hi[i], v);
        }
    describe(out.info, std::uint64_t(total), rows.size(),
             sampled ? "random sample of " + std::to_string(rows.size()) + " of " + std::to_string(total) + " rows" : std::string("all rows"));
    return out;
}

Result<MissingData> missingMatrix(Connection& conn, const std::string& relation,
                                  const std::vector<std::pair<std::string, std::string>>& columns, int buckets, const ExecuteOptions& exec) {
    MissingData out;
    EDA_ASSIGN_OR_RETURN(std::int64_t total, queryInt64(conn, "SELECT count(*) FROM " + relation, exec));
    if (columns.empty() || total == 0) return out;
    out.buckets = int(std::min<std::int64_t>(buckets, total));
    std::string sel = "SELECT CAST(floor((\"__eda_row_n\" - 1) * " + std::to_string(out.buckets) + ".0 / " + std::to_string(total) + ") AS DOUBLE) AS b, CAST(count(*) AS DOUBLE)";
    for (const auto& [name, type] : columns) {
        out.columns.push_back(name);
        std::string missing = q(name) + " IS NULL";
        if (type == "VARCHAR") missing += " OR trim(" + q(name) + ") = ''";
        else if (type == "DOUBLE" || type == "FLOAT") missing += " OR isnan(" + q(name) + ")";
        sel += ", CAST(count(*) FILTER (WHERE " + missing + ") AS DOUBLE)";
    }
    out.share.assign(columns.size() * std::size_t(out.buckets), 0.0);
    out.total.assign(columns.size(), 0.0);
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, sel + " FROM (SELECT *, row_number() OVER () AS \"__eda_row_n\" FROM " + relation + ") GROUP BY 1", 0, exec));
    for (const auto& r : rows) {
        const auto b = std::size_t(std::clamp(int(r.v[0]), 0, out.buckets - 1));
        for (std::size_t i = 0; i < columns.size(); ++i) {
            out.share[i * std::size_t(out.buckets) + b] = r.v[1] > 0 ? r.v[2 + i] / r.v[1] : 0;
            out.total[i] += r.v[2 + i] / double(total);
        }
    }
    describe(out.info, std::uint64_t(total), out.share.size(), "all rows, in " + std::to_string(out.buckets) + " blocks in table order");
    return out;
}

Result<SmallMultiplesData> smallMultiples(Connection& conn, const std::string& relation, const std::string& value, const std::string& group,
                                          const std::string& time, int top, int buckets, const ExecuteOptions& exec) {
    SmallMultiplesData out;
    out.time = !time.empty();
    const std::string v = finite(value);
    const std::string x = out.time ? numericExpr(time, true) : v;
    const std::string where = v + " IS NOT NULL AND " + x + " IS NOT NULL";
    const std::string data = "SELECT " + text(group) + " AS g, " + x + " AS x, " + v + " AS v FROM " + relation + " WHERE " + where + " AND " + text(group) +
                             " IN (" + topGroups(relation, group, where, top) + ")";
    EDA_ASSIGN_OR_RETURN(auto range, numbers(conn, "SELECT CAST(min(x) AS DOUBLE), CAST(max(x) AS DOUBLE), CAST(count(*) AS DOUBLE), CAST(min(CASE WHEN x = floor(x) THEN 1 ELSE 0 END) AS DOUBLE) FROM (" + data + ")", exec));
    if (range.size() != 4 || std::isnan(range[0])) return out;
    out.x0 = range[0];
    out.x1 = range[1] > range[0] ? range[1] : range[0] + 1;
    if (!out.time) {
        buckets = std::min(buckets, 24);
        if (range[3] == 1.0) {  // whole numbers: every bin covers as many possible values, so no false gaps
            const double values = range[1] - range[0] + 1, step = std::ceil(values / buckets);
            buckets = int(std::ceil(values / step));
            out.x1 = out.x0 + step * buckets;
        }
    }
    const double width = (out.x1 - out.x0) / buckets;
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT g, CAST(least(" + std::to_string(buckets - 1) + ", floor((x - (" + num(out.x0) + ")) / " + num(width) +
                                                    ")) AS DOUBLE), CAST(count(*) AS DOUBLE), CAST(avg(v) AS DOUBLE) FROM (" + data +
                                                    ") GROUP BY 1, 2 ORDER BY 1, 2",
                                          1, exec));
    for (const auto& r : rows) {
        if (out.panels.empty() || out.panels.back().group != r.s[0])
            out.panels.push_back({r.s[0], 0, std::vector<double>(std::size_t(buckets), out.time ? kNaN : 0.0)});
        Panel& p = out.panels.back();
        p.rows += count(r.v[1]);
        p.y[std::size_t(std::clamp(int(r.v[0]), 0, buckets - 1))] = out.time ? r.v[2] : r.v[1];
    }
    bool first = true;
    for (auto& p : out.panels)
        for (double& y : p.y) {
            if (!out.time) y /= double(p.rows);
            if (std::isnan(y)) continue;
            out.y0 = first ? y : std::min(out.y0, y);
            out.y1 = first ? y : std::max(out.y1, y);
            first = false;
        }
    if (!out.time) out.y0 = 0;
    if (!(out.y1 > out.y0)) out.y1 = out.y0 + 1;
    EDA_ASSIGN_OR_RETURN(std::uint64_t groups, distinctGroups(conn, relation, group, where, exec));
    out.otherGroups = groups - out.panels.size();
    describe(out.info, count(range[2]), out.panels.size() * std::size_t(buckets),
             (out.time ? "means in " : "all values in ") + std::to_string(buckets) + (out.time ? " time steps" : " bins") +
                 (out.otherGroups ? ", the " + std::to_string(out.panels.size()) + " largest of " + std::to_string(groups) + " groups" : std::string()));
    return out;
}

Result<CalendarData> calendarHeatmap(Connection& conn, const std::string& relation, const std::string& time, const std::string& value,
                                     const ExecuteOptions& exec) {
    CalendarData out;
    out.counts = value.empty();
    const std::string t = numericExpr(time, true);
    const std::string day = "CAST(floor(" + t + " / 86400.0) AS DOUBLE)";
    EDA_ASSIGN_OR_RETURN(auto range, numbers(conn, "SELECT min(" + day + "), max(" + day + "), CAST(count(" + t + ") AS DOUBLE) FROM " + relation, exec));
    if (range.size() != 3 || std::isnan(range[0])) return out;
    const auto last = std::int64_t(range[1]);
    const auto first = std::max(std::int64_t(range[0]), last - kMaxCalendarDays + 1);
    out.firstDay = first;
    const auto days = std::size_t(last - first + 1);
    out.value.assign(days, kNaN);
    out.rows.assign(days, 0);
    const std::string mean = value.empty() ? "CAST(NULL AS DOUBLE)" : "CAST(avg(" + finite(value) + ") AS DOUBLE)";
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT " + day + " AS d, CAST(count(*) AS DOUBLE), " + mean + " FROM " + relation + " WHERE " + t +
                                                    " IS NOT NULL AND " + day + " >= " + std::to_string(first) + " GROUP BY 1",
                                          0, exec));
    std::uint64_t used = 0;
    bool any = false;
    for (const auto& r : rows) {
        const std::int64_t i = std::int64_t(r.v[0]) - first;
        if (i < 0 || i >= std::int64_t(days)) continue;
        out.rows[std::size_t(i)] = count(r.v[1]);
        used += count(r.v[1]);
        const double v = value.empty() ? r.v[1] : r.v[2];
        out.value[std::size_t(i)] = v;  // NaN when every value of the day is missing
        if (std::isnan(v)) continue;
        out.lo = any ? std::min(out.lo, v) : v;
        out.hi = any ? std::max(out.hi, v) : v;
        any = true;
    }
    describe(out.info, count(range[2]), days,
             (value.empty() ? "rows per day" : "mean per day") + std::string(used < count(range[2]) ? ", the last " + std::to_string(days) + " days" : ", all days"));
    return out;
}

Result<PolarData> polarRose(Connection& conn, const std::string& relation, const std::string& angle, int sectors, const ExecuteOptions& exec) {
    PolarData out;
    out.sectors = sectors;
    out.counts.assign(std::size_t(sectors), 0);
    const std::string v = finite(angle);
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT CAST(CASE WHEN " + v + " BETWEEN 0 AND 360 THEN least(" + std::to_string(sectors - 1) + ", floor(" + v +
                                                    " / " + num(360.0 / sectors) + ")) ELSE -1 END AS DOUBLE) AS s, CAST(count(*) AS DOUBLE) FROM " + relation +
                                                    " WHERE " + v + " IS NOT NULL GROUP BY 1",
                                          0, exec));
    for (const auto& r : rows) {
        if (r.v[0] < 0) out.outside += count(r.v[1]);
        else out.counts[std::size_t(r.v[0])] += count(r.v[1]);
    }
    for (auto c : out.counts) out.used += c;
    describe(out.info, out.used + out.outside, std::size_t(sectors),
             "all values in " + std::to_string(sectors) + " sectors" + (out.outside ? "; " + std::to_string(out.outside) + " values outside 0 to 360 left out" : std::string()));
    return out;
}

}  // namespace eda::data::charts
