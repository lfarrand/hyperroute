#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check a private KiCad save against the source project (item 449)."""
import argparse
from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path, PureWindowsPath
import re
import subprocess
import tempfile

from kicad_noswig import KICAD10_MAX_BOARD_VERSION, KICAD10_MAX_SCHEMATIC_VERSION, parse_sexpr


def one(nodes, label):
    if len(nodes) != 1:
        raise ValueError(f"Expected one {label}. Found {len(nodes)}.")
    return nodes[0]


def field(node, key, default=None):
    values = node.find_all(key)
    if not values and default is not None:
        return default
    child = one(values, key)
    if len(child.items) != 2 or child.items[1].is_list:
        raise ValueError(f"Invalid {key}.")
    return child.atom(1)


def prop(node, *keys, default=None):
    values = [p for p in node.find_all("property") if p.atom(1).lower() in keys]
    if not values and default is not None:
        return default
    value = one(values, keys[0]).atom(2, None)
    if value is None:
        raise ValueError(f"Invalid {keys[0]}.")
    return value


def pads(node):
    # Keep duplicate and unnumbered pads. A set would hide a missing contact.
    numbers = [p.atom(1, None) for p in node.find_all("pad")]
    if None in numbers:
        raise ValueError("Missing pad number.")
    return sorted(numbers)


def check_units(symbol, units):
    available = set()
    for body in symbol.find_all("symbol"):
        match = re.fullmatch(r".+_(\d+)_\d+", body.atom(1))
        if match:
            available.add(int(match[1]))
    for unit in units:
        if not unit.isdecimal() or int(unit) < 1 or int(unit) not in available:
            raise ValueError(f"Unknown symbol unit {unit}.")


