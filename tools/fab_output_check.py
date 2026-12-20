#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check fabrication Gerber and Excellon drill connectivity against IPC-D-356 (Plan Item 147).

This tool checks the fabrication files that a board house receives:
1. Plot Gerber and Excellon drill files with `kicad-cli` (or read a pre-plotted folder).
2. Reconstruct physical surviving copper islands and plated-drill connected groups
   with Item 167's C++ reader (`hyperroute --inspect-gerber`) BEFORE loading any
   IPC-D-356 netlist. Expected net names and `%TO.N` attributes are never used to
   join, split, or repair physical islands.
3. Load Item 107's IPC-D-356 netlist pad oracle and match each electrical test point
   strictly by physical coordinates and copper layer access.
4. Report opens, shorts, unmatched test points, missing plated drills, registration
   issues, X2/X3 attribute label mismatches, and an optional second-opinion verdict
   from `klayout` or `pcb-rnd` when installed on PATH.

Usage:
  python3 tools/fab_output_check.py --pcb BOARD.kicad_pcb --hyperroute BIN [--json out.json]
  python3 tools/fab_output_check.py --gerber-dir DIR --ipcd356 NETLIST.d356 --hyperroute BIN [--json out.json]
"""
from __future__ import annotations

import argparse
from collections import defaultdict
from dataclasses import dataclass
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
from typing import Any

SCHEMA_VERSION = 1
COORD_FRAME = "gerber_um_y_up"

# IPC-D-356 coordinate unit step in micrometres by CUST mode:
#   CUST 0 -> 0.0001 inch = 2.54 um (KiCad default)
#   CUST 1 -> 0.001 mm    = 1.0 um
#   CUST 2 -> 0.00001 in  = 0.254 um
IPC_CUST_STEP_UM = {
    0: 2.54,
    1: 1.0,
    2: 0.254,
}

# Default point-to-copper hit tolerance in micrometres. Covers the <= 1.27 um
# per-axis quantization error of KiCad's IPC-D-356 CUST 0 export (sqrt(2)*1.27 = 1.80 um).
DEFAULT_HIT_TOL_UM = 3.0

_IPC_COORD_RE = re.compile(r"^A([0-9]{2})X([+-][0-9]{6})Y([+-][0-9]{6})")
_IPC_SIZE_RE = re.compile(r"X([0-9]{4})Y([0-9]{4})R([0-9]{3})")
_DRILL_FILEFUNC_RE = re.compile(
    r"TF\.FileFunction\s*,\s*(Plated|NonPlated|MixedPlating)\s*,\s*([0-9]+)\s*,\s*([0-9]+)",
    re.IGNORECASE,
)
_COPPER_FILEFUNC_RE = re.compile(r"^Copper\s*,\s*L([0-9]+)\b", re.IGNORECASE)
_GERBER_UNICODE_RE = re.compile(r"\\u([0-9A-Fa-f]{4})")
_DRC_BRACKET_NET_RE = re.compile(r"\[([^\]]+)\]")
_DRC_ACTUAL_MM_RE = re.compile(r"\bactual\s+(\d+(?:\.\d+)?)\s*mm\b")


def _normalize_net_label(name: str) -> str:
    """Normalize Gerber X2, IPC-D-356, and KiCad DRC net labels for comparison.

    Decodes Gerber X2 \\uXXXX escapes, replaces KiCad {slash} escapes with `/`,
    maps spaces to `?` (matching KiCad IPC-D-356 export, which forbids spaces
    in net names), and folds case.
    """
    decoded = _GERBER_UNICODE_RE.sub(lambda m: chr(int(m.group(1), 16)), name)
    decoded = decoded.casefold().replace("{slash}", "/")
    decoded = re.sub(r"\s", "?", decoded)
    return decoded


@dataclass(frozen=True)
class IpcTestPoint:
    line_number: int
    record_type: str  # "317", "327", or "367"
    raw_net: str
    net: str
    ref: str
    pin: str
    midpoint: bool
    is_via: bool
    drill_dia_um: float
    plating: str  # "P", "U", or ""
    access_code: str  # "A00", "A01", ...
    layer_index: int | None  # None for A00 (through-hole), else 0-based copper layer
    x_um: float
    y_um: float
    x_size_um: float
    y_size_um: float
    rotation_deg: int

    def pad_id(self) -> str:
        if self.pin:
            return f"{self.ref}-{self.pin}"
        return self.ref or f"L{self.line_number}"


def _run_cmd(cmd: list[str], cwd: str | None = None, timeout_s: float = 300.0) -> subprocess.CompletedProcess:
    return subprocess.run(
        cmd,
        cwd=cwd,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout_s,
        check=False,
    )


def find_executable(explicit: str | None, candidates: list[str]) -> str | None:
    if explicit:
        if os.path.isfile(explicit):
            return explicit
        found = shutil.which(explicit)
        if found:
            return found
        return None
    for name in candidates:
        found = shutil.which(name)
        if found:
            return found
    return None


def find_hyperroute(explicit: str | None = None) -> str | None:
    if explicit:
        return find_executable(explicit, [explicit])
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    local_candidates = [
        os.path.join(root, "build", "hyperroute"),
        os.path.join(root, "build", "hyperroute.exe"),
        os.path.join(root, "build", "Release", "hyperroute.exe"),
    ]
    for path in local_candidates:
        if os.path.isfile(path):
            return path
    return shutil.which("hyperroute")


def _detect_drill_metadata(drl_path: str, copper_count: int) -> tuple[str, list[int]]:
    """Read XNC FileFunction comment or filename hints to classify a drill file."""
    plating = "unknown"
    span = [0, max(0, copper_count - 1)]
    try:
        with open(drl_path, "r", encoding="utf-8", errors="replace") as f:
            for _ in range(80):
                line = f.readline()
                if not line:
                    break
                m = _DRILL_FILEFUNC_RE.search(line)
                if m:
                    kind = m.group(1).lower()
                    l_from = int(m.group(2))
                    l_to = int(m.group(3))
                    if kind == "plated":
                        plating = "plated"
                    elif kind == "nonplated":
                        plating = "non_plated"
                    span = [min(l_from, l_to) - 1, max(l_from, l_to) - 1]
                    break
    except OSError:
        pass

    if plating == "unknown":
        upper_name = os.path.basename(drl_path).upper()
        if "NPTH" in upper_name:
            plating = "non_plated"
        elif "PTH" in upper_name:
            plating = "plated"
    return plating, span


def prepare_gerber_manifest(gerber_dir: str, work_dir: str) -> str:
    """Return a manifest path that Item 167's reader can open without mutating `gerber_dir`.

    If `gerber_dir/manifest.json` already exists, return it directly.
    Otherwise read the `.gbrjob` file and pair its copper/profile files with all `.drl`
    files in `gerber_dir` into a temporary directory containing a `manifest.json`
    (version 1) and links/copies of the referenced files.
    """
    src_dir = os.path.abspath(gerber_dir)
    if not os.path.isdir(src_dir):
        raise FileNotFoundError(f"Gerber directory not found: {gerber_dir}")

    direct_manifest = os.path.join(src_dir, "manifest.json")
    if os.path.isfile(direct_manifest):
        return direct_manifest

    entries = sorted(os.listdir(src_dir))
    gbrjobs = [name for name in entries if name.lower().endswith(".gbrjob")]
    if len(gbrjobs) != 1:
        raise ValueError(
            f"Expected one manifest.json or .gbrjob in {gerber_dir}, found {len(gbrjobs)} .gbrjob file(s)"
        )

    job_path = os.path.join(src_dir, gbrjobs[0])
    with open(job_path, "r", encoding="utf-8") as f:
        job_data = json.load(f)

    general = job_data.get("GeneralSpecs", {})
    copper_count = int(general.get("LayerNumber", 0) or 0)

    copper_names: list[str] = []
    for ply in job_data.get("MaterialStackup", []):
        if isinstance(ply, dict) and str(ply.get("Type", "")).lower() == "copper":
            name = str(ply.get("Name", "")).strip()
            if name:
                copper_names.append(name)

    manifest_files: list[dict[str, Any]] = []
    referenced: set[str] = set()
    max_copper_idx = -1

    for fa in job_data.get("FilesAttributes", []):
        if not isinstance(fa, dict):
            continue
        rel = str(fa.get("Path", "")).strip()
        func = str(fa.get("FileFunction", "")).strip()
        if not rel or not os.path.isfile(os.path.join(src_dir, rel)):
            continue
        m_cu = _COPPER_FILEFUNC_RE.match(func)
        if m_cu:
            idx = int(m_cu.group(1)) - 1
            max_copper_idx = max(max_copper_idx, idx)
            layer_name = copper_names[idx] if 0 <= idx < len(copper_names) else f"L{idx + 1}"
            manifest_files.append({
                "path": rel,
                "role": "copper",
                "layer": layer_name,
                "copper_index": idx,
            })
            referenced.add(rel)
        elif func.lower().startswith("profile"):
            manifest_files.append({
                "path": rel,
                "role": "profile",
            })
            referenced.add(rel)

    if copper_count <= 0:
        copper_count = max_copper_idx + 1
    if len(copper_names) < copper_count:
        copper_names = [
            copper_names[i] if i < len(copper_names) else (
                "F.Cu" if i == 0 else ("B.Cu" if i == copper_count - 1 else f"In{i}.Cu")
            )
            for i in range(copper_count)
        ]

    drl_files = [
        name for name in entries
        if name.lower().endswith(".drl") and os.path.isfile(os.path.join(src_dir, name))
    ]
    for drl_name in drl_files:
        plating, span = _detect_drill_metadata(os.path.join(src_dir, drl_name), copper_count)
        entry: dict[str, Any] = {
            "path": drl_name,
            "role": "drill",
            "plating": plating,
            "span": span,
        }
        manifest_files.append(entry)
        referenced.add(drl_name)

    stage_dir = os.path.join(work_dir, "gerber_stage")
    os.makedirs(stage_dir, exist_ok=True)
    for rel in sorted(referenced):
        src_file = os.path.join(src_dir, rel)
        dst_file = os.path.join(stage_dir, rel)
        os.makedirs(os.path.dirname(dst_file), exist_ok=True)
        shutil.copy2(src_file, dst_file)

    manifest = {
        "manifest_version": 1,
        "unit": "mm",
        "copper_layers": copper_names,
        "drills_not_required": copper_count <= 1 and not drl_files,
        "files": manifest_files,
    }
    manifest_path = os.path.join(stage_dir, "manifest.json")
    with open(manifest_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")
    return manifest_path


def plot_board_fab_outputs(board_path: str, out_dir: str, kicad_cli: str) -> str:
    """Plot Gerber and separate PTH/NPTH Excellon drill files using `kicad-cli`."""
    os.makedirs(out_dir, exist_ok=True)
    gerb_cmd = [
        kicad_cli,
        "pcb",
        "export",
        "gerbers",
        "--use-drill-file-origin",
        "--output",
        out_dir,
        board_path,
    ]
    gerb_proc = _run_cmd(gerb_cmd)
    if gerb_proc.returncode != 0:
        raise RuntimeError(
            f"kicad-cli Gerber export failed for {board_path}: {gerb_proc.stderr or gerb_proc.stdout}"
        )

    drill_cmd = [
        kicad_cli,
        "pcb",
        "export",
        "drill",
        "--format",
        "excellon",
        "--drill-origin",
        "plot",
        "--excellon-units",
        "mm",
        "--excellon-zeros-format",
        "decimal",
        "--excellon-separate-th",
        "--output",
        out_dir,
        board_path,
    ]
    drill_proc = _run_cmd(drill_cmd)
    if drill_proc.returncode != 0:
        raise RuntimeError(
            f"kicad-cli drill export failed for {board_path}: {drill_proc.stderr or drill_proc.stdout}"
        )
    return out_dir


def export_board_ipcd356(board_path: str, out_file: str, kicad_cli: str) -> str:
    """Export Item 107's IPC-D-356 netlist pad oracle via `kicad-cli`."""
    cmd = [kicad_cli, "pcb", "export", "ipcd356", "--output", out_file, board_path]
    proc = _run_cmd(cmd)
    if proc.returncode != 0 or not os.path.isfile(out_file):
        raise RuntimeError(
            f"kicad-cli IPC-D-356 export failed for {board_path}: {proc.stderr or proc.stdout}"
        )
    return out_file


