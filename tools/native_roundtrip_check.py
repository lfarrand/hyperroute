#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Zero-SWIG native `.kicad_pcb` lossless round-trip & native-vs-DSN parity verifier.

Verifies KiCad 6-10 `.kicad_pcb` boards (including all 8 KiCad demos and all 21 KRT corpus
boards) purely in standard-library Python + optional `kicad-cli` subprocesses (never loads
KiCad's SWIG Python bindings):

  1. Parses `.kicad_pcb`, companion `.kicad_pro` and `.kicad_dru` across KiCad schema
     generations (`20211014`, `20241030`, `20241229`, `20250907`, `20260206`), handling
     `(locked yes)` vs bare `locked`, `(group ...)`, `(die_length ...)`, `(keepout ...)`,
     `(zone ...)` fill blocks, `F.SilkS`/`B.SilkS` graphics, and `User.*` layers.
  2. Verifies lossless zero-edit write-back is strictly byte-identical to the input and
     preserves `F.SilkS`/`B.SilkS` silkscreen hashes verbatim (including `ulx3s`'s
     licence-protected top-silkscreen logotypes).
  3. Verifies synthetic harmless segment add -> re-parse -> remove restores exact bytes
     and (with `--drc`) re-opens in `kicad-cli pcb drc --format json` with identical
     DRC violation counts and identical unconnected counts vs the original board.
  4. Compares native `.kicad_pcb` pad, net, rule, and existing-copper extraction against
     KiCad's exported Specctra `.dsn`, transparently accounting for known structural
     DSN-vs-native deltas:
       - physically overlapping same-net pads (e.g. `glasgow_revC` `J1` `A4`/`B9` & `A9`/`B4`),
       - footprint `<no net>` copper-graphic overlaps (e.g. `esp_prog` `U2-2`, `watchy` `AE1-1`/`AE1-2`),
       - DSN `@N` duplicate-pad-number mangling vs native pad numbers.

Emits a deterministic, path-free JSON report (`schema_version: 1`) and optional Markdown table.

Usage:
  python3 tools/native_roundtrip_check.py --pcb BOARD.kicad_pcb [--dsn BOARD.dsn] [--drc] [--json out.json]
  python3 tools/native_roundtrip_check.py --all-29 [--drc] [--dsn-dir DIR | --export-dsn] [--json out.json]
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
)

_AT_PIN_RE = re.compile(r"^(.+)@(\d+)$")
_DUP_REF_RE = re.compile(r"^(.+)_(\d+)$")
_FP_GRAPHIC_HEADS = frozenset({"fp_line", "fp_rect", "fp_circle", "fp_arc", "fp_poly"})
_TOP_SILK_LAYERS = frozenset({"F.SilkS", "F.Silkscreen"})
_BOT_SILK_LAYERS = frozenset({"B.SilkS", "B.Silkscreen"})


# ---------------------------------------------------------------------------
# Subprocess helpers (windowless on Windows, zero SWIG imports)
# ---------------------------------------------------------------------------

def _run_cmd(cmd: list[str], timeout: Optional[float] = 180.0) -> subprocess.CompletedProcess:
    kwargs: dict[str, Any] = {
        "capture_output": True,
        "text": True,
        "encoding": "utf-8",
        "errors": "replace",
        "check": False,
        "timeout": timeout,
    }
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


def find_kicad_python(explicit: Optional[str] = None) -> Optional[str]:
    if explicit:
        return explicit if os.path.isfile(explicit) else None
    for cand in KICAD_PYTHON_CANDIDATES:
        if os.path.isfile(cand):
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

    # Iterative stack-based parser to handle deep or huge files without Python recursion limits.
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
# Native `.kicad_pcb` + `.kicad_pro` + `.kicad_dru` extraction
# ---------------------------------------------------------------------------

def _kicad_rotate_point(x: float, y: float, deg: float) -> tuple[float, float]:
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


def _node_is_locked(node: SExprNode) -> tuple[bool, str]:
    """Return `(is_locked, dialect)` where dialect is `""`, `"bare"`, or `"yes_no"`."""
    for child in node.items[1:]:
        if not child.is_list and child.atom == "locked":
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


