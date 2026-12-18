"""Similar texts (v1.2 U4d/e): near-duplicate groups at a threshold, search by text or by row, errors."""
from __future__ import annotations

import json
from pathlib import Path

import pyarrow as pa
import pyarrow.parquet as pq
import pytest

from eda_label_worker import similar
from test_pipeline import Counting

TEXTS = (["my parcel has not arrived yet"] * 3 + ["my parcel has not arrived yet!", "parcel has not arrived yet my"]
         + ["the invoice amount is wrong", "the invoice amount is wrong"]
         + ["password reset link does not work", "reset password link does not work", None, "  ", "printer jams on page two"])


def job(tmp_path: Path, rows, **extra) -> Path:
    pq.write_table(pa.table({"id": pa.array(range(100, 100 + len(rows)), pa.int64()), "text": pa.array(rows, pa.string())}),
                   tmp_path / "in.parquet")
    m = {"manifest_version": 1, "job_id": "s1", "data_path": str(tmp_path / "in.parquet"), "output_path": str(tmp_path / "out.parquet"),
         "cache_dir": str(tmp_path / "cache"), "threads": 2, **extra}
    path = tmp_path / "job.json"
    path.write_text(json.dumps(m), encoding="utf-8")
    return path


def result(path: Path) -> dict:
    return json.loads(path.with_name(path.name + ".result.json").read_text(encoding="utf-8"))


def test_near_duplicates_group_distinct_texts_and_leave_exact_repeats_alone(tmp_path):
    path = job(tmp_path, TEXTS, task="near_duplicates")
    assert similar.run_file(str(path), Counting()) == 0
    r = result(path)
    assert r["status"] == "ok" and r["rows"] == 10 and r["distinct_texts"] == 7 and r["threshold"] == 0.95
    out = dict(zip(*pq.read_table(r["output_path"]).to_pydict().values()))
    # the bag of words ignores order and punctuation: 5 parcel rows (3 distinct texts) are group 1, the password pair group 2
    assert [out[100 + i] for i in range(5)] == [1] * 5
    assert out[107] == out[108] == 2
    assert out[105] is None and out[106] is None, "one text repeated exactly: the Repeated texts finding, not a near-duplicate"
    assert out[111] is None and 109 not in out and 110 not in out
    assert r["groups"] == 2 and r["grouped_rows"] == 7
    assert r["top"][0] == {"group": 1, "rows": 5, "distinct_texts": 3, "example_ids": [100, 103]}


def test_a_higher_threshold_links_fewer_texts(tmp_path):
    rows = ["alpha beta gamma delta", "alpha beta gamma epsilon", "alpha beta gamma delta"]
    path = job(tmp_path, rows, task="near_duplicates", threshold=0.7)
    assert similar.run_file(str(path), Counting()) == 0
    assert result(path)["groups"] == 1
    path = job(tmp_path, rows, task="near_duplicates", threshold=0.99)
    assert similar.run_file(str(path), Counting()) == 0
    assert result(path)["groups"] == 0


def test_search_by_typed_text_and_by_row(tmp_path):
    counting = Counting()
    path = job(tmp_path, TEXTS, task="search", query="where is my parcel", top_k=3)
    assert similar.run_file(str(path), counting) == 0
    hits = result(path)["hits"]
    assert len(hits) == 3 and all(h["id"] in range(100, 105) for h in hits)
    assert hits[0]["score"] >= hits[1]["score"] >= hits[2]["score"] > 0
    embedded = counting.embedded
    path = job(tmp_path, TEXTS, task="search", query_id=107, top_k=2)
    assert similar.run_file(str(path), counting) == 0
    hits = result(path)["hits"]
    assert hits[0]["id"] == 108 and hits[0]["score"] == pytest.approx(1.0, abs=1e-4), "the row itself is left out"
    assert counting.embedded == embedded, "the stored embeddings are reused"


@pytest.mark.parametrize("extra, kind", [({"task": "nope"}, "invalid_manifest"),
                                         ({"task": "near_duplicates", "threshold": 0.2}, "invalid_manifest"),
                                         ({"task": "search"}, "invalid_manifest"),
                                         ({"task": "search", "query_id": 109}, "no_query_text")])
def test_errors_are_clear(tmp_path, extra, kind):
    path = job(tmp_path, TEXTS, **extra)
    assert similar.run_file(str(path), Counting()) != 0
    assert result(path)["error"]["kind"] == kind
