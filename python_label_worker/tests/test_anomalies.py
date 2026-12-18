"""Unusual rows (v1.2 U2): injected anomalies are found at 1% (recall >= 0.9), rows outside the fit never change it."""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np
import pyarrow as pa
import pyarrow.parquet as pq
import pytest

from eda_label_worker import anomalies


def rows(n=5000, seed=3):
    """Two correlated columns and one free one; every 100th row (1%) is 6 to 9 sd out, each in its own
    random direction (injected rows that sit together would be a small cluster, not anomalies)."""
    rng = np.random.default_rng(seed)
    a = rng.standard_normal(n)
    b = 0.9 * a + 0.4359 * rng.standard_normal(n)
    c = rng.standard_normal(n)
    x = np.column_stack([a, b, c])
    injected = np.arange(n) % 100 == 0
    k = int(injected.sum())
    d = rng.standard_normal((k, 3))
    x[injected] = d / np.linalg.norm(d, axis=1, keepdims=True) * rng.uniform(6, 9, (k, 1))
    return x, injected


def job(tmp_path: Path, x, fit=None, **extra) -> dict:
    fit = np.ones(len(x), dtype=bool) if fit is None else fit
    cols = {"id": pa.array(range(len(x)), pa.int64()), "fit": pa.array(fit.tolist(), pa.bool_())}
    for j in range(x.shape[1]):
        cols[f"x{j}"] = pa.array(x[:, j], pa.float64())
    pq.write_table(pa.table(cols), tmp_path / "in.parquet")
    return {"manifest_version": 1, "job_id": "a1", "data_path": str(tmp_path / "in.parquet"),
            "output_path": str(tmp_path / "out.parquet"), "threads": 2, **extra}


@pytest.mark.parametrize("method", ["isolation_forest", "lof"])
def test_injected_anomalies_are_found_at_one_percent(tmp_path, method):
    x, injected = rows()
    r = anomalies.run(job(tmp_path, x, method=method, contamination=0.01))
    assert r["status"] == "ok"
    assert abs(r["flagged_fit_rows"] - 50) <= 2, "1% of the fitted rows"
    out = pq.read_table(tmp_path / "out.parquet").to_pydict()
    assert out["id"] == list(range(len(x)))
    flag = np.array(out["is_anomaly"])
    recall = flag[injected].mean()
    assert recall >= 0.9, recall
    score = np.array(out["anomaly_score"])
    assert score[injected].mean() > score[~injected].mean()


@pytest.mark.parametrize("method", ["isolation_forest", "lof"])
def test_rows_outside_the_fit_never_change_it(tmp_path, method):
    x, injected = rows()
    fit = np.arange(len(x)) % 5 != 0  # the "train split"
    r = anomalies.run(job(tmp_path, x, fit=fit, method=method, contamination=0.01))
    assert r["fit_rows"] == int(fit.sum())
    scores = np.array(pq.read_table(tmp_path / "out.parquet").column("anomaly_score").to_pylist())
    alone = tmp_path / "alone"
    alone.mkdir()
    anomalies.run(job(alone, x[fit], method=method, contamination=0.01))
    again = np.array(pq.read_table(alone / "out.parquet").column("anomaly_score").to_pylist())
    assert np.allclose(scores[fit], again), "the fitted rows' scores do not depend on the other rows"
    test = ~fit
    assert np.array(pq.read_table(tmp_path / "out.parquet").column("is_anomaly").to_pylist())[test & injected].mean() >= 0.8


def test_bad_manifests_and_data_are_clear_errors(tmp_path):
    x, _ = rows(200)
    with pytest.raises(anomalies.JobError, match="unsupported method"):
        anomalies.run(job(tmp_path, x, method="mahalanobis"))
    with pytest.raises(anomalies.JobError, match="'contamination' must be"):
        anomalies.run(job(tmp_path, x, method="lof", contamination=0.5))
    with pytest.raises(anomalies.JobError, match="at least 20 rows"):
        anomalies.run(job(tmp_path, x[:10], method="lof"))
    bad = x.copy()
    bad[3, 1] = np.inf
    with pytest.raises(anomalies.JobError, match="finite"):
        anomalies.run(job(tmp_path, bad, method="isolation_forest"))


def test_run_file_writes_the_result_next_to_the_manifest(tmp_path):
    x, _ = rows(500)
    path = tmp_path / "manifest.json"
    path.write_text(json.dumps(job(tmp_path, x, method="isolation_forest", contamination=0.02)), encoding="utf-8")
    assert anomalies.run_file(str(path)) == 0
    result = json.loads((tmp_path / "manifest.json.result.json").read_text(encoding="utf-8"))
    assert result["status"] == "ok" and result["flagged_fit_rows"] == 10
    path.write_text(json.dumps(job(tmp_path, x, method="nope")), encoding="utf-8")
    assert anomalies.run_file(str(path)) != 0
