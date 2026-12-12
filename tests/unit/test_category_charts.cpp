// G4: data of the general charts (src/data/charts/CategoryCharts), on a table without a time column.
#include <gtest/gtest.h>

#include <cmath>
#include <numeric>

#include "data/charts/CategoryCharts.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::charts;

namespace {

void run(test::DbFixture& f, const std::string& sql) {
    const Status st = executeStatement(f.conn, sql);
    ASSERT_TRUE(st.isOk()) << st.toString();
}

}  // namespace

TEST(CategoryCharts, BarsCountEveryRowOnce) {
    auto f = test::openMemoryDb();
    // 100 rows: a x 50, b x 25, NULL x 15, '' x 5, and 5 different single values
    run(f, "CREATE TABLE t AS SELECT i, CASE WHEN i < 50 THEN 'a' WHEN i < 75 THEN 'b' WHEN i < 90 THEN NULL WHEN i < 95 THEN '' ELSE 'x' || i END AS c, "
           "CASE WHEN i = 0 THEN 'nan'::DOUBLE WHEN i < 50 THEN 2.0 ELSE 4.0 END AS v FROM range(100) r(i)");
    auto all = categoryBars(f.conn, "t", "c", "v", 20);
    ASSERT_TRUE(all.isOk()) << all.status().toString();
    ASSERT_EQ(all->bars.size(), 9u);
    EXPECT_EQ(all->bars[0].name, "a");
    EXPECT_EQ(all->bars[0].rows, 50u);
    EXPECT_EQ(all->bars[0].mean, 2.0) << "NaN is left out of the mean";
    EXPECT_TRUE(all->bars[2].missing);
    EXPECT_EQ(all->bars[2].rows, 15u);
    EXPECT_FALSE(all->bars[3].missing) << "a blank text is not a missing value here";
    EXPECT_EQ(all->otherRows, 0u);
    auto top = categoryBars(f.conn, "t", "c", "", 2);
    ASSERT_TRUE(top.isOk()) << top.status().toString();
    EXPECT_EQ(top->bars.size(), 2u);
    EXPECT_EQ(top->otherRows, 25u);
    EXPECT_EQ(top->otherCategories, 7u);
    EXPECT_TRUE(std::isnan(top->bars[0].mean));
    EXPECT_NE(top->info.method.find("2 of 9 categories"), std::string::npos) << top->info.method;
}

TEST(CategoryCharts, BoxesMatchTheQuartilesAndFindOutliers) {
    auto f = test::openMemoryDb();
    run(f, "CREATE TABLE t AS SELECT CASE WHEN i < 101 THEN 'p' ELSE 'q' END AS g, CASE WHEN i < 101 THEN i ELSE (i - 101) * 2 END::DOUBLE AS v FROM range(202) r(i) "
           "UNION ALL SELECT 'p', 1000 UNION ALL SELECT NULL, 5 UNION ALL SELECT 'q', NULL UNION ALL SELECT 'q', 'inf'::DOUBLE");
    auto b = boxByGroup(f.conn, "t", "v", "g");
    ASSERT_TRUE(b.isOk()) << b.status().toString();
    ASSERT_EQ(b->boxes.size(), 2u) << "rows without a group are left out";
    const Box& p = b->boxes[0];
    EXPECT_EQ(p.group, "p");
    EXPECT_EQ(p.rows, 102u);
    EXPECT_NEAR(p.median, 50.5, 1e-9);
    EXPECT_NEAR(p.q1, 25.25, 1e-9);
    EXPECT_EQ(p.outliers, 1u);
    EXPECT_EQ(p.whiskerHigh, 100.0);
    EXPECT_EQ(p.max, 1000.0);
    const Box& q = b->boxes[1];
    EXPECT_EQ(q.rows, 101u) << "NULL and infinite values are left out";
    EXPECT_NEAR(q.median, 100.0, 1e-9);
    EXPECT_EQ(q.outliers, 0u);
    EXPECT_EQ(b->lo, 0.0);
    EXPECT_EQ(b->hi, 1000.0);
    for (const auto& box : b->boxes) EXPECT_NEAR(std::accumulate(box.density.begin(), box.density.end(), 0.0), 1.0, 1e-9);
    auto one = boxByGroup(f.conn, "t", "v", "");
    ASSERT_TRUE(one.isOk()) << one.status().toString();
    ASSERT_EQ(one->boxes.size(), 1u);
    EXPECT_EQ(one->boxes[0].rows, 204u);
    auto largest = boxByGroup(f.conn, "t", "v", "g", 1);
    ASSERT_TRUE(largest.isOk());
    EXPECT_EQ(largest->boxes.size(), 1u);
    EXPECT_EQ(largest->otherGroups, 1u);
    run(f, "CREATE TABLE empty_t (g VARCHAR, v DOUBLE)");
    auto none = boxByGroup(f.conn, "empty_t", "v", "g");
    ASSERT_TRUE(none.isOk()) << none.status().toString();
    EXPECT_TRUE(none->boxes.empty());
}

