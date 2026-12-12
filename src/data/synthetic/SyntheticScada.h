#pragma once

// Deterministic synthetic wind-farm SCADA fixtures for tests and benchmarks.
//
// Determinism: values come from a SplitMix64 stream keyed by (seed, row, column),
// so a given (spec, row) always yields the same value independent of chunking
// and thread count. Values are rounded to 3 decimals so CSV/Parquet/table
// round-trips are exact and checksums are integers (no float-sum order effects).

#include <cstdint>
#include <filesystem>
#include <string>

#include "core/Status.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::synthetic {

struct ScadaSpec {
    std::uint64_t rows = 1'000'000;  // total SCADA rows (time-major: all turbines per timestamp)
    std::uint32_t turbines = 50;
    std::uint64_t seed = 42;
    double nullRate = 0.01;          // sensor dropouts in power_kw (and half that in ambient_temp)
    std::int64_t startEpochSec = 1704067200;  // 2024-01-01T00:00:00Z
    std::int64_t intervalSec = 600;           // 10-minute SCADA cadence
};

// Tables created (all in the connection's default schema):
// Integer columns are BIGINT: DuckDB infers BIGINT from CSV, so the CSV and Parquet exports share one schema.
//   <prefix>scada        rows: ts, turbine_id, turbine_name, wind_speed, power_kw, rotor_rpm,
//                         nacelle_dir, ambient_temp, status_code, curtailed
//   <prefix>scada_temps  ~98% of scada keys (2% deterministically missing): ts, turbine_id,
//                         gearbox_temp, generator_temp, grid_voltage
//   <prefix>met_mast     irregular timestamps (10 min cadence, logged 1-240 s before each slot, 1% gaps):
//                         mast_ts, mast_wind_speed, mast_wind_dir, air_density
//   <prefix>turbines     dimension table: turbine_id, turbine_name, model, capacity_kw, hub_height_m
Status generateAll(Connection& conn, const ScadaSpec& spec, const std::string& prefix = "",
                   const ExecuteOptions& exec = {});

struct ExportedFiles {
    std::filesystem::path scadaCsv, scadaParquet, tempsParquet, mastParquet, mastCsv, turbinesCsv;
};

// Writes the generated tables as CSV (header, comma) and Parquet (zstd).
Result<ExportedFiles> exportFiles(Connection& conn, const std::filesystem::path& dir, const std::string& baseName,
                                  const std::string& prefix = "", const ExecuteOptions& exec = {});

// End-to-end fixture creation in a scratch DuckDB file inside `dir` (removed
// afterwards, also on failure/cancellation): generateAll + exportFiles.
// `engine` supplies threads/memory limit; its path is ignored.
Result<ExportedFiles> generateFixtureFiles(const ScadaSpec& spec, const std::filesystem::path& dir,
                                           const std::string& baseName, const DatabaseConfig& engine = {},
                                           const ExecuteOptions& exec = {});

// Order-independent integer checksums over the SCADA schema. Identical across
// CSV, Parquet and imported tables when the round trip is lossless.
struct ScadaChecksum {
    std::int64_t rows = 0;
    std::int64_t sumWindMilli = 0;
    std::int64_t nonNullPower = 0;
    std::int64_t sumPowerMilli = 0;
    std::int64_t sumTurbineId = 0;
    std::int64_t sumEpochSec = 0;
    bool operator==(const ScadaChecksum&) const = default;
};
std::string toString(const ScadaChecksum& c);

Result<ScadaChecksum> scadaChecksum(Connection& conn, const std::string& relationSql, const ExecuteOptions& exec = {});

// Exposed for tests: the value generator itself.
double uniform01(std::uint64_t seed, std::uint64_t row, std::uint32_t column);

}  // namespace eda::data::synthetic
