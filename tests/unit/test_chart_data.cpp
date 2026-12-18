// Phase V: DuckDB-side chart aggregates (src/data/charts/ChartData).
#include <gtest/gtest.h>

#include <cmath>
#include <numeric>

#include "data/catalog/ColumnProfile.h"
#include "data/charts/CategoryCharts.h"
#include "data/charts/ChartData.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::charts;

namespace {
// 10,000 rows, 10-minute steps, two turbines; power = 2 * wind with some NULL wind values.
void makeTable(test::DbFixture& f) {
    ASSERT_TRUE(executeStatement(f.conn,
                                 "CREATE TABLE s AS SELECT TIMESTAMP '2020-01-01' + INTERVAL (range * 10) MINUTE AS ts, "
                                 "range % 2 AS turbine, CASE WHEN range % 50 = 7 THEN NULL ELSE (range % 100) * 0.1 END AS wind, "
                                 "(range % 100) * 0.2 AS power, (range % 7) AS status FROM range(10000)")
                    .isOk());
}
double epochOf(const char* iso) {
    // 2020-01-01T00:00:00Z
    (void)iso;
    return 1577836800.0;
}
}  // namespace

TEST(ChartData, FilterBecomesOneWhereClause) {
    Filter f;
    EXPECT_EQ(whereSql(f), "");
    f.ranges.push_back({"wind", false, 1, 2});
    f.ranges.push_back({"ts", true, 10, 20});
    f.entityColumn = "turbine";
    f.entityValue = "1";
    const auto w = whereSql(f, "x > 0");
    EXPECT_NE(w.find("CAST(\"wind\" AS DOUBLE) BETWEEN 1 AND 2"), std::string::npos) << w;
    EXPECT_NE(w.find("CAST(epoch(\"ts\") AS DOUBLE) BETWEEN 10 AND 20"), std::string::npos) << w;
    EXPECT_NE(w.find("CAST(\"turbine\" AS VARCHAR) = '1'"), std::string::npos) << w;
    EXPECT_NE(w.find(" AND x > 0"), std::string::npos) << w;
}

TEST(ChartData, TimeSeriesEnvelopeKeepsExtremesAndReportsReduction) {
    auto f = test::openMemoryDb();
    makeTable(f);
    const double t0 = epochOf("2020-01-01"), t1 = t0 + 9999 * 600.0;
    auto ts = timeSeries(f.conn, "s", "ts", {"wind", "power"}, t0, t1, 100, {});
    ASSERT_TRUE(ts.isOk()) << ts.status().toString();
    EXPECT_EQ(ts->info.rowsIn, 10000u);
    EXPECT_TRUE(ts->info.reduced);
    EXPECT_NE(ts->info.method.find("min/max envelope"), std::string::npos);
    ASSERT_EQ(ts->series.size(), 2u);
    const auto& p = ts->series[1];
    ASSERT_EQ(p.t.size(), 100u);
    // every bucket of 100 rows covers a full 0..99 cycle: min 0, max 19.8 (envelope keeps the extremes)
    for (std::size_t i = 0; i + 1 < p.t.size(); ++i) {
        EXPECT_NEAR(p.min[i], 0.0, 1e-9);
        EXPECT_NEAR(p.max[i], 19.8, 1e-9);
    }
    // zoomed in to 50 rows with 100 buckets: every row is its own point, no reduction
    auto zoom = timeSeries(f.conn, "s", "ts", {"power"}, t0, t0 + 49 * 600.0, 100, {});
    ASSERT_TRUE(zoom.isOk());
    EXPECT_EQ(zoom->info.rowsIn, 50u);
    EXPECT_FALSE(zoom->info.reduced);
    // entity filter
    Filter one;
    one.entityColumn = "turbine";
    one.entityValue = "1";
    auto t1only = timeSeries(f.conn, "s", "ts", {"power"}, t0, t1, 10, one);
    ASSERT_TRUE(t1only.isOk());
    EXPECT_EQ(t1only->info.rowsIn, 5000u);
}

TEST(ChartData, HistogramCountsAndSelectionCounts) {
    auto f = test::openMemoryDb();
    makeTable(f);
    Filter sel;
    sel.ranges.push_back({"power", false, 0, 9.9});
    auto h = histogram(f.conn, "s", "wind", false, 10, {}, sel);
    ASSERT_TRUE(h.isOk()) << h.status().toString();
    const auto total = std::accumulate(h->counts.begin(), h->counts.end(), std::uint64_t{0});
    EXPECT_EQ(total, 9800u);  // 200 NULL wind values are not counted
    EXPECT_EQ(h->info.rowsIn, 9800u);
    ASSERT_EQ(h->selected.size(), 10u);
    const auto selTotal = std::accumulate(h->selected.begin(), h->selected.end(), std::uint64_t{0});
    EXPECT_GT(selTotal, 0u);
    EXPECT_LT(selTotal, total);
    // power <= 9.9 means wind <= 4.95: only the lower half of the bins has selected rows
    for (int b = 6; b < 10; ++b) EXPECT_EQ(h->selected[std::size_t(b)], 0u) << b;
}

