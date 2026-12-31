#include "data/transform/Sample.h"

#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {

Result<std::string> sampleSelectSql(std::uint64_t rows, std::uint64_t seed, const DatasetInfo& base) {
    if (rows == 0 || rows > kMaxSampleRows) return Status(ErrorCode::InvalidArgument, "rows.sample: the sample size must be 1 to 100,000,000 rows");
    if (base.columns.empty()) return Status(ErrorCode::InvalidArgument, "rows.sample: the dataset has no columns");
    std::string cols;
    for (const auto& c : base.columns) cols += quoteIdentifier(c.name) + ", ";
    return "SELECT * FROM " + base.relation + " ORDER BY hash(" + cols + std::to_string(seed) + "::UBIGINT) LIMIT " + std::to_string(rows);
}

}  // namespace eda::data::transform
