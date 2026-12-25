#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Read-only local KiCad design query CLI and stdio JSON-RPC 2.0 MCP server (plan item 409).

Reads a local KiCad project folder (.kicad_pcb, companion .kicad_sch, .kicad_pro, .kicad_dru,
and optional audit, review, DRC, or ERC JSON files) with zero network sockets and zero writes
to project files.

All six operations are deterministic and echo exact input file SHA-256 digests:
  1. read_schematic: live schematic connectivity via kicad-cli sch export netlist
  2. read_pcb: exact board outline dimensions, copper layers, focused ref/net copper, and
     stale zone fill detection
  3. query_design: root-path S-expression queries with depth 0..5 and opaque pagination cursor
  4. get_checks: explicit check coverage, waived rules, and unchecked limits
  5. verify_claims: bounded claim check (confirmed, refuted, unknown) with object evidence
  6. board_summary_md: deterministic Markdown board summary with hashes

Usage:
  python3 tools/design_query_mcp.py --project DIR read_pcb [--ref U1 | --net GND]
  python3 tools/design_query_mcp.py --project DIR read_schematic [--ref U1 | --net GND]
  python3 tools/design_query_mcp.py --project DIR query_design --path kicad_pcb zone --depth 2
  python3 tools/design_query_mcp.py --project DIR get_checks [--audit-json FILE]
  python3 tools/design_query_mcp.py --project DIR verify_claims --claims CLAIMS.json
  python3 tools/design_query_mcp.py --project DIR board_summary_md [--raw]
  python3 tools/design_query_mcp.py --project DIR serve-mcp
"""
import argparse
import base64
from collections import Counter, defaultdict
import hashlib
import json
import math
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import review_record as rr  # noqa: E402

SCHEMA_NAME = "hyperroute-design-query"
SCHEMA_VERSION = 1
MCP_PROTOCOL_VERSION = "2025-11-25"
MCP_SERVER_NAME = "hyperroute-design-query"
MCP_SERVER_SCHEMA_REV = "1"

DEFAULT_LIMIT = 100
MAX_LIMIT = 500
DEFAULT_QUERY_LIMIT = 20
MAX_QUERY_LIMIT = 100
MAX_QUERY_DEPTH = 5
MAX_QUERY_CHILDREN = 200
MAX_PEERS_PER_PIN = 50
MAX_CLAIMS = 50
MAX_HINTS = 5
MAX_TEXT_LEN = 512
NETLIST_TIMEOUT_S = 60

_CTRL_RE = re.compile(r"[\x00-\x1f\x7f]")


class DesignQueryError(Exception):
    """Input, path boundary, or query parameter error."""

    def __init__(self, code, message):
        super().__init__(message)
        self.code = code
        self.message = message


def _clean_zero(val):
    return 0.0 if val == 0 else val


def _round4(val):
    return _clean_zero(round(float(val), 4))


def _sanitize_text(text, max_len=MAX_TEXT_LEN):
    """Treat board text as untrusted data: remove control bytes and bound length."""
    cleaned = _CTRL_RE.sub(" ", str(text or "")).strip()
    if len(cleaned) > max_len:
        return cleaned[: max_len - 3] + "..."
    return cleaned


def _md_escape(text, max_len=MAX_TEXT_LEN):
    """Escape untrusted text for safe Markdown tables and headings."""
    cleaned = _sanitize_text(text, max_len=max_len)
    for old, new in (
        ("\\", "\\\\"),
        ("`", "\\`"),
        ("|", "\\|"),
        ("<", "&lt;"),
        (">", "&gt;"),
        ("[", "\\["),
        ("]", "\\]"),
    ):
        cleaned = cleaned.replace(old, new)
    return cleaned


def _sanitize_paths(text, paths_to_hide=()):
    """Remove local directory prefixes from tool error output."""
    out = str(text or "")
    for p in paths_to_hide:
        if not p:
            continue
        for variant in {p, p.replace("\\", "/"), p.replace("/", "\\")}:
            if variant:
                out = out.replace(variant, "<project>")
    return _sanitize_text(out, max_len=400)


def canonical_json(obj, indent=None):
    """Deterministic UTF-8 JSON with sorted keys and no NaN values."""
    if indent is None:
        return json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=False, allow_nan=False)
    return json.dumps(obj, sort_keys=True, indent=indent, ensure_ascii=False, allow_nan=False) + "\n"


def _sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _manifest_digest(input_files):
    pairs = [[entry["name"], entry["sha256"]] for entry in input_files]
    payload = json.dumps(pairs, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    return hashlib.sha256(payload).hexdigest()


def _safe_rel_path(root_dir, target_path, *, allow_outside=False):
    """Resolve `target_path` inside `root_dir`, rejecting traversal unless explicitly allowed."""
    if not target_path or "\x00" in str(target_path):
        raise DesignQueryError("invalid_path", "Path must be a non-empty string without NUL bytes.")
    root_real = os.path.realpath(root_dir)
    if os.path.isabs(target_path):
        cand = os.path.realpath(target_path)
    else:
        cand = os.path.realpath(os.path.join(root_real, target_path))
    inside = False
    try:
        inside = os.path.commonpath([root_real, cand]) == root_real
    except ValueError:
        inside = False
    if not inside and not allow_outside:
        raise DesignQueryError("path_outside_project", "Requested file path is outside the project folder.")
    if not os.path.isfile(cand):
        raise DesignQueryError("file_not_found", f"File not found: {os.path.basename(str(target_path))}.")
    rel = os.path.relpath(cand, root_real).replace("\\", "/") if inside else os.path.basename(cand)
    return cand, rel


def _clamp_int(value, name, lo, hi, default):
    if value is None:
        return default
    if isinstance(value, bool) or not isinstance(value, int):
        raise DesignQueryError("invalid_argument", f"Parameter '{name}' must be an integer.")
    if value < lo or value > hi:
        raise DesignQueryError("invalid_argument", f"Parameter '{name}' must be in range {lo}..{hi}.")
    return value


# ---------------------------------------------------------------------------
# Name resolution and nearest-name hints
# ---------------------------------------------------------------------------

def _net_leaf(name):
    """Return the trailing hierarchical segment of a KiCad net name."""
    text = str(name or "").strip("/")
    if not text:
        return ""
    return text.rsplit("/", 1)[-1]


def _edit_distance(a, b, max_dist=6):
    """Bounded Levenshtein distance for deterministic nearest-name hints."""
    if a == b:
        return 0
    if abs(len(a) - len(b)) > max_dist:
        return max_dist + 1
    prev = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        curr = [i] + [0] * len(b)
        row_min = i
        for j, cb in enumerate(b, 1):
            cost = 0 if ca == cb else 1
            val = min(prev[j] + 1, curr[j - 1] + 1, prev[j - 1] + cost)
            curr[j] = val
            if val < row_min:
                row_min = val
        if row_min > max_dist:
            return max_dist + 1
        prev = curr
    return prev[-1]


def _nearest_hints(query, candidates, limit=MAX_HINTS):
    """Return deterministic nearest-name hints for a missed ref or net lookup."""
    q = str(query or "").strip()
    ql = q.lower()
    q_leaf = _net_leaf(q).lower()
    scored = []
    for cand in sorted(set(candidates)):
        cl = cand.lower()
        c_leaf = _net_leaf(cand).lower()
        if not cl:
            continue
        if cl == ql or (q_leaf and c_leaf == q_leaf):
            score = (0, 0, cand)
        elif ql and (cl.startswith(ql) or c_leaf.startswith(q_leaf)):
            score = (1, abs(len(cl) - len(ql)), cand)
        elif ql and (ql in cl or (q_leaf and q_leaf in c_leaf)):
            score = (2, abs(len(cl) - len(ql)), cand)
        else:
            d1 = _edit_distance(ql, cl, max_dist=5)
            d2 = _edit_distance(q_leaf, c_leaf, max_dist=5) if q_leaf else 6
            dist = min(d1, d2)
            if dist <= 5:
                score = (3, dist, cand)
            else:
                continue
        scored.append(score)
    scored.sort()
    return [item[2] for item in scored[:limit]]


def _resolve_net_name(query, net_names):
    """Resolve an exact net name or an unambiguous hierarchical leaf spelling.

    Returns (status, resolved_name, matches_or_hints):
      - ("exact", name, [name])
      - ("unambiguous_leaf", name, [name])
      - ("ambiguous", None, sorted_matches)
      - ("not_found", None, nearest_hints)
    """
    names = sorted(set(net_names))
    if query in names:
        return "exact", query, [query]
    plain = kr.plain_net_name(query)
    if plain in names:
        return "exact", plain, [plain]
    stripped = str(query or "").strip("/")
    leaf_matches = []
    for name in names:
        if name.strip("/") == stripped:
            leaf_matches.append(name)
        elif _net_leaf(name) == stripped:
            leaf_matches.append(name)
    leaf_matches = sorted(set(leaf_matches))
    if len(leaf_matches) == 1:
        return "unambiguous_leaf", leaf_matches[0], leaf_matches
    if len(leaf_matches) > 1:
        return "ambiguous", None, leaf_matches
    return "not_found", None, _nearest_hints(query, names)


# ---------------------------------------------------------------------------
# Geometry: polygon area, exact multi-polygon outline, stale zone fill check
# ---------------------------------------------------------------------------

def _polygon_area_mm2(ring_nm):
    """Absolute area in mm^2 of a polygon ring in nm."""
    if len(ring_nm) < 3:
        return 0.0
    total = 0.0
    for (x1, y1), (x2, y2) in zip(ring_nm, ring_nm[1:] + ring_nm[:1]):
        total += float(x1) * float(y2) - float(x2) * float(y1)
    return abs(total) * 0.5 / 1e12


def _board_outline_summary(board):
    """Exact board dimensions from kicad_noswig's Edge.Cuts outline reader."""
    outers = board["outers"]
    holes = board["holes"]
    skipped = list(board["outline_skipped"])
    gaps = list(board["outline_gaps"])

    warnings = []
    warn = ns.outline_warning(skipped)
    if warn:
        warnings.append(warn)
    if gaps:
        warnings.append(f"{len(gaps)} open Edge.Cuts chain(s) detected; outline is not closed.")
    if not outers:
        warnings.append("No closed Edge.Cuts board outline found.")

    polygons = []
    total_outer_area = 0.0
    for ring in outers:
        box = ns._bbox_of_polys([ring])
        if box is None:
            continue
        area = _polygon_area_mm2(ring)
        total_outer_area += area
        polygons.append({
            "bbox_mm": {
                "min_x": _round4(box[0] / 1e6),
                "min_y": _round4(box[1] / 1e6),
                "max_x": _round4(box[2] / 1e6),
                "max_y": _round4(box[3] / 1e6),
            },
            "width_mm": _round4((box[2] - box[0]) / 1e6),
            "height_mm": _round4((box[3] - box[1]) / 1e6),
            "area_mm2": _round4(area),
            "vertex_count": len(ring),
        })
    polygons.sort(key=lambda p: (
        p["bbox_mm"]["min_x"], p["bbox_mm"]["min_y"], p["bbox_mm"]["max_x"], p["bbox_mm"]["max_y"]
    ))

    cutout_area = sum(_polygon_area_mm2(h) for h in holes)
    overall_box = ns._bbox_of_polys(outers) if outers else None
    if overall_box is not None:
        width_mm = _round4((overall_box[2] - overall_box[0]) / 1e6)
        height_mm = _round4((overall_box[3] - overall_box[1]) / 1e6)
        bbox_mm = {
            "min_x": _round4(overall_box[0] / 1e6),
            "min_y": _round4(overall_box[1] / 1e6),
            "max_x": _round4(overall_box[2] / 1e6),
            "max_y": _round4(overall_box[3] / 1e6),
        }
    else:
        width_mm = None
        height_mm = None
        bbox_mm = None

    return {
        "complete": bool(outers) and not skipped and not gaps,
        "width_mm": width_mm,
        "height_mm": height_mm,
        "area_mm2": _round4(max(0.0, total_outer_area - cutout_area)) if outers else None,
        "bbox_mm": bbox_mm,
        "outer_polygon_count": len(polygons),
        "cutout_count": len(holes),
        "polygons": polygons,
        "warnings": warnings,
    }


def _parse_stackup(root):
    """Extract board thickness and physical stackup plies from (general ...) and (setup (stackup ...))."""
    general = root.find("general")
    thick_node = general.find("thickness") if general is not None else None
    thickness_mm = _round4(thick_node.num(1)) if thick_node is not None else None

    setup = root.find("setup")
    stackup_node = setup.find("stackup") if setup is not None else None
    plies = []
    copper_finish = None
    if stackup_node is not None:
        cf = stackup_node.find("copper_finish")
        if cf is not None and len(cf.items) >= 2:
            copper_finish = _sanitize_text(cf.atom(1))
        for item in stackup_node.find_all("layer"):
            lname = _sanitize_text(item.atom(1))
            ltype = item.find("type")
            lthick = item.find("thickness")
            lmat = item.find("material")
            leps = item.find("epsilon_r")
            lloss = item.find("loss_tangent")
            lcol = item.find("color")
            plies.append({
                "name": lname,
                "type": _sanitize_text(ltype.atom(1)) if ltype is not None else None,
                "thickness_mm": _round4(lthick.num(1)) if lthick is not None else None,
                "material": _sanitize_text(lmat.atom(1)) if lmat is not None else None,
                "epsilon_r": _round4(leps.num(1)) if leps is not None else None,
                "loss_tangent": _round4(lloss.num(1)) if lloss is not None else None,
                "color": _sanitize_text(lcol.atom(1)) if lcol is not None else None,
            })
    return {
        "thickness_mm": thickness_mm,
        "copper_finish": copper_finish,
        "has_stackup": bool(plies),
        "plies": plies,
    }


def _zone_is_teardrop(znode):
    name_node = znode.find("name")
    if name_node is not None and name_node.atom(1) == "$teardrop_padvia$":
        return True
    attr = znode.find("attr")
    return attr is not None and attr.find("teardrop") is not None


def _zone_label(znode, idx):
    name_node = znode.find("name")
    if name_node is not None and name_node.atom(1):
        return _sanitize_text(name_node.atom(1))
    uid_node = znode.find("uuid") or znode.find("tstamp")
    if uid_node is not None and uid_node.atom(1):
        return _sanitize_text(uid_node.atom(1))
    return f"zone_{idx + 1}"


def _node_yes(node):
    return node is not None and (len(node.items) < 2 or node.atom(1) == "yes")


def _via_span_layers(via, copper_canonical):
    """Return physical copper layers spanned by `via`."""
    raw = list(via.get("layers") or [])
    if len(raw) >= 2 and raw[0] in copper_canonical and raw[1] in copper_canonical:
        i0 = copper_canonical.index(raw[0])
        i1 = copper_canonical.index(raw[1])
        lo, hi = (i0, i1) if i0 <= i1 else (i1, i0)
        return copper_canonical[lo : hi + 1]
    expanded = [l for l in ns._expand_layers(raw, copper_canonical) if l in copper_canonical]
    if expanded:
        return [l for l in copper_canonical if l in expanded]
    return list(copper_canonical)


def _footprint_ties(fp_node):
    """Read (net_tie_pad_groups ...) on a footprint."""
    groups = []
    node = fp_node.find("net_tie_pad_groups")
    if node is None:
        return groups
    for item in node.items[1:]:
        if item.is_list:
            continue
        pads = {p.strip() for p in item.value.split(",") if p.strip()}
        if pads:
            groups.append({"pads": pads, "nets": set()})
    return groups


def _is_dnp_footprint(fp_node):
    """Check KiCad 8/9/10 footprint (attr ... dnp) or (dnp yes)."""
    if _node_yes(fp_node.find("dnp")):
        return True
    attr = fp_node.find("attr")
    if attr is not None:
        for item in attr.items[1:]:
            if not item.is_list and item.value == "dnp":
                return True
    return False


def _drill_diam_nm(shape):
    """Return circular or major-axis drill diameter in nm from a kicad_noswig pad shape."""
    d = shape.get("drill_nm", 0)
    if isinstance(d, (tuple, list)):
        return max(int(v) for v in d) if d else 0
    return int(d or 0)


