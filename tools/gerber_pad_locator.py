#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Locate pads in a local KiCad fabrication set (item 494).

Run python tools/gerber_pad_locator.py BOARD.kicad_pcb PLOT_FOLDER.
Use the default KiCad Gerber and Excellon export with the absolute origin.
Click a pad or an aperture. Use the wheel to zoom and drag with the right
button to move one view. The mirror controls change only the display.

All geometry uses board coordinates in nm. Gerber and Excellon Y increase
upwards. Convert Y once when you read the files.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from decimal import Decimal
import hashlib
import math
from pathlib import Path
import re
import tempfile

import gerber_freshness as gf
import kicad_noswig as pcb


PASTE = ("F.Paste", "B.Paste")
Point = tuple[int, int]


class StalePlot(ValueError):
    """The files do not agree with the saved board."""

    def __init__(self, reason):
        super().__init__(f"stale_plot: {reason}")


def _snapshot(board, folder):
    files = [board, *(board.with_suffix(s) for s in (".kicad_pro", ".kicad_dru")
                      if board.with_suffix(s).is_file())]
    return ({p: p.read_bytes() for p in files},
            {p: p.read_bytes() for p in folder.iterdir() if p.is_file()})


def _identity(snapshot):
    return {path: hashlib.sha256(data).hexdigest() for group in snapshot for path, data in group.items()}


def _paste(folder):
    result = {}
    for path in folder.iterdir():
        data = path.read_bytes()
        if b"TF.FileFunction,Paste," not in data and path.suffix.lower() not in (".gtp", ".gbp"):
            continue
        text = data.decode("utf-8-sig")
        functions = gf.FUNCTION.findall(text)
        layer = {"Paste,Top": "F.Paste", "Paste,Bot": "B.Paste"}.get(
            functions[0] if len(functions) == 1 else "")
        if not layer or layer in result or gf._generator(text):
            raise StalePlot(f"Check the paste layer in {path.name}")
        result[layer] = (path.name, *gf._artwork(text))
    return result


def _verify(snapshot, board, cli):
    """Compare the same bytes that the locator reads. Do not mix export modes."""
    if gf._run(cli, "version") != gf.VERSION:
        raise StalePlot(f"Use KiCad {gf.VERSION}")
    with tempfile.TemporaryDirectory(prefix="kr-494-") as tmp:
        work = Path(tmp)
        plots = work / "plots"
        plots.mkdir()
        for directory, group in zip((work, plots), snapshot):
            for path, data in group.items():
                (directory / path.name).write_bytes(data)
        copy = work / board.name
        layers, _, _ = gf._settings(copy)
        span = gf._through(layers)
        actual = gf._read(plots, span)
        reference = work / "reference"
        expected = gf._export(cli, copy, reference, [*layers, *PASTE], "default", "mm", "absolute")
        report = gf._compare(actual, expected, layers, "default")
        if report["status"] != "fresh":
            raise StalePlot(gf.summary(report))
        names = {}
        for layer in layers:
            name = actual.layers[layer][0][0]
            source = (plots / name).read_text(encoding="utf-8-sig")
            target = (reference / expected.layers[layer][0][0]).read_text(encoding="utf-8-sig")
            functions = gf.FUNCTION.findall(source)
            if functions and functions != gf.FUNCTION.findall(target):
                raise StalePlot(f"Check the layer number and side in {name}")
            if layer != "Edge.Cuts":
                names[layer] = name
        # Item 508 does not compare paste. A missing file gives no aperture.
        paste = _paste(reference)
        for layer, (name, origin, digest) in _paste(plots).items():
            if layer not in paste or paste[layer][1:] != (origin, digest):
                raise StalePlot(f"Check the paste data in {name}")
            names[layer] = name
        return names, actual.drills, span


