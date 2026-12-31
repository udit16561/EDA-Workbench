// Phase 1: column header card statistics (src/data/catalog/ColumnProfile).
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif

#include <gtest/gtest.h>

#include "data/catalog/ColumnProfile.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;

TEST(ColumnProfile, NullsHistogramsAndSampling) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE p AS SELECT range AS k, CASE WHEN range % 4 = 0 THEN NULL ELSE range * 0.5 END AS x, "
                                         "'t' || (range % 3) AS s, TIMESTAMP '2020-01-01' + INTERVAL (range) MINUTE AS ts FROM range(1000)").isOk());
    DatasetInfo info;
    info.relation = "p";
    info.columns = {{"k", "BIGINT"}, {"x", "DOUBLE"}, {"s", "VARCHAR"}, {"ts", "TIMESTAMP"}};
    auto r = profileColumns(f.conn, info, 10, 100000);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->rows, 1000u);
    EXPECT_FALSE(r->sampled);
    ASSERT_EQ(r->columns.size(), 4u);
    EXPECT_EQ(r->columns[0].nulls, 0u);
    EXPECT_EQ(r->columns[1].nulls, 250u);
    EXPECT_DOUBLE_EQ(r->columns[1].nullShare, 0.25);
    ASSERT_EQ(r->columns[0].histogram.size(), 10u);
    std::uint64_t total = 0;
    for (auto c : r->columns[0].histogram) total += c;
    EXPECT_EQ(total, 1000u);  // k is uniform: every bucket filled
    for (auto c : r->columns[0].histogram) EXPECT_GE(c, 99u);
    std::uint64_t totalX = 0;
    for (auto c : r->columns[1].histogram) totalX += c;
    EXPECT_EQ(totalX, 750u);  // NULLs are not binned
    EXPECT_TRUE(r->columns[2].histogram.empty());  // text: no histogram
    EXPECT_GE(r->columns[2].distinct, 2u);
    EXPECT_LE(r->columns[2].distinct, 4u);  // approximate
    EXPECT_EQ(r->columns[3].histogram.size(), 10u);  // time column binned by epoch
    EXPECT_EQ(r->columns[0].min, "0");
    EXPECT_EQ(r->columns[0].max, "999");

    auto s = profileColumns(f.conn, info, 10, 200);  // bounded sample
    ASSERT_TRUE(s.isOk()) << s.status().toString();
    EXPECT_TRUE(s->sampled);
    EXPECT_EQ(s->sampledRows, 200u);
    EXPECT_EQ(s->columns[1].nulls, 250u);  // nulls still counted over all rows
    std::uint64_t sampledTotal = 0;
    for (auto c : s->columns[0].histogram) sampledTotal += c;
    EXPECT_EQ(sampledTotal, 200u);
    // v1.5 Z1: min and max stay those of all rows when the histogram is sampled
    EXPECT_TRUE(s->columns[0].minMaxExact);
    EXPECT_EQ(s->columns[0].min, "0");
    EXPECT_EQ(s->columns[0].max, "999");
    // v1.5 Z2 (progressive): distinct counts are the sample's first, then of all rows with a 95 % range
    EXPECT_FALSE(s->distinctOfAllRows);
    EXPECT_FALSE(s->columns[0].distinctExact);
    EXPECT_EQ(s->columns[0].distinctLo, 0u);
    ASSERT_TRUE(countDistinctOfAllRows(f.conn, info, *s).isOk());
    EXPECT_TRUE(s->distinctOfAllRows);
    EXPECT_LE(s->columns[0].distinctLo, 1000u);
    EXPECT_GE(s->columns[0].distinctHi, 1000u);  // k has 1,000 values
    EXPECT_NEAR(double(s->columns[0].distinct), 1000.0, 1000.0 * 0.0162);
}

