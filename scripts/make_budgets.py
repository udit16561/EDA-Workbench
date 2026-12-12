"""Derive performance budgets from a MEASURED eda_bench run (never invent them).

    python -I scripts/make_budgets.py benchmarks/results/quick-<stamp>-low-spec/results.json \
        -o tests/performance/budgets_quick.json [--factor 1.5] [--floor-ms 25]
    python -I scripts/make_budgets.py benchmarks/results/quick-<stamp>-host/results.json \
        -o tests/performance/budgets_quick.host.json --informational

The gating budgets (read by eda_bench --budgets) must come from a run with the low-spec profile
(DuckDB 2 threads / 3 GB, the app's sizing on an 8 GB PC), so they hold on ordinary PCs. A run with
any other profile is refused unless --informational is given; informational files are marked as
such and are never passed to --budgets.

The gating file is written only from a run on a quiet machine: dev_loop.ps1 records
"machine": {"shared_machine": ...} in results.json. A run with shared_machine=true (a simulation was
running, or total CPU > 70%) or without that record writes <out>.provisional.json instead (e.g.
budgets_quick.provisional.json), which eda_bench never reads, and says that a quiet-machine run is
needed to confirm.

For each scenario that finished with status "ok":
    budget_ms = max(warm_max_ms * factor, warm_median_ms + floor_ms)
rounded up to the next whole millisecond. Keys are "<scenario id>@<rows>", the
format benchmarks/main.cpp reads with --budgets. The output also records where
the numbers came from, so a reviewer can trace every budget to a run.
"""
from __future__ import annotations

import argparse
import json
import math
import re
import sys
from pathlib import Path


def load_results(path: Path) -> dict:
    text = path.read_text(encoding="utf-8")
    # eda_bench prints NaN as a bare "-" (not valid JSON); treat it as null.
    text = re.sub(r":\s*-\s*([,}])", r": null\1", text)
    return json.loads(text)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("results", type=Path, help="results.json written by eda_bench")
    ap.add_argument("-o", "--out", type=Path, required=True)
    ap.add_argument("--factor", type=float, default=1.5, help="multiplier on the slowest warm repetition")
    ap.add_argument("--floor-ms", type=float, default=25.0, help="minimum headroom over the warm median")
    ap.add_argument("--informational", action="store_true",
                    help="allow a non-low-spec run; the output is marked informational (not a gate)")
    args = ap.parse_args()

    data = load_results(args.results)
    if data.get("inconsistencies", 0):
        print(f"Refusing: the run reports {data['inconsistencies']} checksum inconsistencies.", file=sys.stderr)
        return 2

    budgets: dict[str, int] = {}
    skipped: list[str] = []
    for r in data.get("results", []):
        key = f"{r['id']}@{r['rows']}"
        med, mx = r.get("warm_median_ms"), r.get("warm_max_ms")
        if r.get("status") != "ok" or med is None or mx is None:
            skipped.append(key)
            continue
        budgets[key] = math.ceil(max(mx * args.factor, med + args.floor_ms))

    if not budgets:
        print("No successful scenarios with warm timings; nothing written.", file=sys.stderr)
        return 3

    env = data.get("environment", {})
    machine = data.get("machine", {})
    shared = machine.get("shared_machine", True)  # unknown counts as shared
    profile = env.get("profile", "unknown")
    if profile != "low-spec" and not args.informational:
        print(f"Refusing: gating budgets must come from a --profile low-spec run (this run: {profile}). "
              "Use --informational for figures from this machine.", file=sys.stderr)
        return 4
    doc = {
        "_source": {
            "results": str(args.results).replace("\\", "/"),
            "generated_utc": data.get("generated_utc"),
            "cpu": env.get("cpu"),
            "logical_cores": str(env.get("logical_cores")),
            "ram_bytes": str(env.get("ram_bytes")),
            "rule": f"max(warm_max_ms*{args.factor}, warm_median_ms+{args.floor_ms})",
            "profile": str(profile),
            "duckdb_threads": str(env.get("duckdb_threads")),
            "duckdb_memory_limit": str(env.get("duckdb_memory_limit")),
            "informational": "true" if args.informational else "false",
            "shared_machine": str(shared).lower(),
            "heavy_processes": ", ".join(machine.get("heavy_processes", []) or []) or "none",
            "lane": str((machine.get("lane") or {}).get("cores", "unrecorded")),
            "provisional": "true" if (shared and not args.informational) else "false",
        },
        **dict(sorted(budgets.items())),
    }
    out = args.out
    if shared and not args.informational:
        out = out.with_name(out.stem + ".provisional" + out.suffix)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {len(budgets)} budgets to {out}" + (f"; skipped {len(skipped)}: {', '.join(skipped)}" if skipped else ""))
    if shared and not args.informational:
        why = "the run was on a shared machine" if "shared_machine" in machine else "the run has no machine record"
        heavy = ", ".join(machine.get("heavy_processes", []) or [])
        print(f"PROVISIONAL: {why}" + (f" ({heavy} running)" if heavy else "") +
              f". {args.out.name} was NOT written; a quiet-machine run is needed to confirm these budgets.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
