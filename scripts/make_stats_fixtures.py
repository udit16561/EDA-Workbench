"""Generate SciPy reference results for the Statistics engine (src/analytics/StatEngine).

Run once in the worker venv and commit the output:
    python_worker/.venv/Scripts/python.exe -I scripts/make_stats_fixtures.py tests/fixtures/stats_scipy.json

Each case holds a small seeded dataset (columns), the test spec and the expected numbers.
Tests not in SciPy (Welch's ANOVA, z-tests for proportions and means, Spearman's CI) use the
textbook formula with SciPy's distributions. eda_unit_stats (tests/unit/test_stats.cpp) loads
the data into DuckDB, runs the engine and compares.
"""

import json
import math
import sys

import numpy as np
import scipy
from scipy import stats

rng = np.random.default_rng(20261129)


def r3(a, d=3):
    return [round(float(v), d) for v in a]


def grouped(sizes, means, sds, d=3, prefix="G"):
    g, x = [], []
    for i, (n, m, s) in enumerate(zip(sizes, means, sds)):
        vals = r3(rng.normal(m, s, n), d)
        g += [f"{prefix}{i + 1}"] * n
        x += vals
    return g, x


def split(g, x):
    levels = sorted(set(g))
    return levels, [np.array([v for gg, v in zip(g, x) if gg == lv]) for lv in levels]


def eta2(groups):
    allv = np.concatenate(groups)
    grand = allv.mean()
    ssb = sum(len(a) * (a.mean() - grand) ** 2 for a in groups)
    ssw = sum(((a - a.mean()) ** 2).sum() for a in groups)
    return ssb / (ssb + ssw)


def cohen_d(a, b):
    pooled = math.sqrt(((len(a) - 1) * a.var(ddof=1) + (len(b) - 1) * b.var(ddof=1)) / (len(a) + len(b) - 2))
    return (a.mean() - b.mean()) / pooled


cases = []


def add(name, spec, columns, expect):
    cases.append({"name": name, "spec": spec, "columns": columns,
                  "expect": {k: (None if v is None else float(v)) if not isinstance(v, list) else v for k, v in expect.items()}})


# --- two-sample t (Welch) ---
g, x = grouped([40, 35], [10, 11], [2, 3])
_, (a, b) = split(g, x)
t = stats.ttest_ind(a, b, equal_var=False)
ci = t.confidence_interval(0.95)
add("welch_t", {"test": "welch_t", "value": "x", "group": "g", "levels": ["G1", "G2"]}, {"g": g, "x": x},
    {"statistic": t.statistic, "df": t.df, "p": t.pvalue, "ci_low": ci.low, "ci_high": ci.high, "effect": cohen_d(a, b)})

# --- paired t ---
xa = np.array(r3(rng.normal(50, 5, 30)))
xb = np.array(r3(xa + rng.normal(-0.8, 1.5, 30)))
t = stats.ttest_rel(xa, xb)
ci = t.confidence_interval(0.95)
d = xa - xb
add("paired_t", {"test": "paired_t", "value": "a", "value2": "b"}, {"a": list(xa), "b": list(xb)},
    {"statistic": t.statistic, "df": t.df, "p": t.pvalue, "ci_low": ci.low, "ci_high": ci.high, "effect": d.mean() / d.std(ddof=1)})

# --- Mann-Whitney (with ties, and without) ---
for name, dec, sizes in (("mann_whitney_ties", 0, [25, 30]), ("mann_whitney", 3, [50, 60])):
    g, x = grouped(sizes, [10, 11.5], [3, 3], d=dec)
    _, (a, b) = split(g, x)
    u = stats.mannwhitneyu(a, b, method="asymptotic")
    add(name, {"test": "mann_whitney", "value": "x", "group": "g", "levels": ["G1", "G2"]}, {"g": g, "x": x},
        {"statistic": u.statistic, "p": u.pvalue, "effect": 2 * u.statistic / (len(a) * len(b)) - 1})

# --- one-way ANOVA, Welch's ANOVA, Kruskal-Wallis ---
g, x = grouped([20, 25, 30], [5, 5.8, 6.4], [1, 1.5, 2])
_, gs = split(g, x)
f = stats.f_oneway(*gs)
N, k = sum(map(len, gs)), len(gs)
add("anova", {"test": "anova", "value": "x", "group": "g"}, {"g": g, "x": x},
    {"statistic": f.statistic, "df": k - 1, "df2": N - k, "p": f.pvalue, "effect": eta2(gs)})

