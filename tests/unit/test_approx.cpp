// v1.5 Z2: every approximate statistic against the exact answer at 10M rows, within its stated 95 % bounds.
#include <gtest/gtest.h>

#include <cmath>

#include "data/catalog/Approx.h"
#include "data/transform/Sample.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;

namespace {
struct Big {
    test::DbFixture f = test::openMemoryDb(1);  // one thread: the seeded reservoir samples are the same on every run
    Big() {
        EXPECT_TRUE(executeStatement(f.conn, "CREATE TABLE big AS SELECT range AS id, range % 1000 AS k1000, range % 1000003 AS kmil, "
                                             "CAST(hash(range) % 100000 AS DOUBLE) / 1000.0 AS x, "
                                             "CASE WHEN hash(range * 7) % 100 < 3 THEN 'rare' WHEN hash(range * 7) % 100 < 40 THEN 'b' ELSE 'a' END AS c "
                                             "FROM range(10000000)")
                        .isOk());
    }
};
Big& big() {
    static Big b;
    return b;
}
}  // namespace

TEST(Approx, HyperLogLogDistinctIsWithinItsBound) {
    auto& c = big().f.conn;
    for (const char* col : {"k1000", "kmil", "id", "x"}) {
        auto exact = approx::distinctExact(c, "big", col);
        auto est = approx::distinctHll(c, "big", col);
        ASSERT_TRUE(exact.isOk() && est.isOk()) << col;
        EXPECT_TRUE(exact->exact);
        EXPECT_FALSE(est->exact);
        EXPECT_LE(est->lo, exact->value) << col << " " << approx::label(*est);
        EXPECT_GE(est->hi, exact->value) << col << " " << approx::label(*est);
        EXPECT_LE(std::abs(est->value - exact->value) / exact->value, approx::kHllRelError95) << col;
    }
    auto est = approx::distinctHll(c, "big", "id");
    EXPECT_NE(approx::label(*est).find("±1.6 %, 95 %"), std::string::npos) << approx::label(*est);
    EXPECT_EQ(approx::label(*approx::distinctExact(c, "big", "k1000")), "1,000");
}

TEST(Approx, QuantilesAreWithinHalfAPercentilePoint) {
    auto& c = big().f.conn;
    const std::vector<double> qs{0.01, 0.25, 0.5, 0.75, 0.99};
    auto est = approx::quantiles(c, "big", "x", qs);
    ASSERT_TRUE(est.isOk());
    ASSERT_EQ(est->size(), qs.size());
    for (std::size_t i = 0; i < qs.size(); ++i) {
        // the exact rank of the estimate
        auto rank = queryDouble(c, "SELECT avg(CASE WHEN x <= " + std::to_string((*est)[i].value) + " THEN 1.0 ELSE 0.0 END) FROM big");
        ASSERT_TRUE(rank.isOk());
        EXPECT_NEAR(*rank, qs[i], approx::kQuantileRankError) << qs[i];
        auto exact = queryDouble(c, "SELECT quantile_cont(x, " + std::to_string(qs[i]) + ") FROM big");
        EXPECT_LE((*est)[i].lo, *exact + 1e-9) << qs[i];
        EXPECT_GE((*est)[i].hi, *exact - 1e-9) << qs[i];
    }
}

TEST(Approx, SampleMeanAndShareCoverTheTruth) {
    auto& c = big().f.conn;
    auto mean = approx::sampleMean(c, "big", "x", 200000);
    auto truth = queryDouble(c, "SELECT avg(x) FROM big");
    ASSERT_TRUE(mean.isOk() && truth.isOk());
    EXPECT_FALSE(mean->exact);
    EXPECT_EQ(mean->sampleRows, 200000u);
    EXPECT_NE(approx::label(*mean, 2).find("from a sample of 200,000 rows"), std::string::npos) << approx::label(*mean, 2);
    // A 95 % interval misses the truth one time in twenty, so one sample proves little: over 20 seeded samples
    // (the same on every run) each interval must cover the truth at least 17 times (P(fewer) < 2 % if it is right).
    constexpr int kSeeds = 20, kMinCovered = 17;
    int covered = 0;
    for (int seed = 1; seed <= kSeeds; ++seed) {
        auto m = approx::sampleMean(c, "big", "x", 200000, std::uint64_t(seed));
        ASSERT_TRUE(m.isOk());
        covered += m->lo <= *truth && *truth <= m->hi;
    }
    EXPECT_GE(covered, kMinCovered) << "mean";
    for (const char* cond : {"c = 'rare'", "c = 'b'", "x > 99"}) {
        auto exact = queryDouble(c, std::string("SELECT avg(CASE WHEN ") + cond + " THEN 1.0 ELSE 0.0 END) FROM big");
        ASSERT_TRUE(exact.isOk()) << cond;
        covered = 0;
        for (int seed = 1; seed <= kSeeds; ++seed) {
            auto share = approx::sampleShare(c, "big", cond, 200000, std::uint64_t(seed));
            ASSERT_TRUE(share.isOk()) << cond;
            EXPECT_GE(share->lo, 0.0);
            covered += share->lo <= *exact && *exact <= share->hi;
        }
        EXPECT_GE(covered, kMinCovered) << cond;
    }
    // a sample as large as the table is the exact answer
    auto small = approx::sampleMean(c, "(SELECT * FROM big LIMIT 1000)", "x", 5000);
    ASSERT_TRUE(small.isOk());
    EXPECT_TRUE(small->exact);
}

