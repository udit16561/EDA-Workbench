// v1.1 C2 dataset compare / drift (src/analytics/Drift): KS, chi-square, PSI, Cohen's d, medians and
// missing shares against SciPy/numpy (tests/fixtures/drift_scipy.json, from
// scripts/make_drift_fixtures.py), run through DuckDB as the app does; plus the column matching
// (only in one dataset, changed type, dates), the sort order, the histograms and the large-n warning.
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <tuple>

#include "analytics/Drift.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::analytics::drift;

namespace {

void loadColumn(test::DbFixture& db, const std::string& table, const QJsonArray& values, bool text) {
    ASSERT_TRUE(executeStatement(db.conn, "CREATE OR REPLACE TABLE " + table + " (x " + (text ? "VARCHAR" : "DOUBLE") + ")").isOk());
    std::string ins = "INSERT INTO " + table + " VALUES ";
    for (qsizetype i = 0; i < values.size(); ++i) {
        const QJsonValue v = values[i];
        std::string cell = "NULL";
        if (v.isString()) cell = quoteLiteral(v.toString().toStdString());
        else if (v.isDouble()) {
            char b[40];
            cell = std::string(b, std::to_chars(b, b + sizeof b, v.toDouble()).ptr);
        }
        ins += (i ? ", (" : "(") + cell + ")";
    }
    ASSERT_TRUE(executeStatement(db.conn, ins).isOk());
}

void expectNear(double got, const QJsonValue& want, double rel, const char* what) {
    if (!want.isDouble()) return;
    const double w = want.toDouble();
    EXPECT_NEAR(got, w, rel * std::max(std::abs(w), 1e-9) + 1e-14) << what;
}

std::vector<ColumnInfo> cols(std::initializer_list<std::pair<const char*, const char*>> l) {
    std::vector<ColumnInfo> v;
    for (auto [n, t] : l) v.push_back({n, t});
    return v;
}

}  // namespace

TEST(Drift, MatchesScipyReference) {
    QFile f(QStringLiteral(EDA_DRIFT_FIXTURE));
    ASSERT_TRUE(f.open(QIODevice::ReadOnly)) << EDA_DRIFT_FIXTURE;
    const QJsonArray cases = QJsonDocument::fromJson(f.readAll()).object().value("cases").toArray();
    ASSERT_GE(cases.size(), 5);
    auto db = test::openMemoryDb();
    for (const auto& cv : cases) {
        const QJsonObject c = cv.toObject();
        SCOPED_TRACE(c.value("name").toString().toStdString());
        const bool text = c.value("kind").toString() == "category";
        loadColumn(db, "a", c.value("a").toArray(), text);
        loadColumn(db, "b", c.value("b").toArray(), text);
        const auto type = text ? "VARCHAR" : "DOUBLE";
        auto r = compare(db.conn, "a", cols({{"x", type}}), "b", cols({{"x", type}}));
        ASSERT_TRUE(r.isOk()) << r.status().toString();
        ASSERT_EQ(r->columns.size(), 1u);
        const ColumnDrift& d = r->columns[0];
        const QJsonObject e = c.value("expect").toObject();
        EXPECT_EQ(d.kind, text ? "category" : "numeric");
        EXPECT_EQ(d.test, text ? "chi2_independence" : "ks_2samp");
        expectNear(d.statistic, e.value("statistic"), 1e-9, "statistic");
        expectNear(d.p, e.value("p"), 1e-6, "p");
        expectNear(d.df, e.value("df"), 1e-12, "df");
        expectNear(d.psi, e.value("psi"), 1e-9, "psi");
        expectNear(d.effect, e.value("effect"), 1e-9, "effect");
        expectNear(d.medianA, e.value("median_a"), 1e-12, "median_a");
        expectNear(d.medianB, e.value("median_b"), 1e-12, "median_b");
        expectNear(d.meanA, e.value("mean_a"), 1e-12, "mean_a");
        expectNear(d.meanB, e.value("mean_b"), 1e-12, "mean_b");
        expectNear(d.missingA, e.value("missing_a"), 1e-12, "missing_a");
        expectNear(d.missingB, e.value("missing_b"), 1e-12, "missing_b");
        EXPECT_EQ(d.psiLevel, psiLevel(d.psi));
        EXPECT_FALSE(d.effectSize.empty());
        // The small charts: shares of each dataset add up to 1.
        ASSERT_FALSE(d.histogram.empty());
        double sa = 0, sb = 0;
        for (const auto& s : d.histogram) sa += s.a, sb += s.b;
        EXPECT_NEAR(sa, 1, 1e-12);
        EXPECT_NEAR(sb, 1, 1e-12);
        if (!text) EXPECT_EQ(d.histogram.size(), std::size_t(kHistBins));
    }
}

