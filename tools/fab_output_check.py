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
   from KLayout. A pcb-rnd installation alone cannot verify the netlist.
5. Check the Gerber profile and cutouts. Compare them with the board within 1 um
   when a board or a version 2 release manifest is available.

It also writes and checks a release package (Plan Item 270). A package has the fabrication
files and `release-manifest.json`. The tool writes no package if a file format drops a
feature of the board and you did not accept the loss.

Usage:
  python3 tools/fab_output_check.py --pcb BOARD.kicad_pcb --hyperroute BIN [--json out.json]
  python3 tools/fab_output_check.py --gerber-dir DIR --ipcd356 NETLIST.d356 --hyperroute BIN [--json out.json]
  python3 tools/fab_output_check.py --pcb BOARD.kicad_pcb --write-package DIR --hyperroute BIN [--accept-lost CODES]
  python3 tools/fab_output_check.py --package DIR --hyperroute BIN [--json out.json]

Exit codes:
  0   The check passed. With --write-package, the package is in DIR.
  1   A program or a file is not available.
  2   The connectivity check, outline check or self-test failed.
  3   --strict-labels found a label mismatch.
  4   The package was refused: the formats lose board intent (`release.lost_intent`).
  5   The package does not agree with its manifest, or its files do not agree.
  64  The command line or an input file is not valid.
