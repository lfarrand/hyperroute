#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 722. Offline RF extension for the Studio block compiler.

compile_rf_blocks(brief) returns a JSON sidecar for the closed v1 BoardSpec.
build_rf_project(brief, directory) writes one independently reviewable coupon
per block. Use a fresh directory. No catalog download, solver or CAD install
is needed to generate the files. Example:

    python3 tools/prompt_rf_blocks.py --prompt "4-layer BLE PCB MIFA" --out-dir rf
    cd rf/pcb_antenna
    kicad-cli pcb drc --refill-zones rf.kicad_pcb
    hyperroute --pcb-in rf.kicad_pcb --em-cutout em_request.json --report cutout.json

report.json binds the strict item 558 request and the item 537 C++ request
fields to the exact emitted PCB. Regenerate after changing the geometry.
Item 537 has no command-line JSON reader. Its uniform microstrip check cannot
sign off CPWG, matching branches or loop performance. All designs remain
review_required, including after a clean DRC or successful cutout export.
"""
import argparse
from copy import deepcopy
import hashlib
import json
import math
from pathlib import Path
import re
import uuid

if __package__:
    from . import prompt_spec, prompt_schematic as sch
    from .prompt_board_build import _num, _outline, _stack, _xy
else:
    import prompt_spec
    import prompt_schematic as sch
    from prompt_board_build import _num, _outline, _stack, _xy


RF_STATUS = "UNVERIFIED_ANALYTICAL_REQUIRES_EM_AND_VNA_TUNING"
NOTICE = "Intentional radiator requires FCC/ETSI/ISED accredited lab certification"
PCB, CHIP, COAX, NFC = "pcb_antenna", "chip_antenna", "rf_connector_launch", "nfc_coil_antenna"
PLACEHOLDER = "unverified_rf_placeholder"


def _review():
    return dict(status="review_required", review_required=True, verified=False,
                rf_verification_status=RF_STATUS, regulatory_notice=NOTICE)


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _catalog():
    # Coordinates are mm from pin 1, looking down on the board. Pin 1 points
    # towards the matching network. Repeated shell lands share a logical pin.
    parts = {}

    def add(key, pins, lands, source, digest=None, **rules):
        pads = [dict(number=n, x_mm=x, y_mm=y, width_mm=w, height_mm=h,
                     layer=side[0] if side else "F.Cu") for n, x, y, w, h, *side in lands]
        entry = dict(part_id=key, source=source, pinout={"1": pins[0], "2": pins[1]},
                     pads=pads, **rules)
        if digest:
            entry["source_sha256"] = digest
        entry["sha256"] = _sha(sch._json(entry))
        parts[key] = entry

    # Use the evaluation board ground length as a conservative design floor.
    # The NC land must be soldered. It must never be connected to ground.
    for key, band, depth, w, h, pitch, revision, digest in (
        ("2450AT43F0100", 2400, 10, 2.2, 1.1, 5.9, "2016-04-22 pp. 1-2",
         "46cb857ebe7fece2653b305534a55ff744e6bdae09a0970ab0850e6d9ab151ab"),
        ("1575AT43A0040", 1575.42, 9.5, 1.8, 1, 7, "36S00210 rev 4 CE1 pp. 2-3",
         "5e9fca1d18a36254c841cb7c83ddece1eebd15c89f34c4d67e5cf0c2fd67db5e"),
    ):
        add(key, ("FEED", "NC"), [("1", 0, 0, w, h), ("2", 0, -pitch, w, h)],
            f"Johanson {key} {revision}", digest, frequency_mhz=band,
            clearance_mm=depth, min_counterpoise_mm=40, reference_width_mm=20)

    lib = "kicad-footprints 9.0.7-1 "
    coax = ("SIGNAL", "GND")
    add("132289", coax, [("1", 0, 0, 1.5, 5.08)] +
        [("2", x, 0, 1.5, 5.08, layer) for x in (-4.25, 4.25) for layer in ("F.Cu", "B.Cu")],
        lib + "SMA_Amphenol_132289_EdgeMount",
        "53ef245b274fa08bb9995ba1a269398d5fe3c4f6c5d69d8d89cf361f8c3f47cd", connector="SMA")
    add("U.FL-R-SMT-1", coax, [("1", 0, 0, 1, 1.05)] +
        [("2", x, -1.525, 1.05, 2.2) for x in (-1.475, 1.475)],
        lib + "U.FL_Hirose_U.FL-R-SMT-1_Vertical",
        "ccd686e3e0c2f74cea7236adaad05eafe5da2de547e58b4658fc4f5a1083850c", connector="U.FL")
    add("20449", coax, [("1", 0, 0, .6, .55), ("2", 0, -1.975, .5, .5)] +
        [("2", x, -.975, .58, 1.58) for x in (-.96, .96)],
        "I-PEX 20449 rev 22 sheet 4", "1bec8c1c4a1c07a2896c9c052390aaa1be3a1c8f58b8ea6442c94519cffb42a0",
        connector="IPEX MHF4")
    for key, pitch, width, digest in (
        ("C", 1.55, .9, "86a101f1dbc512aa9a73532f4b837db141edd5bded65094b0d13dca3fc3f6c68"),
        ("R", 1.65, .8, "32e6f926b4be772aeabae6060210133fbf78854a3fe12ca7011b4916ed49f134"),
        ("L", 1.575, .875, "0aa93caea72fdf238d69a6c0620ee550bce6d41968bfdba42609b192d0fa6bd9"),
    ):
        add(key, ("A", "B"), [("1", 0, 0, width, .95), ("2", pitch, 0, width, .95)],
            lib + key + "_0603_1608Metric", digest)
    add("PORT", coax, [("1", 0, 0, 1.2, 1.2), ("2", 4, 0, 1.2, 1.2)], "RF probe pair 4 mm v1")
    for key in ("MIFA", "ISM", "ISO14443"):
        add(key, ("FEED", "RETURN"), [], "Generated board copper v1", topology=key)
    return parts


RF_CATALOG = _catalog()


def _ratio(k):
    """K(k)/K(k') by arithmetic-geometric mean."""
    def agm(b):
        a = 1
        for _ in range(10):
            a, b = (a + b) / 2, math.sqrt(a * b)
        return a
    return agm(k) / agm(math.sqrt(1 - k * k))


def _cpwg(er, h):
    # Zero-thickness conductor-backed coplanar conformal mapping. The two
    # partial capacitances see air above and a finite grounded slab below.
    gap = .24
    lo, hi = .05, 3
    for _ in range(32):
        w = (lo + hi) / 2
        a = _ratio(w / (w + 2 * gap))
        b = _ratio(math.tanh(math.pi * w / (4*h)) / math.tanh(math.pi * (w + 2*gap) / (4*h)))
        z = 60 * math.pi / math.sqrt((a + b) * (a + er * b))
        if z > 50:
            lo = w
        else:
            hi = w
    if w < .2:
        raise ValueError("50 ohm CPWG would violate the 0.2 mm minimum trace width")
    return dict(type="CPWG", target_ohm=50, width_mm=round(w, 6), gap_mm=gap,
                model="quasi-static, zero thickness, no mask")


def _intent(text):
    """Resolve one intent only when all explicit band and part hints agree."""
    text = text.replace("_", " ")
    text = re.sub(r"(?<=\d)-(?=[gmk]?hz\b)", " ", text)
    bands = {round(float(n) * {"g": 1000, "m": 1, "k": .001, "": 1e-6}[unit], 8)
             for n, unit in re.findall(r"(?<![\w.])(\d+(?:\.\d+)?)\s*([gmk]?)hz\b", text)}
    if re.search(r"\b(gnss|gps|l1)\b", text):
        bands.add(1575.42)
    if re.search(r"\b(ble|bluetooth|wi[ -]?fi|zigbee)\b", text):
        bands.add(2400)
    if re.search(r"\b(nfc|iso[ -]?14443)\b", text):
        bands.add(13.56)
    for n in re.findall(r"\b(868|915)\b(?!\s*[gm]hz)", text):
        bands.add(int(n))
    # Strip known identifiers before rejecting unknown part-like tokens.
    named = []
    for key in ("1575AT43A0040", "2450AT43F0100", "U.FL-R-SMT-1", "132289", "20449"):
        text, count = re.subn(r"\b" + re.escape(key.lower()) + r"\b", " ", text)
        if count:
            named.append(key)
    connectors = {key for key, pattern in (
        ("132289", r"\bsma\b"), ("20449", r"\b(?:i-?pex|mhf[ -]?4)\b"),
        ("U.FL-R-SMT-1", r"\bu[. -]?fl\b")) if re.search(pattern, text)}
    for key in named:
        if "frequency_mhz" in RF_CATALOG[key]:
            bands.add(RF_CATALOG[key]["frequency_mhz"])
        else:
            connectors.add(key)
    if not connectors and "rf connector launch" in text:
        connectors.add("132289")
    chip = (re.search(r"\b(chip|ceramic|ltcc)\b", text) or set(named) - connectors
            or (not connectors and re.search(r"\b(gnss|gps)\b", text)))
    pcb = re.search(r"\b(m?ifa|meander\w*|inverted[ -]f|pcb[ -]antenna|printed antenna)\b", text)
    unknown = re.search(r"\b(module\w*|unknown|unverified|unrecognized|unsupported|uwb|unlisted|"
                        r"rp[ -]?sma|dual[ -]?band|"
                        r"5g|6g|l[25]|mmwave|patch|dipole|monopole|pifa|lte|gsm|cellular|satcom|broadband)\b", text)
    residue = re.sub(r"\b(?:mhf[ -]?4|l1|fr-?4|wi[ -]?fi[ -]?6|iso[ -]?14443)\b", "", text)
    residue = prompt_spec._SIZE.sub("", residue)
    # Reject ranges and compound frequencies. Never silently keep only
    # the supported end of a shared-unit expression such as 433/915 MHz.
    ambiguous = re.search(r"\d\s*[/–-]\s*\d+(?:\.\d+)?\s*[gmk]?hz\b", residue)
    if (unknown or ambiguous or re.search(r"\b[a-z]+-?\d[\w-]*\b|\b\d+[a-z]+\d\w*\b", residue)
            or len(bands) > 1 or len(connectors) > 1 or sum(map(bool, (chip, pcb, connectors))) > 1):
        return PLACEHOLDER, None, None
    band = next(iter(bands), 2400)
    if connectors and band in (868, 915, 1575.42, 2400):
        return COAX, next(iter(connectors)), band
    if not connectors and chip and band in (2400, 1575.42):
        return CHIP, "2450AT43F0100" if band == 2400 else "1575AT43A0040", band
    if not chip and not connectors:
        if band == 13.56 and not pcb:
            return NFC, "ISO14443", band
        if band in (2400, 868, 915) and (pcb or bands):
            return PCB, "MIFA" if band == 2400 else "ISM", band
    return PLACEHOLDER, None, None


def compile_rf_blocks(prompt, *, er=None, height_mm=None, layers=None, counterpoise_mm=None):
    """Compile independent RF coupons. height_mm is F.Cu to reference, excluding foils."""
    spec = prompt_spec.compile_prompt_to_spec(prompt)
    text = prompt_spec._normal(prompt)
    number = prompt_spec._NUMBER
    substrate = re.search(rf"\b(?:substrate height|dielectric height|h)\s*[:=]?\s*(-?{number})\s*mm\b", text)
    if substrate:
        if height_mm is None:
            height_mm = float(substrate[1])
        text = text.replace(substrate[0], " ")
    if er is None:
        dk = re.search(rf"\b(?:er|dk|epsilon_r)\s*[:=]?\s*(-?{number})\b", text)
        er = float(dk[1]) if dk else 4.3
    if counterpoise_mm is None:
        plane = re.search(rf"\bcounterpoise(?: length)?\s*[:=]?\s*(-?{number})\s*mm\b", text)
        if plane:
            counterpoise_mm = float(plane[1])
    size = prompt_spec._dimensions(text)
    layers = size.get("layers", 2) if layers is None else layers
    if layers not in (2, 4) or not 3 <= er <= 5:
        raise ValueError("Expected 2 or 4 layers and Er in [3, 5]")
    thickness = size.get("thickness_mm", 1.6)
    if height_mm is None:
        height_mm = thickness - .09 if layers == 2 else (thickness - .16) / 8
    elif layers == 2:
        thickness = height_mm + .09
    if not .1 <= height_mm <= 2 or (layers == 4 and thickness - .16 - 2 * height_mm < .1):
        raise ValueError("Unsupported substrate height")
    er, height_mm = round(er, 6), round(height_mm, 6)
    stack = dict(layers=["F.Cu", "B.Cu"] if layers == 2 else ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"],
                 er=er, height_mm=height_mm, thickness_mm=round(thickness, 6))
    safety = deepcopy(spec["safety"])
    result = dict(**_review(), safety=safety, blocks=[], stackup=stack)
    if safety["status"] == "refused":
        result["status"] = "refused"
        return result
    safety["status"] = "review_required"
    if "rf" not in safety["flags"]:
        safety["flags"].append("rf")
    safety["warnings"].extend([RF_STATUS, NOTICE])
    # The two regional ISM trims are distinct coupons, never a dual-band claim.
    pair = re.search(r"\b(868/915|915/868)\s*mhz\b", text)
    clauses = re.split(r"\s*(?:[;,+]|\band\b)\s*", text)
    if pair:
        clauses = [text.replace(pair[1], band) for band in pair[1].split("/")]
    elif _intent(text)[0] != PLACEHOLDER or any(_intent(c)[0] == PLACEHOLDER for c in clauses):
        clauses = [text]
    for clause in clauses:
        kind, key, band = _intent(clause)
        block = dict(**_review(), id=kind, kind=kind, edge="top", params={})
        if any(b["id"] == kind for b in result["blocks"]):
            block["id"] += "_" + str(len(result["blocks"]) + 1)
        result["blocks"].append(block)
        if kind == PLACEHOLDER:
            block["reason"] = "Unsupported or ambiguous RF part, topology or frequency"
            continue
        part = deepcopy(RF_CATALOG[key])
        block["catalog"] = part
        block["catalog_scope"] = "pinout and land pattern" if part["pads"] else "generated copper template"
        p = block["params"]
        p.update(frequency_mhz=band, substrate=stack)
        if kind != NFC:
            p["feedline"] = _cpwg(er, height_mm)
        if kind in (PCB, CHIP):
            p["matching"] = ["C_m1", "L_m1", "C_m2"]
        depth = part.get("clearance_mm", 0)
        width = part.get("reference_width_mm", 20)
        if kind == PCB:
            # First-order open trace loading. The ground void and packaging
            # require trimming on a real board, even for the same laminate.
            eff = (er + 1 + (er - 1) / math.sqrt(1 + 12 * height_mm / .5)) / 2
            length = 299792.458 / (4 * band * math.sqrt(eff))
            p.update(effective_er=round(eff, 6), arm_mm=round(length, 6))
            depth, width = 9, 32
        if kind == NFC:
            depth, width = 36, 36
            # Modified Wheeler, square spiral. No parasitic C or reader load.
            outer, inner, turns = 30.5, 22.3, 4
            rho = (outer - inner) / (outer + inner)
            inductance = 2.34 * 4e-7 * math.pi * turns**2 * (outer + inner) / 2000 / (1 + 2.75 * rho)
            p.update(matching=["C_tune", "R_damp"], turns=turns, pitch_mm=1.2, trace_mm=.5,
                     inductance_uh=round(inductance * 1e6, 5),
                     tuning_pf=round(1e12 / ((2 * math.pi * band * 1e6)**2 * inductance), 3),
                     resonance="series" if "series" in clause else "parallel")
        # Leave 0.1 mm beyond the rule area and 0.5 mm at the board edge.
        plane_start = max(.5, depth + .1)
        ground = counterpoise_mm
        if ground is None:
            ground = round(size.get("height_mm", depth + 41) - plane_start - .5, 6)
        elif "height_mm" in size and round(plane_start + ground + .5, 6) > size["height_mm"]:
            raise ValueError("Counterpoise does not fit board height")
        if not part.get("min_counterpoise_mm", 30) <= ground <= 500:
            raise ValueError("Insufficient or invalid ground-plane counterpoise length")
        w = size.get("width_mm", width)
        if not width <= w <= 500:
            raise ValueError("Insufficient or invalid board width for RF clearance")
        p.update(width_mm=w, board_height_mm=round(plane_start + ground + .5, 6),
                 plane_start_mm=plane_start, counterpoise_mm=ground,
                 clearance_mm=depth)
    return result


def _uid(key):
    return f'(uuid "{uuid.uuid5(uuid.NAMESPACE_URL, "rf722/" + key)}")'


def _pts(points):
    return "(pts " + " ".join(f"(xy {_xy(x, y)})" for x, y in points) + ")"


def _rect(x0, y0, x1, y1):
    return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]


