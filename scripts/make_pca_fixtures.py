"""Generate scikit-learn reference results for the PCA engine (src/analytics/Pca).

Run once in the worker venv and commit the output:
    python_worker/.venv/Scripts/python.exe -I scripts/make_pca_fixtures.py tests/fixtures/pca_sklearn.json

The data are 60 seeded rows of 5 related columns with different units and offsets. Expected:
explained variance, its ratio, the components (the largest weight made positive, as the engine
does) and the scores of the first rows, with and without a common scale (sample standard
deviation, n - 1). eda_unit_stats (tests/unit/test_pca.cpp) compares.
"""

import json
import sys

import numpy as np
import sklearn
from sklearn.decomposition import PCA

rng = np.random.default_rng(20261201)
n = 60
f1, f2 = rng.normal(size=n), rng.normal(size=n)
x = np.column_stack([
    20 + 3 * f1 + rng.normal(0, 0.8, n),
    1e6 + 250 * f1 - 90 * f2 + rng.normal(0, 60, n),
    0.02 * f2 + rng.normal(0, 0.006, n),
    -5 + 2 * f1 + 2 * f2 + rng.normal(0, 1.5, n),
    rng.normal(100, 12, n),
])
x = np.round(x, 5)
names = ["temp", "pressure", "ratio", "offset", "noise"]

cases = []
for standardize in (True, False):
    z = x - x.mean(axis=0)
    if standardize:
        z = z / x.std(axis=0, ddof=1)
    pca = PCA(svd_solver="full").fit(z)
    sign = np.array([1.0 if c[np.argmax(np.abs(c))] > 0 else -1.0 for c in pca.components_])
    cases.append({
        "standardize": standardize,
        "variance": pca.explained_variance_.tolist(),
        "share": pca.explained_variance_ratio_.tolist(),
        "weights": (pca.components_ * sign[:, None]).tolist(),
        "scores": (pca.transform(z) * sign)[:5].tolist(),
    })

out = {
    "_source": f"scripts/make_pca_fixtures.py, scikit-learn {sklearn.__version__}, NumPy {np.__version__}",
    "columns": {name: x[:, i].tolist() for i, name in enumerate(names)},
    "order": names,
    "cases": cases,
}
with open(sys.argv[1], "w", encoding="utf-8", newline="\n") as fh:
    json.dump(out, fh, indent=1)
    fh.write("\n")
print(f"{len(cases)} cases -> {sys.argv[1]}")
