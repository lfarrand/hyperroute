#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Write the review record of one routed board: one JSON file and one HTML page (plan item 277).

`tools/kicad_roundtrip.py run` leaves its files in one folder. This tool reads them, runs the
read-only board audit, and joins the results for a person who must approve the board. The record
has the file hashes, the versions, the options, the rules, the result for each net, the DRC
difference against the input, and the findings of each audit. If the board had a schematic next to it,
the tool also runs the electrical rules check (ERC) of KiCad (plan item 379).

The same input files give the same bytes. The record has no date, no duration and no local path.
The reviewer's fields are always empty: only a person completes them. The tool does not replace a
record in which a person completed a field.

Usage:
  python3 tools/kicad_roundtrip.py run BOARD.kicad_pcb OUT build/hyperroute
  python3 tools/review_record.py OUT/BOARD.run.json --router build/hyperroute
      [--json OUT/BOARD.review.json] [--html OUT/BOARD.review.html]
  python3 tools/review_record.py OUT/BOARD.run.json --audit-json AUDIT.json

The schema of the JSON file is `tools/review_record.schema.json`. `docs/USER_GUIDE.md` explains
each field. It needs no `pcbnew`.
"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import json
import math
import os
import re
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kicad_noswig as noswig  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import visual_report as vr  # noqa: E402

SCHEMA_NAME = "hyperroute-review-record"
SCHEMA_VERSION = 1
MAX_PAGE_FINDINGS = 100  # rows for each table on the page; the JSON file has all of them

# The minimums of a KiCad project that kicad_roundtrip.py gives to the router (_pro_rules).
PROJECT_OPTIONS = {
    "min_clearance": "--min-clearance-um",
    "min_copper_edge_clearance": "--edge-clearance-um",
    "min_hole_clearance": "--hole-clearance-um",
    "min_hole_to_hole": "--hole-to-hole-um",
}

# Audit section -> (title, the lists that hold its findings).
AUDITS = {
    "antipad_sliver_audit": ("Plane slots and copper slivers",
                             ("merged_plane_antipad_slots", "same_net_etch_slivers")),
    "assembly_placement": ("Assembly placement", ("findings",)),
    "assembly_variant": ("Assembly variant", ("findings",)),
    "decoupling_review": ("Decoupling capacitors", ("findings",)),
    "drill_aspect": ("Drill depth", ("findings",)),
    "fab_drills": ("Drill diameter", ("violations",)),
    "fab_profile": ("Fabrication profile", ("hard_limit_findings", "surcharge_findings", "via_protection_findings")),
    "ground_joins": ("Separate ground net joins", ("findings",)),
    "hygiene": ("Copper hygiene", ("findings",)),
    "inside_corners": ("Inside corners of the outline", ("findings",)),
    "open_pins": ("Pins without a connection", ("findings",)),
    "panel": ("Panel features", ("conflicts",)),
    "parallel_runs": ("Long parallel runs", ("findings",)),
    "passive_entry": ("Small passive parts", ("findings",)),
    "pick_and_place": ("Pick-and-place coordinates", ("findings",)),
    "placement_rules": ("Gaps between parts and to the board edge", ("findings",)),
    "semantic_silkscreen": ("Pin-1 and polarity marks", ("findings",)),
    "signal_boundaries": ("Signal boundaries", ("edge_findings", "foreign_region_findings")),
    "signal_integrity": ("Signal integrity",
                         ("gate_loop_hazards", "impedance_deviations", "reference_splits", "return_via_findings")),
    "tool_access": ("Tool access", ("findings",)),
    "via_stubs": ("Via stubs", ("exceeded",)),
}
# Parts of the audit file that are not an audit of the board, or that the record gives elsewhere.
NOT_AUDITS = {
    "board_name", "drc_counts", "drc_violations", "finding_order", "finding_witnesses", "gate_history",
    "input_board_sha256",
    "output_board_sha256", "pcb_modified", "read_only", "report_meta", "rule_coverage",
    "schema_version", "stackup_impedances", "teardrops", "unverified_pad_shapes", "verdict",
}
FINISHED = {"clean", "complete", "fail", "failed", "ok", "pass", "passed"}
# KiCad stops a list at this number of rows for each type (ERROR_LIMIT and EXTENDED_ERROR_LIMIT in
# its drc_engine.cpp). A list of this length can be incomplete.
DRC_LIMIT = 199
DRC_LIMITS = {"clearance": 499, "unconnected_items": 499}
# The ERC messages about a pin without a connection or without a driver. The other messages of the ERC
# (most are about libraries) give a count only.
ERC_PIN_TYPES = ("pin_not_connected", "pin_not_driven")
MAX_KICAD_PROCESSES = 4
ERC_PIN = re.compile(r"^Symbol (\S+) (?:Hidden pin|Pin) (\S+) \[")

NOT_SHOWN = (
    "Impedance: the audit uses formulas and the stackup in the board file. It is not a field solution "
    "or a measurement.",
    "Thermal behaviour: the record has no temperature of a part, a track or a plane.",
    "Current and voltage drop: the record does not show that the copper can carry the load current.",
    "Crosstalk, timing and electromagnetic emission.",
    "The schematic: the record does not compare the board with it.",
    "Fabrication: the limits are those of a reference profile, not those of your manufacturer.",
    "Function: the record does not show that the circuit operates or that the parts are correct.",
)


