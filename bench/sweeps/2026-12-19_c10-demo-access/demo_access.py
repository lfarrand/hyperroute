#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the C10 demo pads with KiCad 10.0.9. Use a separate output directory."""
import argparse
from collections import Counter
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
SWEEPS = HERE.parent
SOURCE = SWEEPS / "2026-12-17_c10-final-access/demo_pads.csv"
BASE = SWEEPS / "2026-12-19_item94-escape-lanes/results.json"
sys.path.insert(0, str(SWEEPS.parents[1] / "tools"))


def targets():
    groups = {}
    with SOURCE.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            if row["status"] == "open":
                groups.setdefault(row["board"], {}).setdefault(row["net"], []).append(row["pad"])
    return groups


def check(data):
    """Cross-check the evidence against pc/0034 and the C10 pad list."""
    groups = targets()
    baseline = {r["board"]: r for r in json.loads(BASE.read_text(encoding="utf-8"))}
    if data.keys() != groups.keys():
        raise ValueError("Wrong set of boards")
    for name, nets in groups.items():
        row = data[name]
        ref = baseline[name]
        expected = ref["open_by_net"]
        if (row["targets"] != nets or {n: len(p) for n, p in nets.items()} != expected
                or row["default_open"] != expected or row["reference_sha256"] != ref["ses_sha256"]):
            raise ValueError(f"{name}: the pad list or the session differs from the reference")
        if row["selected"]["open_by_target"] != dict.fromkeys(nets, 0):
            raise ValueError(f"{name}: a selected net is missing or open")
        gains = [n for n in nets if row["fixed"]["open_by_target"][n] == 0]
        if ("narrow" in row) != bool(gains):
            raise ValueError(f"{name}: check the narrow run")
        for mode in ("selected", "fixed", "narrow"):
            if mode not in row:
                continue
            trial = row[mode]
            counts = trial["open_by_target"]
            if (trial["router_exit"] not in (0, 2) or trial["new_violations"] != []
                    or trial["class_width_issues"] != []
                    or trial["dsn_body_sha256"] != ref["dsn_body_sha256"]
                    or counts.keys() != nets.keys() or any(v < 0 for v in counts.values())):
                raise ValueError(f"{name} {mode}: check input, exit, net counts and DRC")
            if mode == "selected":
                if trial["router_exit"] != 0 or trial["routed"] != trial["target_connections"]:
                    raise ValueError(f"{name}: the selected counts differ")
            else:
                chosen = gains if mode == "narrow" else sorted(nets)
                explained = {}
                for net, pads in trial["explain"].items():
                    if len({entry["pad"] for entry in pads}) != len(pads):
                        raise ValueError(f"{name} {mode}: duplicate pad on {net}")
                    explained[net] = len(pads)
                if explained != {n: counts[n] for n in chosen if counts[n]}:
                    raise ValueError(f"{name} {mode}: check the explanations")
                if (trial["rerouted"] != chosen or trial["other_copper_changed"] != []
                        or trial["routed"] != ref["connections"] - sum(counts.values())
                        or any(counts[n] != expected[n] for n in nets if n not in chosen)):
                    raise ValueError(f"{name} {mode}: check other copper and the board total")


def count_opens(path, nets):
    """Count the groups of pads that KiCad connects on each target net."""
    import pcbnew

    board = pcbnew.LoadBoard(str(path))
    if board is None:
        raise ValueError(f"Cannot load {path}")
    board.BuildConnectivity()
    graph = board.GetConnectivity()
    pads = {net: {} for net in nets}
    names = {net: set() for net in nets}
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            net = pad.GetNetname()
            if net in pads:
                names[net].add(f"{fp.GetReference()}-{pad.GetNumber()}")
                pads[net][pad.m_Uuid.AsString()] = pad
    counts = {}
    for net, members in pads.items():
        if len(members) < 2 or not names[net].issuperset(nets[net]):
            raise ValueError(f"{path}: check the pads on {net}")
        groups = set()
        for uid, pad in members.items():
            connected = {p.m_Uuid.AsString() for p in graph.GetConnectedItems(pad)
                         if p.Type() == pcbnew.PCB_PAD_T}
            groups.add(frozenset(connected | {uid}))
        if set().union(*groups) != members.keys() or sum(map(len, groups)) != len(members):
            raise ValueError(f"{path}: inconsistent pad groups on {net}")
        counts[net] = len(groups) - 1
    return counts


