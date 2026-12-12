"""Job protocol for the out-of-process ML worker (Phase 0 proof).

A job is a small JSON manifest (parameters only; schemas/worker_manifest.schema.json).
Tabular data is passed as an Arrow IPC or Parquet file path, never inline. The
worker always writes a result conforming to schemas/worker_result.schema.json via
temporary file + fsync + atomic rename, so a reader never sees a partial result.

Cancellation (two distinct mechanisms, see docs/WORKER_ARCHITECTURE.md):
  * graceful - the native side creates the file named by `cancel_file`; the worker
    polls it at stage boundaries (and inside interruptible waits) and finishes with
    status "error", kind "cancelled", exit code 6;
  * forced   - after a grace period the native side terminates the Windows Job
    Object (this process and all children). No result is published in that case.

Exit codes: 0 ok, 2 invalid manifest/input, 3 data error, 4 training error,
5 internal error (incl. out_of_memory), 6 cancelled.
"""
from __future__ import annotations

import json
import os
import sys
import time
import traceback
from pathlib import Path

SCHEMA_VERSION = 1
MANIFEST_VERSION = 1
EXIT_OK, EXIT_BAD_INPUT, EXIT_DATA, EXIT_TRAIN, EXIT_INTERNAL, EXIT_CANCELLED = 0, 2, 3, 4, 5, 6
CLASSIFIERS = {"logistic", "random_forest", "xgboost", "lightgbm"}
REGRESSORS = {"ridge", "random_forest", "xgboost", "lightgbm"}
DATA_SUFFIXES = {".arrow": "arrow", ".ipc": "arrow", ".feather": "arrow", ".parquet": "parquet", ".pq": "parquet"}
MANIFEST_KEYS = {
    "manifest_version": int, "job_id": str, "data_path": str, "data_format": str, "task": str, "target": str,
    "features": list, "time_column": str, "model": str, "validation_fraction": (int, float), "seed": int,
    "result_path": str, "cancel_file": str,
}


class JobError(Exception):
    def __init__(self, code: int, kind: str, message: str):
        super().__init__(message)
        self.code, self.kind = code, kind


class Cancellation:
    """Polls the cancel-request file. Test hooks (EDA_WORKER_ENABLE_TEST_HOOKS=1 and
    EDA_WORKER_TEST_DELAYS='load:2,fit:2,write:2') insert delays to exercise cancellation per stage."""

    def __init__(self, cancel_file: str | None):
        self.path = Path(cancel_file) if cancel_file else None
        self.delays: dict[str, float] = {}
        if os.environ.get("EDA_WORKER_ENABLE_TEST_HOOKS") == "1":
            for part in filter(None, os.environ.get("EDA_WORKER_TEST_DELAYS", "").split(",")):
                stage, _, secs = part.partition(":")
                self.delays[stage.strip()] = float(secs)

    def requested(self) -> bool:
        return bool(self.path and self.path.exists())

    def checkpoint(self, stage: str) -> None:
        if self.requested():
            raise JobError(EXIT_CANCELLED, "cancelled", f"cancellation requested (observed at stage '{stage}')")

    def stage_delay(self, stage: str, interruptible: bool = True) -> None:
        """Test hook. interruptible=False simulates a native call (e.g. a model fit) that cannot poll."""
        end = time.monotonic() + self.delays.get(stage, 0.0)
        while time.monotonic() < end:
            if interruptible:
                self.checkpoint(stage)
            time.sleep(0.05)


def _versions(names: list[str]) -> dict:
    return {n: getattr(sys.modules[n], "__version__", "?") for n in names if n in sys.modules}


def validate_manifest(m) -> None:
    """Structural validation (schemas/worker_manifest.schema.json) before any work is done."""
    if not isinstance(m, dict):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "manifest must be a JSON object")
    unknown = sorted(set(m) - set(MANIFEST_KEYS))
    if unknown:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unknown manifest keys {unknown}")
    for key, typ in MANIFEST_KEYS.items():
        if key in m and m[key] is not None and (not isinstance(m[key], typ) or isinstance(m[key], bool)):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"'{key}' has the wrong type")
    if m.get("manifest_version", MANIFEST_VERSION) != MANIFEST_VERSION:
        raise JobError(EXIT_BAD_INPUT, "unsupported_version", f"manifest_version {m.get('manifest_version')} is not supported")
    for key in ("data_path", "task", "target", "model"):
        if not m.get(key):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"missing required key '{key}'")
    if any(not isinstance(f, str) or not f for f in m.get("features") or []):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "features must be non-empty strings")
    if m["task"] not in ("classification", "regression"):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unsupported task '{m['task']}'")
    allowed = CLASSIFIERS if m["task"] == "classification" else REGRESSORS
    if m["model"] not in allowed:  # allowlist: nothing outside it can ever be instantiated
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest",
                       f"model '{m['model']}' is not allowed for {m['task']} (allowed: {sorted(allowed)})")
    vf = m.get("validation_fraction", 0.2)
    if not 0.05 <= vf <= 0.5:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "validation_fraction must be within [0.05, 0.5]")