class ReviewRecordError(Exception):
    """An input is missing, damaged, or not from this run."""


def _read_json(path, what):
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError) as exc:
        raise ReviewRecordError(f"cannot read the {what} {os.path.basename(path)}: {exc}") from exc
    if not isinstance(data, dict):
        raise ReviewRecordError(f"the {what} {os.path.basename(path)} is not a JSON object")
    return data


def _order(row):
    return json.dumps(row, sort_keys=True)


def load_run(run_path):
    """The run file, after a check that each file of the run still has the hash it had."""
    run = _read_json(run_path, "run file")
    if run.get("schema_version") != kr.RUN_FILE_SCHEMA or not isinstance(run.get("files"), dict):
        raise ReviewRecordError(f"{os.path.basename(run_path)} is not a run file of this version of "
                                "kicad_roundtrip.py")
    folder = os.path.dirname(os.path.abspath(run_path))
    for name, digest in sorted(run["files"].items()):
        if kr.file_sha256(os.path.join(folder, name)) != digest:
            raise ReviewRecordError(f"{name} is missing or changed after the run. Route the board again")
    return run


def run_audit(router, board_path):
    """The board audit of `board_path` as a dict. Exit codes 2 and 3 also give a complete file."""
    with tempfile.TemporaryDirectory(prefix="hr_review_") as tmp:
        out = os.path.join(tmp, "audit.json")
        try:
            proc = kr.run_hidden([router, "--pcb-in", board_path, "--audit-board", "--audit-json", out],
                                 capture_output=True, text=True)
        except OSError as exc:
            raise ReviewRecordError(f"cannot run the audit: {exc}") from exc
        if proc.returncode not in (0, 2, 3) or not os.path.isfile(out):
            raise ReviewRecordError(f"the audit failed (exit {proc.returncode}): {(proc.stderr or '').strip()[-500:]}")
        return _read_json(out, "audit file")


# ---- Rules ----

def custom_rules(dru_path):
    """[{name, constraints, ignored}] for each rule of a .kicad_dru file; [] when there is none.
    kicad_roundtrip.custom_rule_floors reports a file that it cannot read."""
    try:
        with open(dru_path, encoding="utf-8") as f:
            tree = kr.sexpr_parse(f.read())
    except (OSError, ValueError, IndexError):
        return []
    rows = []
    for rule in tree:
        if not isinstance(rule, list) or len(rule) < 2 or rule[0] != "rule":
            continue
        parts = [c for c in rule[2:] if isinstance(c, list) and len(c) > 1]
        rows.append({"name": str(rule[1]),
                     "constraints": [str(c[1]) for c in parts if c[0] == "constraint"],
                     "ignored": ["severity", "ignore"] in [c[:2] for c in parts]})
    return rows


def rules_section(stem, run, audit):
    """The rules of the project beside `stem`: what the router used and what it did not use."""
    project = _read_json(stem + ".kicad_pro", "project") if os.path.isfile(stem + ".kicad_pro") else {}
    settings = (project.get("board") or {}).get("design_settings") or {}
    limits = settings.get("rules") or {}
    coverage = audit.get("rule_coverage") or {}
    nets = {c["name"]: c["matched_net_count"] for c in coverage.get("net_classes", [])}
    classes = {c.get("name", "?"): c for c in (project.get("net_settings") or {}).get("classes") or []}
    notes = []
    kr.project_rules(stem + ".kicad_pcb", notes)
    return {
        "used_by_router": list(run["rule_options"]),
        "net_classes": [{"name": name, "nets": nets.get(name),
                         "clearance_mm": classes.get(name, {}).get("clearance"),
                         "track_width_mm": classes.get(name, {}).get("track_width"),
                         "via_diameter_mm": classes.get(name, {}).get("via_diameter"),
                         "via_drill_mm": classes.get(name, {}).get("via_drill")}
                        for name in sorted(set(nets) | set(classes))],
        "board_limits": [{"name": k, "value": limits[k], "router_option": PROJECT_OPTIONS.get(k)}
                         for k in sorted(limits) if isinstance(limits[k], (int, float, bool))],
        "custom_rules": custom_rules(stem + ".kicad_dru"),
        "not_supported": sorted(notes),
        "without_effect": sorted(({k: str(d.get(k, "")) for k in ("code", "severity", "object", "message")}
                                  for d in coverage.get("diagnostics", [])), key=_order),
    }, (settings.get("rule_severities") or {}).get("unconnected_items", "error") == "error"


# ---- DRC ----

def _violation(v):
    return {"type": str(v.get("type", "")), "severity": str(v.get("severity", "")),
            "description": str(v.get("description", "")),
            "items": sorted(({"description": str(i.get("description", "")),
                              "x_mm": (i.get("pos") or {}).get("x"), "y_mm": (i.get("pos") or {}).get("y")}
                             for i in v.get("items", [])), key=_order)}


