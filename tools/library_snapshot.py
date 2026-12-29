#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Freeze or review an offline project library. Only an approved update moves CURRENT."""
import argparse
from collections import defaultdict
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys

from kicad_noswig import _quote_kicad_str
from library_identity import compare, device_errors, read_manifest, require, signal_errors
from part_archive_import import edit, pin_numbers, safe_name
from project_save_check import Project, field, one, prop


MANIFEST = "kr_library.json"
INDEX = "kr_snapshot.json"


def encode(value):
    return (json.dumps(value, sort_keys=True, indent=2, allow_nan=False) + "\n").encode()


def digest(data):
    return hashlib.sha256(data).hexdigest()


def nodes(root):
    yield root
    for child in root.items:
        if child.is_list:
            yield from nodes(child)


class LibraryProject(Project):
    """Use the save check's hierarchy and link checks. Rebase only explicit local inputs."""

    def __init__(self, board, external):
        self.external = Path(external).resolve(strict=True) if external else None
        self.sources = {}
        self.models = {}
        self.instance_models = defaultdict(dict)
        self.table_rows = {"sym": {}, "fp": {}}
        super().__init__(board)

    def source(self, value):
        # Reject network and drive-relative paths before any filesystem operation.
        require(value and not value.startswith(("//", "\\")) and "://" not in value,
                "Expected a local library path")
        path = Path(value)
        if not path.is_absolute():
            return self.local(value)
        require(self.external and path.is_relative_to(self.external) and ".." not in path.parts,
                "External path requires --external and a file below it")
        name = self.local("kr_external/" + path.relative_to(self.external).as_posix())
        require(not (self.root / name).exists(), f"External path collision {name}")
        self.sources[name] = path
        return name

    def read(self, name):
        if name in self.files:
            return self.files[name]
        path = Path(name)
        if name in self.sources or path.parent.as_posix() in self.sources:
            source = self.sources.get(name) or self.sources[path.parent.as_posix()] / path.name
            require(source.resolve(strict=True) == source and source.is_file(), "Indirect library file")
            self.files[name] = source.read_bytes()
            return self.files[name]
        return super().read(name)

    def resolve(self, kind, identity, units=()):
        # Import only the table rows actually used. Never search installed libraries.
        table_name = kind + "-lib-table"
        table = self.parse(table_name, kind + "_lib_table")
        nickname = identity.partition(":")[0]
        lib = one([n for n in table.find_all("lib") if field(n, "name") == nickname], nickname)
        uri = one(lib.find_all("uri"), "library URI")
        value = field(lib, "uri")
        if Path(value).is_absolute():
            uri.items[1].value = "${KIPRJMOD}/" + self.source(value)
        result = super().resolve(kind, identity, units)
        self.table_rows[kind][nickname] = self.local(field(lib, "uri"))
        return result

    def tables(self):
        for kind in ("sym", "fp"):
            name = kind + "-lib-table"
            table = self.parsed.get(name)
            if not table:
                continue
            rows = []
            for nick, path in self.table_rows[kind].items():
                value = "${KIPRJMOD}/" + path
                rows.append(f'  (lib (name {_quote_kicad_str(nick)}) (type "KiCad") '
                            f'(uri {_quote_kicad_str(value)}) (options "") (descr ""))')
            self.files[name] = (f"({kind}_lib_table (version 7)\n" + "\n".join(sorted(rows)) + ")\n").encode()

    def model(self, name, simulation, stack=()):
        require(name not in stack, f"Circular model include {name}")
        key = (name, simulation)
        if key in self.models:
            return self.models[key]
        data = self.read(name)
        result = {name: digest(data)}
        if simulation:
            for line in data.decode("utf-8-sig").splitlines():
                match = re.match(r"\s*\.(inc(?:lude)?|lib)\s+(.+)", line, re.I)
                if not match:
                    continue
                args = re.fullmatch(r'''(?:"([^"]+)"|'([^']+)'|(\S+))(?:\s+(\S+))?\s*''', match[2])
                require(args, f"Invalid model include in {name}")
                if match[1].lower() == "lib" and not args[4]:
                    require(args[3] and re.fullmatch(r"[\w-]+", args[3]),
                            f"Ambiguous .lib declaration in {name}")
                    continue  # Local section declaration.
                ref = args[1] or args[2] or args[3]
                child = self.local(ref, Path(name).parent)
                if name in self.sources:
                    require(child.startswith("kr_external/"), "External model include escapes root")
                    self.sources[child] = self.external / child.split("/", 1)[1]
                result.update(self.model(child, True, (*stack, name)))
        else:
            require(not re.search(rb"\b(?:EXTERNPROTO|Inline|Script|url|EXTERNAL_SOURCE|"
                                  rb"DOCUMENT_FILE|EXTERNALLY_DEFINED_ITEM)\b", data, re.I),
                    f"External or active model content in {name}")
        self.models[key] = result
        return result

    def assets(self):
        """Collect model references from board, sheets, caches and libraries."""
        assets = {}
        for name, root in self.parsed.items():
            if root.head not in ("kicad_symbol_lib", "footprint", "kicad_pcb", "kicad_sch"):
                continue
            references = {}
            edits = []
            owner = None
            for node in nodes(root):
                if owner is not None and node.start >= owner.end:
                    owner = None
                if owner is None and ((root.head == "kicad_pcb" and node.head == "footprint")
                                      or (root.head == "kicad_sch" and node.head == "symbol")):
                    owner = node
                simulation = node.head == "property" and node.atom(1).lower() in (
                    "sim.library", "spice_lib_file")
                if not simulation and node.head != "model":
                    continue
                index = 2 if simulation else 1
                value = node.atom(index)
                if not value and simulation:
                    continue
                local = self.source(value)
                models = self.model(local, simulation)
                references.update(models)
                if owner is not None:
                    identifier = field(owner, "lib_id", "") or owner.atom(1)
                    self.instance_models[identifier].update(models)
                if Path(value).is_absolute():
                    token = node.items[index]
                    edits.append((token.start, token.end, _quote_kicad_str("${KIPRJMOD}/" + local)))
            if edits:
                raw = self.files[name]
                bom = b"\xef\xbb\xbf" if raw.startswith(b"\xef\xbb\xbf") else b""
                self.files[name] = bom + edit(raw.decode("utf-8-sig"), edits).encode()
            assets[name] = dict(file=name, sha256=digest(self.files[name]), models=references)
        return assets


