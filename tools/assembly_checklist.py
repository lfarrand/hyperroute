#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Export a manual assembly checklist from the board and its assembly audit."""
import argparse
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import re

import visual_report as vr

TEMPLATE = Path(__file__).with_suffix(".html")


def _footprint_svg(index, fp, pads, view):
    """Use the same board coordinates as the visual report. Mirror the whole back view once."""
    x, y = view.pt(fp.x, fp.y)
    left, right, top, bottom = x - 3, x + 3, y - 3, y + 3
    numbers = {p.number.upper() for p in pads}
    pin = "1" if "1" in numbers else "A1" if "A1" in numbers else ""
    copper, markers = [], []
    for pad in pads:
        px, py = view.pt(pad.x, pad.y)
        radius = view.sz(math.hypot(pad.sx, pad.sy)) / 2
        left, right = min(left, px - radius), max(right, px + radius)
        top, bottom = min(top, py - radius), max(bottom, py + radius)
        shape = vr._render_pad_svg(pad, view, "currentColor")
        if fp.layer not in pad.layers:
            shape = f'<g class="other-layer">{shape}</g>'
        copper.append(shape)
        if pin and pad.number.upper() == pin:
            markers.append(f'<circle class="pin" cx="{px:.3f}" cy="{py:.3f}" r="4"/>')
    box = (f'<rect x="{left-2:.3f}" y="{top-2:.3f}" width="{right-left+4:.3f}" '
           f'height="{bottom-top+4:.3f}" rx="3"/>')
    return f'<g id="fp{index}">{box}{"".join(copper + markers)}</g>', pin


def _parts(board, audit, view):
    # The audit sorts by UUID and path. Never join by list position or reference.
    rows = {}
    for row in audit["parts"]:
        key = row["uuid"], row["path"]
        if not key[0] or key in rows:
            raise ValueError("Missing or duplicate footprint identity.")
        rows[key] = row
    pads = defaultdict(list)
    for pad in board.pads:
        pads[pad.footprint_index].append(pad)
    nodes = vr._children(board._root, "footprint") + vr._children(board._root, "module")
    parts, drawings = [], []
    for index, (fp, node) in enumerate(zip(board.footprints, nodes)):
        path = vr._child(node, "path")
        key = fp.uuid, path[1] if path else ""
        row = rows.pop(key, None)
        at = vr._child(node, "at")
        layer = vr._child(node, "layer")
        if (row is None or not layer or len(layer) < 2 or fp.layer not in ("F.Cu", "B.Cu")
                or not at or len(at) < 3 or not all(math.isfinite(float(v)) for v in at[1:4])):
            raise ValueError(f"Check the identity, side and position of footprint {fp.ref}.")
        if not isinstance(row["dnp"], bool) or not isinstance(row["fitted"], bool) or row["fitted"] == row["dnp"]:
            raise ValueError(f"Check the fit decision for {fp.ref}.")
        if row["dnp"]:
            continue
        fields = {k: row[k] for k in ("reference", "value", "package", "mpn")}
        if not all(isinstance(v, str) for v in fields.values()) or not fields["reference"].strip():
            raise ValueError(f"Check the part fields for {fp.ref}.")
        drawing, pin = _footprint_svg(index, fp, pads[index], view)
        drawings.append(drawing)
        # Ignore nets, drawing order and the board revision. Include physical pad changes.
        geometry = sorted((p.number, p.pad_type, p.shape, p.x, p.y, p.rot % 360,
                           p.sx, p.sy, p.drill_x, p.drill_y, p.rratio, sorted(p.layers))
                          for p in pads[index])
        identity = [key, fields, node[1], fp.layer, fp.x, fp.y, fp.rot % 360, geometry]
        digest = hashlib.sha256(json.dumps(identity, allow_nan=False).encode()).hexdigest()
        parts.append(dict(fields, id=f"fp{index}", mark=digest, pin=pin,
                          side="Back" if fp.layer == "B.Cu" else "Front", angle=fp.rot))
    if rows:
        raise ValueError("The audit contains extra parts.")
    return sorted(parts, key=lambda p: p["reference"]), "".join(drawings)


def render(pcb, report, design, copies):
    if not copies or len(set(copies)) != len(copies) or any(
            not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", name) for name in [design, *copies]):
        raise ValueError("Use distinct copy IDs. Start each ID with a letter or digit. Use only A-Z, a-z, 0-9, _, . and -.")
    audit = report["assembly_variant"]
    if audit["board_sha256"] != hashlib.sha256(pcb).hexdigest():
        raise ValueError("The audit and board differ. Make a new assembly audit.")
    if not isinstance(audit["variant"], str) or not isinstance(audit["parts"], list):
        raise ValueError("Invalid assembly variant or parts list.")
    board = vr.parse_kicad_pcb(pcb.decode("utf-8-sig"))
    bounds = vr._merge_bboxes([board.bbox] + [(fp.x, fp.y, fp.x, fp.y)
                                             for fp in board.footprints], board.bbox)
    view = vr._Viewport(bounds, 900, 560, 24, 24, 24, 24)
    parts, drawing = _parts(board, audit, view)
    data = dict(design=design, variant=audit["variant"], copies=copies,
                omitted=len(audit["parts"]) - len(parts), parts=parts)
    template = TEMPLATE.read_text(encoding="utf-8")
    return (template.replace("<!--outline-->", "".join(vr._render_outline_svg(board, view, 2)))
            .replace("<!--footprints-->", drawing)
            .replace("/*assembly*/", json.dumps(data, allow_nan=False).replace("<", r"\u003c")))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pcb", required=True, type=Path)
    parser.add_argument("--audit-json", required=True, type=Path, help="Audit with --assembly-list or --assembly-variant")
    parser.add_argument("--design", required=True, help="Unique design ID. Keep it for all revisions.")
    parser.add_argument("--copy", required=True, action="append", help="Physical board ID. Repeat for each copy.")
    parser.add_argument("--out", required=True, type=Path, help="Local HTML file")
    args = parser.parse_args(argv)
    try:
        if args.out.exists() and any(args.out.samefile(path) for path in (args.pcb, args.audit_json, TEMPLATE)):
            raise ValueError("Select an output file that differs from the inputs and the template.")
        page = render(args.pcb.read_bytes(), json.loads(args.audit_json.read_bytes()), args.design, args.copy)
        args.out.write_text(page, encoding="utf-8")
    except (OSError, ValueError, KeyError, TypeError, IndexError, vr.VisualReportError) as error:
        parser.error(f"Cannot export the assembly checklist. Check the board and assembly audit. {error}")


if __name__ == "__main__":
    main()
