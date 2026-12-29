#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check a local cable manifest against the selected KiCad assemblies."""
import argparse
from collections import defaultdict, deque
import json
import math
from pathlib import Path
import shutil
import sys
import tempfile

import interface_diff
import kicad_noswig as ns


def _unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"Duplicate key {key!r}.")
        result[key] = value
    return result


def _object(value, where, fields=None):
    if not isinstance(value, dict):
        raise ValueError(f"Expected an object for {where}.")
    for key in value:
        if not key.strip() or key != key.strip() or "." in key:
            raise ValueError(f"Invalid identity {key!r} in {where}.")
        if fields is not None and key not in fields:
            raise ValueError(f"Unknown field {key!r} in {where}.")
    return value


def _board(path, variant, router):
    """Read the pad nets and the assembly list from the same copy."""
    with tempfile.TemporaryDirectory() as tmp:
        copy = Path(tmp) / path.name
        shutil.copyfile(path, copy)
        project = path.with_suffix(".kicad_pro")
        if project.is_file():
            shutil.copyfile(project, copy.with_suffix(".kicad_pro"))
        parts = interface_diff._assembly(copy, variant, router)
        board = ns.parse_board(copy.read_text(encoding="utf-8-sig"))

    footprints = defaultdict(list)
    for fp in board["footprints"]:
        node = fp["node"]
        uid = interface_diff._child(node, "uuid") or interface_diff._child(node, "tstamp")
        footprints[uid, interface_diff._child(node, "path")].append(fp)
    connectors = {}
    for part in parts:
        ref = part["reference"]
        uid, sheet = part["uuid"], part["path"]
        matches = footprints[uid, sheet]
        if ref in connectors or not uid or not sheet or len(matches) != 1:
            connectors[ref] = ("ambiguous_connector", {})
        elif part["dnp"]:
            connectors[ref] = ("unfitted", {})
        else:
            nets = defaultdict(set)
            for pad in matches[0]["pads"]:
                if pad["cu_layers"] and pad["type"] != "np_thru_hole":
                    nets[pad["number"]].add(pad["net"] or None)
            connectors[ref] = (None, nets)
    return connectors


def _volts(value, where):
    if type(value) is not int and (not isinstance(value, float) or not math.isfinite(value)):
        raise ValueError(f"Expected a finite voltage for {where}.")
    return value


def _pin(name, spec, rails):
    limits = ("min_v", "max_v", "low_v", "high_v")
    _object(spec, name, ("role", "rail", *limits))
    role = spec.get("role", "unknown")
    if role not in ("supply", "ground", "input", "output", "passive", "unknown"):
        raise ValueError(f"Invalid role for {name}.")
    pin = dict(role=role, not_checked=[])
    if role == "supply":
        rail = spec.get("rail")
        if not isinstance(rail, str) or rail not in rails:
            raise ValueError(f"Unknown supply rail for {name}.")
        pin.update(rail=rail, voltage=rails[rail])
        if pin["voltage"] is None:
            pin["not_checked"].append("voltage")
    elif "rail" in spec:
        raise ValueError(f"Only a supply can specify a rail at {name}.")
    elif role == "ground":
        pin["voltage"] = 0
    elif role == "unknown":
        pin["not_checked"].append("role")
    for key in limits:
        if key in spec:
            if key in ("low_v", "high_v") and role not in ("input", "output"):
                raise ValueError(f"Logic levels require an input or output at {name}.")
            pin[key] = _volts(spec[key], name)
        elif role in ("input", "output", "unknown") or (role == "passive" and key in ("min_v", "max_v")):
            pin["not_checked"].append(key)
    for low, high in (("min_v", "max_v"), ("low_v", "high_v")):
        if low in pin and high in pin and pin[low] > pin[high]:
            raise ValueError(f"Invalid voltage range for {name}.")
    return pin


def _terminals(data, root, router):
    rails = _object(data.get("rails", {}), "rails")
    for rail, voltage in rails.items():
        if voltage is not None:
            _volts(voltage, rail)
    boards = _object(data.get("boards", {}), "boards")
    modules = _object(data.get("modules", {}), "modules")
    if boards.keys() & modules.keys():
        raise ValueError("Each board and module must have a different identity.")
    pins, cache = {}, {}
    for instance, board in boards.items():
        _object(board, instance, ("pcb", "variant", "connectors"))
        pcb, variant = board.get("pcb"), board.get("variant")
        if not isinstance(pcb, str) or not pcb.endswith(".kicad_pcb") or not isinstance(variant, str):
            raise ValueError(f"Give a board file and variant for {instance}.")
        key = root / pcb, variant
        if key not in cache:
            cache[key] = _board(*key, router)
        for ref, entries in _object(board.get("connectors", {}), instance).items():
            reason, nets = cache[key].get(ref, ("missing_connector", {}))
            for number, spec in _object(entries, ref).items():
                name = f"{instance}.{ref}.{number}"
                pin = _pin(name, spec, rails)
                values = nets.get(number)
                if reason or not values:
                    pin["absent"] = reason or "missing_pad"
                elif len(values) != 1:
                    pin["absent"] = "ambiguous_pad"
                else:
                    pin.update(instance=instance, variant=variant, net=next(iter(values)))
                pins[name] = pin
    for module, entries in modules.items():
        for number, spec in _object(entries, module).items():
            name = f"{module}.{number}"
            pins[name] = _pin(name, spec, rails)
    if not pins and not data.get("wires") and not data.get("forbidden"):
        raise ValueError("The manifest has no terminals or wires.")
    return pins


