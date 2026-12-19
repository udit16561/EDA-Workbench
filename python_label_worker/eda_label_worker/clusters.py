"""Clusters of table rows with the AI pack (v1.2 U1): HDBSCAN, agglomerative (Ward) or DBSCAN (v1.4 S3), scikit-learn.

    python -I -X utf8 python_label_worker/cluster_job.py <manifest.json>

Manifest: manifest_version 1, job_id, data_path (Parquet: id int64, fit bool, x0..x<p-1> double, already
scaled by the app), output_path (Parquet), method ("hdbscan" or "agglomerative"), k (agglomerative: 2 to
12), min_cluster_size (HDBSCAN; 0 = 1% of the fitted rows, at least 5), eps (DBSCAN; 0 = the knee of the
k-distance curve), min_samples (DBSCAN; 0 = 2 x the number of columns), seed, threads, cancel_file.

Only rows with fit = true are fitted (the train split, or every row), at most MAX_FIT_HDBSCAN or
MAX_FIT_AGGLOMERATIVE of them (a sample with the seed). Every other row gets the cluster of the nearest
fitted row (HDBSCAN), of the nearest core point when it is within eps (DBSCAN; else noise) or of the
nearest cluster centre (agglomerative), so rows outside the fit never
change the clusters. Clusters are numbered by size, the largest "1" (zero-padded from 10 clusters); rows
HDBSCAN or DBSCAN leave out are "noise". Output Parquet: id, cluster (string), and cluster_prob (HDBSCAN: how
firmly the row belongs, 0 for noise) or cluster_distance (agglomerative: the distance to its centre;
DBSCAN: to the nearest core point; scaled units). Exit codes as in pipeline.py.
"""
from __future__ import annotations

import os
from pathlib import Path

from .pipeline import EXIT_BAD_INPUT, EXIT_DATA, EXIT_PIPELINE, JobError, _check_cancel, _write_atomically, MANIFEST_VERSION

MIN_ROWS = 10
MAX_FIT_HDBSCAN = 50_000
MAX_FIT_DBSCAN = 50_000
MAX_FIT_AGGLOMERATIVE = 10_000  # Ward needs the distances between all pairs of fitted rows
CHUNK = 65_536  # rows per step when assigning the rest
METHODS = ("hdbscan", "agglomerative", "dbscan")
KNEE_ROWS = 5_000  # rows of the k-distance curve
KEYS = {"manifest_version": int, "job_id": str, "data_path": str, "output_path": str, "method": str, "k": int,
        "min_cluster_size": int, "eps": (int, float), "min_samples": int, "seed": int, "threads": int, "cancel_file": str}


def validate(m) -> dict:
    if not isinstance(m, dict):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "manifest must be a JSON object")
    unknown = sorted(set(m) - set(KEYS))
    if unknown:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unknown manifest keys {unknown}")
    for k, t in KEYS.items():
        if k in m and (not isinstance(m[k], t) or isinstance(m[k], bool)):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"'{k}' has the wrong type")
    for k in ("data_path", "output_path", "method"):
        if not m.get(k):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"missing required key '{k}'")
    if m.get("manifest_version", MANIFEST_VERSION) != MANIFEST_VERSION:
        raise JobError(EXIT_BAD_INPUT, "unsupported_version", f"manifest_version {m['manifest_version']} is not supported")
    m = {"k": 3, "min_cluster_size": 0, "eps": 0.0, "min_samples": 0, "seed": 42, "threads": 4, **m}
    if m["method"] not in METHODS:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unsupported method '{m['method']}'")
    if m["method"] == "agglomerative" and not 2 <= m["k"] <= 12:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'k' must be 2 to 12")
    if m["min_cluster_size"] < 0:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'min_cluster_size' must be 0 (automatic) or more")
    if not (m["eps"] >= 0 and m["eps"] < float("inf")):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'eps' must be 0 (automatic) or a positive number")
    if m["min_samples"] < 0:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'min_samples' must be 0 (automatic) or more")
    return m


