"""Text grouping pipeline (v1.0 item 4, Spike D settings, docs/spikes/SPIKE_D.md).

    python -I -X utf8 python_label_worker/label_job.py <manifest.json>

Manifest (JSON, parameters only):
    manifest_version 1, job_id, data_path (Parquet: id int64, text string), output_path (Parquet),
    cache_dir, model (registry key, default minilm-l6-v2), threads, seed, min_cluster_size (optional),
    cancel_file (optional), outlier_score (optional: "auto" = from the UMAP neighbour graph for
    4096 distinct texts or more, else exact; "exact" = always exact; QUESTIONS #69), cluster_method
    (optional: "hdbscan", the default, or "dbscan" with eps at the knee of the k-distance curve; v1.4 S3).
Output Parquet: id, x, y (2-D map), cluster (int32, -1 = noise), outlier (mean cosine distance to
the 10 nearest distinct texts). Result: <manifest>.result.json, written atomically, with one entry per
cluster (size, keywords, example ids) and outlier_score ("exact" or "approximate"). Embeddings are cached per model by SHA-256 of the text, so a
re-run only embeds new texts. Exit codes: 0 ok, 2 bad manifest, 3 data error, 4 pipeline error,
5 cancelled.
"""
from __future__ import annotations

import hashlib
import json
import os
import sys
import time
from collections import Counter, defaultdict
from pathlib import Path

MANIFEST_VERSION = 1
MIN_DISTINCT = 10
POOLING = {"minilm-l6-v2": "mean"}
EXIT_BAD_INPUT, EXIT_DATA, EXIT_PIPELINE, EXIT_CANCELLED = 2, 3, 4, 5
KEYS = {"manifest_version": int, "job_id": str, "data_path": str, "output_path": str, "cache_dir": str, "model": str,
        "threads": int, "seed": int, "min_cluster_size": int, "cancel_file": str,
        "outlier_score": str, "cluster_method": str}
OUTLIER_SCORES = ("auto", "exact")
CLUSTER_METHODS = ("hdbscan", "dbscan")
APPROX_FROM = 4096  # distinct texts; where UMAP itself switches to NN-descent


class JobError(Exception):
    def __init__(self, code: int, kind: str, message: str):
        super().__init__(message)
        self.code, self.kind = code, kind


def _check_cancel(m: dict) -> None:
    if m.get("cancel_file") and Path(m["cancel_file"]).exists():
        raise JobError(EXIT_CANCELLED, "cancelled", "cancelled by the user")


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
    m = {"model": "minilm-l6-v2", "threads": 4, "seed": 42, "outlier_score": "auto", "cluster_method": "hdbscan", **m}
    if m["cluster_method"] not in CLUSTER_METHODS:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"cluster_method must be one of {list(CLUSTER_METHODS)}")
    if m["outlier_score"] not in OUTLIER_SCORES:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"outlier_score must be one of {list(OUTLIER_SCORES)}")
    if m["model"] not in POOLING:
        raise JobError(EXIT_BAD_INPUT, "invalid_manifest", f"unsupported model '{m['model']}'")
    return m


# ----------------------------------------------------------------------------- embedding
def minilm_embedder(key: str, threads: int):
    """MiniLM on ONNX Runtime (no PyTorch, see requirements-pack.in), our own pooling. The files are
    checked against the registry (python_fm_worker/models.lock.json, entry <key>-onnx)."""
    os.environ["ORT_DISABLE_TELEMETRY"] = "1"  # read when ONNX Runtime loads (builds with the uploader)
    import numpy as np
    import onnxruntime as ort
    from tokenizers import Tokenizer

    ort.disable_telemetry_events()  # this build: Windows event tracing (DEPENDENCIES.md, "AI pack")

    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "python_fm_worker"))
    from eda_fm_worker import registry

    folder = registry.resolve(f"{key}-onnx")
    tok = Tokenizer.from_file(str(folder / "tokenizer.json"))
    tok.enable_truncation(max_length=128)
    tok.enable_padding()  # to the longest text of the batch
    opts = ort.SessionOptions()
    opts.intra_op_num_threads = threads
    opts.inter_op_num_threads = 1
    session = ort.InferenceSession(str(folder / "onnx" / "model.onnx"), opts, providers=["CPUExecutionProvider"])

    def embed(texts: list[str], batch: int = 64):
        out = []
        for i in range(0, len(texts), batch):
            enc = tok.encode_batch(texts[i:i + batch])
            mask = np.array([e.attention_mask for e in enc], dtype=np.int64)
            h = session.run(["last_hidden_state"], {
                "input_ids": np.array([e.ids for e in enc], dtype=np.int64),
                "attention_mask": mask,
                "token_type_ids": np.array([e.type_ids for e in enc], dtype=np.int64),
            })[0]
            m = mask[..., None].astype(h.dtype)
            v = (h * m).sum(1) / np.maximum(m.sum(1), 1e-9)
            out.append(v / np.maximum(np.linalg.norm(v, axis=1, keepdims=True), 1e-12))
        return np.concatenate(out).astype("float32")

    return embed