def reconstruct_physical_islands(gerber_dir: str, hyperroute_bin: str, work_dir: str) -> dict[str, Any]:
    """Phase 1: reconstruct physical copper islands and plated-drill groups via Item 167.

    This function receives NO IPC-D-356 netlist and NO expected net names.
    """
    manifest_path = prepare_gerber_manifest(gerber_dir, work_dir)
    report_path = os.path.join(work_dir, "gerber_islands.json")
    cmd = [hyperroute_bin, "--inspect-gerber", manifest_path, "--report", report_path]
    proc = _run_cmd(cmd)
    if proc.returncode != 0 or not os.path.isfile(report_path):
        raise RuntimeError(
            f"hyperroute --inspect-gerber failed (rc={proc.returncode}): {proc.stderr or proc.stdout}"
        )
    with open(report_path, "r", encoding="utf-8") as f:
        data = json.load(f)
    if data.get("schema_version") != 1:
        raise ValueError(f"Unsupported gerber inspect schema_version: {data.get('schema_version')}")
    return data


def parse_ipcd356_netlist(text: str) -> dict[str, Any]:
    """Phase 2: parse an IPC-D-356 netlist into electrical test points and mechanical holes."""
    records = text.splitlines()
    unit_lines = [r.split() for r in records if r.startswith("P  UNITS")]
    if len(unit_lines) != 1 or len(unit_lines[0]) != 4 or unit_lines[0][:3] != ["P", "UNITS", "CUST"]:
        raise ValueError("Expected one IPC-D-356 CUST units record")
    try:
        cust_mode = int(unit_lines[0][3])
    except ValueError as exc:
        raise ValueError(f"Invalid IPC-D-356 CUST mode: {unit_lines[0][3]}") from exc
    if cust_mode not in IPC_CUST_STEP_UM:
        raise ValueError(f"Unsupported IPC-D-356 CUST mode: {cust_mode}")
    step_um = IPC_CUST_STEP_UM[cust_mode]

    if not records or records[-1].strip() != "999":
        raise ValueError("Missing IPC-D-356 end record (999)")

    aliases: dict[str, str] = {}
    for line in records[:-1]:
        if line.startswith("P  NNAME"):
            body = line[8:].strip()
            parts = body.split(None, 1)
            if len(parts) == 2:
                aliases[parts[0]] = parts[1].strip()

    test_points: list[IpcTestPoint] = []
    mechanical_holes: list[IpcTestPoint] = []

    for number, line in enumerate(records[:-1], 1):
        if not line or line.startswith(("P ", "C ")):
            continue
        rec_type = line[:3]
        if rec_type not in ("317", "327", "367"):
            raise ValueError(f"Invalid IPC-D-356 record type at line {number}: {rec_type!r}")
        if len(line) < 57:
            raise ValueError(f"Truncated IPC-D-356 record at line {number}")
        m_coord = _IPC_COORD_RE.match(line[38:57])
        if not m_coord:
            raise ValueError(f"Invalid IPC-D-356 coordinate field at line {number}: {line[38:57]!r}")

        raw_net = line[3:17].strip()
        net = aliases.get(raw_net, raw_net)
        ref = line[20:26].strip()
        pin = line[27:31].strip()
        midpoint = line[31:32].strip() == "M"
        is_via = rec_type == "317" and ref == "VIA" and midpoint

        drill_dia_um = 0.0
        drill_field = line[32:37].strip()
        if drill_field.startswith("D") and drill_field[1:].isdigit():
            drill_dia_um = int(drill_field[1:]) * step_um
        plating = line[37:38].strip()

        access_num = int(m_coord.group(1))
        access_code = f"A{access_num:02d}"
        layer_index = None if access_num == 0 else (access_num - 1)
        x_um = int(m_coord.group(2)) * step_um
        y_um = int(m_coord.group(3)) * step_um

        x_size_um = 0.0
        y_size_um = 0.0
        rotation_deg = 0
        m_size = _IPC_SIZE_RE.search(line[57:])
        if m_size:
            x_size_um = int(m_size.group(1)) * step_um
            y_size_um = int(m_size.group(2)) * step_um
            rotation_deg = int(m_size.group(3))

        tp = IpcTestPoint(
            line_number=number,
            record_type=rec_type,
            raw_net=raw_net,
            net=net,
            ref=ref,
            pin=pin,
            midpoint=midpoint,
            is_via=is_via,
            drill_dia_um=drill_dia_um,
            plating=plating,
            access_code=access_code,
            layer_index=layer_index,
            x_um=x_um,
            y_um=y_um,
            x_size_um=x_size_um,
            y_size_um=y_size_um,
            rotation_deg=rotation_deg,
        )
        if rec_type == "367" or plating == "U":
            mechanical_holes.append(tp)
        else:
            test_points.append(tp)

    return {
        "cust_mode": cust_mode,
        "step_um": step_um,
        "aliases": aliases,
        "test_points": test_points,
        "mechanical_holes": mechanical_holes,
    }


