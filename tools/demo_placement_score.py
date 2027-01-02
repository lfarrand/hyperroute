#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Score missing-part and full placement on all eight KiCad demos (Plan item 178).

This tool evaluates HyperRoute placement on all eight KiCad demo boards with designer
coordinates withheld from the placer. It saves separate SHA-256 digests for each
coordinate-scrubbed placer input and for the withheld designer reference coordinates.
It routes the designer control, uniform-weight placement, and inferred-weight placement
under identical KiCad project rules and checks fixed parts, floorplan fences, courtyard
overlap, filled zones, KiCad refilled connectivity, and KiCad DRC.

Pure Python standard library only (no `import pcbnew`).
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import statistics
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import placement_eval as pe  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402
import bench  # noqa: E402

SCHEMA_VERSION = 1
ROOT = Path(__file__).resolve().parents[1]
LABELS_PATH = ROOT / "bench" / "region_labels" / "labels.json"

ITEM46_MISSING_ROUTED_MIN_RATIO = 0.98
ITEM46_MISSING_LENGTH_MAX_DELTA = 0.15
ITEM46_MULTICHANNEL_ROUTED_BAR = 195
ITEM46_MULTICHANNEL_CONTROL_OFF_BOARD_PARTS = 19

_POWER_NET_RE = re.compile(
    r"^(?:\+|-)?\d+(?:\.\d+)?V|VCC|VDD|VIN|VOUT|VPP|VSYS|VBAT|VBUS|AVCC|DVCC|AVDD|DVDD|PWR",
    re.IGNORECASE,
)
_GND_NET_RE = re.compile(r"^(?:A|D|P|C)?GND\b|^VSS\b|^0V$", re.IGNORECASE)
_CAP_REF_RE = re.compile(r"^C\d+", re.IGNORECASE)
_IC_REF_RE = re.compile(r"^(?:U|IC)\d+", re.IGNORECASE)


def sha256_bytes(data):
    """Return the lowercase hexadecimal SHA-256 digest of bytes."""
    return hashlib.sha256(data).hexdigest()


def sha256_text(text):
    """Return the lowercase hexadecimal SHA-256 digest of UTF-8 text."""
    return sha256_bytes(text.encode("utf-8"))


