"""Model registry (Spike A item 2): allow-list, rejection, hash check, offline loading."""
from __future__ import annotations

import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from eda_fm_worker import registry  # noqa: E402

MODELS_DIR = registry.DEFAULT_MODELS_DIR


def test_lock_lists_the_spike_models_with_pinned_revisions_and_hashes():
    lock = registry.load_lock()
    keys = {m["key"] for m in lock["models"]}
    # Spike A (time series), Spike C (assistant GGUF and the newer Ask candidates), Spike D (text and image embeddings)
    assert keys == {"ttm-r2", "tspulse-r1", "chronos-bolt-tiny", "chronos-bolt-small", "qwen3-4b-q4km",
                    "minilm-l6-v2", "minilm-l6-v2-onnx", "bge-small-en-v1.5", "multilingual-e5-small",
                    "siglip-base-224", "siglip2-base-224", "openclip-b32-laion2b",
                    "qwen35-4b-q4km", "granite41-3b-q4km", "nemotron3-nano-4b-q4km",
                    "strands-decider-2b-v21", "qwen35-2b-base"}
    allowed = set(lock["allowed_licences"])
    for m in lock["models"]:
        assert len(m["revision"]) == 40 and all(c in "0123456789abcdef" for c in m["revision"]), m["key"]
        weights = [spec for spec in m["files"].values() if (spec["size"] or 0) > 1_000_000]
        assert weights, f"{m['key']}: no weight file"
        for spec in weights:  # every weight file is hash-pinned
            assert len(spec["sha256"]) == 64, m["key"]
        # a licence outside the list only for a model the user downloads on request, never bundled
        assert m["licence"] in allowed or (m.get("optional_download") and m["licence"] in lock["optional_download_licences"]), m["key"]
    spike_a = {m["key"]: m for m in lock["models"] if m["key"] in {"ttm-r2", "tspulse-r1", "chronos-bolt-tiny", "chronos-bolt-small"}}
    for m in spike_a.values():
        assert m["licence"] == "apache-2.0" and "model.safetensors" in m["files"], m["key"]


def test_research_only_ttm_is_rejected_and_unknown_repos_are_refused():
    for rid in ("ibm-research/ttm-research-r2", "ibm/ttm-research-r2"):
        with pytest.raises(registry.RegistryError) as e:
            registry.find(rid)
        assert e.value.kind == "rejected"
    with pytest.raises(registry.RegistryError) as e:
        registry.find("amazon/chronos-bolt-base")  # real model, but not in the lock
    assert e.value.kind == "not_allowed"


def test_a_non_commercial_licence_is_refused_even_if_listed():
    lock = registry.load_lock()
    lock = json.loads(json.dumps(lock))
    lock["models"][0]["licence"] = "cc-by-nc-sa-4.0"
    with pytest.raises(registry.RegistryError) as e:
        registry.find("ttm-r2", lock)
    assert e.value.kind == "licence"


def test_hash_mismatch_and_missing_files_are_structured_errors(tmp_path):
    entry = registry.ModelEntry("x", "org/x", "0" * 40, "apache-2.0",
                                {"model.safetensors": {"size": 4, "sha256": "0" * 64}})
    with pytest.raises(registry.RegistryError) as e:
        registry.verify(entry, tmp_path)
    assert e.value.kind == "missing"
    folder = entry.local_dir(tmp_path)
    folder.mkdir(parents=True)
    (folder / "model.safetensors").write_bytes(b"abcd")
    with pytest.raises(registry.RegistryError) as e:
        registry.verify(entry, tmp_path)
    assert e.value.kind == "hash_mismatch"


def _models_present() -> bool:
    try:
        for e in registry.entries():
            registry.verify(e, MODELS_DIR)
        return True
    except registry.RegistryError:
        return False


LOADERS = {
    "ttm-r2": "from tsfm_public import TinyTimeMixerForPrediction as M; m = M.from_pretrained(p)",
    "tspulse-r1": "from tsfm_public.models.tspulse import TSPulseForReconstruction as M; m = M.from_pretrained(p, num_input_channels=1, mask_type='user')",
    "chronos-bolt-tiny": "import torch; from chronos import BaseChronosPipeline as M; m = M.from_pretrained(p, device_map='cpu', torch_dtype=torch.float32)",
    "chronos-bolt-small": "import torch; from chronos import BaseChronosPipeline as M; m = M.from_pretrained(p, device_map='cpu', torch_dtype=torch.float32)",
}


@pytest.mark.skipif(not _models_present(), reason="models not fetched (scripts/fetch_models.py)")
@pytest.mark.parametrize("key", sorted(LOADERS))
def test_every_model_loads_offline_from_its_verified_folder(key):
    folder = registry.resolve(key, MODELS_DIR)
    env = dict(os.environ)
    env.update({"HF_HUB_OFFLINE": "1", "TRANSFORMERS_OFFLINE": "1", "CUDA_VISIBLE_DEVICES": "",
                # any network attempt would go to a closed port and fail loudly
                "HTTPS_PROXY": "http://127.0.0.1:9", "HTTP_PROXY": "http://127.0.0.1:9", "NO_PROXY": ""})
    code = f"p = r'{folder}'; {LOADERS[key]}; print('LOADED', type(m).__name__)"
    r = subprocess.run([sys.executable, "-I", "-c", code], env=env, capture_output=True, text=True, timeout=300)
    assert r.returncode == 0, r.stderr[-2000:]
    assert "LOADED" in r.stdout


def test_an_optional_download_licence_needs_the_optional_flag():
    lock = registry.load_lock()
    assert registry.find("nemotron3-nano-4b-q4km", lock).licence == "NVIDIA Open Model License (other)"
    for m in lock["models"]:
        if m["key"] == "nemotron3-nano-4b-q4km":
            m["optional_download"] = False
    with pytest.raises(registry.RegistryError) as e:
        registry.find("nemotron3-nano-4b-q4km", lock)
    assert e.value.kind == "licence"
