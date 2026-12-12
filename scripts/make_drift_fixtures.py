"""Generate SciPy reference results for dataset compare / drift (src/analytics/Drift).

Run once in the worker venv and commit the output:
    python_worker/.venv/Scripts/python.exe -I scripts/make_drift_fixtures.py tests/fixtures/drift_scipy.json

Each case holds two small seeded datasets A and B (one column each, NULLs as null) and the
expected numbers: KS D (scipy.stats.ks_2samp) with the asymptotic p (kstwobign.sf(sqrt(en) D),
en = nA nB / (nA + nB)); chi-square of the 2 x k table (chi2_contingency, Yates on 2 x 2) with
Cramer's V; PSI over the deciles of A (numpy 'linear' = DuckDB quantile_cont, bin = number of
edges <= x, empty shares raised to 1e-4); Cohen's d (B - A, pooled SD); medians.
eda_unit_stats (tests/unit/test_drift.cpp) loads them into DuckDB, runs the engine and compares.
"""

import json
import math
import sys

import numpy as np
import scipy
from scipy import stats

rng = np.random.default_rng(20261202)
FLOOR = 1e-4


def r3(a):
    return [round(float(v), 3) for v in a]


def psi(a, b):
    a = np.maximum(a, FLOOR)
    b = np.maximum(b, FLOOR)
    return float(((b - a) * np.log(b / a)).sum())


def numeric_case(name, a, b):
    fa = np.array([v for v in a if v is not None and math.isfinite(v)])
    fb = np.array([v for v in b if v is not None and math.isfinite(v)])
    ks = stats.ks_2samp(fa, fb)
    en = len(fa) * len(fb) / (len(fa) + len(fb))
    edges = np.unique(np.quantile(fa, [i / 10 for i in range(1, 10)], method="linear"))
    ca = np.bincount(np.searchsorted(edges, fa, side="right"), minlength=len(edges) + 1)
    cb = np.bincount(np.searchsorted(edges, fb, side="right"), minlength=len(edges) + 1)
    pooled = math.sqrt(((len(fa) - 1) * fa.var(ddof=1) + (len(fb) - 1) * fb.var(ddof=1)) / (len(fa) + len(fb) - 2))
    return {"name": name, "kind": "numeric", "a": a, "b": b,
            "expect": {"statistic": float(ks.statistic), "p": float(stats.kstwobign.sf(math.sqrt(en) * ks.statistic)),
                       "psi": psi(ca / ca.sum(), cb / cb.sum()), "effect": (fb.mean() - fa.mean()) / pooled,
                       "median_a": float(np.median(fa)), "median_b": float(np.median(fb)),
                       "mean_a": float(fa.mean()), "mean_b": float(fb.mean()),
                       "missing_a": sum(v is None for v in a) / len(a), "missing_b": sum(v is None for v in b) / len(b)}}


def category_case(name, a, b):
    levels = sorted({v for v in a + b if v is not None})
    ca = np.array([sum(v == lv for v in a) for lv in levels], dtype=float)
    cb = np.array([sum(v == lv for v in b) for lv in levels], dtype=float)
    chi2, p, dof, _ = stats.chi2_contingency(np.array([ca, cb]))
    raw = stats.chi2_contingency(np.array([ca, cb]), correction=False)[0]
    v = math.sqrt(raw / ((ca.sum() + cb.sum()) * (min(2, len(levels)) - 1)))
    return {"name": name, "kind": "category", "a": a, "b": b,
            "expect": {"statistic": float(chi2), "p": float(p), "df": float(dof), "effect": v,
                       "psi": psi(ca / ca.sum(), cb / cb.sum()),
                       "missing_a": sum(x is None for x in a) / len(a), "missing_b": sum(x is None for x in b) / len(b)}}


def with_nulls(values, k):
    values = list(values)
    for i in rng.choice(len(values), k, replace=False):
        values[int(i)] = None
    return values


cases = [
    numeric_case("shifted_normal", r3(rng.normal(10, 2, 300)), r3(rng.normal(11, 2.5, 250))),
    numeric_case("same_distribution_ties", [float(v) for v in rng.integers(0, 8, 200)], [float(v) for v in rng.integers(0, 8, 180)]),
    numeric_case("skewed_with_nulls", with_nulls(r3(rng.exponential(3, 400)), 20), with_nulls(r3(rng.exponential(4, 350) + 0.5), 35)),
    category_case("levels_shift", list(rng.choice(["red", "green", "blue", "grey"], 300, p=[0.4, 0.3, 0.2, 0.1])),
                  with_nulls(rng.choice(["red", "green", "blue", "grey"], 280, p=[0.25, 0.3, 0.25, 0.2]), 14)),
    category_case("two_levels_yates", list(rng.choice(["yes", "no"], 120, p=[0.3, 0.7])), list(rng.choice(["yes", "no"], 140, p=[0.45, 0.55]))),
]
for c in cases:
    for k in ("a", "b"):
        c[k] = [None if v is None else (str(v) if c["kind"] == "category" else float(v)) for v in c[k]]

out = {"generator": "scripts/make_drift_fixtures.py", "scipy": scipy.__version__, "numpy": np.__version__, "cases": cases}
with open(sys.argv[1], "w", encoding="utf-8", newline="\n") as f:
    json.dump(out, f, indent=1)
    f.write("\n")
print(f"{len(cases)} cases -> {sys.argv[1]}")
