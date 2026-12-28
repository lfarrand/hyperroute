#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
r"""Inspect a local ZIP. Use the exact candidate IDs to preview a part.

    part_archive_import.py vendor.zip
    part_archive_import.py vendor.zip Project.pretty --symbol lib.kicad_sym#IC \
        --footprint smd/IC.kicad_mod --model none

Use an existing project library directory. Its stem is the footprint nickname.
Add --apply to save, and --replace to approve all listed collisions. Omit
--apply to cancel. Model paths are relative to the library. A model can have
a model_check JSON terminal map beside it (e.g. IC.step.json or IC.json).
"""
import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import stat
import struct
import sys
import tempfile
import zipfile
import zlib

from kicad_noswig import parse_sexpr, _quote_kicad_str

MAX_ZIP = 16 << 20
MAX_FILES = 256
MAX_TOTAL = 48 << 20
MAX_FILE = 16 << 20
MAX_KICAD = 2 << 20
MODELS = {".step", ".stp", ".wrl"}
ARCHIVES = {".zip", ".tar", ".gz", ".7z", ".rar", ".bz2", ".xz", ".tgz", ".jar"}
MAGIC = (b"PK\x03\x04", b"PK\x05\x06", b"7z\xbc\xaf\x27\x1c", b"Rar!\x1a\x07",
         b"\x1f\x8b", b"BZh", b"\xfd7zXZ\x00")


def safe_name(name):
    """One portable component, including on Windows with device names and ADS."""
    if (not name or len(name) > 200 or name.endswith((".", " "))
            or re.search(r'[\x00-\x1f<>:"/\\|?*]', name)
            or re.fullmatch(r"CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|(?:COM|LPT)[0-9¹²³]",
                            name.split(".")[0].rstrip(), re.I)):
        raise ValueError(f"Unsafe name {name!r}")
    return name


def check_extra(extra):
    # PKWARE Unix and ASi Unix can encode a link target outside the mode bits.
    while extra:
        if len(extra) < 4:
            raise ValueError("Invalid ZIP extra field")
        kind, size = struct.unpack_from("<HH", extra)
        if size > len(extra) - 4 or kind in (0x000D, 0x756E):
            raise ValueError("Invalid or link-capable ZIP extra field")
        extra = extra[4 + size:]


def read_zip(path):
    files = {}
    seen = set()
    total = 0
    with path.open("rb") as source:
        if os.fstat(source.fileno()).st_size > MAX_ZIP:
            raise ValueError("ZIP size limit exceeded")
        with zipfile.ZipFile(source) as archive:
            if len(archive.infolist()) > MAX_FILES:
                raise ValueError("ZIP entry limit exceeded")
            for info in archive.infolist():
                name = info.orig_filename
                if len(name) > 512 or name != info.filename:
                    raise ValueError(f"Unsafe name {name!r}")
                for component in name.removesuffix("/").split("/"):
                    safe_name(component)
                check_extra(info.extra)
                key = name.rstrip("/").casefold()
                if key in seen:
                    raise ValueError(f"Duplicate entry {name!r}")
                seen.add(key)
                kind = stat.S_IFMT(info.external_attr >> 16)
                expected = stat.S_IFDIR if info.is_dir() else stat.S_IFREG
                if (kind not in (0, expected) or info.external_attr & stat.FILE_ATTRIBUTE_REPARSE_POINT
                        or info.flag_bits & 1 or info.compress_type not in
                        (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED)):
                    raise ValueError(f"Link or unsupported entry {name!r}")
                total += info.file_size
                if info.file_size > MAX_FILE or total > MAX_TOTAL:
                    raise ValueError("Uncompressed size limit exceeded")
                if info.is_dir():
                    if info.file_size:
                        raise ValueError("Directory has data")
                    continue
                with archive.open(info) as member:
                    data = member.read(info.file_size + 1)
                if len(data) != info.file_size:
                    raise ValueError(f"Invalid size for {name!r}")
                if (name.lower().endswith(tuple(ARCHIVES)) or data.startswith(MAGIC)
                        or data[257:262] == b"ustar"):
                    raise ValueError(f"Nested archive {name!r}")
                files[name] = data
    return files


def parse(data, kind):
    if len(data) > MAX_KICAD or data.count(b"(") > 50000:
        raise ValueError("KiCad size limit exceeded")
    text = data.decode("utf-8-sig")
    # The shared reader only consumes ASCII whitespace between atoms.
    if "\0" in text or re.search(r"[^\S \t\r\n\f\v]", text):
        raise ValueError("Invalid KiCad text")
    roots = parse_sexpr(text)
    if len(roots) != 1 or roots[0].head != kind:
        raise ValueError(f"Expected one {kind}")
    return text, roots[0]


