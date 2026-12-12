"""Worker environment verification (run with the worker venv's pytest).

    python_worker\\.venv\\Scripts\\python -m pytest -q python_worker\\tests

Each test exercises the library a little rather than only importing it, and the
SMOTE test also asserts the train-fold-only rule required by the project plan.
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
import pytest

WORKER_SRC = Path(__file__).resolve().parents[1] / "src"
RNG = np.random.default_rng(42)


def _classification(n: int = 600, imbalance: float = 0.1):
    X = RNG.normal(size=(n, 6))
    y = (X[:, 0] + 0.5 * X[:, 1] + RNG.normal(scale=0.5, size=n) > np.quantile(X[:, 0], 1 - imbalance)).astype(int)
    return X, y


def test_python_is_313_x64():
    assert sys.version_info[:2] == (3, 13)
    assert sys.maxsize > 2**32


def test_scipy_and_numpy_numerics():
    from scipy import linalg, stats

    a = np.array([[4.0, 1.0], [1.0, 3.0]])
    x = linalg.solve(a, np.array([1.0, 2.0]))
    np.testing.assert_allclose(a @ x, [1.0, 2.0])
    assert abs(stats.norm.ppf(0.975) - 1.959963984540054) < 1e-12


def test_pyarrow_ipc_and_parquet_roundtrip(tmp_path):
    import pyarrow as pa
    import pyarrow.ipc as ipc
    import pyarrow.parquet as pq

    t = pa.table({"k": pa.array(range(1000), pa.int64()), "v": pa.array(np.linspace(0, 1, 1000))})
    with ipc.new_file(tmp_path / "t.arrow", t.schema) as w:
        w.write_table(t)
    assert ipc.open_file(tmp_path / "t.arrow").read_all().equals(t)
    pq.write_table(t, tmp_path / "t.parquet")
    assert pq.read_table(tmp_path / "t.parquet").equals(t)


def test_native_arrow_ipc_file_if_provided():
    """Reads an IPC file produced by the native dependency check (EDA_NATIVE_IPC)."""
    path = os.environ.get("EDA_NATIVE_IPC")
    if not path:
        pytest.skip("EDA_NATIVE_IPC not set (run via scripts/verify_dependencies.ps1)")
    import pyarrow as pa
    import pyarrow.ipc as ipc

    with pa.memory_map(path, "r") as src:
        table = ipc.open_file(src).read_all()
    table.validate(full=True)
    assert table.num_rows == 10000
    assert table.column("k").to_pylist()[:3] == [0, 1, 2]


def test_native_parquet_file_if_provided():
    """Reads a Parquet file written by DuckDB (EDA_NATIVE_PARQUET): cross-implementation check."""
    path = os.environ.get("EDA_NATIVE_PARQUET")
    if not path:
        pytest.skip("EDA_NATIVE_PARQUET not set (run via scripts/verify_dependencies.ps1)")
    import pyarrow.compute as pc
    import pyarrow.parquet as pq

    t = pq.read_table(path)
    assert t.num_rows == 200000
    assert t.column_names == ["k", "turbine", "v", "s"]
    assert t.column("s").null_count == len(range(0, 200000, 97))
    mask = pc.and_(pc.equal(t.column("turbine"), 7), pc.greater(t.column("v"), 100))
    assert pc.sum(mask).as_py() == 2000  # same answer as the native dep_parquet check


def test_sklearn_pipeline_fit():
    from sklearn.linear_model import LogisticRegression
    from sklearn.pipeline import make_pipeline
    from sklearn.preprocessing import StandardScaler

    X, y = _classification()
    model = make_pipeline(StandardScaler(), LogisticRegression(max_iter=500)).fit(X, y)
    assert model.score(X, y) > 0.8


def test_smote_runs_only_inside_training_fold():
    from imblearn.over_sampling import SMOTE
    from imblearn.pipeline import Pipeline
    from sklearn.linear_model import LogisticRegression
    from sklearn.model_selection import TimeSeriesSplit

    X, y = _classification(800)
    seen_fit_sizes = []

    class RecordingLR(LogisticRegression):
        def fit(self, X_, y_, **kw):
            seen_fit_sizes.append((len(X_), int(y_.sum())))
            return super().fit(X_, y_, **kw)

    pipe = Pipeline([("smote", SMOTE(random_state=0)), ("clf", RecordingLR(max_iter=500))])
    for train, test in TimeSeriesSplit(n_splits=3).split(X):
        pipe.fit(X[train], y[train])
        n_resampled, pos = seen_fit_sizes[-1]
        assert n_resampled > len(train) and pos * 2 == n_resampled  # balanced, train rows only
        pred = pipe.predict(X[test])  # sampler is NOT applied at predict time
        assert len(pred) == len(test)


@pytest.mark.parametrize("lib", ["xgboost", "lightgbm", "catboost"])
def test_gradient_boosting_fits(lib):
    X, y = _classification()
    if lib == "xgboost":
        import xgboost as xgb

        m = xgb.XGBClassifier(n_estimators=20, max_depth=3, n_jobs=1, tree_method="hist")
    elif lib == "lightgbm":
        import lightgbm as lgb

        m = lgb.LGBMClassifier(n_estimators=20, num_leaves=15, n_jobs=1, verbose=-1)
    else:
        import catboost as cb

        m = cb.CatBoostClassifier(iterations=20, depth=3, thread_count=1, verbose=False, allow_writing_files=False)
    m.fit(X, y)
    assert ((m.predict(X).ravel() > 0.5) == (y > 0.5)).mean() > 0.8


def test_optuna_study_runs():
    import optuna

    optuna.logging.set_verbosity(optuna.logging.WARNING)
    study = optuna.create_study(sampler=optuna.samplers.TPESampler(seed=0))
    study.optimize(lambda t: (t.suggest_float("x", -5, 5) - 2) ** 2, n_trials=30)
    assert abs(study.best_params["x"] - 2) < 1.0


def test_worker_starts_without_loading_torch():
    env = dict(os.environ, PYTHONPATH=str(WORKER_SRC))
    t0 = time.perf_counter()
    # Launched exactly as the native app will launch it: a separate interpreter process.
    out = subprocess.run([sys.executable, "-m", "eda_worker", "--selftest"],
                         capture_output=True, text=True, env=env, timeout=300)
    elapsed = time.perf_counter() - t0
    assert out.returncode == 0, out.stdout + out.stderr
    report = json.loads(out.stdout)
    assert report["ok"] and report["torch_loaded_without_flag"] is False
    assert all(m["ok"] for m in report["modules"].values())
    print(f"worker selftest wall time {elapsed:.2f} s; in-process {report['total_ms']} ms")
