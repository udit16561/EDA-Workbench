// v1.0 Statistics engine (src/analytics/StatEngine, StatMath): every test against SciPy reference
// results (tests/fixtures/stats_scipy.json, from scripts/make_stats_fixtures.py), run through
// DuckDB exactly as the app does; plus the studentized range, the SCADA safeguards (large n,
// lag-1 autocorrelation, hourly means per entity), the descriptive table and refusals.
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cmath>
#include <set>

#include "analytics/StatEngine.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::analytics::stats;

namespace {

QJsonArray loadCases() {
    QFile f(QStringLiteral(EDA_STATS_FIXTURE));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object().value("cases").toArray();
}

// Loads the case's columns into table t (strings -> VARCHAR, numbers -> DOUBLE).
void loadTable(test::DbFixture& db, const QJsonObject& columns) {
    std::string create = "CREATE OR REPLACE TABLE t (";
    const QStringList names = columns.keys();
    qsizetype rows = 0;
    for (const auto& n : names) {
        const QJsonArray a = columns.value(n).toArray();
        rows = a.size();
        create += (n == names.first() ? "" : ", ") + quoteIdentifier(n.toStdString()) + (a.first().isString() ? " VARCHAR" : " DOUBLE");
    }
    ASSERT_TRUE(executeStatement(db.conn, create + ")").isOk());
    for (qsizetype r0 = 0; r0 < rows; r0 += 200) {
        std::string ins = "INSERT INTO t VALUES ";
        for (qsizetype r = r0; r < std::min(rows, r0 + 200); ++r) {
            ins += r == r0 ? "(" : ", (";
            for (qsizetype c = 0; c < names.size(); ++c) {
                const QJsonValue v = columns.value(names[c]).toArray().at(r);
                char buf[40];
                std::snprintf(buf, sizeof buf, "%.17g", v.toDouble());
                ins += (c ? ", " : "") + (v.isString() ? quoteLiteral(v.toString().toStdString()) : std::string(buf));
            }
            ins += ")";
        }
        ASSERT_TRUE(executeStatement(db.conn, ins).isOk());
    }
}

TestSpec specFrom(const QJsonObject& o) {
    TestSpec s;
    s.relation = "t";
    s.test = o.value("test").toString().toStdString();
    s.value = o.value("value").toString().toStdString();
    s.value2 = o.value("value2").toString().toStdString();
    s.group = o.value("group").toString().toStdString();
    s.outcome = o.value("outcome").toString().toStdString();
    s.success = o.value("success").toString().toStdString();
    for (const auto& l : o.value("levels").toArray()) s.levels.push_back(l.toString().toStdString());
    if (o.contains("p0")) s.p0 = o.value("p0").toDouble();
    if (o.contains("mu0")) s.mu0 = o.value("mu0").toDouble();
    if (o.contains("sigma")) s.sigma = o.value("sigma").toDouble();
    return s;
}

void expectNear(double got, const QJsonValue& want, double rel, const std::string& what) {
    if (!want.isDouble()) return;
    const double w = want.toDouble();
    EXPECT_NEAR(got, w, rel * std::max(std::abs(w), 1e-9) + 1e-14) << what;
}

}  // namespace

