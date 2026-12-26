# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare the pins of two saved KiCad projects or two variants of one project."""
import argparse
from collections import defaultdict
import csv
import hashlib
import html
import io
import json
import os
from pathlib import Path
import re
import shutil
import tempfile
import xml.etree.ElementTree as ET

import kicad_noswig as noswig
import kicad_roundtrip as kr


LIMIT = "A pin match does not prove firmware compatibility or electrical function."
STATES = ("changed", "unchanged", "not_checked")


def _copy_project(board, companion, folder):
    """Keep the original project name. KiCad uses it for the sheet instances."""
    if companion.suffix != ".kicad_pcb":
        raise ValueError("Give a .kicad_pcb file for each project.")
    target = folder / companion.name
    shutil.copyfile(board, target)
    for ext in (".kicad_pro", ".kicad_dru"):
        source = companion.with_suffix(ext)
        if source.is_file():
            shutil.copyfile(source, target.with_suffix(ext))
    noswig.copy_companion_schematics(str(companion), str(target))
    return target


def _unchecked(reason):
    return dict(checked=False, passed=False, status="not_checked", detail=reason,
                parity_violations=None, net_conflict_count=None, parity_types={})


def _parity(board):
    info = noswig.inspect_schematic_schema(str(board))
    if not info["present"]:
        return _unchecked("The schematic is missing.")
    if info["missing_sheets"] or info["outside_sheets"]:
        return _unchecked("A sheet is missing or outside the project.")
    try:
        # The caller supplies a private copy. A DRC report without this section proves no parity.
        path = board.parent / "parity.json"
        result = noswig.run_schematic_parity(str(board), str(path), run_hidden_fn=kr.run_hidden,
                                              require_schematic=True)
        if result["checked"] and not isinstance(json.loads(path.read_bytes()).get("schematic_parity"), list):
            return _unchecked("KiCad gave no parity results.")
    except (OSError, RuntimeError, ValueError) as exc:
        return _unchecked(str(exc).replace(str(board.parent), "."))
    if not result["checked"]:
        return _unchecked(result["detail"])
    return {key: result[key] for key in ("checked", "passed", "status", "detail", "parity_violations",
                                         "net_conflict_count", "parity_types")}


def review_parity(board, companion, erc, files):
    """Compare the routed board with the sheets that the run file identifies."""
    if erc["status"] != "complete":
        return _unchecked(erc["reason"])
    companion = Path(companion)
    for sheet in erc["sheets"]:
        if files.get(companion.parent.name + "/" + sheet["name"]) != sheet["sha256"]:
            return _unchecked("The run file does not identify all the sheets.")
    with tempfile.TemporaryDirectory() as tmp:
        return _parity(_copy_project(board, companion, Path(tmp)))


def _child(node, name):
    child = node.find(name) if node else None
    return child.atom(1) if child else ""


def _netlist(board, variant):
    path = board.parent / "pins.xml"
    cmd = ["kicad-cli", "sch", "export", "netlist", "--format", "kicadxml", "--output", str(path)]
    if variant:
        cmd.extend(["--variant", variant])
    proc = kr.run_hidden(cmd + [str(board.with_suffix(".kicad_sch"))], capture_output=True, text=True)
    if proc.returncode:
        raise ValueError(f"KiCad netlist export failed ({proc.returncode}). {proc.stderr.strip()}")
    root = ET.parse(path).getroot()
    libraries = {(part.get("lib"), part.get("part")): part for part in root.findall("libparts/libpart")}
    pins = {}
    for part in root.findall("components/comp"):
        ref = part.get("ref")
        source = part.find("libsource")
        if source is None:
            continue
        lib = libraries.get((source.get("lib"), source.get("part")))
        if lib is not None:
            for pin in lib.findall("pins/pin"):
                pins[ref, pin.get("num")] = dict(name=pin.get("name"), type=pin.get("type"), schematic_net=None)
    seen = set()
    for net in root.findall("nets/net"):
        for node in net.findall("node"):
            key = node.get("ref"), node.get("pin")
            if not all(key):
                raise ValueError("A netlist node has no reference or pin.")
            pin = pins.setdefault(key, dict(name=None, type=None))
            if key in seen and pin["schematic_net"] != net.get("name"):
                raise ValueError(f"More than one schematic net uses {key[0]} pin {key[1]}.")
            seen.add(key)
            # KiCad adds the pin number to the function in the XML netlist.
            function = node.get("pinfunction", "")
            if function and function != pin["name"]:
                pin["name"] = function.removesuffix("_" + key[1])
            pin["type"] = node.get("pintype", pin["type"])
            pin["schematic_net"] = net.get("name")
    if not seen:
        raise ValueError("The netlist has no pins.")
    return pins


