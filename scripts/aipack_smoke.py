"""Smoke test of the features of the unzipped AI pack, run by package_aipack.ps1 with the pack's own Python:

    <pack>/python/python.exe -I -X utf8 aipack_smoke.py <pack> <work folder>

Starts the label check, the model comparison, a pipeline and the Help search as the app does (TextGroupJob.cpp, WorkerClient.cpp) and
checks their results, not only that they end.
"""
import json
import os
import subprocess
import sys
from pathlib import Path

import numpy as np
import pyarrow as pa
import pyarrow.parquet as pq

pack, work = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
assert Path(sys.executable).resolve() == pack / "python" / "python.exe", f"not the pack's Python: {sys.executable}"
for name, module in (("numpy", np), ("pyarrow", pa)):
    assert pack in Path(module.__file__).resolve().parents, f"{name} is not from the pack: {module.__file__}"


def run(folder: Path, args: list[str], manifest: dict, env: dict[str, str]) -> dict:
    path = folder / "manifest.json"
    path.write_text(json.dumps(manifest), encoding="utf-8")
    clean = {k: v for k, v in os.environ.items() if not k.upper().startswith("PYTHON")}
    p = subprocess.run([sys.executable, *args, str(path)], cwd=folder, env={**clean, "PYTHONDONTWRITEBYTECODE": "1", **env},
                       capture_output=True, text=True, timeout=900)
    result = path.with_name(path.name + ".result.json")
    assert result.exists(), f"no result (exit code {p.returncode}): {p.stderr[-2000:]}"
    r = json.loads(result.read_text(encoding="utf-8"))
    assert p.returncode == 0 and r["status"] == "ok", (p.returncode, r, p.stderr[-2000:])
    return r


def check_labels() -> str:
    folder = work / "labels"
    folder.mkdir(parents=True)
    topics = {"delivery": "my parcel has not arrived and the delivery is late", "account": "I cannot log in to my account with my password",
              "invoice": "the invoice shows a wrong amount and I want a refund"}
    endings = ["please help", "what can I do", "thank you", "this is urgent"]
    rows = [(f"{text}, {endings[i % 4]} {i}", label) for label, text in topics.items() for i in range(40)]
    wrong = range(4)
    for i in wrong:
        rows[i] = (rows[i][0], "invoice")  # a text about a delivery
    pq.write_table(pa.table({"id": pa.array(range(len(rows)), pa.int64()), "text": [t for t, _ in rows], "label": [l for _, l in rows]}), folder / "in.parquet")
    r = run(folder, ["-I", "-X", "utf8", str(pack / "python_label_worker" / "issues_job.py")],
            {"manifest_version": 1, "job_id": "smoke", "data_path": str(folder / "in.parquet"), "output_path": str(folder / "out.parquet"),
             "cache_dir": str(folder / "cache"), "threads": 4},
            {"HF_HUB_OFFLINE": "1", "TRANSFORMERS_OFFLINE": "1", "CUDA_VISIBLE_DEVICES": "", "ORT_DISABLE_TELEMETRY": "1",
             "NUMBA_CACHE_DIR": str(folder / "numba"), "EDA_TOOLS_ROOT": str(pack)})
    out = pq.read_table(folder / "out.parquet").to_pydict()
    flagged = {i for i, issue in zip(out["id"], out["issue"]) if issue}
    suggested = dict(zip(out["id"], out["suggested"]))
    assert r["checked_rows"] == len(rows), r
    assert set(wrong) <= flagged and len(flagged) <= len(wrong) + 5, f"planted {list(wrong)}, flagged {sorted(flagged)}"
    assert all(suggested[i] == "delivery" for i in wrong), [suggested[i] for i in wrong]
    return f"{len(rows)} labels checked, all {len(wrong)} wrong ones found ({len(flagged)} flagged)"