// v1.5 Z1: a linked Parquet file is profiled from its metadata (rows, nulls, min, max) with the same answers
TEST(ColumnProfile, LinkedParquetUsesItsMetadata) {
    test::TempDir dir("profile-parquet");
    auto f = test::openMemoryDb();
    const std::string file = (dir.path() / "m.parquet").generic_string();
    ASSERT_TRUE(executeStatement(f.conn, "COPY (SELECT range AS k, CASE WHEN range % 4 = 0 THEN NULL ELSE range * 0.5 END AS x, 'a' || range AS s, "
                                         "TIMESTAMP '2020-01-01' + INTERVAL (range) MINUTE AS ts FROM range(5000)) TO '" + file +
                                         "' (FORMAT parquet, ROW_GROUP_SIZE 1024)").isOk());
    ASSERT_TRUE(executeStatement(f.conn, "CREATE VIEW lp AS SELECT * FROM read_parquet('" + file + "')").isOk());
    DatasetInfo info;
    info.relation = "lp";
    info.source = dir.path() / "m.parquet";
    info.format = SourceFormat::Parquet;
    info.mode = StorageMode::Linked;
    info.columns = {{"k", "BIGINT"}, {"x", "DOUBLE"}, {"s", "VARCHAR"}, {"ts", "TIMESTAMP"}};
    auto r = profileColumns(f.conn, info, 10, 300);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->rows, 5000u);
    EXPECT_EQ(r->columns[1].nulls, 1250u);
    EXPECT_TRUE(r->columns[0].minMaxExact);
    EXPECT_EQ(r->columns[0].min, "0");
    EXPECT_EQ(r->columns[0].max, "4999");
    EXPECT_EQ(r->columns[1].min, "0.5");
    EXPECT_EQ(r->columns[1].max, "2499.5");
    EXPECT_EQ(r->columns[3].min, "2020-01-01 00:00:00");
    EXPECT_TRUE(r->columns[3].minMaxExact);
    // the same answers as the scan of an imported copy
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE tp AS SELECT * FROM lp").isOk());
    DatasetInfo table = info;
    table.relation = "tp";
    table.mode = StorageMode::Imported;
    auto t = profileColumns(f.conn, table, 10, 300);
    ASSERT_TRUE(t.isOk());
    for (std::size_t i = 0; i < 4; ++i) {
        EXPECT_EQ(t->columns[i].nulls, r->columns[i].nulls) << i;
        EXPECT_EQ(t->columns[i].min, r->columns[i].min) << i;
        EXPECT_EQ(t->columns[i].max, r->columns[i].max) << i;
    }
}

#ifdef _WIN32
// v1.5 L6: one FILTER per column in the range scan made the memory grow with the columns squared (13 GB at 600)
TEST(ColumnProfile, ManyColumnsStaySmallInMemory) {
    const auto peakMb = [] {
        PROCESS_MEMORY_COUNTERS c{};
        c.cb = sizeof c;
        K32GetProcessMemoryInfo(GetCurrentProcess(), &c, sizeof c);
        return c.PeakPagefileUsage >> 20;
    };
    auto f = test::openMemoryDb();
    DatasetInfo info;
    info.relation = "wide";
    std::string sql = "CREATE TABLE wide AS SELECT ";
    for (int i = 0; i < 500; ++i) {
        const std::string c = "c" + std::to_string(i);
        sql += (i ? ", (i + " : "(i + ") + std::to_string(i) + ")::INTEGER AS " + c;
        info.columns.push_back({c, "INTEGER"});
    }
    ASSERT_TRUE(executeStatement(f.conn, sql + " FROM range(5000) r(i)").isOk());
    info.rowCount = 5000;
    const auto before = peakMb();
    auto r = profileColumns(f.conn, info, 1, 1000);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_LT(peakMb() - before, 500u) << "MB";
    EXPECT_EQ(r->columns[499].min, "499");
    EXPECT_EQ(r->columns[499].max, "5498");
    EXPECT_TRUE(r->columns[499].minMaxExact);
}
#endif

// Phase U: free-text detection for VARCHAR columns (messages vs categories vs ids).
TEST(ColumnProfile, FreeTextIsToldApartFromCategoriesAndIds) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, R"sql(
        CREATE TABLE p AS SELECT
          ['Pitch system fault on blade A', 'Yaw misalignment detected, restart', 'Grid loss  -  turbine stopped',
           'Gearbox oil temperature high warning', 'Manual stop by service team for inspection'][1 + range % 5]
            || CASE WHEN range % 7 = 0 THEN ' (repeat ' || (range % 13) || ')' ELSE '' END AS message,
          'Kelmarsh Wind Farm' AS site,
          'WTG-' || (range % 6) AS device,
          CASE WHEN range % 10 = 0 THEN '' ELSE 'ok' END AS short_code
        FROM range(500))sql")
                    .isOk());
    DatasetInfo info;
    info.relation = "p";
    info.columns = {{"message", "VARCHAR"}, {"site", "VARCHAR"}, {"device", "VARCHAR"}, {"short_code", "VARCHAR"}};
    auto r = profileColumns(f.conn, info, 10, 100000);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    const auto& msg = r->columns[0];
    EXPECT_TRUE(msg.looksLikeText) << msg.avgLength << " chars, " << msg.avgWords << " words, " << msg.distinct << " distinct";
    EXPECT_GT(msg.avgWords, 4.0);
    EXPECT_FALSE(r->columns[1].looksLikeText);  // one value on every row: a category
    EXPECT_FALSE(r->columns[2].looksLikeText);  // short ids
    EXPECT_FALSE(r->columns[3].looksLikeText);
    EXPECT_DOUBLE_EQ(r->columns[3].avgLength, 2.0);  // empty strings are not values
    EXPECT_DOUBLE_EQ(r->columns[1].avgWords, 3.0);
    // the thresholds
    EXPECT_FALSE(looksLikeFreeText(11.9, 5, 100));
    EXPECT_FALSE(looksLikeFreeText(30, 2.4, 100));
    EXPECT_FALSE(looksLikeFreeText(30, 5, 9));
    EXPECT_TRUE(looksLikeFreeText(12, 2.5, 10));
}