def text_hash(t: str) -> str:
    return hashlib.sha256(t.encode("utf-8")).hexdigest()


def cached_embeddings(texts: list[str], model: str, cache_dir: Path, embed_factory, m: dict):
    """Look up every text in <cache_dir>/<model>.parquet; embed only the missing ones and append them."""
    import numpy as np
    import pyarrow as pa
    import pyarrow.parquet as pq

    cache_dir.mkdir(parents=True, exist_ok=True)
    path = cache_dir / f"{model}.parquet"
    known: dict[str, np.ndarray] = {}
    if path.exists():
        t = pq.read_table(path)
        vecs = np.asarray(t.column("vector").combine_chunks().flatten(), dtype="float32").reshape(t.num_rows, -1)
        known = dict(zip(t.column("hash").to_pylist(), vecs))
    hashes = [text_hash(t) for t in texts]
    missing = [i for i, h in enumerate(hashes) if h not in known]
    if missing:
        _check_cancel(m)
        new = embed_factory()([texts[i] for i in missing])
        for i, v in zip(missing, new):
            known[hashes[i]] = v
        dim = new.shape[1]
        flat = np.stack(list(known.values())).astype("float32").ravel()
        table = pa.table({"hash": list(known.keys()),
                          "vector": pa.FixedSizeListArray.from_arrays(pa.array(flat), dim)})
        tmp = path.with_suffix(".parquet.tmp")
        pq.write_table(table, tmp)
        os.replace(tmp, path)
    return np.stack([known[h] for h in hashes]), len(texts) - len(missing)


# ----------------------------------------------------------------------------- reduce, cluster, keywords
def ctfidf_keywords(texts: list[str], lab, top: int = 6) -> dict:
    import numpy as np
    from sklearn.feature_extraction.text import CountVectorizer

    docs = defaultdict(list)
    for t, c in zip(texts, lab):
        if c >= 0:
            docs[int(c)].append(t)
    if not docs:
        return {}
    keys = sorted(docs)
    cv = CountVectorizer(token_pattern=r"(?u)\b[A-Za-z][A-Za-z0-9]+\b", lowercase=True)
    try:
        x = cv.fit_transform([" ".join(docs[k]) for k in keys]).toarray().astype(float)
    except ValueError:  # no word tokens at all (only digits or symbols)
        return {k: [] for k in keys}
    tf = x / x.sum(1, keepdims=True).clip(min=1)
    idf = np.log(1 + x.sum(1).mean() / x.sum(0).clip(min=1))
    score = tf * idf
    vocab = cv.get_feature_names_out()
    return {k: [str(vocab[j]) for j in score[i].argsort()[::-1][:top] if score[i, j] > 0] for i, k in enumerate(keys)}


