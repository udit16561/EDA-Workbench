// Phase U: the text.groups step, data side (src/data/transform/TextGroups). The export holds only
// non-empty texts keyed by rowid; the derived SELECT keeps every base row in order and joins the
// worker output by rowid (rows without a text get NULL, the worker's noise stays -1).
#include <gtest/gtest.h>

#include <fstream>
#include <iterator>

#include "data/catalog/DatasetCatalog.h"
#include "data/transform/TextGroups.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;

namespace {

DatasetInfo info() {
    DatasetInfo d;
    d.relation = "msgs";
    d.columns = {{"n", "INTEGER"}, {"note", "VARCHAR"}};
    return d;
}

}  // namespace

TEST(TextGroups, ExportKeepsNonEmptyTextsByRowidAndJoinKeepsEveryRow) {
    test::DbFixture f = test::openMemoryDb();
    test::TempDir dir("textgroups");
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE msgs AS SELECT * FROM (VALUES (10, 'gear oil leak'), (11, NULL), "
                                         "(12, '  '), (13, ' pitch fault ')) v(n, note)")
                    .isOk());
    const auto input = dir / "in.parquet";
    auto copy = textInputCopySql(info(), "note", input);
    ASSERT_TRUE(copy.isOk()) << copy.status().message();
    ASSERT_TRUE(executeStatement(f.conn, *copy).isOk());
    const std::string in = "read_parquet('" + input.generic_string() + "')";
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + in), 2);
    EXPECT_EQ(*queryString(f.conn, "SELECT string_agg(id || ':' || text, ',' ORDER BY id) FROM " + in), "0:gear oil leak,3:pitch fault");

    // what the worker writes: id, x, y, cluster, outlier
    const auto groups = dir / "groups.parquet";
    ASSERT_TRUE(executeStatement(f.conn, "COPY (SELECT * FROM (VALUES (0::BIGINT, 1.5::FLOAT, 2.5::FLOAT, 4, 0.1::FLOAT), "
                                         "(3, -1, -2, -1, 0.9)) v(id, x, y, cluster, outlier)) TO '" +
                                             groups.generic_string() + "' (FORMAT parquet)")
                    .isOk());
    auto select = textGroupsSelectSql(info(), groups);
    ASSERT_TRUE(select.isOk()) << select.status().message();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE g AS " + *select).isOk());
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM g"), 4);
    EXPECT_EQ(*queryString(f.conn, "SELECT string_agg(n || ':' || coalesce(text_group::VARCHAR, 'null'), ',' ORDER BY rowid) FROM g"),
              "10:4,11:null,12:null,13:-1");
    EXPECT_DOUBLE_EQ(*queryDouble(f.conn, "SELECT text_map_x FROM g WHERE n = 10"), 1.5);
    EXPECT_DOUBLE_EQ(*queryDouble(f.conn, "SELECT text_outlier FROM g WHERE n = 13"), 0.9f);
}

TEST(TextGroups, RefusesAMissingColumnAndAnAlreadyGroupedDataset) {
    EXPECT_FALSE(textInputCopySql(info(), "nope", "x.parquet").isOk());
    DatasetInfo grouped = info();
    grouped.columns.push_back({"text_group", "INTEGER"});
    auto r = textGroupsSelectSql(grouped, "g.parquet");
    ASSERT_FALSE(r.isOk());
    EXPECT_NE(r.status().message().find("text_group"), std::string::npos);
}

