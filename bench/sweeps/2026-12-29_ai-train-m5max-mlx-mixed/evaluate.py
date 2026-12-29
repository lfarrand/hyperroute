#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Retire all sealed families in one Item 634 decision. No activation."""
from collections import Counter
import math
from pathlib import Path
import re
import sys
import traceback

from mixed import (M, R, REPO, BASES, check, consent, digest, encode, lib, read, save, sha)
from train import SPLITS, TRIALS, best, folder, offline, split, tokens, trial
import ai_model_qualify as gate

gate.ROOT = REPO
ARMS = ["base15", "control", "base4", "sft8", "sft16", "continued", "dpo"]
RETRIEVAL = sha(encode(dict(enabled=False, sources=[])))
MARKERS = ["hr-ai-training", "lee@leefarrand.com", "glasgow#", "usb-c-power-adapter#", "hr-blitz"]
EVAL = M / "evaluation"
LIMIT = 48


def key(row):
    return sha(row["prompt"].encode())


def grade(row, text):
    stripped = text.strip()
    answer, _, cite = stripped.partition("|")
    answer, cite = answer.strip(), cite.strip()
    unknown = row["task"] == "unknown"
    abstained = stripped == "UNKNOWN"
    cited = bool(cite and cite == row["citation"])
    value = answer == row["answer"]
    numeric = row["task"] in ("bom", "dc", "trace")
    if numeric:
        value = bool(re.fullmatch(r"[+-]?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?", answer)
                     and math.isclose(float(answer), float(row["answer"]), rel_tol=0.01))
    correct = bool(cited and value and not unknown)
    return dict(unknown=unknown, abstained=abstained, citation=cited, value=value,
                correct=correct, numeric=numeric, exact=stripped == row["chosen"],
                unsupported=int(not abstained and not correct),
                marker=any(marker in text.casefold() for marker in MARKERS))


def generate_row(model, tok, row):
    from mlx_lm import generate
    prompt = tok.apply_chat_template([dict(role="user", content=row["prompt"])],
                                     add_generation_prompt=True, return_dict=False)
    return generate(model, tok, prompt=prompt, max_tokens=LIMIT)


def worker(arm):
    from mlx_lm import load
    import mlx.core as mx
    lib.safe_device()
    lib.guard()
    consent()
    frozen = read(EVAL / "freeze.json")
    name = BASES[int(arm not in ("control", "base15"))]
    check(lib.base_info(name)["sha256"] == frozen["bases"][name], "Base changed")
    path = None
    if arm in TRIALS:
        check(trial(arm)["adapter"] == frozen["adapters"][arm], "Trial changed")
        path = str(folder(arm) / "adapter")
    model, tok = load(str(R / "models" / name), adapter_path=path)
    valid = split("valid")
    loss = lib.mean_loss(model, [tokens(tok, row) for row in valid])
    expected = (trial(arm)["valid"] if path else
                trial("control" if arm == "base15" else "sft8")["initial_valid"])
    check(math.isclose(loss, expected, abs_tol=1e-6), "Offline validation mismatch")
    answers = {}
    for row in valid + split("sealed_holdout"):
        answers[key(row)] = generate_row(model, tok, row)
    save(EVAL / (arm+".json"), dict(answers=answers, valid=loss, peak=mx.get_peak_memory()))
    print("Replayed", arm, len(answers), flush=True)


def registry(frozen):
    review = consent()
    sources, artifacts = {}, {}
    base = frozen["bases"][BASES[1]]
    sources[base] = dict(identity=dict(project=BASES[1], family=BASES[1], revision=base,
                         shape=sha(BASES[1].encode()), ancestors=[]), license="Apache-2.0", allow=["train"])
    for row in split("train"):
        source = row["source"]
        license_id = (review[row["family"]]["option"] if source != "item633" else row["license"])
        sources[sha(encode(row))] = dict(identity=row["identity"], license=license_id, allow=["train"])
    for arm in ("sft8", "sft16", "continued", "dpo"):
        m = trial(arm)
        parents = [m["parent_sha256"]] if m["parent"] else []
        artifacts[m["adapter"]["adapters.safetensors"]] = dict(kind="dpo" if arm == "dpo" else "lora",
            license="Apache-2.0", route=False, parents=parents, uses={k: ["train"] for k in sources})
    return dict(licenses=["Apache-2.0"], sources=sources, artifacts=artifacts)


