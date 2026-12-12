"""Worker job protocol, exercised end-to-end as a separate process (as the app will run it):
manifest in -> Arrow IPC / Parquet data -> small training task -> schema-valid JSON out,
and every failure mode -> structured error JSON + non-zero exit code (never a hang or bare crash)."""
from __future__ import annotations

import json
import os
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

from schema_check import validate_result

SRC = Path(__file__).resolve().parents[1] / "src"


def run_worker(manifest: dict | str, tmp: Path, name: str = "job.json", timeout: int = 300):
    mpath = tmp / name
    mpath.write_text(manifest if isinstance(manifest, str) else json.dumps(manifest), encoding="utf-8")
    env = dict(os.environ, PYTHONPATH=str(SRC))
    proc = subprocess.run([sys.executable, "-m", "eda_worker", "--job", str(mpath)], capture_output=True, text=True,
                          env=env, timeout=timeout)
    result_path = Path(json.loads(proc.stdout.strip().splitlines()[-1])["result_path"])
    result = json.loads(result_path.read_text(encoding="utf-8"))
    assert validate_result(result) == [], validate_result(result)  # every result, ok or error, matches the schema
    assert not list(result_path.parent.glob(result_path.name + ".tmp-*")), "temporary result file left behind"
    return proc.returncode, result, proc


@pytest.fixture(scope="module")
def data_files(tmp_path_factory):
    import pyarrow as pa
    import pyarrow.ipc as ipc
    import pyarrow.parquet as pq

    d = tmp_path_factory.mktemp("worker")
    rng = np.random.default_rng(7)
    n = 2000
    # seconds resolution: Arrow timestamps support s/ms/us/ns, not numpy's minute unit
    ts = (np.datetime64("2024-01-01T00:00", "m") + np.arange(n) * np.timedelta64(10, "m")).astype("datetime64[s]")
    wind = rng.gamma(4, 2, n)
    power = np.clip(3000 * ((wind - 3) / 9) ** 3, 0, 3000) + rng.normal(0, 50, n)
    # Faults are rare (~2%) except at high wind (>14 m/s, ~90%), so a model can beat the majority baseline.
    fault = (rng.random(n) < 0.02 + 0.9 * (wind > 14)).astype(np.int64)
    t = pa.table({"ts": pa.array(ts), "wind": wind, "temp": rng.normal(10, 5, n), "power": power, "fault": fault})
    # Shuffle row order on disk: the worker must sort by time itself for a chronological split.
    perm = rng.permutation(n)
    t = t.take(pa.array(perm))
    with ipc.new_file(d / "train.arrow", t.schema) as w:
        w.write_table(t)
    pq.write_table(t, d / "train.parquet")
    return d


@pytest.mark.parametrize("fmt", ["arrow", "parquet"])
def test_regression_job_reads_file_trains_and_reports(data_files, tmp_path, fmt):
    code, res, proc = run_worker({"job_id": f"reg-{fmt}", "data_path": str(data_files / f"train.{fmt}"),
                                  "task": "regression", "target": "power", "features": ["wind", "temp"],
                                  "time_column": "ts", "model": "lightgbm"}, tmp_path)
    assert code == 0, proc.stderr
    assert res["status"] == "ok" and res["job_id"] == f"reg-{fmt}"
    assert res["model"]["name"] == "lightgbm" and res["model"]["preprocessing_fit_on"] == "train"
    assert res["data"] == {"format": fmt, "rows": 2000, "columns": 5, "features": ["wind", "temp"], "n_features": 2,
                           "target": "power"}
    assert res["split"] == {"kind": "chronological", "train_rows": 1600, "validation_rows": 400}
    assert res["leakage_checks"]["train_strictly_before_validation"] is True
    assert res["leakage_checks"]["max_train_time"] < res["leakage_checks"]["min_validation_time"]
    assert set(res["metrics"]) == {"train", "validation"}
    assert res["metrics"]["validation"]["mae"] < res["baseline"]["validation"]["mae"]  # beats the naive baseline
    assert {"lightgbm", "numpy", "pyarrow"} <= set(res["versions"])
    assert set(res["timings_ms"]) == {"load", "fit", "predict", "total"}


