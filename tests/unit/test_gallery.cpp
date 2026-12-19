// v1.1 C: data of the chart gallery (src/data/charts/Gallery): one small aggregate table per chart.
#include <gtest/gtest.h>

#include <cmath>
#include <numeric>

#include "data/charts/Gallery.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::charts;

namespace {

void run(test::DbFixture& f, const std::string& sql) {
    const Status st = executeStatement(f.conn, sql);
    ASSERT_TRUE(st.isOk()) << st.toString();
}

// 120 rows: shop a x 60, b x 30, c x 20, d x 10; sales 1 per row (a: 2); a day per row from 2026-01-01;
// a direction going round in 3-degree steps.
DatasetInfo shops(test::DbFixture& f) {
    run(f, "CREATE TABLE t AS SELECT i, CASE WHEN i < 60 THEN 'a' WHEN i < 90 THEN 'b' WHEN i < 110 THEN 'c' ELSE 'd' END AS shop, "
           "CASE WHEN i % 2 = 0 THEN 'x' ELSE 'y' END AS kind, CASE WHEN i < 60 THEN 2.0 ELSE 1.0 END AS sales, "
           "DATE '2026-01-01' + CAST(i AS INTEGER) AS day, CAST(i * 3 AS DOUBLE) AS dir FROM range(120) r(i)");
    DatasetInfo info;
    info.name = "t";
    info.relation = "t";
    info.columns = {{"i", "BIGINT"}, {"shop", "VARCHAR"}, {"kind", "VARCHAR"}, {"sales", "DOUBLE"}, {"day", "DATE"}, {"dir", "DOUBLE"}};
    info.rowCount = 120;
    return info;
}

double sum(const std::vector<double>& v) {
    double s = 0;
    for (double x : v)
        if (!std::isnan(x)) s += x;
    return s;
}

}  // namespace

TEST(Gallery, KindsHaveStableIds) {
    for (GalleryKind k : galleryKinds()) EXPECT_EQ(galleryKindFromId(galleryKindId(k)), k);
    EXPECT_FALSE(galleryKindFromId("sunburst").has_value());
    EXPECT_EQ(galleryKindFromId("treemap"), GalleryKind::Treemap) << "v1.4 S1";
    EXPECT_EQ(galleryAggregate("drop table", "v"), galleryAggregate("sum", "v")) << "an unknown aggregate is a sum";
    EXPECT_EQ(roseSectorLabels(8), (std::vector<std::string>{"N", "NE", "E", "SE", "S", "SW", "W", "NW"}));
    EXPECT_EQ(roseSectorLabels(12)[3], "90°");
}

// v1.4 S1: a histogram keeps every bin (empty ones too) so its bars and density line sit on an even axis
TEST(Gallery, HistogramKeepsEmptyBinsAndCountsEveryRow) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = shops(f);
    // 60 values from 0 to 59 and 60 from 1000 to 1059: the bins in between are empty
    run(f, "CREATE TABLE gap AS SELECT CAST(CASE WHEN i < 60 THEN i ELSE 940 + i END AS DOUBLE) AS v FROM range(120) r(i)");
    DatasetInfo g;
    g.name = g.relation = "gap";
    g.columns = {{"v", "DOUBLE"}};
    g.rowCount = 120;
    GallerySpec s;
    s.kind = GalleryKind::Histogram;
    s.x = "v";
    auto t = galleryData(f.conn, g, s);
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    ASSERT_EQ(t->categories.size(), 50u);
    ASSERT_EQ(t->values.size(), 1u);
    EXPECT_DOUBLE_EQ(sum(t->values[0]), 120.0);
    EXPECT_GT(t->values[0].front(), 0.0);
    EXPECT_GT(t->values[0].back(), 0.0);
    EXPECT_DOUBLE_EQ(t->values[0][25], 0.0) << "an empty bin is 0, not missing";
    // a range area is a line with its min-max band
    s.kind = GalleryKind::RangeArea;
    s.x = "day", s.timeBucket = "month", s.measures = {"sales"}, s.agg = "avg";
    auto r = galleryData(f.conn, ds, s);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    ASSERT_FALSE(r->bandLo.empty());
    EXPECT_DOUBLE_EQ(r->bandLo[0], 2.0) << "January: only rows of 2.0";
    EXPECT_DOUBLE_EQ(r->bandLo[2], 1.0);
}

