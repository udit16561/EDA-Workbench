// Integration: multi-file fixtures -> import (CSV/Parquet, table/view) -> checksums ->
// exact join -> as-of join vs an independent C++ reference -> Arrow IPC -> pyarrow.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <optional>
#include <vector>

#include "data/arrow/ArrowBridge.h"
#include "data/arrow/ArrowIpc.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/synthetic/SyntheticScada.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
namespace syn = eda::data::synthetic;

class PipelineTest : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        dir_ = new test::TempDir("pipeline");
        syn::ScadaSpec spec;
        spec.rows = 100000;
        spec.turbines = 20;
        auto files = syn::generateFixtureFiles(spec, dir_->path(), "it");
        ASSERT_TRUE(files.isOk()) << files.status().toString();
        files_ = new syn::ExportedFiles(*files);
    }
    static void TearDownTestSuite() {
        delete files_;
        delete dir_;
    }
    void SetUp() override { f_ = std::make_unique<test::DbFixture>(test::openMemoryDb(2)); }

    static test::TempDir* dir_;
    static syn::ExportedFiles* files_;
    std::unique_ptr<test::DbFixture> f_;
    DatasetCatalog catalog_;
};
test::TempDir* PipelineTest::dir_ = nullptr;
syn::ExportedFiles* PipelineTest::files_ = nullptr;

TEST_F(PipelineTest, ImportsOfEveryFormatAndModeAgree) {
    auto csvTable = catalog_.importFile(f_->conn, files_->scadaCsv, {StorageMode::Imported, ""});
    auto pqTable = catalog_.importFile(f_->conn, files_->scadaParquet, {StorageMode::Imported, ""});
    auto pqView = catalog_.importFile(f_->conn, files_->scadaParquet, {StorageMode::Linked, ""});
    auto csvView = catalog_.importFile(f_->conn, files_->scadaCsv, {StorageMode::Linked, ""});
    ASSERT_TRUE(csvTable.isOk() && pqTable.isOk() && pqView.isOk() && csvView.isOk());
    for (const auto* ds : {&*csvTable, &*pqTable, &*pqView, &*csvView}) {
        EXPECT_EQ(ds->rowCount, 100000u);
        ASSERT_EQ(ds->columns.size(), 10u);
    }
    // Type inference from CSV matches the Parquet schema.
    for (std::size_t i = 0; i < 10; ++i) EXPECT_EQ(csvTable->columns[i].type, pqTable->columns[i].type) << i;
    const auto ref = *syn::scadaChecksum(f_->conn, pqTable->relation);
    EXPECT_EQ(*syn::scadaChecksum(f_->conn, csvTable->relation), ref);
    EXPECT_EQ(*syn::scadaChecksum(f_->conn, pqView->relation), ref);
    EXPECT_EQ(*syn::scadaChecksum(f_->conn, csvView->relation), ref);
}

TEST_F(PipelineTest, ExactKeyJoinReportsMatchedAndUnmatchedRows) {
    const std::string scada = "read_parquet(" + sqlPath(files_->scadaParquet) + ")";
    const std::string temps = "read_parquet(" + sqlPath(files_->tempsParquet) + ")";
    const auto scadaRows = *queryInt64(f_->conn, "SELECT count(*) FROM " + scada);
    const auto tempRows = *queryInt64(f_->conn, "SELECT count(*) FROM " + temps);
    const auto joined = *queryInt64(f_->conn, "SELECT count(*) FROM " + scada + " s LEFT JOIN " + temps +
                                                  " t USING (ts, turbine_id)");
    const auto unmatched = *queryInt64(f_->conn, "SELECT count(*) FROM " + scada + " s ANTI JOIN " + temps +
                                                     " t USING (ts, turbine_id)");
    EXPECT_EQ(joined, scadaRows) << "left join on a unique key must not change row count";
    EXPECT_EQ(unmatched, scadaRows - tempRows);
    EXPECT_GT(unmatched, 0);
}

