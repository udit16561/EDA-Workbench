"""Help retrieval (AI week part 5): rank the built-in Help sections by meaning with MiniLM.

    python -I -X utf8 python_label_worker/help_job.py <manifest.json>

Manifest (JSON, parameters only; the sections are the app's own short Help pages, not user data):
    manifest_version 1, query, sections [{id, text}], cache_dir, model (default minilm-l6-v2), threads,
    top_k (default 5), cancel_file (optional).
Result: <manifest>.result.json, written atomically: {"status": "ok", "hits": [{"id", "score"}], "cache_hits"}
with the cosine similarity of the query and each section, best first. Section embeddings are cached by
text hash (the pages change only with a new version of the app); the query is never cached.
Exit codes as the text grouping job: 0 ok, 2 bad manifest, 5 cancelled.
"""
from __future__ import annotations

import json
from pathlib import Path

from eda_label_worker.pipeline import (EXIT_BAD_INPUT, EXIT_CANCELLED, MANIFEST_VERSION, POOLING, JobError, _check_cancel,
                                       _write_atomically, cached_embeddings, minilm_embedder)

KEYS = {"manifest_version": int, "query": str, "sections": list, "cache_dir": str, "model": str, "threads": int, "top_k": int,
        "cancel_file": str}


def validate(m) -> dict:
    if not isinstance(m, dict):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "manifest must be a JSON object")
    unknown = sorted(set(m) - set(KEYS))
    if unknown:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unknown manifest keys {unknown}")
    for k, t in KEYS.items():
        if k in m and (not isinstance(m[k], t) or isinstance(m[k], bool)):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"'{k}' has the wrong type")
    if m.get("manifest_version", MANIFEST_VERSION) != MANIFEST_VERSION:
        raise JobError(EXIT_BAD_INPUT, "unsupported_version", f"manifest_version {m['manifest_version']} is not supported")
    if not str(m.get("query", "")).strip():
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "the question is empty")
    if not m.get("cache_dir"):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "missing required key 'cache_dir'")
    sections = m.get("sections") or []
    if not sections or not all(isinstance(s, dict) and isinstance(s.get("id"), str) and isinstance(s.get("text"), str) for s in sections):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'sections' must be a non-empty list of {id, text}")
    m = {"model": "minilm-l6-v2", "threads": 4, "top_k": 5, **m}
    if m["model"] not in POOLING:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unsupported model '{m['model']}'")
    return m


def run(m: dict, embed_factory=None) -> dict:
    import numpy as np

    m = validate(m)
    embed = (embed_factory or (lambda: minilm_embedder(m["model"], m["threads"])))()
    texts = [s["text"] for s in m["sections"]]
    vecs, hits = cached_embeddings(texts, m["model"], Path(m["cache_dir"]), lambda: embed, m)
    _check_cancel(m)
    q = embed([m["query"].strip()])[0]
    scores = vecs @ q / np.maximum(np.linalg.norm(vecs, axis=1) * np.linalg.norm(q), 1e-12)
    order = np.argsort(-scores, kind="stable")[: m["top_k"]]
    return {"status": "ok", "model": m["model"], "cache_hits": hits,
            "hits": [{"id": m["sections"][i]["id"], "score": round(float(scores[i]), 4)} for i in order]}


def run_file(manifest_path: str, embed_factory=None) -> int:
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
        if exc.code == EXIT_CANCELLED:
            return exc.code
        result, code = {"status": "error", "error": {"kind": exc.kind, "message": str(exc)}}, exc.code
    _write_atomically(out, result)
    return code
