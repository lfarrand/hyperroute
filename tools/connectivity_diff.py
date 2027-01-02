#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Explain changed connectivity at the affected pads between two arms (Plan item 52 / Step E3).

Compares two routed arms (baseline vs candidate) at the native physical pad-group level using
`tools/connectivity_score.py`'s fixed physical pad identities and `diff_pad_groups`:

- Reports every newly joined (gain) and newly split (loss) native pad group by board, net,
  copper layer(s), and KiCad `(x_mm, y_mm)` location — recovering both gains and losses even
  when corpus or board totals are equal.
- Attaches native witness handles (board/session/report/DRC paths, physical pad IDs, KiCad pad
  UUIDs, DRC unconnected/violation entries) so Steps P2, P3, and C5 can jump straight to the
  witnesses.
- Links each changed pad group to the earliest observed differing pass, selected path summary,
  and blocker when route reports / per-pass traces support it, classifying evidence strictly
  into `proved_blocker`, `ambiguous`, or `unobserved` without guessing or fabricating causes.
- Extracts per-layer copper/congestion and via transition counts (by layer pair) from Specctra
  sessions, KiCad copper snapshots, and route reports.
- Keeps `design_intent` and `accepted_floors` strictly separate from `measured` output.

Usage:
  python3 tools/connectivity_diff.py BASELINE.json CANDIDATE.json [options]
