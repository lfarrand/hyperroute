#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Classify the open connections in saved HyperRoute benchmark artifacts.

Run with KiCad's Python:
  gap_report.py BENCH_OUT [--json details.json] [--boards CORPUS_DIR] [--bench-json bench.json]
                          [--summary-json summary.json] [--grouped]
Pass --refill for an output directory produced with --keep-pours.
Pass --boards DIR or --source-board FILE to identify nets whose copper pour zones were stripped
from the original board before routing.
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


PAD_ACCESS_CAUSES = frozenset({"no-terminal", "boxed-in", "fine-pitch"})
CONGESTION_CAUSES = frozenset({"congestion", "no-blocker", "reverse-only"})
CAP_CAUSES = frozenset({"limit"})
GROUP_ORDER = ("stripped_pour", "pad_access", "congestion", "cap_timeout", "other")
BARE_BOARD_OBSTACLE_CLASSES = (
    "same_part_pad",
    "other_part_pad",
    "keepout",
    "hole",
    "board_edge",
    "via_rule",
    "layer_limit",
)
DSN_MATCH_TOL_MM = 0.05


def group_of(cause, stripped_pour_net=False):
    """Map one open connection's fine-grained cause and pour status to its high-level group.

    Returns None for off-board edges (counted apart from on-board open connections).
    Cap/timeout takes precedence because an aborted run leaves nets unchecked; otherwise
    nets carried by a stripped copper pour are separated from signal/non-pour nets while
    preserving the underlying physical cause in `counts` and `counts_by_stripped_pour`.
    """
    if cause == "off-board":
        return None
    if cause in CAP_CAUSES:
        return "cap_timeout"
    if stripped_pour_net:
        return "stripped_pour"
    if cause in PAD_ACCESS_CAUSES:
        return "pad_access"
    if cause in CONGESTION_CAUSES:
        return "congestion"
    return "other"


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


def _dsn_sexpr_parse(text):
    """Parse Specctra DSN s-expressions, honoring `(string_quote X)` and no `#` comments."""
    n = len(text)
    i = 0
    quote = '"'
    stack = []
    cur = []
    ws = " \t\r\n\f\v"
    ends = ws + "()"

    def closing_pin_quote(open_pos):
        nl = text.find("\n", open_pos + 1)
        limit = n if nl < 0 else nl
        close = text.find(quote, open_pos + 1, limit)
        if close >= 0 and (close + 1 >= n or text[close + 1] in ends):
            return close
        return -1

    while i < n:
        c = text[i]
        if c in ws:
            i += 1
        elif c == "(":
            stack.append(cur)
            cur = []
            i += 1
        elif c == ")":
            if not stack:
                raise ValueError("unbalanced ')'")
            done = cur
            cur = stack.pop()
            cur.append(done)
            i += 1
        elif len(cur) == 1 and cur[0] == "string_quote":
            quote = c
            cur.append(c)
            i += 1
        elif c == quote:
            j = text.find(quote, i + 1)
            if j < 0:
                raise ValueError("unterminated quoted string")
            atom = text[i + 1:j]
            i = j + 1
            if i < n and text[i] == "-":
                atom += "-"
                i += 1
                if i < n and text[i] == quote:
                    close = closing_pin_quote(i)
                    if close >= 0:
                        atom += text[i + 1:close]
                        i = close + 1
                    else:
                        k = i
                        while k < n and text[k] not in ends:
                            k += 1
                        atom += text[i:k]
                        i = k
                else:
                    k = i
                    while k < n and text[k] not in ends:
                        k += 1
                    atom += text[i:k]
                    i = k
            cur.append(atom)
        else:
            start = i
            atom = None
            while i < n and text[i] not in ends:
                if text[i] == quote and i > start and text[i - 1] == "-":
                    close = closing_pin_quote(i)
                    if close >= 0:
                        atom = text[start:i] + text[i + 1:close]
                        i = close + 1
                        break
                i += 1
            cur.append(text[start:i] if atom is None else atom)
    if stack:
        raise ValueError("unterminated '('")
    return cur


