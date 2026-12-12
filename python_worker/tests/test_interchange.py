"""Python side of the native <-> Python data-integrity check (spec in tests/dependency/dep_interchange.cpp).

Reads interchange_native.{arrow,parquet} written by the native side and checks every value
and the exact schema; then writes interchange_py.{arrow,parquet} for the native verifier.
Directory: EDA_INTERCHANGE_DIR (set by scripts/verify_dependencies.ps1)."""
from __future__ import annotations

import os
from pathlib import Path

import numpy as np
import pytest

N = 1_000_000


def spec_table():
    import pyarrow as pa

    i = np.arange(N, dtype=np.int64)
    f64 = pa.array(i * 0.25, mask=(i % 7 == 0))
    s = np.where(i % 5 == 0, np.char.add("ü✓-", i.astype(str)), np.char.add("row-", i.astype(str))).astype(object)
    s[i % 11 == 0] = None
    base = np.datetime64("2024-01-01T00:00:00", "us")
    ts = base + i * np.timedelta64(1, "s")
    d = (np.datetime64("2024-01-01", "D") + (i % 366)).astype("datetime64[D]")
    return pa.table({
        "i64": pa.array(i, pa.int64()), "f64": f64, "s": pa.array(s, pa.string()),
        "ts": pa.array(ts, pa.timestamp("us")), "tstz": pa.array(ts, pa.timestamp("us", tz="UTC")),
        "d": pa.array(d, pa.date32()), "b": pa.array(i % 3 == 0),
    })


@pytest.fixture(scope="module")
def ddir():
    d = os.environ.get("EDA_INTERCHANGE_DIR")
    if not d:
        pytest.skip("EDA_INTERCHANGE_DIR not set (run via scripts/verify_dependencies.ps1)")
    return Path(d)


EXPECTED_SCHEMA = "i64: int64\nf64: double\ns: string\nts: timestamp[us]\ntstz: timestamp[us, tz=UTC]\nd: date32[day]\nb: bool"


@pytest.mark.parametrize("fmt", ["arrow", "parquet"])
def test_native_file_matches_spec_exactly(ddir, fmt):
    import pyarrow as pa
    import pyarrow.ipc as ipc
    import pyarrow.parquet as pq

    path = ddir / f"interchange_native.{fmt}"
    if fmt == "arrow":
        with pa.memory_map(str(path), "r") as src:
            t = ipc.open_file(src).read_all()
    else:
        t = pq.read_table(path)
    t.validate(full=True)
    assert t.schema.remove_metadata().to_string() == EXPECTED_SCHEMA, t.schema
    expected = spec_table()
    assert t.column_names == expected.column_names  # column order
    for name in expected.column_names:
        assert t.column(name).null_count == expected.column(name).null_count, name
        assert t.column(name).combine_chunks().equals(expected.column(name).combine_chunks()), f"values differ in {name}"


def test_write_python_files_for_native_verification(ddir):
    import pyarrow.ipc as ipc
    import pyarrow.parquet as pq

    t = spec_table()
    with ipc.new_file(ddir / "interchange_py.arrow", t.schema) as w:
        w.write_table(t, max_chunksize=65536)
    pq.write_table(t, ddir / "interchange_py.parquet")
    assert pq.read_table(ddir / "interchange_py.parquet").equals(t)
