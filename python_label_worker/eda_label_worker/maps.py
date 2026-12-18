"""2-D maps of table rows with the AI pack (v1.2 U3): UMAP (umap-learn) or t-SNE (scikit-learn).

    python -I -X utf8 python_label_worker/map_job.py <manifest.json>

Manifest: manifest_version 1, job_id, data_path (Parquet: id int64, fit bool, x0..x<p-1> double, already
scaled by the app), output_path (Parquet), method ("umap" or "tsne"), neighbors (UMAP, 2 to 200, default
15), perplexity (t-SNE, 2 to 100, default 30), seed, threads, cancel_file.

The map is fitted on the rows with fit = true (the train split, or every row), at most MAX_FIT of them (a
sample with the seed), so rows outside the fit never change it. UMAP places every other row with its
transform; t-SNE cannot place new rows, so only the fitted rows get a place (QUESTIONS #95). Output
Parquet: id, map_x, map_y (double, NaN where a row has no place). Exit codes as in pipeline.py.
"""
from __future__ import annotations

import os
from pathlib import Path

from .pipeline import EXIT_BAD_INPUT, EXIT_DATA, EXIT_PIPELINE, JobError, _check_cancel, _write_atomically, MANIFEST_VERSION

MIN_ROWS = 10
MAX_FIT = 50_000
CHUNK = 65_536
METHODS = ("umap", "tsne")
KEYS = {"manifest_version": int, "job_id": str, "data_path": str, "output_path": str, "method": str, "neighbors": int,
        "perplexity": float, "seed": int, "threads": int, "cancel_file": str}


def validate(m) -> dict:
    if not isinstance(m, dict):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "manifest must be a JSON object")
    unknown = sorted(set(m) - set(KEYS))
    if unknown:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unknown manifest keys {unknown}")
    if isinstance(m.get("perplexity"), int) and not isinstance(m.get("perplexity"), bool):
        m = {**m, "perplexity": float(m["perplexity"])}
    for k, t in KEYS.items():
        if k in m and (not isinstance(m[k], t) or isinstance(m[k], bool)):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"'{k}' has the wrong type")
    for k in ("data_path", "output_path", "method"):
        if not m.get(k):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"missing required key '{k}'")
    if m.get("manifest_version", MANIFEST_VERSION) != MANIFEST_VERSION:
        raise JobError(EXIT_BAD_INPUT, "unsupported_version", f"manifest_version {m['manifest_version']} is not supported")
    m = {"neighbors": 15, "perplexity": 30.0, "seed": 42, "threads": 4, **m}
    if m["method"] not in METHODS:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unsupported method '{m['method']}'")
    if not 2 <= m["neighbors"] <= 200:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'neighbors' must be 2 to 200")
    if not 2 <= m["perplexity"] <= 100:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'perplexity' must be 2 to 100")
    return m


def place_rows(x, fit, method: str, neighbors: int, perplexity: float, seed: int, threads: int, cancel=lambda: None):
    """map_x, map_y for every row (NaN without a place) and how many rows the map was fitted on."""
    import numpy as np

    rng = np.random.default_rng(seed)
    pool = np.flatnonzero(fit)
    sample = np.sort(rng.choice(pool, MAX_FIT, replace=False)) if len(pool) > MAX_FIT else pool
    out = np.full((len(x), 2), np.nan)
    if method == "umap":
        import umap  # noqa: PLC0415 (slow import: numba)

        model = umap.UMAP(n_components=2, n_neighbors=min(neighbors, len(sample) - 1), random_state=seed, n_jobs=1)
        out[sample] = model.fit_transform(x[sample])
        rest = np.setdiff1d(np.arange(len(x)), sample, assume_unique=True)
        for start in range(0, len(rest), CHUNK):
            cancel()
            part = rest[start:start + CHUNK]
            out[part] = model.transform(x[part])
    else:
        from sklearn.manifold import TSNE

        model = TSNE(n_components=2, perplexity=min(perplexity, (len(sample) - 1) / 3.0), init="pca", random_state=seed,
                     n_jobs=max(1, threads))
        out[sample] = model.fit_transform(x[sample])
    return out, len(sample)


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
    if "id" not in table.column_names or "fit" not in table.column_names or len(names) < 2:
        raise JobError(EXIT_DATA, "bad_columns", "the data needs id, fit and at least two x columns")
    ids = table.column("id").to_numpy()
    fit = np.asarray(table.column("fit").to_pylist(), dtype=bool)
    x = np.column_stack([table.column(c).to_numpy().astype(np.float64) for c in names])
    if not np.isfinite(x).all():
        raise JobError(EXIT_DATA, "bad_values", "the columns must be finite numbers (rows with missing values are left out by the app)")
    if fit.sum() < MIN_ROWS:
        raise JobError(EXIT_DATA, "too_few_rows", f"at least {MIN_ROWS} rows are needed for a map, {int(fit.sum())} given")
    try:
        xy, fitted = place_rows(x, fit, m["method"], m["neighbors"], m["perplexity"], m["seed"], m["threads"], lambda: _check_cancel(m))
    except JobError:
        raise
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_PIPELINE, "map_failed", f"{type(exc).__name__}: {exc}") from None
    _check_cancel(m)
    out = pa.table({"id": pa.array(ids, pa.int64()), "map_x": pa.array(xy[:, 0], pa.float64()), "map_y": pa.array(xy[:, 1], pa.float64())})
    tmp = m["output_path"] + ".tmp"
    pq.write_table(out, tmp)
    os.replace(tmp, m["output_path"])
    return {"status": "ok", "job_id": m.get("job_id"), "method": m["method"], "rows": int(len(ids)), "fit_rows": int(fit.sum()),
            "fitted_rows": int(fitted), "placed_rows": int(np.isfinite(xy[:, 0]).sum()), "output_path": m["output_path"]}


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
