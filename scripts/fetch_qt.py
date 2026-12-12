"""Fetch official Qt binaries for MSVC from download.qt.io, verifying SHA-1.

Why this script exists: Qt >= 6.11 publishes its online repository with a
per-toolchain layout (qt6_6113/qt6_6113_msvc2022_64/Updates.xml) that
aqtinstall 3.3.0 cannot read. This script reads the same official metadata,
downloads only the requested packages, verifies each archive against the
published .sha1 file and extracts it with py7zr.

Usage (from the tools venv, which has py7zr installed by aqtinstall):
    python scripts/fetch_qt.py --version 6.11.3 --out <EDA_TOOLS_ROOT>/Qt \
        --modules qtgraphs qtquick3d qtshadertools

The base package (qtbase, qtdeclarative, qtsvg, qttools, qttranslations,
d3dcompiler, opengl32sw) is always installed. Documentation archives are skipped.
"""
from __future__ import annotations

import argparse
import hashlib
import re
import sys
import time
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path

import py7zr

BASE = "https://download.qt.io/online/qtsdkrepository/windows_x86/desktop"
SKIP_ARCHIVE_PREFIXES = ("qtdoc-",)


def fetch(url: str, attempts: int = 5) -> bytes:
    for attempt in range(1, attempts + 1):
        try:
            with urllib.request.urlopen(url, timeout=120) as r:  # noqa: S310 (fixed https host)
                return r.read()
        except OSError as exc:
            print(f"  metadata attempt {attempt}/{attempts} failed: {exc}")
            if attempt == attempts:
                raise
            time.sleep(2 * attempt)
    raise AssertionError("unreachable")


def download(url: str, target: Path) -> None:
    """Stream one archive to disk; raise if the server closes the stream early."""
    tmp = target.with_suffix(target.suffix + ".part")
    try:
        with urllib.request.urlopen(url, timeout=300) as r, open(tmp, "wb") as f:  # noqa: S310
            expected = int(r.headers.get("Content-Length") or -1)
            written = 0
            while chunk := r.read(1 << 20):
                f.write(chunk)
                written += len(chunk)
        if expected >= 0 and written != expected:
            raise OSError(f"truncated download: {written} of {expected} bytes")
        tmp.replace(target)
    finally:
        tmp.unlink(missing_ok=True)


def mirrors(url: str) -> list[str]:
    """Official redirector first, then each mirror from the published .mirrorlist."""
    out = [url]
    try:
        html = fetch(url + ".mirrorlist", attempts=2).decode("utf-8", "replace")
        out += [m for m in re.findall(r'href="(https://[^"]+\.7z)"', html) if m not in out]
    except OSError:
        pass
    return out


def download_verified(url: str, target: Path, expected_sha1: str) -> bool:
    for candidate in mirrors(url)[:6]:
        try:
            download(candidate, target)
        except OSError as exc:
            print(f"  {candidate.split('/')[2]}: {exc}")
            continue
        if hashlib.sha1(target.read_bytes()).hexdigest() == expected_sha1:
            return True
        print(f"  {candidate.split('/')[2]}: SHA-1 mismatch, trying next mirror")
        target.unlink(missing_ok=True)
    return False


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", required=True, help="e.g. 6.11.3")
    ap.add_argument("--arch", default="msvc2022_64")
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--modules", nargs="*", default=[])
    ap.add_argument("--cache", type=Path, default=None, help="archive download cache")
    args = ap.parse_args()

    vtag = args.version.replace(".", "")
    repo = f"{BASE}/qt6_{vtag}/qt6_{vtag}_{args.arch}"
    root = ET.fromstring(fetch(f"{repo}/Updates.xml"))

    wanted = {f"qt.qt6.{vtag}.win64_{args.arch}"}
    wanted |= {f"qt.qt6.{vtag}.addons.{m}.win64_{args.arch}" for m in args.modules}

    packages = {p.findtext("Name"): p for p in root.findall("PackageUpdate")}
    missing = wanted - packages.keys()
    if missing:
        print(f"ERROR: packages not in repository: {sorted(missing)}", file=sys.stderr)
        return 2

    cache = args.cache or (args.out / "_downloads")
    cache.mkdir(parents=True, exist_ok=True)
    # Qt >= 6.11 archives are prefix-relative (bin/, lib/, ...), so extract into
    # <out>/<version>/<arch> to keep the conventional Qt layout.
    prefix = args.out / args.version / args.arch
    prefix.mkdir(parents=True, exist_ok=True)

    for name in sorted(wanted):
        pkg = packages[name]
        version = pkg.findtext("Version")
        archives = [a.strip() for a in (pkg.findtext("DownloadableArchives") or "").split(",") if a.strip()]
        for archive in archives:
            if archive.startswith(SKIP_ARCHIVE_PREFIXES):
                print(f"skip   {archive}")
                continue
            url = f"{repo}/{name}/{version}{archive}"
            expected = fetch(url + ".sha1").decode().split()[0].strip().lower()
            target = cache / archive
            if not target.exists() or hashlib.sha1(target.read_bytes()).hexdigest() != expected:
                print(f"fetch  {archive}")
                if not download_verified(url, target, expected):
                    print(f"ERROR: no mirror delivered {archive} with sha1={expected}", file=sys.stderr)
                    return 3
            print(f"verify {archive} sha1={expected}")
            with py7zr.SevenZipFile(target, "r") as z:
                z.extractall(path=prefix)

    print(f"Qt prefix: {prefix}")
    return 0 if (prefix / "lib" / "cmake" / "Qt6").exists() else 4


if __name__ == "__main__":
    sys.exit(main())