@dataclass(frozen=True)
class Shape:
    """A point, line or filled polygon with a circular expansion."""

    points: tuple[Point, ...]
    radius: float = 0

    def contains(self, point):
        return pcb._poly_poly_dist_nm(self.points, [point]) <= self.radius

    def overlaps(self, other):
        return pcb._poly_poly_dist_nm(self.points, other.points) <= self.radius + other.radius

    def same_outline(self, other):
        # Ignore the start vertex, the direction and a repeated end vertex.
        def edges(points):
            return sorted(tuple(sorted((a, b))) for a, b in zip(points, points[1:] + points[:1])
                          if a != b)

        return (self.radius == other.radius and self.bounds == other.bounds
                and edges(self.points) == edges(other.points))

    @property
    def bounds(self):
        x, y = zip(*self.points)
        r = self.radius
        return min(x) - r, min(y) - r, max(x) + r, max(y) + r


@dataclass(frozen=True)
class Aperture:
    file: str
    index: int
    kind: str
    shape: Shape
    pin: tuple[str, str] | None = None
    plating: str = ""
    component: str = ""


def _flash(name, args, x, y):
    if name == "C" and len(args) == 1:
        return Shape(((x, y),), args[0] / 2)
    if name in ("R", "O") and len(args) == 2:
        w, h = (v / 2 for v in args)
        if name == "R":
            return Shape(((x-w, y-h), (x+w, y-h), (x+w, y+h), (x-w, y+h)))
        r = min(w, h)
        return Shape(((x-w+r, y-h+r), (x+w-r, y+h-r)), r)
    # KiCad gives the radius and the four arc centres in the plot frame.
    if name == "RoundRect" and len(args) == 9:
        return Shape(tuple((x+dx, y-dy) for dx, dy in zip(args[1::2], args[2::2])), args[0])
    raise ValueError(f"Unsupported flash {name}")


def _gerber(name, text):
    """Read the KiCad metric format. Do not infer an outline from track strokes."""
    fmt = re.search(r"%FSLAX4([56])Y4\1\*%", text)
    if not fmt or "%MOMM*%" not in text:
        raise ValueError(f"Check the units and coordinate format in {name}")
    scale = 10 ** (6 - int(fmt[1]))
    definitions = {}
    tool = pin = region = x = y = None
    component = ""
    linear = True
    for i, row in enumerate(text.splitlines(), 1):
        row = row.strip()
        if match := re.fullmatch(r"%ADD(\d+)(\w+),([^*]+)\*%", row):
            definitions[match[1]] = match[2], [int(Decimal(v) * 1_000_000) for v in match[3].split("X")]
        elif match := re.fullmatch(r"D(\d+)\*", row):
            tool = match[1]
        elif match := re.match(r"%TO\.P,([^,]*),([^,*]*)", row):
            pin = match.groups()
        elif match := re.match(r"%TO\.C,([^,*]*)", row):
            component = match[1]
        elif row in ("%TD*%", "%TD.P*%", "%TD.C*%"):
            if row != "%TD.C*%":
                pin = None
            if row != "%TD.P*%":
                component = ""
        elif row == "G36*":
            region = []
        elif row == "G37*":
            if not region or len(region) < 3:
                raise ValueError(f"Check the region in {name}")
            yield Aperture(name, i, "region", Shape(tuple(region)), pin, component=component)
            region = None
        elif row in ("G01*", "G02*", "G03*"):
            linear = row == "G01*"
        elif match := re.fullmatch(r"(?:X([+-]?\d+))?(?:Y([+-]?\d+))?(?:I[+-]?\d+J[+-]?\d+)?D0([123])\*", row):
            x = int(match[1]) * scale if match[1] else x
            y = -int(match[2]) * scale if match[2] else y
            if x is None or y is None:
                raise ValueError(f"Missing coordinates in {name}")
            if region is not None:
                if (match[3] == "1" and not linear) or (match[3] == "2" and region) or match[3] == "3":
                    raise ValueError(f"Unsupported region in {name}")
                region.append((x, y))
            elif match[3] == "3":
                if tool not in definitions:
                    raise ValueError(f"Missing aperture in {name}")
                yield Aperture(name, i, "flash", _flash(*definitions[tool], x, y), pin, component=component)
        elif row.startswith(("%LPC", "%LM", "%LR", "%LS", "%SR", "X", "Y", "G36", "G37")):
            raise ValueError(f"Unsupported command in {name} at line {i}")
    if region is not None:
        raise ValueError(f"Open region in {name}")


