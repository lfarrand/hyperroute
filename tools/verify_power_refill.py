#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Post-refill KiCad 10.0.8 copper capacity & starved-thermal spoke auditor + recovery (Step W5).

Pure-Python `.kicad_pcb` S-expression parser + `kicad-cli pcb drc --refill-zones --save-board`
(zero `import pcbnew` dependency). Refills copper zones in KiCad 10.0.8, reads back the actual
filled `(filled_polygon ...)` copper geometry and DRC JSON, and audits every power/ground net:

  1. Isolated pads / cut-off islands & new KiCad DRC errors.
  2. Starved-thermal spoke audit (Copperhead design review): parses KiCad DRC `starved_thermal` /
     `thermal_relief_connection` findings AND geometrically counts actual filled thermal spokes
     bridging each plane-connected pad (`min_spokes >= 2` unless solid-connected).
  3. Automatic starved-thermal recovery (`--fix-starved-thermals`): surgically upgrades starved
     pads to solid zone connection (`(zone_connect 2)`), re-runs `kicad-cli pcb drc --refill-zones
     --save-board`, and proves 0 starved thermals and 0 new DRC errors.
  4. Bottleneck IPC-2152 capacity audit across routed tracks, via barrels, thermal spoke groups,
     and filled pour necks using exact per-layer copper thickness from KiCad's stackup (`1 oz` vs
     `2 oz`, flagging `"default"` fallback whenever stackup omits thickness).
"""

from __future__ import annotations

import argparse
from collections import Counter
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
from typing import Any

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import ipc2152_calibration as ipc  # noqa: E402
import kicad_noswig as ns  # noqa: E402

DEFAULT_OUTER_THICKNESS_UM = 35.0
DEFAULT_INNER_THICKNESS_UM = 17.5
DEFAULT_VIA_PLATING_UM = 20.0
DEFAULT_BOARD_THICKNESS_UM = 1600.0
DEFAULT_VIA_SHARING_FACTOR = 0.85
DEFAULT_SPOKE_SHARING_FACTOR = 0.75
HIDDEN = os.path.join(HERE, "hidden.py")


# ---------------------------------------------------------------------------
# Pure-Python lossless-span KiCad S-expression parser
# ---------------------------------------------------------------------------


class SExprNode:
    """Minimal S-expression node preserving exact UTF-8 character spans for surgical edits."""

    __slots__ = ("is_list", "atom", "items", "start", "end", "quoted")

    def __init__(
        self,
        is_list: bool,
        atom: str = "",
        items: list[SExprNode] | None = None,
        start: int = 0,
        end: int = 0,
        quoted: bool = False,
    ) -> None:
        self.quoted = quoted
        self.is_list = is_list
        self.atom = atom
        self.items = items if items is not None else []
        self.start = start
        self.end = end

    def head(self) -> str:
        if self.is_list and self.items and not self.items[0].is_list:
            return self.items[0].atom
        return ""

    def find(self, key: str) -> SExprNode | None:
        if not self.is_list:
            return None
        for ch in self.items[1:]:
            if ch.is_list and ch.head() == key:
                return ch
        return None

    def find_all(self, key: str) -> list[SExprNode]:
        if not self.is_list:
            return []
        return [ch for ch in self.items[1:] if ch.is_list and ch.head() == key]

    def atom_at(self, idx: int, default: str = "") -> str:
        if self.is_list and 0 <= idx < len(self.items) and not self.items[idx].is_list:
            return self.items[idx].atom
        return default

    def float_at(self, idx: int, default: float | None = None) -> float | None:
        raw = self.atom_at(idx)
        if not raw:
            return default
        try:
            v = float(raw)
            return v if math.isfinite(v) else default
        except ValueError:
            return default


def parse_sexpr(text: str) -> SExprNode:
    """Parse one top-level KiCad S-expression preserving exact start/end offsets."""
    n = len(text)
    i = 0
    stack: list[SExprNode] = []
    root: SExprNode | None = None

    while i < n:
        c = text[i]
        if c in " \t\r\n":
            i += 1
            continue
        if c == "#":
            nl = text.find("\n", i)
            i = n if nl < 0 else nl + 1
            continue
        if c == "(":
            node = SExprNode(True, "", [], i, i)
            if stack:
                stack[-1].items.append(node)
            else:
                root = node
            stack.append(node)
            i += 1
            continue
        if c == ")":
            if not stack:
                raise ValueError(f"unexpected ')' at offset {i}")
            closed = stack.pop()
            closed.end = i + 1
            i += 1
            if not stack:
                break
            continue
        if c == '"':
            start = i
            i += 1
            buf: list[str] = []
            while i < n:
                ch = text[i]
                if ch == '"':
                    i += 1
                    break
                if ch == "\\" and i + 1 < n:
                    nxt = text[i + 1]
                    if nxt == "n":
                        buf.append("\n")
                    elif nxt == "r":
                        buf.append("\r")
                    elif nxt == "t":
                        buf.append("\t")
                    else:
                        buf.append(nxt)
                    i += 2
                else:
                    buf.append(ch)
                    i += 1
            node = SExprNode(False, "".join(buf), None, start, i, quoted=True)
            if not stack:
                raise ValueError("quoted atom outside top-level list")
            stack[-1].items.append(node)
            continue
        start = i
        while i < n and text[i] not in " \t\r\n()\"":
            i += 1
        node = SExprNode(False, text[start:i], None, start, i)
        if not stack:
            raise ValueError("atom outside top-level list")
        stack[-1].items.append(node)

    if root is None or stack:
        raise ValueError("unterminated or empty KiCad S-expression")
    return root


# ---------------------------------------------------------------------------
# KiCad PCB data extraction (pure Python)
# ---------------------------------------------------------------------------


def _kicad_rotate(x: float, y: float, deg: float) -> tuple[float, float]:
    """Rotate (x, y) in KiCad's Y-down board frame (matches src/kicad_pcb.cpp)."""
    rem = deg % 360.0
    if abs(rem) < 1e-9 or abs(rem - 360.0) < 1e-9:
        return (x, y)
    if abs(rem - 90.0) < 1e-9:
        return (y, -x)
    if abs(rem - 180.0) < 1e-9:
        return (-x, -y)
    if abs(rem - 270.0) < 1e-9:
        return (-y, x)
    rad = math.radians(deg)
    c, s = math.cos(rad), math.sin(rad)
    return (x * c + y * s, -x * s + y * c)


def _expand_copper_layers(raw_layers: list[str], copper_layers: list[str]) -> list[str]:
    out: list[str] = []
    copper_set = set(copper_layers)
    for tok in raw_layers:
        if tok == "*.Cu":
            for lyr in copper_layers:
                if lyr not in out:
                    out.append(lyr)
        elif tok == "F&B.Cu":
            for lyr in ("F.Cu", "B.Cu"):
                if lyr in copper_set and lyr not in out:
                    out.append(lyr)
        elif tok in copper_set and tok not in out:
            out.append(tok)
    return out


def _extract_pts_mm(pts_node: SExprNode | None) -> list[tuple[float, float]]:
    if pts_node is None:
        return []
    pts: list[tuple[float, float]] = []
    for ch in pts_node.items[1:]:
        if ch.is_list and ch.head() == "xy":
            x = ch.float_at(1)
            y = ch.float_at(2)
            if x is not None and y is not None:
                pts.append((x, y))
    return pts


def _parse_net_ref(net_node: SExprNode | None, net_by_id: dict[int, str]) -> str:
    return ns.read_net(net_node, net_by_id) or ""


