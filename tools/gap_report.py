#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Classify the open connections in saved HyperRoute benchmark artifacts.

Run with KiCad's Python: gap_report.py BENCH_OUT [--json details.json].
Pass --refill for an output directory produced with --keep-pours.
"""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
import re

import kicad_roundtrip as rt


def classify(explain, tight=None):
    """Classify one pad. None means that the geometry or report field is unknown."""
    kind = explain.get("kind")
    if kind == "no terminal":
        return "no-terminal", "shown"
    if kind == "static":
        return "boxed-in", "shown"
    if kind in ("not checked (time limit)", "not checked (iteration limit)"):
        return "limit", "shown"
    if kind == "blocked by other nets":
        forward = explain.get("conflict_cells")
        reverse = explain.get("reverse_cells")
        blockers = explain.get("blockers")
        if forward == 0 and reverse == 0 and blockers == []:
            return "no-blocker", "shown"
        if forward == 0 and isinstance(reverse, int) and reverse > 0:
            return "reverse-only", "shown"
        if isinstance(forward, int) and forward > 0 and tight is not None:
            return ("fine-pitch" if tight else "congestion"), "inferred"
    return "indeterminate", "unknown"


def track_space(dsn):
    """Default width plus two clearances in nm, from KiCad's exported structure rule."""
    structure = dsn.partition("(structure")[2].partition("(placement")[0]
    rule = re.search(r"\(rule\s+\(width\s+([\d.]+)\)\s+\(clearance\s+([\d.]+)\)", structure)
    if rule and re.search(r"\(unit\s+um\)", dsn):
        return 1000 * (float(rule[1]) + 2 * float(rule[2]))
    return None


def fine_pitch(pcbnew, pad, neighbours, space):
    """The 2026-11-22 sweep's nearest different-numbered copper pad heuristic."""
    if pad.GetAttribute() != pcbnew.PAD_ATTRIB_SMD:
        return False
    if space is None:
        return None
    pos = pad.GetPosition()
    pairs = [(math.hypot(q.GetPosition().x - pos.x, q.GetPosition().y - pos.y), q)
             for q in neighbours if q.GetNumber() != pad.GetNumber()]
    nearest = min((pair for pair in pairs if pair[0] > 1), key=lambda pair: pair[0], default=None)
    if nearest is None:
        return None
    pitch, other = nearest
    a, b = pad.GetBoundingBox(), other.GetBoundingBox()
    dx = max(0, max(a.GetLeft(), b.GetLeft()) - min(a.GetRight(), b.GetRight()))
    dy = max(0, max(a.GetTop(), b.GetTop()) - min(a.GetBottom(), b.GetBottom()))
    s, t = pad.GetSize(pcbnew.F_Cu), other.GetSize(pcbnew.F_Cu)
    gap = max(math.hypot(dx, dy), pitch - (min(s.x, s.y) + min(t.x, t.y)) / 2)
    return gap < space - 0.001


def pad_evidence(pcbnew, board, report, space):
    wanted = {(rt.plain_net_name(n["net"]), e["pad"]) for n in report.get("unrouted_details", [])
              for e in n.get("explain", [])}
    off_pads = rt.off_board_pads(pcbnew, board)
    off_ids = {pad.m_Uuid.AsString() for pad, _ in off_pads}
    pads, tight = {}, {}
    for part in board.GetFootprints():
        neighbours = [pad for pad in part.Pads() if list(pad.GetLayerSet().CuStack())]
        for pad in neighbours:
            key = rt.plain_net_name(pad.GetNetname()), part.GetReference() + "-" + pad.GetNumber()
            uid = pad.m_Uuid.AsString()
            pads[uid] = (key, uid in off_ids)
            if key in wanted:
                # The DSN can rename duplicate pad numbers. A shared name cannot identify geometry.
                tight[key] = None if key in tight else fine_pitch(pcbnew, pad, neighbours, space)
    return pads, tight, off_pads


def unique_pairs(candidates):
    """Match each explanation at most once. Accept only uniquely solvable components."""
    inverse = defaultdict(set)
    for edge, pads in candidates.items():
        for pad in pads:
            inverse[pad].add(edge)
    remaining = {edge for edge, pads in candidates.items() if pads}
    pairs = {}
    while remaining:
        todo = [remaining.pop()]
        group = {}
        while todo:
            edge = todo.pop()
            group[edge] = set(candidates[edge])
            for pad in group[edge]:
                linked = remaining & inverse[pad]
                remaining -= linked
                todo.extend(linked)
        if len(set.union(*group.values())) != len(group):
            continue
        matched = {}
        while group:
            # A unique perfect matching has a degree-one vertex on the edge side.
            single = next((e for e, keys in group.items() if len(keys) == 1), None)
            if single is None:
                break
            pad = group.pop(single).pop()
            matched[single] = pad
            for keys in group.values():
                keys.discard(pad)
        if not group:
            pairs.update(matched)
    return pairs


