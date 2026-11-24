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
import sys

import corpus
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
    wanted = {(rt.plain_net_name(n["net"]), e["pad"]) for n in (report.get("unrouted_details") or [])
              for e in (n.get("explain") or [])}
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


def reconcile(report, items, pads, tight, all_open, on_board_open, pour_nets=(), excluded_by_net=None):
    """KiCad rows and router pad evidence have different units. Join on net and endpoint."""
    explanations = []
    by_key = defaultdict(set)
    for detail in (report.get("unrouted_details") or []):
        net = rt.plain_net_name(detail["net"])
        for e in (detail.get("explain") or []):
            key = net, e["pad"]
            cause, how = classify(e, tight.get(key))
            by_key[key].add(len(explanations))
            blockers = e.get("blockers")
            count = (len({b["net"] for b in blockers if b["cells"] > 0})
                     if isinstance(blockers, list) and all("cells" in b and "net" in b for b in blockers)
                     else None)
            explanations.append(dict(e, net=net, cause=cause, how=how, fine_pitch=tight.get(key), copper_blockers=count))
    lost = {(rt.plain_net_name(p["net"]), p["pin"]) for p in (report.get("pins_not_found") or [])}
    for warning in report.get("warnings") or []:
        match = re.fullmatch(r"net (.+): pin (.+) not found", warning)
        if match:
            lost.add((rt.plain_net_name(match[1]), match[2]))
    listed = {rt.plain_net_name(n) for n in (report.get("unrouted_nets") or [])} | {net for net, _ in by_key}
    listed.update(rt.plain_net_name(d["net"]) for d in (report.get("unrouted_details") or []))
    duplicate_keys = {key for key, count in Counter(key for key, _ in pads.values()).items() if count > 1}
    rows, candidates, reader_candidates = [], {}, {}
    for index, item in enumerate(items):
        endpoints = item.get("items", [])
        net = next(iter(rt.open_nets([item])))
        known = [pads[e["uuid"]] for e in endpoints if e.get("uuid") in pads]
        keys = {key for key, _ in known} - duplicate_keys
        row = dict(net=net, endpoints=endpoints,
                   cause="indeterminate", how="unknown", match="unmatched")
        if any(off for _, off in known):
            row.update(cause="off-board", how="shown", match="off-board endpoint")
        elif keys & lost:
            reader_candidates[index] = keys & lost
            row.update(match="ambiguous missing pin")
        elif net in pour_nets and net not in listed:
            row["match"] = "left to the pour"
        elif net and net not in listed and report.get("unrouted_nets") is not None:
            row["match"] = "KiCad only"
        else:
            candidates[index] = {i for key in keys for i in by_key.get(key, ())}
        rows.append(row)
    for index, (_, pin) in unique_pairs(reader_candidates).items():
        rows[index].update(cause="reader", how="shown", match="missing pin", pin=pin)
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
    drc_nets = {r.get("net") for r in rows}
    router_only = [i for i in unmatched if explanations[i]["net"] not in drc_nets] if (
        len(items) == all_open and "" not in drc_nets) else []
    counts = dict(Counter(r["cause"] for r in rows))
    # A-X-B with X off board has two touching edges, but excluding X leaves A-B open.
    # Only the native connectivity delta gives the score's denominator for each net.
    drc_by_net = Counter(r["net"] for r in rows if "net" in r)
    touches = Counter(r["net"] for r in rows if r["cause"] == "off-board")
    router_by_net = {rt.plain_net_name(d["net"]): d["missing"] for d in (report.get("unrouted_details") or [])
                     if d.get("missing") is not None}
    by_net, rebuilt, additional = {}, {}, []
    complete = len(items) == all_open and "" not in drc_by_net
    for net in sorted(set(drc_by_net) | set(router_by_net) | set(excluded_by_net or {})):
        delta = (excluded_by_net or {}).get(net, 0)
        measured = excluded_by_net is not None or on_board_open == all_open
        comparable = drc_by_net[net] if complete else None
        if comparable is not None and "connections_off_board" in report:
            comparable = comparable - delta if measured else None
        if comparable is None or comparable != router_by_net.get(net, 0):
            by_net[net] = dict(drc_listed=drc_by_net[net], kicad_comparable=comparable,
                               router_missing=router_by_net.get(net))
        if complete and measured and touches[net] != delta:
            rebuilt[net] = dict(kicad_on_board_open=drc_by_net[net] - delta, drc_off_board_edges=touches[net],
                                excluded_connections=delta)
            for _ in range(touches[net] - delta):
                additional.append(dict(net=net, cause="indeterminate", how="unknown", match="after excluding pads"))
    congestion = Counter(explanations[r["explanation"]]["copper_blockers"] for r in rows
                         if r["cause"] == "congestion")
    return dict(connections=rows, explanations=explanations, unmatched_explanations=unmatched,
                router_only_explanations=router_only,
                excluded_explanations=excluded, net_count_differences=by_net, changed_ratsnest=rebuilt,
                additional_on_board_connections=additional,
                counts=counts, congestion_by_blockers={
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
    routed = artifact(".routed.kicad_pcb")
    if not routed.is_file():
        raise FileNotFoundError(routed)
    pcbnew = rt._pcbnew()
    board = pcbnew.LoadBoard(str(routed))
    if board is None:
        raise ValueError(f"KiCad could not load {routed}")
    pour_nets = set()
    if refill and board.Zones():
        pour_nets = {rt.plain_net_name(z.GetNetname()) for z in board.Zones() if not z.GetIsRuleArea() and z.GetNetname()}
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    pads, tight, off = pad_evidence(pcbnew, board, report, track_space(artifact(".dsn").read_text(encoding="utf-8")))
    counts = rt.count_without_off_board(board, off, per_net=True)
    return reconcile(report, drc["unconnected_items"], pads, tight,
                     counts["unconnected_all"], counts["unconnected"], pour_nets, counts["excluded_by_net"])


def summary(detail):
    fields = dict(gap_counts=detail["counts"], gap_excluded=detail["excluded_connections"],
                  gap_congestion=detail["congestion_by_blockers"])
    if detail.get("additional_on_board_connections"):
        fields["gap_after_exclusion"] = len(detail["additional_on_board_connections"])
    return fields


def counts_text(counts, congestion=None, after_exclusion=0):
    parts = []
    for cause, count in sorted(counts.items()):
        if cause == "off-board":
            continue
        text = f"{cause} {count}"
        if cause == "congestion" and congestion:
            groups = [f"{v} with {k} blocking " + ("net" if k == "1" else "nets") for k, v in sorted(congestion.items())]
            text += " (" + ", ".join(groups) + ")"
        parts.append(text)
    if after_exclusion:
        parts.append(f"indeterminate {after_exclusion} after excluding pads")
    return ", ".join(parts) or "none"


def table(rows):
    lines = ["| board | open by cause (other edges) | DRC edges touching an off-board pad | excluded by KiCad | router |",
             "|---|---|---|---|---|"]
    for r in rows:
        if "gap_counts" in r:
            counts = r["gap_counts"]
            causes = counts_text(counts, r.get("gap_congestion"), r.get("gap_after_exclusion", 0))
            values = [causes, counts.get("off-board", 0), r.get("gap_excluded", "unknown")]
        elif "gap_error" in r:
            values = ["evidence unavailable", "unknown", "unknown"]
        else:
            continue
        board = corpus.board_label(r["board"], r.get("synthetic"))
        cells = [board, *values, r.get("label", "")]
        lines.append("| " + " | ".join(str(cell).replace("|", "\\|") for cell in cells) + " |")
    return "\n".join(lines) if len(lines) > 2 else ""


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--json", type=Path)
    parser.add_argument("--refill", action="store_true")
    args = parser.parse_args(argv)
    results = {}
    boards = {p.stem for p in args.folder.glob("*.dsn")}
    boards.update(p.name.removesuffix(".route.json") for p in args.folder.glob("*.route.json"))
    for name in sorted(boards):
        try:
            results[name] = from_artifacts(args.folder, name, args.refill)
        except (OSError, ValueError, KeyError) as exc:
            # A failed or interrupted board may have a route report but no imported board or DRC.
            results[name] = {"error": str(exc)}
            print(f"{name}: {exc}", file=sys.stderr)
    if not results:
        parser.error("no benchmark DSNs or route reports found in " + str(args.folder))
    if args.json:
        args.json.write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    print(table([dict(board=n, gap_error=r["error"]) if "error" in r else dict(board=n, **summary(r))
                 for n, r in results.items()]))
    return int(any("error" in r for r in results.values()))


if __name__ == "__main__":
    raise SystemExit(main())
