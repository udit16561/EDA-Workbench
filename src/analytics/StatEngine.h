#pragma once
// v1.0 Statistics tab, engine: DuckDB computes the sufficient statistics (moments, rank sums,
// contingency tables, quantiles) over a relation; StatMath turns them into a result card.
// Qt-free; run inside a job. Also the SCADA safeguards: large-n and lag-1 autocorrelation
// warnings, and re-running a test on hourly/daily means per entity.

#include <string>
#include <vector>

#include "analytics/StatMath.h"
#include "data/duckdb/DuckDb.h"

namespace eda::analytics::stats {

// Test ids: welch_t, paired_t, mann_whitney, anova, welch_anova, kruskal, tukey_hsd,
// chi2_independence, chi2_gof, z_prop_1, z_prop_2, z_mean, pearson, spearman, normality.
struct TestSpec {
    std::string test;
    std::string relation;              // quoted table name or a parenthesised subquery
    std::string value, value2;         // numeric columns (value2: paired_t, pearson, spearman)
    std::string group;                 // factor: two-sample and k-group tests, z_prop_2, chi2_independence
    std::vector<std::string> levels;   // two-sample tests: the two groups (empty = the only two)
    std::string outcome, success;      // categorical outcome (chi-square, proportions); success level
    double mu0 = 0, p0 = 0.5, sigma = kNaN;  // z_mean needs a user-given sigma
    std::string timeColumn, entityColumn;    // enable the autocorrelation check and `means`
    std::string means;                       // "" | "hour" | "day": test per-entity means instead of rows
};

const std::vector<std::string>& testIds();
bool isNumericTest(const std::string& test);

Result<TestResult> runTest(data::Connection& conn, const TestSpec& spec, const data::ExecuteOptions& exec = {});

// Lag-1 autocorrelation of `value` in time order within each entity (NaN without a time column).
Result<double> lag1Autocorrelation(data::Connection& conn, const std::string& relation, const std::string& value,
                                   const std::string& timeColumn, const std::string& entityColumn,
                                   const data::ExecuteOptions& exec = {});

struct DescRow {
    std::string column, level;  // level empty without a group
    double n = 0, missing = 0, mean = kNaN, sd = kNaN, min = kNaN, q1 = kNaN, median = kNaN, q3 = kNaN,
           max = kNaN, skew = kNaN, kurtosis = kNaN;  // kurtosis: excess
};
// One row per numeric column (and per group level, at most 50 levels).
Result<std::vector<DescRow>> describe(data::Connection& conn, const std::string& relation,
                                      const std::vector<std::string>& columns, const std::string& group = {},
                                      const data::ExecuteOptions& exec = {});

// Distinct non-null values of a column as text, sorted, at most `limit` (the UI's group pickers).
Result<std::vector<std::string>> levels(data::Connection& conn, const std::string& relation, const std::string& column,
                                        int limit = 51, const data::ExecuteOptions& exec = {});

std::string formatP(double p);  // "p < 0.001" / "p = 0.034"
std::string formatEffect(double v);  // 3 significant digits: "0.0227"; the sentence, the card and the report agree (design review F6)

// Test advisor: column kinds + number of groups -> the tests that fit, recommendation first.
enum class ColumnKind { None, Numeric, Category };
ColumnKind kindOf(const std::string& duckdbType);  // time/date/list types -> None
struct Advice {
    std::string test, reason;
};
// `value` is the column being tested; `other` the one it is compared with or grouped by
// (None = one sample). `otherLevels`: distinct values of a Category `other`. A Category value
// with a Numeric other is answered as Numeric value grouped by the category.
std::vector<Advice> advise(ColumnKind value, ColumnKind other, int otherLevels, bool paired);
std::string testTitle(const std::string& test);

// Next steps after a result (rules, not the assistant), most useful first, at most 3: the same
// test on hourly means when rows are autocorrelated, Tukey HSD after a significant ANOVA, a rank
// test when normality fails, Welch's ANOVA on unequal variances, Spearman after Pearson.
struct NextStep {
    std::string test;   // test id to run on the same columns
    std::string means;  // "" | "hour": run it on hourly means per entity
    std::string reason;
};
std::vector<NextStep> nextSteps(const TestSpec& spec, const TestResult& result);

}  // namespace eda::analytics::stats