def parse_kicad_pcb_text(text: str) -> dict[str, Any]:
    """Parse copper layers, stackup thickness, nets, pads, segments, vias, and zones."""
    root = parse_sexpr(text)
    if root.head() != "kicad_pcb":
        raise ValueError(f"expected (kicad_pcb ...), got ({root.head()} ...)")

    # 1. Copper layers
    copper_layers: list[str] = []
    layer_id_order: list[tuple[int, str]] = []
    layers_node = root.find("layers")
    if layers_node:
        for ch in layers_node.items[1:]:
            if not ch.is_list or len(ch.items) < 3:
                continue
            lid_s = ch.atom_at(0)
            cname = ch.atom_at(1)
            ltype = ch.atom_at(2)
            if ltype in ("signal", "power", "mixed", "jumper") or cname.endswith(".Cu"):
                try:
                    lid = int(lid_s)
                except ValueError:
                    lid = len(layer_id_order)
                layer_id_order.append((lid, cname))
    # KiCad canonical copper ordering: F.Cu (0), In1.Cu (4), In2.Cu (6), ..., B.Cu (2)
    if layer_id_order:
        f_cu = [name for lid, name in layer_id_order if name == "F.Cu" or lid == 0]
        b_cu = [name for lid, name in layer_id_order if name == "B.Cu" or lid == 2]
        inners = [
            name
            for lid, name in sorted(layer_id_order, key=lambda kv: kv[0])
            if name not in f_cu and name not in b_cu
        ]
        copper_layers = f_cu + inners + b_cu
    if not copper_layers:
        copper_layers = ["F.Cu", "B.Cu"]

    is_outer_map = {
        name: (idx == 0 or idx == len(copper_layers) - 1)
        for idx, name in enumerate(copper_layers)
    }

    # 2. Board thickness & stackup copper weights
    board_thickness_um = DEFAULT_BOARD_THICKNESS_UM
    gen_node = root.find("general")
    if gen_node:
        tn = gen_node.find("thickness")
        if tn and tn.float_at(1) is not None and tn.float_at(1) > 0:
            board_thickness_um = tn.float_at(1) * 1000.0

    copper_thickness_um: dict[str, float] = {}
    thickness_source: dict[str, str] = {}
    stackup_plies: list[dict[str, Any]] = []
    setup_node = root.find("setup")
    if setup_node:
        st_node = setup_node.find("stackup")
        if st_node:
            for ch in st_node.find_all("layer"):
                lname = ch.atom_at(1)
                tnode = ch.find("type")
                ltype = tnode.atom_at(1) if tnode else ""
                th_node = ch.find("thickness")
                th_mm = th_node.float_at(1) if th_node else None
                stackup_plies.append(
                    {
                        "name": lname,
                        "type": ltype,
                        "thickness_um": (th_mm * 1000.0) if (th_mm and th_mm > 0) else None,
                    }
                )
                if ltype == "copper" and th_mm is not None and th_mm > 0:
                    copper_thickness_um[lname] = th_mm * 1000.0
                    thickness_source[lname] = "stackup"

    for lyr in copper_layers:
        if lyr not in copper_thickness_um:
            copper_thickness_um[lyr] = (
                DEFAULT_OUTER_THICKNESS_UM if is_outer_map[lyr] else DEFAULT_INNER_THICKNESS_UM
            )
            thickness_source[lyr] = "default"

    # 3. Nets
    net_by_id: dict[int, str] = {}
    for nn in root.find_all("net"):
        raw_id = nn.atom_at(1)
        if raw_id.isdigit():
            net_by_id[int(raw_id)] = nn.atom_at(2)

    # 4. Footprints & Pads
    pads: list[dict[str, Any]] = []
    for fp in root.find_all("footprint"):
        fp_at = fp.find("at")
        fx = (fp_at.float_at(1, 0.0) or 0.0) if fp_at else 0.0
        fy = (fp_at.float_at(2, 0.0) or 0.0) if fp_at else 0.0
        frot = (fp_at.float_at(3, 0.0) or 0.0) if fp_at else 0.0
        ref = ""
        for prop in fp.find_all("property"):
            if prop.atom_at(1) == "Reference":
                ref = prop.atom_at(2)
                break
        if not ref:
            for ft in fp.find_all("fp_text"):
                if ft.atom_at(1) == "reference":
                    ref = ft.atom_at(2)
                    break

        for padn in fp.find_all("pad"):
            pnum = padn.atom_at(1)
            ptype = padn.atom_at(2)
            pshape = padn.atom_at(3)
            pat = padn.find("at")
            lx = (pat.float_at(1, 0.0) or 0.0) if pat else 0.0
            ly = (pat.float_at(2, 0.0) or 0.0) if pat else 0.0
            prot = (pat.float_at(3, 0.0) or 0.0) if pat else 0.0
            rx, ry = _kicad_rotate(lx, ly, frot)
            wx, wy = fx + rx, fy + ry

            sz = padn.find("size")
            sx = (sz.float_at(1, 0.0) or 0.0) if sz else 0.0
            sy = (sz.float_at(2, 0.0) or 0.0) if sz else 0.0
            dr = padn.find("drill")
            drill_mm = 0.0
            if dr:
                for tok in dr.items[1:]:
                    if not tok.is_list:
                        try:
                            dv = float(tok.atom)
                            if math.isfinite(dv) and dv > 0:
                                drill_mm = dv
                                break
                        except ValueError:
                            continue

            lay_node = padn.find("layers")
            raw_lay = [t.atom for t in lay_node.items[1:] if not t.is_list] if lay_node else []
            pad_layers = _expand_copper_layers(raw_lay, copper_layers)
            pnet = _parse_net_ref(padn.find("net"), net_by_id)
            zc_node = padn.find("zone_connect")
            zc_val = int(zc_node.float_at(1, 0.0) or 0) if zc_node is not None else None
            uuid_node = padn.find("uuid") or padn.find("tstamp")
            pad_uuid = uuid_node.atom_at(1) if uuid_node else ""
            tg_node = padn.find("thermal_gap")
            tb_node = padn.find("thermal_bridge_width")
            cl_node = padn.find("clearance")

            pads.append(
                {
                    "ref": ref,
                    "pad": pnum,
                    "uuid": pad_uuid,
                    "net": pnet,
                    "pad_type": ptype,
                    "pad_shape": pshape,
                    "x_mm": wx,
                    "y_mm": wy,
                    "size_x_mm": sx,
                    "size_y_mm": sy,
                    "drill_mm": drill_mm,
                    "rotation_deg": prot,
                    "layers": pad_layers,
                    "zone_connect": zc_val,
                    "thermal_gap_mm": tg_node.float_at(1) if tg_node else None,
                    "thermal_bridge_width_mm": tb_node.float_at(1) if tb_node else None,
                    "clearance_mm": cl_node.float_at(1) if cl_node else None,
                    "start": padn.start,
                    "end": padn.end,
                }
            )

    # 5. Segments & copper Arcs (Thread #17)
    segments: list[dict[str, Any]] = []
    for seg in root.find_all("segment"):
        st = seg.find("start")
        en = seg.find("end")
        wd = seg.find("width")
        ly = seg.find("layer")
        if not (st and en and wd and ly):
            continue
        sx, sy = st.float_at(1), st.float_at(2)
        ex, ey = en.float_at(1), en.float_at(2)
        w_mm = wd.float_at(1)
        if None in (sx, sy, ex, ey, w_mm):
            continue
        segments.append(
            {
                "kind": "segment",
                "start_mm": (sx, sy),
                "end_mm": (ex, ey),
                "width_um": w_mm * 1000.0,
                "layer": ly.atom_at(1),
                "net": _parse_net_ref(seg.find("net"), net_by_id),
            }
        )

    arcs: list[dict[str, Any]] = []
    for arc in root.find_all("arc"):
        st = arc.find("start")
        md = arc.find("mid")
        en = arc.find("end")
        wd = arc.find("width")
        ly = arc.find("layer")
        if not (st and md and en and wd and ly):
            continue
        sx, sy = st.float_at(1), st.float_at(2)
        mx, my = md.float_at(1), md.float_at(2)
        ex, ey = en.float_at(1), en.float_at(2)
        w_mm = wd.float_at(1)
        if None in (sx, sy, mx, my, ex, ey, w_mm):
            continue
        arcs.append(
            {
                "kind": "arc",
                "start_mm": (sx, sy),
                "mid_mm": (mx, my),
                "end_mm": (ex, ey),
                "width_um": w_mm * 1000.0,
                "layer": ly.atom_at(1),
                "net": _parse_net_ref(arc.find("net"), net_by_id),
            }
        )

    # 6. Vias
    vias: list[dict[str, Any]] = []
    for vn in root.find_all("via"):
        at = vn.find("at")
        sz = vn.find("size")
        dr = vn.find("drill")
        ly = vn.find("layers")
        if not (at and sz):
            continue
        vx, vy = at.float_at(1), at.float_at(2)
        size_mm = sz.float_at(1)
        drill_mm = dr.float_at(1) if dr else (size_mm * 0.5 if size_mm else 0.3)
        if None in (vx, vy, size_mm):
            continue
        raw_lay = [t.atom for t in ly.items[1:] if not t.is_list] if ly else [copper_layers[0], copper_layers[-1]]
        span_start = raw_lay[0] if raw_lay else copper_layers[0]
        span_end = raw_lay[-1] if raw_lay else copper_layers[-1]
        vias.append(
            {
                "x_mm": vx,
                "y_mm": vy,
                "size_um": size_mm * 1000.0,
                "drill_um": (drill_mm or 0.3) * 1000.0,
                "start_layer": span_start,
                "end_layer": span_end,
                "net": _parse_net_ref(vn.find("net"), net_by_id),
            }
        )

    # 7. Zones & actual KiCad filled polygons
    zones: list[dict[str, Any]] = []
    for zn in root.find_all("zone"):
        if zn.find("keepout") is not None:
            continue
        znet = ""
        znn = zn.find("net_name")
        if znn:
            znet = znn.atom_at(1)
        if not znet:
            znet = _parse_net_ref(zn.find("net"), net_by_id)
        zname_n = zn.find("name")
        zname = zname_n.atom_at(1) if zname_n else ""

        zlayers: list[str] = []
        ly_n = zn.find("layer")
        if ly_n:
            zlayers = _expand_copper_layers([ly_n.atom_at(1)], copper_layers)
        lys_n = zn.find("layers")
        if lys_n:
            zlayers = _expand_copper_layers([t.atom for t in lys_n.items[1:] if not t.is_list], copper_layers)

        cp = zn.find("connect_pads")
        connect_mode = "thermal"
        clearance_mm = 0.2
        if cp:
            tok1 = cp.atom_at(1)
            if tok1 in ("yes", "no", "thru_hole_only"):
                connect_mode = tok1
            cl_n = cp.find("clearance")
            if cl_n and cl_n.float_at(1) is not None:
                clearance_mm = cl_n.float_at(1)

        fill_n = zn.find("fill")
        thermal_gap_mm = 0.25
        thermal_bridge_mm = 0.30
        if fill_n:
            tg = fill_n.find("thermal_gap")
            tb = fill_n.find("thermal_bridge_width")
            if tg and tg.float_at(1) is not None:
                thermal_gap_mm = tg.float_at(1)
            if tb and tb.float_at(1) is not None:
                thermal_bridge_mm = tb.float_at(1)

        # Use the DSN reader's arc and ring rules. Leave the (often large) fills out of this parse.
        polygons = " ".join(text[p.start:p.end] for p in zn.find_all("polygon"))
        outer, holes = ns._zone_rings(ns.parse_sexpr(f"(zone {polygons})")[0])

        filled_polys: list[dict[str, Any]] = []
        for fp_n in zn.find_all("filled_polygon"):
            fl_n = fp_n.find("layer")
            flayer = fl_n.atom_at(1) if fl_n else (zlayers[0] if zlayers else "")
            pts = _extract_pts_mm(fp_n.find("pts"))
            if len(pts) >= 3:
                xs = [p[0] for p in pts]
                ys = [p[1] for p in pts]
                area = abs(_polygon_signed_area(pts))
                filled_polys.append(
                    {
                        "layer": flayer,
                        "pts": pts,
                        "bbox": (min(xs), min(ys), max(xs), max(ys)),
                        "area_mm2": area,
                    }
                )

        zones.append(
            {
                "name": zname,
                "net": znet,
                "layers": zlayers,
                "connect_pads_mode": connect_mode,
                "clearance_mm": clearance_mm,
                "thermal_gap_mm": thermal_gap_mm,
                "thermal_bridge_width_mm": thermal_bridge_mm,
                "outline": [(x / 1e6, y / 1e6) for x, y in outer],
                "cutouts": [[(x / 1e6, y / 1e6) for x, y in ring] for ring in holes],
                "filled_polygons": filled_polys,
                "start": zn.start,
                "end": zn.end,
            }
        )

    return {
        "copper_layers": copper_layers,
        "is_outer": is_outer_map,
        "board_thickness_um": board_thickness_um,
        "copper_thickness_um": copper_thickness_um,
        "thickness_source": thickness_source,
        "stackup_plies": stackup_plies,
        "nets": net_by_id,
        "pads": pads,
        "segments": segments,
        "arcs": arcs,
        "vias": vias,
        "zones": zones,
    }


# ---------------------------------------------------------------------------
# Geometry & IPC-2152 helper functions
# ---------------------------------------------------------------------------


def _polygon_signed_area(pts: list[tuple[float, float]]) -> float:
    if len(pts) < 3:
        return 0.0
    a = 0.0
    n = len(pts)
    for i in range(n):
        x1, y1 = pts[i]
        x2, y2 = pts[(i + 1) % n]
        a += x1 * y2 - x2 * y1
    return 0.5 * a


