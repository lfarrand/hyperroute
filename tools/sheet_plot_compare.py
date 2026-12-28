#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare HyperRoute sheets with KiCad 10.0.9 SVG plots.

Run sheet_plot_compare.py ROOT.kicad_sch OUTPUT --viewer PATH_TO_kr_sheet_plot_scene.
The viewer gives the sheet paths, strokes and check points. For a sheet with
text, supply --images FILE with the full display image in SVG stroke form.
Use --plots FILE to replay saved KiCad plots. Each file contains a JSON list
of records with path (full UUID path), page (string) and svg (relative file).
The schematic gives the list of required pages. SVG dimensions must use mm.
The origin is the top left. A red pixel is missing. A blue pixel is extra.
Exit codes are 0 for pass, 1 for fail and 2 for incomplete.
"""
import argparse
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zlib

import kicad_noswig

PAPER = {"A0": (1189, 841), "A1": (841, 594), "A2": (594, 420),
         "A3": (420, 297), "A4": (297, 210), "A5": (210, 148),
         "Letter": (279.4, 215.9), "Legal": (355.6, 215.9), "A": (279.4, 215.9)}
ERRORS = (OSError, ValueError, KeyError, IndexError, TypeError, ET.ParseError,
          subprocess.CalledProcessError, OverflowError)


def field(node, key):
    item = node.find(key)
    return item.atom(1) if item else ""


def hierarchy(file, path="", pages=None, parents=()):
    """Read each instance again when two sheets use the same file."""
    if file.resolve() in parents or len(parents) >= 64:
        raise ValueError("Invalid sheet hierarchy")
    root, = kicad_noswig.parse_sexpr(file.read_text(encoding="utf-8-sig"))
    if root.head != "kicad_sch":
        raise ValueError("Invalid schematic")
    if pages is None:
        path = "/" + field(root, "uuid").lower()
        instances = root.find("sheet_instances")
        pages = [field(q, "page") for q in instances.find_all("path")
                 if q.atom(1) == "/"] if instances else []
    paper = root.find("paper")
    size = PAPER.get(field(root, "paper"))
    if field(root, "paper") == "User":
        size = (paper.num(2), paper.num(3))
        if not all(0 < mm <= 10000 for mm in size):
            size = None
    if size and paper.atom(2) == "portrait":
        size = size[::-1]
    yield dict(path=path, page=pages[0] if len(pages) == 1 else "", size_mm=size)
    for sheet in root.find_all("sheet"):
        instances = sheet.find("instances")
        numbers = [field(q, "page") for project in instances.find_all("project")
                   for q in project.find_all("path") if q.atom(1).lower() == path] if instances else []
        name, = [x.atom(2) for x in sheet.find_all("property") if x.atom(1).lower() == "sheetfile"]
        yield from hierarchy(file.parent / name, path + "/" + field(sheet, "uuid").lower(),
                             numbers, parents + (file.resolve(),))


def numbers(s):
    return [float(v) for v in s.replace(",", " ").split()]


def dimensions(svg, size):
    """KiCad rounds the paper size to the nearest mil."""
    if svg.tag.split("}")[-1] != "svg":
        raise ValueError("Expected an SVG page")
    for name, mm in zip(("width", "height"), size):
        value = svg.get(name, "")
        if not value.endswith("mm") or not math.isclose(float(value[:-2]), mm, abs_tol=0.013):
            raise ValueError("Incorrect page " + name)
    x, y, w, h = numbers(svg.attrib["viewBox"])
    if x or y or not (w > 0 and h > 0) or not math.isclose(w / h, size[0] / size[1], abs_tol=0.0003):
        raise ValueError("Incorrect page origin or scale")
    return size[0] / w


def arc(start, end, radius, large, sweep, scale):
    """Split a circular arc at a maximum chord error of 0.05 pixel."""
    chord = end - start
    if not chord or not radius:
        return []
    radius = max(radius, abs(chord)/2)
    height = math.sqrt(max(0, radius**2 - abs(chord)**2/4))
    normal = 1j * chord / abs(chord)
    center = (start + end)/2 + normal * (height if large != sweep else -height)
    turn = (end - center)/(start - center)
    angle = math.atan2(turn.imag, turn.real)
    if (angle < 0) == bool(sweep):
        angle += math.tau if sweep else -math.tau
    count = max(1, math.ceil(abs(angle) * math.sqrt(2.5 * radius * abs(scale))))
    return [center + (start-center) * complex(math.cos(angle*i/count), math.sin(angle*i/count))
            for i in range(1, count)]


def paths(data, scale):
    """Read the stroke paths from the KiCad plotter."""
    tokens = re.findall(r"[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?|[^\s,]", data)
    line = []
    cmd = ""
    pos = 0j
    i = 0
    while i < len(tokens):
        if tokens[i].isalpha():
            cmd = tokens[i]
            i += 1
        if cmd in ("z", "Z"):
            pos = line[0]
            yield line + [pos]
            line, cmd = [], ""
            continue
        if cmd not in ("M", "L", "m", "l", "H", "V", "h", "v", "A", "a"):
            raise ValueError("Unsupported SVG path command " + cmd)
        a = float(tokens[i])
        i += 1
        base = pos if cmd.islower() else 0j
        if cmd.upper() == "A":
            ry, _, large, sweep, x, y = map(float, tokens[i:i+6])
            i += 6
            if a != ry or large not in (0, 1) or sweep not in (0, 1):
                raise ValueError("Expected a circular arc")
            end = base + complex(x, y)
            line.extend(arc(pos, end, a, large, sweep, scale))
            pos = end
        elif cmd.upper() == "H":
            pos = complex(base.real + a, pos.imag)
        elif cmd.upper() == "V":
            pos = complex(pos.real, base.imag + a)
        else:
            pos = base + complex(a, float(tokens[i]))
            i += 1
        if cmd.upper() == "M":
            if line:
                yield line
            line = []
            cmd = "l" if cmd == "m" else "L"
        line.append(pos)
    if line:
        yield line


def transform(spec, origin, scale, mirror):
    # Only uniform scales preserve the physical stroke width.
    while spec.strip():
        match = re.match(r"\s*(translate|scale|rotate)\(([^)]*)\)[,\s]*", spec)
        if not match:
            raise ValueError("Unsupported SVG transform")
        op, args = match.groups()
        a, *rest = numbers(args)
        if op == "translate":
            delta = complex(a, rest[0] if rest else 0)
            origin += scale * (delta.conjugate() if mirror else delta)
        elif op == "rotate":
            pivot = complex(*rest)
            if mirror:
                pivot = pivot.conjugate()
            angle = math.radians(-a if mirror else a)
            spin = complex(math.cos(angle), math.sin(angle))
            origin += scale * pivot * (1 - spin)
            scale *= spin
        else:
            if rest and rest[0] != a:
                if rest[0] != -a:
                    raise ValueError("Unequal SVG scales")
                mirror = not mirror
            scale *= a
        spec = spec[match.end():]
    return origin, scale, mirror


def shapes(tag, attrs, scale):
    def point(x, y):
        return complex(float(attrs.get(x, 0)), float(attrs.get(y, 0)))
    if tag == "path":
        yield from paths(attrs["d"], scale)
    elif tag == "line":
        yield [point("x1", "y1"), point("x2", "y2")]
    elif tag == "circle":
        center, radius = point("cx", "cy"), float(attrs["r"])
        count = max(16, math.ceil(math.pi * math.sqrt(10 * radius * abs(scale))))
        ring = [center + radius * complex(math.cos(math.tau*i/count), math.sin(math.tau*i/count))
                for i in range(count)]
        yield ring + ring[:1]
    elif tag == "rect":
        a, b = point("x", "y"), point("width", "height")
        yield [a, a+b.real, a+b, a+b.imag*1j, a]
    elif tag in ("polyline", "polygon"):
        coords = iter(numbers(attrs["points"]))
        line = [complex(x, y) for x, y in zip(coords, coords, strict=True)]
        yield line + line[:1] if tag == "polygon" else line
    else:
        raise ValueError("Unsupported SVG element " + tag)


def raster(svg, scale, width, height):
    """Sample pixel centers. Keep only pixels with ink."""
    marks = set()

    def paint(x, y, color):
        if 0 <= x < width and 0 <= y < height:
            index = y * width + x
            if color.lower() in ("white", "#fff", "#ffffff"):
                marks.discard(index)
            else:
                marks.add(index)

    def draw(node, origin, factor, mirror, style):
        tag = node.tag.split("}")[-1]
        if tag in ("title", "desc", "metadata", "region"):
            return
        attrs = node.attrib
        style = {**style, **attrs}
        for part in attrs.get("style", "").split(";"):
            if part.strip():
                name, value = part.split(":", 1)
                style[name.strip()] = value.strip()
        if (style.get("display") == "none" or style.get("visibility") == "hidden"
                or float(style.get("opacity", 1)) == 0):
            return
        origin, factor, mirror = transform(attrs.get("transform", ""), origin, factor, mirror)
        if tag in ("svg", "g", "sheet"):
            for child in node:
                draw(child, origin, factor, mirror, style)
            return
        fill, stroke = style.get("fill", "black"), style.get("stroke", "none")
        if float(style.get("fill-opacity", 1)) == 0:
            fill = "none"
        if float(style.get("stroke-opacity", 1)) == 0:
            stroke = "none"
        if fill == stroke == "none":
            return
        radius = abs(factor) * float(style.get("stroke-width", 1)) / 2
        for points in shapes(tag, attrs, factor):
            pts = [origin + factor * (p.conjugate() if mirror else p) - (0.5+0.5j)
                   for p in points]
            if fill != "none" and len(pts) > 2:
                edges = list(zip(pts, pts[1:] + pts[:1]))
                for y in range(max(0, math.ceil(min(p.imag for p in pts))),
                               min(height, math.ceil(max(p.imag for p in pts)))):
                    cuts = sorted(a.real + (y-a.imag)*(b-a).real/(b-a).imag
                                  for a, b in edges if (a.imag > y) != (b.imag > y))
                    for left, right in zip(cuts[::2], cuts[1::2]):
                        for x in range(max(0, math.ceil(left)), min(width, math.ceil(right))):
                            paint(x, y, fill)
            if stroke != "none" and radius > 0:
                for a, b in zip(pts, pts[1:]):
                    # Split long diagonals to keep the search area close to the stroke.
                    count = max(1, math.ceil(abs(b-a)/8))
                    step = (b-a)/count
                    for i in range(count):
                        u, v = a + i*step, a + (i+1)*step
                        for y in range(max(0, math.ceil(min(u.imag,v.imag)-radius)),
                                       min(height, math.floor(max(u.imag,v.imag)+radius)+1)):
                            for x in range(max(0, math.ceil(min(u.real,v.real)-radius)),
                                           min(width, math.floor(max(u.real,v.real)+radius)+1)):
                                delta = complex(x,y)-u
                                t = min(1, max(0, (delta/step).real)) if step else 0
                                if abs(delta-t*step) <= radius:
                                    paint(x, y, stroke)
    draw(svg, 0j, scale, False, {})
    return marks


def save_diff(file, width, height, missing, extra):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag+data))

    pixels = bytearray((width+1)*height)
    for color, marks in enumerate((missing, extra), 1):
        for i in marks:
            pixels[i + i//width + 1] = color
    file.write_bytes(b"\x89PNG\r\n\x1a\n" +
                     chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 3, 0, 0, 0)) +
                     chunk(b"PLTE", bytes.fromhex("ffffff e02020 0050dc")) +
                     chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))


def compare(image, plot, regions, size, ppm, tolerance, file):
    # Check both headers before reading the first mark.
    scales = [dimensions(svg, size)*ppm for svg in (image, plot)]
    w, h = [math.ceil(mm * ppm) for mm in size]
    if min(w, h) <= 0 or w*h > 100_000_000:
        raise ValueError("Invalid raster size")
    actual, expected = [raster(svg, scale, w, h)
                        for svg, scale in zip((image, plot), scales)]
    offsets = [(x, y) for x in range(-tolerance, tolerance+1)
               for y in range(-tolerance, tolerance+1) if x*x+y*y <= tolerance**2]

    def unmatched(source, target):
        return {i for i in source - target
                if not any(0 <= i % w + x < w and i + x + w*y in target for x, y in offsets)}

    missing, extra = unmatched(expected, actual), unmatched(actual, expected)
    save_diff(file, w, h, missing, extra)

    def errors(m, e, ref, test):
        return dict(missing=m, extra=e, missing_fraction=m/ref if ref else 0,
                    extra_fraction=e/test if test else 0, status="fail" if m or e else "pass")

    checks = []
    for region in regions:
        x, y = float(region["x"]), float(region["y"])
        if not (0 <= x < size[0] and 0 <= y < size[1]):
            raise ValueError("Check point outside the page")
        # A square extends 1 mm from the contact in each direction.
        indices = {j*w+i for j in range(max(0, int((y-1)*ppm)), min(h, math.ceil((y+1)*ppm)))
                   for i in range(max(0, int((x-1)*ppm)), min(w, math.ceil((x+1)*ppm)))}
        counts = [len(indices & marks) for marks in (missing, extra, expected, actual)]
        checks.append(dict(kind=region["kind"], at_mm=[x, y], **errors(*counts)))
    return dict(**errors(len(missing), len(extra), len(expected), len(actual)),
                pixels=[w, h], regions=checks, difference=file.name)


def lookup(records, sheet, source):
    candidates = [r for r in records if r["path"] == sheet["path"] or r["page"] == sheet["page"]]
    if not candidates:
        raise ValueError("Absent " + source)
    if len(candidates) != 1:
        raise ValueError("Ambiguous " + source)
    item, = candidates
    if any(item[key] != sheet[key] for key in ("path", "page")):
        raise ValueError("Incorrect " + source + " identity")
    return item


def manifest(file):
    if file is None:
        return None
    return [dict(row, svg=file.parent / row["svg"])
            for row in json.loads(file.read_text(encoding="utf-8"))]


def export(cli, root, page):
    with tempfile.TemporaryDirectory() as folder:
        subprocess.run([cli, "sch", "export", "svg", "--black-and-white", "--exclude-drawing-sheet",
                        "--no-background-color", "--pages", page, "-o", folder, str(root)],
                       check=True, capture_output=True)
        files = list(Path(folder).glob("*.svg"))
        if len(files) != 1:
            raise ValueError("Absent KiCad plot" if not files else "Ambiguous KiCad plot")
        return ET.parse(files[0]).getroot()


def inspect_sheet(args, sheet, sheets, scene, images, plots, file):
    path, page, size = sheet["path"], sheet["page"], sheet["size_mm"]
    if not page.strip() or "," in page or "" in path.split("/")[1:] or not size:
        raise ValueError("Absent or ambiguous sheet identity or paper size")
    lookup(sheets, sheet, "sheet")
    matches = [node for node in scene if node.get("path") == path]
    if len(matches) != 1:
        raise ValueError("Absent viewer sheet" if not matches else "Ambiguous viewer sheet")
    node, = matches
    if int(node.attrib["issues"]):
        raise ValueError("The viewer reported a sheet error")
    regions = [q.attrib for q in node.findall("region")]
    if images is None:
        if int(node.attrib["texts"]):
            raise ValueError("Supply the display SVG with text strokes in --images")
        node.tag = "svg"
        node.attrib.update(width=f"{size[0]}mm", height=f"{size[1]}mm",
                           viewBox=f"0 0 {size[0]} {size[1]}")
        image = node
    else:
        image = ET.parse(lookup(images, sheet, "image")["svg"]).getroot()
    plot = (export(args.cli, args.root, page) if plots is None
            else ET.parse(lookup(plots, sheet, "plot")["svg"]).getroot())
    return compare(image, plot, regions, size, args.pixels_per_mm, args.tolerance_px, file)


def problem(exc):
    if isinstance(exc, subprocess.CalledProcessError):
        return f"Command failed ({exc.returncode}) " + exc.stderr.decode(errors="replace").strip()
    if isinstance(exc, OSError):
        return f"{exc.strerror} ({Path(exc.filename).name})" if exc.filename else exc.strerror
    return str(exc)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--viewer", default=os.environ.get("KR_SHEET_SCENE", "kr_sheet_plot_scene"))
    parser.add_argument("--scene", type=Path, help="Read the XML output of kr_sheet_plot_scene.")
    parser.add_argument("--cli", default="kicad-cli")
    parser.add_argument("--images", type=Path)
    parser.add_argument("--plots", type=Path)
    parser.add_argument("--pixels-per-mm", type=int, default=10)
    parser.add_argument("--tolerance-px", type=int, default=1)
    args = parser.parse_args(argv)
    ppm, tolerance = args.pixels_per_mm, args.tolerance_px
    if ppm <= 0 or not 0 <= tolerance <= min(16, ppm):
        parser.error("Use a positive resolution and a tolerance of 0 to 16 pixels within 1 mm.")
    args.output.mkdir(parents=True, exist_ok=True)
    results = []
    report = dict(pixels_per_mm=ppm, tolerance_px=tolerance, tolerance_mm=tolerance/ppm,
                  region_half_width_mm=1, origin_mm=[0, 0], sheets=results, status="incomplete")
    try:
        sheets = list(hierarchy(args.root))
        images, plots = manifest(args.images), manifest(args.plots)
        if plots is None:
            version = subprocess.run([args.cli, "version"], check=True, capture_output=True)
            if version.stdout.strip() != b"10.0.9":
                raise ValueError("Use KiCad 10.0.9")
        if args.scene:
            scene = ET.parse(args.scene).getroot()
        else:
            scene = ET.fromstring(subprocess.run([args.viewer, str(args.root)], check=True,
                                                 capture_output=True).stdout)
        for i, sheet in enumerate(sheets):
            try:
                result = inspect_sheet(args, sheet, sheets, scene, images, plots,
                                       args.output / f"sheet-{i+1:04}.png")
            except ERRORS as exc:
                result = dict(status="incomplete", reason=problem(exc))
            results.append({**sheet, **result})
        states = {row["status"] for row in results}
        if results and "incomplete" not in states:
            report["status"] = "fail" if "fail" in states else "pass"
    except ERRORS as exc:
        report["reason"] = problem(exc)
    (args.output / "report.json").write_text(json.dumps(report, sort_keys=True, indent=2,
                                                        allow_nan=False) + "\n", encoding="utf-8")
    return ("pass", "fail", "incomplete").index(report["status"])


if __name__ == "__main__":
    raise SystemExit(main())