TEST(Stats, MatchesScipyReferenceForEveryTest) {
    const QJsonArray cases = loadCases();
    ASSERT_GE(cases.size(), 19) << "fixture missing: " << EDA_STATS_FIXTURE;
    auto db = test::openMemoryDb();
    std::set<std::string> covered;
    for (const auto& cv : cases) {
        const QJsonObject c = cv.toObject();
        const std::string name = c.value("name").toString().toStdString();
        SCOPED_TRACE(name);
        loadTable(db, c.value("columns").toObject());
        const TestSpec spec = specFrom(c.value("spec").toObject());
        auto r = runTest(db.conn, spec);
        ASSERT_TRUE(r.isOk()) << r.status().toString();
        covered.insert(spec.test);
        const QJsonObject e = c.value("expect").toObject();
        expectNear(r->statistic, e.value("statistic"), 1e-7, "statistic");
        expectNear(r->df, e.value("df"), 1e-7, "df");
        expectNear(r->df2, e.value("df2"), 1e-7, "df2");
        expectNear(r->p, e.value("p"), 1e-6, "p");
        expectNear(r->ciLow, e.value("ci_low"), 1e-7, "ci_low");
        expectNear(r->ciHigh, e.value("ci_high"), 1e-7, "ci_high");
        expectNear(r->effect, e.value("effect"), 1e-7, "effect");
        const QJsonArray pairs = e.value("pairs").toArray();
        ASSERT_EQ(r->pairs.size(), std::size_t(pairs.size()));
        for (qsizetype i = 0; i < pairs.size(); ++i) {
            const QJsonObject p = pairs[i].toObject();
            EXPECT_EQ(r->pairs[i].a, p.value("a").toString().toStdString());
            EXPECT_EQ(r->pairs[i].b, p.value("b").toString().toStdString());
            expectNear(r->pairs[i].diff, p.value("diff"), 1e-9, "pair diff");
            expectNear(r->pairs[i].p, p.value("p"), 1e-5, "pair p");
            expectNear(r->pairs[i].ciLow, p.value("ci_low"), 1e-6, "pair ci_low");
            expectNear(r->pairs[i].ciHigh, p.value("ci_high"), 1e-6, "pair ci_high");
        }
        EXPECT_FALSE(r->sentence.empty());
        if (spec.test == "normality") {
            ASSERT_FALSE(r->qqSample.empty());
            EXPECT_EQ(r->qqSample.size(), r->qqTheoretical.size());
            EXPECT_LT(r->qqTheoretical.front(), 0);
            EXPECT_LE(r->qqSample.front(), r->qqSample.back());
        }
    }
    EXPECT_EQ(covered.size(), testIds().size()) << "a test id has no SciPy fixture";
}

TEST(Stats, StudentizedRangeKnownValues) {
    // k = 2, df = infinite: Q = |Z1 - Z2| so P(Q > q) = 2 Φ(-q / √2)
    for (double q : {0.5, 1.0, 2.0, 4.0, 7.0})
        EXPECT_NEAR(tukeySf(q, 2, 1e9), std::erfc(q / 2), 1e-9 * std::erfc(q / 2)) << q;
    // Published table (Harter 1960): q(0.95; k = 3, df = 10) = 3.877, q(0.95; k = 5, df = 20) = 4.232
    EXPECT_NEAR(tukeyQuantile(0.95, 3, 10), 3.877, 1e-3);
    EXPECT_NEAR(tukeyQuantile(0.95, 5, 20), 4.232, 1e-3);
}

// Test week T2: tukeySf uses fewer panels for large df. Reference: the same integral over s with a fine
// trapezoid rule (2,000 points), the inner range distribution being tukeySf at infinite df.
TEST(Stats, StudentizedRangeFewerPanelsKeepThePrecision) {
    for (double df : {50.0, 499.0, 500.0, 2000.0, 9999.0, 1e4, 2e5, 9e5})
        for (double k : {3.0, 50.0})
            for (double q : {1.0, 3.0, 4.5, 6.0, 8.0}) {
                const double logc = 0.5 * df * std::log(df) - std::lgamma(0.5 * df) - (0.5 * df - 1) * std::log(2.0);
                const double mode = std::sqrt((df - 1) / df), sd = 1 / std::sqrt(2 * df);
                const double a = std::max(0.0, mode - 12 * sd), b = mode + 16 * sd;
                const int n = 2000;
                double ref = 0;
                for (int i = 0; i <= n; ++i) {
                    const double s = a + (b - a) * i / n;
                    const double f = s <= 0 ? 0 : std::exp(logc + (df - 1) * std::log(s) - 0.5 * df * s * s) * tukeySf(q * s, k, 1e9);
                    ref += (i == 0 || i == n ? 0.5 : 1.0) * f;
                }
                ref *= (b - a) / n;
                EXPECT_NEAR(tukeySf(q, k, df), ref, 1e-9 + 1e-6 * ref) << "q " << q << " k " << k << " df " << df;
            }
}