def drc_difference(before, after):
    """KiCad's violations in the output and not in the input, and the reverse. The identity is that
    of the benchmark (kicad_roundtrip.violation_signature)."""
    for data in (before, after):
        if data.get("coordinate_units") != "mm":
            raise ReviewRecordError("the DRC report is not in millimetres")
    if before.get("kicad_version") != after.get("kicad_version"):
        raise ReviewRecordError("different KiCad versions made the two DRC reports")

    def only_in(a, b):
        left = Counter(kr.violation_signature(v) for v in b["violations"])
        rows = []
        for v in a["violations"]:
            signature = kr.violation_signature(v)
            if left[signature] > 0:
                left[signature] -= 1
            else:
                rows.append(_violation(v))
        return sorted(rows, key=_order)

    def totals(data):
        types = Counter(str(v.get("type", "")) for v in data["violations"])
        return {"violations": len(data["violations"]), "types": dict(sorted(types.items())),
                "types_at_limit": sorted(t for t, n in types.items() if n >= DRC_LIMITS.get(t, DRC_LIMIT))}

    new = only_in(after, before)
    return {
        "severities": sorted(after.get("included_severities", [])),
        "checks_off": sorted(({"key": str(c.get("key", "")), "description": str(c.get("description", ""))}
                              for c in after.get("ignored_checks", [])), key=_order),
        "input": totals(before), "output": totals(after),
        "new": new, "removed": only_in(before, after),
        "unchanged": len(after["violations"]) - len(new),
    }


# ---- Pins without a connection ----

def run_erc(board_path):
    """The ERC of the schematic next to `board_path`. KiCad gives no error for a sheet that it cannot
    find or cannot load below the first sheet. So this function examines the list of the sheets, and
    then runs the ERC on each sheet file alone, where KiCad gives an exit code."""
    erc = {"status": "not run", "reason": "", "kicad": None, "sheets": [], "messages": None, "types": {},
           "checks_off": [], "errors": []}
    info = noswig.inspect_schematic_schema(board_path)
    lost = info["missing_sheets"] + info["outside_sheets"]
    if not info["present"]:
        erc["reason"] = "the run has no schematic, because none was next to the board or it was not readable"
    elif info["refusal_code"]:
        erc["reason"] = info["detail"]
    elif lost:
        erc["reason"] = "the run does not have these sheets: " + ", ".join(sorted(lost))
    if erc["reason"]:
        return erc
    folder = os.path.dirname(board_path)
    names = [s["file"] for s in info["sheets"]]  # The first one is the root. Its report has all sheets.
    erc["sheets"] = [{"name": name, "sha256": kr.file_sha256(os.path.join(folder, name))} for name in sorted(names)]
    with tempfile.TemporaryDirectory(prefix="hr_erc_") as tmp:
        reports = [os.path.join(tmp, f"{i}.json") for i in range(len(names))]

        def check(name, out):
            # --severity-all also gives the messages that the designer excluded.
            return kr.run_hidden(["kicad-cli", "sch", "erc", "--format", "json", "--units", "mm", "--severity-error",
                                  "--severity-warning", "--output", out, os.path.join(folder, name)],
                                 capture_output=True, text=True)

        try:
            with ThreadPoolExecutor(MAX_KICAD_PROCESSES) as pool:
                done = list(pool.map(check, names, reports))
        except OSError as exc:
            erc["reason"] = f"cannot run kicad-cli: {exc.strerror}"
            return erc
        refused = [f"{name} (exit {proc.returncode}): " + vr._sanitize_text((proc.stderr or "").strip()[-300:])
                   for name, out, proc in zip(names, reports, done) if proc.returncode != 0 or not os.path.isfile(out)]
        if refused:
            erc["reason"] = "kicad-cli failed for " + "; ".join(sorted(refused))
            return erc
        data = _read_json(reports[0], "ERC report")
    messages = [(str(sheet.get("path", "")), v) for sheet in data["sheets"] for v in sheet["violations"]
                if not v.get("excluded")]
    for sheet, v in messages:
        for item in v.get("items", []) if v["type"] in ERC_PIN_TYPES else []:
            text = str(item.get("description", ""))
            found = ERC_PIN.match(text)
            erc["errors"].append({"reference": found[1] if found else "", "pin": found[2] if found else "",
                                  "type": v["type"], "severity": str(v.get("severity", "")),
                                  "description": f"{v.get('description', '')}: {text}", "sheet": sheet})
    erc.update(status="complete", kicad=data.get("kicad_version"), messages=len(messages),
               types=dict(sorted(Counter(v["type"] for _, v in messages).items())),
               checks_off=sorted(c["key"] for c in data.get("ignored_checks", []) if c.get("key") in ERC_PIN_TYPES))
    erc["errors"].sort(key=_order)
    return erc


