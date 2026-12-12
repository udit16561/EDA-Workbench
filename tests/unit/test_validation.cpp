// v1.1 C4 validation rules (src/analytics/Validation): the native check finds every kind of failure
// with the right row counts, Suggest proposes only what the data and the hints support, rule errors
// are refused, and the exported pandera schema + check.py give the same failures on the same data
// (run in the worker venv, with pandera).
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

#include <filesystem>
#include <fstream>
#include <limits>

#include "analytics/Validation.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::analytics::validation;
namespace fs = std::filesystem;

namespace {

// 8 rows: id has a gap and a repeat; score a NULL, a NaN and two values outside 0..100; grade a
// value that is not allowed (twice) and a gap; n is a whole number; ok has no gaps.
const char* kData =
    "SELECT * FROM (VALUES (1::BIGINT, 10.0::DOUBLE, 'A', 1::INTEGER, true), (2, NULL, 'B', 2, false), (3, 'NaN'::DOUBLE, 'C', 3, true),"
    " (3, 150.0, 'Z', 4, true), (4, -1.0, NULL, 5, false), (5, 50.0, 'A', 6, true), (6, 100.0, 'B', 7, true), (NULL, 0.0, 'Z', 8, true))"
    " AS t(id, score, grade, n, ok)";

RuleSet failingRules() {
    RuleSet r;
    r.dataset = "scores";
    ColumnRule id{"id", "BIGINT", true, {}, {}, true, {}};
    ColumnRule score{"score", "DOUBLE", true, 0.0, 100.0, false, {}};
    ColumnRule grade{"grade", "VARCHAR", false, {}, {}, false, {"A", "B", "C"}};
    ColumnRule n{"n", "VARCHAR", true, {}, {}, false, {}};  // wrong type
    ColumnRule ok{"ok", "BOOLEAN", true, {}, {}, false, {}};
    ColumnRule gone{"gone", "INTEGER", false, {}, {}, false, {}};
    r.columns = {id, score, grade, n, ok, gone};
    return r;
}

struct Expected {
    const char* column;
    const char* check;
    std::uint64_t rows;
};
const Expected kExpected[] = {{"id", "not_null", 1}, {"id", "unique", 2}, {"score", "not_null", 2}, {"score", "range", 2},
                              {"grade", "allowed", 2}, {"n", "type", 8}, {"gone", "column", 8}};

struct ValidationTest : ::testing::Test {
    test::DbFixture db = test::openMemoryDb();
    DatasetCatalog catalog;
    DatasetInfo t;
    void SetUp() override {
        auto made = catalog.createDerived(db.conn, DatasetInfo{}, "scores", kData);
        ASSERT_TRUE(made.isOk()) << made.status().toString();
        t = *made;
    }
};

}  // namespace

TEST_F(ValidationTest, CheckFindsEveryFailureWithItsRows) {
    auto r = check(db.conn, t.relation, t.columns, failingRules());
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->rows, 8u);
    EXPECT_EQ(r->rules, 6 + 6);  // 6 columns; not-null x3 (n has the wrong type), range, unique, allowed
    ASSERT_EQ(r->failures.size(), std::size(kExpected));
    for (std::size_t i = 0; i < r->failures.size(); ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(r->failures[i].column, kExpected[i].column);
        EXPECT_EQ(r->failures[i].check, kExpected[i].check);
        EXPECT_EQ(r->failures[i].rows, kExpected[i].rows);
    }
    EXPECT_EQ(r->failures[1].examples, std::vector<std::string>{"3"});
    EXPECT_EQ(r->failures[3].examples, (std::vector<std::string>{"-1.0", "150.0"}));
    EXPECT_EQ(r->failures[4].examples, std::vector<std::string>{"Z"});
    EXPECT_EQ(summaryLine(r->failures[3]), "score: 2 rows are not from 0 to 100 (e.g. -1.0, 150.0)");
    EXPECT_FALSE(r->passed());
}

