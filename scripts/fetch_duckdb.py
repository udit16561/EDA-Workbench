"""Download the pinned official DuckDB C/C++ library release and verify its SHA-256.

    python scripts/fetch_duckdb.py            # -> third_party/duckdb-1.5.6/

The hash below was recorded when the dependency was pinned; a mismatch aborts
without extracting anything.
"""
from __future__ import annotations

import hashlib
import io
import sys
import urllib.request
import zipfile
from pathlib import Path

VERSION = "1.5.6"
URL = f"https://github.com/duckdb/duckdb/releases/download/v{VERSION}/libduckdb-windows-amd64.zip"
SHA256 = "44cf59583f9951d2cb09b1bf115a63ecb2d8901e363903029d86c7d8683fe96a"


def main() -> int:
    target = Path(__file__).resolve().parent.parent / "third_party" / f"duckdb-{VERSION}"
    if (target / "duckdb.dll").exists():
        print(f"DuckDB {VERSION} already present at {target}")
        return 0
    print(f"Downloading {URL}")
    with urllib.request.urlopen(URL, timeout=300) as r:  # noqa: S310 (pinned https URL)
        payload = r.read()
    digest = hashlib.sha256(payload).hexdigest()
    if digest != SHA256:
        print(f"ERROR: SHA-256 mismatch: {digest} != {SHA256}", file=sys.stderr)
        return 1
    target.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(io.BytesIO(payload)) as z:
        z.extractall(target)
    print(f"Verified sha256={digest}; extracted to {target}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
