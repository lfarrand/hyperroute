# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the pin audit against the saved tracks in three KiCad 10.0.9 demos."""

import argparse
from collections import defaultdict
from hashlib import sha256
from itertools import combinations
import json
import math
from pathlib import Path
import subprocess
import tempfile

import pcbnew as k


# These are test constraints. The pin names do not specify electrical intent.
# Each row gives the board, net, topology, pin sequence (hub first for a star),
# stub limit in mm and number of through vias.
CASES = (
    ("interf_u/interf_u", "/PC-AEN", "tee", "U2-1 BUS1-42 U9-N10", 56, 2),
    ("interf_u/interf_u", "/PC-A1", "chain", "BUS1-61 U3-2 U9-N4", 0, 3),
    ("multichannel/multichannel_mixer", "Net-(IC2B-IN-)", "chain",
     "IC2-6 R11-2 R13-2 C9-2 C10-2", 0, 0),
    ("pic_programmer/pic_programmer", "Net-(Q2-C)", "star",
     "R18-1 R9-1 R17-1 Q2-1", 25, 0),
)


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def measure(board, net, kind, pins, via_count):
    """Walk exact KiCad endpoints. These trees have no mid-segment contacts."""
    check(board.GetCopperLayerCount() == 2, net)
    pads = {}
    names = []
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            if pad.GetNetname() == net:
                xy = tuple(pad.GetPosition())
                name = fp.GetReference() + "-" + pad.GetNumber()
                names.append(name)
                for layer in (k.F_Cu, k.B_Cu):
                    if pad.IsOnLayer(layer):
                        check((*xy, layer) not in pads, xy)
                        pads[(*xy, layer)] = name
    check(sorted(names) == sorted(pins), names)

    def point(pos, layer):
        key = (pos.x, pos.y, layer)
        return pads.get(key, key)

    graph = defaultdict(dict)
    vias = 0
    for track in board.GetTracks():
        if track.GetNetname() != net:
            continue
        if isinstance(track, k.PCB_VIA):
            a = point(track.GetPosition(), k.F_Cu)
            b = point(track.GetPosition(), k.B_Cu)
            edge = (0, 1)
            vias += 1
        else:
            check(track.GetClass() == "PCB_TRACK", track.GetClass())
            a = point(track.GetStart(), track.GetLayer())
            b = point(track.GetEnd(), track.GetLayer())
            edge = (track.GetLength() / 1e6, 0)
        check(a != b and b not in graph[a], (a, b))
        graph[a][b] = graph[b][a] = edge
    check(vias == via_count and set(pins) <= graph.keys(), (net, vias))
    branches = [v for v in graph if len(graph[v]) > 2]
    leaves = {v for v in graph if len(graph[v]) == 1}
    if kind == "tee":
        check(branches == [(144145000, 128270000, k.B_Cu)] and leaves == set(pins), branches)
        print("  tee at (144.145, 128.270) mm on B.Cu")
    elif kind == "star":
        check(branches == [pins[0]] and leaves == set(pins[1:]), branches)
    else:
        check(not branches and leaves == {pins[0], pins[-1]}, leaves)

    def paths(start):
        # Accumulate planar length and via count separately. Reject a loop,
        # an extra copper island or a missing contact in the selected net.
        distances = {start: (0, 0)}
        stack = [(start, None)]
        while stack:
            a, prev = stack.pop()
            mm, count = distances[a]
            for b, (length, barrel) in graph[a].items():
                if b == prev:
                    continue
                check(b not in distances, (a, b))
                distances[b] = (mm + length, count + barrel)
                stack.append((b, a))
        check(len(distances) == len(graph), net)
        return distances

    if kind == "chain":
        order = [v for v in paths(pins[0]) if v in pins]
        check(order == pins, order)
        stubs = {pin: 0 for pin in pins[1:-1]}
    else:
        arms = paths(branches[0])
        stubs = {pin: arms[pin][0] + arms[pin][1] * 1.6 for pin in pins[1:]}
    pairs = {}
    for a, b in combinations(pins, 2):
        mm, count = paths(a)[b]
        ps = (mm * math.sqrt(3.25) + count * 1.6 * math.sqrt(4.20)) / 0.299792458
        pairs[a, b] = (mm, count, ps)
        print(f"  {a} to {b}: {mm:.6f} mm of track, {count} vias, estimate {ps:.6f} ps")
    return stubs, pairs


