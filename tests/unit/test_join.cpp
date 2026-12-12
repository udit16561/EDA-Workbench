// v1.2a: the join.tables step (src/data/transform/Join): golden results for the four kinds of join,
// the preview's counts against the join itself and against a plain SQL join, and the refused specs.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/transform/Join.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;

namespace {

std::int64_t I(test::DbFixture& f, const std::string& sql) {
    auto r = queryInt64(f.conn, sql);
    if (!r.isOk()) ADD_FAILURE() << r.status().toString() << " in " << sql;
    return r.isOk() ? *r : -1;
}
std::string S(test::DbFixture& f, const std::string& sql) {
    auto r = queryString(f.conn, sql);
    if (!r.isOk()) ADD_FAILURE() << r.status().toString() << " in " << sql;
    return r.isOk() ? *r : std::string();
}

DatasetInfo table(test::DbFixture& f, const std::string& name, const std::string& select, std::vector<ColumnInfo> columns) {
    const Status st = executeStatement(f.conn, "CREATE OR REPLACE TABLE " + name + " AS " + select);
    EXPECT_TRUE(st.isOk()) << st.toString();
    DatasetInfo d;
    d.name = name;
    d.relation = name;
    d.columns = std::move(columns);
    return d;
}

// The joined dataset as a table `out`; its rows as one text, in their stored order.
std::string joined(test::DbFixture& f, const JoinSpec& s, const DatasetInfo& l, const DatasetInfo& r) {
    auto sql = joinSelectSql(s, l, r);
    EXPECT_TRUE(sql.isOk()) << sql.status().toString();
    if (!sql) return {};
    const Status st = executeStatement(f.conn, "CREATE OR REPLACE TABLE out AS " + *sql);
    EXPECT_TRUE(st.isOk()) << st.toString() << " / " << *sql;
    return S(f, "SELECT coalesce(string_agg(CAST(o AS VARCHAR), ';' ORDER BY rowid), '') FROM out o");
}

JoinPreview preview(test::DbFixture& f, const JoinSpec& s, const DatasetInfo& l, const DatasetInfo& r) {
    auto p = previewJoin(f.conn, s, l, r);
    EXPECT_TRUE(p.isOk()) << p.status().toString();
    return p ? *p : JoinPreview{};
}

bool warns(const JoinPreview& p, const std::string& part) {
    for (const auto& w : p.warnings)
        if (w.find(part) != std::string::npos) return true;
    return false;
}

std::string all(const JoinPreview& p) {
    std::string s;
    for (const auto& w : p.warnings) s += w + "\n";
    return s;
}

DatasetInfo orders(test::DbFixture& f) {
    return table(f, "orders", "SELECT * FROM (VALUES (1, 10, 'a'), (2, 20, 'b'), (3, 10, 'c'), (4, 99, 'd'), (5, NULL, 'e')) t(no, customer, note)",
                 {{"no", "INTEGER"}, {"customer", "INTEGER"}, {"note", "VARCHAR"}});
}
DatasetInfo customers(test::DbFixture& f) {
    return table(f, "customers", "SELECT * FROM (VALUES (20, 'Rome', 'x'), (10, 'Oslo', 'y'), (30, 'Paris', 'z'), (NULL, 'none', 'w')) t(id, city, NOTE)",
                 {{"id", "INTEGER"}, {"city", "VARCHAR"}, {"NOTE", "VARCHAR"}});
}

}  // namespace