def _assembly(board, variant, router):
    """Use the same DNP and field rules as the assembly list (item 199)."""
    path = board.parent / "parts.json"
    flags = ["--assembly-variant", variant] if variant else ["--assembly-list"]
    proc = kr.run_hidden([router, "--pcb-in", str(board), *flags, "--audit-json", str(path)],
                         capture_output=True, text=True)
    if proc.returncode not in (0, 2, 3) or not path.is_file():
        raise ValueError(f"Assembly check failed ({proc.returncode}). {proc.stderr.strip()}")
    report = json.loads(path.read_bytes()).get("assembly_variant")
    if not report or report.get("variant") != variant or report.get("board_sha256") != kr.file_sha256(str(board)):
        raise ValueError("The assembly report does not identify this board and variant.")
    if not isinstance(report.get("parts"), list):
        raise ValueError("The assembly report has no part list.")
    return report["parts"]


def _board_pins(root, assembly):
    by_id, by_ref = defaultdict(list), defaultdict(list)
    for part in assembly:
        by_id[part["uuid"], part["path"]].append(part)
        by_ref[part["reference"]].append(part)
    nets = {int(n.atom(1)): n.atom(2) for n in root.find_all("net") if n.atom(1).isdigit()}
    pads, parts = {}, {}
    for fp in root.find_all("footprint") + root.find_all("module"):
        ref = noswig._footprint_reference(fp)
        uid = _child(fp, "uuid") or _child(fp, "tstamp")
        path = _child(fp, "path")
        matches = by_id[uid, path] if uid or path else by_ref[ref]
        part = matches[0] if len(matches) == 1 and ref not in parts else None
        population = "unknown"
        if part and isinstance(part.get("dnp"), bool):
            population = "dnp" if part["dnp"] else "fitted"
        parts[ref] = dict(reference=part["reference"] if part else ref,
                          value=part["value"] if part else None, population=population)
        for pad in fp.find_all("pad"):
            if pad.atom(1):
                key = ref, pad.atom(1)
                net = noswig.read_net(pad.find("net"), nets)
                pads[key] = net if pads.get(key, net) == net else None
    return pads, parts


def _rows(root, schematic, assembly):
    pads, parts = _board_pins(root, assembly)
    support = defaultdict(set)
    terminals = defaultdict(set)
    pins = {}
    for key in sorted(pads.keys() | schematic.keys()):
        ref, number = key
        part = parts.setdefault(ref, dict(reference=ref, value=None, population="unknown"))
        signal = schematic.get(key, dict(name=None, type=None, schematic_net=None))
        net = pads.get(key)
        # Keep nonstandard connector and IC references. Only known passives are support parts.
        if re.fullmatch(r"(?:R|RN|C|L|FB|JP|SJ)\d+.*", ref, re.I):
            terminals[ref].add(net)
            if not signal["schematic_net"]:
                terminals[ref].add(None)
            for name in (net, signal["schematic_net"]):
                if name:
                    support[name].add(ref)
        else:
            pins[key] = dict(reference=part["reference"], pin=number, **signal, pcb_net=net,
                             population=part["population"])
    # A strap can change the rail at the other end without a change of value.
    passives = {ref: dict(parts[ref], nets=sorted(name or "" for name in nets)) for ref, nets in terminals.items()}
    for pin in pins.values():
        connected = support[pin["schematic_net"]] | support[pin["pcb_net"]]
        pin["passives"] = [passives[ref] for ref in sorted(connected)]
    return pins


def _snapshot(board, variant, router):
    root, = noswig.parse_sexpr(board.read_text(encoding="utf-8"))
    if root.head != "kicad_pcb":
        raise ValueError("The input is not a KiCad board.")
    hashes = {p.relative_to(board.parent).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
              for p in sorted(board.parent.rglob("*")) if p.is_file()}
    parity = _parity(board)
    issues = []
    data = dict(variant=variant, sha256=hashes, title_revision=_child(root.find("title_block"), "rev"),
                silkscreen=sorted(t.atom(1) for t in root.find_all("gr_text")
                                  if _child(t, "layer") in ("F.SilkS", "B.SilkS", "F.Silkscreen", "B.Silkscreen")),
                schematic_parity=parity, issues=issues)
    schematic, assembly = {}, []
    if not parity["passed"]:
        issues.append(parity["detail"] or "The board and schematic do not agree.")
    if parity["checked"]:
        try:
            schematic = _netlist(board, variant)
        except (OSError, ValueError, ET.ParseError) as exc:
            issues.append(str(exc).replace(str(board.parent), "."))
    try:
        assembly = _assembly(board, variant, router)
    except (OSError, ValueError) as exc:
        issues.append(str(exc).replace(str(board.parent), "."))
    return data, _rows(root, schematic, assembly)