def graphic_pins(symbol):
    pin_numbers(symbol)  # Reject aliases, duplicate numbers and incomplete definitions.
    details, gates = {}, {}
    for body in [symbol, *symbol.find_all("symbol")]:
        if body is symbol:
            unit = "0"
        else:
            match = re.fullmatch(r".+_([0-9]+)_[0-9]+", body.atom(1))
            require(match, "Invalid graphic gate")
            unit = match[1]
        for pin in body.find_all("pin"):
            number = pin.find("number").atom(1)
            details[number] = (one(pin.find_all("name"), "pin name").atom(1), pin.atom(1))
            gates[number] = unit
    return details, gates


def check_instances(project, doc, graphics, board):
    """Use full sheet paths, including every use of a repeated sheet."""
    bindings = doc["instances"]
    used = set()
    root_id = field(project.parsed[board.with_suffix(".kicad_sch").name], "uuid")
    placements = {}
    for file, root in project.parsed.items():
        if root.head in ("kicad_sch", "kicad_pcb"):
            for node in root.find_all("symbol") + root.find_all("footprint"):
                placements[file, field(node, "uuid", field(node, "tstamp", ""))] = node

    def check_order_code(file, uid, part):
        node = placements[file, uid]
        for key in ("manufacturer", "mpn"):
            value = prop(node, key, default="")
            require(not value or value == part[key], f"{uid}: Wrong {key}")

    order_codes = {}
    for (file, kind, uid), link in project.links.items():
        if kind != "symbol":
            continue
        cache = project.parsed[file].find("lib_symbols")
        key = link["alias"] or link["symbol"]
        cached = graphic_pins(one([s for s in cache.find_all("symbol") if s.atom(1) == key], key))
        for owner, path, ref, unit in link["instances"]:
            if owner != board.stem:
                continue
            instance = path + "/" + uid
            target = bindings.get(instance)
            if link["footprint"]:
                require(target in doc["parts"], f"{ref}: Missing part binding {instance}")
                part = doc["parts"][target]
                require(order_codes.setdefault(ref, target) == target,
                        f"{ref}: Different parts selected for gates of one instance")
                check_order_code(file, uid, part)
                device = doc["devices"][part["device"]]
                component = doc["components"][device["component"]]
                package = doc["packages"][device["package"]]
                require(link["footprint"] == package["lib_id"], f"{ref}: Wrong package")
            else:
                require(target in doc["components"], f"{ref}: Missing component binding {instance}")
                component = doc["components"][target]
            gate = component["gates"].get(unit)
            require(gate, f"{ref}: Missing gate {unit}")
            symbol = doc["symbols"][gate["symbol"]]
            require(symbol["lib_id"] == link["symbol"] and
                    cached == (graphics[gate["symbol"]], symbol["pins"]), f"{ref}: Wrong symbol or cache")
            used.add(instance)
    for (file, kind, uid), link in project.links.items():
        if kind != "footprint":
            continue
        path = link["path"]
        # Board-only footprints have an explicit binding by board UUID.
        instance = (path if path in used else "/" + root_id + path) if path else uid
        target = bindings.get(instance)
        require(target in doc["parts"], f"Missing footprint binding {uid}")
        check_order_code(file, uid, doc["parts"][target])
        device = doc["devices"][doc["parts"][target]["device"]]
        require(doc["packages"][device["package"]]["lib_id"] == link["footprint"],
                f"Wrong footprint binding {uid}")
        used.add(instance)
    require(used == set(bindings), "Unknown instance binding")