class Project:
    """Read the exact files that the private copy needs. Keep project-relative names."""

    def __init__(self, board):
        self.root = board.parent.resolve(strict=True)
        self.files = {}
        self.parsed = {}
        self.digests = {}
        self.parts = set()
        self.versions = {}
        self.links = {}
        self.errors = []
        if board.suffix != ".kicad_pcb":
            raise ValueError("Select a .kicad_pcb file.")
        for ext in (".kicad_pro", ".kicad_dru"):
            path = board.with_suffix(ext)
            if path.exists():
                self.read(path.name)
        self.board(board.name)
        root_sheet = board.with_suffix(".kicad_sch").name
        self.sheet(root_sheet, ())
        self.check_instances(root_sheet)

    def local(self, name, base="."):
        if name.startswith("${KIPRJMOD}/"):
            name, base = name[len("${KIPRJMOD}/"):], "."
        if not name or PureWindowsPath(name).anchor or any(c in name for c in "$\\:\0"):
            raise ValueError("Expected a local project path.")
        # Check each component. A path that leaves the project and re-enters
        # it by name can point back to the original after relocation.
        path = self.root
        for part in (Path(base) / name).parts:
            if part == "..":
                if path == self.root:
                    raise ValueError("Path outside the project.")
                path = path.parent
            else:
                path = path / part
                if path.is_symlink() or path.resolve() != path:
                    raise ValueError("Indirect path in project.")
        return path.relative_to(self.root).as_posix()

    def read(self, name):
        if name not in self.files:
            path = self.root / self.local(name)
            try:
                self.files[name] = path.read_bytes()
            except OSError as exc:
                raise ValueError(f"{name}: {exc.strerror}") from exc
        return self.files[name]

    def parse(self, name, kind):
        if name not in self.parsed:
            root = one(parse_sexpr(self.read(name).decode("utf-8-sig")), name)
            self.parsed[name] = root
        if self.parsed[name].head != kind:
            raise ValueError(f"{name}: Expected {kind}.")
        return self.parsed[name]

    def design_file(self, name, kind):
        root = self.parse(name, kind)
        version = field(root, "version")
        if not re.fullmatch("[0-9]{8}", version):
            raise ValueError(f"{name}: Invalid format version.")
        self.versions[name] = dict(format=int(version), writer=field(root, "generator", ""),
                                   writer_version=field(root, "generator_version", ""))
        return root

    def resolve(self, kind, identity, units=()):
        nickname, _, part = identity.partition(":")
        if not nickname or not part or any(c in part for c in ":/\\"):
            raise ValueError("Expected a library name and a part name.")
        table = self.parse(kind + "-lib-table", kind + "_lib_table")
        lib = one([n for n in table.find_all("lib") if field(n, "name") == nickname], nickname)
        if field(lib, "type") != "KiCad" or lib.find("disabled") or field(lib, "options", ""):
            raise ValueError(f"Cannot verify library {nickname}.")
        path = self.local(field(lib, "uri"))
        self.parts.add((kind, path, part))
        if kind == "fp":
            path = self.local(part + ".kicad_mod", path)
            node = self.parse(path, "footprint")
            if node.atom(1) != part:
                raise ValueError(f"{path}: The footprint name differs.")
            detail = {"pads": pads(node)}
        else:
            symbols = self.parse(path, "kicad_symbol_lib").find_all("symbol")
            seen = set()
            while part not in seen:
                seen.add(part)
                symbol = one([s for s in symbols if s.atom(1) == part], part)
                if not symbol.find("extends"):
                    check_units(symbol, units)
                    break
                part = field(symbol, "extends")
            else:
                raise ValueError("Circular symbol alias.")
            detail = {}
        if path not in self.digests:
            self.digests[path] = hashlib.sha256(self.files[path]).hexdigest()
        return dict(file=path, sha256=self.digests[path], **detail)

    def add(self, file, kind, uid, **values):
        key = (file, kind, uid)
        if not uid or key in self.links:
            raise ValueError(f"{file}: Missing or duplicate {kind} UUID.")
        self.links[key] = values
        return values

    def board(self, name):
        root = self.design_file(name, "kicad_pcb")
        if root.find("module"):
            raise ValueError("Cannot verify legacy modules.")
        for fp in root.find_all("footprint"):
            uid = field(fp, "uuid", field(fp, "tstamp", ""))
            ref = prop(fp, "reference", default="")
            if not ref:
                ref = one([t for t in fp.find_all("fp_text") if t.atom(1) == "reference"],
                          "footprint reference").atom(2)
            link = self.add(name, "footprint", uid, reference=ref, footprint=fp.atom(1),
                            path=field(fp, "path", ""), pads=pads(fp))
            try:
                link["library"] = self.resolve("fp", link["footprint"])
                if link["pads"] != link["library"]["pads"]:
                    raise ValueError("Board and library pads differ.")
            except ValueError as exc:
                self.errors.append(f"{name} {ref}: {exc}")

    def sheet(self, name, ancestors):
        if name in ancestors:
            raise ValueError(f"{name}: Circular sheet path.")
        if name in self.versions:
            return
        root = self.design_file(name, "kicad_sch")
        self.add(name, "sheet", field(root, "uuid"))
        for sheet in root.find_all("sheet"):
            path = self.local(prop(sheet, "sheetfile", "sheet file"), Path(name).parent)
            if not path.endswith(".kicad_sch"):
                raise ValueError(f"{name}: Invalid child sheet.")
            self.add(name, "child", field(sheet, "uuid"), file_name=path)
            self.sheet(path, (*ancestors, name))
        for sym in root.find_all("symbol"):
            instances = []
            for group in sym.find_all("instances"):
                for project in group.find_all("project"):
                    for path in project.find_all("path"):
                        instances.append((project.atom(1), path.atom(1), field(path, "reference"),
                                          field(path, "unit")))
            ref = prop(sym, "reference")
            link = self.add(name, "symbol", field(sym, "uuid"), reference=ref,
                            symbol=field(sym, "lib_id"), alias=field(sym, "lib_name", ""),
                            unit=field(sym, "unit"), instances=sorted(instances),
                            footprint=prop(sym, "footprint", default=""))
            try:
                if not instances or any(not all(i) for i in instances):
                    raise ValueError("Missing symbol instance.")
                units = sorted({link["unit"], *(i[3] for i in instances)})
                cache = one(root.find_all("lib_symbols"), "symbol cache")
                key = link["alias"] or link["symbol"]
                check_units(one([s for s in cache.find_all("symbol") if s.atom(1) == key], key), units)
                link["library"] = self.resolve("sym", link["symbol"], units)
                if link["footprint"]:
                    link["package"] = self.resolve("fp", link["footprint"])
            except ValueError as exc:
                self.errors.append(f"{name} {ref}: {exc}")

    def check_instances(self, root):
        # A shared child has one file but one instance per path from the root.
        # Count paths without materializing the product of all repeated sheets.
        children = {}
        parents = {}
        for (name, kind, uid), link in self.links.items():
            if kind == "child":
                children[name, uid] = link["file_name"]
                parents.setdefault(link["file_name"], []).append(name)

        @lru_cache(None)
        def count(name):
            return 1 if name == root else sum(count(parent) for parent in parents[name])

        root_id = field(self.parsed[root], "uuid")
        project = Path(root).stem
        symbols = {}
        for (name, kind, uid), link in self.links.items():
            if kind != "symbol":
                continue
            instances = [(p, ref) for owner, p, ref, _ in link["instances"] if owner == project]
            if len(instances) != count(name) or len({p for p, _ in instances}) != len(instances):
                self.errors.append(f"{name} {uid}: Missing or duplicate instance path.")
            for path, ref in instances:
                parts = path.split("/")
                target = root
                for child in parts[2:]:
                    target = children.get((target, child))
                if parts[:2] != ["", root_id] or target != name:
                    self.errors.append(f"{name} {uid}: Incorrect instance path.")
                # Board paths can omit the root sheet UUID.
                symbols[path + "/" + uid] = (ref, link["footprint"])

        for (name, kind, uid), link in self.links.items():
            if kind == "footprint" and link["path"]:
                path = link["path"]
                symbol = symbols.get(path, symbols.get("/" + root_id + path))
                if symbol != (link["reference"], link["footprint"]):
                    self.errors.append(f"{name} {uid}: Cannot match the footprint to its symbol.")


