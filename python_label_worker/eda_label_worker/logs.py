"""Log templates (v1.2 U5): Drain3 template mining over log messages.

    python -I -X utf8 python_label_worker/log_job.py <manifest.json>

Manifest: manifest_version 1, job_id, data_path (Parquet: id int64, text string = the message), output_path,
cancel_file, similarity (Drain's sim_th, 0.1 to 0.9, default 0.4), depth (3 to 8, default 4), params
(parameter columns, 0 to 8, default 4).

Drain3 0.9.11's core (MIT) is vendored in _vendor/drain3 (drain3 is published only as an sdist, QUESTIONS #100).
Pass 1 adds every message to the Drain tree; the templates only become more general, so after it each
message's cluster has its final template. Pass 2 takes the parameters: a cluster's messages have as many
tokens as its template, and the tokens at its <*> places are the parameters, in order.
Output Parquet: id, template_id (int32; 1, 2, ... by rows, largest first), template, param_1 .. param_k
(the first k parameters as text). The result lists the 20 largest templates and the rare ones: at most
`rare_rows` rows (2, or 0.1 % of the messages if more), up to 20, fewest rows first (likely anomalies).
"""
from __future__ import annotations

import math
import os
import sys
from collections import Counter
from pathlib import Path

from .pipeline import EXIT_BAD_INPUT, EXIT_DATA, EXIT_PIPELINE, JobError, _check_cancel, _write_atomically, MANIFEST_VERSION

KEYS = {"manifest_version": int, "job_id": str, "data_path": str, "output_path": str, "cancel_file": str,
        "similarity": float, "depth": int, "params": int, "threads": int}
MAX_MESSAGES = 5_000_000
PARAM = "<*>"


def validate(m) -> dict:
    if not isinstance(m, dict):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "manifest must be a JSON object")
    unknown = sorted(set(m) - set(KEYS))
    if unknown:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unknown manifest keys {unknown}")
    if isinstance(m.get("similarity"), int) and not isinstance(m.get("similarity"), bool):
        m = {**m, "similarity": float(m["similarity"])}
    for k, t in KEYS.items():
        if k in m and (not isinstance(m[k], t) or isinstance(m[k], bool)):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"'{k}' has the wrong type")
    if m.get("manifest_version", MANIFEST_VERSION) != MANIFEST_VERSION:
        raise JobError(EXIT_BAD_INPUT, "unsupported_version", f"manifest_version {m['manifest_version']} is not supported")
    m = {"similarity": 0.4, "depth": 4, "params": 4, **m}
    for k in ("data_path", "output_path"):
        if not m.get(k):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"missing required key '{k}'")
    if not 0.1 <= m["similarity"] <= 0.9:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'similarity' must be 0.1 to 0.9")
    if not 3 <= m["depth"] <= 8:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'depth' must be 3 to 8")
    if not 0 <= m["params"] <= 8:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'params' must be 0 to 8")
    return m


def drain_class():
    vendor = str(Path(__file__).resolve().parent / "_vendor")
    if vendor not in sys.path:
        sys.path.insert(0, vendor)
    from drain3.drain import Drain  # noqa: E402 - the vendored copy

    return Drain


def mine(messages, similarity=0.4, depth=4, cancel=lambda: None):
    """Cluster ids per message and the final template tokens per cluster id."""
    drain = drain_class()(depth=depth, sim_th=similarity, max_children=100, param_str=PARAM)
    ids = []
    for k, text in enumerate(messages):
        if k % 10_000 == 0:
            cancel()
        cluster, _ = drain.add_log_message(text)
        ids.append(cluster.cluster_id)
    templates = {c.cluster_id: tuple(c.log_template_tokens) for c in drain.clusters}
    return ids, templates, drain.get_content_as_tokens


def parameters(tokens, template):
    if len(tokens) != len(template):  # cannot happen for Drain's own clusters; kept safe
        return []
    return [t for t, p in zip(tokens, template) if p == PARAM]


def run(m: dict) -> dict:
    import pyarrow as pa
    import pyarrow.parquet as pq

    m = validate(m)
    try:
        t = pq.read_table(m["data_path"], columns=["id", "text"])
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_DATA, "bad_input", f"cannot read id/text from {m['data_path']}: {exc}") from None
    rows = [(i, s) for i, s in zip(t.column("id").to_pylist(), t.column("text").to_pylist()) if i is not None and s and s.strip()]
    if not rows:
        raise JobError(EXIT_DATA, "too_few_texts", "the column has no messages")
    if len(rows) > MAX_MESSAGES:
        raise JobError(EXIT_DATA, "too_many_texts", f"{len(rows)} messages; at most {MAX_MESSAGES:,}")
    try:
        ids, templates, tokenize = mine([s for _, s in rows], m["similarity"], m["depth"], lambda: _check_cancel(m))
    except JobError:
        raise
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_PIPELINE, "drain_failed", f"{type(exc).__name__}: {exc}") from None
    _check_cancel(m)
    sizes = Counter(ids)
    first = {}
    for k, c in enumerate(ids):
        first.setdefault(c, k)
    order = sorted(sizes, key=lambda c: (-sizes[c], first[c]))
    number = {c: k + 1 for k, c in enumerate(order)}
    text = {c: " ".join(templates[c]) for c in order}
    k = m["params"]
    cols = [[] for _ in range(k)]
    for (_, s), c in zip(rows, ids):
        ps = parameters(tokenize(s), templates[c])
        for j in range(k):
            cols[j].append(ps[j] if j < len(ps) else None)
    table = {"id": pa.array([i for i, _ in rows], pa.int64()), "template_id": pa.array([number[c] for c in ids], pa.int32()),
             "template": pa.array([text[c] for c in ids], pa.string())}
    for j in range(k):
        table[f"param_{j + 1}"] = pa.array(cols[j], pa.string())
    tmp = m["output_path"] + ".tmp"
    pq.write_table(pa.table(table), tmp)
    os.replace(tmp, m["output_path"])
    rare_rows = max(2, math.ceil(0.001 * len(rows)))
    card = lambda c: {"template_id": number[c], "template": text[c], "rows": sizes[c], "example_id": rows[first[c]][0]}  # noqa: E731
    rare = sorted((c for c in order if sizes[c] <= rare_rows), key=lambda c: (sizes[c], first[c]))[:20]
    return {"status": "ok", "job_id": m.get("job_id"), "rows": len(rows), "templates": len(order), "rare_rows": rare_rows,
            "rare_templates": sum(1 for c in order if sizes[c] <= rare_rows), "top": [card(c) for c in order[:20]],
            "rare": [card(c) for c in rare], "output_path": m["output_path"]}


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