TEST(Approx, TopValuesHaveExactCounts) {
    auto& c = big().f.conn;
    auto top = approx::topValues(c, "big", "c", 3, 100000);
    ASSERT_TRUE(top.isOk());
    ASSERT_EQ(top->size(), 3u);
    EXPECT_EQ((*top)[0].value, "a");
    EXPECT_EQ((*top)[1].value, "b");
    EXPECT_EQ((*top)[2].value, "rare");
    for (const auto& t : *top) {
        auto exact = queryDouble(c, "SELECT count(*)::DOUBLE FROM big WHERE c = " + quoteLiteral(t.value));
        EXPECT_EQ(double(t.rows), *exact) << t.value;
    }
}

// v1.5 Z1b: "Make it smaller" (rows.sample): the same rows on every run and thread count, of the size asked.
// v1.5 L1: exact quantiles up to the limit (DuckDB holds every value of one in memory it does not count), the
// t-digest above it, within its stated rank bound.
TEST(Approx, BoundedQuantileIsExactUpToTheLimitAndATDigestAbove) {
    auto& c = big().f.conn;
    EXPECT_NE(approx::quantileSql("x", 0.5, approx::kExactQuantileRows).find("quantile_cont"), std::string::npos);
    EXPECT_NE(approx::quantileSql("x", 0.5, approx::kExactQuantileRows + 1).find("approx_quantile"), std::string::npos);
    auto exact = queryDouble(c, "SELECT " + approx::medianSql("x", 10'000'000) + " FROM big");
    auto truth = queryDouble(c, "SELECT CAST(quantile_cont(x, 0.5) AS DOUBLE) FROM big");
    ASSERT_TRUE(exact.isOk() && truth.isOk()) << exact.status().message();
    EXPECT_EQ(*exact, *truth);
    for (double p : {0.01, 0.25, 0.5, 0.95}) {
        auto v = queryDouble(c, "SELECT " + approx::quantileSql("x", p, 100'000'000) + " FROM big");
        ASSERT_TRUE(v.isOk()) << v.status().message();
        auto rank = queryDouble(c, "SELECT count(*) FILTER (WHERE x <= " + std::to_string(*v) + ")::DOUBLE / count(*) FROM big");
        ASSERT_TRUE(rank.isOk());
        EXPECT_NEAR(*rank, p, approx::kQuantileRankError) << "quantile " << p;
    }
}

TEST(RowsSample, PicksTheSameRowsEveryTime) {
    auto& c = big().f.conn;
    DatasetInfo info;
    info.relation = "big";
    for (const char* n : {"id", "k1000", "kmil", "x", "c"}) {
        ColumnInfo col;
        col.name = n;
        info.columns.push_back(col);
    }
    auto sql = transform::sampleSelectSql(100000, 7, info);
    ASSERT_TRUE(sql.isOk()) << sql.status().message();
    const auto fingerprint = [&](const std::string& threads) {
        EXPECT_TRUE(executeStatement(c, "SET threads = " + threads).isOk());
        auto n = queryDouble(c, "SELECT count(*) FROM (" + *sql + ")");
        auto s = queryDouble(c, "SELECT sum(id) FROM (" + *sql + ")");
        EXPECT_TRUE(n.isOk() && s.isOk());
        EXPECT_EQ(*n, 100000.0);
        return *s;
    };
    const double one = fingerprint("1");
    EXPECT_EQ(fingerprint("4"), one);
    EXPECT_EQ(fingerprint("1"), one);
    // a random sample, not the first rows: its mean id is near the middle of 0..10M
    EXPECT_NEAR(one / 100000.0, 5e6, 1e5);
    EXPECT_FALSE(transform::sampleSelectSql(0, 7, info).isOk());
    EXPECT_FALSE(transform::sampleSelectSql(10, 7, DatasetInfo{}).isOk());
}