def dsn_pin_positions(dsn_text):
    """{(ref, pin_name): (x_mm, y_mm)} in KiCad coordinates (y down) from a Specctra DSN.

    Used to disambiguate duplicate pad numbers that KiCad's DSN export renames with `@N`
    suffixes (such as `SW1-2` / `SW1-2@1` or `U8-27` / `U8-27@1`). Returns {} when the DSN
    has no library/placement sections or cannot be parsed.
    """
    if not dsn_text or "(placement" not in dsn_text or "(library" not in dsn_text:
        return {}
    try:
        tree = _dsn_sexpr_parse(dsn_text)
    except ValueError:
        return {}
    if not tree or not isinstance(tree[0], list):
        return {}
    root = tree[0]
    unit_scale = 1e-3
    saw_unit = False
    images = {}
    placements = []
    for node in root[1:]:
        if not isinstance(node, list) or not node:
            continue
        head = node[0]
        if head == "resolution" and not saw_unit and len(node) > 1 and isinstance(node[1], str):
            unit_scale = {"um": 1e-3, "mm": 1.0, "mil": 0.0254}.get(node[1].lower(), 1e-3)
        elif head == "unit" and len(node) > 1 and isinstance(node[1], str):
            unit_scale = {"um": 1e-3, "mm": 1.0, "mil": 0.0254}.get(node[1].lower(), 1e-3)
            saw_unit = True
        elif head == "library":
            for child in node[1:]:
                if isinstance(child, list) and len(child) > 1 and child[0] == "image":
                    pins = []
                    for item in child[2:]:
                        if isinstance(item, list) and len(item) >= 5 and item[0] == "pin":
                            rest = item[2:]
                            if rest and isinstance(rest[0], list) and rest[0] and rest[0][0] == "rotate":
                                rest = rest[1:]
                            if len(rest) >= 3 and all(isinstance(v, str) for v in rest[:3]):
                                try:
                                    pins.append((rest[0], float(rest[1]), float(rest[2])))
                                except ValueError:
                                    continue
                    images[child[1]] = pins
        elif head == "placement":
            for child in node[1:]:
                if isinstance(child, list) and len(child) > 1 and child[0] == "component":
                    img = child[1]
                    for item in child[2:]:
                        if isinstance(item, list) and item and item[0] == "place":
                            atoms = [a for a in item[1:] if isinstance(a, str)]
                            if len(atoms) >= 3:
                                try:
                                    px, py = float(atoms[1]), float(atoms[2])
                                    side = atoms[3] if len(atoms) > 3 else "front"
                                    rot = float(atoms[4]) if len(atoms) > 4 else 0.0
                                except ValueError:
                                    continue
                                placements.append((img, atoms[0], px, py, side, rot))
    out = {}
    for img, ref, px, py, side, rot in placements:
        rad = math.radians(rot)
        cos_r, sin_r = math.cos(rad), math.sin(rad)
        back = side.lower() == "back"
        for pin_name, lx, ly in images.get(img, ()):
            if back:
                lx = -lx
            rx = lx * cos_r - ly * sin_r
            ry = lx * sin_r + ly * cos_r
            out[(ref, pin_name)] = ((px + rx) * unit_scale, -(py + ry) * unit_scale)
    return out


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


def _resolve_duplicate_pads(group_pads, ref, num, dsn_by_base):
    """Match duplicate-numbered pads on one footprint to their unique DSN pin names (`2`, `2@1`)."""
    dsn_cands = dsn_by_base.get((ref, num))
    if not dsn_cands:
        return {}
    candidates = {}
    for pad in group_pads:
        pos = pad.GetPosition()
        px, py = pos.x / 1e6, pos.y / 1e6
        uid = pad.m_Uuid.AsString()
        hits = {pin for pin, dx, dy in dsn_cands if math.hypot(px - dx, py - dy) <= DSN_MATCH_TOL_MM}
        if hits:
            candidates[uid] = hits
    return unique_pairs(candidates)


def pad_evidence(pcbnew, board, report, space, dsn=None):
    wanted = {(rt.plain_net_name(n["net"]), e["pad"]) for n in (report.get("unrouted_details") or [])
              for e in (n.get("explain") or [])}
    off_pads = rt.off_board_pads(pcbnew, board)
    off_ids = {pad.m_Uuid.AsString() for pad, _ in off_pads}
    dsn_by_base = defaultdict(list)
    if dsn:
        for (ref, pin), (dx, dy) in dsn_pin_positions(dsn).items():
            dsn_by_base[(ref, pin.split("@", 1)[0])].append((pin, dx, dy))
    pads, tight = {}, {}
    for part in board.GetFootprints():
        ref = part.GetReference()
        neighbours = [pad for pad in part.Pads() if list(pad.GetLayerSet().CuStack())]
        by_num = defaultdict(list)
        for pad in neighbours:
            by_num[(rt.plain_net_name(pad.GetNetname()), pad.GetNumber())].append(pad)
        resolved = {}
        if dsn_by_base:
            for (_, num), group in by_num.items():
                if len(group) > 1:
                    resolved.update(_resolve_duplicate_pads(group, ref, num, dsn_by_base))
        for pad in neighbours:
            uid = pad.m_Uuid.AsString()
            pin_name = resolved.get(uid, pad.GetNumber())
            key = rt.plain_net_name(pad.GetNetname()), ref + "-" + pin_name
            pads[uid] = (key, uid in off_ids)
            if key in wanted:
                # The DSN can rename duplicate pad numbers. Without a unique DSN position match,
                # a shared name cannot identify geometry.
                tight[key] = None if key in tight else fine_pitch(pcbnew, pad, neighbours, space)
    return pads, tight, off_pads


def source_pour_nets(board_path):
    """Named copper-pour nets on an unstripped .kicad_pcb file, normalised."""
    text = Path(board_path).read_text(encoding="utf-8")
    _, _, nets = corpus.board_facts(text)
    return {rt.plain_net_name(n) for n in nets}


def find_source_boards(boards_dir):
    """{board_stem: Path} for every .kicad_pcb under boards_dir."""
    root = Path(boards_dir)
    return {Path(rel).stem: root / rel for rel in corpus.find_boards(str(root))}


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