def _check_input_path(m: dict) -> tuple[Path, str]:
    raw = m["data_path"]
    p = Path(raw)
    if not p.is_absolute():
        raise JobError(EXIT_BAD_INPUT, "invalid_input_path", f"data_path must be absolute: {raw}")
    fmt = m.get("data_format") or DATA_SUFFIXES.get(p.suffix.lower())
    if fmt not in ("arrow", "parquet"):
        raise JobError(EXIT_BAD_INPUT, "invalid_input_path", f"unsupported data file type '{p.suffix}' (allowed {sorted(DATA_SUFFIXES)})")
    if not p.exists():
        raise JobError(EXIT_DATA, "missing_data", f"data file not found: {p}")
    if not p.is_file():
        raise JobError(EXIT_BAD_INPUT, "invalid_input_path", f"data_path is not a regular file: {p}")
    try:
        with open(p, "rb") as f:
            f.read(1)
    except OSError as exc:
        raise JobError(EXIT_DATA, "unreadable_data", f"data file not readable: {exc}") from exc
    return p, fmt


def _load_table(path: Path, fmt: str):
    import pyarrow as pa
    import pyarrow.ipc as ipc
    import pyarrow.parquet as pq

    try:
        if fmt == "parquet":
            return pq.read_table(path)
        with pa.memory_map(str(path), "r") as src:  # zero-copy read of the native IPC file
            return ipc.open_file(src).read_all()
    except MemoryError:
        raise
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_DATA, "unreadable_data", f"cannot read {fmt} file {path}: {exc}") from exc


def _make_model(m: dict):
    """Every learned preprocessing step lives INSIDE the estimator pipeline, so it is fitted on train rows only."""
    from sklearn.pipeline import make_pipeline
    from sklearn.preprocessing import StandardScaler

    seed, cls, name = int(m.get("seed", 42)), m["task"] == "classification", m["model"]
    if name == "logistic":
        from sklearn.linear_model import LogisticRegression

        return make_pipeline(StandardScaler(), LogisticRegression(max_iter=1000)), ["StandardScaler"]
    if name == "ridge":
        from sklearn.linear_model import Ridge

        return make_pipeline(StandardScaler(), Ridge()), ["StandardScaler"]
    if name == "random_forest":
        from sklearn.ensemble import RandomForestClassifier, RandomForestRegressor

        return (RandomForestClassifier if cls else RandomForestRegressor)(n_estimators=50, n_jobs=1, random_state=seed), []
    if name == "xgboost":
        import xgboost as xgb

        return (xgb.XGBClassifier if cls else xgb.XGBRegressor)(n_estimators=50, max_depth=4, n_jobs=1, random_state=seed), []
    import lightgbm as lgb

    return (lgb.LGBMClassifier if cls else lgb.LGBMRegressor)(n_estimators=50, n_jobs=1, random_state=seed, verbose=-1), []


def _metrics(task: str, y_true, y_pred) -> dict:
    import numpy as np
    from sklearn import metrics

    if task == "classification":
        return {"accuracy": float(metrics.accuracy_score(y_true, y_pred)),
                "balanced_accuracy": float(metrics.balanced_accuracy_score(y_true, y_pred)),
                "f1_macro": float(metrics.f1_score(y_true, y_pred, average="macro", zero_division=0))}
    return {"mae": float(metrics.mean_absolute_error(y_true, y_pred)),
            "rmse": float(np.sqrt(metrics.mean_squared_error(y_true, y_pred))),
            "r2": float(metrics.r2_score(y_true, y_pred))}


def chronological_cut(sorted_times, n_val: int) -> int:
    """Index of the first validation row in time-sorted data. The cut is moved earlier so
    that all rows sharing a timestamp (e.g. many turbines at one SCADA interval) fall on
    the same side: identical timestamps never straddle the train/validation boundary."""
    cut = len(sorted_times) - n_val
    while 0 < cut < len(sorted_times) and sorted_times[cut - 1] == sorted_times[cut]:
        cut -= 1
    if cut <= 0:
        raise JobError(EXIT_DATA, "invalid_split", "all rows share one timestamp; a chronological split is impossible")
    return cut