@contextmanager
def serial_route_lock(lock_path):
    """Acquire an exclusive lock file atomically and always release it on exit."""
    if not lock_path:
        yield None
        return
    path = Path(lock_path)
    path.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(str(path), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
    try:
        os.write(fd, f"pid={os.getpid()}\nitem=178\n".encode("utf-8"))
        os.close(fd)
        fd = None
        yield str(path)
    finally:
        if fd is not None:
            os.close(fd)
        try:
            path.unlink()
        except FileNotFoundError:
            pass


# ---------------------------------------------------------------------------
# Geometry and hard-constraint verifiers
# ---------------------------------------------------------------------------

def point_in_polygon(pt, poly, *, eps=1e-4):
    """Return True if point `(x, y)` lies inside or on the boundary of polygon `poly`."""
    if len(poly) < 3:
        return False
    px, py = float(pt[0]), float(pt[1])
    n = len(poly)
    for i in range(n):
        x0, y0 = poly[i]
        x1, y1 = poly[(i + 1) % n]
        if pe._pt_seg_dist(px, py, x0, y0, x1, y1) <= eps:
            return True
    inside = False
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if ((yi > py) != (yj > py)) and (
            px < (xj - xi) * (py - yi) / ((yj - yi) or 1e-18) + xi
        ):
            inside = not inside
        j = i
    return inside


def footprint_is_on_board(fp, outline_pts, outline_bbox, *, tol_mm=0.05):
    """Return True if the footprint origin and all copper pad centers sit inside the outline."""
    if outline_pts and len(outline_pts) >= 3:
        check = lambda pt: point_in_polygon(pt, outline_pts, eps=tol_mm)
    else:
        minx, miny, maxx, maxy = outline_bbox
        check = lambda pt: (
            minx - tol_mm <= pt[0] <= maxx + tol_mm
            and miny - tol_mm <= pt[1] <= maxy + tol_mm
        )
    copper_pads = [p for p in fp.pads if p.layers]
    if copper_pads:
        return all(check((p.board_x_mm, p.board_y_mm)) for p in copper_pads)
    return check((fp.x_mm, fp.y_mm))


def classify_native_off_board_refs(pcb_text):
    """Return sorted references of unlocked footprints that sit outside Edge.Cuts."""
    board = pe.parse_kicad_pcb(pcb_text)
    off = []
    for fp in board.footprints:
        if not fp.ref or fp.locked:
            continue
        if not footprint_is_on_board(fp, board.outline_pts, board.outline_bbox):
            off.append(fp.ref)
    off.sort(key=lambda r: (pe._natural_ref_key(r), r))
    return off


def select_trial_movable_refs(pcb_text, *, trial_mode, fraction_step=10, fixed_refs=None):
    """Select movable and fixed references deterministically for a trial mode.

    Supported modes:
      - `native_missing`: move only unlocked parts that are natively off the board.
      - `synthetic_missing`: move natively off-board unlocked parts plus every N-th
        unlocked on-board part in natural reference order (at least one on-board part).
      - `all`: move all unlocked parts not listed in `fixed_refs`.
    """
    board = pe.parse_kicad_pcb(pcb_text)
    explicit_fixed = set(fixed_refs or ())
    locked_refs = sorted(
        [fp.ref for fp in board.footprints if fp.ref and fp.locked],
        key=lambda r: (pe._natural_ref_key(r), r),
    )
    unlocked = sorted(
        [fp for fp in board.footprints if fp.ref and not fp.locked and fp.ref not in explicit_fixed],
        key=lambda fp: (pe._natural_ref_key(fp.ref), fp.ref),
    )
    native_off = []
    on_board = []
    for fp in unlocked:
        if footprint_is_on_board(fp, board.outline_pts, board.outline_bbox):
            on_board.append(fp.ref)
        else:
            native_off.append(fp.ref)

    if trial_mode == "native_missing":
        movable = list(native_off)
        synthetic_removed = []
    elif trial_mode == "synthetic_missing":
        step = max(1, int(fraction_step))
        synthetic_removed = [ref for idx, ref in enumerate(on_board) if idx % step == 0]
        if not synthetic_removed and on_board:
            synthetic_removed = [on_board[0]]
        movable = sorted(
            set(native_off) | set(synthetic_removed),
            key=lambda r: (pe._natural_ref_key(r), r),
        )
    elif trial_mode == "all":
        movable = [fp.ref for fp in unlocked]
        synthetic_removed = []
    else:
        raise ValueError(f"Unsupported trial_mode: {trial_mode}")

    movable_set = set(movable)
    fixed = sorted(
        [fp.ref for fp in board.footprints if fp.ref and fp.ref not in movable_set],
        key=lambda r: (pe._natural_ref_key(r), r),
    )
    return {
        "trial_mode": trial_mode,
        "total_footprints": len(board.footprints),
        "locked_refs": locked_refs,
        "native_off_board_refs": native_off,
        "synthetic_removed_refs": synthetic_removed,
        "movable_refs": movable,
        "fixed_refs": fixed,
    }


def extract_reference_coordinates(pcb_text, movable_refs):
    """Extract canonical withheld designer coordinates for `movable_refs` and their SHA-256."""
    board = pe.parse_kicad_pcb(pcb_text)
    records = []
    for ref in sorted(set(movable_refs), key=lambda r: (pe._natural_ref_key(r), r)):
        fp = board.footprints_by_ref.get(ref)
        if fp is None:
            continue
        records.append({
            "ref": ref,
            "x_mm": round(fp.x_mm, 6),
            "y_mm": round(fp.y_mm, 6),
            "angle_deg": round(fp.angle_deg, 6),
            "layer": fp.layer,
        })
    canonical = json.dumps(records, sort_keys=True, separators=(",", ":")) + "\n"
    return records, sha256_text(canonical)


def prepare_withheld_trial_board(
    pcb_text,
    *,
    trial_mode,
    fraction_step=10,
    fixed_refs=None,
    staging_pitch_mm=10.0,
    staging_margin_mm=15.0,
):
    """Build a coordinate-scrubbed placer input and separate input/reference SHA-256 digests.

    Moving only the movable footprints in `pcb_text` changes `reference_coords_sha256`
    while leaving `prepared_pcb_text` and `prepared_input_sha256` byte-for-byte unchanged.
    """
    sel = select_trial_movable_refs(
        pcb_text,
        trial_mode=trial_mode,
        fraction_step=fraction_step,
        fixed_refs=fixed_refs,
    )
    ref_records, ref_sha = extract_reference_coordinates(pcb_text, sel["movable_refs"])
    prepared_text, stage_meta = pe.build_reference_free_board(
        pcb_text,
        fixed_refs=sel["fixed_refs"],
        staging_pitch_mm=staging_pitch_mm,
        staging_margin_mm=staging_margin_mm,
        strip_filled_polygons=True,
    )
    prepared_sha = sha256_text(prepared_text)
    source_sha = sha256_text(pcb_text)
    meta = {
        **sel,
        "reference_free": True,
        "original_movable_coordinates_discarded": True,
        "stripped_segments": stage_meta["stripped_segments"],
        "stripped_vias": stage_meta["stripped_vias"],
        "staging_origin_mm": stage_meta["staging_origin_mm"],
        "staging_pitch_mm": stage_meta["staging_pitch_mm"],
        "source_pcb_sha256": source_sha,
        "prepared_input_sha256": prepared_sha,
        "reference_coords_sha256": ref_sha,
        "withheld_reference_count": len(ref_records),
    }
    return prepared_text, ref_records, meta


def check_fixed_parts(reference_pcb_text, candidate_pcb_text, fixed_refs, *, tol_mm=1e-4, tol_deg=1e-4):
    """Verify that every fixed or locked footprint kept its exact pose."""
    ref_board = pe.parse_kicad_pcb(reference_pcb_text)
    cand_board = pe.parse_kicad_pcb(candidate_pcb_text)
    drifts = []
    checked = 0
    for ref in sorted(set(fixed_refs), key=lambda r: (pe._natural_ref_key(r), r)):
        rf = ref_board.footprints_by_ref.get(ref)
        cf = cand_board.footprints_by_ref.get(ref)
        if rf is None or cf is None:
            drifts.append({"ref": ref, "reason": "missing_footprint"})
            continue
        checked += 1
        dx = abs(cf.x_mm - rf.x_mm)
        dy = abs(cf.y_mm - rf.y_mm)
        da = abs(cf.angle_deg - rf.angle_deg)
        da = min(da, abs(360.0 - da))
        if dx > tol_mm or dy > tol_mm or da > tol_deg or cf.layer != rf.layer:
            drifts.append({
                "ref": ref,
                "dx_mm": round(dx, 6),
                "dy_mm": round(dy, 6),
                "dangle_deg": round(da, 6),
                "expected_layer": rf.layer,
                "actual_layer": cf.layer,
            })
    return {
        "ok": len(drifts) == 0,
        "checked_count": checked,
        "drift_count": len(drifts),
        "drifts": drifts,
    }


def extract_courtyard_boxes(pcb_text):
    """Return `{ref: (side, (x0, y0, x1, y1))}` in KiCad board mm for every footprint."""
    roots = pe.parse_sexpr_spans(pcb_text)
    if not roots or roots[0].head != "kicad_pcb":
        raise pe.PlacementEvalError("Expected root (kicad_pcb ...)")
    root = roots[0]
    boxes = {}
    for fp_node in root.find_all("footprint"):
        ref = pe._footprint_reference(fp_node)
        if not ref:
            continue
        at_node = fp_node.find("at")
        if at_node is None:
            continue
        fx = at_node.float_at(1)
        fy = at_node.float_at(2)
        frot = pe._norm_angle(at_node.float_at(3, 0.0)) if len(at_node.items) >= 4 else 0.0
        lay_node = fp_node.find("layer")
        side = "B.Cu" if (lay_node and lay_node.atom_at(1) == "B.Cu") else "F.Cu"
        crtyd_layer = "B.CrtYd" if side == "B.Cu" else "F.CrtYd"

        local_pts = []
        for child in fp_node.items[1:]:
            if not isinstance(child, pe.SList):
                continue
            if child.head not in ("fp_line", "fp_rect", "fp_poly", "fp_arc", "fp_circle"):
                continue
            cl = child.find("layer")
            if cl is None or cl.atom_at(1) != crtyd_layer:
                continue
            if child.head in ("fp_line", "fp_rect", "fp_arc"):
                for tag in ("start", "mid", "end"):
                    nd = child.find(tag)
                    if nd:
                        local_pts.append((nd.float_at(1), nd.float_at(2)))
            elif child.head == "fp_poly":
                pts_nd = child.find("pts")
                if pts_nd:
                    for xy in pts_nd.find_all("xy"):
                        local_pts.append((xy.float_at(1), xy.float_at(2)))
            elif child.head == "fp_circle":
                ct = child.find("center")
                en = child.find("end")
                if ct and en:
                    cx, cy = ct.float_at(1), ct.float_at(2)
                    r = math.hypot(en.float_at(1) - cx, en.float_at(2) - cy)
                    local_pts.extend([(cx - r, cy - r), (cx + r, cy + r)])

        if local_pts:
            world_pts = []
            for lx, ly in local_pts:
                rx, ry = pe.kicad_rotate_point(lx, ly, frot)
                world_pts.append((fx + rx, fy + ry))
            xs = [p[0] for p in world_pts]
            ys = [p[1] for p in world_pts]
            boxes[ref] = (side, (min(xs), min(ys), max(xs), max(ys)))
            continue

        # Fallback to copper pad extents when explicit courtyard graphics are absent.
        pad_xs = []
        pad_ys = []
        for pad_node in fp_node.find_all("pad"):
            pat = pad_node.find("at")
            psz = pad_node.find("size")
            if pat is None or psz is None:
                continue
            lx, ly = pat.float_at(1), pat.float_at(2)
            rx, ry = pe.kicad_rotate_point(lx, ly, frot)
            px, py = fx + rx, fy + ry
            # A saved pad angle includes the footprint angle. Turn the pad size with it.
            pad_angle = math.radians(pat.float_at(3, 0.0) if len(pat.items) >= 4 else 0.0)
            c, s = abs(math.cos(pad_angle)), abs(math.sin(pad_angle))
            half_w = 0.5 * max(psz.float_at(1, 0.4), 0.1)
            half_h = 0.5 * max(psz.float_at(2, 0.4), 0.1)
            hx = c * half_w + s * half_h
            hy = s * half_w + c * half_h
            pad_xs.extend([px - hx, px + hx])
            pad_ys.extend([py - hy, py + hy])
        if pad_xs and pad_ys:
            boxes[ref] = (side, (min(pad_xs), min(pad_ys), max(pad_xs), max(pad_ys)))
        else:
            boxes[ref] = (side, (fx - 0.5, fy - 0.5, fx + 0.5, fy + 0.5))
    return boxes


def check_courtyard_overlaps(pcb_text, *, movable_refs=None, eps_mm=1e-3):
    """Check same-side courtyard box overlaps; zero movable overlaps are allowed."""
    boxes = extract_courtyard_boxes(pcb_text)
    movable_set = None if movable_refs is None else set(movable_refs)
    refs = sorted(boxes.keys(), key=lambda r: (pe._natural_ref_key(r), r))
    movable_overlaps = []
    fixed_overlaps = []
    for i in range(len(refs)):
        ra = refs[i]
        sa, (ax0, ay0, ax1, ay1) = boxes[ra]
        for j in range(i + 1, len(refs)):
            rb = refs[j]
            sb, (bx0, by0, bx1, by1) = boxes[rb]
            if sa != sb:
                continue
            ox = min(ax1, bx1) - max(ax0, bx0)
            oy = min(ay1, by1) - max(ay0, by0)
            if ox > eps_mm and oy > eps_mm:
                entry = {
                    "part_a": ra,
                    "part_b": rb,
                    "side": sa,
                    "overlap_x_mm": round(ox, 4),
                    "overlap_y_mm": round(oy, 4),
                }
                if movable_set is None or (ra in movable_set or rb in movable_set):
                    movable_overlaps.append(entry)
                else:
                    fixed_overlaps.append(entry)
    return {
        "ok": len(movable_overlaps) == 0,
        "movable_overlap_count": len(movable_overlaps),
        "fixed_fixed_overlap_count": len(fixed_overlaps),
        "movable_overlaps": movable_overlaps,
        "fixed_fixed_overlaps": fixed_overlaps,
    }


def check_floorplan_fences(pcb_text, floorplan_dict, *, eps_mm=1e-3):
    """Check every block `hard_fence_mm` or `hard_fence_um` box against its member parts."""
    if not floorplan_dict or not floorplan_dict.get("blocks"):
        return {"ok": True, "checked_blocks": 0, "checked_parts": 0, "violations": []}
    boxes = extract_courtyard_boxes(pcb_text)
    violations = []
    checked_blocks = 0
    checked_parts = 0
    for blk in floorplan_dict.get("blocks", []):
        fence = blk.get("hard_fence_mm")
        scale = 1.0
        is_yup_um = False
        if fence is None and (blk.get("hard_fence_um") is not None or blk.get("hard_fence") is not None):
            fence = blk.get("hard_fence_um") if blk.get("hard_fence_um") is not None else blk.get("hard_fence")
            scale = 1e-3
            is_yup_um = True
        if fence is None:
            continue
        checked_blocks += 1
        fx0 = float(fence["x0"]) * scale
        fy0 = float(fence["y0"]) * scale
        fx1 = float(fence["x1"]) * scale
        fy1 = float(fence["y1"]) * scale
        if is_yup_um and fy0 <= 0.0 and fy1 <= 0.0 and (fy0 < 0.0 or fy1 < 0.0):
            fy0, fy1 = -fy0, -fy1
        min_x, max_x = min(fx0, fx1), max(fx0, fx1)
        min_y, max_y = min(fy0, fy1), max(fy0, fy1)
        for ref in blk.get("refs", []):
            if ref not in boxes:
                violations.append({"block": blk.get("name", ""), "ref": ref, "reason": "missing_part"})
                continue
            checked_parts += 1
            _side, (x0, y0, x1, y1) = boxes[ref]
            if x0 < min_x - eps_mm or x1 > max_x + eps_mm or y0 < min_y - eps_mm or y1 > max_y + eps_mm:
                violations.append({
                    "block": blk.get("name", ""),
                    "ref": ref,
                    "reason": "outside_hard_fence",
                    "courtyard_mm": [round(x0, 4), round(y0, 4), round(x1, 4), round(y1, 4)],
                    "fence_mm": [round(min_x, 4), round(min_y, 4), round(max_x, 4), round(max_y, 4)],
                })
    return {
        "ok": len(violations) == 0,
        "checked_blocks": checked_blocks,
        "checked_parts": checked_parts,
        "violations": violations,
    }


def check_zones_preserved(source_pcb_text, candidate_pcb_text):
    """Check that copper zone declarations survive placement intact."""
    src_board = pe.parse_kicad_pcb(source_pcb_text)
    cand_board = pe.parse_kicad_pcb(candidate_pcb_text)
    src_zones = len(src_board.zones)
    cand_zones = len(cand_board.zones)
    return {
        "ok": cand_zones == src_zones,
        "source_zone_count": src_zones,
        "candidate_zone_count": cand_zones,
        "has_zones": src_zones > 0,
    }


def check_on_board_parts(pcb_text, refs=None):
    """Verify that every checked footprint lies inside Edge.Cuts."""
    board = pe.parse_kicad_pcb(pcb_text)
    target = set(refs) if refs is not None else {fp.ref for fp in board.footprints if fp.ref}
    off = []
    for fp in board.footprints:
        if not fp.ref or fp.ref not in target:
            continue
        if not footprint_is_on_board(fp, board.outline_pts, board.outline_bbox):
            off.append(fp.ref)
    off.sort(key=lambda r: (pe._natural_ref_key(r), r))
    return {
        "ok": len(off) == 0,
        "checked_count": len(target),
        "off_board_count": len(off),
        "off_board_refs": off,
    }


# ---------------------------------------------------------------------------
# Item 47 criteria: power loop area and digital decoupling distance
# ---------------------------------------------------------------------------

def _convex_hull_area(points):
    """Return the area of the 2D convex hull of `points`."""
    pts = sorted({(round(float(x), 6), round(float(y), 6)) for x, y in points})
    if len(pts) < 3:
        return 0.0

    def cross(o, a, b):
        return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])

    lower = []
    for p in pts:
        while len(lower) >= 2 and cross(lower[-2], lower[-1], p) <= 0.0:
            lower.pop()
        lower.append(p)
    upper = []
    for p in reversed(pts):
        while len(upper) >= 2 and cross(upper[-2], upper[-1], p) <= 0.0:
            upper.pop()
        upper.append(p)
    hull = lower[:-1] + upper[:-1]
    return pe._ring_abs_area(hull)


