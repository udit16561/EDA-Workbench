"""Pipeline cards (AI week part 3, W3b): the job runs every candidate with the card's validation, fits
everything inside the folds, holds out rows before fitting, never mixes training and test rows, and gives
the same numbers twice."""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np
import pyarrow as pa
import pyarrow.parquet as pq
import pytest

from eda_worker import pipeline_core as core
from eda_worker.job import run_job_file

CONFIRMED = ["target", "task", "time", "groups", "validation"]


def card(task="regression", kind="random", splitter="KFold", folds=3, gap=0, metrics=None, steps=None, candidates=None, budget="quick", trials=0):
    return {
        "schema_version": 1, "task": task, "budget": budget, "inputs": [], "dropped": [],
        "steps": steps or [],
        "candidates": candidates or [{"id": "dummy", "available": True}, {"id": "linear", "available": True},
                                     {"id": "random_forest", "available": True}, {"id": "hist_gradient_boosting", "available": True}],
        "validation": {"kind": kind, "splitter": splitter, "folds": folds, "gap": gap, "holdout_share": 0.2},
        "metrics": metrics or (["mae", "rmse", "mape_safe"] if task == "regression" else ["balanced_accuracy", "f1_macro", "roc_auc"]),
        "warnings": [], "row_limit": 20000, "memory_mb": 1536, "time_limit_s": 300, "tuning_trials": trials, "seed": 7,
    }


INPUTS = [{"column": "f0", "name": "x", "type": "number"}, {"column": "f1", "name": "city", "type": "category"},
          {"column": "f2", "name": "note", "type": "text"}]
STEPS = [{"stage": "imputation", "kind": "median", "columns": ["x"], "params": {}},
         {"stage": "imputation", "kind": "missing_indicator", "columns": ["x"], "params": {}},
         {"stage": "encoding", "kind": "one_hot", "columns": ["city"], "params": {}},
         {"stage": "features", "kind": "tfidf", "columns": ["note"], "params": {"max_features": "200"}},
         {"stage": "explainability", "kind": "permutation_importance", "columns": [], "params": {"repeats": "3"}}]


def data(n=600, task="regression", time=False, group=False):
    rng = np.random.default_rng(3)
    x = rng.normal(0, 1, n)
    city = rng.choice(["a", "b", "c"], n)
    note = np.array([("late delivery" if c == "b" else "fine") + f" {i % 7}" for i, c in enumerate(city)])
    signal = 3 * x + 2.0 * (city == "b") + rng.normal(0, 0.5, n)
    d = {"y": signal if task == "regression" else np.where(signal > 0.5, "yes", "no"),
         "f0": pa.array(x, mask=rng.random(n) < 0.05), "f1": city, "f2": note}
    if time:
        d["t"] = np.arange(n, dtype=np.int64) * 3_600_000_000
    if group:
        d["g"] = np.array([f"m{i % 6}" for i in range(n)])
    return d


def run(tmp: Path, d: dict, c: dict, inputs=INPUTS, **changes):
    pq.write_table(pa.table(d), tmp / "data.parquet")
    m = {"manifest_version": 1, "kind": "pipeline", "job_id": "p1", "data_path": str(tmp / "data.parquet"), "inputs": inputs,
         "confirmed": CONFIRMED, "card": c, "result_path": str(tmp / "result.json")}
    m.update(changes)
    (tmp / "m.json").write_text(json.dumps(m), encoding="utf-8")
    code = run_job_file(str(tmp / "m.json"))
    return code, json.loads((tmp / "result.json").read_text(encoding="utf-8"))


def test_regression_with_random_folds_and_a_holdout(tmp_path):
    code, r = run(tmp_path, data(), card(steps=STEPS))
    assert code == 0, r
    p = r["pipeline"]
    assert p["holdout_rows"] == 120 and p["model_rows"] == 480
    ids = [m["model"] for m in p["models"]]
    assert ids == ["dummy", "linear", "random_forest", "hist_gradient_boosting"]
    dummy = p["models"][0]["mean"]
    assert all(m["mean"] < dummy for m in p["models"][1:]), "every model beats the baseline (MAE)"
    assert p["chosen"] != "dummy"
    assert p["holdout"]["mae"] < dummy
    assert all(f["shared_rows"] == 0 for f in p["folds"])
    assert p["importances"][0]["input"] == "x", p["importances"]
    assert "x__lag1" not in p["features"]


