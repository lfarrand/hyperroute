# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Write one ODB++ PCB step. Feature IDs are zero based within each layer."""
from io import BytesIO
from zipfile import ZipFile, ZipInfo
import json

from mfg_board import check, mm


STEP = "steps/pcb/"
TYPES = {"SOLDERPASTE": "SOLDER_PASTE", "SOLDERMASK": "SOLDER_MASK", "CONDUCTOR": "SIGNAL",
         "DIELCORE": "DIELECTRIC", "DIELPREG": "DIELECTRIC"}


def pair(p):
    return f"{mm(p[0])} {mm(p[1])}"


def block(name, **values):
    return name+" {\n"+"".join(f"    {k}={v}\n" for k, v in values.items())+"}\n"


def symbol(shape, size):
    w, h = (mm(v*1000) for v in size)
    return f"r{w}" if shape == "circle" else f"rect{w}x{h}"


def surface(start, steps):
    rows = ["S P 0", f"OB {pair(start)} I"]
    for end, center, cw in steps:
        rows.append(f"OC {pair(end)} {pair(center)} {'Y' if cw else 'N'}" if center else f"OS {pair(end)}")
    return "\n".join(rows+["OE", "SE"])


def drill_layer(key):
    return ("drill_"+"_".join(key)).lower()