def other_copper_changed(reference, candidate, chosen):
    import session_copper as sc

    before, after = (p.read_text(encoding="utf-8") for p in (reference, candidate))
    a, pads_a = sc.session_items(before)
    b, pads_b = sc.session_items(after)
    if sc.resolution(before) != sc.resolution(after) or pads_a != pads_b:
        raise ValueError("Session units or via definitions differ")
    return sorted(n for n in (a.keys() | b.keys()) - set(chosen)
                  if Counter(a.get(n, [])) != Counter(b.get(n, [])))


def run(args):
    import pcbnew
    import kicad_roundtrip as rt

    if (pcbnew.GetBuildVersion() != "10.0.9"
            or subprocess.check_output(["kicad-cli", "version"], text=True).strip() != "10.0.9"):
        raise ValueError("Use KiCad 10.0.9")
    data = {}
    for name, nets in targets().items():
        source = args.demos / name.lower() / (name + ".kicad_pcb")
        ses = args.reference / (name + ".ses")
        row = data[name] = {"targets": nets, "reference_sha256": sha256(ses)}
        for mode in ("selected", "fixed", "narrow"):
            chosen = sorted(nets)
            if mode == "narrow":
                chosen = [n for n in nets if row["fixed"]["open_by_target"][n] == 0]
                if not chosen:
                    continue
            out = args.out / mode / name
            out.mkdir(parents=True, exist_ok=True)
            flags = ["--only-nets", ",".join(chosen)]
            if mode != "selected":
                flags = ["--initial-session", str(ses), *flags,
                         "--reroute-nets", ",".join(chosen), "--explain-unrouted"]
            result = rt.run(str(source), str(out), str(args.router), flags, route_timeout=3600)
            if result.get("error") or result["timed_out"]:
                raise RuntimeError(f"{name}: {result.get('error')} {result['router_stderr']}")
            trial = row[mode] = measure(out, name, nets, result)
            if mode != "selected":
                trial["rerouted"] = chosen
                trial["other_copper_changed"] = other_copper_changed(ses, out / (name + ".ses"), chosen)
            if mode == "fixed":
                original = out / (name + ".default.kicad_pcb")
                rt.import_ses(str(out / (name + ".kicad_pcb")), str(ses), str(original))
                row["default_open"] = count_opens(original, nets)
    check(data)
    (args.out / "results.json").write_text(json.dumps(data, indent=2, sort_keys=True) + "\n",
                                           encoding="utf-8")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def measure(out, name, nets, result):
    # The first DSN line contains the export path.
    body = (out / (name + ".dsn")).read_bytes().split(b"\n", 1)[1]
    return {
        "dsn_body_sha256": hashlib.sha256(body).hexdigest(),
        "ses_sha256": sha256(out / (name + ".ses")),
        "router_exit": result["router_exit"],
        "new_violations": result["new_violations"],
        "class_width_issues": result["class_width_issues"],
        "routed": result["score"]["routed"],
        "target_connections": result["router"]["connections"],
        "explain": {
            item["net"]: [{"pad": e["pad"], "kind": e["kind"],
                           "blockers": [b["net"] for b in e["blockers"]]} for e in item["explain"]]
            for item in result["router"]["unrouted_details"]
        },
        "open_by_target": count_opens(out / (name + ".routed.kicad_pcb"), nets),
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("router", type=Path)
    parser.add_argument("demos", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("out", type=Path)
    run(parser.parse_args())
