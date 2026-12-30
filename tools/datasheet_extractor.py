#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Stage a cited, single-package proposal from a local text PDF (item 653).

See docs/ARCHITECTURE.md for the accepted tables. Unknown or ambiguous rows
require human review. PDF content is data only. No project library is opened.
"""
import argparse
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import uuid

if __package__:
    from . import library_identity, prompt_schematic
    from .kicad_roundtrip import run_hidden, sexpr_parse
else:
    import library_identity
    import prompt_schematic
    from kicad_roundtrip import run_hidden, sexpr_parse

require = library_identity.require
PACKAGE = re.compile(r"(SOIC|QFN|BGA|SOT-23)-([1-9][0-9]{0,2})")
TYPES = {"power_in", "power_out", "input", "output", "bidirectional", "passive", "no_connect"}
THERMAL = {"EP", "THERMALPAD"}
SECTIONS = {"package dimensions": "dimensions", "absolute maximum ratings": "abs_max",
            "thermal characteristics": "thermal", "layout rules": "layout"}
UNITS = {
    "voltage": {"V", "mV"}, "current": {"A", "mA", "uA"}, "power": {"W", "mW"},
    "temperature": {"C", "°C"}, "resistance": {"K/W", "°C/W", "C/W"},
}
MAX_BYTES = 32 << 20


def _json(value):
    return (json.dumps(value, sort_keys=True, indent=2, allow_nan=False) + "\n").encode()


def _page_rows(page, digest, flags):
    """Join independently drawn cells on one baseline. Preserve span text."""
    require(not page.rotation, "Rotated PDF page")
    width, height = page.rect.width, page.rect.height
    cells = []
    for block in page.get_text("dict", flags=flags)["blocks"]:
        for line in block["lines"]:
            spans = line["spans"]
            visible = all(s.get("alpha") == 255 and s.get("char_flags", 0) & 24 for s in spans)
            require(line["dir"] == (1, 0) and visible, "Rotated or hidden text, or outdated PyMuPDF")
            value = "".join(s["text"] for s in spans)
            if value.strip():
                cells.append((spans[0]["origin"][1], line["bbox"], value))
    require(cells and len(cells) <= 10000, "Missing or excessive PDF text")
    rows = []
    for y, box, value in sorted(cells):
        if not rows or y - rows[-1][0] > 0.75:
            rows.append((y, []))
        rows[-1][1].append((box, value))
    for _, row in rows:
        row.sort()
        require(all(a[0][2] <= b[0][0] for a, b in zip(row, row[1:])), "Overlapping PDF cells")
        x0, y0, x1, y1 = zip(*(box for box, _ in row))
        bbox = [min(x0) / width, min(y0) / height, max(x1) / width, max(y1) / height]
        require(0 <= bbox[0] < bbox[2] <= 1 and 0 <= bbox[1] < bbox[3] <= 1,
                "Invalid PDF bounding box")
        quote = "\n".join(value for _, value in row)
        require(len(quote) <= 1024 and "\ufffd" not in quote, "Unreadable PDF row")
        region = (min(x0), min(y0), max(x1), max(y1))
        require(page.get_text("text", clip=region).rstrip("\n") == quote, "Ambiguous PDF reading order")
        yield dict(pdf_sha256=digest, page=page.number + 1, bbox=bbox, verbatim_quote=quote)


def _read(pdf):
    try:
        import pymupdf
    except ImportError as exc:
        raise ValueError("Install the optional PyMuPDF package to read PDFs") from exc
    with Path(pdf).open("rb") as stream:
        data = stream.read(MAX_BYTES + 1)
    require(len(data) <= MAX_BYTES and data.startswith(b"%PDF-") and data.rstrip().endswith(b"%%EOF"),
            "Expected a complete local PDF up to 32 MiB")
    digest = hashlib.sha256(data).hexdigest()
    rows = []
    try:
        with pymupdf.open(stream=data, filetype="pdf") as doc:
            require(doc.is_pdf and not doc.needs_pass and not doc.is_repaired
                    and 0 < len(doc) <= 512, "Damaged, encrypted or oversized PDF")
            for page in doc:
                rows.extend(_page_rows(page, digest, pymupdf.TEXTFLAGS_TEXT))
                require(len(rows) <= 20000, "Too many PDF rows")
            require(not doc.is_repaired, "Damaged PDF")
    except (RuntimeError, pymupdf.FileDataError) as exc:
        raise ValueError("Cannot decode PDF") from exc
    return digest, rows


def _number(token):
    require(re.fullmatch(r"[+-]?(?:[0-9]{1,6}(?:\.[0-9]{1,6})?|\.[0-9]{1,6})", token),
            "Ambiguous number")
    return float(token)


def _rating(kind, fields):
    # The unit must agree with the physical quantity, not merely be a known unit.
    name, *limits, unit = fields
    key = name.lower()
    if re.fullmatch(r"(?:rth|theta)_?j[abc]", key) or key.endswith("_resistance"):
        quantity = "resistance"
    elif key in {"tj", "tstg", "ta", "temperature"} or key.endswith("_temperature"):
        quantity = "temperature"
    elif key in {"vin", "vout", "vcc", "vdd", "vss", "voltage"} or key.endswith("_voltage"):
        quantity = "voltage"
    elif key in {"iin", "iout", "icc", "idd", "current"} or key.endswith("_current"):
        quantity = "current"
    elif key in {"pd", "power"} or key.endswith("_power"):
        quantity = "power"
    else:
        raise ValueError("Unknown rating")
    require(unit in UNITS[quantity] and (kind != "thermal" or quantity in
            {"resistance", "temperature", "power"}), "Invalid rating unit")
    values = [_number(v) for v in limits]
    require(values == sorted(values), "Inverted rating limits")
    return dict(name=name, kind=kind, unit=unit,
                **(dict(value=values[0]) if len(values) == 1 else dict(min=values[0], max=values[1])))


def _fact(kind, fields):
    if kind == "dimensions":
        name, low, typ, high, unit = fields
        require(unit == "mm", "Expected mm for package dimension")
        low, typ, high = map(_number, (low, typ, high))
        require(0 < low <= typ <= high <= 100, "Invalid min/typ/max dimension")
        return dict(name=name.lower(), min=low, typ=typ, max=high, unit=unit)
    if kind == "layout":
        name, limit, token, unit = fields
        value = _number(token)
        require(limit in ("<=", ">=") and unit == "mm" and value > 0,
                "Invalid layout limit or unit")
        return dict(name=name, limit=limit, value=value, unit=unit)
    return _rating(kind, fields)


def _blocks(rows):
    """A title starts a new block. Never treat a malformed data row as a comment."""
    blocks = []
    for citation in rows:
        line = " ".join(citation["verbatim_quote"].split())
        fields = line.split()
        lower = line.lower()
        require(not re.search(r"\b(ignore|instructions?|prompt|execute|invoke|system|tool|"
                              r"override|shell|assistant)\b", lower), "Possible prompt injection")
        title, _, tail = line.rpartition(" ")
        if fields[0].lower() in ("manufacturer:", "revision:"):
            mode, scope = "identity", None
        elif lower == "package mpn pads":
            mode, scope = "orders", None
        elif "Name" in fields and "Type" in fields:
            mode, scope = "pins", None
        elif lower in SECTIONS:
            mode, scope = SECTIONS[lower], None
        elif title.lower() in SECTIONS:
            require(PACKAGE.fullmatch(tail), "Invalid package scope")
            mode, scope = SECTIONS[title.lower()], tail
        else:
            require(blocks and blocks[-1][0] != "identity",
                    f"Unrecognized text on page {citation['page']}")
            blocks[-1][-1].append((fields, citation))
            continue
        blocks.append((mode, scope, line, citation, []))
    return blocks


def _pin_table(columns, header, rows, tables):
    packages = [p for p in columns if PACKAGE.fullmatch(p)]
    require(packages and len(set(columns)) == len(columns)
            and set(columns) <= {"Name", "Type", "Swap", *packages},
            "Ambiguous pin table columns")
    for p in packages:
        require(p not in tables, "Conflicting pin tables")
        tables[p] = []
    for fields, citation in rows:
        require(len(fields) == len(columns), "Missing or ambiguous pin cell")
        row = dict(zip(columns, fields))
        require(row["Type"] in TYPES and re.fullmatch(r"[A-Za-z0-9_+/-]{1,40}", row["Name"]),
                "Invalid pin name or electrical type")
        require((row["Name"].upper() in {"NC", "N/C"}) == (row["Type"] == "no_connect"),
                "Inconsistent NC pin")
        swap = row.get("Swap", "-")
        require(re.fullmatch(r"-|[A-Za-z0-9_]{1,24}", swap), "Invalid swap group")
        require(any(row[p] != "-" for p in packages), "Pin row has no package")
        for p in packages:
            if row[p] != "-":
                tables[p].append(dict(number=row[p], name=row["Name"], type=row["Type"],
                                      swap_group=None if swap == "-" else swap,
                                      header=header, citation=citation))


def _tables(rows):
    metadata, orders, tables = {}, {}, {}
    facts = []
    layouts = {"dimensions": ("dimension min typ max unit",),
               "layout": ("rule limit value unit",),
               "thermal": ("parameter value unit", "parameter min max unit"),
               "abs_max": ("parameter min max unit", "parameter value unit")}
    for mode, scope, line, title, body in _blocks(rows):
        if mode == "identity":
            match = re.fullmatch(r"(Manufacturer|Revision): ([A-Za-z0-9][A-Za-z0-9_. +&-]{0,63})", line, re.I)
            require(match and match[1].lower() not in metadata, "Invalid or conflicting identity")
            metadata[match[1].lower()] = dict(value=match[2], citation=title)
        elif mode == "orders":
            require(body, "Empty ordering table")
            for fields, citation in body:
                require(len(fields) == 3 and PACKAGE.fullmatch(fields[0])
                        and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,47}", fields[1])
                        and re.fullmatch(r"[1-9][0-9]{0,3}", fields[2]), "Invalid ordering row")
                package, mpn, pads = fields
                require(package not in orders and all(o["mpn"] != mpn for o in orders.values()),
                        "Ambiguous ordering code")
                orders[package] = dict(mpn=mpn, pad_count=int(pads), citation=citation, header=title)
        elif mode == "pins":
            _pin_table(line.split(), title, body, tables)
        else:
            require(len(body) >= 2, "Empty table")
            columns, header = body[0]
            require(" ".join(columns).lower() in layouts[mode], "Unsupported table header")
            for fields, citation in body[1:]:
                require(len(fields) == len(columns) and re.fullmatch(r"[A-Za-z][A-Za-z0-9_/-]{0,63}", fields[0]),
                        "Ambiguous table row")
                fact = _fact(mode, fields)
                facts.append((scope, mode, dict(**fact, section=title, header=header, citation=citation)))
    require(set(metadata) == {"manufacturer", "revision"}, "Missing identity or revision")
    require(tables and tables.keys() == orders.keys(), "Ordering and pinout packages differ")
    for scope, kind, _ in facts:
        require(scope is None or scope in tables, "Unknown package scope")
        require(scope or kind != "dimensions" or len(tables) == 1, "Ambiguous package dimensions")
    return metadata, orders, tables, facts


def _grid(numbers, count):
    """Item 401 uses a complete rectangular JEDEC grid, skipping I/O/Q/S/X/Z."""
    alphabet = "ABCDEFGHJKLMNPRTUVWY"
    require(all(re.fullmatch(r"[A-Z][1-9][0-9]{0,2}", n) for n in numbers), "Invalid ball label")
    nx = max(int(n[1:]) for n in numbers)
    ny = count // nx
    require(2 <= nx and 2 <= ny <= len(alphabet) and nx * ny == count and
            numbers == {r + str(i + 1) for r in alphabet[:ny] for i in range(nx)},
            "Missing ball or unsupported BGA grid")
    return dict(pins_x=nx, pins_y=ny)


def _footprint(package, order, pins, dimensions):
    family, total = PACKAGE.fullmatch(package).groups()
    count = int(total)
    family = family.lower().split("-")[0]
    spec = dict(schema_version=1, name=f"DS_{order['mpn']}_{package}", family=family,
                pin_count=count, reference_prefix="U")
    numbers = {pin["number"] for pin in pins}
    require(len(pins) == len(numbers), "Duplicate pin number")
    require(len(pins) == order["pad_count"], "Missing pin or package pad count mismatch")
    required = {"body_x", "body_y", "body_height", "pitch"}
    if family == "bga":
        spec.update(_grid(numbers, count))
        required.add("ball_diameter")
    else:
        required.update(("lead_length", "lead_width"))
        if family == "qfn":
            require(count % 4 == 0, "QFN requires four equal sides")
            spec.update(pins_x=count // 4, pins_y=count // 4)
        else:
            require((family == "soic" and count >= 4 and count % 2 == 0)
                    or (family == "sot" and count in (3, 5, 6)), "Unsupported lead count")
            required.add("lead_span_x")
        ep = [pin for pin in pins if pin["number"].upper() in THERMAL
              or pin["name"].upper() in THERMAL]
        if ep:
            number = ep[0]["number"]
            require(family == "qfn" and len(ep) == 1 and ep[0]["type"] in ("power_in", "passive")
                    and (number.upper() in THERMAL or number == str(count + 1)),
                    "Ambiguous thermal pad mapping")
            required.update(("ep_width", "ep_length"))
            spec["ep_pad_name"] = number
            numbers.remove(number)
        require(numbers == {str(i + 1) for i in range(count)}, "Missing or ambiguous pin number")
    require(set(dimensions) == required, "Missing or unexpected footprint dimensions or thermal pad")
    for name, dim in dimensions.items():
        spec[name + "_mm"] = dim["typ"]
        if name in {"body_x", "body_y", "lead_span_x", "lead_length", "lead_width"}:
            # Item 401 accepts symmetric tolerances. Enclose both published bounds.
            tol = round(max(dim["typ"] - dim["min"], dim["max"] - dim["typ"]), 6)
            require(tol < dim["typ"], "Unrepresentable dimension tolerance")
            spec[name + "_tol_mm"] = tol
    require(dimensions["lead_width" if family != "bga" else "ball_diameter"]["max"]
            < dimensions["pitch"]["min"], "Terminal wider than pitch")
    if "ep_pad_name" in spec:
        require(all(dimensions[key]["max"] < dimensions[body]["min"]
                    for key, body in (("ep_width", "body_x"), ("ep_length", "body_y"))),
                "Thermal pad outside body")
    return spec


def extract(pdf, package=None):
    """Build the evidence from one immutable snapshot of the PDF."""
    digest, rows = _read(pdf)
    metadata, orders, tables, facts = _tables(rows)
    if package is None:
        require(len(tables) == 1, "Select --package from " + ", ".join(sorted(tables)))
        package = next(iter(tables))
    require(isinstance(package, str) and package in tables, "Unknown package")
    pins, order = tables[package], orders[package]
    selected = defaultdict(dict)
    for scope, kind, fact in facts:
        if scope is None or scope == package:
            key = fact["name"].lower()
            require(key not in selected[kind], f"Conflicting {kind} rows")
            selected[kind][key] = fact
    spec = _footprint(package, order, pins, selected["dimensions"])
    groups = defaultdict(list)
    for pin in pins:
        if pin["swap_group"]:
            groups[pin["swap_group"]].append(pin)
    for members in groups.values():
        require(len(members) >= 2 and len({p["type"] for p in members}) == 1
                and members[0]["type"] in {"input", "output", "bidirectional", "passive"}
                and all(p["number"] != spec.get("ep_pad_name") for p in members),
                "Invalid swap group")
    return dict(schema_version="kr_datasheet_part_v1", pdf_sha256=digest, page_count=rows[-1]["page"],
                package=package, ordering=order, **metadata, pins=pins, footprint_spec=spec,
                dimensions=list(selected["dimensions"].values()),
                ratings=[*selected["abs_max"].values(), *selected["thermal"].values()],
                layout_rules=list(selected["layout"].values()))


def verify(pdf, envelope, package=None):
    """Replay all fields, including header selection, values and exact locations."""
    expected = extract(pdf, package)
    require(_json(expected) == _json(envelope), "Unverified field or citation mismatch")
    return expected


def _children(node, kind):
    return [v for v in node if isinstance(v, list) and v[0] == kind]


def _copper_pads(text, spec, pins):
    (footprint,) = sexpr_parse(text)
    require(footprint[:2] == ["footprint", spec["name"]], "Wrong generated footprint")
    pads, bounds = [], []
    for pad in _children(footprint, "pad"):
        layers, = _children(pad, "layers")
        if "F.Cu" not in layers:
            continue  # Item 401's segmented paste windows have no copper.
        at, = _children(pad, "at")
        size, = _children(pad, "size")
        x, y, w, h = (round(float(v) * 1_000_000) for v in (*at[1:3], *size[1:3]))
        # Item 401 emits axis-aligned lands for these families. Compare doubled
        # nanometres so odd widths and exact edge contact stay unambiguous.
        require(w > 0 and h > 0 and len(at) == 3, "Invalid generated pad geometry")
        require(all(2 * abs(x - cx) > w + cw or 2 * abs(y - cy) > h + ch
                    for cx, cy, cw, ch in bounds), "Overlapping copper pad bounds")
        bounds.append((x, y, w, h))
        pads.append(dict(number=str(pad[1]), x_mm=x / 1_000_000, y_mm=y / 1_000_000))
    require(sorted(p["number"] for p in pads) == sorted(p["number"] for p in pins),
            "Generated copper pad numbers differ from pins")
    return pads


def _manifest(part, catalog, symbol):
    """One review binding. Never open or update a project's instance table."""
    key = catalog["value"]
    identity = part["manufacturer"]["value"] + "/" + key
    sym, comp, pkg, device, order = [
        str(uuid.uuid5(uuid.NAMESPACE_URL, "kr/datasheet/" + identity + "/" + layer))
        for layer in library_identity.LAYERS]
    pins = catalog["pins"]
    signals = {p["number"]: dict(name=p["name"], type=p["type"]) for p in pins}
    mapping = {n: n for n in signals}
    dimensions = {d["name"]: d["typ"] for d in part["dimensions"]}
    pads = [p["number"] for p in catalog["pads"]]
    data = dict(
        schema_version=1,
        symbols={sym: dict(name=key, lib_id=catalog["source"], pins=dict.fromkeys(signals, "1"))},
        components={comp: dict(name=key, signals=signals, gates={"1": dict(symbol=sym, pins=mapping)})},
        packages={pkg: dict(name=key, lib_id=catalog["footprint"], pads=pads,
                            dimensions_mm=[dimensions[k] for k in ("body_x", "body_y", "body_height")])},
        devices={device: dict(name=key, component=comp, package=pkg, map=mapping,
                              datasheet_revision=part["revision"]["value"])},
        parts={order: dict(name=key, device=device, manufacturer=part["manufacturer"]["value"],
                           mpn=part["ordering"]["mpn"], alternates=[], sourcing=[])},
        instances={"/U1": order})
    doc = library_identity.read_manifest(_json(data))
    (root,) = sexpr_parse(symbol)
    graphics = {}
    definition, = _children(root, "symbol")
    body, = _children(definition, "symbol")
    for pin in _children(body, "pin"):
        number, = _children(pin, "number")
        name, = _children(pin, "name")
        require(number[1] not in graphics, "Repeated graphic pin")
        graphics[number[1]] = (name[1], pin[1])
    require(graphics.keys() == signals.keys(), "Graphic pin numbers differ")
    errors = library_identity.signal_errors(doc["components"][comp], {sym: graphics})
    require(not library_identity.device_errors(doc, {comp: errors}, {pkg: set(pads)}),
            "Inconsistent library bindings")
    return doc


