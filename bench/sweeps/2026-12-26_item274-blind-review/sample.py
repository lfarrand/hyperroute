#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Reproduce the item 274 packet in a new directory. No router or KiCad process."""
import argparse
from collections import Counter, defaultdict
import csv
import hashlib
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import gap_report
import kicad_noswig

SEED = "274"
SIZE = 50
PROOFS = HERE.parent / "2026-12-25_item229-bare-board-obstacles/results.json"
LEDGER = HERE.parent / "2026-12-22_item227-designer-copper/ledger.csv"
CORPUS = ROOT / "bench/corpus/krt"


def checked(path, digest):
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"SHA-256 mismatch for {path}")
    return data.decode("utf-8")


def sources():
    report = json.loads(checked(PROOFS, "8363fbb419b674b1a14b605ba5ed56f568cbaad1163fcdbf10a925cfd584c4c4"))
    ledger = checked(LEDGER, "d012cb0f82254aa06458f50e4d2b318ff5b6802abbca5df4d0601dfc6da1e766")
    hashes = {f["file"]: f["sha256"] for f in json.loads((CORPUS / "PROVENANCE.json").read_bytes())["files"]}
    pads = defaultdict(list)
    for board in sorted({p["board"] for p in report["proofs"]}):
        name = board + ".kicad_pcb"
        pcb = kicad_noswig.parse_board(checked(CORPUS / name, hashes[name]))
        for fp in pcb["footprints"]:
            for pad in fp["pads"]:
                ref = fp["ref"] + "-" + pad["number"]
                pads[board, ref].append((pad["net"], pad["pos_nm"], pad["cu_layers"]))
    return report["proofs"], list(csv.DictReader(ledger.splitlines())), pads


def edge(row):
    return row["board"], row["edge"]


def eligible(proofs, ledger, pads):
    rows = {edge(r): r for r in ledger}
    if len(rows) != len(ledger):
        raise ValueError("Duplicate item 227 edge")
    counts = Counter(map(edge, proofs))
    cases = {}
    excluded = Counter()
    for proof in proofs:
        key = edge(proof)
        board, _ = key
        row = rows.get(key)
        focus = proof["pad"].split("@")[0]
        if not row or proof["net"] != row["net"] or focus not in gap_report._ledger_end_pads(row["ends"]):
            raise ValueError(f"Unmatched proof at {key}")
        if counts[key] != 1:
            excluded["multiple proofs"] += 1
            continue
        ends = [gap_report._ledger_end_pads(s) for s in row["ends"].split(" <-> ")]
        if len(ends) != 2 or not all(ends):
            excluded["track or via"] += 1
            continue
        names = ends[0] | ends[1]
        if any(len(pads[board, name]) > 1 for name in names):
            excluded["duplicate pad number"] += 1
            continue
        if len(names) != 2:
            raise ValueError(f"Invalid endpoints at {key}")
        locations = []
        for name in (focus, (names - {focus}).pop()):
            matches = pads[board, name]
            if not matches or matches[0][0] != proof["net"]:
                raise ValueError(f"Check pad {name} at {key}")
            _, (x, y), layers = matches[0]
            layer = layers[0] if len(layers) == 1 else "PTH"
            locations.append(f"{name} {layer} ({x / 1e6:.3f}, {y / 1e6:.3f})")
        cases[key] = (proof, locations)
    return cases, excluded


def groups(proof):
    classes = tuple(sorted(proof["obstacle_classes"]))
    if not classes or not set(classes) <= set(gap_report.BARE_BOARD_OBSTACLE_CLASSES):
        raise ValueError(f"Invalid obstacle classes at {edge(proof)}")
    return ("classes", classes), ("board", proof["board"]), ("cause", proof["item227_cause"])


def select(proofs, cases, seed=SEED):
    def rank(stage, key):
        data = "\n".join((seed, stage, *key)).encode("utf-8")
        return hashlib.sha256(data).digest(), key

    required = {g for p in proofs for g in groups(p)}
    order = sorted(cases, key=lambda k: rank("select", k))
    # Reserve the first member of each group. One case can cover several groups.
    first = {}
    for key in order:
        for group in groups(cases[key][0]):
            first.setdefault(group, key)
    if required - first.keys():
        raise ValueError("A source group has no eligible connection")
    chosen = set(first.values())
    if not len(chosen) <= SIZE <= len(order):
        raise ValueError("Cannot select 50 distinct connections with all groups")
    for key in order:
        if len(chosen) == SIZE:
            break
        chosen.add(key)
    return sorted(chosen, key=lambda k: rank("display", k))


def packet(keys, cases):
    # Only the fields below can cross into the reviewer packet.
    lines = ["# Open connections", "", "Coordinates are X and Y in mm from the KiCad origin.", "",
             "| Case | Board | Net | Pad under review | Other endpoint |",
             "|---|---|---|---|---|"]
    answers = ["case,classes,evidence"]
    for i, key in enumerate(keys, 1):
        case = f"R{i:02}"
        board, _ = key
        proof, (focus, other) = cases[key]
        net = proof["net"]
        lines.append(f"| {case} | {board} | {net} | {focus} | {other} |")
        answers.append(f"{case},,")
    return {"cases.md": ("\n".join(lines) + "\n").encode("utf-8"),
            "answers.csv": ("\n".join(answers) + "\n").encode("utf-8"),
            "README.md": (HERE / "review/README.md").read_bytes()}


def write_packet(destination, files):
    destination.mkdir()
    for name, data in files.items():
        (destination / name).write_bytes(data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    proofs, ledger, pads = sources()
    cases, excluded = eligible(proofs, ledger, pads)
    keys = select(proofs, cases)
    write_packet(args.destination, packet(keys, cases))
    print(f"{len(proofs)} proofs, {len(cases)} eligible connections, {len(keys)} cases")
    print("Excluded proof rows:", dict(excluded))
