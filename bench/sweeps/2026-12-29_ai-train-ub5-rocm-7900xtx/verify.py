"""Recheck archived bytes against the report and run packaged vectors offline."""
import os
from pathlib import Path

import numpy as np
import onnxruntime as ort
import torch
from peft import PeftModel
from transformers import AutoModelForCausalLM, AutoTokenizer

from advisor import encode, score
from bases import ROOT, MODELS, inventory, sha
from device import init
from package import load, MODEL, PACKS, T2, T3


def check(name):
    folder = PACKS / name
    pins = load(Path(__file__).with_name("results.json"))["packs"][name]
    assert sha(folder / (name + ".tar.gz")) == pins["archive_sha256"]
    assert sha(folder / "manifest.json") == pins["manifest_sha256"]
    manifest = load(folder / "manifest.json")
    expected = {*manifest["files"], "manifest.json", name + ".tar.gz"}
    assert {f.name for f in folder.iterdir()} == expected
    assert all(f.is_file() and not f.is_symlink() for f in folder.iterdir())
    for file, spec in manifest["files"].items():
        assert spec == dict(bytes=(folder / file).stat().st_size, sha256=sha(folder / file))
    return folder, manifest, load(folder / "verify_vectors.json")


@torch.inference_mode()
def verify():
    assert os.environ["HF_HUB_OFFLINE"] == "1"
    init()
    path, _, vectors = check(T2)
    runtime = ort.InferenceSession(str(path / MODEL), providers=["CPUExecutionProvider"])
    output, = runtime.run(None, {k: np.array(vectors[k], "f") for k in ("nodes", "adjacency")})
    assert np.array_equal(output, vectors["logits"])
    print("ONNX verification passed", flush=True)
    path, manifest, rows = check(T3)
    name = MODELS[1]
    assert inventory(name) == manifest["parent"]["files"]
    base = ROOT / "models" / name
    tokenizer = AutoTokenizer.from_pretrained(base, local_files_only=True)
    model = AutoModelForCausalLM.from_pretrained(base, dtype=torch.bfloat16, local_files_only=True,
                                               attn_implementation="eager", device_map={"": "cuda"})
    model = PeftModel.from_pretrained(model, path, local_files_only=True, device_map={"": "cuda"}).eval()
    observed = [score(model, encode(tokenizer, row), "cuda").tolist() for row in rows]
    expected = [row["gpu"] for row in rows]
    print("Max packed score difference", np.max(np.abs(np.subtract(observed, expected))))
    assert observed == expected


if __name__ == "__main__":
    verify()