"""
import argparse
from collections import Counter, defaultdict
import json
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import connectivity_score as cs  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402
import session_copper as sc  # noqa: E402

SCHEMA_VERSION = 1
COORD_FRAME = "kicad_mm_y_down"
EVIDENCE_STATUSES = ("proved_blocker", "ambiguous", "unobserved")
HISTORICAL_DISPOSITIONS = ("recovered", "still_open", "unmatchable")

_NEG_PHASE_RE = re.compile(r"^negotiate\s+(\d+)$")
_DRC_ITEM_NET = re.compile(r"\[(.*)\]")
_VIA_TOUCH_TOL_NM = 1_000  # 1 um tolerance for matching a wire endpoint/segment to a via centre
_EXPLAIN_POS_TOL_MM = 0.05

_NET_COLUMNS_DEFAULT = [
    "order", "net", "batch", "x0", "y0", "x1", "y1",
    "expansions", "solo_expansions", "solo", "inside", "complete",
    "read", "route_old", "route_new",
]
_CONFLICT_COLUMNS_DEFAULT = ["net", "name", "vertices", "x0", "y0", "x1", "y1", "cells_hash"]

_PHASE_STAGE_ORDER = {
    "setup": 0,
    "escape planning": 1,
    "escape lanes": 1,
    "static build": 2,
    "global route": 3,
    "negotiate": 10,
    "endgame": 20,
    "second chance": 30,
    "repair": 40,
    "cleanup": 50,
    "cleanup second chance": 60,
    "via pair removal": 70,
    "layer-change reroute": 80,
    "post-via recovery": 85,
    "export": 90,
    "smoothing": 95,
    "finish escapes": 98,
    "verify": 100,
}


def _norm_net(name):
    return rt.plain_net_name(name) if name else ""


def _clean_zero(val):
    return 0.0 if val == 0 else val


def _nm_to_mm(nm):
    if nm is None:
        return None
    return _clean_zero(round(int(nm) / 1e6, 3))


def _dsn_mm_to_kicad_mm(x_mm, y_mm):
    """Convert DSN/report mm (Y up) to KiCad board mm (Y down)."""
    if x_mm is None or y_mm is None:
        return None
    return [_clean_zero(round(float(x_mm), 3)), _clean_zero(round(-float(y_mm), 3))]


def _phase_order_key(phase_name, pass_number=None):
    """Deterministic ordering key `(stage_rank, pass_num, phase_name)` for routing phases."""
    text = str(phase_name or "").strip()
    m = _NEG_PHASE_RE.match(text)
    if m:
        pnum = int(m.group(1))
        return (_PHASE_STAGE_ORDER["negotiate"], pnum, text)
    if pass_number is not None and text.lower().startswith("negotiate"):
        return (_PHASE_STAGE_ORDER["negotiate"], int(pass_number), text)
    rank = _PHASE_STAGE_ORDER.get(text.lower(), 55)
    pnum = int(pass_number) if pass_number is not None else 0
    return (rank, pnum, text)


def _boxes_overlap(a, b):
    """True when two `[x0, y0, x1, y1]` boxes are non-empty and touch or overlap."""
    if not a or not b or len(a) != 4 or len(b) != 4:
        return False
    if a[2] < a[0] or a[3] < a[1] or b[2] < b[0] or b[3] < b[1]:
        return False
    return not (a[2] < b[0] or a[0] > b[2] or a[3] < b[1] or a[1] > b[3])


def _point_to_segment_dist_sq(px, py, ax, ay, bx, by):
    dx = bx - ax
    dy = by - ay
    seg_len_sq = dx * dx + dy * dy
    if seg_len_sq == 0:
        rx, ry = px - ax, py - ay
        return rx * rx + ry * ry
    t = ((px - ax) * dx + (py - ay) * dy) / seg_len_sq
    if t < 0.0:
        t = 0.0
    elif t > 1.0:
        t = 1.0
    cx = ax + t * dx
    cy = ay + t * dy
    rx, ry = px - cx, py - cy
    return rx * rx + ry * ry


# ---------------------------------------------------------------------------
# Copper extraction, per-layer congestion, and via transitions
# ---------------------------------------------------------------------------

def copper_items_from_ses(ses_text):
    """Parse a Specctra `.ses` text into canonical KiCad-nm copper items (no KiCad required)."""
    unit, value = sc.resolution(ses_text)
    nm_per_unit = sc.UNIT_NM[unit] / value

    def to_nm(v):
        return round(v * nm_per_unit)

    net_items, padstacks = sc.session_items(ses_text)
    items = []
    for net in sorted(net_items):
        norm_net = _norm_net(net)
        for item in net_items[net]:
            if item[0] == "shape":
                continue
            for converted in sc._board_items(norm_net, item, to_nm, padstacks):
                items.append(converted)
    return items


def _via_span_label(layers):
    clean = sorted({str(l) for l in (layers or ()) if l})
    if not clean:
        return "unknown"
    if len(clean) == 1:
        return clean[0]
    return f"{clean[0]}..{clean[-1]}"


def summarize_copper_layers_and_vias(copper_items, *, focus_nets=None, board_area_mm2=None):
    """Compute per-layer copper/congestion metrics and via transitions by layer pair.

    Accepts canonical KiCad-nm copper item dicts (from `copper_items_from_ses` or
    `connectivity_score.extract_kicad_board_snapshot()["copper_items"]`). Every via is counted
    exactly once in `via_transitions["by_layer_pair"]`, so counts always sum to `total_vias`.
    """
    focus = {_norm_net(n) for n in focus_nets} if focus_nets is not None else None
    area_denom = float(board_area_mm2) if (board_area_mm2 is not None and float(board_area_mm2) > 0) else None

    tracks_by_net = defaultdict(list)
    vias = []

    layer_tracks = Counter()
    layer_length_mm = defaultdict(float)
    layer_area_mm2 = defaultdict(float)
    layer_nets = defaultdict(set)

    focus_layer_tracks = Counter()
    focus_layer_length_mm = defaultdict(float)
    focus_layer_area_mm2 = defaultdict(float)
    focus_layer_nets = defaultdict(set)

    per_net_layers = defaultdict(set)
    per_net_tracks = Counter()
    per_net_length_mm = defaultdict(float)
    per_net_vias = Counter()
    per_net_via_pairs = defaultdict(Counter)
    per_net_bbox = {}

    def _update_bbox(net_name, x_nm, y_nm):
        if net_name not in per_net_bbox:
            per_net_bbox[net_name] = [x_nm, y_nm, x_nm, y_nm]
        else:
            b = per_net_bbox[net_name]
            if x_nm < b[0]:
                b[0] = x_nm
            if y_nm < b[1]:
                b[1] = y_nm
            if x_nm > b[2]:
                b[2] = x_nm
            if y_nm > b[3]:
                b[3] = y_nm

    for item in (copper_items or ()):
        kind = item.get("kind")
        net = _norm_net(item.get("net") or "")
        if kind == "track":
            layer = str(item.get("layer") or "unknown")
            sx, sy = int(item["start"][0]), int(item["start"][1])
            ex, ey = int(item["end"][0]), int(item["end"][1])
            width_nm = int(item.get("width", 0))
            length_mm = math.hypot(ex - sx, ey - sy) / 1e6
            width_mm = width_nm / 1e6
            seg_area = length_mm * width_mm

            layer_tracks[layer] += 1
            layer_length_mm[layer] += length_mm
            layer_area_mm2[layer] += seg_area
            if net:
                layer_nets[layer].add(net)
                per_net_layers[net].add(layer)
                per_net_tracks[net] += 1
                per_net_length_mm[net] += length_mm
                _update_bbox(net, sx, sy)
                _update_bbox(net, ex, ey)
                if focus is not None and net in focus:
                    focus_layer_tracks[layer] += 1
                    focus_layer_length_mm[layer] += length_mm
                    focus_layer_area_mm2[layer] += seg_area
                    focus_layer_nets[layer].add(net)

            tracks_by_net[net].append((
                layer,
                sx, sy, ex, ey,
                min(sx, ex) - _VIA_TOUCH_TOL_NM,
                min(sy, ey) - _VIA_TOUCH_TOL_NM,
                max(sx, ex) + _VIA_TOUCH_TOL_NM,
                max(sy, ey) + _VIA_TOUCH_TOL_NM,
            ))
        elif kind == "via":
            vx, vy = int(item["pos"][0]), int(item["pos"][1])
            vlayers = sorted({str(l) for l in (item.get("layers") or ()) if l})
            vias.append((net, vx, vy, vlayers))
            if net:
                per_net_vias[net] += 1
                _update_bbox(net, vx, vy)

    tol_sq = _VIA_TOUCH_TOL_NM * _VIA_TOUCH_TOL_NM
    via_pairs = Counter()
    focus_via_pairs = Counter()
    focus_via_total = 0

    for net, vx, vy, vlayers in vias:
        connected = set()
        for layer, sx, sy, ex, ey, bx0, by0, bx1, by1 in tracks_by_net.get(net, ()):
            if vx < bx0 or vx > bx1 or vy < by0 or vy > by1:
                continue
            if _point_to_segment_dist_sq(vx, vy, sx, sy, ex, ey) <= tol_sq:
                connected.add(layer)
        sorted_conn = sorted(connected)
        if len(sorted_conn) >= 2:
            key = " <-> ".join(sorted_conn)
        elif len(sorted_conn) == 1:
            key = f"{sorted_conn[0]} <-> pad/plane ({_via_span_label(vlayers)})"
        else:
            key = f"padstack:{_via_span_label(vlayers)}"

        via_pairs[key] += 1
        if net:
            per_net_via_pairs[net][key] += 1
            if focus is not None and net in focus:
                focus_via_pairs[key] += 1
                focus_via_total += 1

    def _build_layer_map(tracks_c, len_m, area_m, nets_m):
        out = {}
        for layer in sorted(set(tracks_c) | set(len_m)):
            area_val = round(area_m[layer], 4)
            out[layer] = {
                "tracks": int(tracks_c[layer]),
                "length_mm": round(len_m[layer], 3),
                "area_mm2": area_val,
                "nets": len(nets_m[layer]),
                "density": round(area_m[layer] / area_denom, 6) if area_denom is not None else None,
            }
        return out

    per_net = {}
    for net in sorted(set(per_net_tracks) | set(per_net_vias)):
        bbox = per_net_bbox.get(net)
        per_net[net] = {
            "layers": sorted(per_net_layers[net]),
            "tracks": int(per_net_tracks[net]),
            "length_mm": round(per_net_length_mm[net], 3),
            "vias": int(per_net_vias[net]),
            "via_transitions": dict(sorted(per_net_via_pairs[net].items())),
            "bbox_mm": (
                {
                    "x_min_mm": _nm_to_mm(bbox[0]),
                    "y_min_mm": _nm_to_mm(bbox[1]),
                    "x_max_mm": _nm_to_mm(bbox[2]),
                    "y_max_mm": _nm_to_mm(bbox[3]),
                }
                if bbox is not None else None
            ),
        }

    return {
        "layers": _build_layer_map(layer_tracks, layer_length_mm, layer_area_mm2, layer_nets),
        "focus_layers": _build_layer_map(
            focus_layer_tracks, focus_layer_length_mm, focus_layer_area_mm2, focus_layer_nets
        ),
        "total_vias": len(vias),
        "via_transitions": dict(sorted(via_pairs.items())),
        "focus_total_vias": focus_via_total,
        "focus_via_transitions": dict(sorted(focus_via_pairs.items())),
        "per_net": per_net,
    }


def _extract_report_congestion(route_report):
    if not isinstance(route_report, dict):
        return None
    phases = route_report.get("phases") or []
    neg_phases = [p for p in phases if str(p.get("phase") or "").startswith("negotiate ")]
    conflicts = [
        int(p["conflict_nets"])
        for p in neg_phases
        if isinstance(p.get("conflict_nets"), int)
        and not isinstance(p.get("conflict_nets"), bool)
        and p["conflict_nets"] >= 0
    ]

    board_area_mm2 = None
    grid_um = route_report.get("grid_um")
    grid_nx = route_report.get("grid_nx")
    grid_ny = route_report.get("grid_ny")
    if grid_um and grid_nx and grid_ny:
        g_mm = float(grid_um) / 1000.0
        board_area_mm2 = round(float(grid_nx) * float(grid_ny) * g_mm * g_mm, 3)

    via_reductions = 0
    for p in phases:
        for va in (p.get("via_attempts") or ()):
            if va.get("outcome") == "accepted":
                via_reductions += int(va.get("old_vias", 0)) - int(va.get("new_vias", 0))

    return {
        "passes": len(neg_phases),
        "peak_conflict_nets": max(conflicts) if conflicts else None,
        "final_conflict_nets": conflicts[-1] if conflicts else None,
        "expansions": route_report.get("expansions"),
        "stopped_early": bool(route_report.get("stopped_early", False)),
        "board_area_mm2": board_area_mm2,
        "via_reductions_accepted": via_reductions,
    }


def _diff_layer_maps(base_map, cand_map, *, has_density=False):
    out = {}
    empty = {
        "tracks": 0,
        "length_mm": 0.0,
        "area_mm2": 0.0,
        "nets": 0,
        "density": 0.0 if has_density else None,
    }
    for layer in sorted(set(base_map) | set(cand_map)):
        b = base_map.get(layer, empty)
        c = cand_map.get(layer, empty)
        b_den, c_den = b.get("density"), c.get("density")
        d_den = round(c_den - b_den, 6) if (b_den is not None and c_den is not None) else None
        out[layer] = {
            "baseline": dict(b),
            "candidate": dict(c),
            "delta": {
                "tracks": int(c["tracks"]) - int(b["tracks"]),
                "length_mm": round(float(c["length_mm"]) - float(b["length_mm"]), 3),
                "area_mm2": round(float(c["area_mm2"]) - float(b["area_mm2"]), 4),
                "nets": int(c["nets"]) - int(b["nets"]),
                "density": d_den,
            },
        }
    return out


def _diff_count_maps(base_counts, cand_counts):
    out = {}
    for key in sorted(set(base_counts) | set(cand_counts)):
        b = int(base_counts.get(key, 0))
        c = int(cand_counts.get(key, 0))
        out[key] = {"baseline": b, "candidate": c, "delta": c - b}
    return out


def _build_layer_and_via_diff(
    base_score,
    cand_score,
    *,
    base_copper_items=None,
    cand_copper_items=None,
    base_source=None,
    cand_source=None,
    base_report=None,
    cand_report=None,
    focus_nets=None,
):
    base_neg = _extract_report_congestion(base_report)
    cand_neg = _extract_report_congestion(cand_report)
    board_area_mm2 = (base_neg or {}).get("board_area_mm2") or (cand_neg or {}).get("board_area_mm2")

    have_base_cu = base_copper_items is not None
    have_cand_cu = cand_copper_items is not None

    if have_base_cu and have_cand_cu:
        b_sum = summarize_copper_layers_and_vias(base_copper_items, focus_nets=focus_nets, board_area_mm2=board_area_mm2)
        c_sum = summarize_copper_layers_and_vias(cand_copper_items, focus_nets=focus_nets, board_area_mm2=board_area_mm2)
        src = base_source if base_source == cand_source else f"{base_source}+{cand_source}"
        has_density = board_area_mm2 is not None and float(board_area_mm2) > 0
        layer_cong = {
            "source": src,
            "board_area_mm2": board_area_mm2,
            "layers": _diff_layer_maps(b_sum["layers"], c_sum["layers"], has_density=has_density),
            "changed_nets_layers": _diff_layer_maps(b_sum["focus_layers"], c_sum["focus_layers"], has_density=has_density),
            "negotiation_congestion": {"baseline": base_neg, "candidate": cand_neg},
        }
        via_trans = {
            "source": src,
            "baseline_total": b_sum["total_vias"],
            "candidate_total": c_sum["total_vias"],
            "delta_total": c_sum["total_vias"] - b_sum["total_vias"],
            "by_layer_pair": _diff_count_maps(b_sum["via_transitions"], c_sum["via_transitions"]),
            "changed_nets_baseline_total": b_sum["focus_total_vias"],
            "changed_nets_candidate_total": c_sum["focus_total_vias"],
            "changed_nets_delta_total": c_sum["focus_total_vias"] - b_sum["focus_total_vias"],
            "changed_nets_by_layer_pair": _diff_count_maps(
                b_sum["focus_via_transitions"], c_sum["focus_via_transitions"]
            ),
        }
        return layer_cong, via_trans, b_sum["per_net"], c_sum["per_net"]

    # Partial or unavailable copper geometry: fall back to score totals & report congestion honestly.
    b_per_net = (
        summarize_copper_layers_and_vias(base_copper_items, focus_nets=focus_nets, board_area_mm2=board_area_mm2)["per_net"]
        if have_base_cu else {}
    )
    c_per_net = (
        summarize_copper_layers_and_vias(cand_copper_items, focus_nets=focus_nets, board_area_mm2=board_area_mm2)["per_net"]
        if have_cand_cu else {}
    )
    b_vias = (base_score.get("native_metrics") or {}).get("vias")
    c_vias = (cand_score.get("native_metrics") or {}).get("vias")
    has_report = (base_neg is not None) or (cand_neg is not None)
    partial_note = None
    if have_base_cu != have_cand_cu:
        partial_note = "only one arm supplied copper geometry; per-layer delta unavailable"

    layer_cong = {
        "source": "route_report_only" if has_report else "unavailable",
        "board_area_mm2": board_area_mm2,
        "layers": {},
        "changed_nets_layers": {},
        "negotiation_congestion": {"baseline": base_neg, "candidate": cand_neg},
    }
    if partial_note:
        layer_cong["note"] = partial_note

    via_trans = {
        "source": "score_totals_only" if (b_vias is not None and c_vias is not None) else "unavailable",
        "baseline_total": b_vias,
        "candidate_total": c_vias,
        "delta_total": (int(c_vias) - int(b_vias)) if (b_vias is not None and c_vias is not None) else None,
        "by_layer_pair": {},
        "changed_nets_baseline_total": None,
        "changed_nets_candidate_total": None,
        "changed_nets_delta_total": None,
        "changed_nets_by_layer_pair": {},
    }
    if partial_note:
        via_trans["note"] = partial_note

    return layer_cong, via_trans, b_per_net, c_per_net


# ---------------------------------------------------------------------------
# Per-pass trace extraction and earliest differing pass detection
# ---------------------------------------------------------------------------

def dsn_net_names(dsn_text):
    """Extract ordered normalized net names from a Specctra DSN `(network ...)` section."""
    network = sc.section(dsn_text, "network")
    if not network:
        return []
    names = []
    for node in sc.tree(network)[0][1:]:
        if isinstance(node, list) and len(node) > 1 and node[0] == "net":
            names.append(_norm_net(node[1]))
    return names


def _normalize_blocker_item(raw, source):
    if isinstance(raw, str):
        return {"net": _norm_net(raw), "cells": None, "reverse_cells": None, "source": source}
    if not isinstance(raw, dict):
        return None
    net = _norm_net(raw.get("net") or "")
    if not net:
        return None
    out = {
        "net": net,
        "cells": raw.get("cells"),
        "reverse_cells": raw.get("reverse_cells"),
        "source": source,
    }
    if raw.get("layer") is not None:
        out["layer"] = str(raw["layer"])
    if raw.get("x_mm") is not None and raw.get("y_mm") is not None:
        out["x_mm"] = _clean_zero(round(float(raw["x_mm"]), 3))
        out["y_mm"] = _clean_zero(round(float(raw["y_mm"]), 3))
    if raw.get("kind"):
        out["kind"] = str(raw["kind"])
    return out


def extract_pass_trace(route_report=None, extra_trace=None, net_names=None):
    """Unify HyperRoute `--profile-nets` / phase records and optional explicit trace JSON."""
    idx_to_net = {}
    if net_names:
        for i, name in enumerate(net_names):
            idx_to_net[i] = _norm_net(name)
    if isinstance(extra_trace, dict) and isinstance(extra_trace.get("net_names"), list):
        for i, name in enumerate(extra_trace["net_names"]):
            idx_to_net.setdefault(i, _norm_net(name))

    phases = (route_report.get("phases") or []) if isinstance(route_report, dict) else []
    # First sweep conflicts across all phases to learn integer net -> net name mappings.
    for p in phases:
        ccols = p.get("conflict_columns") or _CONFLICT_COLUMNS_DEFAULT
        for raw_c in (p.get("conflicts") or ()):
            c = dict(zip(ccols, raw_c)) if isinstance(raw_c, list) else raw_c
            if isinstance(c, dict) and "net" in c and c.get("name"):
                idx_to_net[int(c["net"])] = _norm_net(c["name"])

    events_by_net = defaultdict(list)
    has_trace = False
    unresolved_indices = set()

    for p in phases:
        phase_name = str(p.get("phase") or "")
        m_neg = _NEG_PHASE_RE.match(phase_name)
        pass_num = int(m_neg.group(1)) if m_neg else None
        order_key = _phase_order_key(phase_name, pass_num)
        if any(k in p for k in ("nets", "conflicts", "endgame_attempts", "cleanup_choices", "via_attempts", "budget")):
            has_trace = True

        # Negotiation per-net tasks & conflicts (--profile-nets).
        ncols = p.get("net_columns") or _NET_COLUMNS_DEFAULT
        net_rows = {}
        for raw_n in (p.get("nets") or ()):
            has_trace = True
            row = dict(zip(ncols, raw_n)) if isinstance(raw_n, list) else raw_n
            if not isinstance(row, dict) or "net" not in row:
                continue
            net_val = row["net"]
            if isinstance(net_val, int) and not isinstance(net_val, bool):
                net_name = idx_to_net.get(net_val)
                if not net_name:
                    unresolved_indices.add(net_val)
                    continue
            else:
                net_name = _norm_net(net_val)
            net_rows[net_name] = row

        ccols = p.get("conflict_columns") or _CONFLICT_COLUMNS_DEFAULT
        conflict_rows = {}
        for raw_c in (p.get("conflicts") or ()):
            has_trace = True
            c = dict(zip(ccols, raw_c)) if isinstance(raw_c, list) else raw_c
            if not isinstance(c, dict) or "net" not in c:
                continue
            net_name = _norm_net(c.get("name") or "") or idx_to_net.get(int(c["net"]), "")
            if not net_name:
                unresolved_indices.add(int(c["net"]))
                continue
            cbox = [c.get("x0"), c.get("y0"), c.get("x1"), c.get("y1")]
            if any(v is None for v in cbox):
                cbox = None
            conflict_rows[net_name] = {
                "vertices": c.get("vertices"),
                "box": cbox,
                "cells_hash": str(c.get("cells_hash")) if c.get("cells_hash") is not None else None,
            }

        # Precompute overlapping conflict boxes among conflicting nets in this pass.
        overlap_by_net = {}
        for net_a, ca in conflict_rows.items():
            if not ca.get("box"):
                continue
            peers = [
                net_b for net_b, cb in conflict_rows.items()
                if net_b != net_a and _boxes_overlap(ca["box"], cb.get("box"))
            ]
            overlap_by_net[net_a] = sorted(peers)

        for net_name in sorted(set(net_rows) | set(conflict_rows)):
            nr = net_rows.get(net_name) or {}
            cr = conflict_rows.get(net_name) or {}
            ev = {
                "order_key": order_key,
                "phase": phase_name,
                "pass_number": pass_num,
                "source": "profile_nets",
                "complete": bool(nr["complete"]) if "complete" in nr else None,
                "outcome": "conflict" if net_name in conflict_rows else ("routed" if nr.get("complete") else ("incomplete" if "complete" in nr else None)),
                "expansions": (
                    int(nr.get("expansions", 0)) + int(nr.get("solo_expansions", 0))
                    if "expansions" in nr else None
                ),
                "solo": bool(nr["solo"]) if "solo" in nr else None,
                "route_old": nr.get("route_old"),
                "route_new": nr.get("route_new"),
                "window": [nr["x0"], nr["y0"], nr["x1"], nr["y1"]] if all(k in nr for k in ("x0", "y0", "x1", "y1")) else None,
                "conflict_vertices": cr.get("vertices"),
                "conflict_box": cr.get("box"),
                "cells_hash": cr.get("cells_hash"),
                "overlapping_conflict_nets": overlap_by_net.get(net_name, []),
                "selected_path": None,
                "blockers": [],
                "pad_ids": [],
                "pads": [],
                "ambiguous": False,
            }
            events_by_net[net_name].append(ev)

        # Post-negotiation profiled records (endgame_attempts, cleanup_choices, via_attempts, budget).
        for eg in (p.get("endgame_attempts") or ()):
            has_trace = True
            net_val = eg.get("net")
            is_int = isinstance(net_val, int) and not isinstance(net_val, bool)
            net_name = idx_to_net.get(net_val) if is_int else _norm_net(net_val)
            if not net_name:
                if is_int:
                    unresolved_indices.add(net_val)
                continue
            events_by_net[net_name].append({
                "order_key": order_key,
                "phase": phase_name,
                "pass_number": pass_num,
                "source": "profile_endgame",
                "complete": eg.get("kept") in ("seeded", "whole"),
                "outcome": str(eg.get("kept") or ""),
                "expansions": (
                    ((eg.get("seeded") or {}).get("expansions") or 0)
                    + ((eg.get("whole") or {}).get("expansions") or 0)
                ),
                "solo": None,
                "route_old": None,
                "route_new": None,
                "window": None,
                "conflict_vertices": None,
                "conflict_box": None,
                "cells_hash": None,
                "overlapping_conflict_nets": [],
                "selected_path": None,
                "blockers": [],
                "pad_ids": [],
                "pads": [],
                "ambiguous": False,
            })

        for cc in (p.get("cleanup_choices") or ()):
            has_trace = True
            net_val = cc.get("net")
            is_int = isinstance(net_val, int) and not isinstance(net_val, bool)
            net_name = idx_to_net.get(net_val) if is_int else _norm_net(net_val)
            if not net_name:
                if is_int:
                    unresolved_indices.add(net_val)
                continue
            events_by_net[net_name].append({
                "order_key": order_key,
                "phase": phase_name,
                "pass_number": pass_num,
                "source": "profile_residual",
                "complete": None,
                "outcome": str(cc.get("outcome") or ""),
                "expansions": cc.get("expansions"),
                "solo": None,
                "route_old": cc.get("old_box"),
                "route_new": cc.get("proposed_box"),
                "window": cc.get("search_window"),
                "conflict_vertices": None,
                "conflict_box": None,
                "cells_hash": None,
                "overlapping_conflict_nets": [],
                "selected_path": None,
                "blockers": [],
                "pad_ids": [],
                "pads": [],
                "ambiguous": False,
            })

        for va in (p.get("via_attempts") or ()):
            has_trace = True
            net_name = _norm_net(va.get("net") or "")
            if not net_name:
                continue
            events_by_net[net_name].append({
                "order_key": order_key,
                "phase": f"{phase_name}:{va.get('mode', '')}".rstrip(":"),
                "pass_number": pass_num,
                "source": "via_attempts",
                "complete": None,
                "outcome": str(va.get("outcome") or ""),
                "expansions": va.get("expansions"),
                "solo": None,
                "route_old": None,
                "route_new": None,
                "window": None,
                "conflict_vertices": None,
                "conflict_box": None,
                "cells_hash": None,
                "overlapping_conflict_nets": [],
                "selected_path": None,
                "blockers": [],
                "pad_ids": [],
                "pads": [],
                "ambiguous": False,
            })

        budget = p.get("budget")
        if isinstance(budget, dict):
            for bu in (budget.get("units") or ()):
                has_trace = True
                net_name = _norm_net(bu.get("net") or "")
                if not net_name:
                    continue
                bpass = bu.get("pass")
                events_by_net[net_name].append({
                    "order_key": _phase_order_key(phase_name, bpass),
                    "phase": f"{phase_name} pass {bpass}" if bpass is not None else phase_name,
                    "pass_number": int(bpass) if bpass is not None else None,
                    "source": "profile_budget",
                    "complete": None,
                    "outcome": str(bu.get("state") or ""),
                    "expansions": bu.get("spent"),
                    "solo": None,
                    "route_old": None,
                    "route_new": None,
                    "window": None,
                    "conflict_vertices": None,
                    "conflict_box": None,
                    "cells_hash": None,
                    "overlapping_conflict_nets": [],
                    "selected_path": None,
                    "blockers": [],
                    "pad_ids": [],
                    "pads": [],
                    "ambiguous": False,
                })

    # Optional explicit per-pass trace JSON (`{"passes": [...]}` or `list` of pass records).
    raw_extra = []
    if isinstance(extra_trace, list):
        raw_extra = extra_trace
    elif isinstance(extra_trace, dict):
        raw_extra = list(extra_trace.get("passes") or extra_trace.get("events") or ())

    for entry in raw_extra:
        if not isinstance(entry, dict):
            continue
        has_trace = True
        net_raw = entry.get("net")
        is_int = isinstance(net_raw, int) and not isinstance(net_raw, bool)
        net_name = idx_to_net.get(net_raw) if is_int else _norm_net(net_raw or "")
        if not net_name:
            continue
        pnum = entry.get("pass")
        phase_name = str(entry.get("phase") or (f"negotiate {pnum}" if pnum is not None else "trace"))
        m_neg = _NEG_PHASE_RE.match(phase_name)
        if pnum is None and m_neg:
            pnum = int(m_neg.group(1))
        blockers = []
        for b in (entry.get("blockers") or ()):
            nb = _normalize_blocker_item(b, "pass_trace")
            if nb is not None:
                blockers.append(nb)
        pad_ids = list(entry.get("pad_ids") or ())
        if entry.get("pad_id"):
            pad_ids.append(str(entry["pad_id"]))
        pads = list(entry.get("pads") or ())
        if entry.get("pad"):
            pads.append(str(entry["pad"]))
        events_by_net[net_name].append({
            "order_key": _phase_order_key(phase_name, pnum),
            "phase": phase_name,
            "pass_number": int(pnum) if pnum is not None else None,
            "source": "explicit_trace",
            "complete": entry.get("complete") if "complete" in entry else entry.get("routed"),
            "outcome": str(entry["outcome"]) if entry.get("outcome") is not None else None,
            "expansions": entry.get("expansions"),
            "solo": entry.get("solo"),
            "route_old": entry.get("route_old"),
            "route_new": entry.get("route_new"),
            "window": entry.get("window"),
            "conflict_vertices": entry.get("conflict_vertices"),
            "conflict_box": entry.get("conflict_box"),
            "cells_hash": str(entry["cells_hash"]) if entry.get("cells_hash") is not None else None,
            "overlapping_conflict_nets": sorted(_norm_net(n) for n in (entry.get("overlapping_conflict_nets") or ()) if n),
            "selected_path": entry.get("selected_path"),
            "blockers": blockers,
            "pad_ids": sorted(set(pad_ids)),
            "pads": sorted(set(pads)),
            "ambiguous": bool(entry.get("ambiguous", False)),
        })

    for net_name in events_by_net:
        events_by_net[net_name].sort(key=lambda e: (e["order_key"], e["source"]))

    return {
        "has_per_pass_trace": has_trace,
        "events_by_net": dict(events_by_net),
        "unresolved_net_indices": sorted(unresolved_indices),
    }


def _filter_events_for_group(events, affected_pad_ids, affected_labels):
    """Prefer pad-scoped events covering affected pads; keep unscoped net-level events."""
    if not events:
        return []
    pad_id_set = set(affected_pad_ids)
    label_set = set(affected_labels)
    matched = []
    for ev in events:
        ev_pids = set(ev.get("pad_ids") or ())
        ev_pads = set(ev.get("pads") or ())
        if not ev_pids and not ev_pads:
            matched.append(ev)
        elif (ev_pids & pad_id_set) or (ev_pads & label_set):
            matched.append(ev)
    return matched


def _compact_pass_state(ev):
    if ev is None:
        return None
    out = {
        "phase": ev["phase"],
        "pass_number": ev["pass_number"],
        "source": ev["source"],
        "complete": ev["complete"],
        "outcome": ev["outcome"],
    }
    for key in (
        "expansions", "solo", "route_new", "conflict_vertices",
        "conflict_box", "cells_hash", "selected_path", "blockers",
        "overlapping_conflict_nets",
    ):
        val = ev.get(key)
        if val is not None and val != [] and val != {}:
            out[key] = val
    return out


_DIFF_COMPARE_FIELDS = (
    "complete", "outcome", "selected_path", "route_new",
    "cells_hash", "conflict_vertices", "conflict_box",
    "blockers", "solo", "expansions",
)


def find_earliest_differing_pass(base_trace, cand_trace, net, affected_pad_ids, affected_labels):
    """Locate the earliest pass/phase where baseline and candidate traces diverge for `net`."""
    missing = []
    if not (base_trace and base_trace.get("has_per_pass_trace")):
        missing.append("baseline_per_pass_trace")
    if not (cand_trace and cand_trace.get("has_per_pass_trace")):
        missing.append("candidate_per_pass_trace")
    if missing:
        return None, None, None, missing

    b_events = _filter_events_for_group(
        (base_trace.get("events_by_net") or {}).get(net, ()), affected_pad_ids, affected_labels
    )
    c_events = _filter_events_for_group(
        (cand_trace.get("events_by_net") or {}).get(net, ()), affected_pad_ids, affected_labels
    )

    if not b_events and not c_events:
        extra_missing = []
        if base_trace.get("unresolved_net_indices") or cand_trace.get("unresolved_net_indices"):
            extra_missing.append("net_index_mapping_incomplete")
        else:
            extra_missing.append("net_absent_from_pass_trace")
        return None, None, None, extra_missing

    # Align events by (order_key, phase). If multiple events exist for the same phase (e.g.
    # profile_nets + explicit_trace), merge fields with explicit_trace taking priority on richer data.
    def _index_by_phase(ev_list):
        indexed = {}
        for ev in ev_list:
            key = (ev["order_key"], ev["phase"])
            if key not in indexed:
                indexed[key] = dict(ev)
            else:
                cur = indexed[key]
                for field in (
                    "complete", "outcome", "expansions", "solo", "route_old",
                    "route_new", "window", "conflict_vertices", "conflict_box",
                    "cells_hash", "selected_path",
                ):
                    if ev.get(field) is not None:
                        cur[field] = ev[field]
                if ev.get("blockers"):
                    cur["blockers"] = list(cur.get("blockers") or []) + list(ev["blockers"])
                if ev.get("overlapping_conflict_nets"):
                    cur["overlapping_conflict_nets"] = sorted(
                        set(cur.get("overlapping_conflict_nets") or ()) | set(ev["overlapping_conflict_nets"])
                    )
                cur["ambiguous"] = bool(cur.get("ambiguous") or ev.get("ambiguous"))
        return indexed

    b_map = _index_by_phase(b_events)
    c_map = _index_by_phase(c_events)
    all_keys = sorted(set(b_map) | set(c_map))

    for key in all_keys:
        b_ev = b_map.get(key)
        c_ev = c_map.get(key)
        if b_ev is None or c_ev is None:
            ref = b_ev or c_ev
            diff_fields = ["present_in_baseline_only"] if c_ev is None else ["present_in_candidate_only"]
            return (
                {
                    "phase": ref["phase"],
                    "pass_number": ref["pass_number"],
                    "diff_fields": diff_fields,
                    "baseline": _compact_pass_state(b_ev),
                    "candidate": _compact_pass_state(c_ev),
                },
                b_ev,
                c_ev,
                [],
            )

        diff_fields = [f for f in _DIFF_COMPARE_FIELDS if b_ev.get(f) != c_ev.get(f)]
        if diff_fields:
            return (
                {
                    "phase": b_ev["phase"],
                    "pass_number": b_ev["pass_number"],
                    "diff_fields": diff_fields,
                    "baseline": _compact_pass_state(b_ev),
                    "candidate": _compact_pass_state(c_ev),
                },
                b_ev,
                c_ev,
                [],
            )

    return None, None, None, ["no_difference_observed_in_pass_trace"]


# ---------------------------------------------------------------------------
# Explain matching, DRC witnesses, and strict evidence classification
# ---------------------------------------------------------------------------

def _extract_explain_for_net(route_report, net):
    if not isinstance(route_report, dict):
        return {
            "report_present": False,
            "explain_present": False,
            "entries": [],
            "pins_not_found": [],
            "reasons": [],
            "stopped_early": False,
        }
    entries = []
    reasons = []
    explain_present = False
    for detail in (route_report.get("unrouted_details") or ()):
        if _norm_net(detail.get("net") or "") != net:
            continue
        reasons.extend(str(r) for r in (detail.get("reasons") or ()))
        if "explain" in detail and detail["explain"] is not None:
            explain_present = True
            for e in detail["explain"]:
                if isinstance(e, dict):
                    entries.append(e)
    pins_not_found = [
        str(p.get("pin") or "")
        for p in (route_report.get("pins_not_found") or ())
        if _norm_net(p.get("net") or "") == net and p.get("pin")
    ]
    return {
        "report_present": True,
        "explain_present": explain_present,
        "entries": entries,
        "pins_not_found": sorted(set(pins_not_found)),
        "reasons": reasons,
        "stopped_early": bool(route_report.get("stopped_early", False)),
    }


def _enrich_explain_entry(entry, matched_pad_ids):
    x_dsn = entry.get("x_mm")
    y_dsn = entry.get("y_mm")
    kicad_xy = _dsn_mm_to_kicad_mm(x_dsn, y_dsn)
    return {
        "pad": entry.get("pad"),
        "matched_pad_ids": list(matched_pad_ids),
        "kind": entry.get("kind"),
        "stage": entry.get("stage"),
        "location_kicad_mm": kicad_xy,
        "location_dsn_mm": (
            [_clean_zero(round(float(x_dsn), 3)), _clean_zero(round(float(y_dsn), 3))]
            if (x_dsn is not None and y_dsn is not None) else None
        ),
        "conflict_cells": entry.get("conflict_cells"),
        "reverse_cells": entry.get("reverse_cells"),
        "path_mm": entry.get("path_mm"),
        "path_vias": entry.get("path_vias"),
        "max_history": entry.get("max_history"),
        "blockers": [
            {
                "net": _norm_net(b.get("net") or ""),
                "cells": b.get("cells"),
                "reverse_cells": b.get("reverse_cells"),
            }
            for b in (entry.get("blockers") or ())
            if isinstance(b, dict)
        ] if isinstance(entry.get("blockers"), list) else None,
    }


def _match_explain_entries_to_group(entries, affected_pads, all_net_pads):
    """Match router `explain` entries to affected physical pads without guessing on duplicate labels."""
    affected_by_id = {p["pad_id"]: p for p in affected_pads}
    affected_by_label = defaultdict(list)
    for p in affected_pads:
        if p.get("label"):
            affected_by_label[p["label"]].append(p)

    all_by_label = defaultdict(list)
    for p in all_net_pads:
        if p.get("label"):
            all_by_label[p["label"]].append(p)

    matched = []
    ambiguous = []

    for entry in entries:
        explicit_pid = entry.get("pad_id")
        if explicit_pid:
            if explicit_pid in affected_by_id:
                matched.append(_enrich_explain_entry(entry, [explicit_pid]))
            continue

        label = str(entry.get("pad") or "")
        if not label or label not in affected_by_label:
            continue

        all_with_label = all_by_label.get(label, affected_by_label[label])
        if len(all_with_label) == 1:
            matched.append(_enrich_explain_entry(entry, [all_with_label[0]["pad_id"]]))
            continue

        # Duplicate physical `(ref, pad_number)` on this net: disambiguate ONLY if `explain`
        # coordinates match a unique physical pad within tight tolerance (0.05 mm).
        kicad_xy = _dsn_mm_to_kicad_mm(entry.get("x_mm"), entry.get("y_mm"))
        if kicad_xy is not None:
            near = [
                p for p in all_with_label
                if p.get("x_mm") is not None and p.get("y_mm") is not None
                and math.hypot(p["x_mm"] - kicad_xy[0], p["y_mm"] - kicad_xy[1]) <= _EXPLAIN_POS_TOL_MM
            ]
            if len(near) == 1:
                if near[0]["pad_id"] in affected_by_id:
                    matched.append(_enrich_explain_entry(entry, [near[0]["pad_id"]]))
                continue

        # Cannot uniquely map this `REF-PIN` to a single physical pad.
        ambiguous.append(_enrich_explain_entry(entry, sorted(p["pad_id"] for p in affected_by_label[label])))

    return matched, ambiguous


def _blocker_rank_key(b):
    cells = b.get("cells")
    rev = b.get("reverse_cells")
    c_val = int(cells) if (isinstance(cells, int) and not isinstance(cells, bool)) else -1
    r_val = int(rev) if (isinstance(rev, int) and not isinstance(rev, bool)) else -1
    total = (max(0, c_val) + max(0, r_val)) if (c_val >= 0 or r_val >= 0) else -1
    return (total, c_val, r_val)


def _select_primary_blocker_status(blockers):
    """Evaluate a list of concrete blocker dicts for uniqueness vs tie/unranked ambiguity."""
    # Deduplicate by (net, source), merging max counts if the same net repeats from one source.
    merged = {}
    for b in blockers:
        net = b.get("net") or ""
        if not net:
            continue
        key = net
        if key not in merged or _blocker_rank_key(b) > _blocker_rank_key(merged[key]):
            merged[key] = dict(b)
    ranked = sorted(merged.values(), key=lambda b: (-_blocker_rank_key(b)[0], -_blocker_rank_key(b)[1], -_blocker_rank_key(b)[2], b["net"]))
    if not ranked:
        return "none", [], []
    if len(ranked) == 1:
        b0 = ranked[0]
        # Concrete single blocker: either positive cells/reverse_cells or explicit trace blocker.
        cells, rev = b0.get("cells"), b0.get("reverse_cells")
        if (cells is None and rev is None) or (int(cells or 0) + int(rev or 0) > 0):
            return "unique", ranked, []
        return "none", [], []

    # Multiple blockers: check whether top two are tied (equal score or both unranked None).
    top_rank = _blocker_rank_key(ranked[0])
    second_rank = _blocker_rank_key(ranked[1])
    if top_rank == second_rank:
        return "tied", [], ranked
    if top_rank[0] <= 0:
        return "tied", [], ranked
    return "unique", ranked, []


def _classify_group_evidence(
    *,
    change_kind,
    net,
    affected_pads,
    all_net_pads,
    base_exec_status,
    cand_exec_status,
    base_report,
    cand_report,
    base_trace,
    cand_trace,
    base_net_copper,
    cand_net_copper,
):
    """Link a changed pad group to earliest differing pass, selected path, and blocker evidence."""
    open_arm = "candidate" if change_kind == "split" else "baseline"
    open_report = cand_report if open_arm == "candidate" else base_report

    affected_pad_ids = [p["pad_id"] for p in affected_pads]
    affected_labels = [p["label"] for p in affected_pads if p.get("label")]

    missing_evidence = []
    if base_report is None:
        missing_evidence.append("baseline_route_report")
    if cand_report is None:
        missing_evidence.append("candidate_route_report")

    earliest_diff, b_diff_ev, c_diff_ev, trace_missing = find_earliest_differing_pass(
        base_trace, cand_trace, net, affected_pad_ids, affected_labels
    )
    missing_evidence.extend(trace_missing)

    open_explain = _extract_explain_for_net(open_report, net)
    matched_explains, ambiguous_label_explains = _match_explain_entries_to_group(
        open_explain["entries"], affected_pads, all_net_pads
    )

    if open_explain["report_present"] and not open_explain["explain_present"]:
        missing_evidence.append(f"{open_arm}_explain_unrouted")

    # Build selected_path summary from copper geometry, earliest differing pass, and explain path.
    selected_path = {}
    if base_net_copper:
        selected_path["baseline_copper"] = base_net_copper
    else:
        missing_evidence.append("baseline_copper_geometry")
    if cand_net_copper:
        selected_path["candidate_copper"] = cand_net_copper
    else:
        missing_evidence.append("candidate_copper_geometry")
    if b_diff_ev and (b_diff_ev.get("selected_path") is not None or b_diff_ev.get("route_new") is not None):
        selected_path["baseline_pass"] = {
            "phase": b_diff_ev["phase"],
            "selected_path": b_diff_ev.get("selected_path"),
            "route_new": b_diff_ev.get("route_new"),
        }
    if c_diff_ev and (c_diff_ev.get("selected_path") is not None or c_diff_ev.get("route_new") is not None):
        selected_path["candidate_pass"] = {
            "phase": c_diff_ev["phase"],
            "selected_path": c_diff_ev.get("selected_path"),
            "route_new": c_diff_ev.get("route_new"),
        }
    if matched_explains:
        selected_path["explain_paths"] = [
            {
                "pad": e["pad"],
                "path_mm": e["path_mm"],
                "path_vias": e["path_vias"],
                "conflict_cells": e["conflict_cells"],
                "reverse_cells": e["reverse_cells"],
                "max_history": e["max_history"],
                "location_kicad_mm": e["location_kicad_mm"],
                "location_dsn_mm": e["location_dsn_mm"],
            }
            for e in matched_explains
        ]
    selected_path_out = selected_path or None
    missing_evidence = sorted(set(missing_evidence))

    def _result(status, reason, summary_text, blockers=(), candidate_blockers=()):
        return {
            "status": status,
            "reason": reason,
            "summary": summary_text,
            "open_arm": open_arm,
            "earliest_differing_pass": earliest_diff,
            "selected_path": selected_path_out,
            "blockers": list(blockers),
            "candidate_blockers": list(candidate_blockers),
            "explain_witnesses": matched_explains + ambiguous_label_explains,
            "missing_evidence": missing_evidence,
        }

    # 1. Execution failure/timeout/missing session on either arm cannot prove a routing blocker.
    if base_exec_status != "ok" or cand_exec_status != "ok":
        return _result(
            "unobserved",
            "arm_execution_not_ok",
            f"Cannot prove routing blocker: baseline status='{base_exec_status}', candidate status='{cand_exec_status}'.",
        )

    # 2. Ambiguous physical pad label mapping in router explain.
    if ambiguous_label_explains:
        cands = []
        for ae in ambiguous_label_explains:
            for b in (ae.get("blockers") or ()):
                cands.append({**b, "source": "ambiguous_pad_explain", "pad": ae["pad"]})
            if not ae.get("blockers") and ae.get("kind"):
                cands.append({"kind": ae["kind"], "pad": ae["pad"], "source": "ambiguous_pad_explain"})
        return _result(
            "ambiguous",
            "ambiguous_pad_label",
            (
                f"Router explain entry for {ambiguous_label_explains[0]['pad']} matches multiple "
                f"physical pads on net '{net}' and could not be uniquely attributed."
            ),
            candidate_blockers=cands,
        )

    # 3. Inspect matched explain witnesses on the open arm.
    open_diff_ev = c_diff_ev if open_arm == "candidate" else b_diff_ev
    open_trace = cand_trace if open_arm == "candidate" else base_trace
    trace_blockers = list((open_diff_ev or {}).get("blockers") or ())
    trace_ambiguous = bool((open_diff_ev or {}).get("ambiguous"))
    overlap_peers = list((open_diff_ev or {}).get("overlapping_conflict_nets") or ())
    overlap_phase = (open_diff_ev or {}).get("phase")
    if not overlap_peers and open_trace and open_trace.get("has_per_pass_trace"):
        open_events = _filter_events_for_group(
            (open_trace.get("events_by_net") or {}).get(net, ()), affected_pad_ids, affected_labels
        )
        for ev in reversed(open_events):
            if ev.get("overlapping_conflict_nets"):
                overlap_peers = list(ev["overlapping_conflict_nets"])
                overlap_phase = ev.get("phase")
                break

    diff_phase = earliest_diff["phase"] if earliest_diff else "observed pass"

    # Check pins_not_found uniquely matching affected pads.
    matched_missing_pins = sorted(set(open_explain["pins_not_found"]) & set(affected_labels))

    if matched_explains:
        explain_causes = []  # tuples of (cause_kind, blockers_list, witness_entry)
        unobserved_reasons = []
        for e in matched_explains:
            kind = e.get("kind")
            if kind in ("not checked (time limit)", "not checked (iteration limit)"):
                unobserved_reasons.append(("not_checked_limit", f"Explain not checked on {e['pad']}: {kind}."))
            elif kind == "static":
                explain_causes.append(("static", [], e))
            elif kind == "no terminal":
                explain_causes.append(("no_terminal", [], e))
            elif kind == "blocked by other nets":
                b_list = e.get("blockers")
                f_cells = e.get("conflict_cells")
                r_cells = e.get("reverse_cells")
                if b_list is None or f_cells is None or r_cells is None:
                    unobserved_reasons.append((
                        "incomplete_explain_fields",
                        f"Explain on {e['pad']} is missing blocker or conflict_cells fields.",
                    ))
                elif f_cells == 0 and r_cells == 0 and len(b_list) == 0:
                    unobserved_reasons.append((
                        "no_blocker_observed",
                        f"Explain on {e['pad']} found 0 conflicting cells and 0 blockers (missed legal path).",
                    ))
                else:
                    norm_b = [
                        {
                            "net": b["net"],
                            "cells": b.get("cells"),
                            "reverse_cells": b.get("reverse_cells"),
                            "source": "explain_unrouted",
                            "pad": e["pad"],
                            "stage": e.get("stage"),
                            "location_kicad_mm": e.get("location_kicad_mm"),
                        }
                        for b in b_list
                        if b.get("net") and (int(b.get("cells") or 0) + int(b.get("reverse_cells") or 0) > 0)
                    ]
                    if not norm_b:
                        unobserved_reasons.append((
                            "no_blocker_observed",
                            f"Explain on {e['pad']} listed no positive-cell blocker.",
                        ))
                    else:
                        explain_causes.append(("copper_blocker", norm_b, e))
            else:
                unobserved_reasons.append((
                    "unrecognized_explain_kind",
                    f"Explain on {e['pad']} reported unrecognized kind '{kind}'.",
                ))

        # Conflicting causes across affected pads of the same changed group?
        cause_kinds = {ck for ck, _, _ in explain_causes}
        if len(cause_kinds) > 1 or (explain_causes and unobserved_reasons):
            cands = []
            for ck, bl, e in explain_causes:
                if bl:
                    cands.extend(bl)
                else:
                    cands.append({"kind": ck, "pad": e["pad"], "stage": e.get("stage"), "source": "explain_unrouted"})
            for rcode, msg in unobserved_reasons:
                cands.append({"kind": rcode, "note": msg, "source": "explain_unrouted"})
            return _result(
                "ambiguous",
                "conflicting_witnesses",
                f"Multiple affected pads on net '{net}' report conflicting causes without a single attribution.",
                candidate_blockers=cands,
            )

        if not explain_causes and unobserved_reasons:
            # No explain blocker; check whether an explicit trace blocker fills in (only if not ambiguous).
            if trace_blockers and not trace_ambiguous:
                t_status, t_ranked, t_cands = _select_primary_blocker_status(trace_blockers)
                if t_status == "unique":
                    return _result(
                        "proved_blocker",
                        "trace_blocker_proved",
                        f"Pass trace at {diff_phase} proves blocker '{t_ranked[0]['net']}' on net '{net}'.",
                        blockers=t_ranked,
                    )
                if t_status == "tied":
                    return _result(
                        "ambiguous",
                        "tied_top_blockers",
                        f"Pass trace at {diff_phase} lists tied candidate blockers on net '{net}'.",
                        candidate_blockers=t_cands,
                    )
            reason_code, summary_text = unobserved_reasons[0]
            return _result("unobserved", reason_code, summary_text)

        # All matched explain entries agree on cause kind.
        sole_kind = next(iter(cause_kinds))
        if sole_kind in ("static", "no_terminal"):
            if trace_blockers:
                # Contradiction between static/no-terminal explain and a copper blocker in trace.
                cands = [{"kind": sole_kind, "source": "explain_unrouted"}] + trace_blockers
                return _result(
                    "ambiguous",
                    "conflicting_witnesses",
                    f"Explain reports '{sole_kind}' on net '{net}', conflicting with pass-trace copper blocker(s).",
                    candidate_blockers=cands,
                )
            witness = explain_causes[0][2]
            blocker_rec = [{
                "net": None,
                "kind": sole_kind,
                "pad": witness["pad"],
                "stage": witness.get("stage"),
                "location_kicad_mm": witness.get("location_kicad_mm"),
                "source": "explain_unrouted",
            }]
            pass_note = f" (earliest differing pass: {earliest_diff['phase']})" if earliest_diff else ""
            return _result(
                "proved_blocker",
                f"explain_{sole_kind}",
                f"Explain proves '{sole_kind}' obstruction at {witness['pad']} on net '{net}'{pass_note}.",
                blockers=blocker_rec,
            )

        # Copper blocker explain(s): check consistency across pads and with pass trace.
        per_pad_sets = [{b["net"] for b in bl} for _, bl, _ in explain_causes]
        if len(per_pad_sets) > 1:
            # If two affected pads of the same group have completely disjoint blocker sets -> ambiguous!
            common = set.intersection(*per_pad_sets)
            if not common:
                all_cands = [b for _, bl, _ in explain_causes for b in bl]
                return _result(
                    "ambiguous",
                    "conflicting_witnesses",
                    f"Affected pads on net '{net}' report disjoint blocking nets; cannot assign a single cause.",
                    candidate_blockers=all_cands,
                )

        all_explain_blockers = [b for _, bl, _ in explain_causes for b in bl]
        e_status, e_ranked, e_cands = _select_primary_blocker_status(all_explain_blockers)
        if e_status == "tied":
            return _result(
                "ambiguous",
                "tied_top_blockers",
                (
                    f"Explain on net '{net}' reports tied top blockers "
                    f"({', '.join(b['net'] for b in e_cands)}); cannot uniquely attribute primary cause."
                ),
                candidate_blockers=e_cands,
            )

        # Cross-check against pass-trace blockers if present.
        if trace_ambiguous:
            return _result(
                "ambiguous",
                "trace_marked_ambiguous",
                f"Pass trace at {diff_phase} flagged blocker attribution on net '{net}' as ambiguous.",
                candidate_blockers=e_ranked + trace_blockers,
            )
        if trace_blockers:
            explain_nets = {b["net"] for b in e_ranked}
            trace_nets = {b["net"] for b in trace_blockers if b.get("net")}
            if trace_nets and not (explain_nets & trace_nets):
                return _result(
                    "ambiguous",
                    "conflicting_witnesses",
                    (
                        f"Pass trace blocker(s) {sorted(trace_nets)} disagree with final explain "
                        f"blocker(s) {sorted(explain_nets)} on net '{net}'."
                    ),
                    candidate_blockers=e_ranked + trace_blockers,
                )

        primary = e_ranked[0]
        pass_note = f" (earliest differing pass: {earliest_diff['phase']})" if earliest_diff else ""
        reason_code = "trace_and_explain_proved" if (earliest_diff is not None) else "explain_copper_blocker"
        return _result(
            "proved_blocker",
            reason_code,
            (
                f"Proved blocker '{primary['net']}' ({primary.get('cells')} conflict cells, "
                f"{primary.get('reverse_cells')} reverse cells) on net '{net}'{pass_note}."
            ),
            blockers=e_ranked,
        )

    # 4. Missing pin in DSN uniquely matching an affected pad.
    if matched_missing_pins:
        blockers = [
            {"net": None, "kind": "missing_pin", "pad": pin, "source": "pins_not_found"}
            for pin in matched_missing_pins
        ]
        return _result(
            "proved_blocker",
            "dsn_pin_not_found",
            f"DSN reader reported missing pin(s) {', '.join(matched_missing_pins)} on net '{net}'.",
            blockers=blockers,
        )

    # 5. No matched explain entry: rely strictly on explicit pass-trace evidence (never guessing).
    if trace_ambiguous:
        return _result(
            "ambiguous",
            "trace_marked_ambiguous",
            f"Pass trace at {diff_phase} marked cause on net '{net}' as ambiguous.",
            candidate_blockers=trace_blockers,
        )

    if trace_blockers:
        t_status, t_ranked, t_cands = _select_primary_blocker_status(trace_blockers)
        if t_status == "unique":
            return _result(
                "proved_blocker",
                "trace_blocker_proved",
                f"Pass trace at {diff_phase} proves blocker '{t_ranked[0]['net']}' on net '{net}'.",
                blockers=t_ranked,
            )
        if t_status == "tied":
            return _result(
                "ambiguous",
                "tied_top_blockers",
                (
                    f"Pass trace at {diff_phase} lists tied/unranked candidate blockers "
                    f"({', '.join(b['net'] for b in t_cands)}) on net '{net}'."
                ),
                candidate_blockers=t_cands,
            )

    if overlap_peers:
        cands = [
            {"net": peer, "cells": None, "reverse_cells": None, "source": "conflict_box_overlap"}
            for peer in overlap_peers
        ]
        phase_label = overlap_phase or (earliest_diff["phase"] if earliest_diff else "observed pass")
        return _result(
            "ambiguous",
            "overlapping_conflict_boxes_without_blocker_proof",
            (
                f"Pass {phase_label} conflict box on net '{net}' overlaps "
                f"{', '.join(overlap_peers)}, but no explain witness proves exact copper blockage."
            ),
            candidate_blockers=cands,
        )

    # 6. Unobserved cause: give an exact, honest reason for what was missing.
    if earliest_diff is not None:
        return _result(
            "unobserved",
            "differing_pass_without_blocker",
            (
                f"Divergence observed at {earliest_diff['phase']} on net '{net}', "
                f"but no explain or pass-trace blocker witness covers the affected pads."
            ),
        )
    if not open_explain["report_present"]:
        return _result(
            "unobserved",
            "missing_route_report",
            f"No route report provided for {open_arm} arm; cause on net '{net}' is unobserved.",
        )
    if not open_explain["explain_present"]:
        return _result(
            "unobserved",
            "explain_not_present",
            f"Route report for {open_arm} arm has no --explain-unrouted entries for net '{net}'.",
        )
    return _result(
        "unobserved",
        "affected_pads_not_covered",
        f"Explain entries on net '{net}' do not cover the affected pad(s) ({', '.join(affected_labels or affected_pad_ids)}).",
    )


def _match_drc_entries_for_group(drc_report, net, pad_uuids, pad_records):
    """Extract native KiCad DRC unconnected items and violations touching this group's pads/net."""
    if not isinstance(drc_report, dict):
        return [], []
    uuid_set = {u for u in pad_uuids if u}
    unconn_matches = []
    for item in (drc_report.get("unconnected_items") or ()):
        sub_items = item.get("items") or ()
        matched = False
        for sub in sub_items:
            m = _DRC_ITEM_NET.search(sub.get("description") or "")
            desc_net = _norm_net(m.group(1)) if m else ""
            if sub.get("uuid") and sub["uuid"] in uuid_set:
                if desc_net and desc_net != net:
                    continue  # Guard against shared pad UUIDs across different nets (e.g. cap_chain).
                matched = True
                break
            if desc_net and desc_net == net and not uuid_set:
                matched = True
                break
        if matched:
            unconn_matches.append(item)

    viols = drc_report.get("violations") or ()
    attr = cs.attribute_drc_violations(viols, pad_records=pad_records)
    viol_matches = list(attr["by_net"].get(net, ()))
    return unconn_matches, viol_matches


