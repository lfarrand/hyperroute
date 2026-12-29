# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Reproduce results.json from the repository root with the compiled probe."""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, "tools")
from bench import demo_boards

here = Path(__file__).resolve().parent
labels = {name: label for label, names in json.loads((here / "labels.json").read_text()).items()
          for name in names}
paths = list(map(Path, demo_boards())) + sorted(Path("bench/corpus/krt").glob("*.kicad_pcb"))
assert len(demo_boards()) == 8 and len(paths) == len(set(p.stem for p in paths)) == 29
boards = {}
totals = Counter()
pairs = defaultdict(Counter)
sample = []
profile = None
for path in paths:
    raw = subprocess.check_output([sys.argv[1], path], text=True)
    obj, end = json.JSONDecoder().raw_decode(raw)
    audit = obj["assembler_gaps"]
    meta = {k: audit[k] for k in ("assembler", "version", "effective_date", "measurement_basis", "source")}
    assert profile in (None, meta)
    profile = meta
    reasons = Counter(p["reason"] for p in audit["not_assessed"])
    counts = {"unknown_package": reasons["unknown_package"],
              "missing_or_invalid_body": reasons["missing_or_invalid_body"],
              "incomplete_pad_bounds": reasons["incomplete_pad_bounds"],
              "not_assessed": len(audit["not_assessed"]), "unlisted_packages": audit["unlisted_packages"]}
    assert set(reasons) <= {"unknown_package", "missing_or_invalid_body", "incomplete_pad_bounds"}
    conflicts = [pair for pair in audit["near_pairs"] if "decoupling_conflict" in pair]
    conflicts_by_pair = Counter(tuple(sorted((p["first_type"], p["second_type"]))) for p in conflicts)
    by_type = {}
    for row in audit["counts"]:
        name = row["first_type"] + "/" + row["second_type"]
        by_type[name] = {key: row[key] for key in ("assessed", "near", "violations")}
        by_type[name]["conflicts"] = conflicts_by_pair[tuple(sorted((row["first_type"], row["second_type"])))]
        pairs[name].update(by_type[name])
    assert len(by_type) == 55
    for key in ("assessed", "near", "violations"):
        counts[key] = sum(row[key] for row in by_type.values())
    assert counts["near"] == len(audit["near_pairs"])
    assert counts["violations"] == sum(pair["below_limit"] for pair in audit["near_pairs"])
    counts["conflicts"] = len(conflicts)
    assert counts["conflicts"] == sum(row["conflicts"] for row in by_type.values())
    totals.update(counts)
    boards[path.stem] = {"suite": "demo" if len(boards) < 8 else "krt",
                         "sha256": hashlib.sha256(path.read_bytes()).hexdigest(), **counts,
                         "pairs": {k: v for k, v in by_type.items() if v["assessed"]},
                         "conflict_records": conflicts}
    seen = set()
    for line in sorted(raw[end:].strip("\n").splitlines()):
        ref, footprint, pads, predicted = line.split("\t")
        name = footprint.split(":")[-1]
        if name in labels and name not in seen:
            sample.append({"board": path.stem, "ref": ref, "footprint": footprint, "pads": int(pads),
                           "expected": labels[name], "predicted": predicted})
            seen.add(name)
    assert seen, path
assert {row["footprint"].split(":")[-1] for row in sample} == set(labels)
errors = [row for row in sample if row["predicted"] != row["expected"]]
n, e = len(sample), len(errors)
classifier = {"size": n, "correct": n-e, "errors": e,
              "abstentions_on_known": sum(row["predicted"] == "not_assessed" for row in errors),
              "accuracy_percent": 100*(n-e)/n, "error_percent": 100*e/n,
              "kill_threshold_percent": 5, "exceeds_threshold": 20*e > n, "sample": sample}
print(json.dumps({"kicad_demos": "10.0.9", "profile": profile, "near_nm": 2000000,
                  "totals": totals, "pairs": pairs, "boards": boards,
                  "classifier": classifier}, indent=2))