def group(emb, seed: int, min_cluster_size: int | None, threads: int = 4, exact: bool = False, method: str = "hdbscan"):
    """UMAP 10-D (cosine) -> HDBSCAN (or DBSCAN, eps at the k-distance knee) for the clusters, UMAP 2-D for the map, kNN distance for outliers.
    Returns xy, labels, outlier score and how the score was computed ("exact" or "approximate")."""
    import numba
    import umap
    from sklearn.cluster import HDBSCAN
    from sklearn.neighbors import NearestNeighbors

    # numba fixes its pool size at first launch; NUMBA_NUM_THREADS must not change afterwards
    numba.set_num_threads(max(1, min(threads, numba.config.NUMBA_NUM_THREADS)))
    n = len(emb)
    nn = max(2, min(15, n - 1))
    reducer = umap.UMAP(n_components=min(10, n - 2), n_neighbors=nn, min_dist=0.0, metric="cosine", random_state=seed)
    red = reducer.fit_transform(emb)
    xy = umap.UMAP(n_components=2, n_neighbors=nn, min_dist=0.1, metric="cosine", random_state=seed).fit_transform(emb)
    size = min_cluster_size or max(3, n // 100)
    if method == "dbscan":
        from sklearn.cluster import DBSCAN

        from .clusters import knee_eps

        samples = max(2, min(2 * red.shape[1], n // 5))  # 2 x the dimensions, as for table rows; fewer for few texts
        lab = DBSCAN(eps=knee_eps(red, samples - 1, seed), min_samples=samples).fit(red).labels_
    else:
        lab = HDBSCAN(min_cluster_size=size, min_samples=max(2, size // 2)).fit(red).labels_
    k = min(10, n - 1)
    graph = getattr(reducer, "_knn_dists", None)
    if not exact and n >= APPROX_FROM and graph is not None and graph.shape[1] > k:
        # Test week T2: the 10-D fit's own kNN graph (UMAP's NN-descent from 4096 rows on) instead of an exact
        # brute-force search (187 s of the 100k run); on 100k texts its score ranks as the exact one
        # (Spearman 1.0000, 96.5 % of the top 1 % shared; docs/PERFORMANCE.md). Column 0 is the row itself.
        return xy, lab, graph[:, 1:k + 1].mean(1), "approximate"
    dist, _ = NearestNeighbors(n_neighbors=k + 1, metric="cosine").fit(emb).kneighbors(emb)
    return xy, lab, dist[:, 1:].mean(1), "exact"


def run(m: dict, embed_factory=None) -> dict:
    import numpy as np
    import pyarrow as pa
    import pyarrow.parquet as pq

    m = validate(m)
    os.environ.setdefault("NUMBA_CACHE_DIR", str(Path(m["cache_dir"]) / "numba"))
    for v in ("OMP_NUM_THREADS", "MKL_NUM_THREADS", "OPENBLAS_NUM_THREADS"):
        os.environ[v] = str(m["threads"])
    timings = {}
    t0 = time.perf_counter()
    try:
        t = pq.read_table(m["data_path"], columns=["id", "text"])
    except Exception as exc:  # noqa: BLE001 - missing file, wrong columns, not Parquet
        raise JobError(EXIT_DATA, "bad_input", f"cannot read id/text from {m['data_path']}: {exc}") from None
    ids = t.column("id").to_pylist()
    rows = [(i, s.strip()) for i, s in zip(ids, t.column("text").to_pylist()) if i is not None and s and s.strip()]
    uniq = sorted({s for _, s in rows})
    if len(uniq) < MIN_DISTINCT:
        raise JobError(EXIT_DATA, "too_few_texts", f"{len(uniq)} distinct texts; at least {MIN_DISTINCT} are needed")
    timings["read_s"] = time.perf_counter() - t0

    t0 = time.perf_counter()
    factory = embed_factory or (lambda: minilm_embedder(m["model"], m["threads"]))
    emb, hits = cached_embeddings(uniq, m["model"], Path(m["cache_dir"]), factory, m)
    timings["embed_s"] = time.perf_counter() - t0
    _check_cancel(m)

    t0 = time.perf_counter()
    try:
        xy, lab, outlier, outlier_score = group(emb, m["seed"], m.get("min_cluster_size"), m["threads"],
                                                exact=m["outlier_score"] == "exact", method=m["cluster_method"])
    except Exception as exc:  # noqa: BLE001
        raise JobError(EXIT_PIPELINE, "cluster_failed", f"{type(exc).__name__}: {exc}") from None
    keywords = ctfidf_keywords(uniq, lab)
    timings["cluster_s"] = time.perf_counter() - t0
    _check_cancel(m)

    pos = {s: i for i, s in enumerate(uniq)}
    idx = np.array([pos[s] for _, s in rows])
    out = pa.table({"id": pa.array([i for i, _ in rows], pa.int64()),
                    "x": pa.array(xy[idx, 0], pa.float32()), "y": pa.array(xy[idx, 1], pa.float32()),
                    "cluster": pa.array(lab[idx], pa.int32()), "outlier": pa.array(outlier[idx], pa.float32())})
    tmp = m["output_path"] + ".tmp"
    pq.write_table(out, tmp)
    os.replace(tmp, m["output_path"])

    row_lab = lab[idx]
    sizes = Counter(int(c) for c in row_lab)
    clusters = []
    for c in sorted(k for k in sizes if k >= 0):
        members = np.where(row_lab == c)[0]
        # examples: the most frequent distinct texts of the cluster, one row id each
        first = {}
        for r in members:
            first.setdefault(rows[r][1], rows[r][0])
        common = Counter(rows[r][1] for r in members).most_common(3)
        clusters.append({"cluster": c, "rows": sizes[c], "distinct_texts": int((lab == c).sum()),
                         "keywords": keywords.get(c, []), "example_ids": [first[s] for s, _ in common]})
    return {"status": "ok", "job_id": m.get("job_id"), "model": m["model"], "rows": len(rows),
            "distinct_texts": len(uniq), "cache_hits": hits, "noise_rows": sizes.get(-1, 0), "clusters": clusters,
            "outlier_score": outlier_score, "cluster_method": m["cluster_method"],
            "output_path": m["output_path"], "timings": {k: round(v, 2) for k, v in timings.items()}}


def _write_atomically(path: Path, payload: dict) -> None:
    tmp = path.with_name(path.name + ".tmp")
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(payload, f, ensure_ascii=False, indent=1)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)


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
            return exc.code  # a cancelled job never leaves a result
        result, code = {"status": "error", "error": {"kind": exc.kind, "message": str(exc)}}, exc.code
    _write_atomically(out, result)
    return code