def test_scaler_is_fitted_on_train_rows_only(data_files, tmp_path):
    """Ridge pipeline: re-fitting the same scaler on the first 80% (chronological) reproduces the worker's train metric."""
    code, res, _ = run_worker({"job_id": "ridge", "data_path": str(data_files / "train.arrow"), "task": "regression",
                               "target": "power", "features": ["wind", "temp"], "time_column": "ts", "model": "ridge"},
                              tmp_path)
    assert code == 0 and res["model"]["preprocessing"] == ["StandardScaler"]
    import pyarrow.ipc as ipc
    from sklearn.linear_model import Ridge
    from sklearn.metrics import mean_absolute_error
    from sklearn.pipeline import make_pipeline
    from sklearn.preprocessing import StandardScaler

    t = ipc.open_file(data_files / "train.arrow").read_all().sort_by("ts")
    X = np.column_stack([t.column("wind").to_numpy(), t.column("temp").to_numpy()])
    y = t.column("power").to_numpy()
    pipe = make_pipeline(StandardScaler(), Ridge()).fit(X[:1600], y[:1600])
    assert res["metrics"]["train"]["mae"] == pytest.approx(mean_absolute_error(y[:1600], pipe.predict(X[:1600])), rel=1e-9)
    assert res["metrics"]["validation"]["mae"] == pytest.approx(mean_absolute_error(y[1600:], pipe.predict(X[1600:])), rel=1e-9)


def test_classification_job_with_xgboost(data_files, tmp_path):
    code, res, proc = run_worker({"job_id": "clf", "data_path": str(data_files / "train.parquet"), "task": "classification",
                                  "target": "fault", "features": ["wind", "temp"], "time_column": "ts",
                                  "model": "xgboost"}, tmp_path)
    assert code == 0, proc.stderr
    assert res["status"] == "ok" and res["baseline"]["name"] == "majority_class"
    for part in ("train", "validation"):
        assert 0.0 <= res["metrics"][part]["balanced_accuracy"] <= 1.0
    assert res["metrics"]["validation"]["balanced_accuracy"] > res["baseline"]["validation"]["balanced_accuracy"]


@pytest.mark.parametrize("manifest, exit_code, kind", [
    ("{not json", 2, "invalid_json"),
    ("[1, 2]", 2, "invalid_manifest"),
    ({"task": "regression"}, 2, "invalid_manifest"),
    ({"data_path": "x.arrow", "task": "regression", "target": "power", "model": "logistic"}, 2, "invalid_manifest"),
    ({"data_path": "x.arrow", "task": "regression", "target": "p", "model": "ridge", "validation_fraction": 0.9}, 2,
     "invalid_manifest"),
    ({"data_path": "Z:/missing/file.arrow", "task": "regression", "target": "power", "model": "ridge"}, 3, "missing_data"),
])
def test_invalid_jobs_return_structured_errors(tmp_path, manifest, exit_code, kind):
    code, res, _ = run_worker(manifest, tmp_path)
    assert code == exit_code
    assert res["status"] == "error" and res["error"]["kind"] == kind and res["exit_code"] == exit_code


@pytest.mark.parametrize("extra, kind", [
    ({"target": "nope"}, "unknown_column"),
    ({"target": "power", "features": ["wind", "power"]}, "leakage"),          # target used as a feature
    ({"target": "power", "features": ["wind", "ts"], "time_column": "ts"}, "leakage"),  # time index as a feature
    ({"task": "classification", "model": "random_forest", "target": "power", "features": ["wind"]}, "invalid_target"),
])
def test_data_and_leakage_errors(data_files, tmp_path, extra, kind):
    manifest = {"data_path": str(data_files / "train.arrow"), "task": "regression", "model": "ridge", **extra}
    code, res, _ = run_worker(manifest, tmp_path)
    assert (code, res["error"]["kind"]) == (3, kind), res


def test_corrupt_input_file(tmp_path):
    corrupt = tmp_path / "corrupt.arrow"
    corrupt.write_bytes(b"not an arrow file")
    code, res, _ = run_worker({"data_path": str(corrupt), "task": "regression", "target": "x", "model": "ridge"}, tmp_path)
    assert (code, res["error"]["kind"]) == (3, "unreadable_data")
