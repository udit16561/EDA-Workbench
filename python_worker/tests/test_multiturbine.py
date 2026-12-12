"""Multi-turbine timestamp safety: every turbine reports at the same SCADA instants,
so identical timestamps are the normal case, not an anomaly. Covers the chronological
split used by the worker (eda_worker.job.chronological_cut) and feature construction rules."""
from __future__ import annotations

import json
import os
import subprocess
import sys
from datetime import datetime, timedelta, timezone
from pathlib import Path
from zoneinfo import ZoneInfo

import numpy as np
import pytest

from eda_worker.job import JobError, chronological_cut
from schema_check import validate_result

SRC = Path(__file__).resolve().parents[1] / "src"
TEN_MIN = np.timedelta64(10, "m")


def fleet(steps: int = 100, turbines: int = 7, seed: int = 0, shuffle: bool = True):
    rng = np.random.default_rng(seed)
    t0 = np.datetime64("2024-03-30T00:00", "m")
    ts = np.repeat(t0 + np.arange(steps) * TEN_MIN, turbines)
    tid = np.tile(np.arange(1, turbines + 1), steps)
    x = rng.normal(size=ts.size) + tid * 100.0
    if shuffle:  # file order is arbitrary in real exports
        p = rng.permutation(ts.size)
        ts, tid, x = ts[p], tid[p], x[p]
    return ts, tid, x


def grouped_shift(ts, tid, x, k=1):
    order = np.lexsort((ts, tid))
    out = np.full(x.shape, np.nan)
    xs, gs = x[order], tid[order]
    sh = np.full(xs.shape, np.nan)
    sh[k:] = xs[:-k]
    sh[k:][gs[k:] != gs[:-k]] = np.nan
    out[order] = sh
    return out


def grouped_rolling_mean_past(ts, tid, x, w=3):
    """Mean of the w previous observations of the same turbine (current row excluded)."""
    order = np.lexsort((ts, tid))
    xs, gs = x[order], tid[order]
    res = np.full(xs.shape, np.nan)
    for i in range(len(xs)):
        prev = [xs[j] for j in range(max(0, i - w), i) if gs[j] == gs[i]]
        res[i] = np.mean(prev) if prev else np.nan
    out = np.empty_like(res)
    out[order] = res
    return out


def test_cut_never_splits_identical_timestamps():
    ts, _, _ = fleet(steps=50, turbines=7, shuffle=False)
    for n_val in range(1, ts.size - 7):
        cut = chronological_cut(ts, n_val)
        assert ts[cut - 1] < ts[cut], f"n_val={n_val}: a timestamp straddles the boundary"
        assert cut % 7 == 0, "the cut must fall between SCADA intervals (7 turbines each)"


def test_cut_rejects_single_timestamp_data():
    with pytest.raises(JobError) as e:
        chronological_cut(np.repeat(np.datetime64("2024-01-01T00:00"), 10), 3)
    assert e.value.kind == "invalid_split"


def test_sorting_is_independent_of_file_order():
    ts1, tid1, x1 = fleet(shuffle=False)
    ts2, tid2, x2 = fleet(shuffle=True)
    f1 = grouped_shift(ts1, tid1, x1)
    f2 = grouped_shift(ts2, tid2, x2)
    key = lambda ts, tid: np.lexsort((ts, tid))  # noqa: E731
    np.testing.assert_array_equal(f1[key(ts1, tid1)], f2[key(ts2, tid2)])


def test_duplicate_timestamp_per_turbine_detected_but_shared_timestamps_are_normal():
    ts, tid, _ = fleet(steps=20, turbines=4, shuffle=False)
    per_key = np.unique(np.rec.fromarrays([tid, ts.astype(np.int64)]), return_counts=True)[1]
    assert (per_key > 1).sum() == 0  # 4 turbines share each timestamp: NOT duplicates
    ts2 = np.r_[ts, ts[5]]
    tid2 = np.r_[tid, tid[5]]
    per_key = np.unique(np.rec.fromarrays([tid2, ts2.astype(np.int64)]), return_counts=True)[1]
    assert (per_key > 1).sum() == 1  # same turbine, same timestamp twice: a real duplicate


def test_lag_and_rolling_never_cross_turbines_and_never_see_the_future():
    ts, tid, x = fleet()
    lag, roll = grouped_shift(ts, tid, x), grouped_rolling_mean_past(ts, tid, x)
    for g in np.unique(tid):
        sel = (tid == g) & ~np.isnan(lag)
        assert np.all(np.abs(lag[sel] - 100 * g) < 10) and np.all(np.abs(roll[sel] - 100 * g) < 10)
    first = ts == ts.min()
    assert np.isnan(lag[first]).all() and np.isnan(roll[first]).all()
    # Perturb turbine 3 and the future (after the cut): turbine-1 history must be unaffected.
    cut = np.datetime64("2024-03-30T10:00", "m")
    x2 = x.copy()
    x2[tid == 3] += 1e6
    x2[ts > cut] += 1e6
    lag2, roll2 = grouped_shift(ts, tid, x2), grouped_rolling_mean_past(ts, tid, x2)
    keep = (tid != 3) & (ts <= cut)
    np.testing.assert_array_equal(lag[keep], lag2[keep])
    np.testing.assert_array_equal(roll[keep], roll2[keep])