def _geometry(snapshot, board, cli):
    names, drills, span = _verify(snapshot, board, cli)
    files = {p.name: data.decode("utf-8-sig") for p, data in snapshot[1].items()
             if p.name in names.values() or any(p.name in group for group in drills.values())}
    layers = {layer: tuple(_gerber(name, files[name])) for layer, name in names.items()}
    holes = []
    for group in drills.values():
        for name in group:
            hits = gf._drill(Path(name), files[name], span)[3]
            for i, hit in enumerate(hits.elements(), 1):
                ends = tuple((x, -y) for x, y in (hit.start_nm, hit.end_nm))
                holes.append(Aperture(name, i, "drill", Shape(ends, hit.diameter_nm / 2),
                                      plating=hit.plating if hit.span == span else "partial"))
    layers["Drill"] = tuple(holes)
    return layers


@dataclass(frozen=True)
class Pad:
    key: str
    ref: str
    number: str
    center: Point
    layers: tuple[str, ...]
    copper: tuple[Shape, ...]
    hole: Shape | None
    plating: str

    def anchor(self, layer):
        if layer == "Drill":
            a, b = self.hole.points
            return tuple((u+v)/2 for u, v in zip(a, b))
        return self.center

    def agrees(self, layer, aperture):
        if aperture.component and aperture.component != self.ref:
            return False
        if aperture.pin and aperture.pin != (self.ref, self.number):
            return False
        if layer == "Drill":
            return (aperture.plating == self.plating and aperture.shape.radius == self.hole.radius
                    and sorted(aperture.shape.points) == sorted(self.hole.points))
        x0, y0, x1, y1 = aperture.shape.bounds
        if (x0+x1, y0+y1) != (2*self.center[0], 2*self.center[1]):
            return False
        # A pour or a via can contain a pad. The centre alone does not identify it.
        if layer.endswith(".Cu") and not aperture.pin:
            return any(shape.same_outline(aperture.shape) for shape in self.copper)
        return True


def _copper(shape):
    # Use the contact geometry. The router expands its clearance polygons.
    parts = shape["parts"]
    if len(parts) == 1 and parts[0][0] == "round":
        a, b, r = parts[0][1]
        return (Shape((a, b), r),)
    if shape["shape_kind"] == "roundrect" and len(parts) == 5 and parts[0][0] == "polys":
        return (Shape(tuple(parts[0][1][0]), parts[1][1][2]),)
    return tuple(Shape(tuple(poly)) for poly in shape["polys"])


def _pads(data):
    for i, pad in enumerate(pcb.parse_board(data.decode("utf-8-sig"))["pads"]):
        shape = pad["shape"]
        layers = [*pad["cu_layers"], *pad["mask_layers"]]
        node = pad["node"].find("layers")
        patterns = {part.value for part in node.items[1:]} if node else set()
        layers.extend(layer for layer in PASTE if layer in patterns or "*.Paste" in patterns)
        hole = None
        if shape["hole_seg"]:
            diameter, a, b = shape["hole_seg"]
            hole = Shape((a, b), diameter / 2)
            layers.append("Drill")
        yield Pad(pad["uuid"] or f"pad-{i}", pad["ref"], pad["number"], shape["shape_center_nm"],
                  tuple(layers), _copper(shape), hole,
                  "NPTH" if pad["type"] == "np_thru_hole" else "PTH")


@dataclass(frozen=True)
class Match:
    status: str
    pads: tuple[Pad, ...] = ()
    apertures: tuple[Aperture, ...] = ()


@dataclass
class Camera:
    """Map board nm to screen pixels. Each view has its own camera."""

    scale: float = 1e-5
    x: float = 0
    y: float = 0
    mirror: bool = False

    def screen(self, point):
        u, v = point
        return self.x + (-u if self.mirror else u)*self.scale, self.y + v*self.scale

    def board(self, pixel):
        if self.scale <= 0 or not math.isfinite(self.scale):
            raise ValueError("Use a positive scale")
        u, v = pixel
        return (round((self.x-u if self.mirror else u-self.x)/self.scale),
                round((v-self.y)/self.scale))


