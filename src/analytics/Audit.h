#pragma once
// AI week part 2: the data audit ("check every aspect of the data"). One deterministic run over a
// dataset, category by category (structure, completeness, validity, consistency, distributions,
// relationships, target and leakage, time series, text, privacy, drift). The existing rules
// (data/rules) are part of it: each rule suggestion becomes a finding of its category. DuckDB does
// the scans; StatMath (Boost.Math) the tests. Big tables: the scans that need it read a reservoir
// sample with a recorded seed, and the finding's evidence says so.
// Output: Result, written as audit.json (schemas/audit.schema.json) by project/AuditFile. Qt-free; run in a job:
// progress after every check, cancel between checks, findings of finished categories delivered
// as they arrive (partial results).

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"
#include "data/rules/Rules.h"

namespace eda::analytics::audit {

inline constexpr int kSchemaVersion = 1;
// Categories in report order; a finding's `category` is one of these.
const std::vector<std::string>& categories();  // structure, completeness, validity, consistency, distributions,
                                               // relationships, target_leakage, time_series, text, privacy, drift
// The checks of each category (finding `check`), in run order.
const std::vector<std::pair<std::string, std::string>>& checks();  // (category, check)

// The personal-data patterns of the privacy check (also used to keep them out of Assistant answers).
struct PrivacyPattern {
    std::string key, label, regex;  // regex: POSIX ERE as DuckDB's regexp_matches reads it, also valid for std::regex
};
const std::vector<PrivacyPattern>& privacyPatterns();

struct Number {
    std::string name;
    double value = 0;
};

struct Evidence {
    std::vector<Number> numbers;   // the values behind the finding (named)
    std::string text;              // one or two sentences with those numbers
    std::uint64_t rowsUsed = 0;    // rows the check read (the sample size when sampled)
    std::uint64_t rowsTotal = 0;   // rows of the dataset
    bool sampled = false;
    std::uint64_t seed = 0;        // the sample's seed (when sampled)
    std::string method;            // how it was computed, e.g. "SQL count of NULL per column"
};

struct Action {
    // An existing recipe op (flag_rows, set_null_where, drop_duplicates, dedupe_keys, drop_column,
    // clean.column, cast_column, …) with its parameters, or "investigate" (no automatic change).
    std::string op = "investigate";
    std::map<std::string, std::string> params;
};

struct Finding {
    std::string id;        // stable: category/check/columns/detail (dismissals are remembered by it)
    std::string category;  // one of categories()
    std::string check;     // one of checks()
    std::string severity;  // critical | warning | info
    std::vector<std::string> columns;
    std::string title;     // one line
    Evidence evidence;
    Action action;
    double confidence = 1.0;     // 0..1: 1 = exact count, lower for samples, heuristics and tests
    double affectedShare = 0;    // rows (or columns) affected / total, 0..1
    double relevance = 1.0;      // 1, or more when the finding is about the target or a column near it
    double score = 0;            // ranking: severity weight × affected share × relevance
    std::string predicateTemplate;  // SQL over {relation} selecting the affected rows ("" = none: column-level)
};

// Strength of association of two columns (relationships category).
struct Association {
    std::string a, b;
    std::string method;  // pearson | spearman | cramers_v | correlation_ratio | mutual_information (b = the target)
    double value = 0;
};

struct Result;

struct Options {
    data::rules::RuleOptions rules;   // roles, limits, thresholds of the existing rules
    std::uint64_t sampleRows = 200000;  // scans that need a sample read at most this many rows
    std::uint64_t seed = 20261203;      // fixed: the same data gives the same audit
    int maxColumns = 64;                // per-column checks look at the first N columns
    int maxPairColumns = 24;            // pairwise checks (derivable columns, missing together)
    double rareCategoryShare = 0.001;   // a level below this share is rare
    double placeholderShare = 0.0;      // any placeholder text is reported
    double rowMissingShare = 0.5;       // a row missing at least this share of its columns
    double missingTogether = 0.9;       // Jaccard of two columns' missing rows
    std::int64_t nowEpochSeconds = 0;   // "future" dates are after this (0 = the system clock)
    std::vector<std::string> onlyCategories;  // empty = all
    // The data checks already run on this dataset version with the same options (the Suggestions panel):
    // used instead of running them again (nullptr = run them).
    const data::rules::RuleRun* precomputedRules = nullptr;
    // Drift: the reference dataset or version to compare with ("" = none: the drift category is not applicable).
    std::string compareRelation, compareName;
    std::vector<data::ColumnInfo> compareColumns;
    // v1.5 Z1b: checkpoints. After each finished step onCheckpoint gets the steps done and the partial result
    // (unranked); a run with resumeFrom skips that many steps, takes their findings from it and recomputes only
    // what later steps read (the missing-value columns), so a resumed audit equals an uninterrupted one.
    std::function<void(int stepsDone, const Result& partial)> onCheckpoint;
    const Result* resumeFrom = nullptr;
    int resumeStepsDone = 0;
    // v1.5 Z1b: called between steps; blocks while the user has paused the job (the token still cancels)
    std::function<void()> waitIfPaused;
};

struct Result {
    int schemaVersion = kSchemaVersion;
    std::string dataset;           // name
    std::uint64_t rows = 0, columns = 0;
    std::vector<Finding> findings;  // ranked: highest score first
    std::vector<std::string> notApplicable;  // "time_series: no timestamp role", …
    std::vector<std::string> categoriesRun;
    std::vector<Association> associations;  // the mixed-type association matrix (on the sample) and mutual information with the target
    double healthScore = 100;       // 0..100, see healthScore()
    double ms = 0;
    std::vector<std::pair<std::string, double>> stepMs;  // per step: "category #n" and its time (diagnostics; not saved)
    bool complete = true;           // false when cancelled part-way (partial result)
    int stepsDone = 0, stepsTotal = 0;  // v1.5 Z1b: for checkpoints and "7 of 24 checks done"
    std::uint64_t sampleRows = 0;       // v1.5 Z1b: a quick audit of a random sample of this many rows (0 = all rows); never saved
};

// Called after each check: the category, the fraction done (0..1) and the findings so far.
using Progress = std::function<void(const std::string& category, double fraction, const std::vector<Finding>& soFar)>;

eda::Result<Result> run(data::Connection& conn, const data::DatasetInfo& info, const Options& options = {},
                        const data::ExecuteOptions& exec = {}, const Progress& progress = {});

// Data health score (documented in docs/AUDIT.md): 100 − Σ penalty, at least 0, where a finding's
// penalty = weight(severity) × (0.25 + 0.75 × affectedShare) × confidence, weights critical 15,
// warning 5, info 0; capped at 40 per category so one category cannot hide the others.
double healthScore(const std::vector<Finding>& findings);
// The ranking key: 100 / 10 / 1 for critical / warning / info × (0.5 + 0.5 × min(1, affected share × relevance))
// × confidence (at least 0.5), so every critical finding comes before every warning, and so on.
double rankScore(const Finding& f);

}  // namespace eda::analytics::audit
