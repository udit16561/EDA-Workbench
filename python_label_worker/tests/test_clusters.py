"""Clusters of table rows (v1.2 U1): blobs are found, noise is "noise", rows outside the fit never change the fit."""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np
import pyarrow as pa
import pyarrow.parquet as pq
import pytest

from eda_label_worker import clusters


def blobs(sizes=(120, 80, 40), spread=0.3, seed=1):
    rng = np.random.default_rng(seed)
    centres = np.array([[0.0, 0.0], [6.0, 0.0], [0.0, 6.0]])
    x = np.vstack([c + spread * rng.standard_normal((n, 2)) for c, n in zip(centres, sizes)])
    truth = np.repeat(np.arange(len(sizes)), sizes)
    return x, truth


def job(tmp_path: Path, x, fit=None, **extra) -> dict:
    fit = np.ones(len(x), dtype=bool) if fit is None else fit
    cols = {"id": pa.array(range(1000, 1000 + len(x)), pa.int64()), "fit": pa.array(fit.tolist(), pa.bool_())}
    for j in range(x.shape[1]):
        cols[f"x{j}"] = pa.array(x[:, j], pa.float64())
    pq.write_table(pa.table(cols), tmp_path / "in.parquet")
    return {"manifest_version": 1, "job_id": "c1", "data_path": str(tmp_path / "in.parquet"),
            "output_path": str(tmp_path / "out.parquet"), "threads": 2, **extra}


def ari(a, b) -> float:
    from sklearn.metrics import adjusted_rand_score

    return adjusted_rand_score(a, b)


@pytest.mark.parametrize("method", ["hdbscan", "agglomerative"])
def test_blobs_are_found_and_numbered_by_size(tmp_path, method):
    x, truth = blobs()
    r = clusters.run(job(tmp_path, x, method=method, k=3))
    assert r["status"] == "ok"
    assert [c["cluster"] for c in r["clusters"]] == ["1", "2", "3"]
    assert [c["rows"] for c in r["clusters"]] == sorted((c["rows"] for c in r["clusters"]), reverse=True)
    out = pq.read_table(tmp_path / "out.parquet").to_pydict()
    assert out["id"] == list(range(1000, 1000 + len(x)))
    found = np.array(out["cluster"])
    kept = found != "noise"
    assert kept.mean() >= 0.9
    assert ari(truth[kept], found[kept]) >= 0.9
    assert ("cluster_prob" in out) == (method == "hdbscan")
    assert ("cluster_distance" in out) == (method == "agglomerative")


def test_hdbscan_calls_far_points_noise(tmp_path):
    x, _ = blobs()
    far = np.array([[30.0, 30.0], [-30.0, 25.0], [25.0, -30.0]])
    r = clusters.run(job(tmp_path, np.vstack([x, far]), method="hdbscan"))
    out = pq.read_table(tmp_path / "out.parquet").to_pydict()
    assert out["cluster"][-3:] == ["noise"] * 3
    assert r["noise_rows"] >= 3
    assert all(p == 0 for p in out["cluster_prob"][-3:])


@pytest.mark.parametrize("method", ["hdbscan", "agglomerative"])
def test_rows_outside_the_fit_get_the_nearest_cluster_and_never_change_it(tmp_path, method):
    x, truth = blobs()
    fit = np.arange(len(x)) % 2 == 0  # the "train split"
    r = clusters.run(job(tmp_path, x, fit=fit, method=method, k=3))
    assert r["fit_rows"] == int(fit.sum())
    found = np.array(pq.read_table(tmp_path / "out.parquet").column("cluster").to_pylist())
    alone = tmp_path / "alone"
    alone.mkdir()
    clusters.run(job(alone, x[fit], method=method, k=3))
    assert pq.read_table(alone / "out.parquet").column("cluster").to_pylist() == found[fit].tolist(), \
        "the fitted rows' clusters do not depend on the other rows"
    rest = ~fit & (found != "noise")
    assert ari(truth[rest], found[rest]) >= 0.9


