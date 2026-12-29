"""Exercise the repository pack API in a disposable local store. No live deployment."""

import json
from pathlib import Path
from tempfile import TemporaryDirectory

import ai_model_pack as pack
import numpy as np
import onnxruntime as ort
import torch
from advisor import score
from bases import MODELS, inventory, sha
from fit import encode, load
from intake import HOME, SRC, authorize, manifest, read, save
from network import FILE, OUT
from peft import PeftModel

PACKS = HOME / "model-packs"
NAME = MODELS[1]


def notices(sources):
    lines = [
        "Private v4 research only. No release approval. No sharing or live activation.",
        "Adapter requires exact unmodified Qwen base and external Item 623 host.",
        "Raw generations are untrusted. Reject any unsupported or uncited claim.",
        "Only training sources contributed gradients. Layout, connectivity and nominal values only.",
    ]
    terms = {(HOME / "models" / NAME / "LICENSE").read_bytes()}
    for key, row in sources.items():
        upstream = manifest()[key]
        lines.extend(
            [
                "",
                row["part"] + " | " + upstream["name"] + " | " + row["license"],
                upstream["url"],
                row["path"],
                row["revision"],
            ]
        )
        for rel, digest in row["notices"].items():
            path = SRC / key / rel
            assert sha(path) == digest
            terms.add(path.read_bytes())
            lines.append(rel + " " + digest)
    return {
        "NOTICE.txt": ("\n".join(lines) + "\n").encode(),
        "LICENSE.txt": b"\n\n".join(sorted(terms)),
    }


def create(tier):
    review = authorize()
    payload = notices(review)
    if tier == 2:
        ident = "hyperroute-guidance-v4"
        vectors = read(OUT / "a/vectors.json")
        base = pack.digest(pack.encode(vectors["columns"]))
        base_id = "hyperroute/geometry-30"
        payload.update(
            {
                "guidance.onnx": (OUT / "a" / FILE).read_bytes(),
                "features.json": pack.encode(
                    {
                        "columns": vectors["columns"],
                        "nodes": 85,
                        "outputs": "completion logit then 14 conflict logits, mask unused nets",
                    }
                ),
            }
        )
        inputs = [{"nodes": vectors["nodes"], "adjacency": vectors["adjacency"]}]
        outputs = [vectors["logits"]]
        report = "Unqualified routing research. Subset probes only. " + json.dumps(
            read(OUT / "metrics.json")["all"]
        )
        targets = ["onnxruntime-cpu"]
    else:
        ident = "hyperroute-qwen3-4b-dpo-v4"
        base_id = "Qwen/" + NAME
        base = sha(HOME / "models" / (NAME + ".lock"))
        folder = HOME / NAME
        payload.update({k: (folder / "dpo" / k).read_bytes() for k in pack.PAYLOAD[3]})
        indices = [i + j for i in range(0, 72, 12) for j in (0, 2)]
        validation = read(HOME / "examples/valid.json")
        inputs = [
            {k: validation[i][k] for k in ("prompt", "chosen", "rejected")}
            for i in indices
        ]
        scores = read(folder / "valid.json")["dpo"]
        outputs = [scores[i]["logp"][0] > scores[i]["logp"][1] for i in indices]
        report = (
            "Guarded pipeline only. Item 634 "
            + read(folder / "gate.json")["action"]
            + ". No promotion."
        )
        targets = ["rocm-gfx1100-bf16-peft"]
    meta = {
        "pack_id": ident,
        "pack_version": "4.0.0",
        "tier": tier,
        "base_model_id": base_id,
        "base_model_sha256": base,
        "runtime_targets": targets,
        "license": "Apache-2.0",
        "notice_files": pack.NOTICES,
        "source_provenance": [
            manifest()[k]["name"] + "@" + r["revision"] + " " + r["license"]
            for k, r in review.items()
            if r["part"] == "train"
        ],
        "evaluation_summary": {"release_approved": False, "report": report},
        "public_sha256": {k: pack.digest(v) for k, v in payload.items()},
        "verify_vectors": {"inputs": inputs, "outputs": outputs},
    }
    with TemporaryDirectory(dir=HOME / "tmp") as temp:
        for k, v in payload.items():
            (Path(temp) / k).write_bytes(v)
        raw = pack.create(meta, temp)
    dest = PACKS / (ident + ".tar.gz")
    if dest.exists():
        assert dest.read_bytes() == raw
    else:
        dest.write_bytes(raw)
    return dest, base


@torch.inference_mode()
def replay(files, inputs):
    if "guidance.onnx" in files:
        session = ort.InferenceSession(
            files["guidance.onnx"], providers=["CPUExecutionProvider"]
        )
        return [
            session.run(None, {k: np.array(v, dtype="f") for k, v in row.items()})[
                0
            ].tolist()
            for row in inputs
        ]
    with TemporaryDirectory(dir=HOME / "tmp") as temp:
        for key in pack.PAYLOAD[3]:
            (Path(temp) / key).write_bytes(files[key])
        base, tok, _, lock = load(1, "cuda")
        model = PeftModel.from_pretrained(
            base,
            temp,
            local_files_only=True,
            device_map={"": "cuda"},
            torch_device="cuda",
        ).eval()
        values = [score(model, encode(tok, r), "cuda").tolist() for r in inputs]
        assert inventory(NAME) == lock["files"]
        return [a > b for a, b in values]


def test(path, base):
    raw, expected = path.read_bytes(), sha(path)
    meta, files = pack.verify(raw, expected, base)
    assert not meta["evaluation_summary"]["release_approved"]
    assert pack.digest(
        files["guidance.onnx" if meta["tier"] == 2 else "adapter_model.safetensors"]
    ) == (
        read(HOME / "opening.json")["onnx"]
        if meta["tier"] == 2
        else read(HOME / "selection.json")[NAME]["sha256"]
    )
    with TemporaryDirectory(dir=HOME / "tmp") as temp:
        store = pack.Store(temp, base)
        for pos in (0, len(raw) // 2, len(raw) - 1):
            tampered = bytearray(raw)
            tampered[pos] ^= 1
            try:
                store.stage(bytes(tampered), expected)
            except ValueError:
                continue
            raise AssertionError("modified archive accepted")
        store.stage(raw, expected)
        try:
            store.switch(expected, lambda f, x: [])
        except ValueError:
            assert store.layers() is None
        else:
            raise AssertionError("bad replay accepted")
        store.switch(expected, replay)
        assert sha(store.layers()[0]) == expected
        store.switch(None, replay)
        assert store.layers() is None
    return {
        "file": path.name,
        "sha256": expected,
        "base_sha256": base,
        "bytes": len(raw),
        "tamper_rejected": 3,
        "bad_replay_rejected": True,
        "offline_vectors": len(meta["verify_vectors"]["inputs"]),
        "isolated_activation": True,
        "rollback": True,
        "active": False,
        "release_approved": False,
    }


if __name__ == "__main__":
    PACKS.mkdir(exist_ok=True)
    result = {}
    for tier in (2, 3):
        result[str(tier)] = test(*create(tier))
        print(result[str(tier)], flush=True)
    save(PACKS / "checks.json", result)
