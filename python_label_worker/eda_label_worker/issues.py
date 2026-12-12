"""Label-issue check (v1.2e, docs/LABEL_AND_IMPROVE.md section 5): Cleanlab 2.9.0 on out-of-fold probabilities.

    python -I -X utf8 python_label_worker/issues_job.py <manifest.json>

Manifest: manifest_version 1, job_id, data_path (Parquet: id int64, text string, label string, optional
group string), output_path (Parquet), cache_dir, model, threads, seed, folds (default 5), cancel_file.
Only rows with a text and a label are checked. The classifier is a logistic regression on the text
embeddings; every row is predicted by a model that did not see it (stratified folds, or whole groups
per fold when a group column is given, so one entity is never on both sides). Classes with fewer rows
than folds are left out and reported. Output Parquet: id, issue (bool), quality (label quality, 0 to 1,
low = doubtful), suggested (the label the model prefers). Nothing is relabelled: the app turns the
rows into review entries and a card. Exit codes as in pipeline.py.
"""
from __future__ import annotations

import os
from pathlib import Path

from .pipeline import (EXIT_BAD_INPUT, EXIT_DATA, EXIT_PIPELINE, JobError, _check_cancel, _write_atomically,
                       cached_embeddings, minilm_embedder, POOLING, MANIFEST_VERSION)

MIN_ROWS = 30
KEYS = {"manifest_version": int, "job_id": str, "data_path": str, "output_path": str, "cache_dir": str, "model": str,
        "threads": int, "seed": int, "folds": int, "cancel_file": str}


def validate(m) -> dict:
    if not isinstance(m, dict):
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "manifest must be a JSON object")
    unknown = sorted(set(m) - set(KEYS))
    if unknown:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unknown manifest keys {unknown}")
    for k, t in KEYS.items():
        if k in m and (not isinstance(m[k], t) or isinstance(m[k], bool)):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"'{k}' has the wrong type")
    for k in ("data_path", "output_path", "cache_dir"):
        if not m.get(k):
            raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"missing required key '{k}'")
    if m.get("manifest_version", MANIFEST_VERSION) != MANIFEST_VERSION:
        raise JobError(EXIT_BAD_INPUT, "unsupported_version", f"manifest_version {m['manifest_version']} is not supported")
    m = {"model": "minilm-l6-v2", "threads": 4, "seed": 42, "folds": 5, **m}
    if m["model"] not in POOLING:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unsupported model '{m['model']}'")
    if not 2 <= m["folds"] <= 10:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", "'folds' must be 2 to 10")
    return m


def out_of_fold_probabilities(emb, y, groups, folds: int, seed: int):
    """Predicted class probabilities for every row from models that did not see that row."""
    import numpy as np
    from sklearn.linear_model import LogisticRegression
    from sklearn.model_selection import StratifiedGroupKFold, StratifiedKFold

    if groups is None:
        splits = StratifiedKFold(folds, shuffle=True, random_state=seed).split(emb, y)
    else:
        splits = StratifiedGroupKFold(folds, shuffle=True, random_state=seed).split(emb, y, groups)
    k = int(y.max()) + 1
    probs = np.zeros((len(y), k))
    seen = np.zeros(len(y), dtype=bool)
    for train, test in splits:
        clf = LogisticRegression(max_iter=500, C=10.0).fit(emb[train], y[train])
        p = clf.predict_proba(emb[test])
        probs[np.ix_(test, clf.classes_)] = p  # a class missing from a training fold gets probability 0
        seen[test] = True
    if not seen.all():
        raise ValueError("a fold left rows without a prediction")
    return probs / probs.sum(1, keepdims=True).clip(min=1e-12)