def _complete(pin):
    return (all(pin[k] and pin[k].strip() for k in ("reference", "pin", "name", "type", "schematic_net", "pcb_net"))
            and pin["population"] != "unknown"
            and all(p["reference"].strip() and p["value"] and p["value"].strip() and all(p["nets"])
                    and p["population"] != "unknown" for p in pin["passives"]))


def compare(baseline, candidate=None, *, variants=None, router="hyperroute"):
    """Match the saved reference and pin number before application of variant fields."""
    if (candidate is None) == (variants is None):
        raise ValueError("Give a second board or two variant names.")
    if variants is not None and (len(variants) != 2 or not all(s.strip() for s in variants)):
        raise ValueError("Give two nonempty variant names.")
    with tempfile.TemporaryDirectory() as tmp:
        a, b = Path(tmp) / "baseline", Path(tmp) / "candidate"
        a.mkdir()
        b.mkdir()
        first = _copy_project(Path(baseline), Path(baseline), a)
        other = Path(candidate) if candidate is not None else first
        second = _copy_project(other, other, b)
        left, right = variants or ("", "")
        before, old = _snapshot(first, left, router)
        after, new = _snapshot(second, right, router)
    rows = []
    for ref, number in sorted(old.keys() | new.keys()):
        x, y = old.get((ref, number)), new.get((ref, number))
        if before["issues"] or after["issues"] or any(not _complete(p) for p in (x, y) if p is not None):
            status = "not_checked"
        else:
            status = "unchanged" if x == y else "changed"
        rows.append(dict(reference=ref, pin=number, baseline=x, candidate=y, status=status))
    return dict(baseline=before, candidate=after, rows=rows, limitation=LIMIT,
                counts={s: sum(r["status"] == s for r in rows) for s in STATES})


def _describe(pin):
    if pin is None:
        return "absent"
    text = " ".join(pin[k] or "?" for k in ("reference", "pin", "name", "type", "schematic_net", "pcb_net", "population"))
    return text + "".join(f", {p['reference']} {p['value'] or '?'} {p['population']} ({', '.join(p['nets'])})"
                          for p in pin["passives"])


def markdown(report):
    def code(text):
        return "<code>" + html.escape(text).replace("|", "&#124;").replace("\n", " ") + "</code>"

    lines = ["# Hardware interface", "", LIMIT, "",
             ", ".join(f"{s} {report['counts'][s]}" for s in STATES), ""]
    for side in ("baseline", "candidate"):
        data = report[side]
        lines += ["## " + side.capitalize(), "", "Variant " + code(data["variant"] or "base"),
                  "", "Board revision " + code(data["title_revision"] or "?"),
                  "", "Schematic parity " + code(data["schematic_parity"]["status"]), ""]
        lines.extend("- " + code(issue) for issue in data["issues"])
        lines.extend(f"- {code(name)} {digest}" for name, digest in data["sha256"].items())
        lines.append("")
    lines += ["## Pin comparison", "", "Each cell gives the part, pin, name, type, schematic net, PCB net, population and passives.",
              "", "| Status | Baseline | Candidate |", "|---|---|---|"]
    for row in report["rows"]:
        lines.append(f"| {row['status']} | {code(_describe(row['baseline']))} | {code(_describe(row['candidate']))} |")
    return "\n".join(lines) + "\n"


def findings(report):
    stream = io.StringIO()
    writer = csv.writer(stream, lineterminator="\n")
    writer.writerow(["reference", "pin", "status", "baseline", "candidate", "finding", "reviewer", "decision"])
    for row in report["rows"]:
        if row["status"] != "unchanged":
            values = [row["reference"], row["pin"], row["status"], _describe(row["baseline"]), _describe(row["candidate"])]
            writer.writerow([("'" if v.lstrip().startswith(("=", "+", "-", "@")) else "") + v for v in values]
                            + ["", "", ""])
    return stream.getvalue()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path, nargs="?")
    parser.add_argument("--variants", nargs=2, metavar=("BASELINE", "CANDIDATE"))
    parser.add_argument("--router", default=os.environ.get("KR_ROUTER", "hyperroute"))
    parser.add_argument("--out", type=Path, required=True, help="New directory for the three reports")
    args = parser.parse_args(argv)
    try:
        report = compare(args.baseline, args.candidate, variants=args.variants, router=args.router)
        args.out.mkdir(parents=True)
        for name, text in (("interface.json", json.dumps(report, indent=2, sort_keys=True, ensure_ascii=False) + "\n"),
                           ("interface.md", markdown(report)), ("findings.csv", findings(report))):
            (args.out / name).write_bytes(text.encode("utf-8"))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
