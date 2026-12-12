// v1.3a: principal components (src/analytics/Pca, src/data/transform/Pca): the fit and the scores
// against scikit-learn (tests/fixtures/pca_sklearn.json, from scripts/make_pca_fixtures.py), missing
// values, constant and repeated columns, the warnings, and stored numbers that cannot be used.
#include <gtest/gtest.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cmath>
#include <limits>

#include "analytics/Pca.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;
using eda::analytics::fitPca;
using eda::analytics::pcaSpec;

namespace {

struct PcaTest : ::testing::Test {
    test::DbFixture db = test::openMemoryDb();
    DatasetCatalog catalog;

    DatasetInfo table(const std::string& select) {
        auto t = catalog.createDerived(db.conn, DatasetInfo{}, "t", select);
        EXPECT_TRUE(t.isOk()) << t.status().toString();
        return t.isOk() ? *t : DatasetInfo{};
    }
    bool warns(const analytics::PcaFit& fit, const std::string& text) {
        for (const auto& w : fit.warnings)
            if (w.find(text) != std::string::npos) return true;
        return false;
    }
};

}  // namespace

TEST_F(PcaTest, MatchesScikitLearn) {
    QFile f(QStringLiteral(EDA_PCA_FIXTURE));
    ASSERT_TRUE(f.open(QIODevice::ReadOnly)) << EDA_PCA_FIXTURE;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    std::vector<std::string> names;
    for (const auto& v : root.value("order").toArray()) names.push_back(v.toString().toStdString());
    const QJsonObject cols = root.value("columns").toObject();
    std::string values;
    for (int r = 0; r < 60; ++r) {
        values += r ? ", (" : "(";
        for (std::size_t c = 0; c < names.size(); ++c) {
            char b[40];
            std::snprintf(b, sizeof b, "%.17e", cols.value(QString::fromStdString(names[c])).toArray()[r].toDouble());
            values += (c ? std::string(", ") : std::string()) + b;
        }
        values += ")";
    }
    const DatasetInfo t = table("SELECT * FROM (VALUES " + values + ") v(temp, pressure, ratio, \"offset\", noise)");
    const QJsonArray cases = root.value("cases").toArray();
    ASSERT_EQ(cases.size(), 2);
    for (const auto& cv : cases) {
        const QJsonObject c = cv.toObject();
        SCOPED_TRACE(c.value("standardize").toBool() ? "common scale" : "own scale");
        auto fit = fitPca(db.conn, t, names, c.value("standardize").toBool());
        ASSERT_TRUE(fit.isOk()) << fit.status().toString();
        EXPECT_EQ(fit->usedRows, 60u);
        ASSERT_EQ(fit->variance.size(), names.size());
        const PcaSpec spec = pcaSpec(*fit, names.size());
        auto sql = pcaSelectSql(spec, t);
        ASSERT_TRUE(sql.isOk()) << sql.status().toString();
        const DatasetInfo scored = table(*sql);
        EXPECT_EQ(scored.rowCount, 60u);
        ASSERT_EQ(scored.columns.size(), 2 * names.size());
        for (int k = 0; k < int(names.size()); ++k) {
            const double variance = c.value("variance").toArray()[k].toDouble();
            EXPECT_NEAR(fit->variance[k], variance, 1e-7 * variance) << k;
            EXPECT_NEAR(fit->share[k], c.value("share").toArray()[k].toDouble(), 1e-9) << k;
            const std::string pc = "pc" + std::to_string(k + 1);
            for (int j = 0; j < int(names.size()); ++j) {
                EXPECT_NEAR(fit->weights[k][j], c.value("weights").toArray()[k].toArray()[j].toDouble(), 1e-7) << k << "," << j;
                // the shown correlation is the correlation of the scores with the column
                auto r = queryDouble(db.conn, "SELECT corr(" + pc + ", " + quoteIdentifier(names[j]) + ") FROM " + scored.relation);
                ASSERT_TRUE(r.isOk());
                EXPECT_NEAR(fit->correlations[k][j], *r, 1e-6) << k << "," << j;
            }
            for (int r = 0; r < 5; ++r) {
                auto s = queryDouble(db.conn, "SELECT " + pc + " FROM " + scored.relation + " WHERE rowid = " + std::to_string(r));
                ASSERT_TRUE(s.isOk());
                EXPECT_NEAR(*s, c.value("scores").toArray()[r].toArray()[k].toDouble(), 1e-6 * std::sqrt(variance)) << k << "," << r;
            }
        }
        EXPECT_EQ(warns(*fit, "'pressure' varies much more"), !c.value("standardize").toBool());
    }
}

