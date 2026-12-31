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

enum class Sample { Customers, Sensors, Tickets, RetailSales, Subscriptions, MachineFailures, LabExperiment, StudentResults, ClinicVisits, ItLogs };
const std::vector<Sample>& allSamples();  // the three with known problems (File > Try a sample dataset)
// v1.5 L2: clean samples with planted effects for the analyst (Answer > Try a sample), seven domains:
//  * Retail sales: Electronics and Store C lead the revenue, December doubles, online grows through the year,
//    a higher discount goes with more units;
//  * Subscriptions: support tickets and the basic plan drive churn, the app keeps customers, premium stays
//    longer (tenure_months with churned), refund_issued is only known after churn (leakage);
//  * Machine failures: Line 3 fails most, vibration rises in the 10 days before a failure (time to failure);
//  * Lab experiment: additive_A raises the yield by 5 points, additive_B does nothing, batch B3 is 4 lower;
//  * Student results: study hours drive the final score, tutoring adds 4 points inside every school but
//    looks worse overall (it goes to the weaker schools: Simpson's paradox);
//  * Clinic visits: the new treatment shortens recovery by 3 days, Clinic D waits longest, 70+ are
//    readmitted more, winter has more visits;
//  * IT logs: payments and host-07 fail most, search is slow on day 5 from 14:00 to 16:00.
const std::vector<Sample>& analystSamples();
const char* fileStem(Sample sample);    // sample_customers, sample_sensors, sample_tickets, sample_retail_sales, ...
const char* sampleTitle(Sample sample);  // "Retail sales"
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
