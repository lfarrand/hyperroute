#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Held-out native KiCad corpus manager, deduplicator, synthetic generator, and scorer (Plan item 54).

Manages a held-out evaluation corpus stratified by:
  - layer count: `2L`, `4L`, `6L`
  - density: `low`, `medium`, `high`
  - pad access: `standard-tht`, `fine-pitch-smd`, `dense-bga-like`
  - origin: `real` (verified permissively licensed upstream designs) vs `synthetic`
    (deterministic controlled-difficulty KiCad 10 boards)

Provides:
  1. Pure-Python canonical geometry fingerprinting and exact/near-duplicate deduplication against
     the 8 KiCad demos, the 21 KRT corpus boards, and any other reference/training suite.
  2. Deterministic KiCad 10 `.kicad_pcb` + `.kicad_pro` generator spanning all strata with
     frozen placements and explicit design rules.
  3. Manifest integrity verification (SHA-256 checksums, SPDX licences, notice files, strata,
     exclusions, and zero geometry overlap against reference suites).
  4. Frozen-placement evaluation runner routing with HyperRoute and scoring every board through
     `tools/connectivity_score.py` on KiCad 10 (whole-board clean pass, partial clean
     connectivity, vias, wire length, missing outputs, work/expansions, and zero-new-DRC checks).

Sub-commands:
  check               Check both seals and all benchmark records (default)
  fingerprint         Print canonical geometry fingerprints and strata for .kicad_pcb files
  dedupe              Deduplicate candidate .kicad_pcb files against reference folders
  generate-synthetic  Generate the deterministic stratified synthetic KiCad 10 suite
  validate            Verify manifest.json integrity, checksums, licences, strata, and dedupe
  evaluate            Route a held-out corpus on frozen placements and score via connectivity_score
"""
import argparse
from collections import Counter, defaultdict
import gzip
import hashlib
import json
import math
import os
from pathlib import Path
import random
import re
import sys
import uuid
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import bench  # noqa: E402
import connectivity_score as cs  # noqa: E402
import corpus  # noqa: E402
import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

SCHEMA_VERSION = 1
MANIFEST_FILENAME = "manifest.json"
BENCH_DIR = Path(HERE).parent / "bench"
SEALED_SETS = ("heldout", "heldout2")

# The original evaluation and the external suites' exclusion records already
# named set 1 at 930db4da9. Only these exact files can retain those references.
_FIRST_SET_RECORDS = {
    "sweeps/2026-12-13_e4-heldout-corpus/README.md": "86941bdfa20d8d4fffc1447b39b4eb1054823cf109ff4d4c20001f94bb73c21e",
    "sweeps/2026-12-13_e4-heldout-corpus/scores.json": "4e602814ac7f1b264f9d29b792f947a3b871beb6683c8939cbb585523364f1f8",
    "sweeps/2026-12-21_item133-external-bench/inputs.json": "afb9e848e3625ad39b8c2d6609cb81519478ff0f12a7be044b98421f49a7a6ae",
    "sweeps/2026-12-23_item133-external-suites/pcbworld-causes.csv": "8c5f383f294b46c049e0d7a7fe3244193ca7d2fd5220471491e1f0d03717932b",
    "sweeps/2026-12-23_item133-external-suites/pcbworld.csv": "524c90f7ea239c30ae888e37f90b910a9c314da1d07385ac3438a90c3be6bd4c",
    "sweeps/2026-12-23_item133-external-suites/pcbworld.json": "aa9a497b8605b06d0b7a53f2028ff6401dd4ddf8bff74bacebf074f161346e22",
    "sweeps/2026-12-23_item133-external-suites/README.md": "576153766123548098021ad36e49c7b65bad24d403cf8540810125b48055b6ea",
    "sweeps/2026-12-26_item289-pcbench/pcbench.csv": "61210ed890b0d5e5a9904f44368688536215dd07bcbe881d9f9c2173b15ae35f",
    "sweeps/2026-12-26_item289-pcbench/pcbench.json": "3a2d0dfffbf3a1e000aa2890665db76de96749ee3ba3fdb9c970f5b376837136",
}

ALLOWED_LAYER_STRATA = ("2L", "4L", "6L")
ALLOWED_DENSITY_STRATA = ("low", "medium", "high")
ALLOWED_PAD_ACCESS_STRATA = ("standard-tht", "fine-pitch-smd", "dense-bga-like")
ALLOWED_ORIGINS = ("real", "synthetic")

REAL_PERMISSIVE_SPDX = frozenset({
    "MIT",
    "BSD-2-Clause",
    "BSD-3-Clause",
    "Apache-2.0",
    "0BSD",
    "ISC",
    "CC0-1.0",
    "Unlicense",
    "CERN-OHL-P-2.0",
})
SYNTHETIC_ALLOWED_SPDX = REAL_PERMISSIVE_SPDX | frozenset({"AGPL-3.0-or-later"})

# Geometry quantization & deduplication parameters.
PAD_QUANT_MM = 0.05  # 50 um quantization for translation/rotation-invariant pad cloud matching
NEAR_DUPLICATE_JACCARD = 0.85
NEAR_DUPLICATE_OUTLINE_REL = 0.05
NEAR_DUPLICATE_OUTLINE_ABS_MM = 1.0

# Stratification thresholds (documented in bench/corpus/heldout/README.md).
DENSITY_HIGH_CONNS = 80
DENSITY_HIGH_PER_CM2 = 3.5
DENSITY_MED_CONNS = 25
DENSITY_MED_PER_CM2 = 1.2
FINE_PITCH_MAX_MM = 0.85
BGA_MIN_GRID_AXIS = 4
BGA_MIN_PADS = 16
BGA_MAX_PITCH_MM = 1.27


# ---------------------------------------------------------------------------
# Basic helpers
# ---------------------------------------------------------------------------

def bytes_sha256(data):
    return hashlib.sha256(data).hexdigest()


def file_sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def _det_uuid(namespace, key):
    digest = bytearray(hashlib.sha256(f"{namespace}:{key}".encode("utf-8")).digest()[:16])
    digest[6] = (digest[6] & 0x0F) | 0x40
    digest[8] = (digest[8] & 0x3F) | 0x80
    return str(uuid.UUID(bytes=bytes(digest)))


def _sexpr_children(node, key):
    return [c for c in node if isinstance(c, list) and c and c[0] == key]


def _sexpr_first(node, key):
    for c in node:
        if isinstance(c, list) and c and c[0] == key:
            return c
    return None


def _float(val, default=0.0):
    try:
        return float(val)
    except (TypeError, ValueError):
        return default


def _parse_at(node):
    """Parse `(at X Y [ANGLE])` from a KiCad S-expr node."""
    at = _sexpr_first(node, "at")
    if not at or len(at) < 3:
        return 0.0, 0.0, 0.0
    x = _float(at[1])
    y = _float(at[2])
    rot = _float(at[3]) if len(at) > 3 else 0.0
    return x, y, rot


def _transform_point(fx, fy, frot_deg, px, py):
    """Transform a footprint-local point `(px, py)` into board coordinates (KiCad Y-down)."""
    if frot_deg == 0.0:
        return fx + px, fy + py
    rad = math.radians(frot_deg)
    c = math.cos(rad)
    s = math.sin(rad)
    return fx + px * c + py * s, fy - px * s + py * c


def _layer_of(node):
    lay = _sexpr_first(node, "layer")
    return str(lay[1]) if lay and len(lay) > 1 else ""


def _pad_net_key(pad_node):
    """Extract normalized net identity from a KiCad 4-10 pad node, or '' if unconnected."""
    net = _sexpr_first(pad_node, "net")
    name = ns.read_net(net, {}, where="pad")
    if name:
        return rt.plain_net_name(name)
    # KiCad 4-9: (net 3 "") is a net without a name. (net 0 "") is no net.
    return f"__net_{net[1]}" if net and len(net) > 2 and net[1] != "0" else ""


def _pad_has_copper(pad_node, copper_layer_names=None):
    kind = str(pad_node[2]) if len(pad_node) > 2 else ""
    if kind == "np_thru_hole":
        return False
    layers_node = _sexpr_first(pad_node, "layers")
    if not layers_node:
        return kind in ("thru_hole", "smd", "connect")
    known = copper_layer_names or ()
    for tok in layers_node[1:]:
        s = str(tok)
        if s.endswith(".Cu") or s == "*.Cu" or s in known:
            return True
    return False


def _outline_points_from_graphic(node, fx=0.0, fy=0.0, frot=0.0):
    """Extract board-frame sample points from an Edge.Cuts graphic primitive."""
    pts = []
    tag = node[0]
    # These shapes can go outside the box of their corners. A chord is at most 5 um from the curve.
    parts = (ns.outline_shape(node) or ("", []))[1]
    curved = any(part[0] in ("arc", "curve") for part in parts)
    if curved and (tag.endswith(("_poly", "_curve")) or tag == "fp_rect" and frot % 90):
        for part, *p in parts:
            if part == "curve":
                p = ns.curve_points(*p, 0.005)
            elif part == "arc":
                p = [(x / 1e6, y / 1e6) for x, y in ns._arc_points_nm(*((x * 1e6, y * 1e6) for x, y in p), 5000)]
            pts.extend(_transform_point(fx, fy, frot, x, y) for x, y in p)
    elif tag in ("gr_line", "fp_line", "gr_rect", "fp_rect"):
        for key in ("start", "end"):
            sub = _sexpr_first(node, key)
            if sub and len(sub) >= 3:
                pts.append(_transform_point(fx, fy, frot, _float(sub[1]), _float(sub[2])))
    elif parts and parts[0][0] == "circle":
        (cx, cy), (ex, ey) = parts[0][1:]
        r = math.hypot(ex - cx, ey - cy)
        for dx, dy in ((-r, 0.0), (r, 0.0), (0.0, -r), (0.0, r)):
            pts.append(_transform_point(fx, fy, frot, cx + dx, cy + dy))
    elif tag in ("gr_arc", "fp_arc"):
        for key in ("start", "mid", "end"):
            sub = _sexpr_first(node, key)
            if sub and len(sub) >= 3:
                pts.append(_transform_point(fx, fy, frot, _float(sub[1]), _float(sub[2])))
    elif tag in ("gr_poly", "fp_poly"):
        pts_node = _sexpr_first(node, "pts")
        if pts_node:
            for xy in _sexpr_children(pts_node, "xy"):
                if len(xy) >= 3:
                    pts.append(_transform_point(fx, fy, frot, _float(xy[1]), _float(xy[2])))
    return pts


def _canonical_pad_cloud(coords, quant_mm=PAD_QUANT_MM):
    """Return translation- and 90-degree-rotation-invariant quantized sorted pad coordinates."""
    if not coords:
        return []
    inv = 1.0 / quant_mm
    rotations = (
        lambda x, y: (x, y),
        lambda x, y: (-y, x),
        lambda x, y: (-x, -y),
        lambda x, y: (y, -x),
    )
    best = None
    for rot in rotations:
        rpts = [rot(x, y) for x, y in coords]
        min_x = min(p[0] for p in rpts)
        min_y = min(p[1] for p in rpts)
        cloud = sorted((int(round((x - min_x) * inv)), int(round((y - min_y) * inv))) for x, y in rpts)
        if best is None or cloud < best:
            best = cloud
    return best


def _footprint_pitch_and_bga(fp_pads):
    """Return `(min_pitch_mm, is_bga_like)` for one footprint's copper pads `[(kind, x, y)]`."""
    n = len(fp_pads)
    if n < 2:
        return None, False
    min_d = float("inf")
    for i in range(n):
        _, x0, y0 = fp_pads[i]
        for j in range(i + 1, n):
            _, x1, y1 = fp_pads[j]
            d = math.hypot(x1 - x0, y1 - y0)
            if d > 1e-4 and d < min_d:
                min_d = d
    min_pitch = round(min_d, 4) if math.isfinite(min_d) else None

    # BGA-like detection: >= 16 SMD pads arranged in >= 4 distinct X columns and >= 4 distinct Y rows
    # with dense grid fill and pitch <= BGA_MAX_PITCH_MM.
    smd_pts = [(x, y) for kind, x, y in fp_pads if kind == "smd"]
    is_bga = False
    if len(smd_pts) >= BGA_MIN_PADS and min_pitch is not None and min_pitch <= BGA_MAX_PITCH_MM:
        xs = sorted({round(x, 2) for x, _ in smd_pts})
        ys = sorted({round(y, 2) for _, y in smd_pts})
        if len(xs) >= BGA_MIN_GRID_AXIS and len(ys) >= BGA_MIN_GRID_AXIS:
            # Interior pads exist when pads lie strictly inside both X and Y extremes.
            x_lo, x_hi = xs[0] + 0.05, xs[-1] - 0.05
            y_lo, y_hi = ys[0] + 0.05, ys[-1] - 0.05
            interior = sum(1 for x, y in smd_pts if x_lo < x < x_hi and y_lo < y < y_hi)
            if interior >= 4:
                is_bga = True
    return min_pitch, is_bga


