// v1.0 item 2: several same-schema files -> one dataset (data/import/MultiFile).
#include <gtest/gtest.h>

#include "data/catalog/DatasetCatalog.h"
#include "data/import/MultiFile.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
namespace fs = std::filesystem;

namespace {
std::int64_t count(test::DbFixture& f, const std::string& sql) {
    auto r = queryInt64(f.conn, sql);
    EXPECT_TRUE(r.isOk()) << r.status().toString();
    return r.isOk() ? *r : -1;
}
}  // namespace

TEST(MultiFile, FolderListingKeepsDataFilesSortedAndSkipsTheRest) {
    test::TempDir dir("mf_list");
    test::writeText(dir / "T02.csv", "a\n1\n");
    test::writeText(dir / "T01.csv", "a\n1\n");
    test::writeText(dir / "notes.docx", "x");
    test::writeText(dir / "~$T01.csv", "lock");
    test::writeText(dir / ".hidden.csv", "a\n1\n");
    fs::create_directories(dir / "sub");
    test::writeText(dir / "sub" / "T03.csv", "a\n1\n");
    auto files = listDataFiles(dir.path());
    ASSERT_TRUE(files.isOk()) << files.status().toString();
    ASSERT_EQ(files->size(), 2u);
    EXPECT_EQ((*files)[0].filename().string(), "T01.csv");
    EXPECT_EQ((*files)[1].filename().string(), "T02.csv");
    EXPECT_FALSE(listDataFiles(dir / "nope").isOk());
}

TEST(MultiFile, UnionByNameAddsASourceColumnAndReportsTheSchemaDiff) {
    test::TempDir dir("mf_union");
    test::writeText(dir / "T01.csv", "ts,power,wind\n2021-01-01 00:00:00,10,5.0\n2021-01-01 00:10:00,11,5.5\n");
    test::writeText(dir / "T02.csv", "ts,power,wind\n2021-01-01 00:00:00,20,6.0\n2021-01-01 00:10:00,21,6.5\n2021-01-01 00:20:00,22,7.0\n");
    // T03: no wind column, an extra temp column, and power as text
    test::writeText(dir / "T03.csv", "ts,power,temp\n2021-01-01 00:00:00,n/a,12\n");
    auto f = test::openMemoryDb();
    const std::vector<fs::path> files = {dir / "T01.csv", dir / "T02.csv", dir / "T03.csv"};
    auto diff = diffSchemas(f.conn, files);
    ASSERT_TRUE(diff.isOk()) << diff.status().toString();
    EXPECT_FALSE(diff->identical());
    ASSERT_EQ(diff->unionColumns.size(), 4u);  // ts, power, wind, temp
    ASSERT_EQ(diff->missing.size(), 2u);
    EXPECT_EQ(diff->missing[0].column, "wind");
    EXPECT_EQ(diff->missing[0].files, (std::vector<std::string>{"T03.csv"}));
    EXPECT_EQ(diff->missing[1].column, "temp");
    EXPECT_EQ(diff->missing[1].files.size(), 2u);
    ASSERT_EQ(diff->typeConflicts.size(), 1u);
    EXPECT_EQ(diff->typeConflicts[0].column, "power");
    const auto w = diff->warnings();
    ASSERT_EQ(w.size(), 3u);
    EXPECT_NE(w[0].find("\"wind\" is missing in 1 of 3 files (T03.csv)"), std::string::npos) << w[0];
    EXPECT_NE(w[2].find("different types"), std::string::npos);

    const std::string src = sourceColumnName(*diff);
    EXPECT_EQ(src, "source");
    auto sql = unionSelectSql(files, src);
    ASSERT_TRUE(sql.isOk()) << sql.status().toString();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE u AS " + *sql).isOk());
    EXPECT_EQ(count(f, "SELECT count(*) FROM u"), 6);
    EXPECT_EQ(count(f, "SELECT count(*) FROM u WHERE source = 'T02'"), 3);
    EXPECT_EQ(count(f, "SELECT count(*) FROM u WHERE source = 'T03' AND wind IS NULL AND temp = 12"), 1);
    EXPECT_EQ(count(f, "SELECT count(*) FROM information_schema.columns WHERE table_name = 'u'"), 5);
    EXPECT_EQ(count(f, "SELECT count(*) FROM information_schema.columns WHERE table_name = 'u' AND column_name = '__eda_file'"), 0);
    // files in the given order, rows in file order
    auto first = queryString(f.conn, "SELECT source || ':' || CAST(power AS VARCHAR) FROM u LIMIT 1");
    ASSERT_TRUE(first.isOk());
    EXPECT_EQ(*first, "T01:10");
}

TEST(MultiFile, IdenticalSchemasGiveNoWarningAndAnExistingSourceColumnIsKept) {
    test::TempDir dir("mf_same");
    test::writeText(dir / "a.csv", "source,v\nlogger1,1\n");
    test::writeText(dir / "b.csv", "source,v\nlogger2,2\n");
    auto f = test::openMemoryDb();
    const std::vector<fs::path> files = {dir / "a.csv", dir / "b.csv"};
    auto diff = diffSchemas(f.conn, files);
    ASSERT_TRUE(diff.isOk());
    EXPECT_TRUE(diff->identical());
    EXPECT_TRUE(diff->warnings().empty());
    const std::string src = sourceColumnName(*diff);
    EXPECT_EQ(src, "source_2");
    auto sql = unionSelectSql(files, src);
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE u AS " + *sql).isOk());
    EXPECT_EQ(count(f, "SELECT count(*) FROM u WHERE source = 'logger2' AND source_2 = 'b'"), 1);
}

TEST(MultiFile, MixedFormatsAndEmptyListsAreRefused) {
    test::TempDir dir("mf_mixed");
    test::writeText(dir / "a.csv", "v\n1\n");
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, "COPY (SELECT 1 AS v) TO " + sqlPath(dir / "b.parquet") + " (FORMAT parquet)").isOk());
    auto mixed = commonFormat({dir / "a.csv", dir / "b.parquet"});
    ASSERT_FALSE(mixed.isOk());
    EXPECT_NE(mixed.status().message().find("mix CSV and Parquet"), std::string::npos);
    EXPECT_FALSE(commonFormat({}).isOk());
    EXPECT_FALSE(unionSelectSql({dir / "a.csv", dir / "b.parquet"}, "source").isOk());
    // Parquet unions work the same way
    ASSERT_TRUE(executeStatement(f.conn, "COPY (SELECT 2 AS v) TO " + sqlPath(dir / "c.parquet") + " (FORMAT parquet)").isOk());
    auto sql = unionSelectSql({dir / "b.parquet", dir / "c.parquet"}, "source");
    ASSERT_TRUE(sql.isOk());
    EXPECT_EQ(count(f, "SELECT sum(v) FROM (" + *sql + ") WHERE source IN ('b', 'c')"), 3);
}