def _strip(points, width=.5):
    # Overlapping solid polygons preserve the bends in the item 558 exporter.
    r = width / 2
    return [_rect(min(x, u)-r, min(y, v)-r, max(x, u)+r, max(y, v)+r)
            for (x, y), (u, v) in zip(points, points[1:])]


class _Coupon:
    def __init__(self, block):
        self.block = block
        self.p = block["params"]
        self.stack = self.p["substrate"]
        self.layers = self.stack["layers"]
        self.w, self.h = self.p["width_mm"], self.p["board_height_mm"]
        self.x, self.d = self.w/2, self.p["clearance_mm"]
        self.components, self.items, self.series, self.keepouts = [], [], [], []
        self.nets, self.library = {}, {}
        self.plane = _rect(.5, self.p["plane_start_mm"], self.w-.5, self.h-.5)
        kind = block["kind"]
        if kind == NFC:
            self.coil()
        elif kind == COAX:
            self.launch()
        else:
            self.antenna()
        self.part("J1", "PORT", self.x, self.port_y, "RF", "GND")
        self.ground(self.x+4, self.port_y, self.x+5, self.port_y)
        self.pour(self.layers[1], self.plane, "plane")

    def net(self, name):
        return self.nets.setdefault(name, len(self.nets) + 1)

    def track(self, net, a, b, width=.5, layer="F.Cu"):
        self.items.append(f'(segment (start {_xy(*a)}) (end {_xy(*b)}) (width {_num(width)}) '
                          f'(layer "{layer}") (net {self.net(net)}) {_uid(str(len(self.items)))})')

    def via(self, x, y):
        self.items.append(f'(via (at {_xy(x, y)}) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") '
                          f'(net {self.net("GND")}) {_uid(str(len(self.items)))})')

    def ground(self, x, y, u, v):
        self.track("GND", (x, y), (u, v))
        self.via(u, v)

    def keepout(self, name, box, layers, pads=False):
        self.keepouts.append(dict(name=name, box_mm=box, layers=layers))
        for layer in layers:
            self.items.append(f'(zone (net 0) (net_name "") (layer "{layer}") {_uid(name+layer)} '
                              f'(name "{name}") (hatch edge 0.5) (connect_pads (clearance 0)) '
                              '(min_thickness 0.1) (keepout (copperpour not_allowed) '
                              '(tracks not_allowed) (vias not_allowed) '
                              f'(pads {"not_allowed" if pads else "allowed"}) (footprints allowed)) '
                              f'(polygon {_pts(_rect(*box))}))')

    def part(self, ref, key, x, y, a, b, *, vertical=False, value=None, polygons=None, end=None, anchor=0):
        part = RF_CATALOG[key]
        nets = {"1": a, "2": b}
        value = value or key
        role = {"C_tune1": "C_tune", "R_damp1": "R_damp"}.get(ref, ref)
        self.components.append(dict(ref=ref, role=role, part_id=key, value=value, connections=nets,
                                    footprint="RF:" + key, catalog_sha256=part["sha256"],
                                    x_mm=x, y_mm=y))
        lines = [f'(footprint "RF:{key}" (layer "F.Cu") {_uid(ref)} (at {_xy(x, y)})']
        for field, label in (("Reference", ref), ("Value", value)):
            lines.append(f'(property "{field}" "{label}" (at 0 0 0) (layer "F.Fab") '
                         f'(hide yes) {_uid(ref+field)} (effects (font (size 1 1))))')
        pads = part["pads"]
        if end:
            # A shorted IFA and a continuous loop both have a deliberate DC
            # path between their terminals. Declare it only inside this part.
            lines.append('(net_tie_pad_groups "1,2")')
            pads = [dict(number=n, x_mm=u, y_mm=v, width_mm=.5, height_mm=.5, layer="F.Cu")
                    for n, (u, v) in (("1", (0, 0)), ("2", end))]
        for i, pad in enumerate(pads):
            n, layer = pad["number"], pad["layer"]
            u, v = pad["x_mm"], pad["y_mm"]
            w, h = pad["width_mm"], pad["height_mm"]
            if vertical:
                u, v, w, h = v, u, h, w
            shape, extra = "rect", ""
            side = layer[0]
            layers = f'"{layer}"'
            if not end:
                layers += f' "{side}.Mask"'
                if key != "PORT":
                    layers += f' "{side}.Paste"'
            if polygons and n == "1":
                shape, layers = "custom", '"F.Cu"'
                if not end:
                    # Mask and stencil expose the specified land only. The
                    # copper neck crosses the no-track area as part of pin 1.
                    for face in ("F.Mask", "F.Paste"):
                        lines.append(f'(fp_rect (start {_xy(-w/2, -h/2)}) (end {_xy(w/2, h/2)}) '
                                     f'(stroke (width 0) (type solid)) (fill yes) (layer "{face}") {_uid(ref+face)})')
                # Item 537 follows track endpoints from the circular anchor.
                # Place that anchor at the end of the neck or launch taper.
                v = anchor
                w = h = .15 if anchor else .5
                polygons = [[(px, py-anchor) for px, py in poly] for poly in polygons]
                extra = " (options (clearance outline) (anchor circle)) (primitives " + " ".join(
                    f"(gr_poly {_pts(poly)} (width 0) (fill yes))" for poly in polygons) + ")"
            name = nets[n] or f"unconnected-({ref}-NC-Pad{n})"
            net = f' (net {self.net(name)} "{name}")'
            lines.append(f'(pad "{n}" smd {shape} (at {_xy(u, v)}) (size {_xy(w, h)}) '
                         f'(layers {layers}){net}{extra} {_uid(ref+str(i))})')
        self.items.append("\n    ".join(lines) + ")")
        # Project-local libraries let ERC resolve the same pad numbers and
        # allow replacement from the library without importing board nets.
        pattern = "\n".join(lines[3:])
        pattern = re.sub(r' \(net [0-9]+ "[^"]+"\)', "", pattern)
        self.library[f"RF.pretty/{key}.kicad_mod"] = (
            f'(footprint "{key}" (version 20260206) (generator "hyperroute") (layer "F.Cu")\n'
            f'{pattern})\n').encode()

    def feed(self, start):
        """Uniform section with two grounded side strips and through fences."""
        f = self.p["feedline"]
        w = f["width_mm"]
        x, stop = self.x, start + 15
        self.port_y = stop + 2
        self.track("RF", (x, start), (x, self.port_y), w)
        for side in (-1, 1):
            u = x + side * (w/2 + f["gap_mm"] + .7)
            self.pour("F.Cu", _rect(u-.7, start-.4, u+.7, stop+.4), "side" + str(side))
            for i in range(7):
                self.via(u, start + i * 2.5)

    def antenna(self):
        x, d = self.x, self.d
        part = self.block["catalog"]
        self.keepout("antenna", [0, 0, self.w, d], ["F.Cu"])
        self.keepout("antenna", [0, 0, self.w, d], self.layers[1:], True)
        if self.block["kind"] == PCB:
            self.ay = d + .65
            # The short runs parallel to the feed stem. Fold the open arm
            # into an odd number of runs, preserving its total centre length.
            runs = 3 if part["part_id"] == "MIFA" else 7
            step = 1
            stem = self.ay - 1.5
            # Leave clearance between the returning bends and the stem.
            shift = 1.5
            run = (self.p["arm_mm"] - stem - step*(runs-1) - shift) / runs
            points = [(0, 0), (0, -stem)]
            for i in range(runs):
                if i:
                    points.append((points[-1][0], -stem + i*step))
                points.append((shift + (run if i % 2 == 0 else 0), -stem + i*step))
            copper = _strip(points) + _strip([(0, -stem), (-2.5, -stem), (-2.5, 0)])
            self.part("AE1", part["part_id"], x, self.ay, "ANT", "GND",
                      polygons=copper, end=(-2.5, 0))
            self.ground(x-2.5, self.ay, x-3.5, self.ay)
        else:
            pin = part["pads"][0]
            w, h = pin["width_mm"], pin["height_mm"]
            self.ay = d - 1 - h/2
            copper = [_rect(-w/2, -h/2, w/2, h/2), _rect(-.25, 0, .25, d+.6-self.ay)]
            self.part("AE1", part["part_id"], x, self.ay, "ANT", None,
                      polygons=copper, anchor=d+.6-self.ay)
            self.ay = d+.6
        self.track("ANT", (x, self.ay), (x, d+3.6))
        self.part("L_m1", "L", x, d+3.6, "ANT", "RF", vertical=True, value="0R link - tune")
        self.series.append("L_m1")
        for ref, net, y in (("C_m2", "ANT", d+1.7), ("C_m1", "RF", d+7)):
            self.part(ref, "C", x, y, net, "GND", value="DNP - tune")
            self.ground(x+1.55, y, x+2.55, y)
        self.track("RF", (x, d+5.175), (x, d+9), min(.5, self.p["feedline"]["width_mm"]))
        self.feed(d+9)

    def launch(self):
        part = self.block["catalog"]
        key = part["part_id"]
        x = self.x
        self.ay = 3.1 if key == "132289" else 4
        pin = part["pads"][0]
        a, y = pin["width_mm"]/2 + .25, self.ay + pin["height_mm"]/2
        self.keepout("antipad", [x-a, 0, x+a, y+.25], [self.layers[1]], True)
        self.plane[1:1] = [(x-a-.1, .5), (x-a-.1, y+.35), (x+a+.1, y+.35), (x+a+.1, .5)]
        if key != "132289":
            half, top = (.94, 1.38) if key == "U.FL-R-SMT-1" else (.65, 2.29)
            bottom = 3.70 if key == "20449" else 3.46
            self.keepout("under body", [x-half, top, x+half, bottom], ["F.Cu"], True)
            if key == "20449":
                self.items.append(f'(gr_rect (start {_xy(x-half, top)}) (end {_xy(x+half, bottom)}) '
                                  f'(stroke (width 0) (type solid)) (fill yes) (layer "F.Mask") {_uid("body")})')
        for pad in part["pads"][1:]:
            u, v = pad["x_mm"], self.ay + pad["y_mm"]
            endpoint = (x + u + math.copysign(1.5, u), v) if u else (x+1.5, v-.9)
            self.track("GND", (x+u, v), endpoint, layer=pad["layer"])
            if pad["layer"] == "F.Cu":
                self.via(*endpoint)
        # The taper is one exact solid polygon, with no paste beyond the
        # signal land. Both flanks have a grounded return and stitching.
        half = pin["width_mm"]/2
        tail = self.p["feedline"]["width_mm"]/2
        tip = pin["height_mm"]/2
        taper = [(-half, -tip), (half, -tip), (half, tip), (tail, tip+3),
                 (-tail, tip+3), (-half, tip)]
        self.part("AE1", key, x, self.ay, "RF", "GND", polygons=[taper], anchor=tip+3)
        self.ay = y+3
        for side in (-1, 1):
            u = x + side * (half + 1.1)
            v = x + side * (tail + 1.1)
            self.ground(u, y+.55, v, y+2.1)
            self.via(u, y+.55)
        self.feed(self.ay)

    def coil(self):
        x, d = self.x, self.d
        self.ay = 34.2
        pitch = self.p["pitch_mm"]
        points = [(0, 0)]
        for i in range(self.p["turns"]):
            a, b = i*pitch, 30+pitch-i*pitch
            points.extend([(a, -b), (b, -b), (b, -a-pitch), (a+pitch, -a-pitch)])
        u, v = points[-1]
        self.part("AE1", "ISO14443", x-15, self.ay, "ANT", "GND",
                  polygons=_strip(points), end=(u, v))
        self.keepout("aperture", [x-8.5, 8.5, x+10, 27.5], self.layers, True)
        # Bring the inner terminal back underneath the turns, outside the aperture.
        tx, ty = x-15+u, self.ay+v
        self.ground(tx, ty, tx, ty-1)
        self.track("GND", (tx, ty-1), (tx, d+1), layer="B.Cu")
        if len(self.layers) == 4:
            self.via(tx, d+1)
        self.track("ANT", (x-15, self.ay), (x-15, d+2))
        self.track("ANT", (x-15, d+2), (x, d+2))
        series = self.p["resonance"] == "series"
        self.part("C_tune1", "C", x, d+2, "ANT", "TANK" if series else "GND",
                  vertical=series, value=f'{self.p["tuning_pf"]}pF - tune')
        if series:
            self.series.append("C_tune1")
        else:
            self.ground(x+1.55, d+2, x+2.55, d+2)
        self.track("TANK" if series else "ANT", (x, d+2+(1.55 if series else 0)), (x, d+6))
        self.part("R_damp1", "R", x, d+6, "TANK" if series else "ANT", "RF",
                  vertical=True, value="Damping - tune")
        self.series.append("R_damp1")
        self.port_y = d+12
        self.track("RF", (x, d+7.65), (x, self.port_y))

    def pour(self, layer, points, key):
        # Pre-fill the explicit, obstacle-free polygons so the native cutout
        # sees actual copper even before the first interactive KiCad refill.
        shape = _pts(points)
        self.items.append(
            f'(zone (net {self.net("GND")}) (net_name "GND") (layer "{layer}") {_uid(key)} '
            '(hatch edge 0.5) (connect_pads yes (clearance 0.24)) (min_thickness 0.15) '
            '(fill yes (thermal_gap 0.25) (thermal_bridge_width 0.3)) '
            f'(polygon {shape}) (filled_polygon (layer "{layer}") {shape}))')

    def pcb(self):
        t = self.stack["thickness_mm"]
        layers, setup = _stack(len(self.layers), t)
        setup = setup.replace("(epsilon_r 4.5)", f'(epsilon_r {_num(self.stack["er"])})')
        if len(self.layers) == 4:
            h = self.stack["height_mm"]
            for i, height in enumerate((h, t-.16-2*h, h), 1):
                setup = re.sub(rf'(layer "dielectric {i}" .*?\(thickness )[^)]+',
                               rf'\g<1>{_num(height)}', setup)
        lines = ['(kicad_pcb (version 20260206) (generator "HyperRoute")',
                 f'(general (thickness {_num(t)}))',
                 f'(title_block (title "RF review required") (comment 1 "{RF_STATUS}") (comment 2 "{NOTICE}"))',
                 layers, setup, '(net 0 "")']
        lines.extend(f'(net {n} "{name}")' for name, n in self.nets.items())
        lines.extend(_outline(self.w, self.h, 0, _uid))
        return ("\n  ".join([*lines, *self.items]) + "\n)\n").encode()

    def requests(self, board):
        # The CLI rejects extensions, including hashes, in its request JSON.
        # Keep the hash and safety envelope outside both native payloads.
        def terminal(number, net):
            return dict(pad=dict(ref="J1", number=number), net=net, layer="F.Cu")

        port = {"name": "feed", "signal": terminal("1", "RF"), "return": terminal("2", "GND")}
        em = dict(box_nm=[0, 0, round(self.w*1e6), round(self.h*1e6)], margin_nm=500000,
                  boundary_padding_nm=2000000, plating_nm=20000, ports=[port])
        ax = next(c["x_mm"] for c in self.components if c["ref"] == "AE1")

        def local(box):
            return [round(n-o, 6) for n, o in zip(box, (ax, self.ay, ax, self.ay))]

        layers = []
        for layer in self.layers:
            forbidden = []
            for area in self.keepouts:
                if layer not in area["layers"]:
                    continue
                # The antenna itself occupies F.Cu. Only reserve the flanks
                # on that face. Other layers must be completely clear.
                if layer == "F.Cu" and area["name"] == "antenna":
                    right = 9 if self.block["kind"] == PCB else 2
                    forbidden.extend([local([0, 0, self.x-4, self.d]),
                                      local([self.x+right, 0, self.w, self.d])])
                else:
                    forbidden.append(local(area["box_mm"]))
            ground = []
            if layer == self.layers[1]:
                ground.append(local([self.x-2, self.port_y-4, self.x+2, self.port_y+1]))
            layers.append(dict(layer=layer, forbidden_copper=forbidden, required_ground=ground))
        rule = dict(source=self.block["catalog"]["source"], revision=self.block["catalog"]["sha256"],
                    units="mm", edge_y=-self.ay, tolerance=.05, return_margin=.25, layers=layers)
        audit = dict(antenna=dict(ref="AE1", number="1"), radio=dict(ref="J1", number="1"),
                     matching=[{"ref": ref, "in": "1", "out": "2"} for ref in self.series],
                     ground_nets=["GND"], board_edge=dict(a_um=[0, 0], b_um=[self.w*1000, 0]), rule=rule)
        digest = _sha(board)
        return dict(**_review(), board_sha256=digest, keepouts=self.keepouts, block=self.block["id"],
                    antenna_feed_audit=dict(**_review(), board_sha256=digest, request=audit,
                                            limits="Bare microstrip only. Review CPWG, shunts and bends separately."),
                    em_cutout=dict(**_review(), board_sha256=digest, schema="kr.em3d.cutout", version=1,
                                   request=em, request_sha256=_sha(sch._json(em))))