TEST(CategoryCharts, CrosstabAddsUp) {
    auto f = test::openMemoryDb();
    run(f, "CREATE TABLE t AS SELECT ['r1', 'r2', 'r3'][1 + i % 3] AS a, i % 4 AS b FROM range(120) r(i) UNION ALL SELECT 'r1', NULL UNION ALL SELECT 'r4', 9");
    auto c = crosstab(f.conn, "t", "a", "b");
    ASSERT_TRUE(c.isOk()) << c.status().toString();
    EXPECT_EQ(c->rows, (std::vector<std::string>{"r1", "r2", "r3", "r4"}));
    ASSERT_EQ(c->columns.size(), 5u);
    EXPECT_EQ(std::accumulate(c->counts.begin(), c->counts.end(), std::uint64_t{0}), 121u);
    EXPECT_EQ(c->counts[0], 10u);
    EXPECT_EQ(c->rowTotals[3], 1u);
    EXPECT_EQ(c->otherRows, 0u);
    auto top = crosstab(f.conn, "t", "a", "b", 2);
    ASSERT_TRUE(top.isOk()) << top.status().toString();
    EXPECT_EQ(top->counts.size(), 4u);
    EXPECT_EQ(top->rowTotals[0], 40u) << "row totals include the columns that are not shown";
    EXPECT_EQ(std::accumulate(top->counts.begin(), top->counts.end(), std::uint64_t{0}) + top->otherRows, 121u);
}

TEST(CategoryCharts, ScatterMatrixIsABoundedSample) {
    auto f = test::openMemoryDb();
    run(f, "CREATE TABLE t AS SELECT i::DOUBLE AS x, CASE WHEN i % 2 = 0 THEN NULL ELSE -i END AS y FROM range(5000) r(i)");
    auto m = scatterMatrix(f.conn, "t", {"x", "y"}, 500);
    ASSERT_TRUE(m.isOk()) << m.status().toString();
    ASSERT_EQ(m->values.size(), 2u);
    EXPECT_EQ(m->values[0].size(), 500u);
    EXPECT_EQ(m->values[1].size(), 500u);
    EXPECT_NE(m->info.method.find("random sample of 500 of 5000"), std::string::npos) << m->info.method;
    for (std::size_t i = 0; i < 500; ++i) {  // the same row in every column
        if (!std::isnan(m->values[1][i])) EXPECT_EQ(m->values[1][i], -m->values[0][i]);
    }
    auto all = scatterMatrix(f.conn, "t", {"x"}, 10000);
    ASSERT_TRUE(all.isOk());
    EXPECT_EQ(all->lo[0], 0.0);
    EXPECT_EQ(all->hi[0], 4999.0);
}

