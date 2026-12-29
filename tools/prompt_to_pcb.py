#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build a KiCad project from a prompt and retain the evidence for each step."""
import argparse
import hashlib
import importlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import uuid

# Also work as an isolated (-I) script. The board reader imports session_copper.
_TOOLS = Path(__file__).resolve().parent
sys.path[:0] = [str(_TOOLS.parent), str(_TOOLS)]
import kicad_noswig as pcb  # noqa: E402


def _optional(name):
    try:
        return importlib.import_module("tools." + name)
    except ModuleNotFoundError as exc:
        if exc.name != "tools." + name:
            raise  # Never hide a broken installation.
        return None


def _read(path):
    return json.loads(path.read_bytes())


def _write(path, text):
    path.write_bytes((text.rstrip() + "\n").encode())


def _json(path, data):
    _write(path, json.dumps(data, sort_keys=True, indent=2, allow_nan=False))


# The standalone design is deliberately small. Each entry describes the real
# pin order, also used to generate the schematic labels and footprint pads.
_LED = (
    ("J1", "5V", "PinHeader_1x02_P2.54mm_Vertical", ("+5V", "GND")),
    ("R1", "620", "R_0805_2012Metric", ("+5V", "LED_A")),
    ("D1", "Red", "LED_0805_2012Metric", ("GND", "LED_A")),  # 1 K, 2 A
)


def _indicator_spec(text, prior):
    request = text.lower()
    volts = [float(v) for v in re.findall(r"(\d+(?:\.\d+)?)\s*v", request)]
    if (re.search(r"mains|high.voltage|ac\s*/\s*dc|medical|patient|life.support|defibrill"
                  r"|aviation|flight.control|explos|weapon|detonator|bomb", request)
            or any(v > 30 for v in volts)):
        return {"safety": {"status": "refused", "warnings": [
            "Unsafe application. Standalone generation only supports a low-voltage indicator."]}}
    if prior:
        change = re.fullmatch(r"(?:make (?:the )?board )?(\d+(?:\.\d+)?)\s*mm (narrower|wider)[.!]?", request)
        if not change or prior.get("standalone") != "indicator":
            raise ValueError("Standalone edits support changes in width, e.g. make board 5 mm narrower.")
        prior["board"]["width_mm"] += float(change[1]) * (-1 if change[2] == "narrower" else 1)
        prior["edits_applied"].append(text)
        return prior
    size = re.search(r"(\d+(?:\.\d+)?)\s*(?:mm)?\s*(?:x|×|by)\s*(\d+(?:\.\d+)?)\s*mm", request)
    # A small allow-list keeps "LED and <unsupported circuit>" from ever
    # receiving a verified result for only the LED.
    description = request.replace(size[0], " ", 1) if size else request
    description = re.sub(r"\b(?:5(?:\.0+)?\s*v(?:olts?|dc)?|2[- ]layer|two[- ]layer)\b", " ", description)
    words = set(re.findall(r"\w+|[^\s,.!]", description))
    allowed = set("a an simple make build create design generate me please the one single board pcb "
                  "with and for on dc input red status power led indicator resistor series header".split())
    if "led" not in words or words - allowed or any(v != 5 for v in volts):
        raise ValueError("Install prompt_spec for other designs. Standalone supports a single 5 V status LED.")
    w, h = map(float, size.groups()) if size else (40, 30)
    assumptions = ["Two layers, 1.6 mm FR4, 5 V DC input on a two-pin 2.54 mm header.",
                   "Red 0805 LED, 2 V forward drop, 620 ohm series resistor."]
    if not size:
        assumptions.append("Default outline 40 x 30 mm.")
    return dict(schema_version="kr_board_spec_v1", standalone="indicator", prompt=text,
                project_name="indicator", board=dict(width_mm=w, height_mm=h, layers=2, thickness_mm=1.6),
                blocks=[dict(id="led1", kind="led_indicator", params={}, edge="interior")],
                safety=dict(status="ok", warnings=[]), assumptions=assumptions, edits_applied=[])


def _id(key):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "hyperroute/indicator/" + key))


