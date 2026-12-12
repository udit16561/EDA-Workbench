// v1.2e: the label.issues step, data side (src/data/transform/LabelIssues). The export holds the rows
// that have a text and a label, keyed by rowid; the derived SELECT keeps every base row in order and
// joins the worker output by rowid (rows that were not checked get NULL).
#include <gtest/gtest.h>

#include "data/catalog/DatasetCatalog.h"
#include "data/transform/LabelIssues.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;

namespace {

DatasetInfo info() {
    DatasetInfo d;
    d.relation = "tickets";
    d.columns = {{"n", "INTEGER"}, {"note", "VARCHAR"}, {"lab", "VARCHAR"}, {"machine", "VARCHAR"}};
    return d;
}

}  // namespace

TEST(LabelIssues, ExportKeepsRowsWithTextAndLabelAndTheJoinKeepsEveryRow) {
    test::DbFixture f = test::openMemoryDb();
    test::TempDir dir("labelissues");
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE tickets AS SELECT * FROM (VALUES (10, 'gear oil leak', 'gearbox', 'a'), (11, NULL, 'x', 'a'), "
                                         "(12, 'pitch fault', NULL, 'b'), (13, ' pitch fault ', ' pitch ', 'b')) v(n, note, lab, machine)")
                    .isOk());
    const auto input = dir / "in.parquet";
    auto copy = labelIssuesInputCopySql(info(), "note", "lab", "machine", input);
    ASSERT_TRUE(copy.isOk()) << copy.status().message();
    ASSERT_TRUE(executeStatement(f.conn, *copy).isOk());
    const std::string in = "read_parquet('" + input.generic_string() + "')";
    EXPECT_EQ(*queryString(f.conn, "SELECT string_agg(id || ':' || text || ':' || label || ':' || \"group\", ',' ORDER BY id) FROM " + in),
              "0:gear oil leak:gearbox:a,3:pitch fault:pitch:b");

    const auto noGroup = dir / "in2.parquet";
    ASSERT_TRUE(executeStatement(f.conn, *labelIssuesInputCopySql(info(), "note", "lab", "", noGroup)).isOk());
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM (DESCRIBE SELECT * FROM read_parquet('" + noGroup.generic_string() + "')) WHERE column_name = 'group'"), 0);

    const auto out = dir / "issues.parquet";  // what the worker writes: id, issue, quality, suggested
    ASSERT_TRUE(executeStatement(f.conn, "COPY (SELECT * FROM (VALUES (0::BIGINT, true, 0.1::FLOAT, 'pitch'), (3, false, 0.9, 'pitch')) v(id, issue, quality, suggested)) TO '" +
                                             out.generic_string() + "' (FORMAT parquet)")
                    .isOk());
    auto select = labelIssuesSelectSql(info(), out);
    ASSERT_TRUE(select.isOk()) << select.status().message();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE r AS " + *select).isOk());
    EXPECT_EQ(*queryString(f.conn, "SELECT string_agg(n || ':' || coalesce(label_issue::VARCHAR, 'null'), ',' ORDER BY rowid) FROM r"), "10:true,11:null,12:null,13:false");
    EXPECT_EQ(*queryString(f.conn, "SELECT label_suggested FROM r WHERE n = 10"), "pitch");
}

TEST(LabelIssues, RefusesMissingColumnsAndAnAlreadyCheckedDataset) {
    EXPECT_FALSE(labelIssuesInputCopySql(info(), "nope", "lab", "", "x.parquet").isOk());
    EXPECT_FALSE(labelIssuesInputCopySql(info(), "note", "nope", "", "x.parquet").isOk());
    EXPECT_FALSE(labelIssuesInputCopySql(info(), "note", "lab", "nope", "x.parquet").isOk());
    DatasetInfo checked = info();
    checked.columns.push_back({"label_issue", "BOOLEAN"});
    EXPECT_FALSE(labelIssuesSelectSql(checked, "x.parquet").isOk());
}