def point_in_polygon(x: float, y: float, poly: list[tuple[float, float]]) -> bool:
    """Even-odd ray-casting point-in-polygon (exact for KiCad keyhole filled polygons)."""
    n = len(poly)
    if n < 3:
        return False
    inside = False
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if (yi > y) != (yj > y):
            x_int = (xj - xi) * (y - yi) / (yj - yi) + xi
            if x < x_int:
                inside = not inside
        j = i
    return inside


def _in_zone(item: dict[str, Any], zone: dict[str, Any]) -> bool:
    x, y = item["x_mm"], item["y_mm"]
    return (not zone["outline"] or point_in_polygon(x, y, zone["outline"])) and not any(
        point_in_polygon(x, y, ring) for ring in zone.get("cutouts", ())
    )


def _point_in_any_filled(x: float, y: float, filled_polys: list[dict[str, Any]]) -> bool:
    for fp in filled_polys:
        x0, y0, x1, y1 = fp["bbox"]
        if x < x0 - 1e-6 or x > x1 + 1e-6 or y < y0 - 1e-6 or y > y1 + 1e-6:
            continue
        if point_in_polygon(x, y, fp["pts"]):
            return True
    return False


def _pad_boundary_radius(pad: dict[str, Any], angle_rad: float) -> float:
    """Distance from pad center to copper boundary along world-frame angle `angle_rad` (mm)."""
    rx = max(0.05, pad["size_x_mm"] * 0.5)
    ry = max(0.05, pad["size_y_mm"] * 0.5)
    if pad["pad_shape"] == "circle" and abs(rx - ry) < 1e-6:
        return rx
    rot = math.radians(pad.get("rotation_deg", 0.0))
    ux, uy = math.cos(angle_rad), math.sin(angle_rad)
    # Transform unit ray into pad-local coordinates
    c, s = math.cos(rot), math.sin(rot)
    lx = ux * c - uy * s
    ly = ux * s + uy * c
    if pad["pad_shape"] == "oval":
        return 1.0 / math.hypot(lx / rx, ly / ry)
    tx = (rx / abs(lx)) if abs(lx) > 1e-9 else float("inf")
    ty = (ry / abs(ly)) if abs(ly) > 1e-9 else float("inf")
    return min(tx, ty)


def count_pad_thermal_spokes(
    pad: dict[str, Any],
    zone: dict[str, Any],
    filled_polys: list[dict[str, Any]],
    samples: int = 144,
) -> dict[str, Any]:
    """Geometrically count filled copper thermal spokes bridging `pad` to `filled_polys`."""
    cx, cy = pad["x_mm"], pad["y_mm"]
    # Respect per-pad thermal_gap / clearance overrides before falling back to zone defaults (Thread #18).
    eff_tgap = pad["thermal_gap_mm"] if pad.get("thermal_gap_mm") is not None else zone["thermal_gap_mm"]
    eff_clr = pad["clearance_mm"] if pad.get("clearance_mm") is not None else zone["clearance_mm"]
    gap = max(eff_tgap if eff_tgap > 0 else 0.0, eff_clr if eff_clr > 0 else 0.0, 0.05)
    bridged = [False] * samples
    radii = [0.0] * samples

    for k in range(samples):
        ang = 2.0 * math.pi * k / samples
        rp = _pad_boundary_radius(pad, ang)
        radii[k] = rp + 0.5 * gap
        ux, uy = math.cos(ang), math.sin(ang)
        # Verify copper continuity across the thermal gap at 35% and 65% of the gap.
        p1x, p1y = cx + (rp + 0.35 * gap) * ux, cy + (rp + 0.35 * gap) * uy
        p2x, p2y = cx + (rp + 0.65 * gap) * ux, cy + (rp + 0.65 * gap) * uy
        if _point_in_any_filled(p1x, p1y, filled_polys) and _point_in_any_filled(p2x, p2y, filled_polys):
            bridged[k] = True

    hit_count = sum(bridged)
    if hit_count >= int(0.85 * samples):
        return {
            "connection_type": "solid",
            "spoke_count": 0,
            "spoke_widths_um": [],
            "min_spoke_width_um": 0.0,
            "total_spoke_width_um": 0.0,
        }
    if hit_count == 0:
        return {
            "connection_type": "thermal",
            "spoke_count": 0,
            "spoke_widths_um": [],
            "min_spoke_width_um": 0.0,
            "total_spoke_width_um": 0.0,
        }

    # Extract contiguous circular runs of bridged rays.
    runs: list[list[int]] = []
    cur: list[int] = []
    for k, ok in enumerate(bridged):
        if ok:
            cur.append(k)
        elif cur:
            runs.append(cur)
            cur = []
    if cur:
        runs.append(cur)
    if len(runs) >= 2 and runs[0][0] == 0 and runs[-1][-1] == samples - 1:
        runs[0] = runs[-1] + runs[0]
        runs.pop()

    dtheta_step = 2.0 * math.pi / samples
    widths_um: list[float] = []
    for run in runs:
        avg_r = sum(radii[k] for k in run) / len(run)
        arc_um = avg_r * (len(run) * dtheta_step) * 1000.0
        widths_um.append(round(arc_um, 1))

    return {
        "connection_type": "thermal",
        "spoke_count": len(widths_um),
        "spoke_widths_um": widths_um,
        "min_spoke_width_um": min(widths_um),
        "total_spoke_width_um": round(sum(widths_um), 1),
    }


def measure_pour_neck_width_um(
    filled_polys: list[dict[str, Any]],
    terminal_pts_mm: list[tuple[float, float]],
) -> dict[str, Any] | None:
    """Find minimum aggregate cross-section (pour neck) separating terminals across filled copper.

    Uses a 1D sweep-line over actual filled polygon vertices strictly between terminal extents
    (sampling midpoints between every consecutive pair of vertex coordinates plus slight offsets)
    so narrow constrictions anywhere between uniform grid lines are never missed (Thread #19).
    """
    if not filled_polys or len(terminal_pts_mm) < 2:
        return None
    xs = [p[0] for p in terminal_pts_mm]
    ys = [p[1] for p in terminal_pts_mm]
    x_min, x_max = min(xs), max(xs)
    y_min, y_max = min(ys), max(ys)

    def sweep_axis(c_min: float, c_max: float, vertical: bool) -> tuple[float, tuple[float, float]] | None:
        if c_max - c_min <= 1e-3:
            return None
        # Collect all edges straddling some coordinate along this axis, plus all polygon vertices in (c_min, c_max).
        edges: list[tuple[float, float, float, float, float, float]] = []
        vcoords: list[float] = [c_min, c_max]
        for fp in filled_polys:
            pts = fp["pts"]
            n = len(pts)
            for i in range(n):
                ax, ay = pts[i]
                bx, by = pts[(i + 1) % n]
                ca, cb = (ax, bx) if vertical else (ay, by)
                if c_min < ca < c_max:
                    vcoords.append(ca)
                lo, hi = (ca, cb) if ca < cb else (cb, ca)
                if hi > c_min and lo < c_max and hi - lo > 1e-9:
                    edges.append((lo, hi, ax, ay, bx, by))
        if not edges:
            return None

        vcoords.sort()
        uniq_v: list[float] = []
        for vc in vcoords:
            if not uniq_v or vc - uniq_v[-1] > 1e-5:
                uniq_v.append(vc)

        # Build candidate cut lines strictly between every pair of consecutive vertex coordinates,
        # plus slight +/- offsets near vertices (piecewise-linear extrema occur at vertices/midpoints).
        cands: list[float] = []
        for k in range(len(uniq_v) - 1):
            a, b = uniq_v[k], uniq_v[k + 1]
            span = b - a
            if span <= 1e-5:
                continue
            mid = 0.5 * (a + b)
            cands.append(mid)
            if span > 4e-4:
                cands.append(a + 1e-4)
                cands.append(b - 1e-4)
        cands.sort()
        if not cands:
            return None

        edges.sort(key=lambda e: e[0])
        active: list[tuple[float, float, float, float, float, float]] = []
        ei = 0
        num_e = len(edges)
        best_w_um = float("inf")
        best_loc = (0.0, 0.0)

        for coord in cands:
            while ei < num_e and edges[ei][0] < coord:
                if edges[ei][1] > coord:
                    active.append(edges[ei])
                ei += 1
            if active:
                active = [e for e in active if e[1] > coord]
            cuts: list[float] = []
            for _, _, ax, ay, bx, by in active:
                if vertical:
                    cuts.append(ay + (coord - ax) * (by - ay) / (bx - ax))
                else:
                    cuts.append(ax + (coord - ay) * (bx - ax) / (by - ay))
            cuts.sort()
            ivs: list[tuple[float, float]] = []
            for k in range(0, len(cuts) - 1, 2):
                if cuts[k + 1] > cuts[k] + 1e-6:
                    ivs.append((cuts[k], cuts[k + 1]))
            total_w_um = sum(b - a for a, b in ivs) * 1000.0
            if total_w_um < best_w_um:
                best_w_um = total_w_um
                if ivs:
                    other_mid = 0.5 * (ivs[0][0] + ivs[0][1])
                else:
                    other_mid = 0.5 * ((y_min + y_max) if vertical else (x_min + x_max))
                best_loc = (round(coord, 3), round(other_mid, 3)) if vertical else (round(other_mid, 3), round(coord, 3))

        if not math.isfinite(best_w_um):
            return None
        return (best_w_um, best_loc)

    best_width_um = float("inf")
    best_loc: tuple[float, float] = (0.0, 0.0)
    best_axis = "x"

    vres = sweep_axis(x_min, x_max, vertical=True)
    if vres is not None and vres[0] < best_width_um:
        best_width_um, best_loc = vres
        best_axis = "vertical_cut"

    hres = sweep_axis(y_min, y_max, vertical=False)
    if hres is not None and hres[0] < best_width_um:
        best_width_um, best_loc = hres
        best_axis = "horizontal_cut"

    if not math.isfinite(best_width_um):
        return None
    return {
        "neck_width_um": round(best_width_um, 1),
        "location_mm": [best_loc[0], best_loc[1]],
        "cut_axis": best_axis,
    }


def via_barrel_ampacity_a(
    drill_um: float,
    span_um: float = DEFAULT_BOARD_THICKNESS_UM,
    plating_um: float = DEFAULT_VIA_PLATING_UM,
    delta_t_c: float = ipc.DEFAULT_DELTA_T_C,
) -> float:
    """Thin-wall via barrel ampacity matching src/current_sizing.cpp exactly."""
    area_um2 = math.pi * drill_um * plating_um
    area_mil2 = area_um2 / (ipc.UM_PER_MIL * ipc.UM_PER_MIL)
    len_factor = math.sqrt(DEFAULT_BOARD_THICKNESS_UM / span_um) if span_um > DEFAULT_BOARD_THICKNESS_UM else 1.0
    base = (
        ipc.IPC2152_UNIVERSAL_K
        * ipc.IPC2152_INNER_COOLING
        * (delta_t_c ** ipc.IPC2152_UNIVERSAL_DT_EXP)
        * (area_mil2 ** ipc.IPC2152_UNIVERSAL_AREA_EXP)
    )
    return base * len_factor


