#pragma once
// v1.2 U1: the `cluster.assign` recipe step. Every row gets the cluster of a stored fit: k-means
// (the nearest centre) or a Gaussian mixture with one variance per column and cluster (the most
// likely component). The numbers are fitted once (analytics/Clusters.h) on a fixed sample and stored
// in the step, so reopening, a replay or `--run` assigns new rows the same way and never fits again.
// The columns are scaled first: (value - center) / scale. A row with a missing, NaN or infinite value
// in one of the columns gets no cluster (NULL). Adds `cluster` (text "1".."k", zero-padded from k = 10)
// and `cluster_distance` (k-means: the distance to the centre, in scaled units) or `cluster_prob`
// (mixture: the probability of the chosen cluster). Qt-free.

#include <filesystem>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"

namespace eda::data::transform {

inline constexpr std::size_t kMaxClusterColumns = 50;
inline constexpr int kMinClusters = 2, kMaxClusters = 12;

enum class ClusterMethod { KMeans, Mixture };
const char* clusterMethodId(ClusterMethod m);  // "kmeans", "mixture"
Result<ClusterMethod> clusterMethodFrom(const std::string& id);

struct ClusterSpec {
    ClusterMethod method = ClusterMethod::KMeans;
    std::vector<std::string> columns;
    std::vector<double> center, scale;           // one per column
    std::vector<std::vector<double>> centers;    // per cluster: one value per column, scaled units
    std::vector<std::vector<double>> variances;  // mixture: per cluster, per column (scaled units)
    std::vector<double> weights;                 // mixture: the share of each cluster
};

// The column choice alone (1 to kMaxClusterColumns different number columns of the dataset).
Status validateClusterColumns(const std::vector<std::string>& columns, const DatasetInfo& base);
// Also the stored numbers (a recipe can come from anyone) and the new names.
Status validateClusterSpec(const ClusterSpec& spec, const DatasetInfo& base);
// The label of cluster i (0-based) of k: "1".."k", zero-padded to the width of k.
std::string clusterLabel(std::size_t i, std::size_t k);
// Every base row and column, then cluster and cluster_distance / cluster_prob.
Result<std::string> clusterSelectSql(const ClusterSpec& spec, const DatasetInfo& base);

// ---- the `cluster.pack` step: HDBSCAN, agglomerative (Ward) or DBSCAN (v1.4 S3) clusters from the AI pack
// (python_label_worker/cluster_job.py). The app writes the scaled columns of the complete rows to
// Parquet (id = rowid, fit = the row is one the clusters are found from: every row, or the train
// split's), the worker writes id, cluster and cluster_prob (HDBSCAN) or cluster_distance
// (agglomerative, DBSCAN), and the new version joins that file by rowid (QUESTIONS #59: the result is read
// from a Parquet copy, also on replay and in the exported code). Rows the worker did not get (a
// missing value) have no cluster; HDBSCAN and DBSCAN call the rows that fit no cluster "noise".
enum class PackClusterMethod { Hdbscan, Agglomerative, Dbscan };
const char* packClusterMethodId(PackClusterMethod m);  // "hdbscan", "agglomerative", "dbscan"
Result<PackClusterMethod> packClusterMethodFrom(const std::string& id);
inline constexpr const char* kSplitColumn = "split";
struct PackClusterSpec {
    PackClusterMethod method = PackClusterMethod::Hdbscan;
    std::vector<std::string> columns;
    std::vector<double> center, scale;  // one per column
    int k = 3;                          // agglomerative
    int minClusterSize = 0;             // HDBSCAN; 0 = 1% of the fitted rows, at least 5
    double eps = 0;                     // DBSCAN radius in scaled units; 0 = the k-distance knee (the dialog stores it)
    int minSamples = 0;                 // DBSCAN; 0 = 2 x the number of columns
    int seed = 42;
    bool trainOnly = false;             // fit on the rows of the split column's 'train' value
};
Status validatePackClusterSpec(const PackClusterSpec& spec, const DatasetInfo& base);
// COPY of id, fit, x0..x<p-1> (scaled) for the rows with a finite value in every column.
Result<std::string> packClusterInputCopySql(const PackClusterSpec& spec, const DatasetInfo& base, const std::filesystem::path& parquet);
// Every base row and column, then cluster and cluster_prob / cluster_distance from the worker's file.
Result<std::string> packClusterSelectSql(const PackClusterSpec& spec, const DatasetInfo& base, const std::filesystem::path& output);

}  // namespace eda::data::transform
