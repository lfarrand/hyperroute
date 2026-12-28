#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""A corpus is a folder of KiCad boards to benchmark; its manifest says what is in it.

Usage:
  python3 tools/corpus.py manifest DIR [--synthetic] [--source TEXT] [--keep-pours BOARD ...]
  python3 tools/corpus.py show DIR
  python3 tools/corpus.py check-large-classes
  python3 tools/corpus.py check-large-rules
  python3 tools/corpus.py cut-region BOARD --box X0 Y0 X1 Y1 --out DIR --id NAME
  python3 tools/corpus.py check-hard-regions [DIR]
  python3 tools/corpus.py report-hard-regions [DIR] [--results RESULTS.json]

`manifest` finds every .kicad_pcb under DIR (KiCad's backup folders and autosave files aside),
reads each board and the project next to it, and writes DIR/corpus.json: per board its copper
layers, its net classes, the floors its custom rules (.kicad_dru) give the router and the rules
the router can't take, its largest clearance and widest track, and its copper pours. It needs
no KiCad: the files are read as text.

`tools/bench.py --boards DIR` routes the boards the manifest lists, each with its own rules, and
keeps the pours of the boards named by --keep-pours. Without a manifest it reads the folder the
same way and keeps no pours. Either way the board facts are read afresh for each run; only the
settings come from the manifest. Running `manifest` again keeps what was set before (synthetic,
source, kept pours, notes) unless the option is given again.

--synthetic marks a corpus of generated boards (tools/rule_corpus.py --stand-in): every table
and record made from it then says so. Leave it out for real boards.

For bench/corpus/large, both commands also check large-sources.json, the licences and
the SHA-256 of each input. The same checks apply to a copy that has large-sources.json.

For bench/corpus/power, keep the full record of each public board in corpus.json.
Both commands check the approved records and the SHA-256 of each input.

`show` prints the manifest as a table.
`check-large-classes` uses KiCad 10.0.9 to check the six large boards on temporary copies.
`check-large-rules` also checks the rule scope, through drills, pads and rings.
"""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from kicad_roundtrip import custom_rule_floors, sexpr_parse  # noqa: E402

MANIFEST = "corpus.json"
SCHEMA = 1
SYNTHETIC_NOTE = ("SYNTHETIC boards, generated from KiCad's demos: they are not evidence about any real "
                  "board.")


def find_boards(root):
    """Paths of the boards under root, relative to it, sorted. KiCad's own copies are skipped:
    `*-backups` folders, `_autosave-` and `*-bak` files, and hidden folders."""
    out = []
    for folder, dirs, files in os.walk(root):
        dirs[:] = sorted(d for d in dirs if not d.startswith(".") and not d.endswith("-backups"))
        for name in sorted(files):
            if name.endswith(".kicad_pcb") and not name.startswith("_autosave-"):
                out.append(os.path.relpath(os.path.join(folder, name), root).replace(os.sep, "/"))
    return sorted(out)


def _children(node, key):
    return [c for c in node if isinstance(c, list) and c and c[0] == key]


def board_facts(text):
    """(copper layer count, zone count, [pour nets]) from a .kicad_pcb file's text. A pour is a
    zone with a net that is not a rule area."""
    tree = sexpr_parse(text)
    root = tree[0] if tree and isinstance(tree[0], list) else []
    if not root or root[0] != "kicad_pcb":
        raise ValueError("not a KiCad board file")
    layers = 0
    for group in _children(root, "layers"):
        layers += sum(1 for l in group[1:] if isinstance(l, list) and len(l) > 1 and str(l[1]).endswith(".Cu"))
    zones, nets = 0, []
    for zone in _children(root, "zone"):
        if _children(zone, "keepout"):
            continue
        legacy = _children(zone, "net_name")
        if legacy:  # KiCad 9 and before: (net 3) (net_name "GND"); "" is no net
            name = next((str(c[1]) for c in legacy if len(c) > 1), "")
        else:  # KiCad 10: (net "NAME"), which may be all digits ("123"): the parser drops quotes
            name = next((str(c[1]) for c in _children(zone, "net") if len(c) > 1), "")
        if name:
            zones += 1
            if name not in nets:
                nets.append(name)
    return layers, zones, sorted(nets)


def project_facts(pro_path):
    """([{name, track_width_mm, clearance_mm, patterns}], board minimum clearance in mm or None)
    from a .kicad_pro; ([], None) when there is none or it can't be read."""
    try:
        with open(pro_path, encoding="utf-8") as f:
            pro = json.load(f)
    except (OSError, ValueError):
        return [], None
    if not isinstance(pro, dict):
        return [], None
    ns = pro.get("net_settings") or {}
    patterns = {}
    for p in ns.get("netclass_patterns") or []:
        patterns[p.get("netclass")] = patterns.get(p.get("netclass"), 0) + 1
    classes = []
    for c in ns.get("classes") or []:
        classes.append({"name": c.get("name", "?"), "track_width_mm": c.get("track_width"),
                        "clearance_mm": c.get("clearance"), "patterns": patterns.get(c.get("name"), 0)})
    rules = ((pro.get("board") or {}).get("design_settings") or {}).get("rules") or {}
    return classes, rules.get("min_clearance")


def floor_values(args):
    """(largest clearance floor, largest width floor), in mm, among the router options the
    custom rules became (see kicad_roundtrip.custom_rule_floors); None where there is none."""
    clearance = width = None
    for opt, value in zip(args[::2], args[1::2]):
        mm = float(value.rsplit("=", 1)[-1]) / 1000.0
        if opt in ("--min-clearance-um", "--class-clearance-um", "--net-clearance-um"):
            clearance = mm if clearance is None else max(clearance, mm)
        elif opt in ("--class-width-um", "--net-width-um"):
            width = mm if width is None else max(width, mm)
    return clearance, width


def scan_board(root, rel):
    """One board's manifest entry."""
    path = os.path.join(root, rel)
    with open(path, encoding="utf-8") as f:
        layers, zones, nets = board_facts(f.read())
    stem = os.path.splitext(path)[0]
    classes, min_clearance = project_facts(stem + ".kicad_pro")
    floors, notes = custom_rule_floors(stem + ".kicad_dru")
    floor_clearance, floor_width = floor_values(floors)
    clearances = [c["clearance_mm"] for c in classes if c["clearance_mm"] is not None] + \
        [v for v in (min_clearance, floor_clearance) if v is not None]
    widths = [c["track_width_mm"] for c in classes if c["track_width_mm"] is not None] + \
        [v for v in (floor_width,) if v is not None]
    return {"board": os.path.splitext(os.path.basename(rel))[0], "file": rel, "layers": layers,
            "classes": classes, "rule_floors": floors, "rule_notes": notes,
            "largest_clearance_mm": max(clearances) if clearances else None,
            "widest_track_mm": max(widths) if widths else None,
            "pours": {"zones": zones, "nets": nets}, "keep_pours": False}


# Item 132. Admit only the licence texts checked at the pinned source revisions.
# A new text, including another permitted licence, needs a separate review.
_LARGE_LICENCES = {
    "Apache-2.0": {
        "c95bae1d1ce0235ecccd3560b772ec1efb97f348a79f0fbe0a634f0c2ccefe2c",
        "cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30",
    },
}


def _sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def check_large_sources(root, files):
    """Check the public large boards before scanning them. Other suites keep their own policies."""
    folder = Path(root).resolve()
    path = folder / "large-sources.json"
    if folder != Path(HERE).resolve().parent / "bench/corpus/large" and not path.exists():
        return
    with path.open(encoding="utf-8") as stream:
        sources = json.load(stream)
    if not isinstance(sources, dict) or sorted(sources) != files or not files:
        raise ValueError("large-sources.json must list each large board exactly once")
    for rel in files:
        # Derive all paths from files on disk. Never open a path supplied by the source record.
        board = folder / rel
        project = board.parent
        record = sources[rel]
        if project.parent != folder or project.is_symlink() or not isinstance(record, dict):
            raise ValueError(f"{rel}: expected one project folder and one source record")
        commit = record.get("commit")
        if (record.get("source") != f"https://github.com/antmicro/{project.name}"
                or not isinstance(commit, str) or not re.fullmatch("[0-9a-f]{40}", commit)):
            raise ValueError(f"{rel}: invalid source or commit")
        allowed = _LARGE_LICENCES.get(str(record.get("licence")), set())
        licence = project / "LICENSE"
        if not allowed or licence.is_symlink() or not licence.is_file() or _sha256(licence) not in allowed:
            raise ValueError(f"{rel}: missing or unapproved licence")
        expected = record.get("sha256")
        names = {board.name, board.with_suffix(".kicad_pro").name, licence.name}
        rules = board.with_suffix(".kicad_dru")
        if rules.exists():
            names.add(rules.name)
        if not isinstance(expected, dict) or set(expected) != names:
            raise ValueError(f"{rel}: expected checksums for the board, project, rules and licence")
        for name in sorted(names):
            item = project / name
            if item.is_symlink() or not item.is_file() or _sha256(item) != expected[name]:
                raise ValueError(f"{item}: missing file or incorrect SHA-256")


# Item 255. Each digest covers one complete board entry in corpus.json.
# Check the public revision, license, ratings and original DRC before you add a digest.
_POWER_SOURCE = "https://github.com/mjbots/moteus/tree/5d9c6693123a68a71894b2b1acdaa12868313307"
_POWER_RECORDS = {
    "hw/c1/moteus_c1.kicad_pcb": "8a7c3ba19995f7ce51c09a2254380121051f5bb4d4dd84ee991af2145116f3df",
    "hw/r5/moteus_r5.kicad_pcb": "28b92f313a1483595044de188d224e43e72f9ad3c41f2fabfe3bb1745035c521",
    "hw/x1/moteus_x1.kicad_pcb": "b6bbde72eeb9e0c5b009e7faea60e8bc56878221359abe97d9bc6318b7794ffd",
}


def _check_power_records(manifest):
    boards = manifest["boards"]
    if (manifest.get("source") != _POWER_SOURCE or manifest["synthetic"]
            or sorted(b["file"] for b in boards) != sorted(_POWER_RECORDS)):
        raise ValueError("The power corpus must list the approved source and all three public boards")
    for board in boards:
        data = json.dumps(board, sort_keys=True).encode("utf-8")
        if hashlib.sha256(data).hexdigest() != _POWER_RECORDS[board["file"]]:
            raise ValueError(f"{board['file']}: incomplete or changed power record")


def _power_inputs(root, files, old):
    folder = Path(root).resolve()
    if (folder != Path(HERE).resolve().parent / "bench/corpus/power"
            and not set(files).intersection(_POWER_RECORDS) and old.get("source") != _POWER_SOURCE):
        return old
    manifest = old or load(folder)
    if not manifest or files != sorted(_POWER_RECORDS):
        raise ValueError("The power corpus needs its manifest and all approved boards")
    _check_power_records(manifest)
    for board in manifest["boards"]:
        # The approved entry fixes the paths and hashes. No project has a custom rule file.
        rules = (folder / board["file"]).with_suffix(".kicad_dru")
        if rules.exists() or rules.is_symlink():
            raise ValueError(f"{rules}: unexpected power board rules")
        for rel, digest in board["power"]["sha256"].items():
            path = folder / rel
            if path.resolve() != path or not path.is_file() or _sha256(path) != digest:
                raise ValueError(f"{rel}: missing file or incorrect SHA-256")
    return manifest


def _dsn_board(text):
    import session_copper

    [pcb] = session_copper.tree(text)
    if _children(pcb, "unit") != [["unit", "um"]]:
        raise ValueError("expected a KiCad DSN in micrometres")
    return pcb


def dsn_classes(text):
    """Read each KiCad DSN net's effective class name and clearance in nm."""
    return _dsn_classes(_dsn_board(text))


def _dsn_classes(pcb):
    [network] = _children(pcb, "network")
    names = [net[1] for net in _children(network, "net")]
    classes = {}
    for group in _children(network, "class"):
        name = "Default" if group[1] == "kicad_default" else group[1]
        [rule] = _children(group, "rule")
        [clearance] = _children(rule, "clearance")
        for net in group[2:]:
            if isinstance(net, str):
                if net in classes:
                    raise ValueError(f"{net}: duplicate DSN class assignment")
                classes[net] = (name, float(clearance[1]) * 1000)
    if not names or sorted(names) != sorted(classes):
        raise ValueError("expected one DSN class assignment for each net")
    return classes


def check_classes(board, expected, actual, stage):
    for net in sorted(expected.keys() | actual.keys()):
        if expected.get(net) != actual.get(net):
            raise ValueError(f"{board}: {stage} changed {net!r} from {expected.get(net)} to {actual.get(net)}")


def large_rule_summary(path, assignments):
    """Count the pinned opt-only constraints. A class match does not prove a spatial match."""
    from collections import Counter
    from fnmatch import fnmatchcase

    kinds = Counter()
    scopes = Counter()
    if not path.exists():
        return kinds, scopes
    for rule in _children(sexpr_parse(path.read_text(encoding="utf-8")), "rule"):
        [condition] = _children(rule, "condition")
        # These files select one class or an OR of classes, sometimes with a courtyard test.
        patterns = re.findall(r"A\.NetClass == '([^']+)'", condition[1])
        if not patterns:
            raise ValueError(f"{path.name}: review the condition for {rule[1]}")
        if not any(fnmatchcase(part.casefold(), pattern.casefold())
                   for name, _ in assignments.values() for part in name.split(",") for pattern in patterns):
            scope = "no class match"
        elif "!A.insideCourtyard" in condition[1]:
            scope = "outside"
        elif "A.insideCourtyard" in condition[1]:
            scope = "inside"
        else:
            scope = "layer only"
        for constraint in _children(rule, "constraint"):
            if _children(constraint, "min"):
                continue  # The class floor check covers the five minima separately.
            if (constraint[1] not in ("track_width", "clearance", "diff_pair_gap")
                    or len(constraint) != 3 or not _children(constraint, "opt")):
                raise ValueError(f"{path.name}: review the constraint for {rule[1]}")
            kinds[constraint[1]] += 1
            scopes[scope] += 1
    return kinds, scopes


def large_drill_check(pcb, layers, project):
    """These exports use one through via for the board and for every class."""
    [structure] = _children(pcb, "structure")
    [via] = _children(structure, "via")
    [network] = _children(pcb, "network")
    if len(via) != 2 or not _children(network, "class"):
        raise ValueError("expected one through via and at least one DSN class")
    for group in _children(network, "class"):
        [circuit] = _children(group, "circuit")
        if _children(circuit, "use_via") != [["use_via", via[1]]]:
            raise ValueError(f"check the via for DSN class {group[1]}")
    match = re.fullmatch(rf"Via\[0-{layers - 1}\]_(\d+):(\d+)_um", via[1])
    if not match:
        raise ValueError(f"check the DSN via {via[1]}")
    rules = project["board"]["design_settings"]["rules"]
    diameter, drill = int(match[1]), int(match[2])
    names = [layer[1] for layer in _children(structure, "layer")]
    [library] = _children(pcb, "library")
    [stack] = [s for s in _children(library, "padstack") if s[1] == via[1]]
    # These exports have one centred circle per layer. Check the actual pads.
    expected = [["shape", ["circle", name, str(diameter)]] for name in names]
    if len(names) != layers or len(set(names)) != layers or _children(stack, "shape") != expected:
        raise ValueError(f"{via[1]}: check the via pads on all {layers} copper layers")
    minimum = round(rules["min_through_hole_diameter"] * 1_000_000)
    if drill * 1000 < minimum:
        raise ValueError(f"{via[1]}: drill {drill} um is below the project minimum {minimum / 1000:g} um")
    if diameter * 1000 < round(rules["min_via_diameter"] * 1_000_000):
        raise ValueError(f"{via[1]}: via pad diameter is below the project minimum")
    ring = (diameter - drill) * 500  # nm
    if ring < round(rules["min_via_annular_width"] * 1_000_000):
        raise ValueError(f"{via[1]}: annular ring is below the project minimum")
    return (f"{via[1]}: drill {drill} um, project minimum {minimum / 1000:g} um, "
            f"pad {diameter} um, ring {ring / 1000:g} um")


def jetson_scope(assignments):
    """Split the pinned Jetson rule's candidates by net name, including compound classes."""
    candidates = {net for net, (name, _) in assignments.items() if "diff" in name.casefold()}
    excluded = {net for net in candidates if "usb" in net.casefold()}
    return candidates - excluded, excluded


_KICAD_10_0_9 = re.compile(r"^10\.0\.9(?:\D|$)")


def _is_kicad_10_0_9(version):
    return bool(_KICAD_10_0_9.match(str(version)))


def _copy_large_input(source, folder, *, normalize=True):
    """Use the project drill minimum for the PolarFire export. Keep the original rules."""
    from kicad_roundtrip import copy_project_rules

    copy = folder / source.name
    shutil.copyfile(source, copy)
    copy_project_rules(str(source), str(copy))
    if normalize and source.parent.name == "polarfire-som":
        path = copy.with_suffix(".kicad_pro")
        project = json.loads(path.read_text(encoding="utf-8"))
        classes = project["net_settings"]["classes"]
        minimum = project["board"]["design_settings"]["rules"]["min_through_hole_diameter"]
        if (minimum != 0.15 or len(classes) != 9
                or any((c["via_diameter"], c["via_drill"]) != (0.45, 0.1) for c in classes)):
            raise ValueError("Review the PolarFire via dimensions before export")
        for c in classes:
            c["via_drill"] = minimum
        path.write_bytes((json.dumps(project, indent=2) + "\n").encode())
    return copy


@contextmanager
def bench_input(board, entry):
    """Keep the temporary project until the round trip finishes. Record the actual inputs."""
    if not entry or "benchmark_rules" not in entry:
        yield board
        return
    source = Path(board)
    with tempfile.TemporaryDirectory() as work:
        copy = _copy_large_input(source, Path(work))
        entry["benchmark_rules"].update(
            source_project_sha256=_sha256(source.with_suffix(".kicad_pro")),
            export_project_sha256=_sha256(copy.with_suffix(".kicad_pro")))
        yield str(copy)


def check_large_classes(check_rules=False, root=None):
    """Compare the pinned projects with the inputs that prepare() makes. Do not route."""
    import kicad_roundtrip as rt
    if rt.use_no_swig():
        raise ValueError("use KiCad 10.0.9 with pcbnew")
    try:
        pcbnew = rt._pcbnew()
    except ImportError as exc:
        raise ValueError(f"cannot load pcbnew: {exc}") from exc

    if not _is_kicad_10_0_9(pcbnew.GetBuildVersion()):
        raise ValueError("use KiCad 10.0.9 with pcbnew")

    def assignments(path):
        board = pcbnew.LoadBoard(str(path))
        return {net.GetNetname(): (net.GetNetClassName(), net.GetNetClassSlow().GetClearance())
                for net in board.GetNetsByNetcode().values() if net.GetNetname()}

    root = Path(root) if root is not None else Path(HERE).resolve().parent / "bench/corpus/large"
    files = find_boards(root)
    check_large_sources(root, files)
    sources = json.loads((root / "large-sources.json").read_text(encoding="utf-8"))
    manifest = load(root)
    if not manifest or sorted(b["file"] for b in manifest["boards"]) != files:
        raise ValueError("the large-board manifest must list all projects")
    failures = []
    stored = {b["file"]: b for b in manifest["boards"]}
    for rel in files:
        with tempfile.TemporaryDirectory() as work:
            source = root / rel
            copy = _copy_large_input(source, Path(work), normalize=check_rules)
            original = assignments(copy)
            data = json.dumps(sorted(original.items()), separators=(",", ":")).encode()
            if hashlib.sha256(data).hexdigest() != sources[rel].get("net_classes_sha256"):
                raise ValueError(f"{rel}: KiCad class assignments or clearances changed")
            stripped, dsn = rt.prepare(str(copy), str(Path(work) / "prepared"))
            if not rt.same_project_rules(copy, stripped):
                raise ValueError(f"{rel}: project or custom rules changed")
            check_classes(rel, original, assignments(stripped), "stripped board")
            pcb = _dsn_board(Path(dsn).read_text(encoding="utf-8"))
            check_classes(rel, original, _dsn_classes(pcb), "DSN")
            notes = []
            args = rt.project_rules(str(copy), notes)
            floors = [arg for pair in zip(args[::2], args[1::2]) if pair[0].startswith("--class-")
                      for arg in pair]
            if floors != stored[rel]["rule_floors"]:
                raise ValueError(f"{rel}: class floors changed")
            print(f"{rel}: {len(original)} nets, {len(set(original.values()))} classes, "
                  f"class floors {floors[1::2]}", flush=True)
            if check_rules:
                kinds, scopes = large_rule_summary(copy.with_suffix(".kicad_dru"), original)
                if notes != stored[rel]["rule_notes"] or sum(kinds.values()) != len(notes):
                    raise ValueError(f"{rel}: custom rule notes changed")
                print(f"  {len(notes)} preferences: {dict(kinds)}, {dict(scopes)}")
                project = json.loads(copy.with_suffix(".kicad_pro").read_text(encoding="utf-8"))
                if source.parent.name == "jetson-agx-thor-baseboard":
                    included, excluded = jetson_scope(original)
                    scope = (f"{rel}: the 1 mm class floor covers {len(included)} non-USB nets "
                             f"and {len(excluded)} excluded USB nets without the same-layer zone test")
                    print(scope)
                    if (len(included), len(excluded)) != (200, 93):
                        failures.append(scope)
                try:
                    print(" ", large_drill_check(pcb, stored[rel]["layers"], project))
                except ValueError as exc:
                    failures.append(f"{rel}: {exc}")
    if failures:
        raise ValueError("\n".join(failures))


def build(root, synthetic=None, source=None, keep_pours=None, notes=None, old=None):
    """The manifest of the folder root. synthetic, source and keep_pours (board names) default
    to what `old` (an earlier manifest) had; notes is {board: text}."""
    files = find_boards(root)
    old = _power_inputs(root, files, old or {})
    old_boards = {b.get("board"): b for b in old.get("boards", [])}
    check_large_sources(root, files)
    boards = [scan_board(root, rel) for rel in files]
    names = [b["board"] for b in boards]
    twice = sorted({n for n in names if names.count(n) > 1})
    if twice:
        raise ValueError("two boards share a name (results are filed by board name): " + ", ".join(twice))
    unknown = sorted(set(keep_pours or []) - set(names))
    if unknown:
        raise ValueError("--keep-pours names no board of the corpus: " + ", ".join(unknown))
    for b in boards:
        before = old_boards.get(b["board"], {})
        b["keep_pours"] = b["board"] in keep_pours if keep_pours is not None else bool(before.get("keep_pours"))
        if "power" in before:
            b["power"] = before["power"]
        note = (notes or {}).get(b["board"], before.get("note"))
        if note:
            b["note"] = note
    return check({"schema": SCHEMA, "synthetic": bool(old.get("synthetic")) if synthetic is None else bool(synthetic),
                  "source": old.get("source", "") if source is None else source, "boards": boards})


def inside_folder(rel):
    """True if rel is a relative path that stays inside the folder it is joined to. The rule is
    the same on every platform, whichever the manifest was written on: no leading slash or
    backslash, no drive (C:), no `..` part, and not empty."""
    parts = rel.replace("\\", "/").split("/")
    return bool(rel) and parts[0] != "" and ":" not in parts[0] and ".." not in parts


def check(manifest):
    """Raise ValueError unless manifest has the shape `build` writes. Returns it."""
    if not isinstance(manifest, dict) or not isinstance(manifest.get("boards"), list):
        raise ValueError("a corpus manifest is an object with a list of boards")
    if manifest.get("schema") != SCHEMA:
        raise ValueError("corpus manifest schema %r is not %d" % (manifest.get("schema"), SCHEMA))
    if not isinstance(manifest.get("synthetic"), bool):
        raise ValueError("a corpus manifest says whether it is synthetic (true or false)")
    seen = set()
    for b in manifest["boards"]:
        if not isinstance(b, dict) or not isinstance(b.get("board"), str) or not isinstance(b.get("file"), str):
            raise ValueError("every board of a corpus manifest has a name (board) and a file")
        if not inside_folder(b["file"]):
            raise ValueError("%s: a board's file is a path inside the corpus folder" % b["board"])
        if b["board"] in seen:
            raise ValueError("the board %s is listed twice" % b["board"])
        seen.add(b["board"])
    if manifest.get("source") == _POWER_SOURCE or any(
            "power" in b or b["file"] in _POWER_RECORDS for b in manifest["boards"]):
        _check_power_records(manifest)
    return manifest


def load(root):
    """The manifest stored in the folder root, checked; None when it has none."""
    path = os.path.join(root, MANIFEST)
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8") as f:
        try:
            manifest = json.load(f)
        except ValueError as e:
            raise ValueError("%s is not JSON: %s" % (path, e))
    return check(manifest)


def write(root, manifest):
    path = os.path.join(root, MANIFEST)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(manifest, f, indent=1)
        f.write("\n")
    return path


def for_bench(root):
    """Attach the two reviewed export policies only to a verified large corpus."""
    manifest = _current_manifest(root)
    if (Path(root) / "large-sources.json").is_file():
        for entry in manifest["boards"]:
            folder = Path(entry["file"]).parent.name
            if folder == "polarfire-som":
                entry["benchmark_rules"] = {
                    "scope": "temporary project, all nine through via classes",
                    "source_drill_um": 100, "export_drill_um": 150, "pad_um": 450}
            elif folder == "jetson-agx-thor-baseboard":
                if entry["rule_floors"] != ["--class-clearance-um", "*diff*=1000.0"]:
                    raise ValueError("Review the Jetson clearance floor before export")
                entry["benchmark_rules"] = {
                    "source_scope": "same-layer zones only, except USB (200 nets)",
                    "router_scope": "all copper for *diff*, including 93 USB nets (293 nets)",
                    "clearance_um": 1000}
    return manifest


def _current_manifest(root):
    """The manifest `bench.py --boards` works from: the boards the folder holds, read now, with
    the stored manifest's settings (synthetic, source, kept pours, notes). A stored manifest must
    list exactly those boards. Its board facts (layers, classes, rule floors, pours) are not
    trusted: a project or rule file edited since it was written would otherwise put the old
    widths and clearances into the record of a run routed with the new ones. Nothing is
    written."""
    stored = load(root)
    if stored is not None:
        listed, there = sorted(b["file"] for b in stored["boards"]), find_boards(root)
        if listed != there:
            raise ValueError("%s does not list the boards in the folder (%s): run tools/corpus.py manifest %s"
                             % (os.path.join(root, MANIFEST),
                                ", ".join(sorted(set(listed) ^ set(there))), root))
    manifest = build(root, old=stored)
    if not manifest["boards"]:
        raise ValueError("no .kicad_pcb under %s" % root)
    return manifest


def _mm(value):
    return "" if value is None else "%g" % value


def classes_text(board):
    """'Default 0.25/0.2, POWER 0.8/0.2': each class's track width / clearance in mm."""
    return ", ".join("%s %s/%s" % (c.get("name", "?"), _mm(c.get("track_width_mm")), _mm(c.get("clearance_mm")))
                     for c in board.get("classes") or [])


def floors_text(board):
    """'--class-clearance-um HV=1500.0, ...' as 'HV clearance 1.5, POWER width 0.8' (mm)."""
    out = []
    args = board.get("rule_floors") or []
    for opt, value in zip(args[::2], args[1::2]):
        name, _, um = value.rpartition("=")
        kind = opt.strip("-")[:-len("-um")].replace("-", " ")
        for prefix in ("class ", "net "):
            if kind.startswith(prefix):
                kind = kind[len(prefix):]
        out.append("%s %g" % ((name + " " if name else "") + kind, float(um) / 1000.0))
    return ", ".join(out)


POUR_NETS_SHOWN = 4  # a table names this many pour nets; the manifest holds them all


def pours_text(board):
    pours = board.get("pours") or {}
    if not pours.get("zones"):
        return "none"
    nets = pours.get("nets") or []
    shown = ", ".join(nets[:POUR_NETS_SHOWN]) + (", and %d more" % (len(nets) - POUR_NETS_SHOWN)
                                                 if len(nets) > POUR_NETS_SHOWN else "")
    text = "%d (%s)" % (pours["zones"], shown)
    return text + (", kept" if board.get("keep_pours") else ", stripped")


def table(manifest):
    """Markdown lines describing a manifest: a synthetic corpus says so first and on every row."""
    lines = []
    if manifest.get("synthetic"):
        lines += ["**%s**" % SYNTHETIC_NOTE, ""]
    if manifest.get("source"):
        lines += ["Source: %s." % manifest["source"].rstrip("."), ""]
    lines += ["| board | layers | classes: track / clearance (mm) | custom-rule floors (mm) | "
              "largest clearance (mm) | widest track (mm) | pours | rules not passed to the router |",
              "|---|---|---|---|---|---|---|---|"]
    for b in manifest.get("boards", []):
        name = board_label(b.get("board", "?"), manifest.get("synthetic"))
        notes = len(b.get("rule_notes") or [])
        lines.append("| %s | %s | %s | %s | %s | %s | %s | %s |" % (
            name, b.get("layers", ""), classes_text(b), floors_text(b), _mm(b.get("largest_clearance_mm")),
            _mm(b.get("widest_track_mm")), pours_text(b), notes or "none"))
    with_notes = [b for b in manifest.get("boards", []) if b.get("note")]
    if with_notes:
        lines.append("")
        lines += ["- %s: %s" % (board_label(b["board"], manifest.get("synthetic")), b["note"]) for b in with_notes]
    return lines


def board_label(name, synthetic):
    """The name a table shows: a synthetic board says so, unless its name already does."""
    if synthetic and "synthetic" not in name.lower():
        return name + " (synthetic)"
    return name


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    man = sub.add_parser("manifest")
    man.add_argument("dir")
    man.add_argument("--synthetic", action="store_true", default=None)
    man.add_argument("--source")
    man.add_argument("--keep-pours", nargs="*", metavar="BOARD")
    show = sub.add_parser("show")
    show.add_argument("dir")
    sub.add_parser("check-large-classes")
    sub.add_parser("check-large-rules")
    cut = sub.add_parser("cut-region")
    cut.add_argument("board")
    cut.add_argument("--box", nargs=4, type=float, required=True, metavar=("X0", "Y0", "X1", "Y1"))
    cut.add_argument("--out", required=True)
    cut.add_argument("--id", required=True, dest="region_id")
    cut.add_argument("--anchor-offset-mm", type=float, default=None)
    cut.add_argument("--border-margin-mm", type=float, default=None)
    chk_hr = sub.add_parser("check-hard-regions")
    chk_hr.add_argument("dir", nargs="?", default=str(Path(HERE).resolve().parent / "bench/corpus/hard_regions"))
    chk_hr.add_argument("--min-regions", type=int, default=30)
    chk_hr.add_argument("--max-seconds", type=float, default=60.0)
    rep_hr = sub.add_parser("report-hard-regions")
    rep_hr.add_argument("dir", nargs="?", default=str(Path(HERE).resolve().parent / "bench/corpus/hard_regions"))
    rep_hr.add_argument("--results")
    args = ap.parse_args(argv)
    try:
        if args.cmd in ("check-large-classes", "check-large-rules"):
            check_large_classes(check_rules=args.cmd == "check-large-rules")
            return 0
        if args.cmd == "cut-region":
            import hard_regions
            cli = ["cut", args.board, "--box", *(str(v) for v in args.box), "--out", args.out, "--id", args.region_id]
            if args.anchor_offset_mm is not None:
                cli += ["--anchor-offset-mm", str(args.anchor_offset_mm)]
            if args.border_margin_mm is not None:
                cli += ["--border-margin-mm", str(args.border_margin_mm)]
            return hard_regions.main(cli)
        if args.cmd == "check-hard-regions":
            import hard_regions
            return hard_regions.main(["check", args.dir, "--min-regions", str(args.min_regions),
                                      "--max-seconds", str(args.max_seconds)])
        if args.cmd == "report-hard-regions":
            import hard_regions
            cli = ["report", args.dir]
            if args.results:
                cli += ["--results", args.results]
            return hard_regions.main(cli)
        if args.cmd == "manifest":
            manifest = build(args.dir, synthetic=args.synthetic, source=args.source, keep_pours=args.keep_pours,
                             old=load(args.dir))
            print(write(args.dir, manifest))
        else:
            manifest = _current_manifest(args.dir)
        print("\n".join(table(manifest)))
    except (OSError, ValueError) as e:
        print("corpus: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