def find_issues(emb, labels: list[str], groups: list[str] | None, folds: int, seed: int):
    """-> (issue mask, quality, suggested label) over `labels`; rows of rare classes come back as None."""
    import numpy as np
    from cleanlab.filter import find_label_issues
    from cleanlab.rank import get_label_quality_scores

    names = sorted(set(labels))
    count = {n: labels.count(n) for n in names}
    keep = np.array([count[l] >= folds for l in labels])
    kept_names = sorted({l for l, k in zip(labels, keep) if k})
    if keep.sum() < MIN_ROWS or len(kept_names) < 2:
        raise JobError(EXIT_DATA, "too_few_labels",
                       f"{int(keep.sum())} labelled rows in {len(kept_names)} labels (each with at least {folds} rows); "
                       f"at least {MIN_ROWS} rows and 2 labels are needed")
    code = {n: i for i, n in enumerate(kept_names)}
    y = np.array([code[l] for l, k in zip(labels, keep) if k])
    g = np.array([x for x, k in zip(groups, keep) if k]) if groups is not None else None
    if g is not None and len(set(g.tolist())) < folds:
        g = None  # too few groups to hold out whole groups: fall back to stratified folds
    probs = out_of_fold_probabilities(emb[keep], y, g, folds, seed)
    issue = find_label_issues(labels=y, pred_probs=probs, filter_by="prune_by_noise_rate", n_jobs=1)  # no process pool (hangs on Windows)
    quality = get_label_quality_scores(labels=y, pred_probs=probs)
    suggested = [kept_names[i] for i in probs.argmax(1)]
    return keep, issue, quality, suggested, kept_names, g is not None


def run(m: dict, embed_factory=None) -> dict:
    import numpy as np
    import pyarrow as pa
    import pyarrow.parquet as pq

    m = validate(m)
    os.environ.setdefault("NUMBA_CACHE_DIR", str(Path(m["cache_dir"]) / "numba"))
    for v in ("OMP_NUM_THREADS", "MKL_NUM_THREADS", "OPENBLAS_NUM_THREADS"):
        os.environ[v] = str(m["threads"])
    try:
        t = pq.read_table(m["data_path"])
        ids, texts, labs = (t.column(c).to_pylist() for c in ("id", "text", "label"))
        grp = t.column("group").to_pylist() if "group" in t.column_names else None
    except Exception as exc:  # noqa: BLE001 - missing file, wrong columns, not Parquet
        raise JobError(EXIT_DATA, "bad_input", f"cannot read id/text/label from {m['data_path']}: {exc}") from None
    rows = [i for i, (a, s, l) in enumerate(zip(ids, texts, labs)) if a is not None and s and s.strip() and l and l.strip()]
    texts = [texts[i].strip() for i in rows]
    labels = [labs[i].strip() for i in rows]
    ids = [ids[i] for i in rows]
    groups = [str(grp[i]) for i in rows] if grp is not None else None
    uniq = sorted(set(texts))
    if len(rows) < MIN_ROWS:
        raise JobError(EXIT_DATA, "too_few_labels", f"{len(rows)} labelled rows; at least {MIN_ROWS} are needed")
    factory = embed_factory or (lambda: minilm_embedder(m["model"], m["threads"]))
    emb_u, hits = cached_embeddings(uniq, m["model"], Path(m["cache_dir"]), factory, m)
    pos = {s: i for i, s in enumerate(uniq)}
    emb = emb_u[np.array([pos[s] for s in texts])]
    _check_cancel(m)
    try:
        keep, issue, quality, suggested, kept, by_group = find_issues(emb, labels, groups, m["folds"], m["seed"])
    except JobError:
        raise
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_PIPELINE, "check_failed", f"{type(exc).__name__}: {exc}") from None
    _check_cancel(m)

    kept_ids = [i for i, k in zip(ids, keep) if k]
    out = pa.table({"id": pa.array(kept_ids, pa.int64()), "issue": pa.array(issue.tolist(), pa.bool_()),
                    "quality": pa.array(quality, pa.float32()), "suggested": pa.array(suggested, pa.string())})
    tmp = m["output_path"] + ".tmp"
    pq.write_table(out, tmp)
    os.replace(tmp, m["output_path"])
    return {"status": "ok", "job_id": m.get("job_id"), "model": m["model"], "checked_rows": int(keep.sum()),
            "skipped_rows": int((~keep).sum()), "labels": kept, "issues": int(issue.sum()), "folds": m["folds"],
            "folds_by_group": by_group, "cache_hits": hits, "output_path": m["output_path"]}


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
