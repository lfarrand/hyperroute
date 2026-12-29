"""Summarize saved observations. Does not rerun inference or open a panel."""

from collections import Counter
from importlib.metadata import version
from math import comb
from pathlib import Path
from statistics import mean

import ai_model_qualify as gate
from bases import inventory, verify_bases
from intake import (
    EXTRA,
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
        b = [gpu[key][i + j]["logp"] for i in range(0, 72, 12) for j in (0, 2)]
        parity[key] = {
            "n": len(b),
            "agree": sum(
                (x[0] > x[1]) == (y[0] > y[1]) for x, y in zip(a, b, strict=True)
            ),
            "max_logp_delta": max(
                abs(u - v) for x, y in zip(a, b) for u, v in zip(x, y)
            ),
        }
    result = {
        "base_revision": lock["revision"],
        "base_files_sha256": lock["files"],
        "base_unchanged": True,
        "trainable": training["trainable"],
        "rank": 8,
        "base_dtype": "BF16",
        "adapter_dtype": "FP32",
        "sft_reference_sha256": sha(folder / "reference.json"),
        "training_tokens_sha256": training["tokens"],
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
                assert (
                    grade(r, p["text"]) == p["grade"]
                    and grade(r, p["raw"]) == p["raw_grade"]
                )
                assert p["grade"]["abstain"] or (
                    p["receipt"] and p["text"] == p["raw"].strip()
                )
            result[part][arm] = {}
            for key in ["all", *SPLITS[part]]:
                group = [
                    p
                    for r, p in zip(rows, answers)
                    if key == "all" or r["family"] == key
                ]
                result[part][arm][key] = {
                    "guarded": summary(group),
                    "raw": summary([dict(p, grade=p["raw_grade"]) for p in group]),
                }
        for arm, answers in predictions.items():
            assert not any(p["grade"]["unsupported"] for p in answers)
            assert all(
                p["receipt"] and p["grade"]["abstain"]
                for r, p in zip(rows, answers, strict=True)
                if r["unknown"]
            )
            by_task = {}
            for task in sorted({r["task"] for r in rows}):
                subset = [
                    p for r, p in zip(rows, answers, strict=True) if r["task"] == task
                ]
                by_task[task] = {
                    "n": len(subset),
                    "raw_exact": sum(p["raw_grade"]["exact"] for p in subset),
                    "guarded_exact": sum(p["grade"]["exact"] for p in subset),
                }
            result[part][arm]["tasks"] = by_task
        for mode in ("grade", "raw_grade"):
            pairs = list(
                zip(rows, predictions["base"], predictions["dpo"], strict=True)
            )
            diff = {
                k: sum(
                    int(b[mode]["exact"]) - int(a[mode]["exact"])
                    for r, a, b in pairs
                    if r["family"] == k and not r["unknown"]
                )
                for k in SPLITS[part]
            }
            wins = sum(v > 0 for v in diff.values())
            losses = sum(v < 0 for v in diff.values())
            n = wins + losses
            result[part]["guarded_pairs" if mode == "grade" else "raw_pairs"] = {
                "known_deltas": diff,
                "known_regressions": sum(
                    not r["unknown"] and a[mode]["exact"] and not b[mode]["exact"]
                    for r, a, b in pairs
                ),
                "wins": wins,
                "ties": len(diff) - n,
                "losses": losses,
                "one_sided_p": sum(comb(n, j) for j in range(wins, n + 1)) / 2**n,
            }
    return result


def report():
    verify_bases()
    review = authorize()
    seal = read(HOME / "opening.json")
    assert sha(HOME / "check") == seal["bridge"]
    assert sha(HOME / "build/hyperroute") == seal["router"]
    assert sha(HOME / "authorization.json") == seal["authorization"]
    assert sha(HOME / "preflight.json") == seal["preflight"]
    assert sha(HOME / "graphs/synthetic.json") == seal["synthetic"]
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
    assert all(
        sha(HOME / "model-packs" / p["file"]) == p["sha256"] for p in packs.values()
    )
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
        "commit_base": "035be480f85707aac9e57741910a5406f0a83a66",
        "release_approved": False,
        "active": False,
        "training_approved": True,
        "scope": "local experiment only",
        "device": read(HOME / "device.json"),
        "runtime": {
            k: version(k)
            for k in ("torch", "transformers", "peft", "onnx", "onnxruntime", "numpy")
        },
        "router_sha256": sha(HOME / "build/hyperroute"),
        "bridge_sha256": seal["bridge"],
        "ngspice_sha256": sha(HOME / "ng/usr/bin/ngspice"),
        "development_sha256": seal["development"],
        "synthetic_graphs_sha256": seal["synthetic"],
        "manifest_sha256": read(HOME / "authorization.json")["manifests"],
        "screen_sha256": sha(HOME / "screen.json"),
        "disposition_by_entry": screen["review"],
        "screen_counts": dict(Counter(screen["review"].values())),
        "preflight": read(HOME / "preflight.json"),
        "item625_projects": len(review) + len(MODELS) + 1,
        "additional_board_owners": sorted(
            k for k, r in review.items() if r["id"] in EXTRA
        ),
        "item633": {
            "native_and_ngspice": counts["train"]["tasks"]["synthetic"],
            "impedance_checks": counts["train"]["tasks"]["synthetic"] // 2,
        },
        "pilot": "18 training owners, Qwen3-4B only, discarded before selection or opening. No weights reused.",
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
                "id": v["id"],
                **{
                    field: review[k][field]
                    for field in ("sha256", "geometry", "git_blob", "evidence_sha256")
                    if k in review
                },
                "license": review.get(k, v)["license"],
                "split": PART.get(k, "excluded"),
            }
            for k, v in all_rows.items()
        },
        "dropped": [
            {"project": r["key"], "path": r["path"], "reason": r["reason"]}
            for r in screen["rejected"]
        ],
        "tier2": metrics,
        "tier3": {m: results(m) for m in MODELS},
        "item634": decision,
        "packs": packs,
    }
    model, fixed = metrics["all"]["model"], metrics["all"]["fixed"]
    metrics["beats_baseline"] = {
        f"{task}_{key}": (
            model[task][key] < fixed[task][key]
            if key == "brier"
            else model[task][key] > fixed[task][key]
        )
        if model[task][key] is not None and fixed[task][key] is not None
        else None
        for task in ("congestion", "complete")
        for key in ("auc", "brier")
    }
    for key in ("top3_hit", "completion_precision3"):
        metrics["beats_baseline"][key] = (
            model[key] > fixed[key] if model[key] is not None else None
        )
    if event["action"] == "qualified":
        for part in ("valid", "sealed"):
            assert (
                report["tier3"][primary][part]["guarded_pairs"]["known_regressions"]
                == 0
            )
    dest = Path(__file__).with_name("results.json")
    if dest.exists():
        assert read(dest) == report
    else:
        save(dest, report)
    print(decision, flush=True)


if __name__ == "__main__":
    report()
