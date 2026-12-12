// v1.1 C3 train/validation/test splits (src/data/transform/Splits) and their leakage check
// (src/analytics/SplitCheck): exact shares, the same split on a replay and for another row order,
// classes kept in stratified splits, time order in chronological splits, whole groups, the spec
// errors, the exports, and every warning of the check on data made to trigger it.
#include <gtest/gtest.h>

#include <filesystem>

#include "analytics/SplitCheck.h"
#include "data/transform/Splits.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;
using eda::analytics::AuditLevel;
using eda::analytics::checkSplit;
using eda::analytics::SplitCheck;

namespace fs = std::filesystem;

namespace {

struct SplitTest : ::testing::Test {
    test::DbFixture db = test::openMemoryDb();
    DatasetCatalog catalog;

    DatasetInfo table(const std::string& select, const std::string& name = "t") {
        auto t = catalog.createDerived(db.conn, DatasetInfo{}, name, select);
        EXPECT_TRUE(t.isOk()) << t.status().toString();
        return t.isOk() ? *t : DatasetInfo{};
    }
    DatasetInfo split(const SplitSpec& spec, const DatasetInfo& base) {
        auto sql = splitSelectSql(spec, base);
        EXPECT_TRUE(sql.isOk()) << sql.status().toString();
        return sql.isOk() ? table(*sql, "split") : DatasetInfo{};
    }
    std::int64_t count(const std::string& sql) {
        auto n = queryInt64(db.conn, sql);
        EXPECT_TRUE(n.isOk()) << n.status().toString() << "\n" << sql;
        return n.isOk() ? *n : -1;
    }
    std::int64_t rows(const DatasetInfo& t, const std::string& where) { return count("SELECT count(*) FROM " + t.relation + " WHERE " + where); }
    SplitCheck check(const SplitSpec& spec, const DatasetInfo& made) {
        auto c = checkSplit(db.conn, spec, made);
        EXPECT_TRUE(c.isOk()) << c.status().toString();
        return c.isOk() ? *c : SplitCheck{};
    }
    static bool has(const SplitCheck& c, AuditLevel level, const std::string& title) {
        for (const auto& i : c.items)
            if (i.level == level && i.title.find(title) != std::string::npos) return true;
        return false;
    }
};

// 1,000 customers of 50 groups over 1,000 hours; class b is 10 %
const char* kRows =
    "SELECT i AS id, 'g' || (i % 50) AS grp, TIMESTAMP '2026-01-01' + to_hours(i) AS ts, CASE WHEN i % 10 = 0 THEN 'b' ELSE 'a' END AS y, "
    "(i * 7919) % 1000 / 10.0 AS x FROM range(1000) r(i)";

}  // namespace

TEST_F(SplitTest, RandomSharesAreExactAndTheSameOnEveryRun) {
    const DatasetInfo t = table(kRows);
    SplitSpec spec;  // random 70/15/15, seed 42
    const DatasetInfo a = split(spec, t);
    EXPECT_EQ(rows(a, "split = 'train'"), 700);
    EXPECT_EQ(rows(a, "split = 'validation'"), 150);
    EXPECT_EQ(rows(a, "split = 'test'"), 150);
    ASSERT_EQ(a.columns.size(), t.columns.size() + 1);
    EXPECT_EQ(a.columns.back().name, "split");
    EXPECT_EQ(a.columns.front().name, "id");

    // another row order gives the same split; another seed another one
    const DatasetInfo reversed = table(std::string(kRows) + " ORDER BY i DESC", "reversed");
    const DatasetInfo b = split(spec, reversed);
    EXPECT_EQ(count("SELECT count(*) FROM " + a.relation + " x JOIN " + b.relation + " y USING (id) WHERE x.split = y.split"), 1000);
    spec.seed = 7;
    const DatasetInfo c = split(spec, t);
    EXPECT_LT(count("SELECT count(*) FROM " + a.relation + " x JOIN " + c.relation + " y USING (id) WHERE x.split = y.split"), 900);
    EXPECT_EQ(rows(c, "split = 'train'"), 700);

    // 80/0/20: no validation rows
    spec.trainPercent = 80;
    spec.validationPercent = 0;
    spec.testPercent = 20;
    const DatasetInfo d = split(spec, t);
    EXPECT_EQ(rows(d, "split = 'train'"), 800);
    EXPECT_EQ(rows(d, "split = 'validation'"), 0);
    EXPECT_EQ(rows(d, "split = 'test'"), 200);
}

