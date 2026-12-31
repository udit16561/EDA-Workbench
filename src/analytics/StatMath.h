#pragma once
// v1.0 Statistics tab, math layer: hypothesis tests from sufficient statistics (counts, means,
// variances, rank sums, contingency tables). DuckDB computes those (StatEngine); Boost.Math
// computes the distributions. No row data here. Conventions match SciPy (checked against
// tests/fixtures/stats_scipy.json): two-sided tests, 95% intervals.

#include <limits>
#include <string>
#include <vector>

#include "core/Status.h"

namespace eda::analytics::stats {

inline constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
inline constexpr double kConfidence = 0.95;
inline constexpr double kAlpha = 0.05;

struct GroupMoments {
    std::string level;
    double n = 0, mean = 0, var = 0;  // var: sample variance (n - 1)
    double skew = kNaN;               // optional, for the assumption check
};

struct Check {
    std::string label;   // "Expected counts ≥ 5"
    bool ok = true;      // false = warning shown on the card
    std::string detail;  // "92% of cells (needs 80%)"
};

struct PairRow {  // Tukey HSD
    std::string a, b;
    double diff = kNaN, p = kNaN, ciLow = kNaN, ciHigh = kNaN;
};

struct TestResult {
    std::string test, title;  // "welch_t", "Welch two-sample t-test"
    std::string statName;     // "t"
    double statistic = kNaN, df = kNaN, df2 = kNaN, p = kNaN;
    std::string ciOf;  // what the interval is for; empty = none
    double ciLow = kNaN, ciHigh = kNaN;
    std::string effectName;
    double effect = kNaN;
    std::string effectSize;  // negligible / small / medium / large
    double n = 0;
    std::string sentence;  // one plain-language sentence (StatEngine)
    std::vector<Check> checks;
    std::vector<GroupMoments> groups;
    std::vector<PairRow> pairs;
    std::vector<double> qqTheoretical, qqSample;
    std::string dataNote;  // "rows" or "hourly means per turbine"
};

Result<TestResult> welchT(const GroupMoments& a, const GroupMoments& b);
Result<TestResult> pairedT(double n, double meanDiff, double varDiff);
// rankSum1: sum of mid-ranks of the first group in the pooled sample; tieSum: Σ(t³ − t) over ties.
Result<TestResult> mannWhitney(double n1, double n2, double rankSum1, double tieSum);
Result<TestResult> oneWayAnova(const std::vector<GroupMoments>& g);
Result<TestResult> welchAnova(const std::vector<GroupMoments>& g);
// g[i].mean holds the rank sum of group i (n in g[i].n).
Result<TestResult> kruskal(const std::vector<GroupMoments>& rankSums, double tieSum);
Result<TestResult> tukeyHsd(const std::vector<GroupMoments>& g);
// Yates' correction on 2x2 tables, as SciPy's chi2_contingency does by default.
Result<TestResult> chi2Independence(const std::vector<std::vector<double>>& table);
Result<TestResult> chi2Gof(const std::vector<double>& observed, const std::vector<double>& probs = {});
Result<TestResult> zProportion1(double successes, double n, double p0);
Result<TestResult> zProportion2(double x1, double n1, double x2, double n2);
Result<TestResult> zMean(double n, double mean, double sigma, double mu0);
Result<TestResult> correlation(double n, double r, bool spearman);
// Two-sample Kolmogorov-Smirnov from D = max |F1 - F2| (asymptotic p, as SciPy's kstwobign).
Result<TestResult> ksTwoSample(double n1, double n2, double d);
// D'Agostino-Pearson K² from the biased central moments m2, m3, m4 (SciPy normaltest).
Result<TestResult> dagostinoK2(double n, double m2, double m3, double m4);

// Studentized range distribution (k groups, df degrees of freedom; df ≥ 1e6 = infinite).
double tukeySf(double q, double k, double df);        // P(Q > q)
double tukeyQuantile(double conf, double k, double df);  // q with P(Q ≤ q) = conf

double normalQuantile(double p);
double chiSquareSf(double x, double df);  // P(X > x), chi-square with df degrees of freedom (v1.5 L2: log-rank)
std::string magnitude(const std::string& effectName, double effect);

}  // namespace eda::analytics::stats
