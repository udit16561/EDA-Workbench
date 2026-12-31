#pragma once
// v1.2 U1: clusters for tables, in the core app (no AI pack). DuckDB computes the scaling over the
// complete rows (all of them, or the train split only) and draws a fixed sample of at most 50,000 of
// them; Eigen fits k-means (k-means++ starts, the best of several) or a Gaussian mixture with one
// variance per column and cluster (EM, started from k-means). clusterSpec() turns a fit into the
// numbers of a cluster.assign step (data/transform/Clusters.h). Qt-free; run inside a job.

#include <cstdint>
#include <string>
#include <vector>

#include <Eigen/Dense>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/transform/Clusters.h"

namespace eda::analytics {

struct ClusterSampleOptions {
    std::vector<std::string> columns;
    bool robust = false;         // median and interquartile range instead of mean and standard deviation
    std::string trainColumn;     // a split column: fit on its 'train' rows only; empty = all rows
    std::uint64_t maxRows = 50000;
    std::uint64_t seed = 42;
};

// The scaled sample the fits use.
struct ClusterSample {
    std::vector<std::string> columns;  // without the constant columns
    std::vector<double> center, scale;
    bool robust = false, trainOnly = false;
    std::uint64_t rows = 0, usedRows = 0;  // used: complete rows (in the train split)
    Eigen::MatrixXd x;                     // sample rows x columns, scaled
    std::vector<std::string> warnings;
    std::string completeRowsSql;           // v1.5 Z4: SELECT of the complete rows (all, or the train split), unscaled
};

Result<ClusterSample> loadClusterSample(data::Connection& conn, const data::DatasetInfo& base, const ClusterSampleOptions& options,
                                        const data::ExecuteOptions& exec = {});

struct ClusterFit {
    data::transform::ClusterMethod method = data::transform::ClusterMethod::KMeans;
    int k = 0;
    Eigen::MatrixXd centers;              // k x p, scaled units
    Eigen::MatrixXd variances;            // mixture: k x p
    Eigen::VectorXd weights;              // mixture: k
    std::vector<int> labels;              // per sample row, 0-based
    std::vector<std::uint64_t> sizes;     // per cluster, in the sample
    double inertia = 0;                   // k-means: sum of squared distances
    double logLikelihood = 0, bic = 0;    // mixture
    bool converged = true;
};

ClusterFit fitKMeans(const Eigen::MatrixXd& x, int k, std::uint64_t seed = 42, int starts = 4);
ClusterFit fitMixture(const Eigen::MatrixXd& x, int k, std::uint64_t seed = 42);
// v1.5 Z4: k-means at any size. When the sample is smaller than the complete rows, `passes` Lloyd steps run over
// ALL complete rows in DuckDB (each row to its nearest centre, then each centre to the mean of its rows; one
// streamed GROUP BY per pass, no rows held in memory), so the centres fit every row, not only the sample.
// Sizes become all-row counts, inertia the all-row sum; the sample labels follow the new centres.
Status refineKMeansOnAllRows(data::Connection& conn, const ClusterSample& sample, ClusterFit& fit, int passes = 2,
                             const data::ExecuteOptions& exec = {});

// "Choose k": one fit per k = 2..12 (as many as the sample allows).
struct KScan {
    std::vector<int> k;
    std::vector<double> inertia, silhouette, bic;  // bic: mixture only
    int suggested = 0;                             // the best silhouette (k-means) or the lowest BIC (mixture)
    std::uint64_t silhouetteRows = 0;              // the silhouette uses a fixed subset of the sample
};
KScan scanK(const Eigen::MatrixXd& x, data::transform::ClusterMethod method, std::uint64_t seed = 42);
// Mean silhouette of `labels` on at most `maxRows` rows of x (a fixed subset).
double silhouette(const Eigen::MatrixXd& x, const std::vector<int>& labels, int k, std::uint64_t maxRows, std::uint64_t seed,
                  std::uint64_t* used = nullptr);

data::transform::ClusterSpec clusterSpec(const ClusterSample& sample, const ClusterFit& fit);

// v1.4 S3: DBSCAN's radius. Each row's distance to its k-th nearest other row, on at most `maxRows` rows of
// x (a fixed subset), sorted from small to large; the knee is the point farthest below the straight line
// from the smallest to the largest distance (both scaled to 0..1), and eps is the distance there.
struct KDistance {
    int k = 0;
    std::vector<double> distances;  // sorted
    std::size_t knee = 0;           // index into distances
    double eps = 0;
};
KDistance kDistance(const Eigen::MatrixXd& x, int k, std::uint64_t maxRows = 5000, std::uint64_t seed = 42);

// The profile card, computed on the clustered dataset over all its rows.
struct ClusterProfile {
    struct Column {
        std::string name;
        double mean = 0, sd = 0, median = 0;  // over the rows with a cluster
    };
    struct Cluster {
        std::string label;
        std::uint64_t size = 0;
        double share = 0;
        std::vector<double> mean, median, diff;   // per column; diff = (mean - overall mean) / overall sd
        std::vector<std::size_t> distinguishing;  // column indexes, the largest |diff| first (at most 3, |diff| >= 0.2)
    };
    std::vector<Column> columns;
    std::vector<Cluster> clusters;
    std::uint64_t rows = 0, unassigned = 0;
    bool medianApprox = false;  // v1.5 L1: the t-digest above data::approx::kExactQuantileRows rows (≈)
};
Result<ClusterProfile> profileClusters(data::Connection& conn, const data::DatasetInfo& clustered, const std::vector<std::string>& columns,
                                       const std::string& clusterColumn = "cluster", const data::ExecuteOptions& exec = {});

}  // namespace eda::analytics
