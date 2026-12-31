// Unit tests: DuckDB C API wrapper (execution, errors, scalars, cancellation, progress).
#include <gtest/gtest.h>

#include <atomic>
#include <thread>

#include "core/Stopwatch.h"
#include "data/duckdb/DuckDb.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace std::chrono_literals;

TEST(DuckDb, ReportsPinnedLibraryVersion) { EXPECT_EQ(Database::libraryVersion(), "v1.5.6"); }

TEST(DuckDb, ScalarQueriesAcrossTypes) {
    auto f = test::openMemoryDb();
    EXPECT_EQ(*queryInt64(f.conn, "SELECT 40 + 2"), 42);
    EXPECT_EQ(*queryInt64(f.conn, "SELECT sum(range) FROM range(1000)"), 499500);  // HUGEINT result
    EXPECT_DOUBLE_EQ(*queryDouble(f.conn, "SELECT 1.5::DOUBLE"), 1.5);
    EXPECT_DOUBLE_EQ(*queryDouble(f.conn, "SELECT 3::INTEGER"), 3.0);
    EXPECT_EQ(*queryString(f.conn, "SELECT 'grüß ' || 'dich'"), "grüß dich");
    EXPECT_EQ(queryInt64(f.conn, "SELECT NULL::BIGINT").status().code(), ErrorCode::QueryError);
}

TEST(DuckDb, SyntaxAndRuntimeErrorsAreReportedNotThrown) {
    auto f = test::openMemoryDb();
    auto bad = execute(f.conn, "SELEC 1");
    ASSERT_FALSE(bad.isOk());
    EXPECT_EQ(bad.status().code(), ErrorCode::QueryError);
    EXPECT_NE(bad.status().message().find("syntax"), std::string::npos);

    auto missing = execute(f.conn, "SELECT * FROM no_such_table");
    ASSERT_FALSE(missing.isOk());
    EXPECT_NE(missing.status().message().find("no_such_table"), std::string::npos);

    auto io = execute(f.conn, "SELECT * FROM read_csv('Z:/definitely/not/here.csv')");
    ASSERT_FALSE(io.isOk());
    EXPECT_EQ(io.status().code(), ErrorCode::IoError) << io.status().toString();
}

// v1.5 Z1: every engine setting of a profile reaches DuckDB (memory, threads, spill folder and cap, insertion order)
TEST(DuckDb, ProfileSettingsAreApplied) {
    eda::test::TempDir dir("duckdb-settings");
    DatabaseConfig cfg;
    cfg.path = (dir.path() / "s.duckdb").string();
    cfg.threads = 2;
    cfg.memoryLimit = "3072MiB";
    cfg.tempDirectory = dir.path() / "spill";
    cfg.maxTempDirectorySize = "2048MiB";
    auto db = Database::open(cfg);
    ASSERT_TRUE(db.isOk()) << db.status().message();
    auto conn = *Connection::connect(*db);
    EXPECT_EQ(*queryString(conn, "SELECT current_setting('threads')::VARCHAR"), "2");
    EXPECT_EQ(*queryString(conn, "SELECT current_setting('memory_limit')"), "3.0 GiB");
    EXPECT_EQ(*queryString(conn, "SELECT current_setting('max_temp_directory_size')"), "2.0 GiB");
    EXPECT_EQ(*queryString(conn, "SELECT current_setting('preserve_insertion_order')::VARCHAR"), "true");
    const std::string temp = *queryString(conn, "SELECT current_setting('temp_directory')");
    EXPECT_NE(temp.find("spill"), std::string::npos) << temp;
    EXPECT_TRUE(std::filesystem::exists(cfg.tempDirectory));
    // a cap DuckDB cannot read is refused when the database opens, not at the first spill
    DatabaseConfig bad = cfg;
    bad.path = ":memory:";
    bad.maxTempDirectorySize = "plenty";
    EXPECT_EQ(Database::open(bad).status().code(), ErrorCode::InvalidArgument);
}

TEST(DuckDb, InvalidConfigurationIsRejected) {
    DatabaseConfig cfg;
    cfg.memoryLimit = "lots";
    auto db = Database::open(cfg);
    ASSERT_FALSE(db.isOk());
    EXPECT_EQ(db.status().code(), ErrorCode::InvalidArgument);
}

TEST(DuckDb, CancellationInterruptsLongQueryQuickly) {
    auto f = test::openMemoryDb(2);
    CancellationToken token;
    ExecuteOptions opts;
    opts.token = &token;
    std::thread canceller([&] {
        std::this_thread::sleep_for(300ms);
        token.requestCancel();
    });
    Stopwatch sw;
    auto r = execute(f.conn, test::kLongRunningQuery, opts);
    const double ms = sw.elapsedMs();
    canceller.join();
    ASSERT_FALSE(r.isOk());
    EXPECT_TRUE(r.status().isCancelled()) << r.status().toString();
    EXPECT_LT(ms, 300 + 1500) << "cancellation took too long";
    // The connection stays usable after an interrupt.
    EXPECT_EQ(*queryInt64(f.conn, "SELECT 1"), 1);
}

TEST(DuckDb, PreCancelledTokenNeverStartsQuery) {
    auto f = test::openMemoryDb();
    CancellationToken token;
    token.requestCancel();
    ExecuteOptions opts;
    opts.token = &token;
    auto r = execute(f.conn, "CREATE TABLE t AS SELECT 1", opts);
    EXPECT_TRUE(r.status().isCancelled());
    EXPECT_FALSE(execute(f.conn, "SELECT * FROM t").isOk());
}

TEST(DuckDb, ProgressIsReportedForLongScans) {
    auto f = test::openMemoryDb(2);
    EXPECT_TRUE(executeStatement(f.conn, "CREATE TABLE big AS SELECT range AS x FROM range(30000000)").isOk());
    std::atomic<int> updates{0};
    std::atomic<bool> sawFraction{false};
    ExecuteOptions opts;
    opts.progressInterval = 5ms;
    opts.progress = [&](const ProgressUpdate& p) {
        ++updates;
        if (p.fraction >= 0.0 && p.fraction <= 1.0) sawFraction = true;
    };
    auto r = queryInt64(f.conn, "SELECT count(*) FROM big WHERE hash(x) % 7 = 0", opts);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_GT(updates.load(), 0);
    EXPECT_TRUE(sawFraction.load());
}

TEST(DuckDb, ResultFetchesAllChunks) {
    auto f = test::openMemoryDb();
    auto r = execute(f.conn, "SELECT range FROM range(10000)");
    ASSERT_TRUE(r.isOk());
    std::uint64_t rows = 0;
    for (;;) {
        auto c = r->fetchChunk();
        ASSERT_TRUE(c.isOk());
        if (!c->valid()) break;
        rows += c->size();
    }
    EXPECT_EQ(rows, 10000u);
}

TEST(DuckDb, QuotingHelpers) {
    EXPECT_EQ(quoteIdentifier("a\"b"), "\"a\"\"b\"");
    EXPECT_EQ(quoteLiteral("it's"), "'it''s'");
    EXPECT_EQ(sqlPath(std::filesystem::path("C:\\data\\o'brien.csv")), "'C:/data/o''brien.csv'");
    auto f = test::openMemoryDb();
    EXPECT_EQ(*queryString(f.conn, "SELECT " + quoteLiteral("x'); DROP TABLE y; --")), "x'); DROP TABLE y; --");
}