def open_pin_rows(audit, errors):
    """One row for each pin that the board audit or the ERC names. The part and the pin number join them."""
    section = audit.get("open_pins") or {}
    rows = []

    def add(reference, pin, **values):
        rows.append(dict({"reference": reference, "pin": pin, "pin_name": None, "pin_type": None, "board": None,
                          "x_mm": None, "y_mm": None, "erc": []}, **values))
        return rows[-1:]

    for f in (section.get("findings") or []) + (section.get("notes") or []):
        add(f["reference"], f["pad_name"], pin_name=f["pin_function"], pin_type=f["pin_type"], board=f["code"],
            x_mm=f["position_mm"][0], y_mm=f["position_mm"][1])
    for e in errors:
        # Two parts can share a reference. The ERC does not say which part it means, so each row gets the error.
        same = [r for r in rows if (r["reference"], r["pin"]) == (e["reference"], e["pin"])]
        for row in same or add(e["reference"], e["pin"]):
            row["erc"].append({k: e[k] for k in ("type", "severity", "description", "sheet")})
    rank = {"pin.open_input": 0, None: 1}
    return sorted(rows, key=lambda r: (rank.get(r["board"], 2), r["reference"], r["pin"], _order(r)))


# ---- Nets ----

def net_rows(board, after, route, kicad_checks_opens):
    """One row for each net that has a pad. `after` is the DRC report of the output. KiCad decides
    if a net is open; the router's own count is given beside it. A net that KiCad's list does not
    name is "not checked" if KiCad could have cut the list."""
    order = {layer: i for i, layer in enumerate(board.copper_layers)}
    rows = {}
    for pad in board.pads:
        if pad.net:
            row = rows.setdefault(kr.plain_net_name(pad.net), {
                "status": "", "pads": 0, "kicad_open": None, "router_missing": 0,
                "tracks": 0, "track_mm": 0.0, "vias": 0, "layers": set(), "reasons": []})
            row["pads"] += 1
    for item in board.segments + board.arcs:
        row = rows.get(kr.plain_net_name(item.net))
        if row is None:
            continue
        points = item.pts if hasattr(item, "pts") else [(item.x1, item.y1), (item.x2, item.y2)]
        row["tracks"] += 1
        row["track_mm"] += sum(math.dist(p, q) for p, q in zip(points, points[1:]))
        row["layers"].add(item.layer)
    for via in board.vias:
        row = rows.get(kr.plain_net_name(via.net))
        if row is not None:
            row["vias"] += 1
    if kicad_checks_opens:
        listed = after.get("unconnected_items", [])
        counts = kr.open_nets(listed)
        absent = 0 if len(listed) < DRC_LIMITS["unconnected_items"] else None
        for name, row in rows.items():
            row["kicad_open"] = counts.get(name, absent)
    for detail in route.get("unrouted_details", []):
        row = rows.get(kr.plain_net_name(detail["net"]))
        if row is not None:
            row["router_missing"] = detail["missing"]
            row["reasons"] = [vr._sanitize_text(r) for r in detail["reasons"]]
    for row in rows.values():
        if row["pads"] < 2:
            row["status"] = "one pad"
        elif row["kicad_open"] or row["router_missing"]:
            row["status"] = "open"
        else:
            row["status"] = "not checked" if row["kicad_open"] is None else "connected"
        row["track_mm"] = round(row["track_mm"], 3)
        row["layers"] = sorted(row["layers"], key=lambda layer: (order.get(layer, len(order)), layer))
    return [dict(net=name, **rows[name]) for name in sorted(rows)]


# ---- Audits ----

def _facts(section, prefix=""):
    """The single values of an audit section, with a dotted name for a nested one."""
    out = {}
    for key, value in section.items():
        if isinstance(value, dict):
            out.update(_facts(value, prefix + key + "."))
        elif not isinstance(value, list):
            out[prefix + key] = value
    return out


def _lists(section, skip=(), prefix=""):
    """The length of each list in an audit section that is not empty, with a dotted name."""
    out = {}
    for key, value in section.items():
        if isinstance(value, dict):
            out.update(_lists(value, prefix=prefix + key + "."))
        elif isinstance(value, list) and value and key not in skip:
            out[prefix + key] = len(value)
    return out


def audit_rows(audit):
    """One row for each audit in the audit file. A section that this tool does not know is kept
    whole in `data`, so that a new audit is never lost."""
    rows = []
    for key in sorted(set(audit) - NOT_AUDITS):
        section = audit[key]
        title, lists = AUDITS.get(key, (key, ()))
        row = {"key": key, "title": title, "facts": {}, "not_checked": [], "finding_count": None,
               "findings": [], "other_lists": {}, "data": None}
        if key not in AUDITS or not isinstance(section, dict):
            row["data"] = section
        else:
            row["facts"] = _facts(section)
            row["not_checked"] = sorted(
                k for k, v in row["facts"].items()
                if (k == "status" or k.startswith("check_")) and str(v).lower() not in FINISHED)
            row["findings"] = [dict(f, list=name) if isinstance(f, dict) else {"list": name, "value": f}
                               for name in lists for f in section.get(name) or []]
            row["finding_count"] = len(row["findings"])
            row["other_lists"] = _lists(section, lists)
        rows.append(row)
    return rows