// As-of join with tolerance, checked row-by-row against a binary-search reference.
// The mast logs 1..240 s before each 10-min slot, so every matched row must pair with the reading
// of its own slot (never the previous interval); the 1% logger gaps exercise the tolerance path.
TEST_F(PipelineTest, AsOfJoinMatchesIndependentReference) {
    const std::string scada = "read_parquet(" + sqlPath(files_->scadaParquet) + ")";
    const std::string mast = "read_parquet(" + sqlPath(files_->mastParquet) + ")";
    const std::string sql =
        "SELECT epoch_ms(s.ts) AS t, s.turbine_id, "
        "CASE WHEN s.ts - m.mast_ts <= INTERVAL 10 MINUTE THEN epoch_ms(m.mast_ts) END AS mt "
        "FROM (SELECT * FROM " + scada + " WHERE turbine_id IN (1, 7)) s "
        "ASOF LEFT JOIN " + mast + " m ON s.ts >= m.mast_ts ORDER BY t, s.turbine_id";
    auto joined = queryToArrowTable(f_->conn, sql);
    ASSERT_TRUE(joined.isOk()) << joined.status().toString();
    auto mastTs = queryToArrowTable(f_->conn, "SELECT epoch_ms(mast_ts) FROM " + mast + " ORDER BY 1");
    ASSERT_TRUE(mastTs.isOk());

    std::vector<std::int64_t> m;
    for (const auto& c : (*mastTs)->column(0)->chunks()) {
        const auto& a = static_cast<const arrow::Int64Array&>(*c);
        for (std::int64_t i = 0; i < a.length(); ++i) m.push_back(a.Value(i));
    }
    auto flat = (*joined)->CombineChunks();
    ASSERT_TRUE(flat.ok());
    const auto& t = static_cast<const arrow::Int64Array&>(*(*flat)->column(0)->chunk(0));
    const auto& mt = static_cast<const arrow::Int64Array&>(*(*flat)->column(2)->chunk(0));
    ASSERT_EQ(t.length(), 2 * 5000);
    std::int64_t matched = 0, outOfTolerance = 0;
    for (std::int64_t i = 0; i < t.length(); ++i) {
        auto it = std::upper_bound(m.begin(), m.end(), t.Value(i));  // last mast_ts <= ts
        std::optional<std::int64_t> expect;
        if (it != m.begin() && t.Value(i) - *(it - 1) <= 10 * 60 * 1000) expect = *(it - 1);
        if (it != m.begin() && !expect) ++outOfTolerance;
        ASSERT_EQ(mt.IsNull(i), !expect.has_value()) << "row " << i;
        if (expect) {
            ASSERT_EQ(mt.Value(i), *expect) << "row " << i;
            ASSERT_LE(t.Value(i) - mt.Value(i), 240 * 1000) << "row " << i << " matched a previous-interval reading";
            ++matched;
        }
    }
    EXPECT_GT(matched, t.length() * 9 / 10);
    EXPECT_GT(outOfTolerance + (t.length() - matched), 0) << "fixture should exercise the tolerance/gap path";
}

TEST_F(PipelineTest, MergedResultExportsToArrowIpcAndReadsBack) {
    const std::string sql = "SELECT s.*, t.gearbox_temp, d.model FROM read_parquet(" + sqlPath(files_->scadaParquet) +
                            ") s LEFT JOIN read_parquet(" + sqlPath(files_->tempsParquet) +
                            ") t USING (ts, turbine_id) JOIN read_csv(" + sqlPath(files_->turbinesCsv) +
                            ") d USING (turbine_id) ORDER BY ts, turbine_id";
    const auto out = dir_->path() / "merged.arrow";
    auto stats = exportToIpcFile(f_->conn, StreamSource::query(sql), out);
    ASSERT_TRUE(stats.isOk()) << stats.status().toString();
    EXPECT_EQ(stats->rows, 100000);
    auto back = readIpcFile(out);
    ASSERT_TRUE(back.isOk());
    EXPECT_EQ((*back)->num_rows(), 100000);
    EXPECT_EQ((*back)->num_columns(), 12);
    EXPECT_GT((*back)->GetColumnByName("gearbox_temp")->null_count(), 0);  // unmatched keys stay NULL

    // Cross-language check: the worker-side reader (pyarrow) sees the same file.
    const std::string py = test::setting("EDA_PYTHON", EDA_TEST_PYTHON_DEFAULT);
    const std::string script = test::setting("EDA_VERIFY_IPC_SCRIPT", EDA_VERIFY_IPC_SCRIPT_DEFAULT);
    if (py.empty()) GTEST_SKIP() << "Python with pyarrow not configured (EDA_PYTHON); C++ read-back passed";
    // cmd.exe strips the outer quotes of the whole line, so wrap it once more.
    const std::string cmd = "\"\"" + py + "\" -I \"" + script + "\" \"" + out.string() + "\" 100000 12\"";
    EXPECT_EQ(std::system(cmd.c_str()), 0) << cmd;
}
