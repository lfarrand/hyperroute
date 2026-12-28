#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the contact forest and the separation proofs in a Gerber certificate.

The inputs to this check are the atoms and schematic pins in the report.
This check does not authenticate the source files or repeat the plot conversion.
"""
import argparse
import json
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
        check(a["layer"] == b["layer"] or not a["layer"] or not b["layer"])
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
        if a["layer"] and b["layer"] and a["layer"] != b["layer"]:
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


def verify(report):
    check(report["version"] == 1)
    if report["verdict"] == "inconclusive":
        check(report["reason"] and "faults" not in report)
        return "inconclusive"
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
    args = parser.parse_args()
    try:
        result = verify(json.loads(args.report.read_text(encoding="utf-8")))
    except (OSError, ValueError, KeyError, IndexError, TypeError) as error:
        parser.error(str(error))
    print(result)
    return 2 if result == "inconclusive" else 0


if __name__ == "__main__":
    raise SystemExit(main())
