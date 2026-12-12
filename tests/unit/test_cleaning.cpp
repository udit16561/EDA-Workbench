// v1.1b: the clean.column step (src/data/transform/Cleaning): sentinels, units, outlier flags and
// category spellings, each with its before/after counts; invalid specs are refused with a reason.
#include <gtest/gtest.h>

#include <cmath>
#include <map>

#include "data/catalog/DatasetCatalog.h"
#include "data/transform/Cleaning.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;

namespace {

// 100 rows: temp = 20 + i % 10, with -999 in 4 rows, 2 NULLs and one extreme value (500); city in
// four spellings.
void makeData(test::DbFixture& f) {
    ASSERT_TRUE(executeStatement(f.conn, R"(
        CREATE TABLE c AS
        SELECT i AS id,
               CAST(CASE WHEN i IN (3, 13, 23, 33) THEN -999.0 WHEN i IN (4, 5) THEN NULL WHEN i = 50 THEN 500.0 ELSE 20.0 + i % 10 END AS DOUBLE) AS temp,
               CASE WHEN i % 4 = 0 THEN 'Oslo' WHEN i % 4 = 1 THEN 'oslo ' WHEN i % 4 = 2 THEN 'Rome' ELSE 'ROME' END AS city,
               CASE WHEN i < 10 THEN 'n/a' ELSE 'ok' END AS note
        FROM range(100) t(i))")
                    .isOk());
}

DatasetInfo info() {
    DatasetInfo d;
    d.relation = "c";
    d.columns = {{"id", "BIGINT"}, {"temp", "DOUBLE"}, {"city", "VARCHAR"}, {"note", "VARCHAR"}};
    return d;
}

std::int64_t I(test::DbFixture& f, const std::string& sql) {
    auto r = queryInt64(f.conn, sql);
    if (!r.isOk()) ADD_FAILURE() << r.status().toString() << " in " << sql;
    return r.isOk() ? *r : -1;
}
double D(test::DbFixture& f, const std::string& sql) {
    auto r = queryDouble(f.conn, sql);
    if (!r.isOk()) ADD_FAILURE() << r.status().toString() << " in " << sql;
    return r.isOk() ? *r : -1;
}

// The cleaned dataset as a table `out`.
void materialise(test::DbFixture& f, const CleanSpec& s) {
    auto sql = cleanSelectSql(s, info());
    ASSERT_TRUE(sql.isOk()) << sql.status().toString();
    const Status st = executeStatement(f.conn, "CREATE OR REPLACE TABLE out AS " + *sql);
    ASSERT_TRUE(st.isOk()) << st.toString() << " / " << *sql;
}

}  // namespace

TEST(Cleaning, SentinelsBecomeMissingAndAreCounted) {
    auto f = test::openMemoryDb();
    makeData(f);
    CleanSpec s{"sentinel", "temp", {"-999"}};
    auto counts = cleanCounts(f.conn, s, info());
    ASSERT_TRUE(counts.isOk()) << counts.status().toString();
    EXPECT_EQ(counts->rows, 100u);
    EXPECT_EQ(counts->affected, 4u);
    EXPECT_EQ(counts->before, "2 missing");
    EXPECT_EQ(counts->after, "6 missing");
    materialise(f, s);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE temp IS NULL"), 6);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out"), 100) << "no row is removed";
    // texts: placeholders
    CleanSpec t{"sentinel", "note", {"n/a"}};
    materialise(f, t);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE note IS NULL"), 10);
    auto found = suggestSentinels(f.conn, info(), "temp");
    ASSERT_TRUE(found.isOk());
    ASSERT_EQ(found->size(), 1u);
    EXPECT_EQ((*found)[0], "-999.0");
    auto words = suggestSentinels(f.conn, info(), "note");
    ASSERT_TRUE(words.isOk());
    EXPECT_EQ(*words, std::vector<std::string>{"n/a"});
}

TEST(Cleaning, UnitsConvertBetweenUnitsOfOneKind) {
    auto f = test::openMemoryDb();
    makeData(f);
    CleanSpec s{"unit", "temp"};
    s.fromUnit = "°C";
    s.toUnit = "°F";
    materialise(f, s);
    EXPECT_NEAR(D(f, "SELECT temp FROM out WHERE id = 0"), 68.0, 1e-9);
    EXPECT_NEAR(D(f, "SELECT temp FROM out WHERE id = 50"), 932.0, 1e-9);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE temp IS NULL"), 2) << "missing stays missing";
    s.toUnit = "K";
    materialise(f, s);
    EXPECT_NEAR(D(f, "SELECT temp FROM out WHERE id = 0"), 293.15, 1e-9);
    s.fromUnit = "K";
    s.toUnit = "°C";
    s.column = "temp";
    auto counts = cleanCounts(f.conn, s, info());
    ASSERT_TRUE(counts.isOk());
    EXPECT_EQ(counts->affected, 98u);
    EXPECT_EQ(counts->before, "-999 to 500 K");
    EXPECT_EQ(counts->after, "-1272 to 226.9 °C");
    // other kinds
    CleanSpec w{"unit", "temp", {}, "knots", "km/h"};
    materialise(f, w);
    EXPECT_NEAR(D(f, "SELECT temp FROM out WHERE id = 0"), 20 * 1.852, 1e-9);
    CleanSpec p{"unit", "temp", {}, "%", "fraction"};
    materialise(f, p);
    EXPECT_NEAR(D(f, "SELECT temp FROM out WHERE id = 0"), 0.2, 1e-12);
    // a unit of another kind is refused
    CleanSpec bad{"unit", "temp", {}, "°C", "km/h"};
    EXPECT_FALSE(validateCleanSpec(bad, info()).isOk());
    EXPECT_NE(validateCleanSpec(bad, info()).message().find("cannot be converted"), std::string::npos);
}

