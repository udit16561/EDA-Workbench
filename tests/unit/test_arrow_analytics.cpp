// Unit tests: DuckDB -> Arrow bridge, Arrow IPC export, Arrow -> Eigen summary.
#include <gtest/gtest.h>

#include <arrow/api.h>

#include <cmath>
#include <numeric>

#include "analytics/ColumnSummaryService.h"
#include "analytics/NumericSummary.h"
#include "data/arrow/ArrowBridge.h"
#include "data/arrow/ArrowIpc.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;

TEST(ArrowBridge, ConvertsTypesAndValidity) {
    auto f = test::openMemoryDb();
    auto t = queryToArrowTable(f.conn,
                               "SELECT range::INTEGER AS i, range / 4.0 AS d, CASE WHEN range % 3 = 0 THEN NULL ELSE 's' || range END AS s, "
                               "TIMESTAMP '2024-01-01' + INTERVAL (range) MINUTE AS ts, range % 2 = 0 AS b FROM range(5000)");
    ASSERT_TRUE(t.isOk()) << t.status().toString();
    const auto& table = **t;
    EXPECT_EQ(table.num_rows(), 5000);
    EXPECT_EQ(table.schema()->field(0)->type()->id(), arrow::Type::INT32);
    EXPECT_EQ(table.schema()->field(1)->type()->id(), arrow::Type::DOUBLE);
    EXPECT_TRUE(table.schema()->field(2)->type()->id() == arrow::Type::STRING ||
                table.schema()->field(2)->type()->id() == arrow::Type::STRING_VIEW);
    EXPECT_EQ(table.schema()->field(3)->type()->id(), arrow::Type::TIMESTAMP);
    EXPECT_EQ(table.schema()->field(4)->type()->id(), arrow::Type::BOOL);
    EXPECT_EQ(table.column(2)->null_count(), 1667);  // ceil(5000 / 3)
    EXPECT_GT(table.column(0)->num_chunks(), 1);     // one Arrow batch per DuckDB chunk
}

TEST(ArrowBridge, CoalescesIntoLargerBatches) {
    auto f = test::openMemoryDb();
    std::int64_t batches = 0, rows = 0;
    StreamOptions so;
    so.coalesceRows = 65536;
    auto st = streamAsArrow(f.conn, StreamSource::query("SELECT range FROM range(100000)"), {}, nullptr,
                            [&](const std::shared_ptr<arrow::RecordBatch>& b) {
                                ++batches;
                                rows += b->num_rows();
                                return Status::ok();
                            },
                            so);
    ASSERT_TRUE(st.isOk()) << st.status().toString();
    EXPECT_EQ(rows, 100000);
    EXPECT_EQ(batches, 2);
    // The temporary materialization is dropped afterwards.
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM duckdb_tables() WHERE table_name LIKE '__eda_stream%'"), 0);
}

TEST(ArrowBridge, WindowedTableStreamPreservesOrderAndRows) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE w AS SELECT range AS k FROM range(10007)").isOk());
    StreamOptions so;
    so.windowRows = 1000;  // 11 windows, last one partial
    std::int64_t expect = 0;
    bool ordered = true;
    std::uint64_t lastProgressRows = 0;
    ExecuteOptions eo;
    eo.progress = [&](const ProgressUpdate& p) { lastProgressRows = p.rowsProcessed; };
    auto st = streamAsArrow(f.conn, StreamSource::table("w"), eo, nullptr,
                            [&](const std::shared_ptr<arrow::RecordBatch>& b) {
                                const auto& a = static_cast<const arrow::Int64Array&>(*b->column(0));
                                for (std::int64_t i = 0; i < a.length(); ++i) ordered &= a.Value(i) == expect++;
                                return Status::ok();
                            },
                            so);
    ASSERT_TRUE(st.isOk()) << st.status().toString();
    EXPECT_EQ(st->rows, 10007);
    EXPECT_TRUE(ordered);
    EXPECT_EQ(lastProgressRows, 10007u);
}

