#include "core/WorkPlanner.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace eda::plan {

namespace {

constexpr double kRefThreads = 2.0;     // the 8 GB laptop profile the coefficients were measured on
constexpr double kRefColumns = 8.0;     // the machine sensors table of the scale runs
constexpr double kThreadExponent = 0.8; // more threads help, not linearly (DuckDB scans, shared disk)
constexpr double kBytesPerCell = 10.0;  // DuckDB's working copy of one value (hash tables, sort keys)

struct Cost {
    double secPerMillion;    // exact, everything in memory, 8 columns, 2 threads
    double spillFactor;      // slower when the working copy does not fit and spills (hard disk)
    double pinnedPerRow;     // bytes per row of the largest group DuckDB cannot spill (windows, model state)
    bool perGroup;           // pinnedPerRow applies to the largest group, not to all rows
    bool batchable;          // the exact result can be built in batches
    bool sampleable;         // an approximate answer from a sample is offered
    double rowExponent = 1;  // time grows as rows^exponent (text grouping: neighbours of neighbours)
};

// Fitted to docs/SCALE.md (2026-12-19/20, low-spec profile, hard disk) and the v1.5 Z1 runs at 10M rows on a
// database file: e.g. quality checks 62 s at 10M (6.2 s per million), 12 min at 50M once spilling (x2);
// k-means 15.7 s at 10M and out of memory at 1B rows within 3 GiB (about 3 bytes per row held).
Cost costOf(Op op) {
    switch (op) {
        case Op::Import: return {0.4, 1.5, 0, false, false, false};
        case Op::ColumnProfile: return {0.1, 8.0, 0, false, false, true};
        case Op::QualityChecks: return {6.2, 2.0, 192, true, true, true};
        case Op::Audit: return {6.8, 2.0, 192, true, true, true};
        case Op::Chart: return {0.03, 4.0, 0, false, false, true};
        case Op::Dashboard: return {0.55, 2.0, 0, false, false, true};
        case Op::Compare: return {1.0, 2.4, 0, false, false, true};
        case Op::KMeans: return {1.6, 1.6, 3, false, true, true};
        case Op::PackFit: return {0.5, 1.0, 0, false, false, true};
        // text grouping (workstation, 32 threads): 100k texts 302 s, 500k 3,057 s, 1M 10,393 s: rows^1.53
        case Op::TextGroups: return {93900, 1.0, 0, false, false, true, 1.53};
    }
    return {1, 1, 0, false, false, false};
}

}  // namespace

const char* opName(Op op) {
    switch (op) {
        case Op::Import: return "import";
        case Op::ColumnProfile: return "column profile";
        case Op::QualityChecks: return "quality checks";
        case Op::Audit: return "full audit";
        case Op::Chart: return "chart";
        case Op::Dashboard: return "dashboard";
        case Op::Compare: return "compare";
        case Op::KMeans: return "clusters (k-means)";
        case Op::PackFit: return "AI pack model";
        case Op::TextGroups: return "text grouping";
    }
    return "operation";
}

const char* planName(Plan p) {
    switch (p) {
        case Plan::InMemory: return "exact in memory";
        case Plan::Spill: return "exact, spilling to disk";
        case Plan::Batches: return "exact, in batches";
        case Plan::Sample: return "approximate from a sample";
    }
    return "";
}

std::string formatDuration(double s) {
    char buf[32];
    if (s < 1) return "under 1 s";
    if (s < 90) std::snprintf(buf, sizeof buf, "%.0f s", s);
    else if (s < 90 * 60) std::snprintf(buf, sizeof buf, "%.0f min", s / 60);
    else std::snprintf(buf, sizeof buf, "%.1f h", s / 3600);
    return buf;
}

std::string formatSize(std::uint64_t b) {
    char buf[32];
    const double gb = double(b) / 1e9;
    if (gb >= 1) std::snprintf(buf, sizeof buf, "%.1f GB", gb);
    else std::snprintf(buf, sizeof buf, "%.0f MB", std::max(1.0, double(b) / 1e6));
    return buf;
}

Machine machineFor(int threads, std::uint64_t memoryLimitBytes, const DriveInfo& spill, const PowerInfo& power) {
    Machine m;
    m.threads = std::max(1, threads);
    m.memoryLimitBytes = memoryLimitBytes;
    m.spillFreeBytes = spillCapBytes(spill);
    m.spillDisk = spill.kind;
    m.power = power;
    return m;
}