# ---------------------------------------------------------------------------
# Single-board and multi-board corpus comparison
# ---------------------------------------------------------------------------

def _check_arm_pad_identities(base_score, cand_score):
    base_pads = base_score.get("pads")
    cand_pads = cand_score.get("pads")
    if base_pads is None or cand_pads is None:
        return True, []
    return cs._check_pad_identity_preservation(base_pads, cand_pads)


def _describe_pad(pad_id, pad_index):
    rec = pad_index.get(pad_id)
    if rec is None:
        return {
            "pad_id": pad_id,
            "uuid": "",
            "ref": "",
            "pad_number": "",
            "label": pad_id,
            "layers": [],
            "x_nm": None,
            "y_nm": None,
            "x_mm": None,
            "y_mm": None,
            "metadata_missing": True,
        }
    return {
        "pad_id": rec["pad_id"],
        "uuid": rec.get("uuid", ""),
        "ref": rec.get("ref", ""),
        "pad_number": rec.get("pad_number", ""),
        "label": rec.get("label") or f"{rec.get('ref', '')}-{rec.get('pad_number', '')}",
        "layers": sorted(rec.get("layers") or ()),
        "x_nm": rec.get("x_nm"),
        "y_nm": rec.get("y_nm"),
        "x_mm": _nm_to_mm(rec.get("x_nm")),
        "y_mm": _nm_to_mm(rec.get("y_nm")),
    }