# ---------------------------------------------------------------------------
# Current spec parsing (matches C++ parse_net_current_spec / parse_currents_json)
# ---------------------------------------------------------------------------


def parse_net_current_spec(spec: str, default_temp_rise_c: float = ipc.DEFAULT_DELTA_T_C) -> dict[str, Any]:
    s = spec.strip()
    if ":" not in s:
        raise ValueError(f"invalid --net-current '{spec}' (expected NET:CURRENT[A][@DELTAT[C]])")
    net, rhs = s.rsplit(":", 1)
    net = net.strip()
    rhs = rhs.strip()
    if not net or not rhs:
        raise ValueError(f"invalid --net-current '{spec}'")
    dt = default_temp_rise_c
    explicit_dt = False
    if "@" in rhs:
        cur_part, dt_part = rhs.split("@", 1)
        dt_part = dt_part.strip().rstrip("CcKk")
        dt = float(dt_part)
        if not math.isfinite(dt) or dt < 1.0 or dt > 100.0:
            raise ValueError(f"invalid temperature rise in '{spec}'")
        explicit_dt = True
    else:
        cur_part = rhs
    cur_part = cur_part.strip().rstrip("Aa")
    amps = float(cur_part)
    if not math.isfinite(amps) or amps <= 0.0:
        raise ValueError(f"invalid current in '{spec}'")
    return {
        "net": net,
        "current_a": amps,
        "temp_rise_c": dt,
        "explicit_dt": explicit_dt,
        "from": "",
        "to": "",
    }


def load_currents_file(
    path: str,
    default_temp_rise_c: float = ipc.DEFAULT_DELTA_T_C,
) -> tuple[dict[str, dict[str, Any]], float, float]:
    with open(path, encoding="utf-8") as f:
        data = json.load(f)
    if not isinstance(data, dict):
        raise ValueError("currents JSON root must be an object")
    base_dt = float(data.get("temp_rise_c", default_temp_rise_c))
    base_amb = float(data.get("ambient_temp_c", ipc.DEFAULT_AMBIENT_C))
    out: dict[str, dict[str, Any]] = {}

    def record(
        net: str,
        cur_a: float,
        dt_c: float,
        *,
        explicit_dt: bool = False,
        from_pin: str = "",
        to_pin: str = "",
    ) -> None:
        if not math.isfinite(cur_a) or cur_a <= 0.0:
            raise ValueError(f"invalid current for net '{net}': {cur_a}")
        if not math.isfinite(dt_c) or dt_c < 1.0 or dt_c > 100.0:
            raise ValueError(f"invalid temperature rise for net '{net}': {dt_c}")
        item = {
            "net": net,
            "current_a": cur_a,
            "temp_rise_c": dt_c,
            "explicit_dt": explicit_dt,
            "from": str(from_pin or "").strip(),
            "to": str(to_pin or "").strip(),
        }
        if net not in out:
            out[net] = {
                "net": net,
                "current_a": cur_a,
                "temp_rise_c": dt_c,
                "explicit_dt": explicit_dt,
                "specs": [item],
            }
        else:
            out[net]["specs"].append(item)
            if cur_a > out[net]["current_a"]:
                out[net]["current_a"] = cur_a
                out[net]["temp_rise_c"] = dt_c
                out[net]["explicit_dt"] = explicit_dt

    def add_entry(net: str, val: Any) -> None:
        if isinstance(val, (int, float)):
            record(net, float(val), base_dt, explicit_dt=False)
        elif isinstance(val, str):
            p = parse_net_current_spec(f"{net}:{val}", base_dt)
            record(net, p["current_a"], p["temp_rise_c"], explicit_dt=p["explicit_dt"])
        elif isinstance(val, dict):
            has_dt = "temp_rise_c" in val and val["temp_rise_c"] is not None
            record(
                net,
                float(val["current_a"]),
                float(val["temp_rise_c"]) if has_dt else base_dt,
                explicit_dt=has_dt,
                from_pin=val.get("from", ""),
                to_pin=val.get("to", ""),
            )
        else:
            raise ValueError(f"unsupported value for net '{net}'")

    if "nets" in data or "connections" in data or "temp_rise_c" in data or "ambient_temp_c" in data:
        for k, v in data.get("nets", {}).items():
            add_entry(k, v)
        for conn in data.get("connections", []):
            has_dt = "temp_rise_c" in conn and conn["temp_rise_c"] is not None
            record(
                conn["net"],
                float(conn["current_a"]),
                float(conn["temp_rise_c"]) if has_dt else base_dt,
                explicit_dt=has_dt,
                from_pin=conn.get("from", ""),
                to_pin=conn.get("to", ""),
            )
    else:
        for k, v in data.items():
            add_entry(k, v)
    return out, base_dt, base_amb


def _apply_cli_temp_rise_override(currents: dict[str, dict[str, Any]], override_dt: float) -> None:
    """Apply explicit CLI `--temp-rise-c` to entries that lacked an individual per-entry override (Thread #33)."""
    for entry in currents.values():
        specs = entry.get("specs")
        if specs:
            for sp in specs:
                if not sp.get("explicit_dt", False):
                    sp["temp_rise_c"] = override_dt
        if not entry.get("explicit_dt", False):
            entry["temp_rise_c"] = override_dt


# ---------------------------------------------------------------------------
# KiCad 10.0.8 CLI runner (windowless on Windows, zero pcbnew)
# ---------------------------------------------------------------------------


def find_kicad_cli(explicit: str | None = None) -> str | None:
    if explicit:
        return explicit if os.path.isfile(explicit) else None
    exe = shutil.which("kicad-cli")
    if exe:
        return exe
    for cand in (
        r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe",
        r"C:\Program Files\KiCad\bin\kicad-cli.exe",
    ):
        if os.path.isfile(cand):
            return cand
    return None


def _run_kicad_drc_refill(kicad_cli: str, pcb_path: str, drc_out: str) -> dict[str, Any]:
    cmd = [
        kicad_cli,
        "pcb",
        "drc",
        "--refill-zones",
        "--save-board",
        "--severity-all",
        "--format",
        "json",
        "--output",
        drc_out,
        pcb_path,
    ]
    if os.name == "nt" and os.path.isfile(HIDDEN):
        cmd = [sys.executable, HIDDEN] + cmd
    kwargs: dict[str, Any] = {"capture_output": True, "text": True, "check": False}
    if os.name == "nt":
        kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
    proc = subprocess.run(cmd, **kwargs)
    if not os.path.isfile(drc_out):
        raise RuntimeError(f"kicad-cli pcb drc failed (rc={proc.returncode}): {proc.stderr}\n{proc.stdout}")
    with open(drc_out, encoding="utf-8") as f:
        return json.load(f)


def _item_signature(item: dict[str, Any]) -> str:
    """Stable per-item identity signature matching kicad_roundtrip.violation_signature (Thread #30)."""
    uid = item.get("uuid")
    if uid:
        return f"uuid:{uid}"
    desc = str(item.get("description", ""))
    pos = item.get("pos") or {}
    x = pos.get("x")
    y = pos.get("y")
    if x is not None and y is not None:
        return f"desc:{desc}@{round(float(x), 3)},{round(float(y), 3)}"
    return f"desc:{desc}"


def _violation_signature(v: dict[str, Any]) -> str:
    items = sorted(_item_signature(it) for it in v.get("items", []))
    if items:
        return f"{v.get('type', '')}|{v.get('severity', '')}|" + "|".join(items)
    return f"{v.get('type', '')}|{v.get('severity', '')}|{v.get('description', '')}"


def _drc_error_signatures(drc_json: dict[str, Any]) -> list[str]:
    return [
        _violation_signature(v)
        for v in drc_json.get("violations", [])
        if v.get("severity") == "error"
    ]


def _unconnected_signatures(drc_json: dict[str, Any]) -> list[str]:
    return [_violation_signature(u) for u in drc_json.get("unconnected_items", [])]


def _extract_drc_starved_thermals(drc_json: dict[str, Any]) -> list[dict[str, Any]]:
    """Extract KiCad DRC starved-thermal / thermal-relief findings with item UUIDs and descriptions."""
    findings: list[dict[str, Any]] = []
    for v in drc_json.get("violations", []):
        vtype = str(v.get("type", "")).lower()
        desc = str(v.get("description", "")).lower()
        if "thermal" in vtype or "starved" in vtype or "thermal" in desc or "starved" in desc:
            items = v.get("items", [])
            pos = items[0].get("pos", {}) if items else {}
            item_desc = items[0].get("description", "") if items else ""
            item_uuids = [str(it.get("uuid", "")) for it in items if it.get("uuid")]
            item_descs = [str(it.get("description", "")) for it in items if it.get("description")]
            findings.append(
                {
                    "type": v.get("type", ""),
                    "severity": v.get("severity", ""),
                    "description": v.get("description", ""),
                    "item": item_desc,
                    "item_uuids": item_uuids,
                    "item_descs": item_descs,
                    "x_mm": pos.get("x"),
                    "y_mm": pos.get("y"),
                }
            )
    return findings


_PAD_DESC_RE = re.compile(r"\bpad\s+([^\s\[\]]+)(?:\s+\[[^\]]*\])?\s+of\s+([^\s,:;]+)", re.IGNORECASE)


def _match_drc_finding_to_pad_index(
    df: dict[str, Any],
    pads: list[dict[str, Any]],
) -> int | None:
    """Match a thermal DRC finding to at most ONE exact pad (UUID -> exact ref+pad -> single nearest <= 0.5 mm) (Thread #21)."""
    # 1. Exact pad UUID match
    uuids = set(df.get("item_uuids") or [])
    if uuids:
        for idx, pad in enumerate(pads):
            if pad.get("uuid") and pad["uuid"] in uuids:
                return idx

    # 2. Exact (ref, pad_number) parsed from KiCad item descriptions (e.g. "PTH pad 1 [GND] of J1")
    for desc in df.get("item_descs") or ([df.get("item", "")] if df.get("item") else []):
        m = _PAD_DESC_RE.search(desc)
        if m:
            pnum, ref = m.group(1), m.group(2)
            matches = [idx for idx, p in enumerate(pads) if p["ref"] == ref and p["pad"] == pnum]
            if len(matches) == 1:
                return matches[0]
            if len(matches) > 1 and df.get("x_mm") is not None and df.get("y_mm") is not None:
                dx, dy = float(df["x_mm"]), float(df["y_mm"])
                return min(matches, key=lambda idx: math.hypot(pads[idx]["x_mm"] - dx, pads[idx]["y_mm"] - dy))

    # 3. Single nearest pad within 0.5 mm (never fan out to neighbors)
    dx, dy = df.get("x_mm"), df.get("y_mm")
    if dx is not None and dy is not None:
        best_idx: int | None = None
        best_d = 0.500001
        for idx, pad in enumerate(pads):
            d = math.hypot(pad["x_mm"] - float(dx), pad["y_mm"] - float(dy))
            if d < best_d:
                best_d = d
                best_idx = idx
        return best_idx
    return None