def _paths(start, graph, pins, nets):
    """Visit each terminal once. Count a local net as one step."""
    queue = deque([start])
    parent = {start: None}
    used = set()
    while queue:
        here = queue.popleft()
        edges = list(graph[here])
        pin = pins[here]
        if pin.get("net"):
            key = pin["instance"], pin["net"]
            if key not in used:
                used.add(key)
                edges.extend((other, "net", pin["net"]) for other in nets[key])
        for other, kind, label in sorted(edges):
            if other not in parent:
                parent[other] = (here, kind, label)
                queue.append(other)
    return parent


def _path(parent, end):
    steps = []
    while parent[end]:
        start, kind, label = parent[end]
        steps.append({"from": start, "to": end, kind: label})
        end = start
    return steps[::-1]


def _conflicts(a, b):
    if a["role"] in ("supply", "ground") and b["role"] in ("supply", "ground"):
        if a.get("rail") != b.get("rail"):
            yield "supply_conflict"
    for source, target in ((a, b), (b, a)):
        levels = ("low_v", "high_v") if source["role"] == "output" else ("voltage",)
        values = (source[key] for key in levels if source.get(key) is not None)
        if any(v < target.get("min_v", -math.inf) or v > target.get("max_v", math.inf) for v in values):
            yield "voltage_limit"
        if source["role"] == "output" and target["role"] == "input":
            if (("high_v" in source and "high_v" in target and source["high_v"] < target["high_v"])
                    or ("low_v" in source and "low_v" in target and source["low_v"] > target["low_v"])):
                yield "logic_level"


def check(data, root, router):
    _object(data, "manifest", ("boards", "modules", "rails", "wires", "forbidden"))
    return check_connections(data, _terminals(data, root, router))


def check_connections(data, pins):
    """Check explicit connections against an already resolved set of terminals."""
    graph, nets = defaultdict(list), defaultdict(list)
    findings, forbidden = [], defaultdict(list)
    for name, pin in sorted(pins.items()):
        if "absent" in pin:
            findings.append(dict(code="absent_pin", terminal=name, reason=pin["absent"]))
        elif pin.get("net"):
            nets[pin["instance"], pin["net"]].append(name)
    for kind in ("wires", "forbidden"):
        entries = data.get(kind, {} if kind == "forbidden" else None)
        for identity, pair in sorted(_object(entries, kind).items()):
            _object(pair, identity, ("from", "to"))
            valid = True
            for end in ("from", "to"):
                name = pair.get(end)
                if not isinstance(name, str) or name not in pins or "absent" in pins[name]:
                    findings.append(dict(code="absent_pin", group=kind, id=identity, end=end, terminal=name))
                    valid = False
            if not valid:
                continue
            a, b = pair["from"], pair["to"]
            if a == b:
                raise ValueError(f"Give two different terminals for {identity}.")
            if kind == "wires":
                graph[a].append((b, "wire", identity))
                graph[b].append((a, "wire", identity))
            else:
                forbidden[tuple(sorted((a, b)))].append(identity)

    for a in sorted(pins):
        parent = _paths(a, graph, pins, nets)
        for b in sorted(name for name in parent if name > a):
            for rule in forbidden.get((a, b), []):
                findings.append(dict(code="forbidden_join", rule=rule, path=_path(parent, b)))
            for code in sorted(set(_conflicts(pins[a], pins[b]))):
                findings.append(dict(code=code, path=_path(parent, b)))
    return dict(schema_version=1, status="fail" if findings else "pass", terminals=pins,
                wires=data["wires"], findings=findings)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--router", default="hyperroute")
    args = parser.parse_args(argv)
    try:
        data = json.loads(args.manifest.read_bytes(), object_pairs_hook=_unique)
        report = check(data, args.manifest.parent, args.router)
    except (OSError, ValueError, RuntimeError) as exc:
        print(f"cable_check: {exc}", file=sys.stderr)
        return 2
    print(json.dumps(report, sort_keys=True, indent=2))
    return int(bool(report["findings"]))


if __name__ == "__main__":
    sys.exit(main())