def _check_zone_fills(board):
    """Analyze copper zones for missing saved fills and stale foreign-copper contacts (item 325).

    Uses kicad_noswig's exact copper contact rules in nanometres. Respects footprint net-tie pad
    groups and removable unused annular rings.
    """
    copper_canonical = board["copper_canonical"]
    copper_set = set(copper_canonical)
    outer_layers = set()
    if copper_canonical:
        outer_layers.add(copper_canonical[0])
        outer_layers.add(copper_canonical[-1])

    zone_entries = []
    targets = []  # (entry_idx, layer, net, fill_obj, bbox, ring)
    active_layers = set()

    for zi, z in enumerate(board["zones"]):
        if z["is_rule_area"] or z["is_temp_keepout"]:
            continue
        znode = z["node"]
        if _zone_is_teardrop(znode):
            continue
        zname = _zone_label(znode, zi)
        uid_n = znode.find("uuid") or znode.find("tstamp")
        zuid = _sanitize_text(uid_n.atom(1)) if uid_n is not None else ""
        prio_n = znode.find("priority")
        priority = int(prio_n.num(1, 0)) if prio_n is not None else 0
        zlayers = [l for l in z["layers"] if l in copper_set]
        net = kr.plain_net_name(z["net"]) if z["net"] else ""

        filled_by_layer = defaultdict(list)
        for flayer, ring in z["filled_polygons"]:
            if flayer in copper_set and len(ring) >= 3:
                filled_by_layer[flayer].append(ring)

        filled_layers = [l for l in copper_canonical if l in filled_by_layer]
        unfilled_layers = [l for l in zlayers if l not in filled_by_layer] if len(z["outline"]) >= 3 else []
        filled_area = sum(_polygon_area_mm2(r) for rings in filled_by_layer.values() for r in rings)

        entry = {
            "zone_index": zi,
            "name": zname,
            "uuid": zuid,
            "net": net,
            "priority": priority,
            "layers": zlayers,
            "filled_layers": filled_layers,
            "unfilled_layers": unfilled_layers,
            "filled_polygon_count": sum(len(rings) for rings in filled_by_layer.values()),
            "filled_area_mm2": _round4(filled_area),
            "fill_status": "filled" if (filled_layers and not unfilled_layers) else "unfilled",
            "stale_findings": [],
        }
        entry_idx = len(zone_entries)
        zone_entries.append(entry)

        for flayer, rings in filled_by_layer.items():
            active_layers.add(flayer)
            for ring in rings:
                box = ns._bbox_of_polys([ring])
                if box is None:
                    continue
                targets.append((entry_idx, flayer, net, ns._Fill(ring), box, ring))

    if targets:
        # Collect foreign copper objects on active layers.
        copper_by_layer = defaultdict(list)
        all_ties = []

        for tr in board["tracks"]:
            layer = tr["layer"]
            if layer not in active_layers or tr["width_nm"] <= 0:
                continue
            net = kr.plain_net_name(tr["net"]) if tr["net"] else ""
            kind, shape = ns._track_copper(tr)
            if kind == "arc":
                r = shape.r
                pts = shape.chords
                xs = [p[0] for p in pts]
                ys = [p[1] for p in pts]
                box = (min(xs) - r, min(ys) - r, max(xs) + r, max(ys) + r)
                hit_pt = (shape.start[0], shape.start[1])
                obj_kind = "arc"
            else:
                (x1, y1), (x2, y2), r = shape
                box = (min(x1, x2) - r, min(y1, y2) - r, max(x1, x2) + r, max(y1, y2) + r)
                hit_pt = (x1, y1)
                obj_kind = "track"
            copper_by_layer[layer].append({
                "kind": obj_kind,
                "net": net,
                "label": f"{obj_kind} on net {net}" if net else f"{obj_kind} (no net)",
                "copper_kind": kind,
                "copper_shape": shape,
                "box": box,
                "hit_nm": hit_pt,
                "zone_index": -1,
                "ties": (),
            })

        for fp in board["footprints"]:
            fp_ties = _footprint_ties(fp["node"])
            first_tie = len(all_ties)
            all_ties.extend(fp_ties)
            for pad in fp["pads"]:
                if pad["type"] == "np_thru_hole" or not pad["cu_layers"]:
                    continue
                net = kr.plain_net_name(pad["net"]) if pad["net"] else ""
                pnode = pad["node"]
                has_padstack = pnode.find("padstack") is not None
                removable = _node_yes(pnode.find("remove_unused_layers"))
                keep_ends = _node_yes(pnode.find("keep_end_layers"))

                pad_tie_idxs = []
                for t_idx in range(first_tie, len(all_ties)):
                    if pad["number"] in all_ties[t_idx]["pads"]:
                        if net:
                            all_ties[t_idx]["nets"].add(net)
                        pad_tie_idxs.append(t_idx)

                shape = pad["shape"]
                parts = shape.get("parts") or []
                pbox = shape.get("bbox")
                drill_nm = _drill_diam_nm(shape)
                px, py = pad["pos_nm"]
                ref = _sanitize_text(pad["ref"] or fp["ref"])
                label = f"pad {ref}-{_sanitize_text(pad['number'])}" + (f" on net {net}" if net else " (no net)")

                for layer in pad["cu_layers"]:
                    if layer not in active_layers:
                        continue
                    use_drill_only = has_padstack or (removable and not (keep_ends and layer in outer_layers))
                    if use_drill_only:
                        if drill_nm <= 0:
                            continue
                        r = drill_nm / 2.0
                        copper_by_layer[layer].append({
                            "kind": "pad",
                            "net": net,
                            "label": label,
                            "copper_kind": "round",
                            "copper_shape": ((px, py), (px, py), r),
                            "box": (px - r, py - r, px + r, py + r),
                            "hit_nm": (px, py),
                            "zone_index": -1,
                            "ties": tuple(pad_tie_idxs),
                        })
                    elif parts and pbox is not None:
                        copper_by_layer[layer].append({
                            "kind": "pad",
                            "net": net,
                            "label": label,
                            "copper_kind": "parts",
                            "copper_shape": parts,
                            "box": pbox,
                            "hit_nm": (px, py),
                            "zone_index": -1,
                            "ties": tuple(pad_tie_idxs),
                        })

        for via in board["vias"]:
            vnode = via["node"]
            span = _via_span_layers(via, copper_canonical)
            has_padstack = vnode.find("padstack") is not None
            removable = _node_yes(vnode.find("remove_unused_layers"))
            keep_ends = _node_yes(vnode.find("keep_end_layers"))
            net = kr.plain_net_name(via["net"]) if via["net"] else ""
            vx, vy = via["pos_nm"]
            for layer in span:
                if layer not in active_layers:
                    continue
                is_end = bool(span) and (layer == span[0] or layer == span[-1])
                use_drill_only = has_padstack or (removable and not (keep_ends and is_end))
                diam = via["drill_nm"] if use_drill_only else via["size_nm"]
                if diam <= 0:
                    continue
                r = diam / 2.0
                copper_by_layer[layer].append({
                    "kind": "via",
                    "net": net,
                    "label": f"via on net {net}" if net else "via (no net)",
                    "copper_kind": "round",
                    "copper_shape": ((vx, vy), (vx, vy), r),
                    "box": (vx - r, vy - r, vx + r, vy + r),
                    "hit_nm": (vx, vy),
                    "zone_index": -1,
                    "ties": (),
                })

        for entry_idx, flayer, net, fill_obj, box, ring in targets:
            entry = zone_entries[entry_idx]
            copper_by_layer[flayer].append({
                "kind": "zone",
                "net": net,
                "label": f"zone '{entry['name']}'" + (f" (net {net})" if net else ""),
                "copper_kind": "fill",
                "copper_shape": fill_obj,
                "box": box,
                "hit_nm": ring[0],
                "zone_index": entry["zone_index"],
                "ties": (),
            })

        def _is_foreign(fill_net, fill_zone_idx, item):
            if item["zone_index"] >= 0 and item["zone_index"] == fill_zone_idx:
                return False
            if fill_net and item["net"] == fill_net:
                return False
            if fill_net and item["ties"]:
                for t_idx in item["ties"]:
                    if fill_net in all_ties[t_idx]["nets"]:
                        return False
            return True

        for entry_idx, flayer, net, fill_obj, box, _ring in targets:
            entry = zone_entries[entry_idx]
            zi = entry["zone_index"]
            seen_keys = set()
            for item in copper_by_layer.get(flayer, ()):
                if not ns._boxes_overlap_nm(box, item["box"]):
                    continue
                if not _is_foreign(net, zi, item):
                    continue
                if ns._copper_meets("fill", fill_obj, item["copper_kind"], item["copper_shape"]):
                    key = (flayer, item["kind"], item["label"], item["net"])
                    if key in seen_keys:
                        continue
                    seen_keys.add(key)
                    entry["stale_findings"].append({
                        "layer": flayer,
                        "other_kind": item["kind"],
                        "other_object": item["label"],
                        "other_net": item["net"],
                        "x_mm": _round4(item["hit_nm"][0] / 1e6),
                        "y_mm": _round4(item["hit_nm"][1] / 1e6),
                    })
            if entry["stale_findings"]:
                entry["stale_findings"].sort(key=lambda s: (
                    s["layer"], s["other_kind"], s["other_object"], s["other_net"], s["x_mm"], s["y_mm"]
                ))
                entry["fill_status"] = "stale"

    zone_entries.sort(key=lambda z: (z["net"], z["name"], z["uuid"], z["zone_index"]))
    stale_count = sum(1 for z in zone_entries if z["fill_status"] == "stale")
    unfilled_count = sum(1 for z in zone_entries if z["unfilled_layers"])
    warnings = []
    if stale_count:
        warnings.append(
            f"{stale_count} zone(s) have stale saved fills that touch copper of another net. "
            "Refill all zones in KiCad and save the board."
        )
    if unfilled_count:
        warnings.append(
            f"{unfilled_count} zone(s) have layers without a saved fill. "
            "Refill zones in KiCad if those layers require copper."
        )
    return {
        "zones": zone_entries,
        "stale_zone_count": stale_count,
        "unfilled_zone_count": unfilled_count,
        "stale_fill_warning": " ".join(warnings) if warnings else None,
        "limitation": (
            "Checks saved fills against foreign copper and missing fill layers. "
            "Cannot detect changed clearance rules or fills that shrank without touching another net."
        ),
    }


# ---------------------------------------------------------------------------
# Schematic netlist extraction via live kicad-cli
# ---------------------------------------------------------------------------

def _parse_netlist_sexpr(text):
    """Parse KiCad kicadsexpr netlist into deterministic component and net tables."""
    roots = ns.parse_sexpr(text)
    if not roots or roots[0].head != "export":
        raise ValueError("Netlist output does not start with (export ...).")
    root = roots[0]

    sheets = []
    design = root.find("design")
    if design is not None:
        for sh in design.find_all("sheet"):
            num = sh.find("number")
            name = sh.find("name")
            tb = sh.find("title_block")
            src = tb.find("source") if tb is not None else None
            sheets.append({
                "number": _sanitize_text(num.atom(1)) if num is not None else "",
                "name": _sanitize_text(name.atom(1)) if name is not None else "",
                "source": os.path.basename(_sanitize_text(src.atom(1))) if src is not None else "",
            })
    sheets.sort(key=lambda s: (s["number"], s["name"], s["source"]))

    components = {}
    comps_node = root.find("components")
    if comps_node is not None:
        for comp in comps_node.find_all("comp"):
            ref_n = comp.find("ref")
            ref = _sanitize_text(ref_n.atom(1)) if ref_n is not None else ""
            if not ref:
                continue
            val_n = comp.find("value")
            fp_n = comp.find("footprint")
            lib_n = comp.find("libsource")
            spath_n = comp.find("sheetpath")
            sheet_file = ""
            dnp = False
            for prop in comp.find_all("property"):
                pname = prop.find("name")
                pval = prop.find("value")
                key = pname.atom(1).strip().lower() if pname is not None else ""
                val_s = pval.atom(1).strip() if pval is not None else ""
                if key in ("sheetfile", "sheet file"):
                    sheet_file = os.path.basename(_sanitize_text(val_s))
                elif key == "dnp":
                    dnp = val_s.lower() not in ("", "0", "false", "no")
            if comp.find("dnp") is not None:
                dnp = True
            components[ref] = {
                "ref": ref,
                "value": _sanitize_text(val_n.atom(1)) if val_n is not None else "",
                "footprint": _sanitize_text(fp_n.atom(1)) if fp_n is not None else "",
                "lib": _sanitize_text(lib_n.find("lib").atom(1)) if (lib_n and lib_n.find("lib")) else "",
                "part": _sanitize_text(lib_n.find("part").atom(1)) if (lib_n and lib_n.find("part")) else "",
                "sheet_path": _sanitize_text(spath_n.find("names").atom(1)) if (spath_n and spath_n.find("names")) else "/",
                "sheet_file": sheet_file,
                "dnp": dnp,
                "pins": [],
            }

    nets = {}
    nets_node = root.find("nets")
    if nets_node is not None:
        for net_n in nets_node.find_all("net"):
            name_n = net_n.find("name")
            name = _sanitize_text(name_n.atom(1)) if name_n is not None else ""
            if not name:
                continue
            classes = sorted({
                _sanitize_text(c.atom(1))
                for c in net_n.find_all("class")
                if c.atom(1)
            })
            nodes = []
            for nd in net_n.find_all("node"):
                nref = nd.find("ref")
                npin = nd.find("pin")
                nfn = nd.find("pinfunction")
                ntype = nd.find("pintype")
                ref = _sanitize_text(nref.atom(1)) if nref is not None else ""
                pin = _sanitize_text(npin.atom(1)) if npin is not None else ""
                if not ref:
                    continue
                row = {
                    "ref": ref,
                    "pin": pin,
                    "pin_function": _sanitize_text(nfn.atom(1)) if nfn is not None else "",
                    "pin_type": _sanitize_text(ntype.atom(1)) if ntype is not None else "",
                }
                nodes.append(row)
                if ref in components:
                    components[ref]["pins"].append({
                        "pin": pin,
                        "pin_function": row["pin_function"],
                        "pin_type": row["pin_type"],
                        "net": name,
                    })
            nodes.sort(key=lambda r: (r["ref"], r["pin"], r["pin_function"], r["pin_type"]))
            nets[name] = {
                "name": name,
                "classes": classes,
                "pins": nodes,
            }

    for comp in components.values():
        comp["pins"].sort(key=lambda p: (p["pin"], p["net"], p["pin_function"], p["pin_type"]))

    return {
        "sheets": sheets,
        "components": components,
        "nets": nets,
    }


# ---------------------------------------------------------------------------
# Project workspace wrapper (strictly read-only)
# ---------------------------------------------------------------------------