def compare_models(task: str) -> str:
    folder = work / f"compare-{task}"
    folder.mkdir(parents=True)
    sys.path.insert(0, str(pack / "python_worker" / "src"))
    from eda_worker import compare  # only for its lists of names

    n, rng = 600, np.random.default_rng(3)
    f0, f1 = rng.normal(0, 1, n), rng.choice(["a", "b", "c"], n)
    signal = 3 * f0 + 2.0 * (f1 == "b") + rng.normal(0, 0.5, n)
    y = signal if task == "regression" else np.where(signal > 0.5, "yes", "no")
    pq.write_table(pa.table({"y": y, "f0": f0, "f1": f1, "t": np.arange(n) * 60_000_000, "g": [f"m{i % 6}" for i in range(n)]}), folder / "data.parquet")
    r = run(folder, ["-X", "utf8", "-m", "eda_worker", "--job"],
            {"manifest_version": 1, "kind": "compare", "job_id": f"smoke-{task}", "data_path": str(folder / "data.parquet"), "task": task,
             "inputs": [{"column": "f0", "type": "number"}, {"column": "f1", "type": "category"}], "confirmed": list(compare.CONFIRMATIONS),
             "validation": compare.VALIDATIONS[True, True], "folds": 4, "seed": 42, "cancel_file": str(folder / "cancel")},
            {"PYTHONPATH": str(pack / "python_worker" / "src"), "PYTHONUNBUFFERED": "1", "OMP_NUM_THREADS": "1", "OPENBLAS_NUM_THREADS": "1"})
    c = r["comparison"]
    assert [m["name"] for m in c["models"]] == list(compare.MODELS), c["models"]
    assert len(c["folds"]) == 4 and all(f["shared_rows"] == 0 and f["shared_groups"] == 0 and f["train_rows_not_before_test"] == 0 for f in c["folds"]), c["folds"]
    sign = 1 if c["higher_is_better"] else -1
    means = {m["name"]: sign * float(np.mean([f[c["metric"]] for f in m["test"]])) for m in c["models"]}
    assert all(means[m] > means["baseline"] for m in compare.MODELS if m != "baseline"), means
    return f"{task}: {len(c['models'])} models in {len(c['folds'])} folds, all better than the baseline, nothing shared between training and test"


def run_pipeline() -> str:
    """AI week part 3: a pipeline card, run as the app runs it (PipelineRun.cpp): holdout first, every step inside the folds."""
    folder = work / "pipeline"
    folder.mkdir(parents=True)
    n, rng = 600, np.random.default_rng(3)
    x, city = rng.normal(0, 1, n), rng.choice(["a", "b", "c"], n)
    y = 3 * x + 2.0 * (city == "b") + rng.normal(0, 0.5, n)
    pq.write_table(pa.table({"y": y, "f0": pa.array(x, mask=rng.random(n) < 0.05), "f1": city}), folder / "data.parquet")
    card = {"schema_version": 1, "task": "regression", "budget": "quick", "inputs": [], "dropped": [],
            "steps": [{"stage": "imputation", "kind": "median", "columns": ["x"], "params": {}},
                      {"stage": "encoding", "kind": "one_hot", "columns": ["city"], "params": {}}],
            "candidates": [{"id": m, "available": True} for m in ("dummy", "linear", "random_forest", "hist_gradient_boosting")],
            "validation": {"kind": "random", "splitter": "KFold", "folds": 3, "gap": 0, "holdout_share": 0.2},
            "metrics": ["mae", "rmse"], "warnings": [], "row_limit": 20000, "memory_mb": 1536, "time_limit_s": 300, "tuning_trials": 0, "seed": 7}
    r = run(folder, ["-X", "utf8", "-m", "eda_worker", "--job"],
            {"manifest_version": 1, "kind": "pipeline", "job_id": "smoke-pipeline", "data_path": str(folder / "data.parquet"),
             "inputs": [{"column": "f0", "name": "x", "type": "number"}, {"column": "f1", "name": "city", "type": "category"}],
             "confirmed": ["target", "task", "time", "groups", "validation"], "card": card, "cancel_file": str(folder / "cancel")},
            {"PYTHONPATH": str(pack / "python_worker" / "src"), "PYTHONUNBUFFERED": "1", "OMP_NUM_THREADS": "1", "OPENBLAS_NUM_THREADS": "1"})
    p = r["pipeline"]
    assert [m["model"] for m in p["models"]] == ["dummy", "linear", "random_forest", "hist_gradient_boosting"], p["models"]
    dummy = p["models"][0]["mean"]
    assert p["chosen"] != "dummy" and p["holdout"]["mae"] < dummy, (p["chosen"], p["holdout"], dummy)
    assert all(f["shared_rows"] == 0 for f in p["folds"]), p["folds"]
    return f"pipeline: {len(p['models'])} models, chosen {p['chosen']}, holdout MAE {p['holdout']['mae']:.3f} against {dummy:.3f} for the baseline"