def run_job(m: dict, cancel: Cancellation) -> dict:
    import numpy as np
    import pyarrow as pa

    t0 = time.perf_counter()
    path, fmt = _check_input_path(m)
    cancel.checkpoint("load")
    cancel.stage_delay("load")
    table = _load_table(path, fmt)
    load_ms = (time.perf_counter() - t0) * 1000
    cancel.checkpoint("prepare")
    names = table.column_names
    target, time_col = m["target"], m.get("time_column")
    for col in [target] + ([time_col] if time_col else []) + list(m.get("features") or []):
        if col not in names:
            raise JobError(EXIT_DATA, "unknown_column", f"column '{col}' not in data (have {names})")

    def numeric(c: str) -> bool:
        t = table.schema.field(c).type
        return pa.types.is_floating(t) or pa.types.is_integer(t)

    features = list(m.get("features") or [c for c in names if c not in (target, time_col) and numeric(c)])
    if not features:
        raise JobError(EXIT_DATA, "no_features", "no numeric feature columns")
    if target in features:
        raise JobError(EXIT_DATA, "leakage", f"target '{target}' is listed as a feature")
    if time_col and time_col in features:
        raise JobError(EXIT_DATA, "leakage", f"time column '{time_col}' is listed as a feature")
    for c in features:
        if not numeric(c):
            raise JobError(EXIT_DATA, "no_features", f"feature '{c}' is not numeric ({table.schema.field(c).type})")
    for c in features + [target] + ([time_col] if time_col else []):
        if table.column(c).null_count:
            raise JobError(EXIT_DATA, "missing_values", f"column '{c}' contains NULLs; impute upstream (Phase 3)")

    n = table.num_rows
    n_val = max(1, int(round(n * float(m.get("validation_fraction", 0.2)))))
    if time_col:
        # Sort by time ourselves (stable): the on-disk row order is irrelevant.
        times = table.column(time_col).to_numpy(zero_copy_only=False)
        order = np.argsort(times, kind="stable")
        cut = chronological_cut(times[order], n_val)
    else:
        order = np.random.default_rng(int(m.get("seed", 42))).permutation(n)
        cut = n - n_val
    X = np.column_stack([table.column(c).to_numpy(zero_copy_only=False).astype(float) for c in features])[order]
    y = table.column(target).to_numpy(zero_copy_only=False)[order]
    if np.isnan(X).any():
        raise JobError(EXIT_DATA, "missing_values", "features contain NaN")
    if m["task"] == "classification" and np.issubdtype(y.dtype, np.floating) and len(np.unique(y)) > 20:
        raise JobError(EXIT_DATA, "invalid_target", "classification target looks continuous (>20 distinct float values)")
    identical = [c for i, c in enumerate(features) if np.array_equal(X[:, i], y.astype(float))]
    if identical:
        raise JobError(EXIT_DATA, "leakage", f"feature(s) {identical} are identical to the target")

    Xtr, Xva, ytr, yva = X[:cut], X[cut:], y[:cut], y[cut:]
    leakage = {"target_in_features": False, "time_column_in_features": False, "features_identical_to_target": []}
    if time_col:
        st = times[order]
        leakage.update({"max_train_time": str(st[:cut].max()), "min_validation_time": str(st[cut:].min()),
                        "train_strictly_before_validation": bool(st[:cut].max() < st[cut:].min()),
                        "shared_timestamps_across_boundary": 0})

    cancel.checkpoint("fit")
    model, preprocessing = _make_model(m)
    t1 = time.perf_counter()
    cancel.stage_delay("fit", interruptible=False)  # a native fit cannot poll: only forced termination stops it
    try:
        model.fit(Xtr, ytr)
    except MemoryError:
        raise
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_TRAIN, "training_failed", f"{type(exc).__name__}: {exc}") from exc
    fit_ms = (time.perf_counter() - t1) * 1000
    cancel.checkpoint("predict")
    t2 = time.perf_counter()
    p_tr, p_va = model.predict(Xtr), model.predict(Xva)
    predict_ms = (time.perf_counter() - t2) * 1000

    task = m["task"]
    if task == "classification":
        majority = np.bincount(ytr.astype(int)).argmax()
        base = {"name": "majority_class", "validation": _metrics(task, yva, np.full(yva.shape, majority))}
    else:
        base = {"name": "train_mean", "validation": _metrics(task, yva, np.full(yva.shape, float(ytr.mean())))}
    return {
        "status": "ok",
        "model": {"name": m["model"], "task": task, "preprocessing": preprocessing, "preprocessing_fit_on": "train",
                  "seed": int(m.get("seed", 42))},
        "data": {"format": fmt, "rows": n, "columns": len(names), "features": features, "n_features": len(features),
                 "target": target},
        "split": {"kind": "chronological" if time_col else "shuffled", "train_rows": int(len(ytr)),
                  "validation_rows": int(len(yva))},
        "metrics": {"train": _metrics(task, ytr, p_tr), "validation": _metrics(task, yva, p_va)},
        "baseline": base,
        "leakage_checks": leakage,
        "timings_ms": {"load": round(load_ms, 1), "fit": round(fit_ms, 1), "predict": round(predict_ms, 1),
                       "total": round((time.perf_counter() - t0) * 1000, 1)},
    }


