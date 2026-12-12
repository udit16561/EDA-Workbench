"""Worker job `pipeline` (AI week part 3): runs a pipeline card (src/analytics/Pipeline.h) with
eda_worker.pipeline_core. The manifest carries the card, the inputs (f0, f1, ... with their original names
and types) and the data path; the five confirmations of the model advisor are required, and the
validation in the card must fit the data (a `t` column means time order, a `g` column groups).
"""
from __future__ import annotations

from eda_worker import pipeline_core as core
from eda_worker.job import (EXIT_BAD_INPUT, EXIT_DATA, EXIT_TRAIN, MANIFEST_VERSION, Cancellation, JobError,
                            _check_input_path)

CONFIRMATIONS = ("target", "task", "time", "groups", "validation")
KEYS = {"manifest_version": int, "kind": str, "job_id": str, "data_path": str, "inputs": list, "confirmed": list,
        "card": dict, "result_path": str, "cancel_file": str}
TYPES = ("number", "category", "text", "time")
EXPECTED = {(False, False): "random", (True, False): "chronological", (False, True): "group", (True, True): "chronological_group"}


def validate_manifest(m: dict) -> None:
    def bad(message: str, kind: str = "invalid_manifest") -> JobError:
        return JobError(EXIT_BAD_INPUT, kind, message)

    if unknown := sorted(set(m) - set(KEYS)):
        raise bad(f"unknown manifest keys {unknown}")
    for key, typ in KEYS.items():
        if key in m and (not isinstance(m[key], typ) or isinstance(m[key], bool)):
            raise bad(f"'{key}' has the wrong type")
    if m.get("manifest_version", MANIFEST_VERSION) != MANIFEST_VERSION:
        raise bad(f"manifest_version {m.get('manifest_version')} is not supported", "unsupported_version")
    for key in ("job_id", "data_path", "inputs", "card"):
        if not m.get(key):
            raise bad(f"missing required key '{key}'")
    if missing := [c for c in CONFIRMATIONS if c not in m.get("confirmed", [])]:
        raise bad(f"not confirmed: {missing}", "not_confirmed")
    card = m["card"]
    for key in ("task", "steps", "candidates", "validation", "metrics"):
        if key not in card:
            raise bad(f"the card has no '{key}'")
    if card["task"] not in ("classification", "regression"):
        raise bad(f"unsupported task '{card['task']}'")
    names = []
    for i in m["inputs"]:
        if not isinstance(i, dict) or set(i) != {"column", "name", "type"} or i["type"] not in TYPES or not i["column"]:
            raise bad("every input needs a column, a name and a type (number, category, text or time)")
        names.append(i["column"])
    if reserved := sorted({"y", "t", "g"} & set(names)):
        raise JobError(EXIT_DATA, "leakage", f"the target, time or group column is listed as an input: {reserved}")


def run_pipeline(m: dict, cancel: Cancellation) -> dict:
    path, _ = _check_input_path(m)
    cancel.checkpoint("load")
    columns = core.load_parquet(str(path))
    for c in ["y", *(i["column"] for i in m["inputs"])]:
        if c not in columns:
            raise JobError(EXIT_DATA, "unknown_column", f"column '{c}' not in data")
    expected = EXPECTED["t" in columns, "g" in columns]
    if m["card"]["validation"]["kind"] != expected:
        raise JobError(EXIT_DATA, "invalid_split", f"the card's validation does not fit the data: it must be '{expected}'")
    try:
        out = core.run(columns, m["inputs"], m["card"], cancel.checkpoint)
    except core.PipelineError as exc:
        raise JobError(EXIT_DATA if exc.kind in ("too_few_rows", "invalid_split", "no_features") else EXIT_TRAIN, exc.kind, str(exc)) from exc
    return {"status": "ok", "pipeline": core.finite(out)}
