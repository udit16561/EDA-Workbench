"""Similar texts (v1.2 U4d/e): near-duplicates and semantic search on the stored MiniLM embeddings.

    python -I -X utf8 python_label_worker/similar_job.py <manifest.json>

Manifest: manifest_version 1, job_id, task ("near_duplicates" or "search"), data_path (Parquet: id int64,
text string), cache_dir, model, threads, cancel_file, and
  near_duplicates: output_path (Parquet), threshold (cosine similarity, 0.5 to 1.0, default 0.95)
  search:          query (typed text) or query_id (a row id: its text is the query), top_k (1 to 500, default 50)
The embeddings come from the cache shared with text grouping (one vector per distinct text, by hash).

near_duplicates: distinct texts whose cosine similarity is at least the threshold are linked, and linked
texts form a group (single linkage). Only groups of at least 2 distinct texts count: rows that repeat
one text exactly are the "Repeated texts" finding. Groups are numbered 1, 2, ... by rows, largest first.
Output Parquet: id, near_dup_group (int32, null outside a group). At most MAX_TEXTS distinct texts.
search: the top_k rows by cosine similarity to the query (the query row itself left out), in the result.
"""
from __future__ import annotations

import os
from collections import Counter
from pathlib import Path

from .pipeline import (EXIT_BAD_INPUT, EXIT_DATA, EXIT_PIPELINE, JobError, _check_cancel, _write_atomically,
                       cached_embeddings, minilm_embedder, POOLING, MANIFEST_VERSION)

MAX_TEXTS = 50_000  # all pairs are compared: 50,000 distinct texts are 1.25e9 pairs (QUESTIONS #98)
BLOCK = 2048
KEYS = {"manifest_version": int, "job_id": str, "task": str, "data_path": str, "output_path": str, "cache_dir": str,
        "model": str, "threads": int, "threshold": float, "query": str, "query_id": int, "top_k": int, "cancel_file": str}


def validate(m) -> dict:
    if not isinstance(m, dict):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "manifest must be a JSON object")
    unknown = sorted(set(m) - set(KEYS))
    if unknown:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unknown manifest keys {unknown}")
    if isinstance(m.get("threshold"), int) and not isinstance(m.get("threshold"), bool):
        m = {**m, "threshold": float(m["threshold"])}
    for k, t in KEYS.items():
        if k in m and (not isinstance(m[k], t) or isinstance(m[k], bool)):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"'{k}' has the wrong type")
    if m.get("manifest_version", MANIFEST_VERSION) != MANIFEST_VERSION:
        raise JobError(EXIT_BAD_INPUT, "unsupported_version", f"manifest_version {m['manifest_version']} is not supported")
    m = {"model": "minilm-l6-v2", "threads": 4, "threshold": 0.95, "top_k": 50, **m}
    if m.get("task") not in ("near_duplicates", "search"):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'task' must be near_duplicates or search")
    need = ["data_path", "cache_dir"] + (["output_path"] if m["task"] == "near_duplicates" else [])
    for k in need:
        if not m.get(k):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"missing required key '{k}'")
    if m["model"] not in POOLING:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unsupported model '{m['model']}'")
    if not 0.5 <= m["threshold"] <= 1.0:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'threshold' must be 0.5 to 1.0")
    if not 1 <= m["top_k"] <= 500:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'top_k' must be 1 to 500")
    if m["task"] == "search" and not (m.get("query", "").strip() or "query_id" in m):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "search needs a query or a query_id")
    return m


def read_rows(m: dict):
    import pyarrow.parquet as pq

    try:
        t = pq.read_table(m["data_path"], columns=["id", "text"])
    except Exception as exc:  # noqa: BLE001 - missing file, wrong columns, not Parquet
        raise JobError(EXIT_DATA, "bad_input", f"cannot read id/text from {m['data_path']}: {exc}") from None
    return [(i, s.strip()) for i, s in zip(t.column("id").to_pylist(), t.column("text").to_pylist())
            if i is not None and s and s.strip()]


def link(emb, threshold: float, cancel=lambda: None):
    """Union-find over the pairs of rows of emb (L2-normalised) with a dot product >= threshold."""
    import numpy as np

    n = len(emb)
    parent = np.arange(n)

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a

    for start in range(0, n, BLOCK):
        cancel()
        sims = emb[start:start + BLOCK] @ emb[start:].T  # only j >= i: each pair once
        rows, cols = np.nonzero(sims >= threshold - 1e-6)
        for r, c in zip(rows.tolist(), cols.tolist()):
            a, b = find(start + r), find(start + c)
            if a != b:
                parent[max(a, b)] = min(a, b)
    return np.array([find(i) for i in range(n)])


