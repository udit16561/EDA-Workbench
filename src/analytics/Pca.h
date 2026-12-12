#pragma once
// v1.3a: principal component analysis. DuckDB computes the means and covariances over the complete
// rows (all of them, no sample); Eigen decomposes the small matrix. pcaSpec() turns the result into
// the numbers of a pca.scores step (data/transform/Pca.h). Qt-free; run inside a job.

#include <cstdint>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/transform/Pca.h"

namespace eda::analytics {

struct PcaFit {
    std::vector<std::string> columns;  // without the constant columns
    bool standardized = true;
    std::uint64_t rows = 0, usedRows = 0;  // used: no missing, NaN or infinite value in `columns`
    std::vector<double> mean, sd;
    // Components, the largest variance first; `share` is of the total variance. Directions without
    // any variance (a column that only repeats others) are not listed.
    std::vector<double> variance, share;
    std::vector<std::vector<double>> weights;       // unit length; the largest weight is positive
    std::vector<std::vector<double>> correlations;  // per component: its correlation with every column
    std::size_t suggested = 0;                      // components that keep 80% of the variance (2 to 10)
    std::vector<std::string> warnings;
};

Result<PcaFit> fitPca(data::Connection& conn, const data::DatasetInfo& base, const std::vector<std::string>& columns, bool standardize,
                      const data::ExecuteOptions& exec = {});
// The step's numbers for the first `components` components.
data::transform::PcaSpec pcaSpec(const PcaFit& fit, std::size_t components);

}  // namespace eda::analytics
