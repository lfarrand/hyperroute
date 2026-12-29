# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Export and audit a native board offline. A cross-check cannot authorise release."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import stat
import sys
from xml.etree import ElementTree as ET
import zipfile

from mfg_board import Edge, check, nm, read_board
from mfg_ipc import ipc
from mfg_odb import archive, odb
from verify_gerber_netlist import contains

LIMIT = 16_000_000
STEP = "steps/pcb/"


def match(label, observed, expected):
    a, b = Counter(observed), Counter(expected)
    check(a == b, f"{label}: missing {next(iter(b-a), None)}, extra {next(iter(a-b), None)}")


def contacts(board, lands, holes, tracks, zones):
    """Compare physical layer records, including repeated flashes and coincident holes."""
    expected = []
    for pad in board.lands:
        for layer in pad.layers:
            if pad.plating == "NONPLATED" and layer.endswith(".Cu"):
                continue
            expected.append((layer.lower(), pad.net if layer.endswith(".Cu") else "", pad.xy,
                             pad.shape, pad.size, pad.angle))
    match("pad", lands, expected)
    match("drill", holes, [(a.lower(), b.lower(), kind, pad.xy, size, pad.net)
                           for _, pad, (kind, a, b), size in board.drills()])
    match("track", tracks, [(layer.lower(), net, edge, width) for layer, net, edge, width in board.tracks])
    match("zone", zones, [(layer.lower(), net, canonical(ring)) for layer, net, ring in board.zones])
    # Item 506 uses layer zero for a barrel wall. Use doubled nm to retain odd diameters.
    # Check that each plated wall contacts its land at both ends of the reported span.
    ends = {(layer, net, pos): size for layer, net, pos, _, size, _ in lands}
    for a, b, kind, pos, diameter, net in holes:
        if kind not in ("PLATED", "VIA"):
            continue
        center = [2*v for v in pos]
        wall = dict(core=[center, center], radius=diameter, planes=[], layer=0)
        for layer in (a, b):
            size = ends[layer, net, pos]
            disk = dict(core=[center, center], radius=min(size), planes=[], layer=1)
            for dx, dy in ((diameter, 0), (0, diameter)):
                pt = [center[0]+dx, center[1]+dy]
                check(contains(wall, pt) and contains(disk, pt), f"barrel contact {layer} {pos}")


def canonical(points):
    points = tuple(points)
    if len(points) > 1 and points[-1] == points[0]:
        points = points[:-1]
    check(len(points) >= 3, "zone ring")
    i = points.index(min(points))
    ring = points[i:]+points[:i]
    return min(ring, ring[:1]+ring[:0:-1])


def xml_tree(raw):
    check(len(raw) <= LIMIT and b"\0" not in raw and b"<!" not in raw, "XML declaration or size")
    text = raw.decode("utf-8-sig")
    check("<?" not in re.sub(r"^<\?xml [^?]*\?>", "", text), "XML instruction")
    parser = ET.XMLPullParser(events=("start", "end"))
    depth = count = 0
    root = None
    for i in range(0, len(text), 8192):
        parser.feed(text[i:i+8192])
        for event, node in parser.read_events():
            if event == "start":
                if root is None:
                    root = node
                depth += 1
                count += 1
                check(depth <= 48 and count <= 200000 and len(node.attrib) <= 64, "XML bounds")
                prefix = "{http://webstds.ipc.org/2581}"
                check(node.tag.startswith(prefix), "XML namespace")
                node.tag = node.tag[len(prefix):]
            else:
                depth -= 1
    parser.close()
    check(root is not None and root.tag == "IPC-2581" and root.get("revision") == "C", "revision")
    return root


def at(node, prefix=""):
    return tuple(nm(node.attrib[prefix+c]) for c in ("XY" if prefix else "xy"))


def angle(node):
    xf = node.find("Xform")
    return nm(xf.get("rotation", "0"))//1000000 if xf is not None else 0


