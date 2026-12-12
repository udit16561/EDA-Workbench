"""Timestamp-safety and leakage rules, verified on small hand-checkable fixtures.

These pin down the rules the later feature/preprocessing/model phases must obey,
using the libraries installed in the worker environment (NumPy, scikit-learn,
imbalanced-learn, zoneinfo/tzdata). Perturbation tests are used for leakage:
changing data that must not influence a feature must leave the feature unchanged.
"""
from __future__ import annotations

from datetime import datetime, timedelta, timezone
from zoneinfo import ZoneInfo

import numpy as np
import pytest

TEN_MIN = np.timedelta64(10, "m")


# ---------------------------------------------------------------- helpers
def make_scada(n_steps: int = 48, turbines: int = 3, seed: int = 0):
    """Time-major SCADA-like arrays: ts (datetime64[m]), turbine id, value."""
    rng = np.random.default_rng(seed)
    t0 = np.datetime64("2024-01-01T00:00", "m")
    ts = np.repeat(t0 + np.arange(n_steps) * TEN_MIN, turbines)
    tid = np.tile(np.arange(1, turbines + 1), n_steps)
    x = rng.normal(size=ts.size) + tid * 100.0  # turbine level makes cross-turbine leakage obvious
    return ts, tid, x


def grouped_lag(ts, tid, x, lag: int = 1):
    """Lag within each turbine after sorting by (turbine, ts); first `lag` rows per turbine are NaN."""
    order = np.lexsort((ts, tid))
    out = np.full(x.shape, np.nan)
    xs, gs = x[order], tid[order]
    shifted = np.full(xs.shape, np.nan)
    shifted[lag:] = xs[:-lag]
    same = np.zeros(xs.shape, dtype=bool)
    same[lag:] = gs[lag:] == gs[:-lag]
    shifted[~same] = np.nan
    out[order] = shifted
    return out


def trailing_mean(ts, tid, x, window: int = 3):
    """Mean of the previous `window` observations of the same turbine (excludes the current row)."""
    order = np.lexsort((ts, tid))
    xs, gs = x[order], tid[order]
    res = np.full(xs.shape, np.nan)
    for i in range(xs.size):
        j0 = max(0, i - window)
        prev = [xs[j] for j in range(j0, i) if gs[j] == gs[i]]
        if prev:
            res[i] = np.mean(prev)
    out = np.empty_like(res)
    out[order] = res
    return out


def groupwise_interpolate(ts, tid, x, max_gap: np.timedelta64):
    """Linear-in-time interpolation of NaNs inside each turbine, only if the bracketing span <= max_gap."""
    out = x.copy()
    for g in np.unique(tid):
        idx = np.where(tid == g)[0]
        idx = idx[np.argsort(ts[idx])]
        t = ts[idx].astype("datetime64[s]").astype(np.int64).astype(float)
        v = x[idx]
        ok = ~np.isnan(v)
        for k in np.where(~ok)[0]:
            left = np.where(ok[:k])[0]
            right = np.where(ok[k + 1:])[0]
            if left.size == 0 or right.size == 0:
                continue
            a, b = left[-1], k + 1 + right[0]
            if (t[b] - t[a]) <= max_gap / np.timedelta64(1, "s"):
                out[idx[k]] = v[a] + (v[b] - v[a]) * (t[k] - t[a]) / (t[b] - t[a])
    return out


# ------------------------------------------------- 1. chronological splits
def test_chronological_train_val_test_split():
    from sklearn.model_selection import TimeSeriesSplit

    ts, _, _ = make_scada(n_steps=120, turbines=1)
    for train, test in TimeSeriesSplit(n_splits=5, gap=6).split(ts):
        assert ts[train].max() < ts[test].min()
        # the embargo gap (6 steps) separates train and test so lag windows cannot straddle them
        assert (ts[test].min() - ts[train].max()) >= 7 * TEN_MIN
    # Fixed holdout: 70/15/15 by time, disjoint and complete.
    order = np.argsort(ts)
    n = ts.size
    tr, va, te = order[: int(0.7 * n)], order[int(0.7 * n): int(0.85 * n)], order[int(0.85 * n):]
    assert ts[tr].max() < ts[va].min() and ts[va].max() < ts[te].min()
    assert len(set(tr) | set(va) | set(te)) == n


