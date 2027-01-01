#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run tscircuit's autorouter (@tscircuit/capacity-autorouter) on a Specctra DSN.

Offline board conversion:
  python3 tools/tscircuit_bridge.py --circuit-json-in FILE.json --pcb-out BOARD.kicad_pcb [--report LOSS.json]
  python3 tools/tscircuit_bridge.py --pcb-in BOARD.kicad_pcb --circuit-json-out FILE.json [--report LOSS.json]

Autorouter usage:
  python3 tools/tscircuit_bridge.py route BOARD.dsn BOARD.ses --autorouter DIR [--time-limit S]

tscircuit's router reads and writes its own SimpleRouteJson, not Specctra files, so this bridge
stands in for the DSN front end the other routers have:

  1. `dsn_to_srj` turns the DSN into SimpleRouteJson: every pad and keepout as a rectangle on
     its layers (the bounding box of the shape, so an oval or rotated pad is a little larger
     than it is), every net with two or more pads as a connection, the design's default width
     and clearance, and the via of the DSN's structure.
  2. `tools/tscircuit_run.mjs` runs the router's default pipeline on it under Node, in DIR (an
     npm install of the package), until it is solved, fails, or the time limit passes.
  3. `traces_to_ses` writes the routed traces as a Specctra session.

What the bridge does not carry, because SimpleRouteJson has no place for it: net-class
clearances (one clearance for the board), pad shapes other than rectangles, and copper already
on the board. KiCad's DRC scores the result like any other router's, so a rule the router was
not told is a violation it is charged with; read its row with that in mind
(docs/OTHER_ROUTERS.md).
"""
import argparse
import json
import math
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from kicad_roundtrip import run_hidden  # noqa: E402
from session_copper import tree  # noqa: E402

# The session is always written in tenths of a micrometre, whatever unit and resolution the DSN
# was in: the router answers in millimetres, and KiCad reads the session's own resolution.
SES_RESOLUTION = 10

UNIT_UM = {"um": 1.0, "mm": 1000.0, "mil": 25.4, "inch": 25400.0, "cm": 10000.0}


def children(node, name):
    return [c for c in node if isinstance(c, list) and c and c[0] == name]


def child(node, name):
    found = children(node, name)
    return found[0] if found else None


def numbers(items):
    """The leading run of numbers in `items` (a shape's coordinates end at its first list)."""
    out = []
    for it in items:
        try:
            out.append(float(it))
        except (TypeError, ValueError):
            break
    return out


def srj_layers(count):
    """tscircuit's layer names for a stack of `count` copper layers, top first."""
    if count <= 1:
        return ["top"]
    return ["top"] + ["inner%d" % i for i in range(1, count - 1)] + ["bottom"]


def shape_box(shape):
    """(layer, x0, y0, x1, y1) of a DSN shape in its own coordinates, or None for a shape
    this bridge does not know."""
    kind, layer = shape[0], shape[1] if len(shape) > 1 else None
    v = numbers(shape[2:])
    if kind == "circle" and v:
        r = v[0] / 2
        cx, cy = (v[1], v[2]) if len(v) >= 3 else (0.0, 0.0)
        return layer, cx - r, cy - r, cx + r, cy + r
    if kind == "rect" and len(v) >= 4:
        return layer, min(v[0], v[2]), min(v[1], v[3]), max(v[0], v[2]), max(v[1], v[3])
    if kind in ("polygon", "path") and len(v) >= 3:
        half = v[0] / 2
        xs, ys = v[1::2], v[2::2]
        n = min(len(xs), len(ys))
        if n == 0:
            return None
        return layer, min(xs[:n]) - half, min(ys[:n]) - half, max(xs[:n]) + half, max(ys[:n]) + half
    return None


def place_point(x, y, rot_deg, mirror, ox, oy):
    """A footprint point on the board: mirrored in x for the back side, turned, then moved
    (the order src/dsn_reader.cpp applies)."""
    if mirror:
        x = -x
    a = math.radians(rot_deg)
    return ox + x * math.cos(a) - y * math.sin(a), oy + x * math.sin(a) + y * math.cos(a)


def placed_box(box, pin, place):
    """The board-space bounding box of a padstack shape's box, through the pin's own turn and
    the footprint's placement."""
    _, x0, y0, x1, y1 = box
    px, py, prot = pin
    ox, oy, rot, mirror = place
    xs, ys = [], []
    for cx, cy in ((x0, y0), (x1, y0), (x1, y1), (x0, y1)):
        lx, ly = place_point(cx, cy, prot, False, px, py)
        bx, by = place_point(lx, ly, rot, mirror, ox, oy)
        xs.append(bx)
        ys.append(by)
    return min(xs), min(ys), max(xs), max(ys)


def read_dsn(text):
    """What the bridge needs of a DSN, in micrometres: layers, boundary, rules, via, pads by
    reference and pin, keepouts and nets."""
    # (string_quote ") names the quote character with a lone quote, which no tokenizer survives.
    text = re.sub(r'\(string_quote\s+"\)', "", text)
    roots = [n for n in tree(text) if isinstance(n, list) and n and n[0] in ("pcb", "PCB")]
    if not roots:
        raise ValueError("not a Specctra DSN: no (pcb ...)")
    pcb = roots[0]
    res = child(pcb, "resolution")
    unit = (child(pcb, "unit") or [None, res[1] if res else "um"])[1]
    if unit not in UNIT_UM:
        raise ValueError("unknown unit '%s'" % unit)
    k = UNIT_UM[unit]
    structure = child(pcb, "structure") or []
    layers = [layer[1] for layer in children(structure, "layer")]
    if not layers:
        raise ValueError("the DSN names no copper layer")

    def on_layers(name, mirror=False):
        idx = list(range(len(layers))) if name in ("signal", "pcb", None) else (
            [layers.index(name)] if name in layers else [])
        return sorted(len(layers) - 1 - i for i in idx) if mirror else idx

    outline = []
    for b in children(structure, "boundary"):
        for item in b[1:]:
            if isinstance(item, list) and item[0] in ("path", "polygon"):
                v = numbers(item[3:])
                pts = [(v[i] * k, v[i + 1] * k) for i in range(0, len(v) - 1, 2)]
                if len(pts) >= 3 and not outline:
                    outline = pts
            elif isinstance(item, list) and item[0] == "rect" and not outline:
                v = numbers(item[2:])
                if len(v) >= 4:
                    outline = [(v[0] * k, v[1] * k), (v[2] * k, v[1] * k), (v[2] * k, v[3] * k), (v[0] * k, v[3] * k)]
    rule = child(structure, "rule") or []
    width = (numbers((child(rule, "width") or [0, 250 / k])[1:]) or [250 / k])[0] * k
    clear = [numbers(c[1:])[0] * k for c in children(rule, "clearance") if len(c) == 2 and numbers(c[1:])]
    clearance = clear[0] if clear else 200.0

    library = child(pcb, "library") or []
    padstacks = {}
    for p in children(library, "padstack"):
        boxes = []
        for s in children(p, "shape"):
            box = shape_box(s[1]) if len(s) > 1 and isinstance(s[1], list) else None
            if box:
                boxes.append((box[0],) + tuple(c * k for c in box[1:]))
        padstacks[p[1]] = boxes
    via_node = child(structure, "via")
    via_name = next((a for a in (via_node or [])[1:] if isinstance(a, str)), None)
    via_boxes = padstacks.get(via_name, [])
    via_pad = max((b[3] - b[1] for b in via_boxes), default=600.0)
    m = re.search(r":(\d+(?:\.\d+)?)_um", via_name or "")
    via_hole = float(m.group(1)) if m else via_pad * 0.5

    keepouts = []  # (layer indexes, x0, y0, x1, y1)

    def add_keepouts(node, place=None):
        for name in ("keepout", "via_keepout", "wire_keepout"):
            if name == "via_keepout":
                continue  # tracks may cross it; SimpleRouteJson has no via-only obstacle
            for ko in children(node, name):
                for s in ko[1:]:
                    box = shape_box(s) if isinstance(s, list) else None
                    if not box:
                        continue
                    scaled = (box[0],) + tuple(c * k for c in box[1:])
                    if place:
                        idx = on_layers(box[0], place[3])
                        x0, y0, x1, y1 = placed_box(scaled, (0.0, 0.0, 0.0), place)
                    else:
                        idx, (x0, y0, x1, y1) = on_layers(box[0]), scaled[1:]
                    if idx:
                        keepouts.append((idx, x0, y0, x1, y1))

    add_keepouts(structure)
    images = {}
    for img in children(library, "image"):
        pins = []
        for pin in children(img, "pin"):
            rot = (numbers((child(pin, "rotate") or [0, 0])[1:]) or [0.0])[0]
            atoms = [a for a in pin[1:] if isinstance(a, str)]
            if len(atoms) >= 4:
                pins.append((atoms[0], atoms[1], float(atoms[2]) * k, float(atoms[3]) * k, rot))
        images[img[1]] = (pins, img)

    pads = {}  # "REF-PIN" -> {"x", "y", "layers", "boxes": [(layer index, x0, y0, x1, y1)]}
    for comp in children(child(pcb, "placement") or [], "component"):
        if comp[1] not in images:
            continue
        pins, img = images[comp[1]]
        for pl in children(comp, "place"):
            atoms = [a for a in pl[1:] if isinstance(a, str)]
            if len(atoms) < 3:
                continue
            place = (float(atoms[1]) * k, float(atoms[2]) * k, float(atoms[4]) if len(atoms) > 4 else 0.0,
                     len(atoms) > 3 and atoms[3] == "back")
            for stack, pin_id, px, py, prot in pins:
                x, y = place_point(px, py, place[2], place[3], place[0], place[1])
                pad = {"x": x, "y": y, "layers": set(), "boxes": []}
                for box in padstacks.get(stack, []):
                    for li in on_layers(box[0], place[3]):
                        pad["layers"].add(li)
                        pad["boxes"].append((li,) + placed_box(box, (px, py, prot), place))
                pads["%s-%s" % (atoms[0], pin_id)] = pad
            add_keepouts(img, place)

    network = child(pcb, "network") or []
    nets = {}
    for net in children(network, "net"):
        pins_node = child(net, "pins")
        nets[net[1]] = [p for p in (pins_node or [])[1:] if isinstance(p, str)]
    # KiCad writes a footprint's further pads of one number as N@1, N@2, ... and may name only N
    # in the net: they are the same terminal's copper (resolve_pin in src/dsn_reader.cpp).
    named = {pin for pins in nets.values() for pin in pins}
    for net, pins in nets.items():
        for alias in sorted(k for k in pads if "@" in k and k not in named and k.rsplit("@", 1)[0] in pins
                            and k.rsplit("@", 1)[1].isdigit()):
            pins.append(alias)
    widths = {}
    for cls in children(network, "class"):
        w = child(child(cls, "rule") or [], "width")
        if w and numbers(w[1:]):
            for name in cls[2:]:  # cls[1] is the class's own name, not a net
                if isinstance(name, str):
                    widths[name] = numbers(w[1:])[0] * k
    # A via drawn on "signal" is on every copper layer (src/dsn_reader.cpp does the same).
    via_shapes = [(layers[i], b[3] - b[1]) for b in via_boxes for i in on_layers(b[0])]
    return {"layers": layers, "outline": outline, "width": width, "clearance": clearance, "via": via_name,
            "via_shapes": via_shapes,
            "via_pad": via_pad, "via_hole": via_hole, "pads": pads, "keepouts": keepouts, "nets": nets,
            "widths": widths, "resolution": float(res[2]) if res and len(res) > 2 else 10.0}


def dsn_to_srj(text):
    """(SimpleRouteJson, board): the DSN as tscircuit's router takes it, in millimetres, and
    what `traces_to_ses` needs to write its answer back."""
    board = read_dsn(text)
    names = srj_layers(len(board["layers"]))
    mm = 0.001
    net_of = {pin: net for net, pins in board["nets"].items() for pin in pins}
    obstacles, xs, ys = [], [], []

    def rect(layer_idx, x0, y0, x1, y1, connected):
        if x1 - x0 <= 0 or y1 - y0 <= 0:
            return
        obstacles.append({"type": "rect", "layers": [names[i] for i in layer_idx],
                          "center": {"x": (x0 + x1) / 2 * mm, "y": (y0 + y1) / 2 * mm},
                          "width": (x1 - x0) * mm, "height": (y1 - y0) * mm, "connectedTo": connected})
        xs.extend((x0, x1))
        ys.extend((y0, y1))

    for ref, pad in sorted(board["pads"].items()):
        connected = [net_of[ref]] if ref in net_of else []
        for li, x0, y0, x1, y1 in pad["boxes"]:
            rect([li], x0, y0, x1, y1, connected)
    for idx, x0, y0, x1, y1 in board["keepouts"]:
        rect(idx, x0, y0, x1, y1, [])
    connections = []
    for net, pins in board["nets"].items():
        points = []
        for pin in pins:
            pad = board["pads"].get(pin)
            if not pad or not pad["layers"]:
                continue
            point = {"x": pad["x"] * mm, "y": pad["y"] * mm, "pointId": pin}
            on = [names[i] for i in sorted(pad["layers"])]
            if len(on) == 1:
                point["layer"] = on[0]
            else:
                point["layers"] = on
            points.append(point)
        if len(points) >= 2:
            w = board["widths"].get(net, board["width"]) * mm
            connections.append({"name": net, "pointsToConnect": points, "nominalTraceWidth": w})
    if board["outline"]:
        xs = [p[0] for p in board["outline"]]
        ys = [p[1] for p in board["outline"]]
    if not xs:
        raise ValueError("the DSN has no boundary and no pad to bound the board by")
    srj = {"layerCount": len(names), "minTraceWidth": board["width"] * mm,
           "nominalTraceWidth": board["width"] * mm, "defaultObstacleMargin": board["clearance"] * mm,
           "minTraceToPadEdgeClearance": board["clearance"] * mm, "minBoardEdgeClearance": board["clearance"] * mm,
           "minViaPadDiameter": board["via_pad"] * mm, "minViaHoleDiameter": board["via_hole"] * mm,
           "obstacles": obstacles, "connections": connections,
           "bounds": {"minX": min(xs) * mm, "maxX": max(xs) * mm, "minY": min(ys) * mm, "maxY": max(ys) * mm}}
    if board["outline"]:
        srj["outline"] = [{"x": x * mm, "y": y * mm} for x, y in board["outline"]]
    return srj, board


def net_of_trace(name, nets):
    """The net a routed trace belongs to: the router names a trace after its connection, at
    times with a suffix of its own."""
    if name in nets:
        return name
    # A suffix starts with something that is not a letter or digit ("_mst0"): "A2" is not net "A".
    best = [n for n in nets if n and name.startswith(n) and not name[len(n)].isalnum()]
    return max(best, key=len) if best else None


def quote(name):
    return '"%s"' % name if re.search(r'[\s()"]', name) or name == "" else name


def traces_to_ses(board, traces, name="board"):
    """A Specctra session of the router's traces. A trace of an unknown net, or on an unknown
    layer, is left out and counted; returns (text, {"wires", "vias", "dropped"})."""
    names = srj_layers(len(board["layers"]))
    layer_of = dict(zip(names, board["layers"]))
    scale = 1000.0 * SES_RESOLUTION  # millimetres to the session's units

    def at(v):
        return str(int(round(v * scale)))

    by_net, counts = {}, {"wires": 0, "vias": 0, "dropped": 0}
    for trace in traces or []:
        net = net_of_trace(str(trace.get("connection_name", "")), board["nets"])
        if net is None:
            counts["dropped"] += 1
            continue
        out = by_net.setdefault(net, [])
        run = None  # [layer, width, [points]]

        def flush():
            nonlocal run
            if run and len(run[2]) >= 2:
                out.append("        (wire (path %s %s  %s))" % (
                    quote(run[0]), at(run[1]), "  ".join("%s %s" % (at(x), at(y)) for x, y in run[2])))
                counts["wires"] += 1
            run = None

        for p in trace.get("route", []):
            kind = p.get("route_type")
            if kind == "wire" and p.get("layer") in layer_of:
                layer = layer_of[p["layer"]]
                width = p.get("width") or board["width"] / 1000.0
                if run and (run[0] != layer or abs(run[1] - width) > 1e-9):
                    last, same_layer = run[2][-1], run[0] == layer
                    flush()
                    run = [layer, width, [last]] if same_layer else None  # a new width carries on from the point
                if run is None:
                    run = [layer, width, []]
                if not run[2] or run[2][-1] != (p["x"], p["y"]):
                    run[2].append((p["x"], p["y"]))
            elif kind == "via" and board["via"]:
                flush()
                out.append("        (via %s %s %s)" % (quote(board["via"]), at(p["x"]), at(p["y"])))
                counts["vias"] += 1
            else:
                flush()
                if kind not in ("wire", "via"):
                    counts["dropped"] += 1
        flush()
    lines = ["(session %s" % quote(name + ".ses"), "  (base_design %s)" % quote(name + ".dsn"), "  (routes",
             "    (resolution um %d)" % SES_RESOLUTION, "    (parser", '      (host_cad "tscircuit")',
             '      (host_version "bridge")', "    )", "    (library_out"]
    if counts["vias"]:  # KiCad wants the padstack of every via the session places
        lines.append("      (padstack %s" % quote(board["via"]))
        lines += ["        (shape (circle %s %s 0 0))" % (quote(layer), at(d / 1000.0)) for layer, d in board["via_shapes"]]
        lines += ["        (attach off)", "      )"]
    lines += ["    )", "    (network_out"]
    for net, items in by_net.items():
        if items:
            lines += ["      (net %s" % quote(net)] + items + ["      )"]
    lines += ["    )", "  )", ")"]
    return "\n".join(lines) + "\n", counts


def route(dsn_path, ses_path, autorouter, time_limit, node="node", runner=run_hidden):
    with open(dsn_path, encoding="utf-8") as f:
        srj, board = dsn_to_srj(f.read())
    with tempfile.TemporaryDirectory() as d:
        srj_path, out_path = os.path.join(d, "srj.json"), os.path.join(d, "out.json")
        with open(srj_path, "w", encoding="utf-8") as f:
            json.dump(srj, f)
        cmd = [node, os.path.join(HERE, "tscircuit_run.mjs"), os.path.abspath(autorouter), srj_path, out_path,
               "%g" % max(0.0, float(time_limit))]  # 0: no limit
        done = runner(cmd, cwd=os.path.abspath(autorouter))
        result = {}
        if os.path.exists(out_path):
            with open(out_path, encoding="utf-8") as f:
                result = json.load(f)
    text, counts = traces_to_ses(board, result.get("traces"), os.path.splitext(os.path.basename(dsn_path))[0])
    with open(ses_path, "w", encoding="utf-8") as f:
        f.write(text)
    print("tscircuit: %d connections, %d obstacles; solved %s, failed %s%s; %d wires, %d vias, %d dropped" % (
        len(srj["connections"]), len(srj["obstacles"]), result.get("solved"), result.get("failed"),
        (" (%s)" % str(result.get("error"))[:200]) if result.get("error") else "",
        counts["wires"], counts["vias"], counts["dropped"]), file=sys.stderr)
    return 0 if getattr(done, "returncode", 1) == 0 and result.get("solved") else 2


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if argv[:1] != ["route"] and any(a in ("--circuit-json-in", "--circuit-json-out") for a in argv):
        import tscircuit_circuit_json
        return tscircuit_circuit_json.main(argv, structured=True)
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("route")
    r.add_argument("dsn")
    r.add_argument("ses")
    r.add_argument("--autorouter", required=True, help="a folder with @tscircuit/capacity-autorouter installed by npm")
    r.add_argument("--time-limit", type=float, default=1190, help="seconds; 0 for no limit")
    r.add_argument("--node", default=os.environ.get("KR_NODE", "node"))
    args = ap.parse_args(argv)
    return route(args.dsn, args.ses, args.autorouter, args.time_limit, args.node)


if __name__ == "__main__":
    sys.exit(main())
