#pragma once

// End-to-end native <-> worker integration check, used by the application
// (Jobs & Diagnostics -> "Run worker integration check", and the
// `EDAWorkbench --worker-check <report.json>` command line) and by tests.
//
// 1. Generates a deterministic 20,000-row SCADA table in DuckDB.
// 2. Exports it natively to Arrow IPC (DuckDB -> Arrow bridge) and Parquet.
// 3. Runs two worker jobs through WorkerClient:
//    - regression of power on wind/rpm/temperature (LightGBM, Arrow IPC input),
//    - classification of curtailment (XGBoost, Parquet input),
//    both with a chronological train/validation split.
// 4. Checks the validated results (beats the naive baseline, train < validation in time).

#include <memory>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Progress.h"
#include "data/duckdb/DuckDb.h"
#include "workers/WorkerClient.h"

namespace eda::workers {

struct WorkerCheckStep {
    std::string name;
    bool passed = false;
    std::string detail;
};

struct WorkerCheckReport {
    bool passed = false;
    std::vector<WorkerCheckStep> steps;
    std::vector<WorkerResult> jobs;
    double totalMs = 0;
    std::string toJson() const;  // compact machine-readable summary
};

Result<WorkerCheckReport> runWorkerIntegrationCheck(const std::shared_ptr<data::Database>& db, const WorkerConfig& config,
                                                    const CancellationToken* token = nullptr, const ProgressFn& progress = {});

}  // namespace eda::workers