def _pad_world_bbox_um(x_um: float, y_um: float, sx_um: float, sy_um: float, rot_deg: float) -> tuple[float, float, float, float]:
    hx, hy = sx_um * 0.5, sy_um * 0.5
    corners = [
        _kicad_rotate_point(-hx, -hy, rot_deg),
        _kicad_rotate_point(hx, -hy, rot_deg),
        _kicad_rotate_point(hx, hy, rot_deg),
        _kicad_rotate_point(-hx, hy, rot_deg),
    ]
    xs = [x_um + cx for cx, _ in corners]
    ys = [y_um + cy for _, cy in corners]
    return min(xs), min(ys), max(xs), max(ys)


def _bboxes_overlap(a: tuple[float, float, float, float], b: tuple[float, float, float, float], tol_um: float = 0.5) -> bool:
    return not (a[2] < b[0] - tol_um or b[2] < a[0] - tol_um or a[3] < b[1] - tol_um or b[3] < a[1] - tol_um)


def _fp_graphic_world_bbox_um(
    gfx: SExprNode, fp_x_um: float, fp_y_um: float, fp_rot_deg: float
) -> Optional[tuple[float, float, float, float]]:
    pts: list[tuple[float, float]] = []
    head = gfx.head()
    if head in ("fp_line", "fp_rect", "fp_arc"):
        for tag in ("start", "mid", "end"):
            n = gfx.find(tag)
            if n is not None:
                x, y = n.number_at(1), n.number_at(2)
                if x is not None and y is not None:
                    rx, ry = _kicad_rotate_point(x * 1000.0, y * 1000.0, fp_rot_deg)
                    pts.append((fp_x_um + rx, fp_y_um + ry))
    elif head == "fp_circle":
        c = gfx.find("center")
        e = gfx.find("end")
        if c is not None and e is not None:
            cx, cy = c.number_at(1), c.number_at(2)
            ex, ey = e.number_at(1), e.number_at(2)
            if None not in (cx, cy, ex, ey):
                r_um = math.hypot((ex - cx) * 1000.0, (ey - cy) * 1000.0)
                rx, ry = _kicad_rotate_point(cx * 1000.0, cy * 1000.0, fp_rot_deg)
                wx, wy = fp_x_um + rx, fp_y_um + ry
                return wx - r_um, wy - r_um, wx + r_um, wy + r_um
    elif head == "fp_poly":
        pts_node = gfx.find("pts")
        if pts_node is not None:
            for p in pts_node.items[1:]:
                if p.is_list and p.head() == "xy":
                    x, y = p.number_at(1), p.number_at(2)
                    if x is not None and y is not None:
                        rx, ry = _kicad_rotate_point(x * 1000.0, y * 1000.0, fp_rot_deg)
                        pts.append((fp_x_um + rx, fp_y_um + ry))
    if not pts:
        return None
    w_node = gfx.find("width")
    stroke = gfx.find("stroke")
    w_mm = 0.0
    if stroke is not None:
        sw = stroke.find("width")
        if sw is not None and sw.number_at(1) is not None:
            w_mm = sw.number_at(1) or 0.0
    elif w_node is not None and w_node.number_at(1) is not None:
        w_mm = w_node.number_at(1) or 0.0
    half_w = w_mm * 500.0
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    return min(xs) - half_w, min(ys) - half_w, max(xs) + half_w, max(ys) + half_w


