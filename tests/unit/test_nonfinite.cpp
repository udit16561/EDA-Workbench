// NaN and infinite values (found by the acceptance test on real exports): the column profile, the
// data checks and the charts leave them out instead of failing. Also a very small value range.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numeric>

#include "data/catalog/ColumnProfile.h"
#include "data/charts/ChartData.h"
#include "data/rules/Rules.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;

namespace {

DatasetInfo makeTable(test::DbFixture& f) {
    const Status st = executeStatement(f.conn,
        "CREATE TABLE n AS SELECT TIMESTAMP '2024-01-01' + INTERVAL (i) MINUTE AS ts, "
        "CASE WHEN i % 10 = 0 THEN 'nan'::DOUBLE WHEN i % 25 = 1 THEN 'inf'::DOUBLE WHEN i % 25 = 2 THEN '-inf'::DOUBLE ELSE i % 7 END AS v, "
        "i * 1e-12 AS tiny, 'g' || (i % 2) AS machine, 'nan'::DOUBLE AS never, CAST(i AS DOUBLE) AS ok FROM range(1000) r(i)");
    EXPECT_TRUE(st.isOk()) << st.toString();
    DatasetInfo d;
    d.relation = "n";
    d.mode = StorageMode::Imported;
    d.rowCount = 1000;
    d.columns = {{"ts", "TIMESTAMP"}, {"v", "DOUBLE"}, {"tiny", "DOUBLE"}, {"machine", "VARCHAR"}, {"never", "DOUBLE"}, {"ok", "DOUBLE"}};
    return d;
}

}  // namespace

TEST(NonFinite, TheColumnProfileLeavesThemOut) {
    auto f = test::openMemoryDb();
    const auto d = makeTable(f);
    auto p = profileColumns(f.conn, d);
    ASSERT_TRUE(p.isOk()) << p.status().toString();
    const auto finite = std::uint64_t(*queryInt64(f.conn, "SELECT count(*) FROM n WHERE isfinite(v)"));
    const auto& v = p->columns[1];
    EXPECT_EQ(v.min, "0.0");
    EXPECT_EQ(v.max, "6.0");
    EXPECT_EQ(std::accumulate(v.histogram.begin(), v.histogram.end(), std::uint64_t{0}), finite);
    const auto& tiny = p->columns[2].histogram;
    EXPECT_EQ(std::accumulate(tiny.begin(), tiny.end(), std::uint64_t{0}), 1000u);
    EXPECT_LT(*std::max_element(tiny.begin(), tiny.end()), 100u) << "spread over the bins, not all in one";
    EXPECT_TRUE(p->columns[4].histogram.empty()) << "nothing to draw";
}

TEST(NonFinite, TheDataChecksStillRun) {
    auto f = test::openMemoryDb();
    const auto d = makeTable(f);
    auto run = rules::runRules(f.conn, d, {});
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    const auto bad = std::uint64_t(*queryInt64(f.conn, "SELECT count(*) FROM n WHERE NOT isfinite(v)"));
    bool found = false;
    for (const auto& s : run->suggestions)
        if (s.kind == "missing_values" && s.column == "v") found = s.rowsAffected == bad;
    EXPECT_TRUE(found) << "NaN and infinite values count as missing";
    for (const auto& s : run->suggestions)
        EXPECT_FALSE((s.kind == "flatline" || s.kind == "stuck_sensor") && s.column == "never") << "a run of NaN is not a stuck sensor";
}

TEST(NonFinite, TheChartsStillRender) {
    using namespace charts;
    auto f = test::openMemoryDb();
    (void)makeTable(f);
    const auto finite = std::uint64_t(*queryInt64(f.conn, "SELECT count(*) FROM n WHERE isfinite(v)"));
    auto h = histogram(f.conn, "n", "v", false, 10);
    ASSERT_TRUE(h.isOk()) << h.status().toString();
    EXPECT_EQ(std::accumulate(h->counts.begin(), h->counts.end(), std::uint64_t{0}), finite);
    auto d = density(f.conn, "n", "v", false, "ok", false, 10, 10, "v");
    ASSERT_TRUE(d.isOk()) << d.status().toString();
    EXPECT_EQ(d->info.rowsIn, finite);
    auto c = correlation(f.conn, "n", {"v", "ok", "never"});
    ASSERT_TRUE(c.isOk()) << c.status().toString();
    EXPECT_TRUE(std::isfinite(c->r[1])) << "from the finite pairs";
    EXPECT_TRUE(std::isnan(c->r[2])) << "undefined without values";
    auto t = timeSeries(f.conn, "n", "ts", {"v"}, 1704067200.0, 1704067200.0 + 60000, 20, {});
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    for (double y : t->series[0].max) EXPECT_FALSE(std::isinf(y)) << "an infinite value must not stretch the axis";
}

// As in the real export: ordinary numbers with a few NaN, no infinite values.
TEST(NonFinite, AFewNanAmongOrdinaryNumbers) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE k AS SELECT CASE WHEN i % 100 = 3 THEN 'nan'::DOUBLE ELSE i / 10.0 END AS v FROM range(1000) r(i)").isOk());
    DatasetInfo d;
    d.relation = "k";
    d.mode = StorageMode::Imported;
    d.columns = {{"v", "DOUBLE"}};
    auto p = profileColumns(f.conn, d);
    ASSERT_TRUE(p.isOk()) << p.status().toString();
    const auto& h = p->columns[0].histogram;
    EXPECT_EQ(std::accumulate(h.begin(), h.end(), std::uint64_t{0}), 990u);
    EXPECT_EQ(p->columns[0].max, "99.9");
    ASSERT_TRUE(rules::runRules(f.conn, d, {}).isOk());
}

// DuckDB sorts NaN above every number, so "value > limit" is true for it: NaN is missing, not too large.
TEST(NonFinite, NanIsMissingAndNeverOutOfRange) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE r AS SELECT CASE WHEN i % 10 = 0 THEN 'nan'::DOUBLE WHEN i = 5 THEN 400 ELSE i % 360 END AS direction, "
                                         "CASE WHEN i % 10 = 0 THEN 'nan'::DOUBLE WHEN i IN (7, 8) THEN 5000 ELSE i % 1000 END AS power_kw FROM range(1000) t(i)")
                    .isOk());
    DatasetInfo d;
    d.relation = "r";
    d.mode = StorageMode::Imported;
    d.columns = {{"direction", "DOUBLE"}, {"power_kw", "DOUBLE"}};
    rules::RuleOptions o;
    o.limits["power_kw"] = {0.0, 2000.0};
    o.energy.enabled = true;
    o.energy.ratedKw = 2000;
    auto run = rules::runRules(f.conn, d, o);
    ASSERT_TRUE(run.isOk()) << run.status().toString();
    int checked = 0;
    for (const auto& s : run->suggestions) {
        if (s.kind != "out_of_range" && s.kind != "power_above_rated") continue;
        ++checked;
        EXPECT_EQ(s.rowsAffected, s.column == "direction" ? 1u : 2u) << s.kind << " " << s.column;
        EXPECT_EQ(s.evidence.find("nan"), std::string::npos) << s.evidence;
    }
    EXPECT_EQ(checked, 3);
}