def not_shown(audit, drc, kicad_checks_opens, erc):
    """What a reader must not conclude from the record: the fixed limits, then those of this board."""
    rows = list(NOT_SHOWN)
    if drc["severities"] == ["error"]:
        rows.append("KiCad warnings: the DRC reports have errors only.")
    rows += [f"KiCad check that is off in the project: {c['description'] or c['key']}." for c in drc["checks_off"]]
    rows += [f"The full DRC difference for {name}: KiCad stops its list at {DRC_LIMITS.get(name, DRC_LIMIT)}."
             for name in sorted(set(drc["input"]["types_at_limit"]) | set(drc["output"]["types_at_limit"]))]
    if not kicad_checks_opens:
        rows.append("The nets that KiCad finds open: the project does not report them as errors.")
    rows += [f"Audit check that did not run: {name}." for name in sorted((audit.get("verdict") or {}).get(
        "checks_not_run", []))]
    if erc["status"] != "complete":
        rows.append(f"The electrical rules check (ERC) of the schematic did not run: {erc['reason']}.")
    rows += [f"KiCad check that is off in the schematic: {name}." for name in erc["checks_off"]]
    if "finding_order" not in audit:
        rows.append("The order of the findings: the audit file does not have it. Make the audit file again with "
                    "this version of HyperRoute.")
    obligations = (audit.get("finding_witnesses") or {}).get("electrical_intent_obligations", [])
    rows += sorted({o["message"] for o in obligations if o.get("status") == "unassessed"})
    return rows


# ---- The record ----

def build_record(run_path, *, router=None, audit_path=None):
    """The record as a dict. Give `router`, the program that routed the board, or `audit_path`, an
    audit file of the routed board."""
    run = load_run(run_path)
    name = run["board"]
    folder = os.path.dirname(os.path.abspath(run_path))
    stem = os.path.join(folder, name)

    def entry(filename):
        digest = run["files"].get(filename)
        return {"name": filename, "sha256": digest} if digest else None

    files = {"source_board": run["source"], "input_board": entry(name + ".kicad_pcb"),
             "project": entry(name + ".kicad_pro"), "custom_rules": entry(name + ".kicad_dru"),
             "session": entry(name + ".ses"), "output_board": entry(name + ".routed.kicad_pcb")}
    needed = [name + ext for ext in (".kicad_pcb", ".ses", ".routed.kicad_pcb", ".unrouted.drc.json",
                                     ".routed.drc.json")]
    absent = [f for f in needed if f not in run["files"]]
    if absent:
        raise ReviewRecordError("the run file does not have " + ", ".join(absent))

    if audit_path:
        audit = _read_json(audit_path, "audit file")
    else:
        if kr.router_sha256(router) != run["router_sha256"]:
            raise ReviewRecordError("--router is not the program that routed this board. Route the board again")
        audit = run_audit(router, stem + ".routed.kicad_pcb")
    if audit.get("input_board_sha256") != files["output_board"]["sha256"]:
        raise ReviewRecordError("the audit file is not of this routed board")

    before = vr.load_drc_json_file(stem + ".unrouted.drc.json")
    after = vr.load_drc_json_file(stem + ".routed.drc.json")
    for data in (before, after):
        data.setdefault("violations", [])
    route = _read_json(stem + ".route.json", "router report") if name + ".route.json" in run["files"] else {}
    board = vr.parse_kicad_pcb_file(stem + ".routed.kicad_pcb")

    rules, kicad_checks_opens = rules_section(stem, run, audit)
    drc = drc_difference(before, after)
    erc = run_erc(kr.schematic_copy(folder, name))
    errors = erc.pop("errors")
    nets = net_rows(board, after, route, kicad_checks_opens)
    verdict = audit.get("verdict") or {}
    score = run["score"]
    status = Counter(row["status"] for row in nets)
    return {
        "schema": SCHEMA_NAME,
        "schema_version": SCHEMA_VERSION,
        "board": name,
        "versions": {"hyperroute": (audit.get("report_meta") or {}).get("checker_versions", {}).get("hyperroute"),
                     "router_sha256": run["router_sha256"], "kicad": after.get("kicad_version")},
        "files": files,
        "options": {"router": run["router_options"], "files": run["option_files"],
                    "zones_filled_for_input_drc": run["refill_baseline"],
                    "zones_filled_for_output_drc": run["refill_routed"]},
        "rules": rules,
        "result": {
            "router_exit": run["router_exit"], "timed_out": run["timed_out"],
            "router_connections": route.get("connections"), "router_connected": route.get("connections_routed"),
            "kicad_connections": score["connections"], "kicad_connected": score["routed"],
            "kicad_open": score["unconnected"], "kicad_off_board": score["off_board"],
            "nets": {key: status[key] for key in ("connected", "open", "one pad", "not checked")},
            "off_board_pads": route.get("off_board_pads", []),
            "router_notes": [vr._sanitize_text(n) for n in route.get("notes", [])],
        },
        "nets": nets,
        "drc": drc,
        "finding_order": audit.get("finding_order"),
        "open_pins": {"erc": erc, "pins": open_pin_rows(audit, errors)},
        "stackup": {"copper_layers": list(board.copper_layers),
                    "impedance_inputs": [{"layer": s.get("layer"), "topology": s.get("topology"),
                                          "ready": s.get("stackup_ready"), "missing": s.get("missing_fields", []),
                                          "refusal": s.get("refusal_reason")}
                                         for s in audit.get("stackup_impedances", [])]},
        "audit": {"source": "file" if audit_path else "router of this run",
                  "verdict": verdict.get("verdict"), "reasons": verdict.get("reasons", []),
                  "unverified_pad_shapes": audit.get("unverified_pad_shapes"), "sections": audit_rows(audit)},
        "not_shown": not_shown(audit, drc, kicad_checks_opens, erc),
        "reviewer": {"name": "", "date": "", "decision": "", "comments": ""},
    }