TEST_F(SplitTest, StratifiedKeepsTheShareOfEveryClass) {
    const DatasetInfo t = table(kRows);
    SplitSpec spec;
    spec.method = SplitMethod::Stratified;
    spec.target = "y";
    const DatasetInfo s = split(spec, t);
    EXPECT_EQ(rows(s, "y = 'b' AND split = 'train'"), 70);
    EXPECT_EQ(rows(s, "y = 'b' AND split = 'validation'"), 15);
    EXPECT_EQ(rows(s, "y = 'b' AND split = 'test'"), 15);
    EXPECT_EQ(rows(s, "y = 'a' AND split = 'train'"), 630);
    EXPECT_EQ(rows(s, "split IS NULL"), 0);
    const SplitCheck c = check(spec, s);
    ASSERT_EQ(c.classes.size(), 2u);
    EXPECT_EQ(c.classes[0].level, "a");
    EXPECT_EQ(c.classes[1].rows[0], 70);
    EXPECT_TRUE(has(c, AuditLevel::Passed, "Every class is in train"));
}

TEST_F(SplitTest, ChronologicalPutsTheNewestRowsLastAndLeavesRowsWithoutTimeOut) {
    const DatasetInfo t = table(std::string("SELECT * REPLACE (CASE WHEN id % 100 = 1 THEN NULL ELSE ts END AS ts) FROM (") + kRows + ")");
    SplitSpec spec;
    spec.method = SplitMethod::Chronological;
    spec.time = "ts";
    spec.group = "grp";
    const DatasetInfo s = split(spec, t);
    EXPECT_EQ(rows(s, "split IS NULL"), 10);
    EXPECT_EQ(rows(s, "split = 'train'"), 693);  // 70 % of 990
    EXPECT_EQ(count("SELECT count(*) FROM " + s.relation + " v WHERE split <> 'train' AND ts <= (SELECT max(ts) FROM " + s.relation +
                    " WHERE split = 'train')"),
              0);
    EXPECT_EQ(count("SELECT count(*) FROM " + s.relation + " v WHERE split = 'validation' AND ts >= (SELECT min(ts) FROM " + s.relation +
                    " WHERE split = 'test')"),
              0);
    const SplitCheck c = check(spec, s);
    EXPECT_EQ(c.unassigned, 10);
    EXPECT_EQ(c.rowsBeforeTrainEnd, 0);
    EXPECT_TRUE(has(c, AuditLevel::Passed, "Validation and test come after train"));
    EXPECT_TRUE(has(c, AuditLevel::Note, "in no split"));
    EXPECT_TRUE(has(c, AuditLevel::Note, "in train and in validation or test"));  // expected for a split by time
    EXPECT_FALSE(c.parts[0].to.empty());
}

TEST_F(SplitTest, GroupSplitNeverSharesAGroup) {
    const DatasetInfo t = table(kRows);
    SplitSpec spec;
    spec.method = SplitMethod::Group;
    spec.group = "grp";
    const DatasetInfo s = split(spec, t);
    EXPECT_EQ(count("SELECT count(*) FROM (SELECT grp FROM " + s.relation + " GROUP BY grp HAVING count(DISTINCT split) > 1)"), 0);
    EXPECT_EQ(rows(s, "split = 'train'"), 700);  // 50 groups of 20 rows: 35 groups
    const SplitCheck c = check(spec, s);
    EXPECT_EQ(c.sharedGroups, 0);
    EXPECT_EQ(c.groups, 50);
    EXPECT_TRUE(has(c, AuditLevel::Passed, "No shared groups"));

    // two groups cannot fill three splits
    const DatasetInfo few = table("SELECT i, i % 2 AS grp FROM range(10) r(i)", "few");
    const DatasetInfo f = split(spec, few);
    const SplitCheck cf = check(spec, f);
    EXPECT_TRUE(has(cf, AuditLevel::Warning, "has no rows"));
}