def reconcile(report, items, pads, tight, all_open, on_board_open, pour_nets=(), excluded_by_net=None,
              stripped_pour_nets=(), timed_out=False):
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
            scoped = e.get("scoped_core") if isinstance(e.get("scoped_core"), dict) else {}
            bare_proven = bool(scoped.get("bare_board_proven"))
            bare_obstacles = list(scoped.get("bare_board_obstacles") or [])
            explanations.append(dict(e, net=net, cause=cause, how=how, fine_pitch=tight.get(key),
                                     copper_blockers=count, bare_board_proven=bare_proven,
                                     bare_board_obstacles=bare_obstacles))
    lost = {(rt.plain_net_name(p["net"]), p["pin"]) for p in (report.get("pins_not_found") or [])}
    for warning in report.get("warnings") or []:
        match = re.fullmatch(r"net (.+): pin (.+) not found", warning)
        if match:
            lost.add((rt.plain_net_name(match[1]), match[2]))
    listed = {rt.plain_net_name(n) for n in (report.get("unrouted_nets") or [])} | {net for net, _ in by_key}
    listed.update(rt.plain_net_name(d["net"]) for d in (report.get("unrouted_details") or []))
    stripped_pours = {rt.plain_net_name(n) for n in stripped_pour_nets}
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
    matched = set(paired.values())
    unmatched_cands = {index: choices - matched for index, choices in candidates.items() if index not in paired}
    ref_count = Counter(i for choices in unmatched_cands.values() for i in choices)
    for index, choices in candidates.items():
        if index in paired:
            e = explanations[paired[index]]
            rows[index].update(cause=e["cause"], how=e["how"], match="endpoint", explanation=paired[index])
            if e["bare_board_proven"]:
                rows[index]["bare_board_proven"] = True
                rows[index]["bare_board_obstacles"] = e["bare_board_obstacles"]
        elif choices:
            avail = unmatched_cands[index]
            if avail and all(ref_count[i] == 1 for i in avail):
                sigs = {(explanations[i]["cause"], explanations[i]["how"]) for i in avail}
                if len(sigs) == 1:
                    cause, how = next(iter(sigs))
                    if cause != "indeterminate":
                        rows[index].update(cause=cause, how=how, match="both endpoints",
                                           explanations=sorted(avail))
                        bare_av = [explanations[i] for i in sorted(avail) if explanations[i]["bare_board_proven"]]
                        if bare_av:
                            rows[index]["bare_board_proven"] = True
                            rows[index]["bare_board_obstacles"] = bare_av[0]["bare_board_obstacles"]
                        matched.update(avail)
                        continue
            rows[index].update(match="ambiguous", candidates=sorted(choices))
    # DRC lists can be capped. Connectivity supplies the total, but never the missing identities.
    for _ in range(all_open - len(rows)):
        rows.append(dict(cause="indeterminate", how="unknown", match="unlisted by DRC"))
    stopped_early = bool(report.get("stopped_early"))
    timed_out = bool(timed_out)
    if timed_out or stopped_early:
        limit_match = "harness timeout" if timed_out else "stopped early"
        limit_how = "shown" if timed_out else "inferred"
        for row in rows:
            if row["cause"] == "indeterminate" and row["match"] in ("unmatched", "KiCad only", "unlisted by DRC"):
                row.update(cause="limit", how=limit_how, match=limit_match)
    off_keys = {key for key, off in pads.values() if off} - {key for key, off in pads.values() if not off}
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
    for row in rows:
        is_pour = bool(row.get("net") and row["net"] in stripped_pours)
        row["stripped_pour_net"] = is_pour
        row["group"] = group_of(row["cause"], is_pour)
    for row in additional:
        is_pour = bool(row.get("net") and row["net"] in stripped_pours)
        row["stripped_pour_net"] = is_pour
        row["group"] = group_of(row["cause"], is_pour)
    congestion = Counter()
    for r in rows:
        if r["cause"] != "congestion":
            continue
        if "explanation" in r:
            congestion[explanations[r["explanation"]]["copper_blockers"]] += 1
        elif "explanations" in r:
            vals = {explanations[i]["copper_blockers"] for i in r["explanations"]}
            congestion[next(iter(vals)) if len(vals) == 1 else None] += 1
    groups = {g: 0 for g in GROUP_ORDER}
    for r in rows:
        if r["group"] is not None:
            groups[r["group"]] += 1
    for r in additional:
        if r["group"] is not None:
            groups[r["group"]] += 1
    counts_by_stripped_pour = {
        "stripped_pour": dict(Counter(r["cause"] for r in rows if r["stripped_pour_net"])),
        "other": dict(Counter(r["cause"] for r in rows if not r["stripped_pour_net"])),
    }
    bare_proofs = _summarize_bare_explanations(explanations)
    return dict(connections=rows, explanations=explanations, unmatched_explanations=unmatched,
                router_only_explanations=router_only,
                excluded_explanations=excluded, net_count_differences=by_net, changed_ratsnest=rebuilt,
                additional_on_board_connections=additional,
                counts=counts, counts_by_stripped_pour=counts_by_stripped_pour,
                groups=groups, stripped_pour_nets=sorted(stripped_pours),
                bare_board_proofs=bare_proofs,
                stopped_early=stopped_early, timed_out=timed_out,
                congestion_by_blockers={
                    str(n) if n is not None else "unknown": v for n, v in congestion.items()},
                drc_listed=len(items), kicad_all_open=all_open, kicad_on_board_open=on_board_open,
                excluded_connections=all_open - on_board_open,
                router_open=(report["connections"] - report["connections_routed"]
                             if "connections" in report and "connections_routed" in report else None))


def _is_timeout_row(bench_row):
    return bool(bench_row and (bench_row.get("timed_out") or bench_row.get("error") == "timeout"))


def _bench_row_pour_nets(bench_row):
    if not bench_row:
        return set()
    pours = (bench_row.get("manifest") or {}).get("pours") or {}
    return {rt.plain_net_name(n) for n in (pours.get("nets") or ())}