def compute_power_loop_area_mm2(pcb_text, label_entry=None):
    """Measure power-region loop area (mm^2) using Item 175 frozen labels."""
    board = pe.parse_kicad_pcb(pcb_text)
    regions = (label_entry or {}).get("regions", {})
    nets_map = (label_entry or {}).get("nets", {})
    sw_nets = {n for n, role in nets_map.items() if role == "switching_node"}

    # Build net -> footprints index for expanding single-part power anchors.
    net_to_fps = {}
    for fp in board.footprints:
        for pad in fp.pads:
            if pad.net:
                net_to_fps.setdefault(pad.net, set()).add(fp.ref)

    per_region = []
    for reg_name, spec in sorted(regions.items()):
        kind, members_str = spec[0], spec[1]
        if kind != "power":
            continue
        refs = [r for r in members_str.split() if r in board.footprints_by_ref]
        if not refs:
            continue
        loop_refs = set(refs)
        if len(loop_refs) == 1:
            anchor = board.footprints_by_ref[refs[0]]
            for pad in anchor.pads:
                if not pad.net or _GND_NET_RE.match(pad.net):
                    continue
                for nb in sorted(net_to_fps.get(pad.net, ())):
                    nfp = board.footprints_by_ref.get(nb)
                    if nfp and len(nfp.pads) <= 3:
                        loop_refs.add(nb)
        pad_pts = []
        for ref in sorted(loop_refs):
            fp = board.footprints_by_ref[ref]
            for pad in fp.pads:
                pad_pts.append((pad.board_x_mm, pad.board_y_mm))
        if not pad_pts:
            continue
        xs = [p[0] for p in pad_pts]
        ys = [p[1] for p in pad_pts]
        bbox_area = (max(xs) - min(xs)) * (max(ys) - min(ys))
        hull_area = _convex_hull_area(pad_pts)
        per_region.append({
            "region": reg_name,
            "anchor_refs": sorted(refs),
            "loop_refs": sorted(loop_refs),
            "hull_area_mm2": round(hull_area, 4),
            "bbox_area_mm2": round(bbox_area, 4),
        })

    for sw_net in sorted(sw_nets):
        pts = [
            (pad.board_x_mm, pad.board_y_mm)
            for fp in board.footprints
            for pad in fp.pads
            if pad.net == sw_net
        ]
        if len(pts) >= 2:
            xs = [p[0] for p in pts]
            ys = [p[1] for p in pts]
            per_region.append({
                "region": f"switching_net:{sw_net}",
                "anchor_refs": sorted(net_to_fps.get(sw_net, ())),
                "loop_refs": sorted(net_to_fps.get(sw_net, ())),
                "hull_area_mm2": round(_convex_hull_area(pts), 4),
                "bbox_area_mm2": round((max(xs) - min(xs)) * (max(ys) - min(ys)), 4),
            })

    if not per_region:
        return {
            "region_count": 0,
            "mean_hull_area_mm2": None,
            "total_hull_area_mm2": None,
            "mean_bbox_area_mm2": None,
            "regions": [],
        }
    hulls = [r["hull_area_mm2"] for r in per_region]
    bboxes = [r["bbox_area_mm2"] for r in per_region]
    return {
        "region_count": len(per_region),
        "mean_hull_area_mm2": round(sum(hulls) / len(hulls), 4),
        "total_hull_area_mm2": round(sum(hulls), 4),
        "mean_bbox_area_mm2": round(sum(bboxes) / len(bboxes), 4),
        "regions": per_region,
    }


def compute_digital_decoupling_distance_mm(pcb_text, label_entry=None):
    """Measure decoupling capacitor distance (mm) to served digital IC power pins."""
    board = pe.parse_kicad_pcb(pcb_text)
    regions = (label_entry or {}).get("regions", {})
    nets_map = (label_entry or {}).get("nets", {})

    digital_ics = set()
    for _reg_name, spec in regions.items():
        if spec[0] == "digital":
            for ref in spec[1].split():
                if ref in board.footprints_by_ref:
                    digital_ics.add(ref)
    if not digital_ics:
        for fp in board.footprints:
            if _IC_REF_RE.match(fp.ref) and len(fp.pads) >= 6:
                digital_ics.add(fp.ref)

    power_rails = {n for n, role in nets_map.items() if role == "power_rail"}
    gnd_rails = {n for n, role in nets_map.items() if role == "ground_rail"}

    def is_gnd(net):
        return bool(net) and (net in gnd_rails or bool(_GND_NET_RE.match(net)))

    def is_pwr(net):
        return bool(net) and not is_gnd(net) and (net in power_rails or bool(_POWER_NET_RE.match(net)))

    ic_rail_pads = {}
    for ref in sorted(digital_ics):
        fp = board.footprints_by_ref.get(ref)
        if not fp:
            continue
        for pad in fp.pads:
            if is_pwr(pad.net):
                ic_rail_pads.setdefault(pad.net, []).append((ref, pad.board_x_mm, pad.board_y_mm))

    entries = []
    for fp in sorted(board.footprints, key=lambda f: (pe._natural_ref_key(f.ref), f.ref)):
        if not _CAP_REF_RE.match(fp.ref) or len(fp.pads) != 2:
            continue
        nets = {p.net for p in fp.pads if p.net}
        if len(nets) != 2:
            continue
        gnds = [n for n in nets if is_gnd(n)]
        pwrs = [n for n in nets if is_pwr(n)]
        if len(gnds) != 1 or len(pwrs) != 1:
            continue
        rail = pwrs[0]
        ic_targets = ic_rail_pads.get(rail)
        if not ic_targets:
            continue
        cap_pwr_pad = next(p for p in fp.pads if p.net == rail)
        best_dist = float("inf")
        best_ic = ""
        for ic_ref, ix, iy in ic_targets:
            d = math.hypot(cap_pwr_pad.board_x_mm - ix, cap_pwr_pad.board_y_mm - iy)
            if d < best_dist:
                best_dist = d
                best_ic = ic_ref
        entries.append({
            "cap": fp.ref,
            "rail": rail,
            "ic": best_ic,
            "distance_mm": round(best_dist, 4),
        })

    if not entries:
        return {
            "cap_count": 0,
            "mean_distance_mm": None,
            "median_distance_mm": None,
            "max_distance_mm": None,
            "caps": [],
        }
    dists = [e["distance_mm"] for e in entries]
    return {
        "cap_count": len(entries),
        "mean_distance_mm": round(sum(dists) / len(dists), 4),
        "median_distance_mm": round(statistics.median(dists), 4),
        "max_distance_mm": round(max(dists), 4),
        "caps": entries,
    }