class Locator:
    def __init__(self, board, folder, cli="kicad-cli"):
        self.board, self.folder = Path(board), Path(folder)
        snapshot = _snapshot(self.board, self.folder)
        self._files = _identity(snapshot)
        self.revision = self._files[self.board]
        self._layers = _geometry(snapshot, self.board, cli)
        self.pads = tuple(_pads(snapshot[0][self.board]))
        if len({pad.key for pad in self.pads}) != len(self.pads):
            raise ValueError("Duplicate pad identity")
        self.board_camera = Camera()
        self.plot_camera = Camera()
        self._selected = None
        self._check()

    def _check(self):
        try:
            if self._files == _identity(_snapshot(self.board, self.folder)):
                return
        except OSError as exc:
            self._selected = None
            raise StalePlot(str(exc)) from exc
        self._selected = None
        raise StalePlot("The board or fabrication set changed. Open the files again.")

    @property
    def selected(self):
        self._check()
        return self._selected

    def _match(self, layer, hits):
        if not hits:
            return Match("missing")
        # Include overlaps even if the click was outside the common area.
        objects = tuple(a for a in self._layers[layer]
                        if any(a == hit or a.shape.overlaps(hit.shape) for hit in hits))
        pads = tuple(p for p in self.pads if layer in p.layers
                     and any(a.shape.contains(p.anchor(layer)) for a in objects))
        if len(objects) == 1 and len(pads) == 1 and pads[0].agrees(layer, objects[0]):
            return Match("unique", pads, objects)
        return Match("ambiguous" if pads or len(objects) > 1 else "missing", pads, objects)

    def forward(self, pad):
        self._check()
        if not any(pad is item for item in self.pads):
            raise ValueError("Select a pad on this board")
        matches = {}
        for layer in pad.layers:
            hits = [a for a in self._layers.get(layer, ()) if a.shape.contains(pad.anchor(layer))]
            matches[layer] = self._match(layer, hits)
        self._check()
        self._selected = pad
        return matches

    def reverse(self, layer, *, pixel=None, aperture=None):
        self._check()
        objects = self._layers.get(layer, ())
        if (pixel is None) == (aperture is None):
            raise ValueError("Specify one pixel or aperture")
        if pixel is not None:
            point = self.plot_camera.board(pixel)
            hits = [a for a in objects if a.shape.contains(point)]
        else:
            hits = [a for a in objects if a is aperture]
        match = self._match(layer, hits)
        self._check()
        if match.status == "unique":
            self._selected = match.pads[0]
        return match

    def pick_board(self, pixel):
        self._check()
        point = self.board_camera.board(pixel)
        pads = tuple(p for p in self.pads if any(s.contains(point) for s in p.copper))
        self._check()
        if len(pads) == 1:
            self._selected = pads[0]
            return Match("unique", pads)
        return Match("ambiguous" if pads else "missing", pads)


def _draw(canvas, camera, shape, color):
    points = [camera.screen(point) for point in shape.points]
    width = max(1, 2 * shape.radius * camera.scale)
    if len(points) == 1 or (len(points) == 2 and points[0] == points[1]):
        x, y = points[0]
        r = width / 2
        canvas.create_oval(x-r, y-r, x+r, y+r, fill=color, outline="")
    elif len(points) == 2:
        canvas.create_line(*points, width=width, capstyle="round", fill=color)
    else:
        canvas.create_polygon(*points, fill=color, outline=color, width=width, joinstyle="round")


def _label(pad):
    return f"{pad.ref}.{pad.number} ({pad.key})"