def _board_evidence(routed, report, dsn, refill=False, reader=None):
    """Read the pad identities and count the off-board connections for each net."""
    space = track_space(dsn)
    if not rt.use_no_swig(reader):
        pcbnew = rt._pcbnew()
        board = pcbnew.LoadBoard(str(routed))
        if board is None:
            raise ValueError(f"KiCad could not load {routed}")
        pours = set()
        if refill and board.Zones():
            pours = {rt.plain_net_name(z.GetNetname()) for z in board.Zones()
                     if not z.GetIsRuleArea() and z.GetNetname()}
            pcbnew.ZONE_FILLER(board).Fill(board.Zones())
        pads, tight, off = pad_evidence(pcbnew, board, report, space, dsn=dsn)
        return pads, tight, rt.count_without_off_board(board, off, per_net=True), pours

    ns = rt._noswig()
    counts = ns.read_for_scoring(str(routed), refill)
    board = counts["board"]
    pours = {rt.plain_net_name(z["net"]) for z in board["zones"]
             if refill and not z["is_rule_area"] and z["net"]}
    off = {id(p) for p, _ in counts["off"]}
    counts["excluded_by_net"] = {}
    if off:
        before = ns.pad_components(board)
        after = ns.pad_components(board, {i for i, p in enumerate(board["pads"]) if id(p) in off})
        for p, _ in counts["off"]:
            net = p["net"]
            counts["excluded_by_net"][rt.plain_net_name(net)] = (
                len(before.get(net, ())) - max(1, len(after.get(net, ())))
            )
    pads, tight = {}, {}
    wanted = {(rt.plain_net_name(n["net"]), e["pad"]) for n in report.get("unrouted_details") or []
              for e in n.get("explain") or []}
    for fp in board["footprints"]:
        neighbours = [p for p in fp["pads"] if p["cu_layers"]]
        for p in neighbours:
            key = rt.plain_net_name(p["net"]), p["ref"] + "-" + p["dsn_pin"]
            pads[p["uuid"]] = (key, id(p) in off)
            if key not in wanted:
                continue
            if p["type"] != "smd":
                tight[key] = False
                continue
            pairs = [(math.dist(p["pos_nm"], q["pos_nm"]), q) for q in neighbours
                     if q["number"] != p["number"]]
            pitch, other = min((pair for pair in pairs if pair[0] > 1),
                               key=lambda pair: pair[0], default=(0, None))
            if not other or space is None:
                tight[key] = None
                continue
            a, b = p["shape"]["bbox"], other["shape"]["bbox"]
            dx = max(0, max(a[0], b[0]) - min(a[2], b[2]))
            dy = max(0, max(a[1], b[1]) - min(a[3], b[3]))
            gap = pitch - (min(p["shape"]["size_nm"]) + min(other["shape"]["size_nm"])) / 2
            tight[key] = max(math.hypot(dx, dy), gap) < space - 0.001
    return pads, tight, counts, pours


def from_timeout(folder, name, bench_row=None, stripped_pour_nets=(), reader=None):
    """Classify a board whose run was stopped by a harness timeout without a router report."""
    folder = Path(folder)
    stripped_pours = {rt.plain_net_name(n) for n in stripped_pour_nets}
    routed = folder / (name + ".routed.kicad_pcb")
    drc_path = folder / (name + ".routed.drc.json")
    if routed.is_file() and drc_path.is_file():
        drc = json.loads(drc_path.read_text(encoding="utf-8"))
        dsn_path = folder / (name + ".dsn")
        dsn_text = dsn_path.read_text(encoding="utf-8") if dsn_path.is_file() else ""
        pads, tight, counts, _ = _board_evidence(routed, {}, dsn_text, reader=reader)
        return reconcile({}, drc["unconnected_items"], pads, tight,
                         counts["unconnected_all"], counts["unconnected"], (), counts["excluded_by_net"],
                         stripped_pour_nets=stripped_pours, timed_out=True)
    # Hard timeout before writing a usable session: read total open connections if available.
    on_board_open = all_open = None
    excluded = 0
    score = (bench_row or {}).get("score")
    if isinstance(score, dict) and "unconnected" in score:
        on_board_open = score["unconnected"]
        excluded = score.get("off_board") or 0
        all_open = on_board_open + excluded
    else:
        stripped = folder / (name + ".kicad_pcb")
        if stripped.is_file():
            try:
                cc = rt.connection_counts(str(stripped), reader=reader)
                on_board_open = cc["unconnected"]
                all_open = cc["unconnected_all"]
                excluded = all_open - on_board_open
            except (ImportError, OSError, RuntimeError, ValueError, AttributeError):
                pass
        if on_board_open is None:
            base = (bench_row or {}).get("unrouted_baseline") or {}
            if isinstance(base.get("unconnected"), int):
                on_board_open = all_open = base["unconnected"]
    open_n = on_board_open or 0
    rows = [dict(cause="limit", how="shown", match="harness timeout (no session)",
                 stripped_pour_net=False, group="cap_timeout") for _ in range(open_n)]
    counts = {"limit": open_n} if open_n else {}
    groups = {g: 0 for g in GROUP_ORDER}
    groups["cap_timeout"] = open_n
    out = dict(connections=rows, explanations=[], unmatched_explanations=[],
               router_only_explanations=[], excluded_explanations=[],
               net_count_differences={}, changed_ratsnest={}, additional_on_board_connections=[],
               counts=counts, counts_by_stripped_pour={"stripped_pour": {}, "other": dict(counts)},
               groups=groups, stripped_pour_nets=sorted(stripped_pours),
               stopped_early=False, timed_out=True, missing_session=True,
               congestion_by_blockers={}, drc_listed=0,
               kicad_all_open=all_open, kicad_on_board_open=on_board_open,
               excluded_connections=excluded, router_open=None)
    if on_board_open is None:
        out["open_count_unknown"] = True
    return out