TEST(CategoryCharts, MissingMatrixShowsWhereValuesAreMissing) {
    auto f = test::openMemoryDb();
    run(f, "CREATE TABLE t AS SELECT i AS id, CASE WHEN i BETWEEN 500 AND 599 THEN NULL WHEN i = 0 THEN 'nan'::DOUBLE ELSE 1.0 END AS v, "
           "CASE WHEN i >= 900 THEN '  ' ELSE 'x' END AS s FROM range(1000) r(i)");
    auto m = missingMatrix(f.conn, "t", {{"id", "BIGINT"}, {"v", "DOUBLE"}, {"s", "VARCHAR"}}, 10);
    ASSERT_TRUE(m.isOk()) << m.status().toString();
    EXPECT_EQ(m->buckets, 10);
    EXPECT_EQ(m->total[0], 0.0);
    EXPECT_NEAR(m->total[1], 0.101, 1e-9);
    EXPECT_NEAR(m->total[2], 0.1, 1e-9);
    EXPECT_NEAR(m->share[1 * 10 + 5], 1.0, 1e-9);
    EXPECT_NEAR(m->share[1 * 10 + 0], 0.01, 1e-9);
    EXPECT_NEAR(m->share[2 * 10 + 9], 1.0, 1e-9);
    EXPECT_EQ(m->share[2 * 10 + 8], 0.0);
    auto few = missingMatrix(f.conn, "(SELECT * FROM t LIMIT 3)", {{"v", "DOUBLE"}}, 10);
    ASSERT_TRUE(few.isOk()) << few.status().toString();
    EXPECT_EQ(few->buckets, 3) << "never more blocks than rows";
}

TEST(CategoryCharts, SmallMultiplesShareTheirAxesWithAndWithoutTime) {
    auto f = test::openMemoryDb();
    run(f, "CREATE TABLE t AS SELECT TIMESTAMP '2024-01-01' + INTERVAL (i) HOUR AS ts, g, CASE WHEN g = 'b' THEN 10.0 ELSE 0.0 END + i % 5 AS v "
           "FROM range(240) r(i), (VALUES ('a'), ('b'), ('c')) s(g) WHERE NOT (g = 'c' AND i >= 120)");
    auto dist = smallMultiples(f.conn, "t", "v", "g", "", 12, 20);
    ASSERT_TRUE(dist.isOk()) << dist.status().toString();
    EXPECT_FALSE(dist->time);
    ASSERT_EQ(dist->panels.size(), 3u);
    EXPECT_EQ(dist->x0, 0.0);
    EXPECT_EQ(dist->x1, 15.0) << "whole numbers 0 to 14: one bin each";
    EXPECT_EQ(dist->panels[0].y.size(), 15u);
    EXPECT_EQ(dist->y0, 0.0);
    for (const auto& p : dist->panels) EXPECT_NEAR(std::accumulate(p.y.begin(), p.y.end(), 0.0), 1.0, 1e-9) << p.group;
    run(f, "CREATE TABLE w AS SELECT 'all' AS g, 10 + i % 42 AS v FROM range(420) r(i)");
    auto whole = smallMultiples(f.conn, "w", "v", "g", "");
    ASSERT_TRUE(whole.isOk()) << whole.status().toString();
    ASSERT_EQ(whole->panels[0].y.size(), 21u) << "42 values, 2 per bin";
    for (double y : whole->panels[0].y) EXPECT_NEAR(y, 1.0 / 21, 1e-9) << "evenly spread values look even";
    auto time = smallMultiples(f.conn, "t", "v", "g", "ts", 2, 24);
    ASSERT_TRUE(time.isOk()) << time.status().toString();
    EXPECT_TRUE(time->time);
    ASSERT_EQ(time->panels.size(), 2u) << "the two largest groups";
    EXPECT_EQ(time->panels[1].group, "b");
    EXPECT_EQ(time->otherGroups, 1u);
    EXPECT_NEAR(time->panels[1].y[3] - time->panels[0].y[3], 10.0, 1e-9);
    auto three = smallMultiples(f.conn, "t", "v", "g", "ts", 12, 24);
    ASSERT_TRUE(three.isOk());
    EXPECT_TRUE(std::isnan(three->panels[2].y.back())) << "no data is a gap, not a zero";
}

