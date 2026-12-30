#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build anonymous closed questions. Never include citation targets in model input."""
import json
import math
import random
import subprocess

from evidence import (M, SPLIT, INVENTORY, OWNER, check, consent, digest, encode,
                      lib, read, resistance, save, sha)
import ai_dpo_synthetic as synth

SEED = 20261229
CHOICES = ["A", "B", "C", "D", "UNKNOWN"]
FILES = dict(train="train.jsonl", validation="valid.jsonl", sealed="sealed_holdout.jsonl")
MISSING = ("missing", "missing_value")


def facts(key):
    path = M/"facts"/(key+".json")
    check(digest(path) == read(M/"evidence.json")[key], "Changed evidence")
    return read(path)


def spice(resistor, current):
    raw = f"I1 0 out {current}u\nR1 out 0 {resistor}\n.op\n.probe out\n".encode()
    deck = M/"decks"/(sha(raw)+".cir")
    deck.parent.mkdir(exist_ok=True)
    deck.write_bytes(raw)
    s = json.loads(subprocess.check_output([M/"build/hyperroute", "--spice", deck,
                                            "--spice-engine", "native"]))
    sample, = s["probes"]
    voltage = sample["samples"][0][0]
    check(s["passed"] and s["engine"] == "native" and not s["convergence"]["failures"]
          and s["input_sha256"]["deck"] == sha(raw) and sample["node"] == "out"
          and math.isclose(voltage*1e6, resistor*current, rel_tol=1e-7), "SPICE disagreement")
    return dict(deck=sha(raw), uv=round(voltage*1e6), pw=round(voltage*current*1e6))


def question(family, task, stem, choices, target, source, rng, **meta):
    check(len(set(choices)) == 4, "Ambiguous choice")
    rng.shuffle(choices)
    label = CHOICES[choices.index(target)] if target is not None else "UNKNOWN"
    prompt = (stem+"\n"+"\n".join(k+") "+v for k, v in zip(CHOICES[:4], choices))+
              "\nChoose A, B, C or D. If a pad or value is absent, or no option is supported, "
              "reply UNKNOWN. Return one token only.")
    return dict(family=family, task=task, prompt=prompt, choices=choices, target=label,
                source=source, **meta)


def numbers(n, rng):
    # The correct value must not always be the smallest option.
    factors = [0.125, 0.25, 0.5, 2, 3, 4]
    offset = rng.randrange(4)
    return [str(n)] + [format(n*m, ".12g") for m in
                       rng.sample(factors[:3], offset)+rng.sample(factors[3:], 3-offset)]


def group(key, i, row):
    # Use a separate RNG for each physical part. Never put repository names in the prompt.
    rng = random.Random(sha(encode([SEED, key, row["ref"]])))
    pin = rng.choice(sorted(row["pins"]))
    net = row["pins"][pin]
    resistor = resistance(row["value"])
    current = rng.choice([2, 3, 4, 5])
    result = spice(int(resistor), current) if resistor else None
    ref = row["ref"]
    stem = (f"PCB {ref}, terminals 1 and 2. "
            + " ".join(f"Pad {p} connects to {n}." for p, n in sorted(row["pins"].items())))
    hidden = stem+" Nominal resistance unavailable."
    stem += f" Nominal resistance {resistor} ohm." if resistor else " Nominal resistance unavailable."
    decoys = [n for n in ["GND", "VCC", "+3V3", "SDA", "CLK", "VDD"] if n not in row["pins"].values()]
    rng.shuffle(decoys)
    questions = [
        ("pad_net", stem, f"Which net connects to pad {pin}?", [net]+decoys[:3], net),
        ("pad_number", stem, f"Which pad connects to {net}?", ["1", "2", "3", "4"], pin),
        ("missing", stem, f"Which net connects to pad {rng.randrange(3, 7)}?", [net]+decoys[:3], None),
        ("missing_value", hidden, "What is the resistance in ohms?",
         rng.sample(["1", "47", "100", "330", "1000", "10000"], 4), None)]
    if resistor:
        check(result["pw"] == current**2*int(resistor), "Power discrepancy")
        questions += [
            ("resistance", stem, "What is the resistance in ohms?", numbers(int(resistor), rng), resistor),
            ("drop", stem, f"At {current} uA alone, voltage drop in uV = {resistor} x {current}. Result?",
             numbers(result["uv"], rng), str(result["uv"])),
            ("power", stem, f"At {current} uA alone, power in pW = {resistor} x {current**2}. Result?",
             numbers(result["pw"], rng), str(result["pw"]))]
    for task, evidence, query, options, target in questions:
        yield question(key, task, evidence+" "+query, options, target, row["receipt"], rng,
                       index=i, pin=pin, current=current, solver=result)


def generated(i):
    family = ("kelvin", "clamp", "inverting", "loaded_divider")[i % 4]
    row = synth.circuit(family, SEED+2000+i, bool(i % 3), router=str(M/"build/hyperroute"))
    check(row["native"] and row["license"] == "Apache-2.0", "Missing native verification")
    value = row["value"]
    choices = numbers(value, random.Random(i))
    return question(family, "synthetic", row["prompt"]+" Choose the computed value in "+row["unit"]+".",
                    choices, choices[0], row["verifier_sha256"], random.Random(SEED+i), seed=row["seed"])


def split(which):
    path = M/FILES[which]
    check(digest(path) == read(M/"dataset.json")["splits"][which]["sha256"], "Data changed")
    return [json.loads(line) for line in path.read_bytes().splitlines()]


def build():
    check(not (M/"decision").exists(), "Retired seal")
    inventory = consent()
    meta = dict(source_inventory=INVENTORY, consent=OWNER, splits={}, release_approved=False,
                training_approved=True, seed=SEED, generator=lib.PINS["ai_dpo_synthetic"])
    seen, groups = set(), set()
    for part, families in SPLIT.items():
        records = []
        check(groups.isdisjoint(families), "Family overlap")
        groups.update(families)
        for family in families:
            for i, row in enumerate(facts(family)["rows"]):
                records.extend(group(family, i, row))
        if part == "train":
            # Put at most one Antmicro question in each batch, including the partial batch.
            ant = [r for r in records if r["family"] == "ov9281"]
            other = [r for r in records if r["family"] != "ov9281"]
            rng = random.Random(SEED)
            rng.shuffle(other)
            rng.shuffle(ant)
            records = []
            i = 0
            while other or ant:
                batch = [ant.pop()] if ant else []
                while other and len(batch) < 7:
                    batch.append(other.pop())
                if len(batch) == 7:
                    batch.append(generated(i))
                records.extend(batch)
                i += 1
        for row in records:
            check(row["prompt"] not in seen, "Duplicate prompt")
            seen.add(row["prompt"])
        file = M/FILES[part]
        file.write_bytes(b"".join(encode(row)+b"\n" for row in records))
        meta["splits"][part] = dict(boards=families, synthetic=sum(x["task"] == "synthetic"
                                   for x in records), count=len(records), sha256=digest(file))
    meta["sources"] = inventory
    meta["proofs"] = read(M/"evidence.json")
    save(M/"dataset.json", meta)
    print(meta["splits"])


if __name__ == "__main__":
    build()
