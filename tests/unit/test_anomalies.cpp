// v1.2 U2: unusual rows without labels (src/analytics/Anomalies, src/data/transform/Anomalies). Injected
// anomalies of known size are found at 1% (recall >= 0.9): far values by the robust z, broken
// correlations by the Mahalanobis distance (which the robust z cannot see); the stored step scores rows
// as the fit did, missing values get no score, the train split alone can be used, the card names the
// columns that make a row unusual, and stored numbers are checked.
#include <gtest/gtest.h>

#include <cmath>

#include "analytics/Anomalies.h"
#include "analytics/StatSql.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;
using namespace eda::analytics;

namespace {

// 10,000 rows; a and b correlated (0.9), c independent; every 100th row (1%) is injected:
//   far:    a is 8 standard deviations off (a robust z case);
//   broken: a = 2.5 and b = -2.5, each within its usual range, but against the correlation.
std::string rowsSql(const std::string& kind) {
    const std::string u = "((hash(i * 7 + %) % 999983) + 1) / 999984.0";
    auto uni = [&](int k) {
        std::string s = u;
        s.replace(s.find('%'), 1, std::to_string(k));
        return s;
    };
    const std::string n1 = "sqrt(-2 * ln(" + uni(1) + ")) * cos(2 * pi() * " + uni(2) + ")";
    const std::string n2 = "sqrt(-2 * ln(" + uni(3) + ")) * cos(2 * pi() * " + uni(4) + ")";
    const std::string n3 = "sqrt(-2 * ln(" + uni(5) + ")) * cos(2 * pi() * " + uni(6) + ")";
    const std::string injected = "i % 100 = 0";
    std::string a = n1, b = "0.9 * (" + n1 + ") + 0.4359 * (" + n2 + ")";
    if (kind == "far") a = "CASE WHEN " + injected + " THEN 8 + " + n1 + " ELSE " + n1 + " END";
    if (kind == "broken") {
        a = "CASE WHEN " + injected + " THEN 2.5 ELSE " + n1 + " END";
        b = "CASE WHEN " + injected + " THEN -2.5 ELSE " + b + " END";
    }
    return "SELECT i AS id, 10 + 2 * (" + a + ") AS a, 100 + 5 * (" + b + ") AS b, " + n3 + " AS c, " + injected +
           " AS injected, CASE WHEN i % 5 = 0 THEN 'test' ELSE 'train' END AS split FROM range(10000) t(i)";
}

struct AnomaliesTest : ::testing::Test {
    test::DbFixture db = test::openMemoryDb();
    DatasetCatalog catalog;

    DatasetInfo table(const std::string& name, const std::string& select) {
        auto t = catalog.createDerived(db.conn, DatasetInfo{}, name, select);
        EXPECT_TRUE(t.isOk()) << t.status().toString();
        return t.isOk() ? *t : DatasetInfo{};
    }
    // The scored dataset of a fit (the step's SQL).
    DatasetInfo scored(const DatasetInfo& base, const AnomalySpec& spec, const std::string& name) {
        auto sql = anomalySelectSql(spec, base);
        EXPECT_TRUE(sql.isOk()) << sql.status().toString();
        return table(name, *sql);
    }
    double recall(const DatasetInfo& s) {
        return *queryDouble(db.conn, "SELECT (count(*) FILTER (WHERE is_anomaly))::DOUBLE / count(*) FROM " + s.relation + " WHERE injected");
    }
};

}  // namespace

