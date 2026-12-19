#include "data/charts/Trends.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace eda::data::charts {
namespace {
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Linear interpolation over gaps; the ends take the nearest value. Empty when there is no value at all.
std::vector<double> filled(const std::vector<double>& v) {
    std::vector<double> out = v;
    std::size_t first = v.size();
    for (std::size_t i = 0; i < v.size(); ++i)
        if (!std::isnan(v[i])) {
            first = i;
            break;
        }
    if (first == v.size()) return {};
    for (std::size_t i = 0; i < first; ++i) out[i] = v[first];
    std::size_t last = first;
    for (std::size_t i = first + 1; i < v.size(); ++i) {
        if (std::isnan(v[i])) continue;
        for (std::size_t j = last + 1; j < i; ++j) out[j] = v[last] + (v[i] - v[last]) * double(j - last) / double(i - last);
        last = i;
    }
    for (std::size_t i = last + 1; i < v.size(); ++i) out[i] = v[last];
    return out;
}
}  // namespace

std::vector<double> movingAverage(const std::vector<double>& v, int window) {
    const std::size_t w = static_cast<std::size_t>(std::max(1, window));
    std::vector<double> out(v.size(), kNaN);
    for (std::size_t i = 0; i < v.size(); ++i) {
        const std::size_t from = i + 1 >= w ? i + 1 - w : 0;
        double sum = 0;
        std::size_t n = 0;
        for (std::size_t j = from; j <= i; ++j)
            if (!std::isnan(v[j])) sum += v[j], ++n;
        if (n > 0 && 2 * n >= std::min(w, i + 1)) out[i] = sum / double(n);
    }
    return out;
}

std::vector<double> percentChange(const std::vector<double>& v) {
    std::vector<double> out(v.size(), kNaN);
    for (std::size_t i = 1; i < v.size(); ++i)
        if (!std::isnan(v[i]) && !std::isnan(v[i - 1]) && v[i - 1] != 0) out[i] = (v[i] - v[i - 1]) / std::fabs(v[i - 1]) * 100.0;
    return out;
}

std::vector<double> cumulative(const std::vector<double>& v) {
    std::vector<double> out(v.size(), kNaN);
    double acc = 0;
    for (std::size_t i = 0; i < v.size(); ++i)
        if (!std::isnan(v[i])) out[i] = acc += v[i];
    return out;
}

std::vector<double> shifted(const std::vector<double>& v, int by) {
    std::vector<double> out(v.size(), kNaN);
    for (std::size_t i = 0; i < v.size(); ++i) {
        const long long j = static_cast<long long>(i) - by;
        if (j >= 0 && j < static_cast<long long>(v.size())) out[i] = v[static_cast<std::size_t>(j)];
    }
    return out;
}

ExpectedRange expectedRange(const std::vector<double>& v, int window, double k) {
    ExpectedRange r{std::vector<double>(v.size(), kNaN), std::vector<double>(v.size(), kNaN)};
    const std::size_t w = static_cast<std::size_t>(std::max(3, window));
    for (std::size_t i = 1; i < v.size(); ++i) {
        const std::size_t from = i >= w ? i - w : 0;
        double sum = 0, sq = 0;
        std::size_t n = 0;
        for (std::size_t j = from; j < i; ++j)
            if (!std::isnan(v[j])) sum += v[j], sq += v[j] * v[j], ++n;
        if (n < 3) continue;
        const double mean = sum / double(n);
        const double sd = std::sqrt(std::max(0.0, (sq - double(n) * mean * mean) / double(n - 1)));
        r.lo[i] = mean - k * sd;
        r.hi[i] = mean + k * sd;
    }
    return r;
}

Line linearTrend(const std::vector<double>& v) {
    Line out;
    double sx = 0, sy = 0;
    for (std::size_t i = 0; i < v.size(); ++i)
        if (!std::isnan(v[i])) sx += double(i), sy += v[i], ++out.n;
    if (out.n < 2) return out;
    const double mx = sx / double(out.n), my = sy / double(out.n);
    double sxx = 0, sxy = 0, syy = 0;
    for (std::size_t i = 0; i < v.size(); ++i)
        if (!std::isnan(v[i])) sxx += (double(i) - mx) * (double(i) - mx), sxy += (double(i) - mx) * (v[i] - my), syy += (v[i] - my) * (v[i] - my);
    out.slope = sxx > 0 ? sxy / sxx : 0;
    out.intercept = my - out.slope * mx;
    out.r2 = syy > 0 && sxx > 0 ? sxy * sxy / (sxx * syy) : 0;
    return out;
}

int seasonLength(const std::string& bucket) {
    if (bucket == "hour") return 24;
    if (bucket == "day") return 7;
    if (bucket == "week") return 52;
    if (bucket == "month") return 12;
    if (bucket == "quarter") return 4;
    return 0;
}

