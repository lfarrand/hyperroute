"""Produce inactive local research archives. Verify payloads without extracting any tar member."""
from collections import Counter
import gzip
from importlib.metadata import version
import json
from pathlib import Path
from statistics import mean
import tarfile

import ai_model_qualify as gate
from ai_dpo_synthetic import digest
from bases import ROOT, MODELS, inventory, sha

T2 = "hyperroute-tier2-guidance-onnx-v1"
T3 = "hyperroute-circuit-advisor-qwen3-4b-rocm-lora-v1"
MODEL = "hyperroute_tier2_routability_v1.onnx"
GUIDE = ROOT / "guidance"
PACKS = ROOT / "model-packs"


def load(path):
    return json.loads(path.read_text())


def encode(obj):
    return (json.dumps(obj, indent=2, sort_keys=True, allow_nan=False) + "\n").encode()


def cases(part):
    return list(map(json.loads, (ROOT / "circuits" / (part + ".jsonl")).read_text().splitlines()))


def gate_result():
    # The module is staged outside the checkout. Point its metadata reader to the repo.
    gate.ROOT = Path(__file__).resolve().parents[3]
    reserved, development = gate._exclusions()
    layouts = load(ROOT / "routes/dataset.json")
    assert reserved.isdisjoint(r["sha256"] for r in layouts)
    development.update(digest(r["family"]) for r in cases("train"))
    rows = {}
    for part in ("valid", "sealed_holdout"):
        for r in cases(part):
            identity = dict(project=r["family"], family=r["family"], revision=digest(r["parameters"]),
                            shape=digest(r["family"]), ancestors=[digest([r["family"], r["parameters"]])])
            rows[digest(r)] = dict(identity=identity, split="sealed" if part != "valid" else "validation",
                                   unknown=False)
    try:
        gate._partition(rows, development, [], reserved)
    except ValueError as error:
        if str(error) == "Synthetic holdout":
            return dict(eligible=False, reason=str(error), activated=False)
        raise
    raise RuntimeError("Unexpected gate admission")


def advisor(name):
    folder = ROOT / "adapters" / name
    base = load(ROOT / "models" / (name + ".lock"))
    assert inventory(name) == base["files"]
    cpu, gpu = [load(folder / f"valid-{d}.json") for d in ("cpu", "cuda")]
    sealed = load(folder / "sealed_holdout-cuda.json")
    rows = cases("sealed_holdout")
    result = dict(base_inventory_sha256=digest(base), revision=base["revision"],
                  selection=load(ROOT / "selection.json")[name], replay={}, synthetic_test={},
                  reference_sha256=sha(folder / "reference.json"))
    for stage, curve in load(folder / "training.json").items():
        if stage in ("sft", "dpo"):
            losses, norms = zip(*curve.pop("curve"))
            assert sha(folder / stage / "adapter_model.safetensors") == curve["adapter_sha256"]
            curve.update(steps=len(losses), first8=mean(losses[:8]), last8=mean(losses[-8:]),
                         gradient_norm_max=max(norms), loss_mean=mean(losses))
        result[stage] = curve
    reference = load(folder / "reference.json")
    assert reference["parent"] == result["sft"]["adapter_sha256"]
    assert len(reference["logp"]) == result["dpo"]["steps"] == 72
    correct = {}
    for stage, pairs in sealed.items():
        a, b = cpu[stage], gpu[stage]
        assert len(a) == len(b) == 12 and len(pairs) == len(rows) == 36
        delta = [abs(x-y) for left, right in zip(a, b) for x, y in zip(left, right)]
        result["replay"][stage] = dict(n=len(a), max_abs_logp=max(delta), mean_abs_logp=mean(delta),
            same_rank=sum((x > y) == (u > v) for (x, y), (u, v) in zip(a, b)))
        flags = [x > y for x, y in pairs]
        correct[stage] = flags
        counts = Counter({r["family"]: 0 for r in rows})
        counts.update(r["family"] for r, ok in zip(rows, flags) if ok)
        result["synthetic_test"][stage] = dict(n=len(flags), correct=sum(flags), families=counts,
                                                mean_margin=mean(x-y for x, y in pairs))
    result["dpo_loss_of_correct"] = {stage: sum(prev and not now for prev, now in zip(flags, correct["dpo"]))
                                     for stage, flags in correct.items() if stage != "dpo"}
    return result