w = np.array([len(a) / a.var(ddof=1) for a in gs])
mw = (w * np.array([a.mean() for a in gs])).sum() / w.sum()
A = (w * (np.array([a.mean() for a in gs]) - mw) ** 2).sum() / (k - 1)
tmp = (((1 - w / w.sum()) ** 2) / (np.array([len(a) for a in gs]) - 1)).sum()
F = A / (1 + 2 * (k - 2) / (k * k - 1) * tmp)
df2 = (k * k - 1) / (3 * tmp)
add("welch_anova", {"test": "welch_anova", "value": "x", "group": "g"}, {"g": g, "x": x},
    {"statistic": F, "df": k - 1, "df2": df2, "p": stats.f.sf(F, k - 1, df2), "effect": eta2(gs)})

g, x = grouped([15, 18, 22, 20], [3, 3.5, 4.5, 3.2], [1.2, 1, 1.5, 1], d=0)
_, gs = split(g, x)
h = stats.kruskal(*gs)
add("kruskal_ties", {"test": "kruskal", "value": "x", "group": "g"}, {"g": g, "x": x},
    {"statistic": h.statistic, "df": len(gs) - 1, "p": h.pvalue, "effect": h.statistic / (sum(map(len, gs)) - 1)})

# --- Tukey HSD (moderate df, and a small df that stresses the studentized range) ---
for name, sizes, means, sds in (("tukey_hsd", [20, 24, 18, 30], [10, 10.5, 12, 10.2], [2, 2, 2.5, 1.8]),
                                ("tukey_hsd_small_df", [4, 4, 5], [1, 2.5, 4], [1, 1, 1])):
    g, x = grouped(sizes, means, sds)
    levels, gs = split(g, x)
    res = stats.tukey_hsd(*gs)
    ci = res.confidence_interval(0.95)
    pairs = []
    for i in range(len(gs)):
        for j in range(i + 1, len(gs)):
            pairs.append({"a": levels[i], "b": levels[j], "diff": float(res.statistic[i, j]), "p": float(res.pvalue[i, j]),
                          "ci_low": float(ci.low[i, j]), "ci_high": float(ci.high[i, j])})
    add(name, {"test": "tukey_hsd", "value": "x", "group": "g"}, {"g": g, "x": x},
        {"df": sum(sizes) - len(sizes), "effect": eta2(gs), "pairs": pairs})

# --- chi-square of independence (3x4 and a 2x2 with Yates) ---
for name, ra, cb, probs in (("chi2_independence", ["r1", "r2", "r3"], ["c1", "c2", "c3", "c4"], None),
                            ("chi2_independence_2x2", ["yes", "no"], ["on", "off"], None)):
    n = 300 if len(ra) == 3 else 120
    a_ = list(rng.choice(ra, n))
    b_ = [str(rng.choice(cb, p=[0.6, 0.4] if (len(cb) == 2 and v == "yes") else None)) for v in a_]
    a_ = [str(v) for v in a_]
    table = np.array([[sum(1 for p, q in zip(a_, b_) if p == r and q == c) for c in sorted(cb)] for r in sorted(ra)])
    c2 = stats.chi2_contingency(table)
    v = stats.contingency.association(table, method="cramer")
    add(name, {"test": "chi2_independence", "group": "a", "outcome": "b"}, {"a": a_, "b": b_},
        {"statistic": c2.statistic, "df": c2.dof, "p": c2.pvalue, "effect": v})

# --- chi-square goodness of fit (uniform) ---
cats = [str(v) for v in rng.choice(["w", "x", "y", "z"], 200, p=[0.3, 0.25, 0.25, 0.2])]
obs = np.array([cats.count(c) for c in sorted(set(cats))])
gof = stats.chisquare(obs)
add("chi2_gof", {"test": "chi2_gof", "outcome": "o"}, {"o": cats},
    {"statistic": gof.statistic, "df": len(obs) - 1, "p": gof.pvalue, "effect": math.sqrt(gof.statistic / obs.sum())})