// 1.1a: calendar heatmap and polar rose.
TEST(CategoryCharts, CalendarHeatmapHasOneCellPerDayAndKeepsGaps) {
    auto f = test::openMemoryDb();
    // 2024-01-01 to 2024-01-10 (a leap year), 4 rows a day, but nothing on the 5th and a NaN-only 6th
    run(f, "CREATE TABLE t AS SELECT TIMESTAMP '2024-01-01' + INTERVAL (d) DAY + INTERVAL (h) HOUR AS ts, CASE WHEN d = 5 THEN 'nan'::DOUBLE ELSE d * 1.0 END AS v "
           "FROM range(10) a(d), range(4) b(h) WHERE d <> 4");
    auto rows = calendarHeatmap(f.conn, "t", "ts", "");
    ASSERT_TRUE(rows.isOk()) << rows.status().toString();
    EXPECT_TRUE(rows->counts);
    ASSERT_EQ(rows->value.size(), 10u);
    EXPECT_EQ(rows->firstDay, 19723) << "2024-01-01 is day 19723 since 1970";
    EXPECT_EQ(rows->value[0], 4.0);
    EXPECT_TRUE(std::isnan(rows->value[4])) << "a day without rows is a gap, not a zero";
    EXPECT_EQ(rows->rows[4], 0u);
    auto mean = calendarHeatmap(f.conn, "t", "ts", "v");
    ASSERT_TRUE(mean.isOk()) << mean.status().toString();
    EXPECT_FALSE(mean->counts);
    EXPECT_EQ(mean->value[3], 3.0);
    EXPECT_TRUE(std::isnan(mean->value[5])) << "every value of the day is NaN: no mean";
    EXPECT_EQ(mean->rows[5], 4u) << "but the day has rows";
    EXPECT_EQ(mean->hi, 9.0);
    // more than ten years: only the last kMaxCalendarDays days
    run(f, "CREATE TABLE long_t AS SELECT TIMESTAMP '2000-01-01' + INTERVAL (d) DAY AS ts FROM range(5000) a(d)");
    auto last = calendarHeatmap(f.conn, "long_t", "ts", "");
    ASSERT_TRUE(last.isOk());
    EXPECT_EQ(std::int64_t(last->value.size()), kMaxCalendarDays);
    EXPECT_EQ(last->info.rowsIn, 5000u);
    EXPECT_NE(last->info.method.find("the last"), std::string::npos);
    run(f, "CREATE TABLE empty_t (ts TIMESTAMP)");
    auto none = calendarHeatmap(f.conn, "empty_t", "ts", "");
    ASSERT_TRUE(none.isOk());
    EXPECT_TRUE(none->value.empty());
}

TEST(CategoryCharts, PolarRoseCountsSectorsAndReportsValuesOutsideTheCircle) {
    auto f = test::openMemoryDb();
    // 0 (north), 5, 355, 360 (also north), 90 twice, 'nan', NULL, and 400 and -10 (not degrees)
    run(f, "CREATE TABLE t AS SELECT v FROM (VALUES (0.0), (5.0), (355.0), (360.0), (90.0), (90.0), ('nan'::DOUBLE), (NULL), (400.0), (-10.0)) s(v)");
    auto r = polarRose(f.conn, "t", "v", 36);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->used, 6u);
    EXPECT_EQ(r->outside, 2u);
    EXPECT_EQ(r->counts[0], 2u) << "0 and 5 degrees";
    EXPECT_EQ(r->counts[9], 2u);
    EXPECT_EQ(r->counts[35], 2u) << "355 and 360 degrees";
    EXPECT_NE(r->info.method.find("2 values outside"), std::string::npos);
}