def search_help() -> str:
    """AI week part 5: Help by meaning with the pack's MiniLM (TextGroupJob.cpp searchHelp)."""
    folder = work / "help"
    folder.mkdir(parents=True)
    sections = [{"id": "combine#join", "text": "Merge and combine datasets. Merge two files by a key (join). Import both files, then use Data > Join datasets."},
                {"id": "charts#add", "text": "Explore with charts. Add a chart. Use the Charts menu to add a histogram."},
                {"id": "stats#test", "text": "Statistical tests. Choose and run a test on two groups."}]
    r = run(folder, ["-I", "-X", "utf8", str(pack / "python_label_worker" / "help_job.py")],
            {"manifest_version": 1, "query": "how do I merge two files?", "sections": sections, "cache_dir": str(folder / "cache"), "threads": 4},
            {"HF_HUB_OFFLINE": "1", "TRANSFORMERS_OFFLINE": "1", "CUDA_VISIBLE_DEVICES": "", "ORT_DISABLE_TELEMETRY": "1", "EDA_TOOLS_ROOT": str(pack)})
    top = r["hits"][0]
    assert top["id"] == "combine#join" and top["score"] > 0.3, r["hits"]
    return f"help: 'how do I merge two files?' -> {top['id']} ({top['score']:.2f})"