def _schematic(components):
    """Use Studio's pin and symbol rendering without changing its global catalog."""
    definitions, body = {}, []
    root = str(uuid.uuid5(uuid.NAMESPACE_URL, "rf722/sheet"))
    for i, component in enumerate(components):
        key, ref = component["part_id"], component["ref"]
        pins = [dict(number=n, name=name, type="passive")
                for n, name in RF_CATALOG[key]["pinout"].items()]
        symbol, ends, _ = sch._symbol(key, dict(pins=pins, prefix=ref[0], footprint=component["footprint"]))
        definitions[key] = symbol
        x, y = 52, 20 + i*16
        body.extend([f'(symbol (lib_id "RF:{key}") (at {sch._xy(x, y)} 0) (unit 1)',
                     f'(in_bom yes) (on_board yes) {_uid("symbol/" + ref)}',
                     sch._property("Reference", ref, x, y-5),
                     sch._property("Value", component["value"], x, y-3),
                     sch._property("Footprint", component["footprint"], x, y, True),
                     f'(instances (project "rf" (path "/{root}" (reference "{ref}") (unit 1)))))'])
        for n, dx, dy, side in ends:
            net = component["connections"][n]
            pos = sch._xy(x+dx, y+dy)
            ident = _uid("pin/" + ref + n)
            if net is None:
                body.append(f'(no_connect (at {pos}) {ident})')
            else:
                angle, align = (180, "right") if side < 0 else (0, "left")
                body.append(f'(global_label "{net}" (shape passive) (at {pos} {angle}) '
                            f'(effects (font (size 1 1)) (justify {align})) {ident})')
    library = "\n".join(f'(symbol "{k}" {v}' for k, v in definitions.items())
    embedded = "\n".join(f'(symbol "RF:{k}" {v}' for k, v in definitions.items())
    sheet = [f'(kicad_sch (version 20260306) (generator "hyperroute") (uuid "{root}")',
             '(paper "A4")', f'(title_block (title "RF review required") (comment 1 "{RF_STATUS}") '
             f'(comment 2 "{NOTICE}"))', f'(lib_symbols {embedded})', *body,
             '(sheet_instances (path "/" (page "1"))))']
    return {"rf.kicad_sch": ("\n".join(sheet) + "\n").encode(),
            "RF.kicad_sym": f'(kicad_symbol_lib (version 20251024) (generator "hyperroute")\n{library})\n'.encode(),
            "sym-lib-table": (b'(sym_lib_table (version 7) (lib (name "RF") (type "KiCad") '
                              b'(uri "${KIPRJMOD}/RF.kicad_sym") (options "") (descr "")))\n')}