@dataclass
class Snapshot:
    board: str
    doc: dict
    files: dict
    errors: list
    broken: dict

    @property
    def revision(self):
        return digest(self.files[INDEX])

    def valid(self):
        require(not self.errors and not self.broken, f"Invalid snapshot {self.errors} {self.broken}")


def collect(board, external=None):
    board = Path(board)
    project = LibraryProject(board, external)
    doc = read_manifest(project.read(MANIFEST))
    graphics, physical, paths = {}, {}, {}
    for layer, kind in (("symbols", "sym"), ("packages", "fp")):
        for uid, entry in doc[layer].items():
            path = project.resolve(kind, entry["lib_id"])["file"]
            paths[uid] = path
            root = project.parsed[path]
            if kind == "sym":
                member = entry["lib_id"].split(":")[1]
                symbol = one([s for s in root.find_all("symbol") if s.atom(1) == member], member)
                graphics[uid], gates = graphic_pins(symbol)
                if entry["pins"] != gates:
                    project.errors.append(f"Graphic pins differ on {uid}")
            else:
                physical[uid] = {n.atom(1) for n in root.find_all("pad") if n.atom(1)}
                if physical[uid] != set(entry["pads"]):
                    project.errors.append(f"Physical pads differ on {uid}")
    components = {uid: signal_errors(component, graphics)
                  for uid, component in doc["components"].items()}
    for uid, issues in components.items():
        project.errors.extend(f"{uid}: {issue}" for issue in issues)
    broken = device_errors(doc, components, physical)
    if not broken and not project.errors:
        check_instances(project, doc, graphics, board)
    project.tables()
    assets = project.assets()
    for layer in ("symbols", "packages"):
        for uid, entry in doc[layer].items():
            entry["assets"] = dict(assets[paths[uid]],
                                   instance_models=project.instance_models[entry["lib_id"]])
    files = project.files
    files[MANIFEST] = encode(doc)
    require(INDEX not in files and len({name.casefold() for name in files}) == len(files),
            "Snapshot file collision")
    files[INDEX] = encode(dict(schema_version=1, board=board.name,
                               sha256={name: digest(data) for name, data in files.items()}))
    return Snapshot(board.name, doc, files, sorted(project.errors), broken)


def local_file(directory, name):
    path = directory
    for part in name.split("/"):
        path /= safe_name(part)
        require(not path.is_symlink(), f"Indirect input {name}")
    return path


def load(directory):
    """Check original bytes first. Rebuilding the index also checks dependency closure."""
    directory = Path(directory)
    index = directory / INDEX
    require(not directory.is_symlink() and not index.is_symlink(), "Indirect snapshot")
    raw = index.read_bytes()
    require(digest(raw) == directory.name, "Snapshot index changed")
    metadata = json.loads(raw)
    for name, expected in metadata["sha256"].items():
        path = local_file(directory, name)
        require(path.is_file() and digest(path.read_bytes()) == expected, f"Digest mismatch {name}")
    snapshot = collect(directory / safe_name(metadata["board"]))
    snapshot.valid()
    require(snapshot.files[INDEX] == raw, "Snapshot dependencies changed")
    return snapshot