def record_json(record):
    return json.dumps(record, indent=2, sort_keys=True, ensure_ascii=False, allow_nan=False) + "\n"


# ---- The page ----

_STYLE = """
body{font:15px/1.5 system-ui,sans-serif;color:#1f2937;background:#fff;max-width:1100px;margin:2rem auto;padding:0 1rem}
h1{margin-bottom:0}h2{margin-top:2.2rem;border-bottom:1px solid #cbd5e1}
table{border-collapse:collapse;width:100%;margin:.6rem 0}
th,td{border:1px solid #cbd5e1;padding:.3rem .5rem;text-align:left;vertical-align:top;overflow-wrap:anywhere}
th,td{min-width:5.5rem}th:first-child,td:first-child{min-width:9rem}
th{background:#f1f5f9}code,pre{font:13px/1.45 ui-monospace,monospace;overflow-wrap:anywhere;white-space:pre-wrap}
.bad{color:#b91c1c;font-weight:600}.box td{height:2.4rem}.scroll{overflow-x:auto}
@media print{body{max-width:none;margin:0}details::details-content{content-visibility:visible;display:block}}
"""


def _text(value):
    if value is None:
        return "—"
    if isinstance(value, bool):
        return "yes" if value else "no"
    if isinstance(value, float):
        return vr._fmt(value, 4)
    if isinstance(value, (dict, list)):
        return json.dumps(value, sort_keys=True, ensure_ascii=False) if value else "—"
    return str(value)


def _table(head, rows, css=""):
    if not rows:
        return "<p>None.</p>"
    body = "".join("<tr>" + "".join(f"<td>{vr._esc(_text(c))}</td>" for c in row) + "</tr>\n" for row in rows)
    return (f'<div class="scroll"><table class="{css}"><thead><tr>'
            + "".join(f"<th>{vr._esc(h)}</th>" for h in head) + f"</tr></thead>\n<tbody>{body}</tbody></table></div>")


def _list(rows):
    return "<ul>" + "".join(f"<li>{vr._esc(r)}</li>" for r in rows) + "</ul>" if rows else "<p>None.</p>"


def _capped(head, rows):
    more = len(rows) - MAX_PAGE_FINDINGS
    note = f"<p>The JSON file has {more} more.</p>" if more > 0 else ""
    return _table(head, rows[:MAX_PAGE_FINDINGS]) + note


def _violation_rows(rows):
    return [(v["type"], v["description"],
             "; ".join(f"{i['description']} at ({_text(i['x_mm'])}, {_text(i['y_mm'])}) mm" for i in v["items"]))
            for v in rows]


def _value_and_units(value, units):
    return None if value is None else f"{_text(value)} {'' if units == 'ratio' else units}".rstrip()


def _order_html(order):
    """The findings by their effect on the circuit, in the order of the board audit."""
    title = "<h2>Findings in the order of their effect</h2>"
    if order is None:
        return title + "<p>The audit file does not have this order.</p>"
    parts = [title, "<p>The group does not change the severity, the verdict or the exit code. A row joins the findings "
             "that have one code and one object. To get a page with a picture of one row, give its number to "
             "<code>--finding-page</code>.</p>"]
    parts += [f"<p>{vr._esc(c['check'])}: {c['failed']} failed result(s) have no finding code and are not in this "
              "list.</p>" for c in order["without_code"]]
    for group in order["groups"]:
        rows = []
        for row in order["rows"]:
            if row["group"] != group["group"]:
                continue
            f = row["findings"][0]
            limit = _value_and_units(f["limit"], f["units"])
            rows.append((row["number"], row["object"], row["count"], f["message"],
                         _value_and_units(f["measured"], f["units"]), limit and f"{f['limit_kind']} {limit}",
                         f["position_mm"] and ", ".join(_text(v) for v in f["position_mm"]), row["code"], f["check"]))
        parts.append(f"<details{' open' if group is order['groups'][0] else ''}><summary>{vr._esc(group['title'])}: "
                     f"{group['findings']} finding(s) in {group['rows']} row(s)</summary>"
                     + _capped(("No.", "Object", "Findings", "First finding", "Measured", "Limit", "Position (mm)",
                                "Code", "Check"), rows) + "</details>")
    return "\n".join(parts)


def _open_pins_html(record):
    erc = record["open_pins"]["erc"]
    text = (f"The ERC of the schematic gives {erc['messages']} messages. The table has those about an open pin."
            if erc["status"] == "complete" else f"The ERC of the schematic did not run: {erc['reason']}.")
    return (f"<h2>Pins without a connection</h2><p>{vr._esc(text)}</p>"
            + _capped(("Part", "Pin", "Name", "Type", "Board audit", "ERC of the schematic", "X (mm)", "Y (mm)"),
                      [(r["reference"], r["pin"], r["pin_name"], r["pin_type"], r["board"],
                        "; ".join(f"{e['severity']}: {e['description']} (sheet {e['sheet']})" for e in r["erc"]) or None,
                        r["x_mm"], r["y_mm"]) for r in record["open_pins"]["pins"]]))