Estimate estimate(Op op, const Shape& shape, const Machine& m) {
    const Cost c = costOf(op);
    Estimate e;
    e.op = op;
    const double millions = double(shape.rows) / 1e6;
    const double cols = std::max(1, shape.columns);
    const double widthFactor = op == Op::TextGroups ? 1.0 : std::max(0.25, cols / kRefColumns);
    const double threadFactor = std::pow(kRefThreads / std::max(1, m.threads), kThreadExponent);
    const double working = double(shape.rows) * cols * kBytesPerCell;  // DuckDB's working copy
    // 0 = no limit known (tests, tools): memory is not a reason to spill or to ask
    const double limit = m.memoryLimitBytes ? double(m.memoryLimitBytes) : 1e300;
    const bool spills = op != Op::TextGroups && op != Op::PackFit && working > limit;
    e.seconds = c.secPerMillion * std::pow(millions, c.rowExponent) * widthFactor * threadFactor * (spills ? c.spillFactor : 1.0);
    if (op == Op::PackFit) e.seconds += 30;  // fit on at most 50,000 rows, then the rest are assigned
    const std::uint64_t pinnedRows = c.perGroup && shape.largestGroupRows ? shape.largestGroupRows : shape.rows;
    e.peakBytes = std::uint64_t(c.pinnedPerRow * double(pinnedRows));
    e.spillBytes = spills ? std::uint64_t(working - limit) : 0;
    e.diskTooSmall = e.spillBytes > m.spillFreeBytes;

    // the plan: exact while the pinned part fits in 70 % of the limit and the disk takes the rest
    const bool pinnedFits = double(e.peakBytes) <= 0.7 * limit;
    if (op == Op::PackFit) {
        e.plan = Plan::Sample;
        e.sampleRows = std::min<std::uint64_t>(shape.rows, 50000);
    } else if (pinnedFits && !e.diskTooSmall) {
        e.plan = spills ? Plan::Spill : Plan::InMemory;
    } else if (c.batchable && c.pinnedPerRow > 0) {
        e.plan = Plan::Batches;
        e.batchRows = std::max<std::uint64_t>(100000, std::uint64_t(0.5 * limit / c.pinnedPerRow));
    } else if (c.sampleable) {
        e.plan = Plan::Sample;
        e.sampleRows = std::min<std::uint64_t>(shape.rows, 1000000);
    } else {
        e.plan = spills ? Plan::Spill : Plan::InMemory;
    }
    e.askFirst = e.seconds > 30 || double(e.peakBytes) > 0.7 * limit || e.diskTooSmall;
    e.summary = std::string(planName(e.plan)) + " · about " + formatDuration(e.seconds);
    if (e.plan == Plan::Spill) e.summary += " · about " + formatSize(e.spillBytes) + " on disk";
    if (e.plan == Plan::Sample) e.summary += " · " + std::to_string(e.sampleRows) + " rows sampled";
    return e;
}

Advice advise(const Estimate& e, const Shape& shape, const Machine& m) {
    Advice a;
    a.quick = e.op != Op::Import && shape.rows > 0;
    a.convert = shape.sourceIsText;
    if (a.quick) {
        // the largest sample (at most 1M rows) that the same cost model puts at about 10 s
        std::uint64_t n = std::min<std::uint64_t>(shape.rows, 1000000);
        Shape s = shape;
        for (;;) {
            s.rows = n;
            s.largestGroupRows = std::min(shape.largestGroupRows, n);
            const Estimate q = estimate(e.op, s, m);
            a.quickRows = n;
            a.quickSeconds = q.seconds;
            if (q.seconds <= 10 || n <= 50000) break;
            n /= 2;
        }
    }
    const bool longOnBattery = m.power.onBattery && e.seconds > 600;
    a.preselected = a.quick && (e.plan == Plan::Sample || e.diskTooSmall || longOnBattery) ? Choice::Quick : Choice::Background;
    if (m.power.onBattery) {
        a.warnings.push_back(m.power.batteryPercent >= 0
                                 ? "The PC is on battery (" + std::to_string(m.power.batteryPercent) + " %): a long run drains it. Plug in, or take the quick answer."
                                 : "The PC is on battery: a long run drains it. Plug in, or take the quick answer.");
    }
    if (m.power.batterySaver) a.warnings.push_back("Battery saver is on: Windows slows the processor, so this takes longer.");
    if (e.diskTooSmall) {
        a.warnings.push_back("Too little free disk space for the exact run: it needs about " + formatSize(e.spillBytes) + " of temporary files and " +
                             formatSize(m.spillFreeBytes) + " may be used on the " + diskKindName(m.spillDisk) + ". Free some space, or take the quick answer.");
    }
    return a;
}

bool shouldAsk(const Estimate& e, double dontAskUnderMinutes) {
    if (e.diskTooSmall) return true;
    if (!e.askFirst) return false;
    return dontAskUnderMinutes <= 0 || e.seconds >= dontAskUnderMinutes * 60.0;
}

}  // namespace eda::plan