def _indicator_schematic(spec, folder, run_spice):
    name = spec["project_name"]
    if spec.get("standalone") != "indicator":
        raise ValueError("Install prompt_schematic to synthesize this specification.")
    _json(folder / (name + ".kicad_pro"), {"meta": {"filename": name + ".kicad_pro", "version": 1}})
    symbols, instances, parts = [], [], []
    nets = {}
    font = "(effects (font (size 1.27 1.27)))"
    for i, (ref, value, footprint, pins) in enumerate(_LED):
        x = 50 + 50 * i
        part = ref[0]
        symbols.append(f'''(symbol "HR:{part}" (in_bom yes) (on_board yes)
          (property "Reference" "{part}" (at 0 5.08 0) {font})
          (property "Value" "{value}" (at 0 -5.08 0) {font})
          (symbol "{part}_1_1"
            (rectangle (start -2.54 2.54) (end 2.54 -2.54)
              (stroke (width 0.254) (type default)) (fill (type none)))
            (pin passive line (at -5.08 0 0) (length 2.54) (name "~" {font}) (number "1" {font}))
            (pin passive line (at 5.08 0 180) (length 2.54) (name "~" {font}) (number "2" {font}))))''')
        instances.append(f'''(symbol (lib_id "HR:{part}") (at {x} 60 0) (unit 1)
          (in_bom yes) (on_board yes) (uuid "{_id(ref)}")
          (property "Reference" "{ref}" (at {x} 54.92 0) {font})
          (property "Value" "{value}" (at {x} 65.08 0) {font})
          (property "Footprint" "{footprint}" (at {x} 60 0) (effects (font (size 1 1)) (hide yes)))
          (pin "1" (uuid "{_id(ref+'1')}")) (pin "2" (uuid "{_id(ref+'2')}"))
          (instances (project "{name}" (path "/{_id(name)}" (reference "{ref}") (unit 1)))))''')
        for pin, net in enumerate(pins, 1):
            nets.setdefault(net, []).append(dict(ref=ref, pin=str(pin)))
            instances.append(f'(global_label "{net}" (shape passive) (at {x + (-5.08 if pin == 1 else 5.08)} 60 '
                             f'{180 if pin == 1 else 0}) {font} (uuid "{_id(ref+net)}"))')
        parts.append(dict(ref=ref, value=value, footprint=footprint, verified=True,
                          pins=[dict(number=str(j), net=n) for j, n in enumerate(pins, 1)]))
    _write(folder / (name + ".kicad_sch"), f'''(kicad_sch (version 20250114) (generator "hyperroute")
      (uuid "{_id(name)}") (paper "A4") (lib_symbols {" ".join(symbols)})
      {" ".join(instances)} (sheet_instances (path "/" (page "1"))))''')
    _json(folder / "netlist.json", dict(components=parts,
          nets=[dict(name=n, endpoints=p) for n, p in nets.items()]))
    _json(folder / "bom.json", parts)
    check = {"method": "analytical", "current_ma": 1000 * (5 - 2) / 620} if run_spice else {"status": "skipped"}
    return {"spice": check, "erc": {"status": "skipped"}, "catalog": "standalone 5 V indicator"}


def _indicator_board(spec, netlist, folder):
    if spec.get("standalone") != "indicator" or [p["ref"] for p in netlist["components"]] != ["J1", "R1", "D1"]:
        raise ValueError("Install prompt_board_build for this netlist.")
    w, h = spec["board"]["width_mm"], spec["board"]["height_mm"]
    if not (20 <= w <= 500 and 12 <= h <= 500):
        raise ValueError("Indicator outline must be between 20 x 12 and 500 x 500 mm.")
    parts, preview = [], []
    for (ref, value, footprint, pins), x in zip(_LED, (3, w / 2, w - 4)):
        pads = []
        for j, net in enumerate(pins, 1):
            if ref == "J1":
                shape = (f'thru_hole circle (at 0 {(j-1)*2.54}) (size 1.7 1.7) (drill 1)'
                         ' (layers "*.Cu" "*.Mask")')
            else:
                shape = (f'smd rect (at {-1 if j == 1 else 1} 0) (size 1.1 1.4)'
                         ' (layers "F.Cu" "F.Paste" "F.Mask")')
            pads.append(f'(pad "{j}" {shape} (net "{net}") (uuid "{_id(ref+str(j))}"))')
        parts.append(f'''(footprint "{footprint}" (layer "F.Cu") (uuid "{_id("fp"+ref)}") (at {x} {h/2})
          (property "Reference" "{ref}" (at 0 -2) (layer "F.SilkS") (uuid "{_id("ref"+ref)}"))
          (property "Value" "{value}" (at 0 2) (layer "F.Fab") (hide yes) (uuid "{_id("val"+ref)}"))
          (path "/{_id(ref)}") {" ".join(pads)})''')
        preview.append(f'<text x="{x}" y="{h/2}" font-size="2">{ref}</text>')
    _write(folder / (spec["project_name"] + ".kicad_pcb"), f'''(kicad_pcb
      (version 20260206) (generator "hyperroute") (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user)
        (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user))
      (setup (pad_to_mask_clearance 0))
      {" ".join(parts)}
      (gr_rect (start 0 0) (end {w} {h}) (stroke (width 0.05) (type default))
        (fill no) (layer "Edge.Cuts") (uuid "{_id("edge")}"))
      (zone (net "GND") (layer "B.Cu") (uuid "{_id("pour")}") (hatch edge 0.5)
        (connect_pads yes (clearance 0.3)) (min_thickness 0.25)
        (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.4))
        (polygon (pts (xy 1 1) (xy {w-1} 1) (xy {w-1} {h-1}) (xy 1 {h-1})))))''')
    _write(folder / "preview.svg", f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}">'
           f'<rect width="{w}" height="{h}" fill="#9cd8ad"/>{"".join(preview)}</svg>')


