# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare original fabrication files with a new KiCad 10.0.9 export.

Install Gerbonara 1.6.3 and Shapely 2. Run
python tools/fab_compare_converted.py batch.json > results.json

Use a JSON array. For each project, give these fields.

    {"project": "demo", "board": "demo.kicad_pcb", "origin": "absolute",
     "units": "mm", "tolerance": 0.001,
     "layers": {"F.Cu": "top.gtl", "B.Cu": "bottom.gbl", "F.Mask": "top.gts",
                "B.Mask": "bottom.gbs", "Edge.Cuts": "profile.gm1"},
     "drills": ["demo-PTH.drl", "demo-NPTH.drl"]}

Use paths relative to the batch file. Include each inner copper layer.
Use absolute RS-274X plots and decimal Excellon files. Specify the units
of the original files and the tolerance in mm or in. Use the same origin
for all files. The program does not move, rotate or align the plots.

The result gives board coordinates in nm. X increases to the right and Y
increases down. Bounds give min X, min Y, max X and max Y. Each region has
an outer ring and zero or more inner rings. Mask regions show openings.
The program converts curves to line segments and uses a 1 nm grid. It
compares the final areas in both directions. The tolerance also applies
to the drill diameter and the distance between corresponding end points.
Exit codes are 0 for pass, 1 for a difference and 2 for incomplete data.
"""

from __future__ import annotations

import argparse
from collections import Counter
from decimal import Decimal
from itertools import groupby
import json
import math
from pathlib import Path
import re
import shutil
import tempfile
import warnings

import gerber_freshness as gf


def _shape(primitive):
    """Make one shape in mm. Keep the four quadrant points of circles."""
    from gerbonara import graphic_primitives as gp
    from gerbonara.utils import approximate_arc
    from shapely import LineString, Point, Polygon, box, make_valid
    from shapely.affinity import rotate

    if isinstance(primitive, gp.Rectangle):
        x, y = primitive.x, primitive.y
        a, b = primitive.w / 2, primitive.h / 2
        return rotate(box(x - a, y - b, x + a, y + b), -primitive.rotation, use_radians=True)
    if isinstance(primitive, gp.Circle):
        path, radius = Point(primitive.x, primitive.y), primitive.r
    elif isinstance(primitive, gp.Line):
        path = LineString([(primitive.x1, primitive.y1), (primitive.x2, primitive.y2)])
        radius = primitive.width / 2
    elif isinstance(primitive, gp.Arc):
        # Use a round cap at each end of the arc.
        path = LineString(approximate_arc(primitive.cx, primitive.cy, primitive.x1, primitive.y1,
                                          primitive.x2, primitive.y2, primitive.clockwise,
                                          max_error=0.000001))
        radius = primitive.width / 2
    else:
        outline = primitive.to_arc_poly().approximate_arcs(max_error=0.000001).outline
        return make_valid(Polygon(outline))
    if radius <= 0:
        raise ValueError("The radius must be positive")
    # Limit the distance from a chord to the circle to 1 nm.
    segments = math.ceil(math.pi / (4 * math.acos(1 - min(1, 0.000001 / radius))))
    return path.buffer(radius, quad_segs=max(8, segments))


def _image(objects):
    from gerbonara import MM
    from gerbonara.apertures import CircleAperture
    from gerbonara.graphic_objects import Arc, Line
    from shapely import Polygon, set_precision, union_all
    from shapely.affinity import scale

    image = Polygon()
    for dark, group in groupby(objects, lambda obj: obj.polarity_dark):
        shapes = []
        for obj in group:
            if isinstance(obj, (Arc, Line)) and not isinstance(obj.aperture, CircleAperture):
                raise ValueError("Use circular apertures for strokes")
            # A hole in an aperture leaves the previous image unchanged.
            # Apply local clear primitives only to this object.
            shape = Polygon()
            for part in obj.to_primitives(MM):
                area = _shape(part)
                shape = shape.union(area) if part.polarity_dark == dark else shape.difference(area)
            shapes.append(shape)
        area = union_all(shapes)
        image = image.union(area) if dark else image.difference(area)
    return set_precision(scale(image, xfact=1e6, yfact=-1e6, origin=(0, 0)), 1)


def _plot(path, layer, units):
    from gerbonara import GerberFile

    text = path.read_text(encoding="utf-8-sig")
    if gf.FUNCTION.search(text) or gf.LAYER.search(text):
        if gf._layer(path, text) != layer:
            raise ValueError(f"Incorrect layer for {layer} in {path.name}")
    if (not text.rstrip().endswith("M02*") or text.count("M02*") != 1
            or text.count("%FS") != 1 or text.count("G36*") != text.count("G37*")):
        raise ValueError(f"Incomplete plot for {layer}")
    if re.search(r"TF\.SameCoordinates,(?!Original\b)|%IPNEG|%IF", text, re.I):
        raise ValueError(f"Unsupported origin or image command for {layer}")
    # Stop if the reader ignores an unknown command.
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        # The reader applies the old MI command. Keep its change of coordinates.
        if all(re.fullmatch(r"MIA[01]B[01]", cmd) for cmd in re.findall(r"%(MI[^*]*)\*", text)):
            warnings.filterwarnings("ignore", r".*Deprecated MI \(mirror image\)", DeprecationWarning)
        artwork = GerberFile.from_string(text)
        if str(artwork.import_settings.unit) != units or text.count("%MO") != 1:
            raise ValueError(f"Incorrect units for {layer}")
        return _image(artwork.objects)


def _polygons(geometry):
    if geometry.is_empty:
        return
    if geometry.geom_type == "Polygon":
        yield geometry
    else:
        for part in getattr(geometry, "geoms", ()):
            yield from _polygons(part)


def _regions(source, target, tolerance):
    if source.equals(target):
        return []
    allowed = target.buffer(tolerance) if tolerance else target
    regions = []
    for polygon in _polygons(source.difference(target)):
        if tolerance and allowed.covers(polygon):
            continue
        rings = [polygon.exterior, *polygon.interiors]
        regions.append({"bounds_nm": list(map(round, polygon.bounds)),
                        "rings_nm": [[[round(x), round(y)] for x, y in ring.coords] for ring in rings]})
    return regions


def _distance(a, b):
    """A slot has no direction. Check both orders of its end points."""
    def error(start, end):
        return max(math.dist(a.start_nm, start), math.dist(a.end_nm, end))

    return min(error(b.start_nm, b.end_nm), error(b.end_nm, b.start_nm))


def _feature(hole):
    def board(point):
        return [point[0], -point[1]]

    start, end = board(hole.start_nm), board(hole.end_nm)
    r = hole.diameter_nm / 2
    return {"start_nm": start, "end_nm": end, "diameter_nm": hole.diameter_nm,
            "bounds_nm": [min(start[0], end[0]) - r, min(start[1], end[1]) - r,
                          max(start[0], end[0]) + r, max(start[1], end[1]) + r]}


def _match(old, new, tolerance):
    """Find a one-to-one match. A nearby hole can have two candidates."""
    choices = [[j for j, b in enumerate(new) if abs(a.diameter_nm - b.diameter_nm) <= tolerance
                and _distance(a, b) <= tolerance] for a in old]
    used = {}

    def assign(i, seen):
        for j in choices[i]:
            if j in seen:
                continue
            seen.add(j)
            if j not in used or assign(used[j], seen):
                used[j] = i
                return True
        return False

    lost = [a for i, a in enumerate(old) if not assign(i, set())]
    return lost, [b for j, b in enumerate(new) if j not in used]


def _drill_changes(original, fresh, tolerance):
    def key(h):
        return h.plating, h.span, "hole" if h.start_nm == h.end_nm else "slot"

    changes = []
    for group in sorted({key(h) for h in original | fresh}):
        old, new = (sorted(h for h in hits.elements() if key(h) == group) for hits in (original, fresh))
        if old == new:
            continue
        if tolerance:
            old, new = _match(old, new, tolerance)
        else:
            a_counts, b_counts = Counter(old), Counter(new)
            old = sorted((a_counts - b_counts).elements())
            new = sorted((b_counts - a_counts).elements())
        description = dict(zip(("plating", "span", "kind"), group))
        for a in old:
            # Pair residuals for the report only. Never use a delta for alignment.
            b = min(new, key=lambda h: _distance(a, h), default=None)
            change = dict(description, lost=_feature(a))
            if b:
                new.remove(b)
                change["added"] = _feature(b)
                change["delta_nm"] = [(b.start_nm[0] + b.end_nm[0] - a.start_nm[0] - a.end_nm[0]) / 2,
                                      (a.start_nm[1] + a.end_nm[1] - b.start_nm[1] - b.end_nm[1]) / 2]
            changes.append(change)
        for b in new:
            changes.append(dict(description, added=_feature(b)))
    return changes


def _drills(paths, units, through, expected):
    holes = Counter()
    files = set()
    for path in paths:
        text = path.read_text(encoding="utf-8-sig")
        if re.search(r"/\s*(relative|incremental)\s*/|TF\.SameCoordinates,(?!Original\b)", text, re.I):
            raise ValueError(f"Incorrect origin in {path.name}")
        kind, span, actual_units, hits = gf._drill(path, text, through)
        # A combined file must give the plating of each tool.
        keys = {(span, kind)} if kind != "mixed" else {(span, h.plating) for h in hits}
        if actual_units != units or not keys or files.intersection(keys):
            raise ValueError(f"Incorrect units or duplicate drill file {path.name}")
        files.update(keys)
        holes.update(hits)
    if files != set(expected):
        raise ValueError(f"Incorrect drill set. Missing {sorted(set(expected) - files)}. "
                         f"Extra {sorted(files - set(expected))}")
    return holes


def _compare(spec, root, work, cli):
    if spec["origin"] != "absolute" or spec["units"] not in ("mm", "in"):
        raise ValueError("Use the absolute origin and mm or in")
    units = spec["units"]
    tolerance = Decimal(str(spec["tolerance"])) * (1_000_000 if units == "mm" else 25_400_000)
    if not tolerance.is_finite() or tolerance < 0 or tolerance != round(tolerance):
        raise ValueError("Use a nonnegative tolerance in whole nm")
    tolerance = int(tolerance)
    board = root / spec["board"]
    if board.suffix != ".kicad_pcb" or not isinstance(spec["layers"], dict) or not isinstance(spec["drills"], list):
        raise ValueError("Supply a board, a layer map and a list of drill files")
    copy = work / board.name
    for suffix in (".kicad_pcb", ".kicad_pro", ".kicad_dru"):
        source = board.with_suffix(suffix)
        if source.is_file() or source == board:
            shutil.copyfile(source, copy.with_suffix(suffix))
    layers, _, _ = gf._settings(copy)
    missing = set(layers) - spec["layers"].keys()
    extra = spec["layers"].keys() - set(layers)
    if missing or extra:
        raise ValueError(f"Missing layers {sorted(missing)}. Extra layers {sorted(extra)}")
    paths = [root / name for name in [*spec["layers"].values(), *spec["drills"]]]
    if len({path.resolve(strict=True) for path in paths}) != len(paths):
        raise ValueError("A file occurs more than once")
    if gf._run(cli, "version") != gf.VERSION:
        raise ValueError(f"Use KiCad {gf.VERSION}")
    folder = work / "fresh"
    fresh = gf._export(cli, copy, folder, layers, "default", "mm", "absolute")
    if fresh.errors or fresh.unknown or not fresh.drills or any(len(v) != 1 for v in fresh.drills.values()):
        raise ValueError(f"Incomplete KiCad export. {fresh.errors + fresh.unknown}")
    original = _drills([root / name for name in spec["drills"]], units, gf._through(layers), fresh.drills)
    drills = _drill_changes(original, fresh.holes, tolerance)
    regions = {}
    count = len(drills)
    for layer in layers:
        if len(fresh.layers.get(layer, [])) != 1:
            raise ValueError(f"Missing or duplicate KiCad layer {layer}")
    for layer in layers:
        before = _plot(root / spec["layers"][layer], layer, units)
        after = _plot(folder / fresh.layers[layer][0][0], layer, "mm")
        lost = _regions(before, after, tolerance)
        added = _regions(after, before, tolerance)
        if lost or added:
            regions[layer] = {"lost": lost, "added": added}
            count += len(lost) + len(added)
    return {"status": "fail" if count else "pass", "differences": count, "layers": regions,
            "drills": drills, "origin": "absolute", "tolerance_nm": tolerance, "kicad": gf.VERSION}


def compare(spec, root, cli="kicad-cli"):
    """Keep the other projects in the batch if one input is incomplete."""
    name = spec.get("project") if isinstance(spec, dict) else None
    result = {"project": name if isinstance(name, str) else None}
    try:
        if not result["project"] or not result["project"].strip():
            raise ValueError("Supply the project name")
        with tempfile.TemporaryDirectory() as work:
            result.update(_compare(spec, Path(root), Path(work), cli))
    except Exception as exc:
        # Gerber readers can raise different exceptions for invalid commands.
        result.update(status="incomplete", error=f"{type(exc).__name__}: {exc}")
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("batch", type=Path)
    parser.add_argument("--kicad-cli", default="kicad-cli")
    args = parser.parse_args(argv)
    try:
        projects = json.loads(args.batch.read_text(encoding="utf-8-sig"), parse_float=Decimal)
        if not isinstance(projects, list) or not projects:
            raise ValueError("Supply a nonempty array of projects")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    results = [compare(spec, args.batch.parent, args.kicad_cli) for spec in projects]
    print(json.dumps(results, indent=2))
    return max(("pass", "fail", "incomplete").index(row["status"]) for row in results)


if __name__ == "__main__":
    raise SystemExit(main())
