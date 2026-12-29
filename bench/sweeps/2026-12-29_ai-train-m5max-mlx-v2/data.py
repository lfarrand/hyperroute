#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build anonymous closed questions. Never include citation targets in model input."""
import json
import math
import random
import subprocess
from pathlib import Path

from evidence import (M, R, S, SPLIT, INVENTORY, OWNER, check, consent, digest, encode,
                      lib, read, resistance, save, sha)
import ai_dpo_synthetic as synth

SEED = 20261229
CHOICES = ["A", "B", "C", "D", "UNKNOWN"]
FILES = dict(train="train.jsonl", validation="valid.jsonl", sealed="sealed_holdout.jsonl")
TASKS = ("pad_net", "resistance", "drop", "power", "pad_number", "missing")


def facts(key):
    path = M/"facts"/(key+".json")
    check(digest(path) == read(M/"evidence.json")[key], "Changed evidence")
    return read(path)


def spice(resistor, current):
    raw = f"I1 0 out {current}u\nR1 out 0 {resistor}\n.op\n.probe out\n".encode()
    deck = M/"decks"/(sha(raw)+".cir")
    deck.parent.mkdir(exist_ok=True)
    deck.write_bytes(raw)
    s = json.loads(subprocess.check_output([R/"build/hyperroute", "--spice", deck,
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
              "\nChoose A, B, C or D. If the requested pad does not exist or no option is supported, "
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
    resistor = int(resistance(row["value"]))
    current = rng.choice([1, 2, 3, 4])
    result = spice(resistor, current)
    check(result["pw"] == current**2*resistor, "Power discrepancy")
    ref = row["ref"]
    stem = (f"PCB {ref} is an ideal two-pad resistor, nominal {resistor} ohm. "
            + " ".join(f"Pad {p} connects to {n}." for p, n in sorted(row["pins"].items())))
    decoys = [n for n in ["GND", "VCC", "+3V3", "SDA", "CLK", "VDD"] if n != net]
    rng.shuffle(decoys)
    pad_options = ["1", "2", "3", "4"]
    questions = [
        (f"Which net connects to pad {pin}?", [net]+decoys[:3], net),
        ("What is the resistance in ohms?", numbers(resistor, rng), str(resistor)),
        (f"At {current} uA through this resistor alone, what is its voltage drop in uV?",
         numbers(result["uv"], rng), str(result["uv"])),
        (f"At {current} uA through this resistor alone, what power is dissipated in pW?",
         numbers(result["pw"], rng), str(result["pw"])),
        (f"Which numbered pad connects to {net}?", pad_options, pin),
        (f"Which net connects to pad {rng.choice([3, 4, 5, 6])}?", [net]+decoys[:3], None)]
    for task, (query, options, target) in zip(TASKS, questions, strict=True):
        yield question(key, task, stem+" "+query, options, target, row["receipt"], rng,
                       index=i, pin=pin, current=current, solver=result)


def generated(i):
    family = ("kelvin", "clamp", "inverting", "loaded_divider")[i % 4]
    row = synth.circuit(family, SEED+2000+i, bool(i % 3), router=str(R/"build/hyperroute"))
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
                    records.append(generated(len(records)//7))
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