def pin_numbers(symbol):
    if symbol.find("extends"):
        raise ValueError("Inherited symbols need a complete pin definition")
    pins = []
    for unit in [symbol, *symbol.find_all("symbol")]:
        for pin in unit.find_all("pin"):
            numbers = pin.find_all("number")
            if len(numbers) != 1 or not numbers[0].atom(1):
                raise ValueError("Invalid pin number")
            pins.append(numbers[0].atom(1))
    if not pins or len(set(pins)) != len(pins):
        raise ValueError("Empty or duplicate pin numbers")
    return pins


def pad_numbers(footprint):
    return list(dict.fromkeys(p.atom(1) for p in footprint.find_all("pad") if p.atom(1)))


def contacts(files, name):
    maps = [p for p in (name + ".json", Path(name).with_suffix(".json").as_posix())
            if p in files]
    if len(maps) > 1:
        raise ValueError(f"Ambiguous terminal maps for {name}")
    if maps:
        spec = json.loads(files[maps[0]])
        terms = spec.get("terminals") if isinstance(spec, dict) else None
        if terms is not None:
            if not isinstance(terms, dict) or "" in terms:
                raise ValueError("Invalid terminal map")
            return sorted(terms) or None
    # Only explicit contact labels count. Never infer numbers from solid order.
    numbers = re.findall(rb"(?:\b(?:MANIFOLD_SOLID_BREP|FACETED_BREP)\s*\(\s*'|\bDEF\s+)"
                         rb"(?:pin|pad|terminal|contact)[ _-]+([a-z0-9.+-]+)(?='|\s)",
                         files[name], re.I)
    return sorted({n.decode("ascii") for n in numbers}) or None


@dataclass
class Archive:
    files: dict
    symbols: dict
    footprints: dict
    models: dict
    terms: dict

    def catalog(self):
        return dict(symbols=self.symbols, footprints=self.footprints, models=self.models,
                    license_and_readme=self.terms, model_absent=not self.models)


def inspect_archive(path):
    files = read_zip(path)
    result = Archive(files, {}, {}, {}, {})
    for name, data in files.items():
        suffix = Path(name).suffix.lower()
        if suffix == ".kicad_sym":
            _, root = parse(data, "kicad_symbol_lib")
            for sym in root.find_all("symbol"):
                label = safe_name(sym.atom(1))
                key = f"{name}#{label}"
                if key in result.symbols:
                    raise ValueError(f"Duplicate symbol {key}")
                result.symbols[key] = dict(file=name, name=label, pins=pin_numbers(sym))
        elif suffix == ".kicad_mod":
            _, root = parse(data, "footprint")
            result.footprints[name] = dict(name=safe_name(root.atom(1)), pads=pad_numbers(root))
        elif suffix in MODELS:
            if re.search(rb"\b(?:EXTERNPROTO|Inline|Script|url|EXTERNAL_SOURCE|"
                         rb"DOCUMENT_FILE|EXTERNALLY_DEFINED_ITEM)\b", data, re.I):
                raise ValueError(f"External or active model content in {name!r}")
            result.models[name] = dict(contacts=contacts(files, name))
        elif re.match(r"(?:license|licence|copying|readme|notice)\b", Path(name).name, re.I):
            result.terms[name] = data.decode("utf-8-sig")
    return result


def edit(text, edits):
    chunks = []
    start = 0
    for left, right, value in sorted(edits):
        chunks.extend((text[start:left], value))
        start = right
    return "".join(chunks) + text[start:]


def selected_symbol(data, name, footprint):
    text, root = parse(data, "kicad_symbol_lib")
    edits = []
    for sym in root.find_all("symbol"):
        if sym.atom(1) != name:
            edits.append((sym.start, sym.end, ""))
            continue
        props = [p for p in sym.find_all("property") if p.atom(1) == "Footprint"]
        value = _quote_kicad_str(footprint)
        if props:
            if len(props) != 1 or props[0].atom(2, None) is None:
                raise ValueError("Invalid Footprint property")
            old = props[0].items[2]
            edits.append((old.start, old.end, value))
        else:
            pos = sym.items[1].end
            edits.append((pos, pos, f' (property "Footprint" {value} (at 0 0 0) '
                          '(effects (font (size 1 1)) (hide yes)))'))
    return edit(text, edits).encode()


def selected_footprint(data, model):
    text, root = parse(data, "footprint")
    edits = []
    references = root.find_all("model")
    matches = [ref for ref in references if ref.atom(1).replace("\\", "/").split("/")[-1] == model]
    if len(matches) > 1:
        raise ValueError("Ambiguous model placement")
    for ref in references:
        if ref in matches:
            old = ref.items[1]
            edits.append((old.start, old.end, _quote_kicad_str(model)))
        else:
            edits.append((ref.start, ref.end, ""))
    if model and not matches:
        pos = root.end - 1
        edits.append((pos, pos, f" (model {_quote_kicad_str(model)})"))
    return edit(text, edits).encode()