def _audit_html(section):
    title = vr._esc(section["title"])
    if section["finding_count"] is None:
        body = f"<pre>{vr._esc(json.dumps(section['data'], indent=1, sort_keys=True, ensure_ascii=False))}</pre>"
        return f"<details><summary>{title}: the program has no summary for this audit</summary>{body}</details>"
    summary = f"{title}: {section['finding_count']} finding(s)"
    if section["not_checked"]:
        summary += "; not complete: " + vr._esc(", ".join(section["not_checked"]))
    rows = [(f["list"], _text({k: v for k, v in f.items() if k != "list"})) for f in section["findings"]]
    return (f"<details><summary>{summary}</summary>"
            + _capped(("List", "Finding"), rows)
            + _table(("Name", "Value"), sorted(section["facts"].items()))
            + (_table(("Other list in the audit file", "Rows"), sorted(section["other_lists"].items()))
               if section["other_lists"] else "")
            + "</details>")


def record_html(record):
    """The page. It has no script and no link to another file."""
    result, drc, rules = record["result"], record["drc"], record["rules"]
    nets = sorted(record["nets"], key=lambda n: (n["status"] != "open", n["net"]))
    open_nets, new = result["nets"]["open"], len(drc["new"])
    file_labels = (("source_board", "Board you gave"), ("input_board", "Input: the copy that was routed"),
                   ("project", "Project rules"), ("custom_rules", "Custom rules"), ("session", "Session"),
                   ("output_board", "Output: the routed board"))
    parts = [
        f"<h1>Review record: {vr._esc(record['board'])}</h1>",
        "<p>A program made this page. It is not an approval. A person must complete the reviewer's fields.</p>",
        "<h2>Summary</h2>",
        f'<p class="{"bad" if open_nets else ""}">Nets that are open: {open_nets}.</p>',
        f'<p class="{"bad" if new else ""}">New DRC violations: {new}.</p>',
        _table(("Result", "Value"), [
            *((f"Findings: {g['title']}", g["findings"]) for g in (record["finding_order"] or {}).get("groups", [])),
            ("Nets connected", result["nets"]["connected"]), ("Nets not checked", result["nets"]["not checked"]),
            ("Nets with one pad", result["nets"]["one pad"]),
            ("Connections that KiCad counts", result["kicad_connections"]),
            ("Connected in KiCad", result["kicad_connected"]), ("Open in KiCad", result["kicad_open"]),
            ("Connections to pads off the board (not counted)", result["kicad_off_board"]),
            ("Connections in the router report", result["router_connections"]),
            ("Connected in the router report", result["router_connected"]),
            ("Router exit code", result["router_exit"]), ("Router stopped at the time limit", result["timed_out"]),
            ("Pads off the board", len(result["off_board_pads"])),
            ("Audit verdict", record["audit"]["verdict"]),
            ("Audit findings", sum(s["finding_count"] or 0 for s in record["audit"]["sections"])),
            ("Audit reasons", ", ".join(record["audit"]["reasons"]))]),
        "<h3>Pads off the board</h3>",
        _capped(("Net", "Pad", "Reason", "X (mm)", "Y (mm)"),
                [[p.get(k) for k in ("net", "pad", "why", "x_mm", "y_mm")] for p in result["off_board_pads"]]),
        f"<details><summary>Notes of the router: {len(result['router_notes'])}</summary>"
        + _list(result["router_notes"]) + "</details>",
        _order_html(record["finding_order"]),
        "<h2>Reviewer</h2>", "<p>The program never completes these fields.</p>",
        _table(("Field", "Completed by the reviewer"),
               [(k.capitalize(), record["reviewer"][k]) for k in ("name", "date", "decision", "comments")], "box"),
        "<h2>What this record does not show</h2>", _list(record["not_shown"]),
        "<h2>Files and versions</h2>",
        _table(("File", "Name", "SHA-256"),
               [(label, record["files"][k] and record["files"][k]["name"],
                 record["files"][k] and record["files"][k]["sha256"]) for k, label in file_labels]),
        "<p>The input copy has no tracks and no vias. It keeps the zones only if the run used "
        "<code>--keep-pours</code>.</p>",
        _table(("Program", "Value"), [("HyperRoute version", record["versions"]["hyperroute"]),
                                 ("SHA-256 of the router", record["versions"]["router_sha256"]),
                                 ("KiCad version", record["versions"]["kicad"])]),
        "<h2>Options</h2>", f"<pre>{vr._esc(' '.join(record['options']['router']) or 'Default options')}</pre>",
        _table(("Option file", "SHA-256"), [(f["name"], f["sha256"]) for f in record["options"]["files"]])
        if record["options"]["files"] else "",
        "<h2>Rules in use</h2>",
        f"<p>Limits given to the router:</p><pre>{vr._esc(' '.join(rules['used_by_router']) or 'None')}</pre>",
        _table(("Net class", "Nets", "Clearance (mm)", "Track (mm)", "Via (mm)", "Drill (mm)"),
               [(c["name"], c["nets"], c["clearance_mm"], c["track_width_mm"], c["via_diameter_mm"],
                 c["via_drill_mm"]) for c in rules["net_classes"]]),
        "<h3>Custom rules</h3>",
        _table(("Rule", "Constraints", "Ignored in KiCad"),
               [(r["name"], ", ".join(r["constraints"]), r["ignored"]) for r in rules["custom_rules"]]),
        "<h2>Rules not supported</h2>",
        "<p>The router did not apply these rules, or applied a different limit.</p>", _list(rules["not_supported"]),
        "<h3>Project limits that the router did not receive</h3>",
        _table(("Limit", "Value"), [(b["name"], b["value"]) for b in rules["board_limits"]
                                    if b["router_option"] is None]),
        "<h3>Rules that have no effect or a possible error</h3>",
        _table(("Code", "Object", "Message"), [(d["code"], d["object"], d["message"])
                                               for d in rules["without_effect"]]),
        "<h2>DRC difference against the input</h2>",
        f"<p>Input: {drc['input']['violations']}. Output: {drc['output']['violations']}. New: {new}. "
        f"Removed: {len(drc['removed'])}. Unchanged: {drc['unchanged']}.</p>",
        "<h3>New</h3>", _capped(("Type", "Description", "Items"), _violation_rows(drc["new"])),
        "<h3>Removed</h3>", _capped(("Type", "Description", "Items"), _violation_rows(drc["removed"])),
        _open_pins_html(record),
        "<h2>Stackup</h2>", f"<p>Copper layers: {vr._esc(', '.join(record['stackup']['copper_layers']))}.</p>",
        _table(("Layer", "Topology", "Data ready", "Missing data", "Reason"),
               [(s["layer"], s["topology"], s["ready"], s["missing"], s["refusal"])
                for s in record["stackup"]["impedance_inputs"]]),
        "<h2>Findings of each audit</h2>", *(_audit_html(s) for s in record["audit"]["sections"]),
        "<h2>Result for each net</h2>",
        _table(("Net", "Status", "Pads", "Open in KiCad", "Missing in the router report", "Tracks", "Length (mm)",
                "Vias", "Layers", "Reasons"),
               [(n["net"], n["status"], n["pads"], n["kicad_open"], n["router_missing"],
                 n["tracks"], n["track_mm"], n["vias"], ", ".join(n["layers"]), "; ".join(n["reasons"]))
                for n in nets]),
    ]
    return ('<!doctype html>\n<html lang="en"><head><meta charset="utf-8">'
            '<meta name="viewport" content="width=device-width, initial-scale=1">'
            f"<title>Review record: {vr._esc(record['board'])}</title><style>{_STYLE}</style></head>\n<body>\n"
            + "\n".join(p for p in parts if p) + "\n</body></html>\n")


