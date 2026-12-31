// v1.2 U1: clusters for tables (src/analytics/Clusters, src/data/transform/Clusters): known blobs are
// found (adjusted Rand index >= 0.9) by k-means and the mixture, "Choose k" suggests their number,
// the stored step assigns every row as the fit did, missing values get no cluster, the train split
// alone can be used, the profile names the distinguishing columns, and stored numbers are checked.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <random>

#include "analytics/Clusters.h"
#include "analytics/StatSql.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::transform;
using namespace eda::analytics;

namespace {

// Adjusted Rand index of two labelings (Hubert and Arabie).
double adjustedRand(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    std::map<std::pair<std::string, std::string>, double> n;
    std::map<std::string, double> ra, rb;
    for (std::size_t i = 0; i < a.size(); ++i) {
        n[{a[i], b[i]}] += 1;
        ra[a[i]] += 1;
        rb[b[i]] += 1;
    }
    auto c2 = [](double x) { return x * (x - 1) / 2; };
    double index = 0, sa = 0, sb = 0;
    for (const auto& [k, v] : n) index += c2(v);
    for (const auto& [k, v] : ra) sa += c2(v);
    for (const auto& [k, v] : rb) sb += c2(v);
    const double expected = sa * sb / c2(double(a.size())), max = (sa + sb) / 2;
    return (index - expected) / (max - expected);
}

struct ClustersTest : ::testing::Test {
    test::DbFixture db = test::openMemoryDb();
    DatasetCatalog catalog;

    DatasetInfo table(const std::string& name, const std::string& select) {
        auto t = catalog.createDerived(db.conn, DatasetInfo{}, name, select);
        EXPECT_TRUE(t.isOk()) << t.status().toString();
        return t.isOk() ? *t : DatasetInfo{};
    }
    // Three round blobs of 300 rows in (x, y), well apart, with their true group; a fixed seed.
    DatasetInfo blobs(const std::string& extra = "") {
        std::mt19937_64 rng(7);
        std::normal_distribution<double> noise(0, 1);
        const double cx[3] = {0, 10, 0}, cy[3] = {0, 0, 10};
        std::string values;
        for (int g = 0; g < 3; ++g)
            for (int i = 0; i < 300; ++i) {
                char b[160];
                std::snprintf(b, sizeof b, "%s(%d, 'g%d', %.17e, %.17e)", values.empty() ? "" : ", ", g * 300 + i, g, cx[g] + noise(rng), cy[g] + noise(rng));
                values += b;
            }
        return table("blobs", "SELECT *" + extra + " FROM (VALUES " + values + ") v(id, truth, x, y)");
    }
    std::vector<std::pair<std::string, std::string>> labels(const std::string& relation) {
        auto rows = stats::detail::fetch(db.conn, "SELECT truth, coalesce(cluster, 'none'), 0.0::DOUBLE FROM " + relation + " ORDER BY id", 2, {});
        EXPECT_TRUE(rows.isOk()) << rows.status().toString();
        std::vector<std::pair<std::string, std::string>> out;
        if (rows.isOk())
            for (const auto& r : *rows) out.push_back({r.k[0], r.k[1]});
        return out;
    }
    double ari(const std::string& relation) {
        std::vector<std::string> a, b;
        for (const auto& [t, c] : labels(relation)) {
            a.push_back(t);
            b.push_back(c);
        }
        return adjustedRand(a, b);
    }
    DatasetInfo assign(const DatasetInfo& base, const ClusterSpec& spec, const std::string& name) {
        auto sql = clusterSelectSql(spec, base);
        EXPECT_TRUE(sql.isOk()) << sql.status().toString();
        return sql.isOk() ? table(name, *sql) : DatasetInfo{};
    }
};

}  // namespace