def near_duplicates(m: dict, rows, emb) -> dict:
    import numpy as np
    import pyarrow as pa
    import pyarrow.parquet as pq

    uniq = sorted({s for _, s in rows})
    root = link(emb, m["threshold"], lambda: _check_cancel(m))
    pos = {s: i for i, s in enumerate(uniq)}
    row_root = [int(root[pos[s]]) for _, s in rows]
    distinct = Counter(int(r) for r in root)
    sizes = Counter(r for r in row_root if distinct[r] >= 2)
    order = sorted(sizes, key=lambda r: (-sizes[r], r))
    number = {r: k + 1 for k, r in enumerate(order)}
    group = [number.get(r) for r in row_root]
    out = pa.table({"id": pa.array([i for i, _ in rows], pa.int64()), "near_dup_group": pa.array(group, pa.int32())})
    tmp = m["output_path"] + ".tmp"
    pq.write_table(out, tmp)
    os.replace(tmp, m["output_path"])
    top = []
    for r in order[:20]:
        members = [k for k, rr in enumerate(row_root) if rr == r]
        texts = Counter(rows[k][1] for k in members).most_common(2)
        first = {}
        for k in members:
            first.setdefault(rows[k][1], rows[k][0])
        top.append({"group": number[r], "rows": sizes[r], "distinct_texts": distinct[r], "example_ids": [first[s] for s, _ in texts]})
    return {"groups": len(order), "grouped_rows": int(sum(sizes.values())), "threshold": m["threshold"], "top": top,
            "output_path": m["output_path"]}


def search(m: dict, rows, emb, embed) -> dict:
    import numpy as np

    uniq = sorted({s for _, s in rows})
    pos = {s: i for i, s in enumerate(uniq)}
    skip = None
    if "query_id" in m:
        hit = [s for i, s in rows if i == m["query_id"]]
        if not hit:
            raise JobError(EXIT_DATA, "no_query_text", f"row {m['query_id']} has no text")
        q, skip = emb[pos[hit[0]]], m["query_id"]
    else:
        q = embed([m["query"].strip()])[0]
        q = q / max(float(np.linalg.norm(q)), 1e-12)
    score = emb @ q
    row_score = np.array([score[pos[s]] for _, s in rows])
    order = np.argsort(-row_score, kind="stable")
    hits = []
    for k in order:
        if rows[k][0] == skip:
            continue
        hits.append({"id": rows[k][0], "score": round(float(row_score[k]), 4)})
        if len(hits) == m["top_k"]:
            break
    return {"hits": hits}


def run(m: dict, embed_factory=None) -> dict:
    m = validate(m)
    for v in ("OMP_NUM_THREADS", "MKL_NUM_THREADS", "OPENBLAS_NUM_THREADS"):
        os.environ[v] = str(m["threads"])
    rows = read_rows(m)
    uniq = sorted({s for _, s in rows})
    if not uniq:
        raise JobError(EXIT_DATA, "too_few_texts", "the column has no texts")
    if len(uniq) > MAX_TEXTS:
        raise JobError(EXIT_DATA, "too_many_texts", f"{len(uniq)} distinct texts; at most {MAX_TEXTS:,} are compared")
    made = {}

    def factory():
        if "embed" not in made:
            made["embed"] = (embed_factory or (lambda: minilm_embedder(m["model"], m["threads"])))()
        return made["embed"]

    emb, hits = cached_embeddings(uniq, m["model"], Path(m["cache_dir"]), factory, m)
    import numpy as np
    emb = emb / np.maximum(np.linalg.norm(emb, axis=1, keepdims=True), 1e-12)
    _check_cancel(m)
    try:
        body = near_duplicates(m, rows, emb) if m["task"] == "near_duplicates" else search(m, rows, emb, lambda t: factory()(t))
    except JobError:
        raise
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_PIPELINE, "similar_failed", f"{type(exc).__name__}: {exc}") from None
    return {"status": "ok", "job_id": m.get("job_id"), "task": m["task"], "model": m["model"], "rows": len(rows),
            "distinct_texts": len(uniq), "cache_hits": hits, **body}


def run_file(manifest_path: str, embed_factory=None) -> int:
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
        result, code = run(manifest, embed_factory), 0
    except JobError as exc:
        if exc.code == 5:
            return exc.code
        result, code = {"status": "error", "error": {"kind": exc.kind, "message": str(exc)}}, exc.code
    _write_atomically(out, result)
    return code
