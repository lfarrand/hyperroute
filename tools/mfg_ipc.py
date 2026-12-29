# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Write the IPC-2581C board profile. Do not read a clock or a project path."""
import re
from xml.etree.ElementTree import Element, SubElement as add, indent, tostring

from mfg_board import check, mm


NS = "http://webstds.ipc.org/2581"
TOL = {"tolPlus": "0", "tolMinus": "0"}


def xy(pos):
    return dict(x=mm(pos[0]), y=mm(pos[1]))


def polygon(parent, start, steps):
    poly = add(parent, "Polygon")
    add(poly, "PolyBegin", **xy(start))
    for end, center, cw in steps:
        if center:
            add(poly, "PolyStepCurve", **xy(end), centerX=mm(center[0]), centerY=mm(center[1]),
                clockwise=str(cw).lower())
        else:
            add(poly, "PolyStepSegment", **xy(end))


def ring(parent, points):
    polygon(parent, points[0], [(p, (), False) for p in (*points[1:], points[0])])


def shape(parent, land):
    w, h = map(mm, land.size)
    if land.shape == "circle":
        add(parent, "Circle", diameter=w)
    else:
        add(parent, "RectCenter", width=w, height=h)


def transform(node, angle, mirror=False):
    if angle or mirror:
        add(node, "Xform", rotation=str(angle), mirror=str(mirror).lower())


def hole(parent, tag, name, pos, size, plating):
    add(parent, tag, name=name, diameter=mm(size), platingStatus=plating,
        plusTol="0", minusTol="0", **xy(pos))


def drill_name(key):
    return "_".join(key)


def package(step, part, pads):
    node = add(step, "Package", name="PKG_"+part.ref, type="OTHER",
               pinOneOrientation="UPPER_CENTER", comment=part.package)
    # The land envelope is the package outline in this profile.
    bottom = part.layer == "B.Cu"

    def pin_xy(pad):
        x, y = pad.local
        return (x, -y) if bottom else (x, y)

    bounds = [[], []]
    for pad in pads:
        dims = pad.size[::-1] if (pad.angle-part.angle) % 180 else pad.size
        for axis, width, c in zip(bounds, dims, pin_xy(pad)):
            r = (width+1)//2
            axis.extend((c-r, c+r))
    x, y = bounds
    outline = add(node, "Outline")
    ring(outline, [(min(x), min(y)), (max(x), min(y)), (max(x), max(y)), (min(x), max(y))])
    add(outline, "LineDesc", lineWidth="0", lineEnd="ROUND")
    for pad in pads:
        kind = "MECHANICAL" if pad.plating == "NONPLATED" else "ELECTRICAL"
        pin = add(node, "Pin", number=pad.pin, type="THRU" if pad.drill else "SURFACE", electricalType=kind)
        transform(pin, ((part.angle-pad.angle) if bottom else (pad.angle-part.angle)) % 360)
        add(pin, "Location", **xy(pin_xy(pad)))
        shape(pin, pad)