# ---------------------------------------------------------------------------
# Board geometry fingerprinting, stratification & deduplication
# ---------------------------------------------------------------------------

def extract_board_geometry(pcb_text, *, sha256=None, board_name=""):
    """Extract canonical geometry fingerprint & structural metrics from a `.kicad_pcb` string.

    Works purely in Python across KiCad 4..10 board files without importing `pcbnew`.
    Strips all tracks/vias/zones and ignores net/reference names so re-routed, translated,
    renamed, or 90-degree-rotated copies produce the exact same `geometry_hash`.
    """
    tree = rt.sexpr_parse(pcb_text)
    root = tree[0] if tree and isinstance(tree[0], list) else []
    if not root or root[0] != "kicad_pcb":
        raise ValueError("not a KiCad board file")

    copper_layer_names = set()
    for group in _sexpr_children(root, "layers"):
        for entry in group[1:]:
            if not (isinstance(entry, list) and len(entry) > 1):
                continue
            lname = str(entry[1])
            ltype = str(entry[2]) if len(entry) > 2 else ""
            if lname.endswith(".Cu") or ltype in ("signal", "power", "mixed", "jumper"):
                copper_layer_names.add(lname)
    copper_layers = len(copper_layer_names)

    outline_pts = []
    outline_skipped = []
    for tag in ("gr_line", "gr_rect", "gr_arc", "gr_circle", "gr_poly", "gr_curve"):
        for node in _sexpr_children(root, tag):
            if _layer_of(node) == "Edge.Cuts":
                pts = _outline_points_from_graphic(node)
                outline_pts.extend(pts)
                outline_skipped += [] if pts else [tag]

    pad_coords = []
    net_pad_counts = Counter()
    smd_count = 0
    tht_count = 0
    min_pitch = None
    has_bga_like = False

    footprints = _sexpr_children(root, "footprint") + _sexpr_children(root, "module")
    for fp in footprints:
        fx, fy, frot = _parse_at(fp)
        for tag in ("fp_line", "fp_rect", "fp_arc", "fp_circle", "fp_poly", "fp_curve"):
            for node in _sexpr_children(fp, tag):
                if _layer_of(node) == "Edge.Cuts":
                    pts = _outline_points_from_graphic(node, fx, fy, frot)
                    outline_pts.extend(pts)
                    outline_skipped += [] if pts else [tag]

        fp_pads = []
        for pad in _sexpr_children(fp, "pad"):
            if not _pad_has_copper(pad, copper_layer_names):
                continue
            kind = str(pad[2]) if len(pad) > 2 else ""
            px, py, _ = _parse_at(pad)
            bx, by = _transform_point(fx, fy, frot, px, py)
            pad_coords.append((bx, by))
            fp_pads.append((kind, bx, by))
            if kind == "smd":
                smd_count += 1
            elif kind == "thru_hole":
                tht_count += 1
            net_key = _pad_net_key(pad)
            if net_key:
                net_pad_counts[net_key] += 1

        fp_pitch, fp_bga = _footprint_pitch_and_bga(fp_pads)
        if fp_pitch is not None:
            min_pitch = fp_pitch if min_pitch is None else min(min_pitch, fp_pitch)
        if fp_bga:
            has_bga_like = True

    if outline_skipped:
        print(f"warning: outline_shape_skipped: {ns.outline_warning(outline_skipped)}", file=sys.stderr)
    bbox_pts = outline_pts or pad_coords
    if bbox_pts:
        xs = [p[0] for p in bbox_pts]
        ys = [p[1] for p in bbox_pts]
        w_mm = max(xs) - min(xs)
        h_mm = max(ys) - min(ys)
    else:
        w_mm = h_mm = 0.0
    short_side, long_side = sorted((round(w_mm, 2), round(h_mm, 2)))
    area_cm2 = round((w_mm * h_mm) / 100.0, 3)

    net_degrees = sorted((cnt for cnt in net_pad_counts.values() if cnt >= 2), reverse=True)
    routable_nets = len(net_degrees)
    estimated_connections = sum(d - 1 for d in net_degrees)
    pad_count = len(pad_coords)
    smd_ratio = round(smd_count / pad_count, 3) if pad_count else 0.0
    conns_per_cm2 = round(estimated_connections / area_cm2, 3) if area_cm2 > 0 else 0.0
    pads_per_cm2 = round(pad_count / area_cm2, 3) if area_cm2 > 0 else 0.0

    cloud = _canonical_pad_cloud(pad_coords)
    canon_payload = {
        "layers": copper_layers,
        "outline_05mm": [int(round(short_side * 2.0)), int(round(long_side * 2.0))],
        "net_degrees": net_degrees,
        "pads": cloud,
    }
    geometry_hash = hashlib.sha256(
        json.dumps(canon_payload, separators=(",", ":")).encode("utf-8")
    ).hexdigest()

    return {
        "board": board_name,
        "sha256": sha256 or bytes_sha256(pcb_text.encode("utf-8")),
        "geometry_hash": geometry_hash,
        "copper_layers": copper_layers,
        "outline_mm": [short_side, long_side],
        "area_cm2": area_cm2,
        "pad_count": pad_count,
        "smd_count": smd_count,
        "tht_count": tht_count,
        "smd_ratio": smd_ratio,
        "min_pitch_mm": round(min_pitch, 3) if min_pitch is not None else None,
        "has_bga_like": has_bga_like,
        "routable_nets": routable_nets,
        "estimated_connections": estimated_connections,
        "connections_per_cm2": conns_per_cm2,
        "pads_per_cm2": pads_per_cm2,
        "net_degrees": net_degrees,
        "canonical_pads": cloud,
    }


def fingerprint_file(path, board_name=None):
    with open(path, "rb") as f:
        raw = f.read()
    name = board_name or os.path.splitext(os.path.basename(path))[0]
    return extract_board_geometry(raw.decode("utf-8", errors="replace"), sha256=bytes_sha256(raw), board_name=name)


def compact_fingerprint(fp):
    """Strip bulk pad-cloud array for storing compact summaries in JSON manifests."""
    return {k: v for k, v in fp.items() if k not in ("canonical_pads", "net_degrees")}


def classify_strata(fp, *, origin="real"):
    """Classify a board fingerprint into `(layer_count, density, pad_access, origin)` strata."""
    if origin not in ALLOWED_ORIGINS:
        raise ValueError(f"unknown origin {origin!r}; expected one of {ALLOWED_ORIGINS}")

    layers = int(fp.get("copper_layers") or 0)
    if layers <= 2:
        layer_stratum = "2L"
    elif layers <= 4:
        layer_stratum = "4L"
    else:
        layer_stratum = "6L"

    if fp.get("has_bga_like"):
        pad_access = "dense-bga-like"
    elif (fp.get("smd_ratio") or 0.0) >= 0.5 and fp.get("min_pitch_mm") is not None and fp["min_pitch_mm"] <= FINE_PITCH_MAX_MM:
        pad_access = "fine-pitch-smd"
    else:
        pad_access = "standard-tht"

    est = int(fp.get("estimated_connections") or 0)
    per_cm2 = float(fp.get("connections_per_cm2") or 0.0)
    if est >= DENSITY_HIGH_CONNS or per_cm2 >= DENSITY_HIGH_PER_CM2:
        density = "high"
    elif est >= DENSITY_MED_CONNS or per_cm2 >= DENSITY_MED_PER_CM2:
        density = "medium"
    else:
        density = "low"

    return {
        "layer_count": layer_stratum,
        "density": density,
        "pad_access": pad_access,
        "origin": origin,
    }


def _multiset_jaccard(seq_a, seq_b):
    ca, cb = Counter(seq_a), Counter(seq_b)
    union = sum((ca | cb).values())
    if union == 0:
        return 1.0
    inter = sum((ca & cb).values())
    return inter / union


def compare_fingerprints(a, b, *, near_threshold=NEAR_DUPLICATE_JACCARD):
    """Compare two board fingerprints.

    Returns `(match_kind, similarity)` where `match_kind` is one of:
      - `exact_file`: identical raw file SHA-256
      - `exact_geometry`: identical canonical geometry hash (invariant to translation, 90 deg
        rotation, track/via/zone changes, and net/ref renaming)
      - `near_geometry`: same copper layer count, compatible outline and pad count, and both
        canonical pad cloud Jaccard and net-degree Jaccard >= `near_threshold`
      - `distinct`: geometries are distinct
    """
    if a.get("sha256") and b.get("sha256") and a["sha256"] == b["sha256"]:
        return "exact_file", 1.0
    if a.get("geometry_hash") and b.get("geometry_hash") and a["geometry_hash"] == b["geometry_hash"]:
        return "exact_geometry", 1.0

    if a.get("copper_layers") != b.get("copper_layers"):
        return "distinct", 0.0

    pa, pb = int(a.get("pad_count") or 0), int(b.get("pad_count") or 0)
    if pa < 4 or pb < 4:
        return "distinct", 0.0
    if abs(pa - pb) / max(pa, pb) > (1.0 - near_threshold) + 1e-9:
        return "distinct", 0.0

    oa, ob = a.get("outline_mm") or [0.0, 0.0], b.get("outline_mm") or [0.0, 0.0]
    for sa, sb in zip(oa, ob):
        tol = max(NEAR_DUPLICATE_OUTLINE_ABS_MM, NEAR_DUPLICATE_OUTLINE_REL * max(sa, sb, 1.0))
        if abs(sa - sb) > tol:
            return "distinct", 0.0

    pads_a = a.get("canonical_pads")
    pads_b = b.get("canonical_pads")
    if pads_a is None or pads_b is None:
        return "distinct", 0.0
    pad_sim = _multiset_jaccard(pads_a, pads_b)
    deg_sim = _multiset_jaccard(a.get("net_degrees") or [], b.get("net_degrees") or [])
    sim = round(min(pad_sim, deg_sim), 4)
    if pad_sim >= near_threshold and deg_sim >= near_threshold:
        return "near_geometry", sim
    return "distinct", sim


