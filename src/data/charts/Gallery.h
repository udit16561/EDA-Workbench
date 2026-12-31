#pragma once
// v1.1 C: the data of the chart gallery. Every gallery kind draws one small table computed by DuckDB:
// categories (names, time buckets or number bins) x series (measures, or the values of a split column),
// one aggregate per cell. Never raw rows: at most kGalleryMaxCategories x kGallerySeriesMax cells.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/charts/ChartData.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::charts {

enum class GalleryKind {
    Line, Area, Column, Pie, Donut, Rose, Radar, Bubble, Waterfall, Combo, Kpi,
    // v1.4 S1
    StepLine, RangeArea, Histogram, Pareto, Treemap, Funnel, Slope, DualLine
};
const char* galleryKindId(GalleryKind k);  // "line", "area", ... (saved in projects, used by the Assistant)
std::optional<GalleryKind> galleryKindFromId(const std::string& id);
const std::vector<GalleryKind>& galleryKinds();

inline constexpr int kGalleryMaxCategories = 500;  // time buckets / bins at most; named categories: topN + Other
inline constexpr int kGallerySeriesMax = 8;         // split values kept (the rest: Other)

struct GallerySpec {
    GalleryKind kind = GalleryKind::Column;
    std::string x;                      // category, time or number column; Rose: the direction in degrees
    std::vector<std::string> measures;  // value columns; empty = number of rows. Bubble: x, y, size per category
    std::string agg = "sum";            // count, sum, avg, min, max, median
    std::string split;                  // a category column: one series per value (with one measure)
    std::string timeBucket = "auto";    // x is a time column: auto, hour, day, week, month, quarter, year
    int topN = 12;                      // named categories kept; the rest are summed up as "Other"
    std::string sort = "auto";          // auto (value for names, order for times and numbers), value, name
    // Rose chart
    int sectors = 16;                   // 8, 12, 16 or 36
    std::string roseValue;              // optional value column, binned into classes (stacked petals)
    std::vector<double> roseBins;       // class edges; empty = 5 classes from the quantiles
    double calm = 0;                    // rows with a value below it are "calm" (left out of the petals)
    // v1.1 F: the spread of the rows behind each point of the first measure (no split): "", "minmax", "p10p90"
    std::string band;
};

struct GalleryTable {
    std::vector<std::string> categories;     // in drawing order
    int otherIndex = -1;                     // the "Other" category, if any
    std::vector<std::string> series;         // one per measure, or per split value
    std::vector<std::vector<double>> values; // [series][category]; NaN = no value
    enum class XKind { Names, Time, Numbers } xKind = XKind::Names;
    std::string bucket;                      // the time bucket or "bins of <width>" used
    double total = 0;                        // KPI: the measure over all rows; Rose: rows in the petals
    double calmRows = 0;                     // Rose: rows below the calm threshold
    std::vector<double> bandLo, bandHi;      // spec.band: per category (empty without a band)
    // v1.1 I: how a category becomes a cross-filter on spec.x (a ValueSet kind); "bins" and the KPI: not at all
    std::string categoryKind;
    // v1.1 I zoom: times (epoch seconds) and numbers: the smallest and largest x of the rows of each category
    std::vector<double> xLo, xHi;
    SamplingInfo info;
};

// The aggregate of a measure as SQL (exposed for tests): count(*), sum(x), avg(x)...; the value as DOUBLE.
// `rows`: the rows aggregated; a median over more than approx::kExactQuantileRows is the t-digest (v1.5 L1).
std::string galleryAggregate(const std::string& agg, const std::string& measure, std::uint64_t rows = 0);
// Sector labels of a rose: N, NNE, NE... for 4/8/16 sectors, degrees otherwise.
std::vector<std::string> roseSectorLabels(int sectors);

Result<GalleryTable> galleryData(Connection& conn, const DatasetInfo& dataset, const GallerySpec& spec, const Filter& filter = {},
                                 const ExecuteOptions& exec = {});

// v1.1 I: what a slicer offers. Names: the most frequent values (as text, the ValueSet kind "") with
// their row counts, `more` when there are others; times and numbers: the range (epoch seconds for times).
struct SlicerValues {
    enum class Kind { Names, Time, Number } kind = Kind::Names;
    std::vector<std::string> values;
    std::vector<double> counts;
    bool more = false;
    double lo = 0, hi = 0;
};
Result<SlicerValues> slicerValues(Connection& conn, const DatasetInfo& dataset, const std::string& column, int limit = 500,
                                  const ExecuteOptions& exec = {});

}  // namespace eda::data::charts
