#pragma once

// Phase 0 interchange proof: Arrow buffers -> Eigen (zero-copy Map where the
// chunk is dense) -> numerically stable summary. Full descriptive statistics
// are Phase 4; this exists to validate the Arrow -> Eigen leg of the data path
// against DuckDB's own aggregates.

#include <arrow/api.h>

#include <cstdint>

#include "core/Status.h"

namespace eda::analytics {

struct NumericSummary {
    std::int64_t count = 0;   // finite values used
    std::int64_t nulls = 0;   // SQL NULL (Arrow validity bit unset)
    std::int64_t nans = 0;    // IEEE NaN, counted separately from NULL, excluded from moments
    std::int64_t infs = 0;    // +/-inf, counted separately, excluded from moments
    double mean = 0.0;
    double varianceSample = 0.0;  // n-1 denominator; 0 when count < 2
    double min = 0.0;
    double max = 0.0;
    std::int64_t zeroCopyChunks = 0;  // chunks mapped without copying
    std::int64_t copiedChunks = 0;    // chunks compacted because of nulls/NaN/inf or non-double type
};

// Supported Arrow types: double, float, int8..int64, uint8..uint64.
Result<NumericSummary> summarize(const arrow::ChunkedArray& column);

}  // namespace eda::analytics