def compute_all_ic_decoupling_distance_mm(pcb_text, label_entry=None):
    """Measure the same distance to the power pins of all ICs, not only of the labelled digital ICs."""
    return compute_digital_decoupling_distance_mm(pcb_text, {"nets": (label_entry or {}).get("nets", {})})


# ---------------------------------------------------------------------------
# Correlation helpers (pure Python stdlib)
# ---------------------------------------------------------------------------

def _average_ranks(values):
    indexed = sorted(enumerate(values), key=lambda kv: kv[1])
    ranks = [0.0] * len(values)
    i = 0
    while i < len(indexed):
        j = i
        while j + 1 < len(indexed) and indexed[j + 1][1] == indexed[i][1]:
            j += 1
        avg_rank = 0.5 * (i + j) + 1.0
        for k in range(i, j + 1):
            ranks[indexed[k][0]] = avg_rank
        i = j + 1
    return ranks


def pearson_correlation(xs, ys):
    """Return Pearson r for equal-length sequences, or None when undefined."""
    if len(xs) != len(ys) or len(xs) < 2:
        return None
    mx = sum(xs) / len(xs)
    my = sum(ys) / len(ys)
    vx = sum((x - mx) ** 2 for x in xs)
    vy = sum((y - my) ** 2 for y in ys)
    if vx <= 1e-18 or vy <= 1e-18:
        return None
    cov = sum((x - mx) * (y - my) for x, y in zip(xs, ys))
    return round(cov / math.sqrt(vx * vy), 4)


def spearman_rank_correlation(xs, ys):
    """Return Spearman rho for equal-length sequences, or None when undefined."""
    if len(xs) != len(ys) or len(xs) < 2:
        return None
    return pearson_correlation(_average_ranks(xs), _average_ranks(ys))


# ---------------------------------------------------------------------------
# Placer and identical-rule KiCad round-trip wrappers
# ---------------------------------------------------------------------------

def run_hyperroute_place_only(
    pcb_text,
    *,
    router,
    mode,
    weights="inferred",
    seed=1,
    source_board_path=None,
    floorplan_dict=None,
    place_decoupling=None,
    timeout=180,
):
    """Run `hyperroute --place missing|all --place-only` with hidden window and return result."""
    if not router or not os.path.isfile(router):
        raise pe.PlacementEvalError(f"hyperroute binary not found: {pe._safe_basename(router or 'unset')}")
    with tempfile.TemporaryDirectory(prefix="hr_item178_place_") as tmp:
        in_pcb = os.path.join(tmp, "input.kicad_pcb")
        out_pcb = os.path.join(tmp, "placed.kicad_pcb")
        rep_json = os.path.join(tmp, "place.json")
        with open(in_pcb, "w", encoding="utf-8", newline="\n") as f:
            f.write(pcb_text)
        if source_board_path:
            rt.copy_project_rules(str(source_board_path), in_pcb)
        cmd = [
            str(router),
            "--pcb-in", in_pcb,
            "--place", str(mode),
            "--place-only",
            "--place-weights", str(weights),
            "--place-seed", str(int(seed)),
            "--pcb-out", out_pcb,
            "--place-report", rep_json,
        ]
        if place_decoupling is not None:
            cmd += ["--place-decoupling", str(place_decoupling)]
        if floorplan_dict is not None:
            fp_path = os.path.join(tmp, "floorplan.json")
            with open(fp_path, "w", encoding="utf-8", newline="\n") as f:
                json.dump(floorplan_dict, f, indent=2, sort_keys=True)
            cmd += ["--floorplan", fp_path]
        proc = rt.run_hidden(cmd, capture_output=True, text=True, timeout=timeout, check=False)
        report = {}
        if os.path.isfile(rep_json):
            with open(rep_json, encoding="utf-8") as f:
                report = json.load(f)
        placed_text = pcb_text
        if os.path.isfile(out_pcb):
            with open(out_pcb, encoding="utf-8") as f:
                placed_text = f.read()
        return {
            "exit_code": proc.returncode,
            "stdout": pe._sanitize_text(proc.stdout.strip()),
            "stderr": pe._sanitize_text(proc.stderr.strip()),
            "placed_pcb_text": placed_text,
            "placed_pcb_sha256": sha256_text(placed_text),
            "placer_report": report,
        }


def route_candidate_identical_rules(
    pcb_text,
    *,
    board_name,
    source_board_path,
    router,
    router_args=(),
    route_timeout=300,
):
    """Route a `.kicad_pcb` via zero-SWIG `kicad_roundtrip.run` with real KiCad 10.0.9 DRC & refill."""
    has_zones = bool(re.search(r"\(zone\s", pcb_text))
    with tempfile.TemporaryDirectory(prefix="hr_item178_route_") as tmp:
        in_pcb = os.path.join(tmp, f"{board_name}.kicad_pcb")
        out_dir = os.path.join(tmp, "out")
        os.makedirs(out_dir, exist_ok=True)
        with open(in_pcb, "w", encoding="utf-8", newline="\n") as f:
            f.write(pcb_text)
        rt.copy_project_rules(str(source_board_path), in_pcb)
        row = rt.run(
            in_pcb,
            out_dir,
            str(router),
            list(router_args),
            keep_pours=False,
            route_timeout=route_timeout,
            refill=has_zones,
            reader=rt.BoardReader(True),
        )
    sc = row.get("score") or {}
    cu = row.get("copper") or {}
    drc_ev = rt.evaluate_saved_drc(row)
    new_v = [] if drc_ev.unknown else list(drc_ev.new_violations or [])
    rrep = row.get("router") or {}
    routed = int(sc.get("routed", 0))
    connections = int(sc.get("connections", 0))
    off_board = int(sc.get("off_board", 0))
    unconnected = int(sc.get("unconnected", max(0, connections - routed)))
    err_msg = row.get("error", "")
    if not err_msg and drc_ev.unknown:
        err_msg = "incomplete KiCad DRC evidence: " + "; ".join(drc_ev.reasons)
    return {
        "ok": ("error" not in row) and (not drc_ev.unknown),
        "error": pe._sanitize_text(err_msg),
        "routed": routed,
        "connections": connections,
        "off_board_connections": off_board,
        "total_connections_incl_off_board": connections + off_board,
        "unconnected": unconnected,
        "routed_pct": round(100.0 * routed / connections, 2) if connections else 100.0,
        "vias": int(cu.get("vias", 0)),
        "tracks": int(cu.get("tracks", 0)),
        "track_mm": round(float(cu.get("track_mm", 0.0)), 3),
        "expansions": int(rrep.get("expansions", 0)),
        "new_drc_violations": None if drc_ev.unknown else drc_ev.count,
        "new_drc_types": bench.violation_types(new_v),
        "baseline_drc_violations": int(row.get("baseline_drc_count", 0)),
        "routed_drc_violations": int(row.get("routed_drc_count", 0)),
        "refill_used": has_zones,
        "router_off_board_agrees": (row.get("off_board") or {}).get("router_agrees"),
    }


# ---------------------------------------------------------------------------
# Item 46 and Item 47 bar evaluation
# ---------------------------------------------------------------------------

