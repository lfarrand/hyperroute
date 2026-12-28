#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Zero-SWIG native `.kicad_pcb` lossless round-trip & native-vs-DSN parity verifier.

Orchestrates KiCad 6-10 `.kicad_pcb` lossless round-trip checks, KiCad 10.0.8 DRC parity,
and Specctra `.dsn` equivalence diagnostics purely in standard-library Python + `kicad-cli`
(never imports `pcbnew` in-process). The single production native `.kicad_pcb` parser/writer
lives in `src/kicad_pcb.cpp`; passing `--kr-tests PATH` cross-validates every board's
extracted copper layers, pads, world pad transforms, nets, counts, and lossless write-back
directly against the compiled C++ `kr::read_kicad_pcb()` / `write_with_edits()`.

Checks performed:
  1. Parses `.kicad_pcb`, companion `.kicad_pro` and `.kicad_dru` across KiCad schema
     generations (`20211014`, `20241030`, `20241229`, `20250907`, `20260206`), handling
     `(locked yes)` vs bare `locked`, `(group ...)`, `(die_length ...)`, `(keepout ...)`,
     `(zone ...)` fill blocks, custom-pad `(primitives ...)`, `F.SilkS`/`B.SilkS`, and
     `User.*` layers.
  2. Verifies lossless zero-edit write-back is strictly byte-identical to the input and
     preserves `F.SilkS`/`B.SilkS` silkscreen hashes verbatim (including `ulx3s`'s
     licence-protected top-silkscreen logotypes).
  3. Verifies synthetic harmless segment add -> re-parse -> remove restores exact bytes
     and (with `--drc`) re-opens in `kicad-cli pcb drc --all-track-errors --format json`
     (removing stale reports & stale companion rules and requiring exit status 0) with
     identical DRC violation counts and identical unconnected counts vs the original board.
  4. Compares native `.kicad_pcb` copper layers, net/pin membership (only stripping DSN
     `@N` suffixes when the native footprint genuinely has duplicate pad numbers), placed
     pad world positions AND padstack size/shape/copper layers, all `.kicad_pro` net-class
     effective rules (failing when DSN omits expected rules or weakens any class), and
     per-net, per-layer wiring coverage + track widths + via size/span geometry (with
     exact arc cardinal extrema and arc tolerance scoped only to arc-bearing nets).

Emits a deterministic, path-free JSON report (`schema_version: 1`) and optional Markdown table.

Usage:
  python3 tools/native_roundtrip_check.py --pcb BOARD.kicad_pcb [--dsn BOARD.dsn] [--drc] [--json out.json]
  python3 tools/native_roundtrip_check.py --all-29 [--drc] [--dsn-dir DIR | --export-dsn] [--kr-tests PATH [--ipcd356]] [--json out.json]
