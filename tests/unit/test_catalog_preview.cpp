// Unit tests: dataset import/link, schema detection, immutability, paging, cell formatting.
#include <gtest/gtest.h>

#include <arrow/api.h>

#include "data/catalog/DatasetCatalog.h"
#include "data/catalog/PreviewPage.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;

namespace {
const char* kCsv =
    "id,name,value,when,flag\n"
    "1,alpha,1.5,2024-03-10 01:30:00,true\n"
    "2,\"beta, quoted\",,2024-03-10 02:00:00,false\n"
    "3,\"multi\nline\",-0.25,2024-03-10 03:15:30,\n"
    "4,émoji ✓,1e3,2024-03-10 04:00:00,true\n";
}

TEST(Catalog, DetectsFormatsAndRejectsUnknown) {
    EXPECT_EQ(*detectFormat("a/b.CSV"), SourceFormat::Csv);
    EXPECT_EQ(*detectFormat("x.tsv"), SourceFormat::Csv);
    EXPECT_EQ(*detectFormat("x.parquet"), SourceFormat::Parquet);
    EXPECT_EQ(detectFormat("x.xlsx").status().code(), ErrorCode::InvalidArgument);
}

TEST(Catalog, ImportsCsvWithQuotingNullsAndUnicode) {
    test::TempDir dir("cat");
    test::writeText(dir / "small.csv", kCsv);
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    auto info = cat.importFile(f.conn, dir / "small.csv", {});
    ASSERT_TRUE(info.isOk()) << info.status().toString();
    EXPECT_EQ(info->rowCount, 4u);
    ASSERT_EQ(info->columns.size(), 5u);
    EXPECT_EQ(info->columns[0].type, "BIGINT");
    EXPECT_EQ(info->columns[2].type, "DOUBLE");
    EXPECT_EQ(info->columns[3].type, "TIMESTAMP");
    EXPECT_EQ(info->columns[4].type, "BOOLEAN");
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + info->relation + " WHERE value IS NULL"), 1);
    EXPECT_EQ(*queryString(f.conn, "SELECT name FROM " + info->relation + " WHERE id = 3"), "multi\nline");
    EXPECT_EQ(*queryString(f.conn, "SELECT name FROM " + info->relation + " WHERE id = 4"), "émoji ✓");
    EXPECT_EQ(info->fingerprint.size(), 16u);
    EXPECT_EQ(cat.list().size(), 1u);
}

TEST(Catalog, SourceFileIsNeverModified) {
    test::TempDir dir("immut");
    test::writeText(dir / "s.csv", kCsv);
    const auto before = test::readBinary(dir / "s.csv");
    const auto mtime = std::filesystem::last_write_time(dir / "s.csv");
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    auto imported = cat.importFile(f.conn, dir / "s.csv", {StorageMode::Imported, ""});
    auto linked = cat.importFile(f.conn, dir / "s.csv", {StorageMode::Linked, ""});
    ASSERT_TRUE(imported.isOk() && linked.isOk());
    ASSERT_TRUE(fetchPreviewPage(f.conn, *linked, 0, 10).isOk());
    EXPECT_TRUE(cat.drop(f.conn, imported->id).isOk());
    EXPECT_EQ(test::readBinary(dir / "s.csv"), before);
    EXPECT_EQ(std::filesystem::last_write_time(dir / "s.csv"), mtime);
}

TEST(Catalog, MissingAndMalformedFilesFailCleanly) {
    test::TempDir dir("bad");
    auto f = test::openMemoryDb();
    DatasetCatalog cat;
    EXPECT_EQ(cat.importFile(f.conn, dir / "nope.csv", {}).status().code(), ErrorCode::NotFound);
    test::writeText(dir / "broken.parquet", "this is not parquet");
    auto r = cat.importFile(f.conn, dir / "broken.parquet", {});
    ASSERT_FALSE(r.isOk());
    EXPECT_TRUE(cat.list().empty());
    // No half-created relation is left behind.
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM duckdb_tables() WHERE table_name LIKE 'ds_%'"), 0);
}

TEST(Catalog, CancelledImportLeavesNothingRegistered) {
    test::TempDir dir("cancel");
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, "COPY (SELECT range AS a, range * 2 AS b FROM range(3000000)) TO " +
                                             sqlPath(dir / "big.csv") + " (HEADER)").isOk());
    DatasetCatalog cat;
    CancellationToken token;
    ExecuteOptions opts;
    opts.token = &token;
    std::thread t([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        token.requestCancel();
    });
    auto r = cat.importFile(f.conn, dir / "big.csv", {}, opts);
    t.join();
    ASSERT_FALSE(r.isOk());
    EXPECT_TRUE(r.status().isCancelled()) << r.status().toString();
    EXPECT_TRUE(cat.list().empty());
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM duckdb_tables() WHERE table_name LIKE 'ds_%'"), 0);
}

