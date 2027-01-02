#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Independent GDSII (.gds) and OASIS (.oas) layout stream verifier for HyperRoute Item 1077.

Cross-checks binary layout streams exported by HyperRoute against independent industry-standard
readers (`gdstk` and `klayout.db`), verifying exact SHA-256 stream hashes (`stream_sha256`),
database units (DBU/um), integer manufacturing grid alignment, top cell, cell hierarchy,
polygons/boxes, paths, text labels, SREF transforms, AREF / OASIS array repetitions, and
cross-format GDSII <-> OASIS geometric equivalence.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import sys
from typing import Any, Dict, List, Optional, Tuple


def sha256_file(path: str) -> Tuple[str, int]:
    h = hashlib.sha256()
    total = 0
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
            total += len(chunk)
    return h.hexdigest(), total


def detect_format(path: str) -> str:
    with open(path, "rb") as f:
        head = f.read(16)
    if head.startswith(b"%SEMI-OASIS\r\n"):
        return "oasis"
    if len(head) >= 4 and head[:4] == b"\x00\x06\x00\x02":
        return "gdsii"
    ext = os.path.splitext(path)[1].lower()
    if ext in (".oas", ".oasis"):
        return "oasis"
    if ext in (".gds", ".gdsii", ".gds2"):
        return "gdsii"
    raise ValueError(f"Unrecognized stream magic/extension for {path}")


def canonicalize_ring(pts: List[Tuple[int, int]]) -> Tuple[Tuple[int, int], ...]:
    ring = list(pts)
    if len(ring) >= 2 and ring[0] == ring[-1]:
        ring.pop()
    if len(ring) < 3:
        return tuple(ring)
    area2 = 0
    for i in range(len(ring)):
        x1, y1 = ring[i]
        x2, y2 = ring[(i + 1) % len(ring)]
        area2 += x1 * y2 - x2 * y1
    if area2 < 0:
        ring.reverse()
    min_idx = min(range(len(ring)), key=lambda i: ring[i])
    ring = ring[min_idx:] + ring[:min_idx]
    return tuple(ring)


def norm_angle_deg(deg: float) -> float:
    a = deg % 360.0
    if abs(a) < 1e-6 or abs(a - 360.0) < 1e-6:
        a = 0.0
    return round(a, 6)


def available_readers() -> List[str]:
    readers: List[str] = []
    try:
        import gdstk  # noqa: F401
        readers.append("gdstk")
    except ImportError:
        pass
    try:
        import klayout.db  # noqa: F401
        readers.append("klayout")
    except ImportError:
        pass
    return readers


def read_with_gdstk(path: str, fmt: str) -> Dict[str, Any]:
    import gdstk

    lib = gdstk.read_oas(path) if fmt == "oasis" else gdstk.read_gds(path)
    dbu_per_um = int(round(1e-6 / lib.precision))
    unit_to_dbu = lib.unit / lib.precision

    def to_dbu(val: float) -> int:
        iv = int(round(val * unit_to_dbu))
        if abs(val * unit_to_dbu - iv) > 1e-3:
            raise ValueError(f"Non-integer DBU coordinate in gdstk readback: {val * unit_to_dbu}")
        return iv

    cells: Dict[str, Any] = {}
    for cell in lib.cells:
        polys = []
        for p in cell.polygons:
            pts = [(to_dbu(float(pt[0])), to_dbu(float(pt[1]))) for pt in p.points]
            polys.append((int(p.layer), int(p.datatype), canonicalize_ring(pts)))
        paths = []
        for fp in cell.paths:
            spine = [(to_dbu(float(pt[0])), to_dbu(float(pt[1]))) for pt in fp.spine()]
            width_dbu = to_dbu(float(fp.widths()[0][0]))
            layer = int(fp.layers[0])
            datatype = int(fp.datatypes[0])
            paths.append((layer, datatype, width_dbu, tuple(spine)))
        texts = []
        for lbl in cell.labels:
            texts.append((
                int(lbl.layer),
                int(lbl.texttype),
                str(lbl.text),
                to_dbu(float(lbl.origin[0])),
                to_dbu(float(lbl.origin[1])),
            ))
        srefs = []
        arefs = []
        for ref in cell.references:
            ox = to_dbu(float(ref.origin[0]))
            oy = to_dbu(float(ref.origin[1]))
            ang = norm_angle_deg(math.degrees(float(ref.rotation)))
            mag = round(float(ref.magnification), 6)
            mx = bool(ref.x_reflection)
            rep = ref.repetition
            if rep.size <= 1:
                srefs.append((ref.cell_name, ox, oy, mx, ang, mag))
            else:
                offs = sorted((to_dbu(float(o[0])), to_dbu(float(o[1]))) for o in rep.get_offsets())
                arefs.append((ref.cell_name, ox, oy, mx, ang, mag, tuple(offs)))
        cells[cell.name] = {
            "polygons": sorted(polys),
            "paths": sorted(paths),
            "texts": sorted(texts),
            "srefs": sorted(srefs),
            "arefs": sorted(arefs),
        }

    top_cells = sorted(c.name for c in lib.top_level())
    return {
        "reader": f"gdstk-{gdstk.__version__}",
        "dbu_per_um": dbu_per_um,
        "top_cells": top_cells,
        "cells": cells,
    }


