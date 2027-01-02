#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Companion mobile & tablet touch client server for HyperRoute (Plan Item 1113).

Provides an authenticated LAN/TLS HTTP(S) server + offline-capable PWA shell for
touch-first KiCad 10.0.9 schematic & PCB inspection/editing, live KiCad DRC/ERC,
safe Git clone & project management, My Parts browsing, local AI Agent inspection,
and Item 1109-compatible interactive 3D + Animated Exploded Layer Stackup viewing.

Security defaults:
  * Binds to 127.0.0.1 by default (or one explicit private LAN IPv4 interface).
  * Optional TLS 1.2+ (--tls-cert / --tls-key).
  * Strict Host, Origin, and Sec-Fetch-Site validation (same-origin only).
  * Constant-time pairing & session token checks via hmac.compare_digest.
  * Every session defaults to View Only (edit_unlocked=False); all mutating
    endpoints refuse with 403 while View Only is active and 401 when unauthenticated.
  * Session revocation, disconnect, or lease expiry automatically releases all
    edit locks and clears session undo/redo buffers with zero dangling state.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
import hashlib
import hmac
from http.server import BaseHTTPRequestHandler, HTTPServer
import ipaddress
import json
import math
import os
from pathlib import Path
import re
import secrets
import shutil
import socketserver
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from typing import Any, Callable
import urllib.parse
import uuid

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import kicad_noswig as kn  # noqa: E402

ASSETS_DIR = TOOLS_DIR / "mobile_companion_assets"
LOOPBACK = "127.0.0.1"
PRIVATE_NETS = tuple(
    ipaddress.IPv4Network(cidr)
    for cidr in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")
)
MAX_BODY_BYTES = 2 << 20
MAX_DOC_BYTES = 32 << 20
DRC_UNCONNECTED_CAP = kn.DRC_UNCONNECTED_CAP
EXPLODED_SCHEMA = "kr.exploded_turntable.v1"

STATIC_ASSETS: dict[str, tuple[str, str]] = {
    "/": ("index.html", "text/html; charset=utf-8"),
    "/index.html": ("index.html", "text/html; charset=utf-8"),
    "/manifest.webmanifest": ("manifest.webmanifest", "application/manifest+json; charset=utf-8"),
    "/sw.js": ("sw.js", "application/javascript; charset=utf-8"),
    "/styles.css": ("styles.css", "text/css; charset=utf-8"),
    "/app.js": ("app.js", "application/javascript; charset=utf-8"),
    "/icon.svg": ("icon.svg", "image/svg+xml"),
}

# Item 1109 exact inner-layer palette (R, G, B, A).
_ITEM1109_INNER_PALETTE: tuple[tuple[int, int, int, int], ...] = (
    (56, 206, 214, 235),   # In1 cyan
    (240, 184, 56, 235),   # In2 amber
    (182, 118, 242, 235),  # In3 violet
    (86, 216, 128, 235),   # In4 mint
    (244, 132, 72, 235),   # In5 tangerine
    (236, 102, 174, 235),  # In6 magenta
    (134, 198, 72, 235),   # In7 lime
    (102, 164, 236, 235),  # In8 sky
    (238, 164, 112, 235),  # In9 peach
    (152, 146, 242, 235),  # In10 periwinkle
)

# Built-in touch-friendly starter parts for "My Parts" browser & Part placement tool.
BUILTIN_PARTS: list[dict[str, Any]] = [
    {
        "id": "builtin:R_0603",
        "name": "Resistor 0603 (10k)",
        "category": "Passive",
        "kind": "both",
        "ref_prefix": "R",
        "value": "10k",
        "footprint": "Resistor_SMD:R_0603_1608Metric",
        "lib_id": "Device:R",
        "package": "0603 SMD",
        "pins": 2,
        "description": "General-purpose 10k 0603 chip resistor",
    },
    {
        "id": "builtin:C_0603",
        "name": "Capacitor 0603 (100nF)",
        "category": "Passive",
        "kind": "both",
        "ref_prefix": "C",
        "value": "100nF",
        "footprint": "Capacitor_SMD:C_0603_1608Metric",
        "lib_id": "Device:C",
        "package": "0603 SMD",
        "pins": 2,
        "description": "Decoupling 100nF X7R MLCC capacitor",
    },
    {
        "id": "builtin:L_0805",
        "name": "Inductor 0805 (10uH)",
        "category": "Passive",
        "kind": "both",
        "ref_prefix": "L",
        "value": "10uH",
        "footprint": "Inductor_SMD:L_0805_2012Metric",
        "lib_id": "Device:L",
        "package": "0805 SMD",
        "pins": 2,
        "description": "Compact 0805 power/filter inductor",
    },
    {
        "id": "builtin:LED_0603",
        "name": "LED 0603 Green",
        "category": "Opto",
        "kind": "both",
        "ref_prefix": "D",
        "value": "LED_Green",
        "footprint": "LED_SMD:LED_0603_1608Metric",
        "lib_id": "Device:LED",
        "package": "0603 SMD",
        "pins": 2,
        "description": "Status indicator green LED",
    },
    {
        "id": "builtin:TP_1MM",
        "name": "Test Point 1.0mm",
        "category": "Test",
        "kind": "pcb",
        "ref_prefix": "TP",
        "value": "TestPoint",
        "footprint": "TestPoint:TestPoint_Pad_D1.0mm",
        "lib_id": "Connector:TestPoint",
        "package": "Pad D1.0mm",
        "pins": 1,
        "description": "Single probe test point on F.Cu",
    },
    {
        "id": "builtin:CONN_1X02",
        "name": "Header 1x02 (2.54mm THT)",
        "category": "Connector",
        "kind": "both",
        "ref_prefix": "J",
        "value": "Conn_01x02",
        "footprint": "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical",
        "lib_id": "Connector:Conn_01x02",
        "package": "2.54mm THT",
        "pins": 2,
        "description": "2-pin vertical through-hole header",
    },
]

CAMERA_PRESETS: dict[str, dict[str, Any]] = {
    "Top": {"yaw_deg": 0.0, "pitch_deg": 89.5, "zoom": 1.0, "explode_t": 0.0},
    "Bottom": {"yaw_deg": 0.0, "pitch_deg": -89.5, "zoom": 1.0, "explode_t": 0.0},
    "THT": {"yaw_deg": -28.0, "pitch_deg": 14.0, "zoom": 1.15, "explode_t": 0.45},
    "Perspective": {"yaw_deg": -35.0, "pitch_deg": 32.0, "zoom": 1.0, "explode_t": 0.0},
}


class CompanionError(Exception):
    """Structured API error carrying an HTTP status code and machine-readable code."""

    def __init__(self, status: int, message: str, code: str = "error") -> None:
        super().__init__(message)
        self.status = status
        self.message = message
        self.code = code


# ---------------------------------------------------------------------------
# Security, networking, path, and Git URL validation
# ---------------------------------------------------------------------------

def local_address(bind: str = LOOPBACK, allow_lan_interface: str | None = None) -> str:
    """Restrict binding to 127.0.0.1 or one explicitly allowed private LAN IPv4 address."""
    if allow_lan_interface is not None:
        if bind not in (LOOPBACK, "0.0.0.0", allow_lan_interface) or allow_lan_interface == LOOPBACK:
            raise ValueError("Expected a single private LAN interface")
        bind = allow_lan_interface
    address = ipaddress.IPv4Address(bind)
    if bind != str(address) or (bind != LOOPBACK and not any(address in net for net in PRIVATE_NETS)):
        raise ValueError("Expected 127.0.0.1 or a private LAN IPv4 address")
    return bind


def safe_rel_path(
    root: Path,
    rel: str,
    *,
    allow_missing: bool = False,
    allowed_exts: tuple[str, ...] | None = None,
) -> Path:
    """Validate and resolve a workspace-relative path without traversal or symlink escape."""
    if not isinstance(rel, str) or not rel or rel.strip() != rel:
        raise CompanionError(400, "Invalid path", "invalid_path")
    if any(c in rel for c in ("\x00", "\\", ":")) or rel.startswith("/"):
        raise CompanionError(400, "Path traversal or absolute path refused", "invalid_path")
    parts = rel.split("/")
    if any(not p or p in (".", "..") or p.startswith(".") for p in parts):
        raise CompanionError(400, "Unsafe or hidden path segment refused", "invalid_path")
    if allowed_exts is not None and not rel.endswith(allowed_exts):
        raise CompanionError(400, f"File extension must be one of {allowed_exts}", "invalid_extension")

    root_resolved = root.resolve(strict=True)
    current = root_resolved
    for idx, part in enumerate(parts):
        current = current / part
        if current.is_symlink():
            raise CompanionError(403, "Symlink path refused", "symlink_refused")
        if idx < len(parts) - 1 and current.exists() and not current.is_dir():
            raise CompanionError(400, "Path parent is not a directory", "invalid_path")

    resolved = current.resolve(strict=not allow_missing)
    if not resolved.is_relative_to(root_resolved):
        raise CompanionError(403, "Path escapes workspace root", "path_escape")
    if not allow_missing and not resolved.is_file():
        raise CompanionError(404, "File not found", "not_found")
    return resolved


def validate_git_clone_url(
    url: str,
    allowed_clone_roots: list[Path] | None = None,
) -> tuple[str, bool]:
    """Validate a Git clone URL or local path. Returns (normalized_source, is_local)."""
    if not isinstance(url, str):
        raise CompanionError(400, "Clone URL must be a string", "invalid_git_url")
    cleaned = url.strip()
    if not cleaned or len(cleaned) > 1024:
        raise CompanionError(400, "Clone URL is empty or too long", "invalid_git_url")
    if cleaned.startswith("-") or any(c in cleaned for c in ("\x00", "\n", "\r", "\t")):
        raise CompanionError(400, "Unsafe Git URL characters or option injection refused", "invalid_git_url")

    lowered = cleaned.lower()
    if lowered.startswith(("ext::", "fd::", "javascript:", "data:", "http://", "ftp://")):
        raise CompanionError(400, "Disallowed Git transport scheme", "unsafe_git_scheme")

    if lowered.startswith("https://"):
        if " " in cleaned:
            raise CompanionError(400, "Whitespace in HTTPS Git URL refused", "invalid_git_url")
        parsed = urllib.parse.urlparse(cleaned)
        host = (parsed.hostname or "").strip().lower()
        if not host or parsed.username or parsed.password or not parsed.path or parsed.path == "/":
            raise CompanionError(400, "Invalid HTTPS Git repository URL", "invalid_git_url")
        if host in ("localhost", "localhost.localdomain") or host.endswith(".local"):
            raise CompanionError(400, "Local/internal HTTPS host refused", "unsafe_git_host")
        try:
            ip = ipaddress.ip_address(host)
            if ip.is_private or ip.is_loopback or ip.is_link_local or ip.is_reserved or ip.is_multicast:
                raise CompanionError(400, "Non-public IP address refused for HTTPS clone", "unsafe_git_host")
        except ValueError:
            if not re.fullmatch(r"[a-z0-9](?:[a-z0-9.-]{0,251}[a-z0-9])?", host) or "." not in host:
                raise CompanionError(400, "Invalid Git host name", "unsafe_git_host")
        if ".." in parsed.path.split("/"):
            raise CompanionError(400, "Path traversal in Git URL refused", "invalid_git_url")
        return cleaned, False

    # Local path or file:// URL — strictly confined to allowed_clone_roots.
    roots = [r.resolve() for r in (allowed_clone_roots or [])]
    if not roots:
        raise CompanionError(400, "Local Git clone roots are not enabled", "unsafe_git_scheme")

    if lowered.startswith("file://"):
        parsed = urllib.parse.urlparse(cleaned)
        if parsed.netloc not in ("", "localhost"):
            raise CompanionError(400, "Remote file:// host refused", "invalid_git_url")
        raw_path = urllib.parse.unquote(parsed.path)
    elif "://" in cleaned:
        raise CompanionError(400, "Unsupported Git URL scheme", "unsafe_git_scheme")
    else:
        raw_path = cleaned

    if ".." in Path(raw_path).parts:
        raise CompanionError(400, "Path traversal in local Git path refused", "invalid_git_url")

    candidate = Path(raw_path)
    if not candidate.is_absolute():
        # Resolve relative to the first allowed clone root.
        candidate = roots[0] / candidate
    if not candidate.exists():
        raise CompanionError(404, "Local Git repository not found", "repo_not_found")

    resolved = candidate.resolve(strict=True)
    if not any(resolved.is_relative_to(r) for r in roots):
        raise CompanionError(403, "Local Git source outside allowed clone roots", "clone_root_refused")
    if not ((resolved / ".git").exists() or (resolved / "HEAD").is_file()):
        raise CompanionError(400, "Local path is not a Git repository", "not_git_repo")
    return str(resolved), True


def atomic_write_text(path: Path, text: str) -> None:
    """Atomically write UTF-8 text to `path` via sibling temp file + fsync + replace."""
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=f".{path.name}.", suffix=".tmp", dir=str(path.parent))
    tmp_path = Path(tmp_name)
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(text)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(tmp_path, path)
    except BaseException:
        try:
            tmp_path.unlink(missing_ok=True)
        except OSError:
            pass
        raise


