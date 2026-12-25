#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Release package manifest and lost-intent check (plan item 270).

`tools/fab_output_check.py` uses this module to write and to check a release package.
The module reads the board file and the files that `kicad-cli` made. It does three jobs:

1. Find each special feature of the board in the exported files. A feature is carried only if
   a file has it at the correct position. No table says what a format can carry, because
   KiCad writes some features for a via and not for a pad.
2. Write a manifest with the same bytes for the same files. It has no time and no folder name.
3. Check that the files agree with the manifest and with each other.

It does not import `pcbnew` and does not start a program.
"""
from __future__ import annotations

from collections import defaultdict
import csv
import hashlib
import json
import math
import os
import re
from typing import Any, Callable

import fab_outline
from kicad_noswig import SExpr, kicad_rotate, parse_sexpr

MANIFEST_NAME = "release-manifest.json"
MANIFEST_KIND = "hyperroute-release-manifest"
MANIFEST_SCHEMA_VERSION = 2

REQUIRED_FORMATS = ("gerber", "excellon", "ipcd356")
OPTIONAL_FORMATS = ("position", "via-protection")
DEFAULT_FORMATS = REQUIRED_FORMATS + ("position",)

# Each feature that this module looks for, and the reason to give when no file carries it.
LOST_REASONS = {
    "assembly_dnp": "No position file shows which parts to leave out.",
    "assembly_variant": "No position file shows the parts of the variant.",
    "assembly_variant_fields": "The package has no bill of materials for the changed part fields.",
    "backdrill": "No drill file has this backdrill.",
    "castellated_edge": "The Gerber job file does not state castellated pads.",
    "castellated_pad": "No drill tool has the castellated attribute at this pad.",
    "copper_finish": "The Gerber job file does not state this copper finish.",
    "edge_connector": "The Gerber job file does not state this edge connector.",
    "edge_plating": "The Gerber job file does not state edge plating.",
    "impedance_control": "The Gerber job file does not state impedance control.",
    "microvia": "The drill file gives a microvia the same label as a blind or buried via.",
    "post_machining": "No drill file carries a counterbore or countersink. A comment is not an instruction.",
    "press_fit_pad": "No drill tool has the press-fit attribute at this pad.",
    "stackup_color": "The Gerber job file does not state this colour.",
    "stackup_material": "The Gerber job file does not state this dielectric value.",
    "stackup_thickness": "The Gerber job file does not state this layer thickness.",
    "via_capping": "No via protection file has this via.",
    "via_covering": "No via protection file has this via.",
    "via_filling": "No via protection file has this via.",
    "via_plugging": "No via protection file has this via.",
}

# Excellon and the board file give a position to 1 um. IPC-D-356 has steps of 2.54 um.
HIT_TOL_UM = 1.0
NETLIST_TOL_UM = 3.1
OUTLINE_TOL_UM = 2.0
_NETLIST_MAX_DRILL_FIELD = 9999

_GERBER_ATTR_RE = re.compile(r"%TF[.,](FileFunction|ProjectId),([^*]*)\*%")
_GERBER_ESCAPE_RE = re.compile(r"\\u([0-9A-Fa-f]{4})")
_PROTECTION_RE = re.compile(r"^Other,(Covering|Plugging|Filling|Capping)(?:-(Front|Back))?$")
_FLASH_RE = re.compile(r"^X(-?\d+)Y(-?\d+)D03\*$")
_COPPER_RE = re.compile(r"^Copper,L(\d+)\b")
_NUM = r"-?(?:\d+\.?\d*|\.\d+)"
_DRILL_FUNCTION_RE = re.compile(r"^; #@! TF\.FileFunction,(Plated|NonPlated),(\d+),(\d+)(?:,(\w+))?$")
_DRILL_APERTURE_RE = re.compile(r"^; #@! TA\.AperFunction,(.+)$")
_DRILL_TOOL_RE = re.compile(rf"^T(\d+)C({_NUM})$")
_DRILL_SELECT_RE = re.compile(r"^T(\d+)$")
_DRILL_HIT_RE = re.compile(rf"^X({_NUM})Y({_NUM})(?:G85X({_NUM})Y({_NUM}))?$")
_DRILL_PLAIN = frozenset({"M48", "FMAT,2", "METRIC", "%", "G90", "G05", "M30"})
_UNSTATED = frozenset({"", "None", "Not specified"})


def finding(code: str, message: str, file: str | None = None) -> dict[str, Any]:
    return {"code": f"release.{code}", "file": file, "message": message}


def _sort_findings(findings: list[dict[str, Any]]) -> list[dict[str, Any]]:
    return sorted(findings, key=lambda f: (f["code"], f["file"] or "", f["message"]))


class PointIndex:
    """Find the points near a position without a scan of all points."""

    CELL_UM = 100.0

    def __init__(self, points: list[tuple[float, float]]):
        self.points = points
        self.cells: dict[tuple[int, int], list[int]] = defaultdict(list)
        for index, (x, y) in enumerate(points):
            self.cells[(round(x / self.CELL_UM), round(y / self.CELL_UM))].append(index)

    def near(self, x: float, y: float, tol: float) -> list[int]:
        cx, cy = round(x / self.CELL_UM), round(y / self.CELL_UM)
        return [i for gx in (cx - 1, cx, cx + 1) for gy in (cy - 1, cy, cy + 1)
                for i in self.cells.get((gx, gy), ())
                if abs(x - self.points[i][0]) <= tol and abs(y - self.points[i][1]) <= tol]


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _read_text(path: str) -> str:
    with open(path, "r", encoding="utf-8") as f:
        return f.read()


# ---------------------------------------------------------------------------
# Exported files
# ---------------------------------------------------------------------------

def gerber_attributes(text: str) -> dict[str, str]:
    """Return the first FileFunction and ProjectId of a Gerber file.

    KiCad 10.0.9 writes `%TF,FileFunction` with a comma in the via protection files.
    """
    out: dict[str, str] = {}
    for name, value in _GERBER_ATTR_RE.findall(text):
        out.setdefault(name, value)
    return out


def parse_excellon(text: str) -> dict[str, Any]:
    """Read an Excellon file that `kicad-cli` made. Refuse a line that it does not know."""
    function: tuple[bool, int, int, str] | None = None
    tools: dict[int, dict[str, Any]] = {}
    hits: list[dict[str, Any]] = []
    aperture = ""
    current: int | None = None
    metric = False
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if m := _DRILL_FUNCTION_RE.match(line):
            function = (m[1] == "Plated", int(m[2]), int(m[3]), m[4] or "")
        elif m := _DRILL_APERTURE_RE.match(line):
            aperture = m[1]
        elif not line or line.startswith(";"):
            continue
        elif m := _DRILL_TOOL_RE.match(line):
            tools[int(m[1])] = {"diameter_um": float(m[2]) * 1000.0, "function": aperture}
            aperture = ""
        elif m := _DRILL_SELECT_RE.match(line):
            current = int(m[1])
            if current not in tools:
                raise ValueError(f"line {number}: tool T{current} has no diameter")
        elif m := _DRILL_HIT_RE.match(line):
            if current is None:
                raise ValueError(f"line {number}: a hit comes before a tool")
            x, y = float(m[1]) * 1000.0, float(m[2]) * 1000.0
            x2, y2 = (x, y) if m[3] is None else (float(m[3]) * 1000.0, float(m[4]) * 1000.0)
            hits.append({"tool": current, "x_um": (x + x2) / 2, "y_um": (y + y2) / 2,
                         "slot_um": ((x2 - x) ** 2 + (y2 - y) ** 2) ** 0.5})
        elif line in _DRILL_PLAIN:
            metric = metric or line == "METRIC"
        else:
            raise ValueError(f"line {number}: unknown drill command {line!r}")
    if function is None:
        raise ValueError("no TF.FileFunction attribute")
    if not metric:
        raise ValueError("the units are not METRIC")
    return {"plated": function[0], "from": function[1], "to": function[2], "label": function[3],
            "tools": tools, "hits": hits, "index": PointIndex([(h["x_um"], h["y_um"]) for h in hits])}


def describe_file(path: str) -> tuple[str, str]:
    """Return the format and the purpose of a package file, from its own content."""
    name = os.path.basename(path)
    ext = os.path.splitext(name)[1].lower()
    if ext == ".gbrjob":
        return "gerber-job", "Gerber job: layers, stackup and board data"
    if ext == ".d356":
        return "ipcd356", "IPC-D-356 netlist for the bare-board test"
    if ext == ".csv":
        return "position", "Component positions for assembly"
    if ext == ".drl":
        drill = parse_excellon(_read_text(path))
        kind = "Plated" if drill["plated"] else "NonPlated"
        return "excellon", f"{kind},{drill['from']},{drill['to']},{drill['label']}"
    function = gerber_attributes(_read_text(path)).get("FileFunction")
    if function is None:
        raise ValueError(f"{name}: the purpose of this file is not known")
    if _PROTECTION_RE.match(function):
        return "via-protection", function
    return "gerber", function


def _protection_points(text: str) -> PointIndex:
    if "%FSLAX46Y46*%" not in text or "%MOMM*%" not in text:
        raise ValueError("expected millimetres with six decimals")
    return PointIndex([(int(m[1]) / 1000.0, int(m[2]) / 1000.0)
                       for m in map(_FLASH_RE.match, text.splitlines()) if m])


def _position_refs(text: str) -> set[str]:
    rows = csv.DictReader(text.splitlines())
    if not rows.fieldnames or "Ref" not in rows.fieldnames:
        raise ValueError("the position file has no Ref column")
    return {row["Ref"] for row in rows}


def read_package(directory: str, names: list[str]) -> dict[str, Any]:
    """Read the named files. A file that cannot be read gives a finding, not an exception."""
    pkg: dict[str, Any] = {"files": {}, "gerber": {}, "drill": {}, "job": None, "netlist": None,
                           "position": None, "protection": {}, "findings": []}
    for name in sorted(names):
        path = os.path.join(directory, name)
        try:
            fmt, purpose = describe_file(path)
            if fmt == "excellon":
                pkg["drill"][name] = parse_excellon(_read_text(path))
            elif fmt == "gerber":
                pkg["gerber"][name] = gerber_attributes(_read_text(path))
            elif fmt == "via-protection":
                m = _PROTECTION_RE.match(purpose)
                key = (m[1].lower(), (m[2] or "").lower())
                pkg["protection"][name] = (key, _protection_points(_read_text(path)))
            elif fmt == "gerber-job":
                job = json.loads(_read_text(path))
                if pkg["job"] is not None:
                    raise ValueError("the package has more than one Gerber job file")
                if not isinstance(job, dict) or not isinstance(job.get("GeneralSpecs"), dict):
                    raise ValueError("the job file has no GeneralSpecs")
                entries = job.get("FilesAttributes")
                if not isinstance(job["GeneralSpecs"].get("ProjectId"), dict) or not isinstance(entries, list) \
                        or not all(isinstance(e, dict) for e in entries):
                    raise ValueError("the job file has no valid ProjectId or FilesAttributes")
                pkg["job"] = job
            elif fmt == "ipcd356":
                if pkg["netlist"] is not None:
                    raise ValueError("the package has more than one IPC-D-356 netlist")
                pkg["netlist"] = path
            else:
                pkg["position"] = _position_refs(_read_text(path))
        except (OSError, ValueError) as exc:  # JSONDecodeError and UnicodeDecodeError are ValueErrors.
            pkg["findings"].append(finding("file_unreadable", str(exc), name))
            continue
        pkg["files"][name] = (fmt, purpose)
    return pkg


def drill_table(drills: dict[str, dict[str, Any]]) -> list[dict[str, Any]]:
    table = []
    for name in sorted(drills):
        for number, tool in sorted(drills[name]["tools"].items()):
            hits = [h for h in drills[name]["hits"] if h["tool"] == number]
            table.append({
                "file": name,
                "tool": number,
                "diameter_mm": round(tool["diameter_um"] / 1000.0, 4),
                "function": tool["function"],
                "hits": len(hits),
                "slots": sum(1 for h in hits if h["slot_um"] > 0.0),
            })
    return table


# ---------------------------------------------------------------------------
# Board file
# ---------------------------------------------------------------------------

def _flag(node: SExpr | None) -> bool | None:
    """Read `(filling yes)`. None means that the board default applies."""
    value = node.atom(1) if node else ""
    return {"yes": True, "no": False}.get(value)


def _sides(node: SExpr | None) -> dict[str, bool | None]:
    """Read `(covering (front yes) (back none))` for each side."""
    return {side: _flag(node.find(side)) if node else None for side in ("front", "back")}


def _copper_layers(root: SExpr) -> list[str]:
    layers = root.find("layers")
    names = [n.atom(1) for n in (layers.items[1:] if layers else []) if n.is_list]
    names = [n for n in names if n.endswith(".Cu")]

    def order(name: str) -> int:
        if name in ("F.Cu", "B.Cu"):
            return 0 if name == "F.Cu" else 10_000
        return int(name[2:-3])

    return sorted(names, key=order)


def _stackup(setup: SExpr | None) -> dict[str, Any]:
    """Return each stated stackup layer. Each dielectric sublayer is its own entry."""
    node = setup.find("stackup") if setup else None
    out: dict[str, Any] = {"layers": [], "copper_finish": None, "impedance_control": False,
                           "edge_connector": None, "castellated_pads": False, "edge_plating": False}
    if node is None:
        return out
    for layer in node.find_all("layer"):
        kind = next((i.atom(1) for i in layer.items[1:] if i.is_list and i.head == "type"), "")
        entry = {"name": layer.atom(1), "type": kind}
        for item in layer.items[2:]:
            if not item.is_list:
                if item.value == "addsublayer":
                    out["layers"].append(entry)
                    entry = {"name": layer.atom(1), "type": kind}
            elif item.head == "thickness":
                entry["thickness_mm"] = item.num(1)
            elif item.head in ("epsilon_r", "loss_tangent"):
                entry[item.head] = item.num(1)
            elif item.head in ("material", "color"):
                entry[item.head] = item.atom(1)
        out["layers"].append(entry)
    finish = node.find("copper_finish")
    if finish and finish.atom(1) not in _UNSTATED:
        out["copper_finish"] = finish.atom(1)
    connector = node.find("edge_connector")
    if connector and connector.atom(1) in ("yes", "bevelled"):
        out["edge_connector"] = connector.atom(1)
    out["impedance_control"] = bool(_flag(node.find("dielectric_constraints")))
    out["castellated_pads"] = bool(_flag(node.find("castellated_pads")))
    out["edge_plating"] = bool(_flag(node.find("edge_plating")))
    return out


def _footprint_ref(fp: SExpr) -> str:
    for prop in fp.find_all("property"):
        if prop.atom(1) == "Reference":
            return prop.atom(2)
    return ""


def _hole_features(node: SExpr, label: str, x_mm: float, y_mm: float) -> list[dict[str, Any]]:
    """Return the backdrill and post-machining features of one via or pad."""
    base = {"object": label, "x_mm": x_mm, "y_mm": y_mm}
    out = []
    for key in ("backdrill", "tertiary_drill"):
        if (drill := node.find(key)) is None:
            continue
        size, layers = drill.find("size"), drill.find("layers")
        first, last = (layers.atom(1), layers.atom(2)) if layers else ("", "")
        out.append({**base, "code": "backdrill", "diameter_um": size.num(1) * 1000.0 if size else 0.0,
                    "layers": (first, last), "detail": f"{size.num(1) if size else 0:g} mm, {first} to {last}"})
    for side in ("front", "back"):
        cut = node.find(f"{side}_post_machining")
        if cut and cut.atom(1) in ("counterbore", "countersink"):
            out.append({**base, "code": "post_machining", "detail": f"{side} {cut.atom(1)}"})
    return out


def _via_features(via: SExpr, defaults: dict[str, Any]) -> list[dict[str, Any]]:
    at = via.find("at")
    x, y = (at.num(1), at.num(2)) if at else (0.0, 0.0)
    label = f"via at {x:g}, {y:g} mm"
    base = {"object": label, "x_mm": x, "y_mm": y}
    out = _hole_features(via, label, x, y)
    for kind in ("covering", "plugging"):
        for side, value in _sides(via.find(kind)).items():
            if value if value is not None else defaults[kind][side]:
                out.append({**base, "code": f"via_{kind}", "side": side, "detail": side})
    for kind in ("filling", "capping"):
        value = _flag(via.find(kind))
        if value if value is not None else defaults[kind]:
            out.append({**base, "code": f"via_{kind}", "side": "", "detail": ""})
    if any(not i.is_list and i.value == "micro" for i in via.items[1:]):
        out.append({**base, "code": "microvia", "detail": ""})
    return out


def read_board(path: str, variant: str | None = None) -> dict[str, Any]:
    """Read the identity, the stackup and the special features of a `.kicad_pcb` file."""
    with open(path, "rb") as f:
        data = f.read()
    roots = parse_sexpr(data.decode("utf-8"))
    if len(roots) != 1 or roots[0].head != "kicad_pcb":
        raise ValueError(f"{os.path.basename(path)} is not a KiCad board file")
    root = roots[0]
    setup, general, title = root.find("setup"), root.find("general"), root.find("title_block")

    variants_node = root.find("variants")
    variants = []
    for item in variants_node.find_all("variant") if variants_node else []:
        if name := item.find("name"):
            variants.append(name.atom(1))
    # kicad-cli 10.0.9 accepts an unknown variant name without a message.
    if variant is not None and variant not in variants:
        raise ValueError(f"the board has no variant {variant!r}; it has {sorted(variants)}")

    def title_field(key: str) -> str | None:
        node = title.find(key) if title else None
        return (node.atom(1) or None) if node else None

    defaults: dict[str, Any] = {}
    for kind in ("covering", "plugging"):
        sides = _sides(setup.find(kind) if setup else None)
        defaults[kind] = {side: bool(value) for side, value in sides.items()}
    for kind in ("filling", "capping"):
        defaults[kind] = bool(_flag(setup.find(kind) if setup else None))

    features: list[dict[str, Any]] = []
    for via in root.find_all("via"):
        features.extend(_via_features(via, defaults))
    dnp: list[str] = []
    for fp in root.find_all("footprint"):
        ref = _footprint_ref(fp)
        at = fp.find("at")
        fx, fy, rot = (at.num(1), at.num(2), at.num(3)) if at else (0.0, 0.0, 0.0)
        for pad in fp.find_all("pad"):
            pat = pad.find("at")
            dx, dy = kicad_rotate(pat.num(1), pat.num(2), rot) if pat else (0.0, 0.0)
            x, y = fx + dx, fy + dy
            label = f"{ref}-{pad.atom(1)}"
            features.extend(_hole_features(pad, label, x, y))
            for prop in pad.find_all("property"):
                code = {"pad_prop_castellated": "castellated_pad",
                        "pad_prop_pressfit": "press_fit_pad"}.get(prop.atom(1))
                if code:
                    features.append({"code": code, "object": label, "x_mm": x, "y_mm": y, "detail": ""})
        attr = fp.find("attr")
        left_out = attr is not None and any(i.value == "dnp" for i in attr.items[1:] if not i.is_list)
        for item in fp.find_all("variant"):
            name = item.find("name")
            if variant is None or name is None or name.atom(1) != variant:
                continue
            override = _flag(item.find("dnp"))
            left_out = left_out if override is None else override
            for field in item.find_all("field"):
                fname, value = field.find("name"), field.find("value")
                if fname and fname.atom(1) != "Value":
                    features.append({"code": "assembly_variant_fields", "object": ref,
                                     "detail": f"{fname.atom(1)} = {value.atom(1) if value else ''}"})
        if left_out:
            dnp.append(ref)
            features.append({"code": "assembly_dnp", "object": ref, "detail": ""})
    if variant is not None:
        features.append({"code": "assembly_variant", "object": variant, "detail": ""})

    stackup = _stackup(setup)
    for key, code in (("copper_finish", "copper_finish"), ("impedance_control", "impedance_control"),
                      ("edge_connector", "edge_connector"), ("castellated_pads", "castellated_edge"),
                      ("edge_plating", "edge_plating")):
        if stackup[key]:
            detail = stackup[key] if isinstance(stackup[key], str) else ""
            features.append({"code": code, "object": "board", "detail": detail})

    origin = setup.find("aux_axis_origin") if setup else None
    thickness = general.find("thickness") if general else None
    return {
        "file": os.path.basename(path),
        "sha256": _sha256(data),
        "title": title_field("title"),
        "revision": title_field("rev"),
        "date": title_field("date"),
        "thickness_mm": thickness.num(1) if thickness else None,
        "copper_layers": _copper_layers(root),
        "stackup": stackup,
        "variant": variant,
        "dnp": sorted(dnp),
        "origin_mm": (origin.num(1), origin.num(2)) if origin else (0.0, 0.0),
        "outline_draws_um": fab_outline.board_draws(root),
        "features": features,
    }


# ---------------------------------------------------------------------------
# Lost intent
# ---------------------------------------------------------------------------

def _stack_class(kind: str) -> str:
    lower = kind.lower()
    for word, name in (("copper", "copper"), ("mask", "mask"), ("silk", "silk"),
                       ("legend", "silk"), ("paste", "paste")):
        if word in lower:
            return name
    return "dielectric"


def _job_color(value: str) -> str:
    """KiCad writes a colour of the user as `#RRGGBBAA` in the board and `R1G2B3` in the job."""
    m = re.fullmatch(r"#([0-9A-Fa-f]{2})([0-9A-Fa-f]{2})([0-9A-Fa-f]{2})(?:[0-9A-Fa-f]{2})?", value)
    return "R{}G{}B{}".format(*(int(part, 16) for part in m.groups())) if m else value


def _stackup_features(stackup: dict[str, Any], job: dict[str, Any]) -> list[tuple[dict[str, Any], bool]]:
    """Compare each stated stackup value with the Gerber job file.

    KiCad gives each dielectric an epsilon_r and a loss tangent. They are a requirement only on a board
    with impedance control.
    """
    by_class: dict[str, list[dict[str, Any]]] = defaultdict(list)
    for ply in job.get("MaterialStackup") or []:
        if isinstance(ply, dict):
            by_class[_stack_class(str(ply.get("Type", "")))].append(ply)
    seen: dict[str, int] = defaultdict(int)
    out = []

    def number(value: Any) -> float | None:
        try:
            return float(value)
        except (TypeError, ValueError):
            return None

    for layer in stackup["layers"]:
        cls = _stack_class(layer["type"])
        index = seen[cls]
        seen[cls] += 1
        ply = by_class[cls][index] if index < len(by_class[cls]) else {}
        checks = [("stackup_thickness", "thickness_mm", "Thickness")]
        if cls == "dielectric":
            checks.append(("stackup_material", "material", "Material"))
            if stackup["impedance_control"]:
                checks += [("stackup_material", "epsilon_r", "DielectricConstant"),
                           ("stackup_material", "loss_tangent", "LossTangent")]
        checks.append(("stackup_color", "color", "Color"))
        for code, key, job_key in checks:
            value = layer.get(key)
            if value is None or value in _UNSTATED or (key != "material" and value == 0):
                continue
            if isinstance(value, float):
                stated = number(ply.get(job_key))
                carried = stated is not None and abs(stated - value) <= 1e-4
            else:
                carried = ply.get(job_key) == (_job_color(value) if key == "color" else value)
            out.append(({"code": code, "object": layer["name"], "detail": f"{key} {value}"}, carried))
    return out


def _carrier(feature: dict[str, Any], board: dict[str, Any], pkg: dict[str, Any]) -> list[str]:
    """Return the files that carry one feature, or an empty list."""
    code = feature["code"]
    job = pkg["job"] or {}
    specs = job.get("GeneralSpecs", {})
    job_names = [n for n, (fmt, _) in pkg["files"].items() if fmt == "gerber-job"]
    position_names = [n for n, (fmt, _) in pkg["files"].items() if fmt == "position"]
    job_value = {
        "copper_finish": lambda: specs.get("Finish") == feature["detail"],
        "impedance_control": lambda: specs.get("ImpedanceControlled") is True,
        "edge_plating": lambda: specs.get("EdgePlating") is True,
        "castellated_edge": lambda: specs.get("Castellated") is True,
        "edge_connector": lambda: specs.get("EdgeConnector") is True and (
            feature["detail"] != "bevelled" or specs.get("EdgeConnectorBevelled") is True),
    }
    if code in job_value:
        return job_names if job_value[code]() else []
    if code == "assembly_variant":
        return position_names
    if code == "assembly_dnp":
        refs = pkg["position"]
        return position_names if refs is not None and feature["object"] not in refs else []
    if code in ("microvia", "post_machining", "assembly_variant_fields"):
        return []

    ox, oy = board["origin_mm"]
    x, y = (feature["x_mm"] - ox) * 1000.0, (oy - feature["y_mm"]) * 1000.0
    if code.startswith("via_"):
        key = (code[len("via_"):], feature["side"])
        return [name for name, (kind, points) in sorted(pkg["protection"].items())
                if kind == key and points.near(x, y, HIT_TOL_UM)]

    found = []
    for name, drill in sorted(pkg["drill"].items()):
        for index in drill["index"].near(x, y, HIT_TOL_UM):
            tool = drill["tools"][drill["hits"][index]["tool"]]
            if code == "backdrill":
                copper = board["copper_layers"]
                span = sorted(copper.index(n) + 1 if n in copper else 0 for n in feature["layers"])
                match = ("BackDrill" in tool["function"]
                         and abs(tool["diameter_um"] - feature["diameter_um"]) <= HIT_TOL_UM
                         and span == sorted((drill["from"], drill["to"])))
            else:
                # "CastelletedDrill" is the spelling that KiCad writes.
                word = {"castellated_pad": "CastelletedDrill", "press_fit_pad": "PressFit"}[code]
                match = word in tool["function"].split(",")
            if match:
                found.append(name)
                break
    return found


def compare_intent(board: dict[str, Any], pkg: dict[str, Any]) -> dict[str, list[dict[str, Any]]]:
    """Put each board feature in the list of carried or lost features."""
    results = [(f, _carrier(f, board, pkg)) for f in board["features"]]
    job_names = [n for n, (fmt, _) in pkg["files"].items() if fmt == "gerber-job"]
    results += [(f, job_names if ok else [])
                for f, ok in _stackup_features(board["stackup"], pkg["job"] or {})]

    carried: dict[str, dict[str, Any]] = {}
    lost: dict[str, dict[str, Any]] = {}
    for feature, files in results:
        code = feature["code"]
        if files:
            entry = carried.setdefault(code, {"code": code, "count": 0, "files": []})
            entry["files"] = sorted(set(entry["files"]) | set(files))
        else:
            entry = lost.setdefault(code, {"code": code, "count": 0, "reason": LOST_REASONS[code], "objects": []})
            entry["objects"].append({"object": feature["object"], "detail": feature["detail"]})
        entry["count"] += 1
    for entry in lost.values():
        entry["objects"].sort(key=lambda o: (o["object"], o["detail"]))
    return {"carried": [carried[c] for c in sorted(carried)], "lost": [lost[c] for c in sorted(lost)]}


def parse_formats(value: str) -> tuple[str, ...]:
    chosen = [part.strip() for part in value.split(",") if part.strip()]
    known = REQUIRED_FORMATS + OPTIONAL_FORMATS
    if unknown := sorted(set(chosen) - set(known)):
        raise ValueError(f"unknown package format {unknown}; use {', '.join(known)}")
    if missing := [name for name in REQUIRED_FORMATS if name not in chosen]:
        raise ValueError(f"a release package must have {', '.join(missing)}")
    return tuple(name for name in known if name in chosen)


def parse_accepted(value: str) -> frozenset[str]:
    codes = frozenset(part.strip() for part in value.split(",") if part.strip())
    if unknown := sorted(codes - set(LOST_REASONS)):
        raise ValueError(f"unknown lost-intent code {unknown}")
    return codes


# ---------------------------------------------------------------------------
# Manifest
# ---------------------------------------------------------------------------

def build_manifest(directory: str, board: dict[str, Any], pkg: dict[str, Any],
                   intent: dict[str, list[dict[str, Any]]], accepted: frozenset[str],
                   formats: tuple[str, ...], outline_bbox_um: list[float]) -> dict[str, Any]:
    files = []
    for name, (fmt, purpose) in sorted(pkg["files"].items()):
        with open(os.path.join(directory, name), "rb") as f:
            data = f.read()
        files.append({"path": name, "sha256": _sha256(data), "bytes": len(data),
                      "format": fmt, "purpose": purpose})
    software = ((pkg["job"] or {}).get("Header") or {}).get("GenerationSoftware") or {}
    return {
        "schema_version": MANIFEST_SCHEMA_VERSION,
        "kind": MANIFEST_KIND,
        "generator": " ".join(str(software[k]) for k in ("Vendor", "Version") if k in software),
        "board": {**{key: board[key] for key in ("file", "sha256", "title", "revision", "date",
                                                  "thickness_mm", "copper_layers", "outline_draws_um")},
                  "outline_bbox_um": outline_bbox_um},
        "stackup": board["stackup"],
        "assembly": {"variant": board["variant"], "dnp": board["dnp"]},
        "formats": list(formats),
        "files": files,
        "drill_tools": drill_table(pkg["drill"]),
        "intent": {"carried": intent["carried"],
                   "lost": [{**entry, "accepted": entry["code"] in accepted} for entry in intent["lost"]]},
    }


def manifest_text(manifest: dict[str, Any]) -> str:
    return json.dumps(manifest, indent=2, sort_keys=True, ensure_ascii=False) + "\n"


def _load_manifest(path: str) -> dict[str, Any]:
    """Read a manifest and check the type of each field that the package check uses."""
    manifest = json.loads(_read_text(path))

    def need(ok: bool, what: str) -> None:
        if not ok:
            raise ValueError(f"the manifest has no valid {what}")

    need(isinstance(manifest, dict) and manifest.get("kind") == MANIFEST_KIND, "kind")
    version = manifest.get("schema_version")
    need(type(version) is int and version in (1, MANIFEST_SCHEMA_VERSION), "schema_version")
    board, files, intent = manifest.get("board"), manifest.get("files"), manifest.get("intent")
    need(isinstance(board, dict) and isinstance(board.get("copper_layers"), list), "board")
    need(board.get("revision") is None or isinstance(board["revision"], str), "revision")
    if version == MANIFEST_SCHEMA_VERSION or "outline_draws_um" in board:
        draws = board.get("outline_draws_um")
        need(isinstance(draws, list) and bool(draws) and all(
            isinstance(row, list) and len(row) in (4, 7)
            and all(type(v) in (int, float) and abs(v) < 1e12 and math.isfinite(v) for v in row)
            and (len(row) == 4 or row[6] in (-1, 1)) for row in draws), "outline draws")
    bbox = board.get("outline_bbox_um")
    need(isinstance(bbox, list) and len(bbox) == 4
         and all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in bbox), "outline")
    need(isinstance(files, list) and bool(files), "files")
    for entry in files:
        need(isinstance(entry, dict)
             and all(isinstance(entry.get(k), str) for k in ("path", "sha256", "format", "purpose")), "file entry")
        name = entry["path"]
        need(name not in ("", ".", "..", MANIFEST_NAME) and not re.search(r"[/\\:]", name), f"path {name!r}")
    names = [entry["path"] for entry in files]
    need(len(set(names)) == len(names), "files (a path occurs twice)")
    tools = manifest.get("drill_tools")
    need(isinstance(tools, list) and all(isinstance(row, dict) and isinstance(row.get("file"), str)
                                         and isinstance(row.get("tool"), int) for row in tools), "drill_tools")
    need(isinstance(intent, dict) and isinstance(intent.get("lost"), list)
         and all(isinstance(e, dict) and isinstance(e.get("code"), str) for e in intent["lost"]), "intent")
    return manifest


# ---------------------------------------------------------------------------
# Checks between the files
# ---------------------------------------------------------------------------

def _same_function(job: str, own: str) -> bool:
    """Compare the two spellings of KiCad: `SolderPaste,Top` and `Paste,Top`, `Profile` and `Profile,NP`.

    The job file also has the one name `Other,User` for `Other,Comment`, `OtherDrawing,Comment` and `Other,ECO1`.
    """
    job, own = (value.casefold().removeprefix("solder") for value in (job, own))
    return (job == own or (job == "profile" and own.startswith("profile,"))
            or (job == "other,user" and own.startswith("other")))


def _check_layers(manifest: dict[str, Any], pkg: dict[str, Any]) -> list[dict[str, Any]]:
    count = len(manifest["board"]["copper_layers"])
    out = []
    found = sorted(int(m[1]) for attrs in pkg["gerber"].values()
                   if (m := _COPPER_RE.match(attrs["FileFunction"])))
    if found != list(range(1, count + 1)):
        out.append(finding("layer_count_mismatch",
                           f"the manifest has {count} copper layers; the Gerber files are for layers {found}"))
    if pkg["job"] is None:
        out.append(finding("layer_count_mismatch", "the package has no readable Gerber job file"))
    else:
        stated = pkg["job"]["GeneralSpecs"].get("LayerNumber")
        if stated != count:
            out.append(finding("layer_count_mismatch",
                               f"the manifest has {count} copper layers; the job file states {stated}"))
        for entry in pkg["job"]["FilesAttributes"]:
            name, function = entry.get("Path"), entry.get("FileFunction")
            own = pkg["gerber"].get(name, {}).get("FileFunction")
            if own is None or not _same_function(str(function), own):
                out.append(finding("file_purpose_mismatch",
                                   f"the job file states {function!r}; the file states {own!r}", name))
    for name, drill in pkg["drill"].items():
        low, high = sorted((drill["from"], drill["to"]))
        through = drill["label"] in ("PTH", "NPTH")
        if low < 1 or high > count or (through and (low, high) != (1, count)):
            out.append(finding("layer_count_mismatch",
                               f"the drill span is {low} to {high}; the board has {count} copper layers", name))
    return out


def _check_revision(manifest: dict[str, Any], pkg: dict[str, Any]) -> list[dict[str, Any]]:
    def clean(value: Any) -> str:
        text = _GERBER_ESCAPE_RE.sub(lambda m: chr(int(m[1], 16)), str(value))
        return re.sub(r"\W+", "_", text)

    # KiCad writes "rev?" when the board has no revision.
    want = clean(manifest["board"]["revision"] or "rev?")
    out = []
    projects = {}
    for name, attrs in pkg["gerber"].items():
        parts = attrs.get("ProjectId", "").split(",")
        projects[name] = (clean(parts[1]), clean(parts[2])) if len(parts) == 3 else ("", "")
    if pkg["job"] is not None:
        ident = pkg["job"]["GeneralSpecs"]["ProjectId"]
        job_name = next(n for n, (fmt, _) in pkg["files"].items() if fmt == "gerber-job")
        projects[job_name] = (clean(ident.get("GUID", "")), clean(ident.get("Revision", "")))
    for name, (_, revision) in projects.items():
        if revision != want:
            out.append(finding("revision_mismatch",
                               f"the file has revision {revision!r}; the manifest has {want!r}", name))
    if len({guid for guid, _ in projects.values()}) > 1:
        out.append(finding("revision_mismatch", "the Gerber files have different project identifiers"))
    return out


def _check_drills(manifest: dict[str, Any], pkg: dict[str, Any],
                  parse_netlist: Callable[[str], dict[str, Any]]) -> list[dict[str, Any]]:
    """Compare each drill hit with the manifest and with the hole in the IPC-D-356 netlist."""
    out = []

    def by_tool(table: list[dict[str, Any]]) -> dict[tuple[str, int], dict[str, Any]]:
        return {(row["file"], row["tool"]): row for row in table}

    stated, actual = by_tool(manifest["drill_tools"]), by_tool(drill_table(pkg["drill"]))
    for key in sorted(set(stated) | set(actual)):
        if stated.get(key) != actual.get(key):
            out.append(finding("drill_tool_mismatch",
                               f"tool T{key[1]}: the manifest has {_tool_text(stated.get(key))}; "
                               f"the file has {_tool_text(actual.get(key))}", key[0]))

    if pkg["netlist"] is None:
        return out + [finding("drill_hit_mismatch", "the package has no readable IPC-D-356 netlist")]
    netlist_name = os.path.basename(pkg["netlist"])
    try:
        netlist = parse_netlist(_read_text(pkg["netlist"]))
    except (OSError, ValueError) as exc:
        return out + [finding("file_unreadable", str(exc), netlist_name)]
    holes = [(p.x_um, p.y_um, p.drill_dia_um)
             for p in netlist["test_points"] + netlist["mechanical_holes"] if p.drill_dia_um > 0.0]
    largest = _NETLIST_MAX_DRILL_FIELD * netlist["step_um"]
    index = PointIndex([(x, y) for x, y, _ in holes])

    drilled: set[int] = set()
    wrong_size: dict[tuple[str, int], list[str]] = defaultdict(list)
    no_hole: dict[tuple[str, int], list[str]] = defaultdict(list)
    for name, drill in pkg["drill"].items():
        for hit in drill["hits"]:
            tool = drill["tools"][hit["tool"]]
            if "BackDrill" in tool["function"]:  # The netlist has no backdrills.
                continue
            x, y = hit["x_um"], hit["y_um"]
            near = index.near(x, y, NETLIST_TOL_UM)
            where = f"{x / 1000.0:.3f}, {y / 1000.0:.3f} mm"
            if not near:
                no_hole[(name, hit["tool"])].append(where)
                continue
            drilled.update(near)
            # The netlist gives the X size of a slot. This can be its width or its length.
            sizes = (tool["diameter_um"], tool["diameter_um"] + hit["slot_um"])
            if not any(holes[i][2] >= largest or abs(holes[i][2] - size) <= NETLIST_TOL_UM
                       for i in near for size in sizes):
                wrong_size[(name, hit["tool"])].append(
                    f"{tool['diameter_um'] / 1000.0:.3f} mm drilled and "
                    f"{holes[near[0]][2] / 1000.0:.3f} mm in the netlist at {where}")
    for (name, tool), items in wrong_size.items():
        out.append(finding("drill_tool_mismatch", f"tool T{tool}: {len(items)} hole(s), first: {items[0]}", name))
    for (name, tool), items in no_hole.items():
        out.append(finding("drill_hit_mismatch",
                           f"tool T{tool}: {len(items)} hit(s) without a hole in the netlist, first at {items[0]}",
                           name))
    if undrilled := [h for i, h in enumerate(holes) if i not in drilled]:
        x, y, _ = undrilled[0]
        out.append(finding("drill_hit_mismatch",
                           f"{len(undrilled)} netlist hole(s) without a drill hit, "
                           f"first at {x / 1000.0:.3f}, {y / 1000.0:.3f} mm", netlist_name))
    return out


def _tool_text(row: dict[str, Any] | None) -> str:
    return "no such tool" if row is None else f"{row.get('diameter_mm')} mm with {row.get('hits')} hit(s)"


def check_package(directory: str, parse_netlist: Callable[[str], dict[str, Any]]) -> dict[str, Any]:
    """Check a package against its manifest, and its files against each other."""
    path = os.path.join(directory, MANIFEST_NAME)
    if not os.path.isfile(path):
        return {"manifest": None, "package": None,
                "findings": [finding("manifest_missing", "the package has no manifest", MANIFEST_NAME)]}
    try:
        manifest = _load_manifest(path)
    except (OSError, ValueError) as exc:
        return {"manifest": None, "package": None,
                "findings": [finding("manifest_invalid", str(exc), MANIFEST_NAME)]}

    out = []
    listed = {entry["path"]: entry for entry in manifest["files"]}
    present = []
    for name, entry in listed.items():
        try:
            with open(os.path.join(directory, name), "rb") as f:
                data = f.read()
        except OSError:
            out.append(finding("file_missing", "the manifest lists this file; the package does not have it", name))
            continue
        present.append(name)
        if _sha256(data) != entry["sha256"]:
            out.append(finding("file_changed", "the SHA-256 hash is not the hash in the manifest", name))
    for name in sorted(set(os.listdir(directory)) - set(listed) - {MANIFEST_NAME}):
        out.append(finding("file_unlisted", "the manifest does not list this file", name))

    pkg = read_package(directory, present)
    out += pkg["findings"]
    for name, own in pkg["files"].items():
        if own != (listed[name]["format"], listed[name]["purpose"]):
            out.append(finding("file_purpose_mismatch",
                               f"the manifest states {listed[name]['purpose']!r}; the file states {own[1]!r}", name))
    for entry in manifest["intent"]["lost"]:
        if entry.get("accepted") is not True:
            out.append(finding("lost_intent", f"{entry['code']} is lost and not accepted"))
    out += _check_layers(manifest, pkg)
    out += _check_revision(manifest, pkg)
    out += _check_drills(manifest, pkg, parse_netlist)
    return {"manifest": manifest, "package": pkg, "findings": _sort_findings(out)}


def check_outline(manifest: dict[str, Any], pkg: dict[str, Any],
                  outline_bbox_um: list[float] | None) -> list[dict[str, Any]]:
    """Compare the outline of the profile Gerber with the job file and the manifest."""
    profiles = [n for n, attrs in pkg["gerber"].items() if attrs["FileFunction"].startswith("Profile")]
    if len(profiles) != 1 or outline_bbox_um is None:
        return [finding("outline_mismatch", f"expected one readable outline file; found {len(profiles)}")]
    out = []
    # `not <=` also refuses a NaN, which JSON readers accept.
    if any(not abs(a - b) <= OUTLINE_TOL_UM for a, b in zip(outline_bbox_um, manifest["board"]["outline_bbox_um"])):
        out.append(finding("outline_mismatch",
                           f"the outline box is {outline_bbox_um} um; "
                           f"the manifest has {manifest['board']['outline_bbox_um']}", profiles[0]))
    size = pkg["job"]["GeneralSpecs"].get("Size") if pkg["job"] else None
    width, height = outline_bbox_um[2] - outline_bbox_um[0], outline_bbox_um[3] - outline_bbox_um[1]
    try:
        stated = (float(size["X"]) * 1000.0, float(size["Y"]) * 1000.0)
    except (KeyError, TypeError, ValueError):
        return out + [finding("outline_mismatch", "the job file does not state the board size")]
    if not (abs(stated[0] - width) <= OUTLINE_TOL_UM and abs(stated[1] - height) <= OUTLINE_TOL_UM):
        out.append(finding("outline_mismatch",
                           f"the outline is {width / 1000.0:.3f} x {height / 1000.0:.3f} mm; the job file states "
                           f"{stated[0] / 1000.0:.3f} x {stated[1] / 1000.0:.3f} mm", profiles[0]))
    return out