def test_classification_imbalanced_metrics(tmp_path):
    c = card(task="classification", splitter="StratifiedKFold", metrics=["average_precision", "f1_macro", "balanced_accuracy"], steps=STEPS)
    code, r = run(tmp_path, data(task="classification"), c)
    assert code == 0, r
    p = r["pipeline"]
    assert p["metric"] == "average_precision"
    best = max(m["mean"] for m in p["models"])
    assert best > 0.8
    assert 0 <= p["holdout"]["average_precision"] <= 1


def test_time_order_lags_and_seasonal_naive(tmp_path):
    steps = STEPS + [{"stage": "features", "kind": "lags", "columns": ["x"], "params": {"lags": "1,2", "time": "ts"}},
                     {"stage": "features", "kind": "rolling_mean", "columns": ["x"], "params": {"windows": "3", "time": "ts"}}]
    cands = [{"id": "dummy", "available": True}, {"id": "seasonal_naive", "available": True}, {"id": "linear", "available": True}]
    c = card(kind="chronological", splitter="TimeSeriesSplit", gap=2, steps=steps, candidates=cands)
    code, r = run(tmp_path, data(time=True), c)
    assert code == 0, r
    p = r["pipeline"]
    assert {"x__lag1", "x__lag2", "x__mean3"} <= set(p["features"])
    assert [m["model"] for m in p["models"]] == ["dummy", "seasonal_naive", "linear"]
    assert all(f["train_rows_not_before_test"] == 0 for f in p["folds"]), "training rows always before the test rows"


def test_groups_never_on_both_sides(tmp_path):
    c = card(kind="group", splitter="GroupKFold", steps=STEPS)
    code, r = run(tmp_path, data(group=True), c)
    assert code == 0, r
    assert all(f["shared_groups"] == 0 for f in r["pipeline"]["folds"])


def test_the_card_must_fit_the_data_and_be_confirmed(tmp_path):
    code, r = run(tmp_path, data(time=True), card())  # time column, random validation
    assert code != 0 and r["error"]["kind"] == "invalid_split"
    code, r = run(tmp_path, data(), card(), confirmed=["target"])
    assert code != 0 and r["error"]["kind"] == "not_confirmed"
    bad = [dict(INPUTS[0], column="y")]
    code, r = run(tmp_path, data(), card(), inputs=bad)
    assert code != 0 and r["error"]["kind"] == "leakage"


def test_drops_and_unavailable_models_and_target_encoding(tmp_path):
    c = card(steps=[{"stage": "encoding", "kind": "target_encoding_cv", "columns": ["city"], "params": {}},
                    {"stage": "encoding", "kind": "frequency", "columns": ["city"], "params": {}}],
             candidates=[{"id": "dummy", "available": True}, {"id": "lightgbm", "available": False}, {"id": "linear", "available": True}])
    c["dropped"] = ["note"]
    code, r = run(tmp_path, data(), c)
    assert code == 0, r
    p = r["pipeline"]
    assert "note" not in p["features"]
    assert p["skipped"] == [{"model": "lightgbm", "reason": "library not installed"}]


def test_thorough_tunes_inside_the_folds_only(tmp_path):
    c = card(budget="thorough", trials=3, steps=STEPS, candidates=[{"id": "dummy", "available": True}, {"id": "random_forest", "available": True}])
    code, r = run(tmp_path, data(), c)
    assert code == 0, r
    rf = r["pipeline"]["models"][1]
    assert rf["trials"] == 3
    assert set(rf["params"]) <= {"max_depth", "min_samples_leaf"}


def test_same_card_same_numbers(tmp_path):
    d = data()
    (tmp_path / "a").mkdir()
    (tmp_path / "b").mkdir()
    _, r1 = run(tmp_path / "a", d, card(steps=STEPS))
    _, r2 = run(tmp_path / "b", d, card(steps=STEPS))
    for a, b in zip(r1["pipeline"]["models"], r2["pipeline"]["models"]):
        assert a["test"] == b["test"]
    assert r1["pipeline"]["holdout"] == r2["pipeline"]["holdout"]


def test_core_runs_without_the_worker(tmp_path):
    """The exported script uses pipeline_core alone."""
    d = data()
    pq.write_table(pa.table(d), tmp_path / "d.parquet")
    out = core.run(core.load_parquet(str(tmp_path / "d.parquet")), INPUTS, card(steps=STEPS))
    assert out["models"][0]["model"] == "dummy"


def test_cancel(tmp_path):
    (tmp_path / "cancel").write_text("x")
    code, r = run(tmp_path, data(), card(), cancel_file=str(tmp_path / "cancel"))
    assert r["error"]["kind"] == "cancelled"