def evaluate_item46_missing_bars(board_name, trial_mode, legal_ok, route_res, control_res):
    """Evaluate one missing-part trial against Item 46's proposed bars and list every miss."""
    misses = []
    if not legal_ok:
        misses.append("placement_illegal")
    if not route_res.get("ok"):
        misses.append(f"routing_failed:{route_res.get('error', 'unknown')}")
    if route_res.get("new_drc_violations", 0) != 0:
        misses.append(f"new_drc_violations={route_res.get('new_drc_violations')}")

    ctrl_routed = int(control_res.get("routed", 0))
    cand_routed = int(route_res.get("routed", 0))
    ctrl_len = float(control_res.get("track_mm", 0.0))
    cand_len = float(route_res.get("track_mm", 0.0))

    routed_ratio = round(cand_routed / ctrl_routed, 4) if ctrl_routed > 0 else 1.0
    length_delta_ratio = round((cand_len - ctrl_len) / ctrl_len, 4) if ctrl_len > 0 else 0.0

    if trial_mode == "native_missing" and "multichannel" in board_name.lower():
        if cand_routed < ITEM46_MULTICHANNEL_ROUTED_BAR:
            misses.append(
                f"multichannel_routed={cand_routed}<{ITEM46_MULTICHANNEL_ROUTED_BAR}"
            )
    else:
        if ctrl_routed > 0 and (cand_routed / ctrl_routed) < ITEM46_MISSING_ROUTED_MIN_RATIO:
            misses.append(
                f"routed_ratio={routed_ratio:.4f}<{ITEM46_MISSING_ROUTED_MIN_RATIO:.2f}"
                f" ({cand_routed}/{ctrl_routed})"
            )
        if ctrl_len > 0 and abs(cand_len - ctrl_len) / ctrl_len > ITEM46_MISSING_LENGTH_MAX_DELTA:
            misses.append(
                f"track_length_delta={length_delta_ratio:+.4f}"
                f" exceeds +/-{ITEM46_MISSING_LENGTH_MAX_DELTA:.2f}"
                f" ({cand_len:.1f} vs {ctrl_len:.1f} mm)"
            )
    return {
        "passed": len(misses) == 0,
        "routed_ratio_vs_control": routed_ratio,
        "length_delta_ratio_vs_control": length_delta_ratio,
        "misses": misses,
    }


def evaluate_item47_weight_comparison(uniform_cand, inferred_cand):
    """Compare uniform vs inferred weights against Item 47 criteria."""
    u_loop = uniform_cand["power_loop"]["mean_hull_area_mm2"]
    i_loop = inferred_cand["power_loop"]["mean_hull_area_mm2"]
    u_dec = uniform_cand["decoupling"]["mean_distance_mm"]
    i_dec = inferred_cand["decoupling"]["mean_distance_mm"]
    u_routed = int(uniform_cand["route"]["routed"])
    i_routed = int(inferred_cand["route"]["routed"])
    i_legal = bool(inferred_cand["checks"]["all_legal"])
    i_drc_raw = inferred_cand["route"]["new_drc_violations"]
    i_drc = None if i_drc_raw is None else int(i_drc_raw)

    misses = []
    loop_improved = None
    if u_loop is not None and i_loop is not None:
        loop_improved = i_loop < u_loop - 1e-4
        if not loop_improved:
            misses.append(f"power_loop_area_not_smaller ({i_loop:.2f} vs {u_loop:.2f} mm^2)")
    dec_improved = None
    if u_dec is not None and i_dec is not None:
        dec_improved = i_dec < u_dec - 1e-4
        if not dec_improved:
            misses.append(f"decoupling_distance_not_smaller ({i_dec:.2f} vs {u_dec:.2f} mm)")
    if not i_legal:
        misses.append("inferred_placement_illegal")
    if not inferred_cand["route"].get("ok", True):
        misses.append("inferred_routing_failed")
    if i_drc is None:
        misses.append("inferred_new_drc=unknown")
    elif i_drc != 0:
        misses.append(f"inferred_new_drc={i_drc}")
    if i_routed < u_routed:
        misses.append(f"inferred_routed_fewer ({i_routed} < {u_routed})")

    return {
        "passed": len(misses) == 0,
        "power_loop_uniform_mm2": u_loop,
        "power_loop_inferred_mm2": i_loop,
        "power_loop_improved": loop_improved,
        "decoupling_uniform_mm": u_dec,
        "decoupling_inferred_mm": i_dec,
        "decoupling_improved": dec_improved,
        "routed_uniform": u_routed,
        "routed_inferred": i_routed,
        "routed_delta": i_routed - u_routed,
        "inferred_legal": i_legal,
        "inferred_new_drc": i_drc,
        "misses": misses,
    }


def compute_candidate_correlation(candidates):
    """Compute smooth-objective and HPWL correlation against routed results across candidates."""
    valid = [c for c in candidates if c.get("route", {}).get("ok")]
    if len(valid) < 2:
        return {
            "candidate_count": len(valid),
            "smooth_vs_routed_spearman": None,
            "smooth_vs_track_spearman": None,
            "smooth_vs_vias_spearman": None,
            "hpwl_vs_track_spearman": None,
            "smooth_vs_track_pearson": None,
            "rank_inversion_count": 0,
            "rank_inversions": [],
        }
    smooths = [float(c["placer_summary"]["final_objective"]) for c in valid]
    hpwls = [float(c["placer_summary"]["final_weighted_hpwl_mm"]) for c in valid]
    routed = [float(c["route"]["routed"]) for c in valid]
    tracks = [float(c["route"]["track_mm"]) for c in valid]
    vias = [float(c["route"]["vias"]) for c in valid]

    # Count pairs where lower smooth objective disagrees with better actual routed outcome.
    inversions = []
    for i in range(len(valid)):
        for j in range(i + 1, len(valid)):
            a, b = valid[i], valid[j]
            sa = float(a["placer_summary"]["final_objective"])
            sb = float(b["placer_summary"]["final_objective"])
            if abs(sa - sb) <= 1e-6:
                continue
            key_a = (
                10**9 if a["route"]["new_drc_violations"] is None else int(a["route"]["new_drc_violations"]),
                -int(a["route"]["routed"]),
                int(a["route"]["vias"]),
                float(a["route"]["track_mm"]),
            )
            key_b = (
                10**9 if b["route"]["new_drc_violations"] is None else int(b["route"]["new_drc_violations"]),
                -int(b["route"]["routed"]),
                int(b["route"]["vias"]),
                float(b["route"]["track_mm"]),
            )
            if key_a == key_b:
                continue
            smooth_prefers_a = sa < sb
            actual_prefers_a = key_a < key_b
            if smooth_prefers_a != actual_prefers_a:
                inversions.append({
                    "candidate_a": a["candidate_id"],
                    "candidate_b": b["candidate_id"],
                    "smooth_a": round(sa, 4),
                    "smooth_b": round(sb, 4),
                    "routed_a": a["route"]["routed"],
                    "routed_b": b["route"]["routed"],
                    "track_a_mm": a["route"]["track_mm"],
                    "track_b_mm": b["route"]["track_mm"],
                })

    return {
        "candidate_count": len(valid),
        "smooth_vs_routed_spearman": spearman_rank_correlation(smooths, routed),
        "smooth_vs_track_spearman": spearman_rank_correlation(smooths, tracks),
        "smooth_vs_vias_spearman": spearman_rank_correlation(smooths, vias),
        "hpwl_vs_track_spearman": spearman_rank_correlation(hpwls, tracks),
        "smooth_vs_track_pearson": pearson_correlation(smooths, tracks),
        "rank_inversion_count": len(inversions),
        "rank_inversions": inversions,
    }