# ------------------------------------------------- 2. no future leakage
def test_scaler_inside_pipeline_is_fitted_on_training_fold_only():
    from sklearn.linear_model import Ridge
    from sklearn.model_selection import TimeSeriesSplit
    from sklearn.pipeline import make_pipeline
    from sklearn.preprocessing import StandardScaler

    rng = np.random.default_rng(1)
    X = np.cumsum(rng.normal(size=(300, 3)), axis=0)  # trending: full-data mean != train mean
    y = X @ np.array([1.0, -1.0, 0.5])
    for train, _ in TimeSeriesSplit(n_splits=4).split(X):
        pipe = make_pipeline(StandardScaler(), Ridge()).fit(X[train], y[train])
        np.testing.assert_allclose(pipe[0].mean_, X[train].mean(axis=0))
        assert not np.allclose(pipe[0].mean_, X.mean(axis=0))


def test_trailing_features_do_not_see_the_future():
    ts, tid, x = make_scada()
    feat = trailing_mean(ts, tid, x)
    cut = np.datetime64("2024-01-01T04:00", "m")
    x_future_changed = x.copy()
    x_future_changed[ts >= cut] += 1e6
    feat2 = trailing_mean(ts, tid, x_future_changed)
    # every feature at time <= cut is unchanged (the row at `cut` uses only earlier rows)
    np.testing.assert_array_equal(feat[ts <= cut], feat2[ts <= cut])
    assert not np.array_equal(feat[ts > cut], feat2[ts > cut])  # the perturbation was real


# ------------------------------------------------- 3. no lag leakage across turbines
def test_lag_features_never_cross_turbine_boundaries():
    ts, tid, x = make_scada()
    lag = grouped_lag(ts, tid, x)
    first_rows = ts == ts.min()
    assert np.isnan(lag[first_rows]).all(), "each turbine's first row must have no lag"
    for g in np.unique(tid):
        sel = (tid == g) & ~np.isnan(lag)
        assert np.all(np.abs(lag[sel] - 100.0 * g) < 10), "lag values must come from the same turbine"
    # perturbation: changing turbine 2 never changes turbine 1's lag features
    x2 = x.copy()
    x2[tid == 2] += 1e6
    lag2 = grouped_lag(ts, tid, x2)
    np.testing.assert_array_equal(lag[tid == 1], lag2[tid == 1])
    # control: a naive global shift DOES leak turbine values into its neighbour
    naive = np.r_[np.nan, x[:-1]]
    assert np.nanmax(np.abs(naive[tid == 1] - 100.0)) > 50


# ------------------------------------------------- 4. missing intervals
def test_missing_interval_detection_per_turbine():
    ts, tid, x = make_scada(n_steps=30, turbines=2)
    drop = (tid == 1) & np.isin(ts, np.datetime64("2024-01-01T01:00", "m") + np.arange(3) * TEN_MIN)
    ts, tid = ts[~drop], tid[~drop]
    gaps = []
    for g in np.unique(tid):
        t = np.sort(ts[tid == g])
        d = np.diff(t)
        for k in np.where(d > TEN_MIN)[0]:
            gaps.append((g, t[k], t[k + 1], int(d[k] / TEN_MIN) - 1))
    assert gaps == [(1, np.datetime64("2024-01-01T00:50", "m"), np.datetime64("2024-01-01T01:30", "m"), 3)]


# ------------------------------------------------- 5. duplicate timestamps
def test_duplicate_timestamp_detection_and_deterministic_resolution():
    ts, tid, x = make_scada(n_steps=10, turbines=2)
    ts = np.r_[ts, ts[4]]
    tid = np.r_[tid, tid[4]]
    x = np.r_[x, x[4] + 1.0]  # conflicting duplicate
    keys = np.rec.fromarrays([tid, ts.astype(np.int64)])
    uniq, inverse, counts = np.unique(keys, return_inverse=True, return_counts=True)
    assert (counts > 1).sum() == 1
    # resolution policy "keep first occurrence" is deterministic and reported
    first = np.zeros(uniq.size, dtype=int) - 1
    for i, k in enumerate(inverse):
        if first[k] < 0:
            first[k] = i
    assert first.size == ts.size - 1 and x[first].size == 20


# ------------------------------------------------- 6. time zones / irregular frequency
def test_dst_transitions_require_utc_storage():
    berlin = ZoneInfo("Europe/Berlin")
    a = datetime(2024, 10, 27, 0, 30, tzinfo=timezone.utc)
    b = a + timedelta(hours=1)
    la, lb = a.astimezone(berlin), b.astimezone(berlin)
    assert la.replace(tzinfo=None) == lb.replace(tzinfo=None)  # same wall time: local time is ambiguous
    assert (la.fold, lb.fold) == (0, 1)
    assert a != b  # UTC keeps them distinct
    spring_start = datetime(2024, 3, 31, 1, 0, tzinfo=berlin)
    spring_end = datetime(2024, 3, 31, 3, 0, tzinfo=berlin)
    assert spring_end.astimezone(timezone.utc) - spring_start.astimezone(timezone.utc) == timedelta(hours=1)


