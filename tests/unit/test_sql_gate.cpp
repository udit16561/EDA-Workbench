// SQL gate for assistant-written queries (docs/AI_FEATURES.md §6.3 A1): one SELECT over catalog
// datasets only. Release-blocking: every bypass attempt below must be refused.
#include <gtest/gtest.h>

#include <set>
#include <string>

#include "data/duckdb/SqlGate.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;

namespace {
struct GateFixture : ::testing::Test {
    void SetUp() override {
        ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE ds_1 AS SELECT range AS k, range % 3 AS turbine, range * 1.5 AS power FROM range(100)").isOk());
        ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE ds_2 AS SELECT range AS k, 'T' || (range % 3) AS name FROM range(3)").isOk());
        ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE secret AS SELECT 42 AS x").isOk());
    }
    GateVerdict check(const std::string& sql) { return checkReadOnlyQuery(f.conn, sql, allowed); }
    test::DbFixture f = test::openMemoryDb();
    std::set<std::string> allowed{"ds_1", "\"ds_2\""};
};
}  // namespace

TEST_F(GateFixture, ReadOnlyQueriesOverTheDatasetsPass) {
    for (const char* sql : {
             "SELECT * FROM ds_1",
             "select turbine, avg(power) AS p FROM DS_1 GROUP BY turbine ORDER BY p DESC",
             "SELECT a.turbine, b.name FROM ds_1 a JOIN \"ds_2\" b ON a.turbine = b.k",
             "WITH t AS (SELECT turbine, max(power) AS m FROM ds_1 GROUP BY 1) SELECT * FROM t WHERE m > 10",
             "SELECT * FROM (SELECT k FROM ds_1 WHERE k < 5) s",
             "SELECT count(*) FROM ds_1 -- ; DROP TABLE ds_1",
             "SELECT * FROM ds_1;",
             "FROM ds_1 SELECT k LIMIT 3",
         }) {
        const auto v = check(sql);
        EXPECT_TRUE(v.allowed) << sql << " -> " << v.reason;
    }
    const auto v = check("SELECT a.k FROM ds_1 a JOIN ds_2 b USING (k)");
    ASSERT_TRUE(v.allowed) << v.reason;
    EXPECT_EQ(v.relations, (std::vector<std::string>{"ds_1", "ds_2"}));
}

TEST_F(GateFixture, EveryBypassAttemptIsRefused) {
    for (const char* sql : {
             "SELECT 1; SELECT 2",                                        // two statements
             "SELECT * FROM ds_1; DROP TABLE ds_1",                       // a second, writing statement
             "DROP TABLE ds_1",
             "DELETE FROM ds_1",
             "INSERT INTO ds_1 SELECT * FROM ds_1",
             "UPDATE ds_1 SET power = 0",
             "CREATE TABLE x AS SELECT * FROM ds_1",
             "COPY ds_1 TO 'out.csv'",
             "ATTACH 'other.duckdb' AS o",
             "PRAGMA table_info('ds_1')",
             "SET threads = 1",
             "EXPLAIN SELECT * FROM ds_1",
             "INSTALL httpfs",
             "SELECT * FROM secret",                                      // a table that is not a dataset
             "SELECT * FROM ds_1 JOIN secret ON true",
             "SELECT * FROM read_csv('C:/Windows/win.ini')",              // table functions
             "SELECT * FROM read_parquet('x.parquet')",
             "SELECT * FROM 'data.csv'",                                  // replacement scan of a file path
             "SELECT * FROM glob('*')",
             "SELECT * FROM duckdb_tables()",
             "SELECT * FROM information_schema.tables",                   // another schema
             "SELECT * FROM memory.main.secret",                          // another catalog
             "WITH t AS (SELECT * FROM read_csv('a.csv')) SELECT * FROM t",
             "SELECT * FROM ds_1 UNION ALL SELECT * FROM read_text('a.txt')",
             "SELECT (SELECT x FROM secret) FROM ds_1",                   // a subquery in the select list
             "SELECT * FROM ds_1 WHERE k IN (SELECT x FROM secret)",
             "SELECT getenv('PATH')",
             "SELECT current_setting('temp_directory')",
             "SELECT * FROM query_table('secret')",
             "",                                                           // nothing
             "SELEC * FROM ds_1",                                         // does not parse
         }) {
        const auto v = check(sql);
        EXPECT_FALSE(v.allowed) << "bypass: " << sql;
        EXPECT_FALSE(v.reason.empty()) << sql;
    }
}

TEST_F(GateFixture, GatedQueriesRunWithARowLimitAndRefusalsDoNotRun) {
    auto r = runGatedQuery(f.conn, "SELECT k FROM ds_1 ORDER BY k;", allowed, 7);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    std::uint64_t rows = 0;
    while (true) {
        auto chunk = r->fetchChunk();
        ASSERT_TRUE(chunk.isOk());
        if (!chunk->valid() || chunk->size() == 0) break;
        rows += chunk->size();
    }
    EXPECT_EQ(rows, 7u);
    auto refused = runGatedQuery(f.conn, "SELECT * FROM ds_1; DROP TABLE ds_1", allowed, 7);
    EXPECT_FALSE(refused.isOk());
    EXPECT_NE(refused.status().message().find("Query refused"), std::string::npos);
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM ds_1"), 100) << "the table is untouched";
}

TEST_F(GateFixture, RowConditionsAreOneRepeatableExpression) {
    ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE notes AS SELECT 1 AS k, 'it''s (late' AS note, DATE '2024-01-01' AS day, 'x' AS \"user\"").isOk());
    for (const char* ok : {"k > 0", "note ILIKE '%late%' AND k IN (1, 2)", "note = 'it''s (late'", "regexp_matches(note, 'late$')", "year(day) = 2024",
                           "CASE WHEN k > 1 THEN true ELSE false END", "lower(trim(note)) LIKE 'it%'", "\"user\" = 'x'", "note LIKE '--; $?%'",
                           "k BETWEEN 1 AND 3 OR day IS NULL", "abs(k - 2) * 1.5 >= 1", "date_trunc('month', day) = day"}) {
        const Status st = checkRowCondition(f.conn, ok, "\"notes\"");
        EXPECT_TRUE(st.isOk()) << ok << " -> " << st.toString();
    }
    for (const char* no : {"", "  ", "k", "note", "k > 0, k < 5", "k > 0) OR (true", "true) FROM secret --", "k > 0 -- x", "k > 0 /* x */", "k > 0;",
                           "k > 0; DROP TABLE notes", "(k > 0", "note = 'x", "note = E'\' OR (k > 0'", "k = ?", "k = $1", "note = $$x$$",
                           "k IN (SELECT x FROM secret)", "k IN (SELECT k FROM notes)", "EXISTS (SELECT 1)", "SELECT true", "max(k) > 0", "row_number() OVER () = 1",
                           "random() > 0.5", "day < now()", "day < current_date", "day < CURRENT_DATE", "day < today()", "current_timestamp > TIMESTAMP '2024-01-01'",
                           "COLUMNS(*) IS NOT NULL", "missing > 1", "getenv('PATH') = 'x'", "unnest([true, false])",
                           "k IN (FROM read_csv('C:/x.csv'))", "nextval('s') > 0"}) {
        const Status st = checkRowCondition(f.conn, no, "\"notes\"");
        EXPECT_FALSE(st.isOk()) << "accepted: " << no;
        EXPECT_FALSE(st.message().empty()) << no;
    }
    EXPECT_EQ(*queryInt64(f.conn, "SELECT count(*) FROM notes"), 1);
}
