"""Text grouping pipeline: clusters, keywords, cache, errors, cancellation (eda_label_worker/pipeline.py)."""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np
import pyarrow as pa
import pyarrow.parquet as pq
import pytest

from eda_label_worker import pipeline

FAMILIES = ["gearbox oil temperature high", "pitch motor blade fault", "grid voltage dip phase"]


def texts(n_per: int = 40) -> list[str]:
    return [f"{fam} {['alarm', 'warning', 'event', 'stop'][i % 4]} {i}" for fam in FAMILIES for i in range(n_per)]


class Counting:
    """Deterministic stand-in for MiniLM: hashed bag of words, L2-normalised; counts embedded texts."""

    def __init__(self):
        self.embedded = 0

    def __call__(self):
        from sklearn.feature_extraction.text import HashingVectorizer

        hv = HashingVectorizer(n_features=64, alternate_sign=False, norm="l2", token_pattern=r"[A-Za-z]+")

        def embed(batch):
            self.embedded += len(batch)
            return hv.transform(batch).toarray().astype("float32")

        return embed


def job(tmp_path: Path, rows: list[str | None], **extra) -> Path:
    data = tmp_path / "in.parquet"
    pq.write_table(pa.table({"id": pa.array(range(100, 100 + len(rows)), pa.int64()),
                             "text": pa.array(rows, pa.string())}), data)
    m = {"manifest_version": 1, "job_id": "t1", "data_path": str(data), "output_path": str(tmp_path / "out.parquet"),
         "cache_dir": str(tmp_path / "cache"), "threads": 2, **extra}
    path = tmp_path / "job.json"
    path.write_text(json.dumps(m), encoding="utf-8")
    return path


def result(path: Path) -> dict:
    return json.loads(path.with_name(path.name + ".result.json").read_text(encoding="utf-8"))


def test_three_families_become_three_clusters_with_their_keywords(tmp_path):
    rows = texts() + [None, "  "]  # blanks are dropped
    path = job(tmp_path, rows)
    assert pipeline.run_file(str(path), Counting()) == 0
    r = result(path)
    assert r["status"] == "ok" and r["rows"] == 120 and r["distinct_texts"] == 120
    assert len(r["clusters"]) == 3, r["clusters"]
    assert r["outlier_score"] == "exact"  # 120 texts: below the approximate threshold
    kw = [set(c["keywords"]) for c in r["clusters"]]
    for fam in FAMILIES:
        assert any(set(fam.split()) & k for k in kw), (fam, kw)
    out = pq.read_table(tmp_path / "out.parquet").to_pydict()
    assert sorted(out["id"]) == list(range(100, 220))
    assert set(out) == {"id", "x", "y", "cluster", "outlier"}
    # every family lands in exactly one cluster
    by_id = dict(zip(out["id"], out["cluster"]))
    for f in range(3):
        assert len({by_id[100 + f * 40 + i] for i in range(40)}) == 1
    assert sum(c["rows"] for c in r["clusters"]) + r["noise_rows"] == 120
    assert all(len(c["example_ids"]) >= 1 for c in r["clusters"])


def test_dbscan_groups_the_families_too(tmp_path):
    """v1.4 S3: DBSCAN (eps at the k-distance knee of the 10-D map) as the other way to group texts."""
    path = job(tmp_path, texts(), cluster_method="dbscan")
    assert pipeline.run_file(str(path), Counting()) == 0
    r = result(path)
    assert r["status"] == "ok" and r["cluster_method"] == "dbscan"
    assert len(r["clusters"]) == 3, r["clusters"]
    out = pq.read_table(tmp_path / "out.parquet").to_pydict()
    by_id = dict(zip(out["id"], out["cluster"]))
    for f in range(3):
        found = [by_id[100 + f * 40 + i] for i in range(40)]
        assert len({c for c in found if c >= 0}) == 1 and found.count(-1) <= 4
    (tmp_path / "bad").mkdir()
    bad = job(tmp_path / "bad", texts(), cluster_method="kmeans")
    assert pipeline.run_file(str(bad), Counting()) == 2
    assert "cluster_method" in result(bad)["error"]["message"]


def test_duplicate_texts_are_embedded_once_and_the_cache_is_reused(tmp_path):
    rows = texts(20) * 3
    emb = Counting()
    path = job(tmp_path, rows)
    assert pipeline.run_file(str(path), emb) == 0
    assert emb.embedded == 60 and result(path)["rows"] == 180 and result(path)["cache_hits"] == 0
    again = Counting()
    assert pipeline.run_file(str(path), again) == 0
    assert again.embedded == 0 and result(path)["cache_hits"] == 60
    more = Counting()
    path = job(tmp_path, rows + ["yaw drive slow"])
    assert pipeline.run_file(str(path), more) == 0
    assert more.embedded == 1


def test_too_few_distinct_texts_is_a_data_error(tmp_path):
    path = job(tmp_path, ["same text"] * 50)
    assert pipeline.run_file(str(path), Counting()) == pipeline.EXIT_DATA
    assert result(path)["error"]["kind"] == "too_few_texts"
    assert not (tmp_path / "out.parquet").exists()