def replay(driver, dsn, rule):
    plan = {"schema_version": 1, "pin_constraints": [rule],
            "stages": [{"stage": "route", "id": "unused"}]}
    path = dsn.with_suffix(".json")
    path.write_text(json.dumps(plan), encoding="utf-8")
    raw = subprocess.check_output([driver, dsn, path],
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    audit, = json.loads(raw)["pin_audits"]
    check(audit["net"] == rule["net"] and audit["delay_model"] == "estimated_fr4", audit)
    return audit


def compare(driver, dsn, net, kind, pins, limit, stubs, pairs):
    rule = {"net": net, "topology": kind, "max_stub_mm": limit,
            "delays": [{"from": a, "to": b, "min_ps": ps - 0.01, "max_ps": ps + 0.01}
                       for (a, b), (_, _, ps) in pairs.items()]}
    if kind == "star":
        rule["hub"] = pins[0]
    else:
        rule["order"] = pins
    audit = replay(driver, dsn, rule)
    check(not audit["violations"], audit)
    check(len(audit["stubs"]) == len(stubs) and len(audit["delays"]) == len(pairs), audit)
    actual = {s["pin"]: s["mm"] for s in audit["stubs"]}
    check(actual.keys() == stubs.keys(), actual)
    for pin, mm in stubs.items():
        check(abs(actual[pin] - mm) < 0.001, (pin, actual[pin], mm))
    errors_mm, errors_ps = [], []
    for delay, ((a, b), (mm, count, ps)) in zip(audit["delays"], pairs.items()):
        check((delay["from"], delay["to"]) == (a, b) and abs(delay["ps"] - ps) < 0.01, delay)

        # The report gives ps only. Remove the modelled barrels to check
        # the implied planar length against KiCad's independent track sum.
        implied_mm = (delay["ps"] * 0.299792458 - count * 1.6 * math.sqrt(4.20)) / math.sqrt(3.25)
        check(abs(implied_mm - mm) < 0.001, (a, b, mm, implied_mm))
        errors_mm.append(abs(implied_mm - mm))
        errors_ps.append(abs(delay["ps"] - ps))
    print(f"  largest differences: {max(errors_mm):.6g} mm, {max(errors_ps):.6g} ps")

    def reject(expected, **changes):
        errors = replay(driver, dsn, {**rule, **changes})["violations"]
        check(any(e.startswith(expected) for e in errors), (expected, errors))

    bad = [{**rule["delays"][0], "min_ps": 0, "max_ps": 1}]
    reject("delay outside window", delays=bad)
    if kind == "chain":
        wrong = pins.copy()
        wrong[1], wrong[2] = wrong[2], wrong[1]
        reject("wrong pin order", order=wrong)
        if len(pins) == 3:
            reject("tee junction must be between pins", topology="tee", max_stub_mm=100)
    else:
        reject("stub exceeds max_stub_mm", max_stub_mm=max(stubs.values()) - 0.01)
        if kind == "star":
            reject("shared star arm", hub=pins[1])
    if kind == "tee":
        # The same tee is a valid chain with one tap. Its short arm has
        # 10.16 mm of track and one 1.6 mm barrel. Test the inclusive limit.
        chain = dict(rule, topology="chain", max_stub_mm=11.76)
        exact = replay(driver, dsn, chain)
        check(not exact["violations"] and exact["stubs"] == [{"pin": pins[1], "mm": 11.76}], exact)
        reject("stub exceeds max_stub_mm at BUS1-42", topology="chain", max_stub_mm=11.759)
    print("  audit passed, estimated stubs (mm)", actual)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("demos", type=Path)
    parser.add_argument("driver", type=Path)
    args = parser.parse_args()
    check(k.GetBuildVersion() == "10.0.9", k.GetBuildVersion())
    with tempfile.TemporaryDirectory() as tmp:
        for name, net, kind, sequence, limit, vias in CASES:
            path = args.demos / (name + ".kicad_pcb")
            print(name, sha256(path.read_bytes()).hexdigest(), net, kind, sequence)
            board = k.LoadBoard(str(path))
            pins = sequence.split()
            stubs, pairs = measure(board, net, kind, pins, vias)
            dsn = Path(tmp) / (path.stem + ".dsn")
            check(k.ExportSpecctraDSN(board, str(dsn)), path)
            compare(args.driver.resolve(), dsn, net, kind, pins, limit, stubs, pairs)


if __name__ == "__main__":
    main()
