#pragma once
// v1.4 S1: trend tools of line, area and time charts. They work on the points a chart already draws (one
// value per time bucket or category, from the DuckDB aggregate), never on rows. NaN means "no value" in and
// out. Everything here is descriptive: the expected range is where the recent points lay, not a forecast.

#include <cstddef>
#include <string>
#include <vector>

namespace eda::data::charts {

// Trailing mean of the last `window` points (fewer at the start); NaN where less than half of them have values.
std::vector<double> movingAverage(const std::vector<double>& v, int window);
// Change from the previous point in percent of its size; NaN where the previous point is missing or 0.
std::vector<double> percentChange(const std::vector<double>& v);
// Running sum; missing values add nothing (and stay missing).
std::vector<double> cumulative(const std::vector<double>& v);
// out[i] = v[i - by] (NaN before the start): the earlier period at the same place.
std::vector<double> shifted(const std::vector<double>& v, int by);

// "Expected range": mean ± k·sd of the `window` points before each point (the point itself is not part of it,
// so a point outside its range stands out). NaN until there are 3 earlier values.
struct ExpectedRange {
    std::vector<double> lo, hi;
};
ExpectedRange expectedRange(const std::vector<double>& v, int window, double k);

// Least squares over the point index: slope per point (one bucket), intercept and R².
struct Line {
    double slope = 0, intercept = 0, r2 = 0;
    std::size_t n = 0;  // points used
};
Line linearTrend(const std::vector<double>& v);

// The season length of a time bucket: hour 24, day 7, week 52, month 12, quarter 4; 0 = none.
int seasonLength(const std::string& bucket);

// Classical additive decomposition: trend = centred moving average over one season (2×m for an even m),
// seasonal = mean of (value − trend) per place in the season, centred to sum to 0, remainder = the rest.
// Gaps are filled by linear interpolation first. Needs at least two full seasons (else `ok` is false).
struct Decomposition {
    bool ok = false;
    int period = 0;
    std::vector<double> trend, seasonal, remainder;
};
Decomposition decompose(const std::vector<double>& v, int period);

// Change points in the mean by binary segmentation: a segment is split at the point that lowers the sum of
// squares the most, if the gain is more than 2·σ²·ln n (a BIC-type penalty), with σ estimated robustly from
// neighbouring differences (median absolute difference / (0.6745·√2)). At most `maxPoints`, segments of at
// least `minSize` points. Returns the index of the first point of each new segment, in order.
std::vector<std::size_t> changePoints(const std::vector<double>& v, int maxPoints = 5, int minSize = 3);

}  // namespace eda::data::charts