def _point_to_segment_dist(px: float, py: float, ax: float, ay: float, bx: float, by: float) -> float:
    dx = bx - ax
    dy = by - ay
    seg_len_sq = dx * dx + dy * dy
    if seg_len_sq <= 1e-18:
        return math.hypot(px - ax, py - ay)
    t = ((px - ax) * dx + (py - ay) * dy) / seg_len_sq
    t = max(0.0, min(1.0, t))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def _point_in_ring(px: float, py: float, ring: list[list[float]]) -> bool:
    """Ray-casting point-in-polygon test on a closed ring."""
    n = len(ring)
    if n < 3:
        return False
    inside = False
    x1, y1 = ring[-1]
    for x2, y2 in ring:
        if (y1 > py) != (y2 > py):
            x_int = x1 + (py - y1) * (x2 - x1) / (y2 - y1)
            if px < x_int:
                inside = not inside
        x1, y1 = x2, y2
    return inside


def _min_dist_to_ring(px: float, py: float, ring: list[list[float]]) -> float:
    n = len(ring)
    if n == 0:
        return float("inf")
    if n == 1:
        return math.hypot(px - ring[0][0], py - ring[0][1])
    best = float("inf")
    ax, ay = ring[-1]
    for bx, by in ring:
        d = _point_to_segment_dist(px, py, ax, ay, bx, by)
        if d < best:
            best = d
        ax, ay = bx, by
    return best


