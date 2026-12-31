#pragma once

// v1.5 Z1/Z1b: before a heavy operation, estimate its time, peak memory and spill on this PC and choose a plan:
// exact in memory -> exact, spilling to disk -> exact, in batches -> approximate from a sample.
//
// The cost model is fitted to measured runs (docs/SCALE.md, the feature bench): seconds per million rows on the
// 8 GB laptop profile (DuckDB 2 threads, 3 GiB, data on a hard disk), scaled by the columns and the threads.
// Peak memory is the part of an operation's working set DuckDB cannot spill. A pure function: unit-tested
// with made-up machines; the coefficients are in WorkPlanner.cpp next to the runs they come from.

#include <cstdint>
#include <string>
#include <vector>

#include "core/HostInfo.h"

namespace eda::plan {

enum class Op {
    Import,         // a file into a table
    ColumnProfile,  // the Data page summary
    QualityChecks,  // the Suggestions panel's data checks
    Audit,          // the full audit (runs the checks too)
    Chart,          // one chart (DuckDB aggregate)
    Dashboard,      // a dashboard page of tiles
    Compare,        // drift between two versions
    KMeans,         // core clusters, every row assigned
    PackFit,        // AI pack clusters / anomalies / map: fit on a sample, assign the rest
    TextGroups,     // AI pack text grouping (rows = texts)
};
const char* opName(Op op);  // "quality checks", ...

enum class Plan { InMemory, Spill, Batches, Sample };
const char* planName(Plan p);  // "exact in memory", "exact, spilling to disk", "exact, in batches", "approximate from a sample"

struct Shape {
    std::uint64_t rows = 0;
    int columns = 0;
    std::uint64_t largestGroupRows = 0;  // rows of the largest entity (0 = no entity: one series)
    bool sourceIsText = false;           // CSV or Excel source (Convert first is worth offering)
};

struct Machine {
    int threads = 2;
    std::uint64_t memoryLimitBytes = 0;  // DuckDB's limit (0 = not known: memory never asks first)
    std::uint64_t spillFreeBytes = 0;    // the cap DuckDB may spill (spillCapBytes)
    DiskKind spillDisk = DiskKind::Unknown;
    PowerInfo power;
};

struct Estimate {
    Op op = Op::Chart;
    Plan plan = Plan::InMemory;
    double seconds = 0;
    std::uint64_t peakBytes = 0;    // non-spillable working memory of the exact plan
    std::uint64_t spillBytes = 0;   // what the exact plan writes to disk
    std::uint64_t sampleRows = 0;   // Plan::Sample
    std::uint64_t batchRows = 0;    // Plan::Batches
    bool askFirst = false;          // over 30 s, or over 70 % of the memory limit: the Z1b dialog
    bool diskTooSmall = false;      // the exact plan needs more spill than the drive allows
    std::string summary;            // "exact, spilling to disk · about 12 min · about 5.1 GB on disk"
};

Estimate estimate(Op op, const Shape& shape, const Machine& machine);

// Machine from the profile's engine settings and the probed spill drive.
Machine machineFor(int threads, std::uint64_t memoryLimitBytes, const DriveInfo& spill, const PowerInfo& power);

// v1.5 Z1b: the long-job dialog. What to offer and which choice to preselect for an operation that asks first.
enum class Choice { Quick, Background, Smaller, Convert, Cancel };
struct Advice {
    Choice preselected = Choice::Background;
    bool quick = true;     // a quick answer from a sample (not for imports)
    bool convert = false;  // a text file read in place: copy it into the workspace first
    std::uint64_t quickRows = 0;   // the sample size of the quick answer (aims at about 10 s)
    double quickSeconds = 0;
    std::vector<std::string> warnings;  // battery, battery saver, little disk space
};
// Quick is preselected when the exact plan cannot run (Plan::Sample, too little disk) or would run over
// 10 minutes on battery; otherwise the exact run in the background.
Advice advise(const Estimate& e, const Shape& shape, const Machine& machine);
// Whether to show the dialog: the estimate asks first and is not under the user's "don't ask for jobs under
// N minutes" (0 = always ask). Too little disk always asks.
bool shouldAsk(const Estimate& e, double dontAskUnderMinutes);

std::string formatDuration(double seconds);  // "under 1 s", "40 s", "12 min", "1.5 h"
std::string formatSize(std::uint64_t bytes);  // "800 MB", "5.1 GB"

}  // namespace eda::plan
