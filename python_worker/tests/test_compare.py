"""Model comparison (roadmap 1.3b): the five confirmations, how the folds are built (time, groups, both), what is
learned from which rows, the measured audit, and wrong or leaking inputs. Runs through run_job_file, so every
result is also checked against its schema."""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np
import pyarrow as pa
import pyarrow.parquet as pq
import pytest

from eda_worker import compare
from eda_worker.job import JobError, run_job_file
from schema_check import errors

SCHEMA = json.loads((Path(__file__).resolve().parents[2] / "schemas" / "worker_compare_result.schema.json")
                    .read_text(encoding="utf-8"))
ALL = list(compare.CONFIRMATIONS)
INPUTS = [{"column": "f0", "type": "number"}, {"column": "f1", "type": "category"}]


def make_data(n: int = 600, time: bool = False, group: bool = False, task: str = "regression") -> dict:
    rng = np.random.default_rng(3)
    f0 = rng.normal(0, 1, n)
    f1 = rng.choice(["a", "b", "c"], n)
    signal = 3 * f0 + 2.0 * (f1 == "b") + rng.normal(0, 0.5, n)
    d = {"y": signal if task == "regression" else np.where(signal > 0.5, "yes", "no"),
         "f0": pa.array(f0, mask=rng.random(n) < 0.05), "f1": pa.array(f1, mask=rng.random(n) < 0.05)}
    if time:
        d["t"] = rng.permutation(np.arange(n) // 6) * 60_000_000  # six rows share every timestamp, in any order
    if group:
        d["g"] = np.array([f"m{i % 6}" for i in range(n)])
    return d


def run(tmp: Path, data: dict, **changes):
    pq.write_table(pa.table(data), tmp / "data.parquet")
    manifest = {"manifest_version": 1, "kind": "compare", "job_id": "cmp", "data_path": str(tmp / "data.parquet"),
                "task": "regression", "inputs": INPUTS, "confirmed": ALL,
                "validation": compare.VALIDATIONS["t" in data, "g" in data], "folds": 5, "seed": 42, **changes}
    path = tmp / "manifest.json"
    path.write_text(json.dumps(manifest), encoding="utf-8")
    code = run_job_file(str(path))
    result = json.loads((tmp / "manifest.json.result.json").read_text(encoding="utf-8"))
    assert errors(result, SCHEMA) == []
    assert code == result["exit_code"]
    return result


@pytest.mark.parametrize("task", ["regression", "classification"])
@pytest.mark.parametrize("time, group", [(False, False), (True, False), (False, True), (True, True)])
def test_every_task_and_validation(tmp_path, task, time, group):
    res = run(tmp_path, make_data(time=time, group=group, task=task), task=task)
    assert res["status"] == "ok", res.get("error")
    c = res["comparison"]
    assert [m["name"] for m in c["models"]] == list(compare.MODELS)
    assert len(c["folds"]) == 5 and not c["skipped"]
    for m in c["models"]:
        assert len(m["test"]) == len(m["train"]) == 5
    sign = 1 if c["higher_is_better"] else -1
    means = {m["name"]: sign * np.mean([f[c["metric"]] for f in m["test"]]) for m in c["models"]}
    assert min(means[n] for n in compare.MODELS[1:]) > means["baseline"]
    for f in c["folds"]:
        assert f["shared_rows"] == 0
        assert ("shared_groups" in f) == group and ("train_until" in f) == time
        if time:
            assert int(f["train_until"]) < int(f["test_from"]) and f["train_rows_not_before_test"] == 0
        if group:
            assert f["shared_groups"] == 0 and f["test_groups"] >= 1


@pytest.mark.parametrize("missing", ALL)
def test_refuses_without_every_confirmation(tmp_path, missing):
    res = run(tmp_path, make_data(), confirmed=[c for c in ALL if c != missing])
    assert (res["exit_code"], res["error"]["kind"]) == (2, "not_confirmed")
    assert missing in res["error"]["message"]


@pytest.mark.parametrize("time, group, asked", [(True, False, "random"), (False, True, "random"), (True, True, "group"),
                                                (True, True, "chronological"), (False, False, "chronological")])
def test_refuses_a_validation_that_does_not_fit_the_data(tmp_path, time, group, asked):
    res = run(tmp_path, make_data(time=time, group=group), validation=asked)
    assert (res["exit_code"], res["error"]["kind"]) == (3, "invalid_split")


@pytest.mark.parametrize("changes, kind", [
    ({"surprise": 1}, "invalid_manifest"), ({"folds": 1}, "invalid_manifest"), ({"folds": True}, "invalid_manifest"),
    ({"inputs": []}, "invalid_manifest"), ({"task": "clustering"}, "invalid_manifest"),
    ({"inputs": [{"column": "f0", "type": "number"}] * 2}, "invalid_manifest"),
    ({"manifest_version": 2}, "unsupported_version"), ({"inputs": [{"column": "y", "type": "number"}]}, "leakage"),
    ({"inputs": [{"column": "zz", "type": "number"}]}, "unknown_column"),
    ({"inputs": [{"column": "f1", "type": "number"}]}, "no_features"),
])
def test_invalid_jobs(tmp_path, changes, kind):
    res = run(tmp_path, make_data(), **changes)
    assert res["status"] == "error" and res["error"]["kind"] == kind


def test_a_copy_of_the_target_is_refused(tmp_path):
    d = make_data()
    d["f0"] = np.array(d["y"])
    assert run(tmp_path, d)["error"]["kind"] == "leakage"
    d = make_data(task="classification")
    d["f1"] = np.array(d["y"])
    assert run(tmp_path, d, task="classification")["error"]["kind"] == "leakage"
    d["f1"] = make_data()["f1"]
    d["f0"] = (np.array(d["y"]) == "yes").astype(float)  # the same classes written as 0 and 1
    assert run(tmp_path, d, task="classification")["error"]["kind"] == "leakage"


def test_an_input_that_gives_away_the_target_stands_out(tmp_path):
    d = make_data(task="classification")
    rng = np.random.default_rng(5)
    d["f2"] = np.where(d["y"] == "yes", 10.0, 0.0) + rng.random(600)  # nothing like a copy, but it separates the classes
    res = run(tmp_path, d, task="classification", inputs=[*INPUTS, {"column": "f2", "type": "number"}])
    scores = {s["column"]: s["score"] for s in res["comparison"]["single_inputs"]}
    assert scores["f2"] == 1.0 and scores["f0"] < 0.97 and scores["f1"] < 0.97
    assert res["comparison"]["single_input_metric"] == "balanced_accuracy"


def test_repeated_rows_are_counted(tmp_path):
    d = make_data(300)
    twice = {k: pa.concat_arrays([pa.array(v), pa.array(v)]) for k, v in d.items()}
    folds = run(tmp_path, twice)["comparison"]["folds"]
    assert sum(f["repeated_rows"] for f in folds) > 300  # most copies are on the other side
    assert all(f["repeated_rows"] == 0 for f in run(tmp_path, d)["comparison"]["folds"])


def test_chronological_folds_expand_and_never_split_a_timestamp():
    t = np.repeat(np.arange(40), 5)[np.random.default_rng(1).permutation(200)]
    y = np.zeros(200)
    before: set = set()
    for train, test in compare.make_folds("chronological", y, t, None, 4, 42, False):
        assert t[train].max() < t[test].min()
        assert before <= set(train)  # each fold trains on everything before its test block
        before = set(train) | set(test)
    assert len(before) == 200
    # One timestamp holds most of the rows: fewer folds, never a cut inside it.
    t = np.array([0] * 150 + list(range(1, 51)))
    folds = list(compare.make_folds("chronological", y, t, None, 4, 42, False))
    assert len(folds) == 1 and t[folds[0][0]].max() < t[folds[0][1]].min()
    assert list(compare.make_folds("chronological", y, np.zeros(200), None, 4, 42, False)) == []


def test_groups_stay_together_also_in_time():
    n = 240
    t, g, y = np.arange(n), np.arange(n) % 8, np.zeros(n)
    tested: set = set()
    for train, test in compare.make_folds("chronological_group", y, t, g, 4, 42, False):
        assert len(train) and len(test)
        assert t[train].max() < t[test].min()
        assert not set(g[train]) & set(g[test])
        tested |= set(g[test])
    assert tested == set(range(8))
    with pytest.raises(JobError, match="two groups"):
        list(compare.make_folds("group", y, None, np.zeros(n), 4, 42, False))
    assert len(list(compare.make_folds("group", y, None, g % 3, 5, 42, False))) == 3  # no more folds than groups


def test_preprocessing_learns_from_the_training_rows_only(tmp_path, monkeypatch):
    """Extreme values in the last block must not reach what the models of the earlier folds learned."""
    n = 600
    fitted = []
    original = compare.make_model

    def spy(name, *args):
        model = original(name, *args)
        fitted.append((name, model))
        return model

    monkeypatch.setattr(compare, "make_model", spy)
    d = make_data(n, time=True)
    d["t"] = np.arange(n) * 1_000_000
    f0 = np.random.default_rng(0).normal(0, 1, n)
    f0[500:] = 1e6
    f1 = np.array(["a", "b"] * (n // 2))
    f1[500:] = "new"
    d["f0"], d["f1"] = f0, f1
    res = run(tmp_path, d)
    assert res["status"] == "ok", res.get("error")
    linear = [m for name, m in fitted if name == "linear"]
    for i, model in enumerate(linear):
        rows = res["comparison"]["folds"][i]["train_rows"]
        prepare = model[0]
        assert prepare.named_transformers_["number"][0].statistics_[0] == pytest.approx(np.median(f0[:rows]))
        assert prepare.named_transformers_["number"][1].mean_[0] == pytest.approx(f0[:rows].mean())
        assert list(prepare.named_transformers_["category"].categories_[0]) == ["a", "b"]
    assert len(linear) == 5


def test_folds_that_cannot_be_tested_are_named(tmp_path):
    n = 600
    d = make_data(n, time=True, task="classification")
    d["t"] = np.arange(n) * 1_000_000
    d["y"] = np.array(["no"] * 150 + ["no", "yes", "other"] * 150)  # the first block has one class only
    res = run(tmp_path, d, task="classification")
    c = res["comparison"]
    assert [s["fold"] for s in c["skipped"]] == [1] and "one class" in c["skipped"][0]["reason"]
    assert [f["fold"] for f in c["folds"]] == [2, 3, 4, 5]
    d["y"] = np.array(["no"] * 500 + ["yes"] * 100)
    res = run(tmp_path, d, task="classification")
    assert res["error"]["kind"] == "invalid_split" and "fewer than two folds" in res["error"]["message"]


def test_classes_not_seen_in_training_are_counted(tmp_path):
    n = 600
    d = make_data(n, time=True, task="classification")
    d["t"] = np.arange(n) * 1_000_000
    d["y"] = np.array((["no", "yes"] * 250) + ["later"] * 100)
    res = run(tmp_path, d, task="classification")
    assert [f["unseen_class_rows"] for f in res["comparison"]["folds"]] == [0, 0, 0, 0, 100]


def test_empty_columns_bad_targets_and_few_rows(tmp_path):
    d = make_data()
    d["f0"] = pa.array([None] * 600, pa.float64())
    d["f1"] = pa.array([None] * 600, pa.string())
    assert run(tmp_path, d)["status"] == "ok"  # nothing to learn, but no crash
    d = make_data()
    d["f0"] = np.where(np.arange(600) % 7 == 0, np.inf, np.arange(600.0))
    assert run(tmp_path, d)["status"] == "ok"  # infinite counts as missing
    d["y"] = np.where(np.arange(600) == 3, np.nan, np.arange(600.0))
    assert run(tmp_path, d)["error"]["kind"] == "missing_values"
    assert run(tmp_path, make_data(task="classification"))["error"]["kind"] == "invalid_target"
    assert run(tmp_path, make_data(20))["error"]["kind"] == "invalid_split"


def test_the_same_job_gives_the_same_result(tmp_path):
    d = make_data(time=True, group=True)
    assert run(tmp_path, d)["comparison"] == run(tmp_path, d)["comparison"]


def test_cancel_file_stops_the_comparison(tmp_path):
    cancel = tmp_path / "cancel.request"
    cancel.touch()
    res = run(tmp_path, make_data(), cancel_file=str(cancel))
    assert (res["exit_code"], res["error"]["kind"]) == (6, "cancelled")


@pytest.mark.parametrize("shift, auc", [(0.0, 0.5), (1.0, 0.760), (2.0, 0.921)])
def test_two_classes_get_roc_auc_of_a_known_shift(tmp_path, shift, auc):
    # Adversarial validation of two datasets (drift): rows of A and B, label = which one. A mean shift of d
    # standard deviations can be told apart with AUC = Phi(d / sqrt(2)) at best; f1 is noise in both.
    rng = np.random.default_rng(11)
    n = 2000
    src = np.where(np.arange(n) < n // 2, "a", "b")
    d = {"y": src, "f0": rng.normal(0, 1, n) + shift * (src == "b"), "f1": rng.choice(["x", "y", "z"], n)}
    res = run(tmp_path, d, task="classification")["comparison"]
    linear = next(m for m in res["models"] if m["name"] == "linear")
    got = float(np.mean([s["roc_auc"] for s in linear["test"]]))
    assert abs(got - auc) < 0.04
    single = {s["column"]: s["roc_auc"] for s in res["single_inputs"]}
    assert single["f0"] > single["f1"] or shift == 0.0
    assert abs(single["f1"] - 0.5) < 0.08


def test_regression_and_several_classes_have_no_roc_auc(tmp_path):
    assert "roc_auc" not in run(tmp_path, make_data())["comparison"]["models"][1]["test"][0]
    d = make_data(task="classification")
    d["y"] = np.where(np.array(d["f0"].to_numpy(zero_copy_only=False)) > 0.5, "hi", np.where(d["y"] == "yes", "mid", "lo"))
    assert "roc_auc" not in run(tmp_path, d, task="classification")["comparison"]["models"][1]["test"][0]