def place_and_check_candidate(
    *,
    candidate_id,
    source_pcb_text,
    prepared_pcb_text,
    prep_meta,
    source_board_path,
    router,
    placer_mode,
    weights,
    seed,
    label_entry,
    floorplan_dict=None,
    place_decoupling=None,
    place_timeout=300,
):
    """Run placement, hard-constraint checks, and Item 47 geometric metrics (no routing)."""
    place_res = run_hyperroute_place_only(
        prepared_pcb_text,
        router=router,
        mode=placer_mode,
        weights=weights,
        seed=seed,
        source_board_path=source_board_path,
        floorplan_dict=floorplan_dict,
        place_decoupling=place_decoupling,
        timeout=place_timeout,
    )
    placed_text = place_res["placed_pcb_text"]
    prep_rep = place_res["placer_report"] or {}
    unplaced = list(prep_rep.get("unplaced_parts") or [])
    legality = prep_rep.get("legality") or {}
    movable_set = set(prep_meta["movable_refs"])
    all_placer_viols = list(legality.get("violations") or [])
    movable_placer_viols = [
        v for v in all_placer_viols
        if v.get("part_a") in movable_set or v.get("part_b") in movable_set
        or (not v.get("part_a") and not v.get("part_b"))
    ]
    preexisting_fixed_viols = [
        v for v in all_placer_viols if v not in movable_placer_viols
    ]

    fixed_chk = check_fixed_parts(source_pcb_text, placed_text, prep_meta["fixed_refs"])
    ov_chk = check_courtyard_overlaps(placed_text, movable_refs=prep_meta["movable_refs"])
    fence_chk = check_floorplan_fences(placed_text, floorplan_dict)
    zone_chk = check_zones_preserved(source_pcb_text, placed_text)
    on_board_chk = check_on_board_parts(placed_text, refs=prep_meta["movable_refs"])

    placer_legal = (len(unplaced) == 0) and (len(movable_placer_viols) == 0)
    all_legal = (
        placer_legal
        and fixed_chk["ok"]
        and ov_chk["ok"]
        and fence_chk["ok"]
        and zone_chk["ok"]
        and on_board_chk["ok"]
    )
    power_loop = compute_power_loop_area_mm2(placed_text, label_entry)
    decoupling = compute_digital_decoupling_distance_mm(placed_text, label_entry)

    cand = {
        "candidate_id": candidate_id,
        "weights": weights,
        "seed": int(seed),
        "placer_exit_code": place_res["exit_code"],
        "placed_pcb_sha256": place_res["placed_pcb_sha256"],
        "placer_summary": {
            "ok": bool(prep_rep.get("ok", False)),
            "error": pe._sanitize_text(prep_rep.get("error", "")),
            "movable_parts": int(prep_rep.get("movable_parts", len(prep_meta["movable_refs"]))),
            "placed_parts": int(prep_rep.get("placed_parts", 0)),
            "unplaced_count": len(unplaced),
            "unplaced_parts": unplaced,
            "initial_weighted_hpwl_mm": round(float(prep_rep.get("initial_weighted_hpwl_um", 0.0)) / 1000.0, 3),
            "final_weighted_hpwl_mm": round(float(prep_rep.get("final_weighted_hpwl_um", 0.0)) / 1000.0, 3),
            "initial_objective": round(float(prep_rep.get("initial_objective", 0.0)), 4),
            "final_objective": round(float(prep_rep.get("final_objective", 0.0)), 4),
            "placer_legality_ok": bool(legality.get("ok", False)),
            "placer_violation_count": len(all_placer_viols),
            "movable_placer_violation_count": len(movable_placer_viols),
            "preexisting_fixed_violation_count": len(preexisting_fixed_viols),
            "movable_placer_violations": movable_placer_viols,
            "preexisting_fixed_violations": preexisting_fixed_viols,
        },
        "checks": {
            "all_legal": all_legal,
            "placer_legal": placer_legal,
            "fixed_parts": fixed_chk,
            "courtyard_overlaps": ov_chk,
            "fences": fence_chk,
            "zones": zone_chk,
            "on_board_movable": on_board_chk,
        },
        "power_loop": power_loop,
        "decoupling": decoupling,
        "decoupling_all_ics": compute_all_ic_decoupling_distance_mm(placed_text, label_entry),
    }
    if "decoupling" in prep_rep:
        cand["decoupling_rule"] = prep_rep["decoupling"]
    return cand, placed_text


def evaluate_single_candidate(
    *,
    candidate_id,
    source_pcb_text,
    prepared_pcb_text,
    prep_meta,
    source_board_path,
    router,
    placer_mode,
    weights,
    seed,
    label_entry,
    floorplan_dict=None,
    router_args=(),
    place_timeout=300,
    route_timeout=300,
):
    """Run placement, hard-constraint checks, Item 47 metrics, and identical-rule routing."""
    cand, placed_text = place_and_check_candidate(
        candidate_id=candidate_id,
        source_pcb_text=source_pcb_text,
        prepared_pcb_text=prepared_pcb_text,
        prep_meta=prep_meta,
        source_board_path=source_board_path,
        router=router,
        placer_mode=placer_mode,
        weights=weights,
        seed=seed,
        label_entry=label_entry,
        floorplan_dict=floorplan_dict,
        place_timeout=place_timeout,
    )
    cand["route"] = route_candidate_identical_rules(
        placed_text,
        board_name=f"{Path(source_board_path).stem}_{candidate_id}",
        source_board_path=source_board_path,
        router=router,
        router_args=router_args,
        route_timeout=route_timeout,
    )
    return cand


def load_demo_labels(labels_path=LABELS_PATH):
    """Load frozen Item 175 demo labels keyed by board stem."""
    p = Path(labels_path)
    if not p.is_file():
        return {}
    data = json.loads(p.read_text(encoding="utf-8"))
    by_stem = {}
    for entry in data:
        if entry.get("file", "").startswith("demos/"):
            stem = Path(entry["file"]).stem
            by_stem[stem] = entry
    return by_stem