def from_artifacts(folder, name, refill=False, source_board=None, stripped_pour_nets=None, bench_row=None,
                   reader=None):
    folder = Path(folder)
    def artifact(suffix):
        return folder / (name + suffix)
    if stripped_pour_nets is not None:
        orig_pour_nets = {rt.plain_net_name(n) for n in stripped_pour_nets}
    elif source_board is not None:
        orig_pour_nets = source_pour_nets(source_board)
    elif bench_row is not None:
        orig_pour_nets = _bench_row_pour_nets(bench_row)
    else:
        orig_pour_nets = set()
    timed_out = _is_timeout_row(bench_row)
    report_path = artifact(".route.json")
    drc_path = artifact(".routed.drc.json")
    routed = artifact(".routed.kicad_pcb")
    if timed_out and (not routed.is_file() or not drc_path.is_file() or not report_path.is_file()):
        return from_timeout(folder, name, bench_row=bench_row, stripped_pour_nets=orig_pour_nets, reader=reader)
    try:
        report = json.loads(report_path.read_text(encoding="utf-8"))
    except ValueError:
        if timed_out:
            return from_timeout(folder, name, bench_row=bench_row, stripped_pour_nets=orig_pour_nets, reader=reader)
        raise
    drc = json.loads(drc_path.read_text(encoding="utf-8"))
    if not routed.is_file():
        raise FileNotFoundError(routed)
    dsn_text = artifact(".dsn").read_text(encoding="utf-8")
    pads, tight, counts, pour_nets = _board_evidence(routed, report, dsn_text, refill, reader=reader)
    effective_stripped = orig_pour_nets - pour_nets
    return reconcile(report, drc["unconnected_items"], pads, tight,
                     counts["unconnected_all"], counts["unconnected"], pour_nets, counts["excluded_by_net"],
                     stripped_pour_nets=effective_stripped, timed_out=timed_out)


def summary(detail):
    fields = dict(gap_counts=detail["counts"], gap_excluded=detail["excluded_connections"],
                  gap_congestion=detail["congestion_by_blockers"])
    if detail.get("additional_on_board_connections"):
        fields["gap_after_exclusion"] = len(detail["additional_on_board_connections"])
    if detail.get("groups"):
        fields["gap_groups"] = detail["groups"]
    if detail.get("stripped_pour_nets"):
        fields["gap_stripped_pours"] = detail["stripped_pour_nets"]
    if detail.get("timed_out"):
        fields["gap_timed_out"] = True
    if detail.get("stopped_early"):
        fields["gap_stopped_early"] = True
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


def suite_summary(results, bench_rows=None):
    """Condense per-board gap details (and optional bench.py rows) into a suite summary dict."""
    by_board = {r["board"]: r for r in (bench_rows or []) if isinstance(r, dict) and "board" in r}
    boards_out = []
    tot_counts = Counter()
    tot_groups = Counter({g: 0 for g in GROUP_ORDER})
    tot_pour_sub = Counter()
    tot_other_sub = Counter()
    tot_routed = tot_conns = tot_open = tot_off = tot_excl = tot_viol = 0
    complete_boards = timed_out_boards = stopped_early_boards = error_boards = 0
    have_scores = False
    for name in sorted(results):
        detail = results[name]
        brow = by_board.get(name) or {}
        if "error" in detail:
            error_boards += 1
            boards_out.append({"board": name, "error": detail["error"]})
            continue
        sc = brow.get("score") or {}
        routed = sc.get("routed")
        conns = sc.get("connections")
        if routed is not None and conns is not None:
            have_scores = True
            tot_routed += routed
            tot_conns += conns
        open_n = detail.get("kicad_on_board_open")
        if open_n is None and "unconnected" in sc:
            open_n = sc["unconnected"]
        if open_n is not None:
            tot_open += open_n
            if open_n == 0 and not detail.get("timed_out"):
                complete_boards += 1
        off_edges = detail["counts"].get("off-board", 0)
        excl = detail.get("excluded_connections") or 0
        tot_off += off_edges
        tot_excl += excl
        if brow:
            drc_ev = rt.evaluate_saved_drc(brow, allow_legacy=True)
            viol = None if drc_ev.unknown else drc_ev.count
        else:
            viol = None
        if viol is None and brow:
            tot_viol = None
        elif viol is not None and tot_viol is not None:
            tot_viol += viol
        if detail.get("timed_out"):
            timed_out_boards += 1
        if detail.get("stopped_early"):
            stopped_early_boards += 1
        tot_counts.update(detail["counts"])
        groups = detail.get("groups") or {g: 0 for g in GROUP_ORDER}
        for g in GROUP_ORDER:
            tot_groups[g] += groups.get(g, 0)
        cbsp = detail.get("counts_by_stripped_pour") or {}
        tot_pour_sub.update(cbsp.get("stripped_pour") or {})
        tot_other_sub.update(cbsp.get("other") or {})
        entry = {
            "board": name,
            "open": open_n,
            "off_board_edges": off_edges,
            "excluded": excl,
            "stripped_pour_nets": detail.get("stripped_pour_nets", []),
            "timed_out": bool(detail.get("timed_out")),
            "stopped_early": bool(detail.get("stopped_early")),
            "counts": detail["counts"],
            "counts_by_stripped_pour": cbsp,
            "groups": groups,
            "congestion_by_blockers": detail.get("congestion_by_blockers", {}),
        }
        if detail.get("missing_session"):
            entry["missing_session"] = True
        if detail.get("open_count_unknown"):
            entry["open_count_unknown"] = True
        if routed is not None and conns is not None:
            entry["routed"] = routed
            entry["connections"] = conns
        if viol is not None:
            entry["new_violations"] = viol
        boards_out.append(entry)
    totals = {
        "boards": len(results),
        "complete_boards": complete_boards,
        "open": tot_open,
        "off_board_edges": tot_off,
        "excluded": tot_excl,
        "timed_out_boards": timed_out_boards,
        "stopped_early_boards": stopped_early_boards,
        "error_boards": error_boards,
        "counts": dict(tot_counts),
        "counts_by_stripped_pour": {"stripped_pour": dict(tot_pour_sub), "other": dict(tot_other_sub)},
        "groups": {g: tot_groups[g] for g in GROUP_ORDER},
    }
    if have_scores:
        totals["routed"] = tot_routed
        totals["connections"] = tot_conns
        totals["new_violations"] = tot_viol
    return {"boards": boards_out, "totals": totals}


