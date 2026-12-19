// v1.4 S1: trend tools on known series.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <random>

#include "data/charts/Trends.h"

using namespace eda::data::charts;

namespace {
const double kNaN = std::numeric_limits<double>::quiet_NaN();
}

TEST(Trends, MovingAverageIsTrailingAndSkipsGaps) {
    const auto m = movingAverage({1, 2, 3, 4, 5}, 3);
    EXPECT_DOUBLE_EQ(m[0], 1);
    EXPECT_DOUBLE_EQ(m[1], 1.5);
    EXPECT_DOUBLE_EQ(m[2], 2);
    EXPECT_DOUBLE_EQ(m[4], 4);
    const auto g = movingAverage({1, kNaN, kNaN, kNaN, 5}, 4);
    EXPECT_TRUE(std::isnan(g[3])) << "1 value of 4: less than half";
    EXPECT_DOUBLE_EQ(g[0], 1);
}

TEST(Trends, PercentChangeCumulativeAndShift) {
    const auto p = percentChange({100, 110, 99, 0, 5});
    EXPECT_TRUE(std::isnan(p[0]));
    EXPECT_NEAR(p[1], 10, 1e-12);
    EXPECT_NEAR(p[2], -10, 1e-12);
    EXPECT_TRUE(std::isnan(p[4])) << "from 0";
    const auto c = cumulative({1, kNaN, 2, 3});
    EXPECT_DOUBLE_EQ(c[0], 1);
    EXPECT_TRUE(std::isnan(c[1]));
    EXPECT_DOUBLE_EQ(c[3], 6);
    const auto s = shifted({1, 2, 3, 4}, 2);
    EXPECT_TRUE(std::isnan(s[1]));
    EXPECT_DOUBLE_EQ(s[2], 1);
    EXPECT_DOUBLE_EQ(s[3], 2);
}

TEST(Trends, LinearTrendGivesSlopePerPointAndR2) {
    std::vector<double> v;
    for (int i = 0; i < 20; ++i) v.push_back(3.0 + 2.5 * i);
    v[7] = kNaN;
    const Line l = linearTrend(v);
    EXPECT_NEAR(l.slope, 2.5, 1e-12);
    EXPECT_NEAR(l.intercept, 3.0, 1e-12);
    EXPECT_NEAR(l.r2, 1.0, 1e-12);
    EXPECT_EQ(l.n, 19u);
}

TEST(Trends, ExpectedRangeUsesOnlyEarlierPointsSoAJumpStandsOut) {
    std::vector<double> v(30, 10.0);
    for (std::size_t i = 0; i < v.size(); ++i) v[i] += (i % 2 ? 0.5 : -0.5);
    v[25] = 20;
    const ExpectedRange r = expectedRange(v, 10, 2);
    EXPECT_TRUE(std::isnan(r.lo[2])) << "fewer than 3 earlier values";
    EXPECT_LT(r.hi[25], 20) << "the jump is outside its range";
    EXPECT_GT(r.hi[24], 10.4);
    EXPECT_LT(r.lo[24], 9.6);
}

TEST(Trends, DecompositionFindsAKnownSeasonAndTrend) {
    const int m = 12;
    std::vector<double> v;
    const double season[m] = {3, 2, 1, 0, -1, -2, -3, -2, -1, 0, 1, 2};  // sums to 0
    for (int i = 0; i < 6 * m; ++i) v.push_back(100 + 0.5 * i + season[i % m]);
    v[27] = kNaN;  // a gap, interpolated (exactly here: the season is locally linear around it)
    const Decomposition d = decompose(v, m);
    ASSERT_TRUE(d.ok);
    for (int k = 0; k < m; ++k) EXPECT_NEAR(d.seasonal[static_cast<std::size_t>(k)], season[k], 0.05) << k;
    EXPECT_NEAR(d.trend[36], 100 + 0.5 * 36, 1e-9);
    EXPECT_TRUE(std::isnan(d.trend[0])) << "the centred average needs half a season on each side";
    EXPECT_NEAR(d.remainder[40], 0, 0.05);
    EXPECT_FALSE(decompose(std::vector<double>(20, 1.0), 12).ok) << "less than two seasons";
    EXPECT_EQ(seasonLength("month"), 12);
    EXPECT_EQ(seasonLength("bins of 3"), 0);
}

TEST(Trends, ChangePointsFindPlantedShiftsAndNoneInNoise) {
    std::mt19937 rng(7);
    std::normal_distribution<double> noise(0, 1);
    std::vector<double> v;
    for (int i = 0; i < 200; ++i) v.push_back((i < 80 ? 0 : i < 150 ? 5 : 2) + noise(rng));
    const auto cps = changePoints(v);
    ASSERT_EQ(cps.size(), 2u);
    EXPECT_NEAR(double(cps[0]), 80, 3);
    EXPECT_NEAR(double(cps[1]), 150, 3);
    std::vector<double> flat;
    for (int i = 0; i < 300; ++i) flat.push_back(noise(rng));
    EXPECT_TRUE(changePoints(flat).empty()) << "noise alone";
    std::vector<double> gaps = v;
    gaps[10] = kNaN;
    const auto g = changePoints(gaps);
    ASSERT_EQ(g.size(), 2u) << "indices of the original series";
    EXPECT_NEAR(double(g[0]), 80, 3);
}

// Most neighbours equal (a weekly step pattern): σ comes from the mean difference, and the level shift is found.
TEST(Trends, ChangePointsWorkWhenMostNeighboursAreEqual) {
    std::vector<double> v;
    for (int i = 0; i < 120; ++i) v.push_back(100 + (i % 7 >= 5 ? 30 : 0) + (i >= 70 ? 80 : 0));
    const auto cp = changePoints(v);
    ASSERT_FALSE(cp.empty());
    EXPECT_NEAR(double(cp[0]), 70.0, 2.0);
}
