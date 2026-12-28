# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare fabrication files with a new KiCad export of the saved board (item 508).

Keep each Gerber command. Remove only the header fields that identify the
plot or give its date. For drills, compare sets of holes with their counts.
Stop the comparison if a drill command can change a hole in an unknown way.
"""

from __future__ import annotations

from collections import Counter, defaultdict
from dataclasses import dataclass, field
from decimal import Decimal
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from typing import NamedTuple

import kicad_noswig

VERSION = "10.0.9"
PROTEL = {".gtl": "F.Cu", ".gbl": "B.Cu", ".gts": "F.Mask", ".gbs": "B.Mask",
          ".gm1": "Edge.Cuts", ".gko": "Edge.Cuts"}
FUNCTION = re.compile(r"TF\.FileFunction,([^*\r\n]+)", re.I)
LAYER = re.compile(r"G04\s+(?:Layer(?: name)?\s*[:=]\s*)?(F\.Cu|B\.Cu|In\d+\.Cu|[FB]\.Mask|Edge\.Cuts)\s*\*")
HEADER = re.compile(
    r"(?:%TF\.(?:CreationDate|GenerationSoftware|FileFunction|SameCoordinates),[^*]*\*%"
    r"|G04\s+#@!\s*TF\.(?:CreationDate|GenerationSoftware|FileFunction|SameCoordinates),[^*]*\*"
    r"|G04\s+(?:Created by [^*]+|(?:Plot )?Date\s*[:=][^*]+)\*)", re.I)


class Hole(NamedTuple):
    plating: str
    span: str
    diameter_nm: int
    start_nm: tuple[int, int]
    end_nm: tuple[int, int]


@dataclass
class Files:
    layers: dict = field(default_factory=lambda: defaultdict(list))
    drills: dict = field(default_factory=lambda: defaultdict(list))
    holes: Counter = field(default_factory=Counter)
    errors: list = field(default_factory=list)
    unknown: list = field(default_factory=list)
    units: set = field(default_factory=set)


def _layer(path, text):
    names = set()
    for function in FUNCTION.findall(text):
        parts = function.lower().strip().split(",")
        if parts[0] == "copper" and len(parts) >= 3 and re.fullmatch(r"l\d+", parts[1]):
            names.add({"top": "F.Cu", "bot": "B.Cu", "bottom": "B.Cu"}.get(
                parts[2], f"In{int(parts[1][1:]) - 1}.Cu"))
        elif parts[0] == "soldermask" and len(parts) >= 2:
            names.add({"top": "F.Mask", "bot": "B.Mask", "bottom": "B.Mask"}.get(parts[1]))
        elif parts[0] == "profile":
            names.add("Edge.Cuts")
        elif parts[0] in {"legend", "paste", "other", "glue", "carbonmask", "vcut", "assemblydrawing",
                          "fabricationdrawing", "component", "drawings", "copperbalancing"}:
            names.add("ignore")
        else:
            raise ValueError(f"Unknown file function {function}")
    names.update(LAYER.findall(text))
    if not names:
        suffix = path.suffix.lower()
        inner = re.fullmatch(r"\.g(?:p|l)?(\d+)", suffix)
        names.add(f"In{int(inner[1])}.Cu" if inner else PROTEL.get(suffix))
    if len(names) != 1 or None in names:
        raise ValueError("Missing or ambiguous layer name")
    return None if "ignore" in names else names.pop()


def _generator(text):
    for match in re.finditer(r"TF\.GenerationSoftware,([^*\r\n]+)|Created by ([^*\r\n]+)|"
                             r"DRILL file ([^\r\n]+)", text, re.I):
        generator = next(part for part in match.groups() if part)
        if not re.match(r"KiCad\b", generator, re.I) or not re.search(r"\b10\.0\.9(?![\d.])", generator):
            return f"Unknown generator {generator.split(' date ')[0]}"
    return None


def _artwork(text):
    commands = [line for line in text.splitlines() if line and not HEADER.fullmatch(line)
                and not LAYER.fullmatch(line)]
    if not commands or commands[-1] != "M02*":
        raise ValueError("Incomplete Gerber file")
    origin = re.findall(r"TF\.SameCoordinates,([^*\r\n]+)", text)
    return tuple(origin), hashlib.sha256("\n".join(commands).encode()).hexdigest()


_PLATING = {"plated": "PTH", "nonplated": "NPTH", "mixedplating": "mixed"}
_NUMBER = r"[+-]?(?:\d+\.\d*|\.\d+|\d+)"
_POINT = rf"X({_NUMBER})Y({_NUMBER})"


def _drill(path, text, through="through"):
    functions = FUNCTION.findall(text)
    if len(functions) > 1:
        raise ValueError("Ambiguous drill file function")
    fields = functions[0].lower().strip().split(",") if functions else []
    suffix = re.search(r"(?:^|[-_.])(NPTH|PTH)$", path.stem, re.I)
    plating = _PLATING.get(fields[0]) if fields else (suffix[1].upper() if suffix else "mixed")
    if not plating:
        raise ValueError("Unknown drill file function")
    span = "-".join(fields[1:3]) if len(fields) >= 3 else through
    tools = {}
    hits = Counter()
    units = tool = pending = start = None
    decimal = "decimal" in text.lower()
    cutting = False

    def nm(value):
        if not units or ("." not in value and not decimal):
            raise ValueError("Use decimal drill coordinates and specify the units")
        return int(round(Decimal(value) * (1_000_000 if units == "mm" else 25_400_000)))

    def add(a, b):
        if tool not in tools:
            raise ValueError("Unknown drill tool")
        kind, diameter = tools[tool]
        if kind == "mixed":
            raise ValueError("Unknown hole plating")
        hits[Hole(kind, span, diameter, *sorted((a, b)))] += 1

    rows = [line.strip() for line in text.splitlines() if line.strip()]
    if not rows or rows[0] != "M48" or rows[-1] != "M30":
        raise ValueError("Incomplete drill file")
    for row in rows[1:-1]:
        if row.startswith(";"):
            tag = re.search(r"TA\.AperFunction,([^,*\s]+)", row, re.I)
            if tag:
                pending = _PLATING.get(tag[1].lower())
                if not pending or plating not in ("mixed", pending):
                    raise ValueError("Conflicting drill plating")
            continue
        if row in ("FMAT,2", "%", "G90", "G05", "M95"):
            continue
        if row in ("METRIC", "INCH") and not units:
            units = "mm" if row == "METRIC" else "in"
        elif match := re.fullmatch(rf"T(\d+)C({_NUMBER})", row):
            diameter = nm(match[2])
            if diameter <= 0 or int(match[1]) in tools:
                raise ValueError("Invalid drill tool")
            tools[int(match[1])] = (pending or plating, diameter)
            pending = None
        elif match := re.fullmatch(r"T(\d+)", row):
            tool = int(match[1])
        elif match := re.fullmatch(_POINT + rf"(?:G85{_POINT})?", row):
            a = nm(match[1]), nm(match[2])
            add(a, (nm(match[3]), nm(match[4])) if match[3] else a)
        elif (match := re.fullmatch("G00" + _POINT, row)) and start is None:
            start = nm(match[1]), nm(match[2])
        elif row == "M15" and start is not None:
            cutting = True
        elif (match := re.fullmatch("G01" + _POINT, row)) and cutting and start is not None:
            add(start, (nm(match[1]), nm(match[2])))
            start = None
        elif row == "M16" and cutting and start is None:
            cutting = False
        else:
            raise ValueError(f"Unsupported drill command {row}")
    if not units or start is not None or cutting or pending:
        raise ValueError("Incomplete drill data")
    return plating, span, units, hits


def _read(folder, through="through"):
    result = Files()
    for path in sorted(folder.iterdir()):
        if not path.is_file():
            continue
        data = path.read_bytes()
        if not (data.removeprefix(b"\xef\xbb\xbf").startswith((b"M48", b"%TF", b"%FS", b"G04"))
                or path.suffix.lower() in (*PROTEL, ".drl", ".xln", ".gbr", ".ger")
                or re.fullmatch(r"\.g(?:p|l)?\d+", path.suffix.lower())):
            continue
        try:
            text = data.decode("utf-8-sig").replace("\r\n", "\n")
            if text.startswith("M48") or path.suffix.lower() in {".drl", ".xln"}:
                if re.search(r"/\s*(?:relative|incremental)\s*/|^G91$|TF\.SameCoordinates,(?!Original\b)",
                             text, re.I | re.M):
                    result.unknown.append(f"{path.name}: incompatible drill origin")
                kind, span, units, hits = _drill(path, text, through)
                result.drills[span, kind].append(path.name)
                result.holes.update(hits)
                result.units.add(units)
            else:
                layer = _layer(path, text)
                if layer is None:
                    continue
                result.layers[layer].append((path.name, *_artwork(text)))
            reason = _generator(text)
            if reason:
                result.unknown.append(f"{path.name}: {reason}")
        except ValueError as exc:
            result.errors.append(f"{path.name}: {exc}")
    return result


def _shifted(holes, offset):
    def move(point):
        return (point[0] + offset[0], point[1] + offset[1])

    return Counter({h._replace(start_nm=move(h.start_nm), end_nm=move(h.end_nm)): n
                    for h, n in holes.items()})


def _compare(actual, expected, layers, mode, offset=(0, 0)):
    missing, extra, changed = [], [], []
    errors = actual.errors.copy()
    unknown = actual.unknown.copy()
    if expected.errors or expected.unknown or not expected.drills:
        errors.extend(expected.errors + expected.unknown or ["No reference drills"])
    for layer in sorted(set(layers) | set(actual.layers)):
        found = actual.layers.get(layer, [])
        reference = expected.layers.get(layer, [])
        if layer not in layers:
            extra.extend(f"{layer}: {name}" for name, *_ in found)
        elif not found:
            missing.append(layer)
        elif len(found) > 1:
            errors.append(f"Ambiguous {layer}: " + ", ".join(item[0] for item in found))
            extra.extend(item[0] for item in found[1:])
        elif len(reference) != 1:
            errors.append(f"Missing or ambiguous reference for {layer}")
        else:
            name, origin, digest = found[0]
            if origin != reference[0][1]:
                unknown.append(f"{name}: incompatible origin for {layer}")
            if digest != reference[0][2]:
                changed.append(f"{layer}: {name}")

    for (span, kind), names in sorted(actual.drills.items()):
        if len(names) > 1 or (kind != "mixed" and (span, "mixed") in actual.drills):
            errors.append(f"Ambiguous {kind} drills {span}: " + ", ".join(names))
            extra.extend(names[1:] if len(names) > 1 else names)
        if (span, kind) not in expected.drills and not (
                kind == "mixed" and any(key[0] == span for key in expected.drills)):
            extra.extend(names)
    for span, kind in sorted(expected.drills):
        if (span, kind) not in actual.drills and (span, "mixed") not in actual.drills:
            missing.append(f"{kind} drills {span}")
    removed = sorted((expected.holes - actual.holes).elements())
    added = sorted((actual.holes - expected.holes).elements())
    if removed and added and offset != (0, 0) and actual.holes == _shifted(expected.holes, offset):
        unknown.append("The drill files use a different board origin")
    status = "fresh"
    if unknown:
        status = "age_unknown"
    elif missing or extra or errors:
        status = "incomplete"
    elif changed or removed or added:
        status = "stale"
    return {"status": status, "export_mode": mode, "changed_layers": changed,
            "missing": missing, "extra": extra, "errors": errors, "age_unknown": unknown,
            "missing_holes": [h._asdict() for h in removed], "extra_holes": [h._asdict() for h in added]}


def _run(cli, *args):
    proc = subprocess.run([cli, *args], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if proc.returncode:
        raise RuntimeError(f"KiCad failed: {proc.stderr.strip() or proc.stdout.strip()}")
    return proc.stdout.strip()


def _settings(board):
    roots = kicad_noswig.parse_sexpr(board.read_text(encoding="utf-8-sig"))
    table = roots[0].find("layers") if len(roots) == 1 else None
    if not table:
        raise ValueError("The board has no layer table")
    copper = [entry.atom(1) for entry in table.items[1:]
              if entry.is_list and entry.atom(1, "").endswith(".Cu")]
    if not {"F.Cu", "B.Cu"}.issubset(copper):
        raise ValueError("The board has no outer copper layers")
    setup = roots[0].find("setup")
    origin = setup.find("aux_axis_origin") if setup else None
    plot = setup.find("pcbplotparams") if setup else None
    use_aux = plot.find("useauxorigin") if plot else None
    # The Y axis of an Excellon file points up.
    offset = (-round(origin.num(1) * 1e6), round(origin.num(2) * 1e6)) if origin else (0, 0)
    return [*copper, "F.Mask", "B.Mask", "Edge.Cuts"], offset, bool(use_aux and use_aux.atom(1) == "yes")


def _through(layers):
    return f"1-{sum(layer.endswith('.Cu') for layer in layers)}"


def _export(cli, board, folder, layers, mode, units, origin):
    folder.mkdir()
    flags = ["--board-plot-params"] if mode == "board" else []
    _run(cli, "pcb", "export", "gerbers", "--output", str(folder), "--layers", ",".join(layers),
         *flags, str(board))
    _run(cli, "pcb", "export", "drill", "--output", str(folder), "--format", "excellon",
         "--drill-origin", origin,
         "--excellon-units", units, "--excellon-zeros-format", "decimal",
         "--excellon-separate-th", str(board))
    return _read(folder, _through(layers))


def check(board, folder, cli=None):
    """Use one complete export for each comparison. Do not mix plot modes."""
    board, folder = Path(board), Path(folder)
    if not board.is_file() or board.suffix != ".kicad_pcb" or not folder.is_dir():
        raise ValueError("Specify a saved .kicad_pcb file and a fabrication folder")
    cli = cli or "kicad-cli"
    version = _run(cli, "version")
    if version != VERSION:
        return {"status": "age_unknown", "export_mode": None, "age_unknown": [f"KiCad {version}"]}
    temp = Path(tempfile.gettempdir()).resolve()
    if temp.is_relative_to(folder.resolve()):
        raise ValueError("Use a temporary folder outside the fabrication folder")
    with tempfile.TemporaryDirectory(prefix="kr-508-", dir=temp) as work:
        copy = Path(work) / board.name
        shutil.copyfile(board, copy)
        for suffix in (".kicad_pro", ".kicad_dru"):
            companion = board.with_suffix(suffix)
            if companion.is_file():
                shutil.copyfile(companion, copy.with_suffix(suffix))
        layers, offset, use_aux = _settings(copy)
        actual = _read(folder, _through(layers))
        reports = []
        for mode in ("default", "board"):
            origin = "plot" if mode == "board" and use_aux else "absolute"
            shift = (-offset[0], -offset[1]) if origin == "plot" else offset
            # KiCad rounds inch and metric coordinates to different decimal places.
            # Try its inch precision if the exact conversion does not match.
            for units in (["mm", "in"] if actual.units == {"in"} else ["mm"]):
                expected = _export(cli, copy, Path(work) / (mode + units), layers, mode, units, origin)
                report = _compare(actual, expected, layers, mode, shift)
                report["drill_units"] = units
                reports.append(report)
                if report["status"] == "fresh":
                    return report
                if not report["extra_holes"] and not report["missing_holes"]:
                    break
        return min(reports, key=lambda r: (len(r["errors"]), len(r["changed_layers"]),
                                           len(r["extra_holes"]) + len(r["missing_holes"]), len(r["age_unknown"])))


def summary(report):
    rows = [f"Gerber and drill files: {report['status']} (export: {report['export_mode']})"]
    for key in ("changed_layers", "missing", "extra", "errors", "age_unknown", "missing_holes", "extra_holes"):
        for item in report.get(key, []):
            if isinstance(item, dict):
                item = (f"{item['plating']} {item['span']} diameter {item['diameter_nm']} nm "
                        f"from {item['start_nm']} to {item['end_nm']} nm")
            rows.append(f"{key.replace('_', ' ')}: {item}")
    return "\n".join(rows)


def protect_output(folder, output, board=None):
    path = Path(output)
    if (path.resolve().is_relative_to(Path(folder).resolve()) or path.is_symlink()
            or (path.exists() and (path.stat().st_nlink > 1 or (board and path.samefile(board))))):
        raise ValueError("Use a separate output file outside the fabrication folder")


def command(args):
    if not args.pcb or any((args.self_test, args.package, args.write_package, args.gerber_dir,
                            args.ipcd356, args.plot_dir, args.variant, args.formats, args.accept_lost)):
        raise ValueError("Use --check-gerber-freshness with --pcb and no other check")
    if args.json_out:
        protect_output(args.check_gerber_freshness, args.json_out, args.pcb)
    report = check(args.pcb, args.check_gerber_freshness, args.kicad_cli)
    text = json.dumps(report, indent=2, sort_keys=True) + "\n"
    if args.json_out:
        Path(args.json_out).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    print(summary(report), file=sys.stderr)
    return 0 if report["status"] == "fresh" else 2