def verify_ipc(board, raw, cross=False):
    root = xml_tree(raw)
    check(root.find("Ecad/CadHeader").get("units") == "MILLIMETER", "CadHeader units")
    data = root.find("Ecad/CadData")
    layers = {l.get("name"): l for l in data.findall("Layer")}
    check(len(layers) == len(data.findall("Layer")), "duplicate Layer")
    for layer in board.layers:
        check(layer.name in layers, f"missing Layer {layer.name}")
        entry = layers[layer.name]
        check(entry.get("layerFunction") == layer.kind and entry.get("polarity") == "POSITIVE", layer.name)
    stack = [(l.get("layerOrGroupRef"), nm(l.get("thickness"))) for l in data.findall(".//StackupLayer")
             if l.get("layerOrGroupRef") in {x.name for x in board.layers}]
    check(stack == [(l.name, l.thickness) for l in board.layers], "StackupLayer order or thickness")
    step = data.find("Step")
    parts = []
    for c in step.findall("Component"):
        rot = angle(c)
        xf = c.find("Xform")
        mirrored = xf is not None and xf.get("mirror") == "true"
        check(mirrored == (c.get("layerRef") == "B.Cu"), f"component mirror {c.get('refDes')}")
        if mirrored:
            rot = (180-rot) % 360
        parts.append((c.get("refDes"), c.get("layerRef"), at(c.find("Location")), rot))
    match("Component", parts, [(p.ref, p.layer, p.xy, p.angle) for p in board.parts])
    match("RefDes", [(r.get("name"), r.get("populate")) for r in root.findall("Bom/BomItem/RefDes")],
          [(p.ref, str(p.fitted).lower()) for p in board.parts])
    if not cross:
        match("BOM", [(i.find("RefDes").get("name"), int(i.get("quantity")),
                       tuple(sorted((t.get("textualCharacteristicName"), t.get("textualCharacteristicValue"))
                                    for t in i.findall("Characteristics/Textual")))) for i in root.findall("Bom/BomItem")],
              [(p.ref, int(p.fitted), p.properties) for p in board.parts])
        packages = {pkg.get("name"): pkg for pkg in step.findall("Package")}
        pin_locations = []
        for c in step.findall("Component"):
            pkg = packages[c.get("packageRef")]
            for pin in pkg.findall("Pin"):
                x, y = at(pin.find("Location"))
                pin_locations.append((c.get("refDes"), pkg.get("comment"), pin.get("number"), x,
                                      -y if c.get("layerRef") == "B.Cu" else y))
        footprints = {p.ref: p.package for p in board.parts}
        match("package pins", pin_locations, [(p.ref, footprints[p.ref], p.pin, *p.local)
                                             for p in board.lands if p.ref])
        match("LogicalNet", [(n.get("name"), p.get("componentRef"), p.get("pin"))
                             for n in step.findall("LogicalNet") for p in n.findall("PinRef")],
              [(p.net, p.ref, p.pin) for p in board.lands if p.net and p.ref])
        specs = {s.get("name"): s.find("General/Property").get("text")
                 for s in root.findall("Ecad/CadHeader/Spec") if s.find("General/Property") is not None}
        match("intent", [(a.get("name"), a.get("value")) for a in step.findall("NonstandardAttribute")
                         if not a.get("name").startswith("Net_")], board.intent.items())
        profile = step.find("Profile/Polygon")
        start = at(profile[0])
        edges = []
        for cmd in profile[1:]:
            end = at(cmd)
            center = at(cmd, "center") if cmd.tag == "PolyStepCurve" else ()
            edges.append(Edge(start, end, center, cmd.get("clockwise") == "true"))
            start = end
        check(tuple(edges) == board.profile, "Profile")
        for l in data.findall(".//StackupLayer"):
            check(specs[l.find("SpecRef").get("id")] == next(p.material for p in board.layers
                  if p.name == l.get("layerOrGroupRef")), "Spec material")
    shapes = {d.get("id"): d for d in root.findall(".//EntryStandard")}
    lands, holes, tracks, zones, pins = [], [], [], [], []
    seen = set()
    for group in step.findall("LayerFeature"):
        name = group.attrib["layerRef"]
        layer = layers[name]
        key = name.lower()
        for row in group.findall("Set"):
            net = row.get("net", "")
            if net:
                seen.add(net)
            for h in row.findall("Hole"):
                span = layer.find("Span")
                kind = "BACKDRILL" if row.find("NonstandardAttribute[@name='Backdrill']") is not None else h.get("platingStatus")
                holes.append((span.get("fromLayer").lower(), span.get("toLayer").lower(), kind,
                              at(h), nm(h.get("diameter")), net))
            for pad in row.findall("Pad"):
                ref = pad.find("StandardPrimitiveRef")
                shape = shapes[ref.get("id")] if ref is not None else pad
                circle = shape.find("Circle")
                if circle is not None:
                    kind, dims = "circle", (nm(circle.get("diameter")),)*2
                else:
                    kind, dims = "rect", tuple(nm(shape.find("RectCenter").get(k)) for k in ("width", "height"))
                pos = at(pad.find("Location"))
                lands.append((key, net if key.endswith(".cu") else "", pos, kind, dims, angle(pad)))
                pin = pad.find("PinRef")
                if pin is not None and key.endswith(".cu"):
                    pins.append((key, net, pos, pin.get("componentRef"), pin.get("pin")))
            if not key.endswith(".cu"):
                continue
            for feature in row.findall("Features"):
                for line in feature.findall(".//Line")+feature.findall(".//Arc"):
                    e = Edge(at(line, "start"), at(line, "end"), at(line, "center") if line.tag == "Arc" else (),
                             line.get("clockwise") == "true")
                    tracks.append((key, net, e, nm(line.find("LineDesc").get("lineWidth"))))
                for poly in feature.findall(".//Contour/Polygon"):
                    zones.append((key, net, canonical([at(n) for n in poly])))
    match("PinRef", pins, [(l.lower(), p.net, p.xy, p.ref, p.pin) for p in board.lands
                            if p.ref and p.plating != "NONPLATED" for l in p.layers if l.endswith(".Cu")])
    if not cross:
        seen.update(n.get("value") for n in step.findall("NonstandardAttribute") if n.get("name").startswith("Net_"))
    check(seen == set(board.nets[1:]), f"net table {seen ^ set(board.nets[1:])}")
    contacts(board, lands, holes, tracks, zones)
    if not cross:
        # Closed local schema profile. Also reject extra attributes, reordered definitions,
        # unsupported records, or a changed reference outside the physical projection.
        expected = xml_tree(ipc(board))
        for a, b in zip(root.iter(), expected.iter(), strict=True):
            check((a.tag, a.attrib, len(a)) == (b.tag, b.attrib, len(b)) and
                  not (a.text or "").strip() and not (a.tail or "").strip(), f"{b.tag} {b.attrib}")


