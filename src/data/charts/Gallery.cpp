#include "data/charts/Gallery.h"
#include "data/catalog/Approx.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <set>

namespace eda::data::charts {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
const char* const kOther = "Other";

std::string q(const std::string& c) { return quoteIdentifier(c); }
std::string text(const std::string& c) { return "CAST(" + q(c) + " AS VARCHAR)"; }
std::string finite(const std::string& c) {
    const std::string x = numericExpr(c, false);
    return "(CASE WHEN isfinite(" + x + ") THEN " + x + " END)";
}
std::string num(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}
std::string label(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.4g", v);
    return b;
}

// Rows of (VARCHAR x texts, DOUBLE x numbers); a NULL number is NaN (as in CategoryCharts.cpp).
struct Row {
    std::vector<std::string> s;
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
                } else {
                    row.v.push_back(null ? kNaN : static_cast<const double*>(duckdb_vector_get_data(vec))[r]);
                }
            }
            out.push_back(std::move(row));
        }
    }
    return out;
}

std::string typeOf(const DatasetInfo& ds, const std::string& column) {
    for (const auto& c : ds.columns)
        if (c.name == column) return c.type;
    return {};
}
bool isTimeType(const std::string& t) { return t.rfind("TIMESTAMP", 0) == 0 || t == "DATE"; }
bool isNumberType(const std::string& t) {
    for (const char* k : {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT", "UINTEGER", "UBIGINT", "FLOAT", "DOUBLE",
                          "DECIMAL", "REAL"})
        if (t.rfind(k, 0) == 0) return true;
    return false;
}

Status checkColumn(const DatasetInfo& ds, const std::string& c, const char* role) {
    if (typeOf(ds, c).empty()) return Status(ErrorCode::InvalidArgument, std::string(role) + " column \"" + c + "\" is not in the dataset");
    return Status::ok();
}

// The time bucket with at most kGalleryMaxCategories points over [lo, hi] (epoch seconds).
std::string autoBucket(double lo, double hi, int maxPoints) {
    const double span = std::max(0.0, hi - lo);
    const std::pair<const char*, double> buckets[] = {{"hour", 3600},           {"day", 86400},       {"week", 7 * 86400.0},
                                                      {"month", 30.44 * 86400}, {"quarter", 91.3 * 86400}, {"year", 365.25 * 86400}};
    for (const auto& [name, seconds] : buckets)
        if (span / seconds <= maxPoints) return name;
    return "year";
}
std::string bucketLabel(const std::string& bucket, const std::string& key) { return bucketLabelSql(bucket, key); }

}  // namespace

const std::vector<GalleryKind>& galleryKinds() {
    static const std::vector<GalleryKind> k = {GalleryKind::Line,   GalleryKind::Area,   GalleryKind::Column,    GalleryKind::Pie,
                                               GalleryKind::Donut,  GalleryKind::Rose,   GalleryKind::Radar,     GalleryKind::Bubble,
                                               GalleryKind::Waterfall, GalleryKind::Combo, GalleryKind::Kpi,
                                               GalleryKind::StepLine, GalleryKind::RangeArea, GalleryKind::Histogram, GalleryKind::Pareto,
                                               GalleryKind::Treemap, GalleryKind::Funnel, GalleryKind::Slope, GalleryKind::DualLine};
    return k;
}

const char* galleryKindId(GalleryKind k) {
    switch (k) {
        case GalleryKind::Line: return "line";
        case GalleryKind::Area: return "area";
        case GalleryKind::Column: return "column";
        case GalleryKind::Pie: return "pie";
        case GalleryKind::Donut: return "donut";
        case GalleryKind::Rose: return "rose";
        case GalleryKind::Radar: return "radar";
        case GalleryKind::Bubble: return "bubble";
        case GalleryKind::Waterfall: return "waterfall";
        case GalleryKind::Combo: return "combo";
        case GalleryKind::Kpi: return "kpi";
        case GalleryKind::StepLine: return "step_line";
        case GalleryKind::RangeArea: return "range_area";
        case GalleryKind::Histogram: return "histogram";
        case GalleryKind::Pareto: return "pareto";
        case GalleryKind::Treemap: return "treemap";
        case GalleryKind::Funnel: return "funnel";
        case GalleryKind::Slope: return "slope";
        case GalleryKind::DualLine: return "dual_line";
    }
    return "column";
}