TEST(Join, GoldenRowsOrderAndNamesOfEveryKind) {
    auto f = test::openMemoryDb();
    const DatasetInfo l = orders(f), r = customers(f);
    const std::vector<std::pair<std::string, std::string>> keys = {{"customer", "id"}};
    const std::string matched = "1 10 a Oslo y;2 20 b Rome x;3 10 c Oslo y";
    const auto rows = [&](const std::string& type) {
        joined(f, {type, keys}, l, r);
        return S(f, "SELECT string_agg(concat_ws(' ', coalesce(CAST(no AS VARCHAR), '-'), coalesce(CAST(customer AS VARCHAR), '-'), coalesce(note, '-'), "
                    "coalesce(city, '-'), coalesce(NOTE_right, '-')), ';' ORDER BY rowid) FROM out");
    };
    EXPECT_EQ(rows("inner"), matched);
    EXPECT_EQ(rows("left"), matched + ";4 99 d - -;5 - e - -");
    EXPECT_EQ(rows("right"), matched + ";- 30 - Paris z;- - - none w") << "the key of a row without a left match is the right one";
    EXPECT_EQ(rows("full"), matched + ";4 99 d - -;5 - e - -;- 30 - Paris z;- - - none w") << "missing keys do not match each other";
    // note and NOTE are the same name for the database, so the second one is renamed
    EXPECT_EQ(S(f, "SELECT string_agg(column_name, ',' ORDER BY ordinal_position) FROM information_schema.columns WHERE table_name = 'out'"),
              "no,customer,note,city,NOTE_right");
}

TEST(Join, PreviewCountsEveryKindExactly) {
    auto f = test::openMemoryDb();
    const DatasetInfo l = orders(f), r = customers(f);
    const std::pair<const char*, std::uint64_t> expected[] = {{"inner", 3}, {"left", 5}, {"right", 5}, {"full", 7}};
    for (const auto& [type, rows] : expected) {
        const JoinSpec s{type, {{"customer", "id"}}};
        const JoinPreview p = preview(f, s, l, r);
        EXPECT_EQ(p.resultRows, rows) << type;
        joined(f, s, l, r);
        EXPECT_EQ(p.resultRows, static_cast<std::uint64_t>(I(f, "SELECT count(*) FROM out"))) << type;
        EXPECT_EQ(p.cardinality, JoinCardinality::ManyToOne);
        EXPECT_EQ(p.left.rows, 5u);
        EXPECT_EQ(p.left.matched, 3u);
        EXPECT_EQ(p.left.missingKey, 1u);
        EXPECT_EQ(p.left.repeated, 0u);
        EXPECT_EQ(p.right.rows, 4u);
        EXPECT_EQ(p.right.matched, 2u);
        EXPECT_EQ(p.right.missingKey, 1u);
        EXPECT_EQ(p.right.repeated, 1u);
        const bool keepsLeft = std::string(type) == "left" || std::string(type) == "full";
        EXPECT_TRUE(warns(p, keepsLeft ? "2 rows (40.0%) of orders without a match: the columns of customers are empty there"
                                       : "2 rows (40.0%) of orders without a match: left out"))
            << all(p);
        EXPECT_TRUE(warns(p, "1 row (20.0%) of orders with a missing key")) << all(p);
        EXPECT_FALSE(warns(p, "Many-to-many")) << all(p);
        EXPECT_FALSE(warns(p, "more than once")) << "looking something up repeats no row of the left dataset: " << all(p);
    }
}

