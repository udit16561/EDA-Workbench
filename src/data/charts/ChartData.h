#pragma once
// Phase V chart data (ADR-013): every chart receives DuckDB-prepared aggregates, never row sets.
// Each result carries a SamplingInfo for the chart's sampling badge. Qt-free; run inside jobs.
//
//  * time series: per-bucket min / max / mean envelope over a time range (re-queried on zoom);
//  * histogram: bin counts, plus the counts of the current selection (linked brushing);
//  * density: 2-D bins with a count and the mean of an optional colour column;
//  * correlation: Pearson matrix over a bounded sample;
//  * selection: AND of column ranges (+ an optional entity filter) rendered as one SQL WHERE.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "data/duckdb/DuckDb.h"

namespace eda::data::charts {

struct Range {
    std::string column;
    bool time = false;  // compare as epoch seconds
    double lo = 0, hi = 0;
};

// v1.1 I: categories picked on a chart (cross-filtering). A row matches when the chart's label of its
// value is one of `values`. kind: "" the value as text, "number" the finite number as text, a time
// bucket (hour, day, week, month, quarter, year: the gallery's bucket label) or "sectors:N" (rose sector index).
struct ValueSet {
    std::string column;
    std::string kind;
    std::vector<std::string> values;  // OR
};

struct Filter {
    std::vector<Range> ranges;       // AND
    std::vector<ValueSet> values;    // AND (each: one of its values)
    std::string entityColumn;        // optional: one group only
    std::string entityValue;
    bool empty() const { return ranges.empty() && values.empty() && entityColumn.empty(); }
};

// The SQL label of a column's value for a ValueSet kind (the same expression the gallery groups by).
std::string categoryLabelSql(const std::string& column, const std::string& kind);
// Label of a truncated time `key` for a bucket: 2025, 2025-Q2, 2025-06, 2025-06-02, 2025-06-02 13:00.
std::string bucketLabelSql(const std::string& bucket, const std::string& key);
// Rose: the sector index 0..n-1 of a direction in degrees (sector 0 is centred on north).
std::string roseSectorSql(const std::string& column, int sectors);

// SQL expression giving a DOUBLE for a column (epoch seconds for time columns); NULL for NaN and
// infinite numbers, which would break every min, max, bin and mean.
std::string numericExpr(const std::string& column, bool time);
// " WHERE ..." (or "" when the filter is empty). `extra` is AND-ed in.
std::string whereSql(const Filter& f, const std::string& extra = {});

struct SamplingInfo {
    std::uint64_t rowsIn = 0;     // rows that matched the query
    std::uint64_t pointsOut = 0;  // marks drawn
    bool reduced = false;         // aggregated or sampled (badge shown)
    std::string method;           // e.g. "min/max envelope, 1,200 buckets"
};

struct ColumnRange {
    double lo = 0, hi = 0;
    std::uint64_t count = 0;  // non-null values
};
Result<ColumnRange> columnRange(Connection& conn, const std::string& relation, const std::string& column, bool time,
                                const Filter& filter = {}, const ExecuteOptions& exec = {});

struct Series {
    std::string name;
    std::vector<double> t;  // bucket start, epoch seconds
    std::vector<double> min, max, mean;
};
struct TimeSeriesData {
    double t0 = 0, t1 = 0;
    std::vector<Series> series;
    SamplingInfo info;
};
Result<TimeSeriesData> timeSeries(Connection& conn, const std::string& relation, const std::string& timeColumn,
                                  const std::vector<std::string>& columns, double t0, double t1, int buckets,
                                  const Filter& filter = {}, const ExecuteOptions& exec = {});

struct HistogramData {
    double lo = 0, hi = 0;
    std::vector<std::uint64_t> counts;
    std::vector<std::uint64_t> selected;  // counts inside `selection` (empty when none)
    SamplingInfo info;
};
Result<HistogramData> histogram(Connection& conn, const std::string& relation, const std::string& column, bool time, int bins,
                                const Filter& filter = {}, const std::optional<Filter>& selection = std::nullopt,
                                const ExecuteOptions& exec = {});

struct DensityBin {
    int ix = 0, iy = 0;
    std::uint64_t count = 0;
    double colorMean = 0;  // mean of the colour column (NaN-free; 0 when none)
    int category = -1;     // a text colour column: index into DensityData::categories of the bin's most common value (-1: none)
    std::uint64_t selected = 0;
};
struct DensityData {
    double x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    int nx = 0, ny = 0;
    std::vector<DensityBin> bins;  // non-empty bins only
    double colorMin = 0, colorMax = 0;
    bool hasColor = false;
    // v1.2 U3: a text colour column (cluster, class): its 8 most common values by name, then "Other" when
    // there are more; each bin takes its most common value (ties: the first by name). Empty for numbers.
    std::vector<std::string> categories;
    SamplingInfo info;
};
inline constexpr int kDensityCategories = 8;
Result<DensityData> density(Connection& conn, const std::string& relation, const std::string& x, bool xTime,
                            const std::string& y, bool yTime, int nx, int ny, const std::string& colorColumn,
                            const Filter& filter = {}, const std::optional<Filter>& selection = std::nullopt,
                            const ExecuteOptions& exec = {});

struct CorrelationData {
    std::vector<std::string> columns;
    std::vector<double> r;  // row-major n x n, NaN when undefined
    SamplingInfo info;
};
Result<CorrelationData> correlation(Connection& conn, const std::string& relation, const std::vector<std::string>& columns,
                                    std::uint64_t sampleRows = 200000, const Filter& filter = {}, const ExecuteOptions& exec = {});

// ---- speed-ups for interaction at millions of rows (Phase V gate)

// A per-column summary of the time series at a fixed fine resolution (e.g. 65,536 buckets over the
// full time range): min, max, sum and count per bucket, materialized once as a table. Zooms whose
// bucket width is at least `width` aggregate this summary instead of the raw rows.
struct Pyramid {
    std::string table;
    std::string column;
    double t0 = 0, width = 0;
    int buckets = 0;
};
Result<Pyramid> buildPyramid(Connection& conn, const std::string& relation, const std::string& timeColumn,
                             const std::string& column, double t0, double t1, int buckets, const Filter& filter = {},
                             const ExecuteOptions& exec = {});
// A coarser level from a finer one: `factor` neighbouring buckets merged (no raw-row scan).
Result<Pyramid> coarsenPyramid(Connection& conn, const Pyramid& fine, int factor, const ExecuteOptions& exec = {});
// Like timeSeries(), from pyramids (one per column, same order as `pyramids`).
Result<TimeSeriesData> timeSeriesFromPyramids(Connection& conn, const std::vector<Pyramid>& pyramids, double t0, double t1,
                                              int buckets, const ExecuteOptions& exec = {});

// Bin counts of `column` over [lo, hi] for the rows matching `where` (histogram brushing: the base
// counts are cached, only the selected counts are re-queried).
Result<std::vector<std::uint64_t>> binCounts(Connection& conn, const std::string& relation, const std::string& column, bool time,
                                             int bins, double lo, double hi, const Filter& where, const ExecuteOptions& exec = {});
// Per 2-D bin, the number of rows matching `where` (linked density highlight).
Result<std::vector<DensityBin>> densitySelected(Connection& conn, const std::string& relation, const DensityData& base,
                                                const std::string& x, bool xTime, const std::string& y, bool yTime,
                                                const Filter& where, const ExecuteOptions& exec = {});

Result<std::uint64_t> countRows(Connection& conn, const std::string& relation, const Filter& filter, const ExecuteOptions& exec = {});

}  // namespace eda::data::charts
