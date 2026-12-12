"""Model registry (docs/AI_FEATURES.md §7, safety rule S6).

Only repo ids listed in ``models.lock.json`` load, from the local models directory, after every
weight file's SHA-256 matches the lock. Nothing is downloaded here; ``scripts/fetch_models.py``
(run once, through the proxy) fills the directory. Loading is then fully offline.
"""
from __future__ import annotations

import hashlib
import json
import os
from dataclasses import dataclass
from pathlib import Path

LOCK_FILE = Path(__file__).resolve().parents[1] / "models.lock.json"
# EDA_TOOLS_ROOT, else the folder that holds python_fm_worker: the AI pack itself. Never a fixed path: on
# another PC anyone might be able to create it.
DEFAULT_MODELS_DIR = Path(os.environ.get("EDA_TOOLS_ROOT") or Path(__file__).resolve().parents[2]) / "models"


class RegistryError(Exception):
    """Structured error: kind is one of not_allowed, rejected, licence, missing, hash_mismatch."""

    def __init__(self, kind: str, message: str):
        super().__init__(f"{kind}: {message}")
        self.kind = kind


@dataclass(frozen=True)
class ModelEntry:
    key: str
    repo_id: str
    revision: str
    licence: str
    files: dict

    def local_dir(self, models_dir: Path) -> Path:
        # <models>/<org>__<name>/<revision>/ : one folder per pinned revision
        return models_dir / self.repo_id.replace("/", "__") / self.revision


def load_lock(path: Path = LOCK_FILE) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def entries(lock: dict | None = None) -> list[ModelEntry]:
    lock = lock or load_lock()
    return [ModelEntry(m["key"], m["repo_id"], m["revision"], m["licence"], m["files"]) for m in lock["models"]]


def find(name: str, lock: dict | None = None) -> ModelEntry:
    """Look up by registry key or repo id; anything not listed is refused."""
    lock = lock or load_lock()
    if name in lock.get("rejected_repo_ids", []):
        raise RegistryError("rejected", f"{name} is explicitly rejected (research-only / non-commercial weights)")
    for raw, e in zip(lock["models"], entries(lock)):
        if name in (e.key, e.repo_id):
            allowed = [x.lower() for x in lock.get("allowed_licences", [])]
            # owner decision 2026-12-03: some licences only for models the user downloads on request, never bundled
            if raw.get("optional_download"):
                allowed += [x.lower() for x in lock.get("optional_download_licences", [])]
            if e.licence.lower() not in allowed:
                raise RegistryError("licence", f"{e.repo_id}: licence {e.licence} is not allowed")
            return e
    raise RegistryError("not_allowed", f"{name} is not in models.lock.json")


def sha256_of(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def verify(entry: ModelEntry, models_dir: Path = DEFAULT_MODELS_DIR) -> Path:
    """Return the local folder of `entry` after checking sizes and SHA-256 of every locked file."""
    folder = entry.local_dir(models_dir)
    for fname, spec in entry.files.items():
        p = folder / fname
        if not p.is_file():
            raise RegistryError("missing", f"{p} (run scripts/fetch_models.py through the proxy)")
        if "size" in spec and p.stat().st_size != spec["size"]:
            raise RegistryError("hash_mismatch", f"{p}: size {p.stat().st_size} != {spec['size']}")
        if "sha256" in spec:
            got = sha256_of(p)
            if got != spec["sha256"]:
                raise RegistryError("hash_mismatch", f"{p}: sha256 {got} != {spec['sha256']}")
    return folder


def resolve(name: str, models_dir: Path = DEFAULT_MODELS_DIR) -> Path:
    """Registry check + hash check; the returned folder is what from_pretrained() loads offline."""
    return verify(find(name), models_dir)