def odb(board):
    files = {}
    matrix = block("STEP", COL=1, NAME="PCB")
    drills = list(board.drills())
    spans = {drill_layer(d[2]): d[2] for d in drills}
    names = {"comp_+_top": "COMPONENT"}
    names.update((l.name.lower(), TYPES[l.kind]) for l in board.layers)
    names["comp_+_bot"] = "COMPONENT"
    names.update(dict.fromkeys(spans, "DRILL"))
    subnets = {net: [] for net in board.nets}
    indices = {}
    sides = {"F.Cu": ("T", []), "B.Cu": ("B", [])}
    packages = []
    for pid, part in enumerate(board.parts):
        side, comps = sides[part.layer]
        mirror = "M" if side == "B" else "N"
        pins = [(i, p) for i, p in enumerate(board.lands) if p.ref == part.ref]
        extents = [[], []]
        for _, pin in pins:
            dims = pin.size[::-1] if (pin.angle-part.angle) % 180 else pin.size
            for axis, width, c in zip(extents, dims, pin.local):
                axis.extend([c-(width+1)//2, c+(width+1)//2])
        (x, u), (y, v) = [(min(a), max(a)) for a in extents]
        packages.extend([f"PKG pkg_{pid} 0 {pair((x,y))} {pair((u,v))};",
                         f"RC {pair((x,y))} {pair((u-x,v-y))}"])
        rows = [f"CMP {pid} {pair(part.xy)} {(-part.angle)%360} {mirror} {part.ref} part_{pid} ;"
                + ("" if part.fitted else "0")]
        for key, val in (("Package", part.package), *part.properties):
            check(not any(c in key+val for c in "'\r\n") and " " not in key and key.isascii(), f"property {key}")
            rows.append(f"PRP {key} '{val}'")
        for j, (i, pad) in enumerate(pins):
            subnet = len(subnets[pad.net])
            rows.append(f"TOP {j} {pair(pad.xy)} {(-pad.angle)%360} {mirror} {board.nets.index(pad.net)} {subnet} {pad.pin}")
            indices[i] = []
            subnets[pad.net].append((f"TOP {side} {len(comps)} {j}", indices[i]))
            tech = "M H" if pad.plating == "NONPLATED" else "E T" if pad.drill else "E S"
            packages.append(f"PIN {pad.pin} {'T' if pad.drill else 'S'} {pair(pad.local)} 0 {tech}")
            w, h = pad.size[::-1] if (pad.angle-part.angle) % 180 else pad.size
            if pad.shape == "circle":
                check(w % 2 == 0, "fractional nm radius")
                packages.append(f"CR 0 0 {mm(w//2)}")
            else:
                check(not (w % 2 or h % 2), "fractional nm half extent")
                packages.append(f"RC {mm(-w//2)} {mm(-h//2)} {mm(w)} {mm(h)}")
        comps.append("\n".join(rows))
    for i, pad in enumerate(board.lands):
        if not pad.ref:
            indices[i] = []
            subnets[pad.net].append(("VIA", indices[i]))
    for side, comps in sides.values():
        folder = "comp_+_top" if side == "T" else "comp_+_bot"
        files[STEP+"layers/"+folder+"/components"] = "UNITS=MM\n@0 .no_pop\n" + "\n".join(comps)+"\n"

    for num, (name, kind) in enumerate(names.items()):
        extra = {}
        if name in spans:
            _, a, b = spans[name]
            extra.update(START_NAME=a.upper(), END_NAME=b.upper())
        matrix += block("LAYER", ROW=num+1, CONTEXT="BOARD", TYPE=kind, NAME=name.upper(),
                        POLARITY="POSITIVE", **extra)
        folder = STEP+"layers/"+name+"/"
        symbols, features = {}, []

        def put(record, ids, hole=False):
            ids.append(f"FID {'H' if hole else 'C'} {num} {len(features)}")
            features.append(record)

        def aperture(key):
            return symbols.setdefault(key, len(symbols))

        for i, pad in enumerate(board.lands):
            if name not in [l.lower() for l in pad.layers] or (pad.plating == "NONPLATED" and kind == "SIGNAL"):
                continue
            sym = aperture(symbol(pad.shape, pad.size))
            put(f"P {pair(pad.xy)} {sym} P 0 8 {(-pad.angle)%360} ;0={0 if pad.ref else 1}", indices[i])
        for layer, net, e, width in board.tracks:
            if name != layer.lower():
                continue
            sym = aperture(symbol("circle", (width, width)))
            pts = pair(e.start)+" "+pair(e.end)
            ids = []
            subnets[net].append(("TRC", ids))
            if e.center:
                put(f"A {pts} {pair(e.center)} {sym} P 0 {'Y' if e.cw else 'N'}", ids)
            else:
                put(f"L {pts} {sym} P 0", ids)
        for layer, net, points in board.zones:
            if name == layer.lower():
                ids = []
                subnets[net].append(("PLN S E 0", ids))
                put(surface(points[0], [(p, (), False) for p in (*points[1:], points[0])]), ids)
        if name in spans:
            tools = "UNITS=MM\nTHICKNESS=0\nUSER_PARAMS=\n"
            for i, pad, key, size in drills:
                if key == spans[name]:
                    sym = aperture(symbol("circle", (size, size)))
                    put(f"P {pair(pad.xy)} {sym} P 0 8 0", indices[i], True)
            for sym, index in symbols.items():
                size = next(s for _, _, k, s in drills if k == spans[name] and symbol("circle", (s, s)) == sym)
                typ = {"NONPLATED": "NON_PLATED", "BACKDRILL": "NON_PLATED"}.get(spans[name][0], spans[name][0])
                tools += block("TOOLS", NUM=index+1, TYPE=typ, TYPE2="STANDARD", MIN_TOL=0, MAX_TOL=0,
                               BIT="", FINISH_SIZE=mm(size), DRILL_SIZE=mm(size))
            files[folder+"tools"] = tools
        rows = ["UNITS=MM", f"F {len(features)}", *("$"+f"{i} {s}" for s, i in symbols.items()), "@0 .pad_usage"]
        files[folder+"features"] = "\n".join(rows+features)+"\n"

    eda = ["HDR HyperRoute", "UNITS=MM", "LYR "+" ".join(names)]
    for net, rows in subnets.items():
        eda.append("NET "+(net or "$NONE$"))
        for label, features in rows:
            eda.extend(["SNT "+label, *features])
    files[STEP+"eda/data"] = "\n".join(eda+packages)+"\n"
    files[STEP+"profile"] = "UNITS=MM\nF 1\n"+surface(board.profile[0].start,
                                                  [(e.end, e.center, e.cw) for e in board.profile])+"\n"
    files[STEP+"stephdr"] = "UNITS=MM\nX_DATUM=0\nY_DATUM=0\nX_ORIGIN=0\nY_ORIGIN=0\n"
    files["matrix/matrix"] = matrix
    files["misc/info"] = "JOB_NAME=pcb\nODB_VERSION_MAJOR=8\nODB_VERSION_MINOR=1\nUNITS=MM\n"
    files["user/stackup.json"] = json.dumps({"layers": [vars(l) for l in board.layers],
                                             "intent": board.intent}, sort_keys=True, indent=2)+"\n"
    return {name: text.encode("utf-8") for name, text in sorted(files.items())}


def archive(files):
    stream = BytesIO()
    with ZipFile(stream, "w") as z:
        for name, data in sorted(files.items()):
            info = ZipInfo(name)
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            z.writestr(info, data)
    return stream.getvalue()