TEST(ArrowBridge, EmptyResultStillDeliversSchema) {
    auto f = test::openMemoryDb();
    bool gotSchema = false;
    auto st = streamAsArrow(f.conn, StreamSource::query("SELECT 1 AS a WHERE false"), {},
                            [&](const std::shared_ptr<arrow::Schema>& s) {
                                gotSchema = s->num_fields() == 1;
                                return Status::ok();
                            },
                            [](const std::shared_ptr<arrow::RecordBatch>&) { return Status::ok(); });
    ASSERT_TRUE(st.isOk()) << st.status().toString();
    EXPECT_TRUE(gotSchema);
    EXPECT_EQ(st->rows, 0);
}

TEST(ArrowIpc, RoundTripsExactlyAndCompresses) {
    test::TempDir dir("ipc");
    auto f = test::openMemoryDb();
    const std::string sql = "SELECT range AS k, sin(range) AS v, 'id-' || (range % 100) AS tag FROM range(200000)";
    for (auto comp : {IpcCompression::None, IpcCompression::Zstd, IpcCompression::Lz4}) {
        const auto path = dir / ("x" + std::to_string(int(comp)) + ".arrow");
        auto stats = exportToIpcFile(f.conn, StreamSource::query(sql), path, {}, comp);
        ASSERT_TRUE(stats.isOk()) << stats.status().toString();
        EXPECT_EQ(stats->rows, 200000);
        EXPECT_FALSE(std::filesystem::exists(path.string() + ".partial"));
        auto back = readIpcFile(path);
        ASSERT_TRUE(back.isOk()) << back.status().toString();
        auto expected = queryToArrowTable(f.conn, sql);
        ASSERT_TRUE(expected.isOk());
        auto a = (*back)->CombineChunks();
        auto b = (*expected)->CombineChunks();
        ASSERT_TRUE(a.ok() && b.ok());
        EXPECT_TRUE((*a)->Equals(**b));
    }
}

TEST(ArrowIpc, CancelledExportRemovesPartialFile) {
    test::TempDir dir("ipc-cancel");
    auto f = test::openMemoryDb(2);
    CancellationToken token;
    ExecuteOptions opts;
    opts.token = &token;
    std::atomic<std::uint64_t> rows{0};
    opts.progress = [&](const ProgressUpdate& p) {
        rows = p.rowsProcessed;
        if (p.rowsProcessed > 500000) token.requestCancel();
    };
    const auto path = dir / "c.arrow";
    auto r = exportToIpcFile(f.conn, StreamSource::query("SELECT range, range * 2.0 FROM range(50000000)"), path, opts);
    ASSERT_FALSE(r.isOk());
    EXPECT_TRUE(r.status().isCancelled()) << r.status().toString();
    EXPECT_FALSE(std::filesystem::exists(path));
    EXPECT_FALSE(std::filesystem::exists(path.string() + ".partial"));
}

TEST(ArrowIpc, UnwritableTargetFails) {
    auto f = test::openMemoryDb();
    auto r = exportToIpcFile(f.conn, StreamSource::query("SELECT 1"), "Z:/no/such/drive/x.arrow");
    EXPECT_FALSE(r.isOk());
}

namespace {
// Naive reference: two-pass over a std::vector (independent of Eigen/Chan).
struct Ref {
    double mean, var, mn, mx;
    std::int64_t n;
};
Ref naive(const std::vector<double>& v) {
    Ref r{0, 0, INFINITY, -INFINITY, std::int64_t(v.size())};
    for (double x : v) r.mean += x;
    r.mean /= double(v.size());
    for (double x : v) {
        r.var += (x - r.mean) * (x - r.mean);
        r.mn = std::min(r.mn, x);
        r.mx = std::max(r.mx, x);
    }
    r.var /= double(v.size() - 1);
    return r;
}
}  // namespace