def _group_location(affected_pads):
    coords = [
        (p["x_mm"], p["y_mm"])
        for p in affected_pads
        if p.get("x_mm") is not None and p.get("y_mm") is not None
    ]
    if not coords:
        return {"coord_frame": COORD_FRAME, "centroid_mm": None, "bbox_mm": None}
    xs = [c[0] for c in coords]
    ys = [c[1] for c in coords]
    return {
        "coord_frame": COORD_FRAME,
        "centroid_mm": {
            "x_mm": _clean_zero(round(sum(xs) / len(xs), 3)),
            "y_mm": _clean_zero(round(sum(ys) / len(ys), 3)),
        },
        "bbox_mm": {
            "x_min_mm": min(xs),
            "y_min_mm": min(ys),
            "x_max_mm": max(xs),
            "y_max_mm": max(ys),
        },
    }


def compare_board_scores(
    baseline_score,
    candidate_score,
    *,
    baseline_report=None,
    candidate_report=None,
    baseline_trace=None,
    candidate_trace=None,
    baseline_ses=None,
    candidate_ses=None,
    baseline_copper_items=None,
    candidate_copper_items=None,
    baseline_drc=None,
    candidate_drc=None,
    dsn_text=None,
    witnesses_meta=None,
):
    """Compare one board between baseline and candidate arms at the native pad-group level."""
    if baseline_score.get("compact_nets") or candidate_score.get("compact_nets"):
        raise ValueError("Comparisons need full pad groups. Repeat score-bench without --compact-nets.")
    board = str(baseline_score.get("board") or candidate_score.get("board") or "unnamed")
    base_exec = str(baseline_score.get("execution_status") or "ok")
    cand_exec = str(candidate_score.get("execution_status") or "ok")
    ids_match, id_issues = _check_arm_pad_identities(baseline_score, candidate_score)

    # Index fixed physical pad metadata (prefer baseline, fill from candidate if needed).
    pad_index = {}
    for p in (candidate_score.get("pads") or ()):
        pad_index[p["pad_id"]] = p
    for p in (baseline_score.get("pads") or ()):
        pad_index[p["pad_id"]] = p

    all_pads_by_net = defaultdict(list)
    for p in sorted(pad_index.values(), key=lambda x: x["pad_id"]):
        if p.get("net") and not p.get("off_board"):
            all_pads_by_net[_norm_net(p["net"])].append(_describe_pad(p["pad_id"], pad_index))

    base_nets = {_norm_net(k): v for k, v in (baseline_score.get("nets") or {}).items()}
    cand_nets = {_norm_net(k): v for k, v in (candidate_score.get("nets") or {}).items()}
    all_net_names = sorted(set(base_nets) | set(cand_nets))

    # First pass: compute raw pad-group diffs for every net so we know `focus_nets`.
    raw_changes = []
    nets_with_gains = set()
    nets_with_losses = set()
    total_joined_conns = 0
    total_split_conns = 0

    for net in all_net_names:
        b_entry = base_nets.get(net) or {}
        c_entry = cand_nets.get(net) or {}
        b_groups = b_entry.get("pad_groups")
        c_groups = c_entry.get("pad_groups")
        if b_groups is None and c_groups is None:
            continue
        # Union of pad IDs present in either arm for this net.
        net_pad_ids = sorted(
            {pid for g in (b_groups or ()) for pid in g}
            | {pid for g in (c_groups or ()) for pid in g}
        )
        b_norm = cs._normalize_groups(net_pad_ids, b_groups)
        c_norm = cs._normalize_groups(net_pad_ids, c_groups)
        gdiff = cs.diff_pad_groups(b_norm, c_norm)

        for jg in gdiff["joined_groups"]:
            nets_with_gains.add(net)
            total_joined_conns += int(jg["joins_count"])
            raw_changes.append({
                "net": net,
                "change_kind": "joined",
                "magnitude": int(jg["joins_count"]),
                "pad_ids": list(jg["pad_ids"]),
                "before_groups": list(jg["from_baseline_groups"]),
                "after_groups": [list(jg["pad_ids"])],
                "base_net": b_entry,
                "cand_net": c_entry,
            })
        for sg in gdiff["split_groups"]:
            nets_with_losses.add(net)
            total_split_conns += int(sg["splits_count"])
            raw_changes.append({
                "net": net,
                "change_kind": "split",
                "magnitude": int(sg["splits_count"]),
                "pad_ids": list(sg["baseline_pad_ids"]),
                "before_groups": [list(sg["baseline_pad_ids"])],
                "after_groups": list(sg["split_into"]),
                "base_net": b_entry,
                "cand_net": c_entry,
            })

    focus_nets = nets_with_gains | nets_with_losses

    # Parse copper items if `.ses` text was provided directly.
    b_cu = baseline_copper_items
    b_src = "copper_items" if b_cu is not None else None
    if b_cu is None and baseline_ses is not None:
        b_cu = copper_items_from_ses(baseline_ses)
        b_src = "ses"
    c_cu = candidate_copper_items
    c_src = "copper_items" if c_cu is not None else None
    if c_cu is None and candidate_ses is not None:
        c_cu = copper_items_from_ses(candidate_ses)
        c_src = "ses"

    layer_congestion, via_transitions, base_per_net_cu, cand_per_net_cu = _build_layer_and_via_diff(
        baseline_score,
        candidate_score,
        base_copper_items=b_cu,
        cand_copper_items=c_cu,
        base_source=b_src,
        cand_source=c_src,
        base_report=baseline_report,
        cand_report=candidate_report,
        focus_nets=focus_nets,
    )

    net_order = dsn_net_names(dsn_text) if dsn_text else None
    base_pass_trace = extract_pass_trace(baseline_report, baseline_trace, net_names=net_order)
    cand_pass_trace = extract_pass_trace(candidate_report, candidate_trace, net_names=net_order)

    wmeta = witnesses_meta or {}
    pad_records_for_drc = list(pad_index.values())
    changed_groups = []
    evidence_counts = Counter()

    raw_changes.sort(key=lambda r: (r["net"], r["change_kind"], r["pad_ids"]))
    for ch in raw_changes:
        net = ch["net"]
        affected_pads = [_describe_pad(pid, pad_index) for pid in ch["pad_ids"]]
        pad_layers = {l for p in affected_pads for l in p["layers"]}
        cu_layers = set((base_per_net_cu.get(net) or {}).get("layers") or ()) | set(
            (cand_per_net_cu.get(net) or {}).get("layers") or ()
        )
        all_layers = sorted(pad_layers | cu_layers)
        pad_uuids = sorted({p["uuid"] for p in affected_pads if p.get("uuid")})

        b_unconn, b_viols = _match_drc_entries_for_group(baseline_drc, net, pad_uuids, pad_records_for_drc)
        c_unconn, c_viols = _match_drc_entries_for_group(candidate_drc, net, pad_uuids, pad_records_for_drc)

        evidence = _classify_group_evidence(
            change_kind=ch["change_kind"],
            net=net,
            affected_pads=affected_pads,
            all_net_pads=all_pads_by_net.get(net, affected_pads),
            base_exec_status=base_exec,
            cand_exec_status=cand_exec,
            base_report=baseline_report,
            cand_report=candidate_report,
            base_trace=base_pass_trace,
            cand_trace=cand_pass_trace,
            base_net_copper=base_per_net_cu.get(net),
            cand_net_copper=cand_per_net_cu.get(net),
        )
        if any(p.get("metadata_missing") for p in affected_pads):
            evidence["missing_evidence"] = sorted(set(evidence["missing_evidence"]) | {"pad_metadata"})
        evidence_counts[evidence["status"]] += 1

        b_net = ch["base_net"]
        c_net = ch["cand_net"]
        change_id = f"{board}::{net}::{ch['change_kind']}::{ch['pad_ids'][0]}"
        changed_groups.append({
            "change_id": change_id,
            "board": board,
            "net": net,
            "change_kind": ch["change_kind"],
            "magnitude": ch["magnitude"],
            "pad_ids": ch["pad_ids"],
            "before_groups": ch["before_groups"],
            "after_groups": ch["after_groups"],
            "affected_pads": affected_pads,
            "layers": all_layers,
            "pad_layers": sorted(pad_layers),
            "location_mm": _group_location(affected_pads),
            "net_drc_status": {
                "baseline_drc_clean": b_net.get("drc_clean"),
                "candidate_drc_clean": c_net.get("drc_clean"),
                "baseline_new_drc_violations": (
                    None if b_net.get("new_drc_violations") is None else int(b_net["new_drc_violations"])
                ),
                "candidate_new_drc_violations": (
                    None if c_net.get("new_drc_violations") is None else int(c_net["new_drc_violations"])
                ),
            },
            "witnesses": {
                "board_revision": wmeta.get("board_revision"),
                "baseline_board_path": wmeta.get("baseline_board_path"),
                "candidate_board_path": wmeta.get("candidate_board_path"),
                "baseline_session_path": wmeta.get("baseline_session_path"),
                "candidate_session_path": wmeta.get("candidate_session_path"),
                "baseline_route_report_path": wmeta.get("baseline_route_report_path"),
                "candidate_route_report_path": wmeta.get("candidate_route_report_path"),
                "baseline_drc_path": wmeta.get("baseline_drc_path"),
                "candidate_drc_path": wmeta.get("candidate_drc_path"),
                "pad_uuids": pad_uuids,
                "drc_unconnected_entries": {"baseline": b_unconn, "candidate": c_unconn},
                "drc_violation_entries": {"baseline": b_viols, "candidate": c_viols},
            },
            "evidence": evidence,
        })

    b_wn = baseline_score.get("whole_nets") or {}
    c_wn = candidate_score.get("whole_nets") or {}
    b_ic = baseline_score.get("independent_connections") or {}
    c_ic = candidate_score.get("independent_connections") or {}
    b_nm = baseline_score.get("native_metrics") or {}
    c_nm = candidate_score.get("native_metrics") or {}

    joined_events = sum(1 for g in changed_groups if g["change_kind"] == "joined")
    split_events = sum(1 for g in changed_groups if g["change_kind"] == "split")
    delta_raw = int(c_ic.get("raw_connected", 0)) - int(b_ic.get("raw_connected", 0))
    delta_clean = int(c_ic.get("clean_connected", 0)) - int(b_ic.get("clean_connected", 0))

    b_drc_raw = b_nm.get("new_drc_violations", 0)
    c_drc_raw = c_nm.get("new_drc_violations", 0)
    b_drc_val = None if b_drc_raw is None else int(b_drc_raw)
    c_drc_val = None if c_drc_raw is None else int(c_drc_raw)
    delta_drc_val = None if (b_drc_val is None or c_drc_val is None) else (c_drc_val - b_drc_val)

    board_totals = {
        "baseline_clean_complete_nets": int(b_wn.get("clean_complete", 0)),
        "candidate_clean_complete_nets": int(c_wn.get("clean_complete", 0)),
        "delta_clean_complete_nets": int(c_wn.get("clean_complete", 0)) - int(b_wn.get("clean_complete", 0)),
        "baseline_routable_nets": int(b_wn.get("routable", 0)),
        "candidate_routable_nets": int(c_wn.get("routable", 0)),
        "baseline_clean_independent_connections": int(b_ic.get("clean_connected", 0)),
        "candidate_clean_independent_connections": int(c_ic.get("clean_connected", 0)),
        "delta_clean_independent_connections": delta_clean,
        "baseline_raw_independent_connections": int(b_ic.get("raw_connected", 0)),
        "candidate_raw_independent_connections": int(c_ic.get("raw_connected", 0)),
        "delta_raw_independent_connections": delta_raw,
        "baseline_total_independent_connections": int(b_ic.get("total", 0)),
        "candidate_total_independent_connections": int(c_ic.get("total", 0)),
        "baseline_opens": int(b_nm.get("opens", 0)),
        "candidate_opens": int(c_nm.get("opens", 0)),
        "delta_opens": int(c_nm.get("opens", 0)) - int(b_nm.get("opens", 0)),
        "baseline_new_drc_violations": b_drc_val,
        "candidate_new_drc_violations": c_drc_val,
        "delta_new_drc_violations": delta_drc_val,
        "joined_group_events": joined_events,
        "split_group_events": split_events,
        "total_joined_connections": total_joined_conns,
        "total_split_connections": total_split_conns,
        "nets_with_gains": len(nets_with_gains),
        "nets_with_losses": len(nets_with_losses),
        "nets_with_mixed_changes": len(nets_with_gains & nets_with_losses),
        "equal_total_with_offsetting_changes": (delta_raw == 0 and joined_events > 0 and split_events > 0),
    }

    return {
        "board": board,
        "baseline_execution_status": base_exec,
        "candidate_execution_status": cand_exec,
        "pad_identities_match": ids_match,
        "pad_identity_issues": id_issues,
        "totals": board_totals,
        "evidence_counts": {k: int(evidence_counts.get(k, 0)) for k in EVIDENCE_STATUSES},
        "changed_groups": changed_groups,
        "layer_congestion": layer_congestion,
        "via_transitions": via_transitions,
    }


