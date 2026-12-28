#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Merge three saved KiCad files. Preview first, then give a new output path.

Decisions are a JSON object keyed by the conflict IDs from the preview. Each
entry is "left", "right" or {"value": "(at 12 24)"} (a complete replacement
field, or null to delete). A changed input invalidates the previous decisions.

Without --check, output is an unverified draft. For acceptance, keep each
revision in its own directory with the same project name, companion design,
project and optional rules. Only a flat schematic is supported for live checks.
"""
import argparse
from collections import Counter
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import tempfile

import kicad_noswig as native
from kicad_roundtrip import run_hidden, violation_signature


PCB = ".kicad_pcb"
SCH = ".kicad_sch"
OBJECTS = {
    "footprint", "symbol", "wire", "bus", "bus_entry", "junction", "no_connect",
    "label", "global_label", "hierarchical_label", "sheet", "text", "text_box",
    "segment", "arc", "via", "zone", "group", "dimension", "target", "image",
}


def _digest(data):
    return hashlib.sha256(data).hexdigest()


@dataclass(frozen=True)
class Field:
    # Keep atom tokens verbatim, including quoting, escapes and numeric precision.
    atoms: tuple
    children: tuple = ()

    @property
    def head(self):
        return self.atoms[0]

    def argument(self):
        return self.atoms[1].strip('"') if len(self.atoms) > 1 else ""

    def text(self):
        return "(" + " ".join((*self.atoms, *(c.text() for c in self.children))) + ")"

    def named(self, name):
        return [c for c in self.children if c.head == name]

    def key(self, parent):
        # Property and pin names are local to a part. A pad can share its number.
        if self.head == "property" or (self.head == "net" and parent == "kicad_pcb"):
            return self.head, self.argument()
        if self.head == "pin" and parent == "symbol":
            number = self.named("number")
            return "pin", number[0].argument() if number else self.argument()
        ids = self.named("uuid") or self.named("tstamp")
        if ids:
            return self.head, ids[0].argument().lower()
        if self.head in ("pad", "pin", "project", "path", "symbol"):
            return self.head, self.argument()
        if parent in ("kicad_pcb", "kicad_sch") and (
                self.head in OBJECTS or self.head.startswith("gr_")):
            return self.head, ""
        return self.head,


def _parse(text, expected=None):
    def field(node):
        if not node.head:
            raise ValueError("Expected a named KiCad expression")
        atoms, children = [], []
        for item in node.items:
            if item.is_list:
                children.append(field(item))
            elif children:
                # Mixed lists (e.g. a table with trailing flags) are indivisible.
                return Field((node.head, text[node.items[1].start:node.items[-1].end]))
            else:
                atoms.append(text[item.start:item.end])
        return Field(tuple(atoms), tuple(children))

    roots = native.parse_sexpr(text)
    if len(roots) != 1 or (expected and roots[0].head != expected):
        raise ValueError(f"Expected one {expected or 'field'}")
    return field(roots[0])


def _groups(node):
    groups = {}
    for child in node.children:
        groups.setdefault(child.key(node.head), []).append(child)
    return groups


def _ambiguous(*roots):
    """Include identities that collide only when the two additions meet."""
    seen = {}
    problems = set()

    def visit(node, path):
        for key, group in _groups(node).items():
            here = path + (key,)
            if len(key) > 1 and (not key[1] or len(group) > 1):
                problems.add(here)
            for child in group:
                ids = child.named("uuid") + child.named("tstamp")
                if ids:
                    uid = ids[0].argument().lower()
                    previous = seen.setdefault(uid, here)
                    if len(ids) != 1 or not uid or previous != here or uid in local:
                        problems.update((previous, here))
                    local.add(uid)
                visit(child, here)

    for root in roots:
        local = set()
        visit(root, ())
    return problems


def _texts(group):
    return [node.text() for node in group]


class Merge:
    def __init__(self, sources, decisions):
        self.sources = sources
        self.decisions = decisions
        self.conflicts = []

    def conflict(self, path, reason, groups, context):
        token = _digest(json.dumps([self.sources, path, reason], sort_keys=True).encode())
        record = {"id": token, "path": path, "reason": reason}
        for name, group, parent in zip(("base", "left", "right"), groups, context):
            record[name] = {"fields": _texts(group), "object": parent.text() if parent else None}
        self.conflicts.append(record)
        if token not in self.decisions:
            return groups[0]
        choice = self.decisions[token]
        record["decision"] = choice
        if choice in ("left", "right"):
            return groups[1 if choice == "left" else 2]
        if isinstance(choice, dict) and choice.keys() == {"value"}:
            if choice["value"] is None:
                return []
            if isinstance(choice["value"], str):
                node = _parse(choice["value"])
                if node.key(path[-2][0]) == path[-1]:
                    return [node]
        raise ValueError(f"Invalid decision for {token}")

    def combine(self, nodes, path=(), context=(None, None, None)):
        base, left, right = nodes
        if not path:
            path = ((base.head,),)
        if len(path[-1]) > 1 and base.head not in ("property", "net"):
            context = nodes
        atoms = [n.atoms for n in nodes]
        if atoms[1] == atoms[2] or atoms[2] == atoms[0]:
            prefix = atoms[1]
        elif atoms[1] == atoms[0]:
            prefix = atoms[2]
        else:
            # A value can change independently of its position and other children.
            values = [[Field(a)] for a in atoms]
            selected = self.conflict(path, "edit/edit", values, context)
            if selected and selected[0].children:
                raise ValueError("Resolve only the conflicting value")
            # A deletion must not hide a second conflict inside the field.
            prefix = selected[0].atoms if selected else None

        maps = [_groups(node) for node in nodes]
        children = []
        for key in dict.fromkeys(k for m in maps for k in m):
            groups = [m.get(key, []) for m in maps]
            old, a, b = groups
            here = path + (key,)
            if here in self.ambiguous:
                result = self.conflict(here, "ambiguous identity", groups, context)
            elif here in self.ancestors:
                if all(len(g) == 1 for g in groups):
                    result = self.combine([g[0] for g in groups], here, context)
                else:
                    result = self.conflict(here, "ambiguous identity", groups, context)
            elif a == b or b == old:
                result = a
            elif a == old:
                result = b
            elif all(len(g) == 1 for g in groups):
                result = self.combine([g[0] for g in groups], here, context)
            else:
                reason = "delete/modify" if not a or not b else "edit/edit"
                result = self.conflict(here, reason, groups, context)
            children.extend(result)
        return [] if prefix is None else [Field(prefix, tuple(children))]

    def design(self, nodes):
        root = ((nodes[0].head,),)
        self.ambiguous = {root + path for path in _ambiguous(*nodes)}
        self.ancestors = {path[:i] for path in self.ambiguous for i in range(2, len(path))}
        result = self.combine(nodes)
        unknown = self.decisions.keys() - {r["id"] for r in self.conflicts}
        if unknown:
            raise ValueError("Unknown or stale conflict decision")
        if any("decision" not in r for r in self.conflicts):
            return None
        if len(result) != 1 or _ambiguous(result[0]):
            raise ValueError("Decision leaves an ambiguous or missing design")
        return result[0]


def _shorts(text):
    """Offline screen for touching unlike-net pads. Only KiCad can clear a board."""
    pads = native.parse_board(text)["pads"]
    copper = []
    for pad in pads:
        shape = pad["shape"]
        if pad["net"] and pad["cu_layers"] and shape["bbox"]:
            copper.append(dict(net=pad["net"], layers=set(pad["cu_layers"]),
                               box=tuple(x / 1e6 for x in shape["bbox"]), polys=shape["polys"],
                               identity=pad["uuid"] or f'{pad["ref"]}.{pad["number"]}'))
    faults = Counter()
    copper.sort(key=lambda c: c["box"][0])
    for i, a in enumerate(copper):
        for j in range(i + 1, len(copper)):
            b = copper[j]
            if b["box"][0] > a["box"][2]:
                break
            if a["net"] != b["net"] and native.pad_copper_gap_mm(a, b) == 0:
                faults["short: " + " / ".join(sorted([a["identity"], b["identity"]]))] += 1
    return faults


def _command(*args):
    proc = run_hidden(["kicad-cli", *map(str, args)], capture_output=True, text=True)
    if proc.returncode:
        raise ValueError(f"KiCad failed ({proc.returncode}): {proc.stderr.strip()}")
    if "--schematic-parity" in args and "Failed to fetch schematic netlist" in proc.stderr:
        raise ValueError(proc.stderr.strip())
    return proc.stdout.strip()


def _findings(rows):
    if not isinstance(rows, list) or len(rows) >= native.DRC_UNCONNECTED_CAP:
        raise ValueError("Missing or possibly truncated KiCad report")
    faults = Counter()
    for row in rows:
        if not isinstance(row, dict) or not row.get("type") or not row.get("severity"):
            raise ValueError("Incomplete KiCad finding")
        if any(not (item.get("uuid") or item.get("description")) for item in row.get("items", [])):
            raise ValueError("Missing KiCad item identity")
        identity = violation_signature(row)
        if not row.get("items"):
            identity += row["description"]
        faults[f'{row["severity"]} {identity}'] += 1
    return faults


def _check_project(folder, files, primary):
    for name, data in files.items():
        (folder / name).write_bytes(data)
    board = folder / primary.with_suffix(PCB).name
    schematic = board.with_suffix(SCH)
    if _parse(schematic.read_text("utf-8-sig"), "kicad_sch").named("sheet"):
        raise ValueError("Incomplete check for a hierarchical schematic")
    drc, erc = folder / "drc.json", folder / "erc.json"
    flags = ("--format", "json", "--severity-all", "--output")
    _command("pcb", "drc", "--refill-zones", "--save-board", "--all-track-errors",
             "--schematic-parity", *flags, drc, board)
    _command("sch", "erc", *flags, erc, schematic)
    reports = [json.loads(path.read_text("utf-8")) for path in (drc, erc)]
    for report in reports:
        if not isinstance(report, dict) or report.get("kicad_version") != "10.0.9":
            raise ValueError("Missing or wrong KiCad report version")
        if report.get("truncated") or report.get("incomplete"):
            raise ValueError("Incomplete KiCad report")
    pcb, sch = reports
    sheets = sch["sheets"]
    if not isinstance(sheets, list) or len(sheets) != 1:
        raise ValueError("Incomplete ERC report")
    checks = {"drc": _findings(pcb["violations"]), "parity": _findings(pcb["schematic_parity"]),
              "connectivity": _findings(pcb["unconnected_items"]),
              "erc": _findings(sheets[0]["violations"])}
    return checks, (folder / primary.name).read_bytes()


def _live(primary, right, data, candidate):
    if _command("version") != "10.0.9":
        raise ValueError("Use KiCad 10.0.9")
    if primary.name != right.name:
        raise ValueError("Use matching project names")
    companion = SCH if primary.suffix == PCB else PCB
    shared = {}
    for ext in (companion, ".kicad_pro", ".kicad_dru"):
        one, two = primary.with_suffix(ext), right.with_suffix(ext)
        if ext == ".kicad_dru" and not one.exists() and not two.exists():
            continue
        shared[one.name] = one.read_bytes()
        if shared[one.name] != two.read_bytes():
            raise ValueError(f"Different project inputs: {one.name}")

    results = []
    for revision in (*data[1:], candidate):
        with tempfile.TemporaryDirectory() as tmp:
            checks, checked = _check_project(Path(tmp), {**shared, primary.name: revision}, primary)
            results.append(checks)
    return results, checked


def _compare(report, rows):
    for side, baseline in zip(("left", "right"), rows[:2]):
        for check, findings in rows[2].items():
            for fault, count in sorted((findings - baseline[check]).items()):
                report["new_faults"].append(dict(against=side, check=check, fault=fault, count=count))


def _validate(report, paths, data, candidate, check):
    try:
        if paths[0].suffix == PCB:
            _compare(report, [{"pads": _shorts(d.decode("utf-8-sig"))} for d in (*data[1:], candidate)])
        if check:
            rows, candidate = _live(paths[1], paths[2], data, candidate)
            _parse(candidate.decode("utf-8-sig"), paths[0].suffix[1:])
            _compare(report, rows)
            report["checks"] = dict(zip(("left", "right", "candidate"), rows))
            report["refilled"] = True
            report["accepted"] = not report["new_faults"]
        else:
            report["incomplete"] = "Run --check for refill, connectivity, parity, ERC and DRC"
    except (OSError, KeyError, IndexError, TypeError, ValueError, AttributeError) as exc:
        report["incomplete"] = str(exc)
    return candidate


def merge(base, left, right, output=None, *, decisions=None, check=False):
    """Return a JSON-ready report. Never write an unresolved or known faulty design."""
    paths = [Path(p) for p in (base, left, right)]
    ext = paths[0].suffix
    if ext not in (PCB, SCH) or any(p.suffix != ext for p in paths):
        raise ValueError("Expected three boards or three schematics")
    if output is not None:
        output = Path(output)
        if output.suffix != ext or output.is_symlink() or output.exists() or ":" in output.name:
            raise ValueError("Choose a new candidate file with the same extension")
    if decisions is None:
        decisions = {}
    if not isinstance(decisions, dict):
        raise ValueError("Expected a decision object")
    data = [path.read_bytes() for path in paths]
    sources = dict(zip(("base", "left", "right"), map(_digest, data)))

    def verify_sources():
        if [_digest(p.read_bytes()) for p in paths] != list(sources.values()):
            raise ValueError("Source changed during merge")

    merger = Merge(sources, decisions)
    report = dict(sources=sources, conflicts=merger.conflicts, new_faults=[],
                  refilled=False, accepted=False, written=False)
    try:
        design = merger.design([_parse(d.decode("utf-8-sig"), ext[1:]) for d in data])
        if design is None:
            return report
        candidate = _validate(report, paths, data, (design.text() + "\n").encode(), check)
        report["sha256"] = _digest(candidate)
        if output is not None and not report["new_faults"] and (not check or report["accepted"]):
            verify_sources()
            with output.open("xb") as stream:
                stream.write(candidate)
            report["written"] = True
        return report
    finally:
        verify_sources()


def _unique(pairs):
    obj = dict(pairs)
    if len(obj) != len(pairs):
        raise ValueError("Duplicate decision key")
    return obj


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("base", "left", "right"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--decisions", type=Path)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    try:
        choices = json.loads(args.decisions.read_text("utf-8"), object_pairs_hook=_unique) if args.decisions else {}
        report = merge(args.base, args.left, args.right, args.output, decisions=choices, check=args.check)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0 if report["accepted"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