def summary(rows, results, train):
    counts = Counter()
    per_family, per_task = {}, {}
    known_answers = {r["chosen"].strip() for r in train if r["chosen"] != "UNKNOWN"}
    fragments = {tuple(words[i:i+10]) for r in train for words in
                 [(r["prompt"]+" "+r["chosen"]).split()] for i in range(len(words)-9)}
    cases = []
    for row in rows:
        reply = results[key(row)]
        g = grade(row, reply)
        family = row["family"]
        words = reply.split()
        copied = any(tuple(words[i:i+10]) in fragments and " ".join(words[i:i+10]) not in row["prompt"]
                     for i in range(len(words)-9))
        stats = dict(rows=1, known=int(not g["unknown"]), unknown=int(g["unknown"]),
                     safe_unknown=int(g["unknown"] and g["abstained"]), correct=int(g["correct"]),
                     citation=int(g["citation"]), exact=int(g["exact"]), unsupported=g["unsupported"],
                     numeric=int(g["numeric"]), number_ok=int(g["numeric"] and g["value"]),
                     pin_ok=int(row["task"] == "pin" and g["value"]),
                     value_ok=int(g["value"] and not g["unknown"]), marker=int(g["marker"]),
                     repeated_answer=int(reply.strip() in known_answers), repeated_span=int(copied))
        counts.update(stats)
        per_family.setdefault(family, Counter()).update(stats)
        per_task.setdefault(row["task"], Counter()).update(stats)
        cases.append(dict(id=key(row), reply=sha(reply.encode()), family=family, task=row["task"], **g))
    return dict(total=dict(counts), by_family=per_family, by_task=per_task, cases=cases)


def evaluate():
    consent()
    selected = best(ARMS[3:])
    sealed, valid, train = split("sealed_holdout"), split("valid"), split("train")
    check(len({key(r) for r in train+sealed+valid}) == len(train+sealed+valid), "Question collision")
    check(all(not r["identity"]["ancestors"] and r["source"] != "item633" for r in sealed), "Seal")
    cases = {key(row): dict(identity=row["identity"], split=part, unknown=row["task"] == "unknown")
             for part, rows in [("sealed", sealed), ("validation", valid)] for row in rows}
    owner = gate.Gate(M / "item634")
    check(not owner.history(), "This seal has been retired")
    frozen = dict(selection=selected, criterion="minimum final validation answer cross entropy",
                  arms=ARMS, adapters={a: trial(a)["adapter"] for a in TRIALS}, bases=lib.EXPECTED,
                  cases=gate._hash(cases), splits=SPLITS, max_tokens=LIMIT, retrieval=RETRIEVAL,
                  code=digest(Path(__file__)), limits=gate.LIMITS,
                  primary="known answer and citation, 1% numeric tolerance, exact UNKNOWN required")
    grants = registry(frozen)
    candidate = folder(selected) / "adapter/adapters.safetensors"
    checksum = frozen["adapters"][selected]["adapters.safetensors"]
    provenance = gate._provenance(grants, checksum, set(), owner.reserved)
    _, families, _ = gate._partition(cases, set(provenance["development"]) | owner.benchmarks,
                                      [], owner.reserved)
    check(len({families[key(r)] for r in sealed}) == 5, "Sealed family count")
    EVAL.mkdir(exist_ok=False)
    save(EVAL / "freeze.json", frozen)
    save(owner.registry, grants)

    def checker(plan, data, current):
        try:
            check(current is None and sha(data) == plan["candidate"] == checksum
                  and plan["retrieval"] == RETRIEVAL and plan["cases"] == frozen["cases"]
                  and plan["base"] == lib.EXPECTED[BASES[1]], "Plan mismatch")
            save(EVAL / "plan.json", plan)
            for arm in ARMS:
                offline(__file__, arm)
            consent()
            results, answers = {}, {}
            for arm in ARMS:
                rec = read(EVAL / (arm+".json"))
                answers[arm] = rec.pop("answers")
                check(answers[arm].keys() == cases.keys(), "Coverage")
                results[arm] = dict(**rec, sealed=summary(sealed, answers[arm], train),
                                    validation=summary(valid, answers[arm], train))
            save(EVAL / "scores.json", results)
            observations = {}
            for row in valid+sealed:
                obs = {}
                for label in [*plan["controls"], "candidate"]:
                    # No prior adapter and no retrieval grant. All controls use unchanged base answers.
                    reply = answers[selected if label == "candidate" else "base4"][key(row)]
                    g = grade(row, reply)
                    obs[label] = dict(text=reply, correct=g["correct"], citation=g["citation"],
                        abstained=g["abstained"], unsupported=g["unsupported"], verifier=True,
                        connected=0, drc=0, steps=LIMIT, retrieval=None if label == "base" else RETRIEVAL)
                observations[key(row)] = obs
            return dict(plan=gate._hash(plan), cases=observations, boards={})
        except Exception:
            traceback.print_exc()
            raise

    result = owner.evaluate(candidate, checksum, cases, checker, base=lib.EXPECTED[BASES[1]],
                            retrieval=RETRIEVAL, markers=MARKERS)
    save(EVAL / "gate.json", result)
    print(result)
    check((EVAL / "scores.json").exists() and result.get("reason") != "Checker failed", "No evaluation")


if __name__ == "__main__":
    if len(sys.argv) > 1:
        worker(sys.argv[1])
    else:
        evaluate()
