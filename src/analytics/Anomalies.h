#pragma once
// v1.2 U2: unusual rows without labels, in the core app (no AI pack). DuckDB computes the scaling over
// the complete rows (all of them, or the train split only), the correlations for the Mahalanobis
// distance, and the threshold: the (1 - contamination) quantile of the scores of those rows. Eigen
// inverts the correlation matrix. fitAnomalies() gives the numbers of an anomaly.assign step
// (data/transform/Anomalies.h). profileAnomalies() gives the card: the most unusual rows and, for each,
// the columns that make it unusual (the largest robust z of its values). Qt-free; run inside a job.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/transform/Anomalies.h"

namespace eda::analytics {

struct AnomalyFitOptions {
    std::vector<std::string> columns;
    data::transform::AnomalyMethod method = data::transform::AnomalyMethod::RobustZ;
    double contamination = 0.01;  // the share of the fitted rows flagged
    std::string trainColumn;      // a split column: fit on its 'train' rows only; empty = all rows
};

struct AnomalyFit {
    data::transform::AnomalySpec spec;
    bool trainOnly = false;
    std::uint64_t rows = 0, usedRows = 0;  // used: the complete rows the fit is made on
    std::uint64_t flagged = 0;             // of the used rows, above the threshold
    std::vector<std::string> warnings;
};

Result<AnomalyFit> fitAnomalies(data::Connection& conn, const data::DatasetInfo& base, const AnomalyFitOptions& options,
                                const data::ExecuteOptions& exec = {});

// The card of a dataset with anomaly_score and is_anomaly (core or AI pack).
struct AnomalyProfile {
    struct Reason {
        std::string column;
        double value = 0, z = 0;  // z: (value - median) / robust scale over the scored rows
    };
    struct Row {
        std::uint64_t rowid = 0;
        double score = 0;
        bool flagged = false;
        std::vector<Reason> reasons;  // the largest |z| first, at most 3
    };
    std::uint64_t rows = 0, scored = 0, flagged = 0;
    std::vector<Row> top;  // the highest scores first
};
Result<AnomalyProfile> profileAnomalies(data::Connection& conn, const data::DatasetInfo& scored, const std::vector<std::string>& columns,
                                        std::size_t topN = 20, const data::ExecuteOptions& exec = {});

}  // namespace eda::analytics