# --- z-tests for proportions ---
outc = [str(v) for v in rng.choice(["yes", "no"], 200, p=[0.47, 0.53])]
xs, n, p0 = outc.count("yes"), len(outc), 0.4
z = (xs / n - p0) / math.sqrt(p0 * (1 - p0) / n)
wil = stats.binomtest(xs, n).proportion_ci(0.95, method="wilson")
add("z_prop_1", {"test": "z_prop_1", "outcome": "o", "success": "yes", "p0": p0}, {"o": outc},
    {"statistic": z, "p": 2 * stats.norm.sf(abs(z)), "ci_low": wil.low, "ci_high": wil.high,
     "effect": 2 * math.asin(math.sqrt(xs / n)) - 2 * math.asin(math.sqrt(p0))})

grp = ["A"] * 150 + ["B"] * 170
outc = [str(v) for v in rng.choice(["yes", "no"], 150, p=[0.35, 0.65])] + [str(v) for v in rng.choice(["yes", "no"], 170, p=[0.5, 0.5])]
x1, x2 = outc[:150].count("yes"), outc[150:].count("yes")
p1, p2, pp = x1 / 150, x2 / 170, (x1 + x2) / 320
z = (p1 - p2) / math.sqrt(pp * (1 - pp) * (1 / 150 + 1 / 170))
se = math.sqrt(p1 * (1 - p1) / 150 + p2 * (1 - p2) / 170)
zc = stats.norm.ppf(0.975)
add("z_prop_2", {"test": "z_prop_2", "group": "g", "levels": ["A", "B"], "outcome": "o", "success": "yes"}, {"g": grp, "o": outc},
    {"statistic": z, "p": 2 * stats.norm.sf(abs(z)), "ci_low": p1 - p2 - zc * se, "ci_high": p1 - p2 + zc * se,
     "effect": 2 * math.asin(math.sqrt(p1)) - 2 * math.asin(math.sqrt(p2))})

# --- z-test for a mean with a known sigma ---
xv = np.array(r3(rng.normal(101, 15, 80)))
sigma, mu0 = 15.0, 100.0
z = (xv.mean() - mu0) / (sigma / math.sqrt(len(xv)))
add("z_mean", {"test": "z_mean", "value": "x", "sigma": sigma, "mu0": mu0}, {"x": list(xv)},
    {"statistic": z, "p": 2 * stats.norm.sf(abs(z)), "ci_low": xv.mean() - zc * sigma / math.sqrt(len(xv)),
     "ci_high": xv.mean() + zc * sigma / math.sqrt(len(xv)), "effect": (xv.mean() - mu0) / sigma})

# --- correlations ---
cx = np.array(r3(rng.normal(0, 1, 60)))
cy = np.array(r3(0.4 * cx + rng.normal(0, 1, 60)))
pr = stats.pearsonr(cx, cy)
ci = pr.confidence_interval(0.95)
add("pearson", {"test": "pearson", "value": "x", "value2": "y"}, {"x": list(cx), "y": list(cy)},
    {"statistic": pr.statistic, "df": 58, "p": pr.pvalue, "ci_low": ci.low, "ci_high": ci.high, "effect": pr.statistic})

sx = np.round(cx * 2)  # ties
sy = np.round(cy * 2)
sp = stats.spearmanr(sx, sy)
zz, hh = math.atanh(sp.statistic), zc / math.sqrt(len(sx) - 3)
add("spearman_ties", {"test": "spearman", "value": "x", "value2": "y"}, {"x": list(map(float, sx)), "y": list(map(float, sy))},
    {"statistic": sp.statistic, "df": 58, "p": sp.pvalue, "ci_low": math.tanh(zz - hh), "ci_high": math.tanh(zz + hh), "effect": sp.statistic})

# --- normality (skewed and normal) ---
for name, vals in (("normality_skewed", r3(rng.exponential(2.0, 120))), ("normality_normal", r3(rng.normal(5, 1, 200)))):
    nt = stats.normaltest(vals)
    add(name, {"test": "normality", "value": "x"}, {"x": vals}, {"statistic": nt.statistic, "df": 2, "p": nt.pvalue})

out = {"_source": f"scripts/make_stats_fixtures.py, SciPy {scipy.__version__}, NumPy {np.__version__}", "cases": cases}
with open(sys.argv[1], "w", encoding="utf-8", newline="\n") as fh:
    json.dump(out, fh, indent=1)
    fh.write("\n")
print(f"{len(cases)} cases -> {sys.argv[1]}")
