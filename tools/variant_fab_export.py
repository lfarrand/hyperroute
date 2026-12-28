#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Make and check assembly packages from saved KiCad files (item 488).

Run variant_fab_export.py export BOARD SHEET ORDERS.json NEW_DIRECTORY.
Run variant_fab_export.py verify DIRECTORY/VARIANT/manifest.json.

Use a JSON object with one key for each variant. Use "" for the base assembly.
For each key, supply "fabrication" (output file name to input path, relative to
the order file). Supply the actual plots and drills for that variant, including
its paste layers. The tool compares bytes. It does not generate or qualify plots.
Optional "order_options" and "shop_limits" map names to {"value": ..., "source": ...}.
Use null for an unknown limit. Keep the shared directory with each package.
Treat the manifest as the trusted record. Its digests are not signatures.

CPL positions are footprint origins in board coordinates (mm, Y down).
Angles are KiCad angles in degrees. The rear view has a reversed X axis.
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import io
import json
import math
from pathlib import Path
import re
import sys
import tempfile
from xml.sax.saxutils import escape

from kicad_noswig import parse_sexpr


def _unique(pairs):
    result = {}
    for key, value in pairs:
        if not key or key in result:
            raise ValueError(f"Empty or duplicate name {key!r}")
        result[key] = value
    return result


def _json(path):
    def checked(pairs):
        if len(pairs) != len(dict(pairs)):
            raise ValueError("Duplicate JSON key")
        return dict(pairs)
    return json.loads(path.read_bytes(), object_pairs_hook=checked)


def _digest(data):
    return hashlib.sha256(data).hexdigest()


def _names(names):
    seen = set()
    for name in names:
        if (not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_. -]*", name)
                or name.endswith((".", " ")) or name.casefold() in seen
                or re.fullmatch(r"(?i)(con|prn|aux|nul|com\d|lpt\d)", name.split(".")[0])):
            raise ValueError(f"Unsafe or duplicate file name {name!r}")
        seen.add(name.casefold())


def _one(node, key):
    rows = node.find_all(key)
    if len(rows) > 1:
        raise ValueError(f"Duplicate {key}")
    return rows[0] if rows else None


def _get(node, key, default=""):
    child = _one(node, key)
    return child.atom(1) if child else default


def _flag(node, name, default):
    bit = _one(node, name)
    if not bit:
        return default
    value = bit.atom(1, "yes")
    if value not in ("yes", "no", "true", "false"):
        raise ValueError(f"Invalid {name} flag")
    return value in ("yes", "true")


def _root(path, kind):
    roots = parse_sexpr(Path(path).read_text(encoding="utf-8-sig"))
    if len(roots) != 1 or roots[0].head != kind:
        raise ValueError(f"Expected one {kind} in {path}")
    return roots[0]


def _fields(pairs):
    return _unique(("MPN" if k == "Manufacturer Part Number" else k, v) for k, v in pairs)


def _symbols(path, project, branch="", parent="", stack=()):
    if path in stack or len(stack) >= 64:
        raise ValueError(f"Recursive sheet {path}")
    sheet = _root(path, "kicad_sch")
    instance = parent or "/" + _get(sheet, "uuid")
    for sym in sheet.find_all("symbol"):
        if not _flag(sym, "on_board", True):
            continue
        props = _fields((p.atom(1), p.atom(2)) for p in sym.find_all("property"))
        instances = _one(sym, "instances")
        selected = sym
        if instances:
            groups = instances.find_all("project")
            named = [g for g in groups if g.atom(1) == project]
            paths = [p for group in named or groups for p in group.find_all("path")
                     if p.atom(1).lower() == instance.lower()]
            if len(paths) != 1:
                raise ValueError(f"No unique annotation for {instance}")
            selected = paths[0]
            props["Reference"] = _get(selected, "reference")
        ref = props.get("Reference", "")
        if not ref.startswith("#"):
            yield ref, (sym, selected, props, branch + "/" + _get(sym, "uuid"))
    for child in sheet.find_all("sheet"):
        files = [p.atom(2) for p in child.find_all("property") if p.atom(1).lower() == "sheetfile"]
        uid = _get(child, "uuid")
        if len(files) != 1 or not uid:
            raise ValueError("Missing sheet file or sheet ID")
        yield from _symbols((path.parent / files[0]).resolve(), project, branch + "/" + uid,
                            instance + "/" + uid, stack + (path,))