"""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass, field
import fnmatch
import hashlib
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
from typing import Any, Optional

SCHEMA_VERSION = 1
CREATE_NO_WINDOW = 0x08000000
SYNTHETIC_SEG_UUID = "00000000-0000-4000-8000-000000006565"
EXPECTED_DEMO_COUNT = 8
EXPECTED_KRT_COUNT = 21
PAD_POS_TOL_UM = 25.0
PAD_SIZE_TOL_UM = 60.0
WIRE_POS_TOL_UM = 50.0
WIRE_ARC_TOL_UM = 500.0
WIRE_WIDTH_TOL_UM = 15.0
VIA_SIZE_TOL_UM = 25.0
RULE_TOL_UM = 10.0

DEMOS = (
    "ecc83/ecc83-pp",
    "interf_u/interf_u",
    "pic_programmer/pic_programmer",
    "stickhub/StickHub",
    "multichannel/multichannel_mixer-unrouted",
    "complex_hierarchy/complex_hierarchy",
    "kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213",
    "video/video",
)

DEMO_ROOT_CANDIDATES = (
    "/usr/share/kicad/demos",
    "/usr/local/share/kicad/demos",
    "C:/Program Files/KiCad/10.0/share/kicad/demos",
    "/Applications/KiCad/KiCad.app/Contents/SharedSupport/demos",
)

KICAD_CLI_CANDIDATES = (
    "C:/Program Files/KiCad/10.0/bin/kicad-cli.exe",
    "C:/Program Files/KiCad/bin/kicad-cli.exe",
    "/usr/bin/kicad-cli",
    "/usr/local/bin/kicad-cli",
    "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli",
)

KICAD_PYTHON_CANDIDATES = (
    "C:/Program Files/KiCad/10.0/bin/python.exe",
    "C:/Program Files/KiCad/bin/python.exe",
    "/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3",
    "/usr/bin/python3",
)

_AT_PIN_RE = re.compile(r"^(.+)@(\d+)$")
_DUP_REF_RE = re.compile(r"^(.+)_(\d+)$")
_FP_GRAPHIC_HEADS = frozenset({"fp_line", "fp_rect", "fp_circle", "fp_arc", "fp_poly"})
_PRIM_GRAPHIC_HEADS = frozenset({"gr_line", "gr_rect", "gr_circle", "gr_arc", "gr_poly"})
_TOP_SILK_LAYERS = frozenset({"F.SilkS", "F.Silkscreen"})
_BOT_SILK_LAYERS = frozenset({"B.SilkS", "B.Silkscreen"})


# ---------------------------------------------------------------------------
# Subprocess helpers (windowless on Windows, zero SWIG imports)
# ---------------------------------------------------------------------------

def _run_cmd(
    cmd: list[str],
    timeout: Optional[float] = 180.0,
    env: Optional[dict[str, str]] = None,
) -> subprocess.CompletedProcess:
    kwargs: dict[str, Any] = {
        "capture_output": True,
        "text": True,
        "encoding": "utf-8",
        "errors": "replace",
        "check": False,
        "timeout": timeout,
    }
    if env is not None:
        kwargs["env"] = env
    if os.name == "nt":
        kwargs["creationflags"] = CREATE_NO_WINDOW
    return subprocess.run(cmd, **kwargs)


def find_kicad_cli(explicit: Optional[str] = None) -> Optional[str]:
    if explicit:
        return explicit if os.path.isfile(explicit) else None
    found = shutil.which("kicad-cli")
    if found:
        return found
    for cand in KICAD_CLI_CANDIDATES:
        if os.path.isfile(cand):
            return cand
    return None


LEGACY_ADAPTER = os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(__file__))),
                              "kicad_plugin", "hyperroute_ipc", "hr_legacy.py")


def _python_can_export_dsn(python_exe: str) -> bool:
    """Probe an external Python executable via subprocess (never imports pcbnew in-process)."""
    try:
        proc = _run_cmd([python_exe, LEGACY_ADAPTER], timeout=15.0)
        return proc.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def find_kicad_python(explicit: Optional[str] = None) -> Optional[str]:
    """Discover an external Python interpreter with KiCad bindings across Windows, Linux, and macOS."""
    if explicit:
        return explicit if (os.path.isfile(explicit) and _python_can_export_dsn(explicit)) else None
    seen: set[str] = set()
    cands: list[str] = list(KICAD_PYTHON_CANDIDATES)
    if sys.executable:
        cands.append(sys.executable)
    for name in ("python3", "python"):
        found = shutil.which(name)
        if found:
            cands.append(found)
    for cand in cands:
        if not cand or not os.path.isfile(cand):
            continue
        norm = os.path.normcase(os.path.abspath(cand))
        if norm in seen:
            continue
        seen.add(norm)
        if _python_can_export_dsn(cand):
            return cand
    return None


def discover_demo_boards(demos_dir: Optional[str] = None) -> list[str]:
    roots = [demos_dir] if demos_dir else list(DEMO_ROOT_CANDIDATES)
    for root in roots:
        if root and os.path.isdir(root):
            paths = [os.path.join(root, rel + ".kicad_pcb") for rel in DEMOS]
            return [p for p in paths if os.path.isfile(p)]
    return []


def discover_krt_boards(krt_dir: Optional[str] = None) -> list[str]:
    if krt_dir is None:
        repo_root = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
        krt_dir = os.path.join(repo_root, "bench", "corpus", "krt")
    if not os.path.isdir(krt_dir):
        return []
    return [
        os.path.join(krt_dir, name)
        for name in sorted(os.listdir(krt_dir))
        if name.endswith(".kicad_pcb") and not name.startswith("_autosave-")
    ]


# ---------------------------------------------------------------------------
# Lossless KiCad S-expression AST with exact offsets
# ---------------------------------------------------------------------------

@dataclass
class SExprNode:
    is_list: bool = False
    quoted: bool = False
    byte_start: int = 0
    byte_end: int = 0
    atom: str = ""
    items: list["SExprNode"] = field(default_factory=list)

    def head(self) -> str:
        if not self.is_list or not self.items or self.items[0].is_list:
            return ""
        return self.items[0].atom

    def find(self, key: str) -> Optional["SExprNode"]:
        for child in self.items:
            if child.is_list and child.head() == key:
                return child
        return None

    def find_all(self, key: str) -> list["SExprNode"]:
        return [child for child in self.items if child.is_list and child.head() == key]

    def atom_at(self, idx: int, default: str = "") -> str:
        if idx < len(self.items) and not self.items[idx].is_list:
            return self.items[idx].atom
        return default

    def number_at(self, idx: int) -> Optional[float]:
        if idx < len(self.items) and not self.items[idx].is_list:
            try:
                return float(self.items[idx].atom)
            except ValueError:
                return None
        return None


def parse_kicad_sexpr(text: str) -> SExprNode:
    """Parse one top-level KiCad S-expression list preserving exact character spans."""
    n = len(text)
    pos = 0
    ws = " \t\r\n\f\v"

    def skip_ws_comments() -> None:
        nonlocal pos
        while pos < n:
            c = text[pos]
            if c in ws:
                pos += 1
            elif c == "#":
                nl = text.find("\n", pos)
                pos = n if nl == -1 else nl + 1
            else:
                break

    skip_ws_comments()
    if pos >= n:
        raise ValueError("empty KiCad S-expression input")
    if text[pos] != "(":
        raise ValueError("expected '(' at start of KiCad S-expression")

    stack: list[SExprNode] = []
    root: Optional[SExprNode] = None
    escapes = {'"': '"', "\\": "\\", "n": "\n", "r": "\r", "t": "\t"}

    while True:
        skip_ws_comments()
        if pos >= n:
            if stack:
                raise ValueError("unterminated list in KiCad S-expression")
            break
        c = text[pos]
        if c == "(":
            node = SExprNode(is_list=True, byte_start=pos)
            pos += 1
            if stack:
                stack[-1].items.append(node)
            else:
                if root is not None:
                    raise ValueError("unexpected trailing data after KiCad S-expression")
                root = node
            stack.append(node)
        elif c == ")":
            if not stack:
                raise ValueError("unexpected ')' in KiCad S-expression")
            pos += 1
            stack[-1].byte_end = pos
            stack.pop()
        elif c == '"':
            if not stack:
                raise ValueError("unexpected atom outside top-level list")
            start = pos
            pos += 1
            chunks: list[str] = []
            seg_start = pos
            while pos < n and text[pos] != '"':
                if text[pos] == "\\":
                    if pos > seg_start:
                        chunks.append(text[seg_start:pos])
                    pos += 1
                    if pos >= n:
                        raise ValueError("unterminated escape sequence in quoted string")
                    chunks.append(escapes.get(text[pos], text[pos]))
                    pos += 1
                    seg_start = pos
                else:
                    pos += 1
            if pos >= n:
                raise ValueError("unterminated quoted string in KiCad S-expression")
            if pos > seg_start:
                chunks.append(text[seg_start:pos])
            pos += 1
            stack[-1].items.append(
                SExprNode(is_list=False, quoted=True, byte_start=start, byte_end=pos, atom="".join(chunks))
            )
        else:
            if not stack:
                raise ValueError("unexpected trailing data after KiCad S-expression")
            start = pos
            while pos < n and text[pos] not in ws and text[pos] not in "()":
                pos += 1
            stack[-1].items.append(
                SExprNode(is_list=False, quoted=False, byte_start=start, byte_end=pos, atom=text[start:pos])
            )

    if root is None:
        raise ValueError("empty KiCad S-expression input")
    return root


def parse_kicad_sexpr_list(text: str) -> list[SExprNode]:
    """Parse zero or more top-level KiCad S-expressions (e.g. `.kicad_dru`)."""
    wrapped = "(root\n" + text + "\n)"
    return parse_kicad_sexpr(wrapped).items[1:]


def quote_kicad_string(s: str) -> str:
    out = s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\r", "\\r").replace("\t", "\\t")
    return f'"{out}"'


def detect_formatting(raw: str, root: SExprNode) -> tuple[str, str]:
    newline = "\r\n" if "\r\n" in raw else "\n"
    indent = "\t"
    for item in root.items[1:]:
        pos = item.byte_start
        line_start = raw.rfind("\n", 0, pos)
        line_start = 0 if line_start == -1 else line_start + 1
        prefix = raw[line_start:pos]
        if prefix and all(ch in " \t" for ch in prefix):
            indent = prefix
            break
    return newline, indent


def format_synthetic_segment(
    *,
    layer: str,
    net_name: str,
    net_id: int,
    uses_named_nets: bool,
    indent: str,
    newline: str,
    uuid: str = SYNTHETIC_SEG_UUID,
) -> str:
    ind2 = indent + indent
    net_line = (
        f"{ind2}(net {quote_kicad_string(net_name)})"
        if uses_named_nets
        else f"{ind2}(net {net_id})"
    )
    return newline.join([
        f"{indent}(segment",
        f"{ind2}(start -1000 -1000)",
        f"{ind2}(end -999 -1000)",
        f"{ind2}(width 0.2)",
        f"{ind2}(layer {quote_kicad_string(layer)})",
        net_line,
        f"{ind2}(uuid {quote_kicad_string(uuid)})",
        f"{indent})",
    ])


def apply_kicad_edits(
    raw: str,
    root: SExprNode,
    *,
    remove_top_level_indices: tuple[int, ...] = (),
    append_blocks: tuple[str, ...] = (),
) -> str:
    """Lossless byte-span editor mirroring `KiCadPcb::write_with_edits` in `src/kicad_pcb.cpp`."""
    if not remove_top_level_indices and not append_blocks:
        return raw

    newline, _ = detect_formatting(raw, root)
    patches: list[tuple[int, int, str]] = []
    seen: set[int] = set()

    for idx in remove_top_level_indices:
        if idx <= 0 or idx >= len(root.items):
            raise IndexError(f"remove_top_level_indices out of range: {idx}")
        if idx in seen:
            continue
        seen.add(idx)
        s = root.items[idx].byte_start
        e = root.items[idx].byte_end
        ls = s
        while ls > 0 and raw[ls - 1] in " \t":
            ls -= 1
        at_line_start = ls == 0 or raw[ls - 1] == "\n"
        le = e
        while le < len(raw) and raw[le] in " \t":
            le += 1
        at_line_end = False
        if le + 1 < len(raw) and raw[le] == "\r" and raw[le + 1] == "\n":
            le += 2
            at_line_end = True
        elif le < len(raw) and raw[le] == "\n":
            le += 1
            at_line_end = True
        if at_line_start and at_line_end:
            s, e = ls, le
        patches.append((s, e, ""))

    if append_blocks:
        insert_pos = root.byte_end - 1 if root.byte_end > 0 else len(raw)
        for item in root.items[1:]:
            if item.is_list and item.head() == "embedded_fonts":
                ls = item.byte_start
                while ls > 0 and raw[ls - 1] in " \t":
                    ls -= 1
                insert_pos = ls
                break
        prefix = newline if (insert_pos > 0 and raw[insert_pos - 1] != "\n") else ""
        block = prefix + "".join(b + newline for b in append_blocks)
        patches.append((insert_pos, insert_pos, block))

    patches.sort(key=lambda p: (p[0], p[1]))
    for i in range(1, len(patches)):
        if patches[i][0] < patches[i - 1][1]:
            raise ValueError("overlapping edit patches")

    out: list[str] = []
    cursor = 0
    for s, e, rep in patches:
        out.append(raw[cursor:s])
        out.append(rep)
        cursor = e
    out.append(raw[cursor:])
    return "".join(out)


# ---------------------------------------------------------------------------
# Exact 2D shape geometry for pads, custom-pad primitives, graphics, & arcs
# ---------------------------------------------------------------------------

def _kicad_rotate_point(x: float, y: float, deg: float) -> tuple[float, float]:
    """KiCad board-frame rotation (+X right, +Y down, positive angle CCW on screen)."""
    rem = deg % 360.0
    if abs(rem) < 1e-9 or abs(rem - 360.0) < 1e-9:
        return x, y
    if abs(rem - 90.0) < 1e-9:
        return y, -x
    if abs(rem - 180.0) < 1e-9:
        return -x, -y
    if abs(rem - 270.0) < 1e-9:
        return -y, x
    rad = math.radians(deg)
    c, s = math.cos(rad), math.sin(rad)
    return x * c + y * s, -x * s + y * c


def _dsn_rotate_point(x: float, y: float, deg: float) -> tuple[float, float]:
    """Specctra DSN rotation (+X right, +Y up, positive angle CCW)."""
    rem = deg % 360.0
    if abs(rem) < 1e-9 or abs(rem - 360.0) < 1e-9:
        return x, y
    if abs(rem - 90.0) < 1e-9:
        return -y, x
    if abs(rem - 180.0) < 1e-9:
        return -x, -y
    if abs(rem - 270.0) < 1e-9:
        return y, -x
    rad = math.radians(deg)
    c, s = math.cos(rad), math.sin(rad)
    return x * c - y * s, x * s + y * c


def _dist_point_segment(px: float, py: float, ax: float, ay: float, bx: float, by: float) -> float:
    dx, dy = bx - ax, by - ay
    d2 = dx * dx + dy * dy
    if d2 <= 1e-18:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / d2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def _orient2d(ax: float, ay: float, bx: float, by: float, cx: float, cy: float) -> float:
    return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)


def _segments_intersect(
    a: tuple[float, float], b: tuple[float, float],
    c: tuple[float, float], d: tuple[float, float],
) -> bool:
    o1 = _orient2d(a[0], a[1], b[0], b[1], c[0], c[1])
    o2 = _orient2d(a[0], a[1], b[0], b[1], d[0], d[1])
    o3 = _orient2d(c[0], c[1], d[0], d[1], a[0], a[1])
    o4 = _orient2d(c[0], c[1], d[0], d[1], b[0], b[1])
    if (o1 > 0) != (o2 > 0) and (o3 > 0) != (o4 > 0):
        return True
    eps = 1e-9
    return (
        (abs(o1) <= eps and min(a[0], b[0]) - eps <= c[0] <= max(a[0], b[0]) + eps and min(a[1], b[1]) - eps <= c[1] <= max(a[1], b[1]) + eps)
        or (abs(o2) <= eps and min(a[0], b[0]) - eps <= d[0] <= max(a[0], b[0]) + eps and min(a[1], b[1]) - eps <= d[1] <= max(a[1], b[1]) + eps)
        or (abs(o3) <= eps and min(c[0], d[0]) - eps <= a[0] <= max(c[0], d[0]) + eps and min(c[1], d[1]) - eps <= a[1] <= max(c[1], d[1]) + eps)
        or (abs(o4) <= eps and min(c[0], d[0]) - eps <= b[0] <= max(c[0], d[0]) + eps and min(c[1], d[1]) - eps <= b[1] <= max(c[1], d[1]) + eps)
    )


def _dist_segment_segment(
    a: tuple[float, float], b: tuple[float, float],
    c: tuple[float, float], d: tuple[float, float],
) -> float:
    if _segments_intersect(a, b, c, d):
        return 0.0
    return min(
        _dist_point_segment(a[0], a[1], c[0], c[1], d[0], d[1]),
        _dist_point_segment(b[0], b[1], c[0], c[1], d[0], d[1]),
        _dist_point_segment(c[0], c[1], a[0], a[1], b[0], b[1]),
        _dist_point_segment(d[0], d[1], a[0], a[1], b[0], b[1]),
    )


def _point_in_polygon(px: float, py: float, poly: list[tuple[float, float]]) -> bool:
    if len(poly) < 3:
        return False
    inside = False
    j = len(poly) - 1
    for i in range(len(poly)):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if (yi > py) != (yj > py) and px < (xj - xi) * (py - yi) / (yj - yi) + xi:
            inside = not inside
        j = i
    return inside


def _union_bbox(
    a: tuple[float, float, float, float], b: tuple[float, float, float, float]
) -> tuple[float, float, float, float]:
    return min(a[0], b[0]), min(a[1], b[1]), max(a[2], b[2]), max(a[3], b[3])


def _bboxes_overlap(
    a: tuple[float, float, float, float], b: tuple[float, float, float, float], tol_um: float = 0.5
) -> bool:
    return not (a[2] < b[0] - tol_um or b[2] < a[0] - tol_um or a[3] < b[1] - tol_um or b[3] < a[1] - tol_um)


def _arc_circle_params(
    p0: tuple[float, float], pm: tuple[float, float], p1: tuple[float, float]
) -> Optional[tuple[float, float, float, float, float]]:
    """Return `(ux, uy, radius, a0, sweep)` for a 3-point circular arc, or None if collinear."""
    ax, ay = p0
    bx, by = pm
    cx, cy = p1
    d = 2.0 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by))
    if abs(d) < 1e-6:
        return None
    ux = ((ax * ax + ay * ay) * (by - cy) + (bx * bx + by * by) * (cy - ay) + (cx * cx + cy * cy) * (ay - by)) / d
    uy = ((ax * ax + ay * ay) * (cx - bx) + (bx * bx + by * by) * (ax - cx) + (cx * cx + cy * cy) * (bx - ax)) / d
    r = math.hypot(ax - ux, ay - uy)
    a0 = math.atan2(ay - uy, ax - ux)
    am = math.atan2(by - uy, bx - ux)
    a1 = math.atan2(cy - uy, cx - ux)
    ccw_m = (am - a0) % (2.0 * math.pi)
    ccw_1 = (a1 - a0) % (2.0 * math.pi)
    sweep = ccw_1 if ccw_m <= ccw_1 else (ccw_1 - 2.0 * math.pi)
    return ux, uy, r, a0, sweep


def _sample_arc_world(
    p0: tuple[float, float], pm: tuple[float, float], p1: tuple[float, float], steps: int = 16
) -> list[tuple[float, float]]:
    params = _arc_circle_params(p0, pm, p1)
    if params is None:
        return [p0, pm, p1]
    ux, uy, r, a0, sweep = params
    return [(ux + r * math.cos(a0 + sweep * k / steps), uy + r * math.sin(a0 + sweep * k / steps)) for k in range(steps + 1)]


def arc_world_bbox_and_length_um(
    p0: tuple[float, float], pm: tuple[float, float], p1: tuple[float, float]
) -> tuple[tuple[float, float, float, float], float]:
    """Exact arc bounding box (including cardinal 0/90/180/270 deg extrema inside sweep) & arc length."""
    pts = [p0, pm, p1]
    params = _arc_circle_params(p0, pm, p1)
    if params is None:
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        length = math.hypot(pm[0] - p0[0], pm[1] - p0[1]) + math.hypot(p1[0] - pm[0], p1[1] - pm[1])
        return (min(xs), min(ys), max(xs), max(ys)), length
    ux, uy, r, a0, sweep = params
    abs_sweep = abs(sweep)
    for k in range(4):
        ang = k * (math.pi * 0.5)
        if sweep >= 0.0:
            delta = (ang - a0) % (2.0 * math.pi)
        else:
            delta = (a0 - ang) % (2.0 * math.pi)
        if delta <= abs_sweep + 1e-9:
            pts.append((ux + r * math.cos(ang), uy + r * math.sin(ang)))
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    return (min(xs), min(ys), max(xs), max(ys)), r * abs_sweep


def _pad_world_bbox_um(
    x_um: float,
    y_um: float,
    sx_um: float,
    sy_um: float,
    rot_deg: float,
    shape: str = "rect",
    rratio: float = 0.25,
) -> tuple[float, float, float, float]:
    hx, hy = max(0.0, sx_um * 0.5), max(0.0, sy_um * 0.5)
    if shape == "circle":
        r = max(hx, hy)
        return x_um - r, y_um - r, x_um + r, y_um + r
    if shape == "oval":
        r = min(hx, hy)
        ix, iy = max(0.0, hx - r), max(0.0, hy - r)
        rad = math.radians(rot_deg)
        c, s = abs(math.cos(rad)), abs(math.sin(rad))
        ex = ix * c + iy * s + r
        ey = ix * s + iy * c + r
        return x_um - ex, y_um - ey, x_um + ex, y_um + ey
    if shape == "roundrect":
        cr = max(0.0, min(0.5, rratio)) * min(sx_um, sy_um)
        ix, iy = max(0.0, hx - cr), max(0.0, hy - cr)
        rad = math.radians(rot_deg)
        c, s = abs(math.cos(rad)), abs(math.sin(rad))
        ex = ix * c + iy * s + cr
        ey = ix * s + iy * c + cr
        return x_um - ex, y_um - ey, x_um + ex, y_um + ey
    corners = [
        _kicad_rotate_point(-hx, -hy, rot_deg),
        _kicad_rotate_point(hx, -hy, rot_deg),
        _kicad_rotate_point(hx, hy, rot_deg),
        _kicad_rotate_point(-hx, hy, rot_deg),
    ]
    xs = [x_um + cx for cx, _ in corners]
    ys = [y_um + cy for _, cy in corners]
    return min(xs), min(ys), max(xs), max(ys)


def _pad_inner_box_and_radius(pad: dict[str, Any]) -> tuple[float, float, float]:
    """Return `(ix, iy, corner_r)` for a rect/roundrect/custom-anchor pad in local coordinates."""
    hx = max(0.0, pad["size_x_um"] * 0.5)
    hy = max(0.0, pad["size_y_um"] * 0.5)
    if pad["pad_shape"] == "roundrect":
        rr = max(0.0, min(0.5, pad.get("roundrect_rratio", 0.25)))
        cr = rr * min(pad["size_x_um"], pad["size_y_um"])
        return max(0.0, hx - cr), max(0.0, hy - cr), cr
    return hx, hy, 0.0


def _copper_center(pad: dict[str, Any]) -> tuple[float, float]:
    return pad["copper_x_um"], pad["copper_y_um"]


def _world_to_pad_local(wx: float, wy: float, pad: dict[str, Any]) -> tuple[float, float]:
    cx, cy = _copper_center(pad)
    return _kicad_rotate_point(wx - cx, wy - cy, -pad.get("rot_deg", 0.0))


def _dist_point_to_geom(wx: float, wy: float, geom: dict[str, Any]) -> float:
    """Exact distance from world point `(wx, wy)` to a extracted copper graphic/primitive geometry."""
    kind = geom["kind"]
    hw = geom["half_w"]
    if kind in ("fp_line", "gr_line"):
        p0, p1 = geom["pts"]
        return max(0.0, _dist_point_segment(wx, wy, p0[0], p0[1], p1[0], p1[1]) - hw)
    if kind in ("fp_arc", "gr_arc"):
        pts = geom["pts"]
        d = min(_dist_point_segment(wx, wy, pts[k][0], pts[k][1], pts[k + 1][0], pts[k + 1][1]) for k in range(len(pts) - 1))
        return max(0.0, d - hw)
    if kind in ("fp_circle", "gr_circle"):
        cx, cy = geom["center"]
        r = geom["radius_um"]
        dc = math.hypot(wx - cx, wy - cy)
        if geom["filled"]:
            return max(0.0, dc - r - hw)
        return max(0.0, abs(dc - r) - hw)
    pts = geom["pts"]
    if geom["filled"] and _point_in_polygon(wx, wy, pts):
        return 0.0
    n = len(pts)
    d = min(_dist_point_segment(wx, wy, pts[k][0], pts[k][1], pts[(k + 1) % n][0], pts[(k + 1) % n][1]) for k in range(n))
    return max(0.0, d - hw)


def _dist_segment_to_geom(a: tuple[float, float], b: tuple[float, float], geom: dict[str, Any]) -> float:
    """Exact distance from world segment `(a, b)` to an extracted copper graphic/primitive geometry."""
    kind = geom["kind"]
    hw = geom["half_w"]
    if kind in ("fp_line", "gr_line"):
        p0, p1 = geom["pts"]
        return max(0.0, _dist_segment_segment(a, b, p0, p1) - hw)
    if kind in ("fp_arc", "gr_arc"):
        pts = geom["pts"]
        d = min(_dist_segment_segment(a, b, pts[k], pts[k + 1]) for k in range(len(pts) - 1))
        return max(0.0, d - hw)
    if kind in ("fp_circle", "gr_circle"):
        cx, cy = geom["center"]
        r = geom["radius_um"]
        if geom["filled"]:
            return max(0.0, _dist_point_segment(cx, cy, a[0], a[1], b[0], b[1]) - r - hw)
        n = 32
        ring = [(cx + r * math.cos(2.0 * math.pi * k / n), cy + r * math.sin(2.0 * math.pi * k / n)) for k in range(n)]
        d = min(_dist_segment_segment(a, b, ring[k], ring[(k + 1) % n]) for k in range(n))
        return max(0.0, d - hw)
    pts = geom["pts"]
    if geom["filled"] and (_point_in_polygon(a[0], a[1], pts) or _point_in_polygon(b[0], b[1], pts)):
        return 0.0
    n = len(pts)
    d = min(_dist_segment_segment(a, b, pts[k], pts[(k + 1) % n]) for k in range(n))
    return max(0.0, d - hw)


def _dist_point_to_anchor_pad(wx: float, wy: float, pad: dict[str, Any]) -> float:
    lx, ly = _world_to_pad_local(wx, wy, pad)
    shape = pad["pad_shape"]
    if shape == "custom":
        shape = pad.get("custom_anchor_shape", "rect")
    hx = max(0.0, pad["size_x_um"] * 0.5)
    hy = max(0.0, pad["size_y_um"] * 0.5)
    if shape == "circle":
        return max(0.0, math.hypot(lx, ly) - max(hx, hy))
    if shape == "oval":
        r = min(hx, hy)
        span = max(hx, hy) - r
        if span <= 1e-6:
            return max(0.0, math.hypot(lx, ly) - r)
        if hx >= hy:
            return max(0.0, _dist_point_segment(lx, ly, -span, 0.0, span, 0.0) - r)
        return max(0.0, _dist_point_segment(lx, ly, 0.0, -span, 0.0, span) - r)
    ix, iy, cr = _pad_inner_box_and_radius(pad)
    dx = max(0.0, abs(lx) - ix)
    dy = max(0.0, abs(ly) - iy)
    return max(0.0, math.hypot(dx, dy) - cr)


def _dist_point_to_pad(wx: float, wy: float, pad: dict[str, Any]) -> float:
    best = _dist_point_to_anchor_pad(wx, wy, pad)
    for prim in pad.get("custom_primitives") or ():
        d = _dist_point_to_geom(wx, wy, prim)
        if d < best:
            best = d
    return best


def _dist_segment_to_aabb(
    a: tuple[float, float], b: tuple[float, float], ix: float, iy: float
) -> float:
    if (-ix <= a[0] <= ix and -iy <= a[1] <= iy) or (-ix <= b[0] <= ix and -iy <= b[1] <= iy):
        return 0.0
    corners = [(-ix, -iy), (ix, -iy), (ix, iy), (-ix, iy)]
    return min(_dist_segment_segment(a, b, corners[k], corners[(k + 1) % 4]) for k in range(4))


def _dist_segment_to_anchor_pad(
    a: tuple[float, float], b: tuple[float, float], pad: dict[str, Any]
) -> float:
    la = _world_to_pad_local(a[0], a[1], pad)
    lb = _world_to_pad_local(b[0], b[1], pad)
    shape = pad["pad_shape"]
    if shape == "custom":
        shape = pad.get("custom_anchor_shape", "rect")
    hx = max(0.0, pad["size_x_um"] * 0.5)
    hy = max(0.0, pad["size_y_um"] * 0.5)
    if shape == "circle":
        return max(0.0, _dist_point_segment(0.0, 0.0, la[0], la[1], lb[0], lb[1]) - max(hx, hy))
    if shape == "oval":
        r = min(hx, hy)
        span = max(hx, hy) - r
        if span <= 1e-6:
            return max(0.0, _dist_point_segment(0.0, 0.0, la[0], la[1], lb[0], lb[1]) - r)
        c0, c1 = ((-span, 0.0), (span, 0.0)) if hx >= hy else ((0.0, -span), (0.0, span))
        return max(0.0, _dist_segment_segment(la, lb, c0, c1) - r)
    ix, iy, cr = _pad_inner_box_and_radius(pad)
    return max(0.0, _dist_segment_to_aabb(la, lb, ix, iy) - cr)


def _dist_segment_to_pad(
    a: tuple[float, float], b: tuple[float, float], pad: dict[str, Any]
) -> float:
    best = _dist_segment_to_anchor_pad(a, b, pad)
    for prim in pad.get("custom_primitives") or ():
        d = _dist_segment_to_geom(a, b, prim)
        if d < best:
            best = d
    return best


def _pad_world_inner_poly_and_r(pad: dict[str, Any]) -> tuple[list[tuple[float, float]], float]:
    ix, iy, cr = _pad_inner_box_and_radius(pad)
    rot = pad.get("rot_deg", 0.0)
    cx, cy = _copper_center(pad)
    local = [(-ix, -iy), (ix, -iy), (ix, iy), (-ix, iy)]
    return [
        (cx + rx, cy + ry)
        for rx, ry in (_kicad_rotate_point(x, y, rot) for x, y in local)
    ], cr


def _dist_convex_polys(p1: list[tuple[float, float]], p2: list[tuple[float, float]]) -> float:
    if any(_point_in_polygon(x, y, p2) for x, y in p1) or any(_point_in_polygon(x, y, p1) for x, y in p2):
        return 0.0
    best = float("inf")
    n1, n2 = len(p1), len(p2)
    for i in range(n1):
        a, b = p1[i], p1[(i + 1) % n1]
        for j in range(n2):
            d = _dist_segment_segment(a, b, p2[j], p2[(j + 1) % n2])
            if d == 0.0:
                return 0.0
            if d < best:
                best = d
    return best


def _extract_graphic_geom(
    gfx: SExprNode, origin_x_um: float, origin_y_um: float, origin_rot_deg: float
) -> Optional[dict[str, Any]]:
    """Extract world geometry for footprint graphics (`fp_*`) or custom-pad primitives (`gr_*`)."""
    head = gfx.head()
    stroke = gfx.find("stroke")
    w_mm = 0.0
    if stroke is not None:
        sw = stroke.find("width")
        if sw is not None and sw.number_at(1) is not None:
            w_mm = sw.number_at(1) or 0.0
    else:
        wn = gfx.find("width")
        if wn is not None and wn.number_at(1) is not None:
            w_mm = wn.number_at(1) or 0.0
    half_w = w_mm * 500.0
    fill_node = gfx.find("fill")
    fill_tok = fill_node.atom_at(1).lower() if fill_node is not None else ""
    if fill_tok in ("solid", "yes"):
        filled = True
    elif fill_tok in ("none", "no"):
        filled = False
    else:
        filled = head in ("fp_poly", "gr_poly")

    def to_world(x_mm: float, y_mm: float) -> tuple[float, float]:
        rx, ry = _kicad_rotate_point(x_mm * 1000.0, y_mm * 1000.0, origin_rot_deg)
        return origin_x_um + rx, origin_y_um + ry

    if head in ("fp_line", "gr_line"):
        s, e = gfx.find("start"), gfx.find("end")
        if s is None or e is None:
            return None
        sx, sy, ex, ey = s.number_at(1), s.number_at(2), e.number_at(1), e.number_at(2)
        if None in (sx, sy, ex, ey):
            return None
        p0, p1 = to_world(sx, sy), to_world(ex, ey)
        bbox = (min(p0[0], p1[0]) - half_w, min(p0[1], p1[1]) - half_w, max(p0[0], p1[0]) + half_w, max(p0[1], p1[1]) + half_w)
        return {"kind": head, "pts": [p0, p1], "half_w": half_w, "filled": False, "bbox": bbox}
    if head in ("fp_rect", "gr_rect"):
        s, e = gfx.find("start"), gfx.find("end")
        if s is None or e is None:
            return None
        sx, sy, ex, ey = s.number_at(1), s.number_at(2), e.number_at(1), e.number_at(2)
        if None in (sx, sy, ex, ey):
            return None
        pts = [to_world(sx, sy), to_world(ex, sy), to_world(ex, ey), to_world(sx, ey)]
        xs, ys = [p[0] for p in pts], [p[1] for p in pts]
        bbox = (min(xs) - half_w, min(ys) - half_w, max(xs) + half_w, max(ys) + half_w)
        return {"kind": head, "pts": pts, "half_w": half_w, "filled": filled, "bbox": bbox}
    if head in ("fp_circle", "gr_circle"):
        c, e = gfx.find("center"), gfx.find("end")
        if c is None or e is None:
            return None
        cx, cy, ex, ey = c.number_at(1), c.number_at(2), e.number_at(1), e.number_at(2)
        if None in (cx, cy, ex, ey):
            return None
        center = to_world(cx, cy)
        r_um = math.hypot((ex - cx) * 1000.0, (ey - cy) * 1000.0)
        bbox = (center[0] - r_um - half_w, center[1] - r_um - half_w, center[0] + r_um + half_w, center[1] + r_um + half_w)
        return {"kind": head, "center": center, "radius_um": r_um, "half_w": half_w, "filled": filled, "bbox": bbox}
    if head in ("fp_arc", "gr_arc"):
        s, m, e = gfx.find("start"), gfx.find("mid"), gfx.find("end")
        if s is None or m is None or e is None:
            return None
        vals = (s.number_at(1), s.number_at(2), m.number_at(1), m.number_at(2), e.number_at(1), e.number_at(2))
        if any(v is None for v in vals):
            return None
        p0, pm, p1 = to_world(vals[0], vals[1]), to_world(vals[2], vals[3]), to_world(vals[4], vals[5])
        pts = _sample_arc_world(p0, pm, p1)
        ab, _ = arc_world_bbox_and_length_um(p0, pm, p1)
        bbox = (ab[0] - half_w, ab[1] - half_w, ab[2] + half_w, ab[3] + half_w)
        return {"kind": head, "pts": pts, "half_w": half_w, "filled": False, "bbox": bbox}
    if head in ("fp_poly", "gr_poly"):
        pts_node = gfx.find("pts")
        if pts_node is None:
            return None
        pts: list[tuple[float, float]] = []
        for p in pts_node.items[1:]:
            if p.is_list and p.head() == "xy":
                x, y = p.number_at(1), p.number_at(2)
                if x is not None and y is not None:
                    pts.append(to_world(x, y))
        if len(pts) < 3:
            return None
        xs, ys = [p[0] for p in pts], [p[1] for p in pts]
        bbox = (min(xs) - half_w, min(ys) - half_w, max(xs) + half_w, max(ys) + half_w)
        return {"kind": head, "pts": pts, "half_w": half_w, "filled": filled, "bbox": bbox}
    return None


def fp_graphic_overlaps_pad(geom: dict[str, Any], pad: dict[str, Any], tol_um: float = 1.0) -> bool:
    """Exact shape/stroke-aware copper-graphic (or custom primitive) vs pad overlap test."""
    if not _bboxes_overlap(geom["bbox"], pad["bbox"], tol_um=tol_um):
        return False
    kind = geom["kind"]
    lim = geom["half_w"] + tol_um
    if kind in ("fp_line", "gr_line"):
        return _dist_segment_to_pad(geom["pts"][0], geom["pts"][1], pad) <= lim
    if kind in ("fp_arc", "gr_arc"):
        pts = geom["pts"]
        return any(_dist_segment_to_pad(pts[k], pts[k + 1], pad) <= lim for k in range(len(pts) - 1))
    if kind in ("fp_circle", "gr_circle"):
        cx, cy = geom["center"]
        r = geom["radius_um"]
        if geom["filled"]:
            return _dist_point_to_pad(cx, cy, pad) <= r + lim
        n = 32
        ring = [(cx + r * math.cos(2.0 * math.pi * k / n), cy + r * math.sin(2.0 * math.pi * k / n)) for k in range(n)]
        return any(_dist_segment_to_pad(ring[k], ring[(k + 1) % n], pad) <= lim for k in range(n))
    pts = geom["pts"]
    n = len(pts)
    if any(_dist_segment_to_pad(pts[k], pts[(k + 1) % n], pad) <= lim for k in range(n)):
        return True
    if geom["filled"]:
        if _point_in_polygon(*_copper_center(pad), pts):
            return True
        if any(_dist_point_to_pad(vx, vy, pad) <= tol_um for vx, vy in pts):
            return True
        for prim in pad.get("custom_primitives") or ():
            if "center" in prim and _point_in_polygon(prim["center"][0], prim["center"][1], pts):
                return True
            if "pts" in prim and any(_point_in_polygon(vx, vy, pts) for vx, vy in prim["pts"]):
                return True
    return False


def pads_copper_overlap(pa: dict[str, Any], pb: dict[str, Any], tol_um: float = 0.5) -> bool:
    """Exact shape-aware same-layer pad copper intersection (including custom-pad primitives)."""
    if not _bboxes_overlap(pa["bbox"], pb["bbox"], tol_um=-tol_um):
        return False
    # Check custom-pad primitives directly against the peer pad first.
    for prim in pa.get("custom_primitives") or ():
        if fp_graphic_overlaps_pad(prim, pb, tol_um=-tol_um):
            return True
    for prim in pb.get("custom_primitives") or ():
        if fp_graphic_overlaps_pad(prim, pa, tol_um=-tol_um):
            return True
    sa = pa.get("custom_anchor_shape", "rect") if pa["pad_shape"] == "custom" else pa["pad_shape"]
    sb = pb.get("custom_anchor_shape", "rect") if pb["pad_shape"] == "custom" else pb["pad_shape"]
    if sa == "circle":
        ra = max(pa["size_x_um"], pa["size_y_um"]) * 0.5
        return _dist_point_to_pad(*_copper_center(pa), pb) < ra - tol_um
    if sb == "circle":
        rb = max(pb["size_x_um"], pb["size_y_um"]) * 0.5
        return _dist_point_to_pad(*_copper_center(pb), pa) < rb - tol_um
    for p_oval, p_other, s_oval in ((pa, pb, sa), (pb, pa, sb)):
        if s_oval == "oval":
            hx, hy = p_oval["size_x_um"] * 0.5, p_oval["size_y_um"] * 0.5
            r = min(hx, hy)
            span = max(hx, hy) - r
            axis = (span, 0.0) if hx >= hy else (0.0, span)
            dx, dy = _kicad_rotate_point(axis[0], axis[1], p_oval.get("rot_deg", 0.0))
            cx, cy = _copper_center(p_oval)
            c0 = (cx - dx, cy - dy)
            c1 = (cx + dx, cy + dy)
            return _dist_segment_to_pad(c0, c1, p_other) < r - tol_um
    poly_a, cr_a = _pad_world_inner_poly_and_r(pa)
    poly_b, cr_b = _pad_world_inner_poly_and_r(pb)
    dist = _dist_convex_polys(poly_a, poly_b)
    if cr_a + cr_b > 0.0:
        return dist < cr_a + cr_b - tol_um
    if dist > 0.0:
        return False
    if math.dist(_copper_center(pa), _copper_center(pb)) <= 1.0:
        return True
    shrunk_a = dict(pa, size_x_um=max(0.0, pa["size_x_um"] - 2.0 * tol_um), size_y_um=max(0.0, pa["size_y_um"] - 2.0 * tol_um))
    sp_a, _ = _pad_world_inner_poly_and_r(shrunk_a)
    return _dist_convex_polys(sp_a, poly_b) == 0.0


# ---------------------------------------------------------------------------
# Native `.kicad_pcb` + `.kicad_pro` + `.kicad_dru` extraction
# ---------------------------------------------------------------------------

def _node_is_locked(node: SExprNode) -> tuple[bool, str]:
    for child in node.items[1:]:
        if not child.is_list and not child.quoted and child.atom == "locked":
            return True, "bare"
        if child.is_list and child.head() == "locked":
            if len(child.items) == 1:
                return True, "yes_no"
            val = child.atom_at(1).lower()
            if val in ("yes", "true"):
                return True, "yes_no"
            if val in ("no", "false"):
                return False, "yes_no"
    return False, ""


def _expand_copper_layers(layers_node: Optional[SExprNode], board_copper: list[str]) -> list[str]:
    if layers_node is None:
        return []
    out: list[str] = []
    cu_set = set(board_copper)

    def add(name: str) -> None:
        if name not in out:
            out.append(name)

    for child in layers_node.items[1:]:
        if child.is_list:
            continue
        tok = child.atom
        if tok == "*.Cu":
            for l in board_copper:
                add(l)
        elif tok == "F&B.Cu":
            if "F.Cu" in cu_set:
                add("F.Cu")
            if "B.Cu" in cu_set:
                add("B.Cu")
        elif "*" in tok or "?" in tok:
            for l in board_copper:
                if fnmatch.fnmatchcase(l, tok):
                    add(l)
        elif tok in cu_set or tok.endswith(".Cu"):
            add(tok)
    return out


def _expand_via_span(start_layer: str, end_layer: str, board_copper: list[str]) -> list[str]:
    if start_layer in board_copper and end_layer in board_copper:
        ia = board_copper.index(start_layer)
        ib = board_copper.index(end_layer)
        if ia > ib:
            ia, ib = ib, ia
        return board_copper[ia:ib + 1]
    out = []
    if start_layer:
        out.append(start_layer)
    if end_layer and end_layer != start_layer:
        out.append(end_layer)
    return out


def _resolve_net(
    net_node: Optional[SExprNode],
    net_name_node: Optional[SExprNode],
    id_to_name: dict[int, str],
) -> tuple[int, str, bool]:
    nid = -1
    name = ""
    named_only = False
    if net_node is not None and len(net_node.items) >= 2 and not net_node.items[1].is_list:
        tok = net_node.items[1]
        num = None if tok.quoted else net_node.number_at(1)
        if num is not None:
            nid = int(round(num))
            if len(net_node.items) >= 3 and not net_node.items[2].is_list:
                name = net_node.items[2].atom
            else:
                name = id_to_name.get(nid, "")
        else:
            name = tok.atom
            named_only = True
    if not name and net_name_node is not None and len(net_name_node.items) >= 2:
        name = net_name_node.atom_at(1)
    return nid, name, named_only


def _extract_silkscreen_hashes(raw: str, root: SExprNode) -> dict[str, Any]:
    top_slices: list[bytes] = []
    bot_slices: list[bytes] = []

    def check_node(node: SExprNode) -> None:
        ln = node.find("layer")
        if ln is None:
            return
        layer = ln.atom_at(1)
        if layer in _TOP_SILK_LAYERS:
            top_slices.append(raw[node.byte_start:node.byte_end].encode("utf-8"))
        elif layer in _BOT_SILK_LAYERS:
            bot_slices.append(raw[node.byte_start:node.byte_end].encode("utf-8"))

    for item in root.items[1:]:
        if not item.is_list:
            continue
        h = item.head()
        if h.startswith("gr_"):
            check_node(item)
        elif h in ("footprint", "module"):
            for child in item.items[1:]:
                if child.is_list and (child.head().startswith("fp_") or child.head() == "property"):
                    check_node(child)

    def digest(slices: list[bytes]) -> str:
        hasher = hashlib.sha256()
        for sl in slices:
            hasher.update(sl)
            hasher.update(b"\x00")
        return hasher.hexdigest()

    return {
        "top_silkscreen_items": len(top_slices),
        "top_silkscreen_sha256": digest(top_slices),
        "bottom_silkscreen_items": len(bot_slices),
        "bottom_silkscreen_sha256": digest(bot_slices),
    }


def parse_project_rules(pro_text: Optional[str]) -> dict[str, Any]:
    if not pro_text:
        return {
            "has_project": False,
            "board_rules": {},
            "net_classes": [],
            "netclass_patterns": [],
            "netclass_assignments": {},
        }
    data = json.loads(pro_text)
    ds = (data.get("board") or {}).get("design_settings") or {}
    r = ds.get("rules") or {}
    board_rules: dict[str, float] = {}
    for key in (
        "min_track_width",
        "min_clearance",
        "min_via_diameter",
        "min_via_drill",
        "min_copper_edge_clearance",
        "min_hole_clearance",
    ):
        val = r.get(key)
        if isinstance(val, (int, float)):
            board_rules[key + "_um"] = round(float(val) * 1000.0, 3)

    ns = data.get("net_settings") or {}
    classes: list[dict[str, Any]] = []
    for c in ns.get("classes") or []:
        entry: dict[str, Any] = {
            "name": str(c.get("name", "")),
            "priority": int(c.get("priority", 2147483647)) if isinstance(c.get("priority"), (int, float)) else 2147483647,
        }
        if isinstance(c.get("track_width"), (int, float)):
            entry["track_width_um"] = round(float(c["track_width"]) * 1000.0, 3)
        if isinstance(c.get("clearance"), (int, float)):
            entry["clearance_um"] = round(float(c["clearance"]) * 1000.0, 3)
        classes.append(entry)
    classes.sort(key=lambda c: (c["priority"], c["name"]))

    patterns: list[dict[str, str]] = []
    for p in ns.get("netclass_patterns") or []:
        pat, nc = str(p.get("pattern", "")), str(p.get("netclass", ""))
        if pat and nc:
            patterns.append({"pattern": pat, "netclass": nc})

    assignments: dict[str, list[str]] = {}
    raw_asg = ns.get("netclass_assignments") or {}
    if isinstance(raw_asg, dict):
        for net_name, val in sorted(raw_asg.items()):
            if isinstance(val, str) and val:
                assignments[str(net_name)] = [val]
            elif isinstance(val, list):
                cls_list = [str(x) for x in val if isinstance(x, str) and x]
                if cls_list:
                    assignments[str(net_name)] = cls_list

    return {
        "has_project": True,
        "board_rules": board_rules,
        "net_classes": classes,
        "netclass_patterns": patterns,
        "netclass_assignments": assignments,
    }


def parse_dru_rules(dru_text: Optional[str]) -> dict[str, Any]:
    if not dru_text:
        return {"has_dru": False, "rule_count": 0, "rule_names": []}
    forms = parse_kicad_sexpr_list(dru_text)
    names = sorted(f.atom_at(1) for f in forms if f.is_list and f.head() == "rule")
    return {"has_dru": True, "rule_count": len(names), "rule_names": names}


def extract_native_board(
    raw: str,
    *,
    board_name: str,
    pro_text: Optional[str] = None,
    dru_text: Optional[str] = None,
) -> dict[str, Any]:
    """Parse a `.kicad_pcb` document natively and extract full parity & structural facts."""
    root = parse_kicad_sexpr(raw)
    if root.head() != "kicad_pcb":
        raise ValueError(f"expected top-level (kicad_pcb ...), got '({root.head()} ...)'")

    ver_node = root.find("version")
    format_version = int(round(ver_node.number_at(1) or 0)) if ver_node is not None else 0
    gen_node = root.find("generator")
    generator = gen_node.atom_at(1) if gen_node is not None else ""
    gv_node = root.find("generator_version")
    generator_version = gv_node.atom_at(1) if gv_node is not None else ""

    copper_layers: list[str] = []
    copper_layer_dsn_names: list[str] = []
    user_layers: list[str] = []
    layers_node = root.find("layers")
    if layers_node is not None:
        for ln in layers_node.items[1:]:
            if not ln.is_list or len(ln.items) < 3:
                continue
            cname = ln.atom_at(1)
            uname = ln.atom_at(3)
            if cname.endswith(".Cu"):
                copper_layers.append(cname)
                copper_layer_dsn_names.append(uname or cname)
            elif cname.startswith("User.") or cname.endswith(".User") or uname.startswith("User."):
                user_layers.append(cname)

    id_to_name: dict[int, str] = {}
    has_numeric_net_table = False
    for item in root.items[1:]:
        if item.is_list and item.head() == "net" and len(item.items) >= 3:
            num = item.number_at(1)
            if num is not None:
                has_numeric_net_table = True
                id_to_name[int(round(num))] = item.atom_at(2)

    saw_named_only = False
    footprints_count = 0
    pads: list[dict[str, Any]] = []
    segments_list: list[dict[str, Any]] = []
    arcs_list: list[dict[str, Any]] = []
    vias_list: list[dict[str, Any]] = []
    locked_bare_count = 0
    locked_yes_no_count = 0
    pour_zone_count = 0
    keepout_zone_count = 0
    filled_polygon_count = 0
    groups_count = 0
    die_length_pads = 0
    footprint_cu_graphics_count = 0
    fp_cu_graphic_overlaps: list[dict[str, Any]] = []
    duplicate_pad_numbers: list[dict[str, Any]] = []
    fp_ref_counts: Counter[str] = Counter()

    def track_lock(node: SExprNode) -> bool:
        nonlocal locked_bare_count, locked_yes_no_count
        is_locked, dialect = _node_is_locked(node)
        if is_locked:
            if dialect == "bare":
                locked_bare_count += 1
            elif dialect == "yes_no":
                locked_yes_no_count += 1
        return is_locked

    for item in root.items[1:]:
        if not item.is_list:
            continue
        h = item.head()
        if h in ("footprint", "module"):
            footprints_count += 1
            track_lock(item)
            ref = ""
            for pn in item.find_all("property"):
                if pn.atom_at(1) == "Reference" and not ref:
                    ref = pn.atom_at(2)
            for ft in item.find_all("fp_text"):
                if ft.atom_at(1) == "reference" and not ref:
                    ref = ft.atom_at(2)
            if ref:
                fp_ref_counts[ref] += 1
            fp_x_um, fp_y_um, fp_rot = 0.0, 0.0, 0.0
            at = item.find("at")
            if at is not None:
                fp_x_um = (at.number_at(1) or 0.0) * 1000.0
                fp_y_um = (at.number_at(2) or 0.0) * 1000.0
                fp_rot = at.number_at(3) or 0.0

            fp_pads: list[dict[str, Any]] = []
            pad_num_counts: Counter[str] = Counter()
            for padn in item.find_all("pad"):
                if len(padn.items) < 4:
                    continue
                pnum = padn.atom_at(1)
                ptype = padn.atom_at(2)
                pshape = padn.atom_at(3)
                lx, ly, prot = 0.0, 0.0, 0.0
                pat = padn.find("at")
                if pat is not None:
                    lx = (pat.number_at(1) or 0.0) * 1000.0
                    ly = (pat.number_at(2) or 0.0) * 1000.0
                    prot = pat.number_at(3) or 0.0
                rx, ry = _kicad_rotate_point(lx, ly, fp_rot)
                wx, wy = fp_x_um + rx, fp_y_um + ry
                sx, sy = 0.0, 0.0
                sz = padn.find("size")
                if sz is not None:
                    sx = (sz.number_at(1) or 0.0) * 1000.0
                    sy = (sz.number_at(2) or 0.0) * 1000.0
                off_x_um, off_y_um = 0.0, 0.0
                dr_node = padn.find("drill")
                if dr_node is not None:
                    off_node = dr_node.find("offset")
                    if off_node is not None:
                        off_x_um = (off_node.number_at(1) or 0.0) * 1000.0
                        off_y_um = (off_node.number_at(2) or 0.0) * 1000.0
                odx, ody = _kicad_rotate_point(off_x_um, off_y_um, prot)
                cx_um, cy_um = wx + odx, wy + ody
                rr_node = padn.find("roundrect_rratio")
                rratio = (rr_node.number_at(1) if rr_node is not None and rr_node.number_at(1) is not None else 0.25)
                cu_layers = _expand_copper_layers(padn.find("layers"), copper_layers)
                nid, net_name, named_only = _resolve_net(padn.find("net"), None, id_to_name)
                saw_named_only = saw_named_only or named_only
                dl_node = padn.find("die_length")
                die_len_um = (dl_node.number_at(1) * 1000.0) if (dl_node and dl_node.number_at(1) is not None) else None
                if die_len_um is not None:
                    die_length_pads += 1
                is_locked = track_lock(padn)

                custom_anchor = "rect"
                custom_primitives: list[dict[str, Any]] = []
                if pshape == "custom":
                    opts = padn.find("options")
                    if opts is not None:
                        anc = opts.find("anchor")
                        if anc is not None and anc.atom_at(1):
                            custom_anchor = anc.atom_at(1)
                    prims_node = padn.find("primitives")
                    if prims_node is not None:
                        for pchild in prims_node.items[1:]:
                            if pchild.is_list and pchild.head() in _PRIM_GRAPHIC_HEADS:
                                pg = _extract_graphic_geom(pchild, cx_um, cy_um, prot)
                                if pg is not None:
                                    custom_primitives.append(pg)

                bbox = _pad_world_bbox_um(
                    cx_um, cy_um, sx, sy, prot, custom_anchor if pshape == "custom" else pshape, rratio
                )
                for prim in custom_primitives:
                    bbox = _union_bbox(bbox, prim["bbox"])

                pad_rec = {
                    "ref": ref,
                    "pad_number": pnum,
                    "pad_type": ptype,
                    "pad_shape": pshape,
                    "custom_anchor_shape": custom_anchor,
                    "custom_primitives": custom_primitives,
                    "x_um": round(wx, 3),
                    "y_um": round(wy, 3),
                    "copper_x_um": round(cx_um, 3),
                    "copper_y_um": round(cy_um, 3),
                    "rot_deg": prot,
                    "size_x_um": round(sx, 3),
                    "size_y_um": round(sy, 3),
                    "roundrect_rratio": rratio,
                    "copper_layers": cu_layers,
                    "net_id": nid,
                    "net_name": net_name,
                    "locked": is_locked,
                    "bbox": bbox,
                }
                fp_pads.append(pad_rec)
                pads.append(pad_rec)
                if pnum and net_name:
                    pad_num_counts[pnum] += 1

            for pnum, cnt in sorted(pad_num_counts.items()):
                if cnt > 1:
                    duplicate_pad_numbers.append({"ref": ref, "pad_number": pnum, "count": cnt})

            # Footprint <no net> copper graphics using exact shape/stroke intersection
            overlapped_pads: dict[tuple[str, str, str], int] = {}
            for child in item.items[1:]:
                if not child.is_list or child.head() not in _FP_GRAPHIC_HEADS:
                    continue
                ln = child.find("layer")
                glayer = ln.atom_at(1) if ln is not None else ""
                if not glayer.endswith(".Cu"):
                    continue
                footprint_cu_graphics_count += 1
                geom = _extract_graphic_geom(child, fp_x_um, fp_y_um, fp_rot)
                if geom is None:
                    continue
                for p in fp_pads:
                    if glayer in p["copper_layers"] and fp_graphic_overlaps_pad(geom, p, tol_um=1.0):
                        key = (ref, p["pad_number"], glayer)
                        overlapped_pads[key] = overlapped_pads.get(key, 0) + 1
            for (r_ref, pnum, glayer), gcnt in sorted(overlapped_pads.items()):
                net = next((p["net_name"] for p in fp_pads if p["pad_number"] == pnum), "")
                fp_cu_graphic_overlaps.append({
                    "ref": r_ref,
                    "pad": pnum,
                    "net": net,
                    "layer": glayer,
                    "graphic_count": gcnt,
                })

        elif h == "segment":
            track_lock(item)
            _, net_name, named_only = _resolve_net(item.find("net"), None, id_to_name)
            saw_named_only = saw_named_only or named_only
            st, en = item.find("start"), item.find("end")
            ln = item.find("layer")
            w = item.find("width")
            segments_list.append({
                "x0_um": round((st.number_at(1) or 0.0) * 1000.0, 3) if st else 0.0,
                "y0_um": round((st.number_at(2) or 0.0) * 1000.0, 3) if st else 0.0,
                "x1_um": round((en.number_at(1) or 0.0) * 1000.0, 3) if en else 0.0,
                "y1_um": round((en.number_at(2) or 0.0) * 1000.0, 3) if en else 0.0,
                "width_um": round((w.number_at(1) or 0.0) * 1000.0, 3) if w else 0.0,
                "layer": ln.atom_at(1) if ln else "",
                "net": net_name,
            })
        elif h == "arc":
            track_lock(item)
            _, net_name, named_only = _resolve_net(item.find("net"), None, id_to_name)
            saw_named_only = saw_named_only or named_only
            st, md, en = item.find("start"), item.find("mid"), item.find("end")
            ln = item.find("layer")
            w = item.find("width")
            if st is not None and md is not None and en is not None:
                p0 = (round((st.number_at(1) or 0.0) * 1000.0, 3), round((st.number_at(2) or 0.0) * 1000.0, 3))
                pm = (round((md.number_at(1) or 0.0) * 1000.0, 3), round((md.number_at(2) or 0.0) * 1000.0, 3))
                p1 = (round((en.number_at(1) or 0.0) * 1000.0, 3), round((en.number_at(2) or 0.0) * 1000.0, 3))
                abbox, alen = arc_world_bbox_and_length_um(p0, pm, p1)
                arcs_list.append({
                    "pts_um": [p0, pm, p1],
                    "bbox_um": abbox,
                    "length_um": alen,
                    "width_um": round((w.number_at(1) or 0.0) * 1000.0, 3) if w else 0.0,
                    "layer": ln.atom_at(1) if ln else "",
                    "net": net_name,
                })
        elif h == "via":
            track_lock(item)
            _, net_name, named_only = _resolve_net(item.find("net"), None, id_to_name)
            saw_named_only = saw_named_only or named_only
            at = item.find("at")
            sz = item.find("size")
            dr = item.find("drill")
            ls = item.find("layers")
            sl = ls.atom_at(1) if (ls is not None and len(ls.items) >= 3) else (copper_layers[0] if copper_layers else "")
            el = ls.atom_at(2) if (ls is not None and len(ls.items) >= 3) else (copper_layers[-1] if copper_layers else "")
            vias_list.append({
                "x_um": round((at.number_at(1) or 0.0) * 1000.0, 3) if at else 0.0,
                "y_um": round((at.number_at(2) or 0.0) * 1000.0, 3) if at else 0.0,
                "size_um": round((sz.number_at(1) or 0.0) * 1000.0, 3) if sz else 0.0,
                "drill_um": round((dr.number_at(1) or 0.0) * 1000.0, 3) if dr else 0.0,
                "span_layers": _expand_via_span(sl, el, copper_layers),
                "net": net_name,
            })
        elif h == "zone":
            _, _, named_only = _resolve_net(item.find("net"), item.find("net_name"), id_to_name)
            saw_named_only = saw_named_only or named_only
            if item.find("keepout") is not None:
                keepout_zone_count += 1
            else:
                pour_zone_count += 1
            filled_polygon_count += len(item.find_all("filled_polygon"))
        elif h == "group":
            groups_count += 1

    uses_named_nets = saw_named_only or (not has_numeric_net_table and format_version >= 20260000)

    # Detect physically overlapping same-net pads using exact 2D shape intersection
    pads_by_net: dict[str, list[dict[str, Any]]] = defaultdict(list)
    for p in pads:
        if p["net_name"] and p["copper_layers"]:
            pads_by_net[p["net_name"]].append(p)

    overlapping_same_net_pads: list[dict[str, Any]] = []
    for net_name in sorted(pads_by_net):
        npads = pads_by_net[net_name]
        for i in range(len(npads)):
            pa = npads[i]
            la = set(pa["copper_layers"])
            for j in range(i + 1, len(npads)):
                pb = npads[j]
                if pa["ref"] != pb["ref"]:
                    continue
                shared = sorted(la & set(pb["copper_layers"]))
                if not shared:
                    continue
                if pads_copper_overlap(pa, pb, tol_um=0.5):
                    dist_um = round(math.dist(_copper_center(pa), _copper_center(pb)), 3)
                    a_id = f"{pa['ref']}-{pa['pad_number']}"
                    b_id = f"{pb['ref']}-{pb['pad_number']}"
                    if a_id > b_id:
                        a_id, b_id = b_id, a_id
                    overlapping_same_net_pads.append({
                        "ref": pa["ref"],
                        "pad_a": a_id,
                        "pad_b": b_id,
                        "net": net_name,
                        "shared_layers": shared,
                        "center_distance_um": dist_um,
                        "coincident": dist_um <= 1.0,
                    })
    overlapping_same_net_pads.sort(key=lambda r: (r["ref"], r["pad_a"], r["pad_b"], r["net"]))

    silkscreen = _extract_silkscreen_hashes(raw, root)
    pro_rules = parse_project_rules(pro_text)
    dru_rules = parse_dru_rules(dru_text)
    duplicate_footprint_references = [
        {"ref": ref, "count": cnt} for ref, cnt in sorted(fp_ref_counts.items()) if cnt > 1
    ]

    return {
        "board": board_name,
        "format_version": format_version,
        "generator": generator,
        "generator_version": generator_version,
        "uses_named_nets": uses_named_nets,
        "copper_layers": copper_layers,
        "copper_layer_dsn_names": copper_layer_dsn_names,
        "user_layers": user_layers,
        "counts": {
            "footprints": footprints_count,
            "pads_total": len(pads),
            "pads_with_net": sum(1 for p in pads if p["net_name"]),
            "nets_with_pads": len(pads_by_net),
            "segments": len(segments_list),
            "arcs": len(arcs_list),
            "vias": len(vias_list),
            "pour_zones": pour_zone_count,
            "keepout_zones": keepout_zone_count,
            "filled_polygons": filled_polygon_count,
            "groups": groups_count,
            "die_length_pads": die_length_pads,
            "locked_bare": locked_bare_count,
            "locked_yes_no": locked_yes_no_count,
            "footprint_copper_graphics": footprint_cu_graphics_count,
        },
        "silkscreen": silkscreen,
        "structural_features": {
            "overlapping_same_net_pads": overlapping_same_net_pads,
            "duplicate_pad_numbers": duplicate_pad_numbers,
            "duplicate_footprint_references": duplicate_footprint_references,
            "footprint_copper_graphic_overlaps": fp_cu_graphic_overlaps,
        },
        "rules": {
            "project": pro_rules,
            "dru": dru_rules,
        },
        "_root": root,
        "_pads": pads,
        "_segments": segments_list,
        "_arcs": arcs_list,
        "_vias": vias_list,
        "_id_to_name": id_to_name,
    }


def verify_lossless_roundtrip(raw: str, native: dict[str, Any]) -> tuple[dict[str, Any], str]:
    root: SExprNode = native["_root"]
    in_sha = hashlib.sha256(raw.encode("utf-8")).hexdigest()
    zero_edit = apply_kicad_edits(raw, root)
    zero_sha = hashlib.sha256(zero_edit.encode("utf-8")).hexdigest()
    zero_identical = zero_edit == raw

    newline, indent = detect_formatting(raw, root)
    layer = native["copper_layers"][0] if native["copper_layers"] else "F.Cu"
    id_to_name: dict[int, str] = native["_id_to_name"]
    target_net = ""
    target_net_id = 0
    for nid, nname in sorted(id_to_name.items()):
        if nname:
            target_net = nname
            target_net_id = nid
            break
    if not target_net:
        for p in native["_pads"]:
            if p["net_name"]:
                target_net = p["net_name"]
                target_net_id = max(0, p["net_id"])
                break

    synth_block = format_synthetic_segment(
        layer=layer,
        net_name=target_net,
        net_id=target_net_id,
        uses_named_nets=native["uses_named_nets"],
        indent=indent,
        newline=newline,
    )
    with_synth = apply_kicad_edits(raw, root, append_blocks=(synth_block,))
    reparsed_root = parse_kicad_sexpr(with_synth)
    synth_silk = _extract_silkscreen_hashes(with_synth, reparsed_root)

    synth_idx = -1
    reparsed_segs = 0
    for idx in range(1, len(reparsed_root.items)):
        item = reparsed_root.items[idx]
        if item.is_list and item.head() == "segment":
            reparsed_segs += 1
            u = item.find("uuid")
            if u is not None and u.atom_at(1) == SYNTHETIC_SEG_UUID:
                synth_idx = idx

    synth_found = synth_idx > 0 and reparsed_segs == native["counts"]["segments"] + 1
    if synth_idx > 0:
        restored = apply_kicad_edits(with_synth, reparsed_root, remove_top_level_indices=(synth_idx,))
    else:
        restored = with_synth

    restored_sha = hashlib.sha256(restored.encode("utf-8")).hexdigest()
    restored_root = parse_kicad_sexpr(restored)
    restored_silk = _extract_silkscreen_hashes(restored, restored_root)

    orig_silk = native["silkscreen"]
    silk_preserved = (
        synth_silk["top_silkscreen_sha256"] == orig_silk["top_silkscreen_sha256"]
        and synth_silk["bottom_silkscreen_sha256"] == orig_silk["bottom_silkscreen_sha256"]
        and restored_silk == orig_silk
    )

    result = {
        "input_sha256": in_sha,
        "zero_edit_sha256": zero_sha,
        "zero_edit_byte_identical": zero_identical,
        "synthetic_segment_parsed": synth_found,
        "add_remove_sha256": restored_sha,
        "add_remove_byte_identical": restored == raw,
        "top_silkscreen_items": orig_silk["top_silkscreen_items"],
        "top_silkscreen_sha256": orig_silk["top_silkscreen_sha256"],
        "bottom_silkscreen_items": orig_silk["bottom_silkscreen_items"],
        "bottom_silkscreen_sha256": orig_silk["bottom_silkscreen_sha256"],
        "silkscreen_preserved": silk_preserved,
    }
    return result, restored


# ---------------------------------------------------------------------------
# Production C++ `src/kicad_pcb.cpp` cross-check via `kr_tests "[.kicad_pcb_dump]"`
# ---------------------------------------------------------------------------

# KiCad exports CUST 0 (0.0001 inch). Keep signed coordinates in integer
# nanometres until the comparison. The IPC Y axis points up.
IPC_STEP_NM = 2540


@dataclass(frozen=True)
class IpcPad:
    ref: str
    pin: str
    x_nm: int
    y_nm: int


def parse_ipcd356(text: str) -> list[IpcPad]:
    """Read KiCad's fixed columns. Keep unnamed and repeated pads."""
    records = text.splitlines()
    if [r.split() for r in records if r.startswith("P  UNITS")] != [["P", "UNITS", "CUST", "0"]]:
        raise ValueError("Expected one IPC-D-356 CUST 0 units record")
    if not records or records[-1].strip() != "999":
        raise ValueError("Missing IPC-D-356 end record")
    pads = []
    for number, line in enumerate(records[:-1], 1):
        if line.startswith(("P ", "C ")):
            continue
        if (line[:3] not in ("317", "327", "367")
                or not re.fullmatch(r"A[0-9]{2}X[+-][0-9]{6}Y[+-][0-9]{6}", line[38:57])):
            raise ValueError(f"Invalid IPC-D-356 record at line {number}")
        ref = line[20:26].rstrip()
        if ref == "VIA" and line[26:32] == "     M" and line.startswith("317"):
            continue
        pads.append(IpcPad(ref, line[27:31].rstrip(), int(line[42:49]) * IPC_STEP_NM,
                           -int(line[50:57]) * IPC_STEP_NM))
    return pads


