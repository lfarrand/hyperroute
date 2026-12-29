# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Read the manufacturing subset of a native board. Coordinates are integer nm, Y up."""
from dataclasses import dataclass
from pathlib import Path
import re

from kicad_noswig import parse_sexpr


def check(ok, record):
    if not ok:
        raise ValueError(f"ipc2581.feature_lost: {record}")


def nm(text):
    match = re.fullmatch(r"(-?)(\d{1,7})(?:\.(\d{1,6})0*)?", text)
    check(match, f"dimension {text!r}")
    sign, whole, fraction = match.groups()
    return (-1 if sign else 1) * (int(whole) * 10**6 + int((fraction or "").ljust(6, "0")))


def mm(n):
    return ("-" if n < 0 else "") + f"{abs(n)//10**6}.{abs(n)%10**6:06}".rstrip("0").rstrip(".")


def need(node, key):
    found = node.find_all(key)
    check(len(found) == 1, f"{node.head} requires one {key}")
    return found[0]


def value(node, key, default=None):
    if default is not None and not node.find(key):
        return default
    return need(node, key).atom(1)


def point(node):
    return nm(node.atom(1)), -nm(node.atom(2))


def pose(node):
    at = need(node, "at")
    check(len(at.items) in (3, 4), "pose")
    angle = nm(at.atom(3, "0")) % 360000000
    check(angle % 90000000 == 0, "component or pad angle")
    return point(at), angle // 1000000


def token(s):
    check(re.fullmatch(r"[-a-zA-Z0-9_.+]+", s), f"identifier {s!r}")
    return s


def fields(node, allowed):
    for child in node.items[1:]:
        if child.is_list:
            check(child.head in allowed.split(), f"{node.head}/{child.head}")


@dataclass(frozen=True)
class Layer:
    name: str
    kind: str
    thickness: int
    material: str
    er: str = ""
    loss: str = ""


@dataclass(frozen=True)
class Edge:
    start: tuple
    end: tuple
    center: tuple = ()
    cw: bool = False