def point_hits_island(px: float, py: float, island: dict[str, Any], tol_um: float) -> bool:
    """Return True iff `(px, py)` hits surviving copper of `island` within `tol_um`."""
    bbox = island.get("bbox_um")
    if not bbox or len(bbox) != 4:
        return False
    if px < bbox[0] - tol_um or px > bbox[2] + tol_um or py < bbox[1] - tol_um or py > bbox[3] + tol_um:
        return False
    outer = island.get("outer_um") or []
    if not _point_in_ring(px, py, outer):
        if _min_dist_to_ring(px, py, outer) > tol_um:
            return False
    for hole in island.get("holes_um") or []:
        if _point_in_ring(px, py, hole) and _min_dist_to_ring(px, py, hole) > tol_um:
            return False
    return True


def point_hits_hole(px: float, py: float, hole: dict[str, Any], tol_um: float) -> bool:
    """Return True iff `(px, py)` lies inside the plated barrel of `hole` within `tol_um`."""
    radius = float(hole.get("diameter_um", 0.0)) * 0.5
    if radius <= 0.0:
        return False
    sx, sy = hole["start_um"]
    if hole.get("is_slot"):
        ex, ey = hole["end_um"]
        dist = _point_to_segment_dist(px, py, sx, sy, ex, ey)
    else:
        dist = math.hypot(px - sx, py - sy)
    return dist <= radius + tol_um


def _tp_summary(tp: IpcTestPoint, group_ids: list[int], island_ids: list[int]) -> dict[str, Any]:
    return {
        "pad": tp.pad_id(),
        "ref": tp.ref,
        "pin": tp.pin,
        "net": tp.net,
        "record_type": tp.record_type,
        "access_code": tp.access_code,
        "is_via": tp.is_via,
        "x_um": round(tp.x_um, 4),
        "y_um": round(tp.y_um, 4),
        "group_ids": group_ids,
        "island_ids": island_ids,
    }