def _ipc_export(cli: str, board: str, directory: str) -> list[IpcPad]:
    output = os.path.join(directory, "pads.d356")
    if os.path.exists(output):
        os.remove(output)
    proc = _run_cmd([cli, "pcb", "export", "ipcd356", "-o", output, board])
    if proc.returncode or not os.path.isfile(output):
        raise RuntimeError(f"IPC-D-356 export failed for {board}: {proc.stderr or proc.stdout}")
    with open(output, encoding="utf-8") as f:
        return parse_ipcd356(f.read())


def _ipc_samples(cli: str, board: str, raw: str, root: SExprNode, directory: str):
    setup = root.find("setup")
    if setup is None:
        raise ValueError("Missing KiCad setup for IPC-D-356")
    origin = setup.find("aux_axis_origin")
    if origin:
        ox, oy = (round(float(origin.atom_at(i)) * 1_000_000) for i in (1, 2))
        start, end = origin.byte_start, origin.byte_end
    else:
        ox = oy = 0
        start = end = setup.byte_end - 1

    # KiCad omits mask-only and paste-only pads. For the supplemental
    # exports add copper to those pads only. Do not change any placement.
    inserts = []
    for fp in root.items:
        if fp.head() in ("footprint", "module"):
            for pad in fp.find_all("pad"):
                layers = pad.find("layers")
                if layers and not any(layer.atom.endswith(".Cu") for layer in layers.items):
                    inserts.append(layers.byte_end - 1)

    # Four origins split each 2540 nm rounding cell into 635 nm intervals.
    # The first export uses the source file. All edits go to temporary files.
    copy = os.path.join(directory, "probe.kicad_pcb")
    for shift in range(0, IPC_STEP_NM, IPC_STEP_NM // 4):
        x, y = ox + shift, oy + shift
        field = f"(aux_axis_origin {x / 1e6:.6f} {y / 1e6:.6f})"

        def export_copy(positions):
            parts = []
            last = 0
            for left, right, value in sorted([(start, end, field)] + positions):
                parts.extend((raw[last:left], value))
                last = right
            parts.append(raw[last:])
            with open(copy, "w", encoding="utf-8", newline="") as f:
                f.writelines(parts)
            return _ipc_export(cli, copy, directory)

        copper = export_copy([]) if shift else _ipc_export(cli, board, directory)
        yield x, y, False, copper
        if inserts:
            # Subtract the normal export with multiplicity. This prevents
            # the extra pads from hiding a missing original record.
            extra = Counter(export_copy([(pos, pos, ' "F.Cu"') for pos in inserts]))
            extra.subtract(copper)
            for record, count in extra.items():
                if count < 0:
                    raise ValueError(f"{record.ref}-{record.pin}: lost IPC pad in supplemental export")
            yield x, y, True, extra.elements()


def compare_ipc_pads(pads: list[dict[str, Any]], samples) -> dict[str, Any]:
    """Bound the distance to every point in the intersected rounding cells."""
    bounds = [[-math.inf, math.inf, -math.inf, math.inf] for _ in pads]
    supplemental = sum(not p["copper_layers"] for p in pads)
    result = {"checked": True, "parity_ok": False, "pads_checked": 0,
              "supplemental_pads": supplemental, "first_mismatch": None}
    half = IPC_STEP_NM // 2
    for ox, oy, technical, records in samples:
        groups = defaultdict(Counter)
        for r in records:
            groups[r.ref, r.pin][ox + r.x_nm, oy + r.y_nm] += 1
        for p, box in zip(pads, bounds):
            if technical != (not p["copper_layers"]):
                continue
            # The export can truncate names. Consume each location once,
            # including coincident pads and repeated or blank pin numbers.
            choices = groups[p["ref"][:6], p["pad"][:4]]
            if not any(choices.values()):
                result["first_mismatch"] = f"{p['ref']}-{p['pad']}: missing IPC pad"
                return result
            if box[0] == -math.inf:
                x, y = p["x_um"] * 1000, p["y_um"] * 1000
                a, b = min((q for q in choices if choices[q]),
                           key=lambda q: (math.hypot(q[0] - x, q[1] - y), q))
            else:
                # The earlier cell must identify one distinct location in
                # this export. Include consumed locations. Otherwise two
                # nearby pins can exchange axes when the origin changes.
                matches = [(a, b) for a, b in choices
                           if box[0] - half <= a <= box[1] + half
                           and box[2] - half <= b <= box[3] + half]
                if len(matches) != 1 or not choices[matches[0]]:
                    reason = "ambiguous" if len(matches) > 1 else "inconsistent"
                    result["first_mismatch"] = f"{p['ref']}-{p['pad']}: {reason} IPC pad"
                    return result
                a, b = matches[0]
            choices[a, b] -= 1
            box[0] = max(box[0], a - half)
            box[1] = min(box[1], a + half)
            box[2] = max(box[2], b - half)
            box[3] = min(box[3], b + half)
        for (ref, pin), unused in groups.items():
            if any(unused.values()):
                result["first_mismatch"] = f"{ref}-{pin}: extra IPC pad"
                return result

    worst = 0.0
    for p, (left, right, top, bottom) in zip(pads, bounds):
        x, y = p["x_um"] * 1000, p["y_um"] * 1000
        # The C++ dump writes three decimal places in micrometres.
        # Allow half a nanometre on each axis for that rounding.
        distance = math.hypot(max(abs(x - left), abs(x - right)) + 0.5,
                              max(abs(y - top), abs(y - bottom)) + 0.5)
        if not math.isfinite(distance) or distance > 1000:
            result["first_mismatch"] = (
                f"{p['ref']}-{p['pad']}: native ({x:.0f}, {y:.0f}) nm, "
                f"IPC X [{left}, {right}] Y [{top}, {bottom}] nm")
            return result
        worst = max(worst, distance)
        result["pads_checked"] += 1
    result.update(parity_ok=True, max_bound_nm=math.ceil(worst))
    return result


def cross_check_cpp_parser(
    kr_tests_exe: str,
    pcb_path: str,
    native: dict[str, Any],
    workdir: str,
    board_name: str,
    ipc_samples=None,
) -> dict[str, Any]:
    out_json = os.path.join(workdir, board_name + ".cpp_native.json")
    if os.path.exists(out_json):
        os.remove(out_json)
    env = dict(os.environ, KR_DUMP_PCB_IN=pcb_path, KR_DUMP_PCB_OUT=out_json)
    proc = _run_cmd([kr_tests_exe, "[.kicad_pcb_dump]"], timeout=120.0, env=env)
    if proc.returncode != 0 or not os.path.isfile(out_json):
        raise RuntimeError(
            f"C++ kr_tests [.kicad_pcb_dump] failed (rc={proc.returncode}): {proc.stderr.strip() or proc.stdout.strip()}"
        )
    with open(out_json, encoding="utf-8") as f:
        cpp = json.load(f)

    mismatches: list[str] = []
    if cpp["format_version"] != native["format_version"]:
        mismatches.append(f"format_version: cpp={cpp['format_version']} py={native['format_version']}")
    if cpp["uses_named_nets"] != native["uses_named_nets"]:
        mismatches.append(f"uses_named_nets: cpp={cpp['uses_named_nets']} py={native['uses_named_nets']}")
    if cpp["copper_layers"] != native["copper_layers"]:
        mismatches.append(f"copper_layers: cpp={cpp['copper_layers']} py={native['copper_layers']}")
    if not cpp["zero_edit_byte_identical"]:
        mismatches.append("cpp zero_edit_byte_identical=False")
    if not cpp["add_remove_byte_identical"]:
        mismatches.append("cpp add_remove_byte_identical=False")
    supported = cpp.get("supported_features") or {}
    routed_arcs_supported = bool(supported.get("routed_arcs", False))
    custom_prims_supported = bool(supported.get("custom_pad_primitives", False))
    unchecked_features: list[str] = []

    for k in ("footprints", "segments", "vias"):
        if cpp["counts"][k] != native["counts"][k]:
            mismatches.append(f"counts.{k}: cpp={cpp['counts'][k]} py={native['counts'][k]}")
    native_arcs = native["counts"]["arcs"]
    routed_arcs_checked = routed_arcs_supported or native_arcs == 0
    if routed_arcs_supported:
        if cpp["counts"].get("arcs", 0) != native_arcs:
            mismatches.append(f"counts.arcs: cpp={cpp['counts'].get('arcs', 0)} py={native_arcs}")
    elif native_arcs > 0:
        unchecked_features.append(f"routed_arcs ({native_arcs} native)")

    native_zones = native["counts"]["pour_zones"] + native["counts"]["keepout_zones"]
    if cpp["counts"]["zones"] != native_zones:
        mismatches.append(f"counts.zones: cpp={cpp['counts']['zones']} py={native_zones}")

    cpp_pads = cpp["pads"]
    py_pads = native["_pads"]
    max_pad_delta_um = 0.0
    pad_geom_checked = False
    custom_prims_unchecked = 0
    if len(cpp_pads) != len(py_pads):
        mismatches.append(f"pad count: cpp={len(cpp_pads)} py={len(py_pads)}")
    else:
        for cp, pp in zip(cpp_pads, py_pads):
            if cp["ref"] != pp["ref"] or cp["pad"] != pp["pad_number"] or cp["net"] != pp["net_name"] or cp["locked"] != pp["locked"]:
                mismatches.append(f"pad meta mismatch: cpp={cp} py=({pp['ref']},{pp['pad_number']},{pp['net_name']},{pp['locked']})")
                if len(mismatches) >= 10:
                    break
                continue
            d = math.hypot(cp["x_um"] - pp["x_um"], cp["y_um"] - pp["y_um"])
            if d > max_pad_delta_um:
                max_pad_delta_um = d
            if d > 0.5:
                mismatches.append(f"pad pos mismatch on {cp['ref']}-{cp['pad']}: delta={d:.3f}um")
                if len(mismatches) >= 10:
                    break
                continue
            if "copper_bbox_um" in cp:
                pad_geom_checked = True
                if cp.get("pad_shape") != pp["pad_shape"]:
                    mismatches.append(f"pad shape mismatch on {cp['ref']}-{cp['pad']}: cpp={cp.get('pad_shape')} py={pp['pad_shape']}")
                elif set(cp.get("copper_layers") or ()) != set(pp["copper_layers"]):
                    mismatches.append(f"pad layers mismatch on {cp['ref']}-{cp['pad']}: cpp={cp.get('copper_layers')} py={pp['copper_layers']}")
                elif abs(cp.get("size_x_um", 0.0) - pp["size_x_um"]) > 1.0 or abs(cp.get("size_y_um", 0.0) - pp["size_y_um"]) > 1.0:
                    mismatches.append(f"pad size mismatch on {cp['ref']}-{cp['pad']}")
                else:
                    cb = cp["copper_bbox_um"]
                    px_c = pp.get("copper_x_um", pp["x_um"])
                    py_c = pp.get("copper_y_um", pp["y_um"])
                    if pp["pad_shape"] == "custom" and pp["custom_primitives"] and not custom_prims_supported:
                        custom_prims_unchecked += 1
                        exp_b = _pad_world_bbox_um(px_c, py_c, pp["size_x_um"], pp["size_y_um"], pp["rot_deg"], "rect")
                    elif pp["pad_shape"] == "roundrect":
                        exp_b = _pad_world_bbox_um(px_c, py_c, pp["size_x_um"], pp["size_y_um"], pp["rot_deg"], "rect")
                    else:
                        exp_b = pp["bbox"]
                    if max(abs(cb[i] - exp_b[i]) for i in range(4)) > 2.0:
                        mismatches.append(f"pad copper bbox mismatch on {cp['ref']}-{cp['pad']}: cpp={cb} py={[round(v, 3) for v in exp_b]}")
                if len(mismatches) >= 10:
                    break

    custom_prims_checked = custom_prims_supported or custom_prims_unchecked == 0
    if custom_prims_unchecked > 0:
        unchecked_features.append(f"custom_pad_primitives ({custom_prims_unchecked} native)")

    ipc = {}
    if ipc_samples is not None:
        ipc = compare_ipc_pads(cpp_pads, ipc_samples)
        if not ipc["parity_ok"]:
            mismatches.append(ipc["first_mismatch"])

    return {
        **({"ipcd356": ipc} if ipc else {}),
        "checked": True,
        "cpp_zero_edit_byte_identical": cpp["zero_edit_byte_identical"],
        "cpp_add_remove_byte_identical": cpp["add_remove_byte_identical"],
        "pads_checked": len(cpp_pads),
        "pad_geometry_checked": pad_geom_checked,
        "routed_arcs_checked": routed_arcs_checked,
        "custom_pad_primitives_checked": custom_prims_checked,
        "unchecked_production_features": unchecked_features,
        "max_pad_delta_um": round(max_pad_delta_um, 4),
        "mismatches": mismatches,
        "parity_ok": not mismatches,
    }


# ---------------------------------------------------------------------------
# KiCad 10.0.8 DRC Parity (`kicad-cli pcb drc --all-track-errors --format json`)
# ---------------------------------------------------------------------------

def _copy_companion_rules(src_pcb: str, dst_pcb: str) -> None:
    """Copy `.kicad_pro`/`.kicad_dru` next to `dst_pcb`, removing stale companions when absent."""
    src_stem = os.path.splitext(src_pcb)[0]
    dst_stem = os.path.splitext(dst_pcb)[0]
    for ext in (".kicad_pro", ".kicad_dru"):
        src = src_stem + ext
        dst = dst_stem + ext
        if os.path.isfile(src):
            shutil.copyfile(src, dst)
        elif os.path.exists(dst):
            os.remove(dst)


def summarize_drc_json(drc_data: dict[str, Any]) -> dict[str, Any]:
    violations = drc_data.get("violations") or []
    unconnected = drc_data.get("unconnected_items") or []
    by_type: Counter[str] = Counter()
    errors = 0
    warnings = 0
    for v in violations:
        vtype = str(v.get("type", ""))
        by_type[vtype] += 1
        sev = str(v.get("severity", "")).lower()
        if sev == "error":
            errors += 1
        elif sev == "warning":
            warnings += 1
    return {
        "violations_total": len(violations),
        "errors": errors,
        "warnings": warnings,
        "unconnected_count": _noswig().open_count(unconnected),
        "violation_types": dict(sorted(by_type.items())),
    }


def run_kicad_drc(kicad_cli: str, pcb_path: str, out_json_path: str) -> dict[str, Any]:
    if os.path.exists(out_json_path):
        os.remove(out_json_path)
    proc = _run_cmd([
        kicad_cli,
        "pcb",
        "drc",
        "--all-track-errors",
        "--severity-all",
        "--format",
        "json",
        "--output",
        out_json_path,
        pcb_path,
    ])
    if proc.returncode != 0:
        raise RuntimeError(f"kicad-cli drc failed (rc={proc.returncode}): {proc.stderr.strip() or proc.stdout.strip()}")
    if not os.path.isfile(out_json_path):
        raise RuntimeError(f"kicad-cli drc produced no JSON (rc={proc.returncode}): {proc.stderr.strip()}")
    with open(out_json_path, encoding="utf-8") as f:
        summary = summarize_drc_json(json.load(f))
    if summary["unconnected_count"] is None:  # KiCad can have cut its list short: count the copper of the board
        ns = _noswig()
        with open(pcb_path, encoding="utf-8") as f:
            summary["unconnected_count"] = ns.opens_past_cap(ns.parse_board(f.read(), board_path=pcb_path))
    return summary


def _noswig():
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import kicad_noswig  # noqa: imported lazily
    return kicad_noswig


def check_drc_parity(
    kicad_cli: str,
    src_pcb: str,
    restored_text: str,
    workdir: str,
    board_name: str,
) -> dict[str, Any]:
    orig_dir = os.path.join(workdir, board_name + "_orig")
    rt_dir = os.path.join(workdir, board_name + "_rt")
    os.makedirs(orig_dir, exist_ok=True)
    os.makedirs(rt_dir, exist_ok=True)
    orig_copy = os.path.join(orig_dir, board_name + ".kicad_pcb")
    rt_copy = os.path.join(rt_dir, board_name + ".kicad_pcb")
    shutil.copyfile(src_pcb, orig_copy)
    _copy_companion_rules(src_pcb, orig_copy)
    with open(rt_copy, "w", encoding="utf-8", newline="") as f:
        f.write(restored_text)
    _copy_companion_rules(src_pcb, rt_copy)

    orig_drc = run_kicad_drc(kicad_cli, orig_copy, os.path.join(orig_dir, "drc.json"))
    rt_drc = run_kicad_drc(kicad_cli, rt_copy, os.path.join(rt_dir, "drc.json"))
    parity_ok = orig_drc == rt_drc
    return {
        "checked": True,
        "original": orig_drc,
        "roundtrip": rt_drc,
        "parity_ok": parity_ok,
    }


def check_schematic_parity_roundtrip(
    kicad_cli: Optional[str],
    src_pcb: str,
    restored_text: str,
    workdir: str,
    board_name: str,
    *,
    max_schematic_version: Optional[int] = None,
) -> dict[str, Any]:
    noswig = _noswig()
    max_ver = (
        noswig.KICAD10_MAX_SCHEMATIC_VERSION
        if max_schematic_version is None
        else max_schematic_version
    )
    schema = noswig.inspect_schematic_schema(src_pcb, max_schema_version=max_ver)
    if not schema["present"]:
        return {
            "active": True,
            "checked": False,
            "status": "no_schematic",
            "refusal_code": None,
            "parity_ok": True,
            "roundtrip_preserved": True,
            "detail": "",
            "schema": schema,
        }
    if schema["refusal_code"] == noswig.SCHEMATIC_SCHEMA_MISMATCH_CODE:
        return {
            "active": True,
            "checked": False,
            "status": "refused",
            "refusal_code": noswig.SCHEMATIC_SCHEMA_MISMATCH_CODE,
            "parity_ok": False,
            "roundtrip_preserved": False,
            "detail": schema["detail"],
            "schema": schema,
        }
    if not kicad_cli:
        raise RuntimeError("kicad-cli not found for --schematic-parity check")

    orig_dir = os.path.join(workdir, board_name + "_sch_orig")
    rt_dir = os.path.join(workdir, board_name + "_sch_rt")
    os.makedirs(orig_dir, exist_ok=True)
    os.makedirs(rt_dir, exist_ok=True)
    orig_copy = os.path.join(orig_dir, board_name + ".kicad_pcb")
    rt_copy = os.path.join(rt_dir, board_name + ".kicad_pcb")
    shutil.copyfile(src_pcb, orig_copy)
    _copy_companion_rules(src_pcb, orig_copy)
    noswig.copy_companion_schematics(src_pcb, orig_copy)
    with open(rt_copy, "w", encoding="utf-8", newline="") as f:
        f.write(restored_text)
    _copy_companion_rules(src_pcb, rt_copy)
    noswig.copy_companion_schematics(src_pcb, rt_copy)

    orig_sp = noswig.run_schematic_parity(
        orig_copy,
        os.path.join(orig_dir, "sch_drc.json"),
        kicad_cli=kicad_cli,
        max_schema_version=max_ver,
    )
    rt_sp = noswig.run_schematic_parity(
        rt_copy,
        os.path.join(rt_dir, "sch_drc.json"),
        kicad_cli=kicad_cli,
        max_schema_version=max_ver,
    )
    refusal = orig_sp["refusal_code"] or rt_sp["refusal_code"]
    roundtrip_preserved = (
        orig_sp["parity_violations"] == rt_sp["parity_violations"]
        and orig_sp["parity_types"] == rt_sp["parity_types"]
    )
    parity_ok = (
        refusal is None
        and roundtrip_preserved
        and orig_sp["net_conflict_count"] == 0
        and rt_sp["net_conflict_count"] == 0
    )
    status = "refused" if refusal else ("passed" if parity_ok else "failed")
    return {
        "active": True,
        "checked": bool(orig_sp["checked"] and rt_sp["checked"]),
        "status": status,
        "refusal_code": refusal,
        "parity_ok": parity_ok,
        "roundtrip_preserved": roundtrip_preserved,
        "original": {
            "parity_violations": orig_sp["parity_violations"],
            "net_conflict_count": orig_sp["net_conflict_count"],
            "parity_types": orig_sp["parity_types"],
            "violations": orig_sp["violations"],
        },
        "roundtrip": {
            "parity_violations": rt_sp["parity_violations"],
            "net_conflict_count": rt_sp["net_conflict_count"],
            "parity_types": rt_sp["parity_types"],
            "violations": rt_sp["violations"],
        },
        "detail": orig_sp["detail"] or rt_sp["detail"],
        "schema": schema,
    }


# ---------------------------------------------------------------------------
# Pure-Python Specctra DSN parser & Native-vs-DSN parity comparator
# ---------------------------------------------------------------------------

def parse_dsn_sexpr(text: str) -> list[Any]:
    """Parse Specctra DSN mirroring `src/sexpr.cpp` (string_quote, unescaped quotes, REF-PIN)."""
    n = len(text)
    pos = 0
    quote = '"'
    ws = " \t\r\n\f\v"

    def skip_ws() -> None:
        nonlocal pos
        while pos < n and text[pos] in ws:
            pos += 1

    def at_end(p: int) -> bool:
        return p >= n or text[p] in ws or text[p] in "()"

    def closing_pin_quote(open_p: int) -> int:
        p = open_p + 1
        while p < n and text[p] != "\n":
            if text[p] == quote:
                return p if at_end(p + 1) else -1
            p += 1
        return -1

    def read_pin_suffix() -> str:
        nonlocal pos
        if pos < n and text[pos] == quote:
            close = closing_pin_quote(pos)
            if close != -1:
                val = text[pos + 1:close]
                pos = close + 1
                return val
        start = pos
        while not at_end(pos):
            pos += 1
        return text[start:pos]

    skip_ws()
    if pos >= n or text[pos] != "(":
        raise ValueError("expected '(' at start of Specctra DSN")

    stack: list[list[Any]] = []
    root: Optional[list[Any]] = None

    while True:
        skip_ws()
        if pos >= n:
            if stack:
                raise ValueError("unterminated list in Specctra DSN")
            break
        if not stack and root is not None:
            raise ValueError("unexpected trailing token after Specctra DSN root")
        c = text[pos]
        if c == "(":
            lst: list[Any] = []
            pos += 1
            if stack:
                stack[-1].append(lst)
            else:
                root = lst
            stack.append(lst)
        elif c == ")":
            if not stack:
                raise ValueError("unexpected ')' in Specctra DSN")
            pos += 1
            stack.pop()
        elif stack and len(stack[-1]) == 1 and stack[-1][0] == "string_quote":
            quote = c
            stack[-1].append(quote)
            pos += 1
        elif c == quote:
            pos += 1
            start = pos
            while pos < n and text[pos] != quote:
                pos += 1
            if pos >= n:
                raise ValueError("unterminated quoted string in Specctra DSN")
            val = text[start:pos]
            pos += 1
            if pos < n and text[pos] == "-":
                pos += 1
                stack[-1].append((val, read_pin_suffix()))
            else:
                stack[-1].append(val)
        else:
            start = pos
            pin_pair: Optional[tuple[str, str]] = None
            while not at_end(pos):
                if text[pos] == quote and pos > start and text[pos - 1] == "-":
                    close = closing_pin_quote(pos)
                    if close != -1:
                        ref = text[start:pos - 1]
                        pin_pair = (ref, read_pin_suffix())
                        break
                pos += 1
            if pin_pair is not None:
                stack[-1].append(pin_pair)
            else:
                stack[-1].append(text[start:pos])

    if root is None:
        raise ValueError("empty Specctra DSN")
    return root


def _unit_to_um(unit: str) -> float:
    u = unit.lower()
    if u == "um":
        return 1.0
    if u == "mm":
        return 1000.0
    if u == "cm":
        return 10000.0
    if u == "mil":
        return 25.4
    if u == "inch":
        return 25400.0
    return 1.0


def _split_dsn_pin_token(tok: Any, known_refs: set[str]) -> tuple[str, str]:
    if isinstance(tok, tuple):
        return tok[0], tok[1]
    s = str(tok)
    best_ref = ""
    for i, ch in enumerate(s):
        if ch == "-":
            cand = s[:i]
            if cand in known_refs and len(cand) > len(best_ref):
                best_ref = cand
    if best_ref:
        return best_ref, s[len(best_ref) + 1:]
    ref, _, pin = s.rpartition("-")
    return ref, pin


def _parse_dsn_padstack_shape(
    shape_node: list[Any], scale_um: float
) -> Optional[dict[str, Any]]:
    """Parse one `(circle|rect|path|polygon ...)` inside a DSN `(padstack (shape ...))`."""
    if not shape_node or not isinstance(shape_node, list):
        return None
    kind = str(shape_node[0])
    if kind == "circle" and len(shape_node) >= 3:
        try:
            layer = str(shape_node[1])
            dia = float(shape_node[2]) * scale_um
            cx = float(shape_node[3]) * scale_um if len(shape_node) >= 5 else 0.0
            cy = float(shape_node[4]) * scale_um if len(shape_node) >= 5 else 0.0
            r = dia * 0.5
            # Store centre + radius so rotation preserves exact circular diameter at any angle.
            return {"kind": "circle", "layer": layer, "diameter_um": dia, "local_pts": [(cx, cy)], "pad_r_um": r}
        except ValueError:
            return None
    if kind == "rect" and len(shape_node) >= 6:
        try:
            layer = str(shape_node[1])
            x0, y0, x1, y1 = [float(shape_node[i]) * scale_um for i in range(2, 6)]
            return {"kind": "rect", "layer": layer, "diameter_um": max(abs(x1 - x0), abs(y1 - y0)), "local_pts": [(x0, y0), (x1, y0), (x1, y1), (x0, y1)], "pad_r_um": 0.0}
        except ValueError:
            return None
    if kind in ("path", "polygon") and len(shape_node) >= 7:
        try:
            layer = str(shape_node[1])
            w = float(shape_node[2]) * scale_um
            coords = [float(v) * scale_um for v in shape_node[3:]]
            pts = [(coords[i], coords[i + 1]) for i in range(0, len(coords) - 1, 2)]
            if not pts:
                return None
            return {"kind": kind, "layer": layer, "diameter_um": w, "local_pts": pts, "pad_r_um": w * 0.5}
        except ValueError:
            return None
    return None


def _transform_padstack_world(
    ps_shapes: list[dict[str, Any]],
    dsn_copper_layers: list[str],
    px: float,
    py: float,
    back: bool,
    comp_rot: float,
    pin_lx: float,
    pin_ly: float,
    pin_rot: float,
) -> dict[str, Any]:
    """Transform a DSN padstack into per-layer KiCad Y-down world bboxes, copper layers, and shape kinds."""
    nl = len(dsn_copper_layers)
    layer_idx = {l: i for i, l in enumerate(dsn_copper_layers)}
    layers: list[str] = []
    kinds: set[str] = set()
    xs: list[float] = []
    ys: list[float] = []
    per_layer_shapes: dict[str, list[dict[str, Any]]] = defaultdict(list)
    per_layer_xs: dict[str, list[float]] = defaultdict(list)
    per_layer_ys: dict[str, list[float]] = defaultdict(list)

    for sh in ps_shapes:
        l_raw = sh["layer"]
        target_layers: list[str] = []
        if l_raw in ("signal", "pcb"):
            target_layers = list(dsn_copper_layers)
        elif l_raw in layer_idx:
            li = (nl - 1 - layer_idx[l_raw]) if back else layer_idx[l_raw]
            target_layers = [dsn_copper_layers[li]]
        else:
            target_layers = [l_raw]
        for lname in target_layers:
            if lname not in layers:
                layers.append(lname)
        kinds.add(sh["kind"])
        pr = sh["pad_r_um"]
        points = []
        sh_xs: list[float] = []
        sh_ys: list[float] = []
        for sx, sy in sh["local_pts"]:
            rx, ry = _dsn_rotate_point(sx, sy, pin_rot)
            lx = pin_lx + rx
            ly = pin_ly + ry
            mx = -lx if back else lx
            wx, wy = _dsn_rotate_point(mx, ly, comp_rot)
            kx = px + wx
            ky = -(py + wy)
            points.append((kx, ky))
            sh_xs.extend((kx - pr, kx + pr))
            sh_ys.extend((ky - pr, ky + pr))
        xs.extend(sh_xs)
        ys.extend(sh_ys)
        for lname in target_layers:
            per_layer_shapes[lname].append({"kind": sh["kind"], "points": points, "radius": pr})
            per_layer_xs[lname].extend(sh_xs)
            per_layer_ys[lname].extend(sh_ys)

    per_layer: dict[str, dict[str, Any]] = {}
    for lname in layers:
        lxs = per_layer_xs[lname]
        lys = per_layer_ys[lname]
        per_layer[lname] = {
            "kinds": sorted({sh["kind"] for sh in per_layer_shapes[lname]}),
            "shapes": per_layer_shapes[lname],
            "bbox": (min(lxs), min(lys), max(lxs), max(lys)) if lxs else None,
        }

    bbox = (min(xs), min(ys), max(xs), max(ys)) if xs else None
    return {
        "layers": layers,
        "kinds": sorted(kinds),
        "bbox": bbox,
        "per_layer": per_layer,
    }


def extract_dsn_summary(dsn_text: str) -> dict[str, Any]:
    """Extract layers, padstacks, placed pin geometry, nets, classes/rules, and wiring from DSN."""
    tree = parse_dsn_sexpr(dsn_text)
    if not tree or tree[0] != "pcb":
        raise ValueError("expected top-level (pcb ...) in Specctra DSN")

    coord_unit = "um"
    for item in tree[1:]:
        if isinstance(item, list) and len(item) >= 2 and item[0] == "resolution":
            coord_unit = str(item[1])
            break
    for item in tree[1:]:
        if isinstance(item, list) and len(item) >= 2 and item[0] == "unit":
            coord_unit = str(item[1])
            break
    scale_um = _unit_to_um(coord_unit)

    copper_layers: list[str] = []
    default_width_um: Optional[float] = None
    default_clearance_um: Optional[float] = None
    images: dict[str, list[tuple[str, str, float, float, float]]] = {}
    padstacks: dict[str, list[dict[str, Any]]] = {}
    placements: list[tuple[str, str, float, float, bool, float]] = []
    known_refs: set[str] = set()
    classes: list[dict[str, Any]] = []
    nets: dict[str, list[dict[str, Any]]] = {}
    wire_segments: list[dict[str, Any]] = []
    wiring_vias: list[dict[str, Any]] = []

    for sec in tree[1:]:
        if not isinstance(sec, list) or not sec:
            continue
        sh = sec[0]
        if sh == "structure":
            for item in sec[1:]:
                if not isinstance(item, list) or not item:
                    continue
                if item[0] == "layer" and len(item) >= 2:
                    copper_layers.append(str(item[1]))
                elif item[0] == "rule":
                    for r in item[1:]:
                        if isinstance(r, list) and len(r) >= 2:
                            try:
                                if r[0] == "width":
                                    default_width_um = round(float(r[1]) * scale_um, 3)
                                elif r[0] == "clearance" and len(r) == 2 and default_clearance_um is None:
                                    default_clearance_um = round(float(r[1]) * scale_um, 3)
                            except ValueError:
                                pass
        elif sh == "library":
            for item in sec[1:]:
                if not isinstance(item, list) or len(item) < 2:
                    continue
                if item[0] == "image":
                    img_name = str(item[1])
                    pins: list[tuple[str, str, float, float, float]] = []
                    for sub in item[2:]:
                        if isinstance(sub, list) and sub and sub[0] == "pin":
                            pin_rot = 0.0
                            atoms: list[str] = []
                            for p_el in sub[1:]:
                                if isinstance(p_el, list):
                                    if p_el and p_el[0] == "rotate" and len(p_el) >= 2:
                                        try:
                                            pin_rot = float(p_el[1])
                                        except ValueError:
                                            pass
                                else:
                                    atoms.append(str(p_el))
                            if len(atoms) >= 4:
                                try:
                                    pins.append((atoms[0], atoms[1], float(atoms[2]) * scale_um, float(atoms[3]) * scale_um, pin_rot))
                                except ValueError:
                                    pass
                    images[img_name] = pins
                elif item[0] == "padstack":
                    ps_name = str(item[1])
                    ps_shapes: list[dict[str, Any]] = []
                    for sub in item[2:]:
                        if isinstance(sub, list) and len(sub) >= 2 and sub[0] == "shape" and isinstance(sub[1], list):
                            parsed = _parse_dsn_padstack_shape(sub[1], scale_um)
                            if parsed is not None:
                                ps_shapes.append(parsed)
                    padstacks[ps_name] = ps_shapes
        elif sh == "placement":
            for comp in sec[1:]:
                if isinstance(comp, list) and len(comp) >= 2 and comp[0] == "component":
                    img_name = str(comp[1])
                    for pl in comp[2:]:
                        if isinstance(pl, list) and pl and pl[0] == "place":
                            atoms = [a for a in pl[1:] if not isinstance(a, list)]
                            if len(atoms) >= 3:
                                ref = str(atoms[0])
                                known_refs.add(ref)
                                try:
                                    px = float(atoms[1]) * scale_um
                                    py = float(atoms[2]) * scale_um
                                    back = len(atoms) > 3 and str(atoms[3]) == "back"
                                    rot = float(atoms[4]) if len(atoms) > 4 else 0.0
                                    placements.append((img_name, ref, px, py, back, rot))
                                except ValueError:
                                    pass
        elif sh == "network":
            for item in sec[1:]:
                if not isinstance(item, list) or not item:
                    continue
                if item[0] == "net" and len(item) >= 2:
                    net_name = str(item[1])
                    pin_list: list[dict[str, Any]] = []
                    for sub in item[2:]:
                        if isinstance(sub, list) and sub and sub[0] == "pins":
                            for tok in sub[1:]:
                                ref, raw_pin = _split_dsn_pin_token(tok, known_refs)
                                pin_list.append({"ref": ref, "raw_pin": raw_pin})
                    nets[net_name] = pin_list
                elif item[0] == "class" and len(item) >= 2:
                    cname = str(item[1])
                    cw: Optional[float] = None
                    cc: Optional[float] = None
                    class_nets: list[str] = []
                    for sub in item[2:]:
                        if isinstance(sub, list):
                            if sub and sub[0] == "rule":
                                for r in sub[1:]:
                                    if isinstance(r, list) and len(r) >= 2:
                                        try:
                                            if r[0] == "width":
                                                cw = round(float(r[1]) * scale_um, 3)
                                            elif r[0] == "clearance" and len(r) == 2 and cc is None:
                                                cc = round(float(r[1]) * scale_um, 3)
                                        except ValueError:
                                            pass
                        else:
                            class_nets.append(str(sub))
                    classes.append({"name": cname, "nets": class_nets, "width_um": cw, "clearance_um": cc})
        elif sh == "wiring":
            for item in sec[1:]:
                if not isinstance(item, list) or not item:
                    continue
                if item[0] == "wire":
                    wnet = ""
                    for sub in item[1:]:
                        if isinstance(sub, list) and len(sub) >= 2 and sub[0] == "net":
                            wnet = str(sub[1])
                    for sub in item[1:]:
                        if isinstance(sub, list) and len(sub) >= 7 and sub[0] == "path":
                            wlayer = str(sub[1])
                            try:
                                wwidth = round(float(sub[2]) * scale_um, 3)
                                coords = [float(v) * scale_um for v in sub[3:]]
                            except ValueError:
                                continue
                            pts = [(coords[i], -coords[i + 1]) for i in range(0, len(coords) - 1, 2)]
                            for k in range(len(pts) - 1):
                                wire_segments.append({
                                    "x0_um": round(pts[k][0], 3),
                                    "y0_um": round(pts[k][1], 3),
                                    "x1_um": round(pts[k + 1][0], 3),
                                    "y1_um": round(pts[k + 1][1], 3),
                                    "width_um": wwidth,
                                    "layer": wlayer,
                                    "net": wnet,
                                })
                elif item[0] == "via":
                    atoms = [str(a) for a in item[1:] if not isinstance(a, list)]
                    vnet = ""
                    for sub in item[1:]:
                        if isinstance(sub, list) and len(sub) >= 2 and sub[0] == "net":
                            vnet = str(sub[1])
                    if len(atoms) >= 3:
                        try:
                            ps_name = atoms[0]
                            vx = float(atoms[1]) * scale_um
                            vy = -float(atoms[2]) * scale_um
                            copper = _transform_padstack_world(
                                padstacks.get(ps_name, []), copper_layers, vx, -vy, False, 0, 0, 0, 0
                            )
                            # KiCad encodes the drill in Via[top-bottom]_diameter:drill_unit.
                            drill = re.search(r":([+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?)_(um|mm|cm|mil|inch)$",
                                              ps_name, re.I)
                            wiring_vias.append({
                                "x_um": round(vx, 3),
                                "y_um": round(vy, 3),
                                "net": vnet,
                                "padstack": ps_name,
                                "per_layer": copper["per_layer"],
                                "drill_um": float(drill[1]) * _unit_to_um(drill[2]) if drill else None,
                                "span_layers": copper["layers"] or None,
                            })
                        except ValueError:
                            pass

    # Compute placed pin world coordinates AND padstack geometry in KiCad Y-down frame
    pin_placements: dict[tuple[str, str], list[dict[str, Any]]] = defaultdict(list)
    any_padstack_resolved = False
    for img_name, ref, px, py, back, rot in placements:
        for ps_name, pin_id, lx, ly, pin_rot in images.get(img_name, ()):
            mx = -lx if back else lx
            rx, ry = _dsn_rotate_point(mx, ly, rot)
            wx, wy = round(px + rx, 3), round(-(py + ry), 3)
            geom = None
            if ps_name in padstacks and padstacks[ps_name]:
                any_padstack_resolved = True
                geom = _transform_padstack_world(
                    padstacks[ps_name], copper_layers, px, py, back, rot, lx, ly, pin_rot
                )
            pin_placements[(ref, pin_id)].append({"x_um": wx, "y_um": wy, "padstack": ps_name, "geom": geom})

    classes.sort(key=lambda c: c["name"])
    return {
        "copper_layers": copper_layers,
        "default_width_um": default_width_um,
        "default_clearance_um": default_clearance_um,
        "classes": classes,
        "nets": nets,
        "pin_placements": dict(pin_placements),
        "has_library_geometry": bool(images and placements),
        "has_padstack_geometry": any_padstack_resolved,
        "pins_total": sum(len(v) for v in nets.values()),
        "wire_segments": wire_segments,
        "wiring_vias": wiring_vias,
    }


def _dsn_net_name(native_net: str) -> str:
    return native_net.replace('"', "''")


def _dsn_to_canonical_layer_map(native: dict[str, Any], dsn: dict[str, Any]) -> dict[str, str]:
    mapping: dict[str, str] = {}
    for c in native["copper_layers"]:
        mapping[c] = c
    for c, alias in zip(native["copper_layers"], native["copper_layer_dsn_names"]):
        mapping[alias] = c
    if len(native["copper_layers"]) == len(dsn["copper_layers"]):
        for c, dl in zip(native["copper_layers"], dsn["copper_layers"]):
            mapping.setdefault(dl, c)
    return mapping


def _match_records_by_pos(
    nat_items: list[dict[str, Any]], dsn_items: list[dict[str, Any]]
) -> list[tuple[dict[str, Any], dict[str, Any], float]]:
    """Greedy nearest-neighbor pairing between two equal-length lists of dicts with `x_um`/`y_um`."""
    remaining = list(dsn_items)
    pairs: list[tuple[dict[str, Any], dict[str, Any], float]] = []
    for na in nat_items:
        best_idx = 0
        best_d = float("inf")
        for idx, db in enumerate(remaining):
            d = math.hypot(na["x_um"] - db["x_um"], na["y_um"] - db["y_um"])
            if d < best_d:
                best_d = d
                best_idx = idx
        pairs.append((na, remaining.pop(best_idx), best_d))
    return pairs


def _shape_compatible(nat_shape: str, nat_sx: float, nat_sy: float, dsn_kinds: list[str]) -> bool:
    if not dsn_kinds:
        return True
    if nat_shape == "circle":
        # A circle pad exports as DSN `circle` (never a sharp `rect`).
        return "circle" in dsn_kinds
    if nat_shape == "rect":
        # Non-square/square rect exports as `rect` or `polygon` (never `circle`).
        return "rect" in dsn_kinds or "polygon" in dsn_kinds
    if nat_shape == "oval":
        if abs(nat_sx - nat_sy) <= 5.0:
            return "circle" in dsn_kinds or "path" in dsn_kinds or "polygon" in dsn_kinds
        return "path" in dsn_kinds or "polygon" in dsn_kinds or "rect" in dsn_kinds
    if nat_shape in ("roundrect", "trapezoid", "custom"):
        return any(k in dsn_kinds for k in ("polygon", "rect", "path", "circle"))
    return True


def _placed_outline_matches(pad: dict[str, Any], shapes: list[dict[str, Any]]) -> Optional[bool]:
    """Compare the placed copper boundary. None means that the outline is unsupported."""
    kind = pad["pad_shape"]
    if len(shapes) != 1 or kind not in ("rect", "roundrect", "oval", "circle"):
        return None
    shape = shapes[0]
    hx, hy = pad["size_x_um"] / 2, pad["size_y_um"] / 2
    pts = [_world_to_pad_local(x, y, pad) for x, y in shape["points"]]
    # Limit the boundary tolerance to 5% of the smaller pad dimension on small pads.
    tol = min(PAD_SIZE_TOL_UM, 0.1 * min(hx, hy))
    if shape["kind"] == "circle":
        # A circle has a unique outline for a given center and diameter.
        return kind == "circle" or (kind == "oval" and abs(hx - hy) <= tol)
    ix, iy, r = _pad_inner_box_and_radius(pad)
    if kind == "oval":
        r = min(hx, hy)
        ix, iy = hx - r, hy - r
    if shape["kind"] == "path":
        if kind != "oval" or len(pts) != 2:
            return None
        ends = [(-ix, -iy), (ix, iy)]
        return (abs(shape["radius"] - r) <= tol and
                any(all(math.dist(a, b) <= tol for a, b in zip(order, ends)) for order in (pts, pts[::-1])))
    if shape["radius"] != 0:
        return None
    if not _point_in_polygon(0, 0, pts):
        return False

    # The native shape is convex. Every vertex must lie inside its outer tolerance
    # boundary. No edge can cross the inner boundary, even between valid vertices.
    inset = max(0.0, tol - r)
    for i, (x, y) in enumerate(pts):
        if math.hypot(max(0, abs(x) - ix), max(0, abs(y) - iy)) > r + tol:
            return False
        d = _dist_segment_to_aabb(pts[i - 1], (x, y), ix - inset, iy - inset)
        if d <= max(0.0, r - tol):
            return False
    return True


def _track_covered(track: dict[str, Any], candidates: list[dict[str, Any]]) -> bool:
    """Project equal-width copper onto the track and check the union of its intervals."""
    x, y = track["x0_um"], track["y0_um"]
    dx, dy = track["x1_um"] - x, track["y1_um"] - y
    length = math.hypot(dx, dy)
    ux, uy = (dx / length, dy / length) if length else (0, 0)
    intervals = []
    for s in candidates:
        if abs(track["width_um"] - s["width_um"]) > WIRE_WIDTH_TOL_UM:
            continue
        tol = WIRE_ARC_TOL_UM if track.get("arc") or s.get("arc") else WIRE_POS_TOL_UM
        # A sub-micron track can round to a single DSN point (StickHub).
        if length <= 1.0:
            if all(_dist_point_segment(px, py, s["x0_um"], s["y0_um"], s["x1_um"], s["y1_um"]) <= tol
                   for px, py in ((x, y), (x + dx, y + dy))):
                return True
            continue
        ax, ay = s["x0_um"] - x, s["y0_um"] - y
        bx, by = s["x1_um"] - x, s["y1_um"] - y
        # Clip each candidate to the strip around the track before projection.
        h0, h1 = ay * ux - ax * uy, by * ux - bx * uy
        if min(h0, h1) > tol or max(h0, h1) < -tol:
            continue
        a, b = ax * ux + ay * uy, bx * ux + by * uy
        if abs(h0) > tol or abs(h1) > tol:
            slope = (b - a) / (h1 - h0)
            a += (max(-tol, min(tol, h0)) - h0) * slope
            b += (max(-tol, min(tol, h1)) - h1) * slope
        if a > b:
            a, b = b, a
        if a < b and a < length and b > 0:
            # Only the endpoints can use the full placement tolerance. Interior
            # joins must meet to within one micron of DSN coordinate precision.
            intervals.append((0.0 if a <= tol else a, length if b >= length - tol else b))
    end = 0.0
    for start, stop in sorted(intervals):
        if start > end + 1.0:
            break
        end = max(end, stop)
        if end >= length:
            return True
    return False


def _arc_chords(arc: dict[str, Any]) -> list[dict[str, Any]]:
    # Keep the maximum chord error below the straight-track tolerance.
    params = _arc_circle_params(*arc["pts_um"])
    steps = 16
    if params:
        _, _, radius, _, sweep = params
        steps = max(steps, math.ceil(abs(sweep) * math.sqrt(radius / (8 * WIRE_POS_TOL_UM))))
    pts = _sample_arc_world(*arc["pts_um"], steps=steps)
    return [{"x0_um": a[0], "y0_um": a[1], "x1_um": b[0], "y1_um": b[1],
             "width_um": arc["width_um"], "arc": True}
            for a, b in zip(pts, pts[1:])]


def _compare_full_board_wiring(
    native: dict[str, Any], dsn: dict[str, Any], layer_map: dict[str, str]
) -> dict[str, Any]:
    nat_segs = native["_segments"]
    nat_arcs = native["_arcs"]
    nat_vias = native["_vias"]
    dsn_segs = dsn["wire_segments"]
    dsn_vias = dsn["wiring_vias"]

    if not dsn_segs and not dsn_vias and (nat_segs or nat_arcs or nat_vias):
        return {
            "wiring_mode": "stripped_dsn",
            "wiring_parity_checked": False,
            "wiring_parity_ok": None,
            "wiring_unchecked_reason": "stripped_dsn",
            "native_segments": len(nat_segs),
            "native_arcs": len(nat_arcs),
            "native_vias": len(nat_vias),
            "dsn_wire_segments": 0,
            "dsn_vias": 0,
            "wiring_mismatches": [],
        }

    mismatches: list[str] = []

    unchecked_drills: set[str] = set()

    # 1. Via count, position, diameter, drill, and layer span parity
    if len(nat_vias) != len(dsn_vias):
        mismatches.append(f"via count mismatch: native={len(nat_vias)} dsn={len(dsn_vias)}")
    elif nat_vias:
        nat_v_by_net: dict[str, list[dict[str, Any]]] = defaultdict(list)
        dsn_v_by_net: dict[str, list[dict[str, Any]]] = defaultdict(list)
        for v in nat_vias:
            nat_v_by_net[_dsn_net_name(v["net"])].append(v)
        for v in dsn_vias:
            dsn_v_by_net[v["net"]].append(v)
        for nname in sorted(set(nat_v_by_net) | set(dsn_v_by_net)):
            na, nb = nat_v_by_net.get(nname, []), dsn_v_by_net.get(nname, [])
            if len(na) != len(nb):
                mismatches.append(f"via count on net '{nname}': native={len(na)} dsn={len(nb)}")
                continue
            for nv, dv, delta in _match_records_by_pos(na, nb):
                if delta > WIRE_POS_TOL_UM:
                    mismatches.append(f"via position delta on net '{nname}': {delta:.1f} um")
                    break
                if dv["drill_um"] is None or nv["drill_um"] <= 0:
                    unchecked_drills.add(dv["padstack"])
                elif abs(dv["drill_um"] - nv["drill_um"]) > VIA_SIZE_TOL_UM:
                    mismatches.append(f"via drill mismatch on net '{nname}': native={nv['drill_um']} dsn={dv['drill_um']} um")
                    break
                for layer, info in dv["per_layer"].items():
                    for shape in info["shapes"]:
                        if (shape["kind"] != "circle" or
                                math.dist(shape["points"][0], (nv["x_um"], nv["y_um"])) > WIRE_POS_TOL_UM):
                            mismatches.append(f"via copper mismatch on net '{nname}' layer '{layer}'")
                            break
                        diameter = 2 * shape["radius"]
                        if abs(diameter - nv["size_um"]) > VIA_SIZE_TOL_UM:
                            mismatches.append(f"via size mismatch on net '{nname}' layer '{layer}': "
                                              f"native={nv['size_um']} dsn={diameter} um")
                            break
                if nv["span_layers"]:
                    if dv["span_layers"] is None:
                        mismatches.append(f"unresolved DSN via padstack span on net '{nname}' (padstack '{dv['padstack']}')")
                        break
                    dsn_span = {layer_map.get(l, l) for l in dv["span_layers"]}
                    nat_span = set(nv["span_layers"])
                    if dsn_span != nat_span:
                        mismatches.append(f"via span mismatch on net '{nname}': native={sorted(nat_span)} dsn={sorted(dsn_span)}")
                        break

    # 2. Per-net, per-layer copper track parity (exact arc cardinal extrema + per-net arc tolerance)
    nat_by_nl: dict[tuple[str, str], list[dict[str, Any]]] = defaultdict(list)
    arcs_by_nl: dict[tuple[str, str], list[dict[str, Any]]] = defaultdict(list)
    dsn_by_nl: dict[tuple[str, str], list[dict[str, Any]]] = defaultdict(list)

    for s in nat_segs:
        net = _dsn_net_name(s["net"])
        if net:
            nat_by_nl[(net, s["layer"])].append(s)
    for a in nat_arcs:
        net = _dsn_net_name(a["net"])
        if net:
            arcs_by_nl[(net, a["layer"])].append(a)
    for s in dsn_segs:
        if s["net"]:
            dsn_by_nl[(s["net"], layer_map.get(s["layer"], s["layer"]))].append(s)

    all_nl_keys = sorted(set(nat_by_nl) | set(arcs_by_nl) | set(dsn_by_nl))
    for key in all_nl_keys:
        net, layer = key
        nsegs = nat_by_nl.get(key, [])
        narcs = arcs_by_nl.get(key, [])
        dsegs = dsn_by_nl.get(key, [])
        has_nat = bool(nsegs or narcs)
        has_dsn = bool(dsegs)
        if has_nat != has_dsn:
            mismatches.append(f"track layer presence mismatch on net '{net}' layer '{layer}': native={has_nat} dsn={has_dsn}")
            continue

        # Bounding box (exact arc cardinal extrema + arc tolerance ONLY on nets with native arcs)
        nbox = [float("inf"), float("inf"), float("-inf"), float("-inf")]
        nat_len = 0.0
        for s in nsegs:
            for x, y in ((s["x0_um"], s["y0_um"]), (s["x1_um"], s["y1_um"])):
                if x < nbox[0]: nbox[0] = x
                if y < nbox[1]: nbox[1] = y
                if x > nbox[2]: nbox[2] = x
                if y > nbox[3]: nbox[3] = y
            nat_len += math.hypot(s["x1_um"] - s["x0_um"], s["y1_um"] - s["y0_um"])
        for a in narcs:
            ab = a["bbox_um"]
            if ab[0] < nbox[0]: nbox[0] = ab[0]
            if ab[1] < nbox[1]: nbox[1] = ab[1]
            if ab[2] > nbox[2]: nbox[2] = ab[2]
            if ab[3] > nbox[3]: nbox[3] = ab[3]
            nat_len += a["length_um"]

        dbox = [float("inf"), float("inf"), float("-inf"), float("-inf")]
        dsn_len = 0.0
        for s in dsegs:
            for x, y in ((s["x0_um"], s["y0_um"]), (s["x1_um"], s["y1_um"])):
                if x < dbox[0]: dbox[0] = x
                if y < dbox[1]: dbox[1] = y
                if x > dbox[2]: dbox[2] = x
                if y > dbox[3]: dbox[3] = y
            dsn_len += math.hypot(s["x1_um"] - s["x0_um"], s["y1_um"] - s["y0_um"])

        has_arc_on_key = bool(narcs)
        bbox_tol = WIRE_ARC_TOL_UM if has_arc_on_key else WIRE_POS_TOL_UM
        max_bdiff = max(abs(nbox[i] - dbox[i]) for i in range(4))
        if max_bdiff > bbox_tol:
            mismatches.append(f"wire bbox delta on net '{net}' layer '{layer}': {max_bdiff:.1f} um")
            continue

        len_tol = max(250.0, 0.05 * nat_len) if has_arc_on_key else max(50.0, 0.02 * nat_len)
        if abs(nat_len - dsn_len) > len_tol:
            mismatches.append(f"wire length mismatch on net '{net}' layer '{layer}': native={nat_len:.1f} dsn={dsn_len:.1f} um")
            continue

        # Check both directions. A DSN split or reversal must preserve every width interval.
        chords = [chord for arc in narcs for chord in _arc_chords(arc)]
        for label, tracks, peers in (
            ("native track", nsegs, dsegs),
            ("native arc", chords, dsegs),
            ("DSN track", dsegs, nsegs + chords),
        ):
            if any(not _track_covered(track, peers) for track in tracks):
                mismatches.append(f"{label} coverage or width mismatch on net '{net}' layer '{layer}'")
                break

    return {
        "wiring_mode": "full_board_dsn",
        "unchecked_via_drills": sorted(unchecked_drills),
        "wiring_parity_checked": True,
        "wiring_parity_ok": not mismatches,
        "wiring_unchecked_reason": None,
        "native_segments": len(nat_segs),
        "native_arcs": len(nat_arcs),
        "native_vias": len(nat_vias),
        "dsn_wire_segments": len(dsn_segs),
        "dsn_vias": len(dsn_vias),
        "wiring_mismatches": mismatches[:20],
    }


def _resolve_pro_net_class(pro: dict[str, Any], native_net_name: str) -> Optional[dict[str, Any]]:
    by_name = {c["name"]: c for c in pro["net_classes"]}
    matched: list[dict[str, Any]] = []
    for cname in pro["netclass_assignments"].get(native_net_name, ()):
        if cname in by_name:
            matched.append(by_name[cname])
    for pat in pro["netclass_patterns"]:
        if fnmatch.fnmatchcase(native_net_name, pat["pattern"]) and pat["netclass"] in by_name:
            matched.append(by_name[pat["netclass"]])
    matched.sort(key=lambda c: (c["priority"], c["name"]))
    if "Default" in by_name:
        matched.append(by_name["Default"])
    if not matched:
        return None
    # Each property comes from the first class that specifies it.
    effective = {}
    for cls in matched:
        for key, value in cls.items():
            effective.setdefault(key, value)
    return effective


def _compare_effective_rules(
    native: dict[str, Any], dsn: dict[str, Any], active_native_nets: list[str]
) -> dict[str, Any]:
    pro = native["rules"]["project"]
    dsn_w = dsn["default_width_um"]
    dsn_c = dsn["default_clearance_um"]
    out: dict[str, Any] = {
        "dsn_default_width_um": dsn_w,
        "dsn_default_clearance_um": dsn_c,
        "dsn_class_count": len(dsn["classes"]),
        "native_has_project": pro["has_project"],
        "native_project_class_count": len(pro["net_classes"]),
        "native_dru_rule_count": native["rules"]["dru"]["rule_count"],
    }
    if not pro["has_project"]:
        out.update({
            "rules_parity_checked": False,
            "rules_parity_ok": None,
            "rules_unchecked_reason": "no_kicad_pro",
            "rule_mismatches": [],
        })
        return out

    mismatches: list[str] = []
    unrepresented_floors: list[str] = []
    default_cls = next((c for c in pro["net_classes"] if c["name"] == "Default"), None)
    board_rules = pro["board_rules"]
    min_cl = board_rules.get("min_clearance_um")
    min_tw = board_rules.get("min_track_width_um")
    cls_default_cl = default_cls.get("clearance_um") if (default_cls and "clearance_um" in default_cls) else None
    cls_default_tw = default_cls.get("track_width_um") if (default_cls and "track_width_um" in default_cls) else None
    expected_cl = cls_default_cl if cls_default_cl is not None else min_cl
    expected_tw = cls_default_tw if cls_default_tw is not None else min_tw
    eff_default_cl = max(v for v in (cls_default_cl, min_cl) if v is not None) if (cls_default_cl is not None or min_cl is not None) else None
    eff_default_tw = max(v for v in (cls_default_tw, min_tw) if v is not None) if (cls_default_tw is not None or min_tw is not None) else None
    board_min_exceeds_dsn = (
        (min_cl is not None and dsn_c is not None and min_cl > dsn_c + RULE_TOL_UM)
        or (min_tw is not None and dsn_w is not None and min_tw > dsn_w + RULE_TOL_UM)
    )

    def _check_rule_value(
        label: str,
        dsn_val: Optional[float],
        cls_val: Optional[float],
        floor_val: Optional[float],
    ) -> None:
        eff = max(v for v in (cls_val, floor_val) if v is not None) if (cls_val is not None or floor_val is not None) else None
        if eff is None:
            return
        if dsn_val is None:
            mismatches.append(f"missing DSN {label} (expected {eff} um)")
            return
        if abs(dsn_val - eff) <= RULE_TOL_UM:
            return
        if cls_val is not None and floor_val is not None and floor_val > cls_val + RULE_TOL_UM and abs(dsn_val - cls_val) <= RULE_TOL_UM:
            if len(unrepresented_floors) < 20:
                unrepresented_floors.append(f"{label}: board floor {floor_val} um > DSN/class {dsn_val} um")
            return
        mismatches.append(f"{label} mismatch: native={eff} um vs dsn={dsn_val} um")

    _check_rule_value("default clearance", dsn_c, cls_default_cl, min_cl)
    _check_rule_value("default width", dsn_w, cls_default_tw, min_tw)

    # Resolve ALL `.kicad_pro` net classes + board minimum floors against DSN `(class ...)` rules.
    dsn_net_rules: dict[str, tuple[Optional[float], Optional[float]]] = {}
    for cls in dsn["classes"]:
        cw = cls["width_um"] if cls["width_um"] is not None else dsn_w
        cc = cls["clearance_um"] if cls["clearance_um"] is not None else dsn_c
        for mnet in cls["nets"]:
            dsn_net_rules[mnet] = (cw, cc)

    classes_checked = 0
    for nat_net in sorted(set(active_native_nets)):
        cls = _resolve_pro_net_class(pro, nat_net)
        if cls is None:
            continue
        classes_checked += 1
        dnet = _dsn_net_name(nat_net)
        dw, dc = dsn_net_rules.get(dnet, (dsn_w, dsn_c))
        _check_rule_value(f"net '{nat_net}' (class '{cls['name']}') width", dw, cls.get("track_width_um"), min_tw)
        _check_rule_value(f"net '{nat_net}' (class '{cls['name']}') clearance", dc, cls.get("clearance_um"), min_cl)
        if len(mismatches) >= 20:
            break

    dru_info = native["rules"]["dru"]
    has_custom_dru = dru_info["rule_count"] > 0
    netclass_ok = not mismatches
    if mismatches:
        rules_checked = True
        rules_ok: Optional[bool] = False
        unchecked_reason: Optional[str] = None
    elif unrepresented_floors and has_custom_dru:
        rules_checked = False
        rules_ok = None
        unchecked_reason = "board_min_floor_and_custom_dru_unrepresentable_in_dsn"
    elif unrepresented_floors:
        rules_checked = False
        rules_ok = None
        unchecked_reason = "board_min_floor_exceeds_dsn"
    elif has_custom_dru:
        rules_checked = False
        rules_ok = None
        unchecked_reason = "custom_dru_rules_unrepresentable_in_dsn"
    else:
        rules_checked = True
        rules_ok = True
        unchecked_reason = None

    out.update({
        "rules_parity_checked": rules_checked,
        "rules_parity_ok": rules_ok,
        "rules_unchecked_reason": unchecked_reason,
        "netclass_rules_parity_ok": netclass_ok,
        "custom_dru_parity_checked": not has_custom_dru,
        "custom_dru_rule_names": dru_info["rule_names"],
        "native_default_clearance_um": eff_default_cl,
        "native_default_width_um": eff_default_tw,
        "board_min_clearance_um": min_cl,
        "board_min_track_width_um": min_tw,
        "board_min_clearance_exceeds_dsn": board_min_exceeds_dsn,
        "unrepresented_board_floors": unrepresented_floors,
        "nets_rules_checked": classes_checked,
        "rule_mismatches": mismatches[:20],
    })
    return out


def compare_native_vs_dsn(native: dict[str, Any], dsn: dict[str, Any]) -> dict[str, Any]:
    """Compare native `.kicad_pcb` layers, nets, pads, padstacks, rules, and wiring against `.dsn`."""
    layer_map = _dsn_to_canonical_layer_map(native, dsn)
    native_nets: dict[str, Counter[tuple[str, str]]] = defaultdict(Counter)
    native_pad_records: dict[tuple[str, str, str], list[dict[str, Any]]] = defaultdict(list)
    active_native_net_names: list[str] = []
    native_unnumbered_net_pads = 0

    for p in native["_pads"]:
        if not p["net_name"]:
            continue
        if not p["pad_number"]:
            native_unnumbered_net_pads += 1
            continue
        dn = _dsn_net_name(p["net_name"])
        active_native_net_names.append(p["net_name"])
        native_nets[dn][(p["ref"], p["pad_number"])] += 1
        native_pad_records[(dn, p["ref"], p["pad_number"])].append(p)

    sf = native["structural_features"]
    native_refs = {p["ref"] for p in native["_pads"] if p["ref"]}
    dup_ref_bases = {d["ref"] for d in sf["duplicate_footprint_references"]}
    # Strip `@N` ONLY when `(ref, raw_pin)` is not a literal native pad AND
    # `(ref, base)` is in the native duplicate-pad inventory!
    dup_pad_keys = {(d["ref"], d["pad_number"]) for d in sf["duplicate_pad_numbers"]}
    dsn_synthetic_no_nets: list[str] = []
    dsn_dup_ref_mangled_pins: list[str] = []
    dsn_at_mangled_pins: list[str] = []
    dsn_pin_placements = dsn["pin_placements"]
    dsn_pad_records: dict[tuple[str, str, str], list[dict[str, Any]]] = defaultdict(list)

    dsn_nets: dict[str, Counter[tuple[str, str]]] = {}
    for nname, plist in dsn["nets"].items():
        if nname.startswith("@:no_net_") and not plist:
            dsn_synthetic_no_nets.append(nname)
            continue
        ctr: Counter[tuple[str, str]] = Counter()
        nat_net_ctr = native_nets.get(nname, Counter())
        for entry in plist:
            raw_ref = entry["ref"]
            raw_pin = entry["raw_pin"]
            ref = raw_ref
            # Preserve genuine native references ending in `_N` before duplicate-ref demangling.
            if raw_ref not in native_refs:
                m_ref = _DUP_REF_RE.match(raw_ref)
                if m_ref and m_ref.group(1) in dup_ref_bases:
                    dsn_dup_ref_mangled_pins.append(f"{raw_ref}-{raw_pin}")
                    ref = m_ref.group(1)

            base_pin = raw_pin
            if (ref, raw_pin) not in nat_net_ctr:
                m_at = _AT_PIN_RE.match(raw_pin)
                if m_at and (ref, m_at.group(1)) in dup_pad_keys:
                    base_pin = m_at.group(1)
                    dsn_at_mangled_pins.append(f"{raw_ref}-{raw_pin}")

            ctr[(ref, base_pin)] += 1
            if (raw_ref, raw_pin) in dsn_pin_placements:
                dsn_pad_records[(nname, ref, base_pin)].extend(dsn_pin_placements[(raw_ref, raw_pin)])
        dsn_nets[nname] = ctr
    dsn_synthetic_no_nets.sort()
    dsn_dup_ref_mangled_pins.sort()
    dsn_at_mangled_pins.sort()

    native_net_names = set(native_nets)
    dsn_net_names = set(dsn_nets)
    only_native_nets = sorted(native_net_names - dsn_net_names)
    only_dsn_nets = sorted(dsn_net_names - native_net_names)

    pad_mismatches: list[dict[str, Any]] = []
    for nname in sorted(native_net_names & dsn_net_names):
        if native_nets[nname] != dsn_nets[nname]:
            only_nat = sorted((native_nets[nname] - dsn_nets[nname]).elements())
            only_d = sorted((dsn_nets[nname] - native_nets[nname]).elements())
            pad_mismatches.append({
                "net": nname,
                "only_native": [f"{r}-{p}" for r, p in only_nat],
                "only_dsn": [f"{r}-{p}" for r, p in only_d],
            })

    # Placed pad world position + per-layer padstack copper geometry parity
    missing_placement = bool(native_pad_records) and not dsn["pin_placements"]
    pad_pos_checked = dsn["has_library_geometry"] and not missing_placement
    # Always validate padstack resolution & geometry whenever placed pins exist (never skip if all fail to resolve).
    pad_geom_checked = pad_pos_checked
    pad_pos_mismatches: list[dict[str, Any]] = []
    pad_geom_mismatches: list[dict[str, Any]] = []
    unchecked_outlines: list[str] = []
    max_pad_pos_delta_um = 0.0
    if pad_pos_checked:
        for key in sorted(native_pad_records):
            nat_recs = native_pad_records[key]
            dsn_recs = dsn_pad_records.get(key, [])
            if len(nat_recs) != len(dsn_recs):
                pad_pos_mismatches.append({
                    "net": key[0],
                    "pad": f"{key[1]}-{key[2]}",
                    "reason": f"coord count native={len(nat_recs)} dsn={len(dsn_recs)}",
                })
                continue
            for np, dp, delta in _match_records_by_pos(nat_recs, dsn_recs):
                if delta > max_pad_pos_delta_um:
                    max_pad_pos_delta_um = delta
                if delta > PAD_POS_TOL_UM:
                    pad_pos_mismatches.append({
                        "net": key[0],
                        "pad": f"{key[1]}-{key[2]}",
                        "delta_um": round(delta, 3),
                    })
                if pad_geom_checked:
                    dg = dp["geom"]
                    if dg is None:
                        if np["copper_layers"]:
                            pad_geom_mismatches.append({
                                "net": key[0],
                                "pad": f"{key[1]}-{key[2]}",
                                "reason": f"unresolved DSN padstack '{dp['padstack']}'",
                            })
                        continue
                    # Per-layer copper geometry comparison (layers, shape kind, bounds dimensions, AND bounds centre).
                    dsn_per_layer: dict[str, dict[str, Any]] = {}
                    for raw_l, info in (dg.get("per_layer") or {}).items():
                        canon = layer_map.get(raw_l, raw_l)
                        if canon not in dsn_per_layer:
                            dsn_per_layer[canon] = {
                                "kinds": list(info["kinds"]), "bbox": info["bbox"], "shapes": list(info["shapes"])
                            }
                        else:
                            dsn_per_layer[canon]["shapes"].extend(info["shapes"])
                            dsn_per_layer[canon]["kinds"] = sorted(set(dsn_per_layer[canon]["kinds"]) | set(info["kinds"]))
                            if info["bbox"] is not None:
                                prev_b = dsn_per_layer[canon]["bbox"]
                                dsn_per_layer[canon]["bbox"] = _union_bbox(prev_b, info["bbox"]) if prev_b is not None else info["bbox"]
                    dsn_cu = set(dsn_per_layer)
                    nat_cu = set(np["copper_layers"])
                    if dsn_cu != nat_cu:
                        pad_geom_mismatches.append({
                            "net": key[0],
                            "pad": f"{key[1]}-{key[2]}",
                            "reason": f"layers native={sorted(nat_cu)} dsn={sorted(dsn_cu)}",
                        })
                        continue
                    nb = np["bbox"]
                    nw, nh = nb[2] - nb[0], nb[3] - nb[1]
                    ncx, ncy = 0.5 * (nb[0] + nb[2]), 0.5 * (nb[1] + nb[3])
                    for cl in sorted(nat_cu):
                        linfo = dsn_per_layer[cl]
                        if not _shape_compatible(np["pad_shape"], np["size_x_um"], np["size_y_um"], linfo["kinds"]):
                            pad_geom_mismatches.append({
                                "net": key[0],
                                "pad": f"{key[1]}-{key[2]}",
                                "reason": f"layer {cl} shape native={np['pad_shape']} dsn={linfo['kinds']}",
                            })
                            break
                        db = linfo["bbox"]
                        if db is None:
                            pad_geom_mismatches.append({
                                "net": key[0],
                                "pad": f"{key[1]}-{key[2]}",
                                "reason": f"layer {cl} missing DSN copper bounds",
                            })
                            break
                        dw, dh = db[2] - db[0], db[3] - db[1]
                        dcx, dcy = 0.5 * (db[0] + db[2]), 0.5 * (db[1] + db[3])
                        if abs(nw - dw) > PAD_SIZE_TOL_UM or abs(nh - dh) > PAD_SIZE_TOL_UM:
                            pad_geom_mismatches.append({
                                "net": key[0],
                                "pad": f"{key[1]}-{key[2]}",
                                "reason": f"layer {cl} size native=({nw:.1f}x{nh:.1f}) dsn=({dw:.1f}x{dh:.1f}) um",
                            })
                            break
                        cdelta = math.hypot(ncx - dcx, ncy - dcy)
                        if cdelta > PAD_SIZE_TOL_UM:
                            pad_geom_mismatches.append({
                                "net": key[0],
                                "pad": f"{key[1]}-{key[2]}",
                                "reason": f"layer {cl} copper centre delta={cdelta:.1f} um",
                            })
                            break
                        outline = _placed_outline_matches(np, linfo["shapes"])
                        if outline is None:
                            unchecked_outlines.append(f"{key[1]}-{key[2]} {cl} ({np['pad_shape']})")
                        elif not outline:
                            pad_geom_mismatches.append({
                                "net": key[0], "pad": f"{key[1]}-{key[2]}",
                                "reason": f"layer {cl} copper outline mismatch",
                            })
                            break

    layer_parity_ok = (
        native["copper_layers"] == dsn["copper_layers"]
        or native["copper_layer_dsn_names"] == dsn["copper_layers"]
    )
    net_parity_ok = not only_native_nets and not only_dsn_nets
    pad_parity_ok = not pad_mismatches
    pad_position_parity_ok: Optional[bool] = (not pad_pos_mismatches) if pad_pos_checked else None
    if unchecked_outlines and not pad_geom_mismatches:
        pad_geom_checked = False
    pad_geometry_parity_ok: Optional[bool] = (not pad_geom_mismatches) if pad_geom_checked else None

    wiring = _compare_full_board_wiring(native, dsn, layer_map)
    rules = _compare_effective_rules(native, dsn, active_native_net_names)
    native_dup_extra = sum(d["count"] - 1 for d in sf["duplicate_pad_numbers"])

    overall_ok = (
        layer_parity_ok
        and net_parity_ok
        and pad_parity_ok
        and not missing_placement
        and (pad_position_parity_ok is not False)
        and (pad_geometry_parity_ok is not False)
        and (wiring["wiring_parity_ok"] is not False)
        and (rules["rules_parity_ok"] is not False)
    )

    return {
        "compared": True,
        "overall_ok": overall_ok,
        "copper_layer_parity_ok": layer_parity_ok,
        "native_copper_layers": native["copper_layers"],
        "native_copper_layer_dsn_names": native["copper_layer_dsn_names"],
        "dsn_copper_layers": dsn["copper_layers"],
        "net_parity_ok": net_parity_ok,
        "native_nets_with_pads": len(native_net_names),
        "dsn_nets": len(dsn_net_names),
        "only_native_nets": only_native_nets,
        "only_dsn_nets": only_dsn_nets,
        "pad_parity_ok": pad_parity_ok,
        "native_net_pads": sum(sum(c.values()) for c in native_nets.values()),
        "native_unnumbered_net_pads": native_unnumbered_net_pads,
        "dsn_pins": dsn["pins_total"],
        "pad_mismatches": pad_mismatches,
        "pad_position_parity_checked": pad_pos_checked,
        "pad_position_unchecked_reason": "missing_placement_or_image" if missing_placement else None,
        "pad_position_parity_ok": pad_position_parity_ok,
        "max_pad_pos_delta_um": round(max_pad_pos_delta_um, 3) if pad_pos_checked else None,
        "pad_position_mismatches": pad_pos_mismatches[:20],
        "pad_geometry_parity_checked": pad_geom_checked,
        "unchecked_pad_outlines": unchecked_outlines,
        "pad_geometry_parity_ok": pad_geometry_parity_ok,
        "pad_geometry_mismatches": pad_geom_mismatches[:20],
        "structural_deltas": {
            "dsn_at_mangled_pin_count": len(dsn_at_mangled_pins),
            "dsn_at_mangled_pins_sample": dsn_at_mangled_pins[:12],
            "native_duplicate_pad_extra_entries": native_dup_extra,
            "dsn_duplicate_ref_mangled_count": len(dsn_dup_ref_mangled_pins),
            "dsn_duplicate_ref_mangled_pins": dsn_dup_ref_mangled_pins,
            "dsn_synthetic_no_nets": dsn_synthetic_no_nets,
            "overlapping_same_net_pad_pairs": len(sf["overlapping_same_net_pads"]),
            "overlapping_same_net_pads": sf["overlapping_same_net_pads"],
            "footprint_copper_graphic_overlaps_count": len(sf["footprint_copper_graphic_overlaps"]),
            "footprint_copper_graphic_overlaps": sf["footprint_copper_graphic_overlaps"],
        },
        "existing_copper": wiring,
        "rules": rules,
    }


def export_dsn_via_external_kicad_python(kicad_python: str, pcb_path: str, dsn_path: str) -> None:
    if os.path.exists(dsn_path):
        os.remove(dsn_path)
    proc = _run_cmd([kicad_python, LEGACY_ADAPTER, pcb_path, dsn_path])
    if proc.returncode != 0 or not os.path.isfile(dsn_path):
        raise RuntimeError(f"external DSN export failed (rc={proc.returncode}): {proc.stderr.strip()}")


# ---------------------------------------------------------------------------
# Per-board & multi-board runner + path-free deterministic reporting
# ---------------------------------------------------------------------------

def _read_optional_text(path: str) -> Optional[str]:
    if os.path.isfile(path):
        with open(path, encoding="utf-8") as f:
            return f.read()
    return None


def check_board(
    pcb_path: str,
    *,
    suite: str = "custom",
    dsn_path: Optional[str] = None,
    export_dsn_python: Optional[str] = None,
    kicad_cli: Optional[str] = None,
    run_drc: bool = False,
    schematic_parity: Optional[bool] = None,
    strict: bool = False,
    max_schematic_version: Optional[int] = None,
    ipcd356: bool = False,
    kr_tests_exe: Optional[str] = None,
    workdir: Optional[str] = None,
) -> dict[str, Any]:
    if not os.path.isfile(pcb_path):
        raise FileNotFoundError(f"board file not found: {pcb_path}")
    if dsn_path is not None and not os.path.isfile(dsn_path):
        raise FileNotFoundError(f"DSN file not found: {dsn_path}")

    board_name = os.path.splitext(os.path.basename(pcb_path))[0]
    stem = os.path.splitext(pcb_path)[0]
    with open(pcb_path, encoding="utf-8", newline="") as f:
        raw = f.read()
    pro_text = _read_optional_text(stem + ".kicad_pro")
    dru_text = _read_optional_text(stem + ".kicad_dru")

    native = extract_native_board(raw, board_name=board_name, pro_text=pro_text, dru_text=dru_text)
    roundtrip, restored_text = verify_lossless_roundtrip(raw, native)

    drc_result: dict[str, Any] = {"checked": False}
    sch_parity_result: dict[str, Any] = {"active": False, "checked": False, "status": "skipped", "refusal_code": None, "parity_ok": True}
    dsn_result: dict[str, Any] = {"compared": False}
    cpp_result: dict[str, Any] = {"checked": False}

    auto_sch_parity = (
        schematic_parity is True
        or (schematic_parity is None and strict and run_drc and os.path.isfile(stem + ".kicad_sch"))
    )

    def _run_with_dir(wdir: str) -> None:
        nonlocal drc_result, sch_parity_result, dsn_result, cpp_result
        if ipcd356:
            if not kr_tests_exe or not kicad_cli:
                raise ValueError("IPC-D-356 requires kr_tests and kicad-cli")
            with tempfile.TemporaryDirectory(dir=wdir) as scratch:
                samples = _ipc_samples(kicad_cli, pcb_path, raw, native["_root"], scratch)
                cpp_result = cross_check_cpp_parser(kr_tests_exe, pcb_path, native, wdir, board_name, samples)
        elif kr_tests_exe:
            cpp_result = cross_check_cpp_parser(kr_tests_exe, pcb_path, native, wdir, board_name)
        if run_drc:
            if not kicad_cli:
                raise RuntimeError("kicad-cli not found for --drc parity check")
            drc_result = check_drc_parity(kicad_cli, pcb_path, restored_text, wdir, board_name)
        if auto_sch_parity:
            sch_parity_result = check_schematic_parity_roundtrip(
                kicad_cli,
                pcb_path,
                restored_text,
                wdir,
                board_name,
                max_schematic_version=max_schematic_version,
            )
        eff_dsn = dsn_path
        if eff_dsn is None and export_dsn_python:
            eff_dsn = os.path.join(wdir, board_name + ".dsn")
            export_dsn_via_external_kicad_python(export_dsn_python, pcb_path, eff_dsn)
        if eff_dsn is not None:
            with open(eff_dsn, encoding="utf-8", errors="replace") as f:
                dsn_summary = extract_dsn_summary(f.read())
            dsn_result = compare_native_vs_dsn(native, dsn_summary)

    if workdir is not None:
        os.makedirs(workdir, exist_ok=True)
        _run_with_dir(workdir)
    else:
        with tempfile.TemporaryDirectory(prefix="hr_native_rt_") as tmp:
            _run_with_dir(tmp)

    ok = (
        roundtrip["zero_edit_byte_identical"]
        and roundtrip["synthetic_segment_parsed"]
        and roundtrip["add_remove_byte_identical"]
        and roundtrip["silkscreen_preserved"]
        and (not cpp_result["checked"] or cpp_result["parity_ok"])
        and (not drc_result["checked"] or drc_result["parity_ok"])
        and (not sch_parity_result["active"] or sch_parity_result["parity_ok"])
        and (not dsn_result["compared"] or dsn_result["overall_ok"])
    )

    return {
        "board": board_name,
        "suite": suite,
        "ok": ok,
        "format_version": native["format_version"],
        "generator": native["generator"],
        "generator_version": native["generator_version"],
        "uses_named_nets": native["uses_named_nets"],
        "copper_layers": native["copper_layers"],
        "user_layers": native["user_layers"],
        "counts": native["counts"],
        "roundtrip": roundtrip,
        "cpp_crosscheck": cpp_result,
        "structural_features": native["structural_features"],
        "rules": native["rules"],
        "drc_parity": drc_result,
        "schematic_parity": sch_parity_result,
        "dsn_parity": dsn_result,
    }


def build_report(rows: list[dict[str, Any]]) -> dict[str, Any]:
    rows_sorted = sorted(rows, key=lambda r: (0 if r["suite"] == "demos" else (1 if r["suite"] == "krt" else 2), r["board"]))
    drc_checked = [r for r in rows_sorted if r["drc_parity"].get("checked")]
    sch_active = [r for r in rows_sorted if r.get("schematic_parity", {}).get("active")]
    sch_checked = [r for r in sch_active if r["schematic_parity"].get("checked")]
    sch_refused = [r for r in sch_active if r["schematic_parity"].get("refusal_code")]
    dsn_checked = [r for r in rows_sorted if r["dsn_parity"].get("compared")]
    cpp_checked = [r for r in rows_sorted if r["cpp_crosscheck"].get("checked")]
    return {
        "schema_version": SCHEMA_VERSION,
        "summary": {
            "boards_total": len(rows_sorted),
            "boards_ok": sum(1 for r in rows_sorted if r["ok"]),
            "zero_edit_byte_identical": sum(1 for r in rows_sorted if r["roundtrip"]["zero_edit_byte_identical"]),
            "add_remove_byte_identical": sum(1 for r in rows_sorted if r["roundtrip"]["add_remove_byte_identical"]),
            "silkscreen_preserved": sum(1 for r in rows_sorted if r["roundtrip"]["silkscreen_preserved"]),
            "cpp_checked": len(cpp_checked),
            "cpp_parity_ok": sum(1 for r in cpp_checked if r["cpp_crosscheck"]["parity_ok"]),
            "drc_checked": len(drc_checked),
            "drc_parity_ok": sum(1 for r in drc_checked if r["drc_parity"]["parity_ok"]),
            "schematic_parity_checked": len(sch_checked),
            "schematic_parity_ok": sum(1 for r in sch_checked if r["schematic_parity"]["parity_ok"]),
            "schematic_parity_refused": len(sch_refused),
            "dsn_compared": len(dsn_checked),
            "dsn_pad_net_parity_ok": sum(1 for r in dsn_checked if r["dsn_parity"]["overall_ok"]),
            "schema_versions": dict(sorted(Counter(str(r["format_version"]) for r in rows_sorted).items())),
        },
        "boards": rows_sorted,
    }


def format_markdown_table(report: dict[str, Any]) -> str:
    lines = [
        "| Board | Suite | Schema | Cu | Byte-ID | SilkS | KiCad DRC (err/unconn) | Native vs DSN (nets/pins) | Structural Deltas |",
        "|---|---|---|---:|---|---|---|---|---|",
    ]
    for r in report["boards"]:
        rt = r["roundtrip"]
        byte_id = "PASS" if (rt["zero_edit_byte_identical"] and rt["add_remove_byte_identical"]) else "FAIL"
        silks = f"PASS ({rt['top_silkscreen_items']})" if rt["silkscreen_preserved"] else "FAIL"
        drc = r["drc_parity"]
        if drc.get("checked"):
            o = drc["original"]
            drc_cell = f"{'PASS' if drc['parity_ok'] else 'FAIL'} ({o['errors']}/{o['unconnected_count']})"
        else:
            drc_cell = "skipped"
        dsn = r["dsn_parity"]
        if dsn.get("compared"):
            status = "PASS" if dsn["overall_ok"] else "FAIL"
            if dsn.get("pad_position_unchecked_reason"):
                status = "INCOMPLETE"
            elif dsn["overall_ok"] and (dsn.get("unchecked_pad_outlines") or
                                        dsn["existing_copper"].get("unchecked_via_drills")):
                status = "PARTIAL"
            dsn_cell = f"{status} ({dsn['dsn_nets']}/{dsn['dsn_pins']})"
            sd = dsn["structural_deltas"]
            deltas = []
            if sd["dsn_at_mangled_pin_count"]:
                deltas.append(f"@N:{sd['dsn_at_mangled_pin_count']}")
            if sd["dsn_duplicate_ref_mangled_count"]:
                deltas.append(f"dup_ref:{sd['dsn_duplicate_ref_mangled_count']}")
            if sd["dsn_synthetic_no_nets"]:
                deltas.append(f"no_net:{len(sd['dsn_synthetic_no_nets'])}")
            if sd["overlapping_same_net_pad_pairs"]:
                deltas.append(f"overlap_pads:{sd['overlapping_same_net_pad_pairs']}")
            if sd["footprint_copper_graphic_overlaps_count"]:
                deltas.append(f"fp_cu_gfx:{sd['footprint_copper_graphic_overlaps_count']}")
            delta_cell = ", ".join(deltas) if deltas else "none"
        else:
            dsn_cell = "skipped"
            sf = r["structural_features"]
            deltas = []
            if sf["duplicate_pad_numbers"]:
                deltas.append(f"dup_pads:{sum(d['count'] - 1 for d in sf['duplicate_pad_numbers'])}")
            if sf["overlapping_same_net_pads"]:
                deltas.append(f"overlap_pads:{len(sf['overlapping_same_net_pads'])}")
            if sf["footprint_copper_graphic_overlaps"]:
                deltas.append(f"fp_cu_gfx:{len(sf['footprint_copper_graphic_overlaps'])}")
            delta_cell = ", ".join(deltas) if deltas else "none"
        lines.append(
            f"| `{r['board']}` | {r['suite']} | `{r['format_version']}` | {len(r['copper_layers'])} | "
            f"{byte_id} | {silks} | {drc_cell} | {dsn_cell} | {delta_cell} |"
        )
    ipc_rows = [(r["board"], r["cpp_crosscheck"]["ipcd356"]) for r in report["boards"]
                if "ipcd356" in r["cpp_crosscheck"]]
    if ipc_rows:
        lines.extend(["", "## IPC-D-356 pad centres", "",
                      "| Board | Pads checked | Of which mask or paste only | Upper bound (nm) | First difference |",
                      "|---|---:|---:|---:|---|"])
        for board, ipc in ipc_rows:
            lines.append(f"| {board} | {ipc['pads_checked']} | {ipc['supplemental_pads']} | "
                         f"{ipc.get('max_bound_nm', '-')} | {ipc['first_mismatch'] or 'none'} |")
    s = report["summary"]
    lines.append("")
    lines.append(
        f"**Totals:** {s['boards_ok']}/{s['boards_total']} OK, "
        f"{s['zero_edit_byte_identical']}/{s['boards_total']} zero-edit byte-identical, "
        f"{s['add_remove_byte_identical']}/{s['boards_total']} add+remove byte-identical, "
        f"{s['silkscreen_preserved']}/{s['boards_total']} silkscreen preserved, "
        f"{s['drc_parity_ok']}/{s['drc_checked']} DRC parity, "
        f"{s['dsn_pad_net_parity_ok']}/{s['dsn_compared']} native-vs-DSN parity."
    )
    return "\n".join(lines)


def main(argv: Optional[list[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pcb", action="append", default=[], help="Path to a .kicad_pcb file (repeatable)")
    ap.add_argument("--dsn", help="Path to a .dsn file (for single --pcb comparison)")
    ap.add_argument("--dsn-dir", help="Directory containing <board>.dsn files for native-vs-DSN parity")
    ap.add_argument("--demos", action="store_true", help="Include the 8 KiCad demos (requires all 8)")
    ap.add_argument("--demos-dir", help="Override KiCad demos directory")
    ap.add_argument("--krt", action="store_true", help="Include the 21 KRT corpus boards (requires all 21)")
    ap.add_argument("--krt-dir", help="Override KRT corpus directory")
    ap.add_argument("--all-29", action="store_true", help="Check all 29 benchmark boards (requires all 8 demos + 21 KRT)")
    ap.add_argument("--ipcd356", action="store_true",
                    help="Check C++ pad centres against KiCad IPC-D-356 exports (requires --kr-tests)")
    ap.add_argument("--drc", action="store_true", help="Run kicad-cli pcb drc parity on original vs round-tripped")
    ap.add_argument("--schematic-parity", dest="schematic_parity", action="store_true", default=None,
                    help="Run kicad-cli pcb drc --schematic-parity with schema version pre-flight")
    ap.add_argument("--no-schematic-parity", dest="schematic_parity", action="store_false",
                    help="Disable automatic schematic parity check during --strict --drc runs")
    ap.add_argument("--kicad-cli", help="Explicit path to kicad-cli executable")
    ap.add_argument("--export-dsn", action="store_true", help="Export DSN via external KiCad Python subprocess")
    ap.add_argument("--kicad-python", help="Explicit path to KiCad's external Python executable for --export-dsn")
    ap.add_argument("--kr-tests", help="Path to kr_tests executable to cross-validate against C++ src/kicad_pcb.cpp")
    ap.add_argument("--out", help="Optional scratch directory for temporary round-trip artifacts")
    ap.add_argument("--json", dest="json_out", help="Write deterministic path-free JSON report to file")
    ap.add_argument("--markdown", dest="md_out", help="Write Markdown summary table to file")
    ap.add_argument("--print-table", action="store_true", help="Print Markdown summary table to stdout")
    ap.add_argument("--strict", action="store_true", help="Return exit code 1 if any board fails")
    args = ap.parse_args(argv)

    targets: list[tuple[str, str]] = []
    if args.all_29 or args.demos:
        demos = discover_demo_boards(args.demos_dir)
        if len(demos) != EXPECTED_DEMO_COUNT:
            print(
                f"native_roundtrip_check: expected {EXPECTED_DEMO_COUNT} KiCad demo boards, found {len(demos)}",
                file=sys.stderr,
            )
            return 2
        for p in demos:
            targets.append(("demos", p))
    if args.all_29 or args.krt:
        krt = discover_krt_boards(args.krt_dir)
        if len(krt) != EXPECTED_KRT_COUNT:
            print(
                f"native_roundtrip_check: expected {EXPECTED_KRT_COUNT} KRT corpus boards, found {len(krt)}",
                file=sys.stderr,
            )
            return 2
        for p in krt:
            targets.append(("krt", p))
    for p in args.pcb:
        if not os.path.isfile(p):
            print(f"native_roundtrip_check: board file not found: {p}", file=sys.stderr)
            return 2
        targets.append(("custom", p))

    if not targets:
        print("native_roundtrip_check: no boards selected (pass --pcb, --demos, --krt, or --all-29)", file=sys.stderr)
        return 2

    if args.dsn:
        if len(targets) != 1:
            print("native_roundtrip_check: --dsn can only be used with a single board", file=sys.stderr)
            return 2
        if not os.path.isfile(args.dsn):
            print(f"native_roundtrip_check: DSN file not found: {args.dsn}", file=sys.stderr)
            return 2

    if args.kr_tests and not os.path.isfile(args.kr_tests):
        print(f"native_roundtrip_check: --kr-tests executable not found: {args.kr_tests}", file=sys.stderr)
        return 2

    if args.ipcd356 and not args.kr_tests:
        print("native_roundtrip_check: --ipcd356 requires --kr-tests", file=sys.stderr)
        return 2
    need_kcli = args.drc or args.ipcd356 or (args.schematic_parity is True)
    kcli = find_kicad_cli(args.kicad_cli) if need_kcli else None
    if need_kcli and not kcli:
        print("native_roundtrip_check: kicad-cli was not found", file=sys.stderr)
        return 2
    kpy = find_kicad_python(args.kicad_python) if args.export_dsn else None
    if args.export_dsn and not kpy:
        print("native_roundtrip_check: --export-dsn requested but KiCad Python was not found", file=sys.stderr)
        return 2

    resolved_dsns: list[Optional[str]] = []
    missing_dsns: list[str] = []
    for _, pcb_path in targets:
        stem = os.path.splitext(os.path.basename(pcb_path))[0]
        if args.dsn:
            resolved_dsns.append(args.dsn)
        elif args.dsn_dir:
            cand = os.path.join(args.dsn_dir, stem + ".dsn")
            if os.path.isfile(cand):
                resolved_dsns.append(cand)
            elif kpy is not None:
                resolved_dsns.append(None)
            else:
                missing_dsns.append(stem + ".dsn")
                resolved_dsns.append(None)
        else:
            resolved_dsns.append(None)
    if missing_dsns:
        print(
            f"native_roundtrip_check: missing DSN files in --dsn-dir: {', '.join(missing_dsns[:10])}",
            file=sys.stderr,
        )
        return 2

    rows: list[dict[str, Any]] = []
    for (suite, pcb_path), dsn_for_board in zip(targets, resolved_dsns):
        rows.append(
            check_board(
                pcb_path,
                suite=suite,
                dsn_path=dsn_for_board,
                export_dsn_python=kpy if dsn_for_board is None else None,
                kicad_cli=kcli,
                run_drc=args.drc,
                schematic_parity=args.schematic_parity,
                strict=args.strict,
                ipcd356=args.ipcd356,
                kr_tests_exe=args.kr_tests,
                workdir=args.out,
            )
        )

    report = build_report(rows)
    if args.ipcd356:
        for row in rows:
            failure = row["cpp_crosscheck"]["ipcd356"]["first_mismatch"]
            if failure:
                print(f"{row['board']}: {failure}", file=sys.stderr)
                break
    if args.json_out:
        out_dir = os.path.dirname(os.path.abspath(args.json_out))
        if out_dir:
            os.makedirs(out_dir, exist_ok=True)
        with open(args.json_out, "w", encoding="utf-8", newline="\n") as f:
            json.dump(report, f, indent=2)
            f.write("\n")

    md = format_markdown_table(report)
    if args.md_out:
        out_dir = os.path.dirname(os.path.abspath(args.md_out))
        if out_dir:
            os.makedirs(out_dir, exist_ok=True)
        with open(args.md_out, "w", encoding="utf-8", newline="\n") as f:
            f.write(md + "\n")
    if args.print_table or (not args.json_out and not args.md_out):
        print(md)

    if args.strict and report["summary"]["boards_ok"] != report["summary"]["boards_total"]:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
