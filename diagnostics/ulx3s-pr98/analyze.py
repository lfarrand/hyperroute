"""Summarize a matched, read-only ulx3s trace. Distances are in micrometres."""
from collections import defaultdict
from pathlib import Path
import csv
import hashlib
import json
import math
import re
import sys

ROOT = Path(sys.argv[1])
EXPECTED = json.loads(Path(sys.argv[2]).read_text(encoding="utf-8"))
TARGETS = ("/usb/ANT_433MHz", "WIFI_GPIO26", "FTDI_TXD", "/flash/FLASH_MOSI",
           "USB_FTDI_D-", "FTDI_nDTR")
LAYERS = {"F.Cu": 0, "In1.Cu": 1, "In2.Cu": 2, "B.Cu": 3}
BIN = 1000


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def trace(path):
    phases, attempts, order, blockers = {}, defaultdict(list), {}, defaultdict(list)
    cur = None
    with path.open(encoding="utf-8") as file:
        for row in csv.reader(file, delimiter="\t", quoting=csv.QUOTE_NONE):
            kind, *v = row
            if kind == "phase":
                if v[0] in phases:
                    raise RuntimeError(f"Repeated phase: {v[0]}")
                cur = {"budget": [int(v[1]), int(v[2])], "states": {}, "edges": []}
                phases[v[0]] = cur
            elif kind == "state":
                cur["states"][v[0]] = list(map(int, v[1:]))
            elif kind == "edge":
                cur["edges"].append((v[0], int(v[1]), *map(float, v[2:])))
            elif kind == "order":
                order[v[1]] = {"index": len(order), "net_index": int(v[0]), "hpwl": float(v[2]), "pads": v[3:]}
            elif kind == "attempt":
                attempts[v[1]].append({"phase": v[0], "stage": v[2], "pass": int(v[3]),
                                      "kept": bool(int(v[4])), "routed": list(map(int, v[5:7])),
                                      "budget_before_after_limit": list(map(int, v[7:10]))})
            elif kind == "blockers":
                blockers[v[1]].append({"phase": v[0], "nets": v[2:]})
            elif kind not in ("endphase", "transaction", "touched", "detail"):
                raise RuntimeError(f"Unexpected trace row {kind}")
    return phases, attempts, order, blockers


def session(path):
    result = defaultdict(list)
    net = None
    for line in path.read_text(encoding="utf-8").splitlines():
        if match := re.match(r'^      \(net ("[^"]*"|\S+)', line):
            net = match[1].strip('"')
        if net not in TARGETS:
            continue
        if match := re.fullmatch(r'        \(wire \(path (\S+) (\d+) +([^)]+)\)\)', line):
            values = list(map(lambda s: int(s) / 10, match[3].split()))
            for i in range(0, len(values) - 2, 2):
                result[net].append((net, LAYERS[match[1]], int(match[2]) / 20, *values[i:i+4]))
        if match := re.fullmatch(r'        \(via Via\[0-3\]_(\d+):\d+_um +(-?\d+) +(-?\d+)\)', line):
            xy = (int(match[2]) / 10, int(match[3]) / 10)
            result[net].append((net, -1, int(match[1]) / 2, *xy, *xy))
    return result


