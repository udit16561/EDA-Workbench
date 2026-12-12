#pragma once
// Internal to eda_analytics: reads small DuckDB results for the statistics engines (StatEngine,
// Drift). Not part of the library's interface.

#include <string>
#include <vector>

#include "data/duckdb/DuckDb.h"

namespace eda::analytics::stats::detail {

// Rows whose first `keys` columns are VARCHAR and the rest DOUBLE (NULL -> NaN).
struct Row {
    std::vector<std::string> k;
    std::vector<double> v;
};
Result<std::vector<Row>> fetch(data::Connection& conn, const std::string& sql, std::size_t keys, const data::ExecuteOptions& exec);

}  // namespace eda::analytics::stats::detail