def knee_eps(x, k: int, seed: int = 42, rows: int = KNEE_ROWS) -> float:
    """The DBSCAN radius at the knee of the sorted k-distance curve (the distance of each row to its k-th
    nearest other row, on at most `rows` rows with the seed): the point farthest below the chord from the
    smallest to the largest distance. The app draws the same curve (analytics::kDistance)."""
    import numpy as np
    from sklearn.neighbors import NearestNeighbors

    rng = np.random.default_rng(seed)
    xs = x[np.sort(rng.choice(len(x), rows, replace=False))] if len(x) > rows else x
    k = max(1, min(k, len(xs) - 1))
    d = np.sort(NearestNeighbors(n_neighbors=k + 1).fit(xs).kneighbors(xs)[0][:, k])
    if d[-1] <= d[0]:
        return float(d[-1]) or 1e-9
    t = np.linspace(0, 1, len(d))
    y = (d - d[0]) / (d[-1] - d[0])
    return float(d[int(np.argmax(t - y))]) or 1e-9


def label(i: int, k: int) -> str:
    """Cluster i (0-based) of k as the app writes it: "1".."k", zero-padded to the width of k."""
    return str(i + 1).zfill(len(str(k)))


def find_clusters(x, fit, method: str, k: int, min_cluster_size: int, seed: int, eps: float = 0.0, min_samples: int = 0):
    """Raw labels (-1 = noise) and the second column (probability or distance) for every row."""
    import numpy as np
    from sklearn.neighbors import NearestNeighbors

    rng = np.random.default_rng(seed)
    pool = np.flatnonzero(fit)
    cap = {"hdbscan": MAX_FIT_HDBSCAN, "dbscan": MAX_FIT_DBSCAN}.get(method, MAX_FIT_AGGLOMERATIVE)
    sample = np.sort(rng.choice(pool, cap, replace=False)) if len(pool) > cap else pool
    xs = x[sample]
    labels = np.full(len(x), -1, dtype=np.int64)
    second = np.zeros(len(x))
    rest = np.setdiff1d(np.arange(len(x)), sample, assume_unique=True)
    if method == "hdbscan":
        from sklearn.cluster import HDBSCAN

        size = min_cluster_size or max(5, round(0.01 * len(sample)))
        model = HDBSCAN(min_cluster_size=size, copy=True).fit(xs)
        labels[sample] = model.labels_
        second[sample] = model.probabilities_
        if len(rest):  # the cluster of the nearest fitted row
            nn = NearestNeighbors(n_neighbors=1).fit(xs).kneighbors(x[rest], return_distance=False)[:, 0]
            labels[rest] = model.labels_[nn]
            second[rest] = model.probabilities_[nn]
    elif method == "dbscan":
        from sklearn.cluster import DBSCAN

        samples = min_samples or 2 * x.shape[1]
        eps = eps or knee_eps(xs, samples - 1, seed)
        model = DBSCAN(eps=eps, min_samples=samples).fit(xs)
        labels[sample] = model.labels_
        core = model.core_sample_indices_
        if len(core):  # the distance to the nearest core point; the rest join its cluster within eps
            tree = NearestNeighbors(n_neighbors=1).fit(xs[core])
            dist, nn = tree.kneighbors(x)
            second[:] = dist[:, 0]
            if len(rest):
                near = dist[rest, 0] <= eps
                labels[rest] = np.where(near, model.labels_[core[nn[rest, 0]]], -1)
        else:
            second[:] = np.nan
    else:
        from sklearn.cluster import AgglomerativeClustering

        fitted = AgglomerativeClustering(n_clusters=min(k, len(sample)), linkage="ward").fit(xs).labels_
        centres = np.vstack([xs[fitted == c].mean(axis=0) for c in range(fitted.max() + 1)])
        labels[sample] = fitted
        for start in range(0, len(rest), CHUNK):  # the nearest centre, a chunk of rows at a time
            part = rest[start:start + CHUNK]
            labels[part] = ((x[part][:, None, :] - centres[None, :, :]) ** 2).sum(axis=2).argmin(axis=1)
        for start in range(0, len(x), CHUNK):
            part = slice(start, start + CHUNK)
            second[part] = np.sqrt(((x[part] - centres[labels[part]]) ** 2).sum(axis=1))
    used = {"eps": float(eps), "min_samples": int(samples)} if method == "dbscan" else {}
    return labels, second, len(sample), used


