"""Label-issue check: planted wrong labels are found, nothing leaks across groups, errors are clear."""
from __future__ import annotations

import json
from pathlib import Path

import pyarrow as pa
import pyarrow.parquet as pq

from eda_label_worker import issues
from test_pipeline import Counting

FAMILIES = {"gearbox": "gearbox oil temperature high", "pitch": "pitch motor blade fault", "grid": "grid voltage dip phase"}


def rows(n_per: int = 40, wrong: int = 4):
    out = []
    for lab, fam in FAMILIES.items():
        for i in range(n_per):
            out.append((f"{fam} {['alarm', 'warning', 'event', 'stop'][i % 4]} {i}", lab))
    planted = list(range(0, wrong))  # the first rows are gearbox texts labelled "grid"
    for i in planted:
        out[i] = (out[i][0], "grid")
    return out, planted


def job(tmp_path: Path, data: list[tuple[str, str]], groups=None, **extra) -> Path:
    cols = {"id": pa.array(range(100, 100 + len(data)), pa.int64()),
            "text": pa.array([t for t, _ in data], pa.string()),
            "label": pa.array([l for _, l in data], pa.string())}
    if groups is not None:
        cols["group"] = pa.array(groups, pa.string())
    pq.write_table(pa.table(cols), tmp_path / "in.parquet")
    m = {"manifest_version": 1, "job_id": "i1", "data_path": str(tmp_path / "in.parquet"),
         "output_path": str(tmp_path / "out.parquet"), "cache_dir": str(tmp_path / "cache"), "threads": 2, **extra}
    path = tmp_path / "job.json"
    path.write_text(json.dumps(m), encoding="utf-8")
    return path


def result(path: Path) -> dict:
    return json.loads(path.with_name(path.name + ".result.json").read_text(encoding="utf-8"))


def test_planted_wrong_labels_are_found_and_the_right_label_is_suggested(tmp_path):
    data, planted = rows()
    path = job(tmp_path, data)
    assert issues.run_file(str(path), Counting()) == 0
    r = result(path)
    assert r["status"] == "ok" and r["checked_rows"] == 120 and r["labels"] == ["gearbox", "grid", "pitch"]
    out = pq.read_table(r["output_path"]).to_pydict()
    flagged = {i - 100 for i, f in zip(out["id"], out["issue"]) if f}
    assert set(planted) <= flagged, (planted, flagged)
    assert len(flagged) <= len(planted) + 3  # a clean set is not flagged wholesale
    by_id = dict(zip(out["id"], out["suggested"]))
    assert all(by_id[100 + i] == "gearbox" for i in planted)
    quality = dict(zip(out["id"], out["quality"]))
    assert max(quality[100 + i] for i in planted) < min(v for k, v in quality.items() if k - 100 not in flagged)


def test_clean_labels_give_no_or_almost_no_issues(tmp_path):
    data, _ = rows(wrong=0)
    path = job(tmp_path, data)
    assert issues.run_file(str(path), Counting()) == 0
    assert result(path)["issues"] <= 1


def test_groups_hold_out_whole_groups(tmp_path):
    data, _ = rows()
    groups = [f"g{i % 10}" for i in range(len(data))]
    path = job(tmp_path, data, groups=groups)
    assert issues.run_file(str(path), Counting()) == 0
    assert result(path)["folds_by_group"] is True


def test_rare_classes_are_skipped_and_reported(tmp_path):
    data, _ = rows()
    data.append(("something else entirely", "rare"))
    path = job(tmp_path, data)
    assert issues.run_file(str(path), Counting()) == 0
    r = result(path)
    assert r["skipped_rows"] == 1 and "rare" not in r["labels"]


def test_too_few_labelled_rows_is_a_clear_error(tmp_path):
    data, _ = rows(n_per=5)
    path = job(tmp_path, data[:12])
    assert issues.run_file(str(path), Counting()) == 3
    assert result(path)["error"]["kind"] == "too_few_labels"


def test_same_result_twice(tmp_path):
    data, _ = rows()
    path = job(tmp_path, data)
    issues.run_file(str(path), Counting())
    a = pq.read_table(tmp_path / "out.parquet").to_pydict()
    issues.run_file(str(path), Counting())
    assert a == pq.read_table(tmp_path / "out.parquet").to_pydict()


def test_bad_manifest(tmp_path):
    path = tmp_path / "job.json"
    path.write_text(json.dumps({"data_path": "x", "output_path": "y", "cache_dir": "z", "folds": 1}), encoding="utf-8")
    assert issues.run_file(str(path)) == 2
