#include "analytics/StatMath.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <boost/math/distributions/chi_squared.hpp>
#include <boost/math/distributions/fisher_f.hpp>
#include <boost/math/distributions/kolmogorov_smirnov.hpp>
#include <boost/math/distributions/normal.hpp>
#include <boost/math/distributions/students_t.hpp>
#include <boost/math/quadrature/gauss.hpp>
#include <boost/math/tools/roots.hpp>

namespace eda::analytics::stats {

namespace bm = boost::math;

namespace {

Status invalid(const std::string& m) { return {ErrorCode::InvalidArgument, m}; }

std::string g3(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.3g", v);
    return b;
}

double normSf(double z) { return 0.5 * std::erfc(z / std::sqrt(2.0)); }
double zCrit() { return normalQuantile(0.5 + kConfidence / 2); }
double tSf2(double t, double df) { return 2 * bm::cdf(bm::complement(bm::students_t(df), std::abs(t))); }
double tCrit(double df) { return bm::quantile(bm::students_t(df), 0.5 + kConfidence / 2); }
double chi2Sf(double x, double df) { return bm::cdf(bm::complement(bm::chi_squared(df), std::max(0.0, x))); }
double fSf(double x, double d1, double d2) { return bm::cdf(bm::complement(bm::fisher_f(d1, d2), std::max(0.0, x))); }

TestResult base(const char* id, const char* title, const char* stat) {
    TestResult r;
    r.test = id;
    r.title = title;
    r.statName = stat;
    return r;
}

void setEffect(TestResult& r, const char* name, double value) {
    r.effectName = name;
    r.effect = value;
    r.effectSize = magnitude(name, value);
}

// SSW and SSB of a one-way layout.
struct Anova {
    double N = 0, ssb = 0, ssw = 0, k = 0;
};
Anova anovaParts(const std::vector<GroupMoments>& g) {
    Anova a;
    a.k = double(g.size());
    double sum = 0;
    for (const auto& x : g) {
        a.N += x.n;
        sum += x.n * x.mean;
    }
    const double grand = sum / a.N;
    for (const auto& x : g) {
        a.ssb += x.n * (x.mean - grand) * (x.mean - grand);
        a.ssw += (x.n - 1) * x.var;
    }
    return a;
}

Status needGroups(const std::vector<GroupMoments>& g, double minN) {
    if (g.size() < 2) return invalid("needs at least two groups");
    for (const auto& x : g)
        if (x.n < minN) return invalid("group '" + x.level + "' has too few values (" + std::to_string(int(x.n)) + ")");
    return Status::ok();
}

// Composite 16-point Gauss-Legendre over equal panels. Fixed rules, not adaptive ones: adaptive
// nested quadrature keeps subdividing when the true tail is tiny (p ~ 1e-300) and never ends.
template <class F>
double panels(F f, double a, double b, int n) {
    double sum = 0, h = (b - a) / n;
    for (int i = 0; i < n; ++i) sum += bm::quadrature::gauss<double, 16>::integrate(f, a + i * h, a + (i + 1) * h);
    return sum;
}

// P(range of k iid N(0,1) > w) = k ∫ φ(z) [Φ(z)^(k−1) − (Φ(z) − Φ(z−w))^(k−1)] dz, written so that
// small tails keep their relative precision.
double rangeSf(double w, double k) {
    if (w <= 0) return 1.0;
    auto f = [&](double z) {
        const double Fz = 1.0 - normSf(z);
        if (Fz <= 0) return 0.0;
        const double ratio = std::min((1.0 - normSf(z - w)) / Fz, 1 - 1e-16);
        const double inner = -std::expm1((k - 1) * std::log1p(-ratio));
        return k * std::exp(-0.5 * z * z) / 2.5066282746310002 * std::pow(Fz, k - 1) * inner;
    };
    const double a = -8.5, b = w + 8.5;
    return panels(f, a, b, static_cast<int>(std::ceil((b - a) / 2.5)));
}

}  // namespace

double normalQuantile(double p) { return bm::quantile(bm::normal(), p); }
double chiSquareSf(double x, double df) { return chi2Sf(x, df); }

std::string magnitude(const std::string& e, double v) {
    if (std::isnan(v)) return {};
    const double a = std::abs(v);
    auto pick = [&](double s, double m, double l) {
        return a < s ? "negligible" : a < m ? "small" : a < l ? "medium" : "large";
    };
    if (e == "Cohen's d" || e == "Cohen's h" || e == "Cohen's dz") return pick(0.2, 0.5, 0.8);
    if (e == "eta²" || e == "epsilon²") return pick(0.01, 0.06, 0.14);
    return pick(0.1, 0.3, 0.5);  // r, rank-biserial r, Cramér's V, Cohen's w
}

Result<TestResult> welchT(const GroupMoments& a, const GroupMoments& b) {
    EDA_RETURN_IF_ERROR(needGroups({a, b}, 2));
    const double va = a.var / a.n, vb = b.var / b.n, se = std::sqrt(va + vb);
    if (!(se > 0)) return invalid("both groups have no variation");
    auto r = base("welch_t", "Welch two-sample t-test", "t");
    const double diff = a.mean - b.mean;
    r.statistic = diff / se;
    r.df = (va + vb) * (va + vb) / (va * va / (a.n - 1) + vb * vb / (b.n - 1));
    r.p = tSf2(r.statistic, r.df);
    r.ciOf = "difference in means";
    r.ciLow = diff - tCrit(r.df) * se;
    r.ciHigh = diff + tCrit(r.df) * se;
    const double pooled = std::sqrt(((a.n - 1) * a.var + (b.n - 1) * b.var) / (a.n + b.n - 2));
    setEffect(r, "Cohen's d", pooled > 0 ? diff / pooled : kNaN);
    r.n = a.n + b.n;
    r.groups = {a, b};
    return r;
}

Result<TestResult> pairedT(double n, double meanDiff, double varDiff) {
    if (n < 2) return invalid("needs at least two pairs");
    const double sd = std::sqrt(varDiff), se = sd / std::sqrt(n);
    if (!(se > 0)) return invalid("the differences have no variation");
    auto r = base("paired_t", "Paired t-test", "t");
    r.statistic = meanDiff / se;
    r.df = n - 1;
    r.p = tSf2(r.statistic, r.df);
    r.ciOf = "mean difference";
    r.ciLow = meanDiff - tCrit(r.df) * se;
    r.ciHigh = meanDiff + tCrit(r.df) * se;
    setEffect(r, "Cohen's dz", meanDiff / sd);
    r.n = n;
    return r;
}

Result<TestResult> mannWhitney(double n1, double n2, double rankSum1, double tieSum) {
    if (n1 < 1 || n2 < 1) return invalid("each group needs at least one value");
    const double N = n1 + n2;
    const double u1 = rankSum1 - n1 * (n1 + 1) / 2, u2 = n1 * n2 - u1;
    const double mu = n1 * n2 / 2;
    const double s = std::sqrt(n1 * n2 / 12 * ((N + 1) - tieSum / (N * (N - 1))));
    if (!(s > 0)) return invalid("all values are equal");
    auto r = base("mann_whitney", "Mann-Whitney U test", "U");
    r.statistic = u1;
    const double z = (std::max(u1, u2) - mu - 0.5) / s;  // continuity correction (SciPy default)
    r.p = std::min(1.0, 2 * normSf(z));
    setEffect(r, "rank-biserial r", 2 * u1 / (n1 * n2) - 1);
    r.n = N;
    return r;
}

Result<TestResult> oneWayAnova(const std::vector<GroupMoments>& g) {
    EDA_RETURN_IF_ERROR(needGroups(g, 2));
    const Anova a = anovaParts(g);
    if (!(a.ssw > 0)) return invalid("no variation within groups");
    auto r = base("anova", "One-way ANOVA", "F");
    r.df = a.k - 1;
    r.df2 = a.N - a.k;
    r.statistic = (a.ssb / r.df) / (a.ssw / r.df2);
    r.p = fSf(r.statistic, r.df, r.df2);
    setEffect(r, "eta²", a.ssb / (a.ssb + a.ssw));
    r.n = a.N;
    r.groups = g;
    return r;
}

Result<TestResult> welchAnova(const std::vector<GroupMoments>& g) {
    EDA_RETURN_IF_ERROR(needGroups(g, 2));
    double W = 0, wm = 0;
    for (const auto& x : g) {
        if (!(x.var > 0)) return invalid("group '" + x.level + "' has no variation");
        W += x.n / x.var;
        wm += x.n / x.var * x.mean;
    }
    const double mw = wm / W, k = double(g.size());
    double A = 0, tmp = 0;
    for (const auto& x : g) {
        const double w = x.n / x.var;
        A += w * (x.mean - mw) * (x.mean - mw);
        tmp += (1 - w / W) * (1 - w / W) / (x.n - 1);
    }
    A /= (k - 1);
    const double B = 1 + 2 * (k - 2) / (k * k - 1) * tmp;
    auto r = base("welch_anova", "Welch's ANOVA", "F");
    r.statistic = A / B;
    r.df = k - 1;
    r.df2 = (k * k - 1) / (3 * tmp);
    r.p = fSf(r.statistic, r.df, r.df2);
    const Anova a = anovaParts(g);
    setEffect(r, "eta²", a.ssb / (a.ssb + a.ssw));
    r.n = a.N;
    r.groups = g;
    return r;
}

Result<TestResult> kruskal(const std::vector<GroupMoments>& g, double tieSum) {
    EDA_RETURN_IF_ERROR(needGroups(g, 1));
    double N = 0, s = 0;
    for (const auto& x : g) {
        N += x.n;
        s += x.mean * x.mean / x.n;
    }
    const double corr = 1 - tieSum / (N * N * N - N);
    if (!(corr > 0)) return invalid("all values are equal");
    auto r = base("kruskal", "Kruskal-Wallis H test", "H");
    r.statistic = (12 / (N * (N + 1)) * s - 3 * (N + 1)) / corr;
    r.df = double(g.size()) - 1;
    r.p = chi2Sf(r.statistic, r.df);
    setEffect(r, "epsilon²", r.statistic / (N - 1));
    r.n = N;
    return r;
}

double tukeySf(double q, double k, double df) {
    if (!(q > 0)) return 1.0;
    if (!(df < 1e6)) return rangeSf(q, k);
    // s = sqrt(χ²_df / df) has density c·s^(df−1)·exp(−df·s²/2), peaked at ~1 with sd 1/sqrt(2 df)
    const double logc = 0.5 * df * std::log(df) - std::lgamma(0.5 * df) - (0.5 * df - 1) * std::log(2.0);
    auto g = [&](double s) {
        if (s <= 0) return 0.0;
        return std::exp(logc + (df - 1) * std::log(s) - 0.5 * df * s * s) * rangeSf(q * s, k);
    };
    const double mode = std::sqrt(std::max(df - 1, 0.0) / df), sd = 1 / std::sqrt(2 * df);
    const double a = std::max(0.0, mode - 10 * sd), b = mode + 14 * sd + (df < 5 ? 6 : 0);
    // Test week T2: with many rows the bell over s is narrow and smooth, so fewer panels keep the precision
    // (test Stats.StudentizedRangeFewerPanelsKeepThePrecision); Tukey HSD on 50 groups took 9.6 s at 200k rows.
    const int n = df >= 1e4 ? 4 : df >= 500 ? 8 : 16;
    return std::clamp(panels(g, a, b, n), 0.0, 1.0);
}

double tukeyQuantile(double conf, double k, double df) {
    const double alpha = 1 - conf;
    auto f = [&](double q) { return tukeySf(q, k, df) - alpha; };
    std::uintmax_t iters = 100;
    auto [lo, hi] = bm::tools::toms748_solve(f, 0.01, 200.0, bm::tools::eps_tolerance<double>(34), iters);
    return 0.5 * (lo + hi);
}

Result<TestResult> tukeyHsd(const std::vector<GroupMoments>& g) {
    EDA_RETURN_IF_ERROR(needGroups(g, 2));
    const Anova a = anovaParts(g);
    const double df = a.N - a.k, mse = a.ssw / df;
    if (!(mse > 0)) return invalid("no variation within groups");
    auto r = base("tukey_hsd", "Tukey HSD (all pairs)", "q");
    r.df = df;
    const double qc = tukeyQuantile(kConfidence, a.k, df);
    for (std::size_t i = 0; i < g.size(); ++i)
        for (std::size_t j = i + 1; j < g.size(); ++j) {
            PairRow p{g[i].level, g[j].level};
            const double se = std::sqrt(mse / 2 * (1 / g[i].n + 1 / g[j].n));
            p.diff = g[i].mean - g[j].mean;
            p.p = tukeySf(std::abs(p.diff) / se, a.k, df);
            p.ciLow = p.diff - qc * se;
            p.ciHigh = p.diff + qc * se;
            r.pairs.push_back(p);
        }
    r.p = 1;
    for (const auto& p : r.pairs) r.p = std::min(r.p, p.p);  // smallest adjusted p
    setEffect(r, "eta²", a.ssb / (a.ssb + a.ssw));
    r.n = a.N;
    r.groups = g;
    return r;
}

Result<TestResult> chi2Independence(const std::vector<std::vector<double>>& t) {
    const std::size_t R = t.size(), C = R ? t[0].size() : 0;
    if (R < 2 || C < 2) return invalid("needs at least two categories in each column");
    std::vector<double> rs(R, 0), cs(C, 0);
    double N = 0;
    for (std::size_t i = 0; i < R; ++i)
        for (std::size_t j = 0; j < C; ++j) {
            rs[i] += t[i][j];
            cs[j] += t[i][j];
            N += t[i][j];
        }
    for (double v : rs) if (v <= 0) return invalid("a category has no rows");
    for (double v : cs) if (v <= 0) return invalid("a category has no rows");
    const double df = double((R - 1) * (C - 1));
    double stat = 0, raw = 0, small = 0, below1 = 0;
    for (std::size_t i = 0; i < R; ++i)
        for (std::size_t j = 0; j < C; ++j) {
            const double e = rs[i] * cs[j] / N, d = t[i][j] - e;
            raw += d * d / e;
            const double dy = df == 1 ? std::max(0.0, std::abs(d) - 0.5) : std::abs(d);
            stat += dy * dy / e;
            small += e < 5;
            below1 += e < 1;
        }
    auto r = base("chi2_independence", "Chi-square test of independence", "χ²");
    r.statistic = stat;
    r.df = df;
    r.p = chi2Sf(stat, df);
    setEffect(r, "Cramér's V", std::sqrt(raw / (N * double(std::min(R, C) - 1))));
    r.n = N;
    const double share = 1 - small / double(R * C);
    r.checks.push_back({"Expected counts ≥ 5", share >= 0.8 && below1 == 0,
                        std::to_string(int(std::round(share * 100))) + "% of cells (needs 80%, none below 1)"});
    return r;
}

Result<TestResult> chi2Gof(const std::vector<double>& obs, const std::vector<double>& probs) {
    const std::size_t k = obs.size();
    if (k < 2) return invalid("needs at least two categories");
    if (!probs.empty() && probs.size() != k) return invalid("one expected proportion per category is needed");
    double N = 0;
    for (double v : obs) N += v;
    double stat = 0, small = 0;
    for (std::size_t i = 0; i < k; ++i) {
        const double e = N * (probs.empty() ? 1.0 / double(k) : probs[i]);
        if (!(e > 0)) return invalid("expected proportions must be positive");
        stat += (obs[i] - e) * (obs[i] - e) / e;
        small += e < 5;
    }
    auto r = base("chi2_gof", "Chi-square goodness of fit", "χ²");
    r.statistic = stat;
    r.df = double(k - 1);
    r.p = chi2Sf(stat, r.df);
    setEffect(r, "Cohen's w", std::sqrt(stat / N));
    r.n = N;
    r.checks.push_back({"Expected counts ≥ 5", small == 0, small == 0 ? "all categories" : "some categories expect fewer than 5"});
    return r;
}

Result<TestResult> zProportion1(double x, double n, double p0) {
    if (n < 1) return invalid("no rows");
    if (!(p0 > 0 && p0 < 1)) return invalid("the reference proportion must be between 0 and 1");
    const double ph = x / n, z = zCrit();
    auto r = base("z_prop_1", "One-sample z-test for a proportion", "z");
    r.statistic = (ph - p0) / std::sqrt(p0 * (1 - p0) / n);
    r.p = 2 * normSf(std::abs(r.statistic));
    // Wilson score interval
    const double d = 1 + z * z / n, c = (ph + z * z / (2 * n)) / d;
    const double h = z / d * std::sqrt(ph * (1 - ph) / n + z * z / (4 * n * n));
    r.ciOf = "proportion";
    r.ciLow = c - h;
    r.ciHigh = c + h;
    setEffect(r, "Cohen's h", 2 * std::asin(std::sqrt(ph)) - 2 * std::asin(std::sqrt(p0)));
    r.n = n;
    r.checks.push_back({"At least 10 expected successes and failures", n * p0 >= 10 && n * (1 - p0) >= 10,
                        "n·p0 = " + std::to_string(int(n * p0)) + ", n·(1−p0) = " + std::to_string(int(n * (1 - p0)))});
    return r;
}

Result<TestResult> zProportion2(double x1, double n1, double x2, double n2) {
    if (n1 < 1 || n2 < 1) return invalid("each group needs rows");
    const double p1 = x1 / n1, p2 = x2 / n2, p = (x1 + x2) / (n1 + n2);
    const double se0 = std::sqrt(p * (1 - p) * (1 / n1 + 1 / n2));
    if (!(se0 > 0)) return invalid("the outcome has the same value everywhere");
    auto r = base("z_prop_2", "Two-sample z-test for proportions", "z");
    r.statistic = (p1 - p2) / se0;
    r.p = 2 * normSf(std::abs(r.statistic));
    const double se = std::sqrt(p1 * (1 - p1) / n1 + p2 * (1 - p2) / n2);
    r.ciOf = "difference in proportions";
    r.ciLow = p1 - p2 - zCrit() * se;
    r.ciHigh = p1 - p2 + zCrit() * se;
    setEffect(r, "Cohen's h", 2 * std::asin(std::sqrt(p1)) - 2 * std::asin(std::sqrt(p2)));
    r.n = n1 + n2;
    const double m = std::min({x1, n1 - x1, x2, n2 - x2});
    r.checks.push_back({"At least 10 successes and failures per group", m >= 10, "smallest count " + std::to_string(int(m))});
    return r;
}

Result<TestResult> zMean(double n, double mean, double sigma, double mu0) {
    if (n < 1) return invalid("no rows");
    if (!(sigma > 0)) return invalid("enter the known standard deviation (sigma > 0)");
    const double se = sigma / std::sqrt(n);
    auto r = base("z_mean", "One-sample z-test for a mean (known sigma)", "z");
    r.statistic = (mean - mu0) / se;
    r.p = 2 * normSf(std::abs(r.statistic));
    r.ciOf = "mean";
    r.ciLow = mean - zCrit() * se;
    r.ciHigh = mean + zCrit() * se;
    setEffect(r, "Cohen's d", (mean - mu0) / sigma);
    r.n = n;
    r.checks.push_back({"Sigma is known", true, "entered by you, not estimated from the data"});
    return r;
}

Result<TestResult> ksTwoSample(double n1, double n2, double d) {
    if (n1 < 1 || n2 < 1) return invalid("each dataset needs at least one value");
    if (!(d >= 0 && d <= 1)) return invalid("the KS statistic must be between 0 and 1");
    auto r = base("ks_2samp", "Two-sample Kolmogorov-Smirnov test", "D");
    r.statistic = d;
    // Kolmogorov's limiting distribution of sqrt(en) * D with en = n1 n2 / (n1 + n2)
    // (SciPy: kstwobign.sf(sqrt(en) * D)); Boost's distribution takes en and D.
    r.p = d <= 0 ? 1.0 : bm::cdf(bm::complement(bm::kolmogorov_smirnov_distribution<double>(n1 * n2 / (n1 + n2)), d));
    r.n = n1 + n2;
    return r;
}

Result<TestResult> correlation(double n, double rr, bool spearman) {
    if (n < 4) return invalid("needs at least four pairs");
    if (std::isnan(rr)) return invalid("a column has no variation");
    auto r = spearman ? base("spearman", "Spearman rank correlation", "ρ") : base("pearson", "Pearson correlation", "r");
    const double c = std::clamp(rr, -1.0, 1.0);
    r.statistic = c;
    r.df = n - 2;
    r.p = std::abs(c) >= 1 ? 0.0 : tSf2(c * std::sqrt((n - 2) / (1 - c * c)), n - 2);
    const double z = std::atanh(std::clamp(c, -1 + 1e-15, 1 - 1e-15)), h = zCrit() / std::sqrt(n - 3);
    r.ciOf = spearman ? "ρ" : "r";
    r.ciLow = std::tanh(z - h);
    r.ciHigh = std::tanh(z + h);
    setEffect(r, "r", c);
    r.n = n;
    return r;
}

Result<TestResult> dagostinoK2(double n, double m2, double m3, double m4) {
    if (n < 20) return invalid("needs at least 20 values");
    if (!(m2 > 0)) return invalid("the column has no variation");
    // skewness test (D'Agostino 1970)
    const double b1 = m3 / std::pow(m2, 1.5);
    double y = b1 * std::sqrt((n + 1) * (n + 3) / (6.0 * (n - 2)));
    const double beta2 = 3.0 * (n * n + 27 * n - 70) * (n + 1) * (n + 3) / ((n - 2.0) * (n + 5) * (n + 7) * (n + 9));
    const double W2 = -1 + std::sqrt(2 * (beta2 - 1));
    const double delta = 1 / std::sqrt(0.5 * std::log(W2)), alpha = std::sqrt(2.0 / (W2 - 1));
    if (y == 0) y = 1;
    const double zs = delta * std::log(y / alpha + std::sqrt((y / alpha) * (y / alpha) + 1));
    // kurtosis test (Anscombe & Glynn 1983)
    const double b2 = m4 / (m2 * m2), E = 3.0 * (n - 1) / (n + 1);
    const double varb2 = 24.0 * n * (n - 2) * (n - 3) / ((n + 1) * (n + 1) * (n + 3) * (n + 5));
    const double x = (b2 - E) / std::sqrt(varb2);
    const double sb1 = 6.0 * (n * n - 5 * n + 2) / ((n + 7) * (n + 9)) * std::sqrt(6.0 * (n + 3) * (n + 5) / (n * (n - 2) * (n - 3)));
    const double A = 6.0 + 8.0 / sb1 * (2.0 / sb1 + std::sqrt(1 + 4.0 / (sb1 * sb1)));
    const double denom = 1 + x * std::sqrt(2 / (A - 4.0));
    if (denom == 0) return invalid("kurtosis test undefined for this sample");
    const double term2 = (denom > 0 ? 1 : -1) * std::cbrt((1 - 2.0 / A) / std::abs(denom));
    const double zk = ((1 - 2 / (9.0 * A)) - term2) / std::sqrt(2 / (9.0 * A));
    auto r = base("normality", "D'Agostino-Pearson normality test", "K²");
    r.statistic = zs * zs + zk * zk;
    r.df = 2;
    r.p = chi2Sf(r.statistic, 2);
    r.n = n;
    r.checks.push_back({"Skewness", std::abs(b1) < 1, "skewness " + g3(b1)});
    r.checks.push_back({"Excess kurtosis", std::abs(b2 - 3) < 2, "excess kurtosis " + g3(b2 - 3)});
    return r;
}

}  // namespace eda::analytics::stats
