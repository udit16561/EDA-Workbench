"""Spike A helpers (scripts/spikes/tier1_spike.py): period rule, scoring, fault visibility, no leakage."""
from __future__ import annotations

import importlib.util
from pathlib import Path

import numpy as np

SPIKE = Path(__file__).resolve().parents[2] / "scripts" / "spikes" / "tier1_spike.py"
spec = importlib.util.spec_from_file_location("tier1_spike", SPIKE)
ts = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ts)


def _series(n=ts.DAYS * ts.STEPS_PER_DAY, seed=0):
    t = np.arange(n)
    rng = np.random.default_rng(seed)
    return np.clip(1500 + 1200 * np.sin(2 * np.pi * t / 144) + 50 * rng.normal(size=n), 0, 3000)


def test_runs_above_needs_min_run_consecutive_points():
    z = np.zeros(20)
    z[3:5] = 9      # 2 points: too short
    z[10:14] = -9   # 4 points: a period (sign does not matter)
    assert ts.runs_above(z) == [(10, 14)]


def test_robust_z_ignores_a_few_outliers():
    x = np.r_[np.random.default_rng(1).normal(size=500), [50, 60]]
    z = ts.robust_z(x)
    assert abs(np.median(z[:500])) < 0.2 and z[-1] > 20


def test_scoring_counts_hits_per_fault_and_false_periods():
    n = {1: 4320}
    truth = {1: [{"kind": "stuck_sensor", "start": 3000, "end": 3036}, {"kind": "power_drop", "start": 4000, "end": 4048}]}
    off = 4320 - ts.AD_WINDOW
    det = {"1": [(3010 - off, 3020 - off), (3500 - off, 3510 - off)]}
    s = ts.score_detections(det, truth, n)
    assert (s["hits"], s["faults"], s["false_periods"]) == (1, 2, 1)
    assert s["by_kind"] == {"stuck_sensor": "1/1", "power_drop": "0/1"}


def test_injected_faults_are_inside_the_ad_window_visible_and_disjoint():
    series = {t: _series(seed=t) for t in range(1, 6)}
    faulted, truth = ts.inject_faults(series)
    for tid, faults in truth.items():
        n = len(series[tid])
        spans = sorted((f["start"], f["end"]) for f in faults)
        assert spans[0][0] >= n - ts.AD_WINDOW and spans[-1][1] <= n
        assert all(a[1] <= b[0] for a, b in zip(spans, spans[1:])), "faults overlap"
        diff = faulted[tid] != series[tid]
        outside = np.ones(n, bool)
        for a, b in spans:
            outside[a:b] = False
            assert diff[a:b].mean() > 0.4, "fault is not visible in the data"
        assert not diff[outside].any(), "the copy changed outside the fault ranges"


def test_xgboost_seasonal_feature_is_the_value_one_day_before_each_target():
    y = np.arange(4000, dtype=float)
    o = 3500
    X = ts._xgb_features(y[:o], o, range(1, ts.HORIZON + 1))
    targets = o + np.arange(ts.HORIZON)          # actual = y[o:o+H]
    assert np.array_equal(X[:, 0], y[targets - ts.SEASON])
    assert np.all(X[:, 1] == y[o - 1])            # last observed value, nothing after the origin


def test_xgboost_training_never_sees_the_evaluation_windows():
    y = _series()
    seen = []
    orig = ts._xgb_features

    def spy(history, origin_step, hs):
        seen.append(len(history))
        return orig(history, origin_step, hs)

    ts._xgb_features = spy
    try:
        ts._fit_xgboost({1: y}, threads=1)
    finally:
        ts._xgb_features = orig
    first_eval = len(y) - ts.AD_WINDOW            # AD window starts before the forecast window
    assert max(seen) + ts.HORIZON <= first_eval  # last training target ends before evaluation starts
    assert ts.fc_origins(len(y))[0] >= first_eval


def test_origins_fit_the_series_and_cover_the_windows():
    n = ts.DAYS * ts.STEPS_PER_DAY
    fo = ts.fc_origins(n)
    assert len(fo) == ts.FC_ORIGINS and fo[0] == n - ts.FC_WINDOW and fo[-1] + ts.HORIZON <= n
    ao = ts.ad_origins(n)
    assert ao[0] == n - ts.AD_WINDOW and ao[-1] + ts.HORIZON == n
    assert min(fo[0], ao[0]) >= ts.CHRONOS_CONTEXT  # every context is complete


def test_step_auc_is_1_for_a_perfect_score_and_half_for_noise():
    n = {1: 4320}
    off = 4320 - ts.AD_WINDOW
    truth = {1: [{"kind": "x", "start": off + 100, "end": off + 136}]}
    perfect = np.zeros(ts.AD_WINDOW)
    perfect[100:136] = 5
    assert ts.step_auc({"1": perfect.tolist()}, truth, n) == 1.0
    flat = np.ones(ts.AD_WINDOW)
    assert ts.step_auc({"1": flat.tolist()}, truth, n) == 0.5  # ties count half


def test_ar1_dataset_is_autocorrelated_with_outage_blocks():
    series, events = ts.make_ar1_series(turbines=2, days=30, seed=3)
    y = series[1]
    assert len(y) == 30 * ts.STEPS_PER_DAY and y.min() >= 0 and y.max() <= 3100
    d = np.diff(y[~events[1]])
    lag1 = np.corrcoef(y[:-1], y[1:])[0, 1]
    assert lag1 > 0.9, lag1                     # the generator's iid noise gives far less
    ev = events[1].astype(int)
    starts = np.flatnonzero(np.diff(np.r_[0, ev]) == 1)
    ends = np.flatnonzero(np.diff(np.r_[ev, 0]) == -1)
    assert len(starts) >= 1 and np.all(ends - starts + 1 >= 6)  # outages last at least 1 h
    assert np.all(y[events[1]] == 0.0)
    assert np.isfinite(d).all()


def test_faults_can_be_placed_on_the_ar1_dataset_used_by_the_spike():
    series, _ = ts.make_ar1_series()  # the exact dataset of the spike run (seed 42)
    faulted, truth = ts.inject_faults(series)
    for tid, faults in truth.items():
        kinds = [f["kind"] for f in faults]
        assert kinds == ["stuck_sensor", "curtailment_block", "power_drop"], tid
        spans = sorted((f["start"], f["end"]) for f in faults)
        assert all(a[1] <= b[0] for a, b in zip(spans, spans[1:])), tid
        assert faults[1]["share_above_cap"] >= 0.3 and faults[2]["clean_mean_kw"] >= 400