def check_output(json_path, html_path):
    """Refuse to replace a file that is not a record, or a record that a person completed."""
    if not json_path.lower().endswith(".json") or not html_path.lower().endswith((".html", ".htm")):
        raise ReviewRecordError("--json must name a .json file and --html must name an .html file")
    if not os.path.exists(json_path):
        return
    old = _read_json(json_path, "existing file")
    if old.get("schema") != SCHEMA_NAME:
        raise ReviewRecordError(f"{os.path.basename(json_path)} is not a review record. The tool did not replace it")
    if any((old.get("reviewer") or {}).values()):
        raise ReviewRecordError(f"a reviewer completed {os.path.basename(json_path)}. Move it, or give another "
                                "name with --json")


def main(argv=None):
    parser = argparse.ArgumentParser(description="Write the review record of one routed board.")
    parser.add_argument("run_file", help="NAME.run.json from `kicad_roundtrip.py run`")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--router", help="the hyperroute program that routed the board; it runs the audit")
    source.add_argument("--audit-json", help="an audit file of the routed board, for an audit with more options")
    parser.add_argument("--json", help="default: NAME.review.json beside the run file")
    parser.add_argument("--html", help="default: NAME.review.html beside the run file")
    args = parser.parse_args(argv)
    try:
        base = args.run_file[:-len(".run.json")] if args.run_file.endswith(".run.json") else args.run_file
        json_path, html_path = args.json or base + ".review.json", args.html or base + ".review.html"
        check_output(json_path, html_path)
        record = build_record(args.run_file, router=args.router, audit_path=args.audit_json)
        for path, text in ((json_path, record_json(record)), (html_path, record_html(record))):
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
    except (ReviewRecordError, vr.VisualReportError, OSError) as exc:
        print(f"review_record.py: error: {exc}", file=sys.stderr)
        return 1
    print(json.dumps({"board": record["board"], "nets_open": record["result"]["nets"]["open"],
                      "new_drc": len(record["drc"]["new"]),
                      "findings": sum(s["finding_count"] or 0 for s in record["audit"]["sections"]),
                      "json": json_path, "html": html_path}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
