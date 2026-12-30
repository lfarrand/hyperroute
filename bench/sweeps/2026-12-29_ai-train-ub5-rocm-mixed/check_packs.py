"""Reopen both private archives against committed pins and replay shipped vectors offline."""
import numpy as np
import onnxruntime as ort
import torch
from peft import PeftModel

from advisor import score
from bases import MODELS, inventory
from fit import load as load_base, encode
from report import ADAPTER, ONNX, MODEL, PACKS, HERE, load, verify


@torch.inference_mode()
def check():
    pins = load(HERE / "results.json")["packs"]
    for name, ref in pins.items():
        assert verify(name, ref) == ref["bit_flips_rejected"]
    graph = PACKS / ONNX
    runtime = ort.InferenceSession(str(graph / MODEL), providers=["CPUExecutionProvider"])
    v = load(graph / "verify_vectors.json")
    actual, = runtime.run(None, {k: np.array(v[k], dtype="f") for k in ("nodes", "adjacency")})
    assert np.array_equal(actual, v["logits"])
    folder = PACKS / ADAPTER
    model, tok, _, lock = load_base(1, "cuda")
    assert load(folder / "manifest.json")["parent"] == lock
    model = PeftModel.from_pretrained(model, folder, local_files_only=True, device_map={"": "cuda"}).eval()
    rows = load(folder / "verify_vectors.json")
    actual = [score(model, encode(tok, r), "cuda").tolist() for r in rows]
    assert actual == [r["gpu"] for r in rows]
    assert inventory(MODELS[1]) == lock["files"]
    print("Both archives verified, every bit flip rejected, all packed vectors exact")


if __name__ == "__main__":
    check()