def _match_pad_on_net(pads: list[dict[str, Any]], net_name: str, pin_id: str) -> int | None:
    target = pin_id.strip()
    if not target:
        return None
    for idx, pad in enumerate(pads):
        if pad["net"] != net_name:
            continue
        if target in (f"{pad['ref']}-{pad['pad']}", f"{pad['ref']}.{pad['pad']}", f"{pad['ref']}:{pad['pad']}"):
            return idx
    return None


def _dist_pt_seg_mm(px: float, py: float, ax: float, ay: float, bx: float, by: float) -> float:
    vx, vy = bx - ax, by - ay
    l2 = vx * vx + vy * vy
    if l2 <= 1e-12:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * vx + (py - ay) * vy) / l2))
    return math.hypot(px - (ax + t * vx), py - (ay + t * vy))


def _dist_seg_seg_mm(a1: tuple[float, float], a2: tuple[float, float], b1: tuple[float, float], b2: tuple[float, float]) -> float:
    # Check intersection first
    def orient(p: tuple[float, float], q: tuple[float, float], r: tuple[float, float]) -> float:
        return (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])

    o1, o2 = orient(a1, a2, b1), orient(a1, a2, b2)
    o3, o4 = orient(b1, b2, a1), orient(b1, b2, a2)
    if (o1 * o2 < 0.0) and (o3 * o4 < 0.0):
        return 0.0
    return min(
        _dist_pt_seg_mm(a1[0], a1[1], b1[0], b1[1], b2[0], b2[1]),
        _dist_pt_seg_mm(a2[0], a2[1], b1[0], b1[1], b2[0], b2[1]),
        _dist_pt_seg_mm(b1[0], b1[1], a1[0], a1[1], a2[0], a2[1]),
        _dist_pt_seg_mm(b2[0], b2[1], a1[0], a1[1], a2[0], a2[1]),
    )


def _group_parallel_vias_py(
    net_name: str,
    board: dict[str, Any],
    net_vias: list[dict[str, Any]],
    net_tracks: list[dict[str, Any]],
    net_pads: list[dict[str, Any]],
    filled_by_net_layer: dict[tuple[str, str], list[dict[str, Any]]],
) -> list[list[int]]:
    """Group same-net vias into electrically connected parallel transfer groups (Thread #22).

    Two vias belong to the same parallel transfer group iff they touch >= 2 copper layers
    (via tracks, arcs, pads, or filled plane polygons) and share the identical connected
    copper component on every touched layer. Pure plane-to-plane stitching vias (touching
    only filled polygons) are separated from pad-tap transfer groups.
    """
    if not net_vias:
        return []
    copper_layers = board["copper_layers"]
    layer_idx = {lyr: i for i, lyr in enumerate(copper_layers)}
    via_layer_comp: list[dict[str, int]] = [{} for _ in net_vias]
    via_touches_non_plane_copper: list[bool] = [False] * len(net_vias)

    for lyr in copper_layers:
        li = layer_idx[lyr]
        # Build copper primitives on this layer: ("seg", a, b, half_w_mm), ("pad", x, y, r_mm), ("poly", fp)
        prims: list[tuple[str, Any]] = []
        prim_is_poly: list[bool] = []
        for tr in net_tracks:
            if tr["layer"] != lyr:
                continue
            hw = max(0.01, tr["width_um"] * 0.0005)
            if tr.get("kind") == "arc":
                prims.append(("seg", (tr["start_mm"], tr["mid_mm"], hw)))
                prim_is_poly.append(False)
                prims.append(("seg", (tr["mid_mm"], tr["end_mm"], hw)))
                prim_is_poly.append(False)
            else:
                prims.append(("seg", (tr["start_mm"], tr["end_mm"], hw)))
                prim_is_poly.append(False)
        for p in net_pads:
            if lyr not in p["layers"]:
                continue
            pr = max(0.05, 0.5 * max(p["size_x_mm"], p["size_y_mm"]))
            prims.append(("pad", (p["x_mm"], p["y_mm"], pr)))
            prim_is_poly.append(False)
        for fp in filled_by_net_layer.get((net_name, lyr), []):
            prims.append(("poly", fp))
            prim_is_poly.append(True)

        non_via_count = len(prims)
        if non_via_count == 0:
            continue

        via_entries: list[tuple[int, float, float, float]] = []
        for vi, v in enumerate(net_vias):
            s_i = layer_idx.get(v["start_layer"], 0)
            e_i = layer_idx.get(v["end_layer"], len(copper_layers) - 1)
            lo, hi = (s_i, e_i) if s_i <= e_i else (e_i, s_i)
            if lo <= li <= hi:
                via_entries.append((vi, v["x_mm"], v["y_mm"], max(0.05, v["size_um"] * 0.0005)))
        if not via_entries:
            continue

        total_n = non_via_count + len(via_entries)
        parent = list(range(total_n))

        def find(x: int) -> int:
            while parent[x] != x:
                parent[x] = parent[parent[x]]
                x = parent[x]
            return x

        def union(a: int, b: int) -> None:
            ra, rb = find(a), find(b)
            if ra != rb:
                parent[rb] = ra

        def prim_touch(i: int, j: int) -> bool:
            ki, di = prims[i]
            kj, dj = prims[j]
            tol = 0.02
            if ki == "seg" and kj == "seg":
                return _dist_seg_seg_mm(di[0], di[1], dj[0], dj[1]) <= di[2] + dj[2] + tol
            if ki == "pad" and kj == "pad":
                return math.hypot(di[0] - dj[0], di[1] - dj[1]) <= di[2] + dj[2] + tol
            if ki == "seg" and kj == "pad":
                return _dist_pt_seg_mm(dj[0], dj[1], di[0][0], di[0][1], di[1][0], di[1][1]) <= di[2] + dj[2] + tol
            if ki == "pad" and kj == "seg":
                return _dist_pt_seg_mm(di[0], di[1], dj[0][0], dj[0][1], dj[1][0], dj[1][1]) <= di[2] + dj[2] + tol
            if ki == "poly" and kj == "pad":
                return _point_in_any_filled(dj[0], dj[1], [di])
            if kj == "poly" and ki == "pad":
                return _point_in_any_filled(di[0], di[1], [dj])
            if ki == "poly" and kj == "seg":
                return _point_in_any_filled(dj[0][0], dj[0][1], [di]) or _point_in_any_filled(dj[1][0], dj[1][1], [di])
            if kj == "poly" and ki == "seg":
                return _point_in_any_filled(di[0][0], di[0][1], [dj]) or _point_in_any_filled(di[1][0], di[1][1], [dj])
            return False

        for i in range(non_via_count):
            for j in range(i + 1, non_via_count):
                if prim_touch(i, j):
                    union(i, j)

        for v_off, (vi, vx, vy, vr) in enumerate(via_entries):
            v_node = non_via_count + v_off
            for i in range(non_via_count):
                ki, di = prims[i]
                touched = False
                if ki == "seg":
                    touched = _dist_pt_seg_mm(vx, vy, di[0][0], di[0][1], di[1][0], di[1][1]) <= di[2] + vr + 0.02
                elif ki == "pad":
                    touched = math.hypot(vx - di[0], vy - di[1]) <= di[2] + vr + 0.02
                elif ki == "poly":
                    touched = _point_in_any_filled(vx, vy, [di])
                if touched:
                    union(i, v_node)
                    if not prim_is_poly[i]:
                        via_touches_non_plane_copper[vi] = True

        copper_roots = {find(i) for i in range(non_via_count)}
        for v_off, (vi, _, _, _) in enumerate(via_entries):
            r = find(non_via_count + v_off)
            if r in copper_roots:
                via_layer_comp[vi][lyr] = r

    # If any vias touch non-plane copper (tracks/arcs/pads), audit pad-tap transfer vias separately
    # from pure plane-to-plane stitching vias so stitching vias cannot inflate tap capacity.
    active_vias = [vi for vi in range(len(net_vias)) if via_touches_non_plane_copper[vi]]
    if not active_vias:
        active_vias = list(range(len(net_vias)))

    by_sig: dict[tuple[tuple[str, int], ...], list[int]] = {}
    groups: list[list[int]] = []
    for vi in active_vias:
        sig = tuple(sorted(via_layer_comp[vi].items()))
        if len(sig) >= 2:
            by_sig.setdefault(sig, []).append(vi)
        else:
            groups.append([vi])
    for grp in by_sig.values():
        groups.append(grp)
    return groups


def _apply_starved_thermal_fixes(pcb_text: str, starved_entries: list[dict[str, Any]]) -> tuple[str, list[dict[str, Any]]]:
    """Surgically upgrade starved pads in `.kicad_pcb` to solid zone connect `(zone_connect 2)`."""
    by_span: dict[tuple[int, int], dict[str, Any]] = {}
    for st in starved_entries:
        span = (st.get("pad_start"), st.get("pad_end"))
        if span[0] is None or span[1] is None:
            continue
        by_span[span] = st

    edits: list[tuple[int, int, str]] = []
    actions: list[dict[str, Any]] = []
    for (s0, s1), st in sorted(by_span.items(), key=lambda kv: kv[0][0], reverse=True):
        snippet = pcb_text[s0:s1]
        if re.search(r"\(zone_connect\s+\d+\)", snippet):
            new_snippet = re.sub(r"\(zone_connect\s+\d+\)", "(zone_connect 2)", snippet, count=1)
        else:
            close_idx = snippet.rfind(")")
            if close_idx < 0:
                continue
            new_snippet = snippet[:close_idx] + " (zone_connect 2)" + snippet[close_idx:]
        edits.append((s0, s1, new_snippet))
        actions.append(
            {
                "ref": st["ref"],
                "pad": st["pad"],
                "net": st["net"],
                "layer": st["layer"],
                "action": "set_pad_zone_connect_solid",
            }
        )

    out = pcb_text
    for s0, s1, repl in edits:
        out = out[:s0] + repl + out[s1:]
    actions.reverse()
    return out, actions


# ---------------------------------------------------------------------------
# Core post-refill audit engine
# ---------------------------------------------------------------------------


