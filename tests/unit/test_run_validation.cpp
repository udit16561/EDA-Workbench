// v1.1 C4: validation rules in the project (validation.json) and their check after a --run
// (src/project/RunValidation): the JSON form keeps every rule, bad rules are refused, and every
// dataset with rules is checked in the file the run wrote; rules for a dataset the run did not make fail.
#include <gtest/gtest.h>

#include <QJsonArray>

#include "project/RunValidation.h"
#include "support/TestUtil.h"

namespace fs = std::filesystem;
using namespace eda;
using namespace eda::project;
using analytics::validation::RuleSet;

TEST(RunValidation, RulesSurviveTheProjectFile) {
    test::TempDir dir("rules");
    EXPECT_TRUE(readValidationRules(dir.path()).isEmpty());
    RuleSet r{"sales", {{"amount", "DOUBLE", true, 0.0, std::nullopt, true, {}}, {"region", "VARCHAR", false, {}, {}, false, {"n\"orth", "süd"}}}};
    ASSERT_TRUE(writeValidationRules(dir.path(), QJsonArray{toJson(r)}).isOk());
    const QJsonArray saved = readValidationRules(dir.path());
    ASSERT_EQ(saved.size(), 1);
    auto back = ruleSetFor(saved, "sales");
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->dataset, "sales");
    ASSERT_EQ(back->columns.size(), 2u);
    EXPECT_TRUE(back->columns[0].notNull);
    EXPECT_TRUE(back->columns[0].unique);
    EXPECT_EQ(back->columns[0].min, 0.0);
    EXPECT_FALSE(back->columns[0].max.has_value());
    EXPECT_EQ(back->columns[1].allowed, (std::vector<std::string>{"n\"orth", "süd"}));
    EXPECT_FALSE(ruleSetFor(saved, "other").has_value());

    QJsonObject bad = toJson(r);
    QJsonArray cols = bad.value("columns").toArray();
    QJsonObject c = cols[0].toObject();
    c.insert("max", -1.0);  // below the minimum
    cols[0] = c;
    bad.insert("columns", cols);
    EXPECT_FALSE(ruleSetFromJson(bad).isOk());
}

TEST(RunValidation, ChecksTheWrittenDatasetsByName) {
    test::TempDir out("run");
    auto f = test::openMemoryDb();
    ASSERT_TRUE(data::executeStatement(f.conn, "COPY (SELECT * FROM (VALUES (1, 'a'), (2, 'b'), (2, NULL)) AS t(id, s)) TO " +
                                                   data::sqlPath(out / "01-orders.parquet") + " (FORMAT parquet)")
                    .isOk());
    QJsonObject run{{"datasets", QJsonArray{QJsonObject{{"name", "orders"}, {"file", "01-orders.parquet"}}}}};

    RuleSet pass{"orders", {{"id", "INTEGER", true}, {"s", "VARCHAR", false, {}, {}, false, {"a", "b"}}}};
    auto ok = validateRun(f.db, out.path(), run, QJsonArray{toJson(pass)});
    ASSERT_TRUE(ok.isOk()) << ok.status().toString();
    EXPECT_EQ(ok->checked, 1);
    EXPECT_EQ(ok->failed, 0);
    EXPECT_TRUE(run.value("validation").toArray()[0].toObject().value("passed").toBool());

    RuleSet fail{"orders", {{"id", "INTEGER", true, {}, {}, true}, {"s", "VARCHAR", true}}};
    RuleSet absent{"customers", {}};
    auto bad = validateRun(f.db, out.path(), run, QJsonArray{toJson(fail), toJson(absent)});
    ASSERT_TRUE(bad.isOk()) << bad.status().toString();
    EXPECT_EQ(bad->checked, 1);
    EXPECT_EQ(bad->failed, 2);
    ASSERT_EQ(bad->lines.size(), 3u);
    EXPECT_EQ(bad->lines[0], "orders: id: 2 rows share their value with another row (e.g. 2)");
    EXPECT_EQ(bad->lines[1], "orders: s: 1 row has no value");
    EXPECT_EQ(bad->lines[2], "customers: the recipe makes no dataset with this name");
    const QJsonArray v = run.value("validation").toArray();
    ASSERT_EQ(v.size(), 2);
    EXPECT_FALSE(v[0].toObject().value("passed").toBool());
    EXPECT_EQ(v[0].toObject().value("failures").toArray().size(), 2);
    EXPECT_FALSE(v[1].toObject().value("passed").toBool());

    // no rules: nothing is checked and run.json is unchanged
    QJsonObject plain{{"datasets", QJsonArray{}}};
    auto none = validateRun(f.db, out.path(), plain, QJsonArray{});
    ASSERT_TRUE(none.isOk());
    EXPECT_EQ(none->checked, 0);
    EXPECT_FALSE(plain.contains("validation"));
}
