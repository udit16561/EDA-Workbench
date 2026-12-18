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
#include <utility>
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

// v1.2 U5: the text of a web shop's application log for Discover > Logs (not a table: it is read by the
// log import). `entries` entries one day long, about 2 % of them errors with a stack trace, eight
// message templates and two rare ones. The same text for the same seed.
std::string appLogText(std::uint32_t entries = 2000, std::uint64_t seed = 7);
// v1.2 U7: three short documents of a made-up web shop (Markdown and text: headings, paragraphs, dates,
// amounts, order numbers) for Discover > Text > "Try with sample documents" (read by the documents
// import as chunks). File name and text.
std::vector<std::pair<std::string, std::string>> documentFiles();

// Runs `select` in its own in-memory database and writes a .csv or .parquet file (by extension).
Status writeFile(const std::string& select, const std::filesystem::path& file, const DatabaseConfig& engine, const ExecuteOptions& exec = {});

}  // namespace eda::data::samples