def pack(name, payload, metadata):
    path = PACKS / name
    path.mkdir(exist_ok=True, parents=True)
    archive = path / (name + ".tar.gz")
    assert all(p.is_file() and not p.is_symlink() and p.name in {*payload, "manifest.json", archive.name}
               for p in path.iterdir())
    files = {}
    for file, data in payload.items():
        (path / file).write_bytes(data)
        files[file] = dict(sha256=sha(path / file), bytes=len(data))
    manifest = dict(name=name, version=1, release_approved=False, signed=False, active=False,
                    license="Apache-2.0", files=files, **metadata)
    record = path / "manifest.json"
    record.write_bytes(encode(manifest))
    names = sorted([*payload, "manifest.json"])
    with gzip.GzipFile(str(archive), "wb", mtime=0) as gz, tarfile.open(fileobj=gz, mode="w") as tar:
        for file in names:
            obj = tarfile.TarInfo(file)
            obj.size = (path / file).stat().st_size
            with (path / file).open("rb") as src:
                tar.addfile(obj, src)
    with tarfile.open(archive) as tar:
        assert tar.getnames() == names
        for member in tar:
            assert member.isfile() and tar.extractfile(member).read() == (path / member.name).read_bytes()
    assert all(sha(path / k) == v["sha256"] for k, v in load(record)["files"].items())
    return dict(archive_sha256=sha(archive), manifest_sha256=sha(record), bytes=archive.stat().st_size)


def main():
    runtime = {k: version(k) for k in ("torch", "transformers", "peft", "onnx", "onnxruntime", "numpy")}
    metrics = load(GUIDE / "metrics.json")
    assert metrics["sha256"] == sha(GUIDE / MODEL)
    assert metrics["data_sha256"] == sha(ROOT / "routes/dataset.json")
    audit = load(ROOT / "circuits/audit.json")
    for part, info in audit["splits"].items():
        assert info["sha256"] == sha(ROOT / "circuits" / (part + ".jsonl"))
    test = {name: advisor(name) for name in MODELS}
    report = dict(device=load(ROOT / "device.json"), runtime=runtime,
                  review_list_sha256=sha(ROOT / "review-only.json"), tier_a_files_used=0,
                  release_approved=False, item634=gate_result(), circuits=audit,
                  tier2=metrics, tier3=test, packs={})
    license_text = (ROOT / "models" / MODELS[1] / "LICENSE").read_bytes()
    report["packs"][T2] = pack(T2, {
        MODEL: (GUIDE / MODEL).read_bytes(), "LICENSE": license_text,
        "NOTICE": b"HyperRoute experimental guidance. Original synthetic layouts only. Inactive.\n",
        "verify_vectors.json": (GUIDE / "vectors.json").read_bytes()},
        dict(runtime=runtime, evaluation=metrics, source="Item 626 synthetic DSNs",
             schema="FP32 nodes [B,85,16], normalized adjacency [B,85,85]. See verify_vectors.json. "
                    "Sigmoid logit 0 for completion and 1..n for conflict count >=40. Ignore padding."))
    name = MODELS[1]
    folder = ROOT / "adapters" / name
    choice = test[name]["selection"]["choice"]
    assert choice == "dpo" and sha(folder / choice / "adapter_model.safetensors") == test[name]["selection"]["adapter"]
    vectors = [dict(prompt=r["prompt"], chosen=r["chosen"], rejected=r["rejected"],
                    cpu=a, gpu=b) for r, a, b in zip(cases("valid"), load(folder / "valid-cpu.json")[choice],
                                                     load(folder / "valid-cuda.json")[choice])]
    card = f"""# Experimental circuit preference adapter

Inactive and unsigned. Item 634 rejects synthetic holdouts. No release approval.
Qwen/{name} at {test[name]['revision']}, frozen BF16, rank 8, alpha 16, query and value projections.
Item 633 generated 72 training pairs for one SFT and one DPO pass. Beta 0.1.
Validation selected {choice} by correct count then mean log probability margin.
See manifest for held-out losses. This tests forced choices with the calculated value supplied.
It does not validate free generation or safe electrical advice. Do not deploy.

Use the exact base and tokenizer offline. Append the string
` Reply accept or refute, then the calculated value in parentheses.` to the prompt.
Apply the chat template with a generation prompt and sum completion and EOS log probabilities.
Compare both answers to the CPU and GPU vectors separately. BF16 scores vary across devices.
"""
    report["packs"][T3] = pack(T3, {
        "adapter_config.json": (folder / choice / "adapter_config.json").read_bytes(),
        "adapter_model.safetensors": (folder / choice / "adapter_model.safetensors").read_bytes(),
        "LICENSE": license_text, "MODEL_CARD.md": card.encode(), "verify_vectors.json": encode(vectors),
        "NOTICE": (f"Qwen Team, Qwen/{name}, Apache-2.0. Base excluded and unchanged.\n"
                   "HyperRoute LoRA delta trained 2026-12-29 on original Item 633 Apache-2.0 cases.\n").encode()},
        dict(runtime=runtime, parent=load(ROOT / "models" / (name + ".lock")), circuits=audit,
             evaluation=test[name], gate=report["item634"]))
    Path(__file__).with_name("results.json").write_bytes(encode(report))
    print(report["packs"])


if __name__ == "__main__":
    main()
