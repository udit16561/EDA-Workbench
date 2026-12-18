"""Unusual rows with the AI pack (v1.2 U2): Isolation Forest or Local Outlier Factor, scikit-learn.

    python -I -X utf8 python_label_worker/anomaly_job.py <manifest.json>

Manifest: manifest_version 1, job_id, data_path (Parquet: id int64, fit bool, x0..x<p-1> double, already
scaled by the app), output_path (Parquet), method ("isolation_forest" or "lof"), contamination (0.001 to
0.2), seed, threads, cancel_file.

The model is fitted on the rows with fit = true (the train split, or every row), at most MAX_FIT_FOREST or
MAX_FIT_LOF of them (a sample with the seed), so rows outside the fit never change it. Every row gets a
score, higher = more unusual (Isolation Forest: the negated score_samples; LOF: the local outlier factor).
The threshold is the (1 - contamination) quantile of the fitted rows' scores; a row above it is an
anomaly. Output Parquet: id, anomaly_score (double), is_anomaly (bool). Exit codes as in pipeline.py.
"""
from __future__ import annotations

import os
from pathlib import Path

from .pipeline import EXIT_BAD_INPUT, EXIT_DATA, EXIT_PIPELINE, JobError, _check_cancel, _write_atomically, MANIFEST_VERSION

MIN_ROWS = 20
MAX_FIT_FOREST = 100_000
MAX_FIT_LOF = 20_000  # every score needs the nearest neighbours among the fitted rows
TREE_ROWS = 2048  # rows per tree: scikit-learn's 256 left 1 in 7 rows 6-9 sd out unflagged at 1% (QUESTIONS #94)
CHUNK = 65_536
METHODS = ("isolation_forest", "lof")
KEYS = {"manifest_version": int, "job_id": str, "data_path": str, "output_path": str, "method": str, "contamination": float,
        "seed": int, "threads": int, "cancel_file": str}


def validate(m) -> dict:
    if not isinstance(m, dict):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "manifest must be a JSON object")
    unknown = sorted(set(m) - set(KEYS))
    if unknown:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unknown manifest keys {unknown}")
    if isinstance(m.get("contamination"), int) and not isinstance(m.get("contamination"), bool):
        m = {**m, "contamination": float(m["contamination"])}
    for k, t in KEYS.items():
        if k in m and (not isinstance(m[k], t) or isinstance(m[k], bool)):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"'{k}' has the wrong type")
    for k in ("data_path", "output_path", "method"):
        if not m.get(k):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"missing required key '{k}'")
    if m.get("manifest_version", MANIFEST_VERSION) != MANIFEST_VERSION:
        raise JobError(EXIT_BAD_INPUT, "unsupported_version", f"manifest_version {m['manifest_version']} is not supported")
    m = {"contamination": 0.01, "seed": 42, "threads": 4, **m}
    if m["method"] not in METHODS:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unsupported method '{m['method']}'")
    if not 0.001 <= m["contamination"] <= 0.2:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'contamination' must be 0.001 to 0.2")
    return m


def score_rows(x, fit, method: str, seed: int, threads: int):
    """Scores for every row (higher = more unusual) and how many rows the model was fitted on."""
    import numpy as np

    rng = np.random.default_rng(seed)
    pool = np.flatnonzero(fit)
    cap = MAX_FIT_FOREST if method == "isolation_forest" else MAX_FIT_LOF
    sample = np.sort(rng.choice(pool, cap, replace=False)) if len(pool) > cap else pool
    scores = np.zeros(len(x))
    if method == "isolation_forest":
        from sklearn.ensemble import IsolationForest

        model = IsolationForest(n_estimators=200, max_samples=min(TREE_ROWS, len(sample)), random_state=seed,
                                n_jobs=max(1, threads)).fit(x[sample])
        for start in range(0, len(x), CHUNK):
            scores[start:start + CHUNK] = -model.score_samples(x[start:start + CHUNK])
    else:
        from sklearn.neighbors import LocalOutlierFactor

        model = LocalOutlierFactor(n_neighbors=min(20, len(sample) - 1), novelty=True, n_jobs=max(1, threads)).fit(x[sample])
        rest = np.setdiff1d(np.arange(len(x)), sample, assume_unique=True)
        scores[sample] = -model.negative_outlier_factor_  # a fitted row is not its own neighbour
        for start in range(0, len(rest), CHUNK):
            part = rest[start:start + CHUNK]
            scores[part] = -model.score_samples(x[part])
    return scores, len(sample)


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
        raise JobError(EXIT_DATA, "too_few_rows", f"at least {MIN_ROWS} rows are needed to find unusual rows, {int(fit.sum())} given")
    try:
        scores, fitted = score_rows(x, fit, m["method"], m["seed"], m["threads"])
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_PIPELINE, "scoring_failed", f"{type(exc).__name__}: {exc}") from None
    _check_cancel(m)
    threshold = float(np.quantile(scores[fit], 1.0 - m["contamination"]))
    flag = scores > threshold
    out = pa.table({"id": pa.array(ids, pa.int64()), "anomaly_score": pa.array(scores, pa.float64()), "is_anomaly": pa.array(flag, pa.bool_())})
    tmp = m["output_path"] + ".tmp"
    pq.write_table(out, tmp)
    os.replace(tmp, m["output_path"])
    return {"status": "ok", "job_id": m.get("job_id"), "method": m["method"], "rows": int(len(ids)), "fit_rows": int(fit.sum()),
            "fitted_rows": int(fitted), "threshold": threshold, "flagged": int(flag.sum()),
            "flagged_fit_rows": int((flag & fit).sum()), "output_path": m["output_path"]}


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