TEST(Join, CardinalityWarnings) {
    auto f = test::openMemoryDb();
    const std::vector<ColumnInfo> cols = {{"k", "INTEGER"}, {"v", "INTEGER"}};
    const DatasetInfo one = table(f, "one", "SELECT i AS k, i AS v FROM range(10) t(i)", cols);
    const DatasetInfo many = table(f, "many", "SELECT i % 5 AS k, i AS v FROM range(20) t(i)", cols);
    const DatasetInfo other = table(f, "other", "SELECT i + 100 AS k, i AS v FROM range(3) t(i)", cols);
    const DatasetInfo empty = table(f, "nothing", "SELECT 1 AS k, 1 AS v WHERE false", cols);
    const JoinSpec s{"left", {{"k", "k"}}};

    JoinPreview p = preview(f, s, one, one);
    EXPECT_EQ(p.cardinality, JoinCardinality::OneToOne);
    EXPECT_TRUE(p.warnings.empty()) << all(p);

    p = preview(f, s, one, many);
    EXPECT_EQ(p.cardinality, JoinCardinality::OneToMany);
    EXPECT_EQ(p.resultRows, 25u);  // 5 keys x 4 rows + 5 keys without a match
    EXPECT_TRUE(warns(p, "5 rows (50.0%) of one match several rows of many")) << all(p);

    p = preview(f, s, many, many);
    EXPECT_EQ(p.cardinality, JoinCardinality::ManyToMany);
    EXPECT_EQ(p.resultRows, 80u);
    ASSERT_FALSE(p.warnings.empty());
    EXPECT_NE(p.warnings[0].find("Many-to-many"), std::string::npos);

    for (const DatasetInfo* d : {&other, &empty}) {
        p = preview(f, s, one, *d);
        EXPECT_EQ(p.cardinality, JoinCardinality::NoMatch);
        EXPECT_EQ(p.resultRows, 10u);
        ASSERT_FALSE(p.warnings.empty());
        EXPECT_NE(p.warnings[0].find("No rows match"), std::string::npos);
    }
    EXPECT_EQ(preview(f, {"full", {{"k", "k"}}}, empty, empty).resultRows, 0u);
}

// A join that could never be run is still counted, quickly.
TEST(Join, PreviewOfAHugeResultDoesNotRunTheJoin) {
    auto f = test::openMemoryDb();
    const DatasetInfo a = table(f, "a", "SELECT 1 AS k FROM range(1000000)", {{"k", "INTEGER"}});
    const JoinPreview p = preview(f, {"inner", {{"k", "k"}}}, a, a);
    EXPECT_EQ(p.resultRows, 1000000000000u);
    EXPECT_EQ(p.cardinality, JoinCardinality::ManyToMany);
}

TEST(Join, SeveralKeysAgreeWithAPlainSqlJoinAndTheOrderDoesNotDependOnTheThreads) {
    std::string first;
    for (const int threads : {1, 4}) {
        auto f = test::openMemoryDb(threads);
        const DatasetInfo l = table(f, "l",
                                    "SELECT i AS id, 'm' || (i * 7919) % 400 AS machine, TIMESTAMP '2024-01-01' + INTERVAL 1 MINUTE * ((i * 104729) % 700) AS ts "
                                    "FROM range(300000) t(i)",
                                    {{"id", "BIGINT"}, {"machine", "VARCHAR"}, {"ts", "TIMESTAMP"}});
        const DatasetInfo r = table(f, "r",
                                    "SELECT 'm' || (i * 31) % 450 AS unit, TIMESTAMP '2024-01-01' + INTERVAL 1 MINUTE * ((i * 17) % 800) AS at, i AS value "
                                    "FROM range(150000) t(i)",
                                    {{"unit", "VARCHAR"}, {"at", "TIMESTAMP"}, {"value", "BIGINT"}});
        const JoinSpec s{"full", {{"machine", "unit"}, {"ts", "at"}}};
        const JoinPreview p = preview(f, s, l, r);
        const std::string on = " ON l.machine = r.unit AND l.ts = r.at";
        EXPECT_GT(p.matches, 0u);
        EXPECT_EQ(p.matches, static_cast<std::uint64_t>(I(f, "SELECT count(*) FROM l JOIN r" + on)));
        EXPECT_EQ(p.resultRows, static_cast<std::uint64_t>(I(f, "SELECT count(*) FROM l FULL JOIN r" + on)));
        EXPECT_EQ(p.left.matched, static_cast<std::uint64_t>(I(f, "SELECT count(*) FROM l SEMI JOIN r" + on)));
        EXPECT_EQ(p.right.matched, static_cast<std::uint64_t>(I(f, "SELECT count(*) FROM r SEMI JOIN l" + on)));
        EXPECT_EQ(p.left.repeated, static_cast<std::uint64_t>(I(f, "SELECT count(*) FROM (SELECT l.id FROM l JOIN r" + on + " GROUP BY l.id HAVING count(*) > 1)")));

        auto sql = joinSelectSql(s, l, r);
        ASSERT_TRUE(sql.isOk()) << sql.status().toString();
        ASSERT_TRUE(executeStatement(f.conn, "CREATE TABLE out AS " + *sql).isOk());
        EXPECT_EQ(p.resultRows, static_cast<std::uint64_t>(I(f, "SELECT count(*) FROM out")));
        EXPECT_EQ(I(f, "SELECT count(*) FROM (SELECT id, lag(id) OVER (ORDER BY rowid) AS before FROM out) WHERE id < before"), 0)
            << "the order of the left dataset";
        const std::string rows = S(f, "SELECT md5(string_agg(concat_ws(',', id, machine, ts, value), ';' ORDER BY rowid)) FROM out");
        if (first.empty()) first = rows;
        EXPECT_EQ(rows, first) << threads << " threads";
    }
}