# ---------------------------------------------------------------------------
# Design intent & accepted floor evaluation (strictly separate from measured)
# ---------------------------------------------------------------------------

def evaluate_design_intent(measured, intent_spec):
    """Evaluate optional design intent against `measured` without mutating `measured`."""
    if intent_spec is None:
        return {"provided": False, "spec": None, "evaluation": None}

    boards_by_name = {b["board"]: b for b in measured["boards"]}
    all_changes = [g for b in measured["boards"] for g in b["changed_groups"]]

    target_joins_met = []
    target_joins_missed = []
    for target in (intent_spec.get("expected_joins") or ()):
        t_board = target.get("board")
        t_net = _norm_net(target.get("net") or "")
        t_pads = set(target.get("pad_ids") or ())
        matches = [
            g for g in all_changes
            if g["change_kind"] == "joined"
            and g["net"] == t_net
            and (t_board is None or g["board"] == t_board)
            and (not t_pads or t_pads.issubset(g["pad_ids"]))
        ]
        if matches:
            target_joins_met.append({"target": target, "matched_change_ids": [m["change_id"] for m in matches]})
        else:
            target_joins_missed.append({"target": target, "reason": "expected pad group join not observed in measured diff"})

    protected_specs = []
    for item in (intent_spec.get("protected_nets") or ()):
        if isinstance(item, str):
            protected_specs.append((None, _norm_net(item)))
        elif isinstance(item, dict):
            protected_specs.append((item.get("board"), _norm_net(item.get("net") or "")))

    protected_splits = []
    for g in all_changes:
        if g["change_kind"] != "split":
            continue
        if any((pb is None or pb == g["board"]) and pn == g["net"] for pb, pn in protected_specs):
            protected_splits.append({
                "change_id": g["change_id"],
                "board": g["board"],
                "net": g["net"],
                "magnitude": g["magnitude"],
            })

    allowed_splits = set()
    for item in (intent_spec.get("allowed_split_nets") or ()):
        if isinstance(item, str):
            allowed_splits.add((None, _norm_net(item)))
        elif isinstance(item, dict):
            allowed_splits.add((item.get("board"), _norm_net(item.get("net") or "")))

    unintended_splits = [
        {"change_id": g["change_id"], "board": g["board"], "net": g["net"], "magnitude": g["magnitude"]}
        for g in all_changes
        if g["change_kind"] == "split"
        and not any((ab is None or ab == g["board"]) and an == g["net"] for ab, an in allowed_splits)
    ]

    expected_boards_complete = []
    for bname in (intent_spec.get("expected_complete_boards") or ()):
        b = boards_by_name.get(bname)
        met = bool(
            b is not None
            and b["candidate_execution_status"] == "ok"
            and b["totals"]["candidate_clean_complete_nets"] == b["totals"]["candidate_routable_nets"]
            and b["totals"]["candidate_new_drc_violations"] == 0
        )
        expected_boards_complete.append({"board": bname, "met": met})

    return {
        "provided": True,
        "spec": intent_spec,
        "evaluation": {
            "target_joins_met": target_joins_met,
            "target_joins_missed": target_joins_missed,
            "protected_nets_split": protected_splits,
            "protected_groups_intact": len(protected_splits) == 0,
            "unintended_splits": unintended_splits,
            "expected_complete_boards": expected_boards_complete,
            "all_intent_met": (
                len(target_joins_missed) == 0
                and len(protected_splits) == 0
                and all(e["met"] for e in expected_boards_complete)
            ),
        },
    }