def run(m) -> dict:
    import numpy as np
    import pyarrow as pa
    import pyarrow.parquet as pq

    m = validate(m)
    os.environ.setdefault("OMP_NUM_THREADS", str(max(1, m["threads"])))
    _check_cancel(m)
    try:
        table = pq.read_table(m["data_path"])
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_DATA, "unreadable_data", f"cannot read {m['data_path']}: {exc}") from None
    names = [c for c in table.column_names if c.startswith("x")]
    if "id" not in table.column_names or "fit" not in table.column_names or not names:
        raise JobError(EXIT_DATA, "bad_columns", "the data needs id, fit and x0.. columns")
    ids = table.column("id").to_numpy()
    fit = np.asarray(table.column("fit").to_pylist(), dtype=bool)
    x = np.column_stack([table.column(c).to_numpy().astype(np.float64) for c in names])
    if not np.isfinite(x).all():
        raise JobError(EXIT_DATA, "bad_values", "the columns must be finite numbers (rows with missing values are left out by the app)")
    if fit.sum() < MIN_ROWS:
        raise JobError(EXIT_DATA, "too_few_rows", f"at least {MIN_ROWS} rows are needed to find clusters, {int(fit.sum())} given")
    try:
        raw, second, fitted, used = find_clusters(x, fit, m["method"], m["k"], m["min_cluster_size"], m["seed"], float(m["eps"]),
                                            m["min_samples"])
    except JobError:
        raise
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_PIPELINE, "clustering_failed", f"{type(exc).__name__}: {exc}") from None
    _check_cancel(m)

    found = [c for c in np.unique(raw) if c >= 0]
    by_size = sorted(found, key=lambda c: (-int((raw == c).sum()), int(c)))
    k = len(by_size)
    names_of = {int(c): label(i, k) for i, c in enumerate(by_size)}
    clusters = [names_of.get(int(c), "noise") for c in raw]
    column = "cluster_prob" if m["method"] == "hdbscan" else "cluster_distance"
    out = pa.table({"id": pa.array(ids, pa.int64()), "cluster": pa.array(clusters, pa.string()),
                    column: pa.array(second, pa.float64())})
    tmp = m["output_path"] + ".tmp"
    pq.write_table(out, tmp)
    os.replace(tmp, m["output_path"])
    return {"status": "ok", "job_id": m.get("job_id"), "method": m["method"], "rows": int(len(ids)), "fit_rows": int(fit.sum()),
            "fitted_rows": int(fitted), "noise_rows": int((raw < 0).sum()),
            "clusters": [{"cluster": names_of[int(c)], "rows": int((raw == c).sum())} for c in by_size],
            "output_path": m["output_path"], **used}


def run_file(manifest_path: str) -> int:
    import json

    mpath = Path(manifest_path)
    out = mpath.with_name(mpath.name + ".result.json")
    try:
        try:
            manifest = json.loads(mpath.read_text(encoding="utf-8"))
        except FileNotFoundError:
            raise JobError(EXIT_BAD_INPUT, "missing_manifest", f"manifest not found: {mpath}") from None
        except json.JSONDecodeError as exc:
            raise JobError(EXIT_BAD_INPUT, "invalid_json", f"manifest is not valid JSON: {exc}") from None
        result, code = run(manifest), 0
    except JobError as exc:
        if exc.code == 5:
            return exc.code
        result, code = {"status": "error", "error": {"kind": exc.kind, "message": str(exc)}}, exc.code
    _write_atomically(out, result)
    return code
