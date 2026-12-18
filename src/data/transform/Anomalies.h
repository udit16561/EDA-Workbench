#pragma once
// v1.2 U2: the `anomaly.assign` recipe step. Every row gets an anomaly score from a stored fit and is
// flagged when the score is above the stored threshold (the (1 - contamination) quantile of the fitted
// rows' scores, so about that share of them is flagged). The columns are scaled first:
// z = (value - center) / scale.
//   robust z:    center = median, scale = 1.4826 x median absolute deviation (the standard deviation
//                when half the rows share one value); score = the largest |z| of the row;
//   Mahalanobis: center = mean, scale = standard deviation, plus the inverse of the correlation matrix
//                (`precision`); score = sqrt(z' P z), which also sees rows whose combination is unusual.
// The numbers are fitted once (analytics/Anomalies.h) and stored in the step as 17-digit text, so a
// replay or `--run` scores new rows the same way and never fits again. A row with a missing, NaN or
// infinite value in one of the columns gets no score and no flag (NULL). Adds `anomaly_score` (DOUBLE)
// and `is_anomaly` (BOOLEAN). Qt-free.

#include <filesystem>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"

namespace eda::data::transform {

inline constexpr std::size_t kMaxAnomalyColumns = 50;
inline constexpr double kMinContamination = 0.001, kMaxContamination = 0.2;

enum class AnomalyMethod { RobustZ, Mahalanobis };
const char* anomalyMethodId(AnomalyMethod m);  // "robust_z", "mahalanobis"
Result<AnomalyMethod> anomalyMethodFrom(const std::string& id);

struct AnomalySpec {
    AnomalyMethod method = AnomalyMethod::RobustZ;
    std::vector<std::string> columns;
    std::vector<double> center, scale;           // one per column
    std::vector<std::vector<double>> precision;  // Mahalanobis: p x p, symmetric
    double threshold = 0;                        // a score above it is an anomaly
    double contamination = 0.01;                 // the share the threshold was set for (shown, not used)
};

// The column choice alone (1 to kMaxAnomalyColumns different number columns of the dataset).
Status validateAnomalyColumns(const std::vector<std::string>& columns, const DatasetInfo& base);
// Also the stored numbers (a recipe can come from anyone) and the new names.
Status validateAnomalySpec(const AnomalySpec& spec, const DatasetInfo& base);
// The row's scaled values as a DuckDB list [z1, .., zp], NULL when one is missing or not finite.
std::string anomalyZListSql(const AnomalySpec& spec);
// The score of the list `z` (an expression giving anomalyZListSql's list).
std::string anomalyScoreOfListSql(const AnomalySpec& spec, const std::string& z);
// Every base row and column, then anomaly_score and is_anomaly.
Result<std::string> anomalySelectSql(const AnomalySpec& spec, const DatasetInfo& base);

// ---- the `anomaly.pack` step: Isolation Forest or Local Outlier Factor from the AI pack
// (python_label_worker/anomaly_job.py). As cluster.pack: the app writes the scaled complete rows with a
// fit flag to Parquet, the worker writes id, anomaly_score and is_anomaly, the new version joins that
// file by rowid (also on replay and in the exported code, QUESTIONS #59).
enum class PackAnomalyMethod { IsolationForest, Lof };
const char* packAnomalyMethodId(PackAnomalyMethod m);  // "isolation_forest", "lof"
Result<PackAnomalyMethod> packAnomalyMethodFrom(const std::string& id);
struct PackAnomalySpec {
    PackAnomalyMethod method = PackAnomalyMethod::IsolationForest;
    std::vector<std::string> columns;
    std::vector<double> center, scale;  // one per column (the robust scaling of the core fit)
    double contamination = 0.01;
    int seed = 42;
    bool trainOnly = false;  // fit on the rows of the split column's 'train' value
};
Status validatePackAnomalySpec(const PackAnomalySpec& spec, const DatasetInfo& base);
Result<std::string> packAnomalyInputCopySql(const PackAnomalySpec& spec, const DatasetInfo& base, const std::filesystem::path& parquet);
Result<std::string> packAnomalySelectSql(const PackAnomalySpec& spec, const DatasetInfo& base, const std::filesystem::path& output);

}  // namespace eda::data::transform