def test_bad_manifest_is_rejected_before_any_work(tmp_path):
    path = job(tmp_path, texts(), sql="drop table x")
    assert pipeline.run_file(str(path), Counting()) == pipeline.EXIT_BAD_INPUT
    assert result(path)["error"]["kind"] == "invalid_manifest"
    path = job(tmp_path, texts(), model="some/other-model")
    assert pipeline.run_file(str(path), Counting()) == pipeline.EXIT_BAD_INPUT
    path = job(tmp_path, texts(), outlier_score="fast")
    assert pipeline.run_file(str(path), Counting()) == pipeline.EXIT_BAD_INPUT


def test_cancelled_job_leaves_no_result(tmp_path):
    cancel = tmp_path / "cancel"
    cancel.write_text("1")
    path = job(tmp_path, texts(), cancel_file=str(cancel))
    assert pipeline.run_file(str(path), Counting()) == pipeline.EXIT_CANCELLED
    assert not path.with_name(path.name + ".result.json").exists()
    assert not (tmp_path / "out.parquet").exists()


def _minilm_present() -> bool:
    import sys

    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "python_fm_worker"))
    try:
        from eda_fm_worker import registry

        registry.resolve("minilm-l6-v2")
        registry.resolve("minilm-l6-v2-onnx")
        return True
    except Exception:  # noqa: BLE001 - model folder not fetched on this PC
        return False


@pytest.mark.skipif(not _minilm_present(), reason="MiniLM not fetched (install_dependencies.ps1 -Stage models)")
def test_minilm_end_to_end(tmp_path):
    path = job(tmp_path, texts(15))
    assert pipeline.run_file(str(path)) == 0
    r = result(path)
    assert r["model"] == "minilm-l6-v2" and r["rows"] == 45 and len(r["clusters"]) >= 2
    out = pq.read_table(tmp_path / "out.parquet")
    assert np.isfinite(out.column("x").to_numpy()).all()


@pytest.mark.skipif(not _minilm_present(), reason="MiniLM not fetched (install_dependencies.ps1 -Stage models)")
def test_onnx_embeddings_match_pytorch():
    """The worker's ONNX Runtime embeddings equal PyTorch's, so old caches and saved groups stay valid."""
    import numpy as np
    import torch
    from eda_fm_worker import registry
    from eda_label_worker.pipeline import minilm_embedder
    from transformers import AutoModel, AutoTokenizer

    texts = ["gear oil leak", "Pitch motor fault, axis 2", "", "Überdrehzahl 12.5 rpm!", "yaw " * 300, "x"] * 15  # over one batch
    folder = registry.resolve("minilm-l6-v2")
    tok, model = AutoTokenizer.from_pretrained(folder), AutoModel.from_pretrained(folder).eval()
    with torch.inference_mode():
        enc = tok(texts, padding=True, truncation=True, max_length=128, return_tensors="pt")
        h = model(**enc).last_hidden_state
        mask = enc["attention_mask"].unsqueeze(-1).to(h.dtype)
        want = torch.nn.functional.normalize((h * mask).sum(1) / mask.sum(1).clamp(min=1e-9), dim=-1).numpy()
    got = minilm_embedder("minilm-l6-v2", 4)(texts)
    assert got.shape == want.shape == (90, 384) and got.dtype == np.float32
    assert np.abs(got - want).max() < 1e-5


def test_entry_point_runs_isolated_as_the_app_starts_it(tmp_path):
    """The app runs `python -I -X utf8 label_job.py <manifest>`; -I drops the script folder from sys.path."""
    import subprocess
    import sys

    script = Path(__file__).resolve().parents[1] / "label_job.py"
    manifest = tmp_path / "m.json"
    rc = subprocess.run([sys.executable, "-I", "-X", "utf8", str(script), str(manifest)], capture_output=True).returncode
    assert rc == pipeline.EXIT_BAD_INPUT
    assert json.loads((tmp_path / "m.json.result.json").read_text(encoding="utf-8"))["error"]["kind"] == "missing_manifest"


def test_outlier_score_from_the_umap_graph_ranks_like_the_exact_one():
    """Test week T2: from 4096 rows the outlier score comes from the 10-D fit's own kNN graph."""
    from scipy.stats import spearmanr
    from sklearn.neighbors import NearestNeighbors

    rng = np.random.default_rng(7)
    centres = rng.normal(size=(8, 32))
    emb = (centres[rng.integers(0, 8, 5000)] + 0.3 * rng.normal(size=(5000, 32))).astype("float32")
    emb[:20] = rng.normal(size=(20, 32)) * 3  # far from every group
    _, _, score, how = pipeline.group(emb, seed=42, min_cluster_size=None, threads=2)
    assert how == "approximate"
    dist, _ = NearestNeighbors(n_neighbors=11, metric="cosine").fit(emb).kneighbors(emb)
    exact = dist[:, 1:].mean(1)
    assert spearmanr(score, exact).statistic > 0.99
    top = set(np.argsort(-score)[:50])
    assert len(top & set(np.argsort(-exact)[:50])) >= 45
    # QUESTIONS #69: exact stays available as a setting
    _, _, forced, how = pipeline.group(emb, seed=42, min_cluster_size=None, threads=2, exact=True)
    assert how == "exact"
    np.testing.assert_allclose(forced, exact, rtol=1e-5, atol=1e-6)
