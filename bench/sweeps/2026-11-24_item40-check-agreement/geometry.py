#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 40, step 20: why KiCad passed 8 and refused 27 of the 35 historical reverse-only paths.

Reads the verified board archives of ../2026-11-23_item40-reverse-paths (extract each
verified-capture/board-<board>.zip, and the .tar.xz inside it, into DIR/<board>/) and prints,
per case:

* KiCad-clean cases: for each reverse blocker in the historical ledger, the nearest pair of its
  copper and the trial copper: centre distance, the distance the rules need (via land or half
  width, plus half width, plus clearance), and whether the excess lies in the 2m rim of the old
  padded conflict disk (m = half a cell diagonal).
* KiCad-refused cases: for each DRC error, whether the other net is a reverse blocker, and
  whether its track there is on the router's grid (as the diagnostic search saw it) or was moved
  by pull-tight after that search ("smoothed": an end off the grid, or a direction that is not a
  multiple of 45 degrees).

Usage: python3 geometry.py DIR
"""
import collections
import csv
import json
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
STEP19 = os.path.join(HERE, "..", "2026-11-23_item40-reverse-paths")
# Session units are 0.1 um. Clearances and via sizes are those of each routed-input.dsn.
BOARDS = {
    "kit-dev-coldfire-xilinx_5213": dict(clearance=1500, via={"Via[0-3]_600:400_um": 6000, "Via[0-3]_800:400_um": 8000}),
    "video": dict(clearance=2000, via={"Via[0-3]_889:400_um": 8890, "Via[0-3]_800:400_um": 8000}),
}
WIRE = re.compile(r"\(wire \(path (\S+) (\d+)\s+([-\d\s]+)\)")
VIA = re.compile(r"\(via (\S+) (-?\d+) (-?\d+)")


def parse_ses(path):
    text = open(path).read()
    wires, vias = collections.defaultdict(list), collections.defaultdict(list)
    for m in re.finditer(r'\(net ("?)(.*?)\1\n(.*?)\n      \)', text, re.S):
        net, body = m.group(2), m.group(3)
        for w in WIRE.finditer(body):
            n = list(map(int, w.group(3).split()))
            wires[net].append((w.group(1), int(w.group(2)), list(zip(n[0::2], n[1::2]))))
        for v in VIA.finditer(body):
            vias[net].append((v.group(1).strip('"'), int(v.group(2)), int(v.group(3))))
    return wires, vias


def seg_point(p, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    length2 = dx * dx + dy * dy
    t = 0 if length2 == 0 else max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length2))
    return math.hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy)


def seg_seg(a, b, c, d):
    # The clean cases' copper does not cross (KiCad found no error), so the ends decide.
    return min(seg_point(a, c, d), seg_point(b, c, d), seg_point(c, a, b), seg_point(d, a, b))


def nearest(cf, bvias, bwires, tw, tv):
    """(excess over the rule, kind, centre distance, rule distance) of the nearest pair."""
    best = None

    def keep(slack, kind, d, need):
        nonlocal best
        if best is None or slack < best[0]:
            best = (slack, kind, d, need)

    for name, x, y in bvias:
        r = cf["via"][name] / 2
        for _, w, pts in tw:
            for a, b in zip(pts, pts[1:]):
                d, need = seg_point((x, y), a, b), r + w / 2 + cf["clearance"]
                keep(d - need, "its via beside the trial track", d, need)
        for name2, x2, y2 in tv:
            d, need = math.hypot(x - x2, y - y2), r + cf["via"][name2] / 2 + cf["clearance"]
            keep(d - need, "its via beside a trial via", d, need)
    for layer, w, pts in bwires:
        for a, b in zip(pts, pts[1:]):
            for tl, w2, tpts in tw:
                if tl != layer:
                    continue
                for c, d_ in zip(tpts, tpts[1:]):
                    d, need = seg_seg(a, b, c, d_), w / 2 + w2 / 2 + cf["clearance"]
                    keep(d - need, "its track beside the trial track", d, need)
            for name2, x2, y2 in tv:
                d, need = seg_point((x2, y2), a, b), w / 2 + cf["via"][name2] / 2 + cf["clearance"]
                keep(d - need, "its track beside a trial via", d, need)
    return best


def main(root):
    ledger = {(r["board"], r["net"], r["pad"]): json.loads(r["blockers_net_forward_reverse"])
              for r in csv.DictReader(open(os.path.join(STEP19, "historical-cases.tsv")), delimiter="\t")}
    verdicts = {(bd["board"], c["net"], c["pad"]): c["judgment"]
                for bd in json.load(open(os.path.join(STEP19, "verified-capture", "all-35.json")))["boards"]
                for c in bd["cases"]}
    totals = collections.Counter()
    for board, cf in BOARDS.items():
        ev = os.path.join(root, board, "evidence")
        traces = [json.loads(line) for line in open(os.path.join(ev, "traces.jsonl"))]
        # The grid, from two nodes of one trace: node = [gx, gy, layer, x, y, width, junction].
        n0 = traces[0]["trace"]["nodes"][0]
        n1 = next(n for n in traces[0]["trace"]["nodes"] if n[0] != n0[0] and n[2] == n0[2])
        g = (n1[3] - n0[3]) / (n1[0] - n0[0])
        ox, oy = n0[3] - n0[0] * g, n0[4] - n0[1] * g
        two_m = g * math.sqrt(2)

        def on_grid(p):
            fx, fy = (p[0] - ox) / g, (p[1] - oy) / g
            return abs(fx - round(fx)) * g < 2 and abs(fy - round(fy)) * g < 2

        wires, vias = parse_ses(os.path.join(ev, "baseline.ses"))
        judgments = json.load(open(os.path.join(ev, "judgments.json")))
        judgments = judgments if isinstance(judgments, list) else judgments["cases"]
        print(f"{board}: grid {g / 10:.3f} um, 2m = {two_m / 10:.1f} um")
        for i, case in enumerate(judgments, 1):
            net, pad = case["net"], case["pad"]
            verdict = verdicts[(board, net, pad)]
            blockers = [b[0] for b in ledger[(board, net, pad)]]
            print(f"  trial-{i} {net} {pad}: KiCad {verdict}")
            if verdict == "clean":
                tw, tv = [], []
                for _, line in case["insertions"]:
                    w = WIRE.search(line)
                    if w:
                        n = list(map(int, w.group(3).split()))
                        tw.append((w.group(1), int(w.group(2)), list(zip(n[0::2], n[1::2]))))
                    v = VIA.search(line)
                    if v:
                        tv.append((v.group(1).strip('"'), int(v.group(2)), int(v.group(3))))
                for bn in blockers:
                    found = nearest(cf, vias.get(bn, []), wires.get(bn, []), tw, tv)
                    if found is None:
                        print(f"    {bn}: no copper in the session")
                        continue
                    slack, kind, d, need = found
                    rim = "in the 2m rim" if 0 <= slack <= two_m else ("outside the rim" if slack > two_m else "TOO NEAR")
                    totals[(board, "clean", kind, rim)] += 1
                    print(f"    {bn}: {kind}, centres {d / 10:.1f} um apart, rule needs {need / 10:.1f} "
                          f"(+{slack / 10:.1f}, {rim})")
                continue
            drc = json.load(open(os.path.join(root, board, "reimports", f"trial-{i}", "candidate.drc.json")))
            for v in drc["violations"]:
                if v["severity"] != "error":
                    continue
                for it in v["items"]:
                    m = re.search(r"\[(.*?)\]", it["description"])
                    if not m or m.group(1) == net:
                        continue
                    other = m.group(1).replace("//", "/{slash}")  # KiCad's name -> the session's
                    p = (it["pos"]["x"] * 10000, -it["pos"]["y"] * 10000)
                    state = it["description"].split(" ")[0]
                    if state == "Track":
                        best = min(((seg_point(p, a, b), a, b) for _, _, pts in wires.get(other, [])
                                    for a, b in zip(pts, pts[1:])), default=None)
                        if best is None:
                            state = "track not in the session"
                        else:
                            _, a, b = best
                            ang = math.degrees(math.atan2(b[1] - a[1], b[0] - a[0])) % 45
                            straight = on_grid(a) and on_grid(b) and min(ang, 45 - ang) <= 0.05
                            state = "on the grid" if straight else "smoothed"
                    who = "a reverse blocker" if other in blockers else "not a blocker"
                    totals[(board, "refused", who, state)] += 1
                    print(f"    {v['type']}: {other} ({who}), its copper {state}")
    print("\nTotals")
    for k, v in sorted(totals.items()):
        print(" ", " | ".join(k), ":", v)


if __name__ == "__main__":
    main(sys.argv[1])
