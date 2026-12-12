#pragma once
// The built-in sample datasets: synthetic (no licence, no real people or companies), the same on
// every PC for the same seed, and with known problems so that the data checks find something:
//  * Customers: a mixed table (numbers, categories, a date, missing values) with the target `outcome`;
//  * Sensors: several machines, one row every 10 minutes;
//  * Tickets: short support texts.
// Qt-free; run inside a job.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "data/duckdb/DuckDb.h"

namespace eda::data::samples {

enum class Sample { Customers, Sensors, Tickets };
const std::vector<Sample>& allSamples();
const char* fileStem(Sample sample);    // sample_customers, sample_sensors, sample_tickets
std::uint64_t rowCount(Sample sample);  // of the sample with its default size

struct SensorSpec {
    std::uint64_t rows = 36288;  // 6 machines x 42 days; the faults below change it a little
    std::uint32_t machines = 6;
    std::uint64_t seed = 42;
};

// The SELECT that produces a sample.
std::string sampleSql(Sample sample);
std::string sensorSql(const SensorSpec& spec);

// Runs `select` in its own in-memory database and writes a .csv or .parquet file (by extension).
Status writeFile(const std::string& select, const std::filesystem::path& file, const DatabaseConfig& engine, const ExecuteOptions& exec = {});

}  // namespace eda::data::samples