TEST_F(ClustersTest, KMeansFindsKnownBlobsAndTheStepAssignsAsTheFit) {
    const DatasetInfo t = blobs();
    auto sample = loadClusterSample(db.conn, t, {{"x", "y"}});
    ASSERT_TRUE(sample.isOk()) << sample.status().toString();
    EXPECT_EQ(sample->usedRows, 900u);
    EXPECT_EQ(sample->x.rows(), 900);
    const KScan scan = scanK(sample->x, ClusterMethod::KMeans);
    EXPECT_EQ(scan.suggested, 3);
    ASSERT_EQ(scan.k.front(), 2);
    EXPECT_GT(scan.inertia[0], scan.inertia[1]);  // the elbow falls from 2 to 3
    const ClusterFit fit = fitKMeans(sample->x, 3);
    EXPECT_GE(fit.sizes[0], fit.sizes[1]);  // "1" is the largest
    const ClusterSpec spec = clusterSpec(*sample, fit);
    const DatasetInfo out = assign(t, spec, "clustered");
    EXPECT_GE(ari(out.relation), 0.9);
    // the step gives every cluster the size the fit found on the same rows
    auto sizes = stats::detail::fetch(db.conn, "SELECT cluster, count(*)::DOUBLE, max(cluster_distance) FROM " + out.relation + " GROUP BY 1 ORDER BY 1", 1, {});
    ASSERT_TRUE(sizes.isOk());
    ASSERT_EQ(sizes->size(), 3u);
    for (std::size_t c = 0; c < 3; ++c) {
        EXPECT_EQ((*sizes)[c].k[0], clusterLabel(c, 3));
        EXPECT_EQ(std::uint64_t((*sizes)[c].v[0]), fit.sizes[c]);
        EXPECT_GT((*sizes)[c].v[1], 0.0);
    }
}

TEST_F(ClustersTest, MixtureFindsKnownBlobsAndGivesProbabilities) {
    const DatasetInfo t = blobs();
    auto sample = loadClusterSample(db.conn, t, {{"x", "y"}, true});  // robust scaling too
    ASSERT_TRUE(sample.isOk()) << sample.status().toString();
    const KScan scan = scanK(sample->x, ClusterMethod::Mixture);
    EXPECT_EQ(scan.suggested, 3);
    const ClusterFit fit = fitMixture(sample->x, 3);
    EXPECT_TRUE(fit.converged);
    const DatasetInfo out = assign(t, clusterSpec(*sample, fit), "mixed");
    EXPECT_GE(ari(out.relation), 0.9);
    auto p = stats::detail::fetch(db.conn, "SELECT min(cluster_prob), max(cluster_prob) FROM " + out.relation, 0, {});
    ASSERT_TRUE(p.isOk());
    EXPECT_GT((*p)[0].v[0], 0.3);
    EXPECT_LE((*p)[0].v[1], 1.0 + 1e-12);
}

TEST_F(ClustersTest, MissingValuesGetNoClusterAndConstantColumnsAreLeftOut) {
    const DatasetInfo base = blobs();
    const DatasetInfo t = table("holes", "SELECT id, truth, CASE WHEN id % 10 = 0 THEN NULL ELSE x END AS x, y, 5.0 AS flat FROM " + base.relation);
    auto sample = loadClusterSample(db.conn, t, {{"x", "y", "flat"}});
    ASSERT_TRUE(sample.isOk()) << sample.status().toString();
    EXPECT_EQ(sample->columns, (std::vector<std::string>{"x", "y"}));
    EXPECT_EQ(sample->usedRows, 810u);
    ASSERT_GE(sample->warnings.size(), 2u);
    const DatasetInfo out = assign(t, clusterSpec(*sample, fitKMeans(sample->x, 3)), "holes_c");
    std::size_t none = 0;
    for (const auto& [truth, c] : labels(out.relation)) none += c == "none";
    EXPECT_EQ(none, 90u);
}

TEST_F(ClustersTest, TheTrainSplitAloneCanBeUsedForTheFit) {
    const DatasetInfo t = blobs(", CASE WHEN id % 4 = 0 THEN 'test' ELSE 'train' END AS split");
    auto sample = loadClusterSample(db.conn, t, {{"x", "y"}, false, "split"});
    ASSERT_TRUE(sample.isOk()) << sample.status().toString();
    EXPECT_TRUE(sample->trainOnly);
    EXPECT_EQ(sample->usedRows, 675u);
    // and every row, test rows too, gets a cluster from it
    const DatasetInfo out = assign(t, clusterSpec(*sample, fitKMeans(sample->x, 3)), "split_c");
    EXPECT_GE(ari(out.relation), 0.9);
    EXPECT_FALSE(loadClusterSample(db.conn, t, {{"x", "y"}, false, "nope"}).isOk());
}