def test_dst_night_in_a_multi_turbine_series_is_handled_in_utc():
    """2024-03-31 Europe/Berlin: 02:00-03:00 local does not exist. UTC timestamps stay a regular
    10-min grid; converting to local time shows the 1-hour jump and must not be 'repaired'."""
    berlin = ZoneInfo("Europe/Berlin")
    utc = [datetime(2024, 3, 31, 0, 0, tzinfo=timezone.utc) + timedelta(minutes=10 * k) for k in range(12)]
    assert all(b - a == timedelta(minutes=10) for a, b in zip(utc, utc[1:]))  # regular in UTC
    local = [u.astimezone(berlin) for u in utc]
    wall_steps = [(b.replace(tzinfo=None) - a.replace(tzinfo=None)) for a, b in zip(local, local[1:])]
    assert wall_steps.count(timedelta(minutes=70)) == 1  # 01:50 -> 03:00 local: one apparent 70-min "gap"
    assert all(s in (timedelta(minutes=10), timedelta(minutes=70)) for s in wall_steps)


def _run_job(manifest: dict, tmp: Path, name="job.json"):
    mp = tmp / name
    mp.write_text(json.dumps(manifest), encoding="utf-8")
    env = dict(os.environ, PYTHONPATH=str(SRC))
    proc = subprocess.run([sys.executable, "-m", "eda_worker", "--job", str(mp)], capture_output=True, text=True,
                          env=env, timeout=300)
    res = json.loads((tmp / (name + ".result.json")).read_text(encoding="utf-8"))
    assert validate_result(res) == []
    return proc.returncode, res


def test_worker_split_keeps_each_timestamp_on_one_side(tmp_path):
    import pyarrow as pa
    import pyarrow.ipc as ipc

    ts, tid, x = fleet(steps=301, turbines=7, shuffle=True)  # 2107 rows; 20% does not land on a boundary
    y = 2.0 * x + (tid == 3) * 5.0
    t = pa.table({"ts": pa.array(ts.astype("datetime64[s]")), "turbine": tid, "x": x, "y": y})
    with ipc.new_file(tmp_path / "fleet.arrow", t.schema) as w:
        w.write_table(t)
    code, res = _run_job({"job_id": "fleet", "data_path": str(tmp_path / "fleet.arrow"), "task": "regression",
                          "target": "y", "features": ["x", "turbine"], "time_column": "ts", "model": "ridge"}, tmp_path)
    assert code == 0, res
    assert res["leakage_checks"]["train_strictly_before_validation"] is True
    assert res["split"]["train_rows"] % 7 == 0 and res["split"]["validation_rows"] % 7 == 0


@pytest.mark.parametrize("manifest, kind", [
    ({"job_id": "x", "data_path": "C:/a.arrow", "task": "regression", "target": "y", "model": "ridge", "surprise": 1},
     "invalid_manifest"),                                                      # unknown key
    ({"job_id": "x", "data_path": 5, "task": "regression", "target": "y", "model": "ridge"}, "invalid_manifest"),  # wrong type
    ({"job_id": "x", "data_path": "C:/a.arrow", "task": "regression", "target": "y", "model": "ridge",
      "manifest_version": 2}, "unsupported_version"),
    ({"job_id": "x", "data_path": "C:/a.arrow", "task": "regression", "target": "y", "model": "os.system"},
     "invalid_manifest"),                                                      # not on the model allowlist
    ({"job_id": "x", "data_path": "relative/a.arrow", "task": "regression", "target": "y", "model": "ridge"},
     "invalid_input_path"),
    ({"job_id": "x", "data_path": "C:/data/a.csv", "task": "regression", "target": "y", "model": "ridge"},
     "invalid_input_path"),
    ({"job_id": "x", "data_path": "C:/a.arrow", "task": "regression", "target": "y", "model": "ridge",
      "features": ["ok", ""]}, "invalid_manifest"),
])
def test_manifest_validation(tmp_path, manifest, kind):
    code, res = _run_job(manifest, tmp_path)
    assert code == 2 and res["error"]["kind"] == kind, res


def test_directory_as_data_path_is_rejected(tmp_path):
    d = tmp_path / "folder.arrow"
    d.mkdir()
    code, res = _run_job({"job_id": "x", "data_path": str(d), "task": "regression", "target": "y", "model": "ridge"},
                         tmp_path)
    assert (code, res["error"]["kind"]) == (2, "invalid_input_path")