TEST(NumericSummary, MatchesNaiveReferenceAcrossChunks) {
    std::vector<double> all;
    arrow::ArrayVector chunks;
    for (int c = 0; c < 7; ++c) {
        arrow::DoubleBuilder b;
        for (int i = 0; i < 1000 + c * 37; ++i) {
            const double x = 1e6 + std::sin(double(c * 10000 + i)) * 3.0;  // large offset tests stability
            all.push_back(x);
            ASSERT_TRUE(b.Append(x).ok());
        }
        chunks.push_back(*b.Finish());
    }
    auto s = analytics::summarize(arrow::ChunkedArray(chunks));
    ASSERT_TRUE(s.isOk());
    const Ref r = naive(all);
    EXPECT_EQ(s->count, r.n);
    EXPECT_NEAR(s->mean, r.mean, 1e-9 * std::abs(r.mean));
    EXPECT_NEAR(s->varianceSample, r.var, 1e-9 * r.var);
    EXPECT_EQ(s->min, r.mn);
    EXPECT_EQ(s->max, r.mx);
    EXPECT_EQ(s->zeroCopyChunks, 7);
    EXPECT_EQ(s->copiedChunks, 0);
}

TEST(NumericSummary, SeparatesNullNanInfAndHandlesIntegers) {
    arrow::DoubleBuilder b;
    ASSERT_TRUE(b.AppendValues({1.0, 2.0, NAN, INFINITY, 3.0}).ok());
    ASSERT_TRUE(b.AppendNull().ok());
    arrow::Int32Builder ib;
    ASSERT_TRUE(ib.AppendValues({4, 5}).ok());
    ASSERT_TRUE(ib.AppendNull().ok());
    auto s = analytics::summarize(arrow::ChunkedArray({*b.Finish()}));
    ASSERT_TRUE(s.isOk());
    EXPECT_EQ(s->count, 3);
    EXPECT_EQ(s->nulls, 1);
    EXPECT_EQ(s->nans, 1);
    EXPECT_EQ(s->infs, 1);
    EXPECT_DOUBLE_EQ(s->mean, 2.0);
    EXPECT_DOUBLE_EQ(s->varianceSample, 1.0);
    auto si = analytics::summarize(arrow::ChunkedArray({*ib.Finish()}));
    ASSERT_TRUE(si.isOk());
    EXPECT_EQ(si->count, 2);
    EXPECT_DOUBLE_EQ(si->mean, 4.5);
    EXPECT_EQ(si->nulls, 1);
}

TEST(NumericSummary, EmptyAndUnsupported) {
    arrow::DoubleBuilder b;
    auto s = analytics::summarize(arrow::ChunkedArray({*b.Finish()}));
    ASSERT_TRUE(s.isOk());
    EXPECT_EQ(s->count, 0);
    arrow::StringBuilder sb;
    ASSERT_TRUE(sb.Append("x").ok());
    EXPECT_EQ(analytics::summarize(arrow::ChunkedArray({*sb.Finish()})).status().code(), ErrorCode::InvalidArgument);
}

TEST(ColumnSummaryService, AgreesWithDuckDbAggregates) {
    auto f = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(f.conn,
        "CREATE TABLE m AS SELECT CASE WHEN range % 97 = 0 THEN NULL WHEN range % 101 = 0 THEN 'nan'::DOUBLE "
        "ELSE 1000 + sqrt(range) END AS v FROM range(300000)").isOk());
    auto rep = analytics::summarizeColumn(f.conn, "m", "v");
    ASSERT_TRUE(rep.isOk()) << rep.status().toString();
    EXPECT_EQ(double(rep->native.count), rep->reference.count);
    EXPECT_LT(rep->maxRelativeDifference(), 1e-10);
    EXPECT_GT(rep->native.nulls, 0);
    EXPECT_GT(rep->native.nans, 0);
}