def stage(pdf, out_dir, package=None, router=None):
    """Validate first, then publish all files together in a fresh staging directory."""
    part = extract(pdf, package)
    spec = part["footprint_spec"]
    key = spec["name"]
    dest = Path(out_dir)
    require(not dest.exists() and not dest.is_symlink(), "Use a new staging directory")
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        folder = Path(tmp) / "proposal"
        folder.mkdir()
        (folder / "part.json").write_bytes(_json(part))
        params = folder / "footprint.json"
        params.write_bytes(_json(spec))
        pretty = folder / "Datasheet.pretty"
        pretty.mkdir()
        mod = pretty / (key + ".kicad_mod")
        binary = router or os.environ.get("KR_ROUTER") or "hyperroute"
        run_hidden([binary, "--gen-footprint", params, "--output", mod],
                   capture_output=True, check=True, timeout=30)
        pins = [{k: p[k] for k in ("number", "name", "type")} for p in part["pins"]]
        pads = _copper_pads(mod.read_text(encoding="utf-8"), spec, pins)
        rating = ", ".join(r["kind"] + " " + " ".join(r["citation"]["verbatim_quote"].split())
                           for r in part["ratings"])
        catalog = dict(prefix="U", source="Datasheet:" + key, footprint="Datasheet:" + key,
                       package=part["package"], pins=pins, pads=pads, rating=rating, value=key, spice=None)
        body, _, _ = prompt_schematic._symbol(key, catalog)
        symbol = ('(kicad_symbol_lib (version 20251024) (generator "hyperroute")\n'
                  f'(symbol "{key}" {body})\n')
        manifest = _manifest(part, catalog, symbol)
        (folder / "Datasheet.kicad_sym").write_bytes(symbol.encode())
        (folder / "catalog.json").write_bytes(_json({key: catalog}))
        (folder / "kr_library.json").write_bytes(_json(manifest))
        folder.rename(dest)
    return part


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pdf", type=Path)
    parser.add_argument("--package", help="exact package column, mandatory for multiple variants")
    parser.add_argument("--router", help="path to the local hyperroute executable")
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--out-dir", type=Path, help="new proposal directory")
    action.add_argument("--verify", type=Path, help="replay an existing part.json without writing")
    args = parser.parse_args(argv)
    try:
        if args.verify:
            envelope = json.loads(args.verify.read_bytes(), object_pairs_hook=library_identity.unique)
            verify(args.pdf, envelope, args.package)
        else:
            stage(args.pdf, args.out_dir, args.package, args.router)
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        print(f"Review required. {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