// v1.2 U3: a text colour column colours every bin by its most common value (the map coloured by cluster).
TEST(ChartData, DensityBinsTakeTheirMostCommonCategory) {
    auto f = test::openMemoryDb();
    // left half: cluster "1", right half: "2"; one row in ten has no label; a second table has 12 labels
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE m AS SELECT i % 100 AS x, (i * 7) % 100 AS y, CASE WHEN i % 10 = 0 THEN NULL "
                                         "WHEN i % 100 < 50 THEN '1' ELSE '2' END AS cluster, i % 12 AS k, 'c' || lpad(CAST(i % 12 AS VARCHAR), 2, '0') AS many "
                                         "FROM range(10000) t(i)").isOk());
    auto d = density(f.conn, "m", "x", false, "y", false, 10, 10, "cluster", {}, std::nullopt);
    ASSERT_TRUE(d.isOk()) << d.status().toString();
    ASSERT_EQ(d->categories, (std::vector<std::string>{"1", "2"}));
    EXPECT_EQ(d->info.rowsIn, 10000u) << "rows without a label still count in their bin";
    ASSERT_FALSE(d->bins.empty());
    for (const auto& b : d->bins) EXPECT_EQ(b.category, b.ix < 5 ? 0 : 1) << b.ix << "," << b.iy;

    auto many = density(f.conn, "m", "x", false, "y", false, 10, 10, "many", {}, std::nullopt);
    ASSERT_TRUE(many.isOk()) << many.status().toString();
    ASSERT_EQ(many->categories.size(), std::size_t(kDensityCategories) + 1);
    EXPECT_EQ(many->categories.back(), "Other");
    for (const auto& b : many->bins) EXPECT_GE(b.category, 0);

    // a number column still colours by its mean, and a selection is still counted per bin
    auto mean = density(f.conn, "m", "x", false, "y", false, 10, 10, "k", {}, std::nullopt);
    ASSERT_TRUE(mean.isOk());
    EXPECT_TRUE(mean->categories.empty());
    Filter sel;
    sel.ranges.push_back({"x", false, 0, 9});
    auto picked = density(f.conn, "m", "x", false, "y", false, 10, 10, "cluster", {}, sel);
    ASSERT_TRUE(picked.isOk()) << picked.status().toString();
    for (const auto& b : picked->bins) EXPECT_EQ(b.selected > 0, b.ix == 0) << b.ix;
}

TEST(ChartData, DensityBinsWithColourMeanAndCorrelation) {
    auto f = test::openMemoryDb();
    makeTable(f);
    auto d = density(f.conn, "s", "wind", false, "power", false, 20, 20, "status", {}, std::nullopt);
    ASSERT_TRUE(d.isOk()) << d.status().toString();
    EXPECT_EQ(d->info.rowsIn, 9800u);
    EXPECT_TRUE(d->hasColor);
    EXPECT_GE(d->colorMin, 0.0);
    EXPECT_LE(d->colorMax, 6.0);
    // power = 2 * wind: all points lie on the diagonal bins
    for (const auto& b : d->bins) EXPECT_LE(std::abs(b.ix - b.iy), 1) << b.ix << "," << b.iy;

    // no colour column: the placeholder column must be a DOUBLE (a bare 0.0 is DECIMAL in DuckDB and was read out of bounds)
    auto plain = density(f.conn, "s", "wind", false, "power", false, 20, 20, "", {}, std::nullopt);
    ASSERT_TRUE(plain.isOk()) << plain.status().toString();
    EXPECT_FALSE(plain->hasColor);
    for (const auto& b : plain->bins) EXPECT_EQ(b.colorMean, 0.0);
    auto c = correlation(f.conn, "s", {"wind", "power", "status"}, 200000);
    ASSERT_TRUE(c.isOk()) << c.status().toString();
    ASSERT_EQ(c->r.size(), 9u);
    EXPECT_NEAR(c->r[0 * 3 + 1], 1.0, 1e-9);  // wind vs power
    EXPECT_NEAR(c->r[1 * 3 + 0], 1.0, 1e-9);
    EXPECT_DOUBLE_EQ(c->r[2 * 3 + 2], 1.0);
    EXPECT_FALSE(c->info.reduced);
    auto cs = correlation(f.conn, "s", {"wind", "power"}, 1000);
    ASSERT_TRUE(cs.isOk());
    EXPECT_TRUE(cs->info.reduced);
    EXPECT_NEAR(cs->r[1], 1.0, 1e-9);

    Filter fl;
    fl.ranges.push_back({"wind", false, 0, 1});
    EXPECT_EQ(*countRows(f.conn, "s", fl), 1000u);  // wind 0.0..1.0: 11 of every 100 rows (1,100) minus the 100 NULLs at %100 == 7
}

// Columns named like the queries' own aliases ("b" for the bin, "n" for the row number) once made
// the profile, the data checks, histograms and the missing-values matrix fail (found by the audit tests).
TEST(ChartData, ColumnsNamedLikeInternalAliasesWork) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE t AS SELECT range AS a, range % 7 AS b, range * 0.5 AS n FROM range(500)").isOk());
    auto h = histogram(f.conn, "t", "a", false, 10);
    ASSERT_TRUE(h.isOk()) << h.status().toString();
    EXPECT_EQ(std::accumulate(h->counts.begin(), h->counts.end(), std::uint64_t{0}), 500u);
    auto hb = histogram(f.conn, "t", "b", false, 7);
    ASSERT_TRUE(hb.isOk()) << hb.status().toString();
    DatasetInfo info;
    info.name = "t";
    info.relation = "t";
    info.columns = {{"a", "BIGINT"}, {"b", "BIGINT"}, {"n", "DOUBLE"}};
    info.rowCount = 500;
    auto p = profileColumns(f.conn, info);
    ASSERT_TRUE(p.isOk()) << p.status().toString();
    auto m = missingMatrix(f.conn, "t", {{"a", "BIGINT"}, {"b", "BIGINT"}, {"n", "DOUBLE"}}, 10);
    ASSERT_TRUE(m.isOk()) << m.status().toString();
}