def grouped_table(summary_data):
    """Render a suite_summary() dict as a KRT-style Markdown table separating stripped pours,
    pad access, congestion, cap/timeout and other/indeterminate."""
    boards = summary_data["boards"]
    totals = summary_data["totals"]
    show_routed = "routed" in totals
    header = ["board"] + (["routed"] if show_routed else []) + [
        "open", "stripped pour", "pad access (no-term / boxed / fine)",
        "congestion (cong / no-blk / rev)", "cap / limit", "other (reader / indet)", "off-board / excl",
    ]
    lines = ["| " + " | ".join(header) + " |", "|" + "---|" * len(header)]

    def fmt_row(label, routed_cell, open_val, groups, counts, off_edges, excl, error=None):
        if error is not None:
            cols = [label] + ([""] if show_routed else []) + ["error", "", "", "", "", "", ""]
            return "| " + " | ".join(cols) + " |"
        non_pour = counts
        pad_cell = f"{groups['pad_access']} ({non_pour.get('no-terminal', 0)}/{non_pour.get('boxed-in', 0)}/{non_pour.get('fine-pitch', 0)})"
        cong_cell = f"{groups['congestion']} ({non_pour.get('congestion', 0)}/{non_pour.get('no-blocker', 0)}/{non_pour.get('reverse-only', 0)})"
        reader_n = non_pour.get("reader", 0)
        indet_n = groups["other"] - reader_n
        other_cell = f"{groups['other']} ({reader_n}/{indet_n})"
        cols = [label] + ([routed_cell] if show_routed else []) + [
            "?" if open_val is None else str(open_val),
            str(groups["stripped_pour"]),
            pad_cell,
            cong_cell,
            str(groups["cap_timeout"]),
            other_cell,
            f"{off_edges}/{excl}",
        ]
        return "| " + " | ".join(str(c).replace("|", "\\|") for c in cols) + " |"

    for b in boards:
        if "error" in b:
            lines.append(fmt_row(b["board"], "", None, {}, {}, 0, 0, error=b["error"]))
            continue
        rc = f"{b['routed']}/{b['connections']}" if "routed" in b else ""
        non_pour = (b.get("counts_by_stripped_pour") or {}).get("other", b["counts"])
        lines.append(fmt_row(b["board"], rc, b["open"], b["groups"], non_pour,
                             b["off_board_edges"], b["excluded"]))
    tot_rc = f"**{totals['routed']}/{totals['connections']}**" if show_routed else ""
    tot_non_pour = (totals.get("counts_by_stripped_pour") or {}).get("other", totals["counts"])
    lines.append(fmt_row("**total**", tot_rc, totals["open"], totals["groups"], tot_non_pour,
                         totals["off_board_edges"], totals["excluded"]))
    return "\n".join(lines)


def _summarize_bare_explanations(explanations):
    """Aggregate bare-board proofs and obstacle classes from a list of explanation dicts."""
    proofs = 0
    with_obstacles = 0
    missing_obstacles = 0
    by_class = {cls: 0 for cls in BARE_BOARD_OBSTACLE_CLASSES}
    objects_by_class = {cls: 0 for cls in BARE_BOARD_OBSTACLE_CLASSES}
    combinations = Counter()
    for e in explanations:
        scoped = e.get("scoped_core") if isinstance(e.get("scoped_core"), dict) else {}
        proven = bool(e.get("bare_board_proven") or scoped.get("bare_board_proven"))
        if not proven:
            continue
        proofs += 1
        obs = e.get("bare_board_obstacles")
        if obs is None:
            obs = scoped.get("bare_board_obstacles") or []
        if not obs:
            missing_obstacles += 1
            continue
        with_obstacles += 1
        classes_in_proof = set()
        for item in obs:
            cls = item.get("class") or item.get("obstacle_class") or ""
            if cls in objects_by_class:
                objects_by_class[cls] += 1
                classes_in_proof.add(cls)
        for cls in classes_in_proof:
            by_class[cls] += 1
        if classes_in_proof:
            combinations["+".join(sorted(classes_in_proof))] += 1
    return {
        "proofs": proofs,
        "with_obstacles": with_obstacles,
        "missing_obstacles": missing_obstacles,
        "by_class": by_class,
        "objects_by_class": objects_by_class,
        "combinations": dict(sorted(combinations.items())),
    }


