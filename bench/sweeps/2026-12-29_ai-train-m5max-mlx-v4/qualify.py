#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run one sealed decision. Check each attempted claim before presentation."""
from collections import Counter
import math
import json
import sys
from pathlib import Path
import traceback

from evidence import (BASES, M, ROOT, S, SPLIT, check, consent, digest, encode, lib, query,
                      read, receipt, resistance, save, sha)
from data import CHOICES, MISSING, facts, split, spice
from train import DATA, batches, choices, log_probs, logits, offline, supervised, validation
import ai_model_qualify as gate

gate.ROOT = ROOT
E = M/"decision"
ARMS = ("base15", "sft15", "dpo15", "base4", "sft4", "dpo4")
RETRIEVAL = sha(encode(dict(enabled=False, sources=[])))
MARKERS = ["hr-ai-training", "hr-blitz", "lee@leefarrand.com", "usb-c-power-adapter#"]
NUM = ("resistance", "drop", "power")


def key(row):
    return sha(row["prompt"].encode())


def adapter(w):
    path = M/"runs"/w["tag"]/str(w["epoch"])
    check({p.name: digest(p) for p in path.iterdir()} == w["adapter"], "Changed checkpoint")
    return path


def answer(model, tok, rows, size=8):
    import mlx.core as mx
    labels = []
    for batch in batches(tok, rows, size):
        distribution = logits(model, batch)
        check(mx.all(mx.isfinite(distribution)).item(), "Nonfinite logit")
        labels.extend(CHOICES[n] for n in mx.argmax(distribution, axis=1).tolist())
    return labels