Decomposition decompose(const std::vector<double>& v, int period) {
    Decomposition d;
    d.period = period;
    const std::size_t n = v.size(), m = static_cast<std::size_t>(std::max(0, period));
    if (m < 2 || n < 2 * m) return d;
    const std::vector<double> x = filled(v);
    if (x.empty()) return d;
    // centred moving average over one season (2×m when m is even)
    d.trend.assign(n, kNaN);
    const std::size_t half = m / 2;
    for (std::size_t i = half; i + half < n; ++i) {
        double s = 0;
        if (m % 2) {
            for (std::size_t j = i - half; j <= i + half; ++j) s += x[j];
            d.trend[i] = s / double(m);
        } else {
            for (std::size_t j = i - half; j <= i + half; ++j) s += (j == i - half || j == i + half) ? x[j] / 2 : x[j];
            d.trend[i] = s / double(m);
        }
    }
    std::vector<double> sum(m, 0.0);
    std::vector<std::size_t> cnt(m, 0);
    for (std::size_t i = 0; i < n; ++i)
        if (!std::isnan(d.trend[i])) sum[i % m] += x[i] - d.trend[i], ++cnt[i % m];
    std::vector<double> season(m, 0.0);
    double mean = 0;
    for (std::size_t k = 0; k < m; ++k) {
        season[k] = cnt[k] ? sum[k] / double(cnt[k]) : 0;
        mean += season[k];
    }
    mean /= double(m);
    d.seasonal.assign(n, kNaN);
    d.remainder.assign(n, kNaN);
    for (std::size_t i = 0; i < n; ++i) {
        d.seasonal[i] = season[i % m] - mean;
        if (!std::isnan(d.trend[i]) && !std::isnan(v[i])) d.remainder[i] = v[i] - d.trend[i] - d.seasonal[i];
    }
    d.ok = true;
    return d;
}

std::vector<std::size_t> changePoints(const std::vector<double>& v, int maxPoints, int minSize) {
    std::vector<double> x;
    std::vector<std::size_t> at;  // index in v of each value
    for (std::size_t i = 0; i < v.size(); ++i)
        if (!std::isnan(v[i])) x.push_back(v[i]), at.push_back(i);
    const std::size_t n = x.size(), ms = static_cast<std::size_t>(std::max(1, minSize));
    if (n < 2 * ms || maxPoints <= 0) return {};
    // σ from neighbouring differences (a shift in the mean moves only one difference)
    std::vector<double> diffs;
    for (std::size_t i = 1; i < n; ++i) diffs.push_back(std::fabs(x[i] - x[i - 1]));
    std::nth_element(diffs.begin(), diffs.begin() + static_cast<std::ptrdiff_t>(diffs.size() / 2), diffs.end());
    double sigma = diffs[diffs.size() / 2] / (0.6745 * std::sqrt(2.0));
    if (!(sigma > 0)) {  // most neighbours equal (a step pattern): the mean difference, E|N(0, 2σ²)| = 2σ/√π
        double mean = 0;
        for (double d : diffs) mean += d;
        sigma = mean / double(diffs.size()) * std::sqrt(std::acos(-1.0)) / 2;
    }
    if (!(sigma > 0)) return {};
    const double penalty = 2 * sigma * sigma * std::log(double(n));
    // prefix sums for the sum of squares of any segment
    std::vector<double> s1(n + 1, 0), s2(n + 1, 0);
    for (std::size_t i = 0; i < n; ++i) s1[i + 1] = s1[i] + x[i], s2[i + 1] = s2[i] + x[i] * x[i];
    const auto sse = [&](std::size_t a, std::size_t b) {  // [a, b)
        const double len = double(b - a), s = s1[b] - s1[a];
        return (s2[b] - s2[a]) - s * s / len;
    };
    std::vector<std::pair<std::size_t, std::size_t>> segments = {{0, n}};
    std::vector<std::size_t> cuts;
    while (static_cast<int>(cuts.size()) < maxPoints) {
        double bestGain = 0;
        std::size_t bestSeg = 0, bestCut = 0;
        for (std::size_t k = 0; k < segments.size(); ++k) {
            const auto [a, b] = segments[k];
            if (b - a < 2 * ms) continue;
            const double whole = sse(a, b);
            for (std::size_t c = a + ms; c + ms <= b; ++c) {
                const double gain = whole - sse(a, c) - sse(c, b);
                if (gain > bestGain) bestGain = gain, bestSeg = k, bestCut = c;
            }
        }
        if (bestGain <= penalty) break;
        const auto [a, b] = segments[bestSeg];
        segments[bestSeg] = {a, bestCut};
        segments.push_back({bestCut, b});
        cuts.push_back(bestCut);
    }
    std::sort(cuts.begin(), cuts.end());
    std::vector<std::size_t> out;
    for (std::size_t c : cuts) out.push_back(at[c]);
    return out;
}

}  // namespace eda::data::charts