"""
from __future__ import annotations

import argparse
from collections import defaultdict
from dataclasses import dataclass
import importlib
import importlib.util
from itertools import groupby
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
from typing import Any

import fab_outline
import release_manifest as rm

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
_DRC_ITEM_REF_RE = re.compile(r"\bof\s+([^\s]+)\b")

# IPC-D-356 fixed column widths for component reference (cols 21..26) and pin (cols 28..31).
IPC_REF_FIELD_WIDTH = 6
IPC_PIN_FIELD_WIDTH = 4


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
    record_type: str  # "307" (blind or buried via), "317", "327", or "367"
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
        elif func.split(",")[0].lower() == "profile":
            manifest_files.append({
                "path": rel,
                "role": "profile",
            })
            referenced.add(rel)
        elif func.lower().startswith("paste"):
            side = "B.Paste" if "bot" in func.lower() else "F.Paste"
            manifest_files.append({
                "path": rel,
                "role": "paste",
                "layer": side,
            })
            referenced.add(rel)
        elif func.lower().startswith("soldermask"):
            side = "B.Mask" if "bot" in func.lower() else "F.Mask"
            manifest_files.append({
                "path": rel,
                "role": "solder_mask",
                "layer": side,
            })
            referenced.add(rel)
        else:
            # A job can put a Profile file on a drawing layer. Keep its actual
            # role so the reader can report the first draw at the wrong place.
            with open(os.path.join(src_dir, rel), encoding="utf-8", errors="replace") as stream:
                attrs = rm.gerber_attributes(stream.read(8192))
            if attrs.get("FileFunction", "").split(",")[0].lower() == "profile":
                manifest_files.append({"path": rel, "role": "other"})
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


def plot_board_fab_outputs(board_path: str, out_dir: str, kicad_cli: str, variant: str | None = None) -> str:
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
        *(["--variant", variant] if variant else []),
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


def reconstruct_physical_islands(
    gerber_dir: str,
    hyperroute_bin: str,
    work_dir: str,
    fab_profile: str | None = None,
    fab_limits_file: str | None = None,
) -> dict[str, Any]:
    """Phase 1: reconstruct physical copper islands and plated-drill groups via Item 167.

    This function receives NO IPC-D-356 netlist and NO expected net names.
    """
    if fab_profile and fab_limits_file:
        raise ValueError("--fab-limits-file cannot be combined with --fab-profile")
    manifest_path = prepare_gerber_manifest(gerber_dir, work_dir)
    report_path = os.path.join(work_dir, "gerber_islands.json")
    cmd = [hyperroute_bin, "--inspect-gerber", manifest_path, "--report", report_path]
    if fab_profile:
        cmd.extend(["--fab-profile", fab_profile])
    elif fab_limits_file:
        cmd.extend(["--fab-limits-file", os.path.abspath(fab_limits_file)])
    proc = _run_cmd(cmd)
    if proc.returncode != 0 or not os.path.isfile(report_path):
        msg = (proc.stderr or proc.stdout or "").strip()
        if fab_limits_file and proc.returncode == 64:
            raise ValueError(f"invalid --fab-limits-file: {msg}")
        raise RuntimeError(
            f"hyperroute --inspect-gerber failed (rc={proc.returncode}): {msg}"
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
        # Record 027 gives the land of the via in the 307 record before it. It adds no contact.
        if not line or line.startswith(("P ", "C ", "027")):
            continue
        rec_type = line[:3]
        if rec_type not in ("307", "317", "327", "367"):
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
        is_via = rec_type == "307" or (rec_type == "317" and ref == "VIA" and midpoint)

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


def _is_unassigned_electrical_pin(tp: IpcTestPoint) -> bool:
    """Return True iff `tp` is a non-via electrical pad with no assigned net."""
    return (
        not tp.is_via
        and tp.record_type != "367"
        and tp.plating != "U"
        and (not tp.net or tp.net == "N/C")
    )


def _is_placeholder_ref(ref: str) -> bool:
    return "*" in ref or "?" in ref


def _is_potentially_truncated_pin(ref: str, pin: str) -> bool:
    return len(ref) >= IPC_REF_FIELD_WIDTH or len(pin) >= IPC_PIN_FIELD_WIDTH


def _layer_name_map(physical_state: dict[str, Any], copper_count: int) -> dict[int, str]:
    names: dict[int, str] = {}
    job_names = physical_state.get("job", {}).get("copper_layer_names") or []
    for idx, name in enumerate(job_names):
        if name:
            names[idx] = str(name)
    for isl in physical_state.get("islands", []):
        li = int(isl.get("layer_index", -1))
        lname = str(isl.get("layer_name", "") or "")
        if li >= 0 and lname and li not in names:
            names[li] = lname
    for idx in range(copper_count):
        if idx not in names:
            if idx == 0:
                names[idx] = "F.Cu"
            elif copper_count >= 2 and idx == copper_count - 1:
                names[idx] = "B.Cu"
            else:
                names[idx] = f"In{idx}.Cu"
    return names


def _analyze_group_unassigned_pins(
    nc_tps: list[IpcTestPoint],
    tol_um: float,
) -> tuple[list[tuple[str, list[IpcTestPoint]]], list[str], list[IpcTestPoint]]:
    """Identify distinct unassigned electrical pins on one physical group.

    Returns `(distinct_pins, ambiguity_reasons, ambiguous_tps)`:
    - Duplicate observations of one pin at the same coordinates collapse to one pin.
    - Repeated pad numbers on one non-truncated, annotated component collapse to one pin.
    - Missing references, missing pin numbers on a shared reference, placeholder references
      at distinct coordinates, or IPC-D-356 field-width collisions at distinct coordinates
      are reported as ambiguities instead of silently passing or fabricating a short.
    """
    ordered = sorted(
        nc_tps,
        key=lambda tp: (
            tp.ref,
            tp.pin,
            round(tp.x_um, 4),
            round(tp.y_um, 4),
            tp.record_type,
            tp.access_code,
            tp.line_number,
        ),
    )
    if not ordered:
        return [], [], []
    if len(ordered) == 1:
        tp = ordered[0]
        return [(tp.pad_id(), [tp])], [], []

    distinct_pins: list[tuple[str, list[IpcTestPoint]]] = []
    ambiguity_reasons: set[str] = set()
    ambiguous_by_line: dict[int, IpcTestPoint] = {}

    missing_ref_tps = [tp for tp in ordered if not tp.ref]
    if missing_ref_tps:
        ambiguity_reasons.add("missing_ref")
        for tp in ordered:
            ambiguous_by_line[tp.line_number] = tp

    by_ref: dict[str, list[IpcTestPoint]] = defaultdict(list)
    for tp in ordered:
        if tp.ref:
            by_ref[tp.ref].append(tp)

    for ref in sorted(by_ref.keys()):
        ref_tps = by_ref[ref]
        numbered = [tp for tp in ref_tps if tp.pin]
        unnumbered = [tp for tp in ref_tps if not tp.pin]
        if unnumbered:
            if len(ref_tps) == 1:
                distinct_pins.append((ref, unnumbered))
            else:
                ambiguity_reasons.add("missing_pin_number")
                for tp in ref_tps:
                    ambiguous_by_line[tp.line_number] = tp
                if not numbered:
                    distinct_pins.append((ref, unnumbered))

        by_pin: dict[str, list[IpcTestPoint]] = defaultdict(list)
        for tp in numbered:
            by_pin[tp.pin].append(tp)

        for pin in sorted(by_pin.keys()):
            pin_tps = by_pin[pin]
            pin_id = f"{ref}-{pin}"
            separated = any(
                math.hypot(a.x_um - b.x_um, a.y_um - b.y_um) > tol_um
                for idx, a in enumerate(pin_tps)
                for b in pin_tps[idx + 1:]
            )
            if separated:
                if _is_placeholder_ref(ref):
                    ambiguity_reasons.add("placeholder_ref")
                    for tp in pin_tps:
                        ambiguous_by_line[tp.line_number] = tp
                if _is_potentially_truncated_pin(ref, pin):
                    ambiguity_reasons.add("truncated_identifier")
                    for tp in pin_tps:
                        ambiguous_by_line[tp.line_number] = tp
            distinct_pins.append((pin_id, pin_tps))

    ambiguous_tps = [ambiguous_by_line[line] for line in sorted(ambiguous_by_line.keys())]
    return distinct_pins, sorted(ambiguity_reasons), ambiguous_tps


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
    fab_profile: str | None = None,
    fab_limits_file: str | None = None,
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
    layer_names = _layer_name_map(physical_state, copper_count)
    islands_by_layer: dict[int, list[dict[str, Any]]] = defaultdict(list)
    for isl in islands:
        islands_by_layer[int(isl["layer_index"])].append(isl)

    plated_holes = [h for h in holes if h.get("plating") == "plated"]

    test_points: list[IpcTestPoint] = ipcd356_data["test_points"]
    mechanical_holes: list[IpcTestPoint] = ipcd356_data["mechanical_holes"]

    unmatched_test_points: list[dict[str, Any]] = []
    missing_plated_drills: list[dict[str, Any]] = []
    stacked_pads_without_plated_hole: list[dict[str, Any]] = []
    # Map group_id -> list of IpcTestPoint for short detection & label checking
    group_hits: dict[int, list[IpcTestPoint]] = defaultdict(list)
    group_tp_layers: dict[tuple[int, int], set[int]] = defaultdict(set)
    island_hits: dict[int, list[IpcTestPoint]] = defaultdict(list)
    # Per-net pad records (excluding vias and N/C)
    net_pad_matches: dict[str, list[tuple[IpcTestPoint, list[int], list[int], bool]]] = defaultdict(list)

    for tp in test_points:
        if tp.layer_index is None:
            allowed_layers = list(range(copper_count))
        else:
            allowed_layers = [tp.layer_index]

        hit_island_ids: list[int] = []
        hit_layers: set[int] = set()
        copper_group_ids: set[int] = set()
        for li in allowed_layers:
            for isl in islands_by_layer.get(li, ()):
                if point_hits_island(tp.x_um, tp.y_um, isl, tol_um):
                    iid = int(isl["id"])
                    hit_island_ids.append(iid)
                    hit_layers.add(li)
                    gid = int(isl["group_id"])
                    if gid >= 0:
                        copper_group_ids.add(gid)
                        group_tp_layers[(gid, tp.line_number)].add(li)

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
                                group_tp_layers[(gid, tp.line_number)].add(int(island_by_id[iid]["layer_index"]))

        hit_island_ids.sort()
        all_group_ids = sorted(copper_group_ids | barrel_group_ids)

        if tp.is_via and tp.record_type == "317" and tp.plating == "P" and len(matched_hole_indices) == 0:
            if len(hit_layers) >= 2:
                stacked_pads_without_plated_hole.append({
                    "code": "stacked_pads_without_plated_hole",
                    "pad": tp.pad_id(),
                    "net": tp.net,
                    "access_code": tp.access_code,
                    "x_um": round(tp.x_um, 4),
                    "y_um": round(tp.y_um, 4),
                    "layers": sorted(hit_layers),
                    "expected_drill_dia_um": round(tp.drill_dia_um, 4),
                })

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

    # 2. Shorts: any physical group hit by >= 2 distinct electrical identities
    #    (named nets and distinct unassigned N/C pins), plus unassigned pin ambiguities.
    shorts: list[dict[str, Any]] = []
    unassigned_pin_ambiguities: list[dict[str, Any]] = []
    for gid in sorted(group_hits.keys()):
        tps = group_hits[gid]
        grp = group_by_id.get(gid, {})
        grp_layer_indices = list(grp.get("layer_indices", []))
        grp_layers = [layer_names.get(li, f"L{li + 1}") for li in grp_layer_indices]

        named_nets = sorted({tp.net for tp in tps if tp.net and tp.net != "N/C"})
        nc_tps = [tp for tp in tps if _is_unassigned_electrical_pin(tp)]
        distinct_nc_pins, ambiguity_reasons, ambiguous_tps = _analyze_group_unassigned_pins(nc_tps, tol_um)

        shorted_nets = list(named_nets)
        if distinct_nc_pins and (named_nets or len(distinct_nc_pins) >= 2):
            for pin_id, _ in distinct_nc_pins:
                shorted_nets.append(f"N/C:{pin_id}")
        elif nc_tps and named_nets:
            shorted_nets.append("N/C")

        if len(shorted_nets) >= 2:
            if not nc_tps:
                short_kind = "named_net_short"
            elif named_nets:
                short_kind = "named_and_unassigned_short"
            else:
                short_kind = "unassigned_pin_short"

            unassigned_pin_entries: list[dict[str, Any]] = []
            for pin_id, obs_tps in distinct_nc_pins:
                rep_tp = obs_tps[0]
                pin_li = sorted({
                    li
                    for o in obs_tps
                    for li in group_tp_layers.get((gid, o.line_number), set())
                })
                unassigned_pin_entries.append({
                    "pin_id": pin_id,
                    "ref": rep_tp.ref,
                    "pin": rep_tp.pin,
                    "x_um": round(rep_tp.x_um, 4),
                    "y_um": round(rep_tp.y_um, 4),
                    "access_code": rep_tp.access_code,
                    "record_type": rep_tp.record_type,
                    "layer_indices": pin_li,
                    "layers": [layer_names.get(li, f"L{li + 1}") for li in pin_li],
                    "observation_count": len(obs_tps),
                    "observations": [
                        {
                            "line_number": o.line_number,
                            "record_type": o.record_type,
                            "access_code": o.access_code,
                            "x_um": round(o.x_um, 4),
                            "y_um": round(o.y_um, 4),
                            "layer_indices": sorted(group_tp_layers.get((gid, o.line_number), set())),
                            "layers": [
                                layer_names.get(li, f"L{li + 1}")
                                for li in sorted(group_tp_layers.get((gid, o.line_number), set()))
                            ],
                        }
                        for o in obs_tps
                    ],
                })

            shorts.append({
                "kind": short_kind,
                "group_id": gid,
                "nets": shorted_nets,
                "island_ids": grp.get("island_ids", []),
                "layer_indices": grp_layer_indices,
                "layers": grp_layers,
                "bbox_um": grp.get("bbox_um"),
                "unassigned_pins": unassigned_pin_entries,
                "pads": [
                    {
                        "pad": tp.pad_id(),
                        "net": tp.net,
                        "is_via": tp.is_via,
                        "access_code": tp.access_code,
                        "x_um": round(tp.x_um, 4),
                        "y_um": round(tp.y_um, 4),
                        "layer_indices": sorted(group_tp_layers.get((gid, tp.line_number), set())),
                        "layers": [
                            layer_names.get(li, f"L{li + 1}")
                            for li in sorted(group_tp_layers.get((gid, tp.line_number), set()))
                        ],
                    }
                    for tp in tps
                ],
            })

        if ambiguity_reasons:
            amb_pads = [
                {
                    "pad": tp.pad_id(),
                    "ref": tp.ref,
                    "pin": tp.pin,
                    "net": tp.net,
                    "record_type": tp.record_type,
                    "access_code": tp.access_code,
                    "plating": tp.plating,
                    "x_um": round(tp.x_um, 4),
                    "y_um": round(tp.y_um, 4),
                    "layer_indices": sorted(group_tp_layers.get((gid, tp.line_number), set())),
                    "layers": [
                        layer_names.get(li, f"L{li + 1}")
                        for li in sorted(group_tp_layers.get((gid, tp.line_number), set()))
                    ],
                    "line_number": tp.line_number,
                }
                for tp in ambiguous_tps
            ]
            unassigned_pin_ambiguities.append({
                "code": "unassigned_pin_ambiguous",
                "group_id": gid,
                "reasons": ambiguity_reasons,
                "island_ids": grp.get("island_ids", []),
                "layer_indices": grp_layer_indices,
                "layers": grp_layers,
                "bbox_um": grp.get("bbox_um"),
                "pads": amb_pads,
                "message": (
                    f"Physical group {gid} on {grp_layers} has {len(amb_pads)} unassigned IPC-D-356 "
                    f"pin records that cannot be distinguished ({', '.join(ambiguity_reasons)})."
                ),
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

    # 4. Width-eroded connectivity check (Item 190): never consult net labels to join islands.
    fab_audit_raw = physical_state.get("fab_profile_audit")
    eroded_raw = fab_audit_raw.get("eroded_connectivity") if isinstance(fab_audit_raw, dict) else None
    sliver_findings: list[dict[str, Any]] = []
    eroded_opens: list[dict[str, Any]] = []
    if isinstance(eroded_raw, dict):
        sliver_findings = list(eroded_raw.get("sliver_findings", []))
        eroded_islands: list[dict[str, Any]] = eroded_raw.get("eroded_islands", [])
        eroded_by_layer: dict[int, list[dict[str, Any]]] = defaultdict(list)
        for eisl in eroded_islands:
            eroded_by_layer[int(eisl["layer_index"])].append(eisl)
        eroded_tol = max(tol_um, float(eroded_raw.get("erosion_radius_um", 45.0)) * 0.25)

        for net in sorted(net_pad_matches.keys()):
            entries = net_pad_matches[net]
            if len(entries) < 2:
                continue
            pad_eroded_groups: list[tuple[IpcTestPoint, list[int]]] = []
            for tp, _, _, _ in entries:
                allowed = list(range(copper_count)) if tp.layer_index is None else [tp.layer_index]
                egids: set[int] = set()
                for li in allowed:
                    for eisl in eroded_by_layer.get(li, ()):
                        if point_hits_island(tp.x_um, tp.y_um, eisl, eroded_tol):
                            egid = int(eisl["eroded_group_id"])
                            if egid >= 0:
                                egids.add(egid)
                pad_eroded_groups.append((tp, sorted(egids)))
            distinct_egids = sorted({g for _, gs in pad_eroded_groups for g in gs})
            missing_eroded = [tp.pad_id() for tp, gs in pad_eroded_groups if not gs]
            if missing_eroded or len(distinct_egids) != 1:
                eroded_opens.append({
                    "code": "fragile_sliver_connection",
                    "net": net,
                    "eroded_group_ids": distinct_egids,
                    "missing_eroded_pads": missing_eroded,
                    "pads": [
                        {
                            "pad": tp.pad_id(),
                            "x_um": round(tp.x_um, 4),
                            "y_um": round(tp.y_um, 4),
                            "eroded_group_ids": gs,
                        }
                        for tp, gs in pad_eroded_groups
                    ],
                })

    hard_limit_findings = (
        list(fab_audit_raw.get("hard_limit_findings", [])) if isinstance(fab_audit_raw, dict) else []
    )
    surcharge_findings = (
        list(fab_audit_raw.get("surcharge_findings", [])) if isinstance(fab_audit_raw, dict) else []
    )
    limits_not_checked = (
        list(fab_audit_raw.get("limits_not_checked", [])) if isinstance(fab_audit_raw, dict) else []
    )
    unchecked_limits = (
        list(fab_audit_raw.get("unchecked_limits", [])) if isinstance(fab_audit_raw, dict) else []
    )
    plated_slots_raw = (
        fab_audit_raw.get("plated_slots") if isinstance(fab_audit_raw, dict) else None
    )
    confirmed_plated_slot_breaches = [
        f for f in hard_limit_findings
        if f.get("code") in ("below_min_plated_slot_width", "below_min_plated_slot_length_ratio")
        and bool(f.get("confirmed", False))
    ]
    confirmed_hard_findings = [
        f for f in hard_limit_findings if bool(f.get("confirmed", False))
    ]
    profile_selected = bool(fab_profile or fab_limits_file)
    if not profile_selected:
        profile_verdict = "not_selected"
    elif fab_limits_file:
        if confirmed_hard_findings:
            profile_verdict = "fail"
        elif unchecked_limits:
            profile_verdict = "partial"
        else:
            profile_verdict = "pass"
    elif confirmed_plated_slot_breaches:
        profile_verdict = "fail"
    else:
        profile_verdict = "pass"

    fab_profile_summary = None
    if isinstance(fab_audit_raw, dict):
        fab_profile_summary = {
            "profile": fab_audit_raw.get("profile"),
            "profile_selected": profile_selected,
            "profile_verdict": profile_verdict,
            "summary": fab_audit_raw.get("summary"),
            "unchecked_limits": unchecked_limits,
            "limits_not_checked": limits_not_checked,
            "hard_limit_findings": hard_limit_findings,
            "surcharge_findings": surcharge_findings,
            "plated_slots": plated_slots_raw,
            "eroded_connectivity": {
                "min_track_width_um": eroded_raw.get("min_track_width_um"),
                "erosion_radius_um": eroded_raw.get("erosion_radius_um"),
                "passed": bool(eroded_raw.get("passed", True)) and len(eroded_opens) == 0,
                "eroded_island_count": eroded_raw.get("eroded_island_count", 0),
                "eroded_group_count": eroded_raw.get("eroded_group_count", 0),
                "sliver_findings": sliver_findings,
            } if isinstance(eroded_raw, dict) else None,
        }

    has_confirmed_geometry_fault = (
        not file_reg_ok
        or len(opens) > 0
        or len(shorts) > 0
        or len(unmatched_test_points) > 0
        or len(missing_plated_drills) > 0
        or len(stacked_pads_without_plated_hole) > 0
        or len(sliver_findings) > 0
        or len(eroded_opens) > 0
        or (bool(fab_profile) and len(confirmed_plated_slot_breaches) > 0)
        or (bool(fab_limits_file) and len(confirmed_hard_findings) > 0)
    )
    geometry_ok = not has_confirmed_geometry_fault and len(unassigned_pin_ambiguities) == 0
    if geometry_ok:
        geometry_verdict = "pass"
    elif has_confirmed_geometry_fault:
        geometry_verdict = "fail"
    else:
        geometry_verdict = "ambiguous"
    attributes_ok = len(label_mismatches) == 0

    return {
        "schema_version": SCHEMA_VERSION,
        "coord_frame": COORD_FRAME,
        "geometry_verdict": geometry_verdict,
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
            "unassigned_pin_shorts": sum(1 for s in shorts if s.get("kind") == "unassigned_pin_short"),
            "unassigned_pin_ambiguities": len(unassigned_pin_ambiguities),
            "unmatched_test_points": len(unmatched_test_points),
            "missing_plated_drills": len(missing_plated_drills),
            "stacked_pads_without_plated_hole": len(stacked_pads_without_plated_hole),
            "fragile_sliver_connections": len(sliver_findings),
            "eroded_opens": len(eroded_opens),
            "hard_limit_findings": len(hard_limit_findings),
            "surcharge_findings": len(surcharge_findings),
            "plated_slot_breaches": len(confirmed_plated_slot_breaches),
            "plated_slot_unassessed": int(plated_slots_raw.get("unassessed_count", 0))
            if isinstance(plated_slots_raw, dict) else 0,
            "label_mismatches": len(label_mismatches),
            "attribute_conflicts": len(physical_state.get("attribute_conflicts", [])),
        },
        "opens": opens,
        "shorts": shorts,
        "unassigned_pin_ambiguities": unassigned_pin_ambiguities,
        "unmatched_test_points": unmatched_test_points,
        "missing_plated_drills": missing_plated_drills,
        "stacked_pads_without_plated_hole": stacked_pads_without_plated_hole,
        "fragile_sliver_connections": sliver_findings,
        "eroded_opens": eroded_opens,
        "fab_profile_audit": fab_profile_summary,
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
    zero_gap_nonet_refs: set[str] = set()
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
                named_in_v = [n for n in nets if n != "<no net>"]
                if named_in_v:
                    for n in named_in_v:
                        zero_gap_nonet_nets.add(_normalize_net_label(n))
                elif len(items) >= 2:
                    item_refs = []
                    for sub in items:
                        m_ref = _DRC_ITEM_REF_RE.search(str(sub.get("description", "")))
                        if m_ref:
                            item_refs.append(m_ref.group(1))
                    if len(item_refs) == len(items) and len(set(item_refs)) == 1:
                        zero_gap_nonet_refs.add(item_refs[0])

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

    # 3. Unassigned-pin ambiguities where IPC-D-356 cannot distinguish records on one group.
    for amb in fab_report.get("unassigned_pin_ambiguities", []):
        amb_pads = amb.get("pads", [])
        amb_refs = {str(p.get("ref", "")) for p in amb_pads if p.get("ref")}
        amb_reasons = set(amb.get("reasons", []))
        if len(amb_refs) == 1 and next(iter(amb_refs)) in zero_gap_nonet_refs and "missing_pin_number" in amb_reasons:
            disagreements.append({
                "kind": "unassigned_pin_ambiguity",
                "reason": "fab_ambiguous_kicad_zero_gap_clearance",
                "classification": "unnumbered_nc_pad_overlap_zero_gap_clearance",
                "group_id": amb.get("group_id"),
                "ref": next(iter(amb_refs)),
                "reasons": amb.get("reasons", []),
                "layers": amb.get("layers", []),
                "pads": amb_pads,
                "detail": (
                    "Multiple unnumbered <no net> pads on one footprint overlap at 0.0000 mm; "
                    "KiCad DRC reports clearance (actual 0.0000 mm) rather than shorting_items, "
                    "while IPC-D-356 omits pin numbers and cannot distinguish one pad from two."
                ),
            })
        else:
            uncompared.append({
                "kind": "unassigned_pin_ambiguity",
                "reason": "indistinguishable_unassigned_pins",
                "group_id": amb.get("group_id"),
                "reasons": amb.get("reasons", []),
                "layers": amb.get("layers", []),
                "pads": amb_pads,
                "message": amb.get("message", ""),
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
        "fab_unassigned_pin_ambiguities": len(fab_report.get("unassigned_pin_ambiguities", [])),
        "disagreements": disagreements,
        "unattributed_disagreements": len(unattributed),
        "uncompared": uncompared,
    }


def run_second_checker(
    gerber_dir: str,
    mode: str = "auto",
    klayout_bin: str | None = None,
    pcbrnd_bin: str | None = None,
    *,
    ipcd356_path: str | None = None,
) -> dict[str, Any]:
    """Compare the supplied plots with IPC-D-356 in a separate KLayout process."""
    candidates: list[tuple[str, str | None]] = []
    if mode in ("auto", "klayout"):
        candidates.append(("klayout", find_executable(klayout_bin, ["klayout"])))
    if mode in ("auto", "pcb-rnd"):
        candidates.append(("pcb-rnd", find_executable(pcbrnd_bin, ["pcb-rnd"])))

    checked = [name for name, _ in candidates]
    tool, binary = next(((name, path) for name, path in candidates if path), (None, None))
    result = {"available": bool(binary), "checked_binaries": checked, "tool": tool,
              "binary": binary, "version": None, "verdict": "not_run"}
    if not binary:
        reason = "Second checker disabled." if mode == "none" else f"No executable found for {', '.join(checked)}."
        return {**result, "reason": reason}
    if tool == "pcb-rnd":
        return {**result, "reason": "There is no pcb-rnd netlist script."}
    if not ipcd356_path:
        return {**result, "reason": "No IPC-D-356 netlist supplied."}

    import netlist_check

    # A private result file proves that the batch script ran. Never infer success from stdout
    # or the exit code. Keep the project and result outside the supplied package.
    result["verdict"] = "unverified"
    with tempfile.TemporaryDirectory(prefix="hr-klayout-") as tmp:
        script = os.path.join(tmp, "check.py")
        output = os.path.join(tmp, "result.json")
        with open(script, "w", encoding="utf-8") as f:
            f.write(
                "import json, sys, pya\n"
                f"sys.path.insert(0, {netlist_check.HERE!r})\n"
                "from netlist_check import check_ipc_package\n"
                f"row = check_ipc_package(pya, {os.path.abspath(gerber_dir)!r}, "
                f"{os.path.abspath(ipcd356_path)!r}, {tmp!r})\n"
                "row['version'] = pya.Application.instance().version()\n"
                f"with open({output!r}, 'w', encoding='utf-8') as f:\n"
                "    json.dump(row, f)\n"
            )
        try:
            proc = _run_cmd([binary, "-b", "-zz", "-r", script])
            result["returncode"] = proc.returncode
            if proc.returncode or not os.path.isfile(output):
                return {**result, "reason": "KLayout did not complete the netlist check.",
                        "details": (proc.stderr or proc.stdout).strip()}
            with open(output, encoding="utf-8") as f:
                row = json.load(f)
        except (OSError, subprocess.TimeoutExpired, ValueError) as exc:
            return {**result, "reason": str(exc)}
    if (not isinstance(row, dict) or "kicad" in row or type(row.get("test_points")) is not int
            or row["test_points"] <= 0 or type(row.get("extracted_nets")) is not int
            or any(not isinstance(row.get(k), list) for k in ("opens", "shorts", "no_copper"))):
        return {**result, "reason": "Invalid KLayout comparison result."}
    return {**result, "version": row.get("version"), "comparison": row,
            "verdict": "fail" if netlist_check.failed(row) or row["extracted_nets"] <= 0 else "pass"}


class _MissingAreaDependencyError(RuntimeError):
    """Raised when an optional dependency required for area calculation is not installed."""


def _gerbonara_layer_area_mm2(gerber_obj: Any) -> float | None:
    """Extract total rendered/object copper area in mm^2 from a gerbonara GerberFile."""
    if hasattr(gerber_obj, "copper_area_mm2"):
        return float(gerber_obj.copper_area_mm2())
    if hasattr(gerber_obj, "area_mm2"):
        val = gerber_obj.area_mm2
        return float(val() if callable(val) else val)
    if hasattr(gerber_obj, "objects"):
        if gerber_obj.objects and hasattr(gerber_obj.objects[0], "to_primitives"):
            # Gerbonara 1.6 supplies shapes, not a rendered area. Union overlapping
            # flashes and strokes. Apply each run of dark or clear shapes in plot order.
            try:
                from gerbonara import MM
                from klayout import db
            except ModuleNotFoundError as exc:
                missing = exc.name or "klayout"
                raise _MissingAreaDependencyError(
                    f"Python package '{missing}' is not installed."
                ) from exc

            copper = db.Region()
            primitives = (shape for obj in gerber_obj.objects for shape in obj.to_primitives(MM))
            for dark, shapes in groupby(primitives, key=lambda shape: shape.polarity_dark):
                region = db.Region()
                for shape in shapes:
                    polygon = shape.to_arc_poly().approximate_arcs(max_error=0.001)
                    region.insert(db.Polygon([db.Point(round(x * 1e6), round(y * 1e6))
                                              for x, y in polygon.outline]))
                copper = copper | region if dark else copper - region
            return copper.area() / 1e12
        if isinstance(gerber_obj.objects, (list, tuple)) and len(gerber_obj.objects) == 0 and hasattr(gerber_obj, "bounds"):
            return 0.0
        total = 0.0
        saw = False
        for obj in gerber_obj.objects:
            if hasattr(obj, "area"):
                a = obj.area() if callable(obj.area) else obj.area
                pol = getattr(obj, "polarity_dark", True)
                total += float(a) if pol else -float(a)
                saw = True
        if saw:
            return max(0.0, total)
    return None


def run_gerbonara_area_check(
    gerber_dir: str,
    physical_state: dict[str, Any],
    rel_tol: float = 0.02,
    abs_tol_mm2: float = 0.05,
) -> dict[str, Any]:
    """Check rendered copper area. Gerbonara 1.6 needs klayout.db for polygon operations."""
    if importlib.util.find_spec("gerbonara") is None:
        return {
            "available": False,
            "tool": "gerbonara",
            "version": None,
            "verdict": "unavailable",
            "reason": "Python package 'gerbonara' is not installed.",
            "compared_layers": 0,
            "layers": [],
        }

    try:
        gerbonara = importlib.import_module("gerbonara")
    except Exception as exc:
        return {
            "available": False,
            "tool": "gerbonara",
            "version": None,
            "verdict": "error",
            "reason": f"Failed to import gerbonara: {exc}",
            "compared_layers": 0,
            "layers": [],
        }

    version = str(getattr(gerbonara, "__version__", "") or "")
    islands_area_by_layer: dict[int, float] = defaultdict(float)
    island_layer_indices: set[int] = set()
    for isl in physical_state.get("islands") or []:
        li = int(isl["layer_index"])
        if li >= 0:
            island_layer_indices.add(li)
        islands_area_by_layer[li] += float(isl.get("area_um2", 0.0)) / 1e6

    job = physical_state.get("job") or {}
    job_copper_names = job.get("copper_layer_names") or []
    job_copper_count = max(0, int(job.get("copper_layer_count") or 0))
    expected_copper_indices: set[int] = set(range(max(job_copper_count, len(job_copper_names))))
    expected_copper_indices.update(island_layer_indices)

    layer_results: list[dict[str, Any]] = []
    seen_copper_indices: set[int] = set()
    compared_layers = 0
    error_layers: list[str] = []
    unavailable_layers: list[str] = []
    unavailable_reason: str | None = None
    unsupported_layers: list[str] = []
    mismatched_layers: list[str] = []

    for layer in physical_state.get("layers") or []:
        if layer.get("role") != "copper":
            continue
        raw_li = layer.get("copper_index")
        li = -1 if raw_li is None else int(raw_li)
        if li >= 0:
            seen_copper_indices.add(li)
        fallback_name = f"L{li + 1}" if li >= 0 else "copper"
        layer_name = str(layer.get("name") or layer.get("layer") or fallback_name)
        rel_path = str(layer.get("path", ""))
        full_path = os.path.join(os.path.abspath(gerber_dir), rel_path) if rel_path else ""
        hr_area = round(islands_area_by_layer.get(li, 0.0), 6)
        if not rel_path or not os.path.isfile(full_path):
            error_layers.append(layer_name)
            layer_results.append({
                "layer": layer_name,
                "path": rel_path,
                "hyperroute_area_mm2": hr_area,
                "gerbonara_area_mm2": None,
                "verdict": "error",
                "reason": f"Gerber file not found: {rel_path}" if rel_path else "Gerber file path is empty.",
            })
            continue
        try:
            gfile = gerbonara.GerberFile.open(full_path)
            gb_area = _gerbonara_layer_area_mm2(gfile)
        except _MissingAreaDependencyError as exc:
            unavailable_layers.append(layer_name)
            if unavailable_reason is None:
                unavailable_reason = str(exc)
            layer_results.append({
                "layer": layer_name,
                "path": rel_path,
                "hyperroute_area_mm2": hr_area,
                "gerbonara_area_mm2": None,
                "verdict": "unavailable",
                "reason": str(exc),
            })
            continue
        except Exception as exc:
            error_layers.append(layer_name)
            layer_results.append({
                "layer": layer_name,
                "path": rel_path,
                "hyperroute_area_mm2": hr_area,
                "gerbonara_area_mm2": None,
                "verdict": "error",
                "reason": str(exc),
            })
            continue

        if gb_area is None:
            unsupported_layers.append(layer_name)
            layer_results.append({
                "layer": layer_name,
                "path": rel_path,
                "hyperroute_area_mm2": hr_area,
                "gerbonara_area_mm2": None,
                "verdict": "unsupported",
                "reason": "gerbonara GerberFile did not expose an area method.",
            })
            continue

        if not math.isfinite(gb_area) or gb_area < 0.0:
            error_layers.append(layer_name)
            layer_results.append({
                "layer": layer_name,
                "path": rel_path,
                "hyperroute_area_mm2": hr_area,
                "gerbonara_area_mm2": None,
                "verdict": "error",
                "reason": f"Invalid gerbonara area value: {gb_area}",
            })
            continue

        compared_layers += 1
        delta = abs(hr_area - gb_area)
        rel_delta = delta / max(hr_area, gb_area, 1e-9)
        matched = delta <= abs_tol_mm2 or rel_delta <= rel_tol
        if not matched:
            mismatched_layers.append(layer_name)
        layer_results.append({
            "layer": layer_name,
            "path": rel_path,
            "hyperroute_area_mm2": hr_area,
            "gerbonara_area_mm2": round(gb_area, 6),
            "delta_mm2": round(delta, 6),
            "relative_delta": round(rel_delta, 6),
            "verdict": "pass" if matched else "mismatch",
        })

    missing_expected_names: list[str] = []
    for idx in sorted(expected_copper_indices - seen_copper_indices):
        if 0 <= idx < len(job_copper_names) and job_copper_names[idx]:
            missing_expected_names.append(str(job_copper_names[idx]))
        else:
            missing_expected_names.append(f"L{idx + 1}")

    available = True
    reason: str | None = None
    if error_layers:
        verdict = "error"
        reason = f"Failed to read copper plot(s): {', '.join(error_layers)}."
    elif unavailable_layers:
        verdict = "unavailable"
        if compared_layers == 0:
            available = False
        reason = unavailable_reason or f"Area tool dependency unavailable for: {', '.join(unavailable_layers)}."
    elif unsupported_layers:
        verdict = "unsupported"
        reason = (
            "gerbonara GerberFile did not expose a supported area reader for: "
            f"{', '.join(unsupported_layers)}."
        )
    elif mismatched_layers:
        verdict = "mismatch"
        reason = f"Copper area mismatch on layer(s): {', '.join(mismatched_layers)}."
        if missing_expected_names:
            reason += f" Expected copper layer(s) missing: {', '.join(missing_expected_names)}."
    elif compared_layers == 0:
        verdict = "unverified"
        if missing_expected_names:
            reason = (
                "No copper layers were compared; expected copper layer(s) missing: "
                f"{', '.join(missing_expected_names)}."
            )
        else:
            reason = "No copper layers were compared."
    elif missing_expected_names:
        verdict = "unverified"
        reason = f"Expected copper layer(s) missing from comparison: {', '.join(missing_expected_names)}."
    else:
        verdict = "pass"

    result: dict[str, Any] = {
        "available": available,
        "tool": "gerbonara",
        "version": version or None,
        "verdict": verdict,
        "compared_layers": compared_layers,
        "layers": layer_results,
    }
    if missing_expected_names:
        result["missing_copper_layers"] = missing_expected_names
    if reason is not None:
        result["reason"] = reason
    return result


def _fmt_self_test_ipc(
    rec_type: str,
    net: str,
    ref: str,
    pin: str,
    x_um: float,
    y_um: float,
    *,
    access: str = "A00",
    drill_um: float = 600.0,
    plating: str = "P",
    midpoint: bool = False,
) -> str:
    x_u = int(round(x_um))
    y_u = int(round(y_um))
    dash = "-" if pin else " "
    mid = "M" if midpoint else " "
    drill_col = f"D{int(round(drill_um)):04d}" if drill_um > 0 else "     "
    plat = plating if plating else " "
    return (
        f"{rec_type:<3}{net:<14}   {ref:<6}{dash}{pin:<4}{mid}"
        f"{drill_col}{plat}{access}X{x_u:+07d}Y{y_u:+07d}X0120Y0120R000 S0      "
    )


def _write_self_test_fixture(directory: str, mutation: str = "baseline") -> tuple[str, str]:
    """Generate a clean-room 4-layer Gerber/Excellon/IPC-D-356 fixture with an optional mutation.

    Mutations:
      - baseline: clean 4-layer board with zero opens, zero shorts, and zero spacing failures.
      - cut_track: clear gap breaks SIG_A on F.Cu while preserving %TO.N,SIG_A.
      - two_net_bridge: dark copper bridge shorts SIG_A to SIG_B on F.Cu.
      - pad_gap_shift_50um: shifts R2-1 (SIG_C) to a 50 um gap from R1-1 (SIG_B) on F.Cu.
      - deleted_plated_via_drill: deletes the plated via drill at (10, 5 mm) leaving stacked pads.
      - inner_plane_island_short: bridges the In2.Cu GND island to the SIG_A plated via barrel.
    """
    os.makedirs(directory, exist_ok=True)
    r2_1_x_mm = 10.85 if mutation == "pad_gap_shift_50um" else 11.50
    r2_1_x_gerb = int(round(r2_1_x_mm * 1_000_000))

    prof = (
        "%FSLAX46Y46*%\n"
        "%MOMM*%\n"
        "%TF.SameCoordinates,SELFTEST190*%\n"
        "%TF.FileFunction,Profile,NP*%\n"
        "%ADD10C,0.100000*%\n"
        "D10*\nG01*\n"
        "X0Y0D02*\nX20000000Y0D01*\nX20000000Y20000000D01*\nX0Y20000000D01*\nX0Y0D01*\n"
        "M02*\n"
    )

    f_lines = [
        "%FSLAX46Y46*%",
        "%MOMM*%",
        "%TF.SameCoordinates,SELFTEST190*%",
        "%TF.FileFunction,Copper,L1,Top*%",
        "%TA.AperFunction,ComponentPad*%",
        "%ADD10C,1.200000*%",
        "%TA.AperFunction,ViaPad*%",
        "%ADD11C,0.600000*%",
        "%TA.AperFunction,Conductor*%",
        "%ADD12C,0.250000*%",
        "%TA.AperFunction,SMDPad,CuDef*%",
        "%ADD13R,0.800000X0.800000*%",
        "%TD*%",
        "%ADD14C,0.800000*%",
        "%LPD*%",
        # SIG_A on F.Cu: U1-1 (4,5) -> Via (10,5), plus U2-1 pad (16,5)
        "%TO.N,SIG_A*%",
        "D10*",
        "X4000000Y5000000D03*",
        "X16000000Y5000000D03*",
        "D11*",
        "X10000000Y5000000D03*",
        "D12*",
        "G01*",
        "X4000000Y5000000D02*",
        "X10000000Y5000000D01*",
    ]
    if mutation == "cut_track":
        f_lines.extend([
            "%LPC*%",
            "D14*",
            "X7000000Y5000000D03*",
            "%LPD*%",
        ])
    f_lines.extend([
        # SIG_B on F.Cu: U1-2 (4,12) -> U2-2 (16,12) + R1-1 SMD (10,15)
        "%TO.N,SIG_B*%",
        "D10*",
        "X4000000Y12000000D03*",
        "X16000000Y12000000D03*",
        "D13*",
        "X10000000Y15000000D03*",
        "D12*",
        "G01*",
        "X4000000Y12000000D02*",
        "X16000000Y12000000D01*",
        "X10000000Y12000000D02*",
        "X10000000Y15000000D01*",
        # SIG_C on F.Cu: R2-1 SMD (r2_1_x_mm, 15) -> R2-2 SMD (16, 15)
        "%TO.N,SIG_C*%",
        "D13*",
        f"X{r2_1_x_gerb}Y15000000D03*",
        "X16000000Y15000000D03*",
        "D12*",
        "G01*",
        f"X{r2_1_x_gerb}Y15000000D02*",
        "X16000000Y15000000D01*",
        # GND PTH pads J1-1 (8,9) and J1-2 (12,9)
        "%TO.N,GND*%",
        "D10*",
        "X8000000Y9000000D03*",
        "X12000000Y9000000D03*",
    ])
    if mutation == "two_net_bridge":
        f_lines.extend([
            "%TO.N,SIG_A*%",
            "D12*",
            "G01*",
            "X4000000Y5000000D02*",
            "X4000000Y12000000D01*",
        ])
    f_lines.append("M02*")

    # In1.Cu: solid GND plane with 2.0 mm antipads around all signal holes.
    in1_lines = [
        "%FSLAX46Y46*%",
        "%MOMM*%",
        "%TF.SameCoordinates,SELFTEST190*%",
        "%TF.FileFunction,Copper,L2,Inr*%",
        "%ADD10C,2.000000*%",
        "%LPD*%",
        "%TO.N,GND*%",
        "G36*",
        "G01*",
        "X2000000Y2000000D02*",
        "X18000000Y2000000D01*",
        "X18000000Y18000000D01*",
        "X2000000Y18000000D01*",
        "X2000000Y2000000D01*",
        "G37*",
        "%LPC*%",
        "D10*",
        "X4000000Y5000000D03*",
        "X10000000Y5000000D03*",
        "X16000000Y5000000D03*",
        "X4000000Y12000000D03*",
        "X16000000Y12000000D03*",
        "%LPD*%",
        "M02*",
    ]

    # In2.Cu: GND island connecting J1-1 (8,9) and J1-2 (12,9), isolated from SIG_A via (10,5).
    in2_lines = [
        "%FSLAX46Y46*%",
        "%MOMM*%",
        "%TF.SameCoordinates,SELFTEST190*%",
        "%TF.FileFunction,Copper,L3,Inr*%",
        "%ADD12C,0.400000*%",
        "%LPD*%",
        "%TO.N,GND*%",
        "G36*",
        "G01*",
        "X7000000Y8000000D02*",
        "X13000000Y8000000D01*",
        "X13000000Y10000000D01*",
        "X7000000Y10000000D01*",
        "X7000000Y8000000D01*",
        "G37*",
    ]
    if mutation == "inner_plane_island_short":
        in2_lines.extend([
            "D12*",
            "G01*",
            "X10000000Y9000000D02*",
            "X10000000Y5000000D01*",
        ])
    in2_lines.append("M02*")

    # B.Cu: SIG_A via (10,5) -> U2-1 (16,5), plus PTH pads.
    b_lines = [
        "%FSLAX46Y46*%",
        "%MOMM*%",
        "%TF.SameCoordinates,SELFTEST190*%",
        "%TF.FileFunction,Copper,L4,Bot*%",
        "%TA.AperFunction,ComponentPad*%",
        "%ADD10C,1.200000*%",
        "%TA.AperFunction,ViaPad*%",
        "%ADD11C,0.600000*%",
        "%TA.AperFunction,Conductor*%",
        "%ADD12C,0.250000*%",
        "%LPD*%",
        "%TO.N,SIG_A*%",
        "D10*",
        "X4000000Y5000000D03*",
        "X16000000Y5000000D03*",
        "D11*",
        "X10000000Y5000000D03*",
        "D12*",
        "G01*",
        "X10000000Y5000000D02*",
        "X16000000Y5000000D01*",
        "%TO.N,SIG_B*%",
        "D10*",
        "X4000000Y12000000D03*",
        "X16000000Y12000000D03*",
        "%TO.N,GND*%",
        "D10*",
        "X8000000Y9000000D03*",
        "X12000000Y9000000D03*",
        "M02*",
    ]

    pth_lines = [
        "M48",
        ";#@! TF.SameCoordinates,SELFTEST190",
        ";#@! TF.FileFunction,Plated,1,4,PTH",
        "FMAT,2",
        "METRIC",
        "T1C0.600",
        "T2C0.300",
        "%",
        "G90",
        "G05",
        "T1",
        "X4.000Y5.000",
        "X16.000Y5.000",
        "X4.000Y12.000",
        "X16.000Y12.000",
        "X8.000Y9.000",
        "X12.000Y9.000",
    ]
    if mutation != "deleted_plated_via_drill":
        pth_lines.extend([
            "T2",
            "X10.000Y5.000",
        ])
    pth_lines.append("M30")

    for name, content in (
        ("prof.gm1", prof),
        ("f.gtl", "\n".join(f_lines) + "\n"),
        ("in1.g2", "\n".join(in1_lines) + "\n"),
        ("in2.g3", "\n".join(in2_lines) + "\n"),
        ("b.gbl", "\n".join(b_lines) + "\n"),
        ("board-PTH.drl", "\n".join(pth_lines) + "\n"),
    ):
        with open(os.path.join(directory, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(content)

    manifest = {
        "manifest_version": 1,
        "unit": "mm",
        "copper_layers": ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"],
        "files": [
            {"path": "f.gtl", "role": "copper", "layer": "F.Cu", "copper_index": 0},
            {"path": "in1.g2", "role": "copper", "layer": "In1.Cu", "copper_index": 1},
            {"path": "in2.g3", "role": "copper", "layer": "In2.Cu", "copper_index": 2},
            {"path": "b.gbl", "role": "copper", "layer": "B.Cu", "copper_index": 3},
            {"path": "prof.gm1", "role": "profile"},
            {"path": "board-PTH.drl", "role": "drill", "plating": "plated", "span": [0, 3]},
        ],
    }
    with open(os.path.join(directory, "manifest.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")

    ipc_lines = [
        "P  JOB   self_test_190",
        "P  UNITS CUST 1",
        _fmt_self_test_ipc("317", "SIG_A", "U1", "1", 4000.0, 5000.0, access="A00", drill_um=600.0),
        _fmt_self_test_ipc("317", "SIG_A", "VIA", "", 10000.0, 5000.0, access="A00", drill_um=300.0, midpoint=True),
        _fmt_self_test_ipc("317", "SIG_A", "U2", "1", 16000.0, 5000.0, access="A00", drill_um=600.0),
        _fmt_self_test_ipc("317", "SIG_B", "U1", "2", 4000.0, 12000.0, access="A00", drill_um=600.0),
        _fmt_self_test_ipc("317", "SIG_B", "U2", "2", 16000.0, 12000.0, access="A00", drill_um=600.0),
        _fmt_self_test_ipc("327", "SIG_B", "R1", "1", 10000.0, 15000.0, access="A01", drill_um=0.0, plating=" "),
        _fmt_self_test_ipc("327", "SIG_C", "R2", "1", r2_1_x_mm * 1000.0, 15000.0, access="A01", drill_um=0.0, plating=" "),
        _fmt_self_test_ipc("327", "SIG_C", "R2", "2", 16000.0, 15000.0, access="A01", drill_um=0.0, plating=" "),
        _fmt_self_test_ipc("317", "GND", "J1", "1", 8000.0, 9000.0, access="A00", drill_um=600.0),
        _fmt_self_test_ipc("317", "GND", "J1", "2", 12000.0, 9000.0, access="A00", drill_um=600.0),
        "999",
    ]
    ipc_path = os.path.join(directory, "oracle.d356")
    with open(ipc_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(ipc_lines) + "\n")
    return directory, ipc_path


def run_self_test(
    hyperroute_bin: str | None = None,
    fab_profile: str | None = None,
    fab_limits_file: str | None = None,
) -> dict[str, Any]:
    """Run the clean-room baseline plus five seeded Gerber/drill fault mutations (Plan Item 190)."""
    if fab_profile and fab_limits_file:
        raise ValueError("--fab-limits-file cannot be combined with --fab-profile")
    hr = find_hyperroute(hyperroute_bin)
    if not hr:
        raise FileNotFoundError("hyperroute executable not found (pass --hyperroute PATH)")

    with tempfile.TemporaryDirectory(prefix="hr_fab_selftest_") as tmpdir:
        base_dir, base_ipc = _write_self_test_fixture(os.path.join(tmpdir, "baseline"), "baseline")
        base_rep = check_fabrication_outputs(
            gerber_dir=base_dir,
            ipcd356_path=base_ipc,
            hyperroute_bin=hr,
            second_checker_mode="none",
            fab_profile=fab_profile,
            fab_limits_file=fab_limits_file,
        )
        base_hard = (base_rep.get("fab_profile_audit") or {}).get("hard_limit_findings", [])
        baseline_passed = bool(base_rep["geometry_ok"]) and len(base_hard) == 0

        mutation_specs = [
            ("cut_track", "open_circuit"),
            ("two_net_bridge", "short_circuit"),
            ("pad_gap_shift_50um", "copper_spacing_violation"),
            ("deleted_plated_via_drill", "stacked_pads_without_plated_hole"),
            ("inner_plane_island_short", "inner_plane_short"),
        ]
        results: list[dict[str, Any]] = []
        passed_count = 0

        for mut_name, expected_code in mutation_specs:
            mdir, mipc = _write_self_test_fixture(os.path.join(tmpdir, mut_name), mut_name)
            rep = check_fabrication_outputs(
                gerber_dir=mdir,
                ipcd356_path=mipc,
                hyperroute_bin=hr,
                second_checker_mode="none",
                fab_profile=fab_profile,
                fab_limits_file=fab_limits_file,
            )
            hard = (rep.get("fab_profile_audit") or {}).get("hard_limit_findings", [])
            detected_codes: list[str] = []
            location: dict[str, Any] | None = None

            if mut_name == "cut_track":
                if any(o["net"] == "SIG_A" and "disconnected_groups" in o["reasons"] for o in rep["opens"]):
                    detected_codes.append("open_circuit")
                    location = {"net": "SIG_A", "layer": "F.Cu"}
            elif mut_name == "two_net_bridge":
                for s in rep["shorts"]:
                    if "SIG_A" in s["nets"] and "SIG_B" in s["nets"]:
                        detected_codes.append("short_circuit")
                        location = {"nets": s["nets"], "layer_indices": s["layer_indices"]}
                        break
            elif mut_name == "pad_gap_shift_50um":
                for f in hard:
                    if f.get("code") == "copper_spacing_violation" and f.get("layer") == "F.Cu":
                        if 45.0 <= float(f.get("measured_um", -1.0)) <= 55.0:
                            detected_codes.append("copper_spacing_violation")
                            location = {
                                "layer": f["layer"],
                                "x_um": f["x_um"],
                                "y_um": f["y_um"],
                                "measured_um": f["measured_um"],
                                "limit_um": f["limit_um"],
                            }
                            break
            elif mut_name == "deleted_plated_via_drill":
                for sp in rep.get("stacked_pads_without_plated_hole", []):
                    if sp.get("code") == "stacked_pads_without_plated_hole" and abs(sp["x_um"] - 10000.0) <= 5.0:
                        detected_codes.append("stacked_pads_without_plated_hole")
                        location = {
                            "x_um": sp["x_um"],
                            "y_um": sp["y_um"],
                            "layers": sp["layers"],
                        }
                        break
            elif mut_name == "inner_plane_island_short":
                for s in rep["shorts"]:
                    if "GND" in s["nets"] and "SIG_A" in s["nets"] and 2 in s["layer_indices"]:
                        detected_codes.append("inner_plane_short")
                        location = {"nets": s["nets"], "layer_indices": s["layer_indices"]}
                        break

            caught = expected_code in detected_codes
            if caught:
                passed_count += 1
            results.append({
                "mutation": mut_name,
                "expected_code": expected_code,
                "detected_codes": detected_codes,
                "caught": caught,
                "location": location,
                "geometry_ok": rep["geometry_ok"],
            })

        all_passed = baseline_passed and passed_count == len(mutation_specs)
        return {
            "schema_version": SCHEMA_VERSION,
            "mode": "self_test",
            "passed": all_passed,
            "baseline_passed": baseline_passed,
            "mutations_passed": passed_count,
            "mutations_total": len(mutation_specs),
            "mutations": results,
            "gerbonara_check": base_rep.get("gerbonara_check"),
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
    fab_profile: str | None = None,
    fab_limits_file: str | None = None,
    outline_reference: list[list[float]] | None = None,
) -> dict[str, Any]:
    """Check connectivity, fabrication limits and the exported profile."""
    if bool(board_path) == bool(gerber_dir):
        raise ValueError("Specify exactly one of --pcb or --gerber-dir")
    if gerber_dir and not ipcd356_path:
        raise ValueError("--gerber-dir requires --ipcd356")
    if fab_profile and fab_limits_file:
        raise ValueError("--fab-limits-file cannot be combined with --fab-profile")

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
        physical_state = reconstruct_physical_islands(
            actual_gerber_dir, hr, tmpdir, fab_profile=fab_profile, fab_limits_file=fab_limits_file
        )

        # Phase 2: Only now export/load Item 107's IPC-D-356 pad oracle.
        if board_path:
            actual_ipc = os.path.join(tmpdir, "oracle.d356")
            export_board_ipcd356(board_path, actual_ipc, kcli or "kicad-cli")
        else:
            actual_ipc = os.path.abspath(ipcd356_path or "")

        with open(actual_ipc, "r", encoding="utf-8") as f:
            ipc_data = parse_ipcd356_netlist(f.read())

        # Phase 3: Compare physical pad groups against IPC-D-356 nets.
        report = compare_physical_against_ipcd356(
            physical_state, ipc_data, tol_um=tol_um, fab_profile=fab_profile, fab_limits_file=fab_limits_file
        )
        report["inputs"] = {
            "mode": "pcb" if board_path else "gerber_dir",
            "board": os.path.basename(board_path) if board_path else None,
            "gerber_job": physical_state.get("job", {}).get("source_name"),
            "ipc_cust_mode": ipc_data["cust_mode"],
            "hit_tol_um": tol_um,
            "fab_profile": fab_profile or ("user-supplied" if fab_limits_file else "2026-standard-multilayer"),
            "fab_limits_file": os.path.basename(fab_limits_file) if fab_limits_file else None,
        }
        profiles = [layer for layer in physical_state.get("layers", []) if layer.get("role") == "profile"]
        report["outline_bbox_um"] = profiles[0].get("bbox_um") if len(profiles) == 1 else None
        if board_path:
            outline_reference = rm.read_board(board_path)["outline_draws_um"]
        report["outline_reference_available"] = outline_reference is not None
        report["outline_findings"] = fab_outline.check(physical_state["layers"], outline_reference)
        if report["outline_findings"]:
            report["geometry_ok"] = False
            report["geometry_verdict"] = "fail"
        report["second_checker"] = run_second_checker(
            actual_gerber_dir,
            mode=second_checker_mode,
            ipcd356_path=actual_ipc,
            klayout_bin=klayout_bin,
            pcbrnd_bin=pcbrnd_bin,
        )
        report["gerbonara_check"] = run_gerbonara_area_check(actual_gerber_dir, physical_state)
        return report


def _export_package_files(
    board_path: str, stage: str, work_dir: str, kicad_cli: str, formats: tuple[str, ...], variant: str | None,
) -> None:
    """Export each selected format of a release package into `stage`."""
    stem = os.path.splitext(os.path.basename(board_path))[0]
    plot_board_fab_outputs(board_path, stage, kicad_cli, variant)
    export_board_ipcd356(board_path, os.path.join(stage, f"{stem}.d356"), kicad_cli)
    if "position" in formats:
        out_file = os.path.join(stage, f"{stem}-positions.csv")
        cmd = [kicad_cli, "pcb", "export", "pos", "--format", "csv", "--units", "mm", "--use-drill-file-origin",
               "--exclude-dnp", *(["--variant", variant] if variant else []), "--output", out_file, board_path]
        proc = _run_cmd(cmd)
        if proc.returncode != 0 or not os.path.isfile(out_file):
            raise RuntimeError(f"kicad-cli position export failed for {board_path}: {proc.stderr or proc.stdout}")
    if "via-protection" in formats:
        # Only the Gerber drill export writes these files. Its drill files repeat the Excellon files.
        out_dir = os.path.join(work_dir, "via_protection")
        os.makedirs(out_dir)
        cmd = [kicad_cli, "pcb", "export", "drill", "--format", "gerber", "--drill-origin", "plot",
               "--output", out_dir, board_path]
        proc = _run_cmd(cmd)
        if proc.returncode != 0:
            raise RuntimeError(
                f"kicad-cli via protection export failed for {board_path}: {proc.stderr or proc.stdout}"
            )
        for name in sorted(os.listdir(out_dir)):
            if rm.describe_file(os.path.join(out_dir, name))[0] == "via-protection":
                shutil.copyfile(os.path.join(out_dir, name), os.path.join(stage, name))


def write_release_package(
    board_path: str,
    package_dir: str,
    *,
    formats: tuple[str, ...] = rm.DEFAULT_FORMATS,
    variant: str | None = None,
    accepted: frozenset[str] = frozenset(),
    kicad_cli: str | None = None,
    **check_args: Any,
) -> dict[str, Any]:
    """Export, check and write a release package. A package that fails a check is not written."""
    if os.path.lexists(package_dir) and (not os.path.isdir(package_dir) or os.listdir(package_dir)):
        raise ValueError(f"--write-package needs a new or empty folder: {package_dir}")
    board = rm.read_board(board_path, variant)
    kcli = find_executable(kicad_cli, ["kicad-cli"])
    if not kcli:
        raise FileNotFoundError("kicad-cli executable not found (pass --kicad-cli PATH)")

    report: dict[str, Any] = {
        "schema_version": SCHEMA_VERSION, "mode": "write_package", "refusal_code": None,
        "findings": [], "connectivity": None,
    }
    with tempfile.TemporaryDirectory(prefix="hr_release_") as tmpdir:
        stage = os.path.join(tmpdir, "package")
        os.makedirs(stage)
        _export_package_files(board_path, stage, tmpdir, kcli, formats, variant)
        pkg = rm.read_package(stage, os.listdir(stage))
        if pkg["findings"]:
            first = pkg["findings"][0]
            raise RuntimeError(f"cannot read the exported file {first['file']}: {first['message']}")
        intent = rm.compare_intent(board, pkg)
        report["intent"] = intent
        if any(entry["code"] not in accepted for entry in intent["lost"]):
            return {**report, "verdict": "refused", "refusal_code": "release.lost_intent"}

        report["connectivity"] = connectivity = check_fabrication_outputs(
            gerber_dir=stage, ipcd356_path=pkg["netlist"],
            outline_reference=board["outline_draws_um"], **check_args)
        if connectivity["outline_findings"]:
            return {**report, "findings": connectivity["outline_findings"], "verdict": "fail"}
        outline = connectivity["outline_bbox_um"]
        if outline is None:
            raise RuntimeError("the export has no single outline file")
        manifest = rm.build_manifest(stage, board, pkg, intent, accepted, formats, outline)
        with open(os.path.join(stage, rm.MANIFEST_NAME), "w", encoding="utf-8", newline="\n") as f:
            f.write(rm.manifest_text(manifest))
        checked = rm.check_package(stage, parse_ipcd356_netlist)
        report["findings"] = checked["findings"] + rm.check_outline(manifest, pkg, outline)
        if report["findings"] or not connectivity["geometry_ok"]:
            return {**report, "verdict": "fail"}

        os.makedirs(package_dir, exist_ok=True)
        # The manifest is last: an interrupted copy has no manifest and fails the check.
        for name in sorted(pkg["files"]) + [rm.MANIFEST_NAME]:
            shutil.copyfile(os.path.join(stage, name), os.path.join(package_dir, name))
    return {**report, "verdict": "pass"}


def check_release_package(package_dir: str, **check_args: Any) -> dict[str, Any]:
    """Check a release package. The connectivity check runs only on files that match the manifest."""
    if not os.path.isdir(package_dir):
        raise FileNotFoundError(f"package folder not found: {package_dir}")
    checked = rm.check_package(package_dir, parse_ipcd356_netlist)
    report: dict[str, Any] = {
        "schema_version": SCHEMA_VERSION, "mode": "check_package", "refusal_code": None,
        "findings": checked["findings"], "connectivity": None,
        "intent": (checked["manifest"] or {}).get("intent"),
    }
    if not report["findings"]:
        report["connectivity"] = connectivity = check_fabrication_outputs(
            gerber_dir=package_dir, ipcd356_path=checked["package"]["netlist"],
            outline_reference=checked["manifest"]["board"].get("outline_draws_um"), **check_args)
        report["findings"] = rm.check_outline(
            checked["manifest"], checked["package"], connectivity["outline_bbox_um"])
        report["findings"].extend(connectivity["outline_findings"])
    passed = not report["findings"] and report["connectivity"]["geometry_ok"]
    return {**report, "verdict": "pass" if passed else "fail"}


def _print_finding(item: dict[str, Any]) -> None:
    name = f" {item['file']}:" if item["file"] else ""
    position = f" at {item['position_um']} um" if item.get("position_um") else ""
    help_url = (" https://github.com/lfarrand/hyperroute/blob/main/docs/troubleshooting/more-drc-errors.md"
                if item["code"].startswith("release.outline_") else "")
    print(f"fab_output_check: {item['code']}:{name}{position} {item['message']}{help_url}", file=sys.stderr)


def _print_release_result(report: dict[str, Any]) -> None:
    """Write the reasons of a release package failure to stderr."""
    if report["verdict"] == "refused":
        print("fab_output_check: release.lost_intent: the selected formats do not carry:", file=sys.stderr)
        for entry in report["intent"]["lost"]:
            first = entry["objects"][0]
            text = f"{first['object']} {first['detail']}".strip()
            print(f"  {entry['code']} ({entry['count']}), first: {text}. {entry['reason']}", file=sys.stderr)
        codes = ",".join(entry["code"] for entry in report["intent"]["lost"])
        print(f"  Add a format with --formats, or accept the list with --accept-lost {codes}", file=sys.stderr)
    for item in report["findings"]:
        _print_finding(item)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("--pcb", help="KiCad .kicad_pcb file to plot and check with kicad-cli")
    ap.add_argument("--check-gerber-freshness", metavar="DIR",
                    help="Compare the Gerber and drill files in DIR with the saved board in --pcb")
    ap.add_argument("--gerber-dir", help="Pre-plotted Gerber and Excellon drill folder")
    ap.add_argument("--package", metavar="DIR", help="Check a release package against its release-manifest.json")
    ap.add_argument("--write-package", metavar="DIR", help="With --pcb: write a checked release package to a new folder")
    ap.add_argument(
        "--formats",
        help="With --write-package: comma-separated formats (default: %s; optional: via-protection)"
        % ",".join(rm.DEFAULT_FORMATS),
    )
    ap.add_argument("--variant", help="With --write-package: the assembly variant of the board to export")
    ap.add_argument(
        "--accept-lost",
        metavar="CODES",
        help="With --write-package: comma-separated codes of the lost features that you accept",
    )
    ap.add_argument("--ipcd356", help="IPC-D-356 netlist file (required with --gerber-dir)")
    ap.add_argument("--hyperroute", help="Path to the hyperroute CLI executable")
    ap.add_argument("--kicad-cli", help="Path to the kicad-cli executable (default: on PATH)")
    ap.add_argument("--plot-dir", help="Optional folder to keep plotted Gerber and drill files")
    ap.add_argument(
        "--fab-profile",
        help="Dated fabrication capability profile (e.g. 2026-standard-multilayer or 2026-standard-2layer); conflicts with --fab-limits-file",
    )
    ap.add_argument(
        "--fab-limits-file",
        help="User-supplied fabrication limits JSON file with explicit units (mm or um); conflicts with --fab-profile",
    )
    ap.add_argument(
        "--self-test",
        action="store_true",
        help="Run the clean-room five-mutation Gerber/drill self-test suite (Plan Item 190)",
    )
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
        help="Compare the plots with IPC-D-356 in KLayout (default: auto). pcb-rnd reports not_run.",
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
    if args.fab_profile and args.fab_limits_file:
        print("fab_output_check: --fab-limits-file cannot be combined with --fab-profile", file=sys.stderr)
        return 64

    try:
        if args.check_gerber_freshness is not None:
            import gerber_freshness
            return gerber_freshness.command(args)
        if args.self_test:
            report = run_self_test(
                hyperroute_bin=args.hyperroute,
                fab_profile=args.fab_profile,
                fab_limits_file=args.fab_limits_file,
            )
            text = json.dumps(report, indent=2, sort_keys=True) + "\n"
            if args.json_out:
                with open(args.json_out, "w", encoding="utf-8", newline="\n") as f:
                    f.write(text)
            else:
                sys.stdout.write(text)
            return 0 if report["passed"] else 2

        check_args = {
            "hyperroute_bin": args.hyperroute,
            "tol_um": args.tol_um,
            "second_checker_mode": args.second_checker,
            "klayout_bin": args.klayout,
            "pcbrnd_bin": args.pcb_rnd,
            "fab_profile": args.fab_profile,
            "fab_limits_file": args.fab_limits_file,
        }
        if not args.write_package and (args.formats is not None or args.variant is not None
                                       or args.accept_lost is not None):
            raise ValueError("--formats, --variant and --accept-lost need --write-package")
        # A Gerber folder that has a manifest is a package, so it gets the package check.
        package_dir = args.package
        if args.gerber_dir and os.path.lexists(os.path.join(args.gerber_dir, rm.MANIFEST_NAME)):
            package_dir = package_dir or args.gerber_dir
        release = None
        if args.write_package:
            if not args.pcb or args.package or args.gerber_dir or args.ipcd356 or args.plot_dir:
                raise ValueError("--write-package needs --pcb and no other input or --plot-dir")
            release = write_release_package(
                args.pcb,
                args.write_package,
                formats=rm.parse_formats(args.formats) if args.formats is not None else rm.DEFAULT_FORMATS,
                variant=args.variant,
                accepted=rm.parse_accepted(args.accept_lost or ""),
                kicad_cli=args.kicad_cli,
                **check_args,
            )
        elif package_dir:
            if args.pcb or (args.package and (args.gerber_dir or args.ipcd356)):
                raise ValueError("--package reads its own netlist; do not give another input")
            release = check_release_package(package_dir, **check_args)
        if release is not None:
            _print_release_result(release)
            report = release["connectivity"]
        else:
            report = check_fabrication_outputs(
                board_path=args.pcb,
                gerber_dir=args.gerber_dir,
                ipcd356_path=args.ipcd356,
                kicad_cli=args.kicad_cli,
                plot_dir=args.plot_dir,
                **check_args,
            )
            for finding in report["outline_findings"]:
                _print_finding(finding)
    except ValueError as exc:
        print(f"fab_output_check: {exc}", file=sys.stderr)
        return 64
    except (FileNotFoundError, RuntimeError, OSError) as exc:
        print(f"fab_output_check: {exc}", file=sys.stderr)
        return 1

    if args.drc_json and report is not None:
        try:
            with open(args.drc_json, "r", encoding="utf-8") as f:
                drc_data = json.load(f)
            report["drc_comparison"] = compare_with_kicad_drc(report, drc_data)
        except (OSError, ValueError) as exc:
            print(f"fab_output_check: failed to read --drc-json: {exc}", file=sys.stderr)
            return 1

    text = json.dumps(report if release is None else release, indent=2, sort_keys=True) + "\n"
    if args.json_out:
        with open(args.json_out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    else:
        sys.stdout.write(text)

    if release is not None and release["verdict"] == "refused":
        return 4
    if release is not None and release["findings"]:
        return 5
    if not report["geometry_ok"]:
        return 2
    if args.strict_labels and not report["attributes_ok"]:
        return 3
    return 0


if __name__ == "__main__":
    sys.exit(main())