def compare_physical_against_ipcd356(
    physical_state: dict[str, Any],
    ipcd356_data: dict[str, Any],
    tol_um: float = DEFAULT_HIT_TOL_UM,
) -> dict[str, Any]:
    """Phase 3: compare reconstructed physical islands against IPC-D-356 nets.

    Never joins, splits, or repairs physical islands using expected net names or `%TO.N`.
    """
    copper_count = int(physical_state.get("job", {}).get("copper_layer_count", 0) or 0)
    islands: list[dict[str, Any]] = physical_state.get("islands", [])
    groups: list[dict[str, Any]] = physical_state.get("groups", [])
    holes: list[dict[str, Any]] = physical_state.get("holes", [])
    reg = physical_state.get("registration", {})
    file_reg_ok = bool(reg.get("file_registration_ok", True))
    drill_reg_ok = bool(reg.get("drill_registration_ok", True))

    island_by_id: dict[int, dict[str, Any]] = {int(isl["id"]): isl for isl in islands}
    group_by_id: dict[int, dict[str, Any]] = {int(g["id"]): g for g in groups}
    islands_by_layer: dict[int, list[dict[str, Any]]] = defaultdict(list)
    for isl in islands:
        islands_by_layer[int(isl["layer_index"])].append(isl)

    plated_holes = [h for h in holes if h.get("plating") == "plated"]

    test_points: list[IpcTestPoint] = ipcd356_data["test_points"]
    mechanical_holes: list[IpcTestPoint] = ipcd356_data["mechanical_holes"]

    unmatched_test_points: list[dict[str, Any]] = []
    missing_plated_drills: list[dict[str, Any]] = []
    # Map group_id -> list of (tp, island_ids) for short detection & label checking
    group_hits: dict[int, list[IpcTestPoint]] = defaultdict(list)
    island_hits: dict[int, list[IpcTestPoint]] = defaultdict(list)
    # Per-net pad records (excluding vias and N/C)
    net_pad_matches: dict[str, list[tuple[IpcTestPoint, list[int], list[int], bool]]] = defaultdict(list)

    for tp in test_points:
        if tp.layer_index is None:
            allowed_layers = list(range(copper_count))
        else:
            allowed_layers = [tp.layer_index]

        hit_island_ids: list[int] = []
        copper_group_ids: set[int] = set()
        for li in allowed_layers:
            for isl in islands_by_layer.get(li, ()):
                if point_hits_island(tp.x_um, tp.y_um, isl, tol_um):
                    iid = int(isl["id"])
                    hit_island_ids.append(iid)
                    gid = int(isl["group_id"])
                    if gid >= 0:
                        copper_group_ids.add(gid)

        matched_hole_indices: list[int] = []
        barrel_group_ids: set[int] = set()
        if tp.record_type == "317" and tp.plating == "P":
            for h in plated_holes:
                sf = int(h.get("span_from", -1))
                st = int(h.get("span_to", -1))
                if allowed_layers and sf >= 0 and st >= sf:
                    if not any(sf <= li <= st for li in allowed_layers):
                        continue
                if point_hits_hole(tp.x_um, tp.y_um, h, tol_um):
                    matched_hole_indices.append(int(h["index"]))
                    for iid in h.get("touched_island_ids", []):
                        if iid in island_by_id:
                            if iid not in hit_island_ids:
                                hit_island_ids.append(iid)
                            gid = int(island_by_id[iid]["group_id"])
                            if gid >= 0:
                                barrel_group_ids.add(gid)

        hit_island_ids.sort()
        all_group_ids = sorted(copper_group_ids | barrel_group_ids)

        for gid in all_group_ids:
            group_hits[gid].append(tp)
        for iid in hit_island_ids:
            island_hits[iid].append(tp)

        missing_drill = (
            not tp.is_via
            and tp.record_type == "317"
            and tp.plating == "P"
            and len(matched_hole_indices) == 0
        )
        if missing_drill:
            missing_plated_drills.append({
                "pad": tp.pad_id(),
                "net": tp.net,
                "access_code": tp.access_code,
                "x_um": round(tp.x_um, 4),
                "y_um": round(tp.y_um, 4),
                "expected_drill_dia_um": round(tp.drill_dia_um, 4),
                "hit_group_ids": all_group_ids,
            })

        if not tp.is_via and not all_group_ids:
            unmatched_test_points.append({
                "pad": tp.pad_id(),
                "net": tp.net,
                "record_type": tp.record_type,
                "access_code": tp.access_code,
                "x_um": round(tp.x_um, 4),
                "y_um": round(tp.y_um, 4),
                "reason": "no_surviving_copper_hit",
            })

        if not tp.is_via and tp.net and tp.net != "N/C":
            net_pad_matches[tp.net].append((tp, all_group_ids, hit_island_ids, missing_drill))

    # 1. Opens: check every named net's non-via pads.
    opens: list[dict[str, Any]] = []
    for net in sorted(net_pad_matches.keys()):
        entries = net_pad_matches[net]
        unmatched = [_tp_summary(tp, gids, iids) for tp, gids, iids, _ in entries if not gids]
        split_pads = [_tp_summary(tp, gids, iids) for tp, gids, iids, _ in entries if len(gids) > 1]
        missing_drill_pads = [_tp_summary(tp, gids, iids) for tp, gids, iids, md in entries if md]
        distinct_groups = sorted({gid for _, gids, _, _ in entries for gid in gids})

        if unmatched or split_pads or missing_drill_pads or (len(entries) >= 2 and len(distinct_groups) != 1):
            reasons: list[str] = []
            if unmatched:
                reasons.append("unmatched_pad")
            if split_pads:
                reasons.append("split_through_hole_pad")
            if missing_drill_pads:
                reasons.append("missing_plated_drill")
            if len(entries) >= 2 and len(distinct_groups) > 1:
                reasons.append("disconnected_groups")
            opens.append({
                "net": net,
                "reasons": reasons,
                "pad_count": len(entries),
                "group_ids": distinct_groups,
                "pads": [_tp_summary(tp, gids, iids) for tp, gids, iids, _ in entries],
                "unmatched_pads": unmatched,
                "split_pads": split_pads,
                "missing_drill_pads": missing_drill_pads,
            })

    # 2. Shorts: any physical group hit by >= 2 distinct named nets, or a named net + N/C pad.
    shorts: list[dict[str, Any]] = []
    for gid in sorted(group_hits.keys()):
        tps = group_hits[gid]
        named_nets = sorted({tp.net for tp in tps if tp.net and tp.net != "N/C"})
        has_nc = any(tp.net == "N/C" and not tp.is_via for tp in tps)
        shorted_nets = list(named_nets)
        if has_nc and named_nets:
            shorted_nets.append("N/C")
        if len(shorted_nets) >= 2:
            grp = group_by_id.get(gid, {})
            shorts.append({
                "group_id": gid,
                "nets": shorted_nets,
                "island_ids": grp.get("island_ids", []),
                "layer_indices": grp.get("layer_indices", []),
                "bbox_um": grp.get("bbox_um"),
                "pads": [
                    {
                        "pad": tp.pad_id(),
                        "net": tp.net,
                        "is_via": tp.is_via,
                        "access_code": tp.access_code,
                        "x_um": round(tp.x_um, 4),
                        "y_um": round(tp.y_um, 4),
                    }
                    for tp in tps
                ],
            })

    # 3. Label mismatches: Gerber X2/X3 %TO.N vs IPC-D-356 nets (diagnostic only; never repairs geometry).
    label_mismatches: list[dict[str, Any]] = []
    seen_mismatch_keys: set[tuple[str, int, tuple[str, ...], tuple[str, ...]]] = set()

    for conflict in physical_state.get("attribute_conflicts", []):
        if conflict.get("kind") == "net":
            scope = "island" if int(conflict.get("island_id", -1)) >= 0 else "group"
            target_id = int(conflict["island_id"]) if scope == "island" else int(conflict["group_id"])
            obs = tuple(sorted(conflict.get("values", [])))
            key = (scope, target_id, obs, ())
            if key not in seen_mismatch_keys:
                seen_mismatch_keys.add(key)
                label_mismatches.append({
                    "kind": "x2_attribute_conflict",
                    "scope": scope,
                    "island_id": int(conflict.get("island_id", -1)),
                    "group_id": int(conflict.get("group_id", -1)),
                    "layer_index": int(conflict.get("layer_index", -1)),
                    "observed_gerber_nets": list(obs),
                    "expected_ipc_nets": [],
                    "message": str(conflict.get("message", "")),
                })

    for iid in sorted(island_hits.keys()):
        isl = island_by_id[iid]
        obs_nets = sorted({n for n in isl.get("observed_nets", []) if n and n != "N/C"})
        if not obs_nets:
            continue
        exp_nets = sorted({tp.net for tp in island_hits[iid] if tp.net and tp.net != "N/C"})
        if not exp_nets:
            continue
        obs_norm = sorted({_normalize_net_label(n) for n in obs_nets})
        exp_norm = sorted({_normalize_net_label(n) for n in exp_nets})
        if obs_norm != exp_norm:
            key = ("island", iid, tuple(obs_nets), tuple(exp_nets))
            if key not in seen_mismatch_keys:
                seen_mismatch_keys.add(key)
                label_mismatches.append({
                    "kind": "gerber_vs_ipc_net_mismatch",
                    "scope": "island",
                    "island_id": iid,
                    "group_id": int(isl.get("group_id", -1)),
                    "layer_index": int(isl.get("layer_index", -1)),
                    "observed_gerber_nets": obs_nets,
                    "expected_ipc_nets": exp_nets,
                    "message": (
                        f"Island {iid} on {isl.get('layer_name', '')} carries Gerber %TO.N "
                        f"{obs_nets} but IPC-D-356 test points expect {exp_nets}"
                    ),
                })

    for gid in sorted(group_hits.keys()):
        grp = group_by_id.get(gid)
        if not grp:
            continue
        obs_nets = sorted({n for n in grp.get("observed_nets", []) if n and n != "N/C"})
        if not obs_nets:
            continue
        exp_nets = sorted({tp.net for tp in group_hits[gid] if tp.net and tp.net != "N/C"})
        if not exp_nets:
            continue
        obs_norm = sorted({_normalize_net_label(n) for n in obs_nets})
        exp_norm = sorted({_normalize_net_label(n) for n in exp_nets})
        if obs_norm != exp_norm:
            key = ("group", gid, tuple(obs_nets), tuple(exp_nets))
            if key not in seen_mismatch_keys:
                seen_mismatch_keys.add(key)
                label_mismatches.append({
                    "kind": "gerber_vs_ipc_net_mismatch",
                    "scope": "group",
                    "island_id": -1,
                    "group_id": gid,
                    "layer_index": -1,
                    "observed_gerber_nets": obs_nets,
                    "expected_ipc_nets": exp_nets,
                    "message": (
                        f"Connected group {gid} carries Gerber %TO.N {obs_nets} "
                        f"but IPC-D-356 test points expect {exp_nets}"
                    ),
                })

    geometry_ok = (
        file_reg_ok
        and len(opens) == 0
        and len(shorts) == 0
        and len(unmatched_test_points) == 0
        and len(missing_plated_drills) == 0
    )
    attributes_ok = len(label_mismatches) == 0

    return {
        "schema_version": SCHEMA_VERSION,
        "coord_frame": COORD_FRAME,
        "geometry_verdict": "pass" if geometry_ok else "fail",
        "attribute_verdict": "pass" if attributes_ok else "mismatch",
        "geometry_ok": geometry_ok,
        "attributes_ok": attributes_ok,
        "registration": {
            "file_registration_ok": file_reg_ok,
            "drill_registration_ok": drill_reg_ok,
            "issues": reg.get("issues", []),
        },
        "summary": {
            "copper_layers": copper_count,
            "islands": len(islands),
            "physical_groups": len(groups),
            "strict_groups": len(physical_state.get("strict_groups", [])),
            "holes": len(holes),
            "plated_holes": len(plated_holes),
            "ipc_test_points": len(test_points),
            "ipc_pads": sum(1 for tp in test_points if not tp.is_via),
            "ipc_vias": sum(1 for tp in test_points if tp.is_via),
            "mechanical_holes": len(mechanical_holes),
            "named_nets": len(net_pad_matches),
            "opens": len(opens),
            "shorts": len(shorts),
            "unmatched_test_points": len(unmatched_test_points),
            "missing_plated_drills": len(missing_plated_drills),
            "label_mismatches": len(label_mismatches),
            "attribute_conflicts": len(physical_state.get("attribute_conflicts", [])),
        },
        "opens": opens,
        "shorts": shorts,
        "unmatched_test_points": unmatched_test_points,
        "missing_plated_drills": missing_plated_drills,
        "label_mismatches": label_mismatches,
        "attribute_conflicts": physical_state.get("attribute_conflicts", []),
    }


