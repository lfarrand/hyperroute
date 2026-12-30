"""Summarize local jobs, seal inactive packs and test each manifest entry against a bit flip."""
import hashlib
from pathlib import Path
from statistics import mean
import shutil

from ai_dpo_synthetic import digest
from bases import MODELS, ROOT, sha, inventory
from package import pack, PACKS, MODEL, encode, load
from corpus import read, DATA
from electrical import electrical
from scope import MIX, SRC, REVIEW, authorize

ONNX = "hyperroute-tier2-guidance-onnx-mixed-v1"
ADAPTER = "hyperroute-circuit-advisor-qwen3-4b-rocm-mixed-v1"
GRAPH = MIX / "guidance"
HERE = Path(__file__).resolve().parent


def summarize(rows, preds):
    outcome = {}
    for arm, observations in preds.items():
        assert len(rows) == len(observations) == 24
        result = dict(n=len(rows), answerable=sum(not r["unknown"] for r in rows))
        for field in ("exact", "citation", "value", "unknown", "abstain"):
            result[field] = sum(p["grade"][field] for p in observations)
        result["electrical"] = sum(electrical(r, p) for r, p in zip(rows, observations))
        result["correct_refusal"] = sum(r["unknown"] and p["grade"]["abstain"] for r, p in zip(rows, observations))
        result["preference"] = sum(p["logp"][0] > p["logp"][1] for p in observations)
        result["lost_values_vs_base"] = sum(electrical(r, b) and not electrical(r, p)
                                            for r, b, p in zip(rows, preds["base"], observations))
        result["lost_citations_vs_base"] = sum(b["grade"]["citation"] and not p["grade"]["citation"]
                                               for b, p in zip(preds["base"], observations))
        outcome[arm] = result
    return outcome


def model_report(name):
    folder = MIX / name
    base = load(ROOT / "models" / (name+".lock"))
    assert inventory(name) == base["files"]
    selection = load(MIX / "selection.json")[name]
    log = load(folder / "training.json")
    assert log["base"] == digest(base)
    reference = load(folder / "reference.json")
    assert reference["tokens"] == log["tokens"] and reference["parent"] == log["sft"]["sha256"]
    assert len(reference["logp"]) == 160
    log["human"] = load(folder / "human-fit.json")["human"]
    valid, cpu = load(folder / "valid.json"), load(folder / "cpu.json")
    log["replay"] = {}
    for arm, values in cpu.items():
        scores = [v["logp"] for v in valid[arm][:6]]
        assert len(values) == len(scores) == 6
        diffs = [abs(a-b) for x, y in zip(values, scores) for a, b in zip(x, y)]
        log["replay"][arm] = dict(max_abs_logp=max(diffs), mean_abs_logp=mean(diffs), n=len(scores),
            rank_agreement=sum((x>y) == (a>b) for (x,y), (a,b) in zip(values, scores)))
        if arm != "base":
            assert sha(folder / arm / "adapter_model.safetensors") == log[arm]["sha256"]
            loss, norm = zip(*log[arm].pop("curve"))
            log[arm].update(steps=len(loss), mean_loss=mean(loss), first4=mean(loss[:4]), last4=mean(loss[-4:]),
                            max_grad_norm=max(norm))
    assert (folder / "opened").read_text() == sha(MIX / "selection.json")
    log.update(selection=selection["choice"], revision=base["revision"], valid=summarize(read("valid"), valid),
               sealed=summarize(read("sealed"), load(folder / "sealed.json")), item634=load(folder / "gate.json"))
    return log


def verify_digest(data, expected):
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError("Digest mismatch")