def deduplicate_candidates(candidates, references, *, near_threshold=NEAR_DUPLICATE_JACCARD):
    """Filter candidate fingerprints against `references` and against each other.

    `candidates` is a list of fingerprint dicts (with `board`).
    `references` is a list of `(suite_name, fp)` pairs.

    Returns `{"accepted": [fp, ...], "exclusions": [exclusion_record, ...]}`.
    """
    accepted = []
    exclusions = []
    pool = list(references)

    for cand in candidates:
        matched = None
        for suite_name, ref_fp in pool:
            kind, sim = compare_fingerprints(cand, ref_fp, near_threshold=near_threshold)
            if kind != "distinct":
                matched = (suite_name, ref_fp, kind, sim)
                break
        if matched is not None:
            suite_name, ref_fp, kind, sim = matched
            exclusions.append({
                "board": cand.get("board", ""),
                "category": "geometry_duplicate",
                "match_kind": kind,
                "similarity": sim,
                "matched_suite": suite_name,
                "matched_board": ref_fp.get("board", ""),
                "matched_geometry_hash": ref_fp.get("geometry_hash", ""),
                "reason": (
                    f"{kind} match (similarity={sim:.4f}) against "
                    f"{suite_name}/{ref_fp.get('board', '')}"
                ),
            })
        else:
            accepted.append(cand)
            pool.append(("heldout", cand))

    return {"accepted": accepted, "exclusions": exclusions}


def collect_reference_fingerprints(reference_dirs=None, *, include_demos=True):
    """Collect `(suite_name, fp)` pairs for reference directories and optionally KiCad's 8 demos."""
    refs = []
    for label, folder in (reference_dirs or ()):
        if not os.path.isdir(folder):
            continue
        for rel in corpus.find_boards(folder):
            path = os.path.join(folder, rel)
            name = os.path.splitext(os.path.basename(rel))[0]
            refs.append((label, fingerprint_file(path, board_name=name)))
    if include_demos:
        for path in bench.demo_boards():
            name = os.path.splitext(os.path.basename(path))[0]
            refs.append(("kicad_demos_8", fingerprint_file(path, board_name=name)))
    return refs


# ---------------------------------------------------------------------------
# Deterministic controlled-difficulty synthetic KiCad 10 generator
# ---------------------------------------------------------------------------

SYNTHETIC_RULES_BY_ACCESS = {
    "standard-tht": {
        "track_width_mm": 0.25,
        "clearance_mm": 0.20,
        "via_diameter_mm": 0.80,
        "via_drill_mm": 0.40,
        "min_track_width_mm": 0.20,
        "min_hole_to_hole_mm": 0.25,
        "min_copper_edge_mm": 0.50,
    },
    "fine-pitch-smd": {
        "track_width_mm": 0.15,
        "clearance_mm": 0.127,
        "via_diameter_mm": 0.50,
        "via_drill_mm": 0.25,
        "min_track_width_mm": 0.127,
        "min_hole_to_hole_mm": 0.25,
        "min_copper_edge_mm": 0.50,
    },
    "dense-bga-like": {
        "track_width_mm": 0.127,
        "clearance_mm": 0.127,
        "via_diameter_mm": 0.45,
        "via_drill_mm": 0.20,
        "min_track_width_mm": 0.10,
        "min_hole_to_hole_mm": 0.20,
        "min_copper_edge_mm": 0.50,
    },
}

# Balanced 3x3 orthogonal design covering every (layer_count, density), (layer_count, pad_access),
# and (density, pad_access) pair across 2L/4L/6L x low/medium/high x tht/fine-pitch/bga.
STRATIFIED_SYNTHETIC_SPECS = (
    {
        "name": "synth_2l_low_tht",
        "layers": 2,
        "density": "low",
        "pad_access": "standard-tht",
        "seed": 54101,
        "description": "2L low-density through-hole header interconnect with controlled crossings",
    },
    {
        "name": "synth_2l_med_fine",
        "layers": 2,
        "density": "medium",
        "pad_access": "fine-pitch-smd",
        "seed": 54102,
        "description": "2L medium-density 0.50 mm pitch fine-pitch SMD QFP + passive breakout",
    },
    {
        "name": "synth_2l_high_bga",
        "layers": 2,
        "density": "high",
        "pad_access": "dense-bga-like",
        "seed": 54103,
        "description": "2L high-density dual 0.80 mm 6x6 BGA-like arrays with compact perimeter breakout",
    },
    {
        "name": "synth_4l_low_fine",
        "layers": 4,
        "density": "low",
        "pad_access": "fine-pitch-smd",
        "seed": 54104,
        "description": "4L low-density 0.50 mm pitch fine-pitch SMD breakout with roomy channels",
    },
    {
        "name": "synth_4l_med_bga",
        "layers": 4,
        "density": "medium",
        "pad_access": "dense-bga-like",
        "seed": 54105,
        "description": "4L medium-density 0.80 mm 6x6 BGA-like array routing to surrounding SMD headers",
    },
    {
        "name": "synth_4l_high_tht",
        "layers": 4,
        "density": "high",
        "pad_access": "standard-tht",
        "seed": 54106,
        "description": "4L high-density 2.54 mm through-hole multi-bank bus shuffle",
    },
    {
        "name": "synth_6l_low_bga",
        "layers": 6,
        "density": "low",
        "pad_access": "dense-bga-like",
        "seed": 54107,
        "description": "6L low-density 0.80 mm 5x5 BGA-like escape into spacious outer ring",
    },
    {
        "name": "synth_6l_med_tht",
        "layers": 6,
        "density": "medium",
        "pad_access": "standard-tht",
        "seed": 54108,
        "description": "6L medium-density 4-bank through-hole backplane harness",
    },
    {
        "name": "synth_6l_high_fine",
        "layers": 6,
        "density": "high",
        "pad_access": "fine-pitch-smd",
        "seed": 54109,
        "description": "6L high-density quad 0.50 mm QFP cross-coupled bus",
    },
)


def _kicad_layers_sexpr(layer_count):
    if layer_count == 2:
        cu = [(0, "F.Cu"), (2, "B.Cu")]
    elif layer_count == 4:
        cu = [(0, "F.Cu"), (4, "In1.Cu"), (6, "In2.Cu"), (2, "B.Cu")]
    elif layer_count == 6:
        cu = [(0, "F.Cu"), (4, "In1.Cu"), (6, "In2.Cu"), (8, "In3.Cu"), (10, "In4.Cu"), (2, "B.Cu")]
    else:
        raise ValueError(f"unsupported synthetic copper layer count: {layer_count}")
    lines = ["\t(layers"]
    for idx, name in cu:
        lines.append(f'\t\t({idx} "{name}" signal)')
    lines.extend([
        '\t\t(1 "F.Mask" user)',
        '\t\t(3 "B.Mask" user)',
        '\t\t(5 "F.SilkS" user "F.Silkscreen")',
        '\t\t(7 "B.SilkS" user "B.Silkscreen")',
        '\t\t(13 "F.Paste" user)',
        '\t\t(15 "B.Paste" user)',
        '\t\t(25 "Edge.Cuts" user)',
        '\t\t(29 "B.CrtYd" user "B.Courtyard")',
        '\t\t(31 "F.CrtYd" user "F.Courtyard")',
        '\t\t(33 "B.Fab" user)',
        '\t\t(35 "F.Fab" user)',
        "\t)",
    ])
    return "\n".join(lines)


def _format_mm(v):
    s = f"{v:.4f}".rstrip("0").rstrip(".")
    return "0" if s in ("", "-0") else s


def _make_footprint_sexpr(board_name, seed, ref, fp_name, x_mm, y_mm, pads, attr="smd"):
    """Emit a deterministic KiCad 10 footprint S-expression.

    Each entry in `pads` is `(pad_num, kind, shape, lx, ly, sx, sy, drill_or_None, net_name)`.
    """
    fp_uid = _det_uuid(f"{board_name}:{seed}", f"fp:{ref}")
    ref_uid = _det_uuid(f"{board_name}:{seed}", f"ref:{ref}")
    val_uid = _det_uuid(f"{board_name}:{seed}", f"val:{ref}")
    lines = [
        f'\t(footprint "{fp_name}"',
        '\t\t(layer "F.Cu")',
        f'\t\t(uuid "{fp_uid}")',
        f'\t\t(at {_format_mm(x_mm)} {_format_mm(y_mm)})',
        f'\t\t(property "Reference" "{ref}"',
        '\t\t\t(at 0 -1.5 0)',
        '\t\t\t(layer "F.SilkS")',
        '\t\t\t(hide yes)',
        f'\t\t\t(uuid "{ref_uid}")',
        '\t\t\t(effects (font (size 0.8 0.8) (thickness 0.12)))',
        '\t\t)',
        f'\t\t(property "Value" "{fp_name}"',
        '\t\t\t(at 0 1.5 0)',
        '\t\t\t(layer "F.Fab")',
        '\t\t\t(hide yes)',
        f'\t\t\t(uuid "{val_uid}")',
        '\t\t\t(effects (font (size 0.8 0.8) (thickness 0.12)))',
        '\t\t)',
        f'\t\t(attr {attr})',
        '\t\t(duplicate_pad_numbers_are_jumpers no)',
    ]
    for idx, (pnum, kind, shape, lx, ly, sx, sy, drill, net) in enumerate(pads):
        puid = _det_uuid(f"{board_name}:{seed}", f"pad:{ref}:{pnum}:{idx}")
        lines.append(f'\t\t(pad "{pnum}" {kind} {shape}')
        lines.append(f'\t\t\t(at {_format_mm(lx)} {_format_mm(ly)})')
        lines.append(f'\t\t\t(size {_format_mm(sx)} {_format_mm(sy)})')
        if drill is not None:
            lines.append(f'\t\t\t(drill {_format_mm(drill)})')
            lines.append('\t\t\t(layers "*.Cu" "*.Mask")')
            lines.append('\t\t\t(remove_unused_layers no)')
        else:
            lines.append('\t\t\t(layers "F.Cu" "F.Mask" "F.Paste")')
        if net:
            lines.append(f'\t\t\t(net "{net}")')
        lines.append(f'\t\t\t(uuid "{puid}")')
        lines.append('\t\t)')
    lines.append('\t\t(embedded_fonts no)')
    lines.append('\t)')
    return "\n".join(lines)


