// Phase U: the window.fixed step (src/data/transform/Windows). Windows must stay inside one
// entity, follow time order (not file order), keep only full windows and produce the documented
// summaries; invalid specs are refused with a reason.
#include <gtest/gtest.h>

#include "data/catalog/DatasetCatalog.h"
#include "data/transform/Windows.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;

namespace {

// 2 turbines; turbine 1 has 10 rows (v = 0..9), turbine 2 has 7 rows (v = 100..106). Rows are
// stored in reverse time order and interleaved, so file order differs from time order.
// Turbine 2 has a 1-hour gap after its 4th row. One NULL time row must be ignored.
void makeData(test::DbFixture& f) {
    ASSERT_TRUE(executeStatement(f.conn, R"(
        CREATE TABLE s AS
        SELECT * FROM (
          SELECT 1 AS turbine, TIMESTAMP '2021-01-01' + INTERVAL (i * 10) MINUTE AS ts, CAST(i AS DOUBLE) AS v,
                 CASE WHEN i = 3 THEN NULL ELSE i * 2 END AS w
          FROM range(10) t(i)
          UNION ALL
          SELECT 2, TIMESTAMP '2021-01-01' + INTERVAL (i * 10 + CASE WHEN i >= 4 THEN 60 ELSE 0 END) MINUTE, 100.0 + i, 0
          FROM range(7) t(i)
          UNION ALL
          SELECT 2, NULL, -1.0, 0)
        ORDER BY ts DESC NULLS FIRST, turbine)")
                    .isOk());
}

DatasetInfo info() {
    DatasetInfo d;
    d.relation = "s";
    d.columns = {{"turbine", "INTEGER"}, {"ts", "TIMESTAMP"}, {"v", "DOUBLE"}, {"w", "BIGINT"}};
    return d;
}

std::int64_t count(test::DbFixture& f, const std::string& sql) {
    auto r = queryInt64(f.conn, sql);
    EXPECT_TRUE(r.isOk()) << r.status().toString();
    return r.isOk() ? *r : -1;
}

double num(test::DbFixture& f, const std::string& sql) {
    auto r = queryDouble(f.conn, sql);
    EXPECT_TRUE(r.isOk()) << r.status().toString();
    return r.isOk() ? *r : -1e300;
}

}  // namespace

TEST(Windows, WindowsStayInsideOneEntityFollowTimeOrderAndAreFull) {
    auto f = test::openMemoryDb();
    makeData(f);
    WindowSpec spec{"turbine", "ts", {"v", "w"}, 4, 2};
    auto sql = windowSelectSql(spec, info());
    ASSERT_TRUE(sql.isOk()) << sql.status().toString();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE win AS " + *sql).isOk());

    // turbine 1: 10 rows, length 4, stride 2 -> starts 0,2,4,6 (8 would need rows 8..11) = 4 windows
    // turbine 2: 7 rows -> starts 0,2 = 2 windows; the NULL-time row is not counted
    EXPECT_EQ(count(f, "SELECT count(*) FROM win WHERE turbine = 1"), 4);
    EXPECT_EQ(count(f, "SELECT count(*) FROM win WHERE turbine = 2"), 2);
    EXPECT_EQ(count(f, "SELECT count(*) FROM win WHERE n_rows <> 4"), 0);
    // no window mixes turbines: turbine 2's values are all >= 100
    EXPECT_EQ(num(f, "SELECT min(v_min) FROM win WHERE turbine = 2"), 100.0);
    EXPECT_EQ(num(f, "SELECT max(v_max) FROM win WHERE turbine = 1"), 9.0);
    // time order, not file order: window k of turbine 1 holds v = 2k .. 2k+3
    EXPECT_EQ(num(f, "SELECT v_mean FROM win WHERE turbine = 1 AND window_index = 1"), 3.5);
    EXPECT_EQ(num(f, "SELECT v_min FROM win WHERE turbine = 1 AND window_index = 3"), 6.0);
    EXPECT_EQ(count(f, "SELECT count(*) FROM win WHERE turbine = 1 AND window_start = TIMESTAMP '2021-01-01 00:20:00' AND window_index = 1"), 1);
    // NULLs are counted per window and ignored by the summaries
    EXPECT_EQ(count(f, "SELECT w_nulls FROM win WHERE turbine = 1 AND window_index = 0"), 1);
    EXPECT_EQ(num(f, "SELECT w_mean FROM win WHERE turbine = 1 AND window_index = 0"), (0 + 2 + 4) / 3.0);
    // the gap shows in span_seconds: turbine 2 window 0 = rows 0..3 (30 min), window 1 = rows 2..5 (90 min)
    EXPECT_EQ(num(f, "SELECT span_seconds FROM win WHERE turbine = 2 AND window_index = 0"), 1800.0);
    EXPECT_EQ(num(f, "SELECT span_seconds FROM win WHERE turbine = 2 AND window_index = 1"), 5400.0);
    EXPECT_NEAR(num(f, "SELECT v_std FROM win WHERE turbine = 1 AND window_index = 0"), 1.2909944, 1e-6);
}