def test_bad_manifests_and_data_are_clear_errors(tmp_path):
    x, _ = blobs()
    with pytest.raises(clusters.JobError, match="unsupported method"):
        clusters.run(job(tmp_path, x, method="kmeans"))
    with pytest.raises(clusters.JobError, match="'k' must be 2 to 12"):
        clusters.run(job(tmp_path, x, method="agglomerative", k=40))
    with pytest.raises(clusters.JobError, match="at least 10 rows"):
        clusters.run(job(tmp_path, x[:5], method="hdbscan"))
    bad = x.copy()
    bad[0, 0] = np.nan
    with pytest.raises(clusters.JobError, match="finite"):
        clusters.run(job(tmp_path, bad, method="hdbscan"))


def test_run_file_writes_the_result_next_to_the_manifest(tmp_path):
    x, _ = blobs()
    path = tmp_path / "manifest.json"
    path.write_text(json.dumps(job(tmp_path, x, method="agglomerative", k=3)), encoding="utf-8")
    assert clusters.run_file(str(path)) == 0
    result = json.loads((tmp_path / "manifest.json.result.json").read_text(encoding="utf-8"))
    assert result["status"] == "ok" and len(result["clusters"]) == 3
    path.write_text(json.dumps(job(tmp_path, x, method="nope")), encoding="utf-8")
    assert clusters.run_file(str(path)) != 0
    assert json.loads((tmp_path / "manifest.json.result.json").read_text(encoding="utf-8"))["status"] == "error"


def blobs_with_noise(seed=3):
    """Three blobs and 5 % uniform noise over a box well beyond them (v1.4 S3)."""
    x, truth = blobs(sizes=(400, 300, 200), spread=0.4, seed=seed)
    rng = np.random.default_rng(seed + 1)
    noise = rng.uniform(-12, 18, size=(45, 2))
    noise = noise[np.min(np.linalg.norm(noise[:, None, :] - np.array([[0, 0], [6, 0], [0, 6]])[None], axis=2), axis=1) > 3]
    return np.vstack([x, noise]), np.concatenate([truth, np.full(len(noise), -1)])


def test_dbscan_finds_blobs_and_noise_with_the_knee_eps(tmp_path):
    x, truth = blobs_with_noise()
    r = clusters.run(job(tmp_path, x, method="dbscan"))
    assert r["status"] == "ok"
    assert r["min_samples"] == 4  # 2 x the number of columns
    assert r["eps"] > 0
    assert [c["cluster"] for c in r["clusters"]] == ["1", "2", "3"]
    out = pq.read_table(tmp_path / "out.parquet").to_pydict()
    found = np.array(out["cluster"])
    blob = truth >= 0
    assert ari(truth[blob], found[blob]) >= 0.9
    assert (found[~blob] == "noise").mean() >= 0.8, "the planted noise is found"
    assert (found[blob] == "noise").mean() <= 0.05
    assert "cluster_distance" in out and "cluster_prob" not in out


def test_dbscan_takes_eps_and_min_samples_and_assigns_rows_outside_the_fit(tmp_path):
    x, truth = blobs_with_noise()
    fit = np.arange(len(x)) % 2 == 0
    r = clusters.run(job(tmp_path, x, fit=fit, method="dbscan", eps=0.6, min_samples=5))
    assert r["eps"] == 0.6 and r["min_samples"] == 5
    found = np.array(pq.read_table(tmp_path / "out.parquet").column("cluster").to_pylist())
    alone = tmp_path / "alone"
    alone.mkdir()
    clusters.run(job(alone, x[fit], method="dbscan", eps=0.6, min_samples=5))
    assert pq.read_table(alone / "out.parquet").column("cluster").to_pylist() == found[fit].tolist()
    rest = ~fit & (truth >= 0)
    assert ari(truth[rest], found[rest]) >= 0.9
    assert (found[~fit & (truth < 0)] == "noise").mean() >= 0.8, "far rows outside the fit stay noise"


def test_knee_eps_sits_between_the_blob_spacing_and_the_noise():
    x, _ = blobs_with_noise()
    eps = clusters.knee_eps(x, 3)
    assert 0.1 < eps < 2.0


def test_dbscan_bad_values_are_clear_errors(tmp_path):
    x, _ = blobs()
    with pytest.raises(clusters.JobError, match="'eps'"):
        clusters.run(job(tmp_path, x, method="dbscan", eps=-1.0))
    with pytest.raises(clusters.JobError, match="'min_samples'"):
        clusters.run(job(tmp_path, x, method="dbscan", min_samples=-2))