TEST(Drift, PsiDefinition) {
    EXPECT_DOUBLE_EQ(psi({0.5, 0.5}, {0.5, 0.5}), 0);
    EXPECT_NEAR(psi({0.5, 0.5}, {0.25, 0.75}), 0.25 * std::log(0.5) * -1 + 0.25 * std::log(1.5), 1e-15);
    // An empty bin counts as 1e-4, so the index stays finite.
    EXPECT_TRUE(std::isfinite(psi({1, 0}, {0, 1})));
    EXPECT_EQ(psiLevel(0.05), "stable");
    EXPECT_EQ(psiLevel(0.1), "moderate");
    EXPECT_EQ(psiLevel(0.25), "large");
    EXPECT_EQ(psiLevel(std::nan("")), "");
}

TEST(Drift, MatchesColumnsByNameAndSortsByDrift) {
    auto db = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(db.conn,
                                 "CREATE TABLE a AS SELECT i::DOUBLE AS same, i::DOUBLE AS moved, (i % 3)::INTEGER AS code, "
                                 "DATE '2026-01-01' + (i % 30)::INTEGER AS day, 'x' AS gone FROM range(1000) t(i)")
                    .isOk());
    ASSERT_TRUE(executeStatement(db.conn,
                                 "CREATE TABLE b AS SELECT i::DOUBLE AS same, (i + 600)::DOUBLE AS moved, ((i % 3)::VARCHAR) AS code, "
                                 "CASE WHEN i % 4 = 0 THEN NULL ELSE DATE '2026-02-01' END AS day, i AS added FROM range(1000) t(i)")
                    .isOk());
    auto r = compare(db.conn, "a", cols({{"same", "DOUBLE"}, {"moved", "DOUBLE"}, {"code", "INTEGER"}, {"day", "DATE"}, {"gone", "VARCHAR"}}),
                     "b", cols({{"same", "DOUBLE"}, {"moved", "DOUBLE"}, {"code", "VARCHAR"}, {"day", "DATE"}, {"added", "BIGINT"}}));
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    ASSERT_EQ(r->columns.size(), 6u);
    EXPECT_EQ(r->rowsA, 1000);
    // Structural changes first (in column order), then by PSI.
    EXPECT_EQ(r->columns[0].column, "code");
    EXPECT_EQ(r->columns[0].change, "type changed");
    EXPECT_EQ(r->columns[0].kind, "category");  // INTEGER vs VARCHAR: compared as categories
    EXPECT_NEAR(r->columns[0].psi, 0, 1e-12);
    EXPECT_EQ(r->columns[1].column, "gone");
    EXPECT_EQ(r->columns[1].change, "only in A");
    EXPECT_EQ(r->columns[2].column, "added");
    EXPECT_EQ(r->columns[2].change, "only in B");
    EXPECT_EQ(r->columns[2].reason, "only in the compared data (after)");
    EXPECT_EQ(r->columns[2].missingB, 0);
    EXPECT_EQ(r->columns[3].column, "moved");
    EXPECT_EQ(r->columns[3].psiLevel, "large");
    EXPECT_NEAR(r->columns[3].statistic, 0.6, 1e-12);
    EXPECT_LT(r->columns[3].p, 1e-10);
    EXPECT_NEAR(r->columns[3].medianB - r->columns[3].medianA, 600, 1e-9);
    EXPECT_EQ(r->columns[4].column, "same");
    EXPECT_EQ(r->columns[4].statistic, 0);
    EXPECT_EQ(r->columns[4].p, 1);
    EXPECT_EQ(r->columns[4].psiLevel, "stable");
    EXPECT_EQ(r->columns[5].column, "day");
    EXPECT_EQ(r->columns[5].kind, "other");
    EXPECT_TRUE(r->columns[5].test.empty());
    EXPECT_NEAR(r->columns[5].missingB, 0.25, 1e-12);
    // 2,000 rows: no large-n warning yet; constant column: one histogram bin.
    EXPECT_TRUE(r->warnings.empty());
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE c AS SELECT 5.0::DOUBLE AS v FROM range(3000)").isOk());
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE d AS SELECT 5.0::DOUBLE AS v FROM range(3000)").isOk());
    auto k = compare(db.conn, "c", cols({{"v", "DOUBLE"}}), "d", cols({{"v", "DOUBLE"}}));
    ASSERT_TRUE(k.isOk()) << k.status().toString();
    EXPECT_EQ(k->columns[0].histogram.size(), 1u);
    EXPECT_EQ(k->columns[0].psi, 0);
    EXPECT_TRUE(std::isnan(k->columns[0].effect));  // no variation
    EXPECT_EQ(k->warnings.size(), 1u);
}

