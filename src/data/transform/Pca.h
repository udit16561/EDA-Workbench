#pragma once
// v1.3a: the `pca.scores` recipe step. Every row gets its position on the first principal
// components (pc1, pc2, ...): the sum over the columns of (value - center) / scale * weight. The
// numbers are fitted once (analytics/Pca.h) and stored in the step, so a replay on other data
// applies the same projection and never fits again. A row with a missing, NaN or infinite value in
// one of the columns gets no scores (NULL); nothing is filled in and no row is removed. Qt-free.

#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"

namespace eda::data::transform {

inline constexpr std::size_t kMaxPcaColumns = 50;

struct PcaSpec {
    std::vector<std::string> columns;
    std::vector<double> center, scale;         // one per column; scale is 1 without a common scale
    std::vector<std::vector<double>> weights;  // per component: one weight per column
};

bool isPcaColumnType(const std::string& type);  // number columns
// The column choice alone (2 to kMaxPcaColumns different number columns of the dataset).
Status validatePcaColumns(const std::vector<std::string>& columns, const DatasetInfo& base);
// Also the stored numbers, because a recipe can come from anyone, and the new names pc1, pc2, ...
Status validatePcaSpec(const PcaSpec& spec, const DatasetInfo& base);
// Every base row and column, then pc1, pc2, ...
Result<std::string> pcaSelectSql(const PcaSpec& spec, const DatasetInfo& base);

}  // namespace eda::data::transform