TEST(Gallery, NamedCategoriesKeepTheTopAndSumTheRestAsOther) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = shops(f);
    GallerySpec s;
    s.kind = GalleryKind::Column;
    s.x = "shop";
    s.measures = {"sales"};
    s.topN = 2;
    auto t = galleryData(f.conn, ds, s);
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    ASSERT_EQ(t->categories, (std::vector<std::string>{"a", "b", "Other"}));
    EXPECT_EQ(t->otherIndex, 2);
    ASSERT_EQ(t->values.size(), 1u);
    EXPECT_DOUBLE_EQ(t->values[0][0], 120.0);
    EXPECT_DOUBLE_EQ(t->values[0][2], 30.0) << "c and d";
    EXPECT_DOUBLE_EQ(sum(t->values[0]), 120.0 + 60.0) << "every row counted once";
    // the rows of each category, split by kind: one series per value
    s.measures.clear();
    s.split = "kind";
    s.topN = 12;
    auto split = galleryData(f.conn, ds, s);
    ASSERT_TRUE(split.isOk()) << split.status().toString();
    ASSERT_EQ(split->series.size(), 2u);
    EXPECT_DOUBLE_EQ(sum(split->values[0]) + sum(split->values[1]), 120.0);
}

TEST(Gallery, TimesAreBucketedInOrder) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = shops(f);
    GallerySpec s;
    s.kind = GalleryKind::Line;
    s.x = "day";
    s.timeBucket = "month";
    auto t = galleryData(f.conn, ds, s);
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    EXPECT_EQ(t->xKind, GalleryTable::XKind::Time);
    ASSERT_EQ(t->categories, (std::vector<std::string>{"2026-01", "2026-02", "2026-03", "2026-04"}));
    EXPECT_DOUBLE_EQ(t->values[0][0], 31.0);
    EXPECT_DOUBLE_EQ(sum(t->values[0]), 120.0);
}

TEST(Gallery, RoseSectorsCoverEveryRowAndCalmIsApart) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = shops(f);
    GallerySpec s;
    s.kind = GalleryKind::Rose;
    s.x = "dir";
    s.sectors = 4;
    auto t = galleryData(f.conn, ds, s);
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    ASSERT_EQ(t->categories.size(), 4u);
    EXPECT_EQ(t->categories[0], "N");
    double all = 0;
    for (const auto& v : t->values) all += sum(v);
    EXPECT_DOUBLE_EQ(all, 120.0);
    // a value column below the calm threshold is counted apart
    s.roseValue = "sales";
    s.calm = 1.5;
    auto c = galleryData(f.conn, ds, s);
    ASSERT_TRUE(c.isOk()) << c.status().toString();
    EXPECT_DOUBLE_EQ(c->calmRows, 60.0);
    double petals = 0;
    for (const auto& v : c->values) petals += sum(v);
    EXPECT_DOUBLE_EQ(petals, 60.0);
}

// v1.2 U0: without a calm threshold, rows with negative values are petals, not "calm" (they were counted twice).
TEST(Gallery, RoseWithoutCalmCountsNegativeValuesOnceInThePetals) {
    auto f = test::openMemoryDb();
    run(f, "CREATE TABLE w AS SELECT CAST(i * 10 AS DOUBLE) AS dir, CASE WHEN i < 10 THEN -1.0 ELSE CAST(i AS DOUBLE) END AS v FROM range(36) r(i)");
    DatasetInfo ds;
    ds.name = ds.relation = "w";
    ds.columns = {{"dir", "DOUBLE"}, {"v", "DOUBLE"}};
    ds.rowCount = 36;
    GallerySpec s;
    s.kind = GalleryKind::Rose;
    s.x = "dir";
    s.roseValue = "v";
    auto t = galleryData(f.conn, ds, s);
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    EXPECT_DOUBLE_EQ(t->calmRows, 0.0);
    double petals = 0;
    for (const auto& v : t->values) petals += sum(v);
    EXPECT_DOUBLE_EQ(petals, 36.0);
    EXPECT_EQ(t->info.rowsIn, 36u);
    EXPECT_EQ(t->series.size(), 5u);  // the quantile classes, all in one pass
}

