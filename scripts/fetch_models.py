"""Download the models pinned in python_fm_worker/models.lock.json (once, through the proxy).

Run with the FM env interpreter (install_dependencies.ps1 -Stage models does this in a lane):
    python_fm_worker/.venv/Scripts/python.exe -I scripts/fetch_models.py [--only KEY ...]

Each file is fetched at the locked commit into <tools>/models/<org>__<name>/<revision>/, then its
size and SHA-256 are checked against the lock. A mismatch deletes nothing and exits non-zero.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "python_fm_worker"))

from eda_fm_worker import registry  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", nargs="*", default=None, help="registry keys to fetch (default: all except optional downloads)")
    ap.add_argument("--models-dir", default=str(registry.DEFAULT_MODELS_DIR))
    args = ap.parse_args()
    from huggingface_hub import hf_hub_download

    models_dir = Path(args.models_dir)
    rc = 0
    optional = {m["key"] for m in registry.load_lock()["models"] if m.get("optional_download")}
    for e in registry.entries():
        if args.only and e.key not in args.only:
            continue
        if not args.only and e.key in optional:
            # licence the user must accept first (Nemotron): fetched only when named with --only
            print(f"[models] skip {e.key}: optional download, name it with --only after accepting its licence")
            continue
        registry.find(e.key)  # registry and licence checks before any download
        folder = e.local_dir(models_dir)
        folder.mkdir(parents=True, exist_ok=True)
        for fname in e.files:
            if not (folder / fname).is_file():
                hf_hub_download(e.repo_id, fname, revision=e.revision, local_dir=str(folder))
        try:
            registry.verify(e, models_dir)
            total = sum(spec.get("size", 0) for spec in e.files.values())
            print(f"[models] OK {e.key} {e.repo_id}@{e.revision[:12]} ({total / 1e6:.1f} MB) -> {folder}")
        except registry.RegistryError as err:
            print(f"[models] FAIL {e.key}: {err}")
            rc = 1
    return rc


if __name__ == "__main__":
    sys.exit(main())
