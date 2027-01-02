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
      [--baseline-project BASE.kicad_pro|BASE.run.json] [--baseline-custom-rules BASE.kicad_dru]
      [--baseline-audit-json BASE_AUDIT.json] [--rule-approvals APPROVALS.json]
      [--compare-zone-fill-drc]
      [--review-anchors] [--review-notes NOTES.json [--baseline-review BASE.review.json]]
      [--json OUT/BOARD.review.json] [--html OUT/BOARD.review.html]
  python3 tools/review_record.py OUT/BOARD.run.json --audit-json AUDIT.json

The schema of the JSON file is `tools/review_record.schema.json`. `docs/USER_GUIDE.md` explains
each field. Only the comparison of copper after two refills needs `pcbnew`.
"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import math
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import interface_diff  # noqa: E402
import gerber_freshness  # noqa: E402
import kicad_noswig as noswig  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import review_anchors  # noqa: E402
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
    "connector_mating": ("Connector mating access", ("findings",)),
    "assembly_variant": ("Assembly variant", ("findings",)),
    "decoupling_review": ("Decoupling capacitors", ("findings",)),
    "drill_aspect": ("Drill depth", ("findings",)),
    "emc_audit": ("EMC pre-compliance screening", ("findings",)),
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
    "xsignals": ("Named xSignals", ("findings",)),
}
# Parts of the audit file that are not an audit of the board, or that the record gives elsewhere.
NOT_AUDITS = {
    "board_name", "drc_counts", "drc_violations", "finding_order", "finding_witnesses", "gate_history",
    "input_board_sha256", "rule_waivers",
    "output_board_sha256", "pcb_modified", "read_only", "report_meta", "rule_coverage",
    "schema_version", "stackup_impedances", "teardrops", "unverified_pad_shapes", "verdict",
}
FINISHED = {"clean", "complete", "fail", "failed", "ok", "pass", "passed"}
# KiCad stops a list at this number of rows for each type (ERROR_LIMIT and EXTENDED_ERROR_LIMIT in
# its drc_engine.cpp). A list of this length can be incomplete. Shared with drc_physical_compare.
DRC_LIMIT = kr.DRC_TYPE_CAP
DRC_LIMITS = dict(kr.DRC_LIMITS)
# The ERC messages about a pin without a connection or without a driver. The other messages of the ERC
# (most are about libraries) give a count only.
ERC_PIN_TYPES = ("pin_not_connected", "pin_not_driven")
MAX_KICAD_PROCESSES = 4
ERC_PIN = re.compile(r"^Symbol (\S+) (?:Hidden pin|Pin) (\S+) \[")