def reconcile(report, items, pads, tight, all_open, on_board_open):
    """KiCad rows and router pad evidence have different units. Join on net and endpoint."""
    explanations = []
    by_key = defaultdict(set)
    for detail in report.get("unrouted_details", []):
        net = rt.plain_net_name(detail["net"])
        for e in detail.get("explain", []):
            key = net, e["pad"]
            cause, how = classify(e, tight.get(key))
            by_key[key].add(len(explanations))
            blockers = e.get("blockers")
            count = (len({b["net"] for b in blockers if b["cells"] > 0})
                     if isinstance(blockers, list) and all("cells" in b and "net" in b for b in blockers)
                     else None)
            explanations.append(dict(net=net, pad=e["pad"], cause=cause, how=how, fine_pitch=tight.get(key),
                                     copper_blockers=count, kind=e.get("kind"), stage=e.get("stage")))
    lost = {(rt.plain_net_name(p["net"]), p["pin"]) for p in report.get("pins_not_found", [])}
    duplicate_keys = {key for key, count in Counter(key for key, _ in pads.values()).items() if count > 1}
    rows, candidates = [], {}
    for index, item in enumerate(items):
        endpoints = item.get("items", [])
        net = next(iter(rt.open_nets([item])))
        known = [pads[e["uuid"]] for e in endpoints if e.get("uuid") in pads]
        keys = {key for key, _ in known} - duplicate_keys
        row = dict(net=net, endpoints=[e.get("description", "") for e in endpoints],
                   cause="indeterminate", how="unknown", match="unmatched")
        if any(off for _, off in known):
            row.update(cause="off-board", how="shown", match="excluded")
        elif keys & lost:
            row.update(cause="reader", how="shown", match="missing pin")
        else:
            candidates[index] = {i for key in keys for i in by_key.get(key, ())}
        rows.append(row)
    paired = unique_pairs(candidates)
    for index, choices in candidates.items():
        if index in paired:
            e = explanations[paired[index]]
            rows[index].update(cause=e["cause"], how=e["how"], match="endpoint", explanation=paired[index])
        elif choices:
            rows[index].update(match="ambiguous", candidates=sorted(choices))
    # DRC lists can be capped. Connectivity supplies the total, but never the missing identities.
    for _ in range(all_open - len(rows)):
        rows.append(dict(cause="indeterminate", how="unknown", match="unlisted by DRC"))
    off_keys = {key for key, off in pads.values() if off} - {key for key, off in pads.values() if not off}
    matched = set(paired.values())
    unmatched = [i for i, e in enumerate(explanations)
                 if i not in matched and (e["net"], e["pad"]) not in off_keys]
    excluded = [i for i, e in enumerate(explanations) if (e["net"], e["pad"]) in off_keys]
    counts = dict(Counter(r["cause"] for r in rows))
    # Net-level counts also work for older reports with missing counts but no pad explanations.
    # Compare listed, on-board DRC edges with the router's per-net deficits in both directions.
    drc_by_net = Counter(r["net"] for r in rows if "net" in r and r["cause"] != "off-board")
    router_by_net = {rt.plain_net_name(d["net"]): d["missing"] for d in report.get("unrouted_details", [])
                     if d.get("missing") is not None}
    by_net = {n: {"drc_listed": drc_by_net[n], "router_missing": router_by_net.get(n)}
              for n in sorted(set(drc_by_net) | set(router_by_net))
              if drc_by_net[n] != router_by_net.get(n, 0)}
    congestion = Counter(explanations[r["explanation"]]["copper_blockers"] for r in rows
                         if r["cause"] == "congestion")
    return dict(connections=rows, explanations=explanations, unmatched_explanations=unmatched,
                excluded_explanations=excluded, net_count_differences=by_net, counts=counts, congestion_by_blockers={
                    str(n) if n is not None else "unknown": v for n, v in congestion.items()},
                drc_listed=len(items), kicad_all_open=all_open, kicad_on_board_open=on_board_open,
                excluded_connections=all_open - on_board_open,
                router_open=(report["connections"] - report["connections_routed"]
                             if "connections" in report and "connections_routed" in report else None))


def from_artifacts(folder, name, refill=False):
    folder = Path(folder)
    def artifact(suffix):
        return folder / (name + suffix)
    report = json.loads(artifact(".route.json").read_text(encoding="utf-8"))
    drc = json.loads(artifact(".routed.drc.json").read_text(encoding="utf-8"))
    routed = str(artifact(".routed.kicad_pcb"))
    pcbnew = rt._pcbnew()
    board = pcbnew.LoadBoard(routed)
    if refill and board.Zones():
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    board.BuildConnectivity()
    all_open = board.GetConnectivity().GetUnconnectedCount(False)
    pads, tight, off = pad_evidence(pcbnew, board, report, track_space(artifact(".dsn").read_text(encoding="utf-8")))
    for pad, _ in off:
        pad.SetNetCode(0)
    if off:
        board.BuildConnectivity()
    return reconcile(report, drc["unconnected_items"], pads, tight, all_open,
                     board.GetConnectivity().GetUnconnectedCount(False))


def counts_text(counts):
    return ", ".join(f"{k} {v}" for k, v in sorted(counts.items())) or "none"


def table(rows):
    lines = ["| board | open connections by cause |", "|---|---|"]
    for r in rows:
        if "gap_counts" in r:
            lines.append(f"| {r['board']} | {counts_text(r['gap_counts'])} |")
    return "\n".join(lines) if len(lines) > 2 else ""


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--json", type=Path)
    parser.add_argument("--refill", action="store_true")
    args = parser.parse_args(argv)
    results = {}
    for path in sorted(args.folder.glob("*.route.json")):
        name = path.name.removesuffix(".route.json")
        results[name] = from_artifacts(args.folder, name, args.refill)
    if not results:
        parser.error("no *.route.json files found in " + str(args.folder))
    if args.json:
        args.json.write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    print(table([dict(board=n, gap_counts=r["counts"]) for n, r in results.items()]))


if __name__ == "__main__":
    main()