TEST(Preview, RowIdAndOffsetPagingReturnIdenticalRows) {
    test::TempDir dir("page");
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, "COPY (SELECT range AS k, 'r' || range AS s FROM range(10000)) TO " +
                                             sqlPath(dir / "p.parquet") + " (FORMAT parquet, ROW_GROUP_SIZE 1024)").isOk());
    DatasetCatalog cat;
    auto table = cat.importFile(f.conn, dir / "p.parquet", {StorageMode::Imported, ""});
    auto view = cat.importFile(f.conn, dir / "p.parquet", {StorageMode::Linked, ""});
    ASSERT_TRUE(table.isOk() && view.isOk());
    for (std::uint64_t first : {0ull, 1000ull, 5120ull, 9900ull}) {
        auto a = fetchPreviewPage(f.conn, *table, first, 256, {}, PageStrategy::RowIdRange);
        auto b = fetchPreviewPage(f.conn, *table, first, 256, {}, PageStrategy::LimitOffset);
        auto c = fetchPreviewPage(f.conn, *view, first, 256);
        ASSERT_TRUE(a.isOk() && b.isOk() && c.isOk());
        const std::uint32_t expectRows = static_cast<std::uint32_t>(std::min<std::uint64_t>(256, 10000 - first));
        EXPECT_EQ(a->rowCount, expectRows);
        EXPECT_EQ(a->cells, b->cells);
        EXPECT_EQ(a->cells, c->cells);
        EXPECT_EQ(a->cell(0, 0), std::to_string(first));  // rows are in source order
    }
    auto past = fetchPreviewPage(f.conn, *table, 20000, 256);
    ASSERT_TRUE(past.isOk());
    EXPECT_EQ(past->rowCount, 0u);
}

TEST(Preview, PageSqlUsesRowIdForTablesAndOffsetForViews) {
    DatasetInfo ds;
    ds.relation = "\"ds_1\"";
    ds.mode = StorageMode::Imported;
    EXPECT_NE(buildPageSql(ds, 512, 256).find("rowid >= 512 AND rowid < 768"), std::string::npos);
    ds.mode = StorageMode::Linked;
    EXPECT_NE(buildPageSql(ds, 512, 256).find("LIMIT 256 OFFSET 512"), std::string::npos);
}

TEST(Preview, FormatsTypesNullsAndSpecialFloats) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn,
        "CREATE TABLE ty AS SELECT * FROM (VALUES "
        "(1::TINYINT, 2::BIGINT, 1.25::DOUBLE, 'nan'::DOUBLE, 'inf'::DOUBLE, DATE '1969-12-31', "
        " TIMESTAMP '2024-02-29 23:59:58.5', TIMESTAMPTZ '2024-01-01 00:00:00+00', true, 12.345::DECIMAL(10,3), 'x'),"
        "(NULL, NULL, NULL, NULL, '-inf'::DOUBLE, NULL, TIMESTAMP '1900-01-01 00:00:00', NULL, NULL, NULL, NULL)) "
        "t(a,b,c,d,e,f,g,h,i,j,k)").isOk());
    ASSERT_TRUE(executeStatement(f.conn, "SET TimeZone='UTC'").isOk());
    DatasetInfo ds;
    ds.relation = "ty";
    ds.mode = StorageMode::Imported;
    ds.rowCount = 2;
    ds.columns.resize(11);
    auto p = fetchPreviewPage(f.conn, ds, 0, 10);
    ASSERT_TRUE(p.isOk()) << p.status().toString();
    ASSERT_EQ(p->rowCount, 2u);
    EXPECT_EQ(p->cell(0, 0), "1");
    EXPECT_EQ(p->cell(0, 1), "2");
    EXPECT_EQ(p->cell(0, 2), "1.25");
    EXPECT_EQ(p->cell(0, 3), "NaN");  // NaN is a value, not NULL
    EXPECT_FALSE(p->isNull(0, 3));
    EXPECT_EQ(p->cell(0, 4), "inf");
    EXPECT_EQ(p->cell(1, 4), "-inf");
    EXPECT_EQ(p->cell(0, 5), "1969-12-31");
    EXPECT_EQ(p->cell(0, 6), "2024-02-29 23:59:58.5");
    EXPECT_EQ(p->cell(1, 6), "1900-01-01 00:00:00");
    EXPECT_EQ(p->cell(0, 7), "2024-01-01 00:00:00Z");
    EXPECT_EQ(p->cell(0, 8), "true");
    EXPECT_EQ(p->cell(0, 9), "12.345");
    EXPECT_EQ(p->cell(0, 10), "x");
    for (std::uint32_t c : {0u, 1u, 2u, 3u, 5u, 7u, 8u, 9u, 10u}) EXPECT_TRUE(p->isNull(1, c)) << "col " << c;
}