def point_distance(x, y, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    length = dx * dx + dy * dy
    t = max(0, min(1, ((x - ax) * dx + (y - ay) * dy) / length)) if length else 0
    return math.hypot(x - ax - t * dx, y - ay - t * dy)


def distance(a, b):
    _, _, _, ax, ay, bx, by = a
    _, _, _, cx, cy, dx, dy = b
    rx, ry, sx, sy = bx - ax, by - ay, dx - cx, dy - cy
    det = rx * sy - ry * sx
    if det:
        qx, qy = cx - ax, cy - ay
        if 0 <= (qx * sy - qy * sx) / det <= 1 and 0 <= (qx * ry - qy * rx) / det <= 1:
            return 0
    return min(point_distance(ax, ay, cx, cy, dx, dy), point_distance(bx, by, cx, cy, dx, dy),
               point_distance(cx, cy, ax, ay, bx, by), point_distance(dx, dy, ax, ay, bx, by))


def bins(edge):
    _, layer, r, ax, ay, bx, by = edge
    for z in range(4) if layer == -1 else (layer,):
        for x in range(math.floor((min(ax, bx) - r) / BIN), math.floor((max(ax, bx) + r) / BIN) + 1):
            for y in range(math.floor((min(ay, by) - r) / BIN), math.floor((max(ay, by) + r) / BIN) + 1):
                yield z, x, y


def overlaps(reference, edges):
    indexed = defaultdict(list)
    for i, edge in enumerate(edges):
        for key in bins(edge):
            indexed[key].append(i)
    result = {}
    for net, route in reference.items():
        hits = {}
        for a in route:
            possible = {i for key in bins(a) for i in indexed.get(key, ())}
            for i in possible:
                b = edges[i]
                peer = b[0]
                if peer == net:
                    continue
                gap = distance(a, b) - a[2] - b[2]
                if gap < -0.001 and (peer not in hits or gap < hits[peer]["gap_um"]):
                    hits[peer] = {"gap_um": round(gap, 3), "control_edge": a[1:], "phase_edge": b[1:]}
        result[net] = hits
    return result


reports, traces = {}, {}
for arm, expected in EXPECTED.items():
    d = ROOT / arm
    a = json.loads((d / "report.json").read_text(encoding="utf-8"))
    actual = {key: a[key] for key in expected["expected"]}
    same_ses = sha(d / "ulx3s.ses") == expected["ses_sha256"]
    verified = actual == expected["expected"] and same_ses
    repair = next(p for p in a["phases"] if p["phase"] == "repair")
    reports[arm] = {"verified": verified, "same_ses": same_ses, "actual": actual,
                    "repair_expansions": repair["expansions"],
                    "failed_repair_expansions": repair["repeats"]["failed_expansions"],
                    "budget_notes": [n for n in a["notes"] if "repair" in n and "budget" in n],
                    "profile": {p["phase"]: [dict(zip(p.get("net_columns", []), r))
                                             for r in p.get("nets", [])] for p in a["phases"]}}
    traces[arm] = trace(d / "trace.tsv")
    print(arm, reports[arm]["actual"], "same SES", same_ses, flush=True)

main, candidate = traces["main"], traces["candidate"]
reference = session(ROOT / "main" / "ulx3s.ses")
if set(reference) != set(TARGETS[:-1]):
    raise RuntimeError(f"Unexpected control paths in session: {list(reference)}")
routed_order_same = list(main[2]) == list(candidate[2])
order_changes = {n: [main[2].get(n), candidate[2].get(n)]
                 for n in sorted(main[2].keys() | candidate[2].keys())
                 if main[2].get(n) != candidate[2].get(n)}
history = defaultdict(list)
for phase, data in candidate[0].items():
    ctrl = main[0].get(phase)
    candidate_overlap = overlaps(reference, data["edges"])
    control_overlap = overlaps(reference, ctrl["edges"]) if ctrl else None
    for net in TARGETS:
        hits = candidate_overlap.get(net, {})
        new = (sorted(hits.keys() - control_overlap.get(net, {}).keys()) if ctrl else None)
        stages = {}
        for arm, traced in (("main", main), ("candidate", candidate)):
            stages[arm] = (traced[0].get(phase, {}).get("states", {}).get(net))
        profile = reports["candidate"]["profile"].get(phase, [])
        history[net].append({"phase": phase, "counts_fate": stages, "control_path_overlaps": hits,
                             "candidate_only_overlap_nets": new, "candidate_negotiation_attempts": [p for p in profile if p["net"] == candidate[2][net]["net_index"]]})
summary = {"reports": {k: {p: v for p, v in arm.items() if p != "profile"} for k, arm in reports.items()},
           "same_net_order": routed_order_same, "order_and_membership_changes": order_changes,
           "phase_history": history, "attempts": {k: v[1] for k, v in traces.items()},
           "observed_repair_blockers": {k: v[3] for k, v in traces.items()},
           "repair_budget_used_and_limit": {k: v[0]["repair"]["budget"] for k, v in traces.items()}}
(ROOT / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
lines = ["# ulx3s trace against saved PC sessions", "",
         f"Both replay hashes and deterministic counters matched: {all(x['verified'] for x in reports.values())}.",
         f"Initial HPWL-sorted net order equal: {routed_order_same}.", "",
         "| Net | First candidate incomplete phase with complete control | First candidate-only overlap with saved control path |",
         "|---|---|---|"]
for net in TARGETS[:-1]:
    rows = history[net]
    incomplete = next((r["phase"] for r in rows if (a := r["counts_fate"]["main"]) and
                       (b := r["counts_fate"]["candidate"]) and a[0] == a[1] and b[0] < b[1]), "none")
    overlap = next((r for r in rows if r["candidate_only_overlap_nets"]), None)
    first = f"{overlap['phase']}: {', '.join(overlap['candidate_only_overlap_nets'])}" if overlap else "none"
    lines.append(f"| {net} | {incomplete} | {first} |")
lines += ["", "An overlap is a physical witness at the end of a phase. It is not by itself the exact failed-search blocker.",
          "The detailed JSON contains per-net settle, second-chance and repair attempts and the shared repair budget.", ""]
for arm, r in summary["reports"].items():
    used, limit = summary["repair_budget_used_and_limit"][arm]
    lines.append(f"- {arm}: repair {r['repair_expansions']:,} expansions, "
                 f"{r['failed_repair_expansions']:,} failed-search expansions; "
                 f"shared budget {used:,}/{limit:,} at the end of repair.")
(ROOT / "summary.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
print("\n".join(lines), flush=True)
if not all(x["verified"] for x in reports.values()):
    raise RuntimeError("Replay mismatch; do not interpret the phase trace as the saved PC result")
