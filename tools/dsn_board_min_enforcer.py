# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Apply KiCad project floors to an unrouted SWIG-free DSN, preserving source spans."""
import argparse
from decimal import Decimal
import json
from pathlib import Path
import re

from kicad_noswig import parse_sexpr


# Only these clearance switches exist in the current router. The geometry
# switches describe the exporter contract and must not be passed to that binary.
CLEARANCES = {
    "min_copper_edge_clearance": "--edge-clearance-um",
    "min_clearance": "--min-clearance-um",
    "min_hole_clearance": "--hole-clearance-um",
    "min_hole_to_hole": "--hole-to-hole-um",
}
GEOMETRY = {
    "min_track_width": "--min-track-width-um",
    "min_via_diameter": "--min-via-diameter-um",
    "min_via_annular_width": "--min-via-annular-width-um",
    "min_through_hole_diameter": "--min-through-hole-diameter-um",
}
VIA = re.compile(r"(Via\[\d+-\d+\]_)(\d+(?:\.\d+)?):(\d+(?:\.\d+)?)_um")


def number(value):
    if not value:
        return "0"
    return format(value.normalize(), "f")


def project_floors(project):
    rules = json.loads(Path(project).read_bytes(), parse_float=Decimal)["board"]["design_settings"]["rules"]
    floors = {}
    for key in CLEARANCES | GEOMETRY:
        if key in rules:
            v = rules[key]
            if type(v) not in (int, Decimal) or not Decimal(v).is_finite() or v < 0:
                raise ValueError(f"Invalid board minimum {key}")
            floors[key] = Decimal(v) * 1000
    return floors


def enforce(text, floors):
    """Return edited DSN and JSON-safe before/after dimensions in exact decimal µm."""
    # Specctra declares the quote delimiter with a lone double quote.
    masked = text.replace('(string_quote ")', '(string_quote _)', 1)
    root, = parse_sexpr(masked)
    if root.head != "pcb" or not root.find("unit") or root.find("unit").atom(1) != "um":
        raise ValueError("Expected a SWIG-free DSN in um")
    structure, library, network = (root.find(k) for k in ("structure", "library", "network"))
    if not all((structure, library, network)) or not structure.find("via"):
        raise ValueError("Missing SWIG-free DSN section or via list")

    def flags(switches):
        return [arg for key, flag in switches.items() if key in floors for arg in (flag, number(floors[key]))]

    diagnostics = dict(floors_um={k: number(v) for k, v in floors.items()},
                       router_args=flags(CLEARANCES), exporter_args=flags(GEOMETRY),
                       vias=[], rules=[])
    edits = []

    def replace(node, value):
        edits.append((node.start, node.end, value))

    via_names = {}
    seen = set()
    for token in structure.find("via").items[1:]:
        match = VIA.fullmatch(token.value)
        if not match or token.value in via_names:
            raise ValueError(f"Invalid via declaration {token.value}")
        prefix, diameter, drill = match.groups()
        hole = max(Decimal(drill), floors.get("min_through_hole_diameter", 0))
        size = max(Decimal(diameter), floors.get("min_via_diameter", 0),
                   hole + 2 * floors.get("min_via_annular_width", 0))
        name = token.value
        if size != Decimal(diameter) or hole != Decimal(drill):
            name = f"{prefix}{number(size)}:{number(hole)}_um"
            diagnostics["vias"].append(dict(before=token.value, after=name,
                                             annular_um=number((size - hole) / 2)))
        via_names[token.value] = name, size
        if name in seen:
            replace(token, "")
        elif name != token.value:
            replace(token, name)
        seen.add(name)

    # Coalescing two classes can leave one effective stack. Retain exactly
    # one definition and update all class references, never footprint pads.
    seen.clear()
    defined = set()
    for stack in library.find_all("padstack"):
        old = stack.atom(1)
        if old not in via_names:
            continue
        name, size = via_names[old]
        shapes = stack.find_all("shape")
        if old in defined or not shapes or any(not s.find("circle") for s in shapes):
            raise ValueError(f"Invalid via padstack {old}")
        defined.add(old)
        if name in seen:
            replace(stack, "")
            continue
        seen.add(name)
        if old != name:
            replace(stack.items[1], name)
        for shape in shapes:
            circle = shape.find("circle")
            if Decimal(circle.atom(2)) != Decimal(VIA.fullmatch(old).group(2)):
                raise ValueError(f"Inconsistent via diameter {old}")
            if Decimal(circle.atom(2)) != size:
                replace(circle.items[2], number(size))
    if defined != via_names.keys():
        raise ValueError("Missing via padstack")

    for owner in [structure, *network.find_all("class")]:
        if owner is not structure:
            circuit = owner.find("circuit")
            via = circuit and circuit.find("use_via")
            if not via or via.atom(1) not in via_names:
                raise ValueError("Missing or unknown class via")
            name, _ = via_names[via.atom(1)]
            if name != via.atom(1):
                replace(via.items[1], name)
        rule = owner.find("rule")
        if not rule or not rule.find("width"):
            raise ValueError("Missing routing width")
        for field, key in (("width", "min_track_width"), ("clearance", "min_clearance")):
            # Preserve typed exceptions such as smd_smd. The global router
            # clearance switch continues to apply to every copper pair.
            for node in rule.find_all(field):
                floor = floors.get(key, Decimal(0))
                if len(node.items) == 2 and Decimal(node.atom(1)) < floor:
                    diagnostics["rules"].append(dict(scope=owner.head, name=owner.atom(1),
                                                      field=field, before_um=node.atom(1),
                                                      after_um=number(floor)))
                    replace(node.items[1], number(floor))

    wiring = root.find("wiring")
    if diagnostics["vias"] and wiring and wiring.find("via"):
        raise ValueError("Refusing to resize existing routed vias")
    for start, end, value in sorted(edits, reverse=True):
        text = text[:start] + value + text[end:]
    return text, diagnostics


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dsn", type=Path)
    parser.add_argument("project", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args(argv)
    text, diagnostics = enforce(args.dsn.read_bytes().decode(), project_floors(args.project))
    args.output.write_bytes(text.encode())
    print(json.dumps(diagnostics, sort_keys=True))


if __name__ == "__main__":
    main()