TEST_F(ClustersTest, ALargeTableIsFittedOnAFixedSample) {
    const DatasetInfo t = blobs();
    ClusterSampleOptions o{{"x", "y"}};
    o.maxRows = 200;
    auto a = loadClusterSample(db.conn, t, o);
    ASSERT_TRUE(a.isOk()) << a.status().toString();
    EXPECT_EQ(a->x.rows(), 200);
    EXPECT_EQ(a->usedRows, 900u);
}

// v1.5 Z4: fitted on a small sample, then refined over all rows in DuckDB: the centres become the means of all
// rows of each cluster, the sizes all-row counts, and the step assigns exactly those sizes.
TEST_F(ClustersTest, KMeansOnASampleIsRefinedOverAllRows) {
    const DatasetInfo t = blobs();
    ClusterSampleOptions o{{"x", "y"}};
    o.maxRows = 60;
    auto sample = loadClusterSample(db.conn, t, o);
    ASSERT_TRUE(sample.isOk()) << sample.status().toString();
    ClusterFit fit = fitKMeans(sample->x, 3);
    ASSERT_TRUE(refineKMeansOnAllRows(db.conn, *sample, fit).isOk());
    EXPECT_EQ(fit.sizes[0] + fit.sizes[1] + fit.sizes[2], 900u);
    for (auto n : fit.sizes) EXPECT_EQ(n, 300u);  // the blobs are well apart
    const DatasetInfo out = assign(t, clusterSpec(*sample, fit), "refined");
    EXPECT_GE(ari(out.relation), 0.99);
    // each centre is the mean of its cluster's rows (in scaled units)
    auto means = stats::detail::fetch(db.conn, "SELECT cluster, avg(x), avg(y) FROM " + out.relation + " GROUP BY 1 ORDER BY 1", 1, {});
    ASSERT_TRUE(means.isOk());
    ASSERT_EQ(means->size(), 3u);
    for (std::size_t c = 0; c < 3; ++c) {
        EXPECT_NEAR((*means)[c].v[0], fit.centers(Eigen::Index(c), 0) * sample->scale[0] + sample->center[0], 1e-6);
        EXPECT_NEAR((*means)[c].v[1], fit.centers(Eigen::Index(c), 1) * sample->scale[1] + sample->center[1], 1e-6);
    }
    // a sample that is every row is left as it is
    auto whole = loadClusterSample(db.conn, t, {{"x", "y"}});
    ASSERT_TRUE(whole.isOk());
    ClusterFit same = fitKMeans(whole->x, 3);
    const Eigen::MatrixXd before = same.centers;
    ASSERT_TRUE(refineKMeansOnAllRows(db.conn, *whole, same).isOk());
    EXPECT_TRUE(same.centers.isApprox(before));
}

TEST_F(ClustersTest, TheProfileNamesTheDistinguishingColumns) {
    const DatasetInfo t = blobs();
    auto sample = loadClusterSample(db.conn, t, {{"x", "y"}});
    ASSERT_TRUE(sample.isOk());
    const DatasetInfo out = assign(t, clusterSpec(*sample, fitKMeans(sample->x, 3)), "profiled");
    auto prof = profileClusters(db.conn, out, {"x", "y"});
    ASSERT_TRUE(prof.isOk()) << prof.status().toString();
    EXPECT_EQ(prof->rows, 900u);
    EXPECT_EQ(prof->unassigned, 0u);
    ASSERT_EQ(prof->clusters.size(), 3u);
    std::uint64_t total = 0;
    for (const auto& c : prof->clusters) {
        total += c.size;
        ASSERT_FALSE(c.distinguishing.empty());
        EXPECT_GE(std::abs(c.diff[c.distinguishing[0]]), 0.5);
    }
    EXPECT_EQ(total, 900u);
}