def evaluate_accepted_floors(measured, floors_spec):
    """Evaluate optional floor thresholds & accepted trades separately from `measured`."""
    if floors_spec is None:
        return {"provided": False, "floors": None, "evaluation": None}

    conn_floors = floors_spec.get("min_clean_independent_connections_by_board") or {}
    net_floors = floors_spec.get("min_clean_complete_nets_by_board") or {}
    max_drc_default = floors_spec.get("max_new_drc_violations")
    max_drc_by_board = floors_spec.get("max_new_drc_violations_by_board") or {}
    max_via_delta_by_board = floors_spec.get("max_via_delta_by_board") or {}
    accepted_trades = list(floors_spec.get("accepted_trades") or ())

    board_checks = []
    all_floors_met = True
    for b in measured["boards"]:
        name = b["board"]
        t = b["totals"]
        failures = []

        if name in conn_floors:
            floor = int(conn_floors[name])
            got = t["candidate_clean_independent_connections"]
            if got < floor:
                failures.append(f"clean independent connections {got} < floor {floor}")
        if name in net_floors:
            floor = int(net_floors[name])
            got = t["candidate_clean_complete_nets"]
            if got < floor:
                failures.append(f"clean complete nets {got} < floor {floor}")

        drc_cap = max_drc_by_board.get(name, max_drc_default)
        if drc_cap is not None:
            cand_drc = t["candidate_new_drc_violations"]
            if cand_drc is None:
                failures.append(
                    f"candidate new DRC violations unknown (limit {int(drc_cap)})"
                )
            elif cand_drc > int(drc_cap):
                failures.append(
                    f"candidate new DRC violations {cand_drc} > limit {int(drc_cap)}"
                )

        if name in max_via_delta_by_board:
            vdelta = (b.get("via_transitions") or {}).get("delta_total")
            if vdelta is not None and vdelta > int(max_via_delta_by_board[name]):
                failures.append(f"via delta {vdelta:+d} > limit {int(max_via_delta_by_board[name]):+d}")

        passed = len(failures) == 0
        if not passed:
            all_floors_met = False
        board_checks.append({"board": name, "passed": passed, "failures": failures})

    # Separate measured split regressions into explicitly accepted trades vs unaccepted regressions.
    accepted_applied = []
    unaccepted = []
    used_trade_splits = Counter()
    for b in measured["boards"]:
        for g in b["changed_groups"]:
            if g["change_kind"] != "split":
                continue
            matched_idx = None
            matched_trade = None
            for idx, tr in enumerate(accepted_trades):
                tr_board = tr.get("board")
                tr_net = _norm_net(tr.get("net") or "")
                max_splits = tr.get("max_splits")
                if (tr_board is None or tr_board == g["board"]) and (not tr_net or tr_net == g["net"]):
                    if max_splits is None or (used_trade_splits[idx] + g["magnitude"]) <= int(max_splits):
                        matched_idx = idx
                        matched_trade = tr
                        break
            if matched_trade is not None:
                used_trade_splits[matched_idx] += g["magnitude"]
                accepted_applied.append({
                    "change_id": g["change_id"],
                    "board": g["board"],
                    "net": g["net"],
                    "magnitude": g["magnitude"],
                    "reason": matched_trade.get("reason", ""),
                    "approved_by": matched_trade.get("approved_by"),
                })
            else:
                unaccepted.append({
                    "change_id": g["change_id"],
                    "board": g["board"],
                    "net": g["net"],
                    "magnitude": g["magnitude"],
                    "evidence_status": g["evidence"]["status"],
                })

    return {
        "provided": True,
        "floors": floors_spec,
        "evaluation": {
            "all_floors_met": all_floors_met,
            "board_checks": board_checks,
            "accepted_trades_applied": accepted_applied,
            "unaccepted_regressions": unaccepted,
            "floor_changes_recorded": list(floors_spec.get("floor_changes") or ()),
        },
    }


def _normalize_arm_boards(arm_input):
    """Accept either a single board score dict or a suite summary dict with `boards`."""
    if isinstance(arm_input, dict) and "boards" in arm_input and isinstance(arm_input["boards"], list):
        return "corpus", {b["board"]: b for b in arm_input["boards"]}
    if isinstance(arm_input, dict) and "board" in arm_input and "nets" in arm_input:
        return "single_board", {arm_input["board"]: arm_input}
    if isinstance(arm_input, list):
        return "corpus", {b["board"]: b for b in arm_input}
    raise ValueError("arm input must be a connectivity_score board dict, suite dict, or list of board dicts")


def _aggregate_layer_and_via_totals(board_diffs):
    layer_totals = {}
    via_pairs_totals = {}
    base_vias = 0
    cand_vias = 0
    vias_known = bool(board_diffs)

    for b in board_diffs:
        for layer, entry in (b["layer_congestion"].get("layers") or {}).items():
            if layer not in layer_totals:
                layer_totals[layer] = {
                    "baseline": {"tracks": 0, "length_mm": 0.0, "area_mm2": 0.0, "nets": 0},
                    "candidate": {"tracks": 0, "length_mm": 0.0, "area_mm2": 0.0, "nets": 0},
                }
            for arm in ("baseline", "candidate"):
                layer_totals[layer][arm]["tracks"] += int(entry[arm]["tracks"])
                layer_totals[layer][arm]["length_mm"] += float(entry[arm]["length_mm"])
                layer_totals[layer][arm]["area_mm2"] += float(entry[arm]["area_mm2"])
                layer_totals[layer][arm]["nets"] += int(entry[arm]["nets"])

        vt = b["via_transitions"]
        if vt["baseline_total"] is None or vt["candidate_total"] is None:
            vias_known = False
        else:
            base_vias += int(vt["baseline_total"])
            cand_vias += int(vt["candidate_total"])
        for pair, pentry in (vt.get("by_layer_pair") or {}).items():
            if pair not in via_pairs_totals:
                via_pairs_totals[pair] = {"baseline": 0, "candidate": 0}
            via_pairs_totals[pair]["baseline"] += int(pentry["baseline"])
            via_pairs_totals[pair]["candidate"] += int(pentry["candidate"])

    layers_out = {}
    for layer in sorted(layer_totals):
        b = layer_totals[layer]["baseline"]
        c = layer_totals[layer]["candidate"]
        layers_out[layer] = {
            "baseline": {
                "tracks": b["tracks"],
                "length_mm": round(b["length_mm"], 3),
                "area_mm2": round(b["area_mm2"], 4),
                "nets": b["nets"],
            },
            "candidate": {
                "tracks": c["tracks"],
                "length_mm": round(c["length_mm"], 3),
                "area_mm2": round(c["area_mm2"], 4),
                "nets": c["nets"],
            },
            "delta": {
                "tracks": c["tracks"] - b["tracks"],
                "length_mm": round(c["length_mm"] - b["length_mm"], 3),
                "area_mm2": round(c["area_mm2"] - b["area_mm2"], 4),
                "nets": c["nets"] - b["nets"],
            },
        }

    pairs_out = {
        pair: {
            "baseline": via_pairs_totals[pair]["baseline"],
            "candidate": via_pairs_totals[pair]["candidate"],
            "delta": via_pairs_totals[pair]["candidate"] - via_pairs_totals[pair]["baseline"],
        }
        for pair in sorted(via_pairs_totals)
    }
    return (
        layers_out,
        {
            "baseline_total": base_vias if vias_known else None,
            "candidate_total": cand_vias if vias_known else None,
            "delta_total": (cand_vias - base_vias) if vias_known else None,
            "by_layer_pair": pairs_out,
        },
    )