// v1.1 I: a clicked category becomes a filter (ValueSet) that keeps exactly the rows behind it.
TEST(Gallery, AClickedCategoryFiltersExactlyItsRows) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = shops(f);
    GallerySpec kpi;
    kpi.kind = GalleryKind::Kpi;
    auto rowsWith = [&](const ValueSet& v) {
        Filter flt;
        flt.values = {v};
        auto t = galleryData(f.conn, ds, kpi, flt);
        EXPECT_TRUE(t.isOk()) << t.status().toString();
        return t.isOk() ? t->total : -1.0;
    };
    // names
    GallerySpec col;
    col.kind = GalleryKind::Column;
    col.x = "shop";
    auto c = galleryData(f.conn, ds, col);
    ASSERT_TRUE(c.isOk());
    EXPECT_EQ(c->categoryKind, "");
    EXPECT_DOUBLE_EQ(rowsWith({"shop", c->categoryKind, {"b"}}), 30.0);
    EXPECT_DOUBLE_EQ(rowsWith({"shop", "", {"b", "d"}}), 40.0) << "Ctrl+click: either value";
    EXPECT_DOUBLE_EQ(rowsWith({"shop", "", {"x' OR 1=1 --"}}), 0.0) << "values are literals";
    // time buckets: the bucket's label
    GallerySpec line;
    line.kind = GalleryKind::Line;
    line.x = "day";
    line.timeBucket = "month";
    auto l = galleryData(f.conn, ds, line);
    ASSERT_TRUE(l.isOk());
    EXPECT_EQ(l->categoryKind, "month");
    EXPECT_DOUBLE_EQ(rowsWith({"day", l->categoryKind, {l->categories[1]}}), l->values[0][1]) << "2026-02";
    // rose sectors
    GallerySpec rose;
    rose.kind = GalleryKind::Rose;
    rose.x = "dir";
    rose.sectors = 4;
    auto r = galleryData(f.conn, ds, rose);
    ASSERT_TRUE(r.isOk());
    EXPECT_EQ(r->categoryKind, "sectors:4");
    EXPECT_DOUBLE_EQ(rowsWith({"dir", r->categoryKind, {"0"}}), r->values[0][0]) << "the north petal";
    // two value sets: both must hold; another chart of the filtered rows
    Filter both;
    both.values = {{"shop", "", {"a", "b"}}, {"day", "month", {"2026-01"}}};
    auto k = galleryData(f.conn, ds, kpi, both);
    ASSERT_TRUE(k.isOk());
    EXPECT_DOUBLE_EQ(k->total, 31.0);
    EXPECT_EQ(k->categoryKind, "kpi");
    EXPECT_FALSE(both.empty());
}

// v1.1 I: slicers list the most frequent values with their counts, or the range of a time or number column.
TEST(Gallery, SlicerOffersValuesOrARange) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = shops(f);
    auto names = slicerValues(f.conn, ds, "shop");
    ASSERT_TRUE(names.isOk()) << names.status().toString();
    EXPECT_EQ(names->kind, SlicerValues::Kind::Names);
    EXPECT_EQ(names->values, (std::vector<std::string>{"a", "b", "c", "d"}));
    EXPECT_EQ(names->counts, (std::vector<double>{60, 30, 20, 10}));
    EXPECT_FALSE(names->more);
    auto two = slicerValues(f.conn, ds, "shop", 2);
    ASSERT_TRUE(two.isOk());
    EXPECT_EQ(two->values.size(), 2u);
    EXPECT_TRUE(two->more);
    auto days = slicerValues(f.conn, ds, "day");
    ASSERT_TRUE(days.isOk());
    EXPECT_EQ(days->kind, SlicerValues::Kind::Time);
    EXPECT_DOUBLE_EQ(days->lo, 1767225600.0) << "2026-01-01 in epoch seconds";
    EXPECT_DOUBLE_EQ(days->hi - days->lo, 119 * 86400.0);
    auto dir = slicerValues(f.conn, ds, "dir");
    ASSERT_TRUE(dir.isOk());
    EXPECT_EQ(dir->kind, SlicerValues::Kind::Number);
    EXPECT_DOUBLE_EQ(dir->hi, 357.0);
    EXPECT_FALSE(slicerValues(f.conn, ds, "nope").isOk());
}