def build_rf_project(prompt, out_dir, **options):
    """Compile from the brief, never from editable status or footprint fields."""
    result = compile_rf_blocks(prompt, **options)
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=False)
    for block in result["blocks"]:
        if block["kind"] == PLACEHOLDER:
            continue
        coupon = _Coupon(block)
        pcb = coupon.pcb()
        report = coupon.requests(pcb)
        block["board_sha256"] = report["board_sha256"]
        folder = out / block["id"]
        folder.mkdir()
        (folder / "RF.pretty").mkdir()
        files = {**_schematic(coupon.components), **coupon.library,
                 "rf.kicad_pro": b"{}\n", "rf.kicad_pcb": pcb,
                 "fp-lib-table": (b'(fp_lib_table (version 7) (lib (name "RF") (type "KiCad") '
                                  b'(uri "${KIPRJMOD}/RF.pretty") (options "") (descr "")))\n'),
                 "report.json": sch._json(report),
                 "em_request.json": sch._json(report["em_cutout"]["request"]),
                 "antenna_feed_audit.json": sch._json(report["antenna_feed_audit"]),
                 "bom.json": sch._json(dict(**_review(), items=coupon.components))}
        for name, data in files.items():
            (folder / name).write_bytes(data)
    (out / "rf_blocks.json").write_bytes(sch._json(result))
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prompt", required=True)
    parser.add_argument("--out-dir", required=True)
    args = parser.parse_args(argv)
    result = build_rf_project(args.prompt, args.out_dir)
    print(sch._json(result).decode(), end="")
    return int(result["status"] == "refused" or any(b["kind"] == PLACEHOLDER for b in result["blocks"]))


if __name__ == "__main__":
    raise SystemExit(main())