std::optional<GalleryKind> galleryKindFromId(const std::string& id) {
    for (GalleryKind k : galleryKinds())
        if (id == galleryKindId(k)) return k;
    return std::nullopt;
}

std::string galleryAggregate(const std::string& agg, const std::string& measure, std::uint64_t rows) {
    if (measure.empty()) return "CAST(count(*) AS DOUBLE)";
    if (agg == "count") return "CAST(count(" + finite(measure) + ") AS DOUBLE)";
    if (agg == "median") return approx::medianSql(finite(measure), rows);
    static const std::set<std::string> ok = {"sum", "avg", "min", "max", "median"};
    return "CAST(" + (ok.count(agg) ? agg : std::string("sum")) + "(" + finite(measure) + ") AS DOUBLE)";
}

std::vector<std::string> roseSectorLabels(int sectors) {
    static const char* const sixteen[] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
    std::vector<std::string> out;
    if (sectors == 4 || sectors == 8 || sectors == 16) {
        for (int i = 0; i < sectors; ++i) out.push_back(sixteen[i * (16 / sectors)]);
        return out;
    }
    for (int i = 0; i < sectors; ++i) out.push_back(std::to_string(static_cast<int>(std::lround(360.0 * i / sectors))) + "°");
    return out;
}

Result<SlicerValues> slicerValues(Connection& conn, const DatasetInfo& ds, const std::string& column, int limit, const ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(checkColumn(ds, column, "slicer"));
    SlicerValues out;
    const std::string type = typeOf(ds, column);
    const std::string rel = ds.relation;
    if (isTimeType(type) || isNumberType(type)) {
        out.kind = isTimeType(type) ? SlicerValues::Kind::Time : SlicerValues::Kind::Number;
        const std::string x = out.kind == SlicerValues::Kind::Time ? numericExpr(column, true) : finite(column);
        EDA_ASSIGN_OR_RETURN(auto r, fetch(conn, "SELECT CAST(min(" + x + ") AS DOUBLE), CAST(max(" + x + ") AS DOUBLE) FROM " + rel, 0, exec));
        if (!r.empty() && !std::isnan(r[0].v[0])) out.lo = r[0].v[0], out.hi = r[0].v[1];
        return out;
    }
    const int n = std::clamp(limit, 1, 5000);
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT " + text(column) + ", CAST(count(*) AS DOUBLE) FROM " + rel + " WHERE " + q(column) +
                                                    " IS NOT NULL GROUP BY 1 ORDER BY 2 DESC, 1 LIMIT " + std::to_string(n + 1),
                                          1, exec));
    out.more = rows.size() > static_cast<std::size_t>(n);
    if (out.more) rows.pop_back();
    for (const auto& r : rows) {
        out.values.push_back(r.s[0]);
        out.counts.push_back(r.v[0]);
    }
    return out;
}