def _evaluate_board_state(
    board: dict[str, Any],
    drc_json: dict[str, Any] | None,
    baseline_drc_json: dict[str, Any] | None,
    net_currents: dict[str, dict[str, Any]],
    default_temp_rise_c: float,
    min_spokes: int,
) -> dict[str, Any]:
    # 1. DRC summary (stable item-identity signatures, Thread #30), unconnected items (#24), and DRC presence (#25)
    drc_checked = drc_json is not None
    drc_errors = _drc_error_signatures(drc_json) if drc_json else []
    base_errors = _drc_error_signatures(baseline_drc_json) if baseline_drc_json else []
    new_errors = Counter(drc_errors) - Counter(base_errors) if baseline_drc_json else Counter(drc_errors)
    new_drc_error_count = sum(new_errors.values())

    unconnected_items = list(drc_json.get("unconnected_items", [])) if drc_json else []
    unconn_sigs = _unconnected_signatures(drc_json) if drc_json else []
    base_unconn_sigs = _unconnected_signatures(baseline_drc_json) if baseline_drc_json else []
    new_unconn_counter = Counter(unconn_sigs) - Counter(base_unconn_sigs) if baseline_drc_json else Counter(unconn_sigs)
    # KiCad can cut a long list short. The number of new items is then not known, and the check fails.
    complete = all(ns.open_count(sigs) is not None for sigs in (unconn_sigs, base_unconn_sigs))
    new_unconnected_count = sum(new_unconn_counter.values()) if complete else None

    drc_starved = _extract_drc_starved_thermals(drc_json) if drc_json else []
    drc_starved_pad_idx: dict[int, int | None] = {
        di: _match_drc_finding_to_pad_index(df, board["pads"]) for di, df in enumerate(drc_starved)
    }

    # Index filled polygons by (net, layer) for electrical connectivity, while keeping each zone's own
    # polygons separate for per-zone fill accounting (Thread #31).
    filled_by_net_layer: dict[tuple[str, str], list[dict[str, Any]]] = {}
    zones_by_net: dict[str, list[dict[str, Any]]] = {}
    for z in board["zones"]:
        zones_by_net.setdefault(z["net"], []).append(z)
        for fp in z["filled_polygons"]:
            filled_by_net_layer.setdefault((z["net"], fp["layer"]), []).append(fp)

    # 2. Zone fill, isolated pads, and geometric + DRC thermal spoke audit
    zone_summaries: list[dict[str, Any]] = []
    isolated_pads: list[dict[str, Any]] = []
    thermal_audits: list[dict[str, Any]] = []
    starved_thermals: list[dict[str, Any]] = []
    matched_drc_starved: set[int] = set()

    for z in board["zones"]:
        znet = z["net"]
        for lyr in z["layers"]:
            # Thread #31: count fill from THIS zone's own filled polygons only.
            own_fpolys = [fp for fp in z["filled_polygons"] if fp["layer"] == lyr]
            total_area = round(sum(fp["area_mm2"] for fp in own_fpolys), 3)
            zone_summaries.append(
                {
                    "name": z["name"],
                    "net": znet,
                    "layer": lyr,
                    "connect_pads_mode": z["connect_pads_mode"],
                    "copper_thickness_um": board["copper_thickness_um"].get(lyr, DEFAULT_OUTER_THICKNESS_UM),
                    "thickness_source": board["thickness_source"].get(lyr, "default"),
                    "filled_polygon_count": len(own_fpolys),
                    "filled_area_mm2": total_area,
                }
            )
            layer_fpolys = filled_by_net_layer.get((znet, lyr), [])
            for pad_idx, pad in enumerate(board["pads"]):
                if pad["net"] != znet or lyr not in pad["layers"]:
                    continue
                if not _in_zone(pad, z):
                    continue

                # Thread #32: distinguish absent override (None) from explicit (zone_connect 0) and connect_pads no/thru_hole_only.
                zc = pad.get("zone_connect")
                zmode = z["connect_pads_mode"]
                if zc == 0:
                    continue
                if zc is None:
                    if zmode == "no":
                        continue
                    if zmode == "thru_hole_only" and pad["pad_type"] != "thru_hole":
                        continue
                    is_solid = zmode == "yes"
                else:
                    if zc == 3 and pad["pad_type"] != "thru_hole":
                        continue
                    is_solid = zc == 2

                # Thread #21: attribute each DRC starved-thermal finding ONLY to its single matched pad.
                drc_hit = False
                for di, matched_pi in drc_starved_pad_idx.items():
                    if matched_pi == pad_idx:
                        drc_hit = True
                        matched_drc_starved.add(di)

                spoke_info = count_pad_thermal_spokes(pad, z, layer_fpolys)
                if is_solid and spoke_info["connection_type"] == "solid":
                    conn_type = "solid"
                else:
                    conn_type = spoke_info["connection_type"]

                touches_fill = (
                    conn_type == "solid"
                    or spoke_info["spoke_count"] > 0
                    or _point_in_any_filled(pad["x_mm"], pad["y_mm"], layer_fpolys)
                )
                if not touches_fill:
                    isolated_pads.append(
                        {
                            "ref": pad["ref"],
                            "pad": pad["pad"],
                            "net": znet,
                            "layer": lyr,
                            "x_mm": round(pad["x_mm"], 3),
                            "y_mm": round(pad["y_mm"], 3),
                        }
                    )

                is_starved = drc_hit or (
                    conn_type == "thermal" and not is_solid and spoke_info["spoke_count"] < min_spokes
                )
                ta = {
                    "ref": pad["ref"],
                    "pad": pad["pad"],
                    "net": znet,
                    "layer": lyr,
                    "pad_type": pad["pad_type"],
                    "x_mm": round(pad["x_mm"], 3),
                    "y_mm": round(pad["y_mm"], 3),
                    "connection_type": conn_type,
                    "spoke_count": spoke_info["spoke_count"],
                    "spoke_widths_um": spoke_info["spoke_widths_um"],
                    "min_spoke_width_um": spoke_info["min_spoke_width_um"],
                    "total_spoke_width_um": spoke_info["total_spoke_width_um"],
                    "drc_flagged": drc_hit,
                    "starved": is_starved,
                    "pad_start": pad["start"],
                    "pad_end": pad["end"],
                }
                thermal_audits.append(ta)
                if is_starved:
                    starved_thermals.append(ta)

    # Preserve any unmatched KiCad DRC starved-thermal violations.
    for di, df in enumerate(drc_starved):
        if di not in matched_drc_starved:
            starved_thermals.append(
                {
                    "ref": "",
                    "pad": "",
                    "net": "",
                    "layer": "",
                    "pad_type": "",
                    "x_mm": df.get("x_mm"),
                    "y_mm": df.get("y_mm"),
                    "connection_type": "thermal",
                    "spoke_count": 0,
                    "spoke_widths_um": [],
                    "min_spoke_width_um": 0.0,
                    "total_spoke_width_um": 0.0,
                    "drc_flagged": True,
                    "starved": True,
                    "drc_description": df.get("description", ""),
                }
            )

    # 3. Per-net IPC-2152 bottleneck capacity audit (tracks + arcs, grouped vias, thermal spokes, pour necks)
    audited_nets = sorted(set(net_currents.keys()) | set(zones_by_net.keys()))
    all_tracks = list(board["segments"]) + list(board.get("arcs", []))
    net_audits: list[dict[str, Any]] = []
    capacity_failures = 0
    unresolved_declared = 0

    # Check if any unconnected_item explicitly references an audited declared-current net (Thread #24).
    audited_unconnected_nets: set[str] = set()
    for u in unconnected_items:
        blob = " ".join(
            [str(u.get("description", ""))] + [str(it.get("description", "")) for it in u.get("items", [])]
        )
        for net_name in net_currents:
            if f"[{net_name}]" in blob or f"'{net_name}'" in blob or f'"{net_name}"' in blob:
                audited_unconnected_nets.add(net_name)

    for net_name in audited_nets:
        cur_spec = net_currents.get(net_name)
        net_tracks = [t for t in all_tracks if t["net"] == net_name]
        net_segs = [s for s in board["segments"] if s["net"] == net_name]
        net_arcs = [a for a in board.get("arcs", []) if a["net"] == net_name]
        net_vias = [v for v in board["vias"] if v["net"] == net_name]
        net_zones = zones_by_net.get(net_name, [])
        net_pads = [p for p in board["pads"] if p["net"] == net_name]
        net_iso = [ip for ip in isolated_pads if ip["net"] == net_name]
        net_starved = [st for st in starved_thermals if st["net"] == net_name]

        if cur_spec is None:
            net_audits.append(
                {
                    "net": net_name,
                    "status": "unresolved",
                    "has_declared_current": False,
                    "declared_current_a": 0.0,
                    "temp_rise_c": default_temp_rise_c,
                    "unresolved_reason": "no declared current supplied",
                    "segment_count": len(net_segs),
                    "arc_count": len(net_arcs),
                    "via_count": len(net_vias),
                    "zone_count": len(net_zones),
                    "isolated_pad_count": len(net_iso),
                    "starved_thermal_count": len(net_starved),
                }
            )
            continue

        # Reconcile all declarations for this net (Threads #20 & #29): bind from/to endpoints,
        # aggregate simultaneous loads sharing a terminal, and flag disjoint unmodeled multi-connections.
        raw_specs = cur_spec.get("specs") or [
            {
                "net": net_name,
                "current_a": cur_spec["current_a"],
                "temp_rise_c": cur_spec.get("temp_rise_c", default_temp_rise_c),
                "from": cur_spec.get("from", ""),
                "to": cur_spec.get("to", ""),
            }
        ]
        net_level_demands: list[tuple[float, float]] = []
        valid_conns: list[tuple[int, int, float, float]] = []
        reconcile_error: str | None = None

        for sp in raw_specs:
            fpin = str(sp.get("from", "") or "").strip()
            tpin = str(sp.get("to", "") or "").strip()
            ca = float(sp["current_a"])
            dt = float(sp.get("temp_rise_c", default_temp_rise_c))
            if not fpin and not tpin:
                net_level_demands.append((ca, dt))
                continue
            if not fpin or not tpin:
                reconcile_error = f"connection demand on net '{net_name}' is missing from/to endpoint"
                break
            fpi = _match_pad_on_net(board["pads"], net_name, fpin)
            tpi = _match_pad_on_net(board["pads"], net_name, tpin)
            if fpi is None:
                reconcile_error = f"connection endpoint '{fpin}' not found on net '{net_name}'"
                break
            if tpi is None:
                reconcile_error = f"connection endpoint '{tpin}' not found on net '{net_name}'"
                break
            if fpi == tpi:
                reconcile_error = f"connection endpoints '{fpin}' and '{tpin}' refer to the same pad"
                break
            valid_conns.append((fpi, tpi, ca, dt))

        eval_demands: list[tuple[float, float]] = list(net_level_demands) + [
            (ca, dt) for _, _, ca, dt in valid_conns
        ]
        if reconcile_error is None and len(valid_conns) >= 2:
            incident: dict[int, list[tuple[float, float]]] = {}
            for fpi, tpi, ca, dt in valid_conns:
                incident.setdefault(fpi, []).append((ca, dt))
                incident.setdefault(tpi, []).append((ca, dt))
            has_common_root = False
            for pi, cdem in incident.items():
                if len(cdem) >= 2:
                    if len(cdem) == len(valid_conns):
                        has_common_root = True
                    eval_demands.append((sum(c for c, _ in cdem), min(d for _, d in cdem)))
            if not has_common_root and not net_level_demands:
                reconcile_error = (
                    f"multiple connection demands on net '{net_name}' lack a shared terminal or "
                    "concurrency model; declare a net-level aggregate current"
                )

        if reconcile_error is not None:
            unresolved_declared += 1
            net_audits.append(
                {
                    "net": net_name,
                    "status": "unresolved",
                    "has_declared_current": True,
                    "declared_current_a": cur_spec["current_a"],
                    "temp_rise_c": cur_spec.get("temp_rise_c", default_temp_rise_c),
                    "effective_ampacity_a": 0.0,
                    "ampacity_margin": 0.0,
                    "unresolved_reason": reconcile_error,
                    "bottleneck": None,
                    "checks": [],
                    "segment_count": len(net_segs),
                    "arc_count": len(net_arcs),
                    "via_count": len(net_vias),
                    "zone_count": len(net_zones),
                    "isolated_pad_count": len(net_iso),
                    "starved_thermal_count": len(net_starved),
                }
            )
            continue

        # Evaluate bottlenecks across ALL reconciled (current_a, temp_rise_c) demands and pick worst margin!
        via_groups = _group_parallel_vias_py(
            net_name, board, net_vias, net_tracks, net_pads, filled_by_net_layer
        )
        bottlenecks: list[dict[str, Any]] = []
        gov_cur_a = max(ca for ca, _ in eval_demands)
        gov_dt_c = min(dt for _, dt in eval_demands)

        # 3a. Narrowest routed track segment OR copper arc (evaluated at its layer's exact copper weight, Thread #17)
        worst_seg: dict[str, Any] | None = None
        for tr in net_tracks:
            lyr = tr["layer"]
            t_um = board["copper_thickness_um"].get(lyr, DEFAULT_OUTER_THICKNESS_UM)
            tsrc = board["thickness_source"].get(lyr, "default")
            is_outer = board["is_outer"].get(lyr, True)
            for cur_a, dt_c in eval_demands:
                amp = ipc.ipc2152_universal_ampacity_a(tr["width_um"], t_um, is_outer, dt_c)
                req_w = ipc.ipc2152_universal_width_um(cur_a, t_um, is_outer, dt_c)
                rec = {
                    "kind": "arc" if tr.get("kind") == "arc" else "track",
                    "layer": lyr,
                    "copper_thickness_um": t_um,
                    "thickness_source": tsrc,
                    "measured_um": round(tr["width_um"], 2),
                    "required_um": round(req_w, 2),
                    "declared_current_a": cur_a,
                    "temp_rise_c": dt_c,
                    "capacity_a": round(amp, 4),
                    "margin": round(amp / cur_a, 4),
                    "location_mm": [round(tr["start_mm"][0], 3), round(tr["start_mm"][1], 3)],
                }
                if worst_seg is None or rec["margin"] < worst_seg["margin"]:
                    worst_seg = rec
        if worst_seg is not None:
            bottlenecks.append(worst_seg)

        # 3b. Via barrel parallel capacity grouped by electrically connected transfer group (Thread #22)
        worst_via: dict[str, Any] | None = None
        for grp in via_groups:
            gvias = [net_vias[vi] for vi in grp]
            for cur_a, dt_c in eval_demands:
                per_via_amps = [
                    via_barrel_ampacity_a(v["drill_um"], board["board_thickness_um"], DEFAULT_VIA_PLATING_UM, dt_c)
                    for v in gvias
                ]
                single_min = min(per_via_amps)
                group_amp = sum(per_via_amps) * (DEFAULT_VIA_SHARING_FACTOR if len(gvias) > 1 else 1.0)
                req_vias = max(1, math.ceil(cur_a / (single_min * DEFAULT_VIA_SHARING_FACTOR) - 1e-12))
                rec = {
                    "kind": "via",
                    "layer": f"{gvias[0]['start_layer']}->{gvias[0]['end_layer']}",
                    "copper_thickness_um": DEFAULT_VIA_PLATING_UM,
                    "thickness_source": "default",
                    "measured_um": round(min(v["drill_um"] for v in gvias), 1),
                    "required_um": round(min(v["drill_um"] for v in gvias), 1),
                    "placed_vias": len(gvias),
                    "total_net_vias": len(net_vias),
                    "required_vias": req_vias,
                    "declared_current_a": cur_a,
                    "temp_rise_c": dt_c,
                    "capacity_a": round(group_amp, 4),
                    "margin": round(group_amp / cur_a, 4),
                    "location_mm": [round(gvias[0]["x_mm"], 3), round(gvias[0]["y_mm"], 3)],
                }
                if worst_via is None or rec["margin"] < worst_via["margin"]:
                    worst_via = rec
        if worst_via is not None:
            bottlenecks.append(worst_via)

        # 3c. Thermal-spoke aggregate capacity (only for thermal-relieved pads on this net)
        worst_spoke: dict[str, Any] | None = None
        for ta in thermal_audits:
            if ta["net"] != net_name or ta["connection_type"] == "solid":
                continue
            lyr = ta["layer"]
            t_um = board["copper_thickness_um"].get(lyr, DEFAULT_OUTER_THICKNESS_UM)
            tsrc = board["thickness_source"].get(lyr, "default")
            is_outer = board["is_outer"].get(lyr, True)
            tot_w = ta["total_spoke_width_um"]
            for cur_a, dt_c in eval_demands:
                cap_a = (
                    ipc.ipc2152_universal_ampacity_a(tot_w, t_um, is_outer, dt_c) * DEFAULT_SPOKE_SHARING_FACTOR
                    if tot_w > 0.0
                    else 0.0
                )
                req_w = ipc.ipc2152_universal_width_um(cur_a / DEFAULT_SPOKE_SHARING_FACTOR, t_um, is_outer, dt_c)
                rec = {
                    "kind": "thermal_spoke",
                    "layer": lyr,
                    "ref": ta["ref"],
                    "pad": ta["pad"],
                    "spoke_count": ta["spoke_count"],
                    "copper_thickness_um": t_um,
                    "thickness_source": tsrc,
                    "measured_um": round(tot_w, 1),
                    "required_um": round(req_w, 1),
                    "declared_current_a": cur_a,
                    "temp_rise_c": dt_c,
                    "capacity_a": round(cap_a, 4),
                    "margin": round(cap_a / cur_a, 4),
                    "location_mm": [ta["x_mm"], ta["y_mm"]],
                }
                if worst_spoke is None or rec["margin"] < worst_spoke["margin"]:
                    worst_spoke = rec
        if worst_spoke is not None:
            bottlenecks.append(worst_spoke)

        # 3d. Filled pour neck width between terminals inside each filled zone layer (Thread #19)
        worst_neck: dict[str, Any] | None = None
        for z in net_zones:
            for lyr in z["layers"]:
                own_fpolys = [fp for fp in z["filled_polygons"] if fp["layer"] == lyr]
                if not own_fpolys:
                    continue
                terms = [
                    (p["x_mm"], p["y_mm"])
                    for p in net_pads
                    if lyr in p["layers"]
                    and _in_zone(p, z)
                ] + [
                    (v["x_mm"], v["y_mm"])
                    for v in net_vias
                    if _in_zone(v, z)
                ]
                neck = measure_pour_neck_width_um(own_fpolys, terms)
                if neck is None:
                    continue
                t_um = board["copper_thickness_um"].get(lyr, DEFAULT_OUTER_THICKNESS_UM)
                tsrc = board["thickness_source"].get(lyr, "default")
                is_outer = board["is_outer"].get(lyr, True)
                for cur_a, dt_c in eval_demands:
                    cap_a = (
                        ipc.ipc2152_universal_ampacity_a(neck["neck_width_um"], t_um, is_outer, dt_c)
                        if neck["neck_width_um"] > 0.0
                        else 0.0
                    )
                    req_w = ipc.ipc2152_universal_width_um(cur_a, t_um, is_outer, dt_c)
                    rec = {
                        "kind": "pour_neck",
                        "layer": lyr,
                        "copper_thickness_um": t_um,
                        "thickness_source": tsrc,
                        "measured_um": neck["neck_width_um"],
                        "required_um": round(req_w, 2),
                        "declared_current_a": cur_a,
                        "temp_rise_c": dt_c,
                        "capacity_a": round(cap_a, 4),
                        "margin": round(cap_a / cur_a, 4),
                        "location_mm": neck["location_mm"],
                    }
                    if worst_neck is None or rec["margin"] < worst_neck["margin"]:
                        worst_neck = rec
        if worst_neck is not None:
            bottlenecks.append(worst_neck)

        # Pick limiting bottleneck
        if net_name in audited_unconnected_nets:
            limiting = {
                "kind": "unconnected",
                "layer": "",
                "copper_thickness_um": 0.0,
                "thickness_source": "default",
                "measured_um": 0.0,
                "required_um": 0.0,
                "capacity_a": 0.0,
                "margin": 0.0,
                "location_mm": [0.0, 0.0],
            }
        elif net_iso:
            limiting = {
                "kind": "isolated_pad",
                "layer": net_iso[0]["layer"],
                "copper_thickness_um": board["copper_thickness_um"].get(net_iso[0]["layer"], DEFAULT_OUTER_THICKNESS_UM),
                "thickness_source": board["thickness_source"].get(net_iso[0]["layer"], "default"),
                "measured_um": 0.0,
                "required_um": 0.0,
                "capacity_a": 0.0,
                "margin": 0.0,
                "location_mm": [net_iso[0]["x_mm"], net_iso[0]["y_mm"]],
            }
        elif bottlenecks:
            limiting = min(bottlenecks, key=lambda b: b["margin"])
            gov_cur_a = limiting.get("declared_current_a", gov_cur_a)
            gov_dt_c = limiting.get("temp_rise_c", gov_dt_c)
        else:
            limiting = None

        if limiting is None:
            status = "unresolved"
            unresolved_declared += 1
            eff_amp = 0.0
            margin = 0.0
        else:
            eff_amp = limiting["capacity_a"]
            margin = limiting["margin"]
            status = (
                "pass"
                if (
                    margin >= 1.0 - 1e-6
                    and not net_iso
                    and not net_starved
                    and net_name not in audited_unconnected_nets
                )
                else "fail"
            )
            if status == "fail":
                capacity_failures += 1

        net_audits.append(
            {
                "net": net_name,
                "status": status,
                "has_declared_current": True,
                "declared_current_a": gov_cur_a,
                "temp_rise_c": gov_dt_c,
                "effective_ampacity_a": eff_amp,
                "ampacity_margin": margin,
                "bottleneck": limiting,
                "checks": bottlenecks,
                "segment_count": len(net_segs),
                "arc_count": len(net_arcs),
                "via_count": len(net_vias),
                "zone_count": len(net_zones),
                "isolated_pad_count": len(net_iso),
                "starved_thermal_count": len(net_starved),
            }
        )

    # Strip internal byte offsets before emitting public JSON.
    public_starved = [
        {k: v for k, v in st.items() if k not in ("pad_start", "pad_end")} for st in starved_thermals
    ]
    public_thermals = [
        {k: v for k, v in ta.items() if k not in ("pad_start", "pad_end")} for ta in thermal_audits
    ]

    overall_pass = (
        drc_checked
        and new_drc_error_count == 0
        and new_unconnected_count == 0
        and len(audited_unconnected_nets) == 0
        and len(isolated_pads) == 0
        and len(starved_thermals) == 0
        and capacity_failures == 0
        and unresolved_declared == 0
        and all(z["filled_polygon_count"] > 0 for z in zone_summaries)
    )

    return {
        "schema_version": "1",
        "pass": overall_pass,
        "summary": {
            "drc_checked": drc_checked,
            "drc_errors_total": len(drc_errors),
            "new_drc_errors": new_drc_error_count,
            "unconnected_items": ns.open_count(unconnected_items),
            "new_unconnected_items": new_unconnected_count,
            "zone_count": len(zone_summaries),
            "unfilled_zones": sum(1 for z in zone_summaries if z["filled_polygon_count"] == 0),
            "isolated_pads": len(isolated_pads),
            "starved_thermals": len(starved_thermals),
            "capacity_failures": capacity_failures,
            "unresolved_declared": unresolved_declared,
        },
        "stackup": {
            "board_thickness_um": board["board_thickness_um"],
            "copper_thickness_um": board["copper_thickness_um"],
            "thickness_source": board["thickness_source"],
        },
        "zones": zone_summaries,
        "isolated_pads": isolated_pads,
        "starved_thermals": public_starved,
        "thermal_audits": public_thermals,
        "nets": net_audits,
        "_raw_starved": starved_thermals,
    }


