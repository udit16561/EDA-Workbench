"""Worker entry point.

    python -m eda_worker --selftest [--arrow-ipc FILE] [--with-torch]

Prints one JSON object (versions, timings, checks) on stdout and exits 0 when
every check passed. Heavy libraries are imported lazily inside each check, and
PyTorch only with --with-torch, so a normal worker start never pays for it.
"""
from __future__ import annotations

import argparse
import importlib
import json
import platform
import sys
import time

CORE_MODULES = ["numpy", "scipy", "pyarrow", "sklearn", "imblearn", "xgboost", "lightgbm", "catboost", "optuna"]


def _import_timed(name: str) -> dict:
    t0 = time.perf_counter()
    try:
        mod = importlib.import_module(name)
        return {"ok": True, "version": getattr(mod, "__version__", "?"), "import_ms": round((time.perf_counter() - t0) * 1000, 1)}
    except Exception as exc:  # noqa: BLE001 - report every failure, never crash the self-test
        return {"ok": False, "error": f"{type(exc).__name__}: {exc}"}


def _check_arrow_ipc(path: str) -> dict:
    import pyarrow as pa
    import pyarrow.ipc as ipc

    with pa.memory_map(path, "r") as src:
        table = ipc.open_file(src).read_all()
    table.validate(full=True)
    return {"ok": True, "rows": table.num_rows, "columns": table.num_columns, "schema": str(table.schema).splitlines()[:6]}


def _check_torch() -> dict:
    t0 = time.perf_counter()
    import torch

    x = torch.arange(12, dtype=torch.float32).reshape(3, 4)
    y = (x @ x.T).sum().item()
    return {
        "ok": y == 1134.0,  # sum(x @ x.T) = |column sums|^2 = 12^2 + 15^2 + 18^2 + 21^2
        "version": torch.__version__,
        "cuda_available": bool(torch.cuda.is_available()),
        "threads": torch.get_num_threads(),
        "import_and_compute_ms": round((time.perf_counter() - t0) * 1000, 1),
    }


def selftest(arrow_ipc: str | None, with_torch: bool) -> dict:
    t0 = time.perf_counter()
    report: dict = {
        "worker": "eda_worker",
        "python": sys.version.split()[0],
        "executable": sys.executable,
        "platform": platform.platform(),
        "modules": {name: _import_timed(name) for name in CORE_MODULES},
    }
    if arrow_ipc:
        try:
            report["arrow_ipc"] = _check_arrow_ipc(arrow_ipc)
        except Exception as exc:  # noqa: BLE001
            report["arrow_ipc"] = {"ok": False, "error": f"{type(exc).__name__}: {exc}"}
    report["torch_loaded_without_flag"] = "torch" in sys.modules and not with_torch
    if with_torch:
        try:
            report["torch"] = _check_torch()
        except Exception as exc:  # noqa: BLE001
            report["torch"] = {"ok": False, "error": f"{type(exc).__name__}: {exc}"}
    report["total_ms"] = round((time.perf_counter() - t0) * 1000, 1)
    checks = [m["ok"] for m in report["modules"].values()]
    checks += [report[k]["ok"] for k in ("arrow_ipc", "torch") if k in report]
    report["ok"] = all(checks) and not report["torch_loaded_without_flag"]
    return report


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="eda_worker")
    ap.add_argument("--selftest", action="store_true", help="verify the worker environment and exit")
    ap.add_argument("--arrow-ipc", help="Arrow IPC file to open and validate")
    ap.add_argument("--with-torch", action="store_true", help="also import and exercise PyTorch (CPU)")
    ap.add_argument("--job", help="run one job described by a JSON manifest; writes a JSON result")
    args = ap.parse_args(argv)
    if args.job:
        from eda_worker.job import run_job_file

        return run_job_file(args.job)
    if not args.selftest:
        ap.error("use --selftest or --job MANIFEST")
    report = selftest(args.arrow_ipc, args.with_torch)
    print(json.dumps(report, indent=2))
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