TEST_F(ValidationTest, SuggestedRulesPassOnTheirOwnData) {
    SuggestHints hints;
    hints.ids = {"n", "id"};
    hints.categories = {"grade"};
    hints.limits["score"] = {-1.0, std::numeric_limits<double>::infinity()};
    hints.limits["grade"] = {0.0, 1.0};  // not a number column: ignored
    auto s = suggest(db.conn, t, hints);
    ASSERT_TRUE(s.isOk()) << s.status().toString();
    ASSERT_EQ(s->columns.size(), 5u);
    EXPECT_EQ(s->dataset, "scores");
    const auto& id = s->columns[0];
    EXPECT_FALSE(id.notNull);
    EXPECT_FALSE(id.unique);  // 3 is there twice
    const auto& score = s->columns[1];
    EXPECT_FALSE(score.notNull);  // NULL and NaN
    EXPECT_EQ(score.min, -1.0);
    EXPECT_FALSE(score.max.has_value());
    const auto& grade = s->columns[2];
    EXPECT_EQ(grade.allowed, (std::vector<std::string>{"A", "B", "C", "Z"}));
    EXPECT_FALSE(grade.min.has_value());
    EXPECT_TRUE(s->columns[3].notNull);
    EXPECT_TRUE(s->columns[3].unique);
    EXPECT_EQ(s->columns[3].type, "INTEGER");
    auto r = check(db.conn, t.relation, t.columns, *s);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_TRUE(r->passed()) << summaryLine(r->failures[0]);
}

TEST_F(ValidationTest, DecimalRuleAcceptsWholeNumbersButNotTheOtherWayRound) {
    RuleSet r;
    r.dataset = "scores";
    r.columns = {{"n", "DOUBLE"}, {"score", "BIGINT"}};
    auto c = check(db.conn, t.relation, t.columns, r);
    ASSERT_TRUE(c.isOk());
    ASSERT_EQ(c->failures.size(), 1u);
    EXPECT_EQ(c->failures[0].column, "score");
    EXPECT_EQ(c->failures[0].message, "expected whole number (BIGINT), found DOUBLE");
}

TEST(Validation, RuleErrorsAreRefused) {
    const auto bad = [](RuleSet r) { return !validateRules(r).isOk(); };
    RuleSet ok{"d", {{"x", "DOUBLE", true, 0.0, 1.0, true, {}}, {"s", "VARCHAR", false, {}, {}, false, {"a"}}}};
    EXPECT_TRUE(validateRules(ok).isOk());
    EXPECT_TRUE(bad({"", ok.columns}));
    EXPECT_TRUE(bad({"d", {{"x", "DOUBLE"}, {"x", "DOUBLE"}}}));
    EXPECT_TRUE(bad({"d", {{"", "DOUBLE"}}}));
    EXPECT_TRUE(bad({"d", {{"x", "DOUBLE", false, 2.0, 1.0}}}));
    EXPECT_TRUE(bad({"d", {{"x", "DOUBLE", false, std::numeric_limits<double>::infinity()}}}));
    EXPECT_TRUE(bad({"d", {{"s", "VARCHAR", false, 0.0}}}));
    EXPECT_TRUE(bad({"d", {{"x", "DOUBLE", false, {}, {}, false, {"a"}}}}));
}

TEST(Validation, KindsOfDuckDbTypes) {
    EXPECT_EQ(kindOf("UBIGINT"), Kind::Integer);
    EXPECT_EQ(kindOf("DECIMAL(18,3)"), Kind::Decimal);
    EXPECT_EQ(kindOf("VARCHAR"), Kind::Text);
    EXPECT_EQ(kindOf("TIMESTAMP_NS"), Kind::Timestamp);
    EXPECT_EQ(kindOf("TIMESTAMP WITH TIME ZONE"), Kind::Other);
    EXPECT_EQ(kindOf("INTEGER[]"), Kind::Other);
}