def _extract_silkscreen_hashes(raw: str, root: SExprNode) -> dict[str, Any]:
    """Hash exact raw byte slices of every top-level and footprint-level F.SilkS & B.SilkS item."""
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
        return {"has_project": False, "board_rules": {}, "net_classes": []}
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
    classes: list[dict[str, Any]] = []
    for c in (data.get("net_settings") or {}).get("classes") or []:
        entry: dict[str, Any] = {"name": str(c.get("name", ""))}
        if isinstance(c.get("track_width"), (int, float)):
            entry["track_width_um"] = round(float(c["track_width"]) * 1000.0, 3)
        if isinstance(c.get("clearance"), (int, float)):
            entry["clearance_um"] = round(float(c["clearance"]) * 1000.0, 3)
        classes.append(entry)
    classes.sort(key=lambda c: c["name"])
    return {"has_project": True, "board_rules": board_rules, "net_classes": classes}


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
    segments_count = 0
    arcs_count = 0
    vias_count = 0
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
                cu_layers = _expand_copper_layers(padn.find("layers"), copper_layers)
                nid, net_name, named_only = _resolve_net(padn.find("net"), None, id_to_name)
                saw_named_only = saw_named_only or named_only
                dl_node = padn.find("die_length")
                die_len_um = (dl_node.number_at(1) * 1000.0) if (dl_node and dl_node.number_at(1) is not None) else None
                if die_len_um is not None:
                    die_length_pads += 1
                track_lock(padn)
                bbox = _pad_world_bbox_um(wx, wy, sx, sy, prot)
                pad_rec = {
                    "ref": ref,
                    "pad_number": pnum,
                    "pad_type": ptype,
                    "pad_shape": pshape,
                    "x_um": round(wx, 3),
                    "y_um": round(wy, 3),
                    "size_x_um": round(sx, 3),
                    "size_y_um": round(sy, 3),
                    "copper_layers": cu_layers,
                    "net_id": nid,
                    "net_name": net_name,
                    "bbox": bbox,
                }
                fp_pads.append(pad_rec)
                pads.append(pad_rec)
                if pnum and net_name:
                    pad_num_counts[pnum] += 1

            for pnum, cnt in sorted(pad_num_counts.items()):
                if cnt > 1:
                    duplicate_pad_numbers.append({"ref": ref, "pad_number": pnum, "count": cnt})

            # Footprint <no net> copper graphics (e.g. esp_prog U2-2, watchy AE1-1/AE1-2)
            overlapped_pads: dict[tuple[str, str, str], int] = {}
            for child in item.items[1:]:
                if not child.is_list or child.head() not in _FP_GRAPHIC_HEADS:
                    continue
                ln = child.find("layer")
                glayer = ln.atom_at(1) if ln is not None else ""
                if not glayer.endswith(".Cu"):
                    continue
                footprint_cu_graphics_count += 1
                gbbox = _fp_graphic_world_bbox_um(child, fp_x_um, fp_y_um, fp_rot)
                if gbbox is None:
                    continue
                for p in fp_pads:
                    if glayer in p["copper_layers"] and _bboxes_overlap(gbbox, p["bbox"], tol_um=1.0):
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
            segments_count += 1
            track_lock(item)
            _, _, named_only = _resolve_net(item.find("net"), None, id_to_name)
            saw_named_only = saw_named_only or named_only
        elif h == "arc":
            arcs_count += 1
            track_lock(item)
            _, _, named_only = _resolve_net(item.find("net"), None, id_to_name)
            saw_named_only = saw_named_only or named_only
        elif h == "via":
            vias_count += 1
            track_lock(item)
            _, _, named_only = _resolve_net(item.find("net"), None, id_to_name)
            saw_named_only = saw_named_only or named_only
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

    # Detect physically overlapping same-net pads (e.g. glasgow_revC J1 A4/B9 and A9/B4)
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
                if _bboxes_overlap(pa["bbox"], pb["bbox"], tol_um=-0.5):
                    dist_um = round(math.hypot(pa["x_um"] - pb["x_um"], pa["y_um"] - pb["y_um"]), 3)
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
            "segments": segments_count,
            "arcs": arcs_count,
            "vias": vias_count,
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
        "_id_to_name": id_to_name,
    }


def verify_lossless_roundtrip(raw: str, native: dict[str, Any]) -> tuple[dict[str, Any], str]:
    """Run zero-edit and synthetic segment add+remove lossless round-trip verification.

    Returns `(result_dict, restored_text)`.
    """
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
# KiCad 10.0.8 DRC Parity (`kicad-cli pcb drc --format json`)
# ---------------------------------------------------------------------------

def _copy_companion_rules(src_pcb: str, dst_pcb: str) -> None:
    src_stem = os.path.splitext(src_pcb)[0]
    dst_stem = os.path.splitext(dst_pcb)[0]
    for ext in (".kicad_pro", ".kicad_dru"):
        src = src_stem + ext
        if os.path.isfile(src):
            shutil.copyfile(src, dst_stem + ext)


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
        "unconnected_count": len(unconnected),
        "violation_types": dict(sorted(by_type.items())),
    }


