"""2-D maps (v1.2 U3): neighbours stay neighbours (trustworthiness >= 0.9), blobs stay apart, rows outside the
fit never change it, and bad manifests are clear errors."""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np
import pyarrow as pa
import pyarrow.parquet as pq
import pytest

from eda_label_worker import maps


def blobs(n=1500, seed=5):
    """Three blobs in 6 dimensions, 6 sd apart."""
    rng = np.random.default_rng(seed)
    label = np.arange(n) % 3
    centres = rng.standard_normal((3, 6)) * 6
    return centres[label] + rng.standard_normal((n, 6)), label


def job(tmp_path: Path, x, fit=None, **extra) -> dict:
    fit = np.ones(len(x), dtype=bool) if fit is None else fit
    cols = {"id": pa.array(range(len(x)), pa.int64()), "fit": pa.array(fit.tolist(), pa.bool_())}
    for j in range(x.shape[1]):
        cols[f"x{j}"] = pa.array(x[:, j], pa.float64())
    pq.write_table(pa.table(cols), tmp_path / "in.parquet")
    return {"manifest_version": 1, "job_id": "m1", "data_path": str(tmp_path / "in.parquet"),
            "output_path": str(tmp_path / "out.parquet"), "threads": 2, **extra}


def read_xy(path: Path):
    t = pq.read_table(path).to_pydict()
    return np.column_stack([t["map_x"], t["map_y"]]), t["id"]


@pytest.mark.parametrize("method", ["umap", "tsne"])
def test_the_map_keeps_neighbours_and_blobs_apart(tmp_path, method):
    from sklearn.manifold import trustworthiness

    x, label = blobs()
    r = maps.run(job(tmp_path, x, method=method))
    assert r["status"] == "ok" and r["placed_rows"] == len(x)
    xy, ids = read_xy(tmp_path / "out.parquet")
    assert ids == list(range(len(x)))
    assert trustworthiness(x, xy, n_neighbors=10) >= 0.9
    centres = np.array([xy[label == k].mean(axis=0) for k in range(3)])
    spread = max(np.linalg.norm(xy[label == k] - centres[k], axis=1).mean() for k in range(3))
    gaps = [np.linalg.norm(centres[a] - centres[b]) for a in range(3) for b in range(a + 1, 3)]
    assert min(gaps) > 2 * spread, (gaps, spread)


def test_umap_places_rows_outside_the_fit_without_changing_it(tmp_path):
    x, label = blobs(900)
    fit = np.arange(len(x)) % 4 != 0
    r = maps.run(job(tmp_path, x, fit=fit, method="umap"))
    assert r["fit_rows"] == int(fit.sum()) and r["placed_rows"] == len(x)
    xy, _ = read_xy(tmp_path / "out.parquet")
    alone = tmp_path / "alone"
    alone.mkdir()
    maps.run(job(alone, x[fit], method="umap"))
    again, _ = read_xy(alone / "out.parquet")
    assert np.allclose(xy[fit], again), "the fitted rows' places do not depend on the other rows"
    centres = np.array([xy[fit & (label == k)].mean(axis=0) for k in range(3)])
    nearest = np.argmin(((xy[~fit][:, None, :] - centres[None]) ** 2).sum(axis=2), axis=1)
    assert (nearest == label[~fit]).mean() >= 0.95, "new rows land on their own blob"


def test_tsne_places_only_the_fitted_rows(tmp_path):
    x, _ = blobs(600)
    fit = np.arange(len(x)) % 3 != 0
    r = maps.run(job(tmp_path, x, fit=fit, method="tsne"))
    assert r["placed_rows"] == int(fit.sum())
    xy, _ = read_xy(tmp_path / "out.parquet")
    assert np.isnan(xy[~fit]).all() and np.isfinite(xy[fit]).all()


def test_bad_manifests_and_data_are_clear_errors(tmp_path):
    x, _ = blobs(60)
    with pytest.raises(maps.JobError, match="unsupported method"):
        maps.run(job(tmp_path, x, method="pca"))
    with pytest.raises(maps.JobError, match="neighbors"):
        maps.run(job(tmp_path, x, method="umap", neighbors=1))
    with pytest.raises(maps.JobError, match="unknown manifest keys"):
        maps.run(job(tmp_path, x, method="umap", k=3))
    with pytest.raises(maps.JobError, match="at least 10 rows"):
        maps.run(job(tmp_path, x, fit=np.arange(len(x)) < 5, method="umap"))
    bad = x.copy()
    bad[0, 0] = np.nan
    with pytest.raises(maps.JobError, match="finite"):
        maps.run(job(tmp_path, bad, method="tsne"))
    m = tmp_path / "manifest.json"
    m.write_text(json.dumps(job(tmp_path, x, method="tsne", perplexity=1)), encoding="utf-8")
    assert maps.run_file(str(m)) != 0
    assert json.loads((tmp_path / "manifest.json.result.json").read_text(encoding="utf-8"))["status"] == "error"