namespace {
struct Ran {
    int code = -1;
    std::string output;
};
Ran python(const QStringList& args, const fs::path& dir) {
    QProcess p;
    p.setProgram(QString::fromStdString(test::setting("EDA_PYTHON", EDA_TEST_PYTHON_DEFAULT)));
    p.setArguments(QStringList{"-I"} + args);
    p.setWorkingDirectory(QString::fromStdU16String(dir.u16string()));
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start();
    if (!p.waitForFinished(300000)) return {};
    return {p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1, p.readAll().toStdString()};
}
QString q(const fs::path& p) { return QString::fromStdU16String(p.u16string()); }
void write(const fs::path& p, const std::string& text) {
    std::ofstream(p, std::ios::binary) << text;
}
}  // namespace

// The same rules, exported as pandera code, give the same failures on the same data (Parquet and CSV).
TEST_F(ValidationTest, PanderaSchemaGivesTheSameFailures) {
    if (test::setting("EDA_PYTHON", EDA_TEST_PYTHON_DEFAULT).empty() ||
        python({"-c", "import pandera.pandas, pandas, pyarrow"}, fs::current_path()).code != 0)
        GTEST_SKIP() << "no Python with pandera, pandas and pyarrow (python_worker venv)";
    test::TempDir tmp("validation");
    RuleSet rules = failingRules();
    rules.dataset = "scores \"quoted\"\nline";  // names are escaped
    write(tmp / kSchemaFile, panderaSchema(rules, "test"));
    write(tmp / kCheckFile, checkScript(rules));
    ASSERT_TRUE(executeStatement(db.conn, "COPY (SELECT * FROM " + t.relation + ") TO " + sqlPath(tmp / "d.parquet") + " (FORMAT parquet)").isOk());
    auto native = check(db.conn, t.relation, t.columns, failingRules());
    ASSERT_TRUE(native.isOk());

    const Ran ran = python({q(tmp / kCheckFile), q(tmp / "d.parquet"), "--json", q(tmp / "r.json")}, tmp.path());
    EXPECT_EQ(ran.code, 1) << ran.output;
    QFile f(q(tmp / "r.json"));
    ASSERT_TRUE(f.open(QIODevice::ReadOnly)) << ran.output;
    const QJsonObject r = QJsonDocument::fromJson(f.readAll()).object();
    EXPECT_FALSE(r.value("passed").toBool());
    EXPECT_EQ(r.value("rows").toInt(), 8);
    const QJsonArray py = r.value("failures").toArray();
    ASSERT_EQ(std::size_t(py.size()), native->failures.size()) << ran.output;
    for (std::size_t i = 0; i < native->failures.size(); ++i) {
        SCOPED_TRACE(ran.output);
        const QJsonObject o = py[int(i)].toObject();
        EXPECT_EQ(o.value("column").toString().toStdString(), native->failures[i].column);
        EXPECT_EQ(o.value("check").toString().toStdString(), native->failures[i].check);
        EXPECT_EQ(std::uint64_t(o.value("rows").toInt()), native->failures[i].rows);
    }

    // rules that pass: exit 0, also on a CSV of the same data
    RuleSet passing{"scores", {{"id", "BIGINT", false, 1.0, 6.0}, {"score", "DOUBLE"}, {"grade", "VARCHAR", false, {}, {}, false, {"A", "B", "C", "Z"}},
                               {"n", "INTEGER", true, {}, {}, true}, {"ok", "BOOLEAN", true}}};
    auto nativePass = check(db.conn, t.relation, t.columns, passing);
    ASSERT_TRUE(nativePass.isOk());
    EXPECT_TRUE(nativePass->passed());
    write(tmp / kSchemaFile, panderaSchema(passing, "test"));
    ASSERT_TRUE(executeStatement(db.conn, "COPY (SELECT * FROM " + t.relation + ") TO " + sqlPath(tmp / "d.csv") + " (HEADER)").isOk());
    const Ran pq = python({q(tmp / kCheckFile), q(tmp / "d.parquet")}, tmp.path());
    EXPECT_EQ(pq.code, 0) << pq.output;
    const Ran csv = python({q(tmp / kCheckFile), q(tmp / "d.csv")}, tmp.path());
    EXPECT_EQ(csv.code, 0) << csv.output;
    EXPECT_EQ(python({q(tmp / kCheckFile), q(tmp / "missing.parquet")}, tmp.path()).code, 2);
}