def _run(*args, partial=False):
    proc = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace",
                          creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if proc.returncode and not (partial and proc.returncode == 2):
        raise RuntimeError(f"{args[0]} exited {proc.returncode}: {proc.stderr or proc.stdout}")
    return proc.returncode


def _snapshot(previous, folder, in_place):
    # Never follow a link out of a project when copying its undo history.
    if not (previous / "spec.json").is_file():
        raise ValueError("Edit source must contain spec.json.")
    if any(p.is_symlink() or getattr(os.path, "isjunction", lambda _: False)(p)
           for p in previous.rglob("*")):
        raise ValueError("Project contains links. Copy regular files before editing.")
    history = folder / "history"
    old = previous / "history"
    if not in_place and old.exists():
        shutil.copytree(old, history)
    number = max((int(p.name[4:]) for p in old.glob("rev-*") if p.name[4:].isdigit()), default=0) + 1
    snapshot = history / f"rev-{number:03d}"
    shutil.copytree(previous, snapshot, ignore=lambda path, _: ["history"] if Path(path) == previous else [])
    return snapshot


def _route(folder, board, router):
    routed = folder / "routed.tmp.kicad_pcb"
    path = folder / "route.json"
    code = _run(router, "--pcb-in", board, "--pcb-out", routed, "--report", path, partial=True)
    data = _read(path)
    stats = pcb.copper_stats(str(routed))
    routed.replace(board)
    summary = dict(total=data["connections"], routed=data["connections_routed"],
                   vias=stats["vias"], length_mm=stats["track_mm"],
                   verifier_violations=len(data["verifier_violations"]),
                   not_attempted=data["connections_not_attempted"], off_board=data["connections_off_board"])
    complete = (not code and summary["routed"] == summary["total"] > 0
                and data["nets_to_route"] == data["nets_complete"]
                and not (summary["not_attempted"] or summary["off_board"] or summary["verifier_violations"]
                         or data["existing_violations"] or data["stopped_early"]))
    return summary, complete


def _ensure_field_ids(board):
    # On save KiCad adds standard fields with random UUIDs. Supply the
    # missing fields before the refill so the bytes checked are the bytes shipped.
    text = board.read_text(encoding="utf-8")
    root, = pcb.parse_sexpr(text)
    for fp in reversed(root.find_all("footprint")):
        fields = {p.atom(1) for p in fp.find_all("property")}
        for key in ("Datasheet", "Description"):
            if key not in fields:
                uid = _id(f"{board.stem}/{fp.start}/{key}")
                field = f' (property "{key}" "" (at 0 0) (layer "F.Fab") (hide yes) (uuid "{uid}"))'
                text = text[:fp.end - 1] + field + text[fp.end - 1:]
    _write(board, text)