TEST(Windows, WithoutAnEntityTheWholeDatasetIsOneSeries) {
    auto f = test::openMemoryDb();
    makeData(f);
    WindowSpec spec{"", "ts", {"v"}, 5, 5};
    auto sql = windowSelectSql(spec, info());
    ASSERT_TRUE(sql.isOk()) << sql.status().toString();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE win AS " + *sql).isOk());
    // 17 timed rows, non-overlapping windows of 5 -> 3 full windows
    EXPECT_EQ(count(f, "SELECT count(*) FROM win"), 3);
    EXPECT_EQ(count(f, "SELECT count(*) FROM information_schema.columns WHERE table_name = 'win' AND column_name = 'turbine'"), 0);
}

TEST(Windows, StrideLargerThanLengthSkipsRows) {
    auto f = test::openMemoryDb();
    makeData(f);
    WindowSpec spec{"turbine", "ts", {"v"}, 2, 3};
    auto sql = windowSelectSql(spec, info());
    ASSERT_TRUE(sql.isOk()) << sql.status().toString();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE win AS " + *sql).isOk());
    // turbine 1 starts 0,3,6 (9 needs row 10) -> 3; turbine 2 starts 0,3 (6 needs row 7) -> 2
    EXPECT_EQ(count(f, "SELECT count(*) FROM win"), 5);
    EXPECT_EQ(num(f, "SELECT v_mean FROM win WHERE turbine = 1 AND window_index = 2"), 6.5);
}

TEST(Windows, InvalidSpecsAreRefusedWithAReason) {
    const DatasetInfo d = info();
    auto msg = [&](WindowSpec s) { return validateWindowSpec(s, d).message(); };
    EXPECT_NE(msg({"turbine", "", {"v"}, 4, 2}).find("time column"), std::string::npos);
    EXPECT_NE(msg({"turbine", "v", {"w"}, 4, 2}).find("not a timestamp"), std::string::npos);
    EXPECT_NE(msg({"nope", "ts", {"v"}, 4, 2}).find("no column 'nope'"), std::string::npos);
    EXPECT_NE(msg({"turbine", "ts", {}, 4, 2}).find("at least one signal"), std::string::npos);
    EXPECT_NE(msg({"turbine", "ts", {"ts"}, 4, 2}).find("not numeric"), std::string::npos);
    EXPECT_NE(msg({"turbine", "ts", {"v", "v"}, 4, 2}).find("twice"), std::string::npos);
    EXPECT_NE(msg({"turbine", "ts", {"v"}, 1, 1}).find("at least 2 rows"), std::string::npos);
    EXPECT_NE(msg({"turbine", "ts", {"v"}, 4, 0}).find("stride"), std::string::npos);
    EXPECT_NE(msg({"turbine", "ts", {"v"}, 1000, 1}).find("overlapping"), std::string::npos);
    EXPECT_TRUE(validateWindowSpec({"turbine", "ts", {"v"}, 64, 1}, d).isOk());
    EXPECT_FALSE(windowSelectSql({"turbine", "ts", {"v"}, 1, 1}, d).isOk());
}

TEST(Windows, QuotedColumnNamesAreSafe) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, R"sql(CREATE TABLE s AS SELECT 'A' AS "Wind Farm", TIMESTAMP '2021-01-01' + INTERVAL (i) HOUR AS "Time ""UTC""",
                                            CAST(i AS DOUBLE) AS "Power (kW)" FROM range(6) t(i))sql")
                    .isOk());
    DatasetInfo d;
    d.relation = "s";
    d.columns = {{"Wind Farm", "VARCHAR"}, {"Time \"UTC\"", "TIMESTAMP"}, {"Power (kW)", "DOUBLE"}};
    auto sql = windowSelectSql({"Wind Farm", "Time \"UTC\"", {"Power (kW)"}, 3, 3}, d);
    ASSERT_TRUE(sql.isOk()) << sql.status().toString();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE win AS " + *sql).isOk());
    EXPECT_EQ(num(f, R"sql(SELECT "Power (kW)_mean" FROM win WHERE window_index = 1)sql"), 4.0);
}