TEST(Drift, EmptySideHasNoTest) {
    auto db = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE a AS SELECT i::DOUBLE AS v FROM range(10) t(i)").isOk());
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE b AS SELECT NULL::DOUBLE AS v FROM range(4)").isOk());
    auto r = compare(db.conn, "a", cols({{"v", "DOUBLE"}}), "b", cols({{"v", "DOUBLE"}}));
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_TRUE(r->columns[0].test.empty());
    EXPECT_EQ(r->columns[0].note, "no numeric values in B");
    EXPECT_EQ(r->columns[0].missingB, 1);
}

// Next track N2: drift of a known size. A is uniform on [0, 1) (the deciles of A are 0.1 ... 0.9); B is
// the same values moved by `shift`. For a shift of 0.1, B has no value in A's first decile and 20 % in
// its last: PSI = (1e-4 - 0.1) ln(1e-4 / 0.1) + (0.2 - 0.1) ln 2 = 0.7594, KS D = 0.1. For 0.01:
// shares 0.09 and 0.11, PSI = 0.0020.
TEST(Drift, KnownShiftGivesKnownPsiKsAndVerdict) {
    auto db = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE a AS SELECT (i + 0.5) / 20000 AS x FROM range(20000) t(i)").isOk());
    for (const auto& [shift, wantPsi, wantD, verdict] :
         {std::tuple{0.1, 0.7594, 0.1, "drift"}, std::tuple{0.01, 0.0020, 0.01, "stable"}}) {
        ASSERT_TRUE(executeStatement(db.conn, "CREATE OR REPLACE TABLE b AS SELECT x + " + std::to_string(shift) + " AS x FROM a").isOk());
        auto r = compare(db.conn, "a", cols({{"x", "DOUBLE"}}), "b", cols({{"x", "DOUBLE"}}));
        ASSERT_TRUE(r.isOk()) << r.status().toString();
        const auto& c = r->columns.at(0);
        EXPECT_NEAR(c.psi, wantPsi, 2e-3) << shift;
        EXPECT_NEAR(c.statistic, wantD, 1e-3) << shift;
        EXPECT_EQ(c.verdict, verdict) << shift;
        EXPECT_FALSE(c.reason.empty());
    }
}

