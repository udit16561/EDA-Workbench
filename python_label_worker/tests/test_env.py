"""Label & Improve environment (Spike D): exactly the locked set, CPU-only, permissive licences."""
from __future__ import annotations

import importlib.metadata as md
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / "requirements.lock"

# Licence policy (CLAUDE.md, docs/DEPENDENCIES.md): permissive + MPL-2.0 (unmodified), BSL-1.0, PSF.
ALLOWED = re.compile(
    r"MIT|BSD|Apache|ISC|Zlib|MPL-2\.0|BSL-1\.0|PSF|Python Software Foundation|0BSD|CC0|MIT-CMU|CNRI-Python",
    re.IGNORECASE,
)
FORBIDDEN = re.compile(r"\bGPL\b|AGPL|LGPL|non-commercial|CC-BY-NC|research", re.IGNORECASE)


def _norm(name: str) -> str:
    return re.sub(r"[-_.]+", "-", name).lower()


def _locked() -> dict[str, str]:
    pins = {}
    for line in LOCK.read_text(encoding="utf-8").splitlines():
        m = re.match(r"^([A-Za-z0-9_.\-]+)==([^\s\\;]+)", line)
        if m:
            pins[_norm(m.group(1))] = m.group(2)
    return pins


def _licence(dist: md.Distribution) -> str:
    meta = dist.metadata
    expr = meta.get("License-Expression") or ""
    classifiers = [c.split("::")[-1].strip() for c in (meta.get_all("Classifier") or []) if c.startswith("License ::")]
    return " ; ".join(x for x in [expr, *classifiers, (meta.get("License") or "").splitlines()[0] if meta.get("License") else ""] if x)


def test_python_is_312_from_the_tools_folder():
    assert sys.version_info[:2] == (3, 12)
    # uv-managed interpreter under the tools root, never a system install
    base = Path(sys.base_prefix).as_posix().lower()
    assert "/tools/python/" in base, base


def test_torch_is_cpu_only():
    import torch

    assert torch.__version__.endswith("+cpu"), torch.__version__
    assert not torch.cuda.is_available()


def test_installed_set_matches_the_lock_exactly():
    locked = _locked()
    assert len(locked) > 40
    installed = {_norm(d.metadata["Name"]): d.version for d in md.distributions()}
    for name, version in locked.items():
        assert installed.get(name) == version, f"{name}: installed {installed.get(name)} != locked {version}"
    extra = set(installed) - set(locked) - {"pip", "setuptools", "wheel"}
    assert not extra, f"not in the lock: {sorted(extra)}"


def test_pack_lock_is_a_network_free_subset_of_this_environment():
    """So the licence check below also covers what the AI pack ships (scripts/package_aipack.ps1)."""
    text = (ROOT / "requirements-pack.lock").read_text(encoding="utf-8")
    pack = dict(re.findall(r"^([A-Za-z0-9_.-]+)==([0-9][^ ;]*)", text, flags=re.M))
    assert {"onnxruntime", "tokenizers", "umap-learn", "scikit-learn", "pyarrow"} <= set(pack)
    assert not set(pack) & {"torch", "transformers", "huggingface-hub", "hf-xet", "httpx2", "httpcore2"}
    locked = _locked()
    assert {n: v for n, v in pack.items() if locked.get(_norm(n)) != v} == {}


def test_pipeline_packages_import():
    import open_clip  # noqa: F401
    import sklearn.cluster
    import transformers  # noqa: F401
    import umap  # noqa: F401

    assert hasattr(sklearn.cluster, "HDBSCAN"), "scikit-learn >= 1.3 has HDBSCAN"
    assert md.version("open-clip-torch") == _locked()["open-clip-torch"]


def test_every_package_licence_is_allowed():
    bad = []
    for dist in md.distributions():
        lic = _licence(dist)
        if not lic or FORBIDDEN.search(lic) or not ALLOWED.search(lic):
            bad.append(f"{dist.metadata['Name']} {dist.version}: {lic or '(none)'}")
    assert not bad, "licences outside the policy:\n" + "\n".join(bad)