def read_with_klayout(path: str, fmt: str) -> Dict[str, Any]:
    import klayout.db as db

    layout = db.Layout()
    layout.read(path)
    dbu_per_um = int(round(1.0 / layout.dbu))

    cells: Dict[str, Any] = {}
    for cell in layout.each_cell():
        polys = []
        paths = []
        texts = []
        for li in layout.layer_indices():
            info = layout.get_info(li)
            layer, dtype = int(info.layer), int(info.datatype)
            for sh in cell.shapes(li).each():
                if sh.is_box():
                    b = sh.box
                    pts = [(b.left, b.bottom), (b.right, b.bottom), (b.right, b.top), (b.left, b.top)]
                    polys.append((layer, dtype, canonicalize_ring(pts)))
                elif sh.is_polygon():
                    pts = [(p.x, p.y) for p in sh.polygon.each_point_hull()]
                    polys.append((layer, dtype, canonicalize_ring(pts)))
                elif sh.is_path():
                    pa = sh.path
                    pts = tuple((p.x, p.y) for p in pa.each_point())
                    paths.append((layer, dtype, int(pa.width), pts))
                elif sh.is_text():
                    t = sh.text
                    texts.append((layer, dtype, str(t.string), int(t.x), int(t.y)))

        srefs = []
        arefs = []
        for inst in cell.each_inst():
            cname = layout.cell_name(inst.cell_index)
            ct = inst.cplx_trans
            ox = int(round(ct.disp.x))
            oy = int(round(ct.disp.y))
            mx = bool(ct.is_mirror())
            ang = norm_angle_deg(float(ct.angle))
            mag = round(float(ct.mag), 6)
            if not inst.is_regular_array():
                srefs.append((cname, ox, oy, mx, ang, mag))
            else:
                offs = []
                for ia in range(inst.na):
                    for ib in range(inst.nb):
                        offs.append((ia * inst.a.x + ib * inst.b.x, ia * inst.a.y + ib * inst.b.y))
                arefs.append((cname, ox, oy, mx, ang, mag, tuple(sorted(offs))))

        cells[cell.name] = {
            "polygons": sorted(polys),
            "paths": sorted(paths),
            "texts": sorted(texts),
            "srefs": sorted(srefs),
            "arefs": sorted(arefs),
        }

    top_cells = sorted(c.name for c in layout.top_cells())
    return {
        "reader": "klayout.db",
        "dbu_per_um": dbu_per_um,
        "top_cells": top_cells,
        "cells": cells,
    }