def edge(node):
    a, b = (point(need(node, key)) for key in ("start", "end"))
    check(a != b, node.head)
    if not node.head.endswith("arc"):
        return Edge(a, b)
    m = point(need(node, "mid"))
    x, y = m[0]-a[0], m[1]-a[1]
    u, v = b[0]-a[0], b[1]-a[1]
    det = 2*(x*v-y*u)
    i, j = x*x+y*y, u*u+v*v
    cx, cy = v*i-y*j, x*j-u*i
    check(det and not cx % det and not cy % det, "arc centre off nm grid")
    return Edge(a, b, (a[0]+cx//det, a[1]+cy//det), det < 0)


def profile(board):
    edges = []
    for node in board.items:
        if not node.head.startswith("gr_"):
            continue
        check(value(node, "layer") == "Edge.Cuts", node.head)
        if node.head == "gr_rect":
            x, y = point(need(node, "start"))
            u, v = point(need(node, "end"))
            corners = [(x, y), (u, y), (u, v), (x, v)]
            edges.extend(Edge(a, b) for a, b in zip(corners, corners[1:] + corners[:1]))
        else:
            check(node.head in ("gr_line", "gr_arc"), node.head)
            edges.append(edge(node))
    check(edges and len(edges) <= 4096, "board profile")
    ordered = [edges.pop(0)]
    while edges:
        last = ordered[-1].end
        nxt = next((e for e in edges if last in (e.start, e.end)), None)
        check(nxt, "disconnected outline or cutout")
        edges.remove(nxt)
        ordered.append(nxt if nxt.start == last else Edge(last, nxt.start, nxt.center, bool(nxt.center and not nxt.cw)))
    check(ordered[-1].end == ordered[0].start, "open outline")
    return tuple(ordered)


@dataclass(frozen=True)
class Part:
    ref: str
    package: str
    layer: str
    xy: tuple
    angle: int
    fitted: bool
    properties: tuple


@dataclass(frozen=True)
class Land:
    ref: str
    pin: str
    net: str
    xy: tuple
    local: tuple
    angle: int
    layers: tuple
    shape: str
    size: tuple
    drill: int
    plating: str
    back: tuple


@dataclass
class Board:
    layers: list
    nets: list
    profile: tuple
    intent: dict
    parts: list
    lands: list
    tracks: list
    zones: list

    def drills(self):
        for index, pad in enumerate(self.lands):
            if pad.drill:
                cu = [l for l in pad.layers if l.endswith(".Cu")]
                yield index, pad, (pad.plating, cu[0], cu[-1]), pad.drill
                for size, start, end in pad.back:
                    yield index, pad, ("BACKDRILL", start, end), size


def read_board(path):
    path = Path(path)
    check(path.stat().st_size <= 16_000_000, "board size")
    roots = parse_sexpr(path.read_text(encoding="utf-8"))
    check(len(roots) == 1 and roots[0].head == "kicad_pcb", "native board")
    board = roots[0]
    fields(board, "version generator generator_version general paper layers setup property net "
           "footprint segment arc via zone gr_line gr_arc gr_rect title_block uuid embedded_fonts")
    setup = need(board, "setup")
    fields(setup, "stackup pad_to_mask_clearance solder_paste_clearance solder_paste_ratio "
           "pad_to_paste_clearance pcbplotparams aux_axis_origin grid_origin")
    for key in ("pad_to_mask_clearance", "solder_paste_clearance", "solder_paste_ratio", "pad_to_paste_clearance"):
        check(nm(value(setup, key, "0")) == 0, key)
    stack = need(setup, "stackup")
    fields(stack, "layer copper_finish dielectric_constraints")
    layers = []
    for layer in stack.find_all("layer"):
        fields(layer, "type thickness material epsilon_r loss_tangent")
        name, kind = layer.atom(1), value(layer, "type")
        if kind in ("prepreg", "core"):
            name = name.replace(" ", "_").upper()
            function = "DIELPREG" if kind == "prepreg" else "DIELCORE"
        elif name.endswith(".Cu") and kind == "copper":
            function = "CONDUCTOR"
        elif name in ("F.Mask", "B.Mask"):
            function = "SOLDERMASK"
        elif name in ("F.Paste", "B.Paste"):
            check(nm(value(layer, "thickness", "0")) == 0 and not layer.find("material"), name)
            continue
        else:
            check(False, f"stack layer {name}")
        material = value(layer, "material", "Copper" if function == "CONDUCTOR" else "")
        thickness = nm(value(layer, "thickness"))
        check(thickness > 0 and material, f"stack layer {name}")
        layers.append(Layer(token(name), function, thickness, material,
                            value(layer, "epsilon_r", ""), value(layer, "loss_tangent", "")))
    names = [l.name for l in layers]
    copper = [n for n in names if n.endswith(".Cu")]
    declared = [l.atom(1) for l in need(board, "layers").items[1:]]
    check(copper == [n for n in declared if n.endswith(".Cu")] and copper and
          copper[0] == "F.Cu" and copper[-1] == "B.Cu" and len(names) == len(set(names)), "stack order")
    check([l.kind for l in layers if l.kind != "SOLDERMASK"][::2] == ["CONDUCTOR"]*len(copper)
          and len(layers) == 2*len(copper)+1 and names[0] == "F.Mask" and names[-1] == "B.Mask", "stack plies")
    for name in ("F.Paste", "B.Paste"):
        if name in declared:
            layers.insert(0 if name == "F.Paste" else len(layers), Layer(name, "SOLDERPASTE", 0, "Paste"))
    nets = {"0": ""}
    for row in board.find_all("net"):
        key, name = row.atom(1), row.atom(2)
        if key == "0" and not name:
            continue
        check(key not in nets and name not in nets.values(), f"net {key}")
        nets[key] = token(name)

    def net(node):
        item = node.find("net")
        if not item:
            return ""
        key = item.atom(1)
        name = nets.get(key, key) if not item.items[1].quoted else key
        check(name in nets.values() and item.atom(2, name) == name, f"net {key}")
        return name

    intent = {"ImpedanceControlled": value(stack, "dielectric_constraints", "no"),
              "Finish": value(stack, "copper_finish", "")}
    for row in board.find_all("property"):
        check(row.atom(1) not in intent and not row.atom(1).startswith("Net_"), "board property")
        intent[row.atom(1)] = row.atom(2)
    result = Board(layers, list(nets.values()), profile(board), intent, [], [], [], [])

    def backdrills(node, drill, span):
        cuts = []
        for cut in node.find_all("backdrill"):
            fields(cut, "size layers")
            size = nm(value(cut, "size"))
            ends = need(cut, "layers")
            a, b = ends.atom(1), ends.atom(2)
            check(len(ends.items) == 3 and size > drill > 0 and a in (span[0], span[-1]) and b in span[1:-1], "backdrill")
            cuts.append((size, a, b))
        return tuple(cuts)

    for fp in board.find_all("footprint"):
        fields(fp, "layer at pad property attr uuid locked descr tags path model sheetname sheetfile embedded_fonts")
        props = {p.atom(1): p.atom(2) for p in fp.find_all("property")}
        check("Package" not in props and len(props) == len(fp.find_all("property")), "duplicate attribute")
        ref = token(props.pop("Reference", ""))
        side = value(fp, "layer")
        check(side in ("F.Cu", "B.Cu") and ref not in [p.ref for p in result.parts], ref)
        xy, angle = pose(fp)
        attrs = {item.value for item in fp.find("attr").items[1:]} if fp.find("attr") else set()
        check(attrs <= {"smd", "through_hole", "dnp"}, f"{ref} variant")
        result.parts.append(Part(ref, fp.atom(1), side, xy, angle, "dnp" not in attrs, tuple(sorted(props.items()))))
        pins = set()
        for i, pad in enumerate(fp.find_all("pad")):
            fields(pad, "at size drill layers net uuid backdrill")
            kind, shape = pad.atom(2), pad.atom(3)
            pin = token(pad.atom(1) or (f"NPTH{i}" if kind == "np_thru_hole" else ""))
            check(pin not in pins and kind in ("thru_hole", "np_thru_hole", "smd"), f"{ref}.{pin}")
            pins.add(pin)
            local, rotation = pose(pad)
            x, y = local
            for _ in range(angle // 90):
                x, y = -y, x
            pos = xy[0]+x, xy[1]+y
            size = tuple(nm(need(pad, "size").atom(j)) for j in (1, 2))
            check(min(size) > 0 and (shape == "rect" or shape == "circle" and size[0] == size[1]), f"{ref}.{pin} shape")
            wanted = [s.value for s in need(pad, "layers").items[1:]]
            planes = tuple(l.name for l in layers if l.name in wanted or
                           (l.name.endswith((".Cu", ".Mask", ".Paste")) and "*."+l.name.split(".")[-1] in wanted))
            check(all(n in planes or n in ("*.Cu", "*.Mask") for n in wanted), f"{ref}.{pin} layers")
            span = [l for l in planes if l in copper]
            check(span == ([side] if kind == "smd" else copper), f"{ref}.{pin} span")
            drill = nm(value(pad, "drill", "0"))
            check((not pad.find("drill") if kind == "smd" else
                   len(pad.find("drill").items) == 2 and 0 < drill <= min(size)), f"{ref}.{pin} drill")
            plating = {"np_thru_hole": "NONPLATED", "thru_hole": "PLATED", "smd": ""}[kind]
            check(plating != "NONPLATED" or (not net(pad) and size == (drill, drill)), "NPTH copper")
            result.lands.append(Land(ref, pin, net(pad), pos, local, rotation, planes, shape, size,
                                     drill, plating, backdrills(pad, drill, span)))
        check(pins, f"{ref} has no pins")

    for via in board.find_all("via"):
        fields(via, "at size drill layers net uuid locked backdrill")
        check(len(need(via, "at").items) == 3, "via location")
        ends = need(via, "layers")
        a, b = ends.atom(1), ends.atom(2)
        check(len(ends.items) == 3 and a in copper and b in copper and copper.index(a) < copper.index(b), "via span")
        span = tuple(copper[copper.index(a):copper.index(b)+1])
        size, drill = nm(value(via, "size")), nm(value(via, "drill"))
        check(0 < drill < size, "via diameter")
        result.lands.append(Land("", "", net(via), point(need(via, "at")), (), 0, span, "circle",
                                 (size, size), drill, "VIA", backdrills(via, drill, span)))
    for kind in ("segment", "arc"):
        for seg in board.find_all(kind):
            fields(seg, "start mid end layer width net uuid locked")
            layer, width = value(seg, "layer"), nm(value(seg, "width"))
            check(layer in copper and width > 0, "track layer or width")
            result.tracks.append((layer, net(seg), edge(seg), width))
    for zone in board.find_all("zone"):
        fields(zone, "net net_name layer layers priority hatch connect_pads min_thickness fill polygon filled_polygon uuid")
        check(zone.find_all("filled_polygon") and not zone.find("keepout"), "unfilled zone or keepout")
        selected = (zone.find("layer") or zone.find("layers"))
        check(selected and {l.value for l in selected.items[1:]} ==
              {value(poly, "layer") for poly in zone.find_all("filled_polygon")}, "zone layer")
        for poly in zone.find_all("filled_polygon"):
            fields(poly, "layer pts")
            points = need(poly, "pts")
            fields(points, "xy")
            ring = tuple(point(v) for v in points.find_all("xy"))
            layer = value(poly, "layer")
            check(layer in copper and len(ring) >= 3, "zone fill")
            result.zones.append((layer, net(zone), ring))
    check(all(len(s) <= 1024 and all(ord(c) >= 32 for c in s)
              for pair in list(intent.items()) + [kv for part in result.parts for kv in part.properties]
              for s in pair), "control character or long property")
    check(all(len(s) <= 1024 and all(ord(c) >= 32 for c in s)
              for s in [p.package for p in result.parts] + [l.material for l in layers]), "invalid material or package")
    return result