def current(store):
    marker = store / "CURRENT"
    require(not marker.is_symlink(), "Indirect revision marker")
    revision = marker.read_text(encoding="ascii").strip()
    require(re.fullmatch("[a-f0-9]{64}", revision), "Invalid revision")
    return store / revision


def publish(store, snapshot, previous):
    """One atomic pointer switch. A failed publication leaves the old generation usable."""
    snapshot.valid()
    store.mkdir(parents=True, exist_ok=True)
    lock = store / ".publishing"
    lock.mkdir()
    try:
        marker = store / "CURRENT"
        if previous is None:
            require(not marker.exists() and not marker.is_symlink(), "Store already initialized")
        else:
            require(load(current(store)).revision == previous, "Approved revision changed")
        destination = store / snapshot.revision
        if not destination.exists():
            stage = lock / snapshot.revision
            for name, raw in snapshot.files.items():
                target = local_file(stage, name)
                target.parent.mkdir(parents=True, exist_ok=True)
                with target.open("xb") as output:
                    output.write(raw)
            load(stage)
            os.replace(stage, destination)
        else:
            load(destination)
        token = lock / "CURRENT"
        token.write_bytes((snapshot.revision + "\n").encode("ascii"))
        os.replace(token, marker)
    finally:
        shutil.rmtree(lock)


def review(store, board, external=None, approve=None):
    old = load(current(store))
    board = Path(board)
    # A proposal can be a working copy or a previous sealed revision. Do not
    # silently re-seal an edited revision when a user asks for a rollback.
    if (board.parent / INDEX).exists() or re.fullmatch("[a-f0-9]{64}", board.parent.name):
        new = load(board.parent)
        require(new.board == board.name, "Wrong board in proposed revision")
    else:
        new = collect(board, external)
    changes, affected = compare(old.doc, new.doc)
    changed_files = sorted(name for name in old.files.keys() | new.files.keys()
                           if old.files.get(name) != new.files.get(name) and name not in (INDEX, MANIFEST))
    # A library update cannot replace a sheet, board, project settings or design rules.
    if old.board != new.board or any(name.endswith((".kicad_pcb", ".kicad_sch", ".kicad_pro", ".kicad_dru"))
                                     for name in changed_files):
        new.errors.append("Design files changed")
    report = dict(before=old.revision, after=new.revision, changes=changes, files=changed_files,
                  affected=affected, errors=new.errors, broken_devices=new.broken, status="blocked")
    if new.errors or new.broken:
        return report
    report["impact"] = ("breaking" if changed_files or any(c["impact"] == "breaking" for c in changes)
                        else "cosmetic" if changes else "unchanged")
    report["approval"] = digest(encode([old.revision, new.revision]))
    report["status"] = "preview"
    if approve is not None:
        require(approve == report["approval"], "Approval does not match this update")
        publish(store, new, old.revision)
        report["status"] = "applied"
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    actions = parser.add_subparsers(dest="action", required=True)
    for name in ("freeze", "verify", "update"):
        command = actions.add_parser(name, allow_abbrev=False)
        command.add_argument("store", type=Path)
        if name != "verify":
            command.add_argument("board", type=Path)
            command.add_argument("--external", type=Path, help="Allow local assets below this directory")
        if name == "update":
            command.add_argument("--approve", help="Exact token from the preview")
    args = parser.parse_args(argv)
    try:
        if args.action == "update":
            report = review(args.store, args.board, args.external, args.approve)
        else:
            if args.action == "freeze":
                snapshot = collect(args.board, args.external)
                publish(args.store, snapshot, None)
            else:
                snapshot = load(current(args.store))
            report = dict(status="verified", revision=snapshot.revision,
                          board=f"{snapshot.revision}/{snapshot.board}")
        print(encode(report).decode(), end="")
        return int(report["status"] == "blocked")
    except (OSError, ValueError, KeyError, IndexError, TypeError, OverflowError, RuntimeError) as exc:
        print(f"Library operation refused: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