TEST(Join, DecimalKeysCompareAsDoubleAndNaNIsMissing) {
    auto f = test::openMemoryDb();
    const DatasetInfo l = table(f, "l", "SELECT * FROM (VALUES (1::DOUBLE), (2.5), ('nan'::DOUBLE), (NULL)) t(x)", {{"x", "DOUBLE"}});
    const DatasetInfo r = table(f, "r", "SELECT * FROM (VALUES (1), (2)) t(y)", {{"y", "INTEGER"}});
    const JoinPreview p = preview(f, {"inner", {{"x", "y"}}}, l, r);
    EXPECT_EQ(p.resultRows, 1u);
    EXPECT_EQ(p.left.missingKey, 2u);
    EXPECT_TRUE(warns(p, "compares decimal numbers")) << all(p);
    EXPECT_EQ(preview(f, {"inner", {{"x", "x"}}}, l, l).resultRows, 2u) << "NaN does not match NaN";
    joined(f, {"inner", {{"x", "x"}}}, l, l);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out"), 2);

    // Whole numbers that are the same DOUBLE: the preview and the join still agree.
    const DatasetInfo big = table(f, "big", "SELECT * FROM (VALUES (9007199254740992), (9007199254740993)) t(x)", {{"x", "BIGINT"}});
    const DatasetInfo dbl = table(f, "dbl", "SELECT 9007199254740992::DOUBLE AS x", {{"x", "DOUBLE"}});
    const JoinPreview q = preview(f, {"inner", {{"x", "x"}}}, big, dbl);
    joined(f, {"inner", {{"x", "x"}}}, big, dbl);
    EXPECT_EQ(q.resultRows, static_cast<std::uint64_t>(I(f, "SELECT count(*) FROM out")));
    EXPECT_EQ(q.cardinality, JoinCardinality::ManyToOne);
}

TEST(Join, UnusualNamesAndLinkedViewsWork) {
    auto f = test::openMemoryDb();
    DatasetInfo l = table(f, "lt", "SELECT i AS \"a \"\"b\"\"\", i AS rn, i AS k0, i AS x FROM range(3) t(i)",
                          {{"a \"b\"", "BIGINT"}, {"rn", "BIGINT"}, {"k0", "BIGINT"}, {"x", "BIGINT"}});
    DatasetInfo r = table(f, "rt", "SELECT i AS rowid_, i * 2 AS X, i * 3 AS x_right FROM range(3) t(i)",
                          {{"rowid_", "BIGINT"}, {"X", "BIGINT"}, {"x_right", "BIGINT"}});
    ASSERT_TRUE(executeStatement(f.conn, "CREATE VIEW lv AS SELECT * FROM lt").isOk());
    l.relation = "lv";
    l.mode = StorageMode::Linked;
    joined(f, {"inner", {{"a \"b\"", "rowid_"}}}, l, r);
    EXPECT_EQ(S(f, "SELECT string_agg(column_name, ',' ORDER BY ordinal_position) FROM information_schema.columns WHERE table_name = 'out'"),
              "a \"b\",rn,k0,x,X_right,x_right_right");
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE X_right = 2 * x AND x_right_right = 3 * x"), 3);
}