def bare_board_proofs_from_report(board_name, report):
    """Extract normalized bare-board proof entries from one HyperRoute .route.json dict."""
    entries = []
    for detail in (report.get("unrouted_details") or []):
        net = rt.plain_net_name(detail.get("net") or "")
        for e in (detail.get("explain") or []):
            scoped = e.get("scoped_core") if isinstance(e.get("scoped_core"), dict) else {}
            if not scoped.get("bare_board_proven"):
                continue
            obs = list(scoped.get("bare_board_obstacles") or [])
            classes = sorted({
                item.get("class") or item.get("obstacle_class") or ""
                for item in obs
                if (item.get("class") or item.get("obstacle_class") or "") in BARE_BOARD_OBSTACLE_CLASSES
            })
            entries.append({
                "board": board_name,
                "net": net,
                "pad": e.get("pad") or "",
                "x_mm": e.get("x_mm"),
                "y_mm": e.get("y_mm"),
                "obstacles": obs,
                "classes": classes,
            })
    return entries


def bare_board_summary(results):
    """Condense bare-board obstacle counts across a {board_name: detail_or_report} mapping."""
    boards_out = []
    tot_proofs = tot_with = tot_missing = 0
    tot_by_class = {cls: 0 for cls in BARE_BOARD_OBSTACLE_CLASSES}
    tot_objects = {cls: 0 for cls in BARE_BOARD_OBSTACLE_CLASSES}
    tot_combos = Counter()
    for name in sorted(results):
        item = results[name]
        if "error" in item:
            continue
        if "bare_board_proofs" in item:
            bb = item["bare_board_proofs"]
        elif "unrouted_details" in item:
            exps = [
                e for d in (item.get("unrouted_details") or []) for e in (d.get("explain") or [])
            ]
            bb = _summarize_bare_explanations(exps)
        else:
            bb = _summarize_bare_explanations(item.get("explanations") or [])
        tot_proofs += bb["proofs"]
        tot_with += bb["with_obstacles"]
        tot_missing += bb["missing_obstacles"]
        for cls in BARE_BOARD_OBSTACLE_CLASSES:
            tot_by_class[cls] += bb["by_class"].get(cls, 0)
            tot_objects[cls] += bb["objects_by_class"].get(cls, 0)
        tot_combos.update(bb.get("combinations") or {})
        boards_out.append({"board": name, **bb})
    return {
        "boards": boards_out,
        "totals": {
            "proofs": tot_proofs,
            "with_obstacles": tot_with,
            "missing_obstacles": tot_missing,
            "by_class": tot_by_class,
            "objects_by_class": tot_objects,
            "combinations": dict(sorted(tot_combos.items())),
        },
    }


def bare_board_table(summary_data, nonzero_only=False):
    """Render a bare_board_summary() dict as a Markdown table by board and obstacle class."""
    header = ["board", "proofs", "same_part_pad", "other_part_pad", "keepout", "hole",
              "board_edge", "via_rule", "layer_limit"]
    lines = ["| " + " | ".join(header) + " |", "|---|" + "---:|" * (len(header) - 1)]
    for row in summary_data["boards"]:
        if nonzero_only and row["proofs"] == 0:
            continue
        bc = row["by_class"]
        cols = [row["board"], str(row["proofs"])] + [str(bc.get(c, 0)) for c in BARE_BOARD_OBSTACLE_CLASSES]
        lines.append("| " + " | ".join(cols) + " |")
    tot = summary_data["totals"]
    tbc = tot["by_class"]
    tcols = ["**total**", f"**{tot['proofs']}**"] + [f"**{tbc.get(c, 0)}**" for c in BARE_BOARD_OBSTACLE_CLASSES]
    lines.append("| " + " | ".join(tcols) + " |")
    return "\n".join(lines)


_END_PAD_RE = re.compile(r"\b(?:PTH )?pad (\S+) \[[^\]]*\] of (\S+)", re.IGNORECASE)


def _ledger_end_pads(ends_text):
    """Extract canonical REF-PIN keys from an item 227 ledger.csv `ends` string."""
    return {f"{m.group(2)}-{m.group(1)}" for m in _END_PAD_RE.finditer(ends_text or "")}