def run_all_demos(
    *,
    router,
    demos_dir=None,
    seeds=(1, 2, 3),
    route_lock=None,
    router_args=(),
    place_timeout=600,
    route_timeout=420,
    place_workers=1,
    route_workers=1,
    place_decoupling=None,
    boards_filter=None,
):
    """Run all Plan Item 178 placement trials across the eight KiCad demos."""
    if demos_dir:
        board_paths = [
            os.path.join(str(demos_dir), d + ".kicad_pcb")
            for d in bench.DEMOS
            if os.path.exists(os.path.join(str(demos_dir), d + ".kicad_pcb"))
        ]
    else:
        board_paths = bench.demo_boards()
    if boards_filter:
        wanted = {b.lower() for b in boards_filter}
        board_paths = [bp for bp in board_paths if Path(bp).stem.lower() in wanted]
    if not board_paths:
        raise pe.PlacementEvalError("No KiCad demo boards found.")

    labels_by_stem = load_demo_labels()
    results = []
    all_seed_candidates = []

    # Phase 1 (unlocked): scrub designer coordinates, run all placements, and check hard constraints.
    staged_boards = []
    place_jobs = []
    for bp in board_paths:
        stem = Path(bp).stem
        src_text = Path(bp).read_text(encoding="utf-8")
        label_entry = labels_by_stem.get(stem, {})
        native_off = classify_native_off_board_refs(src_text)
        control_loop = compute_power_loop_area_mm2(src_text, label_entry)
        control_dec = compute_digital_decoupling_distance_mm(src_text, label_entry)
        control_ov = check_courtyard_overlaps(src_text)

        trial_plan = []
        if native_off:
            trial_plan.append(("native_missing", "missing"))
        trial_plan.append(("synthetic_missing", "missing"))
        trial_plan.append(("all", "all"))

        staged_trials = []
        for trial_key, placer_mode in trial_plan:
            prep_text, _ref_recs, prep_meta = prepare_withheld_trial_board(
                src_text,
                trial_mode=trial_key,
                fraction_step=10,
            )
            cand_specs = [
                ("uniform_s1", f"{trial_key}_uniform_s1", "uniform", 1),
                ("inferred_s1", f"{trial_key}_inferred_s1", "inferred", 1),
            ]
            for sd in seeds:
                if int(sd) != 1:
                    cand_specs.append((f"inferred_s{int(sd)}", f"{trial_key}_inferred_s{int(sd)}", "inferred", int(sd)))

            slot_list = [None] * len(cand_specs)
            for idx, (key_name, cid, wmode, sd) in enumerate(cand_specs):
                place_jobs.append((
                    slot_list, idx, stem, trial_key, key_name, cid,
                    src_text, prep_text, prep_meta, bp, placer_mode, wmode, sd, label_entry,
                ))
            staged_trials.append((trial_key, prep_meta, slot_list))
        staged_boards.append((bp, stem, src_text, native_off, control_loop, control_dec, control_ov, staged_trials))

    def _run_place_job(job):
        (
            slot_list, idx, stem, trial_key, key_name, cid,
            src_text, prep_text, prep_meta, bp, placer_mode, wmode, sd, label_entry,
        ) = job
        cand, placed_text = place_and_check_candidate(
            candidate_id=cid,
            source_pcb_text=src_text,
            prepared_pcb_text=prep_text,
            prep_meta=prep_meta,
            source_board_path=bp,
            router=router,
            placer_mode=placer_mode,
            weights=wmode,
            seed=sd,
            label_entry=label_entry,
            place_decoupling=place_decoupling,
            place_timeout=place_timeout,
        )
        print(
            f"[item178][place] board={stem} {trial_key} {key_name}:"
            f" legal={cand['checks']['all_legal']}"
            f" placed={cand['placer_summary']['placed_parts']}/{cand['placer_summary']['movable_parts']}"
            f" ov={cand['checks']['courtyard_overlaps']['movable_overlap_count']}"
            f" obj={cand['placer_summary']['final_objective']:.1f}",
            flush=True,
        )
        slot_list[idx] = (key_name, cand, placed_text)

    workers = max(1, int(place_workers))
    if workers == 1:
        for job in place_jobs:
            _run_place_job(job)
    else:
        with ThreadPoolExecutor(max_workers=workers) as pool:
            for fut in [pool.submit(_run_place_job, job) for job in place_jobs]:
                fut.result()

    # Phase 2 (under serial route.lock): route controls and placed candidates under identical rules.
    with serial_route_lock(route_lock), ThreadPoolExecutor(max_workers=max(1, int(route_workers))) as pool:
        def _start_route(text, name, bp):
            return pool.submit(
                route_candidate_identical_rules,
                text,
                board_name=name,
                source_board_path=bp,
                router=router,
                router_args=router_args,
                route_timeout=route_timeout,
            )

        # One worker routes the boards in this order, one at a time.
        routes = {}
        for bp, stem, src_text, *_, staged_trials in staged_boards:
            routes[f"{stem}_control"] = _start_route(src_text, f"{stem}_control", bp)
            for _trial_key, _prep_meta, placed_cands in staged_trials:
                for _key_name, cand, placed_text in placed_cands:
                    name = f"{stem}_{cand['candidate_id']}"
                    routes[name] = _start_route(placed_text, name, bp)

        for bp, stem, src_text, native_off, control_loop, control_dec, control_ov, staged_trials in staged_boards:
            print(f"[item178][route] board={stem}: routing designer control...", flush=True)
            control_route = routes[f"{stem}_control"].result()
            print(
                f"[item178][route] board={stem} control: routed={control_route['routed']}/{control_route['connections']}"
                f" off={control_route['off_board_connections']} len={control_route['track_mm']:.1f}mm"
                f" new_drc={control_route['new_drc_violations']}",
                flush=True,
            )
            board_entry = {
                "board": stem,
                "source_pcb_sha256": sha256_text(src_text),
                "native_off_board_count": len(native_off),
                "native_off_board_refs": native_off,
                "control": {
                    "route": control_route,
                    "power_loop": control_loop,
                    "decoupling": control_dec,
                    "decoupling_all_ics": compute_all_ic_decoupling_distance_mm(src_text, labels_by_stem.get(stem)),
                    "courtyard_overlaps": control_ov,
                },
                "trials": {},
            }
            for trial_key, prep_meta, placed_cands in staged_trials:
                candidates = {}
                seed_list = []
                for key_name, cand, _placed_text in placed_cands:
                    cand["route"] = routes[f"{stem}_{cand['candidate_id']}"].result()
                    candidates[key_name] = cand
                    if key_name.startswith("inferred_s"):
                        seed_list.append(cand)
                    print(
                        f"[item178][route] board={stem} {trial_key} {key_name}:"
                        f" routed={cand['route']['routed']}/{cand['route']['total_connections_incl_off_board']}"
                        f" len={cand['route']['track_mm']:.1f}mm"
                        f" new_drc={cand['route']['new_drc_violations']}",
                        flush=True,
                    )

                all_seed_candidates.extend(seed_list)
                bar_uniform = None
                bar_inferred = None
                if trial_key in ("native_missing", "synthetic_missing"):
                    bar_uniform = evaluate_item46_missing_bars(
                        stem, trial_key,
                        candidates["uniform_s1"]["checks"]["all_legal"],
                        candidates["uniform_s1"]["route"],
                        control_route,
                    )
                    bar_inferred = evaluate_item46_missing_bars(
                        stem, trial_key,
                        candidates["inferred_s1"]["checks"]["all_legal"],
                        candidates["inferred_s1"]["route"],
                        control_route,
                    )
                item47_cmp = evaluate_item47_weight_comparison(
                    candidates["uniform_s1"], candidates["inferred_s1"]
                )
                corr = compute_candidate_correlation(
                    [candidates["uniform_s1"]] + seed_list
                )

                board_entry["trials"][trial_key] = {
                    "preparation": prep_meta,
                    "candidates": candidates,
                    "item46_bars": {
                        "uniform_s1": bar_uniform,
                        "inferred_s1": bar_inferred,
                    },
                    "item47_comparison": item47_cmp,
                    "score_correlation": corr,
                }

            results.append(board_entry)

    pooled_corr = compute_candidate_correlation(all_seed_candidates)
    return {
        "schema_version": SCHEMA_VERSION,
        "item": 178,
        "machine_state": "PC in use (zero wall-clock speed claims)",
        "seeds": [int(s) for s in seeds],
        "boards_evaluated": len(results),
        "boards": results,
        "pooled_score_correlation": pooled_corr,
    }


# ---------------------------------------------------------------------------
# ASD-STE100 Simplified Technical English Markdown report generator
# ---------------------------------------------------------------------------