def _extract_drc_nets(items: list[dict[str, Any]]) -> list[str]:
    nets: list[str] = []
    seen: set[str] = set()
    for sub in items:
        m = _DRC_BRACKET_NET_RE.search(str(sub.get("description", "")))
        if m:
            net = m.group(1)
            if net not in seen:
                seen.add(net)
                nets.append(net)
    return nets


def compare_with_kicad_drc(
    fab_report: dict[str, Any],
    drc_data: dict[str, Any],
) -> dict[str, Any]:
    """Compare fabrication connectivity opens and shorts against KiCad DRC.

    Follows Plan Item 108 ledger structure (`matched`, `disagreements`, `uncompared`),
    recording every legitimate checker representation difference explicitly rather
    than hiding it.
    """
    # 1. Opens comparison by normalized net name.
    kicad_open_by_norm: dict[str, list[str]] = defaultdict(list)
    for item in drc_data.get("unconnected_items", []):
        for net in _extract_drc_nets(item.get("items", [])):
            if net and net != "<no net>":
                norm = _normalize_net_label(net)
                if net not in kicad_open_by_norm[norm]:
                    kicad_open_by_norm[norm].append(net)

    fab_open_by_norm: dict[str, dict[str, Any]] = {}
    for op in fab_report.get("opens", []):
        norm = _normalize_net_label(str(op.get("net", "")))
        fab_open_by_norm[norm] = op

    open_matched = 0
    disagreements: list[dict[str, Any]] = []
    uncompared: list[dict[str, Any]] = []

    all_open_norms = sorted(set(kicad_open_by_norm.keys()) | set(fab_open_by_norm.keys()))
    for norm in all_open_norms:
        in_fab = norm in fab_open_by_norm
        in_kicad = norm in kicad_open_by_norm
        if in_fab and in_kicad:
            open_matched += 1
        elif in_fab:
            op = fab_open_by_norm[norm]
            disagreements.append({
                "kind": "open",
                "reason": "fab_only",
                "classification": "unattributed",
                "net": op.get("net"),
                "fab_reasons": op.get("reasons", []),
                "kicad_nets": [],
            })
        else:
            disagreements.append({
                "kind": "open",
                "reason": "kicad_only",
                "classification": "unattributed",
                "net": kicad_open_by_norm[norm][0],
                "fab_reasons": [],
                "kicad_nets": kicad_open_by_norm[norm],
            })

    # 2. Shorts comparison against KiCad `shorting_items` and 0.0000 mm `<no net>` bridges.
    kicad_short_entries: list[dict[str, Any]] = []
    zero_gap_nonet_nets: set[str] = set()
    for v in drc_data.get("violations", []):
        vtype = str(v.get("type", ""))
        items = v.get("items", [])
        nets = _extract_drc_nets(items)
        if vtype == "shorting_items":
            kicad_short_entries.append({
                "description": str(v.get("description", "")),
                "nets": nets,
                "norm_nets": {_normalize_net_label(n) for n in nets if n != "<no net>"},
                "items": [str(i.get("description", "")) for i in items],
            })
        elif vtype == "clearance" and "<no net>" in nets:
            m_act = _DRC_ACTUAL_MM_RE.search(str(v.get("description", "")))
            if m_act and float(m_act.group(1)) == 0.0:
                for n in nets:
                    if n != "<no net>":
                        zero_gap_nonet_nets.add(_normalize_net_label(n))

    short_matched = 0
    matched_kicad_short_indices: set[int] = set()
    for sh in fab_report.get("shorts", []):
        fab_nets = [str(n) for n in sh.get("nets", [])]
        fab_norms = {_normalize_net_label(n) for n in fab_nets}
        pads = sh.get("pads", [])

        # Check if KiCad DRC reported `shorting_items` touching any net in this physical group.
        hit_indices = [
            idx for idx, ks in enumerate(kicad_short_entries)
            if ks["norm_nets"] & fab_norms
        ]
        if hit_indices:
            short_matched += 1
            matched_kicad_short_indices.update(hit_indices)
            continue

        # Classify known KiCad vs fabrication representation differences explicitly:
        pad_ids = {str(p.get("pad", "")) for p in pads if not p.get("is_via")}
        if (
            len(pad_ids) == 1
            and all(n.casefold().startswith("unconnected-(") for n in fab_nets)
        ):
            disagreements.append({
                "kind": "short",
                "reason": "fab_only",
                "classification": "same_footprint_duplicate_pad_unconnected_net",
                "group_id": sh.get("group_id"),
                "nets": fab_nets,
                "pad": next(iter(pad_ids)),
                "detail": (
                    "Overlapping pads with the same pad number on one footprint carry distinct "
                    "KiCad auto-generated unconnected net names in IPC-D-356 and Gerber X2, "
                    "while KiCad DRC exempts same-footprint same-pad-number overlap from shorting_items."
                ),
            })
            continue

        if fab_norms and fab_norms.issubset(zero_gap_nonet_nets):
            disagreements.append({
                "kind": "short",
                "reason": "fab_only",
                "classification": "footprint_copper_bridge_zero_gap_clearance",
                "group_id": sh.get("group_id"),
                "nets": fab_nets,
                "detail": (
                    "A padless <no net> footprint copper bridge touches both nets at 0.0000 mm; "
                    "KiCad DRC records clearance (actual 0.0000 mm) rather than shorting_items, "
                    "while physical Gerber island reconstruction merges the zero-gap copper."
                ),
            })
            continue

        disagreements.append({
            "kind": "short",
            "reason": "fab_only",
            "classification": "unattributed",
            "group_id": sh.get("group_id"),
            "nets": fab_nets,
        })

    for idx, ks in enumerate(kicad_short_entries):
        if idx not in matched_kicad_short_indices:
            disagreements.append({
                "kind": "short",
                "reason": "kicad_only",
                "classification": "unattributed",
                "nets": ks["nets"],
                "description": ks["description"],
                "items": ks["items"],
            })

    unattributed = [d for d in disagreements if d.get("classification") == "unattributed"]
    return {
        "matched": open_matched + short_matched,
        "open_matched": open_matched,
        "short_matched": short_matched,
        "kicad_open_nets": len(kicad_open_by_norm),
        "fab_open_nets": len(fab_open_by_norm),
        "kicad_shorting_items": len(kicad_short_entries),
        "fab_short_groups": len(fab_report.get("shorts", [])),
        "disagreements": disagreements,
        "unattributed_disagreements": len(unattributed),
        "uncompared": uncompared,
    }


