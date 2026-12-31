#pragma once
// v1.5 Z1b: the `rows.sample` recipe step ("Make it smaller"): a fixed-size random sample of the rows as a new
// dataset version. The rows are chosen by a seeded hash of all their values (ORDER BY hash(...) LIMIT n), so a
// replay picks the same rows whatever the thread count, and DuckDB keeps only n rows in memory (a top-n heap).
// Identical rows hash alike, so the sample can hold one of several copies more than once only if the data does.

#include <cstdint>
#include <string>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"

namespace eda::data::transform {

inline constexpr std::uint64_t kMaxSampleRows = 100'000'000;

Result<std::string> sampleSelectSql(std::uint64_t rows, std::uint64_t seed, const DatasetInfo& base);

}  // namespace eda::data::transform