TEST_F(ClustersTest, StoredNumbersThatCannotBeUsedAreRefused) {
    const DatasetInfo t = blobs();
    ClusterSpec s;
    s.columns = {"x", "y"};
    s.center = {0, 0};
    s.scale = {1, 1};
    s.centers = {{0, 0}, {1, 1}};
    EXPECT_TRUE(clusterSelectSql(s, t).isOk());
    auto broken = s;
    broken.scale = {1, 0};
    EXPECT_FALSE(clusterSelectSql(broken, t).isOk());
    broken = s;
    broken.centers = {{0, 0}};
    EXPECT_FALSE(clusterSelectSql(broken, t).isOk());
    broken = s;
    broken.centers[1] = {1};
    EXPECT_FALSE(clusterSelectSql(broken, t).isOk());
    broken = s;
    broken.method = ClusterMethod::Mixture;  // without variances and shares
    EXPECT_FALSE(clusterSelectSql(broken, t).isOk());
    broken = s;
    broken.columns = {"x", "truth"};
    EXPECT_FALSE(clusterSelectSql(broken, t).isOk());
    // a second clustering of the clustered version would hide the first
    const DatasetInfo out = assign(t, s, "twice");
    EXPECT_FALSE(clusterSelectSql(s, out).isOk());
    EXPECT_EQ(clusterLabel(0, 12), "01");
    EXPECT_EQ(clusterLabel(11, 12), "12");
    EXPECT_EQ(clusterLabel(2, 3), "3");
}

// v1.4 S3: DBSCAN's radius from the k-distance knee: between the spread inside the blobs and the gap
// between them; a fixed subset of a larger sample; DBSCAN's eps and min_samples are checked.
TEST(KDistance, TheKneeSitsBetweenTheBlobSpreadAndTheGap) {
    std::mt19937_64 rng(11);
    std::normal_distribution<double> noise(0, 0.3);
    std::uniform_real_distribution<double> far(-20, 30);
    Eigen::MatrixXd x(940, 2);
    const double cx[3] = {0, 6, 0}, cy[3] = {0, 0, 6};
    for (int i = 0; i < 900; ++i) x.row(i) << cx[i / 300] + noise(rng), cy[i / 300] + noise(rng);
    for (int i = 900; i < 940; ++i) x.row(i) << far(rng), far(rng);
    const KDistance d = kDistance(x, 3);
    ASSERT_EQ(d.distances.size(), 940u);
    EXPECT_EQ(d.k, 3);
    EXPECT_TRUE(std::is_sorted(d.distances.begin(), d.distances.end()));
    EXPECT_GT(d.eps, 0.1);
    EXPECT_LT(d.eps, 2.0);
    EXPECT_GT(d.knee, 800u);  // the planted far rows are past the knee
    const KDistance small = kDistance(x, 3, 200);
    EXPECT_EQ(small.distances.size(), 200u);
    EXPECT_EQ(kDistance(x, 3, 200).distances, small.distances);  // a fixed subset
    EXPECT_TRUE(kDistance(Eigen::MatrixXd(1, 2), 3).distances.empty());
}

TEST(KDistance, DbscanStepValuesAreChecked) {
    auto db = test::openMemoryDb();
    DatasetCatalog catalog;
    auto t = catalog.createDerived(db.conn, DatasetInfo{}, "t", "SELECT * FROM (VALUES (1.0, 2.0), (3.0, 4.0)) v(x, y)");
    ASSERT_TRUE(t.isOk());
    PackClusterSpec s;
    s.method = PackClusterMethod::Dbscan;
    s.columns = {"x", "y"};
    s.center = {0, 0};
    s.scale = {1, 1};
    s.eps = 0.5;
    s.minSamples = 4;
    EXPECT_TRUE(validatePackClusterSpec(s, *t).isOk());
    EXPECT_STREQ(packClusterMethodId(s.method), "dbscan");
    EXPECT_EQ(*packClusterMethodFrom("dbscan"), PackClusterMethod::Dbscan);
    auto sql = packClusterSelectSql(s, *t, "out.parquet");
    ASSERT_TRUE(sql.isOk());
    EXPECT_NE(sql->find("cluster_distance"), std::string::npos);
    for (const double eps : {-1.0, std::nan("")}) {
        auto broken = s;
        broken.eps = eps;
        EXPECT_FALSE(validatePackClusterSpec(broken, *t).isOk()) << eps;
    }
    auto broken = s;
    broken.minSamples = -1;
    EXPECT_FALSE(validatePackClusterSpec(broken, *t).isOk());
}