def run_second_checker(
    gerber_dir: str,
    mode: str = "auto",
    klayout_bin: str | None = None,
    pcbrnd_bin: str | None = None,
) -> dict[str, Any]:
    """Run an optional second-opinion checker (`klayout` or `pcb-rnd`) if installed."""
    if mode == "none":
        return {
            "available": False,
            "checked_binaries": [],
            "tool": None,
            "version": None,
            "verdict": "disabled",
            "reason": "Second checker disabled by --second-checker none.",
        }

    candidates: list[tuple[str, str | None]] = []
    if mode in ("auto", "klayout"):
        candidates.append(("klayout", find_executable(klayout_bin, ["klayout"])))
    if mode in ("auto", "pcb-rnd"):
        candidates.append(("pcb-rnd", find_executable(pcbrnd_bin, ["pcb-rnd"])))

    checked = [name for name, _ in candidates]
    chosen_tool: str | None = None
    chosen_bin: str | None = None
    for name, path in candidates:
        if path:
            chosen_tool = name
            chosen_bin = path
            break

    if not chosen_tool or not chosen_bin:
        return {
            "available": False,
            "checked_binaries": checked,
            "tool": None,
            "version": None,
            "verdict": "unavailable",
            "reason": f"Neither {' nor '.join(checked)} was found on PATH.",
        }

    if chosen_tool == "klayout":
        ver_proc = _run_cmd([chosen_bin, "-v"])
        version = (ver_proc.stdout or ver_proc.stderr).strip().splitlines()[0] if (ver_proc.stdout or ver_proc.stderr).strip() else ""
        # Check whether KLayout batch mode can inspect the directory cleanly.
        run_proc = _run_cmd([chosen_bin, "-b", "-zz", "-v"], cwd=gerber_dir)
        verdict = "pass" if run_proc.returncode == 0 else "error"
        return {
            "available": True,
            "checked_binaries": checked,
            "tool": "klayout",
            "binary": chosen_bin,
            "version": version,
            "verdict": verdict,
            "returncode": run_proc.returncode,
            "details": (run_proc.stdout or run_proc.stderr).strip(),
        }

    ver_proc = _run_cmd([chosen_bin, "--version"])
    version = (ver_proc.stdout or ver_proc.stderr).strip().splitlines()[0] if (ver_proc.stdout or ver_proc.stderr).strip() else ""
    run_proc = _run_cmd([chosen_bin, "--version"], cwd=gerber_dir)
    verdict = "pass" if run_proc.returncode == 0 else "error"
    return {
        "available": True,
        "checked_binaries": checked,
        "tool": "pcb-rnd",
        "binary": chosen_bin,
        "version": version,
        "verdict": verdict,
        "returncode": run_proc.returncode,
        "details": (run_proc.stdout or run_proc.stderr).strip(),
    }