def _part(node, selected, props, variant):
    board = node.head == "footprint"
    fields = props.copy()
    if board:
        fields["Footprint"] = node.atom(1)
    attr = _one(node, "attr")
    flags = {a.value for a in attr.items[1:]} if attr else set()
    dnp = _flag(node, "dnp", "dnp" in flags)
    bom = _flag(node, "in_bom", "exclude_from_bom" not in flags)
    pos = "exclude_from_pos_files" not in flags
    variants = selected.find_all("variant")
    if selected is not node:
        variants += node.find_all("variant")
    override = _unique((_get(v, "name"), v) for v in variants).get(variant)
    if override:
        dnp = _flag(override, "dnp", dnp)
        bom = not _flag(override, "exclude_from_bom", not bom)
        pos = not _flag(override, "exclude_from_pos_files", not pos)
        fields.update(_fields((_get(f, "name"), _get(f, "value"))
                              for f in override.find_all("field")))
    ref = fields["Reference"]
    if ref != props["Reference"] or "?" in ref or not ref.strip():
        raise ValueError(f"Invalid or changed reference {ref!r}")
    if not dnp and not (bom and pos):
        raise ValueError(f"{ref} is fitted but excluded from an assembly file")
    return dict(ref=ref, value=fields.get("Value", ""), mpn=fields.get("MPN", ""),
                footprint=fields.get("Footprint", ""), dnp=dnp)


def _position(fp):
    at = _one(fp, "at")
    layer = _get(fp, "layer")
    if not at or layer not in ("F.Cu", "B.Cu"):
        raise ValueError("Missing position or incorrect side")
    return dict(x=float(at.atom(1)), y=float(at.atom(2)), angle=float(at.atom(3, "0")),
                side="front" if layer == "F.Cu" else "back")


def compare_variants(board, sheet, variants):
    """Check each assembly against the sheet. Use the base for all changes."""
    pcb = _root(board, "kicad_pcb")
    table = _one(pcb, "variants")
    known = _unique((_get(v, "name"), v) for v in table.find_all("variant")) if table else {}
    symbols = _unique(_symbols(Path(sheet).resolve(), Path(sheet).stem))
    # A repeated sheet can have the same symbol ID on two different paths.
    _unique((path.lower(), ref) for ref, (_, _, _, path) in symbols.items()
            if not path.endswith("/"))
    footprints = {}
    for fp in pcb.find_all("footprint"):
        props = _fields((p.atom(1), p.atom(2)) for p in fp.find_all("property"))
        ref = props.get("Reference")
        if not ref or ref in footprints:
            raise ValueError(f"Missing or duplicate board reference {ref!r}")
        footprints[ref] = fp, props
    if not footprints or footprints.keys() != symbols.keys():
        raise ValueError(f"Board and sheet references differ: {sorted(footprints.keys() ^ symbols.keys())}")
    result = {}
    for name in dict.fromkeys(["", *variants]):
        if name and name not in known:
            raise ValueError(f"Unknown board variant {name!r}")
        rows = []
        for ref in sorted(footprints):
            fp, props = footprints[ref]
            sym, selected, fields, path = symbols[ref]
            part = _part(fp, fp, props, name)
            if (_get(fp, "path", path).lower() != path.lower()
                    or (path.endswith("/") and _one(fp, "path"))
                    or part != _part(sym, selected, fields, name)):
                raise ValueError(f"Board and sheet disagree on {ref} in {name!r}")
            rows.append({**part, **_position(fp)})
        result[name] = rows
    return result


def _changes(base, parts):
    changes = {}
    for before, part in zip(base, parts, strict=True):
        if part["ref"] != before["ref"]:
            raise ValueError("The reference lists differ")
        if part["dnp"]:
            changes[part["ref"]] = "DNP"
        elif before["dnp"]:
            changes[part["ref"]] = "fitted"
        elif before != part:
            changes[part["ref"]] = "replaced"
    return changes