def odb_files(path):
    files = {}
    total = 0

    def reserve(name, size):
        nonlocal total
        total += size
        check(len(files) < 2048 and total <= LIMIT and name not in files and
              all(c not in ("", ".", "..") for c in name.split("/")) and
              "\\" not in name and ":" not in name, f"ODB++ entry {name}")

    if path.is_dir():
        pending = [path]
        count = 0
        while pending:
            folder = pending.pop()
            for item in folder.iterdir():
                count += 1
                check(count <= 4096 and not item.is_symlink() and
                      not getattr(item, "is_junction", lambda: False)(), "ODB++ directory")
                if item.is_dir():
                    pending.append(item)
                    continue
                name = item.relative_to(path).as_posix()
                check(item.is_file(), name)
                reserve(name, item.stat().st_size)
                files[name] = item.read_bytes()
    else:
        check(path.stat().st_size <= LIMIT, "archive size")
        with zipfile.ZipFile(path) as z:
            check(len(z.infolist()) <= 4096, "archive count")
            for member in z.infolist():
                check(not stat.S_ISLNK(member.external_attr >> 16) and
                      member.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED), "archive entry")
                if not member.is_dir():
                    reserve(member.filename, member.file_size)
                    files[member.filename] = z.read(member)
    return files


def blocks(text, name):
    for body in re.findall(r"(?m)^"+name+r"\s*\{([^{}]*)\}", text):
        entries = [line.strip().split("=", 1) for line in body.splitlines() if line.strip()]
        row = dict(entries)
        check(len(entries) == len(row), f"duplicate {name} field")
        yield row


