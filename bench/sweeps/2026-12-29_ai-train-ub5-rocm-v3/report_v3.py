"""Summarize saved observations. Does not rerun inference or open a panel."""

from collections import Counter
from importlib.metadata import version
from pathlib import Path
from statistics import mean

import ai_model_qualify as gate
from bases import inventory
from intake import (
    HOME,
    MODELS,
    PART,
    SPLITS,
    SRC,
    authorize,
    manifest,
    read,
    save,
    sha,
)
from replay import grade, summary


def results(name):
    folder = HOME / name
    training = read(folder / "training.json")
    lock = read(HOME / "models" / (name + ".lock"))
    assert inventory(name) == lock["files"]
    history = {}
    for stage in ("sft", "dpo"):
        run = training[stage]
        assert sha(folder / stage / "adapter_model.safetensors") == run["sha256"]
        history[stage] = {
            "mean_loss": mean(v[0] for v in run["curve"]),
            "steps": len(run["curve"]),
            "peak_bytes": run["peak_bytes"],
            "sha256": run["sha256"],
        }
    cpu = read(folder / "cpu.json")
    gpu = read(folder / "valid.json")
    parity = {}
    for key, a in cpu.items():
        b = [gpu[key][i + j]["logp"] for i in range(0, 48, 12) for j in (0, 2)]
        parity[key] = {
            "n": len(b),
            "agree": sum((x[0] > x[1]) == (y[0] > y[1]) for x, y in zip(a, b, strict=True)),
            "max_logp_delta": max(abs(u - v) for x, y in zip(a, b) for u, v in zip(x, y)),
        }
    result = {
        "base_revision": lock["revision"],
        "base_files_sha256": lock["files"],
        "base_unchanged": True,
        "trainable": training["trainable"],
        "training": history,
        "validation_cpu_gpu": parity,
        "beta": training["beta"],
        "rates": training["rates"],
    }
    for part in ("valid", "sealed"):
        rows = read(HOME / "examples" / (part + ".json"))
        predictions = read(folder / (part + ".json"))
        result[part] = {}
        for arm, answers in predictions.items():
            for r, p in zip(rows, answers, strict=True):
                assert grade(r, p["text"]) == p["grade"] and grade(r, p["raw"]) == p["raw_grade"]
                assert p["grade"]["abstain"] or (p["receipt"] and p["text"] == p["raw"].strip())
            result[part][arm] = {}
            for key in ["all", *SPLITS[part]]:
                group = [p for r, p in zip(rows, answers) if key == "all" or r["family"] == key]
                result[part][arm][key] = {
                    "guarded": summary(group),
                    "raw": summary([dict(p, grade=p["raw_grade"]) for p in group]),
                }
    return result


def report():
    review = authorize()
    seal = read(HOME / "opening.json")
    assert sha(HOME / "check") == seal["bridge"]
    assert sha(HOME / "selection.json") == seal["selection"]
    assert sha(HOME / "audit.json") == seal["audit"]
    assert all(sha(Path(__file__).with_name(k)) == v for k, v in seal["code"].items())
    assert all(sha(HOME / (f + ".json")) == v for f, v in seal["development"].items())
    assert all(sha(SRC / k / r["path"]) == r["sha256"] for k, r in review.items())
    primary = MODELS[1]
    official = gate.Gate(HOME / "gates" / primary)
    event = read(HOME / primary / "gate.json")
    assert [e["action"] for e in official.history()] == ["opened", event["action"]]
    assert official.read() is None and event["action"] in {"qualified", "rejected"}
    assert event.get("reason") != "Checker failed"
    decision = {
        "action": event["action"],
        "reason": event.get("reason"),
        "paired": event.get("paired"),
        "evidence": event.get("evidence"),
        "journal_actions": ["opened", event["action"]],
        "candidate": primary + " DPO with Item 623",
        "control": MODELS[0] + " diagnostic only",
    }
    packs = read(HOME / "model-packs/checks.json")
    assert all(sha(HOME / "model-packs" / p["file"]) == p["sha256"] for p in packs.values())
    counts = {}
    for split, keys in SPLITS.items():
        rows = read(HOME / "examples" / (split + ".json"))
        counts[split] = {
            "owners": len({review[k]["owner"] for k in keys}),
            "boards": len(keys),
            "tasks": dict(Counter(r.get("task", "synthetic") for r in rows)),
            "probes": len(read(HOME / "graphs" / (split + ".json"))),
        }
    metrics = read(HOME / "guidance/metrics.json")
    assert metrics["sha256"] == metrics["retrain_sha256"] == seal["onnx"]
    screen = read(HOME / "screen.json")
    all_rows = manifest()
    report = {
        "commit_base": "9f5214c32466672582064fc78fe53c24151950f3",
        "release_approved": False,
        "active": False,
        "training_approved": True,
        "scope": "local experiment only",
        "device": read(HOME / "device.json"),
        "runtime": {k: version(k) for k in ("torch", "transformers", "peft", "onnx", "onnxruntime", "numpy")},
        "router_sha256": sha(HOME.parent / "ub5/build/hyperroute"),
        "selection_sha256": seal["selection"],
        "split": counts,
        "partitions": PART,
        "audit_sha256": seal["audit"],
        "opening_sha256": sha(HOME / "opening.json"),
        "consent_sha256": sha(HOME / "authorization.json"),
        "reserved_suites": screen["suites"],
        "sources": {
            k: {
                "repository": v["name"],
                "revision": v["revision"],
                "license": review.get(k, v)["license"],
                "split": PART.get(k, "excluded"),
            }
            for k, v in all_rows.items()
        },
        "dropped": [{"project": r["key"], "path": r["path"], "reason": r["reason"]} for r in screen["rejected"]],
        "tier2": metrics,
        "tier3": {m: results(m) for m in MODELS},
        "item634": decision,
        "packs": packs,
    }
    dest = Path(__file__).with_name("results.json")
    if dest.exists():
        assert read(dest) == report
    else:
        save(dest, report)
    print(decision, flush=True)


if __name__ == "__main__":
    report()