class DesignProject:
    """Read-only view of one local KiCad project folder and optional check artifacts."""

    def __init__(
        self,
        project_path,
        *,
        board_name=None,
        audit_json=None,
        review_json=None,
        drc_json=None,
        erc_json=None,
        kicad_cli="kicad-cli",
        run_hidden_fn=None,
    ):
        if not project_path:
            raise DesignQueryError("invalid_path", "Project path is required.")
        raw = os.path.abspath(project_path)
        if os.path.isfile(raw):
            if not raw.lower().endswith(".kicad_pcb"):
                raise DesignQueryError("invalid_project", "Project file must be a .kicad_pcb file or a folder.")
            self.board_path = os.path.realpath(raw)
            self.root_dir = os.path.dirname(self.board_path)
        elif os.path.isdir(raw):
            self.root_dir = os.path.realpath(raw)
            self.board_path = self._select_board(board_name)
        else:
            raise DesignQueryError("file_not_found", "Project path does not exist.")

        self.board_stem = os.path.splitext(self.board_path)[0]
        self.board_name = os.path.basename(self.board_stem)
        self.kicad_cli = kicad_cli
        self.run_hidden_fn = run_hidden_fn or kr.run_hidden

        self.explicit_checks = {
            "audit": self._resolve_optional_check(audit_json),
            "review": self._resolve_optional_check(review_json),
            "drc": self._resolve_optional_check(drc_json),
            "erc": self._resolve_optional_check(erc_json),
        }

        self._board_cache = None
        self._zone_cache = None
        self._schematic_schema_cache = None
        self._schematic_cache = None

    def _select_board(self, board_name):
        if board_name:
            cand, _ = _safe_rel_path(self.root_dir, board_name, allow_outside=False)
            if not cand.lower().endswith(".kicad_pcb"):
                raise DesignQueryError("invalid_project", "Selected board must have a .kicad_pcb extension.")
            return cand
        pcbs = sorted(
            f for f in os.listdir(self.root_dir)
            if f.lower().endswith(".kicad_pcb") and os.path.isfile(os.path.join(self.root_dir, f))
        )
        if not pcbs:
            raise DesignQueryError("file_not_found", "No .kicad_pcb file found in project folder.")
        if len(pcbs) == 1:
            return os.path.realpath(os.path.join(self.root_dir, pcbs[0]))
        folder_match = os.path.basename(self.root_dir).lower() + ".kicad_pcb"
        for name in pcbs:
            if name.lower() == folder_match:
                return os.path.realpath(os.path.join(self.root_dir, name))
        raise DesignQueryError(
            "ambiguous_project",
            "Multiple .kicad_pcb files found (" + ", ".join(pcbs) + "); specify --board.",
        )

    def _resolve_optional_check(self, path):
        if not path:
            return None
        cand, rel = _safe_rel_path(self.root_dir, path, allow_outside=True)
        return (cand, rel)

    def schematic_schema(self):
        if self._schematic_schema_cache is None:
            self._schematic_schema_cache = ns.inspect_schematic_schema(self.board_path)
        return self._schematic_schema_cache

    def _discovered_check_files(self, overrides=None):
        """Return {role: (abs_path, safe_name)} for explicit and auto-discovered check JSON files."""
        overrides = overrides or {}
        resolved = {}
        for role in ("review", "audit", "drc", "erc"):
            if overrides.get(role):
                resolved[role] = _safe_rel_path(self.root_dir, overrides[role], allow_outside=False)
            elif self.explicit_checks.get(role):
                resolved[role] = self.explicit_checks[role]
            else:
                # Auto-discover standard sibling files in the project folder only.
                candidates = {
                    "review": (f"{self.board_name}.review.json",),
                    "audit": (f"{self.board_name}.audit.json", "audit.json"),
                    "drc": (f"{self.board_name}.drc.json", f"{self.board_name}.routed.drc.json", "drc.json"),
                    "erc": (f"{self.board_name}.erc.json", "erc.json"),
                }[role]
                for fname in candidates:
                    full = os.path.join(self.root_dir, fname)
                    if os.path.isfile(full):
                        resolved[role] = (os.path.realpath(full), fname)
                        break
        return resolved

    def input_files_metadata(self, extra_files=()):
        """Compute exact SHA-256 digests for all active project input files."""
        entries = {}

        def add(path, role, label=None):
            if not path or not os.path.isfile(path):
                return
            real = os.path.realpath(path)
            if label is None:
                try:
                    if os.path.commonpath([self.root_dir, real]) == self.root_dir:
                        label = os.path.relpath(real, self.root_dir).replace("\\", "/")
                    else:
                        label = os.path.basename(real)
                except ValueError:
                    label = os.path.basename(real)
            entries[(label, role)] = {
                "name": label,
                "role": role,
                "sha256": _sha256_file(real),
            }

        add(self.board_path, "pcb")
        add(self.board_stem + ".kicad_pro", "project")
        add(self.board_stem + ".kicad_dru", "custom_rules")

        sch_info = self.schematic_schema()
        if sch_info["present"]:
            root_sch_rel = sch_info["root_schematic"]
            for sh in sch_info.get("sheets", []):
                rel = sh["file"]
                full = os.path.join(self.root_dir, *rel.split("/"))
                role = "schematic" if rel == root_sch_rel else "schematic_subsheet"
                add(full, role, rel)

        for role, pair in self._discovered_check_files().items():
            add(pair[0], role, pair[1])
        for role, pair in extra_files:
            add(pair[0], role, pair[1])

        ordered = [entries[k] for k in sorted(entries)]
        return ordered, _manifest_digest(ordered)

    def _wrap(self, payload, extra_files=()):
        files, manifest = self.input_files_metadata(extra_files=extra_files)
        out = dict(payload)
        out["schema"] = SCHEMA_NAME
        out["schema_version"] = SCHEMA_VERSION
        out["board"] = _sanitize_text(self.board_name)
        out["input_files"] = files
        out["input_manifest_sha256"] = manifest
        return out

    def load_board(self):
        if self._board_cache is None:
            try:
                with open(self.board_path, encoding="utf-8") as f:
                    text = f.read()
                self._board_cache = ns.parse_board(text, board_path=self.board_path)
            except (OSError, ValueError) as exc:
                raise DesignQueryError("pcb_read_error", _sanitize_paths(str(exc), (self.root_dir,))) from exc
        return self._board_cache

    def load_zones(self):
        if self._zone_cache is None:
            self._zone_cache = _check_zone_fills(self.load_board())
        return self._zone_cache

    def _copy_schematic_sandbox(self, dst_dir, schema):
        """Copy schematic sheets, project file, and local symbol tables into a private folder.

        Running kicad-cli on this private copy prevents KiCad from writing .kicad_prl or
        lock files inside the caller's project folder.
        """
        def copy_rel(rel_path):
            src = os.path.realpath(os.path.join(self.root_dir, *rel_path.split("/")))
            try:
                if os.path.commonpath([self.root_dir, src]) != self.root_dir:
                    return
            except ValueError:
                return
            dst = os.path.join(dst_dir, *rel_path.split("/"))
            if os.path.isfile(src):
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copyfile(src, dst)
            elif os.path.isdir(src) and not os.path.exists(dst):
                shutil.copytree(src, dst)

        for sh in schema.get("sheets", []):
            copy_rel(sh["file"])

        pro_name = self.board_name + ".kicad_pro"
        if os.path.isfile(os.path.join(self.root_dir, pro_name)):
            copy_rel(pro_name)

        for fname in sorted(os.listdir(self.root_dir)):
            if fname.lower().endswith(".kicad_sym") or fname == "sym-lib-table":
                copy_rel(fname)

        sym_table = os.path.join(self.root_dir, "sym-lib-table")
        if os.path.isfile(sym_table):
            try:
                with open(sym_table, encoding="utf-8") as f:
                    roots = ns.parse_sexpr(f.read())
                if roots and roots[0].head == "sym_lib_table":
                    for lib in roots[0].find_all("lib"):
                        uri_n = lib.find("uri")
                        if uri_n is None:
                            continue
                        uri = uri_n.atom(1, "").strip()
                        if uri.startswith("${KIPRJMOD}/"):
                            copy_rel(uri[len("${KIPRJMOD}/") :])
                        elif uri and not os.path.isabs(uri) and not uri.startswith("${"):
                            copy_rel(uri.replace("\\", "/"))
            except (OSError, ValueError):
                pass

    def load_schematic(self):
        """Extract live schematic connectivity via kicad-cli; never guess from a parts list."""
        if self._schematic_cache is not None:
            return self._schematic_cache

        schema = self.schematic_schema()
        if not schema["present"]:
            self._schematic_cache = {
                "available": False,
                "reason": "No companion .kicad_sch file exists next to the board.",
                "refusal_code": "no_schematic",
                "schema": schema,
            }
            return self._schematic_cache

        if schema["refusal_code"]:
            self._schematic_cache = {
                "available": False,
                "reason": _sanitize_paths(schema["detail"], (self.root_dir,)),
                "refusal_code": schema["refusal_code"],
                "schema": schema,
            }
            return self._schematic_cache

        if schema["outside_sheets"]:
            self._schematic_cache = {
                "available": False,
                "reason": "Schematic references sub-sheet(s) outside the project folder: "
                          + ", ".join(_sanitize_text(s) for s in schema["outside_sheets"]),
                "refusal_code": "outside_sheet",
                "schema": schema,
            }
            return self._schematic_cache

        if schema["missing_sheets"]:
            self._schematic_cache = {
                "available": False,
                "reason": "Schematic is missing sub-sheet(s): "
                          + ", ".join(_sanitize_text(s) for s in schema["missing_sheets"]),
                "refusal_code": "missing_sheet",
                "schema": schema,
            }
            return self._schematic_cache

        root_sch_rel = schema["root_schematic"]
        with tempfile.TemporaryDirectory(prefix="hr_dq_net_") as tmp:
            work_dir = os.path.join(tmp, "proj")
            os.makedirs(work_dir, exist_ok=True)
            self._copy_schematic_sandbox(work_dir, schema)
            sandbox_sch = os.path.join(work_dir, *root_sch_rel.split("/"))
            out_net = os.path.join(tmp, "netlist.net")
            cmd = [
                self.kicad_cli,
                "sch",
                "export",
                "netlist",
                "--format",
                "kicadsexpr",
                "--output",
                out_net,
                sandbox_sch,
            ]
            try:
                proc = self.run_hidden_fn(cmd, capture_output=True, text=True, timeout=NETLIST_TIMEOUT_S)
            except FileNotFoundError:
                self._schematic_cache = {
                    "available": False,
                    "reason": "kicad-cli is not available on PATH; cannot export schematic netlist.",
                    "refusal_code": "kicad_cli_unavailable",
                    "schema": schema,
                }
                return self._schematic_cache
            except Exception as exc:
                self._schematic_cache = {
                    "available": False,
                    "reason": f"kicad-cli netlist export failed: {_sanitize_paths(str(exc), (self.root_dir, tmp))}",
                    "refusal_code": "netlist_export_failed",
                    "schema": schema,
                }
                return self._schematic_cache

            if proc.returncode != 0 or not os.path.isfile(out_net):
                err = _sanitize_paths((proc.stderr or proc.stdout or "").strip(), (self.root_dir, tmp))
                self._schematic_cache = {
                    "available": False,
                    "reason": f"kicad-cli netlist export failed (exit {proc.returncode})" + (f": {err}" if err else "."),
                    "refusal_code": "netlist_export_failed",
                    "schema": schema,
                }
                return self._schematic_cache

            try:
                with open(out_net, encoding="utf-8") as f:
                    net_text = f.read()
                parsed = _parse_netlist_sexpr(net_text)
            except (OSError, ValueError) as exc:
                self._schematic_cache = {
                    "available": False,
                    "reason": f"Cannot parse exported netlist: {_sanitize_paths(str(exc), (self.root_dir, tmp))}",
                    "refusal_code": "netlist_parse_failed",
                    "schema": schema,
                }
                return self._schematic_cache

        self._schematic_cache = {
            "available": True,
            "reason": None,
            "refusal_code": None,
            "schema": schema,
            "data": parsed,
        }
        return self._schematic_cache

    # -----------------------------------------------------------------------
    # Operation 1: read_schematic
    # -----------------------------------------------------------------------

    def read_schematic(self, *, ref=None, net=None, limit=DEFAULT_LIMIT, offset=0):
        if ref and net:
            raise DesignQueryError("invalid_argument", "Specify at most one of 'ref' or 'net'.")
        limit = _clamp_int(limit, "limit", 1, MAX_LIMIT, DEFAULT_LIMIT)
        offset = _clamp_int(offset, "offset", 0, 1000000, 0)

        sch = self.load_schematic()
        if not sch["available"]:
            return self._wrap({
                "operation": "read_schematic",
                "status": "unavailable",
                "reason": sch["reason"],
                "refusal_code": sch["refusal_code"],
                "truncated": False,
            })

        data = sch["data"]
        comps = data["components"]
        nets = data["nets"]

        if ref is not None:
            qref = str(ref).strip()
            if qref not in comps:
                return self._wrap({
                    "operation": "read_schematic",
                    "status": "not_found",
                    "mode": "ref",
                    "query": _sanitize_text(qref),
                    "nearest_hints": _nearest_hints(qref, comps.keys()),
                    "truncated": False,
                })
            comp = comps[qref]
            all_pins = comp["pins"]
            page = all_pins[offset : offset + limit]
            truncated = (offset + len(page)) < len(all_pins)
            pins_out = []
            for pin_row in page:
                net_name = pin_row["net"]
                peers_all = [
                    p for p in nets.get(net_name, {}).get("pins", [])
                    if not (p["ref"] == qref and p["pin"] == pin_row["pin"])
                ]
                peers_cut = len(peers_all) > MAX_PEERS_PER_PIN
                if peers_cut:
                    truncated = True
                pins_out.append({
                    "pin": pin_row["pin"],
                    "pin_function": pin_row["pin_function"],
                    "pin_type": pin_row["pin_type"],
                    "net": net_name,
                    "peer_count": len(peers_all),
                    "peers": peers_all[:MAX_PEERS_PER_PIN],
                    "peers_truncated": peers_cut,
                })
            return self._wrap({
                "operation": "read_schematic",
                "status": "ok",
                "mode": "ref",
                "component": {
                    "ref": comp["ref"],
                    "value": comp["value"],
                    "footprint": comp["footprint"],
                    "lib": comp["lib"],
                    "part": comp["part"],
                    "sheet_path": comp["sheet_path"],
                    "sheet_file": comp["sheet_file"],
                    "dnp": comp["dnp"],
                },
                "pin_count": len(all_pins),
                "returned_count": len(pins_out),
                "offset": offset,
                "truncated": truncated,
                "pins": pins_out,
            })

        if net is not None:
            qnet = str(net).strip()
            res_status, resolved, matches = _resolve_net_name(qnet, nets.keys())
            if res_status == "ambiguous":
                return self._wrap({
                    "operation": "read_schematic",
                    "status": "ambiguous",
                    "mode": "net",
                    "query": _sanitize_text(qnet),
                    "matches": matches[:MAX_LIMIT],
                    "truncated": len(matches) > MAX_LIMIT,
                })
            if res_status == "not_found":
                return self._wrap({
                    "operation": "read_schematic",
                    "status": "not_found",
                    "mode": "net",
                    "query": _sanitize_text(qnet),
                    "nearest_hints": matches,
                    "truncated": False,
                })
            net_obj = nets[resolved]
            all_pins = net_obj["pins"]
            page = all_pins[offset : offset + limit]
            pins_out = []
            for p in page:
                comp = comps.get(p["ref"], {})
                pins_out.append({
                    "ref": p["ref"],
                    "pin": p["pin"],
                    "pin_function": p["pin_function"],
                    "pin_type": p["pin_type"],
                    "value": comp.get("value", ""),
                })
            return self._wrap({
                "operation": "read_schematic",
                "status": "ok",
                "mode": "net",
                "net": resolved,
                "resolution": res_status,
                "resolved_from": _sanitize_text(qnet),
                "classes": net_obj["classes"],
                "pin_count": len(all_pins),
                "returned_count": len(pins_out),
                "offset": offset,
                "truncated": (offset + len(page)) < len(all_pins),
                "pins": pins_out,
            })

        # Overview
        comp_names = sorted(comps.keys())
        net_names = sorted(nets.keys())
        comp_page = comp_names[offset : offset + limit]
        net_page = net_names[offset : offset + limit]
        comp_truncated = (offset + len(comp_page)) < len(comp_names)
        net_truncated = (offset + len(net_page)) < len(net_names)
        return self._wrap({
            "operation": "read_schematic",
            "status": "ok",
            "mode": "overview",
            "sheets": data["sheets"],
            "component_count": len(comp_names),
            "net_count": len(net_names),
            "pin_count": sum(len(n["pins"]) for n in nets.values()),
            "offset": offset,
            "limit": limit,
            "truncated": comp_truncated or net_truncated,
            "components_truncated": comp_truncated,
            "nets_truncated": net_truncated,
            "components": [
                {
                    "ref": comps[r]["ref"],
                    "value": comps[r]["value"],
                    "footprint": comps[r]["footprint"],
                    "sheet_path": comps[r]["sheet_path"],
                    "dnp": comps[r]["dnp"],
                    "pin_count": len(comps[r]["pins"]),
                }
                for r in comp_page
            ],
            "nets": [
                {
                    "name": nets[n]["name"],
                    "pin_count": len(nets[n]["pins"]),
                    "classes": nets[n]["classes"],
                }
                for n in net_page
            ],
        })

    # -----------------------------------------------------------------------
    # Operation 2: read_pcb
    # -----------------------------------------------------------------------

    def _copper_summary_for_net(self, board, zone_report, net_name, *, limit=DEFAULT_LIMIT, offset=0):
        copper_canonical = board["copper_canonical"]
        layer_order = {l: i for i, l in enumerate(copper_canonical)}

        pads = []
        for p in board["pads"]:
            if kr.plain_net_name(p["net"]) == net_name:
                sh = p["shape"]
                pads.append({
                    "ref": _sanitize_text(p["ref"]),
                    "pad": _sanitize_text(p["number"]),
                    "type": _sanitize_text(p["type"]),
                    "layers": list(p["cu_layers"]),
                    "x_mm": _round4(p["pos_nm"][0] / 1e6),
                    "y_mm": _round4(p["pos_nm"][1] / 1e6),
                    "size_mm": [_round4(sh["size_nm"][0] / 1e6), _round4(sh["size_nm"][1] / 1e6)],
                    "drill_mm": _round4(_drill_diam_nm(sh) / 1e6),
                })
        pads.sort(key=lambda r: (r["ref"], r["pad"], r["x_mm"], r["y_mm"]))

        vias = []
        for v in board["vias"]:
            if kr.plain_net_name(v["net"]) == net_name:
                span = _via_span_layers(v, copper_canonical)
                vias.append({
                    "x_mm": _round4(v["pos_nm"][0] / 1e6),
                    "y_mm": _round4(v["pos_nm"][1] / 1e6),
                    "size_mm": _round4(v["size_nm"] / 1e6),
                    "drill_mm": _round4(v["drill_nm"] / 1e6),
                    "layers": list(v["layers"]),
                    "span": span,
                    "locked": bool(v["locked"]),
                })
        vias.sort(key=lambda r: (r["x_mm"], r["y_mm"], r["size_mm"], r["drill_mm"], r["span"]))

        segments = []
        arcs = []
        seg_len_nm = 0.0
        arc_len_nm = 0.0
        layers_used = set()
        for p in pads:
            layers_used.update(p["layers"])
        for v in vias:
            layers_used.update(v["span"])

        for tr in board["tracks"]:
            if kr.plain_net_name(tr["net"]) != net_name:
                continue
            layers_used.add(tr["layer"])
            if tr["kind"] == "segment":
                s, e = tr["start_nm"], tr["end_nm"]
                length = math.hypot(e[0] - s[0], e[1] - s[1])
                seg_len_nm += length
                segments.append({
                    "start_mm": [_round4(s[0] / 1e6), _round4(s[1] / 1e6)],
                    "end_mm": [_round4(e[0] / 1e6), _round4(e[1] / 1e6)],
                    "width_mm": _round4(tr["width_nm"] / 1e6),
                    "layer": tr["layer"],
                    "length_mm": _round4(length / 1e6),
                    "locked": bool(tr["locked"]),
                })
            else:
                s, m, e = tr["start_nm"], tr["mid_nm"], tr["end_nm"]
                length = ns._arc_length_nm(s, m, e)
                arc_len_nm += length
                arcs.append({
                    "start_mm": [_round4(s[0] / 1e6), _round4(s[1] / 1e6)],
                    "mid_mm": [_round4(m[0] / 1e6), _round4(m[1] / 1e6)],
                    "end_mm": [_round4(e[0] / 1e6), _round4(e[1] / 1e6)],
                    "width_mm": _round4(tr["width_nm"] / 1e6),
                    "layer": tr["layer"],
                    "length_mm": _round4(length / 1e6),
                    "locked": bool(tr["locked"]),
                })
        segments.sort(key=lambda r: (r["layer"], r["start_mm"], r["end_mm"], r["width_mm"]))
        arcs.sort(key=lambda r: (r["layer"], r["start_mm"], r["mid_mm"], r["end_mm"], r["width_mm"]))

        net_zones = [z for z in zone_report["zones"] if z["net"] == net_name]
        for z in net_zones:
            layers_used.update(z["filled_layers"])
        stale_zones = [z for z in net_zones if z["fill_status"] == "stale"]
        unfilled_zones = [z for z in net_zones if z["unfilled_layers"]]
        zone_warns = []
        if stale_zones:
            zone_warns.append(
                f"{len(stale_zones)} zone(s) on net {net_name} have stale saved fills touching foreign copper."
            )
        if unfilled_zones:
            zone_warns.append(
                f"{len(unfilled_zones)} zone(s) on net {net_name} have unfilled copper layers."
            )

        pads_page = pads[offset : offset + limit]
        vias_page = vias[offset : offset + limit]
        segs_page = segments[offset : offset + limit]
        arcs_page = arcs[offset : offset + limit]
        truncated = any((
            (offset + len(pads_page)) < len(pads),
            (offset + len(vias_page)) < len(vias),
            (offset + len(segs_page)) < len(segments),
            (offset + len(arcs_page)) < len(arcs),
        ))

        return {
            "net": net_name,
            "pad_count": len(pads),
            "via_count": len(vias),
            "track_count": len(segments),
            "arc_count": len(arcs),
            "track_length_mm": _round4(seg_len_nm / 1e6),
            "arc_length_mm": _round4(arc_len_nm / 1e6),
            "routed_length_mm": _round4((seg_len_nm + arc_len_nm) / 1e6),
            "layers_used": sorted(layers_used, key=lambda l: (layer_order.get(l, len(layer_order)), l)),
            "pads": pads_page,
            "vias": vias_page,
            "tracks": segs_page,
            "arcs": arcs_page,
            "zones": [
                {
                    "name": z["name"],
                    "uuid": z["uuid"],
                    "layers": z["layers"],
                    "filled_layers": z["filled_layers"],
                    "unfilled_layers": z["unfilled_layers"],
                    "filled_polygon_count": z["filled_polygon_count"],
                    "filled_area_mm2": z["filled_area_mm2"],
                    "fill_status": z["fill_status"],
                    "stale_findings": z["stale_findings"],
                }
                for z in net_zones
            ],
            "stale_fill_warning": " ".join(zone_warns) if zone_warns else None,
            "truncated": truncated,
        }

    def read_pcb(self, *, ref=None, net=None, limit=DEFAULT_LIMIT, offset=0):
        if ref and net:
            raise DesignQueryError("invalid_argument", "Specify at most one of 'ref' or 'net'.")
        limit = _clamp_int(limit, "limit", 1, MAX_LIMIT, DEFAULT_LIMIT)
        offset = _clamp_int(offset, "offset", 0, 1000000, 0)

        board = self.load_board()
        zones = self.load_zones()
        outline = _board_outline_summary(board)
        stackup = _parse_stackup(board["root"])
        copper_layers = [
            {
                "name": l["canonical"],
                "id": l["id"],
                "type": l["type"],
                "alias": _sanitize_text(l["dsn_name"]),
            }
            for l in board["copper_layers"]
        ]

        all_refs = sorted({_sanitize_text(fp["ref"]) for fp in board["footprints"] if fp["ref"]})
        all_nets = sorted({
            kr.plain_net_name(n)
            for n in (
                list(board["net_order"])
                + [p["net"] for p in board["pads"]]
                + [t["net"] for t in board["tracks"]]
                + [v["net"] for v in board["vias"]]
                + [z["net"] for z in board["zones"]]
            )
            if n
        })

        if ref is not None:
            qref = str(ref).strip()
            matched_fps = [fp for fp in board["footprints"] if _sanitize_text(fp["ref"]) == qref]
            if not matched_fps:
                return self._wrap({
                    "operation": "read_pcb",
                    "status": "not_found",
                    "mode": "ref",
                    "query": _sanitize_text(qref),
                    "outline": outline,
                    "copper_layers": copper_layers,
                    "nearest_hints": _nearest_hints(qref, all_refs),
                    "truncated": False,
                })
            matched_fps.sort(key=lambda fp: (fp["pos_nm"][0], fp["pos_nm"][1], fp["layer"]))
            fp_out = []
            touched_nets = set()
            for fp in matched_fps:
                uid_n = fp["node"].find("uuid") or fp["node"].find("tstamp")
                pads_out = []
                for p in fp["pads"]:
                    pnet = kr.plain_net_name(p["net"]) if p["net"] else ""
                    if pnet:
                        touched_nets.add(pnet)
                    sh = p["shape"]
                    pads_out.append({
                        "pad": _sanitize_text(p["number"]),
                        "type": _sanitize_text(p["type"]),
                        "net": pnet,
                        "layers": list(p["cu_layers"]),
                        "x_mm": _round4(p["pos_nm"][0] / 1e6),
                        "y_mm": _round4(p["pos_nm"][1] / 1e6),
                        "size_mm": [_round4(sh["size_nm"][0] / 1e6), _round4(sh["size_nm"][1] / 1e6)],
                        "drill_mm": _round4(_drill_diam_nm(sh) / 1e6),
                    })
                pads_out.sort(key=lambda r: (r["pad"], r["x_mm"], r["y_mm"]))
                fp_out.append({
                    "ref": _sanitize_text(fp["ref"]),
                    "value": _sanitize_text(fp["value"]),
                    "footprint": _sanitize_text(fp["lib_id"]),
                    "layer": fp["layer"],
                    "side": "top" if fp["layer"] == "F.Cu" else ("bottom" if fp["layer"] == "B.Cu" else fp["layer"]),
                    "x_mm": _round4(fp["pos_nm"][0] / 1e6),
                    "y_mm": _round4(fp["pos_nm"][1] / 1e6),
                    "rotation_deg": _round4(fp["rot_deg"]),
                    "uuid": _sanitize_text(uid_n.atom(1)) if uid_n is not None else "",
                    "dnp": _is_dnp_footprint(fp["node"]),
                    "pad_count": len(pads_out),
                    "pads": pads_out[:limit],
                    "pads_truncated": len(pads_out) > limit,
                })

            sorted_touched = sorted(touched_nets)
            net_summaries = []
            for n in sorted_touched[:limit]:
                csum = self._copper_summary_for_net(board, zones, n, limit=10, offset=0)
                net_summaries.append({
                    "net": n,
                    "pad_count": csum["pad_count"],
                    "via_count": csum["via_count"],
                    "track_count": csum["track_count"],
                    "arc_count": csum["arc_count"],
                    "routed_length_mm": csum["routed_length_mm"],
                    "layers_used": csum["layers_used"],
                    "zone_count": len(csum["zones"]),
                    "stale_fill_warning": csum["stale_fill_warning"],
                })
            truncated = len(sorted_touched) > limit or any(f["pads_truncated"] for f in fp_out)
            return self._wrap({
                "operation": "read_pcb",
                "status": "ok",
                "mode": "ref",
                "outline": outline,
                "copper_layers": copper_layers,
                "footprints": fp_out,
                "nets": net_summaries,
                "stale_fill_warning": zones["stale_fill_warning"],
                "truncated": truncated,
            })

        if net is not None:
            qnet = str(net).strip()
            res_status, resolved, matches = _resolve_net_name(qnet, all_nets)
            if res_status == "ambiguous":
                return self._wrap({
                    "operation": "read_pcb",
                    "status": "ambiguous",
                    "mode": "net",
                    "query": _sanitize_text(qnet),
                    "outline": outline,
                    "copper_layers": copper_layers,
                    "matches": matches[:MAX_LIMIT],
                    "truncated": len(matches) > MAX_LIMIT,
                })
            if res_status == "not_found":
                return self._wrap({
                    "operation": "read_pcb",
                    "status": "not_found",
                    "mode": "net",
                    "query": _sanitize_text(qnet),
                    "outline": outline,
                    "copper_layers": copper_layers,
                    "nearest_hints": matches,
                    "truncated": False,
                })
            csum = self._copper_summary_for_net(board, zones, resolved, limit=limit, offset=offset)
            return self._wrap({
                "operation": "read_pcb",
                "status": "ok",
                "mode": "net",
                "resolution": res_status,
                "resolved_from": _sanitize_text(qnet),
                "outline": outline,
                "copper_layers": copper_layers,
                "offset": offset,
                "limit": limit,
                **csum,
            })

        # Overview
        seg_count = sum(1 for t in board["tracks"] if t["kind"] == "segment")
        arc_count = sum(1 for t in board["tracks"] if t["kind"] == "arc")
        total_len_nm = sum(
            math.hypot(t["end_nm"][0] - t["start_nm"][0], t["end_nm"][1] - t["start_nm"][1])
            if t["kind"] == "segment"
            else ns._arc_length_nm(t["start_nm"], t["mid_nm"], t["end_nm"])
            for t in board["tracks"]
        )
        fp_page = all_refs[offset : offset + limit]
        net_page = all_nets[offset : offset + limit]
        zone_page = zones["zones"][offset : offset + limit]
        truncated = (
            (offset + len(fp_page)) < len(all_refs)
            or (offset + len(net_page)) < len(all_nets)
            or (offset + len(zone_page)) < len(zones["zones"])
        )
        return self._wrap({
            "operation": "read_pcb",
            "status": "ok",
            "mode": "overview",
            "outline": outline,
            "copper_layers": copper_layers,
            "stackup": stackup,
            "counts": {
                "footprints": len(board["footprints"]),
                "named_references": len(all_refs),
                "pads": len(board["pads"]),
                "nets": len(all_nets),
                "tracks": seg_count,
                "arcs": arc_count,
                "vias": len(board["vias"]),
                "copper_zones": len(zones["zones"]),
            },
            "routed_length_mm": _round4(total_len_nm / 1e6),
            "zones_summary": {
                "total": len(zones["zones"]),
                "stale_zone_count": zones["stale_zone_count"],
                "unfilled_zone_count": zones["unfilled_zone_count"],
                "stale_fill_warning": zones["stale_fill_warning"],
                "limitation": zones["limitation"],
            },
            "zones": [
                {
                    "name": z["name"],
                    "uuid": z["uuid"],
                    "net": z["net"],
                    "layers": z["layers"],
                    "filled_layers": z["filled_layers"],
                    "unfilled_layers": z["unfilled_layers"],
                    "filled_polygon_count": z["filled_polygon_count"],
                    "filled_area_mm2": z["filled_area_mm2"],
                    "fill_status": z["fill_status"],
                    "stale_findings": z["stale_findings"],
                }
                for z in zone_page
            ],
            "references": fp_page,
            "nets": net_page,
            "offset": offset,
            "limit": limit,
            "truncated": truncated,
        })

    # -----------------------------------------------------------------------
    # Operation 3: query_design
    # -----------------------------------------------------------------------

    def _resolve_query_target(self, target):
        key = str(target or "pcb").strip()
        if key == "pcb":
            return self.board_path, os.path.relpath(self.board_path, self.root_dir).replace("\\", "/")
        if key == "schematic":
            sch_path = self.board_stem + ".kicad_sch"
            if not os.path.isfile(sch_path):
                raise DesignQueryError("file_not_found", "No companion .kicad_sch file exists.")
            return os.path.realpath(sch_path), os.path.relpath(sch_path, self.root_dir).replace("\\", "/")
        if key == "dru":
            dru_path = self.board_stem + ".kicad_dru"
            if not os.path.isfile(dru_path):
                raise DesignQueryError("file_not_found", "No companion .kicad_dru file exists.")
            return os.path.realpath(dru_path), os.path.relpath(dru_path, self.root_dir).replace("\\", "/")
        return _safe_rel_path(self.root_dir, key, allow_outside=False)

    @staticmethod
    def _encode_cursor(payload):
        raw = canonical_json(payload).encode("utf-8")
        return base64.urlsafe_b64encode(raw).decode("ascii").rstrip("=")

    @staticmethod
    def _decode_cursor(token):
        if not isinstance(token, str) or not token or len(token) > 1024:
            raise DesignQueryError("invalid_cursor", "Pagination cursor is malformed.")
        pad = "=" * (-len(token) % 4)
        try:
            raw = base64.urlsafe_b64decode((token + pad).encode("ascii"))
            obj = json.loads(raw.decode("utf-8"))
        except Exception as exc:
            raise DesignQueryError("invalid_cursor", "Pagination cursor could not be decoded.") from exc
        if not isinstance(obj, dict) or obj.get("v") != 1:
            raise DesignQueryError("invalid_cursor", "Pagination cursor version is unsupported.")
        return obj

    @staticmethod
    def _project_sexpr(node, depth):
        """Serialize an SExpr node up to `depth` nested levels, tracking truncation."""
        truncated = False
        if not node.is_list:
            return _sanitize_text(node.value), False
        head = _sanitize_text(node.head)
        child_count = max(0, len(node.items) - 1)
        if depth <= 0:
            return {"head": head, "child_count": child_count, "_truncated_depth": child_count > 0}, child_count > 0
        out = [head]
        children = node.items[1:]
        if len(children) > MAX_QUERY_CHILDREN:
            truncated = True
            children = children[:MAX_QUERY_CHILDREN]
        for child in children:
            if not child.is_list:
                out.append(_sanitize_text(child.value))
            elif depth == 1:
                out.append({
                    "_truncated_node": _sanitize_text(child.head),
                    "child_count": max(0, len(child.items) - 1),
                })
                truncated = True
            else:
                sub, sub_trunc = DesignProject._project_sexpr(child, depth - 1)
                out.append(sub)
                if sub_trunc:
                    truncated = True
        if len(node.items) - 1 > MAX_QUERY_CHILDREN:
            out.append({"_truncated_children": (len(node.items) - 1) - MAX_QUERY_CHILDREN})
        return out, truncated

    def query_design(self, *, path, file="pcb", depth=2, limit=DEFAULT_QUERY_LIMIT, cursor=None):
        if not isinstance(path, list) or not path or not all(isinstance(p, str) and p.strip() for p in path):
            raise DesignQueryError("invalid_argument", "Parameter 'path' must be a non-empty list of node names.")
        clean_path = [p.strip() for p in path]
        depth = _clamp_int(depth, "depth", 0, MAX_QUERY_DEPTH, 2)
        limit = _clamp_int(limit, "limit", 1, MAX_QUERY_LIMIT, DEFAULT_QUERY_LIMIT)

        abs_path, rel_path = self._resolve_query_target(file)
        file_sha = _sha256_file(abs_path)

        offset = 0
        if cursor is not None:
            cur = self._decode_cursor(cursor)
            if cur.get("file") != rel_path or cur.get("path") != clean_path or cur.get("depth") != depth:
                raise DesignQueryError("invalid_cursor", "Pagination cursor does not match this query.")
            if cur.get("sha256") != file_sha[:16]:
                raise DesignQueryError("stale_cursor", "Target file changed since the cursor was issued.")
            offset = _clamp_int(cur.get("offset"), "cursor.offset", 0, 10000000, 0)

        try:
            with open(abs_path, encoding="utf-8") as f:
                roots = ns.parse_sexpr(f.read())
        except (OSError, ValueError) as exc:
            raise DesignQueryError("sexpr_parse_error", _sanitize_paths(str(exc), (self.root_dir,))) from exc

        # Match nodes along the exact root path in deterministic document order.
        matches = []

        def walk(nodes, step, trail):
            target_head = clean_path[step]
            for idx, node in enumerate(nodes):
                if not node.is_list or node.head != target_head:
                    continue
                cur_trail = trail + [f"{target_head}[{idx}]"]
                if step == len(clean_path) - 1:
                    matches.append((cur_trail, node))
                else:
                    walk(node.items[1:], step + 1, cur_trail)

        walk(roots, 0, [])

        page = matches[offset : offset + limit]
        has_more = (offset + len(page)) < len(matches)
        next_cursor = None
        if has_more:
            next_cursor = self._encode_cursor({
                "v": 1,
                "file": rel_path,
                "sha256": file_sha[:16],
                "path": clean_path,
                "depth": depth,
                "offset": offset + len(page),
            })

        nodes_out = []
        any_node_truncated = False
        for i, (trail, node) in enumerate(page, start=offset):
            projected, node_trunc = self._project_sexpr(node, depth)
            if node_trunc:
                any_node_truncated = True
            nodes_out.append({
                "index": i,
                "node_path": trail,
                "truncated_depth": node_trunc,
                "sexpr": projected,
            })

        extra = [("query_target", (abs_path, rel_path))]
        return self._wrap({
            "operation": "query_design",
            "status": "ok",
            "file": rel_path,
            "file_sha256": file_sha,
            "path": clean_path,
            "depth": depth,
            "offset": offset,
            "limit": limit,
            "matched_total": len(matches),
            "returned_count": len(nodes_out),
            "has_more": has_more,
            "next_cursor": next_cursor,
            "truncated": has_more or any_node_truncated,
            "nodes": nodes_out,
        }, extra_files=extra)

    # -----------------------------------------------------------------------
    # Operation 4: get_checks
    # -----------------------------------------------------------------------

    def _read_json_check(self, path, role):
        try:
            with open(path, encoding="utf-8") as f:
                data = json.load(f)
        except (OSError, ValueError) as exc:
            return None, f"Cannot read {role} JSON ({os.path.basename(path)}): {_sanitize_paths(str(exc), (self.root_dir,))}"
        if not isinstance(data, dict):
            return None, f"{role} JSON ({os.path.basename(path)}) is not a JSON object."
        return data, None

    def get_checks(self, *, audit_file=None, review_file=None, drc_file=None, erc_file=None, limit=DEFAULT_LIMIT):
        limit = _clamp_int(limit, "limit", 1, MAX_LIMIT, DEFAULT_LIMIT)
        overrides = {
            "audit": audit_file,
            "review": review_file,
            "drc": drc_file,
            "erc": erc_file,
        }
        discovered = self._discovered_check_files(overrides=overrides)
        extra_files = [(role, pair) for role, pair in discovered.items()]

        checks_off = []
        unchecked_limits = set()
        findings = []
        parse_errors = []

        # Ignored custom rules in sibling .kicad_dru are always part of checks_off.
        dru_path = self.board_stem + ".kicad_dru"
        if os.path.isfile(dru_path):
            for rule in rr.custom_rules(dru_path):
                if rule.get("ignored"):
                    checks_off.append({
                        "source": "dru",
                        "key": _sanitize_text(rule["name"]),
                        "description": "Custom rule set to (severity ignore) in .kicad_dru.",
                    })

        drc_stage = {"status": "not_run", "source": None, "violations": None, "errors": None, "warnings": None}
        erc_stage = {"status": "not_run", "source": None, "messages": None, "errors": None, "warnings": None}
        audit_stage = {"status": "not_run", "source": None, "verdict": None, "finding_count": None}

        drc_ran = False
        erc_ran = False
        audit_ran = False

        # 1. Review record JSON (if present) can supply DRC, ERC, and audit sections.
        if "review" in discovered:
            rev_path, rev_rel = discovered["review"]
            rev, err = self._read_json_check(rev_path, "review")
            if err:
                parse_errors.append(err)
            elif rev.get("schema") != rr.SCHEMA_NAME:
                parse_errors.append(f"Review JSON ({rev_rel}) has unexpected schema.")
            else:
                for note in rev.get("not_shown") or []:
                    unchecked_limits.add(_sanitize_text(note))
                for note in (rev.get("rules") or {}).get("not_supported") or []:
                    unchecked_limits.add("Router did not apply rule: " + _sanitize_text(note))

                # DRC from review record
                rdrc = rev.get("drc")
                if isinstance(rdrc, dict) and isinstance(rdrc.get("output"), dict):
                    drc_ran = True
                    out_tot = rdrc["output"]
                    new_v = rdrc.get("new") or []
                    err_count = sum(1 for v in new_v if str(v.get("severity", "error")).lower() == "error")
                    drc_stage = {
                        "status": "fail" if (out_tot.get("violations", 0) > 0 or err_count > 0) else "pass",
                        "source": rev_rel,
                        "violations": int(out_tot.get("violations", 0)),
                        "new_violations": len(new_v),
                        "errors": int(out_tot.get("violations", 0)),
                        "warnings": 0,
                        "types_at_limit": list(out_tot.get("types_at_limit") or []),
                    }
                    for tlim in drc_stage["types_at_limit"]:
                        unchecked_limits.add(f"DRC list for '{_sanitize_text(tlim)}' hit KiCad's item cap.")
                    for c in rdrc.get("checks_off") or []:
                        checks_off.append({
                            "source": "review.drc",
                            "key": _sanitize_text(c.get("key", "")),
                            "description": _sanitize_text(c.get("description", "")),
                        })
                    for v in new_v:
                        findings.append({
                            "id": _sanitize_text(v.get("type", "")),
                            "code": _sanitize_text(v.get("type", "")),
                            "source": "drc",
                            "severity": _sanitize_text(v.get("severity", "error")),
                            "object": _sanitize_text("; ".join(
                                i.get("description", "") for i in (v.get("items") or []) if i.get("description")
                            )),
                            "message": _sanitize_text(v.get("description", "")),
                        })

                # ERC from review record
                rerc = (rev.get("open_pins") or {}).get("erc")
                if isinstance(rerc, dict):
                    if rerc.get("status") == "complete":
                        erc_ran = True
                        erc_msgs = int(rerc.get("messages") or 0)
                        erc_stage = {
                            "status": "fail" if erc_msgs > 0 else "pass",
                            "source": rev_rel,
                            "messages": erc_msgs,
                            "errors": erc_msgs,
                            "warnings": 0,
                            "types": dict(rerc.get("types") or {}),
                        }
                        for key in rerc.get("checks_off") or []:
                            checks_off.append({
                                "source": "review.erc",
                                "key": _sanitize_text(key),
                                "description": "ERC check ignored in project.",
                            })
                        for row in (rev.get("open_pins") or {}).get("pins") or []:
                            for em in row.get("erc") or []:
                                findings.append({
                                    "id": _sanitize_text(em.get("type", "")),
                                    "code": _sanitize_text(em.get("type", "")),
                                    "source": "erc",
                                    "severity": _sanitize_text(em.get("severity", "")),
                                    "object": _sanitize_text(f"{row.get('reference', '')}:{row.get('pin', '')}"),
                                    "message": _sanitize_text(em.get("description", "")),
                                })
                    else:
                        reason = _sanitize_text(rerc.get("reason") or "ERC did not run.")
                        erc_stage = {"status": "not_run", "source": rev_rel, "reason": reason,
                                     "messages": None, "errors": None, "warnings": None}
                        unchecked_limits.add(f"ERC did not run: {reason}")

                # Audit from review record
                raudit = rev.get("audit")
                if isinstance(raudit, dict) and raudit.get("verdict"):
                    audit_ran = True
                    verdict_str = _sanitize_text(raudit.get("verdict"))
                    sections = raudit.get("sections") or []
                    not_checked_sections = []
                    for sec in sections:
                        for nc in sec.get("not_checked") or []:
                            not_checked_sections.append(f"{sec.get('key', '')}.{nc}")
                            unchecked_limits.add(f"Audit section incomplete: {sec.get('key', '')}.{nc}")
                        for fitem in sec.get("findings") or []:
                            fcode = _sanitize_text(
                                fitem.get("code") or fitem.get("rule_id") or fitem.get("kind") or sec.get("key", "")
                            )
                            findings.append({
                                "id": fcode,
                                "code": fcode,
                                "source": "audit",
                                "severity": _sanitize_text(fitem.get("severity", "warning")),
                                "object": _sanitize_text(
                                    fitem.get("object") or fitem.get("net") or fitem.get("reference") or ""
                                ),
                                "message": _sanitize_text(fitem.get("message") or fitem.get("reason") or ""),
                            })
                    # Also register finding_order numbered rows
                    forder = rev.get("finding_order")
                    if isinstance(forder, dict):
                        for row in forder.get("rows") or []:
                            findings.append({
                                "id": f"F{row.get('number')}",
                                "code": _sanitize_text(row.get("code", "")),
                                "source": "audit",
                                "severity": _sanitize_text(row.get("group", "")),
                                "object": _sanitize_text(row.get("object", "")),
                                "message": _sanitize_text(
                                    (row.get("findings") or [{}])[0].get("message", "")
                                ),
                            })
                    audit_stage = {
                        "status": (
                            "fail" if verdict_str in ("fail", "failed", "drc-failed")
                            else ("incomplete" if (verdict_str == "incomplete" or not_checked_sections) else "pass")
                        ),
                        "source": rev_rel,
                        "verdict": verdict_str,
                        "finding_count": sum(int(s.get("finding_count") or 0) for s in sections),
                    }

        # 2. Standalone DRC JSON (overrides review DRC if explicitly provided or review absent)
        if "drc" in discovered:
            drc_path, drc_rel = discovered["drc"]
            drc_data, err = self._read_json_check(drc_path, "drc")
            if err:
                parse_errors.append(err)
                drc_stage = {"status": "error", "source": drc_rel, "reason": err,
                             "violations": None, "errors": None, "warnings": None}
            elif not isinstance(drc_data.get("violations"), list):
                msg = f"DRC JSON ({drc_rel}) lacks a 'violations' array."
                parse_errors.append(msg)
                drc_stage = {"status": "error", "source": drc_rel, "reason": msg,
                             "violations": None, "errors": None, "warnings": None}
            else:
                drc_ran = True
                viols = drc_data.get("violations") or []
                unconn = drc_data.get("unconnected_items") or []
                err_cnt = sum(1 for v in viols if str(v.get("severity", "error")).lower() == "error")
                warn_cnt = sum(1 for v in viols if str(v.get("severity", "")).lower() == "warning")
                type_counts = Counter(str(v.get("type", "")) for v in viols)
                at_limit = sorted(t for t, n in type_counts.items() if n >= rr.DRC_LIMITS.get(t, rr.DRC_LIMIT))
                if len(unconn) >= rr.DRC_LIMITS["unconnected_items"]:
                    at_limit = sorted(set(at_limit) | {"unconnected_items"})
                for tlim in at_limit:
                    unchecked_limits.add(f"DRC list for '{_sanitize_text(tlim)}' hit KiCad's item cap.")
                for c in drc_data.get("ignored_checks") or []:
                    if isinstance(c, dict):
                        checks_off.append({
                            "source": "drc",
                            "key": _sanitize_text(c.get("key", "")),
                            "description": _sanitize_text(c.get("description", "")),
                        })
                    else:
                        checks_off.append({"source": "drc", "key": _sanitize_text(c), "description": ""})
                for v in viols:
                    findings.append({
                        "id": _sanitize_text(v.get("type", "")),
                        "code": _sanitize_text(v.get("type", "")),
                        "source": "drc",
                        "severity": _sanitize_text(v.get("severity", "error")),
                        "object": _sanitize_text("; ".join(
                            i.get("description", "") for i in (v.get("items") or []) if i.get("description")
                        )),
                        "message": _sanitize_text(v.get("description", "")),
                    })
                drc_stage = {
                    "status": "fail" if (err_cnt > 0 or len(unconn) > 0) else ("incomplete" if at_limit else "pass"),
                    "source": drc_rel,
                    "violations": len(viols),
                    "unconnected_items": len(unconn),
                    "errors": err_cnt,
                    "warnings": warn_cnt,
                    "types_at_limit": at_limit,
                }

        # 3. Standalone ERC JSON
        if "erc" in discovered:
            erc_path, erc_rel = discovered["erc"]
            erc_data, err = self._read_json_check(erc_path, "erc")
            if err:
                parse_errors.append(err)
                erc_stage = {"status": "error", "source": erc_rel, "reason": err,
                             "messages": None, "errors": None, "warnings": None}
            elif not isinstance(erc_data.get("sheets"), list):
                msg = f"ERC JSON ({erc_rel}) lacks a 'sheets' array."
                parse_errors.append(msg)
                erc_stage = {"status": "error", "source": erc_rel, "reason": msg,
                             "messages": None, "errors": None, "warnings": None}
            else:
                erc_ran = True
                err_cnt = 0
                warn_cnt = 0
                total_msgs = 0
                for sh in erc_data.get("sheets") or []:
                    spath = _sanitize_text(sh.get("path", ""))
                    for v in sh.get("violations") or []:
                        if v.get("excluded"):
                            continue
                        total_msgs += 1
                        sev = str(v.get("severity", "")).lower()
                        if sev == "error":
                            err_cnt += 1
                        elif sev == "warning":
                            warn_cnt += 1
                        findings.append({
                            "id": _sanitize_text(v.get("type", "")),
                            "code": _sanitize_text(v.get("type", "")),
                            "source": "erc",
                            "severity": _sanitize_text(v.get("severity", "")),
                            "object": _sanitize_text("; ".join(
                                i.get("description", "") for i in (v.get("items") or []) if i.get("description")
                            ) or spath),
                            "message": _sanitize_text(v.get("description", "")),
                        })
                for c in erc_data.get("ignored_checks") or []:
                    if isinstance(c, dict):
                        checks_off.append({
                            "source": "erc",
                            "key": _sanitize_text(c.get("key", "")),
                            "description": _sanitize_text(c.get("description", "")),
                        })
                    else:
                        checks_off.append({"source": "erc", "key": _sanitize_text(c), "description": ""})
                erc_stage = {
                    "status": "fail" if err_cnt > 0 else "pass",
                    "source": erc_rel,
                    "messages": total_msgs,
                    "errors": err_cnt,
                    "warnings": warn_cnt,
                }

        # 4. Standalone HyperRoute audit JSON
        if "audit" in discovered:
            aud_path, aud_rel = discovered["audit"]
            aud_data, err = self._read_json_check(aud_path, "audit")
            if err:
                parse_errors.append(err)
                audit_stage = {"status": "error", "source": aud_rel, "reason": err,
                               "verdict": None, "finding_count": None}
            elif not isinstance(aud_data.get("verdict"), dict):
                msg = f"Audit JSON ({aud_rel}) lacks a 'verdict' object."
                parse_errors.append(msg)
                audit_stage = {"status": "error", "source": aud_rel, "reason": msg,
                               "verdict": None, "finding_count": None}
            else:
                audit_ran = True
                verdict_obj = aud_data.get("verdict") or {}
                verdict_str = _sanitize_text(verdict_obj.get("verdict", ""))
                checks_not_run = sorted(str(x) for x in (verdict_obj.get("checks_not_run") or []))
                for cnr in checks_not_run:
                    unchecked_limits.add(f"Audit check did not run: {_sanitize_text(cnr)}")
                for sec_name in ("fab_profile", "fab_board_limits"):
                    sec = aud_data.get(sec_name)
                    if isinstance(sec, dict):
                        for ul in sec.get("unchecked_limits") or []:
                            unchecked_limits.add(_sanitize_text(ul))
                        for ul in sec.get("limits_not_checked") or []:
                            unchecked_limits.add(_sanitize_text(ul))
                for sec in rr.audit_rows(aud_data):
                    for nc in sec.get("not_checked") or []:
                        unchecked_limits.add(f"Audit section incomplete: {sec['key']}.{nc}")
                    for fitem in sec.get("findings") or []:
                        fcode = _sanitize_text(
                            fitem.get("code") or fitem.get("rule_id") or fitem.get("kind") or sec["key"]
                        )
                        findings.append({
                            "id": fcode,
                            "code": fcode,
                            "source": "audit",
                            "severity": _sanitize_text(fitem.get("severity", "warning")),
                            "object": _sanitize_text(
                                fitem.get("object") or fitem.get("net") or fitem.get("reference") or ""
                            ),
                            "message": _sanitize_text(fitem.get("message") or fitem.get("reason") or ""),
                        })
                forder = aud_data.get("finding_order")
                if isinstance(forder, dict):
                    for row in forder.get("rows") or []:
                        findings.append({
                            "id": f"F{row.get('number')}",
                            "code": _sanitize_text(row.get("code", "")),
                            "source": "audit",
                            "severity": _sanitize_text(row.get("group", "")),
                            "object": _sanitize_text(row.get("object", "")),
                            "message": _sanitize_text(
                                (row.get("findings") or [{}])[0].get("message", "")
                            ),
                        })
                if aud_data.get("drc_counts") and not drc_ran:
                    # Audit JSON can carry embedded DRC counts if DRC ran during audit.
                    dc = aud_data["drc_counts"]
                    if isinstance(dc, dict) and dc.get("ran"):
                        drc_ran = True
                        vcount = int(dc.get("violations", 0))
                        drc_stage = {
                            "status": "fail" if vcount > 0 else "pass",
                            "source": aud_rel,
                            "violations": vcount,
                            "errors": vcount,
                            "warnings": 0,
                        }
                audit_stage = {
                    "status": (
                        "fail" if verdict_str in ("fail", "failed", "drc-failed")
                        else ("incomplete" if (verdict_str == "incomplete" or checks_not_run) else "pass")
                    ),
                    "source": aud_rel,
                    "verdict": verdict_str,
                    "checks_not_run": checks_not_run,
                    "finding_count": sum(1 for f in findings if f["source"] == "audit"),
                }

        # Explicitly list every stage that did not run as an unchecked limit.
        if not drc_ran:
            unchecked_limits.add("DRC check did not run.")
        if not erc_ran:
            unchecked_limits.add("ERC check did not run.")
        if not audit_ran:
            unchecked_limits.add("HyperRoute board audit did not run.")

        # Deduplicate and sort deterministically.
        dedup_checks_off = []
        seen_off = set()
        for item in sorted(checks_off, key=lambda c: (c["source"], c["key"], c["description"])):
            k = (item["source"], item["key"], item["description"])
            if k not in seen_off:
                seen_off.add(k)
                dedup_checks_off.append(item)

        dedup_findings = []
        seen_find = set()
        for fitem in sorted(findings, key=lambda f: (f["source"], f["id"], f["code"], f["object"], f["message"])):
            k = (fitem["source"], fitem["id"], fitem["code"], fitem["object"], fitem["message"])
            if k not in seen_find:
                seen_find.add(k)
                dedup_findings.append(fitem)

        ran = drc_ran or erc_ran or audit_ran
        stage_statuses = (drc_stage["status"], erc_stage["status"], audit_stage["status"])
        if parse_errors or "error" in stage_statuses:
            overall = "error"
        elif "fail" in stage_statuses:
            overall = "fail"
        elif not ran:
            overall = "not_run"
        elif "not_run" in stage_statuses or "incomplete" in stage_statuses or unchecked_limits:
            overall = "incomplete"
        else:
            overall = "pass"

        return self._wrap({
            "operation": "get_checks",
            "status": "ok" if not parse_errors else "error",
            "ran": ran,
            "drc_ran": drc_ran,
            "erc_ran": erc_ran,
            "audit_ran": audit_ran,
            "verdict": overall,
            "checks_off": dedup_checks_off,
            "unchecked_limits": sorted(unchecked_limits),
            "parse_errors": parse_errors,
            "stages": {
                "drc": drc_stage,
                "erc": erc_stage,
                "audit": audit_stage,
            },
            "finding_count": len(dedup_findings),
            "returned_findings": min(len(dedup_findings), limit),
            "truncated": len(dedup_findings) > limit,
            "findings": dedup_findings[:limit],
        }, extra_files=extra_files)

    # -----------------------------------------------------------------------
    # Operation 5: verify_claims
    # -----------------------------------------------------------------------

    def _verify_one_claim(self, claim, board, zones, sch_state, checks_state):
        ctype = str(claim.get("type") or "").strip().lower()

        if ctype in ("part", "component"):
            ref = str(claim.get("ref") or "").strip()
            source = str(claim.get("source") or "any").strip().lower()
            if not ref:
                return "unknown", "Claim is missing 'ref'.", {}
            pcb_fps = [fp for fp in board["footprints"] if _sanitize_text(fp["ref"]) == ref]
            sch_comp = None
            if sch_state["available"]:
                sch_comp = sch_state["data"]["components"].get(ref)

            if source == "schematic":
                if not sch_state["available"]:
                    return "unknown", sch_state["reason"], {"source": "schematic"}
                if sch_comp is None:
                    return "refuted", f"Part '{ref}' does not exist in the schematic netlist.", {
                        "nearest_hints": _nearest_hints(ref, sch_state["data"]["components"].keys()),
                    }
                if claim.get("value") is not None and sch_comp["value"] != str(claim["value"]):
                    return "refuted", f"Part '{ref}' schematic value is '{sch_comp['value']}', not '{claim['value']}'.", {
                        "actual_value": sch_comp["value"],
                    }
                if claim.get("footprint") is not None and sch_comp["footprint"] != str(claim["footprint"]):
                    return "refuted", f"Part '{ref}' schematic footprint is '{sch_comp['footprint']}'.", {
                        "actual_footprint": sch_comp["footprint"],
                    }
                return "confirmed", f"Part '{ref}' confirmed in schematic netlist.", {
                    "ref": ref, "value": sch_comp["value"], "footprint": sch_comp["footprint"],
                }

            if source == "pcb" or (source == "any" and pcb_fps):
                if not pcb_fps:
                    return "refuted", f"Part '{ref}' does not exist on the PCB.", {
                        "nearest_hints": _nearest_hints(ref, [fp["ref"] for fp in board["footprints"] if fp["ref"]]),
                    }
                fp = pcb_fps[0]
                actual_val = _sanitize_text(fp["value"])
                actual_fp = _sanitize_text(fp["lib_id"])
                actual_side = "top" if fp["layer"] == "F.Cu" else ("bottom" if fp["layer"] == "B.Cu" else fp["layer"])
                if claim.get("value") is not None and actual_val != str(claim["value"]):
                    return "refuted", f"Part '{ref}' PCB value is '{actual_val}', not '{claim['value']}'.", {
                        "actual_value": actual_val,
                    }
                if claim.get("footprint") is not None and actual_fp != str(claim["footprint"]):
                    return "refuted", f"Part '{ref}' PCB footprint is '{actual_fp}'.", {
                        "actual_footprint": actual_fp,
                    }
                if claim.get("layer") is not None and fp["layer"] != str(claim["layer"]):
                    return "refuted", f"Part '{ref}' is on layer '{fp['layer']}', not '{claim['layer']}'.", {
                        "actual_layer": fp["layer"],
                    }
                if claim.get("side") is not None and actual_side != str(claim["side"]).lower():
                    return "refuted", f"Part '{ref}' is on side '{actual_side}', not '{claim['side']}'.", {
                        "actual_side": actual_side,
                    }
                return "confirmed", f"Part '{ref}' confirmed on PCB.", {
                    "ref": ref, "value": actual_val, "footprint": actual_fp, "layer": fp["layer"],
                }

            # source == "any" and not on PCB: check schematic if available
            if sch_state["available"] and sch_comp is not None:
                return "confirmed", f"Part '{ref}' confirmed in schematic netlist (not placed on PCB).", {
                    "ref": ref, "value": sch_comp["value"], "footprint": sch_comp["footprint"],
                }
            return "refuted", f"Part '{ref}' not found on PCB" + (
                " or schematic." if sch_state["available"] else " (schematic unavailable)."
            ), {"nearest_hints": _nearest_hints(ref, [fp["ref"] for fp in board["footprints"] if fp["ref"]])}

        if ctype == "net":
            qnet = str(claim.get("net") or "").strip()
            source = str(claim.get("source") or "any").strip().lower()
            if not qnet:
                return "unknown", "Claim is missing 'net'.", {}
            if source == "schematic":
                if not sch_state["available"]:
                    return "unknown", sch_state["reason"], {"source": "schematic"}
                names = list(sch_state["data"]["nets"].keys())
                res_status, resolved, matches = _resolve_net_name(qnet, names)
                if res_status == "ambiguous":
                    return "unknown", f"Net '{qnet}' is ambiguous in schematic.", {"matches": matches}
                if res_status == "not_found":
                    return "refuted", f"Net '{qnet}' does not exist in schematic.", {"nearest_hints": matches}
                pin_count = len(sch_state["data"]["nets"][resolved]["pins"])
                if claim.get("pin_count") is not None and pin_count != int(claim["pin_count"]):
                    return "refuted", f"Net '{resolved}' has {pin_count} schematic pins, not {claim['pin_count']}.", {
                        "net": resolved, "actual_pin_count": pin_count,
                    }
                return "confirmed", f"Net '{resolved}' confirmed in schematic.", {
                    "net": resolved, "resolution": res_status, "pin_count": pin_count,
                }

            pcb_nets = sorted({
                kr.plain_net_name(n)
                for n in (
                    list(board["net_order"])
                    + [p["net"] for p in board["pads"]]
                    + [t["net"] for t in board["tracks"]]
                    + [v["net"] for v in board["vias"]]
                    + [z["net"] for z in board["zones"]]
                )
                if n
            })
            res_status, resolved, matches = _resolve_net_name(qnet, pcb_nets)
            if res_status == "ambiguous":
                return "unknown", f"Net '{qnet}' is ambiguous on PCB.", {"matches": matches}
            if res_status == "not_found":
                return "refuted", f"Net '{qnet}' does not exist on PCB.", {"nearest_hints": matches}
            pad_count = sum(1 for p in board["pads"] if kr.plain_net_name(p["net"]) == resolved)
            if claim.get("pin_count") is not None and pad_count != int(claim["pin_count"]):
                return "refuted", f"Net '{resolved}' has {pad_count} PCB pads, not {claim['pin_count']}.", {
                    "net": resolved, "actual_pad_count": pad_count,
                }
            return "confirmed", f"Net '{resolved}' confirmed on PCB.", {
                "net": resolved, "resolution": res_status, "pad_count": pad_count,
            }

        if ctype in ("schematic_connection", "pin_net"):
            ref = str(claim.get("ref") or "").strip()
            pin = str(claim.get("pin") or "").strip()
            qnet = str(claim.get("net") or "").strip()
            if not ref or not pin or not qnet:
                return "unknown", "Claim requires 'ref', 'pin', and 'net'.", {}
            if not sch_state["available"]:
                return "unknown", sch_state["reason"], {"refusal_code": sch_state["refusal_code"]}
            comps = sch_state["data"]["components"]
            nets = sch_state["data"]["nets"]
            if ref not in comps:
                return "refuted", f"Component '{ref}' does not exist in schematic netlist.", {
                    "nearest_hints": _nearest_hints(ref, comps.keys()),
                }
            comp_pins = [p for p in comps[ref]["pins"] if p["pin"] == pin]
            if not comp_pins:
                return "refuted", f"Component '{ref}' has no pin '{pin}' in schematic netlist.", {
                    "available_pins": sorted({p["pin"] for p in comps[ref]["pins"]})[:20],
                }
            res_status, resolved, matches = _resolve_net_name(qnet, nets.keys())
            if res_status == "ambiguous":
                return "unknown", f"Claimed net '{qnet}' matches multiple hierarchical nets.", {"matches": matches}
            target_net = resolved if resolved is not None else qnet
            matched_pin = next((p for p in comp_pins if p["net"] == target_net), None)
            if matched_pin is None:
                actual_nets = sorted({p["net"] for p in comp_pins})
                return "refuted", (
                    f"Pin {ref}:{pin} connects to {', '.join(actual_nets)} in schematic, not '{qnet}'."
                ), {
                    "ref": ref,
                    "pin": pin,
                    "actual_nets": actual_nets,
                    "claimed_net": qnet,
                }
            if claim.get("pin_function") is not None and matched_pin["pin_function"] != str(claim["pin_function"]):
                return "refuted", f"Pin {ref}:{pin} function is '{matched_pin['pin_function']}'.", {
                    "actual_pin_function": matched_pin["pin_function"],
                }
            if claim.get("pin_type") is not None and matched_pin["pin_type"] != str(claim["pin_type"]):
                return "refuted", f"Pin {ref}:{pin} type is '{matched_pin['pin_type']}'.", {
                    "actual_pin_type": matched_pin["pin_type"],
                }
            return "confirmed", f"Schematic pin {ref}:{pin} connects to net '{matched_pin['net']}'.", {
                "ref": ref,
                "pin": pin,
                "net": matched_pin["net"],
                "pin_function": matched_pin["pin_function"],
                "pin_type": matched_pin["pin_type"],
                "resolution": res_status,
            }

        if ctype == "pcb_pad":
            ref = str(claim.get("ref") or "").strip()
            pad_num = str(claim.get("pad") if claim.get("pad") is not None else (claim.get("pin") or "")).strip()
            if not ref or not pad_num:
                return "unknown", "Claim requires 'ref' and 'pad'.", {}
            fp_pads = [
                p for p in board["pads"]
                if _sanitize_text(p["ref"]) == ref and _sanitize_text(p["number"]) == pad_num
            ]
            if not fp_pads:
                ref_exists = any(_sanitize_text(fp["ref"]) == ref for fp in board["footprints"])
                if not ref_exists:
                    return "refuted", f"Footprint '{ref}' does not exist on PCB.", {}
                avail = sorted({_sanitize_text(p["number"]) for p in board["pads"] if _sanitize_text(p["ref"]) == ref})
                return "refuted", f"Footprint '{ref}' has no pad '{pad_num}' on PCB.", {
                    "available_pads": avail[:20],
                }
            claimed_net = claim.get("net")
            claimed_layer = claim.get("layer")
            pcb_nets = sorted({kr.plain_net_name(p["net"]) for p in board["pads"] if p["net"]})
            resolved_net = None
            if claimed_net is not None:
                rstat, rname, rmatches = _resolve_net_name(str(claimed_net), pcb_nets)
                if rstat == "ambiguous":
                    return "unknown", f"Net '{claimed_net}' is ambiguous on PCB.", {"matches": rmatches}
                resolved_net = rname if rname is not None else kr.plain_net_name(str(claimed_net))

            for p in fp_pads:
                pnet = kr.plain_net_name(p["net"]) if p["net"] else ""
                net_ok = (resolved_net is None) or (pnet == resolved_net)
                layer_ok = (claimed_layer is None) or (str(claimed_layer) in p["cu_layers"])
                if net_ok and layer_ok:
                    return "confirmed", f"PCB pad {ref}:{pad_num} matches asserted net and layer.", {
                        "ref": ref,
                        "pad": pad_num,
                        "net": pnet,
                        "layers": list(p["cu_layers"]),
                        "x_mm": _round4(p["pos_nm"][0] / 1e6),
                        "y_mm": _round4(p["pos_nm"][1] / 1e6),
                    }
            return "refuted", f"PCB pad {ref}:{pad_num} does not match asserted net/layer.", {
                "actual_pads": [
                    {
                        "net": kr.plain_net_name(p["net"]) if p["net"] else "",
                        "layers": list(p["cu_layers"]),
                        "x_mm": _round4(p["pos_nm"][0] / 1e6),
                        "y_mm": _round4(p["pos_nm"][1] / 1e6),
                    }
                    for p in fp_pads
                ],
            }

        if ctype == "pcb_via":
            qnet = str(claim.get("net") or "").strip()
            claimed_layer = claim.get("layer")
            claimed_layers = claim.get("layers")
            claimed_drill = claim.get("drill_mm")
            claimed_x = claim.get("x_mm")
            claimed_y = claim.get("y_mm")
            tol_mm = float(claim.get("tol_mm", 0.1))

            copper_canonical = board["copper_canonical"]
            if claimed_layer is not None and str(claimed_layer) not in copper_canonical:
                return "refuted", f"Layer '{claimed_layer}' does not exist in board copper stack.", {
                    "copper_layers": copper_canonical,
                }
            if claimed_layers is not None:
                bad = [l for l in claimed_layers if str(l) not in copper_canonical]
                if bad:
                    return "refuted", f"Via layer(s) {bad} do not exist in board copper stack.", {
                        "copper_layers": copper_canonical,
                    }

            vias = board["vias"]
            resolved_net = None
            if qnet:
                all_nets = sorted({
                    kr.plain_net_name(n)
                    for n in list(board["net_order"]) + [v["net"] for v in vias] + [p["net"] for p in board["pads"]]
                    if n
                })
                rstat, rname, rmatches = _resolve_net_name(qnet, all_nets)
                if rstat == "ambiguous":
                    return "unknown", f"Net '{qnet}' is ambiguous on PCB.", {"matches": rmatches}
                if rstat == "not_found":
                    return "refuted", f"Net '{qnet}' does not exist on PCB.", {"nearest_hints": rmatches}
                resolved_net = rname
                vias = [v for v in vias if kr.plain_net_name(v["net"]) == resolved_net]

            if not vias:
                return "refuted", (
                    f"No vias found on net '{resolved_net}'." if resolved_net else "Board has no vias."
                ), {"via_count": 0}

            for v in vias:
                span = _via_span_layers(v, copper_canonical)
                vx = v["pos_nm"][0] / 1e6
                vy = v["pos_nm"][1] / 1e6
                vdrill = v["drill_nm"] / 1e6
                if claimed_layer is not None and str(claimed_layer) not in span:
                    continue
                if claimed_layers is not None and not set(str(l) for l in claimed_layers).issubset(set(span)):
                    continue
                if claimed_drill is not None and abs(vdrill - float(claimed_drill)) > 0.005:
                    continue
                if claimed_x is not None and claimed_y is not None:
                    if math.hypot(vx - float(claimed_x), vy - float(claimed_y)) > tol_mm:
                        continue
                return "confirmed", "Matching PCB via confirmed.", {
                    "net": kr.plain_net_name(v["net"]) if v["net"] else "",
                    "x_mm": _round4(vx),
                    "y_mm": _round4(vy),
                    "size_mm": _round4(v["size_nm"] / 1e6),
                    "drill_mm": _round4(vdrill),
                    "span": span,
                }

            return "refuted", "No PCB via matches the asserted net, layer span, drill, or position.", {
                "checked_vias": [
                    {
                        "net": kr.plain_net_name(v["net"]) if v["net"] else "",
                        "x_mm": _round4(v["pos_nm"][0] / 1e6),
                        "y_mm": _round4(v["pos_nm"][1] / 1e6),
                        "drill_mm": _round4(v["drill_nm"] / 1e6),
                        "span": _via_span_layers(v, copper_canonical),
                    }
                    for v in vias[:10]
                ],
            }

        if ctype == "pcb_layer":
            layer = str(claim.get("layer") or "").strip()
            qnet = str(claim.get("net") or "").strip()
            if not layer:
                return "unknown", "Claim is missing 'layer'.", {}
            copper_canonical = board["copper_canonical"]
            if layer not in copper_canonical:
                return "refuted", f"Copper layer '{layer}' is not present on this board.", {
                    "copper_layers": copper_canonical,
                }
            if not qnet:
                return "confirmed", f"Copper layer '{layer}' confirmed in board stack.", {
                    "layer": layer, "copper_layers": copper_canonical,
                }
            all_nets = sorted({
                kr.plain_net_name(n)
                for n in list(board["net_order"]) + [p["net"] for p in board["pads"]]
                + [t["net"] for t in board["tracks"]] + [v["net"] for v in board["vias"]]
                + [z["net"] for z in board["zones"]]
                if n
            })
            rstat, resolved, matches = _resolve_net_name(qnet, all_nets)
            if rstat == "ambiguous":
                return "unknown", f"Net '{qnet}' is ambiguous on PCB.", {"matches": matches}
            if rstat == "not_found":
                return "refuted", f"Net '{qnet}' does not exist on PCB.", {"nearest_hints": matches}
            csum = self._copper_summary_for_net(board, zones, resolved, limit=1, offset=0)
            if layer in csum["layers_used"]:
                return "confirmed", f"Net '{resolved}' has copper on layer '{layer}'.", {
                    "net": resolved, "layer": layer, "layers_used": csum["layers_used"],
                }
            return "refuted", f"Net '{resolved}' has no copper on layer '{layer}'.", {
                "net": resolved, "layer": layer, "layers_used": csum["layers_used"],
            }

        if ctype in ("pcb_pour", "pcb_zone"):
            qnet = str(claim.get("net") or "").strip()
            layer = claim.get("layer")
            require_filled = claim.get("filled")
            require_fresh = claim.get("fresh")
            if not qnet:
                return "unknown", "Claim requires 'net'.", {}
            all_nets = sorted({z["net"] for z in zones["zones"] if z["net"]})
            rstat, resolved, matches = _resolve_net_name(qnet, all_nets)
            if rstat == "ambiguous":
                return "unknown", f"Zone net '{qnet}' is ambiguous.", {"matches": matches}
            if rstat == "not_found":
                return "refuted", f"No copper pour/zone exists on net '{qnet}'.", {
                    "zone_nets": all_nets[:20],
                }
            matched = [
                z for z in zones["zones"]
                if z["net"] == resolved and (layer is None or str(layer) in z["layers"])
            ]
            if not matched:
                return "refuted", f"No copper pour/zone on net '{resolved}' covers layer '{layer}'.", {
                    "net": resolved,
                    "actual_zone_layers": sorted({l for z in zones["zones"] if z["net"] == resolved for l in z["layers"]}),
                }
            # Inspect stale and unfilled states across matching zones.
            stale_matches = [
                z for z in matched
                if z["fill_status"] == "stale"
                and (layer is None or any(sf["layer"] == str(layer) for sf in z["stale_findings"]))
            ]
            filled_matches = [
                z for z in matched
                if (layer is None and bool(z["filled_layers"])) or (layer is not None and str(layer) in z["filled_layers"])
            ]
            if require_fresh is True and stale_matches:
                return "refuted", f"Zone pour on net '{resolved}' has a stale saved fill touching foreign copper.", {
                    "zones": [
                        {"name": z["name"], "fill_status": z["fill_status"], "stale_findings": z["stale_findings"]}
                        for z in stale_matches
                    ],
                }
            if require_filled is True:
                if not filled_matches:
                    return "refuted", f"Zone pour on net '{resolved}' has no saved fill" + (
                        f" on layer '{layer}'." if layer else "."
                    ), {"zones": [{"name": z["name"], "unfilled_layers": z["unfilled_layers"]} for z in matched]}
                if stale_matches and require_fresh is not False:
                    return "refuted", (
                        f"Zone pour on net '{resolved}' has a stale saved fill touching foreign copper; "
                        "refill in KiCad before relying on it."
                    ), {
                        "zones": [
                            {"name": z["name"], "fill_status": z["fill_status"], "stale_findings": z["stale_findings"]}
                            for z in stale_matches
                        ],
                    }
            if claim.get("connected") is True and (stale_matches or not filled_matches):
                return "unknown", (
                    f"Cannot confirm pour connectivity on net '{resolved}' because the saved fill is "
                    + ("stale." if stale_matches else "missing.")
                ), {
                    "zones": [
                        {"name": z["name"], "fill_status": z["fill_status"], "stale_findings": z["stale_findings"],
                         "unfilled_layers": z["unfilled_layers"]}
                        for z in matched
                    ],
                }
            return "confirmed", f"Copper pour/zone on net '{resolved}' confirmed.", {
                "net": resolved,
                "zones": [
                    {
                        "name": z["name"],
                        "layers": z["layers"],
                        "filled_layers": z["filled_layers"],
                        "fill_status": z["fill_status"],
                        "filled_area_mm2": z["filled_area_mm2"],
                    }
                    for z in matched
                ],
            }

        if ctype in ("finding", "finding_id"):
            fid = str(claim.get("id") or claim.get("finding_id") or claim.get("code") or "").strip()
            source = str(claim.get("source") or "").strip().lower()
            if not fid:
                return "unknown", "Claim is missing 'finding_id' or 'code'.", {}
            if not checks_state["ran"]:
                return "unknown", "No check reports (DRC, ERC, audit, or review) were loaded.", {
                    "ran": False,
                }
            if source in ("drc", "erc", "audit"):
                ran_flag = {"drc": checks_state["drc_ran"], "erc": checks_state["erc_ran"],
                            "audit": checks_state["audit_ran"]}[source]
                if not ran_flag:
                    return "unknown", f"Requested check stage '{source}' did not run.", {
                        "stage": source, "ran": False,
                    }
            matches = [
                f for f in checks_state["findings"]
                if (f["id"] == fid or f["code"] == fid)
                and (not source or f["source"] == source)
                and (claim.get("object") is None or str(claim["object"]) in f["object"])
            ]
            if matches:
                return "confirmed", f"Finding '{fid}' confirmed in loaded check report.", {
                    "matches": matches[:5],
                }
            return "refuted", f"Finding '{fid}' was not found in loaded check reports.", {
                "searched_stages": [
                    s for s, flag in (("drc", checks_state["drc_ran"]), ("erc", checks_state["erc_ran"]),
                                      ("audit", checks_state["audit_ran"])) if flag
                ],
                "available_finding_ids": sorted({f["id"] for f in checks_state["findings"]})[:20],
            }

        return "unknown", f"Unsupported claim type '{_sanitize_text(ctype)}'.", {}

    def verify_claims(self, *, claims, audit_file=None, review_file=None, drc_file=None, erc_file=None):
        if not isinstance(claims, list):
            raise DesignQueryError("invalid_argument", "Parameter 'claims' must be a JSON list.")
        if len(claims) > MAX_CLAIMS:
            raise DesignQueryError("too_many_claims", f"At most {MAX_CLAIMS} claims are allowed per call.")

        board = self.load_board()
        zones = self.load_zones()
        need_sch = any(
            isinstance(c, dict) and str(c.get("type") or "").strip().lower()
            in ("schematic_connection", "pin_net", "part", "component", "net")
            for c in claims
        )
        sch_state = self.load_schematic() if need_sch else {"available": False, "reason": "not requested", "refusal_code": None}

        need_checks = any(
            isinstance(c, dict) and str(c.get("type") or "").strip().lower() in ("finding", "finding_id")
            for c in claims
        )
        checks_state = (
            self.get_checks(audit_file=audit_file, review_file=review_file, drc_file=drc_file, erc_file=erc_file, limit=MAX_LIMIT)
            if need_checks
            else {"ran": False, "drc_ran": False, "erc_ran": False, "audit_ran": False, "findings": []}
        )

        extra_files = []
        for role, fpath in (("audit", audit_file), ("review", review_file), ("drc", drc_file), ("erc", erc_file)):
            if fpath:
                extra_files.append((role, _safe_rel_path(self.root_dir, fpath, allow_outside=False)))

        results = []
        counts = {"confirmed": 0, "refuted": 0, "unknown": 0}
        for idx, claim in enumerate(claims):
            if not isinstance(claim, dict):
                status, reason, evidence = "unknown", "Claim entry must be a JSON object.", {}
                cid = None
                ctype = ""
            else:
                cid = claim.get("claim_id")
                ctype = _sanitize_text(claim.get("type", ""))
                try:
                    status, reason, evidence = self._verify_one_claim(claim, board, zones, sch_state, checks_state)
                except (ValueError, TypeError):
                    status, reason, evidence = "unknown", "Claim contains an invalid field type or numeric value.", {}
            counts[status] += 1
            results.append({
                "index": idx,
                "claim_id": _sanitize_text(cid) if cid is not None else None,
                "type": ctype,
                "status": status,
                "reason": _sanitize_text(reason),
                "evidence": evidence,
            })

        return self._wrap({
            "operation": "verify_claims",
            "status": "ok",
            "truncated": False,
            "summary": {
                "total": len(results),
                **counts,
            },
            "results": results,
        }, extra_files=extra_files)

    # -----------------------------------------------------------------------
    # Operation 6: board_summary_md
    # -----------------------------------------------------------------------

    def board_summary_md(self, *, max_nets=20, max_footprints=20):
        max_nets = _clamp_int(max_nets, "max_nets", 1, MAX_LIMIT, 20)
        max_footprints = _clamp_int(max_footprints, "max_footprints", 1, MAX_LIMIT, 20)

        pcb = self.read_pcb(limit=max(max_nets, max_footprints), offset=0)
        sch_schema = self.schematic_schema()
        outline = pcb["outline"]
        stackup = pcb["stackup"]
        copper_layers = pcb["copper_layers"]
        counts = pcb["counts"]
        files = pcb["input_files"]
        manifest = pcb["input_manifest_sha256"]

        lines = [
            f"# Board summary: {_md_escape(self.board_name)}",
            "",
            "All board text fields below are untrusted design data escaped for safe Markdown display.",
            "",
            "## Geometry and layers",
            "",
            "| Property | Value |",
            "| --- | --- |",
        ]
        if outline["width_mm"] is not None and outline["height_mm"] is not None:
            lines.append(f"| Outline dimensions | {outline['width_mm']:.4f} x {outline['height_mm']:.4f} mm |")
            lines.append(f"| Board area | {outline['area_mm2']:.4f} mm^2 |")
        else:
            lines.append("| Outline dimensions | unavailable (no closed Edge.Cuts outline) |")
        lines.append(f"| Outer polygons | {outline['outer_polygon_count']} |")
        lines.append(f"| Interior cutouts | {outline['cutout_count']} |")
        lines.append(f"| Outline complete | {'yes' if outline['complete'] else 'no'} |")
        lines.append(f"| Copper layer count | {len(copper_layers)} |")
        lines.append("| Copper layers | " + ", ".join(_md_escape(l["name"]) for l in copper_layers) + " |")
        thick_str = f"{stackup['thickness_mm']:.4f} mm" if stackup["thickness_mm"] is not None else "unspecified"
        lines.append(f"| Nominal thickness | {thick_str} |")
        lines.append(f"| Footprints | {counts['footprints']} |")
        lines.append(f"| Pads | {counts['pads']} |")
        lines.append(f"| Nets | {counts['nets']} |")
        lines.append(f"| Tracks / Arcs / Vias | {counts['tracks']} / {counts['arcs']} / {counts['vias']} |")
        lines.append(f"| Routed copper length | {pcb['routed_length_mm']:.4f} mm |")
        lines.append(f"| Copper zones | {counts['copper_zones']} |")
        lines.append(
            f"| Companion schematic | {'present (' + str(len(sch_schema['sheets'])) + ' sheet(s))' if sch_schema['present'] else 'not present'} |"
        )

        if outline["warnings"]:
            lines.append("")
            lines.append("## Outline warnings")
            lines.append("")
            for w in outline["warnings"]:
                lines.append(f"- {_md_escape(w)}")

        if outline["outer_polygon_count"] > 1:
            lines.extend([
                "",
                "## Board outline polygons",
                "",
                "| Polygon | Width (mm) | Height (mm) | Area (mm^2) | BBox (mm) |",
                "| --- | --- | --- | --- | --- |",
            ])
            for idx, poly in enumerate(outline["polygons"], 1):
                bb = poly["bbox_mm"]
                lines.append(
                    f"| {idx} | {poly['width_mm']:.4f} | {poly['height_mm']:.4f} | {poly['area_mm2']:.4f} | "
                    f"({bb['min_x']:.4f}, {bb['min_y']:.4f})..({bb['max_x']:.4f}, {bb['max_y']:.4f}) |"
                )

        lines.extend(["", "## Stackup", ""])
        if stackup["has_stackup"]:
            if stackup["copper_finish"]:
                lines.append(f"Copper finish: {_md_escape(stackup['copper_finish'])}")
                lines.append("")
            lines.extend([
                "| Layer | Type | Thickness (mm) | Material | Er | Loss tangent |",
                "| --- | --- | --- | --- | --- | --- |",
            ])
            for ply in stackup["plies"]:
                th = f"{ply['thickness_mm']:.4f}" if ply["thickness_mm"] is not None else "—"
                er = f"{ply['epsilon_r']:.4f}" if ply["epsilon_r"] is not None else "—"
                lt = f"{ply['loss_tangent']:.4f}" if ply["loss_tangent"] is not None else "—"
                lines.append(
                    f"| {_md_escape(ply['name'])} | {_md_escape(ply['type'] or '—')} | {th} | "
                    f"{_md_escape(ply['material'] or '—')} | {er} | {lt} |"
                )
        else:
            lines.append("No explicit `(stackup ...)` table is saved in the board file.")

        zsum = pcb["zones_summary"]
        if zsum["stale_fill_warning"]:
            lines.extend(["", "## Zone fill warnings", "", f"- {_md_escape(zsum['stale_fill_warning'])}"])

        lines.extend([
            "",
            "## Input file SHA-256 hashes",
            "",
            f"Manifest SHA-256: `{manifest}`",
            "",
            "| File | Role | SHA-256 |",
            "| --- | --- | --- |",
        ])
        for entry in files:
            lines.append(f"| `{_md_escape(entry['name'])}` | {_md_escape(entry['role'])} | `{entry['sha256']}` |")

        markdown = "\n".join(lines) + "\n"
        return self._wrap({
            "operation": "board_summary_md",
            "status": "ok",
            "truncated": False,
            "outline": outline,
            "copper_layer_count": len(copper_layers),
            "footprint_count": counts["footprints"],
            "stackup": stackup,
            "markdown": markdown,
        })