def check_grid_alignment(parsed: Dict[str, Any], grid_step_dbu: int) -> List[str]:
    if grid_step_dbu <= 1:
        return []
    errs: List[str] = []
    for cname, cdata in parsed["cells"].items():
        for _, _, ring in cdata["polygons"]:
            for x, y in ring:
                if x % grid_step_dbu != 0 or y % grid_step_dbu != 0:
                    errs.append(f"{cname}: polygon vertex ({x},{y}) off grid {grid_step_dbu}")
                    break
        for _, _, w, pts in cdata["paths"]:
            if w % grid_step_dbu != 0:
                errs.append(f"{cname}: path width {w} off grid {grid_step_dbu}")
            for x, y in pts:
                if x % grid_step_dbu != 0 or y % grid_step_dbu != 0:
                    errs.append(f"{cname}: path vertex ({x},{y}) off grid {grid_step_dbu}")
                    break
        for _, ox, oy, _, _, _ in cdata["srefs"]:
            if ox % grid_step_dbu != 0 or oy % grid_step_dbu != 0:
                errs.append(f"{cname}: SREF ({ox},{oy}) off grid {grid_step_dbu}")
        for _, ox, oy, _, _, _, offs in cdata["arefs"]:
            if ox % grid_step_dbu != 0 or oy % grid_step_dbu != 0:
                errs.append(f"{cname}: AREF ({ox},{oy}) off grid {grid_step_dbu}")
            for dx, dy in offs:
                if dx % grid_step_dbu != 0 or dy % grid_step_dbu != 0:
                    errs.append(f"{cname}: AREF offset ({dx},{dy}) off grid {grid_step_dbu}")
                    break
    return errs


def compare_parsed_streams(lhs: Dict[str, Any], rhs: Dict[str, Any]) -> List[str]:
    diffs: List[str] = []
    if lhs["dbu_per_um"] != rhs["dbu_per_um"]:
        diffs.append(f"dbu_per_um mismatch: {lhs['dbu_per_um']} vs {rhs['dbu_per_um']}")
    if lhs["top_cells"] != rhs["top_cells"]:
        diffs.append(f"top_cells mismatch: {lhs['top_cells']} vs {rhs['top_cells']}")
    if sorted(lhs["cells"].keys()) != sorted(rhs["cells"].keys()):
        diffs.append(
            f"cell names mismatch: {sorted(lhs['cells'].keys())} vs {sorted(rhs['cells'].keys())}"
        )
        return diffs
    for cname in sorted(lhs["cells"].keys()):
        lc, rc = lhs["cells"][cname], rhs["cells"][cname]
        for key in ("polygons", "paths", "texts", "srefs", "arefs"):
            if lc[key] != rc[key]:
                diffs.append(
                    f"cell {cname} {key} mismatch ({len(lc[key])} vs {len(rc[key])})"
                )
    return diffs