// v1.0 item 4c: labelling a whole group adds text_label (a second label keeps the first, an empty
// label clears), and the labels export as CSV rows and as Label Studio tasks with annotations.
TEST(TextGroups, LabelWholeGroupsAndExportCsvAndLabelStudio) {
    test::DbFixture f = test::openMemoryDb();
    test::TempDir dir("textlabels");
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE g0 AS SELECT * FROM (VALUES ('gear oil', 0), ('pitch', 1), ('gear box', 0), "
                                         "(NULL, NULL::INTEGER), ('yaw', -1)) v(note, text_group)")
                    .isOk());
    DatasetInfo d;
    d.relation = "g0";
    d.columns = {{"note", "VARCHAR"}, {"text_group", "INTEGER"}};
    EXPECT_FALSE(labelGroupSelectSql(info(), 0, "x").isOk());  // not grouped
    EXPECT_FALSE(labelsCsvCopySql(d, "t", dir / "x.csv").isOk());  // nothing labelled yet

    auto s1 = labelGroupSelectSql(d, 0, "gearbox");
    ASSERT_TRUE(s1.isOk()) << s1.status().message();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE g1 AS " + *s1).isOk());
    d.relation = "g1";
    d.columns.push_back({"text_label", "VARCHAR"});
    auto s2 = labelGroupSelectSql(d, 1, "pitch's");
    ASSERT_TRUE(s2.isOk());
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE g2 AS " + *s2).isOk());
    EXPECT_EQ(*queryString(f.conn, "SELECT string_agg(coalesce(text_label, '-'), ',' ORDER BY rowid) FROM g2"), "gearbox,pitch's,gearbox,-,-");
    DatasetInfo d2 = d;
    d2.relation = "g2";
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE g3 AS " + *labelGroupSelectSql(d2, 1, "")).isOk());
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(text_label) FROM g3"), 2);

    d.relation = "g2";
    const auto csv = dir / "labels.csv";
    auto c = labelsCsvCopySql(d, "2026-11-29T10:00:00", csv);
    ASSERT_TRUE(c.isOk());
    ASSERT_TRUE(executeStatement(f.conn, *c).isOk());
    const std::string rc = "read_csv('" + csv.generic_string() + "', header = true)";
    EXPECT_EQ(*queryString(f.conn, "SELECT string_agg(row_key || ':' || label_set || ':' || label || ':' || author, ',' ORDER BY row_key) FROM " + rc),
              "0:text_label:gearbox:user,1:text_label:pitch's:user,2:text_label:gearbox:user");

    // a label must not become a formula in Excel (docs/TEST_PLAN.md S1)
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE g4 AS SELECT '=1+1' AS text_label UNION ALL SELECT '-x' UNION ALL SELECT '@y' UNION ALL "
                                         "SELECT '+z' UNION ALL SELECT chr(9) || 't' UNION ALL SELECT chr(13) || 'r' UNION ALL SELECT 'a=b'").isOk());
    DatasetInfo d4 = d;
    d4.relation = "g4";
    const auto unsafe = dir / "unsafe.csv";
    ASSERT_TRUE(executeStatement(f.conn, *labelsCsvCopySql(d4, "t", unsafe)).isOk());
    EXPECT_EQ(*queryString(f.conn, "SELECT string_agg(label, '|' ORDER BY row_key) FROM read_csv('" + unsafe.generic_string() +
                                       "', header = true, all_varchar = true, quote = '\"')"),
              "'=1+1|'-x|'@y|'+z|'\tt|'\rr|a=b");

    const auto json = dir / "tasks.json";
    auto j = labelStudioCopySql(d, "note", json);
    ASSERT_TRUE(j.isOk()) << j.status().message();
    ASSERT_TRUE(executeStatement(f.conn, *j).isOk()) << *j;
    std::ifstream in(json, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(text.front(), '[');
    const std::string rj = "read_json('" + json.generic_string() + "')";
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM " + rj), 4);  // the empty text is not a task
    EXPECT_EQ(*queryString(f.conn, "SELECT string_agg(data.text || ':' || len(annotations), ',' ORDER BY data.row_key) FROM " + rj),
              "gear oil:1,pitch:1,gear box:1,yaw:0");
    EXPECT_EQ(*queryString(f.conn, "SELECT annotations[1].result[1].value.choices[1] FROM " + rj + " WHERE data.row_key = 1"), "pitch's");
}