TEST_F(AnomaliesTest, RobustZFindsFarValuesAtOnePercent) {
    const auto base = table("far", rowsSql("far"));
    AnomalyFitOptions o;
    o.columns = {"a", "b", "c"};
    auto fit = fitAnomalies(db.conn, base, o);
    ASSERT_TRUE(fit.isOk()) << fit.status().toString();
    EXPECT_EQ(fit->usedRows, 10000u);
    EXPECT_NEAR(double(fit->flagged), 100.0, 2.0) << "1% of the fitted rows";
    EXPECT_NEAR(fit->spec.center[0], 10.0, 0.1) << "the median, not pulled by the injected rows";
    const auto s = scored(base, fit->spec, "far scored");
    EXPECT_GE(recall(s), 0.9);
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + s.relation + " WHERE is_anomaly"), std::int64_t(fit->flagged)) << "the step scores as the fit did";
    // the card: the most unusual rows are injected ones, and a is why
    auto card = profileAnomalies(db.conn, s, {"a", "b", "c"}, 10);
    ASSERT_TRUE(card.isOk()) << card.status().toString();
    EXPECT_EQ(card->flagged, fit->flagged);
    ASSERT_EQ(card->top.size(), 10u);
    for (const auto& r : card->top) {
        EXPECT_EQ(r.rowid % 100, 0u);
        EXPECT_TRUE(r.flagged) << "the 10 highest of 100 flagged rows";
        ASSERT_FALSE(r.reasons.empty());
        EXPECT_EQ(r.reasons[0].column, "a");
        EXPECT_GT(r.reasons[0].z, 4.0);
    }
}

TEST_F(AnomaliesTest, MahalanobisFindsBrokenCorrelationsThatRobustZCannotSee) {
    const auto base = table("broken", rowsSql("broken"));
    AnomalyFitOptions o;
    o.columns = {"a", "b", "c"};
    o.method = AnomalyMethod::Mahalanobis;
    auto fit = fitAnomalies(db.conn, base, o);
    ASSERT_TRUE(fit.isOk()) << fit.status().toString();
    ASSERT_EQ(fit->spec.precision.size(), 3u);
    EXPECT_GE(recall(scored(base, fit->spec, "broken mahalanobis")), 0.9);
    o.method = AnomalyMethod::RobustZ;
    auto z = fitAnomalies(db.conn, base, o);
    ASSERT_TRUE(z.isOk()) << z.status().toString();
    EXPECT_LT(recall(scored(base, z->spec, "broken robust z")), 0.5) << "each value alone looks ordinary";
}

TEST_F(AnomaliesTest, TrainSplitMissingValuesAndStoredNumbersAreChecked) {
    const auto base = table("t", "SELECT * REPLACE (CASE WHEN id = 7 THEN NULL ELSE a END AS a) FROM (" + rowsSql("far") + ")");
    AnomalyFitOptions o;
    o.columns = {"a", "c"};
    o.trainColumn = "split";
    o.contamination = 0.02;
    auto fit = fitAnomalies(db.conn, base, o);
    ASSERT_TRUE(fit.isOk()) << fit.status().toString();
    EXPECT_TRUE(fit->trainOnly);
    EXPECT_EQ(fit->usedRows, 7999u) << "the train rows (4 of 5) with a value in every column";
    EXPECT_FALSE(fit->warnings.empty());
    const auto s = scored(base, fit->spec, "t scored");
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + s.relation + " WHERE id = 7 AND anomaly_score IS NULL AND is_anomaly IS NULL"), 1);
    EXPECT_EQ(s.columns[s.columns.size() - 2].name, "anomaly_score");
    EXPECT_EQ(s.columns.back().name, "is_anomaly");
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + s.relation), 10000);

    AnomalySpec bad = fit->spec;
    bad.scale[0] = 0;
    EXPECT_FALSE(anomalySelectSql(bad, base).isOk());
    bad = fit->spec;
    bad.contamination = 0.5;
    EXPECT_FALSE(anomalySelectSql(bad, base).isOk());
    bad = fit->spec;
    bad.method = AnomalyMethod::Mahalanobis;  // without its matrix
    EXPECT_FALSE(anomalySelectSql(bad, base).isOk());
    EXPECT_FALSE(anomalySelectSql(fit->spec, s).isOk()) << "anomaly_score is there already";
    EXPECT_FALSE(anomalyMethodFrom("isolation_forest").isOk());
    o.columns = {"a", "nope"};
    EXPECT_FALSE(fitAnomalies(db.conn, base, o).isOk());
}