def verify_stream(
    stream_path: str,
    audit_path: Optional[str] = None,
    compare_path: Optional[str] = None,
    grid_step_dbu: int = 1,
) -> Dict[str, Any]:
    fmt = detect_format(stream_path)
    actual_sha, actual_bytes = sha256_file(stream_path)
    readers = available_readers()
    if not readers:
        raise RuntimeError("No independent reader installed (expected gdstk and/or klayout.db)")

    parsed_by_reader: Dict[str, Dict[str, Any]] = {}
    errors: List[str] = []

    # Check cryptographic stream_sha256 binding first if audit JSON provided
    audit_data: Optional[Dict[str, Any]] = None
    audit_checked = False
    if audit_path:
        audit_checked = True
        with open(audit_path, encoding="utf-8") as f:
            audit_data = json.load(f)
        if audit_data.get("stream_sha256") != actual_sha:
            errors.append(
                f"stream_sha256 mismatch: audit={audit_data.get('stream_sha256')} actual={actual_sha}"
            )
        if int(audit_data.get("stream_bytes", -1)) != actual_bytes:
            errors.append(
                f"stream_bytes mismatch: audit={audit_data.get('stream_bytes')} actual={actual_bytes}"
            )

    if "gdstk" in readers:
        try:
            parsed_by_reader["gdstk"] = read_with_gdstk(stream_path, fmt)
        except Exception as exc:
            errors.append(f"gdstk read error: {exc}")
    if "klayout" in readers:
        try:
            parsed_by_reader["klayout"] = read_with_klayout(stream_path, fmt)
        except Exception as exc:
            errors.append(f"klayout read error: {exc}")

    if not parsed_by_reader:
        return {
            "ok": False,
            "format": fmt,
            "stream_sha256": actual_sha,
            "stream_bytes": actual_bytes,
            "readers": readers,
            "dbu_per_um": 0,
            "top_cells": [],
            "cell_count": 0,
            "audit_checked": audit_checked,
            "errors": errors,
        }

    # Cross-check independent readers against each other
    if "gdstk" in parsed_by_reader and "klayout" in parsed_by_reader:
        for d in compare_parsed_streams(parsed_by_reader["gdstk"], parsed_by_reader["klayout"]):
            errors.append(f"gdstk vs klayout: {d}")

    primary_key = next(iter(parsed_by_reader.keys()))
    primary = parsed_by_reader[primary_key]

    # Audit metadata & stats verification
    if audit_data is not None:
        if audit_data.get("dbu_per_um") != primary["dbu_per_um"]:
            errors.append(
                f"dbu_per_um mismatch: audit={audit_data.get('dbu_per_um')} reader={primary['dbu_per_um']}"
            )
        if audit_data.get("top_cell") not in primary["top_cells"]:
            errors.append(
                f"top_cell {audit_data.get('top_cell')} not in reader top_cells {primary['top_cells']}"
            )
        stats = audit_data.get("stats", {})
        actual_stats = {
            "cell_count": len(primary["cells"]),
            "polygon_count": sum(len(c["polygons"]) for c in primary["cells"].values()),
            "path_count": sum(len(c["paths"]) for c in primary["cells"].values()),
            "text_count": sum(len(c["texts"]) for c in primary["cells"].values()),
            "sref_count": sum(len(c["srefs"]) for c in primary["cells"].values()),
            "aref_count": sum(len(c["arefs"]) for c in primary["cells"].values()),
        }
        if stats != actual_stats:
            errors.append(f"stats mismatch: audit={stats} reader={actual_stats}")
        grid_step_dbu = max(grid_step_dbu, int(audit_data.get("grid_step_dbu", 1)))

    # Grid alignment check
    errors.extend(check_grid_alignment(primary, grid_step_dbu))

    # Optional cross-stream comparison (e.g. GDSII vs OASIS)
    if compare_path:
        cfmt = detect_format(compare_path)
        for rname in parsed_by_reader:
            other = (
                read_with_gdstk(compare_path, cfmt)
                if rname == "gdstk"
                else read_with_klayout(compare_path, cfmt)
            )
            for d in compare_parsed_streams(parsed_by_reader[rname], other):
                errors.append(f"cross-stream ({rname}): {d}")

    return {
        "ok": len(errors) == 0,
        "format": fmt,
        "stream_sha256": actual_sha,
        "stream_bytes": actual_bytes,
        "readers": [parsed_by_reader[r]["reader"] for r in parsed_by_reader],
        "dbu_per_um": primary["dbu_per_um"],
        "top_cells": primary["top_cells"],
        "cell_count": len(primary["cells"]),
        "audit_checked": audit_checked,
        "errors": errors,
    }


def main(argv: List[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("stream", help="Path to .gds or .oas stream file")
    ap.add_argument("--audit", help="Optional kr.ic-stream-audit.v1 JSON file to verify")
    ap.add_argument("--compare", help="Optional second stream (.gds/.oas) to compare geometry against")
    ap.add_argument("--grid-step-dbu", type=int, default=1, help="Manufacturing grid step in DBU")
    args = ap.parse_args(argv)
    try:
        report = verify_stream(args.stream, args.audit, args.compare, args.grid_step_dbu)
    except Exception as exc:
        print(json.dumps({"ok": False, "errors": [str(exc)]}, indent=2))
        return 1
    print(json.dumps(report, indent=2))
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