TEST_F(SplitTest, TheCheckFindsLeaks) {
    // every row twice with a slightly different target (the repeat check ignores the target), a
    // column that copies the target, a class only in a few rows
    const DatasetInfo t = table(std::string("SELECT grp, ts, x, x * 2 + 1 AS x_copy, CASE WHEN id = 3 THEN 'rare' ELSE y END AS y, "
                                            "x + range / 100.0 AS target FROM (") + kRows + "), range(2)");
    SplitSpec spec;
    spec.target = "target";
    spec.time = "ts";
    spec.group = "grp";
    const DatasetInfo s = split(spec, t);
    const SplitCheck c = check(spec, s);
    EXPECT_EQ(c.rows, 2000);
    EXPECT_GT(c.repeatedRows, 0);
    EXPECT_TRUE(has(c, AuditLevel::Warning, "of validation and test also in train"));
    EXPECT_EQ(c.sharedGroups, 50);
    EXPECT_TRUE(has(c, AuditLevel::Warning, "in train and in validation or test"));
    EXPECT_GT(c.rowsBeforeTrainEnd, 0);
    EXPECT_TRUE(has(c, AuditLevel::Warning, "before the end of train"));
    ASSERT_EQ(c.targetCopies.size(), 2u);
    EXPECT_EQ(c.targetCopies[1].first, "x_copy");
    EXPECT_TRUE(has(c, AuditLevel::Warning, "'x_copy' almost copies the target"));
    EXPECT_EQ(c.items.front().level, AuditLevel::Warning);  // warnings first

    // a class that train does not have
    spec.target = "y";
    SplitCheck cy;
    for (std::int64_t seed = 0; seed < 50; ++seed) {
        spec.seed = seed;
        const DatasetInfo again = split(spec, t);
        if (rows(again, "y = 'rare' AND split = 'train'") == 0) {
            cy = check(spec, again);
            break;
        }
    }
    EXPECT_TRUE(has(cy, AuditLevel::Warning, "Classes that train does not have"));
}

TEST_F(SplitTest, RefusesABadSpecWithTheReason) {
    const DatasetInfo t = table(kRows);
    auto refuses = [&](SplitSpec s, const std::string& why) {
        const Status st = validateSplitSpec(s, t);
        EXPECT_FALSE(st.isOk()) << why;
        EXPECT_NE(st.toString().find(why), std::string::npos) << st.toString();
        EXPECT_FALSE(splitSelectSql(s, t).isOk());
    };
    SplitSpec s;
    s.trainPercent = 60;
    refuses(s, "add up to 100");
    s = {};
    s.trainPercent = 0, s.validationPercent = 50, s.testPercent = 50;
    refuses(s, "train needs a share");
    s = {};
    s.trainPercent = 100, s.validationPercent = 0, s.testPercent = 0;
    refuses(s, "validation or test needs a share");
    s = {};
    s.seed = -1;
    refuses(s, "seed");
    s = {};
    s.column = "x";
    refuses(s, "already has a column 'x'");
    s = {};
    s.method = SplitMethod::Stratified;
    refuses(s, "target column");
    s = {};
    s.method = SplitMethod::Chronological;
    refuses(s, "time column");
    s.time = "x";
    refuses(s, "not a timestamp or date");
    s = {};
    s.method = SplitMethod::Group;
    refuses(s, "group column");
    s.group = "nope";
    refuses(s, "no column 'nope'");
    EXPECT_TRUE(splitMethodFrom("chronological").isOk());
    EXPECT_FALSE(splitMethodFrom("shuffle").isOk());
}

TEST_F(SplitTest, ExportsOneFilePerSplitWithoutTheSplitColumn) {
    const DatasetInfo t = table("SELECT i, CASE WHEN i = 0 THEN '=1+1' ELSE 'ok' END AS note FROM range(100) r(i)");
    SplitSpec spec;
    spec.trainPercent = 80, spec.validationPercent = 0, spec.testPercent = 20;
    const DatasetInfo s = split(spec, t);
    test::TempDir tmp("splits");
    const fs::path dir = tmp.path();
    for (const char* name : {"train", "test"}) {
        for (const char* ext : {".parquet", ".csv"}) {
            const fs::path file = dir / (std::string(name) + ext);
            ASSERT_TRUE(executeStatement(db.conn, splitCopySql("split", s, name, file)).isOk()) << file.string();
            ASSERT_TRUE(fs::exists(file));
        }
    }
    EXPECT_EQ(count("SELECT count(*) FROM read_parquet(" + sqlPath(dir / "train.parquet") + ")"), 80);
    EXPECT_EQ(count("SELECT count(*) FROM read_parquet(" + sqlPath(dir / "test.parquet") + ")"), 20);
    EXPECT_EQ(count("SELECT count(*) FROM (DESCRIBE SELECT * FROM read_parquet(" + sqlPath(dir / "test.parquet") + "))"), 2);
    const std::string csv = test::readBinary(dir / "train.csv") + test::readBinary(dir / "test.csv");
    EXPECT_EQ(csv.find("\n=1+1"), std::string::npos);  // formula-safe
    EXPECT_NE(csv.find("'=1+1"), std::string::npos);
}