TEST(Stats, RefusesAmbiguousOrInvalidSpecs) {
    auto db = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE t AS SELECT (i % 3)::VARCHAR AS g, i::DOUBLE AS x FROM range(30) r(i)").isOk());
    TestSpec s{.test = "welch_t", .relation = "t", .value = "x", .group = "g"};
    auto r = runTest(db.conn, s);
    ASSERT_FALSE(r.isOk());
    EXPECT_NE(r.status().message().find("choose the two"), std::string::npos) << r.status().message();
    s.test = "z_mean";  // no sigma
    EXPECT_FALSE(runTest(db.conn, s).isOk());
    s.test = "nope";
    EXPECT_FALSE(runTest(db.conn, s).isOk());
    s.test = "anova";
    s.means = "hour";  // no time column
    EXPECT_FALSE(runTest(db.conn, s).isOk());
}

TEST(Stats, ScadaSafeguards) {
    auto db = test::openMemoryDb();
    // 2 turbines x 6,000 ten-minute rows (1,000 hours each) of a slow random walk: strongly
    // autocorrelated, and large n.
    ASSERT_TRUE(executeStatement(db.conn, R"(
        CREATE TABLE s AS
        SELECT 'T' || e AS turbine, TIMESTAMP '2021-01-01' + INTERVAL (i * 10) MINUTE AS ts,
               sum(((hash(e * 100000 + i) % 1000) / 1000.0) - 0.5) OVER (PARTITION BY e ORDER BY i) AS power
        FROM range(2) a(e), range(6000) b(i))").isOk());
    TestSpec s{.test = "welch_t", .relation = "s", .value = "power", .group = "turbine",
               .timeColumn = "ts", .entityColumn = "turbine"};
    auto r = runTest(db.conn, s);
    ASSERT_TRUE(r.isOk()) << r.status().toString();
    EXPECT_EQ(r->dataNote, "rows");
    bool large = false, indep = true;
    for (const auto& c : r->checks) {
        if (c.label == "Large sample") large = !c.ok;
        if (c.label == "Independent rows") indep = c.ok;
    }
    EXPECT_TRUE(large);
    EXPECT_FALSE(indep) << "random walk must trigger the lag-1 warning";
    auto ac = lag1Autocorrelation(db.conn, "s", "power", "ts", "turbine");
    ASSERT_TRUE(ac.isOk());
    EXPECT_GT(*ac, 0.9);
    auto next = nextSteps(s, *r);
    ASSERT_FALSE(next.empty());
    EXPECT_EQ(next[0].test, "welch_t") << "first suggestion: the same test";
    EXPECT_EQ(next[0].means, "hour") << "... on hourly means";
    EXPECT_NE(next[0].reason.find("per turbine"), std::string::npos);

    s.means = "hour";
    auto h = runTest(db.conn, s);
    ASSERT_TRUE(h.isOk()) << h.status().toString();
    EXPECT_EQ(h->dataNote, "hourly means per turbine");
    EXPECT_DOUBLE_EQ(h->n, 2000);  // 1,000 turbine-hours each
    for (const auto& c : h->checks) EXPECT_NE(c.label, "Independent rows");  // not re-checked on means
    for (const auto& n : nextSteps(s, *h)) EXPECT_NE(n.means, "hour") << "already on hourly means";
}

TEST(Stats, NextStepsFollowTheResult) {
    TestSpec spec{.test = "anova", .relation = "s", .value = "power", .group = "turbine"};
    TestResult r;
    r.test = "anova";
    r.p = 0.001;
    r.groups = {{"A", 10, 1, 1}, {"B", 10, 2, 1}, {"C", 10, 3, 1}};
    r.checks = {{"Roughly normal or n ≥ 30 per group", false, ""}, {"Similar variances", false, ""}};
    auto n = nextSteps(spec, r);
    ASSERT_EQ(n.size(), 3u);
    EXPECT_EQ(n[0].test, "tukey_hsd") << "significant ANOVA: which pairs";
    EXPECT_EQ(n[1].test, "kruskal") << "normality fails: rank test";
    EXPECT_EQ(n[2].test, "welch_anova") << "unequal variances";
    for (const auto& x : n) EXPECT_TRUE(x.means.empty());

    r.p = 0.4;
    r.checks.clear();
    EXPECT_TRUE(nextSteps(spec, r).empty()) << "nothing to follow up";

    r.test = spec.test = "welch_t";
    r.checks = {{"Roughly normal or n ≥ 30 per group", false, ""}};
    spec.means = "day";
    n = nextSteps(spec, r);
    ASSERT_EQ(n.size(), 1u);
    EXPECT_EQ(n[0].test, "mann_whitney");
    EXPECT_EQ(n[0].means, "day") << "keeps the data the result was computed on";

    r.test = "pearson";
    r.checks.clear();
    n = nextSteps(spec, r);
    ASSERT_EQ(n.size(), 1u);
    EXPECT_EQ(n[0].test, "spearman");
}

TEST(Stats, DescriptiveTablePerGroup) {
    auto db = test::openMemoryDb();
    ASSERT_TRUE(executeStatement(db.conn, "CREATE TABLE t AS SELECT * FROM (VALUES ('a', 1.0), ('a', 2.0), ('a', 3.0), ('a', 4.0), "
                                          "('b', 10.0), ('b', NULL), ('b', 'nan'::DOUBLE), ('b', 20.0)) v(g, x)").isOk());
    auto rows = describe(db.conn, "t", {"x"}, "g");
    ASSERT_TRUE(rows.isOk()) << rows.status().toString();
    ASSERT_EQ(rows->size(), 2u);
    const auto& a = (*rows)[0];
    EXPECT_EQ(a.level, "a");
    EXPECT_DOUBLE_EQ(a.n, 4);
    EXPECT_DOUBLE_EQ(a.mean, 2.5);
    EXPECT_DOUBLE_EQ(a.median, 2.5);
    EXPECT_DOUBLE_EQ(a.q1, 1.75);
    EXPECT_NEAR(a.sd, std::sqrt(5.0 / 3), 1e-12);
    const auto& b = (*rows)[1];
    EXPECT_DOUBLE_EQ(b.n, 2);
    EXPECT_DOUBLE_EQ(b.missing, 2);  // NULL and NaN
    EXPECT_DOUBLE_EQ(b.mean, 15);
    auto all = describe(db.conn, "t", {"x"});
    ASSERT_TRUE(all.isOk());
    ASSERT_EQ(all->size(), 1u);
    EXPECT_DOUBLE_EQ((*all)[0].n, 6);
}

TEST(Stats, AdvisorPicksTestsFromColumnKinds) {
    using K = ColumnKind;
    EXPECT_EQ(kindOf("DOUBLE"), K::Numeric);
    EXPECT_EQ(kindOf("BIGINT"), K::Numeric);
    EXPECT_EQ(kindOf("DECIMAL(10,2)"), K::Numeric);
    EXPECT_EQ(kindOf("VARCHAR"), K::Category);
    EXPECT_EQ(kindOf("BOOLEAN"), K::Category);
    EXPECT_EQ(kindOf("TIMESTAMP WITH TIME ZONE"), K::None);
    EXPECT_EQ(kindOf("DOUBLE[]"), K::None);
    EXPECT_EQ(advise(K::Numeric, K::Category, 2, false).front().test, "welch_t");
    EXPECT_EQ(advise(K::Numeric, K::Category, 5, false).front().test, "welch_anova");
    EXPECT_EQ(advise(K::Category, K::Numeric, 3, false).front().test, "welch_anova") << "category value + numeric other is swapped";
    EXPECT_EQ(advise(K::Numeric, K::Numeric, 0, false).front().test, "pearson");
    EXPECT_EQ(advise(K::Numeric, K::Numeric, 0, true).front().test, "paired_t");
    EXPECT_EQ(advise(K::Numeric, K::None, 0, false).front().test, "normality");
    EXPECT_EQ(advise(K::Category, K::None, 0, false).front().test, "chi2_gof");
    EXPECT_EQ(advise(K::Category, K::Category, 4, false).front().test, "chi2_independence");
    EXPECT_TRUE(advise(K::None, K::Numeric, 0, false).empty());
    // every advised test is a real test id with a title
    std::set<std::string> seen;
    for (auto v : {K::Numeric, K::Category})
        for (auto o : {K::None, K::Numeric, K::Category})
            for (int lv : {2, 4})
                for (const auto& a : advise(v, o, lv, false)) {
                    EXPECT_NE(std::find(testIds().begin(), testIds().end(), a.test), testIds().end()) << a.test;
                    EXPECT_NE(testTitle(a.test), a.test);
                    EXPECT_FALSE(a.reason.empty());
                    seen.insert(a.test);
                }
    EXPECT_EQ(seen.size(), testIds().size()) << "every test is reachable from the advisor";
}