def format_ste_report(payload):
    """Build a concise ASD-STE100 Markdown report for Item 178."""
    lines = [
        "# Item 178: Missing-Part and Full Placement on All Eight KiCad Demos",
        "",
        "This report gives the placement and routing results for all eight KiCad 10.0.9 demos.",
        "All trials ran on the Windows PC while the PC was in use. This report makes no wall-clock speed claims.",
        "The harness removed all designer tracks, vias, and cached zone fills before placement.",
        "The harness discarded the original coordinates of every movable part and staged movable parts off the board by reference order.",
        "Each trial records separate SHA-256 digests for the prepared placer input and the withheld designer coordinates.",
        "All controls and candidates routed with the same HyperRoute binary, the same KiCad project rules, and KiCad 10.0.9 DRC with zone refill.",
        "",
        "## Designer Controls and Native Off-Board Parts",
        "",
        "| Board | Off-board parts | Control routed (KiCad) | Total incl. off-board | Control track (mm) | Vias | New DRC | Zones |",
        "|---|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for b in payload["boards"]:
        cr = b["control"]["route"]
        off_p = b["native_off_board_count"]
        z_used = "yes" if cr["refill_used"] else "no"
        lines.append(
            f"| {b['board']} | {off_p} | {cr['routed']}/{cr['connections']} | "
            f"{cr['total_connections_incl_off_board']} | {cr['track_mm']:.1f} | {cr['vias']} | "
            f"{cr['new_drc_violations']} | {z_used} |"
        )

    lines.extend([
        "",
        "## Native Missing Placement (`multichannel_mixer`, 19 Off-Board Parts)",
        "",
        "Item 46 proposed bar: place all 19 off-board parts legally with zero new DRC violations and route at least 195 of 200 connections (control routes 160 with 40 off-board connections excluded).",
        "",
        "| Board | Weights | Placed | Legal | Routed (KiCad) | Track (mm) | Vias | New DRC | Smooth obj | Bar status / misses |",
        "|---|---|---:|---|---:|---:|---:|---:|---:|---|",
    ])
    for b in payload["boards"]:
        tr = b["trials"].get("native_missing")
        if not tr:
            continue
        for key in ("uniform_s1", "inferred_s1"):
            c = tr["candidates"][key]
            ps = c["placer_summary"]
            rr = c["route"]
            bar = tr["item46_bars"][key]
            status = "PASS" if bar["passed"] else "MISS: " + "; ".join(bar["misses"])
            lines.append(
                f"| {b['board']} | {c['weights']} | {ps['placed_parts']}/{ps['movable_parts']} | "
                f"{'yes' if c['checks']['all_legal'] else 'no'} | "
                f"{rr['routed']}/{rr['total_connections_incl_off_board']} | {rr['track_mm']:.1f} | "
                f"{rr['vias']} | {rr['new_drc_violations']} | {ps['final_objective']:.2f} | {status} |"
            )

    lines.extend([
        "",
        "## Synthetic Missing Placement (1-in-10 Parts Removed) Across All Eight Demos",
        "",
        "Item 46 proposed bars: legal placement on each board, routed connections at least 98% of control, total track length within 15% of control, and zero new KiCad DRC violations.",
        "",
        "| Board | Weights | Movable | Placed | Legal | Routed vs control | Track vs control | New DRC | Bar status / misses |",
        "|---|---|---:|---:|---|---|---|---|---|",
    ])
    for b in payload["boards"]:
        tr = b["trials"].get("synthetic_missing")
        if not tr:
            continue
        ctrl = b["control"]["route"]
        for key in ("uniform_s1", "inferred_s1"):
            c = tr["candidates"][key]
            ps = c["placer_summary"]
            rr = c["route"]
            bar = tr["item46_bars"][key]
            status = "PASS" if bar["passed"] else "MISS: " + "; ".join(bar["misses"])
            lines.append(
                f"| {b['board']} | {c['weights']} | {ps['movable_parts']} | {ps['placed_parts']} | "
                f"{'yes' if c['checks']['all_legal'] else 'no'} | "
                f"{rr['routed']}/{ctrl['routed']} ({bar['routed_ratio_vs_control']*100:.1f}%) | "
                f"{rr['track_mm']:.1f}/{ctrl['track_mm']:.1f} ({bar['length_delta_ratio_vs_control']*100:+.1f}%) | "
                f"{rr['new_drc_violations']} | {status} |"
            )

    lines.extend([
        "",
        "## Full Placement (`all`) Across All Eight Demos",
        "",
        "Item 46 sets no numeric completion bar for full placement until these measurements exist. Every legality failure, unplaced part, and new DRC violation is listed below.",
        "",
        "| Board | Weights | Movable | Placed | Legal | Routed (KiCad) | Control routed | Track (mm) | Vias | New DRC | Smooth obj |",
        "|---|---|---:|---:|---|---:|---:|---:|---:|---:|---:|",
    ])
    for b in payload["boards"]:
        tr = b["trials"].get("all")
        if not tr:
            continue
        ctrl = b["control"]["route"]
        for key in ("uniform_s1", "inferred_s1"):
            c = tr["candidates"][key]
            ps = c["placer_summary"]
            rr = c["route"]
            lines.append(
                f"| {b['board']} | {c['weights']} | {ps['movable_parts']} | {ps['placed_parts']} | "
                f"{'yes' if c['checks']['all_legal'] else 'no'} | "
                f"{rr['routed']}/{rr['total_connections_incl_off_board']} | {ctrl['routed']} | "
                f"{rr['track_mm']:.1f} | {rr['vias']} | {rr['new_drc_violations']} | {ps['final_objective']:.2f} |"
            )

    lines.extend([
        "",
        "## Uniform vs Inferred Weights (Item 47 Criteria)",
        "",
        "Item 47 checks smaller power loop area, smaller digital decoupling distance, legal placement, zero new DRC, and no fewer routed connections with inferred weights than with uniform weights.",
        "",
        "| Board | Trial | Power loop U -> I (mm^2) | Decoupling U -> I (mm) | Routed U -> I | Legal (I) | New DRC (I) | Misses |",
        "|---|---|---|---:|---:|---|---:|---|",
    ])
    for b in payload["boards"]:
        for tkey in ("native_missing", "synthetic_missing", "all"):
            tr = b["trials"].get(tkey)
            if not tr:
                continue
            cmp47 = tr["item47_comparison"]
            lp = (
                "n/a"
                if cmp47["power_loop_uniform_mm2"] is None or cmp47["power_loop_inferred_mm2"] is None
                else f"{cmp47['power_loop_uniform_mm2']:.2f} -> {cmp47['power_loop_inferred_mm2']:.2f}"
            )
            dc = (
                "n/a"
                if cmp47["decoupling_uniform_mm"] is None or cmp47["decoupling_inferred_mm"] is None
                else f"{cmp47['decoupling_uniform_mm']:.2f} -> {cmp47['decoupling_inferred_mm']:.2f}"
            )
            miss_txt = "none" if cmp47["passed"] else "; ".join(cmp47["misses"])
            lines.append(
                f"| {b['board']} | {tkey} | {lp} | {dc} | "
                f"{cmp47['routed_uniform']} -> {cmp47['routed_inferred']} | "
                f"{'yes' if cmp47['inferred_legal'] else 'no'} | {cmp47['inferred_new_drc']} | {miss_txt} |"
            )

    lines.extend([
        "",
        "## Smooth Score Correlation and Rank Inversions",
        "",
        "| Board | Trial | Candidates | Spearman(smooth, track) | Spearman(smooth, routed) | Spearman(HPWL, track) | Rank inversions |",
        "|---|---|---:|---:|---:|---:|---:|",
    ])
    def _fmt_corr(v):
        return "n/a" if v is None else f"{v:+.4f}"

    for b in payload["boards"]:
        for tkey in ("native_missing", "synthetic_missing", "all"):
            tr = b["trials"].get(tkey)
            if not tr:
                continue
            sc = tr["score_correlation"]
            lines.append(
                f"| {b['board']} | {tkey} | {sc['candidate_count']} | "
                f"{_fmt_corr(sc['smooth_vs_track_spearman'])} | "
                f"{_fmt_corr(sc['smooth_vs_routed_spearman'])} | "
                f"{_fmt_corr(sc['hpwl_vs_track_spearman'])} | {sc['rank_inversion_count']} |"
            )
    pc = payload["pooled_score_correlation"]
    lines.append(
        f"| **Pooled (all trials)** | all | {pc['candidate_count']} | "
        f"{_fmt_corr(pc['smooth_vs_track_spearman'])} | "
        f"{_fmt_corr(pc['smooth_vs_routed_spearman'])} | "
        f"{_fmt_corr(pc['hpwl_vs_track_spearman'])} | {pc['rank_inversion_count']} |"
    )

    lines.extend([
        "",
        "## Hard Constraints and KiCad 10.0.9 Verification Checks",
        "",
        "Each candidate checks fixed parts (zero drift), floorplan fences, same-side movable courtyard overlaps (zero allowed), preserved copper zones with KiCad 10.0.9 refill, on-board movable parts, and zero new KiCad 10.0.9 DRC violations.",
        "",
        "| Board | Trial | Candidate | Fixed drift | Movable overlaps | Fences ok | Zones kept/refilled | Off-board movable | Pre-existing fixed viols | New DRC |",
        "|---|---|---|---:|---:|---|---|---:|---:|---:|",
    ])
    for b in payload["boards"]:
        for tkey in ("native_missing", "synthetic_missing", "all"):
            tr = b["trials"].get(tkey)
            if not tr:
                continue
            for key in ("uniform_s1", "inferred_s1"):
                c = tr["candidates"][key]
                ch = c["checks"]
                ps = c["placer_summary"]
                rr = c["route"]
                z = ch["zones"]
                z_txt = f"{z['candidate_zone_count']}/{z['source_zone_count']} ({'refill' if rr['refill_used'] else 'none'})"
                lines.append(
                    f"| {b['board']} | {tkey} | {key} | {ch['fixed_parts']['drift_count']} | "
                    f"{ch['courtyard_overlaps']['movable_overlap_count']} | "
                    f"{'yes' if ch['fences']['ok'] else 'no'} | {z_txt} | "
                    f"{ch['on_board_movable']['off_board_count']} | "
                    f"{ps.get('preexisting_fixed_violation_count', 0)} | {rr['new_drc_violations']} |"
                )

    lines.extend([
        "",
        "## Input and Withheld Reference SHA-256 Digests",
        "",
        "| Board | Trial | Prepared input SHA-256 | Withheld reference SHA-256 |",
        "|---|---|---|---|",
    ])
    for b in payload["boards"]:
        for tkey in ("native_missing", "synthetic_missing", "all"):
            tr = b["trials"].get(tkey)
            if not tr:
                continue
            pm = tr["preparation"]
            lines.append(
                f"| {b['board']} | {tkey} | `{pm['prepared_input_sha256']}` | `{pm['reference_coords_sha256']}` |"
            )
    lines.append("")
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--router", required=True, help="Path to hyperroute executable.")
    parser.add_argument("--demos", default=None, help="Optional KiCad demos directory.")
    parser.add_argument("--out-dir", required=True, help="Directory for results.json and README.md.")
    parser.add_argument("--seeds", default="1,2,3", help="Comma-separated placement seeds.")
    parser.add_argument("--route-lock", default=None, help="Optional exclusive lock file path during routing.")
    parser.add_argument("--place-timeout", type=int, default=600, help="Per-candidate placement timeout in seconds.")
    parser.add_argument("--route-timeout", type=int, default=420, help="Per-board route timeout in seconds.")
    parser.add_argument("--place-workers", type=int, default=1, help="Parallel workers for Phase 1 placement only.")
    parser.add_argument("--route-workers", type=int, default=1,
                        help="Boards that Phase 2 routes at the same time. Use this for counts only, not for times.")
    parser.add_argument("--router-args", default="", help="Router options for Phase 2, for example '--threads 1'.")
    parser.add_argument("--place-decoupling", choices=("on", "off"), default=None,
                        help="Decoupling placement rule (item 328). Default: use the router default.")
    parser.add_argument("--boards", default=None, help="Optional comma-separated board stem filter.")
    args = parser.parse_args(argv)

    seeds = [int(s.strip()) for s in args.seeds.split(",") if s.strip()]
    boards_filter = [b.strip() for b in args.boards.split(",") if b.strip()] if args.boards else None

    payload = run_all_demos(
        router=args.router,
        demos_dir=args.demos,
        seeds=seeds,
        route_lock=args.route_lock,
        place_timeout=args.place_timeout,
        route_timeout=args.route_timeout,
        place_workers=args.place_workers,
        route_workers=args.route_workers,
        router_args=args.router_args.split(),
        place_decoupling=args.place_decoupling,
        boards_filter=boards_filter,
    )
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "results.json").write_text(pe.serialize_report_json(payload), encoding="utf-8", newline="\n")
    (out_dir / "README.md").write_text(format_ste_report(payload), encoding="utf-8", newline="\n")
    print(f"Wrote {out_dir / 'results.json'} and {out_dir / 'README.md'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