def compare_corpus(
    baseline_input,
    candidate_input,
    *,
    baseline_label="baseline",
    candidate_label="candidate",
    board_artifacts=None,
    design_intent=None,
    accepted_floors=None,
):
    """Compare baseline vs candidate across one board or a multi-board corpus."""
    mode_a, base_map = _normalize_arm_boards(baseline_input)
    mode_b, cand_map = _normalize_arm_boards(candidate_input)
    mode = "corpus" if ("corpus" in (mode_a, mode_b) or len(set(base_map) | set(cand_map)) > 1) else "single_board"

    common_boards = sorted(set(base_map) & set(cand_map))
    only_base = sorted(set(base_map) - set(cand_map))
    only_cand = sorted(set(cand_map) - set(base_map))

    artifacts_by_board = board_artifacts or {}
    board_diffs = []
    for name in common_boards:
        art = artifacts_by_board.get(name) or {}
        board_diffs.append(
            compare_board_scores(
                base_map[name],
                cand_map[name],
                baseline_report=art.get("baseline_report"),
                candidate_report=art.get("candidate_report"),
                baseline_trace=art.get("baseline_trace"),
                candidate_trace=art.get("candidate_trace"),
                baseline_ses=art.get("baseline_ses"),
                candidate_ses=art.get("candidate_ses"),
                baseline_copper_items=art.get("baseline_copper_items"),
                candidate_copper_items=art.get("candidate_copper_items"),
                baseline_drc=art.get("baseline_drc"),
                candidate_drc=art.get("candidate_drc"),
                dsn_text=art.get("dsn_text"),
                witnesses_meta=art.get("witnesses_meta"),
            )
        )

    def _sum_t(key):
        return sum(int(b["totals"][key]) for b in board_diffs)

    def _sum_opt(key):
        vals = [b["totals"][key] for b in board_diffs]
        if any(v is None for v in vals):
            return None
        return sum(int(v) for v in vals)

    joined_events = _sum_t("joined_group_events")
    split_events = _sum_t("split_group_events")
    delta_raw = _sum_t("delta_raw_independent_connections")
    delta_clean = _sum_t("delta_clean_independent_connections")

    totals = {
        "baseline_clean_complete_nets": _sum_t("baseline_clean_complete_nets"),
        "candidate_clean_complete_nets": _sum_t("candidate_clean_complete_nets"),
        "delta_clean_complete_nets": _sum_t("delta_clean_complete_nets"),
        "baseline_routable_nets": _sum_t("baseline_routable_nets"),
        "candidate_routable_nets": _sum_t("candidate_routable_nets"),
        "baseline_clean_independent_connections": _sum_t("baseline_clean_independent_connections"),
        "candidate_clean_independent_connections": _sum_t("candidate_clean_independent_connections"),
        "delta_clean_independent_connections": delta_clean,
        "baseline_raw_independent_connections": _sum_t("baseline_raw_independent_connections"),
        "candidate_raw_independent_connections": _sum_t("candidate_raw_independent_connections"),
        "delta_raw_independent_connections": delta_raw,
        "baseline_total_independent_connections": _sum_t("baseline_total_independent_connections"),
        "candidate_total_independent_connections": _sum_t("candidate_total_independent_connections"),
        "baseline_opens": _sum_t("baseline_opens"),
        "candidate_opens": _sum_t("candidate_opens"),
        "delta_opens": _sum_t("delta_opens"),
        "baseline_new_drc_violations": _sum_opt("baseline_new_drc_violations"),
        "candidate_new_drc_violations": _sum_opt("candidate_new_drc_violations"),
        "delta_new_drc_violations": _sum_opt("delta_new_drc_violations"),
        "joined_group_events": joined_events,
        "split_group_events": split_events,
        "total_joined_connections": _sum_t("total_joined_connections"),
        "total_split_connections": _sum_t("total_split_connections"),
        "nets_with_gains": _sum_t("nets_with_gains"),
        "nets_with_losses": _sum_t("nets_with_losses"),
        "nets_with_mixed_changes": _sum_t("nets_with_mixed_changes"),
        "equal_total_with_offsetting_changes": (delta_raw == 0 and joined_events > 0 and split_events > 0),
    }

    ev_counts = {
        k: sum(int(b["evidence_counts"].get(k, 0)) for b in board_diffs)
        for k in EVIDENCE_STATUSES
    }
    layer_totals, via_totals = _aggregate_layer_and_via_totals(board_diffs)

    measured = {
        "totals": totals,
        "evidence_counts": ev_counts,
        "boards": board_diffs,
        "layer_congestion_totals": layer_totals,
        "via_transitions_totals": via_totals,
    }

    return {
        "schema_version": SCHEMA_VERSION,
        "tool": "connectivity_diff",
        "comparison": {
            "mode": mode,
            "baseline_label": baseline_label,
            "candidate_label": candidate_label,
            "boards_compared": len(board_diffs),
            "boards_only_in_baseline": only_base,
            "boards_only_in_candidate": only_cand,
        },
        "measured": measured,
        "design_intent": evaluate_design_intent(measured, design_intent),
        "accepted_floors": evaluate_accepted_floors(measured, accepted_floors),
    }


def explain_pad(diff_report, board, *, pad_id=None, uuid=None, label=None, net=None):
    """Look up changed-connectivity findings for one selected pad (feeds Step P3 / item 62)."""
    board_entry = next(
        (b for b in (diff_report.get("measured") or {}).get("boards", ()) if b["board"] == board),
        None,
    )
    if board_entry is None:
        return {"covered": False, "status": "board_not_in_report", "board": board, "matches": []}

    norm_net = _norm_net(net) if net else None
    matches = []
    for g in board_entry.get("changed_groups", ()):
        if norm_net is not None and g["net"] != norm_net:
            continue
        hit = False
        for p in g.get("affected_pads", ()):
            if pad_id and p.get("pad_id") == pad_id:
                hit = True
            elif uuid and p.get("uuid") == uuid:
                hit = True
            elif label and p.get("label") == label:
                hit = True
        if hit:
            matches.append(g)

    if not matches:
        return {
            "covered": False,
            "status": "pad_not_in_changed_groups",
            "board": board,
            "query": {"pad_id": pad_id, "uuid": uuid, "label": label, "net": norm_net},
            "matches": [],
        }
    return {
        "covered": True,
        "status": "matched" if len(matches) == 1 else "multiple_matches",
        "board": board,
        "query": {"pad_id": pad_id, "uuid": uuid, "label": label, "net": norm_net},
        "matches": matches,
    }


# ---------------------------------------------------------------------------
# Historical physical-pad loss matching (Plan item 183)
# ---------------------------------------------------------------------------

def physical_pad_key(component, pin, x_mm, y_mm, net):
    """Canonical physical pad key `(component, pin, x_mm, y_mm, net)`."""
    return (
        str(component),
        str(pin),
        _clean_zero(round(float(x_mm), 4)),
        _clean_zero(round(float(y_mm), 4)),
        _norm_net(net),
    )


def extract_historical_pad_splits(before_groups, after_groups, *, pad_metadata=None, preferred_detached=None):
    """Decompose historical before/after pad groups into individual split connections.

    Uses `connectivity_score.diff_pad_groups` so intra-net splits are recovered even when
    the net's total open count stays flat or decreases.
    """
    meta = pad_metadata or {}
    pref = set(preferred_detached or ())
    all_ids = sorted(
        {pid for g in (before_groups or ()) for pid in g}
        | {pid for g in (after_groups or ()) for pid in g}
    )
    if not all_ids:
        return []
    b_norm = cs._normalize_groups(all_ids, before_groups)
    a_norm = cs._normalize_groups(all_ids, after_groups)
    gdiff = cs.diff_pad_groups(b_norm, a_norm)

    def _label(pid):
        info = meta.get(pid)
        return str(info["ref_pin"]) if isinstance(info, dict) and info.get("ref_pin") else str(pid)

    def _piece_anchor_key(piece):
        labels = sorted(_label(pid) for pid in piece)
        is_pref_detached = all((pid in pref or _label(pid) in pref) for pid in piece)
        return (-len(piece), 1 if is_pref_detached else 0, labels[0], piece[0])

    splits = []
    for sg in gdiff["split_groups"]:
        pieces = sorted(sg["split_into"], key=_piece_anchor_key)
        anchor = list(pieces[0])
        for piece in pieces[1:]:
            detached = list(piece)
            splits.append({
                "anchor_pad_ids": anchor,
                "anchor_labels": [_label(pid) for pid in anchor],
                "detached_pad_ids": detached,
                "detached_labels": [_label(pid) for pid in detached],
                "baseline_group_pad_ids": list(sg["baseline_pad_ids"]),
                "baseline_group_labels": [_label(pid) for pid in sg["baseline_pad_ids"]],
                "splits_count": 1,
            })
    return splits


def _parse_hits_json(raw):
    if isinstance(raw, dict):
        return {str(k): int(v) for k, v in raw.items()}
    if not raw:
        return {}
    data = json.loads(raw)
    return {str(k): int(v) for k, v in data.items()} if isinstance(data, dict) else {}


def _parse_first_nets(raw):
    if isinstance(raw, list):
        return [str(x) for x in raw if x]
    if not raw:
        return []
    data = json.loads(raw)
    return [str(x) for x in data if x] if isinstance(data, list) else []


def classify_historical_pad_loss(
    board,
    net,
    *,
    current_open_rows,
    historical_pads=None,
    baseline_group_pads=None,
    interference_by_edge=None,
    unmatchable_reason=None,
):
    """Classify one historical pad-level loss against the current open-connection ledger.

    Returns a dict with `disposition` in `("recovered", "still_open", "unmatchable")`,
    exact matched ledger edges, Item 127 cause/access classes, and local blocker nets.
    """
    norm_net = _norm_net(net)
    rows = [
        r for r in (current_open_rows or ())
        if str(r.get("board", board)) == str(board) and _norm_net(r.get("net") or "") == norm_net
    ]
    if unmatchable_reason or not historical_pads:
        return {
            "disposition": "unmatchable",
            "reason": str(unmatchable_reason or "historical_pad_identity_missing"),
            "matched_edges": [],
            "matched_pads": [],
            "item127_causes": [],
            "item127_access": [],
            "blockers": {},
            "first_nets": [],
        }

    if not rows:
        return {
            "disposition": "recovered",
            "reason": "net_complete_in_current_ledger",
            "matched_edges": [],
            "matched_pads": [],
            "item127_causes": [],
            "item127_access": [],
            "blockers": {},
            "first_nets": [],
        }

    target_set = {str(p) for p in historical_pads}
    pair_set = {str(p) for p in (baseline_group_pads or ())}
    matched = []
    for row in rows:
        rpad = str(row.get("pad") or "")
        if rpad in target_set:
            matched.append(row)
        elif len(pair_set) == 2 and rpad in pair_set:
            matched.append(row)

    if not matched:
        return {
            "disposition": "recovered",
            "reason": "detached_pad_not_open_in_current_ledger",
            "matched_edges": [],
            "matched_pads": [],
            "item127_causes": [],
            "item127_access": [],
            "blockers": {},
            "first_nets": [],
        }

    inter_map = interference_by_edge or {}
    blocker_hits = Counter()
    first_nets = set()
    edges = []
    matched_pads = []
    causes = []
    accesses = []
    for row in matched:
        edge = str(row.get("edge") or "")
        edges.append(edge)
        matched_pads.append(str(row.get("pad") or ""))
        if row.get("cause"):
            causes.append(str(row["cause"]))
        if row.get("access"):
            accesses.append(str(row["access"]))
        inter = inter_map.get((str(board), edge))
        if inter:
            for bnet, cnt in _parse_hits_json(inter.get("hits")).items():
                blocker_hits[bnet] += cnt
            for fnet in _parse_first_nets(inter.get("first_nets")):
                first_nets.add(fnet)

    return {
        "disposition": "still_open",
        "reason": "matched_in_current_ledger",
        "matched_edges": edges,
        "matched_pads": matched_pads,
        "item127_causes": sorted(set(causes)),
        "item127_access": sorted(set(accesses)),
        "blockers": dict(sorted(blocker_hits.items())),
        "first_nets": sorted(first_nets),
    }


# ---------------------------------------------------------------------------
# Markdown formatting
# ---------------------------------------------------------------------------

def _md_cell(val):
    return str(val).replace("|", "\\|")


def _fmt_loc(loc):
    c = (loc or {}).get("centroid_mm")
    if not c:
        return "unknown"
    return f"({c['x_mm']:.3f}, {c['y_mm']:.3f}) mm"