def audit_refilled_board(
    pcb_path: str,
    *,
    net_currents: dict[str, dict[str, Any]] | None = None,
    default_temp_rise_c: float = ipc.DEFAULT_DELTA_T_C,
    min_spokes: int = 2,
    fix_starved_thermals: bool = False,
    filled_out: str | None = None,
    baseline_drc_path: str | None = None,
    drc_json_path: str | None = None,
    skip_refill: bool = False,
    kicad_cli: str | None = None,
) -> dict[str, Any]:
    """Run KiCad 10.0.8 refill + DRC (unless `skip_refill`) and full post-refill copper/thermal audit."""
    currents = dict(net_currents or {})
    baseline_drc = None
    if baseline_drc_path:
        with open(baseline_drc_path, encoding="utf-8") as f:
            baseline_drc = json.load(f)

    if skip_refill:
        with open(pcb_path, encoding="utf-8") as f:
            pcb_text = f.read()
        drc_data = None
        if drc_json_path:
            with open(drc_json_path, encoding="utf-8") as f:
                drc_data = json.load(f)
        board = parse_kicad_pcb_text(pcb_text)
        report = _evaluate_board_state(board, drc_data, baseline_drc, currents, default_temp_rise_c, min_spokes)
        report.pop("_raw_starved", None)
        report["recovery"] = {
            "applied": False,
            "actions": [],
            "starved_before": report["summary"]["starved_thermals"],
            "starved_after": report["summary"]["starved_thermals"],
        }
        return report

    cli = find_kicad_cli(kicad_cli)
    if not cli:
        raise RuntimeError("kicad-cli not found; pass --kicad-cli PATH or install KiCad 10")

    with tempfile.TemporaryDirectory(prefix="hr_verify_refill_") as tmpdir:
        base_name = os.path.basename(pcb_path)
        stem = os.path.splitext(base_name)[0]
        work_pcb = os.path.join(tmpdir, base_name)
        shutil.copy2(pcb_path, work_pcb)
        src_dir = os.path.dirname(os.path.abspath(pcb_path))
        for ext in (".kicad_pro", ".kicad_dru"):
            aux = os.path.join(src_dir, stem + ext)
            if os.path.isfile(aux):
                shutil.copy2(aux, os.path.join(tmpdir, stem + ext))

        drc_path = os.path.join(tmpdir, "drc_pass1.json")
        drc_data = _run_kicad_drc_refill(cli, work_pcb, drc_path)
        with open(work_pcb, encoding="utf-8") as f:
            refilled_text = f.read()
        board = parse_kicad_pcb_text(refilled_text)
        report = _evaluate_board_state(board, drc_data, baseline_drc, currents, default_temp_rise_c, min_spokes)
        raw_starved = report.pop("_raw_starved", [])
        starved_before = len(raw_starved)

        recovery: dict[str, Any] = {
            "applied": False,
            "actions": [],
            "starved_before": starved_before,
            "starved_after": starved_before,
        }

        if fix_starved_thermals and raw_starved:
            fixed_text, actions = _apply_starved_thermal_fixes(refilled_text, raw_starved)
            if actions:
                with open(work_pcb, "w", encoding="utf-8") as f:
                    f.write(fixed_text)
                drc_path2 = os.path.join(tmpdir, "drc_pass2.json")
                drc_data2 = _run_kicad_drc_refill(cli, work_pcb, drc_path2)
                with open(work_pcb, encoding="utf-8") as f:
                    refilled_text = f.read()
                board2 = parse_kicad_pcb_text(refilled_text)
                report = _evaluate_board_state(
                    board2, drc_data2, baseline_drc, currents, default_temp_rise_c, min_spokes
                )
                report.pop("_raw_starved", None)
                recovery = {
                    "applied": True,
                    "actions": actions,
                    "starved_before": starved_before,
                    "starved_after": report["summary"]["starved_thermals"],
                }

        if filled_out:
            os.makedirs(os.path.dirname(os.path.abspath(filled_out)), exist_ok=True)
            shutil.copy2(work_pcb, filled_out)

        report["recovery"] = recovery
        return report


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="Post-refill KiCad 10.0.8 copper capacity and starved-thermal spoke auditor."
    )
    ap.add_argument("pcb", help="Input .kicad_pcb file")
    ap.add_argument(
        "--net-current",
        action="append",
        default=[],
        help="Declared net current NET:CURRENT[A][@DELTAT[C]] (repeatable)",
    )
    ap.add_argument("--currents-file", default=None, help="JSON currents map file")
    ap.add_argument(
        "--temp-rise-c",
        type=float,
        default=None,
        help="Default temp rise in C (default 10; overrides currents-file default when passed explicitly)",
    )
    ap.add_argument("--min-spokes", type=int, default=2, help="Minimum required thermal spokes per pad (default 2)")
    ap.add_argument(
        "--fix-starved-thermals",
        action="store_true",
        help="Automatically recover starved thermal pads via solid zone connection and re-verify in KiCad",
    )
    ap.add_argument("--filled-out", default=None, help="Save refilled (and recovered) .kicad_pcb to FILE")
    ap.add_argument("--baseline-drc", default=None, help="Optional baseline DRC JSON for new-error diffing")
    ap.add_argument("--drc-json", default=None, help="Optional pre-computed DRC JSON (used with --skip-refill)")
    ap.add_argument("--skip-refill", action="store_true", help="Skip invoking kicad-cli (audit already-filled board)")
    ap.add_argument("--kicad-cli", default=None, help="Path to kicad-cli executable")
    ap.add_argument("--report", default=None, help="Write JSON audit report to FILE")
    ap.add_argument("--json", action="store_true", help="Print JSON report to stdout")
    args = ap.parse_args(argv)

    try:
        currents: dict[str, dict[str, Any]] = {}
        explicit_cli_dt = args.temp_rise_c is not None
        dt = args.temp_rise_c if explicit_cli_dt else ipc.DEFAULT_DELTA_T_C
        if not math.isfinite(dt) or dt < 1.0 or dt > 100.0:
            raise ValueError(f"invalid --temp-rise-c {dt} (must be in [1, 100])")
        if args.currents_file:
            currents, file_dt, _ = load_currents_file(args.currents_file, dt)
            if explicit_cli_dt:
                # Thread #33: explicit CLI --temp-rise-c overrides file default on entries without per-entry override.
                _apply_cli_temp_rise_override(currents, dt)
            else:
                dt = file_dt
        for spec in args.net_current:
            parsed = parse_net_current_spec(spec, dt)
            net_name = parsed["net"]
            if net_name not in currents:
                currents[net_name] = {
                    "net": net_name,
                    "current_a": parsed["current_a"],
                    "temp_rise_c": parsed["temp_rise_c"],
                    "explicit_dt": parsed["explicit_dt"],
                    "specs": [parsed],
                }
            else:
                currents[net_name].setdefault("specs", []).append(parsed)
                if parsed["current_a"] > currents[net_name]["current_a"]:
                    currents[net_name]["current_a"] = parsed["current_a"]
                    currents[net_name]["temp_rise_c"] = parsed["temp_rise_c"]

        report = audit_refilled_board(
            args.pcb,
            net_currents=currents,
            default_temp_rise_c=dt,
            min_spokes=args.min_spokes,
            fix_starved_thermals=args.fix_starved_thermals,
            filled_out=args.filled_out,
            baseline_drc_path=args.baseline_drc,
            drc_json_path=args.drc_json,
            skip_refill=args.skip_refill,
            kicad_cli=args.kicad_cli,
        )
    except Exception as exc:  # noqa: BLE001
        print(f"error: {exc}", file=sys.stderr)
        return 1

    rendered = json.dumps(report, indent=2, sort_keys=True) + "\n"
    if args.report:
        with open(args.report, "w", encoding="utf-8") as f:
            f.write(rendered)
    if args.json or not args.report:
        sys.stdout.write(rendered)
    return 0 if report["pass"] else 2


if __name__ == "__main__":
    raise SystemExit(main())