def discover_pack() -> list[str]:
    """v1.2: Discover's pack features as the app starts them (TextGroupJob.cpp): HDBSCAN finds three blobs, Isolation Forest the
    planted rows, UMAP places every row, near-duplicates join reworded texts and Drain3 (vendored) groups a log into templates."""
    folder = work / "discover"
    folder.mkdir(parents=True)
    env = {"HF_HUB_OFFLINE": "1", "TRANSFORMERS_OFFLINE": "1", "CUDA_VISIBLE_DEVICES": "", "ORT_DISABLE_TELEMETRY": "1",
           "NUMBA_CACHE_DIR": str(folder / "numba"), "EDA_TOOLS_ROOT": str(pack)}
    worker = pack / "python_label_worker"
    rng = np.random.default_rng(7)
    x = np.vstack([c + rng.normal(0, 0.5, (200, 2)) for c in ([0, 0], [8, 0], [0, 8])])
    planted = range(5)
    x[list(planted)] = [[30, 30], [-30, 30], [30, -30], [-30, -30], [40, 0]]
    rows = folder / "rows.parquet"
    pq.write_table(pa.table({"id": pa.array(range(len(x)), pa.int64()), "fit": [True] * len(x), "x0": x[:, 0], "x1": x[:, 1]}), rows)
    out = []

    def job(name: str, script: str, manifest: dict) -> tuple[dict, dict]:
        sub = folder / name
        sub.mkdir()
        m = {"manifest_version": 1, "job_id": name, "output_path": str(sub / "out.parquet"), "threads": 4, **manifest}
        r = run(sub, ["-I", "-X", "utf8", str(worker / script)], m, env)
        return r, pq.read_table(sub / "out.parquet").to_pydict()

    r, t = job("clusters", "cluster_job.py", {"data_path": str(rows), "method": "hdbscan", "k": 3, "min_cluster_size": 0, "seed": 42})
    found = [c for c in r["clusters"] if c["cluster"] != "noise"]
    assert len(found) == 3, r["clusters"]
    out.append(f"HDBSCAN: {len(found)} clusters, {r['noise_rows']} noise rows of {r['rows']}")
    # v1.4 S9: DBSCAN with the defaults the app sends (eps from the k-distance knee, min_samples 2 x columns)
    r, t = job("dbscan", "cluster_job.py", {"data_path": str(rows), "method": "dbscan", "k": 3, "eps": 0, "min_samples": 0, "seed": 42})
    found = [c for c in r["clusters"] if c["cluster"] != "noise"]
    noise = {i for i, c in zip(t["id"], t["cluster"]) if c == "noise"}
    assert len(found) == 3, r["clusters"]
    assert set(planted) <= noise, f"planted {list(planted)}, noise {sorted(noise)}"
    out.append(f"DBSCAN: {len(found)} clusters, all {len(planted)} planted rows are noise ({r['noise_rows']} noise rows of {r['rows']})")
    r, t = job("anomalies", "anomaly_job.py", {"data_path": str(rows), "method": "isolation_forest", "contamination": 0.01, "seed": 42})
    flagged = {i for i, a in zip(t["id"], t["is_anomaly"]) if a}
    assert set(planted) <= flagged, f"planted {list(planted)}, flagged {sorted(flagged)}"
    out.append(f"Isolation Forest: all {len(planted)} planted rows flagged ({len(flagged)} flagged)")
    r, t = job("map", "map_job.py", {"data_path": str(rows), "method": "umap", "neighbors": 15, "perplexity": 30, "seed": 42})
    assert all(np.isfinite(t["map_x"])) and all(np.isfinite(t["map_y"])), "UMAP left rows without a place"
    out.append(f"UMAP: {len(t['map_x'])} rows placed")
    texts = folder / "texts.parquet"
    base = ["my parcel has not arrived and the delivery is late", "the invoice shows a wrong amount", "I cannot log in to my account"]
    items = base + [b + "!" for b in base[:2]] + ["the weather is nice today", "please send me a new password"]
    pq.write_table(pa.table({"id": pa.array(range(len(items)), pa.int64()), "text": items}), texts)
    r, t = job("neardup", "similar_job.py", {"task": "near_duplicates", "data_path": str(texts), "cache_dir": str(folder / "cache"),
                                             "model": "minilm-l6-v2", "threshold": 0.95})
    g = dict(zip(t["id"], t["near_dup_group"]))
    assert g[0] is not None and g[0] == g[3] and g[1] is not None and g[1] == g[4] and g[5] is None, g
    out.append(f"near-duplicates: {r['groups']} groups, the reworded texts joined")
    log = folder / "log.parquet"
    messages = [f"GET /cart took {i * 7 % 300} ms" for i in range(60)] + [f"User {i} logged in from 10.0.0.{i}" for i in range(40)] + ["Out of memory in worker 3"]
    pq.write_table(pa.table({"id": pa.array(range(len(messages)), pa.int64()), "text": messages}), log)
    r, t = job("logs", "log_job.py", {"data_path": str(log), "similarity": 0.4, "params": 4})
    assert r["templates"] == 3 and r["rare_templates"] >= 1, r
    out.append(f"Drain3 log templates: {r['templates']} templates in {r['rows']} messages, {r['rare_templates']} rare")
    return out


def check_model_folder() -> str:
    """Without EDA_TOOLS_ROOT the worker uses the pack's own models, never a fixed folder of some drive."""
    code = "import sys; sys.path.insert(0, sys.argv[1]); from eda_fm_worker import registry; print(registry.DEFAULT_MODELS_DIR)"
    env = {k: v for k, v in os.environ.items() if k.upper() != "EDA_TOOLS_ROOT"}
    p = subprocess.run([sys.executable, "-I", "-X", "utf8", "-c", code, str(pack / "python_fm_worker")], env=env, capture_output=True, text=True, timeout=60)
    assert p.returncode == 0 and Path(p.stdout.strip()) == pack / "models", f"model folder {p.stdout.strip()!r}, expected {pack / 'models'}: {p.stderr[-500:]}"
    return "without EDA_TOOLS_ROOT the models are looked for in the pack"


print("[smoke] " + check_model_folder(), flush=True)
print("[smoke] " + check_labels(), flush=True)
for t in ("regression", "classification"):
    print("[smoke] " + compare_models(t), flush=True)
print("[smoke] " + run_pipeline(), flush=True)
print("[smoke] " + search_help(), flush=True)
for line in discover_pack():
    print("[smoke] " + line, flush=True)
