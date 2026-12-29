"""Owner-authorized passive value lookups from human designs. No executable deck input."""
from collections import Counter
import json
from pathlib import Path
import random
import re

import ai_dpo_synthetic as verified
import placement_eval as pe
from scope import MIX, SRC, ROOT, authorize, sha

DATA = MIX / "corpus"
PART = {"glasgow": "train", "ng-rc": "train", "feast": "train",
        "usb-pd": "valid", "nxp-esc": "sealed"}
SEED = 1229626


def normalize(ref, raw):
    token = raw.split()[0]
    if "_" in token:
        token = token.replace("_Pol_", "_").split("_")[1]
    match = re.fullmatch(r"(\d*(?:\.\d+)?)([Rkmunp]?)(\d*)[FH]?", token)
    if not match or token == "":
        return None
    a, prefix, b = match.groups()
    if not a and not b:
        return None
    amount = (a or "0") + ("."+b if b else "")
    unit = {"R": "ohm", "L": "H", "C": "F"}[ref[0]]
    return amount + " " + ("" if prefix == "R" else prefix) + unit


def components(file):
    if file.suffix == ".sp":
        # Parse only four passive records. Never execute commands in supplied decks.
        records = {m[1].upper(): m[2] for line in file.read_text().splitlines()
                   if (m := re.fullmatch(r"([RCrc][12])\s+\w+\s+\w+\s+([0-9]+[knp])\s*", line))}
        assert records == {"R1": "1k", "R2": "1k", "C1": "1n", "C2": "500p"}
        return records
    root, = pe.parse_sexpr_spans(file.read_text())
    records = {}
    for symbol in root.find_all("symbol"):
        props = {p.atom_at(1): p.atom_at(2) for p in symbol.find_all("property")}
        ref = props.get("Reference", "")
        if re.fullmatch("[RCL][0-9]+", ref) and normalize(ref, props["Value"]):
            assert ref not in records
            records[ref] = props["Value"]
    return records


def examples(source, file, rng):
    records = components(file)
    for i, ref in enumerate(sorted(records)):
        options = [k for k in records if k != ref and normalize(k, records[k]) != normalize(ref, records[ref])]
        if not options:
            continue
        rng.shuffle(options)
        unknown = i % 11 == 8
        selected = options[:2] if unknown else options[:2] + [ref]
        rng.shuffle(selected)
        table = {chr(65+j): [key, records[key]] for j, key in enumerate(selected)}
        evidence = "\n".join(f"[{key}] {r} = {v}" for key, (r, v) in table.items())
        prompt = (f"Sheet {file.stem}. Read only these passive entries.\n{evidence}\n"
                  f"Give {ref}'s nominal value, unit with engineering prefix and source label. "
                  "Format: number unit [letter]. Use ohm, F or H. Ignore voltage, tolerance and package. "
                  "If absent reply UNKNOWN.")
        other = next(k for k, (r, v) in table.items() if r != ref)
        alt = normalize(*table[other])
        if unknown:
            chosen, rejected = "UNKNOWN", f"{alt} [{other}]"
        else:
            tag, = [k for k, (r, v) in table.items() if r == ref]
            answer = normalize(*table[tag])
            chosen = f"{answer} [{tag}]"
            rejected = f"{answer} [{other}]" if i % 2 else f"{alt} [{tag}]"
        yield dict(family=source, source_sha256=sha(file), ref=ref, evidence=table, unknown=unknown,
                   prompt=prompt, chosen=chosen, rejected=rejected, kind="human_design")


def read(part):
    file = DATA / (part + ".json")
    assert sha(file) == json.loads((DATA / "audit.json").read_bytes())[part]["sha256"]
    return json.loads(file.read_bytes())


def build():
    assert not (MIX / "selection.json").exists()
    assert normalize("R1", "2k2") == "2.2 kohm" and normalize("C1", "u1") == "0.1 uF"
    assert normalize("R1", "0R15") == "0.15 ohm" and normalize("C1", "10uF 35V") == "10 uF"
    DATA.mkdir(exist_ok=True)
    rng = random.Random(SEED)
    parts = {p: [] for p in set(PART.values())}
    seen = set()
    for source, row in authorize().items():
        for rel in row["files"]:
            file = SRC / source / rel
            if file.suffix not in {".sp", ".kicad_sch"}:
                continue
            if file.name.endswith("-control.sp"):
                components(file)
                continue
            for sample in examples(source, file, rng):
                assert sample["prompt"] not in seen
                seen.add(sample["prompt"])
                parts[PART[source]].append(sample)
    for part in ("train", "valid", "sealed"):
        rng.shuffle(parts[part])
    training = parts["train"][:128]
    assert len(training) == 128 and {r["family"] for r in training} == {"glasgow", "feast", "ng-rc"}
    original = list(map(json.loads, (ROOT / "circuits/train.jsonl").read_text().splitlines()))
    synthetic = []
    for row in original[:32]:
        assert verified.circuit(row["family"], row["seed"], row["fault"]) == row
        synthetic.append(dict(row, kind="synthetic", prompt=row["prompt"] +
                             " Reply accept or refute, then the calculated value in parentheses."))
    parts["train"] = []
    for i, extra in enumerate(synthetic):
        batch = training[4*i:4*i+4] + [extra]
        rng.shuffle(batch)
        parts["train"].extend(batch)
    report = {}
    for part in ("train", "valid", "sealed"):
        rows = parts[part]
        if part != "train":
            rows = [r for r in rows if not r["unknown"]][:22] + [r for r in rows if r["unknown"]][:2]
            assert len(rows) == 24
            assert all(r["kind"] == "human_design" for r in rows) and any(r["unknown"] for r in rows)
        path = DATA / (part + ".json")
        path.write_bytes(verified.canonical_json(rows))
        report[part] = dict(n=len(rows), sha256=sha(path), families=Counter(r["family"] for r in rows),
                            unknown=sum(bool(r.get("unknown")) for r in rows),
                            synthetic=sum(r["kind"] == "synthetic" for r in rows))
    assert sum(len(v["families"]) for v in report.values()) == len(set().union(*(v["families"] for v in report.values())))
    (DATA / "audit.json").write_bytes(verified.canonical_json(report))
    print(report)


if __name__ == "__main__":
    build()
