#pragma once

#include <string>

#include "analytics/NumericSummary.h"
#include "core/Status.h"
#include "data/duckdb/DuckDb.h"

namespace eda::analytics {

struct SqlReference {
    double count = 0, mean = 0, varianceSample = 0, min = 0, max = 0;
};

struct ColumnSummaryReport {
    NumericSummary native;   // DuckDB -> Arrow -> Eigen
    SqlReference reference;  // DuckDB aggregates over the same finite values
    double fetchArrowMs = 0, eigenMs = 0, sqlMs = 0;
    std::int64_t arrowBytes = 0;
    double maxRelativeDifference() const;  // across mean/variance/min/max
};

// Runs the interchange proof on one column of `relation`.
Result<ColumnSummaryReport> summarizeColumn(data::Connection& conn, const std::string& relation,
                                            const std::string& column, const data::ExecuteOptions& exec = {});

}  // namespace eda::analytics
