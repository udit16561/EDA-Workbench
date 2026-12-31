#pragma once
// Data of the general charts (G4): bars per category, box/violin per group, crosstab, scatter
// matrix, missing-data matrix and small multiples. As in ChartData.h, DuckDB prepares everything:
// the results are bounded (top categories, bins, a fixed sample), never row sets. None of them
// needs a time column. Qt-free; run inside jobs.

#include <cstdint>
#include <string>
#include <vector>

#include "data/charts/ChartData.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::charts {

struct Bar {
    std::string name;
    bool missing = false;  // the rows without a value
    std::uint64_t rows = 0;
    double mean = 0;       // mean of the value column (NaN when there is none)
};
struct BarData {
    std::vector<Bar> bars;          // most rows first
    std::uint64_t otherRows = 0;    // rows of the categories that are not listed
    std::uint64_t otherCategories = 0;
    SamplingInfo info;
};
// `value` empty = counts only.
Result<BarData> categoryBars(Connection& conn, const std::string& relation, const std::string& category, const std::string& value,
                             int top = 20, const ExecuteOptions& exec = {});

struct Box {
    std::string group;
    std::uint64_t rows = 0, outliers = 0;  // outliers: beyond 1.5 x IQR from the box
    double q1 = 0, median = 0, q3 = 0, whiskerLow = 0, whiskerHigh = 0, min = 0, max = 0, mean = 0;
    std::vector<double> density;  // share of the group's rows per bin of [lo, hi] (violin)
};
struct BoxData {
    std::vector<Box> boxes;  // by name; `group` empty = one box of all rows
    double lo = 0, hi = 0;
    std::uint64_t otherGroups = 0;
    SamplingInfo info;
};
Result<BoxData> boxByGroup(Connection& conn, const std::string& relation, const std::string& value, const std::string& group,
                           int top = 20, int bins = 48, const ExecuteOptions& exec = {},
                           std::uint64_t rows = 0);  // rows of `relation`: above approx::kExactQuantileRows the quartiles are ≈ (t-digest)

struct CrosstabData {
    std::vector<std::string> rows, columns;  // most frequent first
    std::vector<std::uint64_t> counts;       // row-major
    std::vector<std::uint64_t> rowTotals;    // over all columns, also those that are not listed
    std::uint64_t otherRows = 0;             // rows with a category that is not listed
    SamplingInfo info;
};
Result<CrosstabData> crosstab(Connection& conn, const std::string& relation, const std::string& rowColumn, const std::string& columnColumn,
                              int top = 20, const ExecuteOptions& exec = {});

struct ScatterMatrixData {
    std::vector<std::string> columns;
    std::vector<std::vector<double>> values;  // per column, the same rows; NaN = missing
    std::vector<double> lo, hi;
    SamplingInfo info;
};
Result<ScatterMatrixData> scatterMatrix(Connection& conn, const std::string& relation, const std::vector<std::string>& columns,
                                        std::uint64_t sampleRows = 1500, const ExecuteOptions& exec = {});

struct MissingData {
    std::vector<std::string> columns;
    int buckets = 0;             // consecutive rows, in table order
    std::vector<double> share;   // column-major: share[column * buckets + bucket], 0..1
    std::vector<double> total;   // per column
    SamplingInfo info;
};
// Missing = NULL, NaN or a blank text.
Result<MissingData> missingMatrix(Connection& conn, const std::string& relation, const std::vector<std::pair<std::string, std::string>>& columnsAndTypes,
                                  int buckets = 100, const ExecuteOptions& exec = {});

struct Panel {
    std::string group;
    std::uint64_t rows = 0;
    std::vector<double> y;  // per bucket: mean of the value (time), or share of the group's rows; NaN = no data
};
struct SmallMultiplesData {
    bool time = false;
    double x0 = 0, x1 = 0, y0 = 0, y1 = 0;  // the same axes for every panel
    std::vector<Panel> panels;              // by name
    std::uint64_t otherGroups = 0;
    SamplingInfo info;
};
// With a time column: the mean of `value` over time in `buckets` steps; without: its distribution in
// at most 24 bins (whole numbers: bins of a whole-number width).
Result<SmallMultiplesData> smallMultiples(Connection& conn, const std::string& relation, const std::string& value, const std::string& group,
                                          const std::string& time, int top = 12, int buckets = 60, const ExecuteOptions& exec = {});

// One cell per calendar day (UTC), from firstDay (days since 1970-01-01) on. Value = the mean of
// `value` that day, or the number of rows when `value` is empty. At most the last kMaxCalendarDays days.
constexpr std::int64_t kMaxCalendarDays = 3660;
struct CalendarData {
    std::int64_t firstDay = 0;
    std::vector<double> value;          // per day; NaN = no rows that day
    std::vector<std::uint64_t> rows;    // per day
    double lo = 0, hi = 0;
    bool counts = false;                // the value is a row count
    SamplingInfo info;
};
Result<CalendarData> calendarHeatmap(Connection& conn, const std::string& relation, const std::string& time, const std::string& value,
                                     const ExecuteOptions& exec = {});

// Rows per sector of an angle column in degrees (0 = north, clockwise). Values outside 0..360 are
// not wrapped but counted in `outside`, so a column that is not in degrees is visible as such.
struct PolarData {
    int sectors = 0;
    std::vector<std::uint64_t> counts;  // sector i covers [i, i+1) * 360 / sectors; 360 belongs to the last
    std::uint64_t outside = 0;          // finite values outside 0..360
    std::uint64_t used = 0;
    SamplingInfo info;
};
Result<PolarData> polarRose(Connection& conn, const std::string& relation, const std::string& angle, int sectors = 36,
                            const ExecuteOptions& exec = {});

}  // namespace eda::data::charts