def check_directory(library):
    for path in (library, *library.parents):
        info = path.lstat()
        if (not stat.S_ISDIR(info.st_mode)
                or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
            raise ValueError(f"Unsafe library directory {path}")


def collisions(library, names):
    check_directory(library)
    keys = {safe_name(n).casefold() for n in names}
    return sorted(p.name for p in library.iterdir() if p.name.casefold() in keys)


def publish(library, files, approved):
    """Stage on the same volume. Publish whole files and undo a failed batch."""
    check_directory(library)
    with tempfile.TemporaryDirectory(dir=library) as folder:
        stage = Path(folder)
        for name, data in files.items():
            (stage / safe_name(name)).write_bytes(data)
        existing = collisions(library, files)
        if existing != approved:
            raise ValueError(f"Library changed. Review collisions again {existing}")
        backups = stage / "previous"
        backups.mkdir()
        for name in existing:
            dest = library / name
            info = dest.lstat()
            if (name not in files or not stat.S_ISREG(info.st_mode)
                    or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
                raise ValueError(f"Unsafe or case-ambiguous replacement {name!r}")
            os.link(dest, backups / name)
        written = []
        try:
            for name in files:
                if name in existing:
                    os.replace(stage / name, library / name)
                else:
                    # Atomic no-clobber even if another writer created the file.
                    os.link(stage / name, library / name)
                written.append(name)
        except OSError:
            for name in reversed(written):
                if name in existing:
                    os.replace(backups / name, library / name)
                else:
                    (library / name).unlink()
            raise


def import_part(archive, library, symbol, footprint, model=None, *, apply=False, replace=False):
    """Preview by default. Use 'none' to explicitly omit an available model."""
    if symbol not in archive.symbols or footprint not in archive.footprints:
        raise ValueError("Select an exact symbol and footprint from the catalog")
    if model is None and not archive.models:
        model = "none"
    if model != "none" and model not in archive.models:
        raise ValueError("Select an exact model or 'none'")
    model = None if model == "none" else model
    sym, fp = archive.symbols[symbol], archive.footprints[footprint]
    pins, pads = set(sym["pins"]), set(fp["pads"])
    terminals = archive.models[model]["contacts"] if model else None
    report = dict(symbol=symbol, footprint=footprint, model=model,
                  model_absent=not archive.models, contacts=terminals,
                  missing_pads=sorted(pins - pads), extra_pads=sorted(pads - pins),
                  missing_contacts=sorted(pads - set(terminals)) if terminals else None,
                  extra_contacts=sorted(set(terminals) - pads) if terminals else None,
                  pin_map=[[pin, pin if pin in pads else None] for pin in sym["pins"]])
    library = library.absolute()
    nickname = safe_name(library.stem)
    model_name = Path(model).name if model else None
    files = {
        sym["name"] + ".kicad_sym": selected_symbol(
            archive.files[sym["file"]], sym["name"], nickname + ":" + fp["name"]),
        fp["name"] + ".kicad_mod": selected_footprint(archive.files[footprint], model_name),
    }
    if model:
        files[model_name] = archive.files[model]
    files[sym["name"] + ".part.json"] = json.dumps(
        dict(report, license_and_readme=archive.terms), indent=2).encode()
    conflicts = collisions(library, files)
    report.update(files=list(files), collisions=conflicts, saved=False)
    if apply:
        if any(report[k] for k in ("missing_pads", "extra_pads", "missing_contacts", "extra_contacts")):
            raise ValueError(f"Pin, pad or contact mismatch {report}")
        if conflicts and not replace:
            raise ValueError(f"Approval required for {conflicts}")
        publish(library, files, conflicts)
        report["saved"] = True
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("archive", type=Path)
    parser.add_argument("library", nargs="?", type=Path)
    parser.add_argument("--symbol")
    parser.add_argument("--footprint")
    parser.add_argument("--model")
    parser.add_argument("--apply", action="store_true")
    parser.add_argument("--replace", action="store_true")
    args = parser.parse_args(argv)
    try:
        archive = inspect_archive(args.archive)
        report = archive.catalog()
        if args.library:
            report["selection"] = import_part(archive, args.library, args.symbol, args.footprint,
                                              args.model, apply=args.apply, replace=args.replace)
        elif args.apply or args.replace or args.symbol or args.footprint or args.model:
            raise ValueError("Specify a project library")
        print(json.dumps(report, indent=2))
        return 0
    except (OSError, ValueError, zipfile.BadZipFile, zlib.error, NotImplementedError, RecursionError) as exc:
        print(f"Import refused: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