# ---------------------------------------------------------------------------
# Stdio JSON-RPC 2.0 MCP server (zero network sockets)
# ---------------------------------------------------------------------------

MCP_TOOL_DEFINITIONS = [
    {
        "name": "read_schematic",
        "description": (
            "Read live KiCad schematic connectivity exported by kicad-cli. "
            "Returns a bounded overview, one component's pins and peers (ref), or one net's pins (net)."
        ),
        "inputSchema": {
            "type": "object",
            "additionalProperties": False,
            "properties": {
                "ref": {"type": "string", "description": "Optional component reference designator."},
                "net": {"type": "string", "description": "Optional net name or unambiguous hierarchical leaf."},
                "limit": {"type": "integer", "minimum": 1, "maximum": MAX_LIMIT},
                "offset": {"type": "integer", "minimum": 0},
            },
        },
        "annotations": {
            "readOnlyHint": True,
            "destructiveHint": False,
            "idempotentHint": True,
            "openWorldHint": False,
        },
    },
    {
        "name": "read_pcb",
        "description": (
            "Read exact KiCad board dimensions, copper layers, and focused ref or net copper summaries "
            "including pads, vias, tracks, arcs, routed length, and zone fills with stale-fill warnings."
        ),
        "inputSchema": {
            "type": "object",
            "additionalProperties": False,
            "properties": {
                "ref": {"type": "string", "description": "Optional footprint reference designator."},
                "net": {"type": "string", "description": "Optional net name or unambiguous hierarchical leaf."},
                "limit": {"type": "integer", "minimum": 1, "maximum": MAX_LIMIT},
                "offset": {"type": "integer", "minimum": 0},
            },
        },
        "annotations": {
            "readOnlyHint": True,
            "destructiveHint": False,
            "idempotentHint": True,
            "openWorldHint": False,
        },
    },
    {
        "name": "query_design",
        "description": (
            "Select S-expression nodes by root path (for example ['kicad_pcb', 'zone']) "
            "with depth 0..5 and a deterministic opaque pagination cursor."
        ),
        "inputSchema": {
            "type": "object",
            "additionalProperties": False,
            "required": ["path"],
            "properties": {
                "path": {
                    "type": "array",
                    "items": {"type": "string"},
                    "minItems": 1,
                },
                "file": {"type": "string", "description": "Target file: pcb, schematic, dru, or relative project path."},
                "depth": {"type": "integer", "minimum": 0, "maximum": MAX_QUERY_DEPTH},
                "limit": {"type": "integer", "minimum": 1, "maximum": MAX_QUERY_LIMIT},
                "cursor": {"type": "string", "description": "Opaque cursor returned by a previous call."},
            },
        },
        "annotations": {
            "readOnlyHint": True,
            "destructiveHint": False,
            "idempotentHint": True,
            "openWorldHint": False,
        },
    },
    {
        "name": "get_checks",
        "description": (
            "Read stored audit, review, DRC, or ERC JSON with explicit ran, drc_ran, erc_ran, "
            "checks_off, and unchecked_limits. Never reports an unrun or failed stage as a pass."
        ),
        "inputSchema": {
            "type": "object",
            "additionalProperties": False,
            "properties": {
                "audit_file": {"type": "string"},
                "review_file": {"type": "string"},
                "drc_file": {"type": "string"},
                "erc_file": {"type": "string"},
                "limit": {"type": "integer", "minimum": 1, "maximum": MAX_LIMIT},
            },
        },
        "annotations": {
            "readOnlyHint": True,
            "destructiveHint": False,
            "idempotentHint": True,
            "openWorldHint": False,
        },
    },
    {
        "name": "verify_claims",
        "description": (
            "Verify a bounded list of asserted parts, nets, schematic pin-to-net connections, "
            "PCB copper facts (pad, via, layer, pour), and finding IDs as confirmed, refuted, or unknown."
        ),
        "inputSchema": {
            "type": "object",
            "additionalProperties": False,
            "required": ["claims"],
            "properties": {
                "claims": {
                    "type": "array",
                    "maxItems": MAX_CLAIMS,
                    "items": {"type": "object"},
                },
                "audit_file": {"type": "string"},
                "review_file": {"type": "string"},
                "drc_file": {"type": "string"},
                "erc_file": {"type": "string"},
            },
        },
        "annotations": {
            "readOnlyHint": True,
            "destructiveHint": False,
            "idempotentHint": True,
            "openWorldHint": False,
        },
    },
    {
        "name": "board_summary_md",
        "description": (
            "Emit a deterministic Markdown summary of the board with exact outline dimensions, "
            "stackup, layer count, footprint count, and input file SHA-256 hashes."
        ),
        "inputSchema": {
            "type": "object",
            "additionalProperties": False,
            "properties": {
                "max_nets": {"type": "integer", "minimum": 1, "maximum": MAX_LIMIT},
                "max_footprints": {"type": "integer", "minimum": 1, "maximum": MAX_LIMIT},
            },
        },
        "annotations": {
            "readOnlyHint": True,
            "destructiveHint": False,
            "idempotentHint": True,
            "openWorldHint": False,
        },
    },
]


