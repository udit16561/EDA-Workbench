#pragma once
// Energy pack (ADR-015): the optional domain pack for energy production data. Everything specific to
// that domain lives here: column detection, rated-power checks, speed limits, the production plateau
// and the default power-curve columns. Off by default; switched on in Project settings > Domain packs.
// Qt-free; run inside a job.

#include <string>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::rules {

struct RuleRun;

namespace energy {

struct Settings {
    bool enabled = false;
    double ratedKw = 0;      // 0 = estimate from the data (99.9th percentile of power)
    double cutInWind = 3.0;  // m/s
    // Columns chosen by the user; an empty name, or one the dataset does not have, is detected.
    std::string wind, power, direction, status;
};

struct Columns {
    std::string wind, power, direction, status;
};
// Empty names when the pack is off.
Columns columns(const DatasetInfo& info, const Settings& settings);

const std::vector<std::string>& ruleKinds();  // power_above_rated, power_without_wind

// Adds the pack's findings (and reasons why a rule could not run) to `out`; nothing when it is off.
Status run(Connection& conn, const DatasetInfo& info, const Settings& settings, RuleRun& out, const ExecuteOptions& exec);

// Plausible limits for a column, from its name; false when the pack has none (or is off).
bool limits(const std::string& column, const Settings& settings, double& lo, double& hi, std::string& why);

}  // namespace energy
}  // namespace eda::data::rules
