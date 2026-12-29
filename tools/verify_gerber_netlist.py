#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the contact forest and the separation proofs in a Gerber certificate.

Supply --manifest for a drilled board. The checker replays the drill files
and checks both sets of barrels. It trusts the plot atoms and schematic pins.
"""
import argparse
import json
import re
from itertools import combinations
from pathlib import Path


def check(value):
    if not value:
        raise ValueError("Invalid Gerber certificate")


def point(p):
    return isinstance(p, list) and len(p) == 2 and all(type(v) is int for v in p)


def validate_atom(a):
    core, radius = a["core"], a["radius"]
    check(type(a["layer"]) is int and a["layer"] >= 0)
    check(type(radius) is int and radius >= 0 and all(point(p) for p in core))
    check(len(core) == 2 if radius else len(core) >= 3 and a["layer"] > 0)
    for x, y, k, strict in a["planes"]:
        check(all(type(v) is int for v in (x, y, k, strict)) and (x or y) and strict in (0, 1))
    if not radius:
        # Each polygon edge must have an inward plane through both endpoints.
        for p, q in zip(core, core[1:] + core[:1]):
            check(p != q and any(not strict and dot((x, y), p) == dot((x, y), q) == k
                                  and min(dot((x, y), v) for v in core) == k
                                  and max(dot((x, y), v) for v in core) > k
                                  for x, y, k, strict in a["planes"]))


def sub(a, b):
    return a[0] - b[0], a[1] - b[1]


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1]


def contains(a, p):
    for x, y, k, strict in a["planes"]:
        if x * p[0] + y * p[1] < k + strict:
            return False
    if not a["radius"]:
        return True
    start, end = a["core"]
    v = sub(end, start)
    w = sub(p, start)
    length = dot(v, v)
    t = dot(v, w)
    if t <= 0:
        dist = dot(w, w)
    elif t >= length:
        dist = dot(sub(p, end), sub(p, end))
    else:
        dist = (v[0] * w[1] - v[1] * w[0]) ** 2
        return dist == length * a["radius"] ** 2 if not a["layer"] else dist <= length * a["radius"] ** 2
    return dist == a["radius"] ** 2 if not a["layer"] else dist <= a["radius"] ** 2


def span(a, n):
    """Give all upper bounds in this direction as (offset, radius, strict)."""
    yield max(dot(n, p) for p in a["core"]), a["radius"], False
    for x, y, k, strict in a["planes"]:
        if x == -n[0] and y == -n[1]:
            yield -k, 0, strict


def separate(a, b, n):
    check(dot(n, n) > 0)
    for x, r, u in span(a, n):
        for y, s, v in span(b, (-n[0], -n[1])):
            if x + y > 0:
                continue
            diff = (x + y) ** 2 - (r + s) ** 2 * dot(n, n)
            if diff > 0 or (diff == 0 and (u or v)):
                return True
    return False


_PLATING = {"PLATED": "pth", "PTH": "pth", "NONPLATED": "npth", "NON_PLATED": "npth",
            "NPTH": "npth", "MIXEDPLATING": "mixed", "MIXED": "mixed"}
_COORD = r"([+-]?(?:[0-9]+\.[0-9]*|\.[0-9]+))"
_POINT = "X" + _COORD + "Y" + _COORD


def nm(value):
    whole, _, fraction = value.lstrip("+-").partition(".")
    check(len(fraction) <= 6)
    n = int(whole + fraction.ljust(6, "0"))
    check(n <= 500_000_000)
    return -n if value.startswith("-") else n


def replay_drill(path, row, fields, layers):
    """Read the original tool table and operations, without consulting the report."""
    kind, filename, *limits = fields
    check(re.fullmatch(r"[A-Za-z0-9_.+~()-]+", filename) and len(limits) in (0, 2))
    bounds = list(map(int, limits))
    function = type_line = span_line = attr = 0
    tools, hits = {}, []
    attribute = tool = route = None
    metric = body = ended = pending = False

    def set_span(a, b):
        check(1 <= a <= b <= layers and (a < b or layers == 1))
        check(not bounds or bounds == [a, b])
        bounds[:] = a, b

    def qualifiers(values, plating):
        values = [v.strip(" \t") for v in values]
        for value in values:
            check(value not in ("", "UNKNOWN") and not re.search("[0-9]", value))
            check(value != "BACKDRILL" or bounds)
            check(plating == "mixed" or _PLATING.get(value) in (None, "mixed", plating))
        if "BLIND" in values:
            check(bounds and (bounds[0] == 1) != (bounds[1] == layers))
        if "BURIED" in values:
            check(bounds and bounds[0] > 1 and bounds[1] < layers)

    if limits:
        set_span(*bounds)
    for line, raw in enumerate(path.read_text(encoding="utf-8").split("\n"), 1):
        cmd = raw.strip(" \t")
        if line == 1:
            check(cmd == "M48")
            continue
        if not cmd:
            continue
        check(not ended)
        if cmd.startswith(";"):
            comment = cmd[1:].lstrip().removeprefix("#@!").lstrip().removesuffix("*").upper()
            key, *args = comment.split(",")
            if key == "TF.FILEFUNCTION":
                check(not (function or body or tools) and len(args) >= 3 and _PLATING.get(args[0]) == kind)
                function = line
                set_span(int(args[1]), int(args[2]))
                qualifiers(args[3:], kind)
            elif key == "TA.APERFUNCTION":
                check(not body and args)
                check(not pending or attribute == _PLATING.get(args[0]))
                attribute, attr, pending = _PLATING.get(args[0]), line, True
                check(attribute in ("pth", "npth"))
                qualifiers(args[1:], attribute)
            elif key in ("TD", "TD.APERFUNCTION"):
                attribute, attr, pending = None, 0, False
            elif comment.startswith("TYPE="):
                check(not (body or tools) and _PLATING.get(comment[5:]) == kind)
                type_line = line
            elif comment.startswith("DRILL_SPAN="):
                match = re.fullmatch(r"DRILL_SPAN=([0-9]+)-([0-9]+)", comment)
                check(match and not (body or tools))
                set_span(int(match[1]), int(match[2]))
                span_line = line
            else:
                check(not key.startswith(("TA.APERFUNCTION", "TF.FILEFUNCTION", "DRILL_SPAN", "TYPE ")))
            continue
        if route:
            if len(route) == 1:
                check(cmd == "M15")
                route.append(None)
            elif route[-1] is None:
                move = re.fullmatch("G01" + _POINT, cmd)
                check(move)
                route[-1] = list(map(nm, move.groups()))
            else:
                check(cmd in ("M16", "M17") and route[0] != route[1])
                hits.append(dict(tool=tool, line=line, core=route))
                route = None
        elif cmd in ("G90", "G05") or (not body and cmd == "FMAT,2"):
            continue
        elif not body and cmd in ("METRIC", "METRIC,LZ", "METRIC,TZ"):
            metric = True
        elif not body and cmd in ("%", "M95"):
            check(metric and not pending)
            body = True
        elif not body:
            definition = re.fullmatch(r"T([0-9]+)C(\+?(?:[0-9]+\.?[0-9]*|\.[0-9]+))", cmd)
            check(definition)
            number, diameter = int(definition[1]), nm(definition[2])
            check(number > 0 and number not in tools and diameter > 0 and diameter % 2 == 0)
            check(attribute in ("pth", "npth") if kind == "mixed" else attribute in (None, kind))
            tools[number] = dict(tool=number, radius=diameter // 2, plating=attribute or kind, line=line, attribute=attr)
            pending = False
            if kind == "mixed":
                attribute, attr = None, 0
        elif cmd == "M30":
            ended = True
        elif re.fullmatch("T[0-9]+", cmd):
            tool = int(cmd[1:])
            check(tool == 0 or tool in tools)
        else:
            check(tool in tools)
            if cmd.startswith("G00"):
                move = re.fullmatch("G00" + _POINT, cmd)
                check(move)
                route = [list(map(nm, move.groups()))]
            else:
                hit = re.fullmatch(_POINT + "(?:G85" + _POINT + ")?", cmd)
                check(hit)
                a = list(map(nm, hit.groups()[:2]))
                b = list(map(nm, hit.groups()[2:])) if hit[3] else a
                check(not hit[3] or a != b)
                hits.append(dict(tool=tool, line=line, core=[a, b]))
    check(ended)
    return dict(file=filename, manifest=row, type=kind, manifest_span=bool(limits), span=bounds or [1, layers],
                function_line=function, type_line=type_line, span_line=span_line,
                tools=[tools[i] for i in sorted(tools)], hits=hits)


def verify_drills(report, manifest):
    expected, barrels = [], []
    layers = 0
    if report.get("drills") and manifest is None:
        raise ValueError("Supply --manifest to check the original drill files")
    if manifest is not None:
        for row, raw in enumerate(manifest.read_text(encoding="utf-8").split("\n"), 1):
            fields = raw.split()
            if not fields or fields[0].startswith("#"):
                continue
            if fields[0] == "layer":
                check(not expected)
                layers += 1
            elif fields[0] in ("pth", "npth", "mixed"):
                check(layers and len(fields) in (2, 4))
                data = replay_drill(manifest.parent / fields[1], row, fields, layers)
                expected.append(data)
                tools = {t["tool"]: t for t in data["tools"]}
                for hit in data["hits"]:
                    tool = tools[hit["tool"]]
                    if tool["plating"] == "pth":
                        barrels.append(dict(layer=0, owner="", pin="", span=data["span"], planes=[],
                                            core=hit["core"], radius=tool["radius"]))
    # Compare types too. A floating-point tool number must not equal an integer.
    check(json.dumps(report.get("drills", []), sort_keys=True) == json.dumps(expected, sort_keys=True))
    for bound in ("must", "may"):
        atoms = report[bound]["atoms"]
        check([a for a in atoms if not a["layer"]] == barrels)
        if layers:
            check(all(0 <= a["layer"] <= layers for a in atoms))


def common_layer(a, b):
    if a["layer"] and b["layer"]:
        return a["layer"] == b["layer"]
    if not a["layer"]:
        a, b = b, a
    return b["span"][0] <= a["layer"] <= b["span"][1]


def proof(data, pins, ties):
    atoms = data["atoms"]
    count = len(atoms)
    for atom in atoms:
        validate_atom(atom)
    adj = [set() for _ in atoms]
    pairs = set()
    local = []

    def bridge(a):
        return a["owner"] in ties and not a["pin"]

    def components():
        ids = list(range(count))
        for i in range(count):
            if ids[i] != i:
                continue
            todo = [i]
            while todo:
                for j in adj[todo.pop()]:
                    if ids[j] != i:
                        ids[j] = i
                        todo.append(j)
        return ids

    for i, j, kind, p in data["pairs"]:
        check(point(p) and 0 <= i < j < count and (i, j) not in pairs)
        pairs.add((i, j))
        a, b = atoms[i], atoms[j]
        check(common_layer(a, b))
        if kind == "S":
            check(separate(a, b, p))
            continue
        check(contains(a, p) and contains(b, p))
        if bridge(b):
            a, b, i, j = b, a, j, i
        if bridge(a) and a["owner"] == b["owner"] and b["pin"] in ties[a["owner"]]:
            check(kind == "T")
            local.append((i, j))
        else:
            check(kind == "C")
            adj[i].add(j)
            adj[j].add(i)
    ids = components()
    for i, j in combinations(range(count), 2):
        if (i, j) in pairs or ids[i] == ids[j]:
            continue
        a, b = atoms[i], atoms[j]
        if not common_layer(a, b):
            continue
        check(any(separate(a, b, n) for n in ((1, 0), (-1, 0), (0, 1), (0, -1))))
    for i, j in local:
        group = [a for k, a in enumerate(atoms) if ids[k] == ids[i]]
        pads = {atoms[b]["pin"] for a, b in local if ids[a] == ids[i]}
        if len(pads) != 2 or any(not bridge(a) or a["owner"] != atoms[i]["owner"] for a in group):
            adj[i].add(j)
            adj[j].add(i)
    ids = components()
    faults = []
    roots = []

    def add(kind, i, j):
        faults.append(dict(kind=kind, pins=[i, j], nm=[pins[i][1], pins[j][1]]))

    check(len(data["anchors"]) == len(pins))
    for i, (layer, p, ref, number, _) in enumerate(pins):
        check(point(p) and type(layer) is int and layer > 0)
        hits = [j for j, a in enumerate(atoms) if a["layer"] == layer and contains(a, p)]
        if any((a["pin"] and (a["owner"], a["pin"]) != (ref, number)) or
               (bridge(a) and ref != a["owner"]) for a in (atoms[j] for j in hits)):
            add("pin_swap", i, i)
        hits = [j for j in hits if not bridge(atoms[j])]
        anchor = data["anchors"][i]
        if not hits:
            check(anchor == count)
            add("open", i, i)
            roots.append(count + i)
        else:
            check(anchor in hits)
            roots.append(ids[anchor])
        for _, pad in local:
            if (atoms[pad]["owner"], atoms[pad]["pin"]) == (ref, number):
                check(roots[-1] == ids[pad])
    for i, j in combinations(range(len(pins)), 2):
        same = roots[i] == roots[j]
        if same != (pins[i][-1] == pins[j][-1]):
            add("short" if same else "open", i, j)
    return faults


def verify(report, manifest=None):
    check(report["version"] == 1)
    if report["verdict"] == "inconclusive":
        check(report["reason"] and "faults" not in report)
        return "inconclusive"
    verify_drills(report, manifest)
    pins = report["pins"]
    check(pins and len({(p[2], p[3]) for p in pins}) == len(pins))
    ties = {ref: {a, b} for ref, a, b in report["ties"]}
    check(len(ties) == len(report["ties"]))
    for ref, numbers in ties.items():
        check(len(numbers) == 2 and numbers <= {p[3] for p in pins if p[2] == ref})
    for bound in ("must", "may"):
        check(proof(report[bound], pins, ties) == report["faults"])
    check(report["verdict"] == ("failed" if report["faults"] else "certified"))
    return report["verdict"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("--manifest", type=Path, help="original text manifest for drill verification")
    args = parser.parse_args()
    try:
        result = verify(json.loads(args.report.read_text(encoding="utf-8")), args.manifest)
    except (OSError, ValueError, KeyError, IndexError, TypeError) as error:
        parser.error(str(error))
    print(result)
    return 2 if result == "inconclusive" else 0


if __name__ == "__main__":
    raise SystemExit(main())
