#pragma once

// v1.5 Z2: approximate answers with a stated error, for tables too large for an exact answer in the plan the
// work planner chose (core/WorkPlanner.h). Every result says how it was made and its 95 % bounds, and
// label() writes it the way the app shows it: "≈ 41.2 (±0.3, 95 %; from a sample of 1,000,000 rows)".
//
//   distinctHll   HyperLogLog over ALL rows with 2^14 registers in SQL (one grouped pass, constant memory):
//                 relative standard error 1.04/128 = 0.81 %, so ±1.6 % at 95 %. DuckDB's own
//                 approx_count_distinct was off by up to 23 % in a check (2026-12-20), so it is not used for
//                 a number the user reads.
//   quantiles     DuckDB's approx_quantile (t-digest) over ALL rows; bound stated in ranks (percentile points).
//   sampleMean    mean of a reservoir sample, ±1.96 sd/sqrt(n) (finite-population corrected).
//   sampleShare   share of rows matching a condition in a sample, ±1.96 sqrt(p(1-p)/n) (Wilson for p near 0/1).
//   topValues     candidates from a reservoir sample, then their counts EXACT over all rows (one pass): only
//                 whether a rare value is missing from the list is approximate.

#include <cstdint>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::approx {

constexpr int kHllBits = 14;                 // 16,384 registers
constexpr double kHllRelError95 = 0.0162;    // 1.96 * 1.04 / 128
constexpr double kQuantileRankError = 0.005; // t-digest: within half a percentile point (checked in tests)

// v1.5 L1: DuckDB keeps every value of an exact quantile (quantile_cont, median) in memory that its memory limit
// does not count: 8 bytes per row and quantile, more while the threads' states merge. Measured 2026-12-22 on a
// 100M-row table: five medians by group +5.8 GB of private memory, one 95th percentile of text lengths +2.1 GB;
// approx_quantile (t-digest, bounded state) +0. Above kExactQuantileRows rows the t-digest is used and the
// number is shown as ≈ (±kQuantileRankError in ranks).
constexpr std::uint64_t kExactQuantileRows = 10'000'000;
inline bool exactQuantiles(std::uint64_t rows) { return rows <= kExactQuantileRows; }
// quantile_cont(x, q) while `rows` fit, else the t-digest; both as DOUBLE.
std::string quantileSql(const std::string& x, double q, std::uint64_t rows);
inline std::string medianSql(const std::string& x, std::uint64_t rows) { return quantileSql(x, 0.5, rows); }

struct Value {
    double value = 0, lo = 0, hi = 0;  // 95 % bounds (lo == hi == value when exact)
    bool exact = false;
    std::uint64_t sampleRows = 0;      // 0 = all rows were read
    std::string method;                // "HyperLogLog, 16,384 registers", "reservoir sample", ...
};

// "≈ 12,345 (±1.6 %, 95 %)", "≈ 41.2 (±0.3, 95 %; from a sample of 1,000,000 rows)" or "12,345" when exact.
std::string label(const Value& v, int decimals = 0);

// SQL of the HLL estimate of DISTINCT expr over relation (no NULLs counted). One grouped pass.
std::string distinctHllSql(const std::string& relation, const std::string& expr);
Result<Value> distinctHll(Connection& conn, const std::string& relation, const std::string& expr, const ExecuteOptions& exec = {});
Result<Value> distinctExact(Connection& conn, const std::string& relation, const std::string& expr, const ExecuteOptions& exec = {});

Result<std::vector<Value>> quantiles(Connection& conn, const std::string& relation, const std::string& expr,
                                     const std::vector<double>& qs, const ExecuteOptions& exec = {});

Result<Value> sampleMean(Connection& conn, const std::string& relation, const std::string& expr, std::uint64_t sampleRows,
                         std::uint64_t seed = 42, const ExecuteOptions& exec = {});
Result<Value> sampleShare(Connection& conn, const std::string& relation, const std::string& condition, std::uint64_t sampleRows,
                          std::uint64_t seed = 42, const ExecuteOptions& exec = {});

struct TopValue {
    std::string value;
    std::uint64_t rows = 0;  // exact
};
Result<std::vector<TopValue>> topValues(Connection& conn, const std::string& relation, const std::string& expr, int k,
                                        std::uint64_t sampleRows, std::uint64_t seed = 42, const ExecuteOptions& exec = {});

}  // namespace eda::data::approx