def compare_bare_board_with_item227(bare_entries, ledger_rows):
    """Compare item 229 bare-board obstacle classes against item 227 designer-copper classes.

    Matches each bare-board proof on (board, normalized net, pad) against rows of
    bench/sweeps/2026-12-22_item227-designer-copper/ledger.csv.
    """
    by_board_net = defaultdict(list)
    for row in ledger_rows:
        key = (row.get("board") or "", rt.plain_net_name(row.get("net") or ""))
        by_board_net[key].append((row, _ledger_end_pads(row.get("ends") or "")))

    matched_rows = []
    unmatched = []
    by_obstacle_class = {
        cls: {
            "proofs": 0,
            "matched": 0,
            "designer_path": 0,
            "no_designer_path": 0,
            "designer_classes": Counter(),
            "no_path_results": Counter(),
        }
        for cls in BARE_BOARD_OBSTACLE_CLASSES
    }
    used_edges = set()

    for entry in bare_entries:
        board = entry.get("board") or ""
        net = rt.plain_net_name(entry.get("net") or "")
        pad = entry.get("pad") or ""
        base_pad = pad.split("@", 1)[0]
        obs_classes = entry.get("classes") or sorted({
            item.get("class") or item.get("obstacle_class") or ""
            for item in (entry.get("obstacles") or [])
            if (item.get("class") or item.get("obstacle_class") or "") in BARE_BOARD_OBSTACLE_CLASSES
        })
        for cls in obs_classes:
            by_obstacle_class[cls]["proofs"] += 1

        cands = by_board_net.get((board, net), ())
        hit = None
        for row, epads in cands:
            ekey = (board, row.get("edge"))
            if (pad in epads or base_pad in epads) and ekey not in used_edges:
                hit = row
                used_edges.add(ekey)
                break
        if hit is None:
            for row, epads in cands:
                if pad in epads or base_pad in epads:
                    hit = row
                    break
        if hit is None:
            unmatched.append({"board": board, "net": net, "pad": pad, "classes": obs_classes})
            continue

        result = hit.get("result") or ""
        dclasses = [c for c in (hit.get("classes") or "").split("|") if c]
        matched_rows.append({
            "board": board,
            "edge": hit.get("edge"),
            "net": net,
            "pad": pad,
            "obstacle_classes": obs_classes,
            "obstacle_ids": [item.get("id") or "" for item in (entry.get("obstacles") or [])],
            "item227_cause": hit.get("cause") or "",
            "item227_result": result,
            "item227_classes": dclasses,
        })
        for cls in obs_classes:
            bucket = by_obstacle_class[cls]
            bucket["matched"] += 1
            if result == "path":
                bucket["designer_path"] += 1
                for dc in dclasses:
                    bucket["designer_classes"][dc] += 1
            else:
                bucket["no_designer_path"] += 1
                bucket["no_path_results"][result or "unknown"] += 1

    serialized_by_class = {}
    for cls, bucket in by_obstacle_class.items():
        serialized_by_class[cls] = {
            "proofs": bucket["proofs"],
            "matched": bucket["matched"],
            "designer_path": bucket["designer_path"],
            "no_designer_path": bucket["no_designer_path"],
            "designer_classes": dict(sorted(bucket["designer_classes"].items())),
            "no_path_results": dict(sorted(bucket["no_path_results"].items())),
        }
    return {
        "total_proofs": len(bare_entries),
        "matched_proofs": len(matched_rows),
        "unmatched_proofs": len(unmatched),
        "with_designer_path": sum(1 for r in matched_rows if r["item227_result"] == "path"),
        "without_designer_path": sum(1 for r in matched_rows if r["item227_result"] != "path"),
        "by_obstacle_class": serialized_by_class,
        "matched": matched_rows,
        "unmatched": unmatched,
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--json", type=Path)
    parser.add_argument("--refill", action="store_true")
    parser.add_argument("--boards", type=Path,
                        help="corpus folder with original unstripped .kicad_pcb files (for stripped-pour detection)")
    parser.add_argument("--source-board", type=Path, action="append", default=[],
                        help="original unstripped .kicad_pcb file, matched by stem (repeatable)")
    parser.add_argument("--bench-json", type=Path,
                        help="bench.py --json output (adds routed/total scores, timeout handling and manifest pours)")
    parser.add_argument("--summary-json", type=Path,
                        help="write condensed per-board and suite totals JSON to this file")
    parser.add_argument("--grouped", action="store_true",
                        help="print the grouped KRT table separating stripped pours, pad access, congestion and caps")
    args = parser.parse_args(argv)
    source_boards = find_source_boards(args.boards) if args.boards else {}
    for path in args.source_board:
        source_boards[path.stem] = path
    bench_rows = []
    bench_by_board = {}
    if args.bench_json:
        loaded = json.loads(args.bench_json.read_text(encoding="utf-8"))
        bench_rows = loaded if isinstance(loaded, list) else []
        for r in bench_rows:
            if isinstance(r, dict) and "board" in r:
                bench_by_board.setdefault(r["board"], r)
    use_extra = bool(source_boards or bench_by_board)
    results = {}
    boards = {p.stem for p in args.folder.glob("*.dsn")}
    boards.update(p.name.removesuffix(".route.json") for p in args.folder.glob("*.route.json"))
    boards.update(bench_by_board)
    for name in sorted(boards):
        try:
            if use_extra:
                results[name] = from_artifacts(args.folder, name, args.refill,
                                               source_board=source_boards.get(name),
                                               bench_row=bench_by_board.get(name))
            else:
                results[name] = from_artifacts(args.folder, name, args.refill)
        except (OSError, ValueError, KeyError) as exc:
            # A failed or interrupted board may have a route report but no imported board or DRC.
            results[name] = {"error": str(exc)}
            print(f"{name}: {exc}", file=sys.stderr)
    if not results:
        parser.error("no benchmark DSNs or route reports found in " + str(args.folder))
    if args.json:
        args.json.write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    summary_data = suite_summary(results, bench_rows) if (args.summary_json or args.grouped) else None
    if args.summary_json:
        args.summary_json.write_text(json.dumps(summary_data, indent=2) + "\n", encoding="utf-8")
    if args.grouped:
        print(grouped_table(summary_data))
    else:
        print(table([dict(board=n, gap_error=r["error"]) if "error" in r else dict(board=n, **summary(r))
                     for n, r in results.items()]))
    return int(any("error" in r for r in results.values()))


if __name__ == "__main__":
    raise SystemExit(main())