def run_kicad_drc(kicad_cli: str, pcb_path: str, out_json_path: str) -> dict[str, Any]:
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
    if not os.path.isfile(out_json_path):
        raise RuntimeError(f"kicad-cli drc produced no JSON (rc={proc.returncode}): {proc.stderr.strip()}")
    with open(out_json_path, encoding="utf-8") as f:
        return summarize_drc_json(json.load(f))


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


def _dsn_scale_to_um(unit: str, mult: float) -> float:
    u = unit.lower()
    if u == "um":
        return 1.0 / mult
    if u == "mm":
        return 1000.0 / mult
    if u == "mil":
        return 25.4 / mult
    if u == "inch":
        return 25400.0 / mult
    return 1.0 / mult


def _split_dsn_pin_token(tok: Any, known_refs: set[str]) -> tuple[str, str]:
    if isinstance(tok, tuple):
        return tok[0], tok[1]
    s = str(tok)
    # Prefer longest known footprint reference prefix when a ref itself contains '-'.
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


def extract_dsn_summary(dsn_text: str) -> dict[str, Any]:
    tree = parse_dsn_sexpr(dsn_text)
    if not tree or tree[0] != "pcb":
        raise ValueError("expected top-level (pcb ...) in Specctra DSN")

    scale_um = 1.0
    for item in tree[1:]:
        if isinstance(item, list) and len(item) >= 3 and item[0] == "resolution":
            try:
                scale_um = _dsn_scale_to_um(str(item[1]), float(item[2]))
            except ValueError:
                pass
            break

    copper_layers: list[str] = []
    default_width_um: Optional[float] = None
    default_clearance_um: Optional[float] = None
    known_refs: set[str] = set()
    classes: list[dict[str, Any]] = []
    nets: dict[str, list[dict[str, Any]]] = {}
    at_mangled_pins: list[str] = []
    wire_segments = 0
    wiring_vias = 0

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
                                elif r[0] == "clearance" and default_clearance_um is None:
                                    default_clearance_um = round(float(r[1]) * scale_um, 3)
                            except ValueError:
                                pass
        elif sh == "placement":
            for comp in sec[1:]:
                if isinstance(comp, list) and comp and comp[0] == "component":
                    for pl in comp[2:]:
                        if isinstance(pl, list) and len(pl) >= 2 and pl[0] == "place":
                            known_refs.add(str(pl[1]))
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
                                m = _AT_PIN_RE.match(raw_pin)
                                base_pin = m.group(1) if m else raw_pin
                                is_mangled = m is not None
                                if is_mangled:
                                    at_mangled_pins.append(f"{ref}-{raw_pin}")
                                pin_list.append({
                                    "ref": ref,
                                    "raw_pin": raw_pin,
                                    "base_pin": base_pin,
                                    "at_mangled": is_mangled,
                                })
                    nets[net_name] = pin_list
                elif item[0] == "class" and len(item) >= 2:
                    cname = str(item[1])
                    cw: Optional[float] = None
                    cc: Optional[float] = None
                    for sub in item[2:]:
                        if isinstance(sub, list) and sub and sub[0] == "rule":
                            for r in sub[1:]:
                                if isinstance(r, list) and len(r) >= 2:
                                    try:
                                        if r[0] == "width":
                                            cw = round(float(r[1]) * scale_um, 3)
                                        elif r[0] == "clearance" and cc is None:
                                            cc = round(float(r[1]) * scale_um, 3)
                                    except ValueError:
                                        pass
                    classes.append({"name": cname, "width_um": cw, "clearance_um": cc})
        elif sh == "wiring":
            for item in sec[1:]:
                if not isinstance(item, list) or not item:
                    continue
                if item[0] == "wire":
                    for sub in item[1:]:
                        if isinstance(sub, list) and sub and sub[0] == "path":
                            # (path LAYER WIDTH x1 y1 x2 y2 ...) -> (num_coords/2 - 1) segments
                            n_pts = max(0, (len(sub) - 3) // 2)
                            wire_segments += max(1, n_pts - 1) if n_pts >= 2 else 0
                elif item[0] == "via":
                    wiring_vias += 1

    classes.sort(key=lambda c: c["name"])
    at_mangled_pins.sort()
    return {
        "copper_layers": copper_layers,
        "default_width_um": default_width_um,
        "default_clearance_um": default_clearance_um,
        "classes": classes,
        "nets": nets,
        "pins_total": sum(len(v) for v in nets.values()),
        "at_mangled_pin_count": len(at_mangled_pins),
        "at_mangled_pins_sample": at_mangled_pins[:12],
        "wire_segments": wire_segments,
        "wiring_vias": wiring_vias,
    }


def _dsn_net_name(native_net: str) -> str:
    """KiCad ExportSpecctraDSN escapes `"` inside net names as `''`."""
    return native_net.replace('"', "''")


def compare_native_vs_dsn(native: dict[str, Any], dsn: dict[str, Any]) -> dict[str, Any]:
    """Compare native `.kicad_pcb` facts against a KiCad-exported Specctra `.dsn`."""
    native_nets: dict[str, Counter[tuple[str, str]]] = defaultdict(Counter)
    native_unnumbered_net_pads = 0
    for p in native["_pads"]:
        if not p["net_name"]:
            continue
        if not p["pad_number"]:
            native_unnumbered_net_pads += 1
            continue
        native_nets[_dsn_net_name(p["net_name"])][(p["ref"], p["pad_number"])] += 1

    sf = native["structural_features"]
    dup_ref_bases = {d["ref"] for d in sf["duplicate_footprint_references"]}
    dsn_synthetic_no_nets: list[str] = []
    dsn_dup_ref_mangled_pins: list[str] = []

    dsn_nets: dict[str, Counter[tuple[str, str]]] = {}
    for nname, plist in dsn["nets"].items():
        if nname.startswith("@:no_net_") and not plist:
            dsn_synthetic_no_nets.append(nname)
            continue
        ctr: Counter[tuple[str, str]] = Counter()
        for entry in plist:
            ref = entry["ref"]
            m_ref = _DUP_REF_RE.match(ref)
            if m_ref and m_ref.group(1) in dup_ref_bases:
                dsn_dup_ref_mangled_pins.append(f"{ref}-{entry['raw_pin']}")
                ref = m_ref.group(1)
            ctr[(ref, entry["base_pin"])] += 1
        dsn_nets[nname] = ctr
    dsn_synthetic_no_nets.sort()
    dsn_dup_ref_mangled_pins.sort()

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

    # Note: KiCad's DSN exporter omits empty/0-pin nets and may strip existing copper when
    # exported via `prepare`. We record wiring parity transparently either way.
    nat_segs = native["counts"]["segments"]
    nat_arcs = native["counts"]["arcs"]
    nat_vias = native["counts"]["vias"]
    dsn_segs = dsn["wire_segments"]
    dsn_vias = dsn["wiring_vias"]
    if dsn_segs == 0 and dsn_vias == 0 and (nat_segs > 0 or nat_vias > 0):
        wiring_mode = "stripped_dsn"
    else:
        wiring_mode = "full_board_dsn"

    layer_parity_ok = (
        native["copper_layers"] == dsn["copper_layers"]
        or native["copper_layer_dsn_names"] == dsn["copper_layers"]
    )
    net_parity_ok = not only_native_nets and not only_dsn_nets
    pad_parity_ok = not pad_mismatches

    native_dup_extra = sum(d["count"] - 1 for d in sf["duplicate_pad_numbers"])

    return {
        "compared": True,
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
        "structural_deltas": {
            "dsn_at_mangled_pin_count": dsn["at_mangled_pin_count"],
            "dsn_at_mangled_pins_sample": dsn["at_mangled_pins_sample"],
            "native_duplicate_pad_extra_entries": native_dup_extra,
            "dsn_duplicate_ref_mangled_count": len(dsn_dup_ref_mangled_pins),
            "dsn_duplicate_ref_mangled_pins": dsn_dup_ref_mangled_pins,
            "dsn_synthetic_no_nets": dsn_synthetic_no_nets,
            "overlapping_same_net_pad_pairs": len(sf["overlapping_same_net_pads"]),
            "overlapping_same_net_pads": sf["overlapping_same_net_pads"],
            "footprint_copper_graphic_overlaps_count": len(sf["footprint_copper_graphic_overlaps"]),
            "footprint_copper_graphic_overlaps": sf["footprint_copper_graphic_overlaps"],
        },
        "existing_copper": {
            "wiring_mode": wiring_mode,
            "native_segments": nat_segs,
            "native_arcs": nat_arcs,
            "native_vias": nat_vias,
            "dsn_wire_segments": dsn_segs,
            "dsn_vias": dsn_vias,
        },
        "rules": {
            "dsn_default_width_um": dsn["default_width_um"],
            "dsn_default_clearance_um": dsn["default_clearance_um"],
            "dsn_class_count": len(dsn["classes"]),
            "native_has_project": native["rules"]["project"]["has_project"],
            "native_project_class_count": len(native["rules"]["project"]["net_classes"]),
            "native_dru_rule_count": native["rules"]["dru"]["rule_count"],
        },
    }


def export_dsn_via_external_kicad_python(kicad_python: str, pcb_path: str, dsn_path: str) -> None:
    """Invoke KiCad's external Python interpreter in a subprocess to export a Specctra `.dsn`."""
    script = (
        "import pcbnew, sys\n"
        "b = pcbnew.LoadBoard(sys.argv[1])\n"
        "if not pcbnew.ExportSpecctraDSN(b, sys.argv[2]):\n"
        "    raise SystemExit('ExportSpecctraDSN failed')\n"
    )
    proc = _run_cmd([kicad_python, "-c", script, pcb_path, dsn_path])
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
    workdir: Optional[str] = None,
) -> dict[str, Any]:
    board_name = os.path.splitext(os.path.basename(pcb_path))[0]
    stem = os.path.splitext(pcb_path)[0]
    with open(pcb_path, encoding="utf-8", newline="") as f:
        raw = f.read()
    pro_text = _read_optional_text(stem + ".kicad_pro")
    dru_text = _read_optional_text(stem + ".kicad_dru")

    native = extract_native_board(raw, board_name=board_name, pro_text=pro_text, dru_text=dru_text)
    roundtrip, restored_text = verify_lossless_roundtrip(raw, native)

    drc_result: dict[str, Any] = {"checked": False}
    dsn_result: dict[str, Any] = {"compared": False}

    def _run_with_dir(wdir: str) -> None:
        nonlocal drc_result, dsn_result
        if run_drc:
            if not kicad_cli:
                raise RuntimeError("kicad-cli not found for --drc parity check")
            drc_result = check_drc_parity(kicad_cli, pcb_path, restored_text, wdir, board_name)
        eff_dsn = dsn_path
        if eff_dsn is None and export_dsn_python:
            eff_dsn = os.path.join(wdir, board_name + ".dsn")
            export_dsn_via_external_kicad_python(export_dsn_python, pcb_path, eff_dsn)
        if eff_dsn and os.path.isfile(eff_dsn):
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
        and (not drc_result["checked"] or drc_result["parity_ok"])
        and (
            not dsn_result["compared"]
            or (
                dsn_result["copper_layer_parity_ok"]
                and dsn_result["net_parity_ok"]
                and dsn_result["pad_parity_ok"]
            )
        )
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
        "structural_features": native["structural_features"],
        "rules": native["rules"],
        "drc_parity": drc_result,
        "dsn_parity": dsn_result,
    }


