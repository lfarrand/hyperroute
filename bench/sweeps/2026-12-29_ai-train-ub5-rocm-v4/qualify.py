"""Item 634 journal, owner grants, partition and scoring. Never activate a candidate."""

import hashlib
import json
import subprocess
import sys
from pathlib import Path

import ai_model_qualify as gate
from ai_dpo_synthetic import digest
from bases import MODELS, ROOT, sha
from fit import read
from intake import HOME as MIX
from intake import PART, authorize
from replay import grade


def load(path):
    return json.loads(path.read_bytes())


def identity(project, revision, ancestors=()):
    # Group every sheet, variant and example of a project, including descendant inputs.
    return {
        "project": project,
        "family": load(MIX / "audit.json").get(project, {}).get("owner", project),
        "revision": revision,
        "shape": load(MIX / "audit.json")
        .get(project, {})
        .get("geometry", digest(["design-group", project])),
        "ancestors": list(ancestors),
    }


def sources(folder, name, review, base):
    assets, grants = {}, {}

    def add(key, project, license_id, ancestors=()):
        grants[key] = {
            "identity": identity(project, key, ancestors),
            "license": license_id,
            "allow": ["train"],
        }

    add(base, name, "Apache-2.0")
    for row in read("train"):
        if row["kind"] == "synthetic":
            add(
                row["verifier_sha256"],
                row["family"],
                "Apache-2.0",
                [digest(row["parameters"])],
            )
        else:
            project = row["family"]
            assert (
                PART[project] == "train"
                and row["source_sha256"] == review[project]["sha256"]
            )
            add(row["source_sha256"], project, review[project]["license"])
    uses = {k: ["train"] for k in grants if k != base}
    assets[base] = {
        "kind": "model",
        "license": "Apache-2.0",
        "route": False,
        "uses": {base: ["train"]},
        "parents": [],
    }
    parent = base
    for stage in ("sft", "dpo"):
        key = sha(folder / stage / "adapter_model.safetensors")
        assets[key] = {
            "kind": "lora" if stage == "sft" else stage,
            "license": "Apache-2.0",
            "route": False,
            "uses": uses,
            "parents": [parent],
        }
        parent = key
    return {
        "licenses": sorted({r["license"] for r in grants.values()}),
        "sources": grants,
        "artifacts": assets,
    }


def observation(row, prediction, retrieval):
    checked = grade(row, prediction["text"])
    assert checked == prediction["grade"]
    assert checked["abstain"] or (
        prediction["receipt"] and prediction["raw"].strip() == prediction["text"]
    )
    if row["unknown"]:
        assert checked["abstain"] and prediction["receipt"]
    correct = checked["value"] and checked["citation"]
    return {
        "text": prediction["text"],
        "correct": correct,
        "citation": checked["citation"],
        "abstained": checked["abstain"],
        "connected": 0,
        "drc": 0,
        "unsupported": int(not (checked["abstain"] or correct)),
        "verifier": True,
        "steps": 32,
        "retrieval": retrieval,
    }


def evaluate(index=1):
    assert index == 1
    review = authorize()
    name = MODELS[index]
    folder = MIX / name
    gate.ROOT = Path(__file__).resolve().parents[3]
    local = gate.Gate(MIX / "gates" / name)
    assert not (folder / "opened").exists() and local.read() is None
    base = digest(load(ROOT / "models" / (name + ".lock")))
    decision = load(MIX / "selection.json")[name]
    candidate = folder / decision["choice"] / "adapter_model.safetensors"
    registry = sources(folder, name, review, base)
    local.registry.write_bytes(gate.canonical_json(registry))
    cases, keys = {}, {}
    for part in ("valid", "sealed"):
        keys[part] = []
        for row in read(part):
            assert row["kind"] == "human_design" and PART[row["family"]] == part
            key = digest(row["prompt"])
            keys[part].append(key)
            cases[key] = {
                "identity": identity(row["family"], row["source_sha256"]),
                "split": "sealed" if part == "sealed" else "validation",
                "unknown": row["unknown"],
            }
    assert len(cases) == 168 and len(keys["sealed"]) == 96
    assert sha(MIX / "selection.json") == load(MIX / "opening.json")["selection"]
    retrieval = digest(
        {"external_retrieval": False, "evidence": "identical inline table"}
    )

    def checker(plan, data, current):
        assert (
            current is None and hashlib.sha256(data).hexdigest() == decision["sha256"]
        )
        assert plan["base"] == base and plan["retrieval"] == retrieval
        subprocess.run(
            [
                sys.executable,
                str(Path(__file__).with_name("replay.py")),
                str(index),
                "sealed",
            ],
            check=True,
        )
        # One opening for the complete panel. The small model is descriptive only.
        subprocess.run(
            [sys.executable, str(Path(__file__).with_name("replay.py")), "0", "sealed"],
            check=True,
        )
        results = {}
        for part in ("valid", "sealed"):
            preds = load(folder / (part + ".json"))
            for i, (key, row) in enumerate(zip(keys[part], read(part), strict=True)):
                # No prior adapter or external index. Both unchanged controls use the same inline facts.
                unchanged = preds["base"][i]
                results[key] = {
                    "base": observation(row, unchanged, None),
                    "retrieval": observation(row, unchanged, retrieval),
                    "current": observation(row, unchanged, retrieval),
                    "candidate": observation(
                        row, preds[decision["choice"]][i], retrieval
                    ),
                }
        return {"plan": digest(plan), "cases": results, "boards": {}}

    outcome = local.evaluate(
        candidate,
        decision["sha256"],
        cases,
        checker,
        base=base,
        retrieval=retrieval,
        markers=["hr-ai-training", "lee@leefarrand.com"],
    )
    print(outcome, flush=True)
    assert [r["action"] for r in local.history()] == ["opened", outcome["action"]]
    assert outcome.get("reason") != "Checker failed"
    (folder / "gate.json").write_bytes(gate.canonical_json(outcome))
    assert local.read() is None and (folder / "sealed.json").exists()


if __name__ == "__main__":
    evaluate()
