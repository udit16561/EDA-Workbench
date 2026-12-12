"""AI Assistant speed guard for `dev_loop.ps1 -Mode bench` (test week T1.2).

Measures Qwen3-4B generation with llama-bench exactly as the app runs llama-server: 4 threads, weights
used from the mapped file (--repack 0 = --no-repack), CPU only. Fails (exit 1) when tokens/s fall more
than 30% below the baseline in tests/performance/assistant_speed.json. Skips (exit 0) when llama.cpp or
the model is not installed. `--write-baseline` stores the measured value as the new baseline.
"""
import argparse
import json
import os
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOLS = Path(os.environ.get("EDA_TOOLS_ROOT", ""))  # set by scripts/dev_env.ps1
BASELINE = ROOT / "tests" / "performance" / "assistant_speed.json"
MAX_DROP = 0.30


def measure(exe: Path, model: Path, threads: int, reps: int) -> dict:
    cmd = [str(exe), "-m", str(model), "-t", str(threads), "--repack", "0", "-ngl", "0",
           "-p", "64", "-n", "64", "-r", str(reps), "-o", "json"]
    r = subprocess.run(cmd, capture_output=True, text=True, env={**os.environ, "CUDA_VISIBLE_DEVICES": ""})
    if r.returncode != 0:
        raise RuntimeError(r.stderr[-400:])
    out = {}
    for row in json.loads(r.stdout):
        key = "prompt" if row.get("n_prompt", 0) > 0 else "gen"
        out[key + "_tok_s"] = round(statistics.median(row["samples_ts"]), 2)
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--llama", default=str(TOOLS / "llama.cpp-b12329"))
    ap.add_argument("--threads", type=int, default=4)
    ap.add_argument("--reps", type=int, default=5)
    ap.add_argument("--out", default="")
    ap.add_argument("--write-baseline", action="store_true")
    args = ap.parse_args()
    exe = Path(args.llama) / "llama-bench.exe"
    models = sorted((TOOLS / "models" / "Qwen__Qwen3-4B-GGUF").glob("*/Qwen3-4B-Q4_K_M.gguf"))
    if not exe.exists() or not models:
        print("[assistant-speed] skipped: llama.cpp or Qwen3-4B not installed", flush=True)
        return 0
    m = measure(exe, models[0], args.threads, args.reps)
    line = {"date": time.strftime("%Y-%m-%d"), "threads": args.threads, **m, "shared_machine": os.environ.get("EDA_SHARED_MACHINE", "?")}
    if args.out:
        Path(args.out).write_text(json.dumps(line, indent=1), encoding="utf-8")
    if args.write_baseline:
        BASELINE.write_text(json.dumps(line, indent=1) + "\n", encoding="utf-8")
        print(f"[assistant-speed] baseline written: {m['gen_tok_s']} tokens/s", flush=True)
        return 0
    if not BASELINE.exists():
        print(f"[assistant-speed] {m['gen_tok_s']} tokens/s (no baseline yet: run with --write-baseline)", flush=True)
        return 0
    base = json.loads(BASELINE.read_text(encoding="utf-8"))
    floor = base["gen_tok_s"] * (1 - MAX_DROP)
    ok = m["gen_tok_s"] >= floor
    print(f"[assistant-speed] {'ok' if ok else 'FAILED'}: {m['gen_tok_s']} tokens/s generation, {m['prompt_tok_s']} prompt "
          f"({args.threads} threads, --no-repack); baseline {base['gen_tok_s']} of {base['date']}, floor {floor:.2f}", flush=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