def _make_kicad_pro_dict(board_name, rules):
    """Build a KiCad 10 `.kicad_pro` dict carrying explicit deterministic rules."""
    return {
        "board": {
            "design_settings": {
                "drc_exclusions": [],
                "meta": {"version": 2},
                "rule_severities": {
                    "annular_width": "error",
                    "clearance": "error",
                    "copper_edge_clearance": "error",
                    "drill_out_of_range": "error",
                    "hole_clearance": "error",
                    "hole_to_hole": "error",
                    "invalid_outline": "error",
                    "shorting_items": "error",
                    "solder_mask_bridge": "ignore",
                    "track_width": "error",
                    "tracks_crossing": "error",
                    "unconnected_items": "error",
                },
                "rules": {
                    "max_error": 0.005,
                    "min_clearance": rules["clearance_mm"],
                    "min_connection": 0.0,
                    "min_copper_edge_clearance": rules["min_copper_edge_mm"],
                    "min_hole_clearance": rules["clearance_mm"],
                    "min_hole_to_hole": rules["min_hole_to_hole_mm"],
                    "min_through_hole_diameter": 0.2,
                    "min_track_width": rules["min_track_width_mm"],
                    "min_via_annular_width": 0.1,
                    "min_via_diameter": rules["via_diameter_mm"],
                    "solder_mask_to_copper_clearance": 0.0,
                },
            },
        },
        "meta": {"filename": f"{board_name}.kicad_pro", "version": 3},
        "net_settings": {
            "classes": [
                {
                    "clearance": rules["clearance_mm"],
                    "diff_pair_gap": rules["clearance_mm"],
                    "diff_pair_via_gap": rules["clearance_mm"],
                    "diff_pair_width": rules["track_width_mm"],
                    "name": "Default",
                    "priority": 2147483647,
                    "track_width": rules["track_width_mm"],
                    "via_diameter": rules["via_diameter_mm"],
                    "via_drill": rules["via_drill_mm"],
                }
            ],
            "meta": {"version": 5},
            "netclass_patterns": [],
        },
    }


def extract_legacy_kicad_project(pcb_text, project_filename):
    """Derive a KiCad 10 `.kicad_pro` dict faithfully from a legacy KiCad 4/5 `.kicad_pcb`.

    Preserves the board's own `(setup ...)` and `(net_class ...)` rules when KiCad 10 loads
    and re-saves a legacy `.kicad_pcb` that ships without a `.kicad_pro` (without modifying
    a single byte of the upstream `.kicad_pcb`).
    """
    tree = rt.sexpr_parse(pcb_text)
    root = tree[0] if tree and isinstance(tree[0], list) else []
    if not root or root[0] != "kicad_pcb":
        raise ValueError("not a KiCad board file")
    setup = _sexpr_first(root, "setup") or []

    def _sfloat(node, key, default):
        sub = _sexpr_first(node, key)
        return _float(sub[1], default) if sub and len(sub) > 1 else default

    trace_min = _sfloat(setup, "trace_min", 0.15)
    trace_clr = _sfloat(setup, "trace_clearance", 0.15)
    via_min_dia = _sfloat(setup, "via_min_size", 0.5)
    via_min_drill = _sfloat(setup, "via_min_drill", 0.25)
    last_w = _sfloat(setup, "last_trace_width", 0.2)
    via_dia = _sfloat(setup, "via_size", 0.6)
    via_drill = _sfloat(setup, "via_drill", 0.3)

    classes = []
    patterns = []
    for nc in _sexpr_children(root, "net_class"):
        cname = str(nc[1]) if len(nc) > 1 else "Default"
        clr = _sfloat(nc, "clearance", trace_clr)
        tw = _sfloat(nc, "trace_width", last_w)
        vd = _sfloat(nc, "via_dia", via_dia)
        vdr = _sfloat(nc, "via_drill", via_drill)
        classes.append({
            "clearance": clr,
            "diff_pair_gap": clr,
            "diff_pair_via_gap": clr,
            "diff_pair_width": tw,
            "name": cname,
            "priority": 2147483647 if cname == "Default" else 0,
            "track_width": tw,
            "via_diameter": vd,
            "via_drill": vdr,
        })
        if cname != "Default":
            for an in _sexpr_children(nc, "add_net"):
                if len(an) > 1:
                    patterns.append({"netclass": cname, "pattern": str(an[1])})

    if not any(c["name"] == "Default" for c in classes):
        classes.insert(0, {
            "clearance": trace_clr,
            "diff_pair_gap": trace_clr,
            "diff_pair_via_gap": trace_clr,
            "diff_pair_width": last_w,
            "name": "Default",
            "priority": 2147483647,
            "track_width": last_w,
            "via_diameter": via_dia,
            "via_drill": via_drill,
        })

    min_clr = min([c["clearance"] for c in classes] + [trace_clr])
    min_tw = min([c["track_width"] for c in classes] + [trace_min])
    min_vd = min([c["via_diameter"] for c in classes] + [via_min_dia])
    min_vdr = min([c["via_drill"] for c in classes] + [via_min_drill])
    min_ann = max(0.05, round((min_vd - min_vdr) / 2.0 - 0.01, 4))

    return {
        "board": {
            "design_settings": {
                "drc_exclusions": [],
                "meta": {"version": 2},
                "rule_severities": {
                    "annular_width": "error",
                    "clearance": "error",
                    "copper_edge_clearance": "error",
                    "drill_out_of_range": "error",
                    "hole_clearance": "error",
                    "hole_to_hole": "warning",
                    "invalid_outline": "error",
                    "shorting_items": "error",
                    "solder_mask_bridge": "ignore",
                    "track_width": "error",
                    "tracks_crossing": "error",
                    "unconnected_items": "error",
                },
                "rules": {
                    "max_error": 0.005,
                    "min_clearance": min_clr,
                    "min_connection": 0.0,
                    "min_copper_edge_clearance": 0.25,
                    "min_hole_clearance": min_clr,
                    "min_hole_to_hole": 0.25,
                    "min_through_hole_diameter": min(0.2, min_vdr),
                    "min_track_width": min_tw,
                    "min_via_annular_width": min(0.1, min_ann),
                    "min_via_diameter": min_vd,
                    "solder_mask_to_copper_clearance": 0.0,
                },
            }
        },
        "meta": {"filename": project_filename, "version": 3},
        "net_settings": {
            "classes": classes,
            "meta": {"version": 5},
            "netclass_patterns": patterns,
        },
    }


def _build_tht_layout(density, rng):
    """Build deterministic 2.54 mm through-hole header/DIP placements."""
    pitch = 2.54
    if density == "low":
        # Two 1x8 headers + one 1x8 center header on roomy 46x34 mm board -> 24 pads, 16 conns (~1.0/cm2)
        board_w, board_h = 46.0, 34.0
        n_rows = 8
        cols_x = (8.0, 23.0, 38.0)
        y0 = 8.0
    elif density == "medium":
        # Four 1x10 headers on 54x42 mm board -> 40 pads, 30 conns (~1.32/cm2)
        board_w, board_h = 54.0, 42.0
        n_rows = 10
        cols_x = (8.0, 21.0, 34.0, 46.0)
        y0 = 9.0
    else:
        # Six 1x16 headers on 66x50 mm board -> 96 pads, 84 conns (high density >= 80 conns)
        board_w, board_h = 66.0, 50.0
        n_rows = 16
        cols_x = (7.0, 17.5, 28.0, 38.5, 49.0, 59.0)
        y0 = 6.0

    # Assign shuffled multi-pin and 2-pin nets deterministically across banks.
    n_cols = len(cols_x)
    col_perms = [list(range(n_rows)) for _ in range(n_cols)]
    for c in range(1, n_cols):
        rng.shuffle(col_perms[c])

    footprints = []
    if density == "high":
        # 12 nets of 8 pads each across 6 banks -> 96 pads, 84 connections (high density >= 80).
        net_grid = [[""] * n_rows for _ in range(n_cols)]
        all_slots = [(c, r) for c in range(n_cols) for r in range(n_rows)]
        rng.shuffle(all_slots)
        for ni in range(12):
            for c, r in all_slots[ni * 8:(ni + 1) * 8]:
                net_grid[c][r] = f"BUS_{ni + 1:02d}"
    else:
        net_grid = [[""] * n_rows for _ in range(n_cols)]
        for r in range(n_rows):
            for c in range(n_cols):
                target_row = col_perms[c][r]
                net_grid[c][target_row] = f"SIG_{r + 1:02d}"

    for c, cx in enumerate(cols_x):
        pads = []
        for r in range(n_rows):
            pads.append((str(r + 1), "thru_hole", "circle", 0.0, r * pitch, 1.5, 1.5, 0.8, net_grid[c][r]))
        footprints.append((f"J{c + 1}", f"PinHeader_1x{n_rows:02d}_P2.54mm", cx, y0, pads, "through_hole"))
    return board_w, board_h, footprints


def _qfp_pads(pins_per_side, pitch, body_half, pad_w, pad_l, net_list):
    """Build 4-sided fine-pitch QFP SMD pads with clean corner clearance."""
    pads = []
    span = (pins_per_side - 1) * pitch
    start = -span / 2.0
    pnum = 1
    # Left side (top to bottom)
    for i in range(pins_per_side):
        pads.append((str(pnum), "smd", "rect", -body_half, start + i * pitch, pad_l, pad_w, None, net_list[pnum - 1]))
        pnum += 1
    # Bottom side (left to right)
    for i in range(pins_per_side):
        pads.append((str(pnum), "smd", "rect", start + i * pitch, body_half, pad_w, pad_l, None, net_list[pnum - 1]))
        pnum += 1
    # Right side (bottom to top)
    for i in range(pins_per_side):
        pads.append((str(pnum), "smd", "rect", body_half, -start - i * pitch, pad_l, pad_w, None, net_list[pnum - 1]))
        pnum += 1
    # Top side (right to left)
    for i in range(pins_per_side):
        pads.append((str(pnum), "smd", "rect", -start - i * pitch, -body_half, pad_w, pad_l, None, net_list[pnum - 1]))
        pnum += 1
    return pads


