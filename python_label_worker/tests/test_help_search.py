"""Help retrieval (AI week part 5): ranking, the embedding cache, bad manifests, and with the real MiniLM
the questions of the Help acceptance set land on the right page of assets/help."""
from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

from eda_label_worker import help_search

ROOT = Path(__file__).resolve().parents[2]


class WordEmbedder:
    """Bag of words, hashed: enough to rank sections that share words with the query; counts its calls."""

    def __init__(self):
        self.texts = 0

    def __call__(self):
        def embed(batch):
            self.texts += len(batch)
            out = np.zeros((len(batch), 64), dtype="float32")
            for i, t in enumerate(batch):
                for w in t.lower().split():
                    out[i, hash(w.strip(".,?")) % 64] += 1
            return out / np.maximum(np.linalg.norm(out, axis=1, keepdims=True), 1e-12)
        return embed


SECTIONS = [{"id": "combine#join", "text": "Join datasets: merge two files by a key column"},
            {"id": "charts#add", "text": "Add a histogram or a time-series chart"},
            {"id": "stats#test", "text": "Run a statistical test on two groups"}]


def manifest(tmp_path: Path, **extra) -> dict:
    return {"manifest_version": 1, "query": "merge two files", "sections": SECTIONS, "cache_dir": str(tmp_path / "cache"), **extra}


def test_sections_are_ranked_by_similarity_and_cached(tmp_path):
    e = WordEmbedder()
    r = help_search.run(manifest(tmp_path, top_k=2), e)
    assert r["status"] == "ok" and [h["id"] for h in r["hits"]][0] == "combine#join"
    assert len(r["hits"]) == 2 and r["hits"][0]["score"] >= r["hits"][1]["score"]
    first = e.texts
    assert first == 4, "three sections and the query"
    r = help_search.run(manifest(tmp_path, query="add a chart"), e)
    assert r["cache_hits"] == 3 and e.texts == first + 1, "only the new query is embedded"
    assert r["hits"][0]["id"] == "charts#add"


@pytest.mark.parametrize("bad", [{"query": "  "}, {"sections": []}, {"sections": [{"id": 1, "text": "x"}]}, {"extra": 1},
                                 {"model": "bge"}, {"manifest_version": 2}])
def test_bad_manifest_is_refused(tmp_path, bad):
    with pytest.raises(help_search.JobError):
        help_search.run({**manifest(tmp_path), **bad}, WordEmbedder())


def test_result_file_is_written_and_errors_are_reported(tmp_path):
    path = tmp_path / "manifest.json"
    path.write_text(json.dumps(manifest(tmp_path, query="")), encoding="utf-8")
    assert help_search.run_file(str(path), WordEmbedder()) == 2
    assert json.loads((tmp_path / "manifest.json.result.json").read_text(encoding="utf-8"))["status"] == "error"


def _minilm_present() -> bool:
    sys.path.insert(0, str(ROOT / "python_fm_worker"))
    try:
        from eda_fm_worker import registry

        registry.resolve("minilm-l6-v2-onnx")
        return True
    except Exception:  # noqa: BLE001 - model folder not fetched on this PC
        return False


def help_sections() -> list[dict]:
    """The app's pages split at '## ' as src/assistant/Help.cpp does; the text includes the titles."""
    out = []
    for page in (ROOT / "assets" / "help" / "index.txt").read_text(encoding="utf-8").split():
        title, current = "", None
        for line in (ROOT / "assets" / "help" / page).read_text(encoding="utf-8").splitlines():
            if line.startswith("# "):
                title = line[2:].strip()
            elif line.startswith("## "):
                current = {"id": page[:-3] + "#" + line[3:].strip(), "text": f"{title}. {line[3:].strip()}."}
                out.append(current)
            elif current is not None and line.strip():
                current["text"] += " " + line.strip()
    return out


# the Help acceptance set: a question and the page that answers it; and one question no page answers
QUESTIONS = [("how do I merge two files?", "combine"), ("how can I combine monthly files into one table", "import"),
             ("what is the data health score", "audit"), ("is the difference between my groups significant", "statistics"),
             ("make a histogram", "charts"), ("replace -999 with missing values", "clean"),
             ("which model should I use to predict churn", "modelling"), ("find wrong labels in my tickets", "labels"),
             ("does my data leave the computer when I ask the assistant", "ai-assistant"), ("save a report as PDF", "report-and-settings")]


@pytest.mark.skipif(not _minilm_present(), reason="MiniLM not fetched (install_dependencies.ps1 -Stage models)")
def test_minilm_finds_the_page_that_answers_and_scores_off_topic_low(tmp_path):
    sections = help_sections()
    found = 0
    for q, page in QUESTIONS:
        r = help_search.run({"manifest_version": 1, "query": q, "sections": sections, "cache_dir": str(tmp_path), "top_k": 3})
        found += any(h["id"].startswith(page + "#") for h in r["hits"])
        assert r["hits"][0]["score"] >= 0.30, (q, r["hits"][0])  # kMinSemanticScore in src/assistant/Help.h
    assert found >= 9, f"{found}/10 questions have their page in the top 3"
    r = help_search.run({"manifest_version": 1, "query": "what is the capital of France", "sections": sections, "cache_dir": str(tmp_path)})
    assert r["hits"][0]["score"] < 0.30, r["hits"][0]


def test_entry_point_runs_isolated(tmp_path):
    path = tmp_path / "manifest.json"
    path.write_text(json.dumps({"manifest_version": 1, "query": "", "sections": SECTIONS, "cache_dir": str(tmp_path)}), encoding="utf-8")
    p = subprocess.run([sys.executable, "-I", "-X", "utf8", str(ROOT / "python_label_worker" / "help_job.py"), str(path)], capture_output=True)
    assert p.returncode == 2, p.stderr
    assert json.loads((tmp_path / "manifest.json.result.json").read_text(encoding="utf-8"))["error"]["kind"] == "invalid_manifest"
