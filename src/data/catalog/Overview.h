#pragma once
// Dataset overview statistics for the Overview page tiles: one aggregate query in DuckDB
// (row count, non-null count per column, time span of the first timestamp column).
// Run inside a job; the GUI receives only these numbers.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "data/catalog/DatasetCatalog.h"

namespace eda::data {

struct DatasetOverview {
    std::uint64_t rows = 0;
    std::vector<std::string> columns;
    std::vector<double> completeness;  // per column, non-null share 0..1
    std::string timeColumn;            // first TIMESTAMP/DATE column, empty if none
    std::string timeMin, timeMax;      // ISO text
    double overallCompleteness = 0.0;  // mean of `completeness`
};

Result<DatasetOverview> datasetOverview(Connection& conn, const DatasetInfo& info, const ExecuteOptions& exec = {});

}  // namespace eda::data