def _diagram(name, parts, side):
    xmin, xmax = min(p["x"] for p in parts), max(p["x"] for p in parts)
    ymin, ymax = min(p["y"] for p in parts), max(p["y"] for p in parts)
    scale = 720 / max(xmax - xmin, ymax - ymin, 1)
    labels = []
    marks = []
    for part in parts:
        if part["side"] != side:
            continue
        x = 40 + scale * (part["x"] - xmin if side == "front" else xmax - part["x"])
        y = 60 + scale * (part["y"] - ymin)
        number = len(labels) + 1
        label = f'{number}  {part["ref"]}  {part["value"]}  {part["mpn"]}'
        color = "#a00" if part["dnp"] else "#123"
        labels.append((label + ("  DNP" if part["dnp"] else ""), color))
        marks.append(f'<g transform="translate({x:.5f} {y:.5f})" fill="{color}">'
                     f'<title>{escape(labels[-1][0])}</title><circle r="3"/>'
                     f'<text x="5" y="-4">{number}</text>')
        if part["dnp"]:
            marks.append('<path stroke="#a00" stroke-width="2" d="M-6 -6L6 6M6 -6L-6 6"/>')
        marks.append("</g>")
    width = 850 + 14 * max([len(name), *(len(s) for s, _ in labels)])
    height = max(830, 70 + 20 * len(labels))
    lines = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" '
             'font-family="monospace" font-size="14">',
             f'<text x="20" y="25">{escape(name)} / {side}</text>', *marks]
    lines.extend(f'<text x="820" y="{60 + 20*i}" fill="{color}">{escape(label)}</text>'
                 for i, (label, color) in enumerate(labels))
    return ("\n".join([*lines, "</svg>", ""])).encode()


def _assembly(name, parts):
    files = {}
    common = ["ref", "value", "mpn", "footprint"]
    for file, columns in (("bom.csv", common), ("cpl.csv", common + ["x", "y", "angle", "side"])):
        stream = io.StringIO(newline="")
        writer = csv.writer(stream)
        writer.writerow(["variant", *columns])
        for part in parts:
            if not part["dnp"]:
                writer.writerow([name, *(part[key] for key in columns)])
        files[file] = stream.getvalue().encode()
    for side in ("front", "back"):
        files[side + ".svg"] = _diagram(name, parts, side)
    return files


def _options(order):
    options = order.get("order_options", {})
    limits = order.get("shop_limits", {})
    unknown = []
    for group in (options, limits):
        for key, entry in group.items():
            value = entry.get("value") if entry is not None else None
            missing = value is None or str(value).strip().lower() in ("", "unknown")
            if group is limits and missing:
                unknown.append(key)
            elif (not key.strip() or missing
                  or not isinstance(entry.get("source"), str) or not entry["source"].strip()):
                raise ValueError(f"Missing order value or source for {key}")
    return dict(order_options=options, shop_limits=limits, unknown_limits=sorted(unknown),
                unknown_shop_limits=not limits or bool(unknown))


def _inventory(name, hashes, assembly):
    files = {file: dict(sha256=_digest(data), shared=False) for file, data in assembly.items()}
    for file, digest in hashes[name].items():
        shared = len(hashes) > 1 and all(group.get(file) == digest for group in hashes.values())
        prefix = "../shared/" if shared else "fab/"
        files[prefix + file] = dict(sha256=digest, shared=shared)
    return files


def _validate(parts):
    refs = set()
    for p in parts:
        if (p["ref"] in refs or not p["ref"].strip() or not p["footprint"].strip()
                or not p["value"].strip() or p["side"] not in ("front", "back")
                or type(p["dnp"]) is not bool
                or any(not isinstance(p[k], str) or re.search(r"[\x00-\x1f\ufffe\uffff]", p[k])
                       for k in ("ref", "value", "footprint", "mpn"))
                or not all(math.isfinite(p[k]) for k in ("x", "y", "angle"))):
            raise ValueError("Invalid or duplicate assembly part")
        refs.add(p["ref"])


