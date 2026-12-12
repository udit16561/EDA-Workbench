#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/duckdb/DuckDb.h"
#include "data/synthetic/SyntheticScada.h"

namespace eda::bench {

struct BenchContext {
    data::Connection* conn = nullptr;
    std::shared_ptr<data::Database> db;
    data::synthetic::ExportedFiles files;
    std::uint64_t rows = 0;
    std::filesystem::path workDir;
};

// Result of one timed repetition. `check` is a correctness value (checksum,
// row count) recorded beside the timing; `items` (rows) and `bytes` feed the
// throughput columns.
struct Measurement {
    std::string check;
    std::uint64_t items = 0;
    std::uint64_t bytes = 0;
    double reportedMs = -1.0;  // if >= 0, overrides wall time (e.g. measured cancel latency)
};

struct Scenario {
    std::string id;
    std::string group;        // load | scan | select | filter | aggregate | merge | preview | arrow | cancel
    std::string description;
    bool quick = false;       // part of the quick (CI / perf-regression) suite
    int threads = 0;          // 0 = suite default
    std::string consistencyKey;  // scenarios sharing a key must produce identical `check`
    std::function<Status(BenchContext&)> setup;           // untimed, once per process
    std::function<Result<Measurement>(BenchContext&)> run; // timed
    std::function<Status(BenchContext&)> afterRep;        // untimed, after each repetition
};

const std::vector<Scenario>& allScenarios();

}  // namespace eda::bench