TEST(Drift, MissingShareAndCategoriesDecideTheVerdict) {
    auto db = test::openMemoryDb();
    // B: 15 % missing values in v (A: none); level 'z' gone, new level 'w' in 10 % of B; 'k' changes by one rare new level.
    ASSERT_TRUE(executeStatement(db.conn,
                                 "CREATE TABLE a AS SELECT i::DOUBLE AS v, ['x', 'y', 'z'][i % 3 + 1] AS c, "
                                 "CASE WHEN i = 0 THEN 'q' ELSE 'p' END AS k FROM range(1000) t(i)")
                    .isOk());
    ASSERT_TRUE(executeStatement(db.conn,
                                 "CREATE TABLE b AS SELECT CASE WHEN i % 20 < 3 THEN NULL ELSE i::DOUBLE END AS v, "
                                 "CASE WHEN i % 10 = 0 THEN 'w' ELSE ['x', 'y'][i % 2 + 1] END AS c, "
                                 "CASE WHEN i = 0 THEN 'q' WHEN i = 1 THEN 'r' ELSE 'p' END AS k FROM range(1000) t(i)")
                    .isOk());
    auto r = compare(db.conn, "a", cols({{"v", "DOUBLE"}, {"c", "VARCHAR"}, {"k", "VARCHAR"}}), "b",
                     cols({{"v", "DOUBLE"}, {"c", "VARCHAR"}, {"k", "VARCHAR"}}));
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    std::map<std::string, ColumnDrift> by;
    for (const auto& c : r->columns) by[c.column] = c;
    EXPECT_NEAR(by["v"].missingB, 0.15, 1e-12);
    EXPECT_EQ(by["v"].verdict, "drift");
    EXPECT_NE(by["v"].reason.find("missing values 0.0% \xE2\x86\x92 15.0%"), std::string::npos) << by["v"].reason;
    EXPECT_EQ(by["c"].newLevels, std::vector<std::string>{"w"});
    EXPECT_EQ(by["c"].goneLevels, std::vector<std::string>{"z"});
    EXPECT_NEAR(by["c"].newShareB, 0.1, 1e-12);
    EXPECT_NEAR(by["c"].goneShareA, 333.0 / 1000, 1e-12);
    EXPECT_EQ(by["c"].verdict, "drift");
    EXPECT_EQ(by["k"].newLevels, std::vector<std::string>{"r"});
    EXPECT_EQ(by["k"].verdict, "moderate");  // one new level in 0.1 % of B
    EXPECT_NE(by["k"].reason.find("1 new, 0 missing category"), std::string::npos) << by["k"].reason;
    // More than 100 different values (free text, identifiers): no list.
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE ta AS SELECT 'a' || i AS t FROM range(300) t(i)").isOk());
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE tb AS SELECT 'b' || i AS t FROM range(300) t(i)").isOk());
    auto t = compare(db.conn, "ta", cols({{"t", "VARCHAR"}}), "tb", cols({{"t", "VARCHAR"}}));
    ASSERT_TRUE(t.isOk());
    EXPECT_TRUE(t->columns[0].newLevels.empty());
    EXPECT_NE(t->columns[0].note.find("not listed"), std::string::npos);
}