// v1.1 I zoom: each time or number category knows the x extent of its rows; names have none.
TEST(Gallery, TimeCategoriesCarryTheirXExtent) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = shops(f);
    GallerySpec s;
    s.kind = GalleryKind::Line;
    s.x = "day";
    s.timeBucket = "month";
    s.split = "kind";
    auto t = galleryData(f.conn, ds, s);
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    ASSERT_EQ(t->xLo.size(), t->categories.size());
    EXPECT_DOUBLE_EQ(t->xLo[0], 1767225600.0) << "2026-01-01";
    EXPECT_DOUBLE_EQ(t->xHi[0], 1767225600.0 + 30 * 86400.0) << "2026-01-31, over both series";
    GallerySpec n;
    n.kind = GalleryKind::Column;
    n.x = "shop";
    auto names = galleryData(f.conn, ds, n);
    ASSERT_TRUE(names.isOk());
    EXPECT_TRUE(names->xLo.empty());
    // a range filter on the time column keeps one month: what a zoom asks for
    Filter zoom;
    zoom.ranges = {{"day", true, t->xLo[1], t->xHi[1]}};
    auto z = galleryData(f.conn, ds, s, zoom);
    ASSERT_TRUE(z.isOk());
    EXPECT_EQ(z->categories, (std::vector<std::string>{"2026-02"}));
}

TEST(Gallery, KpiIsTheTotalAndUnknownColumnsAreRefused) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = shops(f);
    GallerySpec s;
    s.kind = GalleryKind::Kpi;
    s.measures = {"sales"};
    auto t = galleryData(f.conn, ds, s);
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    EXPECT_DOUBLE_EQ(t->total, 180.0);
    s.measures = {"sales; DROP TABLE t"};
    EXPECT_FALSE(galleryData(f.conn, ds, s).isOk());
    s.kind = GalleryKind::Column;
    s.x = "nope";
    s.measures = {};
    EXPECT_FALSE(galleryData(f.conn, ds, s).isOk());
}

// v1.1 F: a line's band is the spread of the rows behind each point, computed by DuckDB with the point.
TEST(Gallery, BandIsTheSpreadOfTheRowsOfEachPoint) {
    auto f = test::openMemoryDb();
    const DatasetInfo ds = shops(f);
    GallerySpec s;
    s.kind = GalleryKind::Line;
    s.x = "shop";
    s.measures = {"i"};
    s.agg = "avg";
    s.sort = "name";
    s.band = "minmax";
    auto t = galleryData(f.conn, ds, s);
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    ASSERT_EQ(t->categories, (std::vector<std::string>{"a", "b", "c", "d"}));
    ASSERT_EQ(t->bandLo.size(), 4u);
    EXPECT_DOUBLE_EQ(t->bandLo[0], 0.0);
    EXPECT_DOUBLE_EQ(t->bandHi[0], 59.0);
    EXPECT_DOUBLE_EQ(t->values[0][0], 29.5);
    EXPECT_DOUBLE_EQ(t->bandLo[3], 110.0);
    EXPECT_DOUBLE_EQ(t->bandHi[3], 119.0);
    s.band = "p10p90";  // quantile_cont: a = 0..59 -> 5.9 and 53.1
    t = galleryData(f.conn, ds, s);
    ASSERT_TRUE(t.isOk());
    EXPECT_NEAR(t->bandLo[0], 5.9, 1e-9);
    EXPECT_NEAR(t->bandHi[0], 53.1, 1e-9);
    s.split = "kind";  // no band per split series
    t = galleryData(f.conn, ds, s);
    ASSERT_TRUE(t.isOk());
    EXPECT_TRUE(t->bandLo.empty());
    s.split.clear();
    s.band.clear();
    t = galleryData(f.conn, ds, s);
    ASSERT_TRUE(t.isOk());
    EXPECT_TRUE(t->bandLo.empty()) << "no band asked";
}