class View:
    """Show the board pads on the left and the selected plot on the right."""

    def __init__(self, root, locator):
        import tkinter as tk

        self.locator = locator
        self.layer = tk.StringVar(root, "F.Cu")
        self.message = tk.StringVar(root, "Select a pad or an aperture.")
        self.matches = {}
        self.views = []
        tk.Label(root, text="Board pads").grid(row=0, column=0)
        layers = sorted(set(locator._layers) | set(PASTE))
        tk.OptionMenu(root, self.layer, *layers, command=lambda _: self.refresh()).grid(row=0, column=1)
        for i, camera in enumerate((locator.board_camera, locator.plot_camera)):
            canvas = tk.Canvas(root, width=480, height=430, background="#15212d")
            canvas.grid(row=1, column=i, sticky="nsew")
            root.columnconfigure(i, weight=1)
            self.views.append((canvas, camera))
            if locator.pads:
                xs, ys = zip(*(pad.center for pad in locator.pads))
                camera.scale = min(420/max(max(xs)-min(xs), 5e6), 370/max(max(ys)-min(ys), 5e6))
                camera.x = 240 - (min(xs)+max(xs))*camera.scale/2
                camera.y = 215 - (min(ys)+max(ys))*camera.scale/2
            tk.Button(root, text="Mirror", command=lambda n=i: self.mirror(n)).grid(row=2, column=i)
            canvas.bind("<Button-1>", lambda e, n=i: self.pick(n, (e.x, e.y)))
            canvas.bind("<Button-3>", self.start)
            canvas.bind("<B3-Motion>", lambda e, n=i: self.pan(n, e))
            canvas.bind("<MouseWheel>", lambda e, n=i: self.zoom(n, e, e.delta > 0))
            canvas.bind("<Button-4>", lambda e, n=i: self.zoom(n, e, True))
            canvas.bind("<Button-5>", lambda e, n=i: self.zoom(n, e, False))
        root.rowconfigure(1, weight=1)
        tk.Label(root, textvariable=self.message, wraplength=940).grid(row=3, columnspan=2)
        self.refresh()

    def start(self, event):
        self.last = event.x, event.y

    def pan(self, n, event):
        camera = self.views[n][1]
        camera.x += event.x - self.last[0]
        camera.y += event.y - self.last[1]
        self.start(event)
        self.refresh()

    def zoom(self, n, event, increase):
        camera = self.views[n][1]
        factor = 1.25 if increase else 0.8
        camera.scale *= factor
        camera.x = event.x + (camera.x-event.x)*factor
        camera.y = event.y + (camera.y-event.y)*factor
        self.refresh()

    def mirror(self, n):
        canvas, camera = self.views[n]
        camera.mirror = not camera.mirror
        camera.x = canvas.winfo_width() - camera.x
        self.refresh()

    def pick(self, n, pixel):
        try:
            hit = (self.locator.reverse(self.layer.get(), pixel=pixel) if n
                   else self.locator.pick_board(pixel))
            if hit.status == "unique":
                self.matches = self.locator.forward(hit.pads[0])
                rows = [_label(hit.pads[0])]
                for layer, match in self.matches.items():
                    features = ", ".join(f"{a.kind} {a.file} #{a.index}" for a in match.apertures)
                    candidates = ", ".join(map(_label, match.pads)) if match.status == "ambiguous" else ""
                    rows.append(f"{layer}  {match.status}  {features}  {candidates}")
                self.message.set("\n".join(rows))
            else:
                self.message.set("  ".join([hit.status, *map(_label, hit.pads)]))
        except StalePlot as exc:
            self.message.set(str(exc))
        self.refresh()

    def refresh(self):
        for canvas, _ in self.views:
            canvas.delete("all")
        try:
            selected = self.locator.selected
        except StalePlot as exc:
            self.matches.clear()
            self.message.set(str(exc))
            return
        for pad in self.locator.pads:
            for shape in pad.copper:
                _draw(*self.views[0], shape, "#ffc752" if pad == selected else "#54bfaf")
        layer = self.layer.get()
        match = self.matches.get(layer, Match("missing"))
        for a in self.locator._layers.get(layer, ()):
            color = "#54bfaf"
            if a in match.apertures:
                color = "#ffc752" if match.status == "unique" else "#ff867d"
            _draw(*self.views[1], a.shape, color)


def main(argv=None):
    import tkinter as tk

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", type=Path)
    parser.add_argument("folder", type=Path)
    args = parser.parse_args(argv)
    try:
        locator = Locator(args.board, args.folder)
    except (ValueError, OSError, RuntimeError) as exc:
        parser.error(str(exc))
    root = tk.Tk()
    root.title(f"Pad locator | {args.board.name} | {locator.revision[:12]}")
    View(root, locator)
    root.mainloop()


if __name__ == "__main__":
    main()