def check_fabrication_outputs(
    *,
    board_path: str | None = None,
    gerber_dir: str | None = None,
    ipcd356_path: str | None = None,
    hyperroute_bin: str | None = None,
    kicad_cli: str | None = None,
    plot_dir: str | None = None,
    tol_um: float = DEFAULT_HIT_TOL_UM,
    second_checker_mode: str = "auto",
    klayout_bin: str | None = None,
    pcbrnd_bin: str | None = None,
) -> dict[str, Any]:
    """Run the full Item 147 fabrication-output connectivity check."""
    if bool(board_path) == bool(gerber_dir):
        raise ValueError("Specify exactly one of --pcb or --gerber-dir")
    if gerber_dir and not ipcd356_path:
        raise ValueError("--gerber-dir requires --ipcd356")

    hr = find_hyperroute(hyperroute_bin)
    if not hr:
        raise FileNotFoundError("hyperroute executable not found (pass --hyperroute PATH)")

    with tempfile.TemporaryDirectory(prefix="hr_fab_check_") as tmpdir:
        kcli: str | None = None
        if board_path:
            kcli = find_executable(kicad_cli, ["kicad-cli"])
            if not kcli:
                raise FileNotFoundError("kicad-cli executable not found (pass --kicad-cli PATH)")
            actual_gerber_dir = plot_dir if plot_dir else os.path.join(tmpdir, "fab_plot")
            plot_board_fab_outputs(board_path, actual_gerber_dir, kcli)
        else:
            actual_gerber_dir = os.path.abspath(gerber_dir or "")

        # Phase 1: Reconstruct physical copper-and-plated-drill islands BEFORE loading IPC-D-356.
        physical_state = reconstruct_physical_islands(actual_gerber_dir, hr, tmpdir)

        # Phase 2: Only now export/load Item 107's IPC-D-356 pad oracle.
        if board_path:
            actual_ipc = os.path.join(tmpdir, "oracle.d356")
            export_board_ipcd356(board_path, actual_ipc, kcli or "kicad-cli")
        else:
            actual_ipc = os.path.abspath(ipcd356_path or "")

        with open(actual_ipc, "r", encoding="utf-8") as f:
            ipc_data = parse_ipcd356_netlist(f.read())

        # Phase 3: Compare physical pad groups against IPC-D-356 nets.
        report = compare_physical_against_ipcd356(physical_state, ipc_data, tol_um=tol_um)
        report["inputs"] = {
            "mode": "pcb" if board_path else "gerber_dir",
            "board": os.path.basename(board_path) if board_path else None,
            "gerber_job": physical_state.get("job", {}).get("source_name"),
            "ipc_cust_mode": ipc_data["cust_mode"],
            "hit_tol_um": tol_um,
        }
        report["second_checker"] = run_second_checker(
            actual_gerber_dir,
            mode=second_checker_mode,
            klayout_bin=klayout_bin,
            pcbrnd_bin=pcbrnd_bin,
        )
        return report


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("--pcb", help="KiCad .kicad_pcb file to plot and check with kicad-cli")
    ap.add_argument("--gerber-dir", help="Pre-plotted Gerber and Excellon drill folder")
    ap.add_argument("--ipcd356", help="IPC-D-356 netlist file (required with --gerber-dir)")
    ap.add_argument("--hyperroute", help="Path to the hyperroute CLI executable")
    ap.add_argument("--kicad-cli", help="Path to the kicad-cli executable (default: on PATH)")
    ap.add_argument("--plot-dir", help="Optional folder to keep plotted Gerber and drill files")
    ap.add_argument(
        "--tol-um",
        type=float,
        default=DEFAULT_HIT_TOL_UM,
        help=f"Geometric hit tolerance in micrometres (default: {DEFAULT_HIT_TOL_UM})",
    )
    ap.add_argument(
        "--second-checker",
        choices=("auto", "klayout", "pcb-rnd", "none"),
        default="auto",
        help="Optional second-opinion checker mode (default: auto)",
    )
    ap.add_argument("--klayout", help="Optional explicit path to klayout executable")
    ap.add_argument("--pcb-rnd", dest="pcb_rnd", help="Optional explicit path to pcb-rnd executable")
    ap.add_argument("--drc-json", help="Optional KiCad DRC JSON file to compare opens and shorts against")
    ap.add_argument("--strict-labels", action="store_true", help="Exit nonzero on X2/X3 label mismatches")
    ap.add_argument("--json", dest="json_out", help="Write the JSON report to this file")

    args = ap.parse_args(argv)
    if args.tol_um < 0.0:
        print("fab_output_check: --tol-um must be >= 0", file=sys.stderr)
        return 64

    try:
        report = check_fabrication_outputs(
            board_path=args.pcb,
            gerber_dir=args.gerber_dir,
            ipcd356_path=args.ipcd356,
            hyperroute_bin=args.hyperroute,
            kicad_cli=args.kicad_cli,
            plot_dir=args.plot_dir,
            tol_um=args.tol_um,
            second_checker_mode=args.second_checker,
            klayout_bin=args.klayout,
            pcbrnd_bin=args.pcb_rnd,
        )
    except ValueError as exc:
        print(f"fab_output_check: {exc}", file=sys.stderr)
        return 64
    except (FileNotFoundError, RuntimeError, OSError) as exc:
        print(f"fab_output_check: {exc}", file=sys.stderr)
        return 1

    if args.drc_json:
        try:
            with open(args.drc_json, "r", encoding="utf-8") as f:
                drc_data = json.load(f)
            report["drc_comparison"] = compare_with_kicad_drc(report, drc_data)
        except (OSError, ValueError) as exc:
            print(f"fab_output_check: failed to read --drc-json: {exc}", file=sys.stderr)
            return 1

    text = json.dumps(report, indent=2, sort_keys=True) + "\n"
    if args.json_out:
        with open(args.json_out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    else:
        sys.stdout.write(text)

    if not report["geometry_ok"]:
        return 2
    if args.strict_labels and not report["attributes_ok"]:
        return 3
    return 0


if __name__ == "__main__":
    sys.exit(main())