def _build_fine_pitch_layout(density, rng):
    """Build deterministic 0.50 mm pitch QFP + 0603 SMD breakout layouts."""
    pitch = 0.50
    pad_w = 0.25
    pad_l = 0.85

    footprints = []
    if density == "low":
        # Two 16-pin 0.50 mm QFPs (4 pins/side) facing each other on 46x34 mm board -> 32 pads, 16 conns (~1.0/cm2)
        board_w, board_h = 46.0, 34.0
        n_side = 4
        body_half = 2.6
        nets_a = [f"FP_{i + 1:02d}" for i in range(16)]
        nets_b = list(nets_a)
        rng.shuffle(nets_b)
        footprints.append(("U1", "QFP_16_P0.50mm", 14.0, 17.0, _qfp_pads(n_side, pitch, body_half, pad_w, pad_l, nets_a), "smd"))
        footprints.append(("U2", "QFP_16_P0.50mm", 32.0, 17.0, _qfp_pads(n_side, pitch, body_half, pad_w, pad_l, nets_b), "smd"))
    elif density == "medium":
        # Two 32-pin 0.50 mm QFPs (8 pins/side) + 8 0603 passives on 50x36 mm board -> 80 pads, 48 conns (~2.67/cm2)
        board_w, board_h = 50.0, 36.0
        n_side = 8
        body_half = 4.2
        nets_a = [f"FP_{i + 1:02d}" for i in range(32)]
        nets_b = list(nets_a)
        rng.shuffle(nets_b)
        footprints.append(("U1", "QFP_32_P0.50mm", 15.0, 18.0, _qfp_pads(n_side, pitch, body_half, pad_w, pad_l, nets_a), "smd"))
        footprints.append(("U2", "QFP_32_P0.50mm", 35.0, 18.0, _qfp_pads(n_side, pitch, body_half, pad_w, pad_l, nets_b), "smd"))
        for k in range(8):
            rx = 11.0 + k * 4.0
            ry = 6.0 if k % 2 == 0 else 30.0
            n1 = nets_a[k]
            n2 = nets_a[k + 8]
            rpads = [
                ("1", "smd", "rect", -0.8, 0.0, 0.8, 0.9, None, n1),
                ("2", "smd", "rect", 0.8, 0.0, 0.8, 0.9, None, n2),
            ]
            footprints.append((f"R{k + 1}", "R_0603_1608Metric", rx, ry, rpads, "smd"))
    else:
        # Four 32-pin 0.50 mm QFPs (128 pads) with 32 cross-coupled 4-pin nets -> 96 conns (>= 80 high!)
        board_w, board_h = 54.0, 44.0
        n_side = 8
        body_half = 4.2
        base_nets = [f"BUS_{i + 1:02d}" for i in range(32)]
        centers = ((15.0, 13.0), (39.0, 13.0), (15.0, 31.0), (39.0, 31.0))
        for idx, (cx, cy) in enumerate(centers):
            nlist = list(base_nets)
            if idx > 0:
                rng.shuffle(nlist)
            footprints.append((
                f"U{idx + 1}",
                "QFP_32_P0.50mm",
                cx,
                cy,
                _qfp_pads(n_side, pitch, body_half, pad_w, pad_l, nlist),
                "smd",
            ))
    return board_w, board_h, footprints


def _bga_pads(rows, cols, pitch, pad_dia, net_list):
    """Build deterministic SMD circular ball-grid array pads."""
    pads = []
    x0 = -(cols - 1) * pitch / 2.0
    y0 = -(rows - 1) * pitch / 2.0
    row_letters = "ABCDEFGHJKLMNPRTUVWY"
    idx = 0
    for r in range(rows):
        for c in range(cols):
            pname = f"{row_letters[r]}{c + 1}"
            pads.append((pname, "smd", "circle", x0 + c * pitch, y0 + r * pitch, pad_dia, pad_dia, None, net_list[idx]))
            idx += 1
    return pads


def _build_bga_layout(density, rng):
    """Build deterministic 0.80 mm pitch interior BGA-like array + perimeter SMD breakout."""
    pitch = 0.80
    pad_dia = 0.40
    footprints = []

    if density == "low":
        # 5x5 BGA (25 pads) -> 20 connected pads + 20 perimeter SMD pads on 54x44 mm board (20 conns, ~0.84/cm2 -> low!)
        board_w, board_h = 54.0, 44.0
        bga_n = 5
        active_nets = [f"BGA_{i + 1:02d}" for i in range(20)]
        bga_nets = active_nets + [""] * (bga_n * bga_n - len(active_nets))
        rng.shuffle(bga_nets)
        footprints.append(("U1", "BGA_25_5x5_P0.80mm", 27.0, 22.0, _bga_pads(bga_n, bga_n, pitch, pad_dia, bga_nets), "smd"))
        perim_nets = list(active_nets)
        rng.shuffle(perim_nets)
        # Four 5-pad SMD breakout strips around the perimeter (pitch 2.0 mm).
        strips = [
            ("J1", 27.0, 7.0, True, perim_nets[0:5]),
            ("J2", 27.0, 37.0, True, perim_nets[5:10]),
            ("J3", 8.0, 22.0, False, perim_nets[10:15]),
            ("J4", 46.0, 22.0, False, perim_nets[15:20]),
        ]
        for ref, cx, cy, horiz, snets in strips:
            spads = []
            for k, net in enumerate(snets):
                off = (k - (len(snets) - 1) / 2.0) * 2.0
                lx, ly = (off, 0.0) if horiz else (0.0, off)
                spads.append((str(k + 1), "smd", "rect", lx, ly, 0.9, 0.9, None, net))
            footprints.append((ref, "SMD_Strip_1x05_P2.0mm", cx, cy, spads, "smd"))
    elif density == "medium":
        # 6x6 BGA (36 pads) -> 36 nets + 36 perimeter SMD pads on 46x38 mm board (36 conns, ~2.06/cm2 -> medium!)
        board_w, board_h = 46.0, 38.0
        bga_n = 6
        active_nets = [f"BGA_{i + 1:02d}" for i in range(36)]
        bga_nets = list(active_nets)
        rng.shuffle(bga_nets)
        footprints.append(("U1", "BGA_36_6x6_P0.80mm", 23.0, 19.0, _bga_pads(bga_n, bga_n, pitch, pad_dia, bga_nets), "smd"))
        perim_nets = list(active_nets)
        rng.shuffle(perim_nets)
        strips = [
            ("J1", 23.0, 6.0, True, perim_nets[0:9]),
            ("J2", 23.0, 32.0, True, perim_nets[9:18]),
            ("J3", 6.0, 19.0, False, perim_nets[18:27]),
            ("J4", 40.0, 19.0, False, perim_nets[27:36]),
        ]
        for ref, cx, cy, horiz, snets in strips:
            spads = []
            for k, net in enumerate(snets):
                off = (k - (len(snets) - 1) / 2.0) * 2.0
                lx, ly = (off, 0.0) if horiz else (0.0, off)
                spads.append((str(k + 1), "smd", "rect", lx, ly, 0.85, 0.85, None, net))
            footprints.append((ref, "SMD_Strip_1x09_P2.0mm", cx, cy, spads, "smd"))
    else:
        # Two 6x6 BGAs (72 pads) + 24 perimeter SMD breakout pads on 38x30 mm board -> 60 conns / 11.4 cm2 = 5.26/cm2 (high!)
        board_w, board_h = 38.0, 30.0
        bga_n = 6
        nets_36 = [f"BGA_{i + 1:02d}" for i in range(36)]
        bga1 = list(nets_36)
        bga2 = list(nets_36)
        rng.shuffle(bga1)
        rng.shuffle(bga2)
        footprints.append(("U1", "BGA_36_6x6_P0.80mm", 12.0, 15.0, _bga_pads(bga_n, bga_n, pitch, pad_dia, bga1), "smd"))
        footprints.append(("U2", "BGA_36_6x6_P0.80mm", 26.0, 15.0, _bga_pads(bga_n, bga_n, pitch, pad_dia, bga2), "smd"))
        # Top and bottom 12-pad SMD strips connecting to 24 of the BGA nets -> 36 + 24 = 60 conns (~5.26 conns/cm2!)
        extra_nets = list(nets_36[:24])
        rng.shuffle(extra_nets)
        for ref, cy, snets in (("J1", 5.0, extra_nets[:12]), ("J2", 25.0, extra_nets[12:24])):
            spads = []
            for k, net in enumerate(snets):
                off = (k - (len(snets) - 1) / 2.0) * 2.0
                spads.append((str(k + 1), "smd", "rect", off, 0.0, 0.85, 0.85, None, net))
            footprints.append((ref, "SMD_Strip_1x12_P2.0mm", 19.0, cy, spads, "smd"))

    return board_w, board_h, footprints


def generate_synthetic_board(name, *, layers=2, density="low", pad_access="standard-tht", seed=54101):
    """Deterministically generate `(pcb_text, pro_dict, metadata)` for a synthetic KiCad 10 board."""
    if layers not in (2, 4, 6):
        raise ValueError(f"unsupported layers {layers}; expected 2, 4, or 6")
    if density not in ALLOWED_DENSITY_STRATA:
        raise ValueError(f"unsupported density {density!r}")
    if pad_access not in ALLOWED_PAD_ACCESS_STRATA:
        raise ValueError(f"unsupported pad_access {pad_access!r}")

    rng = random.Random(int(seed))
    rules = dict(SYNTHETIC_RULES_BY_ACCESS[pad_access])

    if pad_access == "standard-tht":
        board_w, board_h, fps = _build_tht_layout(density, rng)
    elif pad_access == "fine-pitch-smd":
        board_w, board_h, fps = _build_fine_pitch_layout(density, rng)
    else:
        board_w, board_h, fps = _build_bga_layout(density, rng)

    # Shift board outline away from origin to positive coordinates (10, 10) for clean KiCad display.
    ox, oy = 10.0, 10.0
    x0, y0, x1, y1 = ox, oy, ox + board_w, oy + board_h

    header = [
        "(kicad_pcb",
        "\t(version 20260206)",
        '\t(generator "hyperroute_heldout_gen")',
        '\t(generator_version "1.0")',
        "\t(general",
        "\t\t(thickness 1.6)",
        "\t\t(legacy_teardrops no)",
        "\t)",
        '\t(paper "A4")',
        "\t(title_block",
        f'\t\t(title "{name} (synthetic held-out)")',
        '\t\t(date "2026-12-13")',
        f'\t\t(comment 1 "SYNTHETIC controlled-difficulty board: {layers}L, {density} density, {pad_access}, seed={seed}")',
        '\t\t(comment 2 "Generated by tools/heldout_corpus.py under AGPL-3.0-or-later")',
        "\t)",
        _kicad_layers_sexpr(layers),
        "\t(setup",
        "\t\t(pad_to_mask_clearance 0)",
        "\t\t(allow_soldermask_bridges_in_footprints no)",
        "\t)",
    ]

    fp_blocks = [
        _make_footprint_sexpr(name, seed, ref, fp_name, ox + cx, oy + cy, pads, attr=attr)
        for ref, fp_name, cx, cy, pads, attr in fps
    ]

    edges = [
        ((x0, y0), (x1, y0)),
        ((x1, y0), (x1, y1)),
        ((x1, y1), (x0, y1)),
        ((x0, y1), (x0, y0)),
    ]
    edge_blocks = []
    for idx, ((ax, ay), (bx, by)) in enumerate(edges):
        euid = _det_uuid(f"{name}:{seed}", f"edge:{idx}")
        edge_blocks.append(
            "\t(gr_line\n"
            f"\t\t(start {_format_mm(ax)} {_format_mm(ay)})\n"
            f"\t\t(end {_format_mm(bx)} {_format_mm(by)})\n"
            "\t\t(stroke (width 0.1) (type solid))\n"
            '\t\t(layer "Edge.Cuts")\n'
            f'\t\t(uuid "{euid}")\n'
            "\t)"
        )

    pcb_text = "\n".join(header + fp_blocks + edge_blocks + ["\t(embedded_fonts no)", ")"]) + "\n"
    pro_dict = _make_kicad_pro_dict(name, rules)
    fp = extract_board_geometry(pcb_text, board_name=name)
    strata = classify_strata(fp, origin="synthetic")
    meta = {
        "name": name,
        "layers": layers,
        "density": density,
        "pad_access": pad_access,
        "seed": int(seed),
        "rules": rules,
        "strata": strata,
        "fingerprint": compact_fingerprint(fp),
    }
    return pcb_text, pro_dict, meta