TEST(Join, InvalidSpecsAreRefusedWithAReason) {
    auto f = test::openMemoryDb();
    DatasetInfo l, r;
    l.name = "left table";
    r.name = "right table";
    l.columns = {{"id", "BIGINT"}, {"code", "VARCHAR"}, {"day", "DATE"}, {"ts", "TIMESTAMP"}, {"tags", "VARCHAR[]"}, {"s", "STRUCT(a INTEGER)"}};
    r.columns = {{"id", "VARCHAR"}, {"num", "INTEGER"}, {"tz", "TIMESTAMP WITH TIME ZONE"}, {"tags", "VARCHAR[]"}, {"s", "STRUCT(a INTEGER)"}};
    const std::pair<JoinSpec, std::string> cases[] = {
        {{"cross", {{"id", "num"}}}, "unknown kind"},
        {{"left", {}}, "at least one pair"},
        {{"left", {{"nope", "num"}}}, "left table has no column 'nope'"},
        {{"left", {{"id", "nope"}}}, "right table has no column 'nope'"},
        {{"left", {{"id", "num"}, {"id", "id"}}}, "used twice"},
        {{"left", {{"id", "id"}}}, "'id' is a number, but 'id' is text"},
        {{"left", {{"ts", "tz"}}}, "time zone"},
        {{"left", {{"tags", "tags"}}}, "cannot be a key"},
        {{"left", {{"s", "s"}}}, "cannot be a key"},
        {{"left", {{"id", "num"}, {"a", "a"}, {"b", "b"}, {"c", "c"}, {"d", "d"}}}, "at most 4"},
    };
    for (const auto& [spec, reason] : cases) {
        const Status st = validateJoinSpec(spec, l, r);
        ASSERT_FALSE(st.isOk()) << reason;
        EXPECT_NE(st.message().find(reason), std::string::npos) << st.message();
        EXPECT_FALSE(joinSelectSql(spec, l, r).isOk());
        EXPECT_FALSE(previewJoin(f.conn, spec, l, r).isOk());
    }
    EXPECT_TRUE(joinKeyTypesMatch("BIGINT", "DECIMAL(18,3)"));
    EXPECT_TRUE(joinKeyTypesMatch("VARCHAR", "ENUM('a', 'b')"));
    EXPECT_FALSE(joinKeyTypesMatch("DATE", "TIMESTAMP"));
}

// ---- v1.2b: join by time (as-of) and the clock-change diagnostic ----

namespace {
JoinSpec asofSpec(const std::string& type, const std::string& direction, double tol, bool byMachine) {
    JoinSpec s;
    s.type = type;
    if (byMachine) s.keys = {{"m", "m"}};
    s.asof = AsOfSpec{"t", "t", direction, tol};
    return s;
}
// readings every 10 minutes on machines A and B; events at irregular times
DatasetInfo readings(test::DbFixture& f) {
    return table(f, "readings",
                 "SELECT * FROM (VALUES ('A', TIMESTAMP '2024-01-01 10:00:00', 1), ('A', TIMESTAMP '2024-01-01 10:10:00', 2), "
                 "('A', TIMESTAMP '2024-01-01 10:20:00', 3), ('B', TIMESTAMP '2024-01-01 10:05:00', 4), ('B', TIMESTAMP '2024-01-01 09:00:00', 5)) t(m, t, v)",
                 {{"m", "VARCHAR"}, {"t", "TIMESTAMP"}, {"v", "INTEGER"}});
}
DatasetInfo events(test::DbFixture& f) {
    return table(f, "events",
                 "SELECT * FROM (VALUES ('A', TIMESTAMP '2024-01-01 10:12:00', 'x'), ('A', TIMESTAMP '2024-01-01 09:00:00', 'y'), "
                 "('B', TIMESTAMP '2024-01-01 10:05:00', 'z'), ('B', TIMESTAMP '2024-01-01 10:30:00', 'w')) t(m, t, what)",
                 {{"m", "VARCHAR"}, {"t", "TIMESTAMP"}, {"what", "VARCHAR"}});
}
}  // namespace