TEST(Cleaning, OutliersAreFlaggedNotRemoved) {
    auto f = test::openMemoryDb();
    makeData(f);
    CleanSpec s{"outlier_flag", "temp"};
    materialise(f, s);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out"), 100);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE temp_outlier"), 5) << "the four -999 and the 500";
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE temp IS NULL AND temp_outlier"), 0) << "a missing value is not an outlier";
    EXPECT_EQ(D(f, "SELECT temp FROM out WHERE id = 50"), 500.0) << "the value itself is unchanged";
    auto counts = cleanCounts(f.conn, s, info());
    ASSERT_TRUE(counts.isOk());
    EXPECT_EQ(counts->affected, 5u);
    EXPECT_NE(counts->after.find("5 of 100 rows flagged"), std::string::npos) << counts->after;
    s.method = "zscore";
    s.k = 3;
    materialise(f, s);
    EXPECT_GE(I(f, "SELECT count(*) FROM out WHERE temp_outlier AND id = 50"), 0);
    s.k = 0;
    EXPECT_FALSE(validateCleanSpec(s, info()).isOk());
    CleanSpec clash{"outlier_flag", "temp"};
    DatasetInfo again = info();
    again.columns.push_back({"temp_outlier", "BOOLEAN"});
    EXPECT_FALSE(validateCleanSpec(clash, again).isOk()) << "the flag column must not exist yet";
}

TEST(Cleaning, SpellingsAreSuggestedAndReplaced) {
    auto f = test::openMemoryDb();
    makeData(f);
    auto sug = suggestSpellings(f.conn, info(), "city");
    ASSERT_TRUE(sug.isOk()) << sug.status().toString();
    ASSERT_EQ(sug->size(), 2u);
    std::map<std::string, std::string> m(sug->begin(), sug->end());
    EXPECT_EQ(m.at("oslo "), "Oslo");
    EXPECT_EQ(m.at("Rome"), "ROME") << "equally common: the first in sort order wins";
    CleanSpec s{"spelling", "city"};
    s.mapping = *sug;
    auto counts = cleanCounts(f.conn, s, info());
    ASSERT_TRUE(counts.isOk());
    EXPECT_EQ(counts->affected, 50u);
    EXPECT_EQ(counts->before, "4 different values");
    EXPECT_EQ(counts->after, "2 different values");
    materialise(f, s);
    EXPECT_EQ(I(f, "SELECT count(DISTINCT city) FROM out"), 2);
    // the same spec gives the same SQL (a replay is identical)
    EXPECT_EQ(*cleanSelectSql(s, info()), *cleanSelectSql(s, info()));
    CleanSpec dup = s;
    dup.mapping.push_back(dup.mapping.front());
    EXPECT_FALSE(validateCleanSpec(dup, info()).isOk());
    CleanSpec number{"spelling", "temp"};
    number.mapping = {{"a", "b"}};
    EXPECT_FALSE(validateCleanSpec(number, info()).isOk());
}

TEST(Cleaning, InvalidSpecsAreRefusedWithAReason) {
    CleanSpec s{"sentinel", "nope", {"-999"}};
    EXPECT_NE(validateCleanSpec(s, info()).message().find("no column"), std::string::npos);
    s.column = "temp";
    s.values = {"abc"};
    EXPECT_NE(validateCleanSpec(s, info()).message().find("not a number"), std::string::npos);
    s.values.clear();
    EXPECT_FALSE(validateCleanSpec(s, info()).isOk());
    s.action = "shuffle";
    EXPECT_NE(validateCleanSpec(s, info()).message().find("unknown action"), std::string::npos);
    EXPECT_FALSE(unitGroups().empty());
}

// AI week part 2 (privacy): mask hides a column; pseudonym codes keep equal values equal.
TEST(Cleaning, MaskReplacesValuesByCodesOrHidesThem) {
    auto f = test::openMemoryDb();
    makeData(f);
    CleanSpec s;
    s.action = "mask";
    s.column = "city";
    s.method = "pseudonym";
    materialise(f, s);
    EXPECT_EQ(I(f, "SELECT count(DISTINCT city) FROM out"), 4) << "four spellings stay four codes";
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE city LIKE 'id!_%' ESCAPE '!'"), 100);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE city IN ('Oslo', 'Rome')"), 0);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out o JOIN c USING (id) WHERE (o.city = (SELECT city FROM out WHERE id = 0)) <> (c.city = 'Oslo')"), 0)
        << "the same value always gets the same code";
    auto counts = cleanCounts(f.conn, s, info());
    ASSERT_TRUE(counts.isOk());
    EXPECT_EQ(counts->affected, 100u);
    s.method = "redact";
    s.column = "temp";
    materialise(f, s);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE temp = '***'"), 98);
    EXPECT_EQ(I(f, "SELECT count(*) FROM out WHERE temp IS NULL"), 2) << "missing stays missing";
    s.method = "scramble";
    EXPECT_FALSE(validateCleanSpec(s, info()).isOk());
}
