#pragma once
// v1.1 C2: dataset compare / drift. Two datasets (or two versions of one) column by column: the
// type and missing-value change, a test (two-sample Kolmogorov-Smirnov for numbers, chi-square
// for categories), the population stability index (PSI), the mean/median shift with an effect
// size, and overlaid histograms (shares per bin) for the small charts. DuckDB computes the counts,
// moments, the ECDF gap and the bin counts; StatMath (Boost.Math) the p-values. Qt-free; run in a
// job. Dataset A is the reference ("before"), B the one compared with it ("after").
// Next track N2: two slices of one dataset (before/from a time, or two values of a column), new and
// missing categories, a verdict per column, and adversarial validation (can a model tell the rows
// of A from those of B? the model comparison of the ML worker, AUC).

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "analytics/ModelAdvisor.h"
#include "analytics/StatMath.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::analytics::drift {

using stats::kNaN;

inline constexpr int kPsiBins = 10;     // deciles of A
inline constexpr int kHistBins = 20;    // shared equal-width bins of the small charts
inline constexpr int kMaxLevels = 20;   // categories beyond these are pooled as "(other)"
inline constexpr double kPsiFloor = 1e-4;  // share used for an empty bin (PSI would be infinite)
inline constexpr const char* kOtherLevel = "(other)";
inline constexpr std::size_t kMaxListedLevels = 10;  // new / missing categories named per column
inline constexpr std::uint64_t kAdversarialRowsPerSide = 25000;

struct Share {
    std::string label;  // bin "[1.5, 2.0)" or category level
    double a = 0, b = 0;  // share of the non-missing values
};

struct ColumnDrift {
    std::string column;
    std::string typeA, typeB;  // empty = not in that dataset
    std::string kind;          // "numeric" | "category" | "other" (dates, lists: only the missing-value change)
    std::string change;        // "" | "only in A" | "only in B" | "type changed"
    double rowsA = 0, rowsB = 0, missingA = kNaN, missingB = kNaN;  // missing: share of rows that are NULL
    std::string test;          // "ks_2samp" | "chi2_independence" | "" (none possible)
    std::string statName;      // "D" | "χ²"
    double statistic = kNaN, df = kNaN, p = kNaN;
    double psi = kNaN;
    std::string psiLevel;      // "stable" (< 0.1) | "moderate" (< 0.25) | "large"
    double meanA = kNaN, meanB = kNaN, medianA = kNaN, medianB = kNaN;  // numeric only
    std::string effectName;    // "Cohen's d" (B − A, pooled SD) | "Cramér's V"
    double effect = kNaN;
    std::string effectSize;    // negligible / small / medium / large
    double histLo = kNaN, histHi = kNaN;  // numeric: range of the shared histogram bins
    std::vector<Share> histogram;  // numeric: kHistBins equal-width bins; category: the levels
    std::string note;          // why there is no test, e.g. "no values in B"
    // Category: levels found only in B (new) or only in A (missing in B), at most kMaxListedLevels
    // named each, with their total count and the share of the non-missing rows they hold.
    std::vector<std::string> newLevels, goneLevels;
    double newLevelCount = 0, goneLevelCount = 0, newShareB = 0, goneShareA = 0;
    std::string verdict;       // "changed" | "drift" | "moderate" | "stable" (see verdictFor)
    std::string reason;        // why, in one line
    double score = 0;          // sort key: structural changes first, then PSI
};

struct DriftResult {
    double rowsA = 0, rowsB = 0;
    std::vector<ColumnDrift> columns;  // most drift first
    std::vector<std::string> warnings;  // e.g. the large-n warning
};

// Every column of A and of B (matched by name). `relA`/`relB`: quoted relation names.
Result<DriftResult> compare(data::Connection& conn, const std::string& relA, const std::vector<data::ColumnInfo>& colsA,
                            const std::string& relB, const std::vector<data::ColumnInfo>& colsB,
                            const data::ExecuteOptions& exec = {});

// changed: only in one dataset or another type. drift: PSI ≥ 0.25, the missing share moved by ≥ 10
// points, or new categories hold ≥ 5 % of B. moderate: PSI ≥ 0.1, missing share moved by ≥ 2 points,
// any new or missing category, or a medium or large effect size. stable otherwise.
void setVerdict(ColumnDrift& d);

// A slice of one dataset: rows before / from a time, or rows where a column has one value.
struct Slice {
    std::string column;
    bool time = false;
    std::string at;     // time: ISO time stamp; A = before it, B = from it
    std::string value;  // value: the column's value as text
};
// Quoted relations for side A and side B of a slice comparison.
std::pair<std::string, std::string> sliceRelations(const std::string& rel, const Slice& a, const Slice& b);
Slice timeSlice(const std::string& column, const std::string& at);
Slice valueSlice(const std::string& column, const std::string& value);

// ---- adversarial validation ---------------------------------------------------------------------
struct AdversarialInput {
    std::string column;
    bool number = true;
};
// Columns a model may use: in both datasets, numbers or categories, not the slice column, and not
// an identifier (text or whole numbers with a distinct value in ≥ 95 % of the rows of A).
Result<std::vector<AdversarialInput>> adversarialInputs(data::Connection& conn, const std::string& relA, const DriftResult& drift,
                                                        const std::string& sliceColumn, const data::ExecuteOptions& exec = {});
// COPY ... TO parquet: y ('a' or 'b'), f0, f1, ...; a fixed sample of at most kAdversarialRowsPerSide rows of each.
std::string adversarialCopySql(const std::string& relA, const std::string& relB, const std::vector<AdversarialInput>& inputs,
                               const std::filesystem::path& parquet);
struct Adversarial {
    double auc = kNaN;        // the best model's mean test AUC over the folds
    std::string model;        // its id (linear, random_forest, gradient_boosting)
    std::uint64_t rows = 0;   // rows the models saw
    int folds = 0;
    std::vector<std::pair<std::string, double>> separating;  // column -> AUC of a small tree on it alone, best first
    std::string verdict;      // "cannot tell apart" (< 0.6) | "somewhat" (< 0.75) | "clearly" (< 0.9) | "almost perfectly"
};
std::string adversarialVerdict(double auc);
// From the worker's comparison of y = a / b; an error when it has no AUC (an AI pack of an older version).
Result<Adversarial> summariseAdversarial(const ModelComparison& c);

// PSI = Σ (b − a) ln(b / a) over shares, empty shares raised to kPsiFloor.
double psi(const std::vector<double>& a, const std::vector<double>& b);
std::string psiLevel(double psi);

}  // namespace eda::analytics::drift
