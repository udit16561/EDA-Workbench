"""Print registry entries (python_fm_worker/models.lock.json format) for Hugging Face models.

For each repo: the commit of `branch` (or a given revision), the licence tag of the model card, and
size + LFS SHA-256 of the chosen files, all from the Hugging Face API (through the proxy set by
scripts/proxy_env.ps1). Nothing is downloaded and nothing is written; paste the output into the
lock after review.

  python -I scripts/pin_models.py KEY=REPO[@REV]:file1,file2 ...
"""
from __future__ import annotations

import json
import sys
import urllib.request


def api(url: str) -> dict:
    req = urllib.request.Request(url, headers={"User-Agent": "eda-workbench-pin/1"})
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.loads(r.read().decode())


def entry(key: str, repo: str, rev: str, files: list[str], variant: str) -> dict:
    info = api(f"https://huggingface.co/api/models/{repo}/revision/{rev}?blobs=true")
    sha = info["sha"]
    licence = next((t.split(":", 1)[1] for t in info.get("tags", []) if t.startswith("license:")), None)
    siblings = {s["rfilename"]: s for s in info.get("siblings", [])}
    out_files = {}
    for f in files:
        s = siblings.get(f)
        if s is None:
            raise SystemExit(f"{repo}@{sha}: no file {f}; files: {sorted(siblings)}")
        spec = {"size": s.get("size") or (s.get("lfs") or {}).get("size")}
        if s.get("lfs"):
            spec["sha256"] = s["lfs"]["sha256"]
        out_files[f] = spec
    return {"key": key, "repo_id": repo, "revision": sha, "branch": rev if len(rev) != 40 else "main", "variant": variant,
            "licence": licence, "card": f"https://huggingface.co/{repo}", "files": out_files}


def main(argv: list[str]) -> int:
    out = []
    for spec in argv:
        key, rest = spec.split("=", 1)
        repo_rev, files = rest.split(":", 1)
        repo, _, rev = repo_rev.partition("@")
        out.append(entry(key, repo, rev or "main", files.split(","), ""))
    print(json.dumps(out, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