TEST(JoinAsOf, BackwardMatchesTheLastEarlierRowOfTheSameGroup) {
    auto f = test::openMemoryDb();
    const DatasetInfo l = readings(f), r = events(f);
    joined(f, asofSpec("left", "backward", 0, true), l, r);
    // rows of the left dataset, in order, with the matched event time and text
    EXPECT_EQ(S(f, "SELECT string_agg(concat_ws(' ', m, CAST(v AS VARCHAR), coalesce(strftime(t_right, '%H:%M'), '-'), coalesce(what, '-')), ';' ORDER BY rowid) FROM out"),
              "A 1 09:00 y;A 2 09:00 y;A 3 10:12 x;B 4 10:05 z;B 5 - -");
}

TEST(JoinAsOf, ForwardToleranceAndInner) {
    auto f = test::openMemoryDb();
    const DatasetInfo l = readings(f), r = events(f);
    joined(f, asofSpec("left", "forward", 0, true), l, r);
    EXPECT_EQ(S(f, "SELECT string_agg(concat_ws(' ', v, coalesce(what, '-')), ';' ORDER BY rowid) FROM out"), "1 x;2 x;3 -;4 z;5 z");
    // within 10 minutes only
    joined(f, asofSpec("left", "backward", 600, true), l, r);
    EXPECT_EQ(S(f, "SELECT string_agg(concat_ws(' ', v, coalesce(what, '-')), ';' ORDER BY rowid) FROM out"), "1 -;2 -;3 x;4 z;5 -");
    joined(f, asofSpec("inner", "backward", 600, true), l, r);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out"), 2);
    // no group: the last event of anyone
    joined(f, asofSpec("left", "backward", 0, false), l, r);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE what IS NOT NULL"), 5);
}

TEST(JoinAsOf, PreviewAgreesWithTheJoinAndWarns) {
    auto f = test::openMemoryDb();
    const DatasetInfo l = readings(f), r = events(f);
    for (const double tol : {0.0, 300.0, 1.0}) {
        for (const char* type : {"left", "inner"}) {
            const JoinSpec s = asofSpec(type, "backward", tol, true);
            const JoinPreview p = preview(f, s, l, r);
            joined(f, s, l, r);
            EXPECT_EQ(static_cast<std::int64_t>(p.resultRows), I(f, "SELECT count(*) FROM out")) << type << " " << tol;
            EXPECT_EQ(static_cast<std::int64_t>(p.matches), I(f, "SELECT count(*) FROM out WHERE what IS NOT NULL")) << type << " " << tol;
        }
    }
    const DatasetInfo late = table(f, "late", "SELECT 'A' AS m, TIMESTAMP '2025-01-01 00:00:00' AS t, 'q' AS what", {{"m", "VARCHAR"}, {"t", "TIMESTAMP"}, {"what", "VARCHAR"}});
    const JoinPreview none = preview(f, asofSpec("left", "backward", 0, true), l, late);
    EXPECT_EQ(none.matches, 0u);
    EXPECT_TRUE(warns(none, "No row of readings")) << all(none);
    EXPECT_TRUE(warns(preview(f, asofSpec("left", "backward", 0, true), l, r), "without a match")) << "B at 09:00 has no earlier event";
}

TEST(JoinAsOf, RowsWithTheSameTimeOnTheRightUseTheEarlierOne) {
    auto f = test::openMemoryDb();
    const DatasetInfo l = table(f, "lt", "SELECT TIMESTAMP '2024-01-01 10:00:00' AS t", {{"t", "TIMESTAMP"}});
    const DatasetInfo r = table(f, "rt", "SELECT * FROM (VALUES (TIMESTAMP '2024-01-01 09:00:00', 'first'), (TIMESTAMP '2024-01-01 09:00:00', 'second')) x(t, w)",
                                {{"t", "TIMESTAMP"}, {"w", "VARCHAR"}});
    JoinSpec s;
    s.asof = AsOfSpec{"t", "t", "backward", 0};
    joined(f, s, l, r);
    EXPECT_EQ(S(f, "SELECT concat_ws(' ', strftime(t_right, '%H:%M'), w) FROM out"), "09:00 first");
    EXPECT_EQ(I(f, "SELECT count(*) FROM out"), 1);
    EXPECT_TRUE(warns(preview(f, s, l, r), "same time")) << all(preview(f, s, l, r));
}

