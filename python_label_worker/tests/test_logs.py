"""Log templates (v1.2 U5): Drain3 templates, parameters, rare templates, errors."""
from __future__ import annotations

import json
from pathlib import Path

import pyarrow as pa
import pyarrow.parquet as pq

from eda_label_worker import logs

MESSAGES = ([f"Connection from 10.0.0.{i} closed after {i * 3} ms" for i in range(1, 9)]
            + [f"User u{i} logged in" for i in range(1, 6)]
            + ["Disk /dev/sda1 is full", None, "  "])


def job(tmp_path: Path, rows, **extra) -> Path:
    pq.write_table(pa.table({"id": pa.array(range(100, 100 + len(rows)), pa.int64()), "text": pa.array(rows, pa.string())}),
                   tmp_path / "in.parquet")
    m = {"manifest_version": 1, "job_id": "l1", "data_path": str(tmp_path / "in.parquet"), "output_path": str(tmp_path / "out.parquet"), **extra}
    path = tmp_path / "job.json"
    path.write_text(json.dumps(m), encoding="utf-8")
    return path


def result(path: Path) -> dict:
    return json.loads(path.with_name(path.name + ".result.json").read_text(encoding="utf-8"))


def test_templates_numbered_by_rows_with_their_parameters(tmp_path):
    path = job(tmp_path, MESSAGES)
    assert logs.run_file(str(path)) == 0
    r = result(path)
    assert r["status"] == "ok" and r["rows"] == 14 and r["templates"] == 3
    assert [t["template"] for t in r["top"]] == ["Connection from <*> closed after <*> ms", "User <*> logged in", "Disk /dev/sda1 is full"]
    assert [t["rows"] for t in r["top"]] == [8, 5, 1]
    out = pq.read_table(r["output_path"]).to_pydict()
    assert out["id"] == list(range(100, 114))  # the empty messages are left out (NULL after the join)
    assert out["template_id"][:8] == [1] * 8 and out["template_id"][8:13] == [2] * 5 and out["template_id"][13] == 3
    assert (out["param_1"][0], out["param_2"][0]) == ("10.0.0.1", "3")
    assert out["param_1"][12] == "u5" and out["param_2"][12] is None
    assert out["param_1"][13] is None and set(out) == {"id", "template_id", "template", "param_1", "param_2", "param_3", "param_4"}


def test_rare_templates_are_the_smallest(tmp_path):
    path = job(tmp_path, MESSAGES, params=1)
    assert logs.run_file(str(path)) == 0
    r = result(path)
    assert r["rare_rows"] == 2 and r["rare_templates"] == 1
    assert r["rare"] == [{"template_id": 3, "template": "Disk /dev/sda1 is full", "rows": 1, "example_id": 113}]
    assert set(pq.read_table(r["output_path"]).column_names) == {"id", "template_id", "template", "param_1"}


def test_bad_manifest_and_empty_column(tmp_path):
    path = job(tmp_path, MESSAGES, similarity=0.95)
    assert logs.run_file(str(path)) == 2
    assert result(path)["error"]["kind"] == "invalid_manifest"
    path = job(tmp_path, [None, " "])
    assert logs.run_file(str(path)) != 0
    assert result(path)["error"]["kind"] == "too_few_texts"


def test_vendored_drain3_is_the_unmodified_release():
    import hashlib

    vendor = Path(logs.__file__).resolve().parent / "_vendor" / "drain3"
    assert (vendor / "LICENSE.txt").read_text(encoding="utf-8").startswith("MIT License")
    assert logs.drain_class().__module__ == "drain3.drain"
    release = {"drain.py": "d594c6fbc9c281cefe8463718dcbd7b6b2cca2682d74459d7be13d9f560f2c89",
               "simple_profiler.py": "908fcddb957b7cb8aaefcb8dc25b0c7301fcde96bf657ccfc197c57fbabaf850"}  # drain3-0.9.11.tar.gz
    for name, sha in release.items():
        assert hashlib.sha256((vendor / name).read_bytes().replace(b"\r\n", b"\n")).hexdigest() == sha, name
