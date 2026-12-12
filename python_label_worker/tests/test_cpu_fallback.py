"""The text grouping worker with the fast code of its libraries switched off (docs/CPU_PORTABILITY.md).

Each library's own setting limits it to what a processor without AVX has; the test first checks that the
setting took effect. ONNX Runtime has no such setting: it still uses what this PC offers.
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

from test_pipeline import _minilm_present, job, result, texts

NO_AVX = {
    "NPY_DISABLE_CPU_FEATURES": "X86_V3",
    "OPENBLAS_CORETYPE": "Nehalem",
    "ARROW_USER_SIMD_LEVEL": "SSE4_2",
    "NUMBA_CPU_NAME": "nehalem",
    "NUMBA_CPU_FEATURES": "+sse4.2,+popcnt",
}
CHECK = """
import json
import numba
import pyarrow
import scipy.linalg
from numpy._core._multiarray_umath import __cpu_baseline__, __cpu_dispatch__, __cpu_features__
from threadpoolctl import threadpool_info
print(json.dumps({
    "numpy_baseline": __cpu_baseline__,
    "numpy_fast": [f for f in __cpu_dispatch__ if __cpu_features__.get(f)],
    "openblas": sorted({i["architecture"] for i in threadpool_info() if i["internal_api"] == "openblas"}),
    "arrow": pyarrow.runtime_info().simd_level,
    "numba": [numba.config.CPU_NAME, numba.config.CPU_FEATURES],
}))
"""


def environment(tmp_path: Path) -> dict[str, str]:
    # an empty Numba cache: code compiled earlier for this PC must not be reused
    return {**os.environ, **NO_AVX, "NUMBA_CACHE_DIR": str(tmp_path / "numba")}


def test_the_settings_switch_the_fast_code_off(tmp_path):
    p = subprocess.run([sys.executable, "-I", "-X", "utf8", "-c", CHECK], capture_output=True, text=True, env=environment(tmp_path), timeout=120)
    assert p.returncode == 0, p.stderr
    r = json.loads(p.stdout)
    assert r["numpy_baseline"] == ["X86_V2"], "NumPy needs a newer processor: update docs/CPU_PORTABILITY.md and the README"
    assert r["numpy_fast"] == []
    assert r["openblas"] == ["Nehalem"]
    assert r["arrow"] == "sse4_2"
    assert r["numba"] == ["nehalem", "+sse4.2,+popcnt"]


@pytest.mark.skipif(not _minilm_present(), reason="MiniLM not fetched (install_dependencies.ps1 -Stage models)")
def test_text_groups_without_the_fast_code(tmp_path):
    path = job(tmp_path, texts(15))
    script = Path(__file__).resolve().parents[1] / "label_job.py"
    p = subprocess.run([sys.executable, "-I", "-X", "utf8", str(script), str(path)], capture_output=True, text=True,
                       env=environment(tmp_path), timeout=600)
    assert p.returncode == 0, p.stderr[-2000:]
    r = result(path)
    assert r["status"] == "ok" and r["rows"] == 45 and len(r["clusters"]) >= 2