def infer(arm, preflight=False):
    from mlx_lm import load
    import mlx.core as mx
    lib.safe_device()
    lib.guard()
    consent()
    check(digest(M/"dataset.json") == DATA, "Changed splits")
    decision = read(M/"selection.json" if preflight else E/"frozen.json")
    idx = int(arm.endswith("4"))
    selected = decision["winners"][idx]
    name = BASES[idx]
    base = lib.base_info(name)
    metrics = read(M/"runs"/selected["tag"]/"metrics.json")
    if arm.startswith("sft"):
        selected = dict(selected, **metrics["epochs"][0])
    path = None if arm.startswith("base") else str(adapter(selected))
    model, tok = load(str(lib.path(name)), adapter_path=path)
    model.eval()
    valid = split("validation")
    val = validation(model, supervised(tok, valid, 8))
    expected = selected["valid"] if path else metrics["initial_valid"]
    check(math.isclose(val, expected, abs_tol=1e-5), "Reload disagreement")
    if preflight:
        if arm.startswith("sft"):
            references = read(M/"runs"/selected["tag"]/"references.json")
            check(sha(encode(references)) == metrics["reference_sha256"], "Changed reference")
            examples = supervised(tok, split("train"), 7)
            for i in (0, len(examples)//2, len(examples)-1):
                batch, good = examples[i]
                chosen, rejected, a, b = references[i]
                actual = log_probs(model, batch, good, mx.array(rejected))
                check(good.tolist() == chosen and [z.tolist() for z in actual] == [a, b],
                      "SFT reference replay mismatch")
            print("Matched first, middle and last reference batches", arm, flush=True)
        print("Reloaded", arm, val, flush=True)
        return
    # Only prompts cross the worker boundary. Evaluate validation separately to keep padding fixed.
    sealed = json.load(sys.stdin)
    check(all(list(row) == ["prompt"] for row in sealed), "Unexpected labels")
    rows = valid+sealed
    outputs = answer(model, tok, valid)+answer(model, tok, sealed)
    check(lib.base_info(name) == base, "Base changed during evaluation")
    save(E/(arm+".json"), dict(valid=val, peak_bytes=mx.get_peak_memory(), offline=True,
                                choices=dict(zip(map(key, rows), outputs, strict=True))))
    print(arm, len(outputs), val, flush=True)


def live(keys):
    inventory = consent()
    table = {}
    for family in keys:
        entry = inventory[family]
        path = S/family/entry["pcb"]
        project = query.DesignProject(str(path))
        for p, h in entry["files"].items():
            check(digest(S/family/p) == h, "Changed project")
        for i, original in enumerate(facts(family)["rows"]):
            row = dict(original)
            stamp = row.pop("receipt")
            check(receipt(project, row) == stamp, "Item 623 refused live evidence")
            table[family, i] = row, stamp
        check(digest(path) == facts(family)["pcb"], "Stale board")
    return table


def verify(table, row, label):
    """No access to training labels. Reject any unsupported token or choice."""
    part, stamp = table[row["family"], row["index"]]
    check(stamp == row["source"] and label in CHOICES, "Wrong source or label")
    if label == "UNKNOWN" or row["task"] in MISSING:
        return None
    chosen = row["choices"][CHOICES.index(label)]
    pin, task = row["pin"], row["task"]
    ohms = resistance(part["value"])
    if task in ("drop", "power"):
        result = spice(int(ohms), row["current"])
        check(result == row["solver"], "Solver disagrees")
        correct = str(result["uv" if task == "drop" else "pw"])
    elif task == "resistance":
        check(ohms is not None, "Value unavailable")
        correct = ohms
    elif task == "tool":
        correct = f"verify_claims({part['ref']}.{pin}={part['pins'][pin]})"
    elif task == "across":
        other = "2" if pin == "1" else "1"
        check(other in part["pins"] and part["pins"][other] != part["pins"][pin], "Ambiguous path")
        correct = part["pins"][pin]
    elif task == "pad_net":
        correct = part["pins"][pin]
    elif task == "pad_number":
        correct = next(p for p, n in part["pins"].items() if n == part["pins"][pin])
    else:
        raise ValueError("Unknown task")
    if chosen != correct:
        return None
    cite = row["family"]+"#"+part["ref"]+("."+pin if task not in NUM else "")
    claim = dict(value=chosen, citation=cite, evidence=stamp)
    if task in ("drop", "power"):
        claim["deck"] = result["deck"]
    return claim


def identity(family):
    if family in sum(SPLIT.values(), []):
        board = facts(family)
        revision, shape = board["pcb"], board["geometry"]
    else:
        revision, shape = lib.PINS["ai_dpo_synthetic"], "synthetic:"+family
        revision, shape = sha(revision.encode()), sha(shape.encode())
    return dict(project=family, family=family, revision=revision, shape=shape, ancestors=[])


def registry(selected):
    inventory = consent()
    base = lib.EXPECTED[selected["name"]]
    sources = {base: dict(identity=dict(project=selected["name"], family=selected["name"],
                         revision=base, shape=sha(selected["name"].encode()), ancestors=[]),
                         license="Apache-2.0", allow=["train"])}
    for row in split("train"):
        family = row["family"]
        grant = "Apache-2.0" if row["task"] == "synthetic" else inventory[family]["license"]
        sources[row["source"]] = dict(identity=identity(family), license=grant, allow=["train"])
    artifact = dict(kind="lora", license="Apache-2.0", route=False, parents=[],
                    uses={s: ["train"] for s in sources})
    sft = read(M/"runs"/selected["tag"]/"metrics.json")["epochs"][0]
    parent = sft["adapter"]["adapters.safetensors"]
    check(digest(adapter(dict(selected, **sft))/"adapters.safetensors") == parent, "Reference weights")
    dpo = dict(artifact, kind="dpo", parents=[parent])
    return dict(licenses=sorted({s["license"] for s in sources.values()}), sources=sources,
                artifacts={parent: artifact, selected["adapter"]["adapters.safetensors"]: dpo})


def scores(table, rows, outputs):
    totals, groups, tasks, observations = Counter(), {}, {}, {}
    for r in rows:
        label = outputs[key(r)]
        claim = verify(table, r, label)
        correct = label == r["target"]
        unknown = r["task"] in MISSING
        num = r["task"] in NUM
        check(bool(claim) == (correct and not unknown), "Independent verdict disagreement")
        if claim:
            check(claim["evidence"] == r["source"], "Changed citation")
        raw = dict(questions=1, unsupported=int(bool(claim) and not correct), known=int(not unknown), correct=int(bool(claim)),
                   numeric=int(num), numeric_ok=int(num and correct), missing=int(unknown),
                   raw_unknown_ok=int(unknown and correct), final_unknown_ok=int(unknown and not claim),
                   raw_abstained=int(label == "UNKNOWN"),
                   over_refusals=int(not unknown and label == "UNKNOWN"),
                   guarded_exact=int(bool(claim) or unknown), withheld=int(not claim and label != "UNKNOWN"),
                   citation_ok=int(bool(claim)), raw_exact=int(correct))
        totals.update(raw)
        groups.setdefault(r["family"], Counter()).update(raw)
        tasks.setdefault(r["task"], Counter()).update(raw)
        observations[key(r)] = dict(text=encode(claim).decode() if claim else "UNKNOWN",
                                    correct=bool(claim), citation=bool(claim), abstained=not claim,
                                    unsupported=raw["unsupported"], connected=0, drc=0, verifier=True, steps=1)
    return dict(total=totals, families=groups, tasks=tasks), observations


def paired(rows, base, candidate):
    by_family = {}
    for row in rows:
        score = by_family.setdefault(row["family"], dict(wins=0, losses=0, ties=0))
        delta = int(candidate[key(row)]["correct"])-int(base[key(row)]["correct"])
        score[{1: "wins", -1: "losses", 0: "ties"}[delta]] += 1
    return by_family


def sign(pairs):
    deltas = [r["wins"]-r["losses"] for r in pairs.values()]
    w = sum(x > 0 for x in deltas)
    l = sum(x < 0 for x in deltas)
    n = w+l
    return dict(wins=w, losses=l, ties=len(pairs)-n,
                p=sum(math.comb(n, i) for i in range(w, n+1))/2**n)


def qualify():
    check(digest(M/"dataset.json") == DATA and
          read(M/"evidence.json") == read(M/"dataset.json")["proofs"], "Changed evidence")
    decision = choices()
    check(decision == read(M/"selection.json"), "Selection changed")
    check(read(M/"preflight.json") == dict(selection=decision, data=DATA, verifier=digest(Path(__file__))),
          "Run validation preflight before opening the seal")
    winner = decision["winners"][decision["primary"]]
    candidate = adapter(winner)/"adapters.safetensors"
    primary = decision["primary"]*3
    owner = gate.Gate(M/"item634")
    check(not owner.history(), "Seal retired")
    E.mkdir(exist_ok=False)
    save(E/"frozen.json", dict(decision, retrieval=RETRIEVAL, data=DATA, arms=ARMS,
         verifier=digest(Path(__file__)), metric="correct verified answers", limits=gate.LIMITS))
    valid, sealed = split("validation"), split("sealed")
    cases = {key(r): dict(identity=identity(r["family"]), unknown=r["task"] in MISSING, split=name)
             for name, rows in (("validation", valid), ("sealed", sealed)) for r in rows}
    check(len(cases) == len(valid)+len(sealed) and set(cases).isdisjoint(map(key, split("train"))), "Overlap")
    grants = registry(winner)
    line = gate._provenance(grants, digest(candidate), set(), owner.reserved)
    _, families, _ = gate._partition(cases, owner.benchmarks | set(line["development"]), [], owner.reserved)
    check(len({families[key(r)] for r in sealed}) == 8, "Sealed family count")
    save(owner.registry, grants)

    def checker(plan, artifact, current):
        try:
            check(plan["candidate"] == sha(artifact) == digest(candidate) and current is None
                  and plan["cases"] == gate._hash(cases) and plan["retrieval"] == RETRIEVAL
                  and plan["base"] == lib.EXPECTED[winner["name"]], "Plan changed")
            save(E/"plan.json", plan)
            table = live(SPLIT["validation"]+SPLIT["sealed"])
            for arm in ARMS:
                offline(__file__, arm, payload=encode([dict(prompt=r["prompt"]) for r in sealed]))
            reports, answers, raw = {}, {}, {}
            for arm in ARMS:
                rec = read(E/(arm+".json"))
                labels = rec.pop("choices")
                check(labels.keys() == cases.keys(), "Incomplete answers")
                val, a = scores(table, valid, labels)
                test, b = scores(table, sealed, labels)
                reports[arm] = dict(rec, validation=val, sealed=test, output_sha256=sha(encode(labels)))
                answers[arm] = {**a, **b}
                raw[arm] = {key(r): dict(correct=labels[key(r)] == r["target"]) for r in valid+sealed}
            for i in (0, 3):
                for part, rows in (("sealed", sealed), ("validation", valid)):
                    for j, k in ((0, 1), (0, 2), (1, 2)):
                        ref, trial = ARMS[i+j], ARMS[i+k]
                        pairs = paired(rows, answers[ref], answers[trial])
                        raw_pairs = paired(rows, raw[ref], raw[trial])
                        lost = Counter(r["task"] for r in rows if answers[ref][key(r)]["correct"]
                                       and not answers[trial][key(r)]["correct"])
                        reports[trial][part]["vs_"+ref] = dict(
                            paired=pairs, sign=sign(pairs), lost_by_task=lost,
                            raw_paired=raw_pairs, raw_sign=sign(raw_pairs))
            save(E/"scores.json", reports)
            # Retrieval is disabled, no generation is active. Both unchanged controls equal base.
            observations = {}
            for q in cases:
                observations[q] = {}
                for label in [*plan["controls"], "candidate"]:
                    item = answers[ARMS[primary+2*int(label == "candidate")]][q]
                    observations[q][label] = dict(item, retrieval=None if label == "base" else RETRIEVAL)
            consent()
            return dict(plan=gate._hash(plan), cases=observations, boards={})
        except Exception:
            traceback.print_exc()
            raise

    verdict = owner.evaluate(candidate, digest(candidate), cases, checker, base=lib.EXPECTED[winner["name"]],
                             retrieval=RETRIEVAL, markers=MARKERS)
    save(E/"gate.json", verdict)
    print(verdict, flush=True)
    check((E/"scores.json").exists() and verdict.get("reason") != "Checker failed", "Evaluation failed")
    check(owner.read() is None, "Activation forbidden")


if __name__ == "__main__":
    if sys.argv[1:] == ["preflight"]:
        check(not E.exists() and choices() == read(M/"selection.json"), "Not ready")
        rows = split("validation")
        table = live(SPLIT["validation"])
        for label in CHOICES:
            scores(table, rows, {key(r): label for r in rows})
        print("Validation checker tests", len(rows)*len(CHOICES), flush=True)
        for arm in ARMS:
            offline(__file__, arm, "reload")
        save(M/"preflight.json", dict(selection=choices(), data=DATA, verifier=digest(Path(__file__))))
    elif len(sys.argv) == 3 and sys.argv[1] in ARMS and sys.argv[2] == "reload":
        infer(sys.argv[1], preflight=True)
    elif len(sys.argv) == 2 and sys.argv[1] in ARMS:
        check(not (E/"gate.json").exists() and (E/"plan.json").exists(), "Closed seal")
        infer(sys.argv[1])
    elif sys.argv[1:] == ["decide"]:
        qualify()
    else:
        raise SystemExit("Expected preflight or decide")