def coords(words, i):
    return nm(words[i]), nm(words[i+1])


def shape_size(sym):
    if sym.startswith("rect"):
        dims = sym[4:].split("x")
        kind = "rect"
    else:
        check(sym.startswith("r"), sym)
        dims = [sym[1:]]*2
        kind = "circle"
    sizes = [nm(n) for n in dims]
    check(len(sizes) == 2 and all(not s % 1000 for s in sizes), sym)
    return kind, tuple(s//1000 for s in sizes)


def verify_odb(board, files, cross=False):
    def read(name):
        text = files[name].decode("utf-8")
        check("UNITS=MM" in text.splitlines() or name == "matrix/matrix", f"{name} units")
        return text

    matrix = list(blocks(read("matrix/matrix"), "LAYER"))
    names = [row["NAME"].lower() for row in matrix]
    check(len(set(names)) == len(names), "duplicate matrix layer")
    required = [l.name.lower() for l in board.layers]
    check([name for name in names if name in required] == required, "matrix layer order")
    if not cross:
        check("user/stackup.json" in files, "missing stackup")
        stack = json.loads(files["user/stackup.json"])
        edges = []
        start = None
        for line in read(STEP+"profile").splitlines():
            words = line.split()
            if line.startswith("OB "):
                start = coords(words, 1)
            elif line.startswith(("OS ", "OC ")):
                end = coords(words, 1)
                center = coords(words, 3) if words[0] == "OC" else ()
                edges.append(Edge(start, end, center, words[-1] == "Y"))
                start = end
        check(tuple(edges) == board.profile, "ODB++ profile")
        check(stack == {"layers": [vars(l) for l in board.layers], "intent": board.intent}, "stackup")
    nets, fids, layers = [], {}, []
    for line in read(STEP+"eda/data").splitlines():
        words = line.split()
        if line.startswith("LYR "):
            layers = words[1:]
        elif line.startswith("NET "):
            nets.append("" if words[1] == "$NONE$" else words[1])
        elif line.startswith("FID "):
            key = (layers[int(words[2])], int(words[3]))
            check(key not in fids, f"duplicate FID {key}")
            fids[key] = nets[-1]
    match("NET", nets, board.nets)
    parts, pins, lands, holes, tracks, zones = [], [], [], [], [], []
    attributes = []
    for i, (row, name) in enumerate(zip(matrix, names)):
        check(row["POLARITY"] == "POSITIVE" and int(row["ROW"]) == i+1, name)
        folder = STEP+"layers/"+name+"/"
        kind = row["TYPE"]
        if kind == "COMPONENT":
            side = {"comp_+_top": "F.Cu", "comp_+_bot": "B.Cu"}[name]
            no_pop = ref = None
            for line in read(folder+"components").splitlines():
                words = line.split()
                if line.endswith(" .no_pop"):
                    no_pop = words[0][1:]
                if line.startswith("CMP "):
                    ref = words[6]
                    check(words[5] == ("M" if side == "B.Cu" else "N"), ref)
                    fitted = no_pop not in line.partition(";")[2].split(",")
                    parts.append((ref, side, coords(words, 2), (-nm(words[4])//1000000) % 360, fitted))
                elif line.startswith("PRP ") and not cross:
                    key, val = line[4:].split(" ", 1)
                    attributes.append((ref, key, val[1:-1]))
                elif line.startswith("TOP "):
                    pins.append((ref, words[8], coords(words, 2), nets[int(words[6])]))
            continue
        if name not in required and kind != "DRILL":
            continue
        tools = {}
        if kind == "DRILL":
            for t in blocks(read(folder+"tools"), "TOOLS"):
                size = nm(t["DRILL_SIZE"])
                check(nm(t["FINISH_SIZE"]) == size, f"{name} tool")
                tools[size] = t["TYPE"].replace("_", "")
        symbols = {}
        net, ring = None, []
        index, count = 0, None
        for line in read(folder+"features").splitlines():
            words = line.split()
            if not words or line.startswith(("#", "@", "&", "UNITS=")):
                continue
            op = words[0]
            if op == "F":
                count = int(words[1])
            elif op.startswith("$"):
                symbols[op[1:]] = shape_size(words[1])
            elif op in ("P", "L", "A", "S"):
                net = fids.pop((name, index), "")
                index += 1
                if op == "S":
                    ring = []
                    continue
                pos = coords(words, 1)
                shape, dims = symbols[words[{"P": 3, "L": 5, "A": 7}[op]]]
                if kind == "DRILL":
                    typ = tools[dims[0]]
                    if name.startswith("drill_backdrill_"):
                        typ = "BACKDRILL"
                    holes.append((row["START_NAME"].lower(), row["END_NAME"].lower(), typ, pos, dims[0], net))
                elif op == "P":
                    lands.append((name, net if name.endswith(".cu") else "", pos, shape, dims,
                                  ((1 if words[6] == "9" else -1)*nm(words[7])//1000000) % 360))
                else:
                    edge = Edge(pos, coords(words, 3), coords(words, 5) if op == "A" else (),
                                op == "A" and words[10] == "Y")
                    tracks.append((name, net, edge, dims[0]))
            elif op in ("OB", "OS"):
                pt = coords(words, 1)
                if not ring or ring[-1] != pt:
                    ring.append(pt)
            elif op == "SE":
                zones.append((name, net, canonical(ring)))
            else:
                check(op == "OE", f"{name} feature {op}")
        check(count == index or count is None and not index, f"{name} feature count")
    check(not fids, f"orphan FID {next(iter(fids), None)}")
    match("CMP", parts, [(p.ref, p.layer, p.xy, p.angle, p.fitted) for p in board.parts])
    match("TOP", pins, [(p.ref, p.pin, p.xy, p.net) for p in board.lands if p.ref])
    contacts(board, lands, holes, tracks, zones)
    if not cross:
        match("component properties", attributes,
              [(p.ref, k, v) for p in board.parts for k, v in (("Package", p.package), *p.properties)])
        expected = odb(board)
        match("package entries", files.keys(), expected.keys())
        for name, data in expected.items():
            if files[name] != data:
                a, b = files[name].splitlines(), data.splitlines()
                line = next((i for i, (x, y) in enumerate(zip(a, b), 1) if x != y), min(len(a), len(b))+1)
                check(False, f"{name} line {line}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("export", "verify", "cross-check"))
    parser.add_argument("board", type=Path)
    parser.add_argument("package", type=Path, help="IPC .xml, ODB++ .zip or ODB++ directory")
    args = parser.parse_args(argv)
    path = args.package
    cross = args.action == "cross-check"
    try:
        board = read_board(args.board)
        if path.suffix.lower() == ".xml":
            if args.action == "export":
                data = ipc(board)
                verify_ipc(board, data)
                with path.open("xb") as stream:
                    stream.write(data)
            check(path.stat().st_size <= LIMIT, "XML size")
            verify_ipc(board, path.read_bytes(), cross)
        else:
            if args.action == "export":
                files = odb(board)
                verify_odb(board, files)
                if path.suffix.lower() == ".zip":
                    with path.open("xb") as stream:
                        stream.write(archive(files))
                else:
                    path.mkdir()
                    for name, data in files.items():
                        target = path/name
                        target.parent.mkdir(parents=True, exist_ok=True)
                        target.write_bytes(data)
            verify_odb(board, odb_files(path), cross)
    except (ValueError, KeyError, IndexError, AttributeError, TypeError, OSError, ET.ParseError,
            zipfile.BadZipFile, RuntimeError) as exc:
        print("ipc2581.feature_lost:", str(exc).removeprefix("ipc2581.feature_lost: "), file=sys.stderr)
        return 1
    print("Cross-check only. Release is blocked." if cross else "Board and package agree.",
          f"{len(board.parts)} components, {len(board.lands)} pad stacks, {len(list(board.drills()))} drills.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