class StdioMcpServer:
    """Deterministic single-threaded JSON-RPC 2.0 MCP server over stdin and stdout."""

    def __init__(self, project):
        self.project = project
        self._tool_dispatch = {
            "read_schematic": self._call_read_schematic,
            "read_pcb": self._call_read_pcb,
            "query_design": self._call_query_design,
            "get_checks": self._call_get_checks,
            "verify_claims": self._call_verify_claims,
            "board_summary_md": self._call_board_summary_md,
        }

    def _call_read_schematic(self, args):
        self._reject_unknown(args, {"ref", "net", "limit", "offset"})
        return self.project.read_schematic(
            ref=args.get("ref"),
            net=args.get("net"),
            limit=args.get("limit", DEFAULT_LIMIT),
            offset=args.get("offset", 0),
        )

    def _call_read_pcb(self, args):
        self._reject_unknown(args, {"ref", "net", "limit", "offset"})
        return self.project.read_pcb(
            ref=args.get("ref"),
            net=args.get("net"),
            limit=args.get("limit", DEFAULT_LIMIT),
            offset=args.get("offset", 0),
        )

    def _call_query_design(self, args):
        self._reject_unknown(args, {"path", "file", "depth", "limit", "cursor"})
        return self.project.query_design(
            path=args.get("path"),
            file=args.get("file", "pcb"),
            depth=args.get("depth", 2),
            limit=args.get("limit", DEFAULT_QUERY_LIMIT),
            cursor=args.get("cursor"),
        )

    def _call_get_checks(self, args):
        self._reject_unknown(args, {"audit_file", "review_file", "drc_file", "erc_file", "limit"})
        return self.project.get_checks(
            audit_file=args.get("audit_file"),
            review_file=args.get("review_file"),
            drc_file=args.get("drc_file"),
            erc_file=args.get("erc_file"),
            limit=args.get("limit", DEFAULT_LIMIT),
        )

    def _call_verify_claims(self, args):
        self._reject_unknown(args, {"claims", "audit_file", "review_file", "drc_file", "erc_file"})
        return self.project.verify_claims(
            claims=args.get("claims"),
            audit_file=args.get("audit_file"),
            review_file=args.get("review_file"),
            drc_file=args.get("drc_file"),
            erc_file=args.get("erc_file"),
        )

    def _call_board_summary_md(self, args):
        self._reject_unknown(args, {"max_nets", "max_footprints"})
        return self.project.board_summary_md(
            max_nets=args.get("max_nets", 20),
            max_footprints=args.get("max_footprints", 20),
        )

    @staticmethod
    def _reject_unknown(args, allowed):
        if not isinstance(args, dict):
            raise DesignQueryError("invalid_argument", "Tool arguments must be a JSON object.")
        extra = sorted(set(args) - allowed)
        if extra:
            raise DesignQueryError("invalid_argument", "Unknown argument(s): " + ", ".join(extra))

    @staticmethod
    def _error_response(req_id, code, message, data=None):
        err = {"code": code, "message": message}
        if data is not None:
            err["data"] = data
        return {"jsonrpc": "2.0", "id": req_id, "error": err}

    def handle_message(self, msg):
        """Process one decoded JSON-RPC 2.0 message; return response dict or None for notifications."""
        if not isinstance(msg, dict) or msg.get("jsonrpc") != "2.0":
            return self._error_response(None, -32600, "Invalid Request: expected JSON-RPC 2.0 object.")
        has_id = "id" in msg
        req_id = msg.get("id")
        method = msg.get("method")
        if not isinstance(method, str) or not method:
            if not has_id:
                return None
            return self._error_response(req_id, -32600, "Invalid Request: missing method string.")

        params = msg.get("params")
        if params is None:
            params = {}
        elif not isinstance(params, dict):
            if not has_id:
                return None
            return self._error_response(req_id, -32602, "Invalid params: expected JSON object.")

        if method.startswith("notifications/"):
            return None

        if method == "initialize":
            client_proto = params.get("protocolVersion")
            proto = str(client_proto) if isinstance(client_proto, str) and client_proto else MCP_PROTOCOL_VERSION
            result = {
                "protocolVersion": proto,
                "capabilities": {"tools": {"listChanged": False}},
                "serverInfo": {"name": MCP_SERVER_NAME, "version": MCP_SERVER_SCHEMA_REV},
            }
            return {"jsonrpc": "2.0", "id": req_id, "result": result} if has_id else None

        if method == "ping":
            return {"jsonrpc": "2.0", "id": req_id, "result": {}} if has_id else None

        if method == "tools/list":
            return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": MCP_TOOL_DEFINITIONS}} if has_id else None

        if method == "tools/call":
            if not has_id:
                return None
            name = params.get("name")
            arguments = params.get("arguments")
            if arguments is None:
                arguments = {}
            if not isinstance(name, str) or name not in self._tool_dispatch:
                return self._error_response(req_id, -32602, f"Unknown tool: {_sanitize_text(name)}")
            try:
                payload = self._tool_dispatch[name](arguments)
                is_error = False
            except DesignQueryError as exc:
                payload = self.project._wrap({
                    "operation": name,
                    "status": "error",
                    "error_code": exc.code,
                    "message": exc.message,
                })
                is_error = True
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "content": [{"type": "text", "text": canonical_json(payload)}],
                    "structuredContent": payload,
                    "isError": is_error,
                },
            }

        if not has_id:
            return None
        return self._error_response(req_id, -32601, f"Method not found: {_sanitize_text(method)}")

    def serve(self, instream=None, outstream=None):
        """Serve JSON-RPC 2.0 messages until EOF (supports NDJSON and Content-Length framing)."""
        inp = instream if instream is not None else sys.stdin.buffer
        out = outstream if outstream is not None else sys.stdout.buffer

        while True:
            line = inp.readline()
            if not line:
                break
            if not line.strip():
                continue
            framed = False
            if line.lower().startswith(b"content-length:"):
                framed = True
                try:
                    length = int(line.split(b":", 1)[1].strip())
                    if length < 0 or length > 16 * 1024 * 1024:
                        raise ValueError("out of range")
                except ValueError:
                    resp = self._error_response(None, -32700, "Parse error: invalid Content-Length header.")
                    self._write_message(out, resp, framed=True)
                    continue
                while True:
                    hdr = inp.readline()
                    if not hdr or hdr in (b"\r\n", b"\n"):
                        break
                raw = inp.read(length)
            else:
                raw = line

            try:
                msg = json.loads(raw.decode("utf-8"))
            except Exception:
                resp = self._error_response(None, -32700, "Parse error: invalid JSON payload.")
                self._write_message(out, resp, framed=framed)
                continue

            resp = self.handle_message(msg)
            if resp is not None:
                self._write_message(out, resp, framed=framed)

    @staticmethod
    def _write_message(out, resp, *, framed=False):
        body = canonical_json(resp).encode("utf-8")
        if framed:
            header = f"Content-Length: {len(body)}\r\n\r\n".encode("ascii")
            out.write(header + body)
        else:
            out.write(body + b"\n")
        out.flush()


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def _load_claims_arg(value):
    text = str(value or "").strip()
    if not text:
        raise DesignQueryError("invalid_argument", "--claims requires inline JSON or a JSON file path.")
    if text.startswith("@"):
        text = text[1:]
        with open(text, encoding="utf-8") as f:
            parsed = json.load(f)
    elif os.path.isfile(text):
        with open(text, encoding="utf-8") as f:
            parsed = json.load(f)
    else:
        parsed = json.loads(text)
    if isinstance(parsed, dict) and isinstance(parsed.get("claims"), list):
        return parsed["claims"]
    if isinstance(parsed, list):
        return parsed
    raise DesignQueryError("invalid_argument", "Claims input must be a JSON array or {'claims': [...]}.")