def verify_manifest(path):
    """Check one package without the source files or any other assembly."""
    path = Path(path)
    folder = path.parent
    try:
        record = _json(path)
        name = record["variant"]
        hashes = record["fabrication_sha256"]
        _names([*hashes, "shared"])
        if (record["schema"] != 1 or name != folder.name or not hashes[name]
                or (record["source_variant"] or "base") != name
                or path.is_symlink() or folder.is_symlink()):
            raise ValueError("Incorrect manifest or variant directory")
        _names(hashes[name])
        parts = record["parts"]
        base = record["base_parts"]
        _validate(parts)
        _validate(base)
        if (not parts or _changes(base, parts) != record["changes"]
                or (not record["source_variant"] and base != parts)
                or any(record[k] != v for k, v in _options(record).items())):
            raise ValueError("Incorrect assembly changes or order data")
        # Make the files again. A new digest alone cannot hide a part from another variant.
        assembly = _assembly(name, parts)
        expected = _inventory(name, hashes, assembly)
        if record["files"] != expected:
            raise ValueError("Incorrect file list, digest or source")
        private = {Path(f).name for f in expected if f.startswith("fab/")}
        common = {Path(f).name for f, info in expected.items() if info["shared"]}
        contents = {path.name, *assembly}
        if private:
            contents.add("fab")
        if {f.name for f in folder.iterdir()} != contents:
            raise ValueError("Unexpected package contents")
        for directory, names in ((folder / "fab", private), (folder.parent / "shared", common)):
            if names and (directory.is_symlink() or {f.name for f in directory.iterdir()} != names):
                raise ValueError("Unexpected fabrication files")
        for relative, info in expected.items():
            file = folder / relative
            if (file.is_symlink() or file.parent.is_symlink()
                    or _digest(file.read_bytes()) != info["sha256"]):
                raise ValueError(f"Incorrect file {relative}")
    except (KeyError, TypeError, AttributeError, OSError, OverflowError) as exc:
        raise ValueError(f"Invalid package {path}: {exc}") from exc
    return True


def export_packages(board, sheet, orders, output):
    """Check all inputs before publication. Refuse an existing output directory."""
    output = Path(output)
    if output.exists() or not orders:
        raise ValueError("Supply orders and a new output directory")
    _names([*(name or "base" for name in orders), "shared"])
    compared = compare_variants(board, sheet, orders)
    plots = {}
    for variant, order in orders.items():
        files = order["fabrication"]
        if not files or order.keys() - {"fabrication", "order_options", "shop_limits"}:
            raise ValueError("Supply fabrication files and valid order fields")
        _names(files)
        plots[variant or "base"] = {file: Path(src).read_bytes() for file, src in files.items()}
    hashes = {key: {file: _digest(data) for file, data in group.items()}
              for key, group in plots.items()}
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        stage = Path(temp) / "packages"
        for variant, order in orders.items():
            name = variant or "base"
            folder = stage / name
            folder.mkdir(parents=True)
            parts = compared[variant]
            _validate(parts)
            assembly = _assembly(name, parts)
            files = _inventory(name, hashes, assembly)
            for relative, info in files.items():
                dest = folder / relative
                data = assembly[relative] if relative in assembly else plots[name][dest.name]
                dest.parent.mkdir(exist_ok=True)
                if info["shared"] and dest.exists():
                    if dest.read_bytes() != data:
                        raise ValueError(f"Different bytes for {relative}")
                else:
                    with dest.open("xb") as stream:
                        stream.write(data)
            record = dict(schema=1, variant=name, source_variant=variant,
                          parts=parts, base_parts=compared[""],
                          changes=_changes(compared[""], parts), files=files,
                          fabrication_sha256=hashes, **_options(order))
            manifest = folder / "manifest.json"
            text = json.dumps(record, sort_keys=True, indent=2, allow_nan=False)
            manifest.write_bytes((text + "\n").encode())
            verify_manifest(manifest)
        stage.rename(output)
    return [output / name / "manifest.json" for name in plots]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    export = commands.add_parser("export")
    for key in ("board", "sheet", "orders", "output"):
        export.add_argument(key, type=Path)
    commands.add_parser("verify").add_argument("manifest", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == "verify":
            verify_manifest(args.manifest)
        else:
            orders = _json(args.orders)
            for order in orders.values():
                for key, path in order["fabrication"].items():
                    order["fabrication"][key] = args.orders.parent / path
            for path in export_packages(args.board, args.sheet, orders, args.output):
                print(path)
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as exc:
        print(f"Cannot {args.command}: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