def _write_atomically(path: Path, payload: dict, cancel: Cancellation) -> None:
    """tmp file in the same directory -> flush + fsync -> os.replace (atomic on NTFS and POSIX).
    A forced termination at any point leaves either no result or a complete one, never a partial one."""
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + f".tmp-{os.getpid()}")
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(payload, f, indent=2)
        f.flush()
        os.fsync(f.fileno())
    cancel.stage_delay("write", interruptible=False)  # test hook: window between tmp write and publication
    os.replace(tmp, path)


def run_job_file(manifest_path: str) -> int:
    """Runs one job and ALWAYS writes a schema-conformant result (unless the result path is unwritable
    or the process is forcibly terminated, in which case nothing is published)."""
    from eda_worker import __version__

    mpath = Path(manifest_path)
    out_path = mpath.with_name(mpath.name + ".result.json")
    result: dict = {"schema_version": SCHEMA_VERSION, "job_id": None,
                    "worker": {"version": __version__, "python": sys.version.split()[0], "pid": os.getpid()}}
    code = EXIT_OK
    cancel = Cancellation(None)
    try:
        try:
            manifest = json.loads(mpath.read_text(encoding="utf-8"))
        except FileNotFoundError:
            raise JobError(EXIT_BAD_INPUT, "missing_manifest", f"manifest not found: {mpath}") from None
        except (json.JSONDecodeError, UnicodeDecodeError) as exc:
            raise JobError(EXIT_BAD_INPUT, "invalid_json", f"manifest is not valid JSON: {exc}") from None
        if isinstance(manifest, dict):
            result["job_id"] = manifest.get("job_id") if isinstance(manifest.get("job_id"), str) else None
            if isinstance(manifest.get("result_path"), str):
                out_path = Path(manifest["result_path"])
            cancel = Cancellation(manifest.get("cancel_file") if isinstance(manifest.get("cancel_file"), str) else None)
        if isinstance(manifest, dict) and manifest.get("kind") == "pipeline":  # pipeline card (AI week part 3)
            from eda_worker import pipeline

            pipeline.validate_manifest(manifest)
            result.update(pipeline.run_pipeline(manifest, cancel))
        elif isinstance(manifest, dict) and manifest.get("kind") == "compare":  # model comparison (roadmap 1.3b)
            from eda_worker import compare

            compare.validate_manifest(manifest)
            result.update(compare.run_compare(manifest, cancel))
        else:
            validate_manifest(manifest)
            result.update(run_job(manifest, cancel))
    except JobError as exc:
        code = exc.code
        result.update({"status": "error", "error": {"kind": exc.kind, "message": str(exc)}})
    except MemoryError:
        code = EXIT_INTERNAL
        result.update({"status": "error", "error": {"kind": "out_of_memory",
                                                     "message": "worker memory budget exhausted (Job Object limit or system)"}})
    except Exception as exc:  # noqa: BLE001 - last line of defence: structured error, never a bare crash
        code = EXIT_INTERNAL
        result.update({"status": "error", "error": {"kind": "internal", "message": f"{type(exc).__name__}: {exc}",
                                                     "traceback": traceback.format_exc(limit=5)}})
    result["exit_code"] = code
    result["versions"] = _versions(["numpy", "pyarrow", "sklearn", "xgboost", "lightgbm", "scipy"])
    _write_atomically(out_path, result, cancel)
    print(json.dumps({"status": result["status"], "result_path": str(out_path), "exit_code": code}))
    return code