def format_markdown(report):
    """Render a versioned connectivity-diff report as clear Markdown."""
    comp = report["comparison"]
    meas = report["measured"]
    tot = meas["totals"]
    ev = meas["evidence_counts"]

    lines = [
        f"# Connectivity Diff: `{comp['baseline_label']}` -> `{comp['candidate_label']}`",
        "",
        "## Measured Output",
        "",
        f"- **Boards compared:** {comp['boards_compared']} (`mode: {comp['mode']}`)",
        (
            f"- **Clean complete nets:** {tot['baseline_clean_complete_nets']} -> "
            f"{tot['candidate_clean_complete_nets']} ({tot['delta_clean_complete_nets']:+d})"
        ),
        (
            f"- **Clean independent connections:** {tot['baseline_clean_independent_connections']} -> "
            f"{tot['candidate_clean_independent_connections']} ({tot['delta_clean_independent_connections']:+d}) "
            f"[raw: {tot['baseline_raw_independent_connections']} -> "
            f"{tot['candidate_raw_independent_connections']} ({tot['delta_raw_independent_connections']:+d})]"
        ),
        (
            f"- **Changed pad groups:** +{tot['total_joined_connections']} joined "
            f"({tot['joined_group_events']} group event(s)), "
            f"-{tot['total_split_connections']} split ({tot['split_group_events']} group event(s))"
        ),
        (
            f"- **Evidence breakdown:** {ev['proved_blocker']} proved_blocker, "
            f"{ev['ambiguous']} ambiguous, {ev['unobserved']} unobserved"
        ),
    ]
    if tot["equal_total_with_offsetting_changes"]:
        lines.append(
            "- **Offsetting changes detected:** Net raw connection total is unchanged (`0`), "
            "but both gains and losses occurred across pad groups."
        )
    if comp["boards_only_in_baseline"]:
        lines.append(f"- **Boards only in baseline:** {', '.join(comp['boards_only_in_baseline'])}")
    if comp["boards_only_in_candidate"]:
        lines.append(f"- **Boards only in candidate:** {', '.join(comp['boards_only_in_candidate'])}")

    lines.extend(["", "### Changed Pad Groups", ""])
    all_groups = [g for b in meas["boards"] for g in b["changed_groups"]]
    if not all_groups:
        lines.append("No joined or split native pad groups observed.")
    else:
        lines.extend([
            "| board | net | change | pads | layers | location (KiCad mm) | earliest diff pass | evidence | detail |",
            "|---|---|---|---:|---|---|---|---|---|",
        ])
        for g in all_groups:
            pad_labels = ", ".join(p["label"] for p in g["affected_pads"])
            layer_txt = ", ".join(g["layers"]) or "-"
            edp = g["evidence"].get("earliest_differing_pass")
            pass_txt = edp["phase"] if edp else "-"
            sign = "+" if g["change_kind"] == "joined" else "-"
            change_txt = f"{g['change_kind']} ({sign}{g['magnitude']})"
            ev_status = g["evidence"]["status"]
            cells = [
                g["board"], g["net"], change_txt, pad_labels, layer_txt,
                _fmt_loc(g["location_mm"]), pass_txt, ev_status, g["evidence"]["summary"],
            ]
            lines.append("| " + " | ".join(_md_cell(cell) for cell in cells) + " |")

    # Per-layer congestion summary
    layer_totals = meas.get("layer_congestion_totals") or {}
    lines.extend(["", "### Per-Layer Congestion", ""])
    if not layer_totals:
        lines.append("Per-layer copper geometry was not provided.")
    else:
        lines.extend([
            "| layer | tracks (base -> cand, delta) | length mm (base -> cand, delta) | copper area mm^2 (delta) | nets (delta) |",
            "|---|---:|---:|---:|---:|",
        ])
        for layer, row in sorted(layer_totals.items()):
            b, c, d = row["baseline"], row["candidate"], row["delta"]
            lines.append(
                f"| {layer} | {b['tracks']} -> {c['tracks']} ({d['tracks']:+d}) | "
                f"{b['length_mm']:.2f} -> {c['length_mm']:.2f} ({d['length_mm']:+.2f}) | "
                f"{b['area_mm2']:.3f} -> {c['area_mm2']:.3f} ({d['area_mm2']:+.3f}) | "
                f"{b['nets']} -> {c['nets']} ({d['nets']:+d}) |"
            )

    # Via transitions summary
    via_totals = meas.get("via_transitions_totals") or {}
    lines.extend(["", "### Via Transitions", ""])
    if via_totals.get("baseline_total") is None:
        lines.append("Via transition totals unavailable.")
    else:
        lines.append(
            f"- **Total vias:** {via_totals['baseline_total']} -> {via_totals['candidate_total']} "
            f"({via_totals['delta_total']:+d})"
        )
        by_pair = via_totals.get("by_layer_pair") or {}
        if by_pair:
            lines.extend([
                "",
                "| layer transition | baseline | candidate | delta |",
                "|---|---:|---:|---:|",
            ])
            for pair, row in sorted(by_pair.items()):
                lines.append(f"| {_md_cell(pair)} | {row['baseline']} | {row['candidate']} | {row['delta']:+d} |")

    # Separate policy/intent sections
    di = report["design_intent"]
    lines.extend(["", "## Design Intent (Separate from Measured Output)", ""])
    if not di["provided"]:
        lines.append("No design intent specification supplied.")
    else:
        ev_di = di["evaluation"]
        lines.append(f"- **All design intent met:** `{ev_di['all_intent_met']}`")
        lines.append(f"- **Target joins met / missed:** {len(ev_di['target_joins_met'])} / {len(ev_di['target_joins_missed'])}")
        lines.append(f"- **Protected groups intact:** `{ev_di['protected_groups_intact']}` ({len(ev_di['protected_nets_split'])} split)")
        lines.append(f"- **Unintended splits:** {len(ev_di['unintended_splits'])}")

    af = report["accepted_floors"]
    lines.extend(["", "## Accepted Floors and Trades (Separate from Measured Output)", ""])
    if not af["provided"]:
        lines.append("No accepted floor policy supplied.")
    else:
        ev_af = af["evaluation"]
        lines.append(f"- **All floor thresholds met:** `{ev_af['all_floors_met']}`")
        lines.append(f"- **Accepted trades applied:** {len(ev_af['accepted_trades_applied'])}")
        lines.append(f"- **Unaccepted regressions:** {len(ev_af['unaccepted_regressions'])}")
        for chk in ev_af["board_checks"]:
            if not chk["passed"]:
                lines.append(f"  - Floor failure on `{chk['board']}`: {'; '.join(chk['failures'])}")

    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Artifact loading & CLI
# ---------------------------------------------------------------------------

def _load_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def _load_text(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def _resolve_board_file(path_or_dir, board, suffixes, *, multi_board=False):
    if not path_or_dir:
        return None
    if os.path.isfile(path_or_dir):
        if multi_board:
            raise ValueError(
                f"single artifact file {path_or_dir!r} cannot be applied to a multi-board corpus; pass a directory"
            )
        return path_or_dir
    if os.path.isdir(path_or_dir):
        for suf in suffixes:
            cand = os.path.join(path_or_dir, board + suf)
            if os.path.isfile(cand):
                return cand
    return None


def _collect_cli_artifacts(boards, args):
    out = {}
    multi = len(boards) > 1
    for board in boards:
        art = {}
        wmeta = {}

        b_rep_path = _resolve_board_file(args.baseline_report, board, (".route.json",), multi_board=multi) or _resolve_board_file(
            args.baseline_artifacts, board, (".route.json",), multi_board=multi
        )
        c_rep_path = _resolve_board_file(args.candidate_report, board, (".route.json",), multi_board=multi) or _resolve_board_file(
            args.candidate_artifacts, board, (".route.json",), multi_board=multi
        )
        if b_rep_path:
            art["baseline_report"] = _load_json(b_rep_path)
            wmeta["baseline_route_report_path"] = b_rep_path
        if c_rep_path:
            art["candidate_report"] = _load_json(c_rep_path)
            wmeta["candidate_route_report_path"] = c_rep_path

        b_tr_path = _resolve_board_file(args.baseline_trace, board, (".trace.json",), multi_board=multi) or _resolve_board_file(
            args.baseline_artifacts, board, (".trace.json",), multi_board=multi
        )
        c_tr_path = _resolve_board_file(args.candidate_trace, board, (".trace.json",), multi_board=multi) or _resolve_board_file(
            args.candidate_artifacts, board, (".trace.json",), multi_board=multi
        )
        if b_tr_path:
            art["baseline_trace"] = _load_json(b_tr_path)
        if c_tr_path:
            art["candidate_trace"] = _load_json(c_tr_path)

        b_ses_path = _resolve_board_file(args.baseline_ses, board, (".ses",), multi_board=multi) or _resolve_board_file(
            args.baseline_artifacts, board, (".ses",), multi_board=multi
        )
        c_ses_path = _resolve_board_file(args.candidate_ses, board, (".ses",), multi_board=multi) or _resolve_board_file(
            args.candidate_artifacts, board, (".ses",), multi_board=multi
        )
        if b_ses_path:
            art["baseline_ses"] = _load_text(b_ses_path)
            wmeta["baseline_session_path"] = b_ses_path
        if c_ses_path:
            art["candidate_ses"] = _load_text(c_ses_path)
            wmeta["candidate_session_path"] = c_ses_path

        b_drc_path = _resolve_board_file(args.baseline_drc, board, (".routed.drc.json", ".drc.json"), multi_board=multi) or _resolve_board_file(
            args.baseline_artifacts, board, (".routed.drc.json", ".drc.json"), multi_board=multi
        )
        c_drc_path = _resolve_board_file(args.candidate_drc, board, (".routed.drc.json", ".drc.json"), multi_board=multi) or _resolve_board_file(
            args.candidate_artifacts, board, (".routed.drc.json", ".drc.json"), multi_board=multi
        )
        if b_drc_path:
            art["baseline_drc"] = _load_json(b_drc_path)
            wmeta["baseline_drc_path"] = b_drc_path
        if c_drc_path:
            art["candidate_drc"] = _load_json(c_drc_path)
            wmeta["candidate_drc_path"] = c_drc_path

        dsn_path = _resolve_board_file(args.dsn, board, (".dsn",), multi_board=multi) or _resolve_board_file(
            args.baseline_artifacts, board, (".dsn",), multi_board=multi
        ) or _resolve_board_file(args.candidate_artifacts, board, (".dsn",), multi_board=multi)
        if dsn_path:
            art["dsn_text"] = _load_text(dsn_path)

        b_pcb = _resolve_board_file(args.baseline_artifacts, board, (".routed.kicad_pcb", ".kicad_pcb"), multi_board=multi)
        c_pcb = _resolve_board_file(args.candidate_artifacts, board, (".routed.kicad_pcb", ".kicad_pcb"), multi_board=multi)
        if b_pcb:
            wmeta["baseline_board_path"] = b_pcb
        if c_pcb:
            wmeta["candidate_board_path"] = c_pcb
        if args.board_revision:
            wmeta["board_revision"] = args.board_revision

        if wmeta:
            art["witnesses_meta"] = wmeta
        if art:
            out[board] = art
    return out


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("baseline", help="Baseline connectivity_score JSON (single board or corpus)")
    parser.add_argument("candidate", help="Candidate connectivity_score JSON (single board or corpus)")
    parser.add_argument("--baseline-label", default="baseline", help="Display label for baseline arm")
    parser.add_argument("--candidate-label", default="candidate", help="Display label for candidate arm")
    parser.add_argument("--baseline-artifacts", help="Optional directory containing baseline <board>.* artifacts")
    parser.add_argument("--candidate-artifacts", help="Optional directory containing candidate <board>.* artifacts")
    parser.add_argument("--baseline-report", help="Optional baseline .route.json file or directory")
    parser.add_argument("--candidate-report", help="Optional candidate .route.json file or directory")
    parser.add_argument("--baseline-trace", help="Optional baseline .trace.json file or directory")
    parser.add_argument("--candidate-trace", help="Optional candidate .trace.json file or directory")
    parser.add_argument("--baseline-ses", help="Optional baseline .ses file or directory")
    parser.add_argument("--candidate-ses", help="Optional candidate .ses file or directory")
    parser.add_argument("--baseline-drc", help="Optional baseline DRC JSON file or directory")
    parser.add_argument("--candidate-drc", help="Optional candidate DRC JSON file or directory")
    parser.add_argument("--dsn", help="Optional .dsn file or directory (for net-index resolution)")
    parser.add_argument("--board-revision", help="Optional board revision string stored on witnesses")
    parser.add_argument("--design-intent", help="Optional design intent JSON (kept separate from measured output)")
    parser.add_argument("--accepted-floors", help="Optional accepted floors/trades JSON (kept separate from measured output)")
    parser.add_argument("--json", dest="json_out", help="Write versioned JSON report to PATH (or '-' for stdout)")
    parser.add_argument("--md", "--markdown", dest="md_out", help="Write Markdown report to PATH (or '-' for stdout)")
    parser.add_argument(
        "--fail-on-floor-violation",
        action="store_true",
        help="Exit 1 if accepted_floors evaluation reports a floor violation",
    )
    args = parser.parse_args(argv)

    try:
        base_data = _load_json(args.baseline)
        cand_data = _load_json(args.candidate)
        intent_data = _load_json(args.design_intent) if args.design_intent else None
        floors_data = _load_json(args.accepted_floors) if args.accepted_floors else None
        _, b_map = _normalize_arm_boards(base_data)
        _, c_map = _normalize_arm_boards(cand_data)
        common_boards = sorted(set(b_map) & set(c_map))
        artifacts = _collect_cli_artifacts(common_boards, args)
        report = compare_corpus(
            base_data,
            cand_data,
            baseline_label=args.baseline_label,
            candidate_label=args.candidate_label,
            board_artifacts=artifacts,
            design_intent=intent_data,
            accepted_floors=floors_data,
        )
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    if args.json_out:
        rendered_json = json.dumps(report, indent=2) + "\n"
        if args.json_out == "-":
            sys.stdout.write(rendered_json)
        else:
            with open(args.json_out, "w", encoding="utf-8") as f:
                f.write(rendered_json)

    if args.md_out or not args.json_out:
        rendered_md = format_markdown(report) + "\n"
        if args.md_out and args.md_out != "-":
            with open(args.md_out, "w", encoding="utf-8") as f:
                f.write(rendered_md)
        else:
            sys.stdout.write(rendered_md)

    if args.fail_on_floor_violation and report["accepted_floors"]["provided"]:
        if not report["accepted_floors"]["evaluation"]["all_floors_met"]:
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