TEST_F(PcaTest, RowsWithMissingValuesAreKeptWithoutScores) {
    const DatasetInfo t = table(
        "SELECT i, sin(i) AS a, CASE WHEN i % 10 = 0 THEN NULL WHEN i = 1 THEN 'nan'::DOUBLE WHEN i = 2 THEN 'inf'::DOUBLE ELSE cos(i) + sin(i) END AS b, "
        "CAST(i % 7 AS DECIMAL(9,2)) AS c, 4.5::DOUBLE AS same FROM range(200) r(i)");
    auto fit = fitPca(db.conn, t, {"a", "b", "c", "same"}, true);
    ASSERT_TRUE(fit.isOk()) << fit.status().toString();
    EXPECT_EQ(fit->rows, 200u);
    EXPECT_EQ(fit->usedRows, 178u);
    EXPECT_EQ(fit->columns, (std::vector<std::string>{"a", "b", "c"}));
    EXPECT_TRUE(warns(*fit, "all their values are the same: 'same'"));
    EXPECT_TRUE(warns(*fit, "11% of the rows")) << fit->warnings.back();
    EXPECT_TRUE(warns(*fit, "'b' has the most missing values"));
    auto sql = pcaSelectSql(pcaSpec(*fit, 2), t);
    ASSERT_TRUE(sql.isOk());
    const DatasetInfo scored = table(*sql);
    EXPECT_EQ(scored.rowCount, 200u);
    EXPECT_EQ(scored.columns.back().name, "pc2");
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + scored.relation + " WHERE pc1 IS NULL AND pc2 IS NULL"), 22);
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + scored.relation + " WHERE isfinite(pc1) AND isfinite(pc2)"), 178);
    // the same numbers on other rows: nothing is fitted again
    const DatasetInfo part = table("SELECT * FROM " + t.relation + " WHERE i BETWEEN 50 AND 60");
    const DatasetInfo again = table(*pcaSelectSql(pcaSpec(*fit, 2), part));
    EXPECT_EQ(*queryInt64(db.conn, "SELECT count(*) FROM " + again.relation + " x JOIN " + scored.relation +
                                       " y USING (i) WHERE x.pc1 IS NOT DISTINCT FROM y.pc1 AND x.pc2 IS NOT DISTINCT FROM y.pc2"),
              11);
}

TEST_F(PcaTest, RepeatedColumnsGiveFewerComponents) {
    const DatasetInfo t = table("SELECT sin(i) AS a, 1000 * sin(i) + 5 AS a2, cos(3 * i) AS b FROM range(500) r(i)");
    auto fit = fitPca(db.conn, t, {"a", "a2", "b"}, true);
    ASSERT_TRUE(fit.isOk()) << fit.status().toString();
    ASSERT_EQ(fit->share.size(), 2u);
    EXPECT_NEAR(fit->share[0] + fit->share[1], 1.0, 1e-9);
    EXPECT_NEAR(fit->correlations[0][0], 1.0, 1e-3);
    EXPECT_NEAR(fit->weights[0][0], fit->weights[0][1], 1e-6);
    EXPECT_GT(fit->weights[0][0], 0);
    EXPECT_TRUE(warns(*fit, "fewer components than columns"));
    EXPECT_EQ(fit->suggested, 2u);
    EXPECT_EQ(pcaSpec(*fit, 99).weights.size(), 2u);

    // few rows
    const DatasetInfo few = table("SELECT sin(i) AS a, cos(i) AS b, sin(i * i) AS c FROM range(8) r(i)");
    auto small = fitPca(db.conn, few, {"a", "b", "c"}, true);
    ASSERT_TRUE(small.isOk());
    EXPECT_TRUE(warns(*small, "Only 8 rows for 3 columns"));
}

TEST_F(PcaTest, RefusesWhatCannotBeComputedWithTheReason) {
    const DatasetInfo t = table(
        "SELECT i::DOUBLE AS a, sin(i) AS b, 1 AS same, NULL::DOUBLE AS nothing, 'x' AS txt, CASE WHEN i < 5 THEN i END AS early, "
        "CASE WHEN i > 10 THEN i END AS late, CASE WHEN i % 2 = 0 THEN 7 ELSE NULL END + CASE WHEN i > 90 THEN 1 ELSE 0 END AS step, "
        "CASE WHEN i < 50 THEN cos(i) END AS half FROM range(100) r(i)");
    const auto refusal = [&](const std::vector<std::string>& columns) {
        auto fit = fitPca(db.conn, t, columns, true);
        return fit.isOk() ? std::string("accepted") : fit.status().message();
    };
    const auto has = [](const std::string& message, const char* part) { return message.find(part) != std::string::npos; };
    EXPECT_TRUE(has(refusal({"a"}), "at least two number columns"));
    EXPECT_TRUE(has(refusal({"a", "a"}), "chosen twice"));
    EXPECT_TRUE(has(refusal({"a", "gone"}), "no column 'gone'"));
    EXPECT_TRUE(has(refusal({"a", "txt"}), "'txt' is not a number column"));
    EXPECT_TRUE(has(refusal({"a", "same"}), "different values"));
    EXPECT_TRUE(has(refusal({"a", "nothing"}), "'nothing' has no values"));
    EXPECT_TRUE(has(refusal({"early", "late"}), "only 0 rows"));
    EXPECT_TRUE(has(refusal({"a", "step", "half"}), "'step' has only one value")) << refusal({"a", "step", "half"});

    // stored numbers can come from anyone's recipe
    const PcaSpec good{{"a", "b"}, {1, 2}, {1, 1}, {{0.6, 0.8}}};
    ASSERT_TRUE(pcaSelectSql(good, t).isOk());
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (const PcaSpec& s : {PcaSpec{{"a", "b"}, {1}, {1, 1}, {{0.6, 0.8}}}, PcaSpec{{"a", "b"}, {1, 2}, {1, 0}, {{0.6, 0.8}}},
                             PcaSpec{{"a", "b"}, {1, nan}, {1, 1}, {{0.6, 0.8}}}, PcaSpec{{"a", "b"}, {1, 2}, {1, 1}, {}},
                             PcaSpec{{"a", "b"}, {1, 2}, {1, 1}, {{0.6}}}, PcaSpec{{"a", "b"}, {1, 2}, {1, 1}, {{0.6, nan}}},
                             PcaSpec{{"a", "b"}, {1, 2}, {1, 1}, {{1, 0}, {0, 1}, {1, 1}}}})
        EXPECT_FALSE(pcaSelectSql(s, t).isOk());
    const DatasetInfo taken = table("SELECT *, 1 AS \"PC1\" FROM " + t.relation);
    auto again = pcaSelectSql(good, taken);
    ASSERT_FALSE(again.isOk());
    EXPECT_TRUE(has(again.status().message(), "already has a column 'PC1'"));
}