TEST(JoinAsOf, RefusedSpecsAndStepRoundTrip) {
    DatasetInfo l, r;
    l.name = "l";
    r.name = "r";
    l.columns = {{"t", "TIMESTAMP"}, {"n", "INTEGER"}, {"d", "DATE"}};
    r.columns = {{"t", "TIMESTAMP WITH TIME ZONE"}, {"n", "INTEGER"}, {"d", "DATE"}};
    JoinSpec s;
    s.asof = AsOfSpec{"t", "t", "backward", 0};
    EXPECT_NE(validateJoinSpec(s, l, r).message().find("time zone"), std::string::npos);
    s.asof = AsOfSpec{"n", "n", "backward", 0};
    EXPECT_NE(validateJoinSpec(s, l, r).message().find("not a date or time"), std::string::npos);
    s.asof = AsOfSpec{"d", "d", "sideways", 0};
    EXPECT_NE(validateJoinSpec(s, l, r).message().find("direction"), std::string::npos);
    s.asof = AsOfSpec{"d", "d", "backward", -1};
    EXPECT_FALSE(validateJoinSpec(s, l, r).isOk());
    s.asof = AsOfSpec{"d", "d", "backward", 0};
    s.type = "full";
    EXPECT_FALSE(validateJoinSpec(s, l, r).isOk());
    s.type = "left";
    EXPECT_TRUE(validateJoinSpec(s, l, r).isOk());
}

TEST(JoinAsOf, DatesAndToleranceInDays) {
    auto f = test::openMemoryDb();
    const DatasetInfo l = table(f, "ld", "SELECT * FROM (VALUES (DATE '2024-03-10'), (DATE '2024-03-20')) x(d)", {{"d", "DATE"}});
    const DatasetInfo r = table(f, "rd", "SELECT DATE '2024-03-08' AS d, 'p' AS w", {{"d", "DATE"}, {"w", "VARCHAR"}});
    JoinSpec s;
    s.asof = AsOfSpec{"d", "d", "backward", 3 * 86400.0};
    joined(f, s, l, r);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE w = 'p'"), 1);
    EXPECT_EQ(preview(f, s, l, r).matches, 1u);
}

TEST(JoinAsOf, ClockChangeInLocalTimeIsReportedButNotInUtcLikeData) {
    auto f = test::openMemoryDb();
    // every 10 minutes across the spring change (02:00 -> 03:00 on 2024-03-31): one step of 70 minutes
    const DatasetInfo local = table(f, "loc",
                                    "SELECT t FROM (SELECT TIMESTAMP '2024-03-31 00:00:00' + INTERVAL (10 * i) MINUTE AS t FROM range(40) x(i)) WHERE "
                                    "t < TIMESTAMP '2024-03-31 02:00:00' OR t >= TIMESTAMP '2024-03-31 03:00:00'",
                                    {{"t", "TIMESTAMP"}});
    auto notes = diagnoseTimeColumn(f.conn, local, "t");
    ASSERT_TRUE(notes.isOk()) << notes.status().toString();
    ASSERT_EQ(notes->size(), 1u);
    EXPECT_NE((*notes)[0].find("summer time"), std::string::npos);
    const DatasetInfo plain = table(f, "plain", "SELECT TIMESTAMP '2024-03-31 00:00:00' + INTERVAL (10 * i) MINUTE AS t FROM range(40) x(i)", {{"t", "TIMESTAMP"}});
    EXPECT_TRUE(diagnoseTimeColumn(f.conn, plain, "t")->empty());
}