def generate_stratified_suite(outdir, specs=None):
    """Write the deterministic synthetic stratified suite into `outdir`.

    Returns list of metadata dicts (one per board written).
    """
    os.makedirs(outdir, exist_ok=True)
    chosen = list(STRATIFIED_SYNTHETIC_SPECS if specs is None else specs)
    written = []
    for spec in chosen:
        pcb_text, pro_dict, meta = generate_synthetic_board(
            spec["name"],
            layers=spec["layers"],
            density=spec["density"],
            pad_access=spec["pad_access"],
            seed=spec["seed"],
        )
        pcb_path = os.path.join(outdir, f"{spec['name']}.kicad_pcb")
        pro_path = os.path.join(outdir, f"{spec['name']}.kicad_pro")
        with open(pcb_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(pcb_text)
        with open(pro_path, "w", encoding="utf-8", newline="\n") as f:
            json.dump(pro_dict, f, indent=2, sort_keys=True)
            f.write("\n")
        meta = dict(meta)
        meta["description"] = spec.get("description", "")
        meta["pcb_file"] = os.path.basename(pcb_path)
        meta["pro_file"] = os.path.basename(pro_path)
        meta["sha256"] = file_sha256(pcb_path)
        meta["project_sha256"] = file_sha256(pro_path)
        written.append(meta)
    return written


# ---------------------------------------------------------------------------
# Manifest loading, saving, and integrity validation
# ---------------------------------------------------------------------------

def load_manifest(corpus_dir):
    path = os.path.join(corpus_dir, MANIFEST_FILENAME)
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def write_manifest(corpus_dir, manifest):
    path = os.path.join(corpus_dir, MANIFEST_FILENAME)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")
    return path


def _identities(boards):
    for entry in boards:
        for key in (entry["board"], entry["sha256"], entry["source"].get("upstream_repo")):
            if key:
                yield key.lower().encode(), entry["board"]


def _record_parts(path):
    """Read archive members in memory. Do not extract files from a benchmark."""
    if path.suffix.lower() == ".zip":
        with zipfile.ZipFile(path) as archive:
            for member in archive.infolist():
                yield member.filename.encode()
                yield archive.read(member)
    elif path.suffix.lower() == ".gz":
        with gzip.open(path) as stream:
            yield stream.read()
    else:
        yield path.read_bytes()


def check_seals(bench_dir):
    """Stop at the first identity collision. Never evaluate a board."""
    root = Path(bench_dir)
    first, second = [load_manifest(root / "corpus" / name) for name in SEALED_SETS]
    if second.keys() != first.keys() or second["schema"] != SCHEMA_VERSION:
        return ["unexpected second manifest schema"]
    boards = second["boards"]
    if len(boards) < 20:
        return ["the second sealed set needs at least 20 boards"]
    policy = second["sources"][0]
    if (policy.get("may_open") != "Lee Farrand"
            or policy.get("decision") != "Item 225 and subsequent default decisions"):
        return ["invalid access rule for the second sealed set"]
    template = first["boards"][0]
    sources = {s["name"]: s for s in second["sources"][1:]}
    identities = {}
    for entry in boards:
        if (entry.keys() != template.keys()
                or any(entry[k].keys() != template[k].keys() for k in ("metrics", "strata", "rules"))):
            return ["unexpected second board fields: only input metadata is allowed"]
        source = entry["source"]
        name = entry["board"]
        repo = source.get("upstream_repo", "")
        upstream = sources.get(repo, {})
        if (entry["origin"] != "real" or not re.fullmatch("[0-9a-f]{40}", source.get("commit", ""))
                or not re.fullmatch(r"[\w.-]+/[\w.-]+", repo)
                or source.get("url") != "https://github.com/" + repo
                or upstream.get("url") != source["url"] or upstream.get("commit") != source["commit"]
                or upstream.get("repo_licence") != entry["licence"]
                or upstream.get("usage") != source.get("upstream_path")
                or Path(source.get("upstream_path", "")).name != name + ".kicad_pcb"
                or entry["file"] != f"real/{name}.kicad_pcb"
                or entry.get("project_file") != f"real/{name}.kicad_pro"):
            return [f"{name}: invalid public board provenance"]
        for key, board in _identities([entry]):
            if key in identities:
                return [f"{name}: duplicate sealed identity with {identities[key]}"]
            identities[key] = board

    for suite in second["reference_suites_checked"]:
        for ref in suite["boards"]:
            if any(ref[k].lower().encode() in identities for k in ("board", "sha256")):
                return [f"sealed board in reference suite {suite['suite']}"]

    # Check each other corpus, including original hashes before a KiCad conversion.
    # Git LFS pointers contain the SHA-256 of the materialised board.
    for path in (root / "corpus").rglob("*"):
        suite = path.relative_to(root / "corpus").parts[0]
        if suite == SEALED_SETS[1] or not path.is_file():
            continue
        if path.suffix == ".kicad_pcb" and suite != SEALED_SETS[0]:
            with path.open("rb") as stream:
                header = stream.read(150)
            digest = header if header.startswith(b"version https://git-lfs.") else file_sha256(path).encode()
            if path.stem.lower().encode() in identities or any(k in digest for k in identities):
                return [f"sealed board in corpus: {path}"]
        elif path.suffix == ".json":
            data = path.read_bytes().lower()
            for key, board in identities.items():
                if key in data:
                    return [f"{board}: sealed board in {path}"]

    all_ids = dict(_identities(first["boards"]))
    all_ids.update(identities)
    for folder in ("history", "sweeps"):
        for path in (root / folder).rglob("*"):
            if not path.is_file():
                continue
            rel = path.relative_to(root).as_posix()
            legacy = _FIRST_SET_RECORDS.get(rel)
            keys = identities if legacy and file_sha256(path) == legacy else all_ids
            filename = rel.lower().encode()
            for part in _record_parts(path):
                # A renamed board can be an attachment with no hash in the text.
                digest = bytes_sha256(part).encode()
                if digest in keys:
                    return [f"{keys[digest]}: sealed board in benchmark record {rel}"]
                data = part.lower()
                for key, board in keys.items():
                    if key in data or key in filename:
                        return [f"{board}: sealed board in benchmark record {rel}"]
    return []


def validate_manifest(corpus_dir, *, reference_fps=None, near_threshold=NEAR_DUPLICATE_JACCARD):
    """Validate `manifest.json` against files on disk, licences, strata, and geometry deduplication.

    Returns a list of problem strings (empty list means completely valid).
    """
    problems = []
    manifest_path = os.path.join(corpus_dir, MANIFEST_FILENAME)
    if not os.path.isfile(manifest_path):
        return [f"missing {MANIFEST_FILENAME} in {corpus_dir}"]

    try:
        manifest = load_manifest(corpus_dir)
    except (OSError, ValueError) as e:
        return [f"could not read {MANIFEST_FILENAME}: {e}"]

    if manifest.get("schema") != SCHEMA_VERSION:
        problems.append(f"manifest schema {manifest.get('schema')!r} != {SCHEMA_VERSION}")
    if not isinstance(manifest.get("boards"), list) or not manifest["boards"]:
        problems.append("manifest must list at least one board")
    if not isinstance(manifest.get("sources"), list) or not manifest["sources"]:
        problems.append("manifest must document sources")
    if not isinstance(manifest.get("exclusions"), list) or not manifest["exclusions"]:
        problems.append("manifest must document exclusions")

    on_disk_pcbs = set(corpus.find_boards(corpus_dir))
    listed_pcbs = []
    seen_names = set()
    board_fps = []

    for entry in manifest.get("boards", []):
        name = str(entry.get("board") or "")
        rel = str(entry.get("file") or "")
        if not name or not rel:
            problems.append("board entry missing board name or file")
            continue
        if name in seen_names:
            problems.append(f"{name}: board name listed twice")
        seen_names.add(name)
        listed_pcbs.append(rel)

        if not corpus.inside_folder(rel):
            problems.append(f"{name}: board file {rel!r} escapes corpus folder")
            continue
        pcb_path = os.path.join(corpus_dir, *rel.split("/"))
        if not os.path.isfile(pcb_path):
            problems.append(f"{name}: missing file {rel}")
            continue

        actual_sha = file_sha256(pcb_path)
        if actual_sha != entry.get("sha256"):
            problems.append(f"{name}: sha256 mismatch (recorded {entry.get('sha256')}, disk {actual_sha})")

        pro_rel = entry.get("project_file")
        if pro_rel:
            if not corpus.inside_folder(pro_rel):
                problems.append(f"{name}: project_file {pro_rel!r} escapes corpus folder")
            else:
                pro_path = os.path.join(corpus_dir, *pro_rel.split("/"))
                if not os.path.isfile(pro_path):
                    problems.append(f"{name}: missing project_file {pro_rel}")
                elif entry.get("project_sha256") != file_sha256(pro_path):
                    problems.append(f"{name}: project_sha256 mismatch for {pro_rel}")

        origin = entry.get("origin")
        if origin not in ALLOWED_ORIGINS:
            problems.append(f"{name}: invalid origin {origin!r}")

        lic = str(entry.get("licence") or "")
        allowed_lic = REAL_PERMISSIVE_SPDX if origin == "real" else SYNTHETIC_ALLOWED_SPDX
        if lic not in allowed_lic:
            problems.append(f"{name}: licence {lic!r} is not allowed for origin {origin!r}")
        if not str(entry.get("licence_basis") or "").strip():
            problems.append(f"{name}: missing licence_basis")
        if origin == "real":
            lic_files = entry.get("licence_files") or []
            if not lic_files:
                problems.append(f"{name}: real board missing licence_files notice")
            for lf in lic_files:
                lf_str = str(lf)
                if not corpus.inside_folder(lf_str):
                    problems.append(f"{name}: licence notice file {lf_str!r} escapes corpus folder")
                    continue
                lpath = os.path.join(corpus_dir, *lf_str.split("/"))
                if not os.path.isfile(lpath) or os.path.getsize(lpath) < 50:
                    problems.append(f"{name}: licence notice file missing or too small: {lf_str}")
            src = entry.get("source") or {}
            for req_key in ("upstream_repo", "commit", "url"):
                if not str(src.get(req_key) or "").strip():
                    problems.append(f"{name}: real board source missing {req_key}")
        else:
            src = entry.get("source") or {}
            if "seed" not in src:
                problems.append(f"{name}: synthetic board source missing deterministic seed")

        if entry.get("placement_frozen") is not True:
            problems.append(f"{name}: placement_frozen must be true")
        if not isinstance(entry.get("rules"), dict) or not entry["rules"]:
            problems.append(f"{name}: missing rules specification")

        fp = fingerprint_file(pcb_path, board_name=name)
        board_fps.append(fp)
        if fp["geometry_hash"] != entry.get("geometry_hash"):
            problems.append(
                f"{name}: geometry_hash mismatch (recorded {entry.get('geometry_hash')}, "
                f"computed {fp['geometry_hash']})"
            )

        strata = entry.get("strata") or {}
        expected_strata = classify_strata(fp, origin=origin if origin in ALLOWED_ORIGINS else "real")
        for axis, allowed in (
            ("layer_count", ALLOWED_LAYER_STRATA),
            ("density", ALLOWED_DENSITY_STRATA),
            ("pad_access", ALLOWED_PAD_ACCESS_STRATA),
            ("origin", ALLOWED_ORIGINS),
        ):
            if strata.get(axis) not in allowed:
                problems.append(f"{name}: invalid stratum {axis}={strata.get(axis)!r}")
            elif strata.get(axis) != expected_strata[axis]:
                problems.append(
                    f"{name}: stratum {axis}={strata.get(axis)!r} disagrees with computed "
                    f"{expected_strata[axis]!r}"
                )

    unlisted = sorted(on_disk_pcbs - set(listed_pcbs))
    for rel in unlisted:
        problems.append(f"{rel}: present on disk but not in {MANIFEST_FILENAME}")

    # Pairwise internal deduplication check.
    for i in range(len(board_fps)):
        for j in range(i + 1, len(board_fps)):
            kind, sim = compare_fingerprints(board_fps[i], board_fps[j], near_threshold=near_threshold)
            if kind != "distinct":
                problems.append(
                    f"internal duplicate: {board_fps[i]['board']} and {board_fps[j]['board']} "
                    f"({kind}, similarity={sim:.4f})"
                )

    # External reference deduplication check (8 demos, 21 KRT boards, etc.).
    if reference_fps:
        dedupe = deduplicate_candidates(board_fps, reference_fps, near_threshold=near_threshold)
        for ex in dedupe["exclusions"]:
            if ex["matched_suite"] != "heldout":
                problems.append(
                    f"reference duplicate: {ex['board']} matches "
                    f"{ex['matched_suite']}/{ex['matched_board']} ({ex['match_kind']}, sim={ex['similarity']:.4f})"
                )

    # Also check recorded reference hashes in manifest if live demos aren't present on disk.
    ref_hashes = {}
    for suite_rec in manifest.get("reference_suites_checked") or []:
        sname = suite_rec.get("suite", "reference")
        for item in suite_rec.get("boards") or []:
            if item.get("geometry_hash"):
                ref_hashes[item["geometry_hash"]] = f"{sname}/{item.get('board', '')}"
    for fp in board_fps:
        if fp["geometry_hash"] in ref_hashes:
            problems.append(
                f"recorded reference duplicate: {fp['board']} shares geometry_hash with "
                f"{ref_hashes[fp['geometry_hash']]}"
            )

    for ex in manifest.get("exclusions", []):
        if not str(ex.get("reason") or "").strip():
            problems.append("exclusion entry missing reason")

    return problems


# ---------------------------------------------------------------------------
# Frozen-placement evaluation runner (using tools/connectivity_score.py)
# ---------------------------------------------------------------------------

def _sanitize_for_repo(obj):
    """Strip any local filesystem path keys before saving committed evaluation JSON."""
    if isinstance(obj, dict):
        return {
            k: _sanitize_for_repo(v)
            for k, v in obj.items()
            if k not in ("report", "board_path", "stripped_path", "routed_path")
        }
    if isinstance(obj, list):
        return [_sanitize_for_repo(x) for x in obj]
    return obj


def _aggregate_group(rows):
    """Aggregate clean whole-board, whole-net, independent-connection, copper, and work metrics."""
    n = len(rows)
    exec_counts = Counter(r["execution_status"] for r in rows)
    missing_outputs = sum(1 for r in rows if r["execution_status"] != "ok")
    clean_boards = sum(1 for r in rows if r["whole_board_clean_pass"])
    routable_nets = sum(r["whole_nets"]["routable"] for r in rows)
    clean_nets = sum(r["whole_nets"]["clean_complete"] for r in rows)
    total_conns = sum(r["independent_connections"]["total"] for r in rows)
    clean_conns = sum(r["independent_connections"]["clean_connected"] for r in rows)
    opens = sum(r["native_metrics"]["opens"] for r in rows)
    shorts = sum(r["native_metrics"]["shorts"] for r in rows)
    new_drc = sum(r["native_metrics"]["new_drc_violations"] for r in rows)
    vias = sum(r["native_metrics"]["vias"] for r in rows)
    wire_mm = round(sum(r["native_metrics"]["wire_length_mm"] for r in rows), 1)
    expansions = sum(int((r.get("work") or {}).get("expansions") or 0) for r in rows)
    return {
        "boards_total": n,
        "whole_board_clean_pass": clean_boards,
        "whole_board_clean_percent": round(100.0 * clean_boards / n, 2) if n else 0.0,
        "missing_outputs": missing_outputs,
        "execution_counts": dict(sorted(exec_counts.items())),
        "whole_nets": {
            "clean_complete": clean_nets,
            "routable": routable_nets,
            "clean_percent": round(100.0 * clean_nets / routable_nets, 2) if routable_nets else 0.0,
        },
        "independent_connections": {
            "clean_connected": clean_conns,
            "total": total_conns,
            "open": opens,
            "clean_percent": round(100.0 * clean_conns / total_conns, 2) if total_conns else 0.0,
        },
        "native_metrics": {
            "opens": opens,
            "shorts": shorts,
            "new_drc_violations": new_drc,
            "vias": vias,
            "wire_length_mm": wire_mm,
        },
        "work": {
            "expansions": expansions,
        },
    }


def summarize_evaluation(board_rows, *, corpus_name="heldout-native-kicad", router_commit="",
                         kicad_version="", timing_note=""):
    """Build overall and per-stratum evaluation summary from scored held-out board rows."""
    by_axis = {}
    for axis in ("origin", "layer_count", "density", "pad_access"):
        grouped = defaultdict(list)
        for row in board_rows:
            val = (row.get("strata") or {}).get(axis, "unknown")
            grouped[val].append(row)
        by_axis[axis] = {k: _aggregate_group(grouped[k]) for k in sorted(grouped)}

    discrepancies = []
    for row in board_rows:
        rec = row.get("reconciliation") or {}
        if rec.get("baseline_matches_kicad") is False:
            discrepancies.append(f"{row['board']}: baseline independent connections != KiCad unconnected")
        if rec.get("routed_matches_kicad") is False:
            discrepancies.append(f"{row['board']}: routed opens != KiCad unconnected")
        if rec.get("pad_identities_preserved") is False:
            discrepancies.append(f"{row['board']}: pad identity drift")

    overall = _aggregate_group(board_rows)
    return {
        "schema": SCHEMA_VERSION,
        "corpus": corpus_name,
        "router_commit": router_commit,
        "kicad_version": kicad_version,
        "timing_note": timing_note or (
            "Wall times are not speed evidence; focus is deterministic routing quality, "
            "connectivity, copper, missing outputs, and expansion work."
        ),
        "overall": overall,
        "strata_summary": by_axis,
        "reconciliation_discrepancies": discrepancies,
        "boards": board_rows,
    }


def evaluate_board_entry(entry, corpus_dir, outdir, router, router_args=(),
                         *, route_timeout=600, simulate_missing=False, include_pads=False):
    """Route and score a single held-out corpus entry on frozen placements."""
    board_name = entry["board"]
    board_path = os.path.join(corpus_dir, *entry["file"].split("/"))
    file_stem = os.path.splitext(os.path.basename(board_path))[0]
    board_out = os.path.join(outdir, board_name)
    os.makedirs(board_out, exist_ok=True)

    if simulate_missing:
        stripped, _ = rt.prepare(board_path, board_out)
        base_drc_meta = rt.drc(stripped, os.path.join(board_out, f"{file_stem}.unrouted.drc.json"))
        sc_entry = cs.score_kicad_pair(
            stripped,
            None,
            board_name=board_name,
            baseline_drc_path=base_drc_meta["report"],
            execution_status="missing_session",
            execution_error="simulated missing session output",
            run_drc_if_missing=False,
            include_pads=include_pads,
        )
        work = {"expansions": 0, "passes": 0, "stopped_early": False}
    else:
        run_res = rt.run(board_path, board_out, router, list(router_args), keep_pours=False, route_timeout=route_timeout)
        status, err = cs.execution_status_from_bench_row(run_res)
        stripped = os.path.join(board_out, f"{file_stem}.kicad_pcb")
        routed = os.path.join(board_out, f"{file_stem}.routed.kicad_pcb")
        base_drc_path = os.path.join(board_out, f"{file_stem}.unrouted.drc.json")
        routed_drc_path = os.path.join(board_out, f"{file_stem}.routed.drc.json")
        sc_entry = cs.score_kicad_pair(
            stripped,
            routed if os.path.exists(routed) else None,
            board_name=board_name,
            baseline_drc_path=base_drc_path if os.path.exists(base_drc_path) else None,
            routed_drc_path=routed_drc_path if os.path.exists(routed_drc_path) else None,
            execution_status=status,
            execution_error=err,
            run_drc_if_missing=False,
            include_pads=include_pads,
        )
        rrep = run_res.get("router") or {}
        work = {
            "expansions": int(rrep.get("expansions") or 0),
            "passes": int(rrep.get("passes") or 0),
            "stopped_early": bool(rrep.get("stopped_early", False)),
        }

    whole_clean = (
        sc_entry["execution_status"] == "ok"
        and sc_entry["whole_nets"]["clean_complete"] == sc_entry["whole_nets"]["routable"]
        and sc_entry["independent_connections"]["clean_connected"] == sc_entry["independent_connections"]["total"]
        and sc_entry["native_metrics"]["opens"] == 0
        and sc_entry["native_metrics"]["shorts"] == 0
        and sc_entry["native_metrics"]["new_drc_violations"] == 0
    )
    row = {
        "board": board_name,
        "origin": entry["origin"],
        "licence": entry["licence"],
        "sha256": entry["sha256"],
        "geometry_hash": entry["geometry_hash"],
        "strata": dict(entry["strata"]),
        "execution_status": sc_entry["execution_status"],
        "execution_error": sc_entry["execution_error"],
        "whole_board_clean_pass": whole_clean,
        "denominators": sc_entry["denominators"],
        "whole_nets": sc_entry["whole_nets"],
        "independent_connections": sc_entry["independent_connections"],
        "native_metrics": sc_entry["native_metrics"],
        "work": work,
        "reconciliation": sc_entry["reconciliation"],
    }
    return _sanitize_for_repo(row)


def evaluate_corpus(corpus_dir, router, outdir, *, router_args=(), route_timeout=600,
                    simulate_missing=(), router_commit="", kicad_version="", include_pads=False):
    """Validate and evaluate all boards of a held-out corpus on frozen placements."""
    manifest = load_manifest(corpus_dir)
    missing_set = set(simulate_missing or ())
    os.makedirs(outdir, exist_ok=True)
    rows = []
    for entry in manifest["boards"]:
        row = evaluate_board_entry(
            entry,
            corpus_dir,
            outdir,
            router,
            router_args=router_args,
            route_timeout=route_timeout,
            simulate_missing=entry["board"] in missing_set,
            include_pads=include_pads,
        )
        rows.append(row)
    return summarize_evaluation(
        rows,
        corpus_name=manifest.get("corpus_name", "heldout-native-kicad"),
        router_commit=router_commit,
        kicad_version=kicad_version,
    )


def format_evaluation_markdown(summary):
    """Render per-board and per-stratum held-out evaluation tables in Markdown."""
    lines = [
        "| board | origin | strata | status | clean pass | clean nets | nets % | clean conns | conns % | opens | new DRC | vias | wire (mm) | expansions |",
        "|---|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    for r in summary["boards"]:
        st = r["strata"]
        st_label = f"{st['layer_count']}/{st['density']}/{st['pad_access']}"
        wn = r["whole_nets"]
        ic = r["independent_connections"]
        nm = r["native_metrics"]
        exp = int((r.get("work") or {}).get("expansions") or 0)
        lines.append(
            f"| `{r['board']}` | {r['origin']} | {st_label} | {r['execution_status']} | "
            f"{'yes' if r['whole_board_clean_pass'] else 'no'} | "
            f"{wn['clean_complete']}/{wn['routable']} | {wn['clean_percent']:.1f} | "
            f"{ic['clean_connected']}/{ic['total']} | {ic['clean_percent']:.1f} | "
            f"{nm['opens']} | {nm['new_drc_violations']} | "
            f"{nm['vias']} | {nm['wire_length_mm']:.1f} | {exp:,} |"
        )
    ov = summary["overall"]
    lines.append(
        f"| **Total ({ov['boards_total']} boards)** | all | all | "
        f"{ov['boards_total'] - ov['missing_outputs']}/{ov['boards_total']} ok | "
        f"**{ov['whole_board_clean_pass']}/{ov['boards_total']} ({ov['whole_board_clean_percent']:.1f}%)** | "
        f"**{ov['whole_nets']['clean_complete']}/{ov['whole_nets']['routable']}** | "
        f"**{ov['whole_nets']['clean_percent']:.1f}** | "
        f"**{ov['independent_connections']['clean_connected']}/{ov['independent_connections']['total']}** | "
        f"**{ov['independent_connections']['clean_percent']:.1f}** | "
        f"**{ov['native_metrics']['opens']}** | **{ov['native_metrics']['new_drc_violations']}** | "
        f"**{ov['native_metrics']['vias']}** | **{ov['native_metrics']['wire_length_mm']:.1f}** | "
        f"**{ov['work']['expansions']:,}** |"
    )

    lines.extend(["", "### Breakdown by stratum", ""])
    lines.append(
        "| axis | stratum | boards | clean pass | missing | clean nets | clean conns | new DRC | vias | wire (mm) | expansions |"
    )
    lines.append("|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    for axis in ("origin", "layer_count", "density", "pad_access"):
        groups = (summary.get("strata_summary") or {}).get(axis) or {}
        for sval, g in groups.items():
            lines.append(
                f"| {axis} | `{sval}` | {g['boards_total']} | "
                f"{g['whole_board_clean_pass']}/{g['boards_total']} | {g['missing_outputs']} | "
                f"{g['whole_nets']['clean_complete']}/{g['whole_nets']['routable']} ({g['whole_nets']['clean_percent']:.1f}%) | "
                f"{g['independent_connections']['clean_connected']}/{g['independent_connections']['total']} "
                f"({g['independent_connections']['clean_percent']:.1f}%) | "
                f"{g['native_metrics']['new_drc_violations']} | {g['native_metrics']['vias']} | "
                f"{g['native_metrics']['wire_length_mm']:.1f} | {g['work']['expansions']:,} |"
            )
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="cmd")
    sub.add_parser("check", help="Check both sealed corpora and all benchmark records")

    p_fp = sub.add_parser("fingerprint", help="Fingerprint .kicad_pcb files and classify their strata")
    p_fp.add_argument("boards", nargs="+")
    p_fp.add_argument("--origin", default="real", choices=ALLOWED_ORIGINS)

    p_dedupe = sub.add_parser("dedupe", help="Deduplicate candidate boards against reference folders")
    p_dedupe.add_argument("--candidates", required=True, help="Directory of candidate .kicad_pcb files")
    p_dedupe.add_argument("--references", nargs="*", default=[], help="Reference directories LABEL=PATH or PATH")
    p_dedupe.add_argument("--no-demos", action="store_true", help="Do not scan KiCad's installed 8 demos")
    p_dedupe.add_argument("--json", help="Write dedupe report JSON to this path")

    p_gen = sub.add_parser("generate-synthetic", help="Generate deterministic stratified synthetic KiCad 10 boards")
    p_gen.add_argument("outdir", help="Destination folder for generated .kicad_pcb + .kicad_pro files")
    p_gen.add_argument("--boards", nargs="*", help="Optional subset of synthetic board names to generate")

    p_val = sub.add_parser("validate", help="Validate manifest.json integrity, licences, strata, and dedupe")
    p_val.add_argument("corpus_dir", help="Corpus directory containing manifest.json")
    p_val.add_argument("--references", nargs="*", default=[], help="Reference directories LABEL=PATH or PATH")
    p_val.add_argument("--check-demos", action="store_true", help="Also deduplicate live against installed KiCad demos")

    p_eval = sub.add_parser("evaluate", help="Route and score held-out corpus on frozen placements")
    p_eval.add_argument("--corpus", required=True, help="Held-out corpus directory containing manifest.json")
    p_eval.add_argument("--router", required=True, help="Path to hyperroute executable")
    p_eval.add_argument("--out", required=True, help="Temporary working directory for routed artifacts")
    p_eval.add_argument("--threads", type=int, default=4, help="Router thread count (default: 4)")
    p_eval.add_argument("--route-timeout", type=int, default=600, help="Per-board timeout in seconds")
    p_eval.add_argument("--router-commit", default="", help="Git commit string recorded in output summary")
    p_eval.add_argument("--kicad-version", default="", help="KiCad version string recorded in output summary")
    p_eval.add_argument("--simulate-missing", nargs="*", default=[], help="Board names to score as missing_session")
    p_eval.add_argument("--json", help="Write evaluation summary JSON to this path")
    p_eval.add_argument("--markdown", help="Write evaluation Markdown tables to this path")

    args = parser.parse_args(argv)

    def _parse_refs(raw_list):
        parsed = []
        for item in raw_list:
            if "=" in item:
                lbl, path = item.split("=", 1)
            else:
                lbl, path = os.path.basename(os.path.normpath(item)), item
            parsed.append((lbl, path))
        return parsed

    if args.cmd == "fingerprint":
        out = []
        for path in args.boards:
            fp = fingerprint_file(path)
            out.append({"fingerprint": compact_fingerprint(fp), "strata": classify_strata(fp, origin=args.origin)})
        print(json.dumps(out, indent=2))
        return 0

    if args.cmd == "dedupe":
        cands = [
            fingerprint_file(os.path.join(args.candidates, rel), board_name=os.path.splitext(os.path.basename(rel))[0])
            for rel in corpus.find_boards(args.candidates)
        ]
        refs = collect_reference_fingerprints(_parse_refs(args.references), include_demos=not args.no_demos)
        res = deduplicate_candidates(cands, refs)
        payload = {
            "accepted": [compact_fingerprint(fp) for fp in res["accepted"]],
            "exclusions": res["exclusions"],
        }
        text = json.dumps(payload, indent=2)
        if args.json:
            parent = os.path.dirname(os.path.abspath(args.json))
            if parent:
                os.makedirs(parent, exist_ok=True)
            with open(args.json, "w", encoding="utf-8", newline="\n") as f:
                f.write(text + "\n")
        else:
            print(text)
        return 0

    if args.cmd == "generate-synthetic":
        specs = STRATIFIED_SYNTHETIC_SPECS
        if args.boards:
            wanted = set(args.boards)
            specs = [s for s in STRATIFIED_SYNTHETIC_SPECS if s["name"] in wanted]
            missing = sorted(wanted - {s["name"] for s in specs})
            if missing:
                print(f"unknown synthetic board(s): {', '.join(missing)}", file=sys.stderr)
                return 2
        written = generate_stratified_suite(args.outdir, specs=specs)
        print(json.dumps(written, indent=2))
        return 0

    if args.cmd in (None, "check", "validate"):
        sealed = [(BENCH_DIR / "corpus" / name).resolve() for name in SEALED_SETS]
        folders = [Path(args.corpus_dir).resolve()] if args.cmd == "validate" else sealed
        try:
            probs = check_seals(BENCH_DIR) if folders[0] in sealed else []
        except (OSError, ValueError, KeyError, IndexError, TypeError, zipfile.BadZipFile) as error:
            probs = [f"cannot check sealed sets: {error}"]
        if not probs:
            refs = (collect_reference_fingerprints(_parse_refs(args.references), include_demos=args.check_demos)
                    if args.cmd == "validate" else [])
            for folder in folders:
                probs.extend(validate_manifest(folder, reference_fps=refs))
        if probs:
            for p in probs:
                print(f"FAIL: {p}", file=sys.stderr)
            return 1
        print(f"OK: {', '.join(map(str, folders))} passed manifest, licence, strata, and deduplication checks")
        return 0

    if args.cmd == "evaluate":
        router_args = ["--threads", str(args.threads)] if args.threads else []
        summary = evaluate_corpus(
            args.corpus,
            args.router,
            args.out,
            router_args=router_args,
            route_timeout=args.route_timeout,
            simulate_missing=args.simulate_missing,
            router_commit=args.router_commit,
            kicad_version=args.kicad_version,
        )
        md = format_evaluation_markdown(summary)
        if args.json:
            parent = os.path.dirname(os.path.abspath(args.json))
            if parent:
                os.makedirs(parent, exist_ok=True)
            with open(args.json, "w", encoding="utf-8", newline="\n") as f:
                json.dump(summary, f, indent=2)
                f.write("\n")
        if args.markdown:
            parent = os.path.dirname(os.path.abspath(args.markdown))
            if parent:
                os.makedirs(parent, exist_ok=True)
            with open(args.markdown, "w", encoding="utf-8", newline="\n") as f:
                f.write(md + "\n")
        if not args.json and not args.markdown:
            print(md)
        return 0 if not summary["reconciliation_discrepancies"] else 1

    return 2  # pragma: no cover


if __name__ == "__main__":
    sys.exit(main())
