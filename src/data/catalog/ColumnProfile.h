#pragma once
// Column header cards (Phase 1): per column the type, missing share and a small histogram.
// Null counts come from one full aggregate over the dataset; histograms (numeric and time
// columns) and distinct counts come from a sample of at most `sampleRows` rows (DuckDB
// reservoir sample), so the cost is bounded on 5M-row datasets. Run inside a job.

#include <cstdint>
#include <string>
#include <vector>

#include "data/catalog/DatasetCatalog.h"

namespace eda::data {

struct ColumnProfile {
    std::string name;
    std::string type;          // DuckDB type
    std::uint64_t nulls = 0;   // full count
    double nullShare = 0.0;    // nulls / rows
    std::vector<std::uint64_t> histogram;  // empty for text/boolean columns
    std::string min, max;      // as text (numeric/time columns)
    bool minMaxExact = false;  // v1.5 Z1: min/max of all rows (full scan or Parquet metadata), not of the sample
    // v1.5 Z2: exact when the table is small; for a sampled table first the sample's estimate (distinctLo = 0), then,
    // after countDistinctOfAllRows, HyperLogLog over all rows within [distinctLo, distinctHi] (95 %)
    std::uint64_t distinct = 0;
    std::uint64_t distinctLo = 0, distinctHi = 0;
    bool distinctExact = false;
    // VARCHAR columns (Phase U): average characters and words per non-empty value, over the
    // sample, and whether the column looks like free text (messages, notes, work orders) rather
    // than a category or an id: see looksLikeFreeText.
    double avgLength = 0.0;
    double avgWords = 0.0;
    bool looksLikeText = false;
};

// Free text = on average at least 12 characters and 2.5 words, and at least 10 different values
// (a site name repeated on every row is a category, not text). The user confirms by marking the
// column as text; nothing uses it before that.
bool looksLikeFreeText(double avgLength, double avgWords, std::uint64_t distinct);

struct ColumnProfiles {
    std::uint64_t rows = 0;
    std::uint64_t sampledRows = 0;  // rows the histograms were built from
    bool sampled = false;
    bool distinctOfAllRows = false;  // v1.5 Z2: distinct counts are of all rows (exact, or HyperLogLog after the refinement)
    std::vector<ColumnProfile> columns;
};

// Every column after the first 1,000 gets only its missing values, because each detailed column costs
// queries of its own. A warning for the Problems panel; empty for fewer columns.
inline constexpr std::size_t kMaxProfiledColumns = 1000;
std::string manyColumnsWarning(std::size_t columns);

Result<ColumnProfiles> profileColumns(Connection& conn, const DatasetInfo& info, int bins = 16,
                                      std::uint64_t sampleRows = 100000, const ExecuteOptions& exec = {});

// v1.5 Z2 (progressive): the second step for a sampled table: HyperLogLog distinct counts over all rows, one
// scan per column (about 5 s per column at 100M rows on the laptop profile), replacing the sample's estimates.
Status countDistinctOfAllRows(Connection& conn, const DatasetInfo& info, ColumnProfiles& profiles, const ExecuteOptions& exec = {});

}  // namespace eda::data