def build_report(rows: list[dict[str, Any]]) -> dict[str, Any]:
    rows_sorted = sorted(rows, key=lambda r: (0 if r["suite"] == "demos" else (1 if r["suite"] == "krt" else 2), r["board"]))
    drc_checked = [r for r in rows_sorted if r["drc_parity"].get("checked")]
    dsn_checked = [r for r in rows_sorted if r["dsn_parity"].get("compared")]
    return {
        "schema_version": SCHEMA_VERSION,
        "summary": {
            "boards_total": len(rows_sorted),
            "boards_ok": sum(1 for r in rows_sorted if r["ok"]),
            "zero_edit_byte_identical": sum(1 for r in rows_sorted if r["roundtrip"]["zero_edit_byte_identical"]),
            "add_remove_byte_identical": sum(1 for r in rows_sorted if r["roundtrip"]["add_remove_byte_identical"]),
            "silkscreen_preserved": sum(1 for r in rows_sorted if r["roundtrip"]["silkscreen_preserved"]),
            "drc_checked": len(drc_checked),
            "drc_parity_ok": sum(1 for r in drc_checked if r["drc_parity"]["parity_ok"]),
            "dsn_compared": len(dsn_checked),
            "dsn_pad_net_parity_ok": sum(
                1 for r in dsn_checked
                if r["dsn_parity"]["copper_layer_parity_ok"]
                and r["dsn_parity"]["net_parity_ok"]
                and r["dsn_parity"]["pad_parity_ok"]
            ),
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
            ok_dsn = dsn["copper_layer_parity_ok"] and dsn["net_parity_ok"] and dsn["pad_parity_ok"]
            dsn_cell = f"{'PASS' if ok_dsn else 'FAIL'} ({dsn['dsn_nets']}/{dsn['dsn_pins']})"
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
    ap.add_argument("--demos", action="store_true", help="Include the 8 KiCad demos")
    ap.add_argument("--demos-dir", help="Override KiCad demos directory")
    ap.add_argument("--krt", action="store_true", help="Include the 21 KRT corpus boards")
    ap.add_argument("--krt-dir", help="Override KRT corpus directory")
    ap.add_argument("--all-29", action="store_true", help="Check all 29 benchmark boards (8 demos + 21 KRT)")
    ap.add_argument("--drc", action="store_true", help="Run kicad-cli pcb drc parity on original vs round-tripped")
    ap.add_argument("--kicad-cli", help="Explicit path to kicad-cli executable")
    ap.add_argument("--export-dsn", action="store_true", help="Export DSN via external KiCad Python subprocess")
    ap.add_argument("--kicad-python", help="Explicit path to KiCad's external Python executable for --export-dsn")
    ap.add_argument("--out", help="Optional scratch directory for temporary round-trip artifacts")
    ap.add_argument("--json", dest="json_out", help="Write deterministic path-free JSON report to file")
    ap.add_argument("--markdown", dest="md_out", help="Write Markdown summary table to file")
    ap.add_argument("--print-table", action="store_true", help="Print Markdown summary table to stdout")
    ap.add_argument("--strict", action="store_true", help="Return exit code 1 if any board fails")
    args = ap.parse_args(argv)

    targets: list[tuple[str, str]] = []
    if args.all_29 or args.demos:
        for p in discover_demo_boards(args.demos_dir):
            targets.append(("demos", p))
    if args.all_29 or args.krt:
        for p in discover_krt_boards(args.krt_dir):
            targets.append(("krt", p))
    for p in args.pcb:
        targets.append(("custom", p))

    if not targets:
        print("native_roundtrip_check: no boards selected (pass --pcb, --demos, --krt, or --all-29)", file=sys.stderr)
        return 2

    kcli = find_kicad_cli(args.kicad_cli) if args.drc else None
    if args.drc and not kcli:
        print("native_roundtrip_check: --drc requested but kicad-cli was not found", file=sys.stderr)
        return 2
    kpy = find_kicad_python(args.kicad_python) if args.export_dsn else None
    if args.export_dsn and not kpy:
        print("native_roundtrip_check: --export-dsn requested but KiCad Python was not found", file=sys.stderr)
        return 2

    rows: list[dict[str, Any]] = []
    for suite, pcb_path in targets:
        stem = os.path.splitext(os.path.basename(pcb_path))[0]
        dsn_for_board = args.dsn if (args.dsn and len(targets) == 1) else None
        if dsn_for_board is None and args.dsn_dir:
            cand = os.path.join(args.dsn_dir, stem + ".dsn")
            if os.path.isfile(cand):
                dsn_for_board = cand
        rows.append(
            check_board(
                pcb_path,
                suite=suite,
                dsn_path=dsn_for_board,
                export_dsn_python=kpy if dsn_for_board is None else None,
                kicad_cli=kcli,
                run_drc=args.drc,
                workdir=args.out,
            )
        )

    report = build_report(rows)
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