def sha256_text(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def ensure_tls_context(cert_path: str | Path, key_path: str | Path) -> ssl.SSLContext:
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.load_cert_chain(certfile=str(cert_path), keyfile=str(key_path))
    return ctx


# ---------------------------------------------------------------------------
# Item 1109-compatible exploded 3D layer stackup helpers
# ---------------------------------------------------------------------------

def _is_ground_token(name: str) -> bool:
    low = name.strip().lower()
    return any(tok in low for tok in ("gnd", "ground", "vss", "dgnd", "agnd", "pgnd"))


def _is_power_token(name: str) -> bool:
    low = name.strip().lower()
    return any(tok in low for tok in ("pwr", "power", "vcc", "vdd", "3v3", "5v", "12v", "vbus", "+3", "+5"))


def exploded_layer_display_label(
    canonical_name: str,
    layer_index: int,
    total_layers: int,
    user_name: str = "",
    raw_type: str = "",
    dominant_zone_net: str = "",
) -> str:
    """Match Item 1109 `exploded_layer_display_label` contract."""
    if canonical_name == "F.Cu" or layer_index == 0:
        return "Front Copper"
    if canonical_name == "B.Cu" or (total_layers > 1 and layer_index == total_layers - 1):
        return "Back Copper"
    if user_name and user_name != canonical_name:
        if _is_ground_token(user_name):
            return "Ground"
        if _is_power_token(user_name):
            return "Power"
        return user_name
    if dominant_zone_net:
        if _is_ground_token(dominant_zone_net):
            return "Ground"
        if _is_power_token(dominant_zone_net):
            return "Power"
    if raw_type.strip().lower() == "power":
        return "Ground" if layer_index == 1 else "Power"
    return f"Inner {max(1, layer_index)}"


def exploded_layer_color(
    canonical_name: str,
    layer_index: int,
    total_layers: int,
    display_label: str,
) -> tuple[int, int, int, int]:
    """Match Item 1109 `exploded_layer_color` RGBA palette."""
    if canonical_name == "F.Cu" or layer_index == 0:
        return (232, 82, 74, 240)
    if canonical_name == "B.Cu" or (total_layers > 1 and layer_index == total_layers - 1):
        return (66, 152, 245, 240)
    if _is_ground_token(display_label):
        return (64, 206, 134, 235)
    if _is_power_token(display_label):
        return (240, 184, 56, 235)
    idx = max(0, layer_index - 1) % len(_ITEM1109_INNER_PALETTE)
    return _ITEM1109_INNER_PALETTE[idx]


def exploded_auto_layer_gap_mm(width_mm: float, height_mm: float, n_layers: int) -> float:
    span = max(10.0, width_mm, height_mm)
    layers = max(2, n_layers)
    target_total = min(64.0, max(12.0, span * 0.42))
    gap = target_total / float(layers - 1)
    return min(16.0, max(2.5, gap))


def exploded_layer_z_positions_mm(
    n_layers: int,
    board_thickness_mm: float,
    width_mm: float,
    height_mm: float,
    explode_t: float,
    assembled_z_mm: list[float] | None = None,
    max_layer_gap_mm: float = 0.0,
) -> list[float]:
    """Match Item 1109 `exploded_layer_z_positions_mm` top-to-bottom Z computation."""
    n = max(1, n_layers)
    t = min(1.0, max(0.0, float(explode_t)))
    half_t = max(0.2, board_thickness_mm * 0.5)

    if n == 1:
        assembled = [half_t]
    elif assembled_z_mm and len(assembled_z_mm) == n:
        assembled = list(assembled_z_mm)
        for i in range(1, n):
            if not (assembled[i] < assembled[i - 1] - 1e-4):
                frac = float(i) / float(n - 1)
                assembled[i] = half_t - frac * (2.0 * half_t)
    else:
        assembled = [half_t - (float(i) / float(n - 1)) * (2.0 * half_t) for i in range(n)]

    gap = max_layer_gap_mm if max_layer_gap_mm > 0.0 else exploded_auto_layer_gap_mm(width_mm, height_mm, n)
    extra_gap = gap * t
    center_idx = 0.5 * float(n - 1)
    return [round(assembled[i] + (center_idx - float(i)) * extra_gap, 4) for i in range(n)]


# ---------------------------------------------------------------------------
# Lossless KiCad 10.0.9 .kicad_pcb and .kicad_sch Parser & Editor
# ---------------------------------------------------------------------------

def _escape_kicad_str(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"').replace("\n", " ").replace("\r", " ")


def _fmt_num(val: float) -> str:
    rounded = round(float(val), 4)
    if rounded == 0.0:
        return "0"
    text = f"{rounded:.4f}".rstrip("0").rstrip(".")
    return text or "0"


def _find_root(text: str, expected_head: str) -> kn.SExpr:
    nodes = kn.parse_sexpr(text)
    if len(nodes) != 1 or not nodes[0].is_list or nodes[0].head != expected_head:
        raise CompanionError(400, f"Expected valid ({expected_head} ...) document", "invalid_kicad_syntax")
    return nodes[0]


def _extract_uuid(node: kn.SExpr, fallback: str) -> str:
    u = node.find("uuid")
    if u and len(u.items) >= 2:
        return u.atom(1, fallback)
    return fallback


def _transform_point(fx: float, fy: float, angle_deg: float, px: float, py: float) -> tuple[float, float]:
    # KiCad PCB footprint rotation rotates local pad coords counter-clockwise in screen-down Y.
    rad = math.radians(-angle_deg)
    ca, sa = math.cos(rad), math.sin(rad)
    return round(fx + px * ca - py * sa, 4), round(fy + px * sa + py * ca, 4)


def parse_kicad_pcb(text: str) -> dict[str, Any]:
    """Parse a KiCad 10.0.9 .kicad_pcb file into canvas, net, and 3D metadata."""
    root = _find_root(text, "kicad_pcb")
    version_node = root.find("version")
    gen_node = root.find("generator")
    general = root.find("general")
    thickness_mm = 1.6
    if general:
        th = general.find("thickness")
        if th:
            thickness_mm = max(0.2, th.num(1, 1.6))

    # Layers: order copper top-to-bottom (F.Cu=0, inner sorted by numeric ID, B.Cu last).
    raw_copper: list[tuple[int, str, str, str]] = []
    all_layers: list[dict[str, Any]] = []
    layers_node = root.find("layers")
    if layers_node:
        for child in layers_node.items[1:]:
            if not child.is_list or len(child.items) < 3:
                continue
            try:
                lid = int(child.atom(0))
            except ValueError:
                continue
            cname = child.atom(1)
            ltype = child.atom(2)
            uname = child.atom(3, "")
            is_cu = cname.endswith(".Cu")
            all_layers.append({
                "id": lid,
                "name": cname,
                "type": ltype,
                "user_name": uname,
                "is_copper": is_cu,
            })
            if is_cu:
                raw_copper.append((lid, cname, ltype, uname))

    if not raw_copper:
        raw_copper = [(0, "F.Cu", "signal", ""), (31, "B.Cu", "signal", "")]

    def _cu_sort_key(item: tuple[int, str, str, str]) -> tuple[int, int, str]:
        lid, cname, _, _ = item
        if cname == "F.Cu":
            return (0, lid, cname)
        if cname == "B.Cu":
            return (2, lid, cname)
        return (1, lid, cname)

    raw_copper.sort(key=_cu_sort_key)

    # Physical stackup Z positions if present.
    stackup_cu_z: list[float] | None = None
    setup = root.find("setup")
    if setup:
        stackup = setup.find("stackup")
        if stackup:
            cu_pos: dict[str, float] = {}
            depth = 0.0
            for lyr in stackup.find_all("layer"):
                lname = lyr.atom(1)
                th_n = lyr.find("thickness")
                th_v = th_n.num(1, 0.035) if th_n else 0.035
                if lname.endswith(".Cu"):
                    cu_pos[lname] = depth + th_v * 0.5
                depth += th_v
            if depth > 0.1 and len(cu_pos) == len(raw_copper):
                thickness_mm = round(depth, 4)
                half = depth * 0.5
                stackup_cu_z = [round(half - cu_pos[item[1]], 4) for item in raw_copper]

    # Nets table.
    nets: dict[int, str] = {0: ""}
    for net_node in root.find_all("net"):
        try:
            nid = int(net_node.atom(1))
        except ValueError:
            continue
        nets[nid] = net_node.atom(2, "")

    # Zones (for Item 1109 Ground/Power label inference).
    zone_net_counts: dict[str, dict[str, int]] = {}
    for z in root.find_all("zone"):
        if z.find("keepout") is not None:
            continue
        znet = z.find("net_name")
        net_name = znet.atom(1, "") if znet else ""
        if not net_name:
            continue
        zlayers: list[str] = []
        lnode = z.find("layer")
        if lnode and lnode.atom(1):
            zlayers.append(lnode.atom(1))
        lsnode = z.find("layers")
        if lsnode:
            for it in lsnode.items[1:]:
                if not it.is_list:
                    zlayers.append(it.value)
        for lyr in zlayers:
            zone_net_counts.setdefault(lyr, {})
            zone_net_counts[lyr][net_name] = zone_net_counts[lyr].get(net_name, 0) + 1

    copper_layers: list[dict[str, Any]] = []
    n_cu = len(raw_copper)
    for idx, (lid, cname, ltype, uname) in enumerate(raw_copper):
        dom_net = ""
        if cname in zone_net_counts:
            dom_net = sorted(zone_net_counts[cname].items(), key=lambda kv: (-kv[1], kv[0]))[0][0]
        label = exploded_layer_display_label(cname, idx, n_cu, uname, ltype, dom_net)
        rgba = exploded_layer_color(cname, idx, n_cu, label)
        copper_layers.append({
            "index": idx,
            "layer_index": idx,
            "id": lid,
            "name": cname,
            "canonical_name": cname,
            "label": label,
            "display_label": label,
            "type": ltype,
            "color": list(rgba),
            "hex": f"#{rgba[0]:02x}{rgba[1]:02x}{rgba[2]:02x}",
        })

    # Outline geometry (Edge.Cuts).
    outline: list[dict[str, Any]] = []
    xs: list[float] = []
    ys: list[float] = []

    def _track_pt(x: float, y: float) -> None:
        xs.append(x)
        ys.append(y)

    for tag in ("gr_rect", "gr_line", "gr_poly", "gr_circle"):
        for g in root.find_all(tag):
            lyr_node = g.find("layer")
            if not lyr_node or lyr_node.atom(1) != "Edge.Cuts":
                continue
            if tag == "gr_rect":
                st, en = g.find("start"), g.find("end")
                if st and en:
                    x1, y1 = st.num(1), st.num(2)
                    x2, y2 = en.num(1), en.num(2)
                    outline.append({"type": "rect", "x1": x1, "y1": y1, "x2": x2, "y2": y2})
                    _track_pt(x1, y1)
                    _track_pt(x2, y2)
            elif tag == "gr_line":
                st, en = g.find("start"), g.find("end")
                if st and en:
                    x1, y1 = st.num(1), st.num(2)
                    x2, y2 = en.num(1), en.num(2)
                    outline.append({"type": "line", "x1": x1, "y1": y1, "x2": x2, "y2": y2})
                    _track_pt(x1, y1)
                    _track_pt(x2, y2)
            elif tag == "gr_poly":
                pts_node = g.find("pts")
                if pts_node:
                    pts = [[p.num(1), p.num(2)] for p in pts_node.find_all("xy")]
                    if pts:
                        outline.append({"type": "poly", "points": pts})
                        for px, py in pts:
                            _track_pt(px, py)
            elif tag == "gr_circle":
                ct, en = g.find("center"), g.find("end")
                if ct and en:
                    cx, cy = ct.num(1), ct.num(2)
                    r = math.hypot(en.num(1) - cx, en.num(2) - cy)
                    outline.append({"type": "circle", "cx": cx, "cy": cy, "r": round(r, 4)})
                    _track_pt(cx - r, cy - r)
                    _track_pt(cx + r, cy + r)

    # Footprints and pads.
    footprints: list[dict[str, Any]] = []
    for fidx, fp in enumerate(root.find_all("footprint")):
        lib_id = fp.atom(1, "")
        lyr_n = fp.find("layer")
        fp_layer = lyr_n.atom(1, "F.Cu") if lyr_n else "F.Cu"
        at_n = fp.find("at")
        fx = at_n.num(1, 0.0) if at_n else 0.0
        fy = at_n.num(2, 0.0) if at_n else 0.0
        fang = at_n.num(3, 0.0) if at_n else 0.0
        ref = f"U{fidx + 1}"
        val = ""
        for prop in fp.find_all("property"):
            pkey = prop.atom(1)
            if pkey == "Reference":
                ref = prop.atom(2, ref)
            elif pkey == "Value":
                val = prop.atom(2, val)
        for ft in fp.find_all("fp_text"):
            tkey = ft.atom(1)
            if tkey == "reference":
                ref = ft.atom(2, ref)
            elif tkey == "value":
                val = ft.atom(2, val)

        fp_uuid = _extract_uuid(fp, f"fp-{fidx}")
        pads: list[dict[str, Any]] = []
        for pidx, pad in enumerate(fp.find_all("pad")):
            pnum = pad.atom(1, str(pidx + 1))
            ptype = pad.atom(2, "smd")
            pshape = pad.atom(3, "rect")
            pat = pad.find("at")
            lx = pat.num(1, 0.0) if pat else 0.0
            ly = pat.num(2, 0.0) if pat else 0.0
            bx, by = _transform_point(fx, fy, fang, lx, ly)
            psize = pad.find("size")
            pw = psize.num(1, 1.0) if psize else 1.0
            ph = psize.num(2, pw) if psize else pw
            pdrill = pad.find("drill")
            drill = pdrill.num(1, 0.0) if pdrill else 0.0
            players_n = pad.find("layers")
            players = [it.value for it in players_n.items[1:] if not it.is_list] if players_n else [fp_layer]
            pnet_n = pad.find("net")
            pnet_id = 0
            pnet_name = ""
            if pnet_n:
                try:
                    pnet_id = int(pnet_n.atom(1, "0"))
                except ValueError:
                    pnet_id = 0
                pnet_name = pnet_n.atom(2, nets.get(pnet_id, ""))
            pads.append({
                "id": _extract_uuid(pad, f"{fp_uuid}:pad:{pidx}"),
                "num": pnum,
                "type": ptype,
                "shape": pshape,
                "x": bx,
                "y": by,
                "w": pw,
                "h": ph,
                "drill": drill,
                "layers": players,
                "net_id": pnet_id,
                "net_name": pnet_name,
            })
            _track_pt(bx, by)

        _track_pt(fx, fy)
        footprints.append({
            "id": fp_uuid,
            "ref": ref,
            "value": val,
            "lib_id": lib_id,
            "layer": fp_layer,
            "x": round(fx, 4),
            "y": round(fy, 4),
            "angle": round(fang, 2),
            "pads": pads,
        })

    # Copper segments.
    segments: list[dict[str, Any]] = []
    for sidx, seg in enumerate(root.find_all("segment")):
        st, en = seg.find("start"), seg.find("end")
        if not st or not en:
            continue
        x1, y1 = st.num(1), st.num(2)
        x2, y2 = en.num(1), en.num(2)
        wn = seg.find("width")
        ln = seg.find("layer")
        nn = seg.find("net")
        nid = int(nn.num(1, 0)) if nn else 0
        lk = seg.find("locked")
        locked = lk is not None and lk.atom(1, "yes") != "no"
        segments.append({
            "id": _extract_uuid(seg, f"seg-{sidx}"),
            "x1": round(x1, 4),
            "y1": round(y1, 4),
            "x2": round(x2, 4),
            "y2": round(y2, 4),
            "width": wn.num(1, 0.2) if wn else 0.2,
            "layer": ln.atom(1, "F.Cu") if ln else "F.Cu",
            "net_id": nid,
            "net_name": nets.get(nid, ""),
            "locked": locked,
        })
        _track_pt(x1, y1)
        _track_pt(x2, y2)

    # Vias.
    vias: list[dict[str, Any]] = []
    for vidx, via in enumerate(root.find_all("via")):
        at_n = via.find("at")
        if not at_n:
            continue
        vx, vy = at_n.num(1), at_n.num(2)
        sn = via.find("size")
        dn = via.find("drill")
        lsn = via.find("layers")
        vlayers = [it.value for it in lsn.items[1:] if not it.is_list] if lsn else ["F.Cu", "B.Cu"]
        if len(vlayers) < 2:
            vlayers = ["F.Cu", "B.Cu"]
        nn = via.find("net")
        nid = int(nn.num(1, 0)) if nn else 0
        vkind = via.atom(1, "through") if len(via.items) >= 2 and not via.items[1].is_list else "through"
        vias.append({
            "id": _extract_uuid(via, f"via-{vidx}"),
            "kind": vkind,
            "x": round(vx, 4),
            "y": round(vy, 4),
            "size": sn.num(1, 0.6) if sn else 0.6,
            "drill": dn.num(1, 0.3) if dn else 0.3,
            "layers": vlayers[:2],
            "net_id": nid,
            "net_name": nets.get(nid, ""),
            "locked": (via.find("locked") is not None and via.find("locked").atom(1, "yes") != "no"),
        })
        _track_pt(vx, vy)

    # Graphic text labels.
    labels: list[dict[str, Any]] = []
    for tidx, gt in enumerate(root.find_all("gr_text")):
        at_n = gt.find("at")
        ln = gt.find("layer")
        if not at_n:
            continue
        lx, ly = at_n.num(1), at_n.num(2)
        labels.append({
            "id": _extract_uuid(gt, f"txt-{tidx}"),
            "text": gt.atom(1, ""),
            "x": round(lx, 4),
            "y": round(ly, 4),
            "layer": ln.atom(1, "F.SilkS") if ln else "F.SilkS",
        })
        _track_pt(lx, ly)

    if xs and ys:
        min_x, max_x = min(xs), max(xs)
        min_y, max_y = min(ys), max(ys)
    else:
        min_x, max_x, min_y, max_y = 0.0, 40.0, 0.0, 30.0
    width_mm = max(1.0, round(max_x - min_x, 4))
    height_mm = max(1.0, round(max_y - min_y, 4))

    net_list = [{"id": nid, "name": nname} for nid, nname in sorted(nets.items()) if nname]
    return {
        "kind": "pcb",
        "version": version_node.atom(1, "") if version_node else "",
        "generator": gen_node.atom(1, "") if gen_node else "",
        "thickness_mm": thickness_mm,
        "copper_layers": copper_layers,
        "stackup_cu_z": stackup_cu_z,
        "all_layers": all_layers,
        "nets": net_list,
        "outline": outline,
        "bounds_mm": {
            "min_x": round(min_x, 4),
            "min_y": round(min_y, 4),
            "max_x": round(max_x, 4),
            "max_y": round(max_y, 4),
            "width": width_mm,
            "height": height_mm,
        },
        "footprints": footprints,
        "segments": segments,
        "vias": vias,
        "labels": labels,
    }


def parse_kicad_sch(text: str) -> dict[str, Any]:
    """Parse a KiCad 10.0.9 .kicad_sch file into touch canvas & net metadata."""
    root = _find_root(text, "kicad_sch")
    version_node = root.find("version")
    root_uuid = _extract_uuid(root, "00000000-0000-0000-0000-000000000001")
    paper_node = root.find("paper")
    paper = paper_node.atom(1, "A4") if paper_node else "A4"

    lib_symbol_ids: list[str] = []
    lib_symbols = root.find("lib_symbols")
    if lib_symbols:
        for sym in lib_symbols.find_all("symbol"):
            sid = sym.atom(1, "")
            if sid:
                lib_symbol_ids.append(sid)

    xs: list[float] = []
    ys: list[float] = []

    def _track(x: float, y: float) -> None:
        xs.append(x)
        ys.append(y)

    symbols: list[dict[str, Any]] = []
    for sidx, sym in enumerate(root.find_all("symbol")):
        lib_n = sym.find("lib_id")
        if not lib_n:
            continue
        at_n = sym.find("at")
        sx = at_n.num(1, 0.0) if at_n else 0.0
        sy = at_n.num(2, 0.0) if at_n else 0.0
        sang = at_n.num(3, 0.0) if at_n else 0.0
        ref = f"U{sidx + 1}"
        val = ""
        fp = ""
        for prop in sym.find_all("property"):
            k = prop.atom(1)
            if k == "Reference":
                ref = prop.atom(2, ref)
            elif k == "Value":
                val = prop.atom(2, val)
            elif k == "Footprint":
                fp = prop.atom(2, fp)
        symbols.append({
            "id": _extract_uuid(sym, f"sym-{sidx}"),
            "lib_id": lib_n.atom(1, ""),
            "ref": ref,
            "value": val,
            "footprint": fp,
            "x": round(sx, 4),
            "y": round(sy, 4),
            "angle": round(sang, 2),
        })
        _track(sx, sy)

    wires: list[dict[str, Any]] = []
    for widx, w in enumerate(root.find_all("wire")):
        pts_n = w.find("pts")
        if not pts_n:
            continue
        xys = pts_n.find_all("xy")
        if len(xys) < 2:
            continue
        x1, y1 = xys[0].num(1), xys[0].num(2)
        x2, y2 = xys[1].num(1), xys[1].num(2)
        wires.append({
            "id": _extract_uuid(w, f"wire-{widx}"),
            "x1": round(x1, 4),
            "y1": round(y1, 4),
            "x2": round(x2, 4),
            "y2": round(y2, 4),
        })
        _track(x1, y1)
        _track(x2, y2)

    labels: list[dict[str, Any]] = []
    net_names: set[str] = set()
    for tag in ("label", "global_label", "hierarchical_label"):
        for lidx, lbl in enumerate(root.find_all(tag)):
            at_n = lbl.find("at")
            if not at_n:
                continue
            lx, ly = at_n.num(1), at_n.num(2)
            ltext = lbl.atom(1, "")
            if ltext:
                net_names.add(ltext)
            labels.append({
                "id": _extract_uuid(lbl, f"{tag}-{lidx}"),
                "kind": tag,
                "text": ltext,
                "x": round(lx, 4),
                "y": round(ly, 4),
            })
            _track(lx, ly)

    junctions: list[dict[str, Any]] = []
    for jidx, j in enumerate(root.find_all("junction")):
        at_n = j.find("at")
        if not at_n:
            continue
        jx, jy = at_n.num(1), at_n.num(2)
        junctions.append({
            "id": _extract_uuid(j, f"junc-{jidx}"),
            "x": round(jx, 4),
            "y": round(jy, 4),
        })
        _track(jx, jy)

    if xs and ys:
        min_x, max_x = min(xs) - 10.0, max(xs) + 10.0
        min_y, max_y = min(ys) - 10.0, max(ys) + 10.0
    else:
        min_x, max_x, min_y, max_y = 0.0, 120.0, 0.0, 80.0

    nets = [{"id": i + 1, "name": n} for i, n in enumerate(sorted(net_names))]
    return {
        "kind": "schematic",
        "version": version_node.atom(1, "") if version_node else "",
        "uuid": root_uuid,
        "paper": paper,
        "lib_symbol_ids": lib_symbol_ids,
        "symbols": symbols,
        "wires": wires,
        "labels": labels,
        "junctions": junctions,
        "nets": nets,
        "bounds_mm": {
            "min_x": round(min_x, 4),
            "min_y": round(min_y, 4),
            "max_x": round(max_x, 4),
            "max_y": round(max_y, 4),
            "width": max(1.0, round(max_x - min_x, 4)),
            "height": max(1.0, round(max_y - min_y, 4)),
        },
    }


def _insert_before_root_close(text: str, root: kn.SExpr, snippet: str, before_node: kn.SExpr | None = None) -> str:
    pos = before_node.start if before_node is not None else root.end - 1
    prefix = text[:pos].rstrip(" \t")
    sep = "\n" if not prefix.endswith("\n") else ""
    suffix = text[pos:]
    if before_node is not None and not snippet.endswith("\n"):
        snippet = snippet + "\n  "
    elif before_node is None and not snippet.endswith("\n"):
        snippet = snippet + "\n"
    return prefix + sep + snippet + suffix


def _replace_span(text: str, start: int, end: int, replacement: str) -> str:
    return text[:start] + replacement + text[end:]


def _resolve_pcb_net_id(root: kn.SExpr, net_spec: Any) -> int:
    nets_by_name: dict[str, int] = {}
    valid_ids: set[int] = {0}
    for n in root.find_all("net"):
        try:
            nid = int(n.atom(1))
        except ValueError:
            continue
        valid_ids.add(nid)
        name = n.atom(2, "")
        if name:
            nets_by_name[name] = nid
    if isinstance(net_spec, int) and net_spec in valid_ids:
        return net_spec
    if isinstance(net_spec, str):
        if net_spec in nets_by_name:
            return nets_by_name[net_spec]
        if net_spec.isdigit() and int(net_spec) in valid_ids:
            return int(net_spec)
    return 0


def apply_pcb_edit(text: str, op: dict[str, Any]) -> tuple[str, str]:
    """Apply a lossless KiCad 10.0.9 `.kicad_pcb` edit. Returns (new_text, summary)."""
    root = _find_root(text, "kicad_pcb")
    action = op.get("action")
    if not isinstance(action, str):
        raise CompanionError(400, "Edit requires 'action'", "invalid_edit")

    new_uuid = str(uuid.uuid4())
    if action == "add_segment":
        x1, y1 = float(op["x1"]), float(op["y1"])
        x2, y2 = float(op["x2"]), float(op["y2"])
        if math.hypot(x2 - x1, y2 - y1) < 1e-4:
            raise CompanionError(400, "Zero-length segment refused", "invalid_edit")
        width = max(0.05, min(10.0, float(op.get("width", 0.2))))
        layer = str(op.get("layer", "F.Cu"))
        if not layer.endswith(".Cu"):
            raise CompanionError(400, "Segment layer must be a copper layer", "invalid_edit")
        nid = _resolve_pcb_net_id(root, op.get("net", 0))
        snippet = (
            f'  (segment (start {_fmt_num(x1)} {_fmt_num(y1)}) '
            f'(end {_fmt_num(x2)} {_fmt_num(y2)}) (width {_fmt_num(width)}) '
            f'(layer "{_escape_kicad_str(layer)}") (net {nid}) (uuid "{new_uuid}"))'
        )
        new_text = _insert_before_root_close(text, root, snippet)
        summary = f"Add track on {layer} ({_fmt_num(x1)},{_fmt_num(y1)})->({_fmt_num(x2)},{_fmt_num(y2)})"
    elif action == "add_via":
        x, y = float(op["x"]), float(op["y"])
        size = max(0.25, min(5.0, float(op.get("size", 0.6))))
        drill = max(0.15, min(size - 0.1, float(op.get("drill", 0.3))))
        nid = _resolve_pcb_net_id(root, op.get("net", 0))
        snippet = (
            f'  (via (at {_fmt_num(x)} {_fmt_num(y)}) (size {_fmt_num(size)}) '
            f'(drill {_fmt_num(drill)}) (layers "F.Cu" "B.Cu") (net {nid}) (uuid "{new_uuid}"))'
        )
        new_text = _insert_before_root_close(text, root, snippet)
        summary = f"Add via at ({_fmt_num(x)},{_fmt_num(y)})"
    elif action == "add_label":
        label_text = str(op.get("text", "")).strip()
        if not label_text or len(label_text) > 120:
            raise CompanionError(400, "Label text must be 1..120 characters", "invalid_edit")
        x, y = float(op["x"]), float(op["y"])
        layer = str(op.get("layer", "F.SilkS"))
        if layer not in ("F.SilkS", "B.SilkS", "F.Fab", "B.Fab", "User.Comments"):
            layer = "F.SilkS"
        snippet = (
            f'  (gr_text "{_escape_kicad_str(label_text)}" '
            f'(at {_fmt_num(x)} {_fmt_num(y)} 0) (layer "{layer}") '
            f'(uuid "{new_uuid}") (effects (font (size 1 1) (thickness 0.15))))'
        )
        new_text = _insert_before_root_close(text, root, snippet)
        summary = f"Add label '{label_text}' on {layer}"
    elif action == "add_part":
        x, y = float(op["x"]), float(op["y"])
        ref = str(op.get("ref", "")).strip() or f"TP{len(root.find_all('footprint')) + 1}"
        val = str(op.get("value", "TestPoint")).strip() or "TestPoint"
        fp_name = str(op.get("footprint", "TestPoint:TestPoint_Pad_D1.0mm")).strip()
        layer = str(op.get("layer", "F.Cu"))
        if layer not in ("F.Cu", "B.Cu"):
            layer = "F.Cu"
        silk = "F.SilkS" if layer == "F.Cu" else "B.SilkS"
        fab = "F.Fab" if layer == "F.Cu" else "B.Fab"
        mask = "F.Mask" if layer == "F.Cu" else "B.Mask"
        paste = "F.Paste" if layer == "F.Cu" else "B.Paste"
        u_ref, u_val, u_pad = str(uuid.uuid4()), str(uuid.uuid4()), str(uuid.uuid4())
        snippet = (
            f'  (footprint "{_escape_kicad_str(fp_name)}"\n'
            f'    (layer "{layer}")\n'
            f'    (uuid "{new_uuid}")\n'
            f'    (at {_fmt_num(x)} {_fmt_num(y)})\n'
            f'    (property "Reference" "{_escape_kicad_str(ref)}" (at 0 -1.5 0) (layer "{silk}") '
            f'(uuid "{u_ref}") (effects (font (size 1 1) (thickness 0.15))))\n'
            f'    (property "Value" "{_escape_kicad_str(val)}" (at 0 1.5 0) (layer "{fab}") '
            f'(uuid "{u_val}") (effects (font (size 1 1) (thickness 0.15))))\n'
            f'    (pad "1" smd circle (at 0 0) (size 1.0 1.0) '
            f'(layers "{layer}" "{paste}" "{mask}") (uuid "{u_pad}"))\n'
            f'  )'
        )
        new_text = _insert_before_root_close(text, root, snippet)
        summary = f"Place part {ref} ({val}) at ({_fmt_num(x)},{_fmt_num(y)})"
    elif action == "move_footprint":
        target_id = str(op.get("id", "")).strip()
        target_ref = str(op.get("ref", "")).strip()
        nx, ny = float(op["x"]), float(op["y"])
        angle = op.get("angle")
        found = None
        for fidx, fp in enumerate(root.find_all("footprint")):
            fp_uuid = _extract_uuid(fp, f"fp-{fidx}")
            fp_ref = ""
            for prop in fp.find_all("property"):
                if prop.atom(1) == "Reference":
                    fp_ref = prop.atom(2, "")
            if (target_id and fp_uuid == target_id) or (target_ref and fp_ref == target_ref):
                found = fp
                break
        if found is None:
            raise CompanionError(404, "Footprint not found", "item_not_found")
        at_n = found.find("at")
        if at_n is None:
            raise CompanionError(400, "Footprint has no (at ...) node", "invalid_edit")
        if angle is not None:
            new_at = f"(at {_fmt_num(nx)} {_fmt_num(ny)} {_fmt_num(float(angle))})"
        elif len(at_n.items) >= 4:
            new_at = f"(at {_fmt_num(nx)} {_fmt_num(ny)} {_fmt_num(at_n.num(3, 0.0))})"
        else:
            new_at = f"(at {_fmt_num(nx)} {_fmt_num(ny)})"
        new_text = _replace_span(text, at_n.start, at_n.end, new_at)
        summary = f"Move footprint {target_ref or target_id} to ({_fmt_num(nx)},{_fmt_num(ny)})"
    elif action == "delete_item":
        target_id = str(op.get("id", "")).strip()
        if not target_id:
            raise CompanionError(400, "delete_item requires 'id'", "invalid_edit")
        target_node = None
        for tag, prefix in (("segment", "seg"), ("via", "via"), ("gr_text", "txt"), ("footprint", "fp")):
            for idx, node in enumerate(root.find_all(tag)):
                if _extract_uuid(node, f"{prefix}-{idx}") == target_id:
                    lk = node.find("locked")
                    if lk is not None and lk.atom(1, "yes") != "no":
                        raise CompanionError(409, "Cannot delete locked item", "item_locked")
                    target_node = node
                    break
            if target_node is not None:
                break
        if target_node is None:
            raise CompanionError(404, "Item not found", "item_not_found")
        # Trim leading indentation and single trailing newline cleanly.
        s_pos = target_node.start
        while s_pos > 0 and text[s_pos - 1] in (" ", "\t"):
            s_pos -= 1
        e_pos = target_node.end
        if e_pos < len(text) and text[e_pos] == "\n":
            e_pos += 1
        new_text = _replace_span(text, s_pos, e_pos, "")
        summary = f"Delete PCB item {target_id}"
    else:
        raise CompanionError(400, f"Unsupported PCB action '{action}'", "invalid_edit")

    # Verify syntax integrity before accepting the edit.
    _find_root(new_text, "kicad_pcb")
    return new_text, summary


def apply_sch_edit(text: str, op: dict[str, Any]) -> tuple[str, str]:
    """Apply a lossless KiCad 10.0.9 `.kicad_sch` edit. Returns (new_text, summary)."""
    root = _find_root(text, "kicad_sch")
    action = op.get("action")
    if not isinstance(action, str):
        raise CompanionError(400, "Edit requires 'action'", "invalid_edit")

    new_uuid = str(uuid.uuid4())
    sheet_instances = root.find("sheet_instances")

    if action == "add_wire":
        x1, y1 = float(op["x1"]), float(op["y1"])
        x2, y2 = float(op["x2"]), float(op["y2"])
        if math.hypot(x2 - x1, y2 - y1) < 1e-4:
            raise CompanionError(400, "Zero-length wire refused", "invalid_edit")
        snippet = (
            f'  (wire (pts (xy {_fmt_num(x1)} {_fmt_num(y1)}) (xy {_fmt_num(x2)} {_fmt_num(y2)}))\n'
            f'    (stroke (width 0) (type default))\n'
            f'    (uuid "{new_uuid}")\n'
            f'  )'
        )
        new_text = _insert_before_root_close(text, root, snippet, before_node=sheet_instances)
        summary = f"Add wire ({_fmt_num(x1)},{_fmt_num(y1)})->({_fmt_num(x2)},{_fmt_num(y2)})"
    elif action == "add_label":
        label_text = str(op.get("text", "")).strip()
        if not label_text or len(label_text) > 80:
            raise CompanionError(400, "Label text must be 1..80 characters", "invalid_edit")
        x, y = float(op["x"]), float(op["y"])
        snippet = (
            f'  (label "{_escape_kicad_str(label_text)}" (at {_fmt_num(x)} {_fmt_num(y)} 0)\n'
            f'    (effects (font (size 1.27 1.27)) (justify left bottom))\n'
            f'    (uuid "{new_uuid}")\n'
            f'  )'
        )
        new_text = _insert_before_root_close(text, root, snippet, before_node=sheet_instances)
        summary = f"Add schematic label '{label_text}'"
    elif action == "add_part":
        x, y = float(op["x"]), float(op["y"])
        lib_id = str(op.get("lib_id", "")).strip()
        lib_symbols = root.find("lib_symbols")
        existing_libs = [s.atom(1, "") for s in lib_symbols.find_all("symbol")] if lib_symbols else []
        if not lib_id:
            lib_id = existing_libs[0] if existing_libs else "Device:R"
        ref = str(op.get("ref", "")).strip() or f"R{len(root.find_all('symbol')) + 1}"
        val = str(op.get("value", "10k")).strip() or "10k"
        fp = str(op.get("footprint", "")).strip()
        root_uuid = _extract_uuid(root, "10000000-0000-0000-0000-000000000001")
        proj_name = str(op.get("project", "mobile_project")).strip() or "mobile_project"

        working = text
        # If lib_id is not yet in lib_symbols, inject a minimal valid symbol stub inside lib_symbols.
        if lib_symbols is not None and lib_id not in existing_libs:
            prefix = re.sub(r"[0-9]+$", "", ref) or "U"
            short_sym = lib_id.split(":")[-1]
            lib_stub = (
                f'\n    (symbol "{_escape_kicad_str(lib_id)}" (in_bom yes) (on_board yes)\n'
                f'      (property "Reference" "{_escape_kicad_str(prefix)}" (at 0 2.54 0) (effects (font (size 1.27 1.27))))\n'
                f'      (property "Value" "{_escape_kicad_str(val)}" (at 0 -2.54 0) (effects (font (size 1.27 1.27))))\n'
                f'      (property "Footprint" "{_escape_kicad_str(fp)}" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
                f'      (property "Datasheet" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
                f'      (symbol "{_escape_kicad_str(short_sym)}_1_1"\n'
                f'        (pin passive line (at -2.54 0 0) (length 1.27) (name "~" (effects (font (size 1.27 1.27)))) (number "1" (effects (font (size 1.27 1.27)))))\n'
                f'        (pin passive line (at 2.54 0 180) (length 1.27) (name "~" (effects (font (size 1.27 1.27)))) (number "2" (effects (font (size 1.27 1.27)))))\n'
                f'      )\n'
                f'    )'
            )
            working = working[:lib_symbols.end - 1] + lib_stub + working[lib_symbols.end - 1:]
            root = _find_root(working, "kicad_sch")
            sheet_instances = root.find("sheet_instances")

        snippet = (
            f'  (symbol (lib_id "{_escape_kicad_str(lib_id)}") (at {_fmt_num(x)} {_fmt_num(y)} 0) (unit 1)\n'
            f'    (in_bom yes) (on_board yes)\n'
            f'    (uuid "{new_uuid}")\n'
            f'    (property "Reference" "{_escape_kicad_str(ref)}" (at {_fmt_num(x)} {_fmt_num(y - 2.54)} 0) '
            f'(effects (font (size 1.27 1.27))))\n'
            f'    (property "Value" "{_escape_kicad_str(val)}" (at {_fmt_num(x)} {_fmt_num(y + 2.54)} 0) '
            f'(effects (font (size 1.27 1.27))))\n'
            f'    (property "Footprint" "{_escape_kicad_str(fp)}" (at {_fmt_num(x)} {_fmt_num(y)} 0) '
            f'(effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'    (property "Datasheet" "" (at {_fmt_num(x)} {_fmt_num(y)} 0) '
            f'(effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'    (instances (project "{_escape_kicad_str(proj_name)}" '
            f'(path "/{root_uuid}" (reference "{_escape_kicad_str(ref)}") (unit 1))))\n'
            f'  )'
        )
        new_text = _insert_before_root_close(working, root, snippet, before_node=sheet_instances)
        summary = f"Place schematic symbol {ref} ({val}) at ({_fmt_num(x)},{_fmt_num(y)})"
    elif action == "move_symbol":
        target_id = str(op.get("id", "")).strip()
        target_ref = str(op.get("ref", "")).strip()
        nx, ny = float(op["x"]), float(op["y"])
        found = None
        for sidx, sym in enumerate(root.find_all("symbol")):
            if sym.find("lib_id") is None:
                continue
            sid = _extract_uuid(sym, f"sym-{sidx}")
            sref = ""
            for prop in sym.find_all("property"):
                if prop.atom(1) == "Reference":
                    sref = prop.atom(2, "")
            if (target_id and sid == target_id) or (target_ref and sref == target_ref):
                found = sym
                break
        if found is None:
            raise CompanionError(404, "Symbol not found", "item_not_found")
        at_n = found.find("at")
        if at_n is None:
            raise CompanionError(400, "Symbol has no (at ...) node", "invalid_edit")
        ang = at_n.num(3, 0.0)
        new_at = f"(at {_fmt_num(nx)} {_fmt_num(ny)} {_fmt_num(ang)})"
        new_text = _replace_span(text, at_n.start, at_n.end, new_at)
        summary = f"Move symbol {target_ref or target_id} to ({_fmt_num(nx)},{_fmt_num(ny)})"
    elif action == "delete_item":
        target_id = str(op.get("id", "")).strip()
        if not target_id:
            raise CompanionError(400, "delete_item requires 'id'", "invalid_edit")
        target_node = None
        for tag, prefix in (
            ("wire", "wire"),
            ("label", "label"),
            ("global_label", "global_label"),
            ("hierarchical_label", "hierarchical_label"),
            ("junction", "junc"),
            ("symbol", "sym"),
        ):
            for idx, node in enumerate(root.find_all(tag)):
                if tag == "symbol" and node.find("lib_id") is None:
                    continue
                if _extract_uuid(node, f"{prefix}-{idx}") == target_id:
                    target_node = node
                    break
            if target_node is not None:
                break
        if target_node is None:
            raise CompanionError(404, "Schematic item not found", "item_not_found")
        s_pos = target_node.start
        while s_pos > 0 and text[s_pos - 1] in (" ", "\t"):
            s_pos -= 1
        e_pos = target_node.end
        if e_pos < len(text) and text[e_pos] == "\n":
            e_pos += 1
        new_text = _replace_span(text, s_pos, e_pos, "")
        summary = f"Delete schematic item {target_id}"
    else:
        raise CompanionError(400, f"Unsupported schematic action '{action}'", "invalid_edit")

    _find_root(new_text, "kicad_sch")
    return new_text, summary


def measure_delta(x1: float, y1: float, x2: float, y2: float) -> dict[str, float]:
    dx = round(float(x2) - float(x1), 4)
    dy = round(float(y2) - float(y1), 4)
    dist = round(math.hypot(dx, dy), 4)
    return {"x1": round(float(x1), 4), "y1": round(float(y1), 4), "x2": round(float(x2), 4), "y2": round(float(y2), 4),
            "dx_mm": dx, "dy_mm": dy, "dist_mm": dist}


def build_3d_scene_payload(
    parsed_pcb: dict[str, Any],
    *,
    explode_t: float = 0.0,
    net_filter: str = "",
) -> dict[str, Any]:
    """Build Item 1109-compatible interactive 3D + Exploded Layer Stackup payload."""
    t = min(1.0, max(0.0, float(explode_t)))
    bounds = parsed_pcb["bounds_mm"]
    copper = parsed_pcb["copper_layers"]
    n_layers = max(1, len(copper))
    thickness = parsed_pcb["thickness_mm"]
    stackup_z = parsed_pcb.get("stackup_cu_z")

    z0 = exploded_layer_z_positions_mm(n_layers, thickness, bounds["width"], bounds["height"], 0.0, stackup_z)
    z1 = exploded_layer_z_positions_mm(n_layers, thickness, bounds["width"], bounds["height"], 1.0, stackup_z)
    zt = exploded_layer_z_positions_mm(n_layers, thickness, bounds["width"], bounds["height"], t, stackup_z)

    layer_idx_by_name: dict[str, int] = {}
    layers_out: list[dict[str, Any]] = []
    plane_alpha = int(round(42.0 + 36.0 * t))
    for i, lyr in enumerate(copper):
        cname = lyr["canonical_name"]
        layer_idx_by_name[cname] = i
        layers_out.append({
            "index": i,
            "layer_index": i,
            "name": cname,
            "canonical_name": cname,
            "label": lyr["display_label"],
            "display_label": lyr["display_label"],
            "color": lyr["color"],
            "hex": lyr["hex"],
            "assembled_z_mm": z0[i],
            "exploded_z_mm": z1[i],
            "z_mm": zt[i],
            "plane_alpha": plane_alpha,
            "visible": True,
        })

    # Via & thru-hole pad barrels anchored strictly to their spanning copper layers.
    via_barrels: list[dict[str, Any]] = []
    for via in parsed_pcb["vias"]:
        if net_filter and via["net_name"] != net_filter:
            continue
        l_start = layer_idx_by_name.get(via["layers"][0], 0)
        l_end = layer_idx_by_name.get(via["layers"][-1], n_layers - 1)
        top_idx, bot_idx = min(l_start, l_end), max(l_start, l_end)
        via_barrels.append({
            "x_mm": via["x"],
            "y_mm": via["y"],
            "size_mm": via["size"],
            "drill_mm": via["drill"],
            "start_layer_idx": top_idx,
            "end_layer_idx": bot_idx,
            "z_top_mm": zt[top_idx],
            "z_bot_mm": zt[bot_idx],
            "is_thru_hole_pad": False,
            "net_name": via["net_name"],
        })

    components: list[dict[str, Any]] = []
    pads_3d: list[dict[str, Any]] = []
    for fp in parsed_pcb["footprints"]:
        fp_layer_idx = layer_idx_by_name.get(fp["layer"], 0 if fp["layer"] == "F.Cu" else n_layers - 1)
        is_tht = False
        xs_fp, ys_fp = [fp["x"]], [fp["y"]]
        for pad in fp["pads"]:
            xs_fp.append(pad["x"])
            ys_fp.append(pad["y"])
            pad_is_tht = pad["type"] == "thru_hole" or "*.Cu" in pad["layers"]
            if pad_is_tht:
                is_tht = True
                if not net_filter or pad["net_name"] == net_filter:
                    via_barrels.append({
                        "x_mm": pad["x"],
                        "y_mm": pad["y"],
                        "size_mm": max(pad["w"], pad["h"]),
                        "drill_mm": pad["drill"] or round(max(pad["w"], pad["h"]) * 0.5, 3),
                        "start_layer_idx": 0,
                        "end_layer_idx": n_layers - 1,
                        "z_top_mm": zt[0],
                        "z_bot_mm": zt[n_layers - 1],
                        "is_thru_hole_pad": True,
                        "net_name": pad["net_name"],
                    })
            if not net_filter or pad["net_name"] == net_filter:
                pads_3d.append({
                    "x_mm": pad["x"],
                    "y_mm": pad["y"],
                    "w_mm": pad["w"],
                    "h_mm": pad["h"],
                    "layer_idx": 0 if pad_is_tht else fp_layer_idx,
                    "is_tht": pad_is_tht,
                    "net_name": pad["net_name"],
                })
        comp_w = max(1.6, round((max(xs_fp) - min(xs_fp)) + 1.4, 3))
        comp_h = max(1.2, round((max(ys_fp) - min(ys_fp)) + 1.2, 3))
        components.append({
            "id": fp["id"],
            "ref": fp["ref"],
            "value": fp["value"],
            "x_mm": fp["x"],
            "y_mm": fp["y"],
            "w_mm": comp_w,
            "h_mm": comp_h,
            "height_mm": 4.2 if is_tht else 1.4,
            "layer": fp["layer"],
            "layer_idx": fp_layer_idx,
            "is_tht": is_tht,
        })

    segments_3d = []
    for seg in parsed_pcb["segments"]:
        if net_filter and seg["net_name"] != net_filter:
            continue
        lidx = layer_idx_by_name.get(seg["layer"], 0)
        segments_3d.append({
            "x1_mm": seg["x1"],
            "y1_mm": seg["y1"],
            "x2_mm": seg["x2"],
            "y2_mm": seg["y2"],
            "width_mm": seg["width"],
            "layer": seg["layer"],
            "layer_idx": lidx,
            "net_name": seg["net_name"],
        })

    return {
        "schema": EXPLODED_SCHEMA,
        "explode_t": t,
        "board_thickness_mm": thickness,
        "bounds_mm": bounds,
        "outline": parsed_pcb["outline"],
        "layers": layers_out,
        "via_barrels": via_barrels,
        "segments": segments_3d,
        "pads": pads_3d,
        "components": components,
        "camera_presets": CAMERA_PRESETS,
    }


def new_kicad_project_files(project_name: str) -> dict[str, str]:
    """Generate clean minimal KiCad 10.0.9 .kicad_pro, .kicad_sch, and .kicad_pcb files."""
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}", project_name):
        raise CompanionError(400, "Project name must be alphanumeric with _ or -", "invalid_project_name")
    sch_uuid = str(uuid.uuid4())
    sym_uuid = str(uuid.uuid4())
    sym2_uuid = str(uuid.uuid4())
    w1_uuid = str(uuid.uuid4())
    w2_uuid = str(uuid.uuid4())
    edge_uuid = str(uuid.uuid4())
    fp_uuid = str(uuid.uuid4())
    ref_uuid = str(uuid.uuid4())
    val_uuid = str(uuid.uuid4())
    pad1_uuid = str(uuid.uuid4())
    pad2_uuid = str(uuid.uuid4())

    pro_text = json.dumps({
        "board": {"design_settings": {"rules": {"min_clearance": 0.2, "min_track_width": 0.2}}},
        "meta": {"filename": f"{project_name}.kicad_pro", "version": 1},
    }, indent=2) + "\n"

    sch_text = (
        f'(kicad_sch (version 20250114) (generator "eeschema")\n'
        f'  (uuid "{sch_uuid}")\n'
        f'  (paper "A4")\n'
        f'  (lib_symbols\n'
        f'    (symbol "Device:R" (in_bom yes) (on_board yes)\n'
        f'      (property "Reference" "R" (at 0 2.54 0) (effects (font (size 1.27 1.27))))\n'
        f'      (property "Value" "R" (at 0 -2.54 0) (effects (font (size 1.27 1.27))))\n'
        f'      (property "Footprint" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
        f'      (property "Datasheet" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
        f'      (symbol "R_1_1"\n'
        f'        (pin passive line (at -2.54 0 0) (length 1.27) (name "~" (effects (font (size 1.27 1.27)))) (number "1" (effects (font (size 1.27 1.27)))))\n'
        f'        (pin passive line (at 2.54 0 180) (length 1.27) (name "~" (effects (font (size 1.27 1.27)))) (number "2" (effects (font (size 1.27 1.27)))))\n'
        f'      )\n'
        f'    )\n'
        f'  )\n'
        f'  (wire (pts (xy 48.26 40.64) (xy 48.26 50.8)) (stroke (width 0) (type default)) (uuid "{w1_uuid}"))\n'
        f'  (wire (pts (xy 53.34 40.64) (xy 53.34 50.8)) (stroke (width 0) (type default)) (uuid "{w2_uuid}"))\n'
        f'  (symbol (lib_id "Device:R") (at 50.8 40.64 0) (unit 1)\n'
        f'    (in_bom yes) (on_board yes)\n'
        f'    (uuid "{sym_uuid}")\n'
        f'    (property "Reference" "R1" (at 50.8 38.1 0) (effects (font (size 1.27 1.27))))\n'
        f'    (property "Value" "10k" (at 50.8 43.18 0) (effects (font (size 1.27 1.27))))\n'
        f'    (property "Footprint" "Resistor_SMD:R_0603_1608Metric" (at 50.8 40.64 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
        f'    (property "Datasheet" "" (at 50.8 40.64 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
        f'    (instances (project "{project_name}" (path "/{sch_uuid}" (reference "R1") (unit 1))))\n'
        f'  )\n'
        f'  (symbol (lib_id "Device:R") (at 50.8 50.8 0) (unit 1)\n'
        f'    (in_bom yes) (on_board yes)\n'
        f'    (uuid "{sym2_uuid}")\n'
        f'    (property "Reference" "R2" (at 50.8 48.26 0) (effects (font (size 1.27 1.27))))\n'
        f'    (property "Value" "10k" (at 50.8 53.34 0) (effects (font (size 1.27 1.27))))\n'
        f'    (property "Footprint" "Resistor_SMD:R_0603_1608Metric" (at 50.8 50.8 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
        f'    (property "Datasheet" "" (at 50.8 50.8 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
        f'    (instances (project "{project_name}" (path "/{sch_uuid}" (reference "R2") (unit 1))))\n'
        f'  )\n'
        f'  (sheet_instances (path "/" (page "1")))\n'
        f')\n'
    )

    pcb_text = (
        f'(kicad_pcb\n'
        f'  (version 20241229)\n'
        f'  (generator "pcbnew")\n'
        f'  (general (thickness 1.6))\n'
        f'  (paper "A4")\n'
        f'  (layers\n'
        f'    (0 "F.Cu" signal)\n'
        f'    (1 "In1.Cu" power "GND")\n'
        f'    (2 "In2.Cu" power "PWR")\n'
        f'    (31 "B.Cu" signal)\n'
        f'    (36 "B.SilkS" user)\n'
        f'    (37 "F.SilkS" user)\n'
        f'    (38 "B.Mask" user)\n'
        f'    (39 "F.Mask" user)\n'
        f'    (44 "Edge.Cuts" user)\n'
        f'    (48 "B.Fab" user)\n'
        f'    (49 "F.Fab" user)\n'
        f'  )\n'
        f'  (net 0 "")\n'
        f'  (net 1 "GND")\n'
        f'  (net 2 "VCC_3V3")\n'
        f'  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts") (uuid "{edge_uuid}"))\n'
        f'  (footprint "Resistor_SMD:R_0603_1608Metric"\n'
        f'    (layer "F.Cu")\n'
        f'    (uuid "{fp_uuid}")\n'
        f'    (at 20 15)\n'
        f'    (property "Reference" "R1" (at 0 -2 0) (layer "F.SilkS") (uuid "{ref_uuid}") (effects (font (size 1 1) (thickness 0.15))))\n'
        f'    (property "Value" "10k" (at 0 2 0) (layer "F.Fab") (uuid "{val_uuid}") (effects (font (size 1 1) (thickness 0.15))))\n'
        f'    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Mask") (net 2 "VCC_3V3") (uuid "{pad1_uuid}"))\n'
        f'    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Mask") (net 1 "GND") (uuid "{pad2_uuid}"))\n'
        f'  )\n'
        f')\n'
    )
    return {
        f"{project_name}/{project_name}.kicad_pro": pro_text,
        f"{project_name}/{project_name}.kicad_sch": sch_text,
        f"{project_name}/{project_name}.kicad_pcb": pcb_text,
    }


# ---------------------------------------------------------------------------
# Live KiCad 10.0.9 DRC / ERC Runner (fail-closed)
# ---------------------------------------------------------------------------

def discover_kicad_cli(explicit: str | None = None) -> str | None:
    candidates = [explicit, os.environ.get("HYPERROUTE_KICAD_CLI"), shutil.which("kicad-cli"),
                  "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli"]
    for cand in candidates:
        if cand and os.path.isfile(cand) and os.access(cand, os.X_OK):
            return cand
    return None


def kicad_cli_version(cli_path: str | None) -> str | None:
    if not cli_path:
        return None
    try:
        proc = subprocess.run([cli_path, "--version"], capture_output=True, text=True, timeout=10, check=False)
        return proc.stdout.strip() or None
    except (OSError, subprocess.SubprocessError):
        return None


def run_kicad_check(
    doc_path: Path,
    working_text: str,
    *,
    kicad_cli: str | None = None,
    timeout_sec: float = 30.0,
) -> dict[str, Any]:
    """Run live `kicad-cli` DRC (for .kicad_pcb) or ERC (for .kicad_sch) on working copy.

    Fail-closed: when kicad-cli is unavailable, fails, times out, or hits KiCad's
    499-item unconnected cap, `complete` is False and `status` is `"incomplete"`.
    """
    is_pcb = doc_path.suffix == ".kicad_pcb"
    check_kind = "drc" if is_pcb else "erc"
    cli = discover_kicad_cli(kicad_cli)
    if not cli:
        return {
            "kind": check_kind,
            "available": False,
            "complete": False,
            "status": "incomplete",
            "incomplete_reason": "kicad_cli_unavailable",
            "kicad_version": None,
            "errors": None,
            "warnings": None,
            "unconnected": None,
            "findings": [],
        }

    with tempfile.TemporaryDirectory(prefix="hr_mobile_check_") as tmpdir:
        tmp_dir = Path(tmpdir)
        tmp_doc = tmp_dir / doc_path.name
        tmp_doc.write_text(working_text, encoding="utf-8")
        # Copy sibling project rules if present so project DRC/ERC rules stay intact.
        for suffix in (".kicad_pro", ".kicad_dru"):
            sib = doc_path.with_suffix(suffix)
            if sib.is_file() and not sib.is_symlink():
                shutil.copy2(sib, tmp_dir / sib.name)

        out_json = tmp_dir / f"{check_kind}.json"
        if is_pcb:
            cmd = [cli, "pcb", "drc", "--format", "json", "--severity-all", "--output", str(out_json), str(tmp_doc)]
        else:
            cmd = [cli, "sch", "erc", "--format", "json", "--severity-all", "--output", str(out_json), str(tmp_doc)]

        try:
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_sec, check=False)
        except (OSError, subprocess.SubprocessError) as exc:
            return {
                "kind": check_kind,
                "available": True,
                "complete": False,
                "status": "incomplete",
                "incomplete_reason": f"kicad_cli_failed:{type(exc).__name__}",
                "kicad_version": None,
                "errors": None,
                "warnings": None,
                "unconnected": None,
                "findings": [],
            }

        if not out_json.is_file():
            return {
                "kind": check_kind,
                "available": True,
                "complete": False,
                "status": "incomplete",
                "incomplete_reason": f"missing_report_exit_{proc.returncode}",
                "kicad_version": None,
                "errors": None,
                "warnings": None,
                "unconnected": None,
                "findings": [],
            }

        try:
            report = json.loads(out_json.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            return {
                "kind": check_kind,
                "available": True,
                "complete": False,
                "status": "incomplete",
                "incomplete_reason": "malformed_report_json",
                "kicad_version": None,
                "errors": None,
                "warnings": None,
                "unconnected": None,
                "findings": [],
            }

    findings: list[dict[str, Any]] = []
    errors = 0
    warnings = 0
    unconnected = 0
    incomplete_reason: str | None = None

    if is_pcb:
        raw_violations = report.get("violations", [])
        raw_unconnected = report.get("unconnected_items", [])
        if len(raw_unconnected) >= DRC_UNCONNECTED_CAP:
            incomplete_reason = "unconnected_cap_reached"
        unconnected = len(raw_unconnected)
        for v in raw_violations:
            sev = str(v.get("severity", "error")).lower()
            if sev == "error":
                errors += 1
            elif sev == "warning":
                warnings += 1
            pos = None
            items = v.get("items") or []
            if items and isinstance(items[0], dict) and isinstance(items[0].get("pos"), dict):
                pos = items[0]["pos"]
            findings.append({
                "type": v.get("type", "violation"),
                "severity": sev,
                "description": v.get("description", ""),
                "pos": pos,
            })
        for u in raw_unconnected:
            pos = None
            items = u.get("items") or []
            if items and isinstance(items[0], dict) and isinstance(items[0].get("pos"), dict):
                pos = items[0]["pos"]
            findings.append({
                "type": "unconnected_items",
                "severity": "unconnected",
                "description": u.get("description", "Missing connection"),
                "pos": pos,
            })
    else:
        for sheet in report.get("sheets", []):
            for v in sheet.get("violations", []):
                sev = str(v.get("severity", "error")).lower()
                if sev == "error":
                    errors += 1
                elif sev == "warning":
                    warnings += 1
                pos = None
                items = v.get("items") or []
                if items and isinstance(items[0], dict) and isinstance(items[0].get("pos"), dict):
                    pos = items[0]["pos"]
                findings.append({
                    "type": v.get("type", "erc_violation"),
                    "severity": sev,
                    "description": v.get("description", ""),
                    "pos": pos,
                })

    complete = incomplete_reason is None
    return {
        "kind": check_kind,
        "available": True,
        "complete": complete,
        "status": ("pass" if errors == 0 else "fail") if complete else "incomplete",
        "incomplete_reason": incomplete_reason,
        "kicad_version": report.get("kicad_version"),
        "errors": errors,
        "warnings": warnings,
        "unconnected": unconnected,
        "total_findings": len(findings),
        "findings": findings[:200],
    }


# ---------------------------------------------------------------------------
# Session Auth, View-Only Guard, Lock Leases & Deterministic Undo/Redo
# ---------------------------------------------------------------------------

@dataclass
class UndoEntry:
    prev_text: str
    new_text: str
    summary: str
    revision: int


@dataclass
class DocBuffer:
    working_text: str
    saved_sha256: str
    revision: int = 0
    undo_stack: list[UndoEntry] = field(default_factory=list)
    redo_stack: list[UndoEntry] = field(default_factory=list)

    @property
    def dirty(self) -> bool:
        return sha256_text(self.working_text) != self.saved_sha256


@dataclass
class EditLock:
    doc_rel: str
    session_id: str
    acquired_at: float
    expires_at: float


@dataclass
class ClientSession:
    session_id: str
    token: str
    created_at: float
    last_seen: float
    expires_at: float
    edit_unlocked: bool = False  # Always defaults to View Only!
    buffers: dict[str, DocBuffer] = field(default_factory=dict)


class SessionManager:
    """Manages authenticated sessions, View-Only defaults, edit locks, and undo cleanup."""

    def __init__(
        self,
        pairing_token: str,
        *,
        session_ttl_sec: float = 3600.0,
        lock_lease_sec: float = 300.0,
        clock: Callable[[], float] = time.monotonic,
    ) -> None:
        self.pairing_token = pairing_token
        self.session_ttl_sec = session_ttl_sec
        self.lock_lease_sec = lock_lease_sec
        self._clock = clock
        self._lock = threading.Lock()
        self._sessions: dict[str, ClientSession] = {}
        self._edit_locks: dict[str, EditLock] = {}

    def _reap_locked(self) -> None:
        now = self._clock()
        expired_sids = [
            sid for sid, sess in self._sessions.items()
            if now >= sess.expires_at
        ]
        for sid in expired_sids:
            self._destroy_session_locked(sid)
        expired_docs = [
            doc for doc, lock in self._edit_locks.items()
            if now >= lock.expires_at or lock.session_id not in self._sessions
        ]
        for doc in expired_docs:
            del self._edit_locks[doc]

    def _destroy_session_locked(self, session_id: str) -> None:
        sess = self._sessions.pop(session_id, None)
        if sess is not None:
            for buf in sess.buffers.values():
                buf.undo_stack.clear()
                buf.redo_stack.clear()
            sess.buffers.clear()
            sess.edit_unlocked = False
        for doc in [d for d, lk in self._edit_locks.items() if lk.session_id == session_id]:
            del self._edit_locks[doc]

    def create_session(self, supplied_pairing_token: str) -> ClientSession:
        if not isinstance(supplied_pairing_token, str) or not hmac.compare_digest(
            supplied_pairing_token.encode("utf-8"), self.pairing_token.encode("utf-8")
        ):
            raise CompanionError(401, "Invalid pairing token", "unauthorized")
        with self._lock:
            self._reap_locked()
            now = self._clock()
            sid = f"sess-{secrets.token_hex(8)}"
            tok = secrets.token_urlsafe(32)
            sess = ClientSession(
                session_id=sid,
                token=tok,
                created_at=now,
                last_seen=now,
                expires_at=now + self.session_ttl_sec,
                edit_unlocked=False,
            )
            self._sessions[sid] = sess
            return sess

    def authenticate(self, supplied_token: str) -> ClientSession:
        if not isinstance(supplied_token, str) or not supplied_token:
            raise CompanionError(401, "Authentication required", "unauthorized")
        supplied_bytes = supplied_token.encode("utf-8")
        with self._lock:
            self._reap_locked()
            matched: ClientSession | None = None
            for sess in self._sessions.values():
                if hmac.compare_digest(sess.token.encode("utf-8"), supplied_bytes):
                    matched = sess
                    break
            if matched is None:
                raise CompanionError(401, "Invalid or revoked session token", "unauthorized")
            now = self._clock()
            matched.last_seen = now
            return matched

    def require_edit_unlocked(self, sess: ClientSession) -> None:
        if not sess.edit_unlocked:
            raise CompanionError(
                403,
                "View Only mode active; explicitly unlock editing before mutating",
                "view_only",
            )

    def set_edit_mode(self, sess: ClientSession, unlocked: bool) -> dict[str, Any]:
        with self._lock:
            self._reap_locked()
            if sess.session_id not in self._sessions:
                raise CompanionError(401, "Session expired or revoked", "unauthorized")
            sess.edit_unlocked = bool(unlocked)
            if not sess.edit_unlocked:
                # Returning to View Only cleanly releases this session's edit locks.
                for doc in [d for d, lk in self._edit_locks.items() if lk.session_id == sess.session_id]:
                    del self._edit_locks[doc]
            return self.session_info_locked(sess)

    def acquire_lock(self, sess: ClientSession, doc_rel: str) -> EditLock:
        self.require_edit_unlocked(sess)
        with self._lock:
            self._reap_locked()
            now = self._clock()
            existing = self._edit_locks.get(doc_rel)
            if existing is not None and existing.session_id != sess.session_id:
                raise CompanionError(
                    409,
                    f"Document locked for editing by another session ({existing.session_id})",
                    "lock_conflict",
                )
            lock = EditLock(
                doc_rel=doc_rel,
                session_id=sess.session_id,
                acquired_at=existing.acquired_at if existing else now,
                expires_at=now + self.lock_lease_sec,
            )
            self._edit_locks[doc_rel] = lock
            return lock

    def revoke_session(self, sess: ClientSession) -> dict[str, Any]:
        with self._lock:
            self._reap_locked()
            released = [d for d, lk in self._edit_locks.items() if lk.session_id == sess.session_id]
            cleared_buffers = len(sess.buffers)
            self._destroy_session_locked(sess.session_id)
            return {
                "revoked": True,
                "session_id": sess.session_id,
                "released_locks": sorted(released),
                "cleared_buffers": cleared_buffers,
            }

    def active_locks(self) -> list[dict[str, Any]]:
        with self._lock:
            self._reap_locked()
            now = self._clock()
            return [
                {
                    "doc": lk.doc_rel,
                    "session_id": lk.session_id,
                    "lease_remaining_sec": max(0.0, round(lk.expires_at - now, 2)),
                }
                for lk in sorted(self._edit_locks.values(), key=lambda x: x.doc_rel)
            ]

    def session_info(self, sess: ClientSession) -> dict[str, Any]:
        with self._lock:
            self._reap_locked()
            return self.session_info_locked(sess)

    def session_info_locked(self, sess: ClientSession) -> dict[str, Any]:
        now = self._clock()
        locks = sorted(d for d, lk in self._edit_locks.items() if lk.session_id == sess.session_id)
        undo_counts = {doc: len(buf.undo_stack) for doc, buf in sess.buffers.items()}
        redo_counts = {doc: len(buf.redo_stack) for doc, buf in sess.buffers.items()}
        return {
            "session_id": sess.session_id,
            "edit_unlocked": sess.edit_unlocked,
            "mode": "edit" if sess.edit_unlocked else "view_only",
            "locks": locks,
            "undo_counts": undo_counts,
            "redo_counts": redo_counts,
            "expires_in_sec": max(0.0, round(sess.expires_at - now, 2)),
        }


# ---------------------------------------------------------------------------
# Workspace App Controller (Projects, Git Clone, My Parts, AI Agent, Editing)
# ---------------------------------------------------------------------------

def default_offline_ai_handler(prompt: str, context: dict[str, Any]) -> str:
    """Deterministic offline CAD Inspector AI Agent (no network required)."""
    low = prompt.lower()
    doc_path = context.get("doc_path")
    parsed = context.get("parsed")
    drc = context.get("last_drc")

    if not parsed:
        projects = context.get("projects", [])
        return (
            f"HyperRoute Local AI Inspector ready. Workspace contains {len(projects)} KiCad design file(s). "
            f"Open a .kicad_pcb or .kicad_sch file (or clone/create a project) to inspect nets, "
            f"run KiCad DRC/ERC, measure ΔX/ΔY/dist, or explore the 3D exploded copper stackup."
        )

    kind = parsed.get("kind")
    lines: list[str] = []
    if kind == "pcb":
        b = parsed["bounds_mm"]
        cu_names = [f"{l['canonical_name']} ({l['display_label']})" for l in parsed["copper_layers"]]
        lines.append(
            f"PCB `{doc_path}`: {b['width']}×{b['height']} mm, {len(cu_names)} copper layers "
            f"[{', '.join(cu_names)}], {len(parsed['footprints'])} footprints, "
            f"{len(parsed['segments'])} tracks, {len(parsed['vias'])} vias, {len(parsed['nets'])} named nets."
        )
        if any(k in low for k in ("layer", "stackup", "explode", "3d")):
            lines.append(
                "Exploded 3D stackup uses Item 1109 layer ordering (top F.Cu to bottom B.Cu). "
                "Open the 3D tab and drag Explode t in [0.0, 1.0] or tap Play Turntable to inspect spanning via barrels."
            )
        if any(k in low for k in ("net", "power", "gnd", "filter")):
            net_names = [n["name"] for n in parsed["nets"][:12]]
            lines.append(f"Named nets: {', '.join(net_names) if net_names else '(none)'}. Use Nets Filter to isolate any net.")
        if any(k in low for k in ("drc", "error", "check", "unconnected")):
            if drc:
                lines.append(
                    f"Latest KiCad DRC ({drc.get('kicad_version') or 'unknown'}): status={drc['status']}, "
                    f"errors={drc['errors']}, warnings={drc['warnings']}, unconnected={drc['unconnected']}."
                )
            else:
                lines.append("Tap the live DRC badge on the canvas to run KiCad 10.0.9 DRC on the current buffer.")
    else:
        lines.append(
            f"Schematic `{doc_path}` (paper {parsed['paper']}): {len(parsed['symbols'])} symbols, "
            f"{len(parsed['wires'])} wires, {len(parsed['labels'])} labels, {len(parsed['nets'])} named nets."
        )
        if drc:
            lines.append(
                f"Latest KiCad ERC: status={drc['status']}, errors={drc['errors']}, warnings={drc['warnings']}."
            )
    if len(lines) == 1:
        lines.append(
            "Ask about nets, layer stackup/3D exploded view, footprints/symbols, or DRC/ERC findings. "
            "Editing stays locked in View Only mode until you explicitly unlock editing."
        )
    return " ".join(lines)


class MobileCompanionApp:
    """Core state and business logic backing the Mobile Companion server."""

    def __init__(
        self,
        workspace: str | Path,
        *,
        pairing_token: str | None = None,
        kicad_cli: str | None = None,
        allowed_clone_roots: list[str | Path] | None = None,
        ai_handler: Callable[[str, dict[str, Any]], str] | None = None,
        session_ttl_sec: float = 3600.0,
        lock_lease_sec: float = 300.0,
        clock: Callable[[], float] = time.monotonic,
    ) -> None:
        self.root = Path(workspace).resolve(strict=True)
        if not self.root.is_dir():
            raise ValueError("Workspace must be an existing directory")
        self.pairing_token = pairing_token or secrets.token_urlsafe(32)
        self.kicad_cli = discover_kicad_cli(kicad_cli)
        self.kicad_version = kicad_cli_version(self.kicad_cli)
        self.allowed_clone_roots = [Path(r).resolve() for r in (allowed_clone_roots or [])]
        self.ai_handler = ai_handler or default_offline_ai_handler
        self.sessions = SessionManager(
            self.pairing_token,
            session_ttl_sec=session_ttl_sec,
            lock_lease_sec=lock_lease_sec,
            clock=clock,
        )
        self._state_lock = threading.Lock()
        self.recent_designs: list[dict[str, Any]] = []
        self.conversations: list[dict[str, Any]] = []
        self.last_checks: dict[str, dict[str, Any]] = {}

    def scan_designs(self) -> list[dict[str, Any]]:
        found: list[dict[str, Any]] = []
        for parent, dirs, files in os.walk(self.root):
            p = Path(parent)
            dirs[:] = sorted(
                d for d in dirs
                if not d.startswith(".") and not (p / d).is_symlink()
                and (p / d).resolve().is_relative_to(self.root)
            )
            for fname in sorted(files):
                if fname.startswith(".") or not fname.endswith((".kicad_pcb", ".kicad_sch")):
                    continue
                fpath = p / fname
                if fpath.is_symlink() or not fpath.is_file():
                    continue
                st = fpath.stat()
                if st.st_size > MAX_DOC_BYTES:
                    continue
                rel = fpath.relative_to(self.root).as_posix()
                found.append({
                    "path": rel,
                    "name": fname,
                    "kind": "pcb" if fname.endswith(".kicad_pcb") else "schematic",
                    "size_bytes": st.st_size,
                    "mtime": round(st.st_mtime, 2),
                    "last_check": self.last_checks.get(rel),
                })
        return found

    def record_recent(self, rel: str, kind: str) -> None:
        with self._state_lock:
            self.recent_designs = [r for r in self.recent_designs if r["path"] != rel]
            self.recent_designs.insert(0, {
                "path": rel,
                "name": Path(rel).name,
                "kind": kind,
                "opened_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                "last_check": self.last_checks.get(rel),
            })
            self.recent_designs = self.recent_designs[:20]

    def list_parts(self, query: str = "") -> list[dict[str, Any]]:
        q = query.strip().lower()
        parts: list[dict[str, Any]] = [dict(p) for p in BUILTIN_PARTS]
        seen_ids = {p["id"] for p in parts}
        # Dynamically harvest parts from workspace designs for "My Parts".
        for item in self.scan_designs()[:25]:
            rel = item["path"]
            try:
                text = (self.root / rel).read_text(encoding="utf-8", errors="replace")
                if item["kind"] == "pcb":
                    parsed = parse_kicad_pcb(text)
                    for fp in parsed["footprints"]:
                        pid = f"ws:pcb:{fp['lib_id'] or fp['ref']}:{fp['value']}"
                        if pid in seen_ids:
                            continue
                        seen_ids.add(pid)
                        parts.append({
                            "id": pid,
                            "name": f"{fp['ref']} {fp['value'] or fp['lib_id']}".strip(),
                            "category": "Workspace PCB",
                            "kind": "pcb",
                            "ref_prefix": re.sub(r"[0-9]+$", "", fp["ref"]) or "U",
                            "value": fp["value"] or "Part",
                            "footprint": fp["lib_id"] or "TestPoint:TestPoint_Pad_D1.0mm",
                            "lib_id": "",
                            "package": fp["layer"],
                            "pins": len(fp["pads"]),
                            "source": rel,
                            "description": f"From {rel}",
                        })
                else:
                    parsed = parse_kicad_sch(text)
                    for sym in parsed["symbols"]:
                        pid = f"ws:sch:{sym['lib_id']}:{sym['value']}"
                        if pid in seen_ids:
                            continue
                        seen_ids.add(pid)
                        parts.append({
                            "id": pid,
                            "name": f"{sym['ref']} {sym['value'] or sym['lib_id']}".strip(),
                            "category": "Workspace SCH",
                            "kind": "schematic",
                            "ref_prefix": re.sub(r"[0-9]+$", "", sym["ref"]) or "U",
                            "value": sym["value"] or "Part",
                            "footprint": sym["footprint"],
                            "lib_id": sym["lib_id"],
                            "package": "Schematic Symbol",
                            "pins": 2,
                            "source": rel,
                            "description": f"From {rel}",
                        })
            except Exception:
                continue
        if q:
            parts = [
                p for p in parts
                if q in p["name"].lower() or q in p["category"].lower()
                or q in p.get("value", "").lower() or q in p.get("footprint", "").lower()
                or q in p.get("lib_id", "").lower()
            ]
        return parts

    def _get_or_load_buffer(self, sess: ClientSession, rel: str) -> tuple[Path, DocBuffer]:
        full = safe_rel_path(self.root, rel, allowed_exts=(".kicad_pcb", ".kicad_sch"))
        buf = sess.buffers.get(rel)
        if buf is None:
            text = full.read_text(encoding="utf-8")
            buf = DocBuffer(working_text=text, saved_sha256=sha256_text(text), revision=0)
            sess.buffers[rel] = buf
        elif not buf.dirty:
            disk_text = full.read_text(encoding="utf-8")
            disk_sha = sha256_text(disk_text)
            if disk_sha != buf.saved_sha256:
                buf.working_text = disk_text
                buf.saved_sha256 = disk_sha
        return full, buf

    def get_document(self, sess: ClientSession, rel: str, *, net_filter: str = "") -> dict[str, Any]:
        full, buf = self._get_or_load_buffer(sess, rel)
        parsed = parse_kicad_pcb(buf.working_text) if full.suffix == ".kicad_pcb" else parse_kicad_sch(buf.working_text)
        self.record_recent(rel, parsed["kind"])
        return {
            "path": rel,
            "kind": parsed["kind"],
            "document": parsed,
            "net_filter": net_filter,
            "revision": buf.revision,
            "dirty": buf.dirty,
            "undo_depth": len(buf.undo_stack),
            "redo_depth": len(buf.redo_stack),
            "working_sha256": sha256_text(buf.working_text),
            "saved_sha256": buf.saved_sha256,
            "last_check": self.last_checks.get(rel),
        }

    def get_3d_view(self, sess: ClientSession, rel: str, *, explode_t: float = 0.0, net_filter: str = "") -> dict[str, Any]:
        full, buf = self._get_or_load_buffer(sess, rel)
        if full.suffix != ".kicad_pcb":
            raise CompanionError(400, "3D viewer requires a .kicad_pcb file", "not_a_pcb")
        parsed = parse_kicad_pcb(buf.working_text)
        payload = build_3d_scene_payload(parsed, explode_t=explode_t, net_filter=net_filter)
        payload["path"] = rel
        payload["revision"] = buf.revision
        return payload

    def edit_document(self, sess: ClientSession, rel: str, op: dict[str, Any]) -> dict[str, Any]:
        self.sessions.require_edit_unlocked(sess)
        full, buf = self._get_or_load_buffer(sess, rel)
        self.sessions.acquire_lock(sess, rel)
        prev_text = buf.working_text
        if full.suffix == ".kicad_pcb":
            new_text, summary = apply_pcb_edit(prev_text, op)
        else:
            new_text, summary = apply_sch_edit(prev_text, op)
        buf.revision += 1
        buf.undo_stack.append(UndoEntry(prev_text=prev_text, new_text=new_text, summary=summary, revision=buf.revision))
        buf.redo_stack.clear()
        buf.working_text = new_text
        res = self.get_document(sess, rel)
        res["edit_summary"] = summary
        return res

    def undo_document(self, sess: ClientSession, rel: str) -> dict[str, Any]:
        self.sessions.require_edit_unlocked(sess)
        _, buf = self._get_or_load_buffer(sess, rel)
        self.sessions.acquire_lock(sess, rel)
        if not buf.undo_stack:
            raise CompanionError(409, "Nothing to undo", "empty_undo")
        entry = buf.undo_stack.pop()
        buf.redo_stack.append(entry)
        buf.working_text = entry.prev_text
        buf.revision += 1
        res = self.get_document(sess, rel)
        res["undone"] = entry.summary
        return res

    def redo_document(self, sess: ClientSession, rel: str) -> dict[str, Any]:
        self.sessions.require_edit_unlocked(sess)
        _, buf = self._get_or_load_buffer(sess, rel)
        self.sessions.acquire_lock(sess, rel)
        if not buf.redo_stack:
            raise CompanionError(409, "Nothing to redo", "empty_redo")
        entry = buf.redo_stack.pop()
        buf.undo_stack.append(entry)
        buf.working_text = entry.new_text
        buf.revision += 1
        res = self.get_document(sess, rel)
        res["redone"] = entry.summary
        return res

    def save_document(self, sess: ClientSession, rel: str) -> dict[str, Any]:
        self.sessions.require_edit_unlocked(sess)
        full, buf = self._get_or_load_buffer(sess, rel)
        self.sessions.acquire_lock(sess, rel)
        # Re-verify syntax before writing atomically to disk.
        _find_root(buf.working_text, "kicad_pcb" if full.suffix == ".kicad_pcb" else "kicad_sch")
        atomic_write_text(full, buf.working_text)
        buf.saved_sha256 = sha256_text(buf.working_text)
        res = self.get_document(sess, rel)
        res["saved"] = True
        return res

    def run_check(self, sess: ClientSession, rel: str) -> dict[str, Any]:
        full, buf = self._get_or_load_buffer(sess, rel)
        result = run_kicad_check(full, buf.working_text, kicad_cli=self.kicad_cli)
        result["path"] = rel
        result["revision"] = buf.revision
        with self._state_lock:
            self.last_checks[rel] = result
            for item in self.recent_designs:
                if item["path"] == rel:
                    item["last_check"] = result
        return result

    def create_project(self, sess: ClientSession, name: str) -> dict[str, Any]:
        self.sessions.require_edit_unlocked(sess)
        files = new_kicad_project_files(name)
        proj_dir = safe_rel_path(self.root, name, allow_missing=True)
        if proj_dir.exists():
            raise CompanionError(409, f"Project '{name}' already exists", "project_exists")
        created: list[str] = []
        for rel, content in files.items():
            dest = safe_rel_path(self.root, rel, allow_missing=True)
            atomic_write_text(dest, content)
            created.append(rel)
        pcb_rel = f"{name}/{name}.kicad_pcb"
        sch_rel = f"{name}/{name}.kicad_sch"
        self.record_recent(sch_rel, "schematic")
        self.record_recent(pcb_rel, "pcb")
        return {"project": name, "files": created, "pcb": pcb_rel, "schematic": sch_rel}

    def clone_repository(self, sess: ClientSession, url: str, target_name: str = "") -> dict[str, Any]:
        self.sessions.require_edit_unlocked(sess)
        source, is_local = validate_git_clone_url(url, self.allowed_clone_roots)
        if not target_name:
            tail = Path(urllib.parse.urlparse(source).path if not is_local else source).name
            target_name = re.sub(r"\.git$", "", tail)
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}", target_name):
            raise CompanionError(400, "Invalid clone destination directory name", "invalid_project_name")
        dest_rel = f"clones/{target_name}"
        dest = safe_rel_path(self.root, dest_rel, allow_missing=True)
        if dest.exists():
            raise CompanionError(409, f"Clone destination '{dest_rel}' already exists", "clone_exists")
        dest.parent.mkdir(parents=True, exist_ok=True)

        env = dict(os.environ)
        env["GIT_TERMINAL_PROMPT"] = "0"
        env["GIT_ALLOW_PROTOCOL"] = "file:https"
        cmd = [
            "git", "clone", "--no-local", "--depth", "1",
            "-c", "core.hooksPath=/dev/null",
            "-c", "core.symlinks=false",
            "--", source, str(dest),
        ]
        try:
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=60, env=env, check=False)
        except (OSError, subprocess.SubprocessError) as exc:
            raise CompanionError(502, f"Git clone failed: {exc}", "git_clone_failed") from exc
        if proc.returncode != 0:
            if dest.exists():
                shutil.rmtree(dest, ignore_errors=True)
            raise CompanionError(502, f"Git clone failed: {proc.stderr.strip()[:240]}", "git_clone_failed")

        discovered = [d for d in self.scan_designs() if d["path"].startswith(dest_rel + "/")]
        for d in discovered[:5]:
            self.record_recent(d["path"], d["kind"])
        return {
            "cloned_to": dest_rel,
            "source_kind": "local" if is_local else "https",
            "designs": discovered,
        }

    def query_ai(self, sess: ClientSession, prompt: str, doc_rel: str = "", conversation_id: str = "") -> dict[str, Any]:
        cleaned = prompt.strip()
        if not cleaned or len(cleaned) > 4000:
            raise CompanionError(400, "Prompt must be 1..4000 characters", "invalid_prompt")
        parsed = None
        if doc_rel:
            full, buf = self._get_or_load_buffer(sess, doc_rel)
            parsed = parse_kicad_pcb(buf.working_text) if full.suffix == ".kicad_pcb" else parse_kicad_sch(buf.working_text)
        context = {
            "doc_path": doc_rel or None,
            "parsed": parsed,
            "last_drc": self.last_checks.get(doc_rel) if doc_rel else None,
            "projects": self.scan_designs(),
        }
        reply = self.ai_handler(cleaned, context)
        now_iso = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
        with self._state_lock:
            conv = None
            if conversation_id:
                for c in self.conversations:
                    if c["id"] == conversation_id:
                        conv = c
                        break
            if conv is None:
                conv = {
                    "id": f"conv-{secrets.token_hex(6)}",
                    "title": cleaned[:48],
                    "doc_path": doc_rel or None,
                    "updated_at": now_iso,
                    "messages": [],
                }
                self.conversations.insert(0, conv)
                self.conversations = self.conversations[:30]
            conv["updated_at"] = now_iso
            if doc_rel:
                conv["doc_path"] = doc_rel
            conv["messages"].append({"role": "user", "text": cleaned, "at": now_iso})
            conv["messages"].append({"role": "assistant", "text": reply, "at": now_iso})
            return {"conversation": conv, "reply": reply}

    def workspace_summary(self, sess: ClientSession) -> dict[str, Any]:
        with self._state_lock:
            recents = list(self.recent_designs)
            convs = list(self.conversations)
        return {
            "session": self.sessions.session_info(sess),
            "designs": self.scan_designs(),
            "recent_designs": recents,
            "conversations": convs,
            "parts_count": len(BUILTIN_PARTS),
            "active_locks": self.sessions.active_locks(),
            "kicad_cli_available": self.kicad_cli is not None,
            "kicad_version": self.kicad_version,
        }


# ---------------------------------------------------------------------------
# HTTP / HTTPS Server
# ---------------------------------------------------------------------------

class MobileCompanionServer(socketserver.ThreadingMixIn, HTTPServer):
    server_bind = socketserver.TCPServer.server_bind
    daemon_threads = True
    allow_reuse_address = True

    def __init__(
        self,
        workspace: str | Path,
        *,
        port: int = 8765,
        bind: str = LOOPBACK,
        allow_lan_interface: str | None = None,
        pairing_token: str | None = None,
        tls_cert: str | Path | None = None,
        tls_key: str | Path | None = None,
        kicad_cli: str | None = None,
        allowed_clone_roots: list[str | Path] | None = None,
        ai_handler: Callable[[str, dict[str, Any]], str] | None = None,
        session_ttl_sec: float = 3600.0,
        lock_lease_sec: float = 300.0,
        clock: Callable[[], float] = time.monotonic,
    ) -> None:
        self.interface = local_address(bind, allow_lan_interface)
        self.app = MobileCompanionApp(
            workspace,
            pairing_token=pairing_token,
            kicad_cli=kicad_cli,
            allowed_clone_roots=allowed_clone_roots,
            ai_handler=ai_handler,
            session_ttl_sec=session_ttl_sec,
            lock_lease_sec=lock_lease_sec,
            clock=clock,
        )
        self.tls_enabled = bool(tls_cert and tls_key)
        if bool(tls_cert) != bool(tls_key):
            raise ValueError("Both --tls-cert and --tls-key must be supplied together")
        super().__init__((self.interface, port), MobileCompanionHandler)
        if self.tls_enabled:
            ctx = ensure_tls_context(tls_cert, tls_key)
            self.socket = ctx.wrap_socket(self.socket, server_side=True)

    @property
    def base_url(self) -> str:
        scheme = "https" if self.tls_enabled else "http"
        host, port = self.server_address[:2]
        return f"{scheme}://{host}:{port}"

    @property
    def pairing_url(self) -> str:
        return f"{self.base_url}/#token={self.app.pairing_token}"

    def verify_request(self, request: Any, client_address: tuple[str, int]) -> bool:
        try:
            peer = local_address(client_address[0])
        except ValueError:
            return False
        return peer == LOOPBACK or self.interface != LOOPBACK


class MobileCompanionHandler(BaseHTTPRequestHandler):
    server: MobileCompanionServer

    def log_message(self, format: str, *args: Any) -> None:  # noqa: A002
        pass  # Never log tokens or project contents.

    def _send_bytes(self, status: int, data: bytes, mime: str, *, cache_control: str = "no-store") -> None:
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Content-Type", mime)
        self.send_header("Cache-Control", cache_control)
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header(
            "Content-Security-Policy",
            "default-src 'self'; script-src 'self'; style-src 'self'; "
            "img-src 'self' data: blob:; connect-src 'self'; "
            "manifest-src 'self'; worker-src 'self'; frame-ancestors 'none'; base-uri 'none'",
        )
        self.end_headers()
        self.wfile.write(data)

    def _send_json(self, status: int, payload: dict[str, Any]) -> None:
        body = json.dumps(payload, sort_keys=True, separators=(",", ":")).encode("utf-8")
        self._send_bytes(status, body, "application/json; charset=utf-8", cache_control="no-store")

    def _validate_same_origin(self) -> bool:
        scheme = "https" if self.server.tls_enabled else "http"
        ip, port = self.server.server_address[:2]
        allowed_hosts = {f"{ip}:{port}"}
        if ip == LOOPBACK:
            allowed_hosts.add(f"localhost:{port}")
        if (scheme == "http" and port == 80) or (scheme == "https" and port == 443):
            allowed_hosts.update(h.split(":")[0] for h in tuple(allowed_hosts))

        host_hdrs = self.headers.get_all("Host") or []
        if len(host_hdrs) != 1 or host_hdrs[0] not in allowed_hosts:
            self._send_json(403, {"error": "Host refused", "code": "bad_host"})
            return False
        host = host_hdrs[0]

        origin_hdrs = self.headers.get_all("Origin")
        if origin_hdrs is not None:
            if len(origin_hdrs) != 1 or origin_hdrs[0] != f"{scheme}://{host}":
                self._send_json(403, {"error": "Cross-origin request refused", "code": "bad_origin"})
                return False

        sfs_hdrs = self.headers.get_all("Sec-Fetch-Site")
        if sfs_hdrs is not None:
            if len(sfs_hdrs) != 1 or sfs_hdrs[0] not in ("same-origin", "none"):
                self._send_json(403, {"error": "Cross-site fetch refused", "code": "bad_fetch_site"})
                return False
        return True

    def _read_json_body(self) -> dict[str, Any]:
        if "Transfer-Encoding" in self.headers:
            raise CompanionError(400, "Chunked bodies refused", "invalid_body")
        cl_hdrs = self.headers.get_all("Content-Length") or []
        if len(cl_hdrs) != 1:
            raise CompanionError(400, "Content-Length required", "invalid_body")
        try:
            length = int(cl_hdrs[0])
        except ValueError as exc:
            raise CompanionError(400, "Invalid Content-Length", "invalid_body") from exc
        if length < 0 or length > MAX_BODY_BYTES:
            raise CompanionError(413, "Request payload too large", "payload_too_large")
        if length == 0:
            return {}
        raw = self.rfile.read(length)
        if len(raw) != length:
            raise CompanionError(400, "Truncated request body", "invalid_body")
        try:
            data = json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            raise CompanionError(400, "Malformed JSON payload", "invalid_json") from exc
        if not isinstance(data, dict):
            raise CompanionError(400, "JSON body must be an object", "invalid_json")
        return data

    def _extract_bearer(self) -> str:
        auth = self.headers.get("Authorization", "")
        if auth.startswith("Bearer "):
            return auth[7:].strip()
        return self.headers.get("X-HR-Session", "").strip()

    def _require_session(self) -> ClientSession:
        return self.server.app.sessions.authenticate(self._extract_bearer())

    def _dispatch(self, fn: Callable[[], None]) -> None:
        try:
            fn()
        except CompanionError as err:
            self._send_json(err.status, {"error": err.message, "code": err.code})
        except (KeyError, TypeError, ValueError) as err:
            self._send_json(400, {"error": str(err), "code": "bad_request"})

    def do_GET(self) -> None:
        if not self._validate_same_origin():
            return
        parsed_url = urllib.parse.urlparse(self.path)
        path = parsed_url.path
        qs = urllib.parse.parse_qs(parsed_url.query)

        if path in STATIC_ASSETS:
            fname, mime = STATIC_ASSETS[path]
            asset_path = ASSETS_DIR / fname
            if not asset_path.is_file():
                self._send_json(404, {"error": "Asset missing", "code": "not_found"})
                return
            cc = "no-cache" if path in ("/", "/index.html", "/sw.js") else "public, max-age=300"
            self._send_bytes(200, asset_path.read_bytes(), mime, cache_control=cc)
            return

        if path == "/api/health":
            self._send_json(200, {
                "ok": True,
                "tls": self.server.tls_enabled,
                "kicad_cli_available": self.server.app.kicad_cli is not None,
                "kicad_version": self.server.app.kicad_version,
            })
            return

        def _handle() -> None:
            sess = self._require_session()
            if path == "/api/session":
                self._send_json(200, self.server.app.sessions.session_info(sess))
            elif path == "/api/workspace":
                self._send_json(200, self.server.app.workspace_summary(sess))
            elif path == "/api/parts":
                q = qs.get("q", [""])[0]
                self._send_json(200, {"parts": self.server.app.list_parts(q)})
            elif path == "/api/conversations":
                with self.server.app._state_lock:
                    convs = list(self.server.app.conversations)
                self._send_json(200, {"conversations": convs})
            elif path == "/api/doc":
                doc_rel = qs.get("path", [""])[0]
                net_filter = qs.get("net", [""])[0]
                self._send_json(200, self.server.app.get_document(sess, doc_rel, net_filter=net_filter))
            elif path == "/api/doc/3d":
                doc_rel = qs.get("path", [""])[0]
                explode_t = float(qs.get("explode_t", ["0.0"])[0])
                net_filter = qs.get("net", [""])[0]
                self._send_json(200, self.server.app.get_3d_view(sess, doc_rel, explode_t=explode_t, net_filter=net_filter))
            else:
                raise CompanionError(404, "Endpoint not found", "not_found")

        self._dispatch(_handle)

    def do_POST(self) -> None:
        if not self._validate_same_origin():
            return
        path = urllib.parse.urlparse(self.path).path

        def _handle() -> None:
            body = self._read_json_body()
            if path == "/api/session":
                tok = self._extract_bearer() or str(body.get("token", ""))
                sess = self.server.app.sessions.create_session(tok)
                info = self.server.app.sessions.session_info(sess)
                info["session_token"] = sess.token
                self._send_json(200, info)
                return

            if path == "/api/session/disconnect":
                # Supports sendBeacon body-carried session token for clean unload lock release.
                tok = self._extract_bearer() or str(body.get("session_token", ""))
                sess = self.server.app.sessions.authenticate(tok)
                self._send_json(200, self.server.app.sessions.revoke_session(sess))
                return

            sess = self._require_session()
            if path == "/api/session/mode":
                if not isinstance(body.get("edit_unlocked"), bool):
                    raise CompanionError(400, "edit_unlocked must be boolean", "invalid_body")
                self._send_json(200, self.server.app.sessions.set_edit_mode(sess, body["edit_unlocked"]))
            elif path == "/api/session/revoke":
                self._send_json(200, self.server.app.sessions.revoke_session(sess))
            elif path == "/api/doc/measure":
                res = measure_delta(body["x1"], body["y1"], body["x2"], body["y2"])
                self._send_json(200, res)
            elif path == "/api/drc":
                self._send_json(200, self.server.app.run_check(sess, str(body.get("path", ""))))
            elif path == "/api/ai/query":
                self._send_json(
                    200,
                    self.server.app.query_ai(
                        sess,
                        str(body.get("prompt", "")),
                        doc_rel=str(body.get("path", "")),
                        conversation_id=str(body.get("conversation_id", "")),
                    ),
                )
            elif path == "/api/doc/edit":
                self._send_json(200, self.server.app.edit_document(sess, str(body.get("path", "")), body.get("op", {})))
            elif path == "/api/doc/undo":
                self._send_json(200, self.server.app.undo_document(sess, str(body.get("path", ""))))
            elif path == "/api/doc/redo":
                self._send_json(200, self.server.app.redo_document(sess, str(body.get("path", ""))))
            elif path == "/api/doc/save":
                self._send_json(200, self.server.app.save_document(sess, str(body.get("path", ""))))
            elif path == "/api/projects/new":
                self._send_json(201, self.server.app.create_project(sess, str(body.get("name", ""))))
            elif path == "/api/projects/clone":
                self._send_json(
                    201,
                    self.server.app.clone_repository(
                        sess,
                        str(body.get("url", "")),
                        target_name=str(body.get("target_name", "")),
                    ),
                )
            else:
                raise CompanionError(404, "Endpoint not found", "not_found")

        self._dispatch(_handle)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("workspace", help="Project workspace directory")
    parser.add_argument("--port", type=int, default=8765, help="Port to bind (default: 8765)")
    parser.add_argument("--bind", default=LOOPBACK, help="Bind IPv4 address (default: 127.0.0.1)")
    parser.add_argument("--allow-lan-interface", default=None, help="Explicit private LAN IPv4 address")
    parser.add_argument("--token", default=None, help="Pairing token (generated if omitted)")
    parser.add_argument("--tls-cert", default=None, help="TLS certificate PEM path")
    parser.add_argument("--tls-key", default=None, help="TLS private key PEM path")
    parser.add_argument("--kicad-cli", default=None, help="Path to kicad-cli executable")
    parser.add_argument("--allow-clone-root", action="append", default=[], help="Allowed local Git clone root")
    args = parser.parse_args(argv)

    server = MobileCompanionServer(
        args.workspace,
        port=args.port,
        bind=args.bind,
        allow_lan_interface=args.allow_lan_interface,
        pairing_token=args.token,
        tls_cert=args.tls_cert,
        tls_key=args.tls_key,
        kicad_cli=args.kicad_cli,
        allowed_clone_roots=args.allow_clone_root,
    )
    print(f"HyperRoute Mobile Companion listening on {server.base_url}", flush=True)
    print(f"Pairing URL: {server.pairing_url}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