def _drc(folder, board, cli):
    _ensure_field_ids(board)
    path = folder / "drc.json"
    _run(cli, "pcb", "drc", "--format", "json", "--severity-all", "--all-track-errors",
         "--refill-zones", "--save-board", "--output", path, board)
    drc = _read(path)
    if not all(isinstance(drc[key], list) for key in ("violations", "unconnected_items")):
        raise ValueError("Invalid KiCad DRC report")
    _write(board, board.read_text(encoding="utf-8"))
    return dict(violations=len(drc["violations"]), unconnected=len(drc["unconnected_items"]),
                kicad_version=drc["kicad_version"], zones_refilled=True)


def _build(text, folder, previous, in_place, router, cli, run_drc, run_spice, progress, report):
    def stage(name, pct, message, *paths):
        row = dict(stage=name, status="ok", metrics={}, artifacts=list(paths))
        report["stages"].append(row)
        if progress:
            progress(name, pct, message)
        return row

    warnings = report["warnings"]
    if ((os.getenv("KR_ROUTER") or Path(router).parent != Path("."))
            and not Path(router).is_file() and not shutil.which(str(router))):
        stage("setup", 0, "Check router")["status"] = "incomplete"
        warnings.append(f"Router executable not found: {router}. Set KR_ROUTER to the HyperRoute executable.")
        return
    history = stage("history", 0, "Prepare revision")
    prior = None
    if previous:
        snapshot = _snapshot(previous, folder, in_place)
        history["artifacts"].append(snapshot.relative_to(folder).as_posix())
        prior = _read(snapshot / "spec.json")
    else:
        history["status"] = "skipped"

    row = stage("spec", 10, "Compile board requirements", "spec.json")
    compiler = _optional("prompt_spec")
    if compiler:
        spec = compiler.apply_prompt_edit(prior, text) if previous else compiler.compile_prompt_to_spec(text)
    else:
        spec = _indicator_spec(text, prior)
    _json(folder / "spec.json", spec)
    safety = report["safety"] = spec["safety"]
    report["assumptions"] = spec.get("assumptions", [])
    report["clarifying_questions"] = spec.get("clarifying_questions", [])
    warnings.extend(safety.get("warnings", []))
    row["metrics"] = {"safety": safety["status"]}
    if safety["status"] == "refused":
        row["status"] = report["status"] = "refused"
        return
    # Keep unresolved requests visible on later edits, even when the brief
    # also contains a supported block. Never substitute the catalog MCU.
    requests = [spec.get("prompt", text), *spec.get("edits_applied", [])]
    unknown = next((s for s in requests if re.search(
        r"\b(?:unknown|custom|unverified)\b[^,.;]*\b(?:part|block|chip|ic|module|component|mcu)\b",
        s, re.I)), None)
    unsupported = any(b["kind"] == "mcu_breakout" and b["params"].get("family", "STM32") != "STM32"
                      for b in spec.get("blocks", []))
    # Do not certify a supported subset of a mixed request. The catalog
    # currently implements single and dual indicators with a shared supply.
    for request in requests:
        clause = re.search(r"<\s*[/!]?[a-z][^>]*>|\b(?:rf(?: transceiver)?|radio|wireless|antennas?|"
                           r"wi[ -]?fi|bluetooth|transceivers?|transmitters?)\b", request, re.I)
        if clause:
            unknown = clause[0]
            break
        quantity = re.search(
            r"\b(\d+|single|one|dual|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve|"
            r"thirteen|fourteen|fifteen|sixteen|seventeen|eighteen|nineteen|twenty|hundred)"
            r"[ -]+(?:(?:red|green|blue|status|indicator|white)[ -]+)*leds?\b", request, re.I)
        count = sum(b["kind"] == "led_indicator" for b in spec["blocks"])
        if quantity:
            word = quantity[1].lower()
            if not ((word in ("two", "dual", "2") and count == 2)
                    or (word in ("one", "single", "1") and count == 1)):
                unknown = quantity[0]
                break
        elif count < 2 and re.search(r"\bleds\b", request, re.I):
            unknown = "multiple LEDs"
            break
        if re.search(r"\beach\b.*\b(?:screw )?terminals?\b", request, re.I):
            unknown = "a separate terminal per indicator"
            break
    if compiler and (unknown or unsupported or not spec.get("blocks")):
        row["status"] = report["status"] = "incomplete"
        report["unverified_placeholder"] = dict(description=unknown or text, verified=False)
        family = next((b["params"]["family"] for b in spec["blocks"] if b["kind"] == "mcu_breakout"
                       and b["params"].get("family", "STM32") != "STM32"), None)
        warnings.append(f"Unverified part or block: {unknown or family or text}. "
                        "Remove the unsupported requirement or choose a supported starter.")
        return
    if previous and any(q.startswith("No change detected") for q in report["clarifying_questions"]):
        raise ValueError("No change detected. Specify a new dimension, layer count or block position.")
    review = safety["status"] != "ok"
    if review:
        row["status"] = "needs_review"
    name = spec["project_name"]
    if not re.fullmatch(r"[a-zA-Z0-9_]+", name):
        raise ValueError("Unsafe project name")
    project, sch, board = [folder / (name + ".kicad_" + ext) for ext in ("pro", "sch", "pcb")]

    row = stage("schematic", 25, "Generate schematic and check parts", project.name, sch.name,
                "netlist.json", "bom.json", "schematic_report.json")
    schematic = _optional("prompt_schematic")
    if schematic:
        schematic.synthesize_schematic(spec, folder)
        checks = schematic.verify_schematic(folder, run_erc=True, run_spice=run_spice)
        if (folder / "schematic_report.json").exists():
            checks = _read(folder / "schematic_report.json")
        else:
            _json(folder / "schematic_report.json", checks)
    else:
        checks = _indicator_schematic(spec, folder, run_spice)
        if cli:
            erc = folder / "erc.json"
            _run(cli, "sch", "erc", "--severity-error", "--format", "json", "-o", erc, sch)
            errors = sum(len(s["violations"]) for s in _read(erc)["sheets"])
            checks["erc"] = dict(errors=errors, status="failed" if errors else "passed")
            row["artifacts"].append(erc.name)
        _json(folder / "schematic_report.json", checks)
    netlist = _read(folder / "netlist.json")
    _read(folder / "bom.json")
    if not project.is_file() or not sch.is_file() or not netlist["components"]:
        raise ValueError("Missing project, schematic or components")
    warnings.extend(checks.get("warnings", []))
    parts = netlist["components"]
    verified = {p["part_id"] for p in checks.get("verified_parts", []) if p.get("sha256")}
    unverified = [p["ref"] for p in parts if p.get("verified", p.get("part_id") in verified) is not True
                  or p.get("unverified_placeholder")]
    row["metrics"] = report["bom_summary"] = dict(total=len(parts), verified=len(parts)-len(unverified),
                                                  unverified=unverified)
    report["spice"] = checks.get("spice")
    report["erc"] = checks.get("erc")
    if unverified:
        warnings.append("Unverified parts: " + ", ".join(unverified))
    failed_checks = any(isinstance(check, dict) and (
        check.get("errors") or check.get("passed") is False or check.get("verified") is False
        or check.get("status") in ("failed", "error", "needs_review")
    ) for check in (checks, report["spice"], report["erc"]))
    if failed_checks:
        warnings.append("Schematic verification needs review. See schematic_report.json.")
    if unverified or failed_checks:
        row["status"] = "needs_review"
        review = True

    row = stage("placement", 45, "Place components", board.name, "preview.svg")
    builder = _optional("prompt_board_build")
    if builder:
        builder.build_kicad_pcb(spec, netlist, folder)
    else:
        _indicator_board(spec, netlist, folder)
    if (folder / "placement_report.json").exists():
        row["artifacts"].append("placement_report.json")
        placement = _read(folder / "placement_report.json")
        warnings.extend(placement.get("warnings", []))
        if placement.get("overlaps") or placement.get("legal") is False:
            raise ValueError("Placement is not legal")
    if not board.is_file() or not (folder / "preview.svg").is_file():
        raise ValueError("Board or placement preview missing")
    row["metrics"] = spec["board"]

    row = stage("routing", 65, "Route all connections and check clearance", "route.json", board.name)
    summary, complete = _route(folder, board, router)
    row["metrics"] = report["routing_summary"] = summary
    if not complete:
        row["status"] = "incomplete"
        warnings.append("Routing or native verification incomplete. See route.json.")

    row = stage("verification", 85, "Refill copper and run KiCad DRC")
    if run_drc and cli:
        summary = _drc(folder, board, cli)
        row["metrics"] = report["drc_summary"] = summary
        row["artifacts"].append("drc.json")
        if summary["violations"] or summary["unconnected"]:
            row["status"] = "incomplete"
            complete = False
            warnings.append("KiCad reported violations or open connections. See drc.json.")
        if not summary["kicad_version"].startswith("10."):
            warnings.append("Verification requires KiCad 10.")
            review = True
            if complete:
                row["status"] = "needs_review"
        _run(cli, "pcb", "export", "svg", "--mode-single", "--page-size-mode", "2",
             "--exclude-drawing-sheet", "--layers", "B.Cu,F.Cu,F.Silkscreen,Edge.Cuts",
             "--output", folder / "preview.svg", board)
        row["artifacts"].append("preview.svg")
    else:
        row["status"] = "skipped"
        warnings.append("Zone refill and DRC skipped. " + ("kicad-cli unavailable." if run_drc else "DRC disabled."))
        review = True
    report["status"] = "incomplete" if not complete else "needs_review" if review else "verified"