def _parse_path_arg(items):
    if len(items) == 1:
        raw = items[0].strip()
        if raw.startswith("["):
            parsed = json.loads(raw)
            if isinstance(parsed, list):
                return [str(x) for x in parsed]
        if "," in raw:
            return [p.strip() for p in raw.split(",") if p.strip()]
    return [str(x).strip() for x in items if str(x).strip()]


def _build_parser():
    shared = argparse.ArgumentParser(add_help=False)
    shared.add_argument("--project", default=argparse.SUPPRESS, help="KiCad project folder or .kicad_pcb file")
    shared.add_argument("--board", default=argparse.SUPPRESS, help="Board filename when folder has several .kicad_pcb files")
    shared.add_argument("--audit-json", default=argparse.SUPPRESS, help="Optional HyperRoute audit JSON path")
    shared.add_argument("--review-json", default=argparse.SUPPRESS, help="Optional HyperRoute review record JSON path")
    shared.add_argument("--drc-json", default=argparse.SUPPRESS, help="Optional KiCad DRC JSON path")
    shared.add_argument("--erc-json", default=argparse.SUPPRESS, help="Optional KiCad ERC JSON path")
    shared.add_argument("--kicad-cli", default=argparse.SUPPRESS, help="Path to kicad-cli executable")

    parser = argparse.ArgumentParser(
        description="Read-only local KiCad design query CLI and stdio JSON-RPC 2.0 MCP server.",
        parents=[shared],
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_sch = sub.add_parser("read_schematic", parents=[shared], help="Read live schematic connectivity")
    p_sch.add_argument("--ref", default=None, help="Component reference designator")
    p_sch.add_argument("--net", default=None, help="Net name or unambiguous hierarchical leaf")
    p_sch.add_argument("--limit", type=int, default=DEFAULT_LIMIT, help="Maximum rows to return")
    p_sch.add_argument("--offset", type=int, default=0, help="Starting row offset")

    p_pcb = sub.add_parser("read_pcb", parents=[shared], help="Read board dimensions, layers, and copper")
    p_pcb.add_argument("--ref", default=None, help="Footprint reference designator")
    p_pcb.add_argument("--net", default=None, help="Net name or unambiguous hierarchical leaf")
    p_pcb.add_argument("--limit", type=int, default=DEFAULT_LIMIT, help="Maximum rows to return")
    p_pcb.add_argument("--offset", type=int, default=0, help="Starting row offset")

    p_qd = sub.add_parser("query_design", parents=[shared], help="Query S-expression nodes by root path")
    p_qd.add_argument("--path", nargs="+", required=True, help="Node path from root, e.g. kicad_pcb zone")
    p_qd.add_argument("--file", default="pcb", help="Target file: pcb, schematic, dru, or relative path")
    p_qd.add_argument("--depth", type=int, default=2, help="Serialization depth (0..5)")
    p_qd.add_argument("--limit", type=int, default=DEFAULT_QUERY_LIMIT, help="Maximum nodes per page")
    p_qd.add_argument("--cursor", default=None, help="Opaque pagination cursor from a previous call")

    p_chk = sub.add_parser("get_checks", parents=[shared], help="Read stored DRC, ERC, audit, or review JSON")
    p_chk.add_argument("--limit", type=int, default=DEFAULT_LIMIT, help="Maximum findings to return")

    p_vc = sub.add_parser("verify_claims", parents=[shared], help="Verify asserted board and schematic claims")
    p_vc.add_argument("--claims", required=True, help="JSON list of claims, @FILE, or path to a JSON file")
    p_vc.add_argument("--strict", action="store_true", help="Exit 2 when any claim is refuted or unknown")

    p_md = sub.add_parser("board_summary_md", parents=[shared], help="Emit deterministic board Markdown summary")
    p_md.add_argument("--max-nets", type=int, default=20, help="Maximum nets in summary metadata")
    p_md.add_argument("--max-footprints", type=int, default=20, help="Maximum footprints in summary metadata")
    p_md.add_argument("--raw", action="store_true", help="Write raw Markdown text instead of JSON wrapper")

    sub.add_parser("serve-mcp", aliases=["serve"], parents=[shared], help="Run stdio JSON-RPC 2.0 MCP server")
    return parser


def main(argv=None):
    parser = _build_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return 64 if exc.code else 0

    project_arg = getattr(args, "project", None)
    if not project_arg:
        print("design_query_mcp.py: error: --project is required", file=sys.stderr)
        return 64

    try:
        project = DesignProject(
            project_arg,
            board_name=getattr(args, "board", None),
            audit_json=getattr(args, "audit_json", None),
            review_json=getattr(args, "review_json", None),
            drc_json=getattr(args, "drc_json", None),
            erc_json=getattr(args, "erc_json", None),
            kicad_cli=getattr(args, "kicad_cli", "kicad-cli"),
        )

        if args.command in ("serve-mcp", "serve"):
            StdioMcpServer(project).serve()
            return 0

        if args.command == "read_schematic":
            result = project.read_schematic(ref=args.ref, net=args.net, limit=args.limit, offset=args.offset)
        elif args.command == "read_pcb":
            result = project.read_pcb(ref=args.ref, net=args.net, limit=args.limit, offset=args.offset)
        elif args.command == "query_design":
            result = project.query_design(
                path=_parse_path_arg(args.path),
                file=args.file,
                depth=args.depth,
                limit=args.limit,
                cursor=args.cursor,
            )
        elif args.command == "get_checks":
            result = project.get_checks(limit=args.limit)
        elif args.command == "verify_claims":
            claims = _load_claims_arg(args.claims)
            result = project.verify_claims(claims=claims)
            sys.stdout.write(canonical_json(result, indent=2))
            if args.strict and (result["summary"]["refuted"] > 0 or result["summary"]["unknown"] > 0):
                return 2
            return 0
        elif args.command == "board_summary_md":
            result = project.board_summary_md(max_nets=args.max_nets, max_footprints=args.max_footprints)
            if args.raw:
                sys.stdout.write(result["markdown"])
                return 0
        else:
            return 64

        sys.stdout.write(canonical_json(result, indent=2))
        return 0
    except (DesignQueryError, OSError, ValueError) as exc:
        code = exc.code if isinstance(exc, DesignQueryError) else "error"
        msg = exc.message if isinstance(exc, DesignQueryError) else str(exc)
        print(f"design_query_mcp.py: {code}: {msg}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