def test_irregular_frequency_inference():
    t = np.array(["2024-01-01T00:00:00", "2024-01-01T00:09:50", "2024-01-01T00:19:50", "2024-01-01T00:29:50",
                  "2024-01-01T00:40:00", "2024-01-01T01:00:00"], dtype="datetime64[s]")
    d = np.diff(t).astype(int)  # 590, 600, 600, 610, 1200 s
    assert np.median(d) == 600
    assert int((d > 900).sum()) == 1


# ------------------------------------------------- 7. group-wise interpolation
def test_groupwise_interpolation_respects_groups_and_max_gap():
    ts, tid, x = make_scada(n_steps=12, turbines=2)
    x = x.copy()
    t1 = tid == 1
    hole_short = t1 & (ts == np.datetime64("2024-01-01T00:20", "m"))
    hole_long = t1 & np.isin(ts, np.datetime64("2024-01-01T01:00", "m") + np.arange(4) * TEN_MIN)
    x[hole_short | hole_long] = np.nan
    out = groupwise_interpolate(ts, tid, x, max_gap=np.timedelta64(30, "m"))
    before = x[t1 & (ts == np.datetime64("2024-01-01T00:10", "m"))][0]
    after = x[t1 & (ts == np.datetime64("2024-01-01T00:30", "m"))][0]
    assert out[hole_short][0] == pytest.approx((before + after) / 2)  # midpoint of a 20-min span
    assert np.isnan(out[hole_long]).all(), "a 50-min outage exceeds the 30-min limit and must stay missing"
    assert np.all(np.abs(out[hole_short] - 100) < 10), "anchors come from turbine 1 only"
    np.testing.assert_array_equal(out[tid == 2], x[tid == 2])


# ------------------------------------------------- 8. resampling without false timestamps
def test_resampling_only_emits_observed_buckets():
    ts, tid, x = make_scada(n_steps=36, turbines=1)  # 6 hours
    keep = ~((ts >= np.datetime64("2024-01-01T02:00", "m")) & (ts < np.datetime64("2024-01-01T03:00", "m")))
    ts, x = ts[keep], x[keep]
    buckets = ts.astype("datetime64[h]")
    uniq, inv = np.unique(buckets, return_inverse=True)
    means = np.bincount(inv, weights=x) / np.bincount(inv)
    assert np.datetime64("2024-01-01T02", "h") not in uniq, "the empty hour must not be invented"
    assert uniq.size == 5 and means.size == 5
    assert set(uniq.astype("datetime64[m]")) <= set(ts.astype("datetime64[h]").astype("datetime64[m]"))


# ------------------------------------------------- SMOTE rules
def test_smote_rejects_continuous_targets():
    from imblearn.over_sampling import SMOTE

    rng = np.random.default_rng(0)
    X, y = rng.normal(size=(100, 3)), rng.normal(size=100)
    with pytest.raises(ValueError):
        SMOTE().fit_resample(X, y)


def test_smote_inside_time_folds_never_touches_validation_and_never_sees_timestamps():
    from imblearn.over_sampling import SMOTE
    from imblearn.pipeline import Pipeline
    from sklearn.linear_model import LogisticRegression
    from sklearn.model_selection import TimeSeriesSplit

    rng = np.random.default_rng(3)
    n = 900
    ts = np.datetime64("2024-01-01T00:00", "m") + np.arange(n) * TEN_MIN
    X = rng.normal(size=(n, 4))
    y = (X[:, 0] > 1.4).astype(int)  # ~8% positives
    seen = []

    class Recorder(LogisticRegression):
        def fit(self, X_, y_, **kw):
            seen.append(X_.shape)
            return super().fit(X_, y_, **kw)

    pipe = Pipeline([("smote", SMOTE(random_state=0)), ("clf", Recorder(max_iter=500))])
    for train, test in TimeSeriesSplit(n_splits=3, gap=6).split(X):
        assert ts[train].max() < ts[test].min()
        pipe.fit(X[train], y[train])  # timestamps are NOT features: synthetic rows get no timestamp
        assert seen[-1][1] == X.shape[1]
        assert seen[-1][0] > len(train)  # oversampled inside the training fold only
        assert pipe.predict(X[test]).shape == (len(test),)  # validation rows untouched, natural prevalence
        assert 0.02 < y[test].mean() < 0.2