Result<GalleryTable> galleryData(Connection& conn, const DatasetInfo& ds, const GallerySpec& spec, const Filter& filter, const ExecuteOptions& exec) {
    GalleryTable out;
    const std::string rel = ds.relation;
    for (const auto& m : spec.measures) EDA_RETURN_IF_ERROR(checkColumn(ds, m, "measure"));
    if (!spec.split.empty()) EDA_RETURN_IF_ERROR(checkColumn(ds, spec.split, "split"));

    // ---- KPI: the measure over all rows; with a time column also a sparkline and the last change
    if (spec.kind == GalleryKind::Kpi) {
        const std::string m = spec.measures.empty() ? std::string() : spec.measures[0];
        EDA_ASSIGN_OR_RETURN(auto t, fetch(conn, "SELECT " + galleryAggregate(spec.agg, m, ds.rowCount) + ", CAST(count(*) AS DOUBLE) FROM " + rel + whereSql(filter), 0, exec));
        out.total = t.empty() ? kNaN : t[0].v[0];
        out.series = {m.empty() ? std::string("rows") : m};
        out.values.resize(1);
        const std::uint64_t rows = t.empty() || std::isnan(t[0].v[1]) ? 0 : std::uint64_t(t[0].v[1]);
        if (!spec.x.empty() && isTimeType(typeOf(ds, spec.x))) {
            GallerySpec trend = spec;
            trend.kind = GalleryKind::Line;
            EDA_ASSIGN_OR_RETURN(GalleryTable line, galleryData(conn, ds, trend, filter, exec));
            out.categories = line.categories;
            out.values[0] = line.values.empty() ? std::vector<double>() : line.values[0];
            out.xKind = GalleryTable::XKind::Time;
            out.bucket = line.bucket;
        }
        out.categoryKind = "kpi";
        out.info = {rows, out.categories.size() + 1, true, "one value of all rows"};
        return out;
    }
    EDA_RETURN_IF_ERROR(checkColumn(ds, spec.x, spec.kind == GalleryKind::Rose ? "direction" : "x"));
    const std::string xType = typeOf(ds, spec.x);
    if (spec.kind == GalleryKind::Histogram && !isNumberType(xType)) return Status(ErrorCode::InvalidArgument, "a histogram needs a number column");
    if (spec.kind == GalleryKind::RangeArea && spec.measures.empty()) return Status(ErrorCode::InvalidArgument, "a range area needs a value column");

    // ---- Rose: rows per direction sector, optionally per value class (stacked petals)
    if (spec.kind == GalleryKind::Rose) {
        if (!isNumberType(xType)) return Status(ErrorCode::InvalidArgument, "the direction column must hold numbers (degrees)");
        const int n = std::clamp(spec.sectors, 4, 72);
        const std::string sector = roseSectorSql(spec.x, n);  // the same expression as a cross-filter on a petal
        out.categoryKind = "sectors:" + std::to_string(n);
        std::string where = whereSql(filter, finite(spec.x) + " IS NOT NULL");
        std::vector<double> edges;
        std::string cls = "0";
        if (!spec.roseValue.empty()) {
            EDA_RETURN_IF_ERROR(checkColumn(ds, spec.roseValue, "value"));
            const std::string v = finite(spec.roseValue);
            where += " AND " + v + " IS NOT NULL";
            // v1.2 U0: one pass for the calm rows and the class edges (was three; the four quantiles share one sort).
            // Rows are "calm" only with a threshold: without one, rows below 0 are petals too.
            const bool calm = spec.calm > 0;
            const std::string petal = calm ? v + " >= " + num(spec.calm) : std::string("true");
            edges = spec.roseBins;
            if (calm || edges.empty()) {
                const std::string calmCount = calm ? "count(*) FILTER (WHERE " + v + " < " + num(spec.calm) + ")" : "0";
                const std::string sql =
                    edges.empty() ? "SELECT CAST(c AS DOUBLE), CAST(q[1] AS DOUBLE), CAST(q[2] AS DOUBLE), CAST(q[3] AS DOUBLE), CAST(q[4] AS DOUBLE) FROM (SELECT " +
                                        calmCount + " AS c, " + (approx::exactQuantiles(ds.rowCount) ? "quantile_cont(" + v + ", [0.2, 0.4, 0.6, 0.8])" : "approx_quantile(CAST(" + v + " AS DOUBLE), [0.2, 0.4, 0.6, 0.8])") + " FILTER (WHERE " + petal + ") AS q FROM " + rel + where + ")"
                                  : "SELECT CAST(" + calmCount + " AS DOUBLE) FROM " + rel + where;
                EDA_ASSIGN_OR_RETURN(auto r, fetch(conn, sql, 0, exec));
                if (!r.empty()) {
                    out.calmRows = calm && !std::isnan(r[0].v[0]) ? r[0].v[0] : 0;
                    if (edges.empty())
                        for (std::size_t i = 1; i < r[0].v.size(); ++i)
                            if (!std::isnan(r[0].v[i]) && (edges.empty() || r[0].v[i] > edges.back())) edges.push_back(r[0].v[i]);
                }
            }
            if (calm) where += " AND " + petal;
            std::sort(edges.begin(), edges.end());
            cls = "CASE";
            for (std::size_t i = 0; i < edges.size(); ++i) cls += " WHEN " + v + " < " + num(edges[i]) + " THEN " + std::to_string(i);
            cls += " ELSE " + std::to_string(edges.size()) + " END";
        }
        EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT CAST(" + sector + " AS DOUBLE), CAST(" + cls + " AS DOUBLE), CAST(count(*) AS DOUBLE) FROM " + rel + where +
                                                        " GROUP BY 1, 2",
                                              0, exec));
        out.categories = roseSectorLabels(n);
        const std::size_t classes = edges.size() + 1;
        if (spec.roseValue.empty()) out.series = {"rows"};
        else
            for (std::size_t i = 0; i < classes; ++i) {
                const std::string lo = i == 0 ? (spec.calm > 0 ? label(spec.calm) : std::string()) : label(edges[i - 1]);
                const std::string hi = i < edges.size() ? label(edges[i]) : std::string();
                out.series.push_back(lo.empty() ? "< " + hi : hi.empty() ? "≥ " + lo : lo + "–" + hi);
            }
        out.values.assign(out.series.size(), std::vector<double>(static_cast<std::size_t>(n), 0.0));
        for (const auto& r : rows) {
            const auto s = static_cast<std::size_t>(r.v[0]), c = static_cast<std::size_t>(r.v[1]);
            if (s < static_cast<std::size_t>(n) && c < out.series.size()) out.values[c][s] += r.v[2];
            out.total += r.v[2];
        }
        out.info = {std::uint64_t(out.total + out.calmRows), std::uint64_t(n) * out.series.size(), true,
                    std::to_string(n) + " sectors" + (spec.roseValue.empty() ? std::string() : ", " + std::to_string(out.series.size()) + " classes")};
        return out;
    }

    // ---- everything else: categories x series
    const std::vector<std::string> measures = spec.measures.empty() ? std::vector<std::string>{std::string()} : spec.measures;
    std::string where = whereSql(filter, q(spec.x) + " IS NOT NULL");
    std::string key, keyLabel;  // ordering expression and label expression of the category
    bool named = false;
    int histBins = 0;           // v1.4 S1: a histogram keeps its empty bins (the bin number is the label until the pivot)
    double histLo = 0, histW = 0;
    if (isTimeType(xType)) {
        out.xKind = GalleryTable::XKind::Time;
        std::string bucket = spec.timeBucket;
        static const std::set<std::string> fixed = {"hour", "day", "week", "month", "quarter", "year"};
        if (!fixed.count(bucket)) {
            EDA_ASSIGN_OR_RETURN(auto r, fetch(conn, "SELECT CAST(min(epoch(" + q(spec.x) + ")) AS DOUBLE), CAST(max(epoch(" + q(spec.x) + ")) AS DOUBLE) FROM " + rel + where, 0, exec));
            bucket = r.empty() || std::isnan(r[0].v[0]) ? "day" : autoBucket(r[0].v[0], r[0].v[1], kGalleryMaxCategories);
        }
        if (xType == "DATE" && bucket == "hour") bucket = "day";
        out.bucket = bucket;
        out.categoryKind = bucket;
        key = "date_trunc('" + bucket + "', " + q(spec.x) + ")";
        keyLabel = bucketLabel(bucket, key);
    } else if (isNumberType(xType)) {
        EDA_ASSIGN_OR_RETURN(auto r, fetch(conn, "SELECT CAST(min(" + finite(spec.x) + ") AS DOUBLE), CAST(max(" + finite(spec.x) + ") AS DOUBLE), CAST(count(DISTINCT " +
                                                     finite(spec.x) + ") AS DOUBLE) FROM " + rel + where,
                                             0, exec));
        const double lo = r.empty() ? kNaN : r[0].v[0], hi = r.empty() ? kNaN : r[0].v[1], distinct = r.empty() ? 0 : r[0].v[2];
        where = whereSql(filter, finite(spec.x) + " IS NOT NULL");
        if (distinct <= 50 || !(hi > lo)) {  // few values: each one is a category, in number order
            key = finite(spec.x);
            keyLabel = "CAST(" + finite(spec.x) + " AS VARCHAR)";
            out.categoryKind = "number";
            out.xKind = GalleryTable::XKind::Numbers;
            if (spec.kind == GalleryKind::Column || spec.kind == GalleryKind::Pie || spec.kind == GalleryKind::Donut || spec.kind == GalleryKind::Pareto ||
                spec.kind == GalleryKind::Treemap || spec.kind == GalleryKind::Funnel) {
                named = true;
                key.clear();
                keyLabel = text(spec.x);
                out.categoryKind.clear();
            }
        } else {  // bins of equal width
            const int bins = 50;
            const double w = (hi - lo) / bins;
            const std::string b = "least(" + std::to_string(bins - 1) + ", CAST(floor((" + finite(spec.x) + " - " + num(lo) + ") / " + num(w) + ") AS BIGINT))";
            key = b;
            keyLabel = "CAST(round(" + num(lo) + " + (" + b + " + 0.5) * " + num(w) + ", 6) AS VARCHAR)";
            if (spec.kind == GalleryKind::Histogram) histBins = bins, histLo = lo, histW = w, keyLabel = "CAST(" + b + " AS VARCHAR)";
            out.xKind = GalleryTable::XKind::Numbers;
            out.bucket = "bins of " + label(w);
            out.categoryKind = "bins";
        }
    } else {
        named = true;
        keyLabel = text(spec.x);
    }

    // named categories: the topN by the first measure, the rest become "Other"
    const std::string first = galleryAggregate(spec.agg, measures[0], ds.rowCount);
    std::string cat = keyLabel;
    if (named) {
        const int top = std::clamp(spec.topN, 1, 100);
        const std::string topSql = "SELECT " + keyLabel + " FROM " + rel + where + " GROUP BY 1 ORDER BY " + first + " DESC NULLS LAST, 1 LIMIT " + std::to_string(top);
        cat = "CASE WHEN " + keyLabel + " IN (" + topSql + ") THEN " + keyLabel + " ELSE '\x01' END";
        key = "(" + cat + " = '\x01')";
    }
    std::string ser = "''";
    if (!spec.split.empty()) {
        const std::string sp = text(spec.split);
        const std::string topSplit = "SELECT " + sp + " FROM " + rel + where + " AND " + q(spec.split) + " IS NOT NULL GROUP BY 1 ORDER BY " + first +
                                     " DESC NULLS LAST, 1 LIMIT " + std::to_string(kGallerySeriesMax);
        ser = "CASE WHEN " + sp + " IN (" + topSplit + ") THEN " + sp + " ELSE '\x01' END";
    }
    std::string aggs;
    const std::size_t nm = spec.split.empty() ? measures.size() : 1;
    for (std::size_t i = 0; i < nm; ++i) aggs += ", " + galleryAggregate(spec.agg, measures[i], ds.rowCount);
    // v1.4 S1: a range area always has its band (min-max unless p10-p90 was chosen)
    const std::string bandKind = spec.kind == GalleryKind::RangeArea && spec.band != "p10p90" ? std::string("minmax") : spec.band;
    const bool band = (bandKind == "minmax" || bandKind == "p10p90") && spec.split.empty() && !measures[0].empty();
    // v1.1 I: the x extent of each time or number category (zoom works in x units)
    const bool extent = out.xKind != GalleryTable::XKind::Names && !named;
    const std::string xv = out.xKind == GalleryTable::XKind::Time ? "epoch(" + q(spec.x) + ")" : finite(spec.x);
    const std::size_t extentAt = 1 + nm + (band ? 2 : 0);
    if (band)
        aggs += bandKind == "minmax" ? ", CAST(min(" + finite(measures[0]) + ") AS DOUBLE), CAST(max(" + finite(measures[0]) + ") AS DOUBLE)"
                                      : ", " + approx::quantileSql(finite(measures[0]), 0.1, ds.rowCount) + ", " + approx::quantileSql(finite(measures[0]), 0.9, ds.rowCount);
    if (extent) aggs += ", CAST(min(" + xv + ") AS DOUBLE), CAST(max(" + xv + ") AS DOUBLE)";
    const std::string sql = "SELECT " + cat + " AS c, " + ser + " AS s, CAST(count(*) AS DOUBLE) AS n" + aggs + " FROM " + rel + where +
                            " GROUP BY c, s, " + key + " ORDER BY " + key + ", c LIMIT " + std::to_string(kGalleryMaxCategories * (kGallerySeriesMax + 1) + 1);
    EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, sql, 2, exec));

    // pivot
    std::map<std::string, std::size_t> ci, si;
    std::uint64_t used = 0;
    std::vector<std::string> splitOrder;
    for (const auto& r : rows) {
        if (!ci.count(r.s[0]) && static_cast<int>(ci.size()) < kGalleryMaxCategories + 1) {
            ci[r.s[0]] = out.categories.size();
            out.categories.push_back(r.s[0]);
        }
        if (!spec.split.empty() && !si.count(r.s[1])) {
            si[r.s[1]] = splitOrder.size();
            splitOrder.push_back(r.s[1]);
        }
        used += std::uint64_t(r.v[0]);
    }
    if (spec.split.empty()) {
        for (const auto& m : measures) out.series.push_back(m.empty() ? std::string("rows") : m);
    } else {
        // split values ordered by name, Other last
        std::sort(splitOrder.begin(), splitOrder.end(), [](const std::string& a, const std::string& b) { return (a == "\x01") < (b == "\x01") || ((a == "\x01") == (b == "\x01") && a < b); });
        si.clear();
        for (const auto& s : splitOrder) {
            si[s] = out.series.size();
            out.series.push_back(s == "\x01" ? kOther : s);
        }
    }
    out.values.assign(out.series.size(), std::vector<double>(out.categories.size(), kNaN));
    if (band) out.bandLo.assign(out.categories.size(), kNaN), out.bandHi.assign(out.categories.size(), kNaN);
    if (extent) out.xLo.assign(out.categories.size(), kNaN), out.xHi.assign(out.categories.size(), kNaN);
    for (const auto& r : rows) {
        const auto c = ci.find(r.s[0]);
        if (c == ci.end()) continue;
        if (extent) {
            double& lo = out.xLo[c->second];
            double& hi = out.xHi[c->second];
            if (std::isnan(lo) || r.v[extentAt] < lo) lo = r.v[extentAt];
            if (std::isnan(hi) || r.v[extentAt + 1] > hi) hi = r.v[extentAt + 1];
        }
        if (spec.split.empty()) {
            for (std::size_t i = 0; i < nm; ++i) out.values[i][c->second] = r.v[1 + i];
            if (band) out.bandLo[c->second] = r.v[1 + nm], out.bandHi[c->second] = r.v[2 + nm];
        }
        else {
            out.values[si[r.s[1]]][c->second] = r.v[1];
        }
    }
    if (histBins > 0) {  // every bin, empty ones as 0 rows, labelled by its centre
        GalleryTable full = out;
        full.categories.clear();
        for (auto& v : full.values) v.assign(static_cast<std::size_t>(histBins), 0.0);
        full.xLo.assign(static_cast<std::size_t>(histBins), kNaN);
        full.xHi.assign(static_cast<std::size_t>(histBins), kNaN);
        for (int b = 0; b < histBins; ++b) {
            full.categories.push_back(label(histLo + (b + 0.5) * histW));
            full.xLo[static_cast<std::size_t>(b)] = histLo + b * histW;
            full.xHi[static_cast<std::size_t>(b)] = histLo + (b + 1) * histW;
        }
        for (std::size_t c = 0; c < out.categories.size(); ++c) {
            const int b = std::atoi(out.categories[c].c_str());
            if (b < 0 || b >= histBins) continue;
            for (std::size_t s = 0; s < out.values.size(); ++s) full.values[s][static_cast<std::size_t>(b)] = std::isnan(out.values[s][c]) ? 0 : out.values[s][c];
        }
        out = std::move(full);
    }
    // order of named categories: by the first series' value (or name); Other last
    if (named) {
        std::vector<std::size_t> order(out.categories.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        const bool byName = spec.sort == "name";
        std::vector<double> total(out.categories.size(), 0.0);
        for (const auto& s : out.values)
            for (std::size_t c = 0; c < s.size(); ++c)
                if (!std::isnan(s[c])) total[c] += s[c];
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            const bool oa = out.categories[a] == "\x01", ob = out.categories[b] == "\x01";
            if (oa != ob) return ob;
            return byName ? out.categories[a] < out.categories[b] : total[a] > total[b];
        });
        auto reorder = [&](auto& v) {
            auto copy = v;
            for (std::size_t i = 0; i < order.size(); ++i) v[i] = copy[order[i]];
        };
        reorder(out.categories);
        for (auto& s : out.values) reorder(s);
        if (band) reorder(out.bandLo), reorder(out.bandHi);
        for (std::size_t i = 0; i < out.categories.size(); ++i)
            if (out.categories[i] == "\x01") {
                out.categories[i] = kOther;
                out.otherIndex = static_cast<int>(i);
            }
    }
    out.info = {used, out.categories.size() * out.series.size(), true,
                out.xKind == GalleryTable::XKind::Time ? "per " + out.bucket
                : !out.bucket.empty()                  ? out.bucket
                                                       : std::to_string(out.categories.size()) + " categories"};
    return out;
}

}  // namespace eda::data::charts