SCHEMATIC_LIMIT = "The schematic: the record does not compare the board with it."
NOT_SHOWN = (
    "Impedance: the audit uses formulas and the stackup in the board file. It is not a field solution "
    "or a measurement.",
    "Thermal behaviour: the record has no temperature of a part, a track or a plane.",
    "Current and voltage drop: the record does not show that the copper can carry the load current.",
    "Crosstalk, timing and electromagnetic emission.",
    SCHEMATIC_LIMIT,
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
    kr.project_rules(stem + ".kicad_pcb", notes, for_routing=False)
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
        at_limit = [t for t, n in types.items() if n >= kr.drc_limit(t)]
        opens = data.get("unconnected_items")
        if isinstance(opens, list) and len(opens) >= kr.drc_limit("unconnected_items"):
            at_limit.append("unconnected_items")
        return {"violations": len(data["violations"]), "types": dict(sorted(types.items())),
                "types_at_limit": sorted(set(at_limit))}

    new = only_in(after, before)
    _, comparison = kr.drc_comparison({"unrouted_baseline": before, "drc": after})
    raw_sevs = after.get("included_severities")
    sevs = sorted(str(s) for s in raw_sevs) if isinstance(raw_sevs, list) else []
    return {
        "physical_verdict": comparison["new_physical_verdict"],
        "severities": sevs,
        "checks_off": sorted(({"key": str(c.get("key", "")), "description": str(c.get("description", ""))}
                              for c in (after.get("ignored_checks") or ())), key=_order),
        "input": totals(before), "output": totals(after),
        "new": new, "removed": only_in(before, after),
        "unchanged": len(after["violations"]) - len(new),
    }


def _refill_drc(data):
    """Compare the DRC items by type, text and position. Discard UUIDs and record order."""
    rows = []
    for field in ("violations", "unconnected_items"):
        for item in data[field]:
            rows.append(_order(dict(_violation(item), category=field, excluded=item.get("excluded", False))))
    return Counter(rows)


def _drc_location(row):
    """Keep the original KiCad text if an item has no net or layer."""
    items = row["items"]
    item = items[0] if items else {}
    text = item.get("description", "")
    net = re.search(r"\[([^]]+)\]", text)
    layer = re.search(r"\bon ((?:F|B|In\d+)\.Cu)\b", text)
    detail = " / ".join(i["description"] for i in items)
    return dict(kind="DRC", layer=layer[1] if layer else None, net=net[1] if net else None,
                x_nm=round(item["x_mm"] * 1e6) if item.get("x_mm") is not None else None,
                y_nm=round(item["y_mm"] * 1e6) if item.get("y_mm") is not None else None,
                object=f'{row["type"]} ({row["severity"]}) {row["description"]} {detail}'.strip())


def _refill_comparison(first_pcb, first_report, stage, run_one):
    result = {"status": "incomplete", "reason": "", "pass_1": None, "pass_2": None, "first_difference": None}
    number = 1

    def snapshot(pcb, data):
        if os.stat(pcb).st_mtime_ns == 0 or not os.path.getsize(pcb):
            raise ValueError("KiCad did not save the board")
        if (data.get("kicad_version") != "10.0.9" or data.get("coordinate_units") != "mm"
                or not all(isinstance(data.get(k), list) for k in ("violations", "unconnected_items"))):
            raise ValueError("invalid KiCad 10.0.9 DRC report")
        geometry = kr.zone_fill_snapshot(pcb)
        drc = _refill_drc(data)
        result[f"pass_{number}"] = {
            "copper_unions": len(geometry["copper"]),
            "teardrops": sum(p.OutlineCount() for p in geometry["teardrop outline"].values()),
            "pad_groups": len(geometry["pad group"]), "pad_contacts": len(geometry["pad contact"]),
            "violations": len(data["violations"]), "unconnected": len(data["unconnected_items"]),
        }
        return geometry, drc

    try:
        first, drc1 = snapshot(first_pcb, first_report)
        number = 2
        second_pcb, second_report = stage("second", first_pcb)
        proc = run_one(second_pcb, second_report, True)
        if proc.returncode:
            detail = (proc.stderr or proc.stdout or "").strip()[-300:]
            raise ValueError(f"kicad-cli failed (exit {proc.returncode}): {detail}")
        data = _read_json(second_report, "second refill DRC report")
        second, drc2 = snapshot(second_pcb, data)
        change = kr.first_fill_difference(first, second)
        if not change and drc1 != drc2:
            change = _drc_location(json.loads(min((drc1 - drc2) or (drc2 - drc1))))
        result.update(status="changed" if change else "stable", first_difference=change)
    except (OSError, ValueError, RuntimeError, ReviewRecordError, KeyError, TypeError, AttributeError) as exc:
        result["reason"] = vr._sanitize_text(f"pass {number}: {exc}")
    return result


def compare_zone_fill_drc(board_path, board, *, project_path=None, custom_rules_path=None,
                          severities=("error",), kicad_cli="kicad-cli"):
    """Compare KiCad DRC on saved zone fills against DRC after KiCad refills zones (plan item 414).

    Always runs on temporary copies so the input board and project files are never modified.
    """
    out = {
        "status": "not run",
        "reason": "",
        "kicad": None,
        "zones_present": bool(board.zones),
        "stale_fill_detected": None,
        "severities": [],
        "saved": None,
        "refilled": None,
        "saved_only": [],
        "refilled_only": [],
        "unchanged": 0,
        "saved_unconnected": None,
        "refilled_unconnected": None,
        "stability": None,
    }
    if not board.zones:
        out["status"] = "no_zones"
        out["reason"] = "the board has no copper zones"
        out["stale_fill_detected"] = False
        return out

    sev_flag = "--severity-all" if "warning" in severities else "--severity-error"
    with tempfile.TemporaryDirectory(prefix="hr_zone_drc_") as tmp:
        def stage(sub, source=board_path):
            sub_dir = os.path.join(tmp, sub)
            os.makedirs(sub_dir, exist_ok=True)
            dst_pcb = os.path.join(sub_dir, "board.kicad_pcb")
            shutil.copyfile(source, dst_pcb)
            if project_path and os.path.isfile(project_path):
                shutil.copyfile(project_path, os.path.join(sub_dir, "board.kicad_pro"))
            if custom_rules_path and os.path.isfile(custom_rules_path):
                shutil.copyfile(custom_rules_path, os.path.join(sub_dir, "board.kicad_dru"))
            return dst_pcb, os.path.join(sub_dir, f"{sub}.drc.json")

        saved_pcb, saved_json = stage("saved")
        refilled_pcb, refilled_json = stage("refilled")

        def run_one(pcb, report_path, refill):
            cmd = [kicad_cli, "pcb", "drc", "--format", "json", "--units", "mm", sev_flag,
                   "--output", report_path]
            if refill:
                # An unchanged time stamp also detects a silent failure to export an identical board.
                os.utime(pcb, (0, 0))
                cmd.extend(["--refill-zones", "--save-board"])
            cmd.append(pcb)
            return kr.run_hidden(cmd, capture_output=True, text=True)

        try:
            saved_proc = run_one(saved_pcb, saved_json, False)
            refilled_proc = run_one(refilled_pcb, refilled_json, True)
        except OSError as exc:
            out["reason"] = f"cannot run kicad-cli: {exc.strerror}"
            return out

        for label, proc, rpath in (("saved-fill", saved_proc, saved_json),
                                   ("refilled-zone", refilled_proc, refilled_json)):
            if proc.returncode != 0 or not os.path.isfile(rpath):
                detail = vr._sanitize_text((proc.stderr or proc.stdout or "").strip()[-300:])
                out["reason"] = f"kicad-cli {label} DRC failed (exit {proc.returncode}): {detail}"
                return out

        try:
            saved_data = _read_json(saved_json, "saved-fill DRC report")
            refilled_data = _read_json(refilled_json, "refilled-zone DRC report")
            out["stability"] = _refill_comparison(refilled_pcb, refilled_data, stage, run_one)
        except ReviewRecordError as exc:
            out["reason"] = vr._sanitize_text(str(exc))
            return out

    for data in (saved_data, refilled_data):
        if "violations" not in data:
            data.update(violations=[], incomplete=True)
        if "unconnected_items" not in data:
            data.update(unconnected_items=[], incomplete=True)

    diff = drc_difference(saved_data, refilled_data)
    saved_unconn = len(saved_data["unconnected_items"])
    refilled_unconn = len(refilled_data["unconnected_items"])
    stale = bool(diff["removed"] or diff["new"] or (saved_unconn != refilled_unconn))
    out.update(
        status="complete",
        reason="",
        kicad=refilled_data.get("kicad_version"),
        stale_fill_detected=stale,
        severities=diff["severities"],
        saved=diff["input"],
        refilled=diff["output"],
        saved_only=diff["removed"],
        refilled_only=diff["new"],
        unchanged=diff["unchanged"],
        saved_unconnected=saved_unconn,
        refilled_unconnected=refilled_unconn,
    )
    return out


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

    for f in (section.get("findings") or []) + (section.get("notes") or []) + (section.get("unnumbered") or []):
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


def _rule_waivers(section, document, board, folder):
    """Only keep an approval for one exact current target. DRC data stays independent."""
    if (not isinstance(section, dict) or type(section.get("schema_version")) is not int
            or section["schema_version"] != 1
            or not all(isinstance(section.get(k), list) for k in ("candidates", "active_waived", "stale_waiver"))):
        raise ReviewRecordError("Invalid rule waiver report")
    # Match the semantic identity from the review catalog. Never migrate an approval
    # to another UUID, even when a review note could follow a renamed part.
    stem = os.path.join(folder, os.path.splitext(document)[0])
    inputs = "".join(kr.file_sha256(stem + ext) or "-" for ext in (".kicad_pro", ".kicad_dru", ".kr_cset.json"))
    same_rules = hashlib.sha256(inputs.encode("ascii")).hexdigest() == section.get("source_digest")
    objects, _ = review_anchors._pcb(board, document)
    targets = {}
    for obj in objects:
        keys = ("view", "document", "kind", "net") if obj["kind"] == "net" else (
            "view", "document", "kind", "ref", "uuid")
        anchor = {k: obj[k] for k in keys}
        if obj["kind"] == "pad":
            anchor["pad"] = obj["pad"]
        key = _canonical_sha256(anchor)
        targets[key] = targets.get(key, 0) + 1
    current = {}
    for item in section["candidates"]:
        key = _canonical_sha256(item)
        current[key] = current.get(key, 0) + 1
    active, stale = [], []
    for group in ("stale_waiver", "active_waived"):
        for row in section[group]:
            if (not isinstance(row, dict) or not isinstance(row.get("anchor"), dict)
                    or not all(isinstance(row.get(k), str) and row[k].strip()
                               for k in ("code", "reviewer", "rationale"))):
                raise ReviewRecordError("Invalid rule waiver record")
            key = _canonical_sha256(dict(row, reviewer="", rationale=""))
            if (same_rules and group == "active_waived" and current.get(key) == 1
                    and targets.get(_canonical_sha256(row["anchor"])) == 1):
                active.append(row)
            else:
                stale.append(row)
    return dict(schema_version=1, active_waived=active, stale_waiver=stale)


def _waiver_html(section):
    if not section:
        return ""
    body = ["<p>Waivers do not change the audit verdict or the DRC results.</p>"]
    for key, title in (("active_waived", "Active waivers"), ("stale_waiver", "Stale waivers")):
        body.append(f"<h2>{title}</h2>")
        body.append(_table(("Code", "Target", "Reviewer", "Rationale"),
                           [(r["code"], r["anchor"], r["reviewer"], r["rationale"])
                            for r in section[key]]))
    return "".join(body)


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


def not_shown(audit, drc, kicad_checks_opens, erc, rule_changes=None, zone_fill_drc=None, parity=None):
    """What a reader must not conclude from the record: the fixed limits, then those of this board."""
    rows = list(NOT_SHOWN)
    if parity and parity["checked"]:
        rows.remove(SCHEMATIC_LIMIT)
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
    if rule_changes is not None:
        if rule_changes["status"] == "incomplete":
            rows.append("The design rule comparison is incomplete and is not an all-clear: "
                        + "; ".join(rule_changes["incomplete_reasons"]) + ".")
        if any(c["scope_status"] == "unresolved" for c in rule_changes["changes"]):
            rows.append("The affected nets of one or more design rule changes are unresolved.")
        app = rule_changes["approval_summary"]
        if app["missing"] or app["stale"] or app["incomplete"] or app["rejected"] or app["unmatched_stale_approvals"]:
            rows.append("One or more design rule changes lack a current human approval tied to the exact change "
                        "and input hashes. Approval of the board alone does not approve a rule change.")
    if zone_fill_drc is not None:
        if zone_fill_drc["status"] == "not run":
            rows.append("The saved-fill versus refilled-zone DRC comparison did not run: "
                        + zone_fill_drc["reason"] + ".")
        elif zone_fill_drc["stale_fill_detected"]:
            rows.append("Saved zone fills disagree with refilled-zone DRC. Refill zones in KiCad before release.")
        stability = zone_fill_drc.get("stability")
        if stability and stability["status"] == "incomplete":
            rows.append("The second refill check is incomplete. " + stability["reason"])
        elif stability and stability["status"] == "changed":
            rows.append("The second refill changed the copper, the connections or the DRC results.")
    return rows


# ---- Design rule comparison (plan item 398) ----

NET_CLASS_RULE_FIELDS = (
    "clearance", "track_width", "via_diameter", "via_drill",
    "microvia_diameter", "microvia_drill",
    "diff_pair_width", "diff_pair_gap", "diff_pair_via_gap",
    "priority", "tuning_profile",
)

# The 34 KiCad 10 custom rule constraint types (from src/kicad_rule_support.cpp).
KICAD_RULE_TYPES = {
    "annular_width", "assertion", "bridged_mask", "clearance", "connection_width",
    "courtyard_clearance", "creepage", "diff_pair_gap", "diff_pair_uncoupled",
    "disallow", "edge_clearance", "hole_clearance", "hole_size", "hole_to_hole",
    "length", "min_resolved_spokes", "physical_clearance", "physical_hole_clearance",
    "silk_clearance", "skew", "solder_mask_expansion", "solder_mask_sliver",
    "solder_paste_abs_margin", "solder_paste_rel_margin", "text_height",
    "text_thickness", "thermal_relief_gap", "thermal_spoke_width", "track_angle",
    "track_segment_length", "track_width", "via_count", "via_dangling",
    "via_diameter", "zone_connection",
}
HYPERROUTE_ONLY_RULE_TYPES = {"via_drill", "via_span", "uncoupled_length"}
KICAD_DISALLOW_ITEMS = {
    "track", "via", "through_via", "micro_via", "blind_via", "buried_via",
    "pad", "zone", "text", "graphic", "hole", "footprint",
}
KICAD_VALID_SEVERITIES = {"error", "warning", "ignore", "exclusion"}
KICAD_ZONE_CONNECTIONS = {"solid", "thermal_reliefs", "none"}

# KiCad standard layer names and display aliases (matches kicad_layer_names in src/kicad_rule_support.cpp).
_BASE_KICAD_LAYERS = [
    ("F.Cu", ""), ("B.Cu", ""),
    ("F.Adhes", "F.Adhesive"), ("B.Adhes", "B.Adhesive"),
    ("F.Paste", ""), ("B.Paste", ""),
    ("F.SilkS", "F.Silkscreen"), ("B.SilkS", "B.Silkscreen"),
    ("F.Mask", ""), ("B.Mask", ""),
    ("Dwgs.User", "User.Drawings"), ("Cmts.User", "User.Comments"),
    ("Eco1.User", "User.Eco1"), ("Eco2.User", "User.Eco2"),
    ("Edge.Cuts", ""), ("Margin", ""),
    ("F.CrtYd", "F.Courtyard"), ("B.CrtYd", "B.Courtyard"),
    ("F.Fab", ""), ("B.Fab", ""), ("Rescue", ""),
    *((f"In{i}.Cu", "") for i in range(1, 63)),
    *((f"User.{i}", "") for i in range(1, 46)),
]

# KiCad DRC checks whose scope covers electrical nets on the board.
NET_DRC_CHECKS = {
    "annular_width", "clearance", "connection_width", "copper_edge_clearance",
    "copper_sliver", "creepage", "diff_pair_gap_out_of_range",
    "diff_pair_uncoupled_length_too_long", "drill_out_of_range", "hole_clearance",
    "hole_near_hole", "hole_to_hole", "isolated_copper", "item_on_disabled_layer",
    "items_not_allowed", "length_out_of_range", "microvia_drill_out_of_range",
    "net_conflict", "shorting_items", "skew_out_of_range", "solder_mask_bridge",
    "starved_thermal", "through_hole_pad_without_hole", "too_many_vias",
    "track_angle", "track_dangling", "track_not_centered_on_via",
    "track_on_post_machined_layer", "track_segment_length", "track_width",
    "tracks_crossing", "unconnected_items", "via_dangling",
    "zone_has_empty_net", "zones_intersect",
}

DEFAULT_DRC_SEVERITIES = {
    "clearance": "error", "shorting_items": "error", "unconnected_items": "error",
    "track_width": "error", "copper_edge_clearance": "error", "hole_clearance": "error",
    "hole_to_hole": "error", "drill_out_of_range": "error", "items_not_allowed": "error",
    "creepage": "error", "diff_pair_gap_out_of_range": "error", "length_out_of_range": "error",
    "skew_out_of_range": "error", "tracks_crossing": "error", "zones_intersect": "error",
}

_TIME_UNITS_PS = {"ps": 1.0, "ns": 1000.0, "us": 1e6, "fs": 0.001}
_SEVERITY_RANK = {"ignore": 0, "exclusion": 0, "warning": 1, "error": 2}
_UUID_RE = re.compile(r"^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$")

_GEOMETRIC_OR_ITEM_ATTRS = {
    "type", "pad_type", "reference", "footprint", "value", "layer_count",
    "width", "thickness", "drill", "hole_size", "locked", "orientation",
    "position_x", "position_y", "componentclass",
}
_GEOMETRIC_OR_ITEM_FUNCS = {
    "insidearea", "intersectsarea", "insidecourtyard", "intersectscourtyard",
    "insidefrontcourtyard", "insidebackcourtyard", "isplated", "isblindburiedvia",
    "ismicrovia", "existsonlayer", "incomponentclass", "memberof",
    "memberofsheet", "memberofgroup", "memberoffootprint", "hasproperty",
}
_UNSUPPORTED_FUNCS = {"fromto", "hascomponentclass"}


def _norm_num(value):
    if isinstance(value, bool):
        return value
    if isinstance(value, (int, float)):
        if not math.isfinite(value):
            raise ReviewRecordError(f"non-finite numeric value: {value!r}")
        v = round(float(value), 9)
        return 0.0 if v == 0.0 else v
    return value


def _glob_match(pattern, text, case_sensitive=False):
    """Wildcard match (* and ?) matching kr::glob_match."""
    p = pattern if case_sensitive else pattern.lower()
    t = text if case_sensitive else text.lower()
    pi = ti = 0
    star = -1
    mark = 0
    while ti < len(t):
        if pi < len(p) and p[pi] != "*" and (p[pi] == "?" or p[pi] == t[ti]):
            pi += 1
            ti += 1
        elif pi < len(p) and p[pi] == "*":
            star = pi
            pi += 1
            mark = ti
        elif star != -1:
            pi = star + 1
            mark += 1
            ti = mark
        else:
            return False
    while pi < len(p) and p[pi] == "*":
        pi += 1
    return pi == len(p)


def _class_matches(pattern, class_name):
    if _glob_match(pattern, class_name, False):
        return True
    return any(_glob_match(pattern, part.strip(), False) for part in class_name.split(",") if part.strip())


def _canonical_sha256(obj):
    raw = json.dumps(obj, sort_keys=True, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(raw).hexdigest()


def _parse_dru_time_ps(text):
    m = re.fullmatch(r"\s*([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)\s*(ps|ns|us|fs)\s*", text, re.I)
    if not m:
        return None
    val = float(m.group(1)) * _TIME_UNITS_PS[m.group(2).lower()]
    return val if math.isfinite(val) and val >= 0.0 else None


def _parse_dru_angle_deg(text):
    m = re.fullmatch(r"\s*([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)\s*(deg|rad)?\s*", text, re.I)
    if not m:
        return None
    val = float(m.group(1))
    if (m.group(2) or "deg").lower() == "rad":
        val = math.degrees(val)
    return _norm_num(val) if math.isfinite(val) and val >= 0.0 else None


def _parse_dru_percent(text):
    m = re.fullmatch(r"\s*([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)\s*%\s*", text)
    if not m:
        return None
    val = float(m.group(1))
    return _norm_num(val) if math.isfinite(val) else None


def _parse_dru_int(text):
    m = re.fullmatch(r"\s*([0-9]+)\s*", text)
    return int(m.group(1)) if m else None


class _SExprList(list):
    """A parsed s-expression list with its 1-based start line."""
    def __init__(self, line):
        super().__init__()
        self.line = line


def _parse_dru_sexpr(text):
    """Parse KiCad .kicad_dru s-expressions with 1-based line numbers and QuotedAtom preservation."""
    stack = []
    cur = _SExprList(1)
    i = 0
    n = len(text)
    line = 1
    while i < n:
        c = text[i]
        if c == "\n":
            line += 1
            i += 1
        elif c in " \t\r":
            i += 1
        elif c == "#":
            nl = text.find("\n", i)
            i = n if nl == -1 else nl
        elif c == "(":
            stack.append(cur)
            cur = _SExprList(line)
            i += 1
        elif c == ")":
            if not stack:
                raise ValueError(f"line {line}: unexpected ')'")
            done = cur
            cur = stack.pop()
            cur.append(done)
            i += 1
        elif c == '"':
            start_line = line
            i += 1
            chars = []
            closed = False
            while i < n:
                ch = text[i]
                if ch == "\\" and i + 1 < n:
                    nxt = text[i + 1]
                    chars.append({"n": "\n", "r": "\r", "t": "\t", '"': '"', "\\": "\\"}.get(nxt, nxt))
                    if nxt == "\n":
                        line += 1
                    i += 2
                elif ch == '"':
                    i += 1
                    closed = True
                    break
                else:
                    if ch == "\n":
                        line += 1
                    chars.append(ch)
                    i += 1
            if not closed:
                raise ValueError(f"line {start_line}: unterminated string literal")
            cur.append(kr.QuotedAtom("".join(chars)))
        else:
            j = i
            while j < n and text[j] not in ' \t\r\n()"#':
                j += 1
            cur.append(text[i:j])
            i = j
    if stack:
        raise ValueError(f"line {cur.line}: unclosed '('")
    return cur


# ---- Condition parser and Kleene 3-valued evaluator ----

_COND_TOKEN_RE = re.compile(
    r"\s*(?:"
    r"(&&|\|\||==|!=|<=|>=|[()!,<>])"
    r"|'((?:[^'\\]|\\.)*)'"
    r'|"((?:[^"\\]|\\.)*)"'
    r"|([A-Za-z_][A-Za-z0-9_.]*)"
    r"|([0-9]+(?:\.[0-9]+)?[A-Za-z%]*)"
    r"|(\S))"
)


def _tokenize_condition(text):
    tokens = []
    pos = 0
    n = len(text)
    while pos < n:
        if text[pos].isspace():
            pos += 1
            continue
        m = _COND_TOKEN_RE.match(text, pos)
        if not m:
            return None, f"unexpected character at position {pos + 1}"
        pos = m.end()
        op, sq, dq, ident, num, bad = m.groups()
        if bad is not None:
            return None, f"unexpected token {bad!r}"
        if op is not None:
            tokens.append(("op", op))
        elif sq is not None:
            tokens.append(("str", sq.replace("\\'", "'").replace("\\\\", "\\")))
        elif dq is not None:
            tokens.append(("str", dq.replace('\\"', '"').replace("\\\\", "\\")))
        elif ident is not None:
            tokens.append(("ident", ident))
        else:
            tokens.append(("num", num))
    return tokens, ""


class _CondParser:
    def __init__(self, tokens):
        self.tokens = tokens
        self.pos = 0
        self.unsupported = []
        self.geometric = []
        self.uses_b = False
        self.net_selectors = []

    def peek(self):
        return self.tokens[self.pos] if self.pos < len(self.tokens) else None

    def take(self):
        tok = self.tokens[self.pos]
        self.pos += 1
        return tok

    def parse(self):
        if not self.tokens:
            return ("const", True)
        node = self._parse_or()
        if self.pos < len(self.tokens):
            raise ValueError(f"unexpected token {self.tokens[self.pos][1]!r}")
        return node

    def _parse_or(self):
        left = self._parse_and()
        while self.peek() == ("op", "||"):
            self.take()
            left = ("or", left, self._parse_and())
        return left

    def _parse_and(self):
        left = self._parse_unary()
        while self.peek() == ("op", "&&"):
            self.take()
            left = ("and", left, self._parse_unary())
        return left

    def _parse_unary(self):
        if self.peek() == ("op", "!"):
            self.take()
            return ("not", self._parse_unary())
        return self._parse_cmp()

    def _parse_cmp(self):
        left = self._parse_primary()
        tok = self.peek()
        if tok and tok[0] == "op" and tok[1] in ("==", "!=", "<", "<=", ">", ">="):
            op = self.take()[1]
            right = self._parse_primary()
            return self._make_cmp(op, left, right)
        return left

    def _parse_primary(self):
        tok = self.peek()
        if tok is None:
            raise ValueError("unexpected end of condition")
        if tok == ("op", "("):
            self.take()
            inner = self._parse_or()
            if self.peek() != ("op", ")"):
                raise ValueError("missing ')' in condition")
            self.take()
            return inner
        if tok[0] == "str":
            self.take()
            return ("str", tok[1])
        if tok[0] == "num":
            self.take()
            return ("num", tok[1])
        if tok[0] == "ident":
            name = self.take()[1]
            if self.peek() == ("op", "("):
                self.take()
                args = []
                if self.peek() != ("op", ")"):
                    while True:
                        args.append(self._parse_or())
                        if self.peek() == ("op", ","):
                            self.take()
                            continue
                        break
                if self.peek() != ("op", ")"):
                    raise ValueError(f"missing ')' after {name}(")
                self.take()
                return self._make_call(name, args)
            return self._make_ident(name)
        raise ValueError(f"unexpected token {tok[1]!r}")

    def _split_prefix(self, name):
        low = name.lower()
        if low.startswith("ab."):
            self.uses_b = True
            return "AB", name[3:], low[3:]
        if low.startswith("a."):
            return "A", name[2:], low[2:]
        if low.startswith("b."):
            self.uses_b = True
            return "B", name[2:], low[2:]
        return "", name, low

    def _make_ident(self, name):
        low = name.lower()
        if low == "true":
            return ("const", True)
        if low == "false":
            return ("const", False)
        if low == "l":
            self.unsupported.append("check-layer attribute 'L' is not evaluated")
            return ("ident", "", "L")
        side, attr, attr_low = self._split_prefix(name)
        if attr_low == "footprint":
            self.unsupported.append(f"invalid KiCad property '{name}'")
        elif attr_low not in ("netname", "netclass", "net", "layer"):
            if attr_low in _GEOMETRIC_OR_ITEM_ATTRS:
                self.geometric.append(name)
            else:
                self.unsupported.append(f"unsupported property '{name}'")
        return ("ident", side, attr_low)

    def _make_call(self, name, args):
        side, _, fn_low = self._split_prefix(name)
        str_args = [a[1] for a in args if isinstance(a, tuple) and a[0] == "str"]
        if fn_low == "hasnetclass" and side in ("A", "B") and len(str_args) == 1:
            self.net_selectors.append(("net_class", side, str_args[0]))
            return ("has_netclass", side, str_args[0])
        if fn_low in ("indiffpair", "iscoupleddiffpair") and side in ("A", "B", "AB"):
            pat = str_args[0] if str_args else "*"
            self.net_selectors.append(("diff_pair", side, pat))
            return ("diff_pair", side, pat)
        if fn_low in _UNSUPPORTED_FUNCS:
            self.unsupported.append(f"unsupported function '{name}()'")
            return ("unknown", "unsupported", name)
        if fn_low in _GEOMETRIC_OR_ITEM_FUNCS:
            self.geometric.append(f"{name}()")
            return ("unknown", "geometric", name)
        self.unsupported.append(f"unsupported function '{name}()'")
        return ("unknown", "unsupported", name)

    def _make_cmp(self, op, left, right):
        # Record net/class equality selectors.
        if op in ("==", "!="):
            for lhs, rhs in ((left, right), (right, left)):
                if lhs[0] == "ident" and rhs[0] == "str":
                    side, attr = lhs[1], lhs[2]
                    if side in ("A", "B") and attr == "netname":
                        self.net_selectors.append(("net_name", side, rhs[1]))
                    elif side in ("A", "B") and attr == "netclass":
                        self.net_selectors.append(("net_class", side, rhs[1]))
            if left[0] == "ident" and right[0] == "ident":
                if left[2] == "net" and right[2] == "net" and {left[1], right[1]} == {"A", "B"}:
                    self.uses_b = True
                    return ("net_cmp", op)
                if left[2] == "net" or right[2] == "net":
                    self.unsupported.append("A.Net/B.Net compared to non-net attribute")
            elif (left[0] == "ident" and left[2] == "net") or (right[0] == "ident" and right[2] == "net"):
                self.unsupported.append("A.Net/B.Net compared to literal value")
        return ("cmp", op, left, right)


def _parse_condition(text):
    raw = (text or "").strip()
    if not raw:
        return {"raw": "", "canonical": "", "ast": ("const", True), "parse_error": "",
                "unsupported": [], "geometric": [], "uses_b": False, "net_selectors": []}
    tokens, tok_err = _tokenize_condition(raw)
    if tok_err:
        return {"raw": raw, "canonical": raw, "ast": ("unknown", "unsupported", raw), "parse_error": tok_err,
                "unsupported": [f"condition syntax error: {tok_err}"], "geometric": [],
                "uses_b": False, "net_selectors": []}
    parser = _CondParser(tokens)
    try:
        ast = parser.parse()
    except ValueError as exc:
        return {"raw": raw, "canonical": raw, "ast": ("unknown", "unsupported", raw), "parse_error": str(exc),
                "unsupported": [f"condition syntax error: {exc}"], "geometric": [],
                "uses_b": parser.uses_b, "net_selectors": []}
    canonical = _canonical_ast(ast)
    return {
        "raw": raw,
        "canonical": canonical,
        "ast": ast,
        "parse_error": "",
        "unsupported": sorted(set(parser.unsupported)),
        "geometric": sorted(set(parser.geometric)),
        "uses_b": parser.uses_b,
        "net_selectors": parser.net_selectors,
    }


def _canonical_ast(node):
    kind = node[0]
    if kind == "const":
        return "true" if node[1] else "false"
    if kind == "str":
        return repr(node[1])
    if kind == "num":
        return node[1]
    if kind == "ident":
        return f"{node[1]}.{node[2]}" if node[1] else node[2]
    if kind == "not":
        return f"!({_canonical_ast(node[1])})"
    if kind in ("and", "or"):
        op = "&&" if kind == "and" else "||"
        return f"({_canonical_ast(node[1])} {op} {_canonical_ast(node[2])})"
    if kind == "cmp":
        return f"({_canonical_ast(node[2])} {node[1]} {_canonical_ast(node[3])})"
    if kind == "net_cmp":
        return f"(A.net {node[1]} B.net)"
    if kind == "has_netclass":
        return f"{node[1]}.hasNetclass({node[2]!r})"
    if kind == "diff_pair":
        return f"{node[1]}.inDiffPair({node[2]!r})"
    return f"unknown({node[2]})"


def _kleene_not(v):
    return None if v is None else (not v)


def _kleene_and(a, b):
    if a is False or b is False:
        return False
    if a is True and b is True:
        return True
    return None


def _kleene_or(a, b):
    if a is True or b is True:
        return True
    if a is False and b is False:
        return False
    return None


def _eval_condition_ast(node, env):
    """Evaluate a condition AST using Kleene 3-valued logic (True, False, None=Unknown)."""
    kind = node[0]
    if kind == "const":
        return node[1]
    if kind == "not":
        return _kleene_not(_eval_condition_ast(node[1], env))
    if kind == "and":
        return _kleene_and(_eval_condition_ast(node[1], env), _eval_condition_ast(node[2], env))
    if kind == "or":
        return _kleene_or(_eval_condition_ast(node[1], env), _eval_condition_ast(node[2], env))
    if kind == "net_cmp":
        na, nb = env["net_a"], env["net_b"]
        if na is None or nb is None:
            return None
        eq = (na == nb) if (na or nb) else True
        return eq if node[1] == "==" else (not eq)
    if kind == "has_netclass":
        classes = env["classes_a"] if node[1] == "A" else env["classes_b"]
        if classes is None:
            return None
        return any(_class_matches(node[2], c) for c in classes)
    if kind == "diff_pair":
        side, pat = node[1], node[2]
        if side == "AB":
            pa, pb = env["pair_a"], env["pair_b"]
            if pa is None or pb is None:
                return None
            if not pa or pa != pb:
                return False
            return pat in ("", "*") or _glob_match(pat, pa, False)
        pair = env["pair_a"] if side == "A" else env["pair_b"]
        net = env["net_a"] if side == "A" else env["net_b"]
        if pair is None:
            return None
        if not pair:
            return False
        return pat in ("", "*") or _glob_match(pat, pair, False) or _glob_match(pat, net or "", False)
    if kind == "cmp":
        op, left, right = node[1], node[2], node[3]
        if op not in ("==", "!="):
            return None
        for lhs, rhs in ((left, right), (right, left)):
            if lhs[0] == "ident" and rhs[0] == "str":
                side, attr = lhs[1], lhs[2]
                pat = rhs[1]
                if attr == "netname" and side in ("A", "B"):
                    net = env["net_a"] if side == "A" else env["net_b"]
                    if net is None:
                        return None
                    m = _glob_match(pat, net, False)
                    return m if op == "==" else (not m)
                if attr == "netclass" and side in ("A", "B"):
                    classes = env["classes_a"] if side == "A" else env["classes_b"]
                    if classes is None:
                        return None
                    m = any(_class_matches(pat, c) for c in classes)
                    return m if op == "==" else (not m)
                if attr == "layer" and side in ("A", "B"):
                    layer = env["layer"]
                    alias = env["layer_alias"]
                    if layer is None:
                        return None
                    m = _glob_match(pat, layer, True) or (bool(alias) and _glob_match(pat, alias, True))
                    return m if op == "==" else (not m)
                return None
        if left[0] == "ident" and right[0] == "ident" and left[2] == right[2]:
            if left[2] == "netname" and {left[1], right[1]} == {"A", "B"}:
                na, nb = env["net_a"], env["net_b"]
                if na is None or nb is None:
                    return None
                return (na == nb) if op == "==" else (na != nb)
            if left[2] == "netclass" and {left[1], right[1]} == {"A", "B"}:
                ca, cb = env["classes_a"], env["classes_b"]
                if ca is None or cb is None:
                    return None
                shared = bool(set(ca) & set(cb))
                return shared if op == "==" else (not shared)
        return None
    return None


def _eval_rule_on_pair(cond_info, net_a, classes_a, pair_a, net_b, classes_b, pair_b, layer, layer_alias):
    """Evaluate a custom rule condition symmetrically over (A, B) and (B, A) as in KiCad."""
    ast = cond_info["ast"]
    env_ab = {"net_a": net_a, "classes_a": classes_a, "pair_a": pair_a,
              "net_b": net_b, "classes_b": classes_b, "pair_b": pair_b,
              "layer": layer, "layer_alias": layer_alias}
    r1 = _eval_condition_ast(ast, env_ab)
    if not cond_info["uses_b"] or net_b is None:
        return r1
    env_ba = {"net_a": net_b, "classes_a": classes_b, "pair_a": pair_b,
              "net_b": net_a, "classes_b": classes_a, "pair_b": pair_a,
              "layer": layer, "layer_alias": layer_alias}
    r2 = _eval_condition_ast(ast, env_ba)
    return _kleene_or(r1, r2)


# ---- Board metadata helpers ----

def _board_layer_info(board):
    """Return (copper_layers, layer_aliases, all_kicad_layers) from a parsed BoardData."""
    copper = list(board.copper_layers) or ["F.Cu", "B.Cu"]
    aliases = {}
    root = getattr(board, "_root", None)
    if isinstance(root, list):
        for node in root:
            if isinstance(node, list) and node and node[0] == "layers":
                for entry in node[1:]:
                    if isinstance(entry, list) and len(entry) >= 4:
                        cname = str(entry[1])
                        uname = str(entry[3])
                        if uname:
                            aliases[cname] = uname
    all_layers = []
    for cname, shown in _BASE_KICAD_LAYERS:
        all_layers.append((cname, aliases.get(cname, shown)))
    return copper, aliases, all_layers


def _collect_board_nets(board, *audits):
    """Collect sorted unique plain net names from the board and optional rule_coverage audits."""
    found = set()
    for name in (getattr(board, "nets", None) or {}).values():
        plain = kr.plain_net_name(str(name)).strip()
        if plain:
            found.add(plain)
    for item in list(board.pads) + list(board.segments) + list(board.arcs) + list(board.vias) + list(board.zones):
        plain = kr.plain_net_name(str(item.net)).strip()
        if plain:
            found.add(plain)
    for audit in audits:
        cov = (audit or {}).get("rule_coverage") or {}
        for nc in cov.get("net_classes", []):
            for n in nc.get("matched_nets", []):
                plain = kr.plain_net_name(str(n)).strip()
                if plain:
                    found.add(plain)
    return sorted(found)


def _discover_diff_pairs(board_nets):
    """Map each board net that belongs to a named differential pair to its base pair name."""
    by_lower = {n.lower(): n for n in board_nets}
    suffixes = (("_p", "_n"), ("+", "-"), ("_dp", "_dn"), ("_pos", "_neg"))
    pairs = {}
    for net in board_nets:
        low = net.lower()
        for pos, neg in suffixes:
            if low.endswith(pos) and len(net) > len(pos):
                base = net[:-len(pos)]
                mate_key = base.lower() + neg
                if mate_key in by_lower:
                    pairs[net] = base
                    pairs[by_lower[mate_key]] = base
                    break
    return pairs


def _board_uuid_nets(board):
    """Map each item UUID on the board to the sorted list of plain net names it touches."""
    fp_nets = {}
    for pad in board.pads:
        plain = kr.plain_net_name(str(pad.net)).strip()
        if pad.ref and plain:
            fp_nets.setdefault(pad.ref, set()).add(plain)
    out = {}
    for uid, info in (getattr(board, "uuid_index", None) or {}).items():
        uid_low = str(uid).lower()
        kind = info.get("kind", "")
        if kind == "footprint":
            nets = sorted(fp_nets.get(info.get("ref", ""), set()))
            out[uid_low] = {"kind": kind, "ref": info.get("ref", ""), "nets": nets}
        else:
            plain = kr.plain_net_name(str(info.get("net", ""))).strip()
            out[uid_low] = {"kind": kind, "ref": info.get("ref", ""), "nets": [plain] if plain else []}
    return out


# ---- Snapshot loading and parsing ----

def _read_optional_rule_file(path, what, required):
    """Read a rule file, distinguishing absent optional files from deleted/unreadable files."""
    if path is None:
        return {"status": "absent", "name": None, "sha256": None, "path": None, "text": None}
    if not os.path.lexists(path):
        if required:
            raise ReviewRecordError(f"missing {what} file: {os.path.basename(path)}")
        return {"status": "absent", "name": None, "sha256": None, "path": None, "text": None}
    if os.path.isdir(path):
        raise ReviewRecordError(f"cannot read the {what} {os.path.basename(path)}: it is a directory")
    try:
        with open(path, encoding="utf-8") as f:
            text = f.read()
    except (OSError, UnicodeDecodeError) as exc:
        raise ReviewRecordError(f"cannot read the {what} {os.path.basename(path)}: {exc}") from exc
    return {
        "status": "present",
        "name": os.path.basename(path),
        "sha256": kr.file_sha256(path),
        "path": path,
        "text": text,
    }


def _parse_project_snapshot(file_entry, label):
    """Parse and validate a .kicad_pro snapshot into canonical rule tables."""
    empty = {
        "board_minima": {},
        "net_classes": {},
        "netclass_assignments": {},
        "netclass_patterns": [],
        "drc_severities": {},
        "drc_exclusions": [],
    }
    if file_entry["status"] != "present":
        return empty
    try:
        raw = json.loads(file_entry["text"])
    except ValueError as exc:
        raise ReviewRecordError(f"cannot parse {label} project {file_entry['name']}: {exc}") from exc
    if not isinstance(raw, dict):
        raise ReviewRecordError(f"{label} project {file_entry['name']} is not a JSON object")

    board = raw.get("board")
    if board is not None and not isinstance(board, dict):
        raise ReviewRecordError(f"{label} project {file_entry['name']}: 'board' is not a JSON object")
    board = board or {}
    ds = board.get("design_settings")
    if ds is not None and not isinstance(ds, dict):
        raise ReviewRecordError(f"{label} project {file_entry['name']}: 'board.design_settings' is not a JSON object")
    ds = ds or {}

    rules_obj = ds.get("rules")
    if rules_obj is not None and not isinstance(rules_obj, dict):
        raise ReviewRecordError(f"{label} project {file_entry['name']}: 'board.design_settings.rules' is not a JSON object")
    board_minima = {}
    for k, v in sorted((rules_obj or {}).items()):
        if isinstance(v, (bool, int, float)):
            board_minima[str(k)] = _norm_num(v)

    sev_obj = ds.get("rule_severities")
    if sev_obj is not None and not isinstance(sev_obj, dict):
        raise ReviewRecordError(f"{label} project {file_entry['name']}: 'rule_severities' is not a JSON object")
    drc_severities = {}
    for k, v in sorted((sev_obj or {}).items()):
        if not isinstance(v, str):
            raise ReviewRecordError(f"{label} project {file_entry['name']}: rule severity for '{k}' is not a string")
        drc_severities[str(k)] = v.strip().lower()

    excl_obj = ds.get("drc_exclusions")
    if excl_obj is not None and not isinstance(excl_obj, list):
        raise ReviewRecordError(f"{label} project {file_entry['name']}: 'drc_exclusions' is not a JSON list")
    drc_exclusions = []
    for item in (excl_obj or []):
        if not isinstance(item, str):
            raise ReviewRecordError(f"{label} project {file_entry['name']}: drc_exclusions entry is not a string")
        drc_exclusions.append(item.strip())

    ns = raw.get("net_settings")
    if ns is not None and not isinstance(ns, dict):
        raise ReviewRecordError(f"{label} project {file_entry['name']}: 'net_settings' is not a JSON object")
    ns = ns or {}
    meta = ns.get("meta") if isinstance(ns.get("meta"), dict) else {}
    version = meta.get("version")
    legacy = isinstance(version, (int, float)) and not isinstance(version, bool) and version in (0, 1, 2)

    classes_obj = ns.get("classes")
    if classes_obj is not None and not isinstance(classes_obj, list):
        raise ReviewRecordError(f"{label} project {file_entry['name']}: 'net_settings.classes' is not a JSON list")
    net_classes = {}
    netclass_patterns = []
    for idx, c in enumerate(classes_obj or []):
        if not isinstance(c, dict):
            raise ReviewRecordError(f"{label} project {file_entry['name']}: net class entry {idx} is not a JSON object")
        cname = c.get("name")
        if not isinstance(cname, str) or not cname:
            continue
        entry = {}
        for field in NET_CLASS_RULE_FIELDS:
            if field in c and c[field] is not None:
                val = c[field]
                if field == "priority":
                    if isinstance(val, (int, float)) and not isinstance(val, bool):
                        entry[field] = int(round(val))
                elif field == "tuning_profile":
                    entry[field] = str(val)
                elif isinstance(val, (int, float)) and not isinstance(val, bool):
                    entry[field] = _norm_num(val)
        if legacy and cname != "Default":
            entry["priority"] = len(net_classes)
            legacy_nets = c.get("nets")
            if isinstance(legacy_nets, list):
                for pat in legacy_nets:
                    if isinstance(pat, str) and pat:
                        netclass_patterns.append({"pattern": pat, "netclass": cname})
        net_classes[cname] = entry

    if not legacy:
        pats_obj = ns.get("netclass_patterns")
        if pats_obj is not None and not isinstance(pats_obj, list):
            raise ReviewRecordError(f"{label} project {file_entry['name']}: 'netclass_patterns' is not a JSON list")
        for p in (pats_obj or []):
            if not isinstance(p, dict):
                raise ReviewRecordError(f"{label} project {file_entry['name']}: netclass_patterns entry is not a JSON object")
            pat = p.get("pattern")
            nc = p.get("netclass")
            if isinstance(pat, str) and pat and isinstance(nc, str) and nc:
                netclass_patterns.append({"pattern": pat, "netclass": nc})

    asg_obj = ns.get("netclass_assignments")
    if asg_obj is not None and not isinstance(asg_obj, dict):
        raise ReviewRecordError(f"{label} project {file_entry['name']}: 'netclass_assignments' is not a JSON object")
    netclass_assignments = {}
    for net, val in sorted((asg_obj or {}).items()):
        plain = kr.plain_net_name(str(net))
        if isinstance(val, str) and val:
            cls_list = [val]
        elif isinstance(val, list):
            cls_list = sorted({str(x) for x in val if isinstance(x, str) and x})
        else:
            continue
        if cls_list:
            netclass_assignments[plain] = cls_list

    return {
        "board_minima": board_minima,
        "net_classes": net_classes,
        "netclass_assignments": netclass_assignments,
        "netclass_patterns": netclass_patterns,
        "drc_severities": drc_severities,
        "drc_exclusions": sorted(drc_exclusions),
    }


def _layer_clause_check(clause_node, all_layers, copper_layers):
    """Check a .kicad_dru (layer ...) clause per KiCad 10 / item 374 rules."""
    if len(clause_node) < 2 or isinstance(clause_node[1], list) or not str(clause_node[1]):
        return {"value": "", "error": "empty or non-text layer clause", "copper_layers": [], "kicad_refuses": True}
    raw = str(clause_node[1])
    quoted = isinstance(clause_node[1], kr.QuotedAtom)
    if raw in ("outer", "inner"):
        if quoted:
            return {"value": raw, "error": f"quoted layer keyword '{raw}' is refused by KiCad 10",
                    "copper_layers": [], "kicad_refuses": True}
        if raw == "outer":
            sel = [l for l in copper_layers if l in ("F.Cu", "B.Cu")]
        else:
            sel = [l for l in copper_layers if l not in ("F.Cu", "B.Cu")]
        return {"value": raw, "error": "", "copper_layers": sel, "kicad_refuses": False}
    matched_any = False
    matched_copper = []
    for cname, shown in all_layers:
        if _glob_match(raw, cname, True) or (shown and _glob_match(raw, shown, True)):
            matched_any = True
            if cname in copper_layers and cname not in matched_copper:
                matched_copper.append(cname)
    if not matched_any:
        return {"value": raw,
                "error": f"KiCad 10 and this board have no layer '{raw}'; KiCad refuses the rule file",
                "copper_layers": [], "kicad_refuses": True}
    return {"value": raw, "error": "", "copper_layers": matched_copper, "kicad_refuses": False}


def _parse_dru_constraint(node, rule_name, line):
    """Parse one (constraint TYPE ...) clause and return (constraint_dict, errors, kicad_refuses)."""
    errors = []
    kicad_refuses = False
    if len(node) < 2 or isinstance(node[1], list):
        return None, [f"rule '{rule_name}' (line {line}): malformed constraint without a type name"], True
    ctype = str(node[1]).lower()
    if ctype in HYPERROUTE_ONLY_RULE_TYPES:
        errors.append(f"rule '{rule_name}' (line {line}): KiCad 10 does not have constraint type '{ctype}' "
                      "and refuses the rule file")
        kicad_refuses = True
    elif ctype not in KICAD_RULE_TYPES:
        errors.append(f"rule '{rule_name}' (line {line}): unknown constraint type '{ctype}'; "
                      "KiCad 10 refuses the rule file")
        kicad_refuses = True

    bounds = {}
    items = []
    extra = None
    if ctype == "disallow":
        for arg in node[2:]:
            if isinstance(arg, list):
                errors.append(f"rule '{rule_name}' (line {line}): malformed disallow item")
                kicad_refuses = True
            else:
                item = str(arg).lower()
                if item not in KICAD_DISALLOW_ITEMS:
                    errors.append(f"rule '{rule_name}' (line {line}): unsupported disallow item '{arg}'")
                    kicad_refuses = True
                items.append(item)
        items = sorted(set(items))
    elif ctype == "zone_connection":
        if len(node) != 3 or isinstance(node[2], list) or str(node[2]).lower() not in KICAD_ZONE_CONNECTIONS:
            errors.append(f"rule '{rule_name}' (line {line}): invalid zone_connection value")
            kicad_refuses = True
        else:
            extra = str(node[2]).lower()
    elif ctype == "assertion":
        if len(node) < 3 or isinstance(node[2], list):
            errors.append(f"rule '{rule_name}' (line {line}): malformed assertion expression")
            kicad_refuses = True
        else:
            extra = str(node[2])
    elif ctype == "min_resolved_spokes" and len(node) == 3 and not isinstance(node[2], list):
        iv = _parse_dru_int(str(node[2]))
        if iv is None:
            errors.append(f"rule '{rule_name}' (line {line}): invalid spoke count '{node[2]}'")
            kicad_refuses = True
        else:
            bounds["min"] = iv
    elif ctype in ("via_dangling", "bridged_mask"):
        pass
    elif ctype == "via_span":
        extra = [str(x) for x in node[2:]]
    else:
        for arg in node[2:]:
            if not isinstance(arg, list):
                if ctype == "skew" and str(arg).lower() == "within_diff_pairs":
                    items.append("within_diff_pairs")
                    continue
                errors.append(f"rule '{rule_name}' (line {line}): malformed bound '{arg}' in {ctype}")
                kicad_refuses = True
                continue
            if len(arg) < 2 or isinstance(arg[0], list) or isinstance(arg[1], list):
                errors.append(f"rule '{rule_name}' (line {line}): malformed bound in {ctype}")
                kicad_refuses = True
                continue
            bk = str(arg[0]).lower()
            bv = str(arg[1])
            if bk not in ("min", "opt", "max"):
                errors.append(f"rule '{rule_name}' (line {line}): unrecognized bound '{bk}' in {ctype}")
                kicad_refuses = True
                continue
            if ctype in ("via_count", "min_resolved_spokes"):
                iv = _parse_dru_int(bv)
                if iv is None:
                    errors.append(f"rule '{rule_name}' (line {line}): invalid integer '{bv}' in {ctype}")
                    kicad_refuses = True
                else:
                    bounds[bk] = iv
            elif ctype == "track_angle":
                ang = _parse_dru_angle_deg(bv)
                if ang is None:
                    errors.append(f"rule '{rule_name}' (line {line}): invalid angle '{bv}' in {ctype}")
                    kicad_refuses = True
                else:
                    bounds[bk + "_deg"] = ang
            elif ctype == "solder_paste_rel_margin":
                pct = _parse_dru_percent(bv)
                if pct is None:
                    errors.append(f"rule '{rule_name}' (line {line}): invalid percentage '{bv}' in {ctype}")
                    kicad_refuses = True
                else:
                    bounds[bk + "_pct"] = pct
            else:
                ps = _parse_dru_time_ps(bv)
                um = None if ps is not None else kr.dru_length_um(bv)
                if ps is not None:
                    bounds[bk + "_ps"] = _norm_num(ps)
                elif um is not None and math.isfinite(um) and (um >= 0.0 or ctype in ("solder_mask_expansion", "solder_paste_abs_margin")):
                    bounds[bk + "_mm"] = _norm_num(um / 1000.0)
                else:
                    errors.append(f"rule '{rule_name}' (line {line}): unrecognized value '{bv}' in {ctype}")
                    kicad_refuses = True

    con = {"type": ctype, "bounds": bounds}
    if items:
        con["items"] = items
    if extra is not None:
        con["value"] = extra
    return con, errors, kicad_refuses


def _parse_dru_snapshot(file_entry, label, all_layers, copper_layers):
    """Parse a .kicad_dru snapshot with full KiCad 10 validation (items 351 and 374)."""
    empty = {"rules": [], "parse_errors": [], "kicad_refuses_file": False}
    if file_entry["status"] != "present":
        return empty
    text = file_entry["text"]
    if not text.strip():
        return empty
    try:
        tree = _parse_dru_sexpr(text)
    except ValueError as exc:
        return {
            "rules": [],
            "parse_errors": [f"{label} custom_rules ({file_entry['name']}): syntax error: {exc}"],
            "kicad_refuses_file": True,
        }

    rules = []
    parse_errors = []
    kicad_refuses = False
    name_counts = Counter()
    for form in tree:
        if not isinstance(form, list) or not form:
            parse_errors.append(f"{label} custom_rules ({file_entry['name']}): unexpected top-level atom {form!r}")
            kicad_refuses = True
            continue
        head = str(form[0])
        line = getattr(form, "line", 0)
        if head == "version":
            if len(form) != 2 or isinstance(form[1], list):
                parse_errors.append(f"{label} custom_rules ({file_entry['name']}): line {line}: malformed version clause")
                kicad_refuses = True
            continue
        if head == "assign_component_class":
            cname = str(form[1]) if len(form) > 1 and not isinstance(form[1], list) else ""
            parse_errors.append(f"{label} custom_rules ({file_entry['name']}): assign_component_class '{cname}' "
                                f"(line {line}): KiCad 10 refuses this rule file")
            kicad_refuses = True
            continue
        if head != "rule":
            parse_errors.append(f"{label} custom_rules ({file_entry['name']}): line {line}: unknown form '{head}'")
            kicad_refuses = True
            continue
        if len(form) < 2 or isinstance(form[1], list):
            parse_errors.append(f"{label} custom_rules ({file_entry['name']}): line {line}: rule without a name")
            kicad_refuses = True
            continue

        rname = str(form[1])
        occ = name_counts[rname]
        name_counts[rname] += 1
        key = rname if occ == 0 else f"{rname}#{occ + 1}"

        layer_nodes = [c for c in form[2:] if isinstance(c, list) and c and c[0] == "layer"]
        cond_nodes = [c for c in form[2:] if isinstance(c, list) and c and c[0] == "condition"]
        sev_nodes = [c for c in form[2:] if isinstance(c, list) and c and c[0] == "severity"]
        prio_nodes = [c for c in form[2:] if isinstance(c, list) and c and c[0] == "priority"]
        con_nodes = [c for c in form[2:] if isinstance(c, list) and c and c[0] == "constraint"]

        rule_errors = []
        if len(layer_nodes) > 1:
            rule_errors.append(f"rule '{rname}' (line {line}): KiCad 10 permits only one layer clause")
            kicad_refuses = True
        layer_info = {"value": "", "error": "", "copper_layers": list(copper_layers), "kicad_refuses": False}
        if layer_nodes:
            layer_info = _layer_clause_check(layer_nodes[-1], all_layers, copper_layers)
            if layer_info["error"]:
                rule_errors.append(f"rule '{rname}' (line {line}): {layer_info['error']}")
            if layer_info["kicad_refuses"]:
                kicad_refuses = True

        priority = 0
        if prio_nodes:
            pn = prio_nodes[-1]
            if len(pn) < 2 or isinstance(pn[1], list):
                rule_errors.append(f"rule '{rname}' (line {line}): malformed priority clause")
                kicad_refuses = True
            else:
                try:
                    pv = float(str(pn[1]))
                    if not math.isfinite(pv):
                        raise ValueError("non-finite")
                    priority = int(round(pv))
                except ValueError:
                    rule_errors.append(f"rule '{rname}' (line {line}): invalid priority '{pn[1]}'")
                    kicad_refuses = True

        severity = "error"
        if sev_nodes:
            sn = sev_nodes[-1]
            if len(sn) < 2 or isinstance(sn[1], list):
                rule_errors.append(f"rule '{rname}' (line {line}): malformed severity clause")
                kicad_refuses = True
            else:
                sv = str(sn[1]).lower()
                if sv not in KICAD_VALID_SEVERITIES:
                    rule_errors.append(f"rule '{rname}' (line {line}): invalid severity '{sn[1]}'")
                    kicad_refuses = True
                else:
                    severity = sv

        cond_raw = ""
        if cond_nodes:
            cn = cond_nodes[-1]
            if len(cn) < 2 or isinstance(cn[1], list):
                rule_errors.append(f"rule '{rname}' (line {line}): malformed condition clause")
                kicad_refuses = True
            else:
                cond_raw = str(cn[1])
        cond_info = _parse_condition(cond_raw)
        if cond_info["parse_error"]:
            rule_errors.append(f"rule '{rname}' (line {line}): condition error: {cond_info['parse_error']}")
            kicad_refuses = True
        for unsup in cond_info["unsupported"]:
            if "invalid KiCad property" in unsup:
                rule_errors.append(f"rule '{rname}' (line {line}): {unsup}; KiCad 10 refuses the rule file")
                kicad_refuses = True

        constraints = []
        for cnode in con_nodes:
            cline = getattr(cnode, "line", line)
            con, cerrs, crefs = _parse_dru_constraint(cnode, rname, cline)
            rule_errors.extend(cerrs)
            if crefs:
                kicad_refuses = True
            if con is not None:
                constraints.append(con)

        for err in rule_errors:
            parse_errors.append(f"{label} custom_rules ({file_entry['name']}): {err}")

        canonical = {
            "name": rname,
            "priority": priority,
            "layer": layer_info["value"],
            "condition": cond_info["canonical"],
            "severity": severity,
            "constraints": constraints,
        }
        rules.append({
            "key": key,
            "name": rname,
            "index": len(rules),
            "line": line,
            "priority": priority,
            "layer": layer_info["value"],
            "copper_layers": layer_info["copper_layers"],
            "layer_error": layer_info["error"],
            "condition_raw": cond_raw,
            "condition": cond_info,
            "severity": severity,
            "constraints": constraints,
            "canonical": canonical,
            "errors": rule_errors,
        })

    return {
        "rules": rules,
        "parse_errors": sorted(set(parse_errors)),
        "kicad_refuses_file": kicad_refuses,
    }


def _audit_diagnostics_summary(audit):
    """Extract item 187 / 351 / 374 / 383 rule diagnostics from an audit JSON dict."""
    audit = audit or {}
    kr_rep = audit.get("kicad_rules") or {}
    unread = audit.get("unread_custom_rules") or []
    cov = audit.get("rule_coverage") or {}
    return {
        "file_error": str(kr_rep.get("file_error") or ""),
        "kicad_rules_ignored": [str(x) for x in (kr_rep.get("ignored") or [])],
        "kicad_rules_notes": [str(x) for x in (kr_rep.get("notes") or [])],
        "unread_custom_rules": sorted(
            ({"rule": str(u.get("rule", "")), "line": int(u.get("line", 0) or 0),
              "constraint_type": str(u.get("constraint_type", "")), "reason": str(u.get("reason", ""))}
             for u in unread if isinstance(u, dict)),
            key=_order,
        ),
        "rule_coverage_diagnostics": sorted(
            ({"code": str(d.get("code", "")), "severity": str(d.get("severity", "")),
              "object": str(d.get("object", "")), "message": str(d.get("message", "")),
              "candidate_nets": sorted(str(n) for n in (d.get("candidate_nets") or []))}
             for d in (cov.get("diagnostics") or []) if isinstance(d, dict)),
            key=_order,
        ),
    }


def _resolve_net_classes(board_nets, proj, audit=None):
    """Resolve net classes for every board net, matching KiCadDesignRules::net_classes_for_net."""
    classes = proj["net_classes"]
    assignments = proj["netclass_assignments"]
    patterns = proj["netclass_patterns"]

    def priority_key(cname):
        c = classes.get(cname) or {}
        return (c.get("priority", 2147483647), cname)

    resolved = {}
    for net in board_nets:
        found = []
        for cls in assignments.get(net, []):
            if cls not in found:
                found.append(cls)
        for p in patterns:
            if _glob_match(p["pattern"], net, False) and p["netclass"] not in found:
                found.append(p["netclass"])
        if not found:
            found.append("Default")
        found.sort(key=priority_key)
        resolved[net] = found

    # Cross-check with C++ rule_coverage if present and consistent with declared classes.
    near_matches_by_class = {}
    cov = (audit or {}).get("rule_coverage") or {}
    for pat in cov.get("netclass_patterns", []):
        if pat.get("near_match_candidates"):
            near_matches_by_class.setdefault(pat.get("netclass", ""), set()).update(
                kr.plain_net_name(str(n)) for n in pat["near_match_candidates"]
            )
    for asg in cov.get("netclass_assignments", []):
        if asg.get("near_match_candidates"):
            for cls in asg.get("netclasses", []):
                near_matches_by_class.setdefault(cls, set()).update(
                    kr.plain_net_name(str(n)) for n in asg["near_match_candidates"]
                )
    return resolved, {k: sorted(v) for k, v in near_matches_by_class.items()}


def _base_net_scalar(net, resolved_classes, proj, class_field, board_min_key):
    """Compute base scalar limit (mm) from board minimum and net classes."""
    board_min = proj["board_minima"].get(board_min_key)
    if board_min_key == "min_through_hole_diameter" and board_min is None:
        board_min = proj["board_minima"].get("min_via_drill")
    bmin = float(board_min) if isinstance(board_min, (int, float)) and not isinstance(board_min, bool) and board_min > 0 else 0.0
    val = bmin if bmin > 0 else None
    src = f"board_minimum:{board_min_key}" if bmin > 0 else None
    for cname in resolved_classes.get(net, ["Default"]):
        c = proj["net_classes"].get(cname) or {}
        cv = c.get(class_field)
        if isinstance(cv, (int, float)) and not isinstance(cv, bool) and cv > 0:
            eff = max(float(cv), bmin)
            val = _norm_num(eff)
            src = f"net_class:{cname}" if float(cv) >= bmin else f"board_minimum:{board_min_key}"
            break
    return val, src


def _sorted_custom_rules(dru):
    """Order custom rules in KiCad 10 precedence: priority DESC, source_order DESC."""
    return sorted(dru["rules"], key=lambda r: (-r["priority"], -r["index"]))


def _resolve_custom_scalar(ordered_rules, constraint_type, net_a, classes_a, pair_a,
                           net_b, classes_b, pair_b, layer, layer_alias, base_val, base_src,
                           board_min_val, require_min_bound=True):
    """Resolve effective scalar limit and uncertainty via Kleene 3-valued logic over KiCad rule order."""
    possible_rules = []
    for r in ordered_rules:
        if r["layer_error"] or r["condition"]["parse_error"]:
            continue
        if layer not in r["copper_layers"]:
            continue
        matched_con = None
        for c in r["constraints"]:
            if c["type"] != constraint_type:
                continue
            if require_min_bound and "min_mm" not in c["bounds"]:
                continue
            if not require_min_bound and not any(k in c["bounds"] for k in ("min_mm", "opt_mm", "max_mm")):
                continue
            matched_con = c
            break
        if matched_con is None:
            continue
        ev = _eval_rule_on_pair(r["condition"], net_a, classes_a, pair_a,
                                net_b, classes_b, pair_b, layer, layer_alias)
        if ev is False:
            continue
        if r["severity"] == "ignore":
            outcome_val = "ignored"
            outcome_src = f"custom_rule:{r['name']} (severity ignore)"
        else:
            raw_v = matched_con["bounds"].get("min_mm")
            if raw_v is None:
                raw_v = matched_con["bounds"].get("opt_mm", matched_con["bounds"].get("max_mm"))
            bmin = board_min_val if (board_min_val is not None and board_min_val > 0) else 0.0
            outcome_val = _norm_num(max(float(raw_v), bmin))
            outcome_src = f"custom_rule:{r['name']}"
        if ev is True:
            return {
                "certain": len(possible_rules) == 0,
                "value": outcome_val,
                "source": outcome_src,
                "possible_overrides": possible_rules,
            }
        possible_rules.append({"rule": r["name"], "value": outcome_val, "source": outcome_src,
                               "unsupported": bool(r["condition"]["unsupported"])})

    return {
        "certain": len(possible_rules) == 0,
        "value": base_val,
        "source": base_src,
        "possible_overrides": possible_rules,
    }


def _limit_direction(old_v, new_v, higher_is_stricter=True):
    if old_v == new_v:
        return "changed"
    if new_v == "ignored" and old_v != "ignored":
        return "muted"
    if old_v == "ignored" and new_v != "ignored":
        return "restored"
    if isinstance(old_v, (int, float)) and isinstance(new_v, (int, float)):
        if higher_is_stricter:
            return "relaxed" if new_v < old_v else "tightened"
        return "relaxed" if new_v > old_v else "tightened"
    return "changed"


def _evaluate_effective_limits(board_nets, copper_layers, layer_aliases, diff_pairs,
                               base_proj, base_dru, base_classes,
                               cand_proj, cand_dru, cand_classes):
    """Compare effective per-net limits on baseline and candidate across copper layers."""
    base_ordered = _sorted_custom_rules(base_dru)
    cand_ordered = _sorted_custom_rules(cand_dru)
    dru_invalid = base_dru["kicad_refuses_file"] or cand_dru["kicad_refuses_file"]

    base_min_clr = base_proj["board_minima"].get("min_clearance")
    cand_min_clr = cand_proj["board_minima"].get("min_clearance")
    base_min_w = base_proj["board_minima"].get("min_track_width")
    cand_min_w = cand_proj["board_minima"].get("min_track_width")
    base_min_vd = base_proj["board_minima"].get("min_via_diameter")
    cand_min_vd = cand_proj["board_minima"].get("min_via_diameter")
    base_min_dr = base_proj["board_minima"].get("min_through_hole_diameter", base_proj["board_minima"].get("min_via_drill"))
    cand_min_dr = cand_proj["board_minima"].get("min_through_hole_diameter", cand_proj["board_minima"].get("min_via_drill"))

    # Per-net proven effective limit changes and possible/unresolved flags.
    per_net_changes = {n: [] for n in board_nets}
    per_net_possible = {n: set() for n in board_nets}
    per_net_unresolved = {n: set() for n in board_nets}

    # Precompute base net scalars.
    base_clr_map = {n: _base_net_scalar(n, base_classes, base_proj, "clearance", "min_clearance") for n in board_nets}
    cand_clr_map = {n: _base_net_scalar(n, cand_classes, cand_proj, "clearance", "min_clearance") for n in board_nets}

    # Check single-net scalar limits (track_width, via_diameter, via_drill).
    single_specs = (
        ("track_width_mm", "track_width", "track_width", "min_track_width", base_min_w, cand_min_w, False),
        ("via_diameter_mm", "via_diameter", "via_diameter", "min_via_diameter", base_min_vd, cand_min_vd, True),
        ("via_drill_mm", "hole_size", "via_drill", "min_through_hole_diameter", base_min_dr, cand_min_dr, True),
    )
    for limit_name, dru_kind, cls_field, bmin_key, b_bmin, c_bmin, req_min in single_specs:
        for net in board_nets:
            bv0, bs0 = _base_net_scalar(net, base_classes, base_proj, cls_field, bmin_key)
            cv0, cs0 = _base_net_scalar(net, cand_classes, cand_proj, cls_field, bmin_key)
            layer_results = {}
            for layer in copper_layers:
                alias = layer_aliases.get(layer, "")
                br = _resolve_custom_scalar(base_ordered, dru_kind, net, base_classes[net], diff_pairs.get(net, ""),
                                            None, None, None, layer, alias, bv0, bs0, b_bmin, req_min)
                cr = _resolve_custom_scalar(cand_ordered, dru_kind, net, cand_classes[net], diff_pairs.get(net, ""),
                                            None, None, None, layer, alias, cv0, cs0, c_bmin, req_min)
                layer_results[layer] = (br, cr)
            if dru_invalid:
                continue
            # Collapse identical results across all copper layers into layer=None for clean reporting.
            sigs = {(br["certain"], br["value"], br["source"], cr["certain"], cr["value"], cr["source"])
                    for br, cr in layer_results.values()}
            items = [(None, layer_results[copper_layers[0]])] if len(sigs) == 1 else list(layer_results.items())
            for layer_label, (br, cr) in items:
                if br["certain"] and cr["certain"]:
                    if br["value"] != cr["value"]:
                        per_net_changes[net].append({
                            "net": net, "peer_net": None, "layer": layer_label, "limit": limit_name,
                            "baseline_value": br["value"], "candidate_value": cr["value"],
                            "baseline_source": br["source"], "candidate_source": cr["source"],
                            "direction": _limit_direction(br["value"], cr["value"], True),
                        })
                else:
                    if br["possible_overrides"] != cr["possible_overrides"] or br["value"] != cr["value"]:
                        if any(p["unsupported"] for p in br["possible_overrides"] + cr["possible_overrides"]):
                            per_net_unresolved[net].add(limit_name)
                        else:
                            per_net_possible[net].add(limit_name)

    # Check clearance: evaluate per net against peer nets (or standalone if <= 1 net on board).
    # For scalability on large boards, group peer nets that share the same (base_classes, cand_classes,
    # referenced_by_custom_rule) signature so every distinct peer behavior is checked deterministically.
    referenced_nets = set()
    for dru in (base_dru, cand_dru):
        for r in dru["rules"]:
            for kind, _, pat in r["condition"]["net_selectors"]:
                if kind == "net_name":
                    for n in board_nets:
                        if _glob_match(pat, n, False):
                            referenced_nets.add(n)
    peer_reps = []
    seen_peer_sig = set()
    for n in board_nets:
        sig = (tuple(base_classes[n]), tuple(cand_classes[n]), diff_pairs.get(n, ""), n if n in referenced_nets else "")
        if sig not in seen_peer_sig:
            seen_peer_sig.add(sig)
            peer_reps.append(n)
    if len(peer_reps) < 2 and len(board_nets) >= 2:
        for n in board_nets:
            if n not in peer_reps:
                peer_reps.append(n)
                break

    for net in board_nets:
        peers = [p for p in peer_reps if p != net] or [None]
        if dru_invalid:
            continue
        # Track clearance changes for `net` across representative peers and layers.
        own_base_val, own_base_src = base_clr_map[net]
        own_cand_val, own_cand_src = cand_clr_map[net]
        # Evaluate pair-specific custom rules + net-class clearance.
        best_peer_changes = []
        for peer in peers:
            p_bval, p_bsrc = base_clr_map[peer] if peer is not None else (None, None)
            p_cval, p_csrc = cand_clr_map[peer] if peer is not None else (None, None)
            if p_bval is not None and (own_base_val is None or p_bval > own_base_val):
                pair_bval, pair_bsrc = p_bval, p_bsrc
            else:
                pair_bval, pair_bsrc = own_base_val, own_base_src
            if p_cval is not None and (own_cand_val is None or p_cval > own_cand_val):
                pair_cval, pair_csrc = p_cval, p_csrc
            else:
                pair_cval, pair_csrc = own_cand_val, own_cand_src

            layer_results = {}
            for layer in copper_layers:
                alias = layer_aliases.get(layer, "")
                br = _resolve_custom_scalar(
                    base_ordered, "clearance", net, base_classes[net], diff_pairs.get(net, ""),
                    peer, base_classes[peer] if peer is not None else None,
                    diff_pairs.get(peer, "") if peer is not None else None,
                    layer, alias, pair_bval, pair_bsrc, base_min_clr, True,
                )
                cr = _resolve_custom_scalar(
                    cand_ordered, "clearance", net, cand_classes[net], diff_pairs.get(net, ""),
                    peer, cand_classes[peer] if peer is not None else None,
                    diff_pairs.get(peer, "") if peer is not None else None,
                    layer, alias, pair_cval, pair_csrc, cand_min_clr, True,
                )
                layer_results[layer] = (br, cr)
            sigs = {(br["certain"], br["value"], br["source"], cr["certain"], cr["value"], cr["source"])
                    for br, cr in layer_results.values()}
            items = [(None, layer_results[copper_layers[0]])] if len(sigs) == 1 else list(layer_results.items())
            for layer_label, (br, cr) in items:
                if br["certain"] and cr["certain"]:
                    if br["value"] != cr["value"]:
                        # Check whether `net` itself (not only `peer`) caused the difference.
                        # If net's own clearance (paired with itself / generic) changed, OR a custom rule
                        # referencing net changed, attribute to net.
                        best_peer_changes.append({
                            "net": net, "peer_net": peer, "layer": layer_label, "limit": "clearance_mm",
                            "baseline_value": br["value"], "candidate_value": cr["value"],
                            "baseline_source": br["source"], "candidate_source": cr["source"],
                            "direction": _limit_direction(br["value"], cr["value"], True),
                        })
                else:
                    if br["possible_overrides"] != cr["possible_overrides"] or br["value"] != cr["value"]:
                        if any(p["unsupported"] for p in br["possible_overrides"] + cr["possible_overrides"]):
                            per_net_unresolved[net].add("clearance_mm")
                        else:
                            per_net_possible[net].add("clearance_mm")

        # Also check `net` in isolation (against an unrestricted peer) so a single net's own clearance
        # change is reported cleanly even if every other net on the board has a stricter class!
        layer_self = {}
        for layer in copper_layers:
            alias = layer_aliases.get(layer, "")
            br = _resolve_custom_scalar(
                base_ordered, "clearance", net, base_classes[net], diff_pairs.get(net, ""),
                "", [], "", layer, alias, own_base_val, own_base_src, base_min_clr, True,
            )
            cr = _resolve_custom_scalar(
                cand_ordered, "clearance", net, cand_classes[net], diff_pairs.get(net, ""),
                "", [], "", layer, alias, own_cand_val, own_cand_src, cand_min_clr, True,
            )
            layer_self[layer] = (br, cr)
        self_sigs = {(br["certain"], br["value"], br["source"], cr["certain"], cr["value"], cr["source"])
                     for br, cr in layer_self.values()}
        self_items = [(None, layer_self[copper_layers[0]])] if len(self_sigs) == 1 else list(layer_self.items())
        self_changes = []
        for layer_label, (br, cr) in self_items:
            if br["certain"] and cr["certain"] and br["value"] != cr["value"]:
                self_changes.append({
                    "net": net, "peer_net": None, "layer": layer_label, "limit": "clearance_mm",
                    "baseline_value": br["value"], "candidate_value": cr["value"],
                    "baseline_source": br["source"], "candidate_source": cr["source"],
                    "direction": _limit_direction(br["value"], cr["value"], True),
                })

        if self_changes:
            # Prefer a concrete peer change that matches the same (baseline_value, candidate_value),
            # or emit the net's own clearance change with peer_net=None.
            seen_vals = set()
            for sc in self_changes:
                matching_peer = next(
                    (pc for pc in best_peer_changes
                     if pc["layer"] == sc["layer"]
                     and pc["baseline_value"] == sc["baseline_value"]
                     and pc["candidate_value"] == sc["candidate_value"]),
                    None,
                )
                chosen = matching_peer or sc
                key = (chosen["layer"], chosen["baseline_value"], chosen["candidate_value"], chosen["peer_net"])
                if key not in seen_vals:
                    seen_vals.add(key)
                    per_net_changes[net].append(chosen)
            # Include any additional distinct pair-specific custom-rule changes (e.g. A/B rules).
            for pc in best_peer_changes:
                if (pc["baseline_source"] or "").startswith("custom_rule:") or (pc["candidate_source"] or "").startswith("custom_rule:"):
                    key = (pc["layer"], pc["baseline_value"], pc["candidate_value"], pc["peer_net"])
                    if key not in seen_vals:
                        seen_vals.add(key)
                        per_net_changes[net].append(pc)
        else:
            # Only attribute pair changes where `net` itself is involved in a changed custom rule
            # (avoid blaming an unrelated peer's net-class change on `net` unless net's own source changed).
            seen_vals = set()
            for pc in best_peer_changes:
                net_in_custom = ((pc["baseline_source"] or "").startswith("custom_rule:")
                                 or (pc["candidate_source"] or "").startswith("custom_rule:"))
                if net_in_custom:
                    key = (pc["layer"], pc["baseline_value"], pc["candidate_value"], pc["peer_net"])
                    if key not in seen_vals:
                        seen_vals.add(key)
                        per_net_changes[net].append(pc)

    for net in per_net_changes:
        per_net_changes[net].sort(key=_order)
    return per_net_changes, per_net_possible, per_net_unresolved


def _dru_rule_match_scope(rule, board_nets, resolved_classes, diff_pairs, copper_layers, layer_aliases):
    """Classify the board nets that a single .kicad_dru rule can match: (proven_nets, possible_nets, unresolved_reason)."""
    if rule["layer_error"]:
        return [], list(board_nets), f"layer clause error: {rule['layer_error']}"
    if rule["condition"]["parse_error"]:
        return [], list(board_nets), f"condition syntax error: {rule['condition']['parse_error']}"
    if not rule["copper_layers"]:
        return [], [], ""

    proven = set()
    possible = set()
    cond = rule["condition"]
    peers = board_nets if cond["uses_b"] else [None]
    # Keep O(N) on large boards when B. is used by sampling distinct class/net reps plus matching nets.
    if cond["uses_b"] and len(peers) > 32:
        reps = []
        seen = set()
        for n in board_nets:
            sig = (tuple(resolved_classes[n]), diff_pairs.get(n, ""))
            if sig not in seen:
                seen.add(sig)
                reps.append(n)
        for kind, _, pat in cond["net_selectors"]:
            if kind == "net_name":
                for n in board_nets:
                    if _glob_match(pat, n, False) and n not in reps:
                        reps.append(n)
        peers = reps

    for net in board_nets:
        net_true = False
        net_unknown = False
        for layer in rule["copper_layers"]:
            alias = layer_aliases.get(layer, "")
            for peer in peers:
                if peer is not None and peer == net and len(board_nets) > 1:
                    continue
                ev = _eval_rule_on_pair(
                    cond, net, resolved_classes[net], diff_pairs.get(net, ""),
                    peer, resolved_classes[peer] if peer is not None else None,
                    diff_pairs.get(peer, "") if peer is not None else None,
                    layer, alias,
                )
                if ev is True:
                    net_true = True
                    break
                if ev is None:
                    net_unknown = True
            if net_true:
                break
        if net_true:
            proven.add(net)
        elif net_unknown:
            possible.add(net)

    unresolved_reason = ""
    if cond["unsupported"]:
        unresolved_reason = "; ".join(cond["unsupported"])
    elif cond["geometric"] and possible:
        unresolved_reason = ""  # geometric/item predicate: possible match, not unsupported error
    return sorted(proven), sorted(possible), unresolved_reason


def _parse_drc_exclusion(entry, uuid_nets):
    """Inspect a KiCad drc_exclusions string and map any embedded UUIDs to board nets."""
    parts = [p.strip() for p in entry.split("|")]
    check_type = parts[0] if parts and parts[0] else "unknown"
    uuids = [p.lower() for p in parts if _UUID_RE.match(p)]
    proven = set()
    possible = set()
    unresolved_uuids = []
    for uid in uuids:
        info = uuid_nets.get(uid)
        if info is None:
            unresolved_uuids.append(uid)
        elif info["kind"] == "footprint":
            possible.update(info["nets"])
            if not info["nets"]:
                unresolved_uuids.append(uid)
        elif info["nets"]:
            proven.update(info["nets"])
        else:
            unresolved_uuids.append(uid)
    return {
        "check_type": check_type,
        "uuids": uuids,
        "proven_nets": sorted(proven),
        "possible_nets": sorted(possible - proven),
        "unresolved_uuids": unresolved_uuids,
    }


def _relative_order_inversions(old_keys, new_keys):
    """Return pairs (a, b) present in both lists whose relative order reversed."""
    common = [k for k in old_keys if k in set(new_keys)]
    new_pos = {k: i for i, k in enumerate(new_keys)}
    inversions = []
    for i in range(len(common)):
        for j in range(i + 1, len(common)):
            a, b = common[i], common[j]
            if new_pos[a] > new_pos[b]:
                inversions.append((a, b))
    return inversions


def _make_change(change_id, category, change_type, name, field, base_source, cand_source,
                 old_value, new_value, scope_status, scope_reason, proven_nets, possible_nets,
                 unresolved_reason, effective_limit_changes, diagnostics, required_file_hashes):
    payload = {
        "change_id": change_id,
        "category": category,
        "change_type": change_type,
        "name": name,
        "field": field,
        "old_value": old_value,
        "new_value": new_value,
    }
    change_sha = _canonical_sha256(payload)
    req_hashes = dict(required_file_hashes, change_sha256=change_sha)
    return {
        "change_id": change_id,
        "change_sha256": change_sha,
        "category": category,
        "change_type": change_type,
        "name": name,
        "field": field,
        "source": {"baseline": base_source, "candidate": cand_source},
        "old_value": old_value,
        "new_value": new_value,
        "scope_status": scope_status,
        "scope_reason": scope_reason,
        "proven_nets": sorted(set(proven_nets)),
        "possible_nets": sorted(set(possible_nets) - set(proven_nets)),
        "unresolved_reason": unresolved_reason,
        "effective_limit_changes": sorted(effective_limit_changes, key=_order),
        "diagnostics": sorted(set(diagnostics)),
        "approval": {
            "status": "missing",
            "reason": "",
            "reviewer": "",
            "date": "",
            "decision": "",
            "stale_reasons": [],
            "required_hashes": req_hashes,
        },
    }


def _load_rule_approvals(path):
    """Read a human-authored rule approval JSON file. Never modifies or grants approval."""
    data = _read_json(path, "rule approvals file")
    approvals = data.get("approvals")
    if approvals is None:
        approvals = []
    if not isinstance(approvals, list):
        raise ReviewRecordError(f"the rule approvals file {os.path.basename(path)}: 'approvals' must be a JSON list")
    out = []
    for idx, entry in enumerate(approvals):
        if not isinstance(entry, dict):
            raise ReviewRecordError(f"the rule approvals file {os.path.basename(path)}: entry {idx} is not a JSON object")
        out.append(entry)
    return out


def _apply_rule_approvals(changes, raw_approvals, board_sha256):
    """Bind explicit human approvals to exact rule changes and input hashes."""
    by_id = {}
    for entry in raw_approvals:
        # Board-level approvals never approve specific rule changes.
        if str(entry.get("scope", "")).lower() == "board" or not entry.get("change_id"):
            continue
        cid = str(entry["change_id"])
        by_id.setdefault(cid, []).append(entry)

    matched_ids = set()
    counts = Counter()
    for ch in changes:
        cid = ch["change_id"]
        req = ch["approval"]["required_hashes"]
        entries = by_id.get(cid)
        if not entries:
            counts["missing"] += 1
            continue
        matched_ids.add(cid)
        entry = entries[-1]
        reviewer = str(entry.get("reviewer") or "").strip()
        date = str(entry.get("date") or "").strip()
        decision = str(entry.get("decision") or "").strip().lower()
        reason = str(entry.get("reason") or "").strip()

        stale_reasons = []
        hash_fields = (
            ("change_sha256", req["change_sha256"]),
            ("baseline_project_sha256", req["baseline_project_sha256"]),
            ("baseline_custom_rules_sha256", req["baseline_custom_rules_sha256"]),
            ("candidate_project_sha256", req["candidate_project_sha256"]),
            ("candidate_custom_rules_sha256", req["candidate_custom_rules_sha256"]),
        )
        for key, expected in hash_fields:
            if key not in entry:
                stale_reasons.append(f"approval omits {key}")
            elif entry.get(key) != expected:
                stale_reasons.append(f"{key} does not match current input")
        if "board_sha256" in entry and entry.get("board_sha256") != board_sha256:
            stale_reasons.append("board_sha256 does not match current board")

        if stale_reasons:
            status = "stale"
        elif decision == "rejected":
            status = "rejected"
        elif decision == "approved":
            if not reviewer or not date or not reason:
                status = "incomplete"
            else:
                status = "approved"
        else:
            status = "incomplete"

        ch["approval"] = {
            "status": status,
            "reason": reason,
            "reviewer": reviewer,
            "date": date,
            "decision": decision,
            "stale_reasons": stale_reasons,
            "required_hashes": req,
        }
        counts[status] += 1

    stale_approvals = []
    for cid, entries in sorted(by_id.items()):
        if cid in matched_ids:
            continue
        for entry in entries:
            stale_approvals.append({
                "change_id": cid,
                "reviewer": str(entry.get("reviewer") or "").strip(),
                "date": str(entry.get("date") or "").strip(),
                "decision": str(entry.get("decision") or "").strip().lower(),
                "reason": str(entry.get("reason") or "").strip(),
                "stale_reasons": ["change_id does not match any current rule change"],
            })

    total = len(changes)
    summary = {
        "total_changes": total,
        "approved": counts["approved"],
        "missing": counts["missing"],
        "stale": counts["stale"],
        "incomplete": counts["incomplete"],
        "rejected": counts["rejected"],
        "unmatched_stale_approvals": len(stale_approvals),
        "board_approval_covers_rule_changes": False,
        "all_changes_approved": (total > 0 and counts["approved"] == total and len(stale_approvals) == 0),
    }
    return stale_approvals, summary


def _run_baseline_audit(router, board_path, base_pro_entry, base_dru_entry):
    """Run hyperroute --audit-board on a temporary copy of the board with the baseline rule files."""
    with tempfile.TemporaryDirectory(prefix="hr_base_audit_") as tmp:
        stem = os.path.join(tmp, "baseline")
        shutil.copyfile(board_path, stem + ".kicad_pcb")
        if base_pro_entry["status"] == "present":
            with open(stem + ".kicad_pro", "w", encoding="utf-8", newline="\n") as f:
                f.write(base_pro_entry["text"])
        if base_dru_entry["status"] == "present":
            with open(stem + ".kicad_dru", "w", encoding="utf-8", newline="\n") as f:
                f.write(base_dru_entry["text"])
        out = os.path.join(tmp, "audit.json")
        try:
            proc = kr.run_hidden([router, "--pcb-in", stem + ".kicad_pcb", "--audit-board", "--audit-json", out],
                                 capture_output=True, text=True)
        except OSError as exc:
            return None, f"cannot run baseline audit: {exc}"
        if proc.returncode not in (0, 2, 3) or not os.path.isfile(out):
            msg = vr._sanitize_text((proc.stderr or "").strip()[-400:])
            return None, f"baseline audit failed (exit {proc.returncode}): {msg}"
        return _read_json(out, "baseline audit file"), ""


def load_baseline_snapshot(baseline_project=None, baseline_custom_rules=None):
    """Load and hash-verify a separate baseline project and optional custom rules."""
    if baseline_project and baseline_project.endswith(".run.json"):
        if baseline_custom_rules:
            raise ReviewRecordError("--baseline-custom-rules cannot be combined with a baseline .run.json file")
        base_run = load_run(baseline_project)
        folder = os.path.dirname(os.path.abspath(baseline_project))
        bname = base_run["board"]
        pro_name = bname + ".kicad_pro"
        dru_name = bname + ".kicad_dru"
        pro_entry = _read_optional_rule_file(
            os.path.join(folder, pro_name) if pro_name in base_run["files"] else None,
            "baseline project",
            required=(pro_name in base_run["files"]),
        )
        dru_entry = _read_optional_rule_file(
            os.path.join(folder, dru_name) if dru_name in base_run["files"] else None,
            "baseline custom rules",
            required=(dru_name in base_run["files"]),
        )
        return {"source": "run_file", "project": pro_entry, "custom_rules": dru_entry}

    pro_entry = _read_optional_rule_file(baseline_project, "baseline project", required=bool(baseline_project))
    if baseline_custom_rules:
        dru_entry = _read_optional_rule_file(baseline_custom_rules, "baseline custom rules", required=True)
    elif baseline_project:
        companion = os.path.splitext(baseline_project)[0] + ".kicad_dru"
        dru_entry = _read_optional_rule_file(companion, "baseline custom rules", required=False)
    else:
        dru_entry = {"status": "absent", "name": None, "sha256": None, "path": None, "text": None}
    return {"source": "project_files", "project": pro_entry, "custom_rules": dru_entry}


def compare_rule_snapshots(board, base_snap, cand_snap, *, base_audit=None, cand_audit=None,
                           base_audit_source="none", cand_audit_source="file",
                           base_audit_error="", raw_approvals=None, board_sha256=None):
    """Compare a baseline and candidate rule snapshot on one board and return `rule_changes`."""
    copper_layers, layer_aliases, all_layers = _board_layer_info(board)
    board_nets = _collect_board_nets(board, base_audit, cand_audit)
    diff_pairs = _discover_diff_pairs(board_nets)
    uuid_nets = _board_uuid_nets(board)

    base_proj = _parse_project_snapshot(base_snap["project"], "baseline")
    cand_proj = _parse_project_snapshot(cand_snap["project"], "candidate")
    base_dru = _parse_dru_snapshot(base_snap["custom_rules"], "baseline", all_layers, copper_layers)
    cand_dru = _parse_dru_snapshot(cand_snap["custom_rules"], "candidate", all_layers, copper_layers)

    base_diag = _audit_diagnostics_summary(base_audit)
    cand_diag = _audit_diagnostics_summary(cand_audit)

    incomplete_reasons = []
    if base_audit_error:
        incomplete_reasons.append(base_audit_error)
    incomplete_reasons.extend(base_dru["parse_errors"])
    incomplete_reasons.extend(cand_dru["parse_errors"])
    if base_diag["file_error"]:
        incomplete_reasons.append(f"baseline audit kicad_rules file_error: {base_diag['file_error']}")
    if cand_diag["file_error"]:
        incomplete_reasons.append(f"candidate audit kicad_rules file_error: {cand_diag['file_error']}")
    for side_label, diag in (("baseline", base_diag), ("candidate", cand_diag)):
        for u in diag["unread_custom_rules"]:
            incomplete_reasons.append(f"{side_label} unread custom rule '{u['rule']}' (line {u['line']}): {u['reason']}")
    incomplete_reasons = sorted(set(incomplete_reasons))

    base_classes, base_near = _resolve_net_classes(board_nets, base_proj, base_audit)
    cand_classes, cand_near = _resolve_net_classes(board_nets, cand_proj, cand_audit)

    per_net_limits, per_net_possible, per_net_unresolved = _evaluate_effective_limits(
        board_nets, copper_layers, layer_aliases, diff_pairs,
        base_proj, base_dru, base_classes,
        cand_proj, cand_dru, cand_classes,
    )

    req_file_hashes = {
        "baseline_project_sha256": base_snap["project"]["sha256"],
        "baseline_custom_rules_sha256": base_snap["custom_rules"]["sha256"],
        "candidate_project_sha256": cand_snap["project"]["sha256"],
        "candidate_custom_rules_sha256": cand_snap["custom_rules"]["sha256"],
    }
    dru_invalid = base_dru["kicad_refuses_file"] or cand_dru["kicad_refuses_file"]

    changes = []

    def add_change(*args):
        changes.append(_make_change(*args, req_file_hashes))

    def limit_changes_for_nets(nets, limit_filter=None):
        rows = []
        for n in nets:
            for item in per_net_limits.get(n, []):
                if limit_filter is None or item["limit"] in limit_filter:
                    rows.append(item)
        return rows

    # 1. Board minima
    b_min_keys = sorted(set(base_proj["board_minima"]) | set(cand_proj["board_minima"]))
    bmin_to_limit = {
        "min_clearance": {"clearance_mm"},
        "min_track_width": {"track_width_mm"},
        "min_via_diameter": {"via_diameter_mm"},
        "min_through_hole_diameter": {"via_drill_mm"},
        "min_via_drill": {"via_drill_mm"},
    }
    for k in b_min_keys:
        ov = base_proj["board_minima"].get(k)
        nv = cand_proj["board_minima"].get(k)
        if ov == nv:
            continue
        ctype = "added" if ov is None else ("removed" if nv is None else "changed")
        b_src = f"project: board.design_settings.rules.{k}" if ov is not None else None
        c_src = f"project: board.design_settings.rules.{k}" if nv is not None else None
        lim_filter = bmin_to_limit.get(k)
        if lim_filter is not None and not dru_invalid:
            eff = limit_changes_for_nets(board_nets, lim_filter)
            proven = sorted({e["net"] for e in eff})
            poss = sorted(n for n in board_nets if (per_net_possible[n] & lim_filter) and n not in proven)
            unres = sorted(n for n in board_nets if (per_net_unresolved[n] & lim_filter) and n not in proven)
            if unres:
                status, reason, ureason = "unresolved", "custom rule condition prevents proving effective limit on all nets", "unresolved custom rule interaction"
                poss = sorted(set(poss) | set(unres))
            elif proven:
                status, reason, ureason = "proven", f"proven effective limit change on {len(proven)} net(s)", ""
            elif poss:
                status, reason, ureason = "possible", f"possible limit change on {len(poss)} net(s)", ""
            else:
                status, reason, ureason = "board_wide", "board minimum changed; all board nets are in scope (no net-class limit was overridden)", ""
                poss = list(board_nets)
        elif dru_invalid:
            eff, proven, poss = [], [], list(board_nets)
            status, reason, ureason = "unresolved", "custom rule file has an error; effective board scope cannot be proven", "; ".join(incomplete_reasons)
        else:
            eff, proven, poss = [], [], list(board_nets)
            status, reason, ureason = "board_wide", f"board setting '{k}' applies across the board", ""
        add_change(f"board_minimum:{k}", "board_minimum", ctype, k, k, b_src, c_src, ov, nv,
                   status, reason, proven, poss, ureason, eff, [])

    # 2. Net classes
    class_field_to_limit = {
        "clearance": {"clearance_mm"},
        "track_width": {"track_width_mm"},
        "via_diameter": {"via_diameter_mm"},
        "via_drill": {"via_drill_mm"},
    }
    all_class_names = sorted(set(base_proj["net_classes"]) | set(cand_proj["net_classes"]))
    for cname in all_class_names:
        bc = base_proj["net_classes"].get(cname)
        cc = cand_proj["net_classes"].get(cname)
        class_nets = sorted(n for n in board_nets if cname in base_classes[n] or cname in cand_classes[n])
        near = sorted(set(base_near.get(cname, [])) | set(cand_near.get(cname, [])))
        if bc is None or cc is None:
            ctype = "added" if bc is None else "removed"
            eff = limit_changes_for_nets(class_nets)
            proven = sorted({e["net"] for e in eff})
            if dru_invalid:
                status, reason, ureason = "unresolved", "custom rule file error prevents proving effective limits", "; ".join(incomplete_reasons)
                poss = list(board_nets)
            elif proven:
                status, reason, ureason = "proven", f"net class '{cname}' {ctype}; proven effective limit change on {len(proven)} net(s)", ""
                poss = [n for n in class_nets if n not in proven]
            elif class_nets:
                status, reason, ureason = "proven", f"net class '{cname}' {ctype}; affects {len(class_nets)} net(s)", ""
                proven, poss = class_nets, []
            elif near:
                status, reason, ureason = "unresolved", f"net class '{cname}' matches 0 board nets, with near-match candidates", f"slash near-match candidates: {', '.join(near)}"
                poss = near
            else:
                status, reason, ureason = "proven_unused", f"net class '{cname}' matches 0 board nets on both sides", ""
                poss = []
            add_change(f"net_class:{cname}", "net_class", ctype, cname, None,
                       f"project: net_settings.classes[{cname}]" if bc is not None else None,
                       f"project: net_settings.classes[{cname}]" if cc is not None else None,
                       bc, cc, status, reason, proven, poss, ureason, eff, [])
            continue

        for field in sorted(set(bc) | set(cc)):
            ov, nv = bc.get(field), cc.get(field)
            if ov == nv:
                continue
            ctype = "added" if ov is None else ("removed" if nv is None else "changed")
            lim_filter = class_field_to_limit.get(field)
            eff = limit_changes_for_nets(class_nets, lim_filter) if not dru_invalid else []
            proven = sorted({e["net"] for e in eff})
            poss = sorted(n for n in class_nets if n not in proven and (
                (lim_filter and bool(per_net_possible[n] & lim_filter)) or lim_filter is None
            ))
            unres = sorted(n for n in class_nets if lim_filter and bool(per_net_unresolved[n] & lim_filter) and n not in proven)
            if dru_invalid:
                status, reason, ureason = "unresolved", "custom rule file error prevents proving effective limits", "; ".join(incomplete_reasons)
                poss = sorted(set(class_nets) | set(board_nets))
            elif unres:
                status, reason, ureason = "unresolved", f"custom rule condition leaves effective limit unresolved for {len(unres)} net(s)", "unresolved custom rule override on class nets"
                poss = sorted(set(poss) | set(unres))
            elif proven:
                status, reason, ureason = "proven", f"proven effective {field} change on {len(proven)} net(s)", ""
            elif class_nets and lim_filter is None:
                status, reason, ureason = "possible", f"class '{cname}' field '{field}' changed for {len(class_nets)} net(s)", ""
                poss = class_nets
            elif class_nets:
                status, reason, ureason = "proven_no_effective_change", f"all {len(class_nets)} net(s) in '{cname}' are governed by a stricter board minimum or custom rule", ""
                poss = class_nets
            elif near:
                status, reason, ureason = "unresolved", f"class '{cname}' matches 0 board nets, with near-match candidates", f"slash near-match candidates: {', '.join(near)}"
                poss = near
            else:
                status, reason, ureason = "proven_unused", f"declared class '{cname}' matches 0 board nets on both sides", ""
                poss = []
            add_change(f"net_class:{cname}:{field}", "net_class", ctype, cname, field,
                       f"project: net_settings.classes[{cname}].{field}",
                       f"project: net_settings.classes[{cname}].{field}",
                       ov, nv, status, reason, proven, poss, ureason, eff, [])

    # 3. Net class assignments
    all_asg_nets = sorted(set(base_proj["netclass_assignments"]) | set(cand_proj["netclass_assignments"]))
    for net in all_asg_nets:
        ov = base_proj["netclass_assignments"].get(net)
        nv = cand_proj["netclass_assignments"].get(net)
        if ov == nv:
            continue
        ctype = "added" if ov is None else ("removed" if nv is None else "changed")
        on_board = net in board_nets
        eff = limit_changes_for_nets([net]) if (on_board and not dru_invalid) else []
        diags = []
        if dru_invalid:
            status, reason, ureason = "unresolved", "custom rule file error prevents proving effective limits", "; ".join(incomplete_reasons)
            proven, poss = ([net] if on_board else []), list(board_nets)
        elif on_board and eff:
            status, reason, ureason = "proven", f"net '{net}' reassigned; proven effective limit change", ""
            proven, poss = [net], []
        elif on_board:
            status, reason, ureason = "proven", f"net '{net}' class membership changed ({base_classes[net]} -> {cand_classes[net]})", ""
            proven, poss = [net], []
        else:
            # Check slash near-matches on board nets.
            cands = sorted(n for n in board_nets if n.lstrip("/") == net.lstrip("/") or n.rsplit("/", 1)[-1] == net)
            if cands:
                status, reason, ureason = "unresolved", f"assigned net '{net}' is not on the board; near-match candidates exist", f"slash near-match candidates: {', '.join(cands)}"
                proven, poss = [], cands
                diags.append(f"unmatched net assignment '{net}'; near-match candidates: {', '.join(cands)}")
            else:
                status, reason, ureason = "proven_unused", f"assigned net '{net}' is not present on this board", ""
                proven, poss = [], []
                diags.append(f"unmatched net assignment '{net}'")
        add_change(f"netclass_assignment:{net}", "netclass_assignment", ctype, net, "netclasses",
                   f"project: net_settings.netclass_assignments[{net}]" if ov is not None else None,
                   f"project: net_settings.netclass_assignments[{net}]" if nv is not None else None,
                   ov, nv, status, reason, proven, poss, ureason, eff, diags)

    # 4. Net class patterns (additions, removals, order changes)
    base_pat_keys = [(p["pattern"], p["netclass"]) for p in base_proj["netclass_patterns"]]
    cand_pat_keys = [(p["pattern"], p["netclass"]) for p in cand_proj["netclass_patterns"]]
    base_pat_counts = Counter(base_pat_keys)
    cand_pat_counts = Counter(cand_pat_keys)
    for pat_key in sorted(set(base_pat_keys) | set(cand_pat_keys)):
        bcnt, ccnt = base_pat_counts[pat_key], cand_pat_counts[pat_key]
        if bcnt == ccnt:
            continue
        pat_str, cls_name = pat_key
        ctype = "added" if bcnt == 0 else ("removed" if ccnt == 0 else "changed")
        matched = sorted(n for n in board_nets if _glob_match(pat_str, n, False))
        eff = limit_changes_for_nets(matched) if not dru_invalid else []
        proven = sorted({e["net"] for e in eff})
        if dru_invalid:
            status, reason, ureason = "unresolved", "custom rule file error prevents proving effective limits", "; ".join(incomplete_reasons)
            poss = list(board_nets)
        elif proven:
            status, reason, ureason = "proven", f"pattern '{pat_str}' -> '{cls_name}' {ctype}; proven effective limit change on {len(proven)} net(s)", ""
            poss = [n for n in matched if n not in proven]
        elif matched:
            status, reason, ureason = "proven", f"pattern '{pat_str}' -> '{cls_name}' {ctype}; matches {len(matched)} net(s)", ""
            proven, poss = matched, []
        else:
            status, reason, ureason = "proven_unused", f"pattern '{pat_str}' matches 0 board nets", ""
            poss = []
        b_idx = [i for i, k in enumerate(base_pat_keys) if k == pat_key]
        c_idx = [i for i, k in enumerate(cand_pat_keys) if k == pat_key]
        add_change(
            f"netclass_pattern:{pat_str}->{cls_name}", "netclass_pattern", ctype, pat_str, "netclass",
            f"project: net_settings.netclass_patterns[{b_idx[0]}]" if b_idx else None,
            f"project: net_settings.netclass_patterns[{c_idx[0]}]" if c_idx else None,
            {"pattern": pat_str, "netclass": cls_name, "count": bcnt} if bcnt else None,
            {"pattern": pat_str, "netclass": cls_name, "count": ccnt} if ccnt else None,
            status, reason, proven, poss, ureason, eff, [],
        )
    pat_inversions = _relative_order_inversions(base_pat_keys, cand_pat_keys)
    if pat_inversions:
        inv_pats = sorted({p for pair in pat_inversions for p in pair})
        matched = sorted({n for pat_str, _ in inv_pats for n in board_nets if _glob_match(pat_str, n, False)})
        eff = limit_changes_for_nets(matched) if not dru_invalid else []
        proven = sorted({e["net"] for e in eff})
        poss = [n for n in matched if n not in proven]
        status = "unresolved" if dru_invalid else ("proven" if proven else ("possible" if poss else "proven_unused"))
        reason = f"netclass pattern order changed for {len(pat_inversions)} pair(s)"
        ureason = "; ".join(incomplete_reasons) if dru_invalid else ""
        add_change(
            "netclass_pattern_order", "netclass_pattern", "order_changed", "netclass_patterns", "order",
            "project: net_settings.netclass_patterns", "project: net_settings.netclass_patterns",
            [{"pattern": p, "netclass": c} for p, c in base_pat_keys],
            [{"pattern": p, "netclass": c} for p, c in cand_pat_keys],
            status, reason, proven, poss if not dru_invalid else list(board_nets), ureason, eff, [],
        )

    # 5. Ordered custom rules (.kicad_dru)
    base_rules_by_key = {r["key"]: r for r in base_dru["rules"]}
    cand_rules_by_key = {r["key"]: r for r in cand_dru["rules"]}

    def rule_scope_for(rule, classes_map):
        return _dru_rule_match_scope(rule, board_nets, classes_map, diff_pairs, copper_layers, layer_aliases)

    for rkey in sorted(set(base_rules_by_key) | set(cand_rules_by_key)):
        br = base_rules_by_key.get(rkey)
        cr = cand_rules_by_key.get(rkey)
        if br is not None and cr is not None and br["canonical"] == cr["canonical"]:
            continue
        ctype = "added" if br is None else ("removed" if cr is None else "changed")
        b_prov, b_poss, b_unres = rule_scope_for(br, base_classes) if br is not None else ([], [], "")
        c_prov, c_poss, c_unres = rule_scope_for(cr, cand_classes) if cr is not None else ([], [], "")
        matched_all = sorted(set(b_prov) | set(c_prov))
        poss_all = sorted((set(b_poss) | set(c_poss)) - set(matched_all))
        unres_parts = [x for x in (b_unres, c_unres) if x]
        diags = []
        if br is not None:
            diags.extend(br["errors"])
        if cr is not None:
            diags.extend(cr["errors"])
        eff = limit_changes_for_nets(matched_all) if not dru_invalid else []
        eff_nets = sorted({e["net"] for e in eff})
        if dru_invalid:
            status = "unresolved"
            reason = "custom rule file has an error; KiCad 10 refuses the rule file, so effective scope is unresolved"
            ureason = "; ".join(sorted(set(unres_parts + incomplete_reasons)))
            proven, poss = [], list(board_nets)
        elif unres_parts:
            status = "unresolved"
            reason = f"custom rule '{rkey}' uses a condition or layer that cannot be evaluated completely"
            ureason = "; ".join(sorted(set(unres_parts)))
            proven = eff_nets
            poss = sorted((set(matched_all) | set(poss_all) | (set(board_nets) if not matched_all and not poss_all else set())) - set(proven))
        elif eff_nets:
            status = "proven"
            reason = f"custom rule '{rkey}' {ctype}; proven effective limit change on {len(eff_nets)} net(s)"
            ureason = ""
            proven = eff_nets
            poss = sorted((set(matched_all) | set(poss_all)) - set(proven))
        elif poss_all:
            status = "possible"
            reason = f"custom rule '{rkey}' {ctype}; geometric or item condition gives {len(poss_all)} possible net(s)"
            ureason = ""
            proven, poss = [], poss_all
        elif matched_all:
            status = "possible"
            reason = f"custom rule '{rkey}' {ctype}; matches {len(matched_all)} net(s) without a proven scalar limit change"
            ureason = ""
            proven, poss = [], matched_all
        else:
            status = "proven_unused"
            reason = f"custom rule '{rkey}' matches 0 board nets on both sides"
            ureason = ""
            proven, poss = [], []
        b_src = f"custom_rules: {base_snap['custom_rules']['name']} line {br['line']} (order {br['index']})" if br else None
        c_src = f"custom_rules: {cand_snap['custom_rules']['name']} line {cr['line']} (order {cr['index']})" if cr else None
        add_change(
            f"custom_rule:{rkey}", "custom_rule", ctype, rkey, None, b_src, c_src,
            br["canonical"] if br else None, cr["canonical"] if cr else None,
            status, reason, proven, poss, ureason, eff, diags,
        )

    # Check relative order changes among surviving custom rules.
    base_rule_order = [r["key"] for r in base_dru["rules"]]
    cand_rule_order = [r["key"] for r in cand_dru["rules"]]
    rule_inversions = _relative_order_inversions(base_rule_order, cand_rule_order)
    if rule_inversions:
        involved_keys = sorted({k for pair in rule_inversions for k in pair})
        old_order = [{"rule": r["key"], "index": r["index"], "priority": r["priority"]}
                     for r in base_dru["rules"] if r["key"] in involved_keys]
        new_order = [{"rule": r["key"], "index": r["index"], "priority": r["priority"]}
                     for r in cand_dru["rules"] if r["key"] in involved_keys]
        overlap_proven = set()
        overlap_possible = set()
        unres_parts = []
        for a, b in rule_inversions:
            ba_p, ba_q, ba_u = rule_scope_for(base_rules_by_key[a], base_classes)
            bb_p, bb_q, bb_u = rule_scope_for(base_rules_by_key[b], base_classes)
            ca_p, ca_q, ca_u = rule_scope_for(cand_rules_by_key[a], cand_classes)
            cb_p, cb_q, cb_u = rule_scope_for(cand_rules_by_key[b], cand_classes)
            unres_parts.extend(x for x in (ba_u, bb_u, ca_u, cb_u) if x)
            overlap_proven.update((set(ba_p) & set(bb_p)) | (set(ca_p) & set(cb_p)))
            overlap_possible.update(((set(ba_p) | set(ba_q)) & (set(bb_p) | set(bb_q)))
                                    | ((set(ca_p) | set(ca_q)) & (set(cb_p) | set(cb_q))))
        overlap_possible -= overlap_proven
        eff = limit_changes_for_nets(sorted(overlap_proven)) if not dru_invalid else []
        eff_nets = sorted({e["net"] for e in eff})
        if dru_invalid:
            status, reason, ureason = "unresolved", "custom rule order changed, but a rule file error leaves effective scope unresolved", "; ".join(sorted(set(unres_parts + incomplete_reasons)))
            proven, poss = [], list(board_nets)
        elif unres_parts:
            status, reason, ureason = "unresolved", "custom rule order changed for rules with unsupported conditions", "; ".join(sorted(set(unres_parts)))
            proven = eff_nets
            poss = sorted((overlap_proven | overlap_possible | set(board_nets)) - set(proven))
        elif eff_nets:
            status = "proven"
            reason = ("custom rule evaluation order changed (KiCad 10 applies later rules first on equal priority); "
                      f"proven effective limit change on {len(eff_nets)} net(s)")
            ureason = ""
            proven = eff_nets
            poss = sorted((overlap_proven | overlap_possible) - set(proven))
        elif overlap_proven or overlap_possible:
            status = "possible"
            reason = "custom rule evaluation order changed for overlapping rules"
            ureason = ""
            proven, poss = [], sorted(overlap_proven | overlap_possible)
        else:
            status = "proven_no_effective_change"
            reason = "reordered custom rules do not overlap on any board net"
            ureason = ""
            proven, poss = [], []
        label_pairs = ",".join(f"{a}<->{b}" for a, b in rule_inversions)
        add_change(
            f"custom_rule_order:{label_pairs}", "custom_rule", "order_changed",
            ", ".join(involved_keys), "order",
            f"custom_rules: {base_snap['custom_rules']['name']}",
            f"custom_rules: {cand_snap['custom_rules']['name']}",
            old_order, new_order, status, reason, proven, poss, ureason, eff, [],
        )

    # 6. DRC severities
    for key in sorted(set(base_proj["drc_severities"]) | set(cand_proj["drc_severities"])):
        ov = base_proj["drc_severities"].get(key)
        nv = cand_proj["drc_severities"].get(key)
        if ov == nv:
            continue
        eff_old = ov if ov is not None else DEFAULT_DRC_SEVERITIES.get(key)
        eff_new = nv if nv is not None else DEFAULT_DRC_SEVERITIES.get(key)
        ctype = "added" if ov is None else ("removed" if nv is None else "changed")
        weakened = (_SEVERITY_RANK.get(eff_new or "", 2) < _SEVERITY_RANK.get(eff_old or "", 2))
        if key in NET_DRC_CHECKS:
            if eff_new == "ignore":
                reason = f"DRC check '{key}' severity changed to ignore; affects all {len(board_nets)} board net(s)"
            elif weakened:
                reason = f"DRC check '{key}' severity weakened ({eff_old} -> {eff_new}); affects all {len(board_nets)} board net(s)"
            else:
                reason = f"DRC check '{key}' severity changed ({eff_old} -> {eff_new}); applies to all {len(board_nets)} board net(s)"
            proven = list(board_nets) if eff_new == "ignore" else []
            poss = [] if eff_new == "ignore" else list(board_nets)
            eff = ([{
                "net": n, "peer_net": None, "layer": None, "limit": f"drc_severity:{key}",
                "baseline_value": eff_old, "candidate_value": eff_new,
                "baseline_source": f"project: board.design_settings.rule_severities.{key}",
                "candidate_source": f"project: board.design_settings.rule_severities.{key}",
                "direction": "muted",
            } for n in board_nets] if eff_new == "ignore" else [])
            status = "board_wide"
        else:
            status = "board_wide"
            reason = f"board-level non-net DRC check '{key}' severity changed ({eff_old} -> {eff_new})"
            proven, poss, eff = [], [], []
        add_change(
            f"drc_severity:{key}", "drc_severity", ctype, key, "severity",
            f"project: board.design_settings.rule_severities.{key}" if ov is not None else None,
            f"project: board.design_settings.rule_severities.{key}" if nv is not None else None,
            ov, nv, status, reason, proven, poss, "", eff, [],
        )

    # 7. DRC exclusions
    base_excl = Counter(base_proj["drc_exclusions"])
    cand_excl = Counter(cand_proj["drc_exclusions"])
    for entry in sorted(set(base_excl) | set(cand_excl)):
        bcnt, ccnt = base_excl[entry], cand_excl[entry]
        if bcnt == ccnt:
            continue
        ctype = "added" if bcnt == 0 else ("removed" if ccnt == 0 else "changed")
        parsed = _parse_drc_exclusion(entry, uuid_nets)
        eid = _canonical_sha256({"exclusion": entry})[:12]
        eff = []
        if parsed["unresolved_uuids"] or (not parsed["uuids"] and not parsed["proven_nets"] and not parsed["possible_nets"]):
            status = "unresolved"
            if parsed["unresolved_uuids"]:
                ureason = f"exclusion UUID(s) not matched to net copper on board: {', '.join(parsed['unresolved_uuids'])}"
            else:
                ureason = "exclusion string has no board item UUID; affected nets cannot be bounded"
            reason = f"DRC exclusion ({parsed['check_type']}) {ctype}; affected scope is unresolved"
            proven = parsed["proven_nets"]
            poss = sorted((set(parsed["possible_nets"]) | set(board_nets)) - set(proven))
        elif parsed["proven_nets"]:
            status = "proven"
            reason = f"DRC exclusion ({parsed['check_type']}) {ctype}; hides finding on {', '.join(parsed['proven_nets'])}"
            ureason = ""
            proven = parsed["proven_nets"]
            poss = parsed["possible_nets"]
            if ctype == "added":
                for n in proven:
                    eff.append({
                        "net": n, "peer_net": None, "layer": None,
                        "limit": f"drc_exclusion:{parsed['check_type']}",
                        "baseline_value": "checked", "candidate_value": "excluded",
                        "baseline_source": None,
                        "candidate_source": "project: board.design_settings.drc_exclusions",
                        "direction": "muted",
                    })
        else:
            status = "possible"
            reason = f"DRC exclusion ({parsed['check_type']}) {ctype} on footprint item(s); possible nets listed"
            ureason = ""
            proven = []
            poss = parsed["possible_nets"]
        add_change(
            f"drc_exclusion:{eid}", "drc_exclusion", ctype, parsed["check_type"], "drc_exclusions",
            "project: board.design_settings.drc_exclusions" if bcnt else None,
            "project: board.design_settings.drc_exclusions" if ccnt else None,
            entry if bcnt else None, entry if ccnt else None,
            status, reason, proven, poss, ureason, eff, [],
        )

    changes.sort(key=lambda c: (c["category"], c["change_id"]))

    # Bind human approvals (never grants approval).
    stale_approvals, approval_summary = _apply_rule_approvals(changes, raw_approvals or [], board_sha256)

    # Build per-net summary table.
    affected_nets = []
    for net in board_nets:
        rel_changes = [c for c in changes if net in c["proven_nets"] or net in c["possible_nets"]]
        cls_changed = base_classes[net] != cand_classes[net]
        net_eff = list(per_net_limits.get(net, []))
        for c in rel_changes:
            for e in c["effective_limit_changes"]:
                if e["net"] == net and e not in net_eff:
                    net_eff.append(e)
        net_eff.sort(key=_order)
        if not rel_changes and not cls_changed and not net_eff and not per_net_unresolved[net] and not per_net_possible[net]:
            continue
        reasons = []
        has_unres = bool(per_net_unresolved[net]) or any(c["scope_status"] == "unresolved" for c in rel_changes)
        has_proven_lim = any(e["limit"] in ("clearance_mm", "track_width_mm", "via_diameter_mm", "via_drill_mm") for e in net_eff)
        has_muted = any(e["direction"] == "muted" for e in net_eff)
        if has_unres:
            nstatus = "unresolved"
        elif has_proven_lim:
            nstatus = "proven_limit_change"
        elif has_muted:
            nstatus = "check_weakened"
        elif any(net in c["possible_nets"] for c in rel_changes) or per_net_possible[net]:
            nstatus = "possible_change"
        else:
            nstatus = "membership_only"
        if cls_changed:
            reasons.append(f"classes: {', '.join(base_classes[net])} -> {', '.join(cand_classes[net])}")
        for e in net_eff:
            reasons.append(f"{e['limit']}: {e['baseline_value']} -> {e['candidate_value']} ({e['direction']})")
        for c in rel_changes:
            if c["scope_status"] == "unresolved" and c["unresolved_reason"]:
                reasons.append(f"{c['change_id']}: {c['unresolved_reason']}")
        affected_nets.append({
            "net": net,
            "status": nstatus,
            "baseline_classes": base_classes[net],
            "candidate_classes": cand_classes[net],
            "effective_limits": [{k: e[k] for k in ("limit", "peer_net", "layer", "baseline_value",
                                                    "candidate_value", "baseline_source", "candidate_source",
                                                    "direction")} for e in net_eff],
            "change_ids": sorted({c["change_id"] for c in rel_changes}),
            "reasons": sorted(set(reasons)),
        })

    files_differ = (
        base_snap["project"]["sha256"] != cand_snap["project"]["sha256"]
        or base_snap["custom_rules"]["sha256"] != cand_snap["custom_rules"]["sha256"]
    )
    if incomplete_reasons:
        overall_status = "incomplete"
    elif changes:
        overall_status = "changed"
    else:
        overall_status = "unchanged"

    if overall_status == "incomplete":
        approval_summary["all_changes_approved"] = False

    all_clear = (overall_status == "unchanged" and len(stale_approvals) == 0)

    return {
        "status": overall_status,
        "all_clear": all_clear,
        "formatting_only": (overall_status == "unchanged" and files_differ),
        "separate_from_drc_and_fab_tier": True,
        "incomplete_reasons": incomplete_reasons,
        "baseline": {
            "source": base_snap["source"],
            "project": {k: base_snap["project"][k] for k in ("status", "name", "sha256")},
            "custom_rules": {k: base_snap["custom_rules"][k] for k in ("status", "name", "sha256")},
            "audit_source": base_audit_source,
            "diagnostics": base_diag,
        },
        "candidate": {
            "source": cand_snap["source"],
            "project": {k: cand_snap["project"][k] for k in ("status", "name", "sha256")},
            "custom_rules": {k: cand_snap["custom_rules"][k] for k in ("status", "name", "sha256")},
            "audit_source": cand_audit_source,
            "diagnostics": cand_diag,
        },
        "changes": changes,
        "affected_nets": affected_nets,
        "stale_approvals": stale_approvals,
        "approval_summary": approval_summary,
    }


# ---- The record ----

def build_record(run_path, *, router=None, audit_path=None, baseline_project=None,
                 baseline_custom_rules=None, baseline_audit_path=None, rule_approvals_path=None,
                 compare_zone_fill_drc_flag=False, kicad_cli="kicad-cli",
                 include_anchors=False, review_notes=None, baseline_review=None, gerber_dir=None):
    """The record as a dict. Give `router`, the program that routed the board, or `audit_path`, an
    audit file of the routed board. Give `baseline_project` or `baseline_custom_rules` to compare
    design rules against a separate baseline snapshot (plan item 398). Pass
    `compare_zone_fill_drc_flag=True` to compare saved-fill versus refilled-zone KiCad DRC on
    temporary copies (plan item 414)."""
    has_baseline = bool(baseline_project or baseline_custom_rules)
    if (baseline_audit_path or rule_approvals_path) and not has_baseline:
        raise ReviewRecordError("--baseline-audit-json and --rule-approvals require --baseline-project "
                                "or --baseline-custom-rules")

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
        if "violations" not in data:
            data.update(violations=[], incomplete=True)
    route = _read_json(stem + ".route.json", "router report") if name + ".route.json" in run["files"] else {}
    board = vr.parse_kicad_pcb_file(stem + ".routed.kicad_pcb")

    rule_changes = None
    if has_baseline:
        base_snap = load_baseline_snapshot(baseline_project, baseline_custom_rules)
        cand_pro_name = name + ".kicad_pro"
        cand_dru_name = name + ".kicad_dru"
        cand_snap = {
            "source": "run_file",
            "project": _read_optional_rule_file(
                os.path.join(folder, cand_pro_name) if cand_pro_name in run["files"] else None,
                "candidate project",
                required=(cand_pro_name in run["files"]),
            ),
            "custom_rules": _read_optional_rule_file(
                os.path.join(folder, cand_dru_name) if cand_dru_name in run["files"] else None,
                "candidate custom rules",
                required=(cand_dru_name in run["files"]),
            ),
        }
        base_audit = None
        base_audit_source = "none"
        base_audit_error = ""
        if baseline_audit_path:
            base_audit = _read_json(baseline_audit_path, "baseline audit file")
            if base_audit.get("input_board_sha256") != files["output_board"]["sha256"]:
                raise ReviewRecordError("the baseline audit file is not of this routed board")
            base_audit_source = "file"
        elif router:
            base_audit, base_audit_error = _run_baseline_audit(
                router, stem + ".routed.kicad_pcb", base_snap["project"], base_snap["custom_rules"]
            )
            base_audit_source = "router"
        raw_approvals = _load_rule_approvals(rule_approvals_path) if rule_approvals_path else []
        rule_changes = compare_rule_snapshots(
            board, base_snap, cand_snap,
            base_audit=base_audit, cand_audit=audit,
            base_audit_source=base_audit_source,
            cand_audit_source="file" if audit_path else "router",
            base_audit_error=base_audit_error,
            raw_approvals=raw_approvals,
            board_sha256=files["output_board"]["sha256"],
        )

    rules, kicad_checks_opens = rules_section(stem, run, audit)
    drc = drc_difference(before, after)
    zone_fill_drc = None
    if compare_zone_fill_drc_flag:
        routed_pro = stem + ".routed.kicad_pro"
        pro_path = routed_pro if os.path.isfile(routed_pro) else (
            stem + ".kicad_pro" if os.path.isfile(stem + ".kicad_pro") else None)
        routed_dru = stem + ".routed.kicad_dru"
        dru_path = routed_dru if os.path.isfile(routed_dru) else (
            stem + ".kicad_dru" if os.path.isfile(stem + ".kicad_dru") else None)
        zone_fill_drc = compare_zone_fill_drc(
            stem + ".routed.kicad_pcb", board,
            project_path=pro_path,
            custom_rules_path=dru_path,
            severities=tuple(after.get("included_severities") or ("error",)),
            kicad_cli=kicad_cli,
        )
    companion = kr.schematic_copy(folder, name)
    erc = run_erc(companion)
    parity = interface_diff.review_parity(stem + ".routed.kicad_pcb", companion, erc, run["files"])
    errors = erc.pop("errors")
    nets = net_rows(board, after, route, kicad_checks_opens)
    verdict = audit.get("verdict") or {}
    score = run["score"]
    status = Counter(row["status"] for row in nets)
    record = {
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
        "rule_changes": rule_changes,
        "zone_fill_drc": zone_fill_drc,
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
        "schematic_parity": parity,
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
        "not_shown": not_shown(audit, drc, kicad_checks_opens, erc, rule_changes, zone_fill_drc, parity),
        "reviewer": {"name": "", "date": "", "decision": "", "comments": ""},
    }
    if gerber_dir is not None:
        try:
            record["gerber_freshness"] = gerber_freshness.check(stem + ".routed.kicad_pcb", gerber_dir, kicad_cli)
        except (ValueError, RuntimeError) as exc:
            raise ReviewRecordError(str(exc)) from exc
    if "rule_waivers" in audit:
        record["rule_waivers"] = _rule_waivers(audit["rule_waivers"], files["output_board"]["name"], board, folder)
    if include_anchors or review_notes or baseline_review:
        try:
            record["review_anchors"] = review_anchors.review(
                folder, run, board, record, audit, review_notes, baseline_review)
        except review_anchors.AnchorError as exc:
            raise ReviewRecordError(str(exc)) from exc
    return record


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


def _rule_changes_html(rc):
    """Render the design rule change comparison section (offline HTML, no script, no links)."""
    if rc is None:
        return ""
    status = rc["status"]
    app = rc["approval_summary"]
    parts = [
        "<h2>Changes to design rules</h2>",
        "<p>These findings are separate from the DRC difference and from disclosed fabrication tier checks. "
        "Zero new DRC violations do not prove compliance with the baseline rules.</p>",
        f'<p class="{"bad" if not rc["all_clear"] else ""}">Comparison status: {vr._esc(status)}. '
        f'All-clear: {"yes" if rc["all_clear"] else "no"}. '
        f'Changes: {len(rc["changes"])}. Affected nets: {len(rc["affected_nets"])}.</p>',
    ]
    if rc["formatting_only"]:
        parts.append("<p>Formatting-only edit: file hashes changed, but no design rule changed.</p>")
    if rc["incomplete_reasons"]:
        parts.append('<p class="bad">The comparison is incomplete and does not give an all-clear.</p>')
        parts.append(_list(rc["incomplete_reasons"]))

    def snap_rows(label, snap):
        return [
            (label, "Project", snap["project"]["status"], snap["project"]["name"], snap["project"]["sha256"]),
            (label, "Custom rules", snap["custom_rules"]["status"], snap["custom_rules"]["name"],
             snap["custom_rules"]["sha256"]),
        ]

    parts.append("<h3>Compared snapshots</h3>")
    parts.append(_table(("Side", "File", "Status", "Name", "SHA-256"),
                        snap_rows("Baseline", rc["baseline"]) + snap_rows("Candidate", rc["candidate"])))

    parts.append("<h3>Human approval for rule changes</h3>")
    parts.append("<p>Approval of the board alone does not approve a design rule change. Each rule change needs "
                 "an explicit reason and approval tied to the change hash and the four input hashes.</p>")
    parts.append(_table(
        ("Total changes", "Approved", "Missing", "Stale", "Incomplete", "Rejected", "Unmatched stale approvals"),
        [(app["total_changes"], app["approved"], app["missing"], app["stale"],
          app["incomplete"], app["rejected"], app["unmatched_stale_approvals"])],
    ))

    def fmt_limits(items):
        rows = []
        for e in items:
            peer = f" vs {e['peer_net']}" if e["peer_net"] else ""
            layer = f" [{e['layer']}]" if e["layer"] else ""
            rows.append(f"{e['net']}{peer}{layer}: {e['limit']} {_text(e['baseline_value'])} -> "
                        f"{_text(e['candidate_value'])} ({e['direction']})")
        return "; ".join(rows) if rows else None

    def fmt_approval(a):
        bits = [a["status"]]
        if a["reviewer"] or a["date"]:
            bits.append(f"{a['reviewer']} ({a['date']})")
        if a["reason"]:
            bits.append(a["reason"])
        if a["stale_reasons"]:
            bits.append("stale: " + "; ".join(a["stale_reasons"]))
        return "; ".join(bits)

    parts.append("<h3>Rule changes</h3>")
    change_rows = []
    for c in rc["changes"]:
        src = f"baseline: {_text(c['source']['baseline'])}; candidate: {_text(c['source']['candidate'])}"
        scope_note = c["scope_reason"]
        if c["unresolved_reason"]:
            scope_note = f"{scope_note} ({c['unresolved_reason']})"
        change_rows.append((
            c["category"], c["change_type"],
            f"{c['name']}.{c['field']}" if c["field"] else c["name"],
            _text(c["old_value"]), _text(c["new_value"]), src,
            f"{c['scope_status']}: {scope_note}",
            ", ".join(c["proven_nets"]) or None,
            ", ".join(c["possible_nets"]) or None,
            fmt_limits(c["effective_limit_changes"]),
            fmt_approval(c["approval"]),
        ))
    parts.append(_capped(
        ("Category", "Type", "Rule / Field", "Old value", "New value", "Sources", "Scope",
         "Proven nets", "Possible / unresolved nets", "Effective limit changes", "Approval"),
        change_rows,
    ))

    parts.append("<h3>Affected nets (design rules)</h3>")
    net_rows_html = []
    for n in rc["affected_nets"]:
        eff_text = "; ".join(
            f"{e['limit']}" + (f" vs {e['peer_net']}" if e["peer_net"] else "")
            + (f" [{e['layer']}]" if e["layer"] else "")
            + f": {_text(e['baseline_value'])} -> {_text(e['candidate_value'])} ({e['direction']})"
            for e in n["effective_limits"]
        ) or None
        net_rows_html.append((
            n["net"], n["status"], ", ".join(n["baseline_classes"]), ", ".join(n["candidate_classes"]),
            eff_text, ", ".join(n["change_ids"]), "; ".join(n["reasons"]),
        ))
    parts.append(_capped(
        ("Net", "Status", "Baseline classes", "Candidate classes", "Effective limit changes", "Changes", "Reasons"),
        net_rows_html,
    ))

    if rc["stale_approvals"]:
        parts.append("<h3>Stale or unmatched approvals</h3>")
        parts.append(_table(
            ("Change ID", "Reviewer", "Date", "Decision", "Reason", "Stale reasons"),
            [(s["change_id"], s["reviewer"], s["date"], s["decision"], s["reason"], "; ".join(s["stale_reasons"]))
             for s in rc["stale_approvals"]],
        ))
    return "\n".join(parts)


def _zone_fill_drc_html(zfd):
    """Render the saved-fill versus refilled-zone DRC section (offline HTML, no script, no links)."""
    if zfd is None:
        return ""
    parts = ["<h2>Saved-fill versus refilled-zone DRC</h2>"]
    if zfd["status"] == "no_zones":
        parts.append("<p>No copper zones are present on the routed board.</p>")
        return "\n".join(parts)
    if zfd["status"] != "complete":
        parts.append(f'<p class="bad">Comparison did not run: {vr._esc(zfd["reason"])}.</p>')
        return "\n".join(parts)
    stale = bool(zfd["stale_fill_detected"])
    parts.append(
        f'<p class="{"bad" if stale else ""}">Stale fill detected: {"yes" if stale else "no"}. '
        f'Saved fill violations: {zfd["saved"]["violations"]}. '
        f'Refilled violations: {zfd["refilled"]["violations"]}. '
        f'Saved-only: {len(zfd["saved_only"])}. Refilled-only: {len(zfd["refilled_only"])}. '
        f'Unchanged: {zfd["unchanged"]}.</p>'
    )
    parts.append(_table(
        ("Metric", "Value"),
        [
            ("KiCad version", zfd["kicad"]),
            ("Stale fill detected", stale),
            ("Saved fill violations", zfd["saved"]["violations"]),
            ("Refilled-zone violations", zfd["refilled"]["violations"]),
            ("Violations only in saved fill", len(zfd["saved_only"])),
            ("Violations introduced after refill", len(zfd["refilled_only"])),
            ("Unchanged violations", zfd["unchanged"]),
            ("Saved fill unconnected items", zfd["saved_unconnected"]),
            ("Refilled-zone unconnected items", zfd["refilled_unconnected"]),
        ],
    ))
    parts.append("<h3>Violations present only in saved fill</h3>")
    parts.append(_capped(("Type", "Description", "Items"), _violation_rows(zfd["saved_only"])))
    parts.append("<h3>Violations introduced only after refill</h3>")
    parts.append(_capped(("Type", "Description", "Items"), _violation_rows(zfd["refilled_only"])))
    check = zfd.get("stability")
    if check:
        parts.append("<h3>Second zone refill</h3>")
        parts.append(_table(("Pass", "Copper unions", "Teardrops", "Pad groups", "Pad contacts",
                             "DRC violations", "Open connections"),
                            [(i, p["copper_unions"], p["teardrops"], p["pad_groups"], p["pad_contacts"],
                              p["violations"], p["unconnected"])
                             for i, p in enumerate((check["pass_1"], check["pass_2"]), 1) if p]))
        parts.append(f'<p>Result: {vr._esc(check["status"])}. {vr._esc(check["reason"])}</p>')
        d = check["first_difference"]
        if d:
            parts.append(_table(("First difference", "Layer", "Net", "X (nm)", "Y (nm)", "Object"),
                                [(d["kind"], d["layer"], d["net"], d["x_nm"], d["y_nm"], d["object"])]))
    return "\n".join(parts)


def record_html(record):
    """The page. It has no script and no link to another file."""
    result, drc, rules = record["result"], record["drc"], record["rules"]
    rc = record.get("rule_changes")
    zfd = record.get("zone_fill_drc")
    parity = record["schematic_parity"]
    nets = sorted(record["nets"], key=lambda n: (n["status"] != "open", n["net"]))
    open_nets = result["nets"]["open"]
    new = "unknown" if drc.get("physical_verdict") == "unknown" else len(drc["new"])
    file_labels = (("source_board", "Board you gave"), ("input_board", "Input: the copy that was routed"),
                   ("project", "Project rules"), ("custom_rules", "Custom rules"), ("session", "Session"),
                   ("output_board", "Output: the routed board"))
    summary_rows = [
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
        ("Schematic parity", parity["status"]),
        ("Schematic parity violations", parity["parity_violations"]),
        ("Schematic net conflicts", parity["net_conflict_count"]),
        ("Schematic parity details", parity["detail"] or ", ".join(
            f"{k} ({v})" for k, v in sorted(parity["parity_types"].items()))),
        ("Audit findings", sum(s["finding_count"] or 0 for s in record["audit"]["sections"])),
        ("Audit reasons", ", ".join(record["audit"]["reasons"])),
    ]
    if rc is not None:
        summary_rows.extend([
            ("Design rule comparison", rc["status"]),
            ("Design rule changes", len(rc["changes"])),
            ("Design rule changes approved", f"{rc['approval_summary']['approved']} / {rc['approval_summary']['total_changes']}"),
            ("Affected nets (design rules)", len(rc["affected_nets"])),
        ])
    if zfd is not None:
        summary_rows.extend([
            ("Saved vs refilled zone DRC", zfd["status"]),
            ("Stale zone fill detected", zfd["stale_fill_detected"]),
            ("Violations only in saved fill", len(zfd["saved_only"])),
            ("Violations introduced after refill", len(zfd["refilled_only"])),
        ])
    parts = [
        f"<h1>Review record: {vr._esc(record['board'])}</h1>",
        "<p>A program made this page. It is not an approval. A person must complete the reviewer's fields.</p>",
        "<h2>Summary</h2>",
        f'<p class="{"bad" if open_nets else ""}">Nets that are open: {open_nets}.</p>',
        f'<p class="{"bad" if new else ""}">New DRC violations: {new}.</p>',
        (f'<p class="{"bad" if not rc["all_clear"] else ""}">Design rule comparison: {vr._esc(rc["status"])} '
         f'({len(rc["changes"])} change(s), {len(rc["affected_nets"])} affected net(s)).</p>') if rc is not None else "",
        (f'<p class="{"bad" if zfd["stale_fill_detected"] else ""}">Saved-fill vs refilled-zone DRC: '
         f'{vr._esc(zfd["status"])} (stale fill: {_text(zfd["stale_fill_detected"])}, '
         f'saved-only: {len(zfd["saved_only"])}, refilled-only: {len(zfd["refilled_only"])}).</p>')
        if zfd is not None else "",
        _table(("Result", "Value"), summary_rows),
        "<h3>Pads off the board</h3>",
        _capped(("Net", "Pad", "Reason", "X (mm)", "Y (mm)"),
                [[p.get(k) for k in ("net", "pad", "why", "x_mm", "y_mm")] for p in result["off_board_pads"]]),
        f"<details><summary>Notes of the router: {len(result['router_notes'])}</summary>"
        + _list(result["router_notes"]) + "</details>",
        _rule_changes_html(rc),
        _order_html(record["finding_order"]),
        _waiver_html(record.get("rule_waivers")),
        review_anchors.html(record.get("review_anchors"), _table),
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
        _zone_fill_drc_html(zfd),
        ("<h2>Gerber and drill files</h2><pre>"
         + vr._esc(gerber_freshness.summary(record["gerber_freshness"])) + "</pre>"
         if "gerber_freshness" in record else ""),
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


def check_output(json_path, html_path, protected=()):
    """Refuse to replace a file that is not a record, or a record that a person completed."""
    if not json_path.lower().endswith(".json") or not html_path.lower().endswith((".html", ".htm")):
        raise ReviewRecordError("--json must name a .json file and --html must name an .html file")
    for path in (json_path, html_path):
        if os.path.islink(path):
            raise ReviewRecordError("Do not use a symbolic link for the review record")
        if os.path.exists(path):
            if os.stat(path).st_nlink > 1 or any(src and os.path.samefile(path, src) for src in protected):
                raise ReviewRecordError("Use a separate output file for the review record")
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
    parser.add_argument("--baseline-project",
                        help="baseline .kicad_pro or .run.json file to compare design rules against")
    parser.add_argument("--baseline-custom-rules",
                        help="baseline .kicad_dru file (overrides companion .kicad_dru beside --baseline-project)")
    parser.add_argument("--baseline-audit-json",
                        help="optional audit JSON of the routed board under the baseline rules")
    parser.add_argument("--rule-approvals",
                        help="optional human-authored JSON file of approvals tied to exact rule changes and hashes")
    parser.add_argument("--compare-zone-fill-drc", action="store_true",
                        help="compare saved fills with KiCad DRC and check the copper after two refills on copies")
    parser.add_argument("--review-anchors", action="store_true", help="include the catalog of review targets")
    parser.add_argument("--check-gerber-freshness", metavar="DIR",
                        help="Compare the Gerber and drill files in DIR with the routed board")
    parser.add_argument("--review-notes", help="read a sidecar file with human review notes")
    parser.add_argument("--baseline-review", help="compare the notes with this earlier review record")
    parser.add_argument("--json", help="default: NAME.review.json beside the run file")
    parser.add_argument("--html", help="default: NAME.review.html beside the run file")
    args = parser.parse_args(argv)
    try:
        base = args.run_file[:-len(".run.json")] if args.run_file.endswith(".run.json") else args.run_file
        json_path, html_path = args.json or base + ".review.json", args.html or base + ".review.html"
        check_output(json_path, html_path, (args.baseline_review, args.review_notes))
        if args.check_gerber_freshness is not None:
            for path in (json_path, html_path):
                try:
                    gerber_freshness.protect_output(args.check_gerber_freshness, path)
                except ValueError as exc:
                    raise ReviewRecordError(str(exc)) from exc
        record = build_record(
            args.run_file, router=args.router, audit_path=args.audit_json,
            gerber_dir=args.check_gerber_freshness,
            baseline_project=args.baseline_project,
            baseline_custom_rules=args.baseline_custom_rules,
            baseline_audit_path=args.baseline_audit_json,
            rule_approvals_path=args.rule_approvals,
            compare_zone_fill_drc_flag=args.compare_zone_fill_drc,
            include_anchors=args.review_anchors, review_notes=args.review_notes, baseline_review=args.baseline_review,
        )
        for path, text in ((json_path, record_json(record)), (html_path, record_html(record))):
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
    except (ReviewRecordError, vr.VisualReportError, OSError) as exc:
        print(f"review_record.py: error: {exc}", file=sys.stderr)
        return 1
    summary = {"board": record["board"], "nets_open": record["result"]["nets"]["open"],
               "new_drc": None if record["drc"]["physical_verdict"] == "unknown" else len(record["drc"]["new"]),
               "findings": sum(s["finding_count"] or 0 for s in record["audit"]["sections"]),
               "json": json_path, "html": html_path}
    if record["rule_changes"] is not None:
        summary["rule_changes_status"] = record["rule_changes"]["status"]
        summary["rule_changes"] = len(record["rule_changes"]["changes"])
    if record["zone_fill_drc"] is not None:
        summary["zone_fill_drc_status"] = record["zone_fill_drc"]["status"]
        summary["stale_fill_detected"] = record["zone_fill_drc"]["stale_fill_detected"]
        if record["zone_fill_drc"]["stability"]:
            summary["zone_fill_stability"] = record["zone_fill_drc"]["stability"]["status"]
    if "gerber_freshness" in record:
        summary["gerber_freshness"] = record["gerber_freshness"]["status"]
    print(json.dumps(summary))
    return 0


if __name__ == "__main__":
    sys.exit(main())