def compare(report, before, after, stage):
    for name in sorted(before.versions.keys() | after.versions.keys()):
        old = before.versions.get(name)
        new = after.versions.get(name)
        if old is None or new is None:
            report["errors"].append(f"{name}: File added or removed.")
        elif new["format"] < old["format"]:
            report["errors"].append(f"{name}: Format downgrade.")
        report["files"].append(dict(file=name, stage=stage, before=old, after=new,
                                    upgrade=bool(old and new and new["format"] > old["format"])))
    for key in sorted(before.links.keys() | after.links.keys()):
        old = before.links.get(key)
        new = after.links.get(key)
        if old != new:
            report["changes"].append(dict(file=key[0], kind=key[1], uuid=key[2],
                                          stage=stage, before=old, after=new))


def resave(root, project):
    def run(*args):
        result = subprocess.run(["kicad-cli", *args], cwd=root, capture_output=True, text=True,
                                encoding="utf-8", errors="replace",
                                creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
        if result.returncode:
            message = (result.stderr or result.stdout).strip().replace(str(root), ".")
            raise ValueError(f"KiCad {args[-1]} failed ({result.returncode}). {message}")
        return result.stdout.strip()

    version = run("version")
    if version != "10.0.9":
        raise ValueError(f"Use KiCad 10.0.9. Found {version}.")
    # A board or sheet can load entirely from its cache. Make KiCad read each
    # named library member independently, including the original alias name.
    for kind, library, part in sorted(project.parts):
        option = "--symbol" if kind == "sym" else "--footprint"
        source = library if kind == "sym" else f"{library}/{part}.kicad_mod"
        with tempfile.TemporaryDirectory(dir=root) as output:
            try:
                run(kind, "export", "svg", option, part, "--output", Path(output).name, "./" + library)
            except ValueError as exc:
                raise ValueError(f"{source} ({part}): {exc}") from exc
            if not any(p.stat().st_size for p in Path(output).glob("*.svg")):
                raise ValueError(f"{source}: KiCad did not export {part}.")

    # KiCad upgrades only the selected file, even for the root of a hierarchy.
    for name in project.versions:
        kind = "pcb" if name.endswith(".kicad_pcb") else "sch"
        run(kind, "upgrade", "--force", "./" + name)


def check_save(board, candidate=None, *, approve_upgrade=False):
    """Return the report and private project bytes. A refusal returns no bytes."""
    report = dict(schema_version=1, status="blocked", files=[], changes=[], errors=[])
    try:
        source = Project(Path(board))
        staged = source if candidate is None else Project(Path(candidate))
        report["errors"].extend(source.errors)
        if candidate is not None:
            compare(report, source, staged, "candidate")
            report["errors"].extend(staged.errors)
        if report["errors"] or report["changes"]:
            return report, None

        with tempfile.TemporaryDirectory(prefix="kr-save-") as directory:
            root = Path(directory)
            for name, data in staged.files.items():
                target = root / name
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
            resave(root, staged)
            saved = Project(root / Path(board).name)
            compare(report, staged, saved, "reload")
            report["errors"].extend(saved.errors)
            for name, header in saved.versions.items():
                expected = (KICAD10_MAX_BOARD_VERSION if name.endswith(".kicad_pcb")
                            else KICAD10_MAX_SCHEMATIC_VERSION)
                if header["format"] != expected:
                    report["errors"].append(f"{name}: KiCad did not write the expected format.")
        if report["changes"] or report["errors"]:
            return report, None
        if any(row["upgrade"] for row in report["files"]) and approve_upgrade is not True:
            report["status"] = "approval_required"
            return report, None
        report["status"] = "passed"
        return report, saved.files
    except OSError as exc:
        report["errors"].append(exc.strerror)
    except (ValueError, RuntimeError) as exc:
        report["errors"].append(str(exc))
    return report, None


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("board", type=Path)
    parser.add_argument("--candidate", type=Path, help="Check this project copy before the private save.")
    parser.add_argument("--approve-upgrade", action="store_true", help="Permit format upgrades only.")
    args = parser.parse_args()
    report, files = check_save(args.board, args.candidate, approve_upgrade=args.approve_upgrade)
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0 if files is not None else 1


if __name__ == "__main__":
    raise SystemExit(main())