def ipc(board):
    root = Element("IPC-2581", revision="C", xmlns=NS)
    content = add(root, "Content", roleRef="Owner")
    add(content, "FunctionMode", mode="ASSEMBLY")
    add(content, "StepRef", name="PCB")
    drills = list(board.drills())
    spans = dict.fromkeys(row[2] for row in drills)
    for layer in [l.name for l in board.layers] + list(map(drill_name, spans)):
        add(content, "LayerRef", name=layer)
    if board.parts:
        add(content, "BomRef", name="Assembly")
    header = add(root, "LogisticHeader")
    add(header, "Role", id="Owner", roleFunction="SENDER")
    add(header, "Enterprise", id="UNKNOWN", code="NONE")
    add(header, "Person", name="UNKNOWN", enterpriseRef="UNKNOWN", roleRef="Owner")
    epoch = "1970-01-01T00:00:00"
    hist = add(root, "HistoryRecord", number="1", origination=epoch, software="HyperRoute", lastChange=epoch)
    rev = add(hist, "FileRevision", fileRevisionId="1", comment="Board export", label="PCB")
    sw = add(rev, "SoftwarePackage", name="HyperRoute", revision="1", vendor="HyperRoute")
    add(sw, "Certification", certificationStatus="SELFTEST")
    by_ref = {p.ref: [] for p in board.parts}
    for pad in board.lands:
        if pad.ref:
            by_ref[pad.ref].append(pad)
    if board.parts:
        bom = add(root, "Bom", name="Assembly")
        add(add(bom, "BomHeader", revision="1", assembly="PCB"), "StepRef", name="PCB")
        for p in board.parts:
            item = add(bom, "BomItem", OEMDesignNumberRef="PART_"+p.ref, quantity=str(int(p.fitted)),
                       pinCount=str(len(by_ref[p.ref])), category="ELECTRICAL")
            add(item, "RefDes", name=p.ref, packageRef="PKG_"+p.ref, layerRef=p.layer,
                populate=str(p.fitted).lower())
            attrs = add(item, "Characteristics", category="ELECTRICAL")
            for key, val in p.properties:
                add(attrs, "Textual", definitionSource="BOARD", textualCharacteristicName=key,
                    textualCharacteristicValue=val)
    ecad = add(root, "Ecad", name="Design")
    header = add(ecad, "CadHeader", units="MILLIMETER")
    impedances = {}
    for key, value in board.intent.items():
        if key.startswith("Impedance_"):
            target = re.fullmatch(r"([0-9]+(?:\.[0-9]+)?) ohm", value)
            check(target, f"impedance {key}")
            spec = add(header, "Spec", name=key)
            add(spec, "Impedance", value=target[1], comment=key)
            impedances[key] = [n for n in board.nets[1:] if key == "Impedance_"+n or
                               any(key == "Impedance_"+n+"_"+m or key == "Impedance_"+m+"_"+n
                                   for m in board.nets[1:])]
            check(1 <= len(impedances[key]) <= 2, key)
    data = add(ecad, "CadData")
    for layer in board.layers:
        spec = add(header, "Spec", name="SPEC_"+layer.name)
        add(add(spec, "General", type="MATERIAL"), "Property", text=layer.material)
        for key, val in (("DIELECTRIC_CONSTANT", layer.er), ("LOSS_TANGENT", layer.loss)):
            if val:
                add(add(spec, "Dielectric", type=key), "Property", value=val)
        side = {"F": "TOP", "B": "BOTTOM"}.get(layer.name.split(".")[0], "INTERNAL")
        add(data, "Layer", name=layer.name, layerFunction=layer.kind, polarity="POSITIVE", side=side)
    for key in spans:
        layer = add(data, "Layer", name=drill_name(key), layerFunction="DRILL", side="ALL", polarity="POSITIVE")
        if key[0] == "BACKDRILL":
            spec = add(header, "Spec", name="SPEC_"+drill_name(key))
            for attr, end in zip(("START_LAYER", "MUST_NOT_CUT_LAYER"), key[1:]):
                add(add(spec, "Backdrill", type=attr), "Property", text=end)
            add(layer, "SpecRef", id=spec.get("name"))
        add(layer, "Span", fromLayer=key[1], toLayer=key[2])
    total = mm(sum(l.thickness for l in board.layers))
    stack = add(data, "Stackup", name="Stack", overallThickness=total, whereMeasured="MASK",
                stackupStatus="PROPOSED", **TOL)
    group = add(stack, "StackupGroup", name="Board", thickness=total, **TOL)
    for i, l in enumerate(board.layers):
        ply = add(group, "StackupLayer", layerOrGroupRef=l.name, thickness=mm(l.thickness), sequence=str(i), **TOL)
        add(ply, "SpecRef", id="SPEC_"+l.name)
    step = add(data, "Step", name="PCB", type="BOARD")
    for key, val in board.intent.items():
        add(step, "NonstandardAttribute", name=key, type="STRING", value=val)
    for index, name in enumerate(board.nets[1:]):
        add(step, "NonstandardAttribute", name=f"Net_{index}", type="STRING", value=name)
    for i, pad in enumerate(board.lands):
        definition = add(step, "PadStackDef", name=f"PS{i}")
        if pad.drill:
            hole(definition, "PadstackHoleDef", f"H{i}", (0, 0), pad.drill, pad.plating)
        for layer in pad.layers:
            if pad.plating == "NONPLATED" and layer.endswith(".Cu"):
                continue
            land = add(definition, "PadstackPadDef", layerRef=layer, padUse="REGULAR")
            add(land, "Location", x="0", y="0")
            shape(land, pad)
    add(step, "Datum", x="0", y="0")
    polygon(add(step, "Profile"), board.profile[0].start, [(e.end, e.center, e.cw) for e in board.profile])
    for p in board.parts:
        package(step, p, by_ref[p.ref])
    for p in board.parts:
        node = add(step, "Component", refDes=p.ref, packageRef="PKG_"+p.ref, part="PART_"+p.ref,
                   layerRef=p.layer, mountType="OTHER")
        bottom = p.layer == "B.Cu"
        transform(node, (180-p.angle) % 360 if bottom else p.angle, bottom)
        add(node, "Location", **xy(p.xy))
    for net in board.nets[1:]:
        pins = [pad for pad in board.lands if pad.ref and pad.net == net]
        if pins:
            logical = add(step, "LogicalNet", name=net)
            for name, members in impedances.items():
                if net in members and len(members) == 2:
                    logical.set("netPair", next(n for n in members if n != net))
            for pad in pins:
                add(logical, "PinRef", componentRef=pad.ref, pin=pad.pin)
            for name, members in impedances.items():
                if net in members:
                    add(logical, "SpecRef", id=name)
    for layer in board.layers:
        group = add(step, "LayerFeature", layerRef=layer.name)
        for i, pad in enumerate(board.lands):
            if layer.name not in pad.layers or (pad.plating == "NONPLATED" and layer.kind == "CONDUCTOR"):
                continue
            row = add(group, "Set", **({"net": pad.net} if pad.net else {}))
            if not pad.ref:
                row.set("padUsage", "VIA")
            node = add(row, "Pad", padstackDefRef=f"PS{i}")
            transform(node, pad.angle)
            add(node, "Location", **xy(pad.xy))
            shape(node, pad)
            if pad.ref:
                add(node, "PinRef", componentRef=pad.ref, pin=pad.pin)
        for name, net, e, width in board.tracks:
            if name != layer.name:
                continue
            node = add(add(group, "Set", **({"net": net} if net else {})), "Features")
            ends = dict(startX=mm(e.start[0]), startY=mm(e.start[1]), endX=mm(e.end[0]), endY=mm(e.end[1]))
            if e.center:
                line = add(node, "Arc", **ends, centerX=mm(e.center[0]), centerY=mm(e.center[1]),
                           clockwise=str(e.cw).lower())
            else:
                line = add(node, "Line", **ends)
            add(line, "LineDesc", lineWidth=mm(width), lineEnd="ROUND")
        for name, net, points in board.zones:
            if name == layer.name:
                ring(add(add(add(group, "Set", **({"net": net} if net else {})), "Features"), "Contour"), points)
        if not len(group):
            step.remove(group)
    for key in spans:
        group = add(step, "LayerFeature", layerRef=drill_name(key))
        for i, pad, span, size in drills:
            if span == key:
                row = add(group, "Set", **({"net": pad.net} if pad.net else {}))
                if key[0] == "BACKDRILL":
                    add(row, "NonstandardAttribute", name="Backdrill", type="BOOLEAN", value="true")
                hole(row, "Hole", f"H{i}", pad.xy, size, "NONPLATED" if key[0] == "BACKDRILL" else key[0])
    indent(root)
    return tostring(root, encoding="utf-8", xml_declaration=True) + b"\n"