def run_prompt_to_pcb(prompt, out_dir, *, edit_from=None, router_bin=None, kicad_cli=None,
                      run_drc=True, run_spice=True, progress_cb=None):
    """Run in a fresh directory. An unsuccessful in-place edit leaves the last project intact."""
    dest = Path(out_dir).resolve()
    previous = Path(edit_from).resolve() if edit_from else None
    in_place = previous == dest
    if not in_place and dest.exists() and any(dest.iterdir()):
        raise ValueError("Choose an empty output directory or edit the existing project.")
    if previous and previous in dest.parents:
        raise ValueError("An edit destination cannot be inside the source project.")
    dest.parent.mkdir(parents=True, exist_ok=True)
    report = dict(status="incomplete", stages=[], assumptions=[], warnings=[], bom_summary={},
                  routing_summary={}, drc_summary=dict(violations=None, unconnected=None, zones_refilled=False))
    with tempfile.TemporaryDirectory(dir=dest.parent, prefix=".prompt-") as tmp:
        folder = Path(tmp)
        try:
            _build(prompt.strip(), folder, previous, in_place, router_bin or os.getenv("KR_ROUTER") or "hyperroute",
                   kicad_cli or shutil.which("kicad-cli"), run_drc, run_spice, progress_cb, report)
        except (OSError, ValueError, RuntimeError, KeyError, TypeError, subprocess.SubprocessError) as exc:
            report["stages"][-1]["status"] = "incomplete"
            report["warnings"].append(str(exc))
        failed_edit = in_place and report["status"] in ("refused", "incomplete")
        for row in report["stages"]:
            row["artifacts"] = [p for p in row["artifacts"] if not failed_edit and (folder / p).exists()]
        files = sorted(p for p in folder.iterdir() if not failed_edit and p.is_file() and p.suffix != ".kicad_prl")
        report["sha256"] = {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                            for p in files if p.suffix.startswith(".kicad_")}
        report["artifacts"] = [p.name for p in files]
        output = folder / "pipeline_report.json"
        _json(output, report)
        dest.mkdir(exist_ok=True)
        if failed_edit:
            output.replace(dest / "last_attempt.json")
        else:
            if (folder / "history").exists():
                shutil.copytree(folder / "history", dest / "history", dirs_exist_ok=True)
            if in_place:
                # Keep superseded proof only with the revision it actually checked.
                snapshot, = (folder / "history").iterdir()
                for proof in ("drc.json", "erc.json"):
                    if not (folder / proof).exists() and (dest / proof).is_file():
                        (dest / proof).replace(dest / "history" / snapshot.name / proof)
            for path in files + [output]:
                path.replace(dest / path.name)
    if progress_cb:
        progress_cb("complete", 100, report["status"])
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prompt", required=True)
    parser.add_argument("--out-dir", required=True)
    parser.add_argument("--edit-from")
    parser.add_argument("--router")
    parser.add_argument("--no-drc", action="store_true")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args(argv)
    try:
        report = run_prompt_to_pcb(args.prompt, args.out_dir, edit_from=args.edit_from,
                                   router_bin=args.router, run_drc=not args.no_drc)
    except (OSError, ValueError) as exc:
        report = {"status": "incomplete", "warnings": [str(exc)]}
    if args.json:
        print(json.dumps(report, indent=2))
    else:
        if report["status"] == "refused":
            print("Design refused for safety. No board was generated.")
        else:
            print(report["status"], args.out_dir)
        for warning in report["warnings"]:
            print(warning)
    return {"refused": 2, "incomplete": 1}.get(report["status"], 0)


if __name__ == "__main__":
    sys.exit(main())