def integrity(path, expected):
    data = path.read_bytes()
    verify_digest(data, expected)
    changed = bytearray(data)
    changed[len(changed)//2] ^= 1
    try:
        verify_digest(changed, expected)
    except ValueError:
        return 1
    raise AssertionError("Accepted tampering")


def verify(name, pins):
    folder = PACKS / name
    archive = PACKS / (name+".tar.gz")
    count = integrity(archive, pins["archive_sha256"])
    count += integrity(folder / "manifest.json", pins["manifest_sha256"])
    inventory = load(folder / "manifest.json")["files"]
    assert {p.name for p in folder.iterdir()} == {*inventory, "manifest.json", archive.name}
    assert all(p.is_file() and not p.is_symlink() for p in folder.iterdir())
    for file, check in inventory.items():
        assert (folder / file).stat().st_size == check["bytes"]
        count += integrity(folder / file, check["sha256"])
    return count


def make(name, payload, metadata):
    pins = pack(name, payload, metadata)
    target = PACKS / (name+".tar.gz")
    assert not target.is_symlink()
    shutil.copyfile(PACKS / name / target.name, target)
    pins["bit_flips_rejected"] = verify(name, pins)
    return pins


def main():
    review = authorize()
    metrics = load(GRAPH / "metrics.json")
    assert sha(GRAPH / MODEL) == metrics["sha256"]
    assert metrics["data_sha256"] == [sha(ROOT / "routes/dataset.json"), sha(MIX / "routes/real.json")]
    old = load(HERE.parent / "2026-12-29_ai-train-ub5-rocm-7900xtx/results.json")
    report = dict(runtime=old["runtime"], device=load(ROOT / "device.json"), review_sha256=REVIEW,
                  item625=True, release_approved=False, training_approved=True, source_files=29,
                  tier2=metrics, circuits=load(DATA / "audit.json"), tier3={k: model_report(k) for k in MODELS})
    name = MODELS[1]
    common = dict(runtime=report["runtime"], reviewed_inventory_sha256=REVIEW, local_only=True,
                  sources={k: {a: row[a] for a in ("repository", "revision", "option")}
                           for k, row in review.items()})
    notice = """Local experimental artifacts only. No redistribution or activation.
HyperRoute, 2026-12-29. New models derived from numeric features or passive component entries.
Glasgow Interface Explorer contributors, Apache-2.0 option.
Copyright (c) 2025 Antmicro, Apache-2.0. Validation only.
Copyright 2026 NXP, Apache-2.0 option under SHL-2.1. Evaluation only.
"""
    license_text = (ROOT / "models" / name / "LICENSE").read_bytes()
    graph_card = """# Experimental PCB guidance

Inactive. Synthetic generated layouts plus Glasgow net subsets. The two other PCB families
were reserved for validation and testing. Existing wiring, pours and zones were removed.
The fixed graph uses 85 nodes, mean adjacency and 21 columns (see the vector).
Apply sigmoid to logit 0 for complete subset routing, logits 1 to n for any first-pass conflict.
Ignore remaining padded slots. No claim of production routability or independent board DRC.
Review transfer losses by family in the manifest before any use.
"""
    report["packs"] = {ONNX: make(ONNX, {
        MODEL: (GRAPH / MODEL).read_bytes(), "LICENSE": license_text, "NOTICE": notice.encode(),
        "MODEL_CARD.md": graph_card.encode(), "verify_vectors.json": (GRAPH / "vectors.json").read_bytes()},
        dict(common, evaluation=metrics))}
    folder = MIX / name
    choice = report["tier3"][name]["selection"]
    valid = load(folder / "valid.json")[choice]
    cpu = load(folder / "cpu.json")[choice]
    # No sealed prompts or source files enter either archive.
    vectors = [dict(prompt=r["prompt"], chosen=r["chosen"], rejected=r["rejected"], cpu=a, gpu=b["logp"])
               for r, a, b in zip(read("valid")[:6], cpu, valid[:6], strict=True)]
    bsd = (SRC / "ng-rc/COPYING").read_text().split("Modified BSD' ------------------------------")[1]
    bsd = bsd.split("---------------------------------- Xspice")[0].strip()
    assert "Regents" in bsd and "DAMAGE." in bsd
    notice += f"""Qwen Team, Qwen/{name}, Apache-2.0. Frozen base and tokenizer excluded.
New PEFT delta, Item 633 original circuits under Apache-2.0.
feastorg simulation examples, passive entries only, CC0-1.0. No external models.
ngspice RC measurement deck under BSD-3-Clause. Only four passive entries used.

{bsd}
"""
    card = f"""# Experimental passive value and evidence lookup

Local only. Item 634 outcome {report['tier3'][name]['item634']['action']}.
One held-out design family cannot support promotion. Do not activate or distribute.
This {choice} adapter uses Qwen/{name} at {report['tier3'][name]['revision']}.
BF16 base, FP32 LoRA updates, rank 8, alpha 16 on query and value projections.
Mixed optimizer batches used four real entries and one verified synthetic example.
Use the exact tokenizer, user chat template with generation prompt, and sum answer and EOS
log probabilities. The manifest reports greedy results separately from forced choice.
This is a lookup experiment. It provides no general circuit design or safety qualification.
"""
    report["packs"][ADAPTER] = make(ADAPTER, {
        "adapter_model.safetensors": (folder / choice / "adapter_model.safetensors").read_bytes(),
        "adapter_config.json": (folder / choice / "adapter_config.json").read_bytes(),
        "LICENSE": license_text, "NOTICE": notice.encode(), "MODEL_CARD.md": card.encode(),
        "verify_vectors.json": encode(vectors)}, dict(common, parent=load(ROOT / "models" / (name+".lock")),
            evaluation=report["tier3"][name], circuits=report["circuits"]))
    (HERE / "results.json").write_bytes(encode(report))
    print(report["packs"])


if __name__ == "__main__":
    main()