TEST(Drift, SlicesOfOneDatasetByTimeOrValue) {
    auto db = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(db.conn,
                                 "CREATE TABLE s AS SELECT TIMESTAMP '2024-01-01' + INTERVAL (i) HOUR AS ts, "
                                 "CASE WHEN i < 48 THEN 1.0 ELSE 3.0 END + (i % 4) * 0.1 AS v, ['m1', 'm2'][i % 2 + 1] AS m FROM range(96) t(i)")
                    .isOk());
    const auto [a, b] = sliceRelations("s", timeSlice("ts", "2024-01-03 00:00:00"), timeSlice("ts", "2024-01-03 00:00:00"));
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + a), 48);
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + b), 48);
    auto r = compare(db.conn, a, cols({{"v", "DOUBLE"}}), b, cols({{"v", "DOUBLE"}}));
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_NEAR(r->columns[0].meanB - r->columns[0].meanA, 2.0, 1e-9);
    EXPECT_EQ(r->columns[0].verdict, "drift");
    const auto [ma, mb] = sliceRelations("s", valueSlice("m", "m1"), valueSlice("m", "m2"));
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + ma), 48);
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + mb + " WHERE m = 'm2'"), 48);
    // A value with a quote cannot break out of the literal.
    const auto [qa, qb] = sliceRelations("s", valueSlice("m", "x' OR '1'='1"), valueSlice("m", "m2"));
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + qa), 0);
}

TEST(Drift, AdversarialInputsSampleAndSummary) {
    auto db = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE a AS SELECT i AS id, (i % 7)::DOUBLE AS x, ['u', 'v'][i % 2 + 1] AS c, "
                                          "i::DOUBLE / 3 AS cont, i % 2 = 0 AS slice FROM range(30000) t(i)")
                    .isOk());
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE b AS SELECT * FROM a").isOk());
    const auto cs = cols({{"id", "BIGINT"}, {"x", "DOUBLE"}, {"c", "VARCHAR"}, {"cont", "DOUBLE"}, {"slice", "BOOLEAN"}});
    auto r = compare(db.conn, "a", cs, "b", cs);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    auto in = adversarialInputs(db.conn, "a", *r, "slice");
    ASSERT_TRUE(in.isOk()) << in.status().toString();
    std::vector<std::string> names;
    for (const auto& i : *in) names.push_back(i.column + (i.number ? ":n" : ":c"));
    std::sort(names.begin(), names.end());
    // id: an identifier; slice: the slice column; cont: unique, but a measurement, so it stays.
    EXPECT_EQ(names, (std::vector<std::string>{"c:c", "cont:n", "x:n"}));
    test::TempDir tmp("adv");
    ASSERT_TRUE(executeStatement(db.conn, adversarialCopySql("a", "b", *in, tmp / "adv.parquet")).isOk());
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + sqlPath(tmp / "adv.parquet")), 2 * std::int64_t(kAdversarialRowsPerSide));
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + sqlPath(tmp / "adv.parquet") + " WHERE y = 'b'"),
              std::int64_t(kAdversarialRowsPerSide));
    // The summary: the best model's mean AUC, the inputs by their AUC alone.
    eda::analytics::ModelComparison c;
    c.rows = 50000;
    c.folds.resize(2);
    c.models = {{"baseline", {0.5, 0.5}, {0.5, 0.5}, {0.5, 0.5}},
                {"linear", {0.6, 0.6}, {0.6, 0.6}, {0.70, 0.72}},
                {"random_forest", {0.7, 0.7}, {0.7, 0.7}, {0.80, 0.84}},
                {"gradient_boosting", {0.7, 0.7}, {0.7, 0.7}, {0.81, 0.82}}};
    c.aloneAuc = {{"x", 0.52}, {"c", 0.79}, {"cont", 0.61}};
    auto s = summariseAdversarial(c);
    ASSERT_TRUE(s.isOk()) << s.status().toString();
    EXPECT_NEAR(s->auc, 0.82, 1e-12);
    EXPECT_EQ(s->model, "random_forest");
    EXPECT_EQ(s->verdict, "clearly");
    ASSERT_EQ(s->separating.size(), 3u);
    EXPECT_EQ(s->separating[0].first, "c");
    EXPECT_EQ(adversarialVerdict(0.55), "cannot tell apart");
    EXPECT_EQ(adversarialVerdict(0.95), "almost perfectly");
    c.models[1].testAuc.clear();  // a worker of an older AI pack
    EXPECT_EQ(summariseAdversarial(c).status().code(), ErrorCode::NotFound);
}
