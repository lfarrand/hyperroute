#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests of the review record (plan item 277). They need no KiCad: small files stand in for a run."""
import contextlib
import hashlib
import copy
import io
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import kicad_roundtrip as kr  # noqa: E402
import review_record as rr  # noqa: E402

with open(os.path.join(TOOLS, "review_record.schema.json"), encoding="utf-8") as _f:
    SCHEMA = json.load(_f)
TYPES = {"object": dict, "array": list, "string": str, "boolean": bool, "null": type(None)}
KEYWORDS = {"$ref", "$schema", "$comment", "$defs", "title", "description", "type", "const", "enum", "anyOf",
            "pattern", "minimum", "required", "properties", "additionalProperties", "items"}


def schema_errors(value, schema, path="$"):
    """The errors of `value` against the JSON Schema keywords that the record's schema uses. An
    unknown keyword is an error, so that the schema cannot state a rule that no test applies."""
    errors = [f"{path}: keyword {k} is not tested" for k in set(schema) - KEYWORDS]
    if "$ref" in schema:
        return errors + schema_errors(value, SCHEMA["$defs"][schema["$ref"].rsplit("/", 1)[1]], path)
    if "anyOf" in schema and all(schema_errors(value, s, path) for s in schema["anyOf"]):
        errors.append(f"{path}: no alternative fits")
    if "const" in schema and value != schema["const"]:
        errors.append(f"{path}: not {schema['const']!r}")
    if "enum" in schema and value not in schema["enum"]:
        errors.append(f"{path}: {value!r} is not in the list")
    number = isinstance(value, (int, float)) and not isinstance(value, bool)
    if "type" in schema:
        names = schema["type"] if isinstance(schema["type"], list) else [schema["type"]]
        if not any((n == "number" and number) or (n == "integer" and number and isinstance(value, int))
                   or (n in TYPES and isinstance(value, TYPES[n])) for n in names):
            return errors + [f"{path}: {value!r} is not {names}"]
    if number and value < schema.get("minimum", value):
        errors.append(f"{path}: {value} is too small")
    if isinstance(value, str) and "pattern" in schema and not re.search(schema["pattern"], value):
        errors.append(f"{path}: {value!r} does not match")
    if isinstance(value, list) and "items" in schema:
        for i, item in enumerate(value):
            errors += schema_errors(item, schema["items"], f"{path}[{i}]")
    if isinstance(value, dict):
        errors += [f"{path}: {k} is missing" for k in schema.get("required", []) if k not in value]
        rest = schema.get("additionalProperties", True)
        for key, item in value.items():
            if key in schema.get("properties", {}):
                errors += schema_errors(item, schema["properties"][key], f"{path}.{key}")
            elif rest is False:
                errors.append(f"{path}: {key} is not permitted")
            elif isinstance(rest, dict):
                errors += schema_errors(item, rest, f"{path}.{key}")
    return errors


PADS = [("U1", "1", "GND", 1), ("U2", "1", "GND", 9), ("U1", "2", "/A{slash}B", 1), ("U2", "2", "/A{slash}B", 9),
        ("U1", "3", "OPEN", 1), ("U2", "3", "OPEN", 9), ("U1", "4", "ALONE", 1)]


def board_text(routed):
    pads = "".join(f'(footprint "X" (layer "F.Cu") (at {x} {i}) (property "Reference" "{ref}")'
                   f'(pad "{pin}" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "{net}")))\n'
                   for i, (ref, pin, net, x) in enumerate(PADS))
    copper = """(segment (start 1 0) (end 4 4) (width 0.2) (layer "B.Cu") (net "GND"))
(segment (start 4 4) (end 9 4) (width 0.2) (layer "F.Cu") (net "GND"))
(segment (start 9 4) (end 9 9) (width 0.2) (layer "F.Cu") (net "NO_PAD"))
(arc (start 0 0) (mid 1 1) (end 2 0) (width 0.2) (layer "F.Cu") (net "/A{slash}B"))
(via (at 4 4) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "GND"))
(via (at 9 9) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "NO_PAD"))
""" if routed else ""
    return ('(kicad_pcb (version 20260206) (generator "test")\n(layers (0 "F.Cu" signal) (2 "B.Cu" signal)'
            ' (25 "Edge.Cuts" user))\n' + pads + copper + ")\n")


def violation(kind, uuid, text="Clearance violation"):
    return {"type": kind, "severity": "error", "description": text,
            "items": [{"description": f"item {uuid}", "pos": {"x": 1.5, "y": 2}, "uuid": uuid}]}


def unconnected(net):
    return {"type": "unconnected_items", "severity": "error", "description": "Missing connection between items",
            "items": [{"description": f"Pad 3 [{net}] of U1 on F.Cu", "pos": {"x": 1, "y": 1}, "uuid": "p"}]}


def drc_report(violations, opens):
    return {"coordinate_units": "mm", "kicad_version": "10.0.9", "date": "2026-12-22T10:00:00", "source": "/tmp/x",
            "included_severities": ["error"],
            "ignored_checks": [{"key": "missing_courtyard", "description": "Footprint has no courtyard defined"}],
            "violations": violations, "unconnected_items": [unconnected(n) for n in opens]}


HOME = "/" + "home/someone"
ROUTE = {"input": HOME + "/demo.dsn", "seconds": 1.25, "connections": 3, "connections_routed": 2,
         "off_board_pads": [], "notes": ["read " + HOME + "/plan.json"],
         "unrouted_details": [{"net": "OPEN", "missing": 1, "reasons": ["no path"]},
                              {"net": "GONE", "missing": 1, "reasons": []}]}

AUDIT = {
    "schema_version": 1, "board_name": "demo.routed", "unverified_pad_shapes": False,
    "report_meta": {"checker_versions": {"hyperroute": "9.9.9"}},
    "verdict": {"verdict": "incomplete", "reasons": ["hygiene_findings=1"], "checks_not_run": ["impedance"]},
    "hygiene": {"counts": {"total": 1}, "pours": [], "repair": None,
                "findings": [{"kind": "stub", "net": "<b>GND</b>", "pos_mm": [1, 2]}]},
    "signal_integrity": {"check_impedance": "unavailable", "check_return_vias": "pass", "audited_net_count": 2,
                         "impedance_deviations": [], "reference_transitions": [{"status": "unknown"}],
                         "nested": {"findings": [1, 2]}},
    "drill_aspect": {"status": "partial", "findings": []},
    "future_audit": [{"row": 1}],
    "rule_coverage": {"net_classes": [{"name": "Default", "matched_net_count": 4}],
                      "diagnostics": [{"code": "unmatched", "severity": "warning", "object": "HV*",
                                       "message": "no net has this name", "candidate_nets": []}]},
    "stackup_impedances": [{"layer": "F.Cu", "topology": "microstrip", "stackup_ready": False,
                            "missing_fields": ["epsilon_r"], "refusal_reason": "no data"}],
    "finding_witnesses": {"electrical_intent_obligations": [
        {"status": "unassessed", "message": "Loads not supplied."}, {"status": "verified", "message": "no"}]},
}

FINDING = {"check": "open_pins", "severity": "", "reference": "U1", "pad": "3", "net": "<b>N</b>", "layer": "F.Cu",
           "other": "", "position_mm": [10, 8.5], "end_mm": None, "measured": None, "limit": None, "limit_kind": "",
           "units": "", "message": "Pin 3 <i>is</i> open."}
ORDER = {
    "groups": [{"group": "circuit_cannot_work", "title": "The circuit cannot work", "rows": 1, "findings": 1},
               {"group": "circuit_can_be_unreliable", "title": "The circuit can be unreliable", "rows": 0, "findings": 0},
               {"group": "quality_or_cost", "title": "Quality or cost", "rows": 1, "findings": 2}],
    "rows": [{"number": 1, "group": "circuit_cannot_work", "code": "pin.open_input", "object": "U1 pin 3", "count": 1,
              "findings": [FINDING]},
             {"number": 2, "group": "quality_or_cost", "code": "silkscreen_hazard", "object": "R1", "count": 2,
              "findings": [dict(FINDING, message="first", measured=0.12, limit=0.15, limit_kind="minimum", units="mm"),
                           dict(FINDING, message="second", position_mm=None)]}],
    "without_code": [{"check": "net_bounds", "failed": 2}],
}

PROJECT = {"board": {"design_settings": {"rules": {"min_clearance": 0.2, "min_track_width": 0.15,
                                                   "use_height_for_length_calcs": True, "text": "x"}}},
           "net_settings": {"classes": [{"name": "Default", "clearance": 0.2, "track_width": 0.25,
                                         "via_diameter": 0.6, "via_drill": 0.3}, {"name": "HV", "clearance": 1}]}}
CUSTOM = """(version 1)
(rule "hv" (condition "A.NetClass == 'HV'") (constraint clearance (min 1mm)))
(rule "skew" (constraint skew (max 1mm)))
(rule "silk" (severity ignore) (constraint silk_clearance (min 0.1mm)))
"""


class Run(unittest.TestCase):
    """A folder like the one that `kicad_roundtrip.py run` leaves."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = self.make(os.path.join(self.tmp.name, "a"))

    def path(self, name, folder=None):
        return os.path.join(folder or self.dir, name)

    def put(self, name, data, folder=None):
        with open(self.path(name, folder), "w", encoding="utf-8", newline="\n") as f:
            f.write(data if isinstance(data, str) else json.dumps(data))

    def load(self, name, folder=None):
        with open(self.path(name, folder), encoding="utf-8") as f:
            return json.load(f)

    def make(self, folder, options=("--threads", "2")):
        os.makedirs(folder)
        self.put("source.kicad_pcb", board_text(True), folder)
        self.put("router.exe", "a router", folder)
        for stem, routed in (("demo", False), ("demo.routed", True)):
            self.put(stem + ".kicad_pcb", board_text(routed), folder)
            self.put(stem + ".kicad_pro", PROJECT, folder)
            self.put(stem + ".kicad_dru", CUSTOM, folder)
        self.put("demo.ses", "(session demo)", folder)
        self.put("demo.route.json", ROUTE, folder)
        old, same = violation("silk_overlap", "u1"), violation("clearance", "u2")
        self.put("demo.unrouted.drc.json", drc_report([old, same], ["GND", "/A/B", "OPEN"]), folder)
        self.put("demo.routed.drc.json", drc_report([same, violation("clearance", "u3", "New <one>"),
                                                     violation("clearance", "u2")], ["OPEN"]), folder)
        self.finish(folder, options)
        return folder

    def finish(self, folder=None, options=("--threads", "2")):
        """Write the run file for the files as they are now, and an audit file that agrees."""
        folder = folder or self.dir
        names = [n for n in sorted(os.listdir(folder)) if n.startswith("demo") and not n.endswith(".run.json")]
        result = {"board": "demo", "router_exit": 2, "timed_out": False, "refill_baseline": False,
                  "refill_routed": True,
                  "score": {"connections": 3, "routed": 2, "unconnected": 1, "percent": 66.67, "off_board": 0}}
        kr.write_run_file(self.path("demo.run.json", folder), self.path("source.kicad_pcb", folder),
                          self.path("router.exe", folder),
                          kr.project_rules(self.path("demo.kicad_pcb", folder), for_routing=False),
                          list(options), result, [self.path(n, folder) for n in names] + ["", "not/there"])
        self.put("audit.json", dict(AUDIT, input_board_sha256=kr.file_sha256(
            self.path("demo.routed.kicad_pcb", folder))), folder)

    def record(self, **kwargs):
        kwargs.setdefault("audit_path", self.path("audit.json"))
        return rr.build_record(self.path("demo.run.json"), **kwargs)

    def main(self, *args, folder=None):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = rr.main([self.path("demo.run.json", folder), *args])
        return code, out.getvalue(), err.getvalue()

    def fails(self, text, **kwargs):
        with self.assertRaisesRegex(rr.ReviewRecordError, text):
            self.record(**kwargs)


class Record(Run):
    def test_the_record_fits_its_schema(self):
        record = self.record()
        self.assertEqual(schema_errors(json.loads(rr.record_json(record)), SCHEMA), [])

    def test_the_schema_finds_a_wrong_record(self):
        good = self.record()
        for change in (lambda r: r.pop("nets"), lambda r: r.update(extra=1), lambda r: r.update(schema_version=2),
                       lambda r: r["files"]["session"].update(sha256="x"), lambda r: r["nets"][0].update(pads=0),
                       lambda r: r["nets"][0].update(status="good"), lambda r: r["drc"].update(unchanged=True),
                       lambda r: r["files"].update(project=3), lambda r: r["drc"]["input"]["types"].update(a="1")):
            bad = copy.deepcopy(good)
            change(bad)
            self.assertTrue(schema_errors(bad, SCHEMA))
        self.assertTrue(schema_errors(1, {"maximum": 0}))

    def test_two_runs_in_two_folders_give_the_same_bytes(self):
        other = self.make(os.path.join(self.tmp.name, "b"))
        report = dict(drc_report([], []), **self.load("demo.routed.drc.json", other))
        report["date"], report["violations"] = "2027-01-01T00:00:00", report["violations"][::-1]
        self.put("demo.routed.drc.json", report, other)
        self.put("demo.route.json", dict(ROUTE, seconds=99, input="/tmp/other.dsn"), other)
        self.finish(other)
        for folder in (self.dir, other):
            self.assertEqual(self.main("--audit-json", self.path("audit.json", folder), folder=folder)[0], 0)
        for name in ("demo.review.json", "demo.review.html"):
            with open(self.path(name), "rb") as a, open(self.path(name, other), "rb") as b:
                self.assertEqual(a.read(), b.read())

    def test_no_local_path_and_no_date(self):
        record = self.record()
        for text in (rr.record_json(record), rr.record_html(record)):
            for private in (self.tmp.name, "/home/", "/tmp/", "2026-12-22"):
                self.assertNotIn(private, text)
        self.assertEqual(record["result"]["router_notes"], ["read plan.json"])

    def test_files_and_versions(self):
        record = self.record()
        for key, name in (("source_board", "source.kicad_pcb"), ("input_board", "demo.kicad_pcb"),
                          ("session", "demo.ses"), ("output_board", "demo.routed.kicad_pcb"),
                          ("project", "demo.kicad_pro"), ("custom_rules", "demo.kicad_dru")):
            self.assertEqual(record["files"][key], {"name": name, "sha256": kr.file_sha256(self.path(name))})
        self.assertEqual(record["versions"], {"hyperroute": "9.9.9", "kicad": "10.0.9",
                                              "router_sha256": kr.file_sha256(self.path("router.exe"))})

    def test_an_option_file_keeps_its_name_and_hash_but_not_its_folder(self):
        self.put("plan.json", "{}")
        plan = self.path("plan.json")
        self.finish(options=("--plan", plan, "--net-bounds=" + plan, "--threads=2", "--name", "/no/such/file"))
        options = self.record()["options"]
        self.assertEqual(options["router"], ["--plan", "plan.json", "--net-bounds=plan.json", "--threads=2",
                                             "--name", "/no/such/file"])
        self.assertEqual(options["files"], [{"name": "plan.json", "sha256": kr.file_sha256(plan)}] * 2)

    def test_the_reviewer_fields_are_empty(self):
        record = self.record()
        self.assertEqual(record["reviewer"], {"name": "", "date": "", "decision": "", "comments": ""})
        page = rr.record_html(record)
        for label in ("Name", "Date", "Decision", "Comments"):
            self.assertIn(f"<tr><td>{label}</td><td></td></tr>", page)

    def test_rules(self):
        rules = self.record()["rules"]
        self.assertEqual(rules["used_by_router"], ["--min-clearance-um", "200.0", "--class-clearance-um", "HV=1000.0"])
        self.assertEqual([(c["name"], c["nets"], c["clearance_mm"], c["via_drill_mm"]) for c in rules["net_classes"]],
                         [("Default", 4, 0.2, 0.3), ("HV", None, 1, None)])
        self.assertEqual([(b["name"], b["router_option"]) for b in rules["board_limits"]],
                         [("min_clearance", "--min-clearance-um"), ("min_track_width", None),
                          ("use_height_for_length_calcs", None)])
        self.assertEqual(rules["custom_rules"], [
            {"name": "hv", "constraints": ["clearance"], "ignored": False},
            {"name": "skew", "constraints": ["skew"], "ignored": False},
            {"name": "silk", "constraints": ["silk_clearance"], "ignored": True}])
        self.assertEqual(len(rules["not_supported"]), 1)
        self.assertIn("rule 'skew'", rules["not_supported"][0])
        self.assertEqual(rules["without_effect"][0]["object"], "HV*")

    def test_the_project_options_are_those_of_the_harness(self):
        self.put("all.kicad_pro", {"board": {"design_settings": {"rules": dict.fromkeys(rr.PROJECT_OPTIONS, 1)}}})
        self.assertEqual(sorted(kr._pro_rules(self.path("all.kicad_pro"))[::2]), sorted(rr.PROJECT_OPTIONS.values()))

    def test_a_board_without_a_project(self):
        for name in ("demo.kicad_pro", "demo.routed.kicad_pro", "demo.kicad_dru", "demo.routed.kicad_dru"):
            os.remove(self.path(name))
        self.finish()
        record = self.record()
        self.assertIsNone(record["files"]["project"])
        self.assertEqual((record["rules"]["custom_rules"], record["rules"]["board_limits"]), ([], []))
        self.assertEqual(schema_errors(record, SCHEMA), [])
        self.assertIn("<h2>Rules not supported</h2>", rr.record_html(record))


class Nets(Run):
    def rows(self, record=None):
        return {n["net"]: n for n in (record or self.record())["nets"]}

    def test_each_net_has_its_result(self):
        record = self.record()
        rows = self.rows(record)
        self.assertEqual(sorted(rows), ["/A/B", "ALONE", "GND", "OPEN"])
        self.assertEqual({k: v["status"] for k, v in rows.items()},
                         {"/A/B": "connected", "ALONE": "one pad", "GND": "connected", "OPEN": "open"})
        gnd = rows["GND"]
        self.assertEqual((gnd["pads"], gnd["tracks"], gnd["track_mm"], gnd["vias"], gnd["layers"]),
                         (2, 2, 10.0, 1, ["F.Cu", "B.Cu"]))
        self.assertAlmostEqual(rows["/A/B"]["track_mm"], 3.1416, delta=0.02)
        self.assertEqual((rows["OPEN"]["kicad_open"], rows["OPEN"]["router_missing"], rows["OPEN"]["reasons"]),
                         (1, 1, ["no path"]))
        self.assertEqual(record["result"]["nets"], {"connected": 2, "open": 1, "one pad": 1, "not checked": 0})
        self.assertEqual((record["result"]["kicad_connections"], record["result"]["kicad_open"]), (3, 1))

    def test_a_net_that_only_the_router_calls_open_is_open(self):
        self.put("demo.routed.drc.json", drc_report([], []))
        self.finish()
        self.assertEqual(self.rows()["OPEN"]["status"], "open")

    def test_a_list_that_kicad_cut_does_not_make_a_net_connected(self):
        self.put("demo.routed.drc.json", drc_report([], ["OPEN"] * 499))
        self.finish()
        rows = self.rows()
        self.assertEqual((rows["GND"]["status"], rows["GND"]["kicad_open"]), ("not checked", None))
        self.assertEqual((rows["OPEN"]["status"], rows["OPEN"]["kicad_open"]), ("open", 499))

    def test_a_project_that_hides_open_connections(self):
        project = copy.deepcopy(PROJECT)
        project["board"]["design_settings"]["rule_severities"] = {"unconnected_items": "ignore"}
        self.put("demo.kicad_pro", project)
        self.put("demo.routed.drc.json", drc_report([], []))
        self.finish()
        record = self.record()
        self.assertEqual(self.rows(record)["GND"]["status"], "not checked")
        self.assertTrue(any("KiCad finds open" in row for row in record["not_shown"]))

    def test_a_run_that_stopped_before_its_report(self):
        os.remove(self.path("demo.route.json"))
        self.finish()
        record = self.record()
        self.assertIsNone(record["result"]["router_connections"])
        self.assertEqual(self.rows(record)["OPEN"]["status"], "open")
        self.assertEqual(schema_errors(record, SCHEMA), [])


class Drc(Run):
    def test_the_difference_counts_equal_violations(self):
        drc = self.record()["drc"]
        self.assertEqual([v["items"][0]["description"] for v in drc["new"]], ["item u2", "item u3"])
        self.assertEqual([v["type"] for v in drc["removed"]], ["silk_overlap"])
        self.assertEqual((drc["unchanged"], drc["output"]["types"]), (1, {"clearance": 3}))
        self.assertEqual(drc["checks_off"][0]["key"], "missing_courtyard")

    def test_the_new_violations_are_those_of_the_benchmark(self):
        before, after = (self.load(f"demo.{n}.drc.json") for n in ("unrouted", "routed"))
        signatures = [{"signatures": [kr.violation_signature(v) for v in d["violations"]]} for d in (after, before)]
        self.assertEqual(len(self.record()["drc"]["new"]), len(kr.new_violations(*signatures)))

    def test_a_type_at_the_limit_of_kicad_is_named(self):
        self.put("demo.unrouted.drc.json", drc_report([violation("silk_overlap", str(i)) for i in range(199)]
                                                      + [violation("clearance", str(i)) for i in range(199)], []))
        self.finish()
        record = self.record()
        self.assertEqual(record["drc"]["input"]["types_at_limit"], ["silk_overlap"])
        self.assertIn("The full DRC difference for silk_overlap: KiCad stops its list at 199.", record["not_shown"])

    def test_reports_that_do_not_compare(self):
        for change, text in (({"coordinate_units": "in"}, "millimetres"), ({"kicad_version": "9.0.0"}, "versions")):
            self.put("demo.routed.drc.json", dict(drc_report([], []), **change))
            self.finish()
            self.fails(text)

    def test_a_report_with_only_open_connections(self):
        report = drc_report([], [])
        del report["violations"]
        self.put("demo.unrouted.drc.json", report)
        self.finish()
        record = self.record()
        self.assertEqual(record["drc"]["input"]["violations"], 0)
        self.assertEqual(record["drc"]["physical_verdict"], "unknown")
        self.assertIn("New DRC violations: unknown", rr.record_html(record))

    def test_physical_verdict_requires_both_reports(self):
        first = dict(drc_report([violation("clearance", "a")], []), included_severities=["error", "warning"])
        last = copy.deepcopy(first)
        item = last["violations"][0]["items"][0]
        item["uuid"] = "b"
        self.assertEqual(rr.drc_difference(first, last)["physical_verdict"], "clean")
        item.update(uuid="a", pos={"x": 5, "y": 2})
        self.assertEqual(rr.drc_difference(first, last)["physical_verdict"], "new")
        self.assertEqual(rr.drc_difference(dict(first, truncated=True), last)["physical_verdict"], "unknown")


class Audits(Run):
    def test_rule_waivers_never_change_a_live_failure(self):
        before = self.record()
        audit = self.load("audit.json")
        current = dict(anchor=dict(view="pcb", document="demo.routed.kicad_pcb", kind="net", net="GND"),
                       code="width", object_ids=["seg"], reviewer="", rationale="", geometry_digest="a" * 64,
                       rule_digest="b" * 64, fab_digest="c" * 64, net_class_digest="d" * 64)
        active = dict(current, reviewer="<Ada>", rationale="Keep <R1>")
        old = dict(active, geometry_digest="e" * 64)
        stale = dict(active, fab_digest="f" * 64)
        inputs = "".join(kr.file_sha256(self.path("demo.routed" + ext)) for ext in (".kicad_pro", ".kicad_dru"))
        digest = hashlib.sha256((inputs + "-").encode()).hexdigest()
        audit["rule_waivers"] = dict(schema_version=1, candidates=[current], active_waived=[active, old],
                                    source_digest=digest, stale_waiver=[stale])
        self.put("audit.json", audit)
        record = self.record()
        self.assertEqual(record["rule_waivers"], dict(schema_version=1, active_waived=[active],
                                                      stale_waiver=[stale, old]))
        self.assertEqual(schema_errors(record, SCHEMA), [])
        self.assertTrue(record["drc"]["new"])
        for key in ("drc", "audit", "result", "finding_order"):
            self.assertEqual(before[key], record[key])
        page = rr.record_html(record)
        for label in ("Active waivers", "Stale waivers", "&lt;Ada&gt;", "Keep &lt;R1&gt;"):
            self.assertIn(label, page)
        self.assertNotIn("<Ada>", page)
        audit["rule_waivers"]["source_digest"] = "0" * 64
        self.put("audit.json", audit)
        self.assertEqual(self.record()["rule_waivers"]["active_waived"], [])
        audit["rule_waivers"]["active_waived"][0]["reviewer"] = ""
        self.put("audit.json", audit)
        self.fails("Invalid rule waiver record")
        audit["rule_waivers"]["schema_version"] = True
        self.put("audit.json", audit)
        self.fails("Invalid rule waiver report")

    def test_each_section_is_in_the_record(self):
        audit = self.record()["audit"]
        rows = {s["key"]: s for s in audit["sections"]}
        self.assertEqual(sorted(rows), ["drill_aspect", "future_audit", "hygiene", "signal_integrity"])
        self.assertEqual((rows["hygiene"]["finding_count"], rows["hygiene"]["findings"][0]["list"]), (1, "findings"))
        self.assertEqual(rows["hygiene"]["facts"], {"counts.total": 1, "repair": None})
        self.assertEqual(rows["signal_integrity"]["not_checked"], ["check_impedance"])
        self.assertEqual(rows["signal_integrity"]["other_lists"], {"reference_transitions": 1, "nested.findings": 2})
        self.assertEqual(rows["drill_aspect"]["not_checked"], ["status"])
        self.assertEqual((rows["future_audit"]["finding_count"], rows["future_audit"]["data"]), (None, [{"row": 1}]))
        self.assertEqual((audit["source"], audit["verdict"]), ("file", "incomplete"))

    def test_regulator_feedback_keeps_the_pad_net_scope_and_evidence(self):
        feedback = [{"ref": "U1", "mpn": "REG", "equation": "divider", "status": "fail",
                     "scope": "pad_nets_only", "output_uv": [2928812, 3074849],
                     "findings": ["Output exceeds the required range"], "evidence": ["R1 20k from BOM"]}]
        self.put("audit.json", dict(self.load("audit.json"), regulator_feedback=feedback))
        rows = {s["key"]: s for s in self.record()["audit"]["sections"]}
        self.assertEqual(rows["regulator_feedback"]["data"], feedback)
        self.assertIsNone(rows["regulator_feedback"]["finding_count"])

    def test_via_stubs_count_only_limit_failures(self):
        end = {"net": "CLK", "length_um": 400, "limit_um": 350}
        section = {"status": "partial", "longest": [end], "exceeded": [end],
                   "unknown": [{"net": "D0", "reason": "no copper contact"}]}
        row, = rr.audit_rows({"via_stubs": section})
        self.assertEqual(row["finding_count"], 1)
        self.assertEqual(row["findings"], [dict(end, list="exceeded")])
        self.assertEqual(row["other_lists"], {"longest": 1, "unknown": 1})
        self.assertEqual(row["not_checked"], ["status"])

    def test_fab_profile_includes_via_protection_findings(self):
        data = copy.deepcopy(AUDIT)
        data["fab_profile"] = {
            "hard_limit_findings": [],
            "surcharge_findings": [],
            "via_protection_checked": True,
            "via_protection_findings": [{"code": "via_protection_not_offered", "type": "VI-b"}],
        }
        data["input_board_sha256"] = kr.file_sha256(self.path("demo.routed.kicad_pcb"))
        self.put("audit.json", data)
        rows = {s["key"]: s for s in self.record()["audit"]["sections"]}
        self.assertEqual(rows["fab_profile"]["finding_count"], 1)
        self.assertEqual(rows["fab_profile"]["findings"][0]["list"], "via_protection_findings")
        self.assertEqual(rows["fab_profile"]["other_lists"], {})

    def test_the_order_of_the_findings(self):
        # An older audit file does not have the order. The record says so.
        record = self.record()
        self.assertIsNone(record["finding_order"])
        self.assertTrue(any("The order of the findings" in row for row in record["not_shown"]))
        self.assertIn("The audit file does not have this order.", rr.record_html(record))

        self.put("audit.json", dict(self.load("audit.json"), finding_order=ORDER))
        record = self.record()
        self.assertEqual(record["finding_order"], ORDER)
        self.assertFalse(any("The order of the findings" in row for row in record["not_shown"]))
        self.assertNotIn("finding_order", [s["key"] for s in record["audit"]["sections"]])
        self.assertEqual(schema_errors(json.loads(rr.record_json(record)), SCHEMA), [])
        page = rr.record_html(record)
        for text in ("<tr><td>Findings: The circuit cannot work</td><td>1</td></tr>",
                     "<details open><summary>The circuit cannot work: 1 finding(s) in 1 row(s)</summary>",
                     "<details><summary>Quality or cost: 2 finding(s) in 1 row(s)</summary>",
                     "<td>1</td><td>U1 pin 3</td><td>1</td><td>Pin 3 &lt;i&gt;is&lt;/i&gt; open.</td>",
                     "<td>0.12 mm</td><td>minimum 0.15 mm</td><td>10, 8.5</td><td>silkscreen_hazard</td>",
                     "net_bounds: 2 failed result(s) have no finding code"):
            self.assertIn(text, page)
        self.assertLess(page.index("The circuit cannot work"), page.index("Nets connected"))
        self.assertNotIn("<i>is</i>", page)
        self.assertEqual([page.count(f"<summary>{g['title']}") for g in ORDER["groups"]], [1, 1, 1])
        self.assertLess(page.index("<summary>The circuit cannot work"), page.index("<summary>The circuit can be"))
        self.assertLess(page.index("<summary>The circuit can be"), page.index("<summary>Quality or cost"))

    def test_the_sections_agree_with_the_program(self):
        with open(os.path.join(ROOT, "src", "audit_report.cpp"), encoding="utf-8") as f:
            text = f.read()
        body = text[text.index("std::string format_unified_audit_json"):text.index("std::string render_unified_audit_html")]
        sections = set(re.findall(r'"  \\"([a-z_0-9]+)\\": ', body))
        self.assertIn("hygiene", sections)
        self.assertEqual((set(rr.AUDITS) | rr.NOT_AUDITS) - sections, set())
        # These have no common list of findings. The record keeps them whole.
        self.assertEqual(sections - set(rr.AUDITS) - rr.NOT_AUDITS,
                         {"commutation_loop_audit", "copper_density", "copper_overlap", "dft_coverage", "diff_channels",
                          "fab_weight_mask", "insulation", "kicad_rules",
                          "net_bounds", "passive_ratings", "pdn_cavity", "pdn_impedance", "placement_intent", "pour_connections",
                          "protection_checks", "regulator_feedback", "sense_tap_audit", "test_access", "unread_custom_rules", "via_currents",
                          "vmin_signoff"})

    def test_pour_connections_keeps_counts_and_refill_status(self):
        pours = [
            {"net": "GND", "copper": 1, "estimated": 39, "verified": 39, "refill_checked": True},
            {"net": "<3V3>", "copper": 0, "estimated": 4, "verified": 0, "refill_checked": False},
        ]
        self.put("audit.json", dict(self.load("audit.json"), pour_connections=pours))
        record = self.record()
        rows = {s["key"]: s for s in record["audit"]["sections"]}
        self.assertIn("pour_connections", rows)
        row = rows["pour_connections"]
        self.assertEqual(row["data"], pours)
        self.assertIsNone(row["finding_count"])
        self.assertEqual((row["facts"], row["findings"], row["not_checked"], row["other_lists"]), ({}, [], [], {}))
        serialized = json.loads(rr.record_json(record))
        self.assertEqual(schema_errors(serialized, SCHEMA), [])
        serialized_rows = {s["key"]: s for s in serialized["audit"]["sections"]}
        self.assertEqual(serialized_rows["pour_connections"]["data"], pours)
        page = rr.record_html(record)
        self.assertIn("pour_connections", page)
        self.assertIn("&lt;3V3&gt;", page)
        self.assertNotIn("<3V3>", page)
        self.assertIn("&quot;refill_checked&quot;: true", page)
        self.assertIn("&quot;verified&quot;: 39", page)

    def test_a_rule_that_the_audit_could_not_read(self):
        rule = {"constraint_type": "hole_size", "line": 3, "reason": "the condition cannot be read", "rule": "<b>Gap</b>"}
        audit = self.load("audit.json")
        audit.update(drc_violations=0, unread_custom_rules=[rule])
        self.put("audit.json", audit)
        record = self.record()
        rows = {s["key"]: s for s in record["audit"]["sections"]}
        self.assertEqual(rows["unread_custom_rules"]["data"], [rule])
        self.assertNotIn("drc_violations", rows)
        self.assertEqual(schema_errors(json.loads(rr.record_json(record)), SCHEMA), [])
        page = rr.record_html(record)
        self.assertIn("&lt;b&gt;Gap&lt;/b&gt;", page)
        self.assertNotIn("<b>Gap</b>", page)

    def test_what_the_record_does_not_show(self):
        record = self.record()
        page = rr.record_html(record)
        for text in ("Impedance:", "Thermal behaviour:", "Audit check that did not run: impedance.",
                     "Loads not supplied.", "Footprint has no courtyard defined", "KiCad warnings"):
            self.assertTrue(any(text in row for row in record["not_shown"]), text)
            self.assertIn(text, page)

    def router(self, body):
        """A program that stands in for hyperroute."""
        script = self.path("fake.py")
        self.put("fake.py", "import json, sys\nout = sys.argv[sys.argv.index('--audit-json') + 1]\n" + body)
        if os.name == "nt":
            self.put("fake.cmd", f'@"{sys.executable}" "{script}" %*\n')
            return self.path("fake.cmd")
        self.put("fake.sh", f'#!/bin/sh\nexec "{sys.executable}" "{script}" "$@"\n')
        os.chmod(self.path("fake.sh"), stat.S_IRWXU)
        return self.path("fake.sh")

    def use_router(self, router):
        run = self.load("demo.run.json")
        self.put("demo.run.json", dict(run, router_sha256=kr.file_sha256(router)))

    def test_the_router_of_the_run_makes_the_audit(self):
        router = self.router(f"open(out, 'w').write(open({self.path('audit.json')!r}).read())\nsys.exit(3)\n")
        self.fails("not the program that routed", audit_path=None, router=router)
        self.use_router(router)
        self.assertEqual(self.record(audit_path=None, router=router)["audit"]["source"], "router of this run")

    def test_an_audit_that_fails(self):
        router = self.router("print('bad board', file=sys.stderr)\nsys.exit(1)\n")
        self.use_router(router)
        self.fails(r"audit failed \(exit 1\): bad board", audit_path=None, router=router)
        with mock.patch.object(kr, "run_hidden", side_effect=OSError("no program")):
            self.fails("cannot run the audit: no program", audit_path=None, router=router)

    def test_an_audit_of_another_board(self):
        self.put("audit.json", dict(AUDIT, input_board_sha256="0" * 64))
        self.fails("not of this routed board")


def sheet(*names, version=20260306):
    return (f'(kicad_sch (version {version}) (generator "eeschema") (generator_version "10.0")'
            + "".join(f'(sheet (property "Sheetname" "s") (property "Sheetfile" "{n}"))' for n in names) + ")\n")


def erc_message(kind, *pins, **more):
    return dict({"type": kind, "severity": "error", "description": "Pin not connected",
                 "items": [{"description": p, "uuid": "u"} for p in pins]}, **more)


OPEN_PINS = {
    "status": "complete", "reason": "", "pins_checked": 4, "pins_without_type": 0,
    "findings": [{"code": "pin.open_input", "reference": "U1", "pad_name": "3", "pin_function": "-",
                  "pin_type": "input", "position_mm": [1, 2]}],
    "notes": [{"code": "pin.open_output", "reference": "A1", "pad_name": "4", "pin_function": "Y",
               "pin_type": "tri_state", "position_mm": [3, 4]}]}
ERC = {"kicad_version": "10.0.9", "ignored_checks": [{"key": "pin_not_driven"}, {"key": "footprint_link_issues"}],
       "sheets": [
           {"path": "/", "violations": [
               erc_message("pin_not_connected", "Symbol U1 Pin 3 [-, Input, Line]"),
               erc_message("lib_symbol_issues", "Symbol U9 [X]", severity="warning"),
               erc_message("pin_not_connected", "Symbol U7 Pin 1 [A, Input, Line]", excluded=True)]},
           {"path": "/sub/", "violations": [
               erc_message("pin_not_driven", "Symbol U1 Pin 3 [-, Input, Line]"),
               erc_message("pin_not_connected", "Symbol U1 Pin 5 [+, Input, Line]"),
               erc_message("pin_not_driven", "Symbol B2 Hidden pin A1 [EN, Input, Line]"),
               erc_message("pin_not_connected", "a new text of KiCad")]}]}


class OpenPins(Run):
    """The pins without a connection, from the board audit and from the ERC of the schematic."""

    def setUp(self):
        super().setUp()
        self.board = os.path.join(self.tmp.name, "project", "demo.kicad_pcb")
        os.makedirs(os.path.dirname(self.board))
        for name, text in (("demo.kicad_pcb", board_text(True)), ("demo.kicad_pro", '{"erc": {}}'),
                           ("demo.kicad_sch", sheet("sub.kicad_sch")), ("sub.kicad_sch", sheet())):
            self.put(name, text, os.path.dirname(self.board))

    def keep(self):
        return kr.keep_schematic(self.board, self.dir, "demo")

    def erc(self, report=ERC, code=0, refused=()):
        """The record with a stand-in for kicad-cli. It gives an error only for a refused sheet that it gets as
        the first sheet, as KiCad does."""
        def run(cmd, **_):
            if os.path.basename(cmd[-1]) in refused:
                return subprocess.CompletedProcess(cmd, 3, "", "Failed to load schematic")
            if report is not None:
                with open(cmd[cmd.index("--output") + 1], "w", encoding="utf-8") as f:
                    json.dump(report, f)
            return subprocess.CompletedProcess(cmd, code, "", "no " + HOME + "/x.kicad_sch")
        self.put("audit.json", dict(self.load("audit.json"), open_pins=OPEN_PINS))
        with mock.patch.object(kr, "run_hidden", side_effect=run) as self.cli:
            record = self.record()
        self.assertEqual(schema_errors(json.loads(rr.record_json(record)), SCHEMA), [])
        return record

    def not_run(self, text, **kwargs):
        record = self.erc(**kwargs)
        erc = record["open_pins"]["erc"]
        self.assertEqual((erc["status"], erc["messages"]), ("not run", None))
        self.assertIn(text, erc["reason"])
        self.assertNotIn("/home/", erc["reason"])
        self.assertTrue(any("(ERC) of the schematic did not run" in row for row in record["not_shown"]))
        self.assertIn("The ERC of the schematic did not run: ", rr.record_html(record))
        # The findings of the board audit stay.
        self.assertEqual([p["board"] for p in record["open_pins"]["pins"]], ["pin.open_input", "pin.open_output"])

    def test_one_pin_has_one_row(self):
        self.keep()
        record = self.erc()
        rows = record["open_pins"]["pins"]
        self.assertEqual([(r["reference"], r["pin"], r["board"], [e["type"] for e in r["erc"]]) for r in rows],
                         [("U1", "3", "pin.open_input", ["pin_not_connected", "pin_not_driven"]),
                          ("", "", None, ["pin_not_connected"]), ("B2", "A1", None, ["pin_not_driven"]),
                          ("U1", "5", None, ["pin_not_connected"]),
                          ("A1", "4", "pin.open_output", [])])
        self.assertEqual((rows[0]["pin_name"], rows[0]["x_mm"], rows[0]["y_mm"]), ("-", 1, 2))
        self.assertIn("a new text of KiCad", rows[1]["erc"][0]["description"])
        self.assertEqual(rows[2]["erc"][0]["sheet"], "/sub/")
        page = rr.record_html(record)
        self.assertIn("<h2>Pins without a connection</h2>", page)
        self.assertIn("Symbol B2 Hidden pin A1 [EN, Input, Line] (sheet /sub/)", page)

    def test_the_erc_counts_each_message_that_is_not_excluded(self):
        self.keep()
        record = self.erc()
        erc = record["open_pins"]["erc"]
        self.assertEqual((erc["status"], erc["kicad"], erc["messages"]), ("complete", "10.0.9", 6))
        self.assertEqual(erc["types"], {"lib_symbol_issues": 1, "pin_not_connected": 3, "pin_not_driven": 2})
        self.assertEqual([s["name"] for s in erc["sheets"]], ["demo.kicad_sch", "sub.kicad_sch"])
        self.assertEqual(erc["checks_off"], ["pin_not_driven"])
        self.assertIn("KiCad check that is off in the schematic: pin_not_driven.", record["not_shown"])
        folder = os.path.dirname(kr.schematic_copy(self.dir, "demo"))
        self.assertEqual(sorted(c.args[0][-1] for c in self.cli.call_args_list),
                         [os.path.join(folder, n) for n in ("demo.kicad_sch", "sub.kicad_sch")])

    def test_a_sheet_that_kicad_refuses_is_not_a_pass(self):
        self.keep()
        self.not_run("kicad-cli failed for sub.kicad_sch (exit 3): Failed to load schematic", refused=["sub.kicad_sch"])

    @unittest.skipUnless(shutil.which("kicad-cli"), "needs kicad-cli")
    def test_kicad_refuses_a_sheet_below_the_first_one(self):
        folder = os.path.dirname(self.board)
        head = ('(kicad_sch (version 20260306) (generator "eeschema") (generator_version "10.0") '
                '(uuid "00000000-0000-4000-8000-00000000000%d") (paper "A4") (lib_symbols)')
        self.put("demo.kicad_sch", head % 1 + ' (sheet (at 50 50) (size 20 20) (uuid "00000000-0000-4000-8000-000000000002")'
                 ' (property "Sheetname" "s" (at 50 49 0)) (property "Sheetfile" "sub.kicad_sch" (at 50 71 0))))\n', folder)
        good = head % 3 + "\n)\n"
        for text, status in ((good, "complete"), (good.replace("\n", "\n<<<<<<< HEAD\n", 1), "not run")):
            self.put("sub.kicad_sch", text, folder)
            self.keep()
            record = self.record()
            erc = record["open_pins"]["erc"]
            self.assertEqual(erc["status"], status, erc["reason"])
        self.assertIn("sub.kicad_sch (exit 3)", erc["reason"])
        self.assertTrue(any("sub.kicad_sch" in row for row in record["not_shown"]))

    def test_not_more_than_four_kicad_programs_run_at_one_time(self):
        names = [f"s{i}.kicad_sch" for i in range(9)]
        self.put("demo.kicad_sch", sheet(*names), os.path.dirname(self.board))
        for name in names:
            self.put(name, sheet(), os.path.dirname(self.board))
        self.keep()
        lock, active, most = threading.Lock(), [], []

        def run(cmd, **_):
            with lock:
                active.append(cmd)
                most.append(len(active))
            time.sleep(0.02)
            with lock:
                active.remove(cmd)
            return subprocess.CompletedProcess(cmd, 3, "", "")
        with mock.patch.object(kr, "run_hidden", side_effect=run):
            self.record()
        self.assertEqual(len(most), 10)
        self.assertLessEqual(max(most), 4)

    def test_an_erc_that_cannot_run_is_not_a_pass(self):
        self.not_run("no schematic")
        self.keep()
        self.not_run("exit 3", code=3)
        self.not_run("exit 0", report=None)
        with mock.patch.object(rr.noswig, "inspect_schematic_schema", return_value=dict(
                rr.noswig.inspect_schematic_schema(self.board), refusal_code="x", detail="too new")):
            self.not_run("too new")
        with mock.patch.object(kr, "run_hidden", side_effect=FileNotFoundError(2, "No such file")):
            erc = self.record()["open_pins"]["erc"]
        self.assertEqual((erc["status"], erc["reason"]), ("not run", "cannot run kicad-cli: No such file"))

    def test_pad_without_a_number_has_a_row(self):
        row = dict(OPEN_PINS["findings"][0], code="pin.missing_number", pad_name="")
        pins = rr.open_pin_rows({"open_pins": {"unnumbered": [row]}}, [])
        self.assertEqual([(p["board"], p["pin"]) for p in pins], [("pin.missing_number", "")])

    def test_sheet_root_is_an_option_of_the_run(self):
        args = ["tool", "run", self.board, self.dir, "hyperroute", "--erc-sheet-root"]
        with mock.patch.object(kr, "run", return_value={}) as run, contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaisesRegex(SystemExit, "requires a folder"):
                kr.main(args)
            self.assertEqual(kr.main(args + [self.tmp.name, "--threads", "1"]), 0)
            self.assertEqual(run.call_args.kwargs["erc_sheet_root"], self.tmp.name)
            self.assertEqual(run.call_args.args[3], ["--threads", "1"])

    def test_external_sheet_paths(self):
        shared = Path(self.tmp.name) / "shared"
        shared.mkdir()
        self.put("demo.kicad_sch", sheet("../shared/sub.kicad_sch"), Path(self.board).parent)
        self.put("sub.kicad_sch", sheet("child.kicad_sch", "child.kicad_sch"), shared)
        self.put("child.kicad_sch", sheet(), shared)
        self.keep()
        self.not_run("does not have these sheets: ../shared/sub.kicad_sch")
        self.cli.assert_not_called()
        kept = kr.keep_schematic(self.board, self.dir, "demo", shared)
        self.assertEqual([Path(x).name for x in kept],
                         ["demo.kicad_sch", "demo.sheet-1.kicad_sch", "demo.sheet-2.kicad_sch", "demo.kicad_pro"])
        self.assertEqual(Path(kept[1]).read_text().count("demo.sheet-2.kicad_sch"), 2)
        self.assertEqual(kr.keep_schematic(self.board, self.dir, "demo", shared), kept)
        self.put("sub.kicad_sch", sheet("/outside/child.kicad_sch"), Path(self.board).parent)
        self.put("demo.kicad_sch", sheet("sub.kicad_sch"), Path(self.board).parent)
        self.keep()
        self.not_run("absolute path or variable")
        self.cli.assert_not_called()
        self.put("demo.kicad_sch", sheet("../shared/sub.kicad_sch"), Path(self.board).parent)
        for name, reason in (("../private.kicad_sch", "outside"), ("no.kicad_sch", "absent"),
                             ("../project/demo.kicad_pro", "file type"), ("$HOME/child.kicad_sch", "variable")):
            self.put("sub.kicad_sch", sheet(name), shared)
            with self.assertRaisesRegex(SystemExit, reason):
                kr.keep_schematic(self.board, self.dir, "demo", shared)
            self.assertFalse(Path(kept[0]).exists())
        self.put("sub.kicad_sch", "(pcb)", shared)
        with self.assertRaisesRegex(SystemExit, "KiCad schematic"):
            kr.keep_schematic(self.board, self.dir, "demo", shared)
        with self.assertRaisesRegex(SystemExit, "does not exist"):
            kr.keep_schematic(self.board, self.dir, "demo", shared / "absent")
        self.put("sub.kicad_sch", sheet(), shared)
        with mock.patch.object(Path, "read_bytes", side_effect=PermissionError(13, "Permission denied")):
            with self.assertRaisesRegex(SystemExit, "Permission denied"):
                kr.keep_schematic(self.board, self.dir, "demo", shared)
        Path(self.board).with_suffix(".kicad_sch").unlink()
        self.assertEqual(kr.keep_schematic(self.board, self.dir, "demo", shared), [])

    @unittest.skipIf(os.name == "nt", "The test requires symbolic links.")
    def test_sheet_link_outside_the_permitted_folders(self):
        shared = Path(self.tmp.name) / "shared"
        shared.mkdir()
        self.put("demo.kicad_sch", sheet("../shared/sub.kicad_sch"), Path(self.board).parent)
        self.put("private.kicad_sch", sheet(), self.tmp.name)
        (shared / "sub.kicad_sch").symlink_to("../private.kicad_sch")
        with self.assertRaisesRegex(SystemExit, "outside"):
            kr.keep_schematic(self.board, self.dir, "demo", shared)

    @unittest.skipUnless(shutil.which("kicad-cli"), "needs kicad-cli")
    def test_live_external_sheet_erc(self):
        shared = Path(self.tmp.name) / "shared"
        shared.mkdir()
        head = ('(kicad_sch (version 20260306) (generator "eeschema") (generator_version "10.0") '
                '(uuid "00000000-0000-4000-8000-00000000000%d") (paper "A4") (lib_symbols)')
        root = (head % 1 + ' (sheet (at 50 50) (size 20 20) (uuid "00000000-0000-4000-8000-000000000002")'
                ' (property "Sheetname" "s" (at 50 49 0))'
                ' (property "Sheetfile" "../shared/sub.kicad_sch" (at 50 71 0))))')
        self.put("demo.kicad_sch", root, Path(self.board).parent)
        self.put("sub.kicad_sch", head % 3 + ")", shared)
        kr.keep_schematic(self.board, self.dir, "demo", shared)
        self.assertEqual(Path(self.board).with_suffix(".kicad_sch").read_text(), root)
        (shared / "sub.kicad_sch").unlink()
        erc = self.record()["open_pins"]["erc"]
        self.assertEqual(erc["status"], "complete", erc["reason"])
        self.assertEqual([s["name"] for s in erc["sheets"]], ["demo.kicad_sch", "demo.sheet-1.kicad_sch"])

    def test_the_erc_does_not_run_without_all_sheets(self):
        self.put("sub.kicad_sch", sheet("../other/far.kicad_sch", "gone.kicad_sch"), os.path.dirname(self.board))
        self.keep()
        self.not_run("does not have these sheets: ../other/far.kicad_sch, gone.kicad_sch")
        self.cli.assert_not_called()

    def test_a_new_run_does_not_keep_an_old_sheet(self):
        self.assertEqual([os.path.basename(p) for p in self.keep()],
                         ["demo.kicad_sch", "sub.kicad_sch", "demo.kicad_pro"])
        os.remove(os.path.join(os.path.dirname(self.board), "sub.kicad_sch"))
        self.keep()
        self.not_run("does not have these sheets: sub.kicad_sch")
        os.remove(self.board[:-len("pcb")] + "sch")
        self.assertEqual(self.keep(), [])
        self.not_run("no schematic")

    def test_a_run_keeps_the_schematic_and_its_hashes(self):
        out = os.path.join(self.tmp.name, "out")

        def prepare(board, outdir, reader=None):
            os.makedirs(outdir)
            self.put("demo.kicad_pcb", board_text(False), outdir)
            self.put("demo.dsn", "(pcb demo)", outdir)
            return self.path("demo.kicad_pcb", outdir), self.path("demo.dsn", outdir)

        def route(cmd, timeout):
            with open(cmd[cmd.index("--output") + 1], "w", encoding="utf-8") as f:
                f.write("(session demo)")
            return 0, "", ""
        score = {"connections": 3, "routed": 3, "unconnected": 0, "off_board": 0}
        with mock.patch.multiple(kr, prepare=prepare, run_tree=route, import_ses=mock.DEFAULT, original_routing=mock.DEFAULT,
                                 drc=mock.Mock(return_value={"signatures": [], "violations": 0}),
                                 scored=mock.Mock(return_value=(score, [])), copper_stats=mock.DEFAULT,
                                 class_width_issues=mock.DEFAULT):
            kr.run(self.board, out, "hyperroute", [])
        files = self.load("demo.run.json", out)["files"]
        for name in ("demo.kicad_sch", "sub.kicad_sch", "demo.kicad_pro"):
            source = kr.file_sha256(os.path.join(os.path.dirname(self.board), name))
            self.assertEqual(files.get("demo.schematic/" + name), source, name)
            self.assertEqual(kr.file_sha256(os.path.join(out, "demo.schematic", name)), source)

    def test_a_sheet_that_is_not_readable_does_not_stop_the_run(self):
        copy_file = shutil.copyfile
        for lost, text in (("sub.kicad_sch", "does not have these sheets: sub.kicad_sch"),
                           ("demo.kicad_sch", "or it was not readable")):
            def copyfile(source, target):
                if os.path.basename(source) == lost:
                    raise PermissionError(13, "Permission denied")
                return copy_file(source, target)
            err = io.StringIO()
            with mock.patch.object(shutil, "copyfile", copyfile), contextlib.redirect_stderr(err):
                kept = [os.path.basename(p) for p in self.keep()]
            self.assertIn("demo.kicad_pro", kept)
            self.assertNotIn(lost, kept)
            self.assertIn("cannot copy the schematic for the review record: Permission denied", err.getvalue())
            self.not_run(text)

    def test_two_parts_with_one_reference_both_get_the_error(self):
        note = dict(OPEN_PINS["findings"][0], position_mm=[8, 9])
        error = {"reference": "U1", "pin": "3", "type": "pin_not_driven", "severity": "error", "description": "x", "sheet": "/"}
        rows = rr.open_pin_rows({"open_pins": {"findings": [OPEN_PINS["findings"][0], note]}}, [error])
        self.assertEqual([(r["x_mm"], len(r["erc"])) for r in rows], [(1, 1), (8, 1)])

    def test_the_source_schematic_is_safe(self):
        with mock.patch.object(kr, "schematic_copy", return_value=self.board), self.assertRaises(SystemExit):
            self.keep()
        self.assertTrue(os.path.isfile(self.board[:-len("pcb")] + "sch"))

    def test_a_sheet_that_changed_after_the_run(self):
        kr.write_run_file(self.path("x.run.json"), self.board, self.path("router.exe"), [], [],
                          {"board": "demo", "router_exit": 0, "timed_out": False, "refill_baseline": False,
                           "refill_routed": False, "score": {}}, self.keep())
        self.assertIn("demo.schematic/sub.kicad_sch", rr.load_run(self.path("x.run.json"))["files"])
        self.put("demo.schematic/sub.kicad_sch", sheet() + " ")
        with self.assertRaisesRegex(rr.ReviewRecordError, "sub.kicad_sch"):
            rr.load_run(self.path("x.run.json"))


class Files(Run):
    def test_a_file_that_changed_after_the_run(self):
        self.put("demo.routed.kicad_pcb", board_text(False))
        self.fails(r"demo\.routed\.kicad_pcb is missing or changed")

    def test_files_that_are_not_those_of_a_run(self):
        os.remove(self.path("demo.ses"))
        self.finish()
        self.fails(r"does not have demo\.ses")
        for data, text in (("{", "cannot read the run file"), ("[]", "not a JSON object"), ({}, "not a run file")):
            self.put("demo.run.json", data)
            self.fails(text)

    def test_the_tool_does_not_replace_a_completed_record(self):
        audit = ("--audit-json", self.path("audit.json"))
        self.assertEqual(self.main(*audit)[0], 0)
        self.assertEqual(self.main(*audit)[0], 0)
        done = self.load("demo.review.json")
        done["reviewer"]["decision"] = "approved"
        self.put("demo.review.json", done)
        code, _, err = self.main(*audit)
        self.assertEqual(code, 1)
        self.assertIn("a reviewer completed demo.review.json", err)
        self.assertEqual(self.load("demo.review.json"), done)

    def test_the_tool_does_not_replace_another_file(self):
        audit = ("--audit-json", self.path("audit.json"))
        before = self.load("demo.route.json")
        code, _, err = self.main(*audit, "--json", self.path("demo.route.json"))
        self.assertEqual((code, "is not a review record" in err), (1, True))
        self.assertEqual(self.load("demo.route.json"), before)
        code, _, err = self.main(*audit, "--html", self.path("demo.ses"))
        self.assertEqual((code, "must name" in err), (1, True))

    def test_the_summary_line(self):
        code, out, _ = self.main("--audit-json", self.path("audit.json"))
        line = json.loads(out)
        self.assertEqual((code, line["nets_open"], line["new_drc"], line["findings"]), (0, 1, None, 1))
        for side in ("unrouted", "routed"):
            name = "demo." + side + ".drc.json"
            self.put(name, dict(self.load(name), included_severities=["error", "warning"]))
        self.finish()
        code, out, _ = self.main("--audit-json", self.path("audit.json"))
        self.assertEqual((code, json.loads(out)["new_drc"]), (0, 2))


class Page(Run):
    def test_the_page_is_safe_and_complete(self):
        record = self.record()
        page = rr.record_html(record)
        self.assertNotIn("<b>GND</b>", page)
        self.assertNotIn("New <one>", page)
        self.assertNotIn("<script", page)
        self.assertNotRegex(page, r"(?:src|href)=")
        for heading in ("Summary", "Reviewer", "What this record does not show", "Files and versions", "Options",
                        "Rules in use", "Rules not supported", "DRC difference against the input", "Stackup",
                        "Findings of each audit", "Result for each net"):
            self.assertIn(f"<h2>{heading}</h2>", page)
        self.assertIn("future_audit: the program has no summary for this audit", page)
        self.assertIn("<tr><td>Audit findings</td><td>1</td></tr>", page)
        self.assertLess(page.index("<td>OPEN</td>"), page.index("<td>GND</td>"))

    def test_the_page_has_a_row_for_each_pad_off_the_board_and_the_router_notes(self):
        record = self.record()
        record["result"]["off_board_pads"] = [
            {"net": "GND", "pad": "C20-1", "why": "outside the outline", "x_mm": 43.615, "y_mm": -111.865}]
        page = rr.record_html(record)
        self.assertIn("<td>Pads off the board</td><td>1</td>", page)
        self.assertIn("<td>GND</td><td>C20-1</td><td>outside the outline</td><td>43.615</td><td>-111.865</td>", page)
        self.assertIn("Notes of the router: 1</summary><ul><li>read plan.json</li></ul>", page)

    def test_the_page_names_the_rows_that_it_leaves_out(self):
        record = self.record()
        record["drc"]["new"] = record["drc"]["new"][:1] * (rr.MAX_PAGE_FINDINGS + 7)
        self.assertIn("The JSON file has 7 more.", rr.record_html(record))


class Harness(Run):
    def test_the_run_file_finds_a_router_on_the_path(self):
        with mock.patch.object(shutil, "which", return_value=self.path("router.exe")):
            kr.write_run_file(self.path("x.run.json"), self.path("source.kicad_pcb"), "hyperroute-on-path", [], [],
                              {"board": "demo", "router_exit": 0, "timed_out": False, "refill_baseline": False,
                               "refill_routed": False, "score": {}}, [])
        self.assertEqual(self.load("x.run.json")["router_sha256"],
                         kr.file_sha256(self.path("router.exe")))

    def import_twice(self, sessions):
        """The seeds that import_ses gives to KiCad for each session, from a stand-in pcbnew."""
        fake = mock.MagicMock()
        fake.LoadBoard.return_value.Zones.return_value = []
        seeds = []
        with mock.patch.object(kr, "use_no_swig", return_value=False), \
                mock.patch.object(kr, "_pcbnew", return_value=fake):
            for text in sessions:
                self.put("in.ses", text)
                fake.KIID.SeedGenerator.reset_mock()
                kr.import_ses(self.path("demo.kicad_pcb"), self.path("in.ses"), self.path("out.kicad_pcb"))
                calls = [c.args[0] for c in fake.KIID.SeedGenerator.call_args_list]
                self.assertEqual(len(calls), 2)
                seeds.append(calls[0])
        return seeds

    def test_the_import_seed_follows_the_input(self):
        one, two, other = self.import_twice(["(a)", "(a)", "(b)"])
        self.assertEqual(one, two)
        self.assertNotEqual(one, other)

    def test_the_input_copy_has_seeded_and_different_uuids(self):
        def make_footprint(sequence):
            it = iter(sequence)
            current = [next(it)]
            fp = mock.MagicMock()
            fp.m_Uuid.AsString.side_effect = lambda: current[0]
            def reset():
                current[0] = next(it)
            fp.ResetUuid.side_effect = reset
            return fp

        runs = [
            [make_footprint(["one"]), make_footprint(["one", "three"]), make_footprint(["two"])],
            [make_footprint(["one"]), make_footprint(["one", "one", "three"]), make_footprint(["two"])],
        ]
        fake = mock.MagicMock()
        fake.LoadBoard.return_value.GetFootprints.side_effect = runs
        with mock.patch.object(kr, "use_no_swig", return_value=False), \
                mock.patch.object(kr, "_pcbnew", return_value=fake), \
                mock.patch.object(kr, "strip_for_routing", return_value=[]), \
                mock.patch.object(kr, "export_dsn"):
            for _ in range(2):
                kr.prepare(self.path("demo.kicad_pcb"), self.path("out"))
        self.assertEqual([f.ResetUuid.call_count for f in runs[0]], [0, 1, 0])
        self.assertEqual([f.ResetUuid.call_count for f in runs[1]], [0, 2, 0])
        self.assertEqual(len({f.m_Uuid.AsString() for f in runs[1]}), 3)
        first, after, second, _ = [c.args[0] for c in fake.KIID.SeedGenerator.call_args_list]
        self.assertEqual(first, second)
        self.assertNotEqual(first, after)

    def test_an_import_that_fails(self):
        fake = mock.MagicMock()
        fake.ImportSpecctraSES.return_value = False
        with mock.patch.object(kr, "use_no_swig", return_value=False), \
                mock.patch.object(kr, "_pcbnew", return_value=fake), self.assertRaises(SystemExit):
            kr.import_ses(self.path("demo.kicad_pcb"), self.path("demo.ses"), self.path("out.kicad_pcb"))
        self.assertEqual(fake.KIID.SeedGenerator.call_count, 2)


@unittest.skipUnless(os.environ.get("KR_ROUTER") and shutil.which("kicad-cli"), "needs KR_ROUTER and kicad-cli")
class Live(unittest.TestCase):
    """KiCad must make UUIDs on each board: `cap_chain` has footprints that share a UUID, `esp_prog`
    gets temporary keepouts, and `fb_t2q_human` has items without a UUID."""

    def run_tool(self, *cmd):
        done = subprocess.run([sys.executable, *cmd], capture_output=True, text=True, timeout=600)
        self.assertEqual(done.returncode, 0, done.stderr)

    def test_the_input_copy_has_the_same_bytes(self):
        # KiCad's Windows Python ignores PYTHONPATH.
        script = "import sys; sys.path.insert(0, sys.argv[1]); import kicad_roundtrip as kr; kr.prepare(*sys.argv[2:])"
        for board in ("cap_chain", "esp_prog", "fb_t2q_human"):
            with self.subTest(board=board), tempfile.TemporaryDirectory() as tmp:
                source = os.path.join(ROOT, "bench", "corpus", "krt", board + ".kicad_pcb")
                hashes = []
                for name in ("a", "b"):
                    self.run_tool("-c", script, TOOLS, source, os.path.join(tmp, name))
                    hashes.append(kr.file_sha256(os.path.join(tmp, name, board + ".kicad_pcb")))
                self.assertEqual(hashes[0], hashes[1])

    def test_two_routed_runs_give_the_same_record(self):
        for board, open_connections in (("cap_chain", 0), ("esp_prog", 1)):
            with self.subTest(board=board), tempfile.TemporaryDirectory() as tmp:
                source = os.path.join(ROOT, "bench", "corpus", "krt", board + ".kicad_pcb")
                outputs = []
                for name in ("a", "b"):
                    out = os.path.join(tmp, name)
                    self.run_tool(os.path.join(TOOLS, "kicad_roundtrip.py"), "run", source, out, os.environ["KR_ROUTER"])
                    self.run_tool(os.path.join(TOOLS, "review_record.py"), os.path.join(out, board + ".run.json"),
                                  "--router", os.environ["KR_ROUTER"])
                    with open(os.path.join(out, board + ".review.json"), encoding="utf-8") as f:
                        text = f.read()
                    with open(os.path.join(out, board + ".review.html"), encoding="utf-8") as f:
                        outputs.append((text, f.read()))
                record = json.loads(outputs[0][0])
                self.assertEqual(record, json.loads(outputs[1][0]))
                self.assertEqual(outputs[0], outputs[1])
                self.assertEqual(schema_errors(record, SCHEMA), [])
                self.assertEqual((record["result"]["kicad_open"], record["drc"]["new"]), (open_connections, []))


def fixed_copper_board():
    """Two-layer board with fixed copper: SIG and GND tracks at 0.17 mm edge gap (0.37 mm center - 0.20 mm width)."""
    return """(kicad_pcb (version 20260206) (generator "test")
  (general (thickness 1.6)) (paper "A4")
  (layers (0 "F.Cu" signal) (4 "In1.Cu" signal "GND_PLANE") (6 "In2.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (net 0 "") (net 1 "SIG") (net 2 "GND") (net 3 "CLK") (net 4 "USB_P") (net 5 "USB_N")
  (gr_rect (start 0 0) (end 30 30) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts"))
  (footprint "X" (layer "F.Cu") (at 3 20) (uuid "00000000-0000-4000-8000-000000000010")
    (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "SIG") (uuid "00000000-0000-4000-8000-000000000011"))
    (pad "2" smd rect (at 0 2) (size 0.5 0.5) (layers "F.Cu") (net 2 "GND") (uuid "00000000-0000-4000-8000-000000000012"))
    (pad "3" smd rect (at 0 4) (size 0.5 0.5) (layers "F.Cu") (net 3 "CLK") (uuid "00000000-0000-4000-8000-000000000013"))
    (pad "4" smd rect (at 0 6) (size 0.5 0.5) (layers "F.Cu") (net 4 "USB_P") (uuid "00000000-0000-4000-8000-000000000014"))
    (pad "5" smd rect (at 0 8) (size 0.5 0.5) (layers "F.Cu") (net 5 "USB_N") (uuid "00000000-0000-4000-8000-000000000015")))
  (footprint "X" (layer "F.Cu") (at 25 20) (uuid "00000000-0000-4000-8000-000000000020")
    (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "SIG") (uuid "00000000-0000-4000-8000-000000000021"))
    (pad "2" smd rect (at 0 2) (size 0.5 0.5) (layers "F.Cu") (net 2 "GND") (uuid "00000000-0000-4000-8000-000000000022"))
    (pad "3" smd rect (at 0 4) (size 0.5 0.5) (layers "F.Cu") (net 3 "CLK") (uuid "00000000-0000-4000-8000-000000000023"))
    (pad "4" smd rect (at 0 6) (size 0.5 0.5) (layers "F.Cu") (net 4 "USB_P") (uuid "00000000-0000-4000-8000-000000000024"))
    (pad "5" smd rect (at 0 8) (size 0.5 0.5) (layers "F.Cu") (net 5 "USB_N") (uuid "00000000-0000-4000-8000-000000000025")))
  (segment (start 5 10) (end 15 10) (width 0.2) (layer "F.Cu") (net 1) (uuid "00000000-0000-4000-8000-000000000001"))
  (segment (start 5 10.37) (end 15 10.37) (width 0.2) (layer "F.Cu") (net 2) (uuid "00000000-0000-4000-8000-000000000002"))
)
"""


def base_project_398():
    return {
        "board": {
            "design_settings": {
                "rules": {
                    "min_clearance": 0.1,
                    "min_track_width": 0.1,
                    "min_via_diameter": 0.4,
                    "min_through_hole_diameter": 0.2,
                },
                "rule_severities": {"clearance": "error", "track_width": "error", "silk_overlap": "warning"},
                "drc_exclusions": [],
            }
        },
        "net_settings": {
            "meta": {"version": 5},
            "classes": [
                {"name": "Default", "clearance": 0.2, "track_width": 0.2, "via_diameter": 0.6,
                 "via_drill": 0.3, "priority": 2147483647},
                {"name": "Fine", "clearance": 0.15, "track_width": 0.15, "via_diameter": 0.5,
                 "via_drill": 0.25, "priority": 0},
                {"name": "UnusedHV", "clearance": 0.8, "track_width": 0.25, "priority": 1},
            ],
            "netclass_assignments": {"SIG": ["Default"], "GND": ["Fine"], "CLK": ["Fine"]},
            "netclass_patterns": [{"pattern": "USB_*", "netclass": "Fine"}],
        },
    }


class RuleChanges(Run):
    """Plan item 398: compare baseline and candidate design rules, affected nets, and approvals."""

    def setUp(self):
        super().setUp()
        self.base_dir = os.path.join(self.tmp.name, "baseline")
        self.cand_dir = os.path.join(self.tmp.name, "candidate")
        os.makedirs(self.base_dir)
        os.makedirs(self.cand_dir)

    def write_snapshot(self, folder, project, dru=None, *, clean_drc=True, extra_audit=None):
        """Write a complete run folder with fixed copper and zero new DRC violations by default."""
        pcb = fixed_copper_board()
        self.put("source.kicad_pcb", pcb, folder)
        self.put("router.exe", "a router", folder)
        for stem in ("demo", "demo.routed"):
            self.put(stem + ".kicad_pcb", pcb, folder)
            if project is not None:
                self.put(stem + ".kicad_pro", project, folder)
            elif os.path.exists(self.path(stem + ".kicad_pro", folder)):
                os.remove(self.path(stem + ".kicad_pro", folder))
            if dru is not None:
                self.put(stem + ".kicad_dru", dru, folder)
            elif os.path.exists(self.path(stem + ".kicad_dru", folder)):
                os.remove(self.path(stem + ".kicad_dru", folder))
        self.put("demo.ses", "(session demo)", folder)
        self.put("demo.route.json", {"connections": 2, "connections_routed": 2, "off_board_pads": [],
                                     "notes": [], "unrouted_details": []}, folder)
        drc = drc_report([], []) if clean_drc else drc_report([violation("clearance", "u1")], [])
        self.put("demo.unrouted.drc.json", drc, folder)
        self.put("demo.routed.drc.json", drc, folder)
        self.finish(folder)
        audit = dict(AUDIT, input_board_sha256=kr.file_sha256(self.path("demo.routed.kicad_pcb", folder)))
        if extra_audit:
            audit.update(extra_audit)
        self.put("audit.json", audit, folder)

    def compare(self, base_proj, cand_proj, base_dru=None, cand_dru=None, *,
                use_run_baseline=False, approvals=None, base_audit=None, cand_audit=None):
        self.write_snapshot(self.base_dir, base_proj, base_dru, extra_audit=base_audit)
        self.write_snapshot(self.cand_dir, cand_proj, cand_dru, extra_audit=cand_audit)
        kwargs = {"audit_path": self.path("audit.json", self.cand_dir)}
        if use_run_baseline:
            kwargs["baseline_project"] = self.path("demo.run.json", self.base_dir)
        elif base_proj is not None:
            kwargs["baseline_project"] = self.path("demo.kicad_pro", self.base_dir)
        elif base_dru is not None:
            kwargs["baseline_custom_rules"] = self.path("demo.kicad_dru", self.base_dir)
        if base_audit is not None:
            kwargs["baseline_audit_path"] = self.path("audit.json", self.base_dir)
        if approvals is not None:
            app_path = self.path("approvals.json", self.tmp.name)
            with open(app_path, "w", encoding="utf-8", newline="\n") as f:
                json.dump(approvals, f)
            kwargs["rule_approvals_path"] = app_path
        rec = rr.build_record(self.path("demo.run.json", self.cand_dir), **kwargs)
        self.assertEqual(schema_errors(json.loads(rr.record_json(rec)), SCHEMA), [])
        page = rr.record_html(rec)
        self.assertNotIn("<script", page)
        self.assertNotRegex(page, r"(?:src|href)=")
        self.assertNotIn(self.tmp.name, rr.record_json(rec))
        self.assertNotIn(self.tmp.name, page)
        return rec, page

    def test_unchanged_control_gives_all_clear(self):
        proj = base_project_398()
        dru = '(version 1)\n(rule "sig_min" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.2mm)))\n'
        rec, page = self.compare(proj, copy.deepcopy(proj), dru, dru, use_run_baseline=True)
        rc = rec["rule_changes"]
        self.assertEqual((rc["status"], rc["all_clear"], rc["formatting_only"]), ("unchanged", True, False))
        self.assertEqual((rc["changes"], rc["affected_nets"]), ([], []))
        self.assertIn("Comparison status: unchanged. All-clear: yes.", page)

    def test_formatting_only_edit_gives_no_rule_change(self):
        base_proj = base_project_398()
        # Write candidate project with different key order, whitespace, and trailing zero (0.2 -> 0.2000).
        cand_pro_text = json.dumps(base_proj, indent=4, sort_keys=False).replace("0.2,", "0.2000,") + "\n\n"
        base_dru = '(version 1)\n(rule "sig_min" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.20mm)))\n'
        cand_dru = ('# Formatting comment\n(version 1)\n\n'
                    '  (rule "sig_min"\n'
                    '    (severity error)\n'
                    '    (condition "A.NetName==\'SIG\'")\n'
                    '    (constraint clearance (min 200um)))\n')
        rec, page = self.compare(base_proj, cand_pro_text, base_dru, cand_dru)
        rc = rec["rule_changes"]
        self.assertEqual((rc["status"], rc["all_clear"], rc["formatting_only"]), ("unchanged", True, True))
        self.assertEqual((rc["changes"], rc["affected_nets"]), ([], []))
        self.assertNotEqual(rc["baseline"]["project"]["sha256"], rc["candidate"]["project"]["sha256"])
        self.assertNotEqual(rc["baseline"]["custom_rules"]["sha256"], rc["candidate"]["custom_rules"]["sha256"])
        self.assertIn("Formatting-only edit", page)

    def test_seeded_1_reduce_class_clearance_from_0_20_to_0_15(self):
        base_proj = base_project_398()
        cand_proj = copy.deepcopy(base_proj)
        cand_proj["net_settings"]["classes"][0]["clearance"] = 0.15
        rec, page = self.compare(base_proj, cand_proj)
        rc = rec["rule_changes"]
        self.assertEqual(rec["drc"]["new"], [])
        self.assertEqual((rc["status"], rc["all_clear"]), ("changed", False))
        self.assertEqual([c["change_id"] for c in rc["changes"]], ["net_class:Default:clearance"])
        ch = rc["changes"][0]
        self.assertEqual((ch["old_value"], ch["new_value"], ch["scope_status"]), (0.2, 0.15, "proven"))
        self.assertEqual(ch["proven_nets"], ["SIG"])
        self.assertEqual(ch["approval"]["status"], "missing")
        self.assertTrue(any(e["net"] == "SIG" and e["limit"] == "clearance_mm"
                            and e["baseline_value"] == 0.2 and e["candidate_value"] == 0.15
                            and e["direction"] == "relaxed" for e in ch["effective_limit_changes"]))
        self.assertEqual([n["net"] for n in rc["affected_nets"]], ["SIG"])
        self.assertEqual(rc["affected_nets"][0]["status"], "proven_limit_change")
        for text in ("<h2>Changes to design rules</h2>", "Default.clearance", "0.2", "0.15", "SIG", "missing"):
            self.assertIn(text, page)

    def test_seeded_2_reassign_net_to_looser_class(self):
        base_proj = base_project_398()
        cand_proj = copy.deepcopy(base_proj)
        cand_proj["net_settings"]["netclass_assignments"]["SIG"] = ["Fine"]
        rec, page = self.compare(base_proj, cand_proj)
        rc = rec["rule_changes"]
        self.assertEqual(rec["drc"]["new"], [])
        self.assertEqual((rc["status"], rc["all_clear"]), ("changed", False))
        self.assertEqual([c["change_id"] for c in rc["changes"]], ["netclass_assignment:SIG"])
        ch = rc["changes"][0]
        self.assertEqual((ch["old_value"], ch["new_value"], ch["proven_nets"]), (["Default"], ["Fine"], ["SIG"]))
        self.assertTrue(any(e["net"] == "SIG" and e["baseline_value"] == 0.2 and e["candidate_value"] == 0.15
                            and e["direction"] == "relaxed" for e in ch["effective_limit_changes"]))
        self.assertIn("netclass_assignment", page)
        self.assertIn("SIG", page)

    def test_seeded_3_reverse_two_overlapping_custom_rules(self):
        proj = base_project_398()
        # KiCad 10 applies later rules first on equal priority: loose then strict -> 0.20 mm; strict then loose -> 0.15 mm.
        base_dru = (
            '(version 1)\n'
            '(rule "loose" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.15mm)))\n'
            '(rule "strict" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.20mm)))\n'
        )
        cand_dru = (
            '(version 1)\n'
            '(rule "strict" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.20mm)))\n'
            '(rule "loose" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.15mm)))\n'
        )
        rec, page = self.compare(proj, copy.deepcopy(proj), base_dru, cand_dru)
        rc = rec["rule_changes"]
        self.assertEqual(rec["drc"]["new"], [])
        self.assertEqual((rc["status"], rc["all_clear"]), ("changed", False))
        self.assertEqual(len(rc["changes"]), 1)
        ch = rc["changes"][0]
        self.assertEqual((ch["category"], ch["change_type"], ch["scope_status"]), ("custom_rule", "order_changed", "proven"))
        self.assertEqual(ch["proven_nets"], ["SIG"])
        self.assertTrue(any(e["net"] == "SIG" and e["baseline_value"] == 0.2 and e["candidate_value"] == 0.15
                            and e["baseline_source"] == "custom_rule:strict"
                            and e["candidate_source"] == "custom_rule:loose"
                            and e["direction"] == "relaxed" for e in ch["effective_limit_changes"]))
        self.assertIn("order_changed", page)
        self.assertIn("strict", page)
        self.assertIn("loose", page)

    def test_seeded_3b_later_ignore_rule_mutes_earlier_custom_rule(self):
        proj = base_project_398()
        base_dru = '(version 1)\n(rule "strict" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.20mm)))\n'
        cand_dru = (base_dru +
                    '(rule "mute" (severity ignore) (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.20mm)))\n')
        rec, _ = self.compare(proj, copy.deepcopy(proj), base_dru, cand_dru)
        rc = rec["rule_changes"]
        self.assertEqual(rc["status"], "changed")
        ch = rc["changes"][0]
        self.assertEqual(ch["proven_nets"], ["SIG"])
        self.assertTrue(any(e["net"] == "SIG" and e["candidate_value"] == "ignored" and e["direction"] == "muted"
                            for e in ch["effective_limit_changes"]))

    def test_seeded_4_change_drc_severity_to_ignore(self):
        base_proj = base_project_398()
        cand_proj = copy.deepcopy(base_proj)
        cand_proj["board"]["design_settings"]["rule_severities"]["clearance"] = "ignore"
        rec, page = self.compare(base_proj, cand_proj)
        rc = rec["rule_changes"]
        self.assertEqual(rec["drc"]["new"], [])
        self.assertEqual((rc["status"], rc["all_clear"]), ("changed", False))
        ch = rc["changes"][0]
        self.assertEqual((ch["change_id"], ch["old_value"], ch["new_value"], ch["scope_status"]),
                         ("drc_severity:clearance", "error", "ignore", "board_wide"))
        self.assertEqual(ch["proven_nets"], ["CLK", "GND", "SIG", "USB_N", "USB_P"])
        self.assertEqual(len(rc["affected_nets"]), 5)
        self.assertTrue(all(n["status"] == "check_weakened" for n in rc["affected_nets"]))
        self.assertIn("drc_severity", page)
        self.assertIn("clearance.severity", page)

    def test_seeded_5_add_drc_exclusion_resolves_uuids_and_flags_unknown(self):
        base_proj = base_project_398()
        cand_proj = copy.deepcopy(base_proj)
        excl = "clearance|5000000|10000000|00000000-0000-4000-8000-000000000001|00000000-0000-4000-8000-000000000002"
        cand_proj["board"]["design_settings"]["drc_exclusions"] = [excl]
        rec, page = self.compare(base_proj, cand_proj)
        rc = rec["rule_changes"]
        self.assertEqual((rc["status"], rc["all_clear"]), ("changed", False))
        ch = rc["changes"][0]
        self.assertEqual((ch["category"], ch["change_type"], ch["scope_status"]), ("drc_exclusion", "added", "proven"))
        self.assertEqual(ch["proven_nets"], ["GND", "SIG"])
        self.assertIn("drc_exclusion", page)
        self.assertIn("GND, SIG", page)

        # An exclusion with an unknown UUID must show unresolved scope and never an empty affected set.
        cand_bad = copy.deepcopy(base_proj)
        cand_bad["board"]["design_settings"]["drc_exclusions"] = [
            "clearance|0|0|11111111-1111-4111-8111-111111111111"
        ]
        rec_u, _ = self.compare(base_proj, cand_bad)
        ch_u = rec_u["rule_changes"]["changes"][0]
        self.assertEqual(ch_u["scope_status"], "unresolved")
        self.assertEqual(ch_u["possible_nets"], ["CLK", "GND", "SIG", "USB_N", "USB_P"])
        self.assertIn("11111111-1111-4111-8111-111111111111", ch_u["unresolved_reason"])

        # Footprint UUID resolves as possible_nets (all pads on that footprint).
        cand_fp = copy.deepcopy(base_proj)
        cand_fp["board"]["design_settings"]["drc_exclusions"] = [
            "courtyards_overlap|5000000|10000000|00000000-0000-4000-8000-000000000010"
        ]
        rec_fp, _ = self.compare(base_proj, cand_fp)
        self.assertEqual(rec_fp["rule_changes"]["changes"][0]["scope_status"], "possible")
        self.assertIn("SIG", rec_fp["rule_changes"]["changes"][0]["possible_nets"])

    def test_deleted_and_unreadable_files_fail_cleanly_while_absent_optional_file_succeeds(self):
        proj = base_project_398()
        dru = '(version 1)\n(rule "r1" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.20mm)))\n'
        self.write_snapshot(self.base_dir, proj, dru)
        self.write_snapshot(self.cand_dir, proj, None)

        # Deleting a .kicad_dru that baseline .run.json recorded fails cleanly.
        os.remove(self.path("demo.kicad_dru", self.base_dir))
        with self.assertRaisesRegex(rr.ReviewRecordError, r"demo\.kicad_dru is missing or changed"):
            rr.build_record(
                self.path("demo.run.json", self.cand_dir),
                audit_path=self.path("audit.json", self.cand_dir),
                baseline_project=self.path("demo.run.json", self.base_dir),
            )

        # Explicitly requested deleted baseline project fails cleanly.
        os.remove(self.path("demo.kicad_pro", self.base_dir))
        code, _, err = self.main(
            "--audit-json", self.path("audit.json", self.cand_dir),
            "--baseline-project", self.path("demo.kicad_pro", self.base_dir),
            folder=self.cand_dir,
        )
        self.assertEqual(code, 1)
        self.assertIn("missing baseline project file", err)

        # A directory in place of a baseline project fails cleanly.
        dir_pro = os.path.join(self.tmp.name, "dir.kicad_pro")
        os.makedirs(dir_pro)
        with self.assertRaisesRegex(rr.ReviewRecordError, "is a directory"):
            rr.build_record(
                self.path("demo.run.json", self.cand_dir),
                audit_path=self.path("audit.json", self.cand_dir),
                baseline_project=dir_pro,
            )

        # Intentionally absent optional .kicad_dru beside .kicad_pro succeeds cleanly, and removing
        # a custom-rules file from baseline -> candidate reports all baseline rules as removed.
        self.write_snapshot(self.base_dir, proj, None)
        rec, _ = self.compare(proj, proj, None, None)
        self.assertEqual(rec["rule_changes"]["baseline"]["custom_rules"]["status"], "absent")
        self.assertEqual(rec["rule_changes"]["candidate"]["custom_rules"]["status"], "absent")
        self.assertTrue(rec["rule_changes"]["all_clear"])

        rec_rm, _ = self.compare(proj, proj, dru, None)
        self.assertEqual(rec_rm["rule_changes"]["status"], "changed")
        self.assertEqual(rec_rm["rule_changes"]["changes"][0]["change_type"], "removed")

    def test_malformed_rules_and_unsupported_conditions_never_give_all_clear(self):
        proj = base_project_398()
        for bad_dru, expected in (
            ('(version 1)\n(rule "broken" (constraint clearance (min 0.2mm))', "syntax error"),
            ('(version 1)\n(rule "bad_val" (constraint clearance (min bogus)))', "unrecognized value"),
            ('(version 1)\n(rule "bad_type" (constraint invented (min 1mm)))', "unknown constraint type"),
            ('(version 1)\n(rule "bad_layer" (layer "outer") (constraint clearance (min 0.2mm)))', "quoted layer"),
            ('(version 1)\n(rule "no_layer" (layer bogus_layer) (constraint clearance (min 0.2mm)))', "no layer"),
            ('(version 1)\n(assign_component_class HV (condition "A.Reference == \'U1\'"))', "assign_component_class"),
        ):
            with self.subTest(expected=expected):
                rec, page = self.compare(proj, proj, None, bad_dru)
                rc = rec["rule_changes"]
                self.assertEqual((rc["status"], rc["all_clear"]), ("incomplete", False))
                self.assertTrue(any(expected in r for r in rc["incomplete_reasons"]), rc["incomplete_reasons"])
                self.assertTrue(any("design rule comparison is incomplete" in r for r in rec["not_shown"]))
                self.assertIn("The comparison is incomplete and does not give an all-clear.", page)

        # Unsupported condition (A.fromTo) keeps affected scope unresolved and non-empty.
        unsup_dru = '(version 1)\n(rule "ft" (condition "A.fromTo(\'U1-1\', \'U2-1\')") (constraint clearance (min 0.3mm)))\n'
        rec_ft, _ = self.compare(proj, proj, None, unsup_dru)
        ch_ft = rec_ft["rule_changes"]["changes"][0]
        self.assertEqual(ch_ft["scope_status"], "unresolved")
        self.assertIn("fromTo", ch_ft["unresolved_reason"])
        self.assertEqual(ch_ft["possible_nets"], ["CLK", "GND", "SIG", "USB_N", "USB_P"])

        # Geometric condition (A.insideArea) gives possible match on SIG, distinct from proven limit change.
        geo_dru = '(version 1)\n(rule "bga" (condition "A.NetName == \'SIG\' && A.insideArea(\'BGA\')") (constraint clearance (min 0.12mm)))\n'
        rec_geo, _ = self.compare(proj, proj, None, geo_dru)
        ch_geo = rec_geo["rule_changes"]["changes"][0]
        self.assertEqual((ch_geo["scope_status"], ch_geo["proven_nets"], ch_geo["possible_nets"]),
                         ("possible", [], ["SIG"]))

    def test_approvals_stale_valid_incomplete_rejected_and_board_approval_separation(self):
        base_proj = base_project_398()
        cand_proj = copy.deepcopy(base_proj)
        cand_proj["net_settings"]["classes"][0]["clearance"] = 0.15
        rec0, _ = self.compare(base_proj, cand_proj)
        ch0 = rec0["rule_changes"]["changes"][0]
        req = ch0["approval"]["required_hashes"]

        # 1. Board approval alone NEVER approves a specific rule change.
        board_only = {
            "board_approval": {"reviewer": "Lee", "date": "2026-12-25", "decision": "approved", "reason": "Board ok"},
            "approvals": [{"scope": "board", "reviewer": "Lee", "date": "2026-12-25",
                           "decision": "approved", "reason": "Approve whole board"}],
        }
        rec_b, page_b = self.compare(base_proj, cand_proj, approvals=board_only)
        self.assertFalse(rec_b["rule_changes"]["approval_summary"]["board_approval_covers_rule_changes"])
        self.assertEqual(rec_b["rule_changes"]["changes"][0]["approval"]["status"], "missing")
        self.assertEqual(rec_b["reviewer"], {"name": "", "date": "", "decision": "", "comments": ""})
        self.assertIn("Approval of the board alone does not approve a design rule change.", page_b)

        # 2. Exact hash-tied human approval is accepted (tool never fabricates or modifies reviewer fields).
        valid_entry = dict(req, change_id=ch0["change_id"], reviewer="Lee Farrand", date="2026-12-25",
                           decision="approved", reason="Verified 0.15 mm clearance meets fab capability for SIG.")
        rec_ok, page_ok = self.compare(base_proj, cand_proj, approvals={"approvals": [valid_entry]})
        self.assertEqual(rec_ok["rule_changes"]["changes"][0]["approval"]["status"], "approved")
        self.assertTrue(rec_ok["rule_changes"]["approval_summary"]["all_changes_approved"])
        self.assertFalse(rec_ok["rule_changes"]["all_clear"])
        self.assertIn("Verified 0.15 mm clearance", page_ok)

        # 3. Stale approval when candidate rule changes further (0.15 -> 0.12 mm).
        cand_proj2 = copy.deepcopy(base_proj)
        cand_proj2["net_settings"]["classes"][0]["clearance"] = 0.12
        rec_stale, page_stale = self.compare(base_proj, cand_proj2, approvals={"approvals": [valid_entry]})
        app_stale = rec_stale["rule_changes"]["changes"][0]["approval"]
        self.assertEqual(app_stale["status"], "stale")
        self.assertTrue(any("change_sha256" in r for r in app_stale["stale_reasons"]))
        self.assertTrue(any("candidate_project_sha256" in r for r in app_stale["stale_reasons"]))
        self.assertFalse(rec_stale["rule_changes"]["approval_summary"]["all_changes_approved"])
        self.assertIn("stale", page_stale)

        # 4. Incomplete approval (missing reason), rejected approval, and unmatched stale approval.
        incomp = dict(valid_entry, reason="")
        rec_inc, _ = self.compare(base_proj, cand_proj, approvals={"approvals": [incomp]})
        self.assertEqual(rec_inc["rule_changes"]["changes"][0]["approval"]["status"], "incomplete")

        rej = dict(valid_entry, decision="rejected", reason="Gap too tight for voltage")
        unmatched = dict(valid_entry, change_id="net_class:OldClass:clearance")
        rec_rej, page_rej = self.compare(base_proj, cand_proj, approvals={"approvals": [rej, unmatched]})
        self.assertEqual(rec_rej["rule_changes"]["changes"][0]["approval"]["status"], "rejected")
        self.assertEqual(len(rec_rej["rule_changes"]["stale_approvals"]), 1)
        self.assertIn("Stale or unmatched approvals", page_rej)

    def test_board_minima_patterns_legacy_and_router_baseline_audit(self):
        # Legacy KiCad 6 net_settings + pattern order + board minima + custom rules with inner/alias/diffpair.
        base_proj = {
            "board": {"design_settings": {"rules": {"min_clearance": 0.12, "min_track_width": 0.15,
                                                    "allow_microvias": False},
                                          "rule_severities": {"silk_overlap": "warning"}, "drc_exclusions": []}},
            "net_settings": {
                "meta": {"version": 2},
                "classes": [
                    {"name": "Default", "clearance": 0.2, "track_width": 0.2},
                    {"name": "BusA", "clearance": 0.18, "nets": ["SIG", "CLK"]},
                    {"name": "BusB", "clearance": 0.16, "nets": ["CLK", "GND"]},
                ],
            },
        }
        cand_proj = copy.deepcopy(base_proj)
        cand_proj["board"]["design_settings"]["rules"]["min_clearance"] = 0.19
        cand_proj["board"]["design_settings"]["rules"]["allow_microvias"] = True
        cand_proj["board"]["design_settings"]["rule_severities"]["silk_overlap"] = "ignore"
        cand_proj["net_settings"]["classes"] = [
            base_proj["net_settings"]["classes"][0],
            base_proj["net_settings"]["classes"][2],
            base_proj["net_settings"]["classes"][1],
        ]
        dru_base = (
            '(version 1)\n'
            '(rule "dp" (layer GND_PLANE) (condition "A.inDiffPair(\'USB\') && A.Net != B.Net") '
            '(constraint clearance (min 0.25mm)) (constraint skew (max 5ps) within_diff_pairs))\n'
            '(rule "spokes" (constraint min_resolved_spokes 2) (constraint disallow blind_via))\n'
        )
        dru_cand = (
            '(version 1)\n'
            '(rule "dp" (layer inner) (condition "AB.isCoupledDiffPair(\'USB\')") '
            '(constraint clearance (min 0.30mm)) (constraint track_angle (min 45deg)) '
            '(constraint solder_paste_rel_margin (opt -10%)) (constraint via_count (max 4)) '
            '(constraint zone_connection solid) (constraint assertion "A.Width > 0.1mm"))\n'
        )
        cov_diag = {
            "rule_coverage": {
                "net_classes": [{"name": "Default", "matched_net_count": 5, "matched_nets": ["CLK", "GND", "SIG", "USB_N", "USB_P"]}],
                "netclass_patterns": [{"pattern": "/SIG", "netclass": "UnusedHV", "near_match_candidates": ["SIG"]}],
                "diagnostics": [{"code": "preflight.unmatched-netclass-pattern", "severity": "error",
                                 "object": "/SIG", "message": "matches 0 nets", "candidate_nets": ["SIG"]}],
            },
            "kicad_rules": {"file_error": "", "ignored": ["rule 'dp': skew ignored"], "notes": [], "rules": []},
            "unread_custom_rules": [],
        }
        rec, _ = self.compare(base_proj, cand_proj, dru_base, dru_cand, base_audit=cov_diag, cand_audit=cov_diag)
        ids = {c["change_id"] for c in rec["rule_changes"]["changes"]}
        self.assertIn("board_minimum:min_clearance", ids)
        self.assertIn("board_minimum:allow_microvias", ids)
        self.assertIn("netclass_pattern_order", ids)
        self.assertIn("custom_rule:dp", ids)
        self.assertIn("custom_rule:spokes", ids)
        self.assertIn("drc_severity:silk_overlap", ids)

        # CLI with --router runs baseline audit automatically.
        self.write_snapshot(self.base_dir, base_project_398(), None)
        self.write_snapshot(self.cand_dir, base_project_398(), None)
        fake_audit = self.path("audit.json", self.cand_dir)
        router = Audits.router(self, f"open(out, 'w').write(open({fake_audit!r}).read())\nsys.exit(0)\n")
        run_cand = self.load("demo.run.json", self.cand_dir)
        self.put("demo.run.json", dict(run_cand, router_sha256=kr.file_sha256(router)), self.cand_dir)
        code, out, err = self.main(
            "--router", router,
            "--baseline-project", self.path("demo.kicad_pro", self.base_dir),
            folder=self.cand_dir,
        )
        self.assertEqual(code, 0, err)
        summary = json.loads(out)
        self.assertEqual((summary["rule_changes_status"], summary["rule_changes"]), ("unchanged", 0))

        # CLI rejects --rule-approvals without --baseline-project.
        code, _, err = self.main(
            "--audit-json", fake_audit,
            "--rule-approvals", fake_audit,
            folder=self.cand_dir,
        )
        self.assertEqual(code, 1)
        self.assertIn("require --baseline-project", err)

    def test_condition_operators_and_rule_edge_cases(self):
        # Condition parser and Kleene 3-valued evaluator coverage: !, ||, (), A.hasNetclass,
        # A.NetClass, A.Layer, A.NetName == B.NetName, A.NetClass == B.NetClass, L, A.Footprint, errors.
        proj = base_project_398()
        dru_base = (
            '(version 1)\n'
            '(rule "cls" (layer outer) (condition "(A.hasNetclass(\'Default\') || A.NetClass == \'Fine\') && !(A.NetName == \'CLK\')") '
            '(constraint clearance (min 0.22mm)))\n'
            '(rule "lay" (condition "A.Layer == \'F.Cu\' && A.NetName == \'SIG\'") (constraint track_width (min 0.25mm)))\n'
            '(rule "pair_eq" (condition "A.NetName != B.NetName && A.NetClass != B.NetClass") (constraint clearance (min 0.18mm)))\n'
            '(rule "unused_r" (condition "A.NetName == \'NO_SUCH_NET\'") (constraint clearance (min 0.5mm)))\n'
            '(rule "disjoint_a" (condition "A.NetName == \'CLK\'") (constraint clearance (min 0.20mm)))\n'
            '(rule "disjoint_b" (condition "A.NetName == \'USB_P\'") (constraint clearance (min 0.20mm)))\n'
        )
        dru_cand = (
            '(version 1)\n'
            '(rule "cls" (layer outer) (condition "(A.hasNetclass(\'Default\') || A.NetClass == \'Fine\') && !(A.NetName == \'CLK\')") '
            '(constraint clearance (min 0.24mm)))\n'
            '(rule "lay" (condition "A.Layer == \'F.Cu\' && A.NetName == \'SIG\'") (constraint track_width (min 0.30mm)))\n'
            '(rule "pair_eq" (condition "A.NetName != B.NetName && A.NetClass != B.NetClass") (constraint clearance (min 0.18mm)))\n'
            '(rule "unused_r" (condition "A.NetName == \'NO_SUCH_NET\'") (constraint clearance (min 0.6mm)))\n'
            '(rule "disjoint_b" (condition "A.NetName == \'USB_P\'") (constraint clearance (min 0.20mm)))\n'
            '(rule "disjoint_a" (condition "A.NetName == \'CLK\'") (constraint clearance (min 0.20mm)))\n'
            '(rule "chk_l" (condition "L == \'F.Cu\'") (constraint clearance (min 0.2mm)))\n'
            '(rule "bad_cmp" (condition "A.Net == \'SIG\'") (constraint clearance (min 0.2mm)))\n'
            '(rule "unk_fn" (condition "A.customFn(\'x\')") (constraint clearance (min 0.2mm)))\n'
            '(rule "const_f" (condition "false && A.NetName == \'SIG\'") (constraint clearance (min 0.2mm)))\n'
            '(rule "const_t" (condition "true && A.NetName == \'SIG\'") (constraint via_dangling))\n'
        )
        rec, _ = self.compare(proj, copy.deepcopy(proj), dru_base, dru_cand)
        by_id = {c["change_id"]: c for c in rec["rule_changes"]["changes"]}
        self.assertEqual(by_id["custom_rule:unused_r"]["scope_status"], "proven_unused")
        self.assertEqual(by_id["custom_rule_order:disjoint_a<->disjoint_b"]["scope_status"], "proven_no_effective_change")
        self.assertEqual(by_id["custom_rule:chk_l"]["scope_status"], "unresolved")
        self.assertEqual(by_id["custom_rule:bad_cmp"]["scope_status"], "unresolved")
        self.assertEqual(by_id["custom_rule:unk_fn"]["scope_status"], "unresolved")

        # Net classes added/removed/unused/shadowed, unmatched assignments (slash near-match & none),
        # patterns added/removed/unused, DRC severity warning & exclusion without UUID.
        bp = base_project_398()
        bp["net_settings"]["netclass_assignments"]["OLD_NET"] = "Fine"
        cp = copy.deepcopy(bp)
        cp["net_settings"]["classes"].append({"name": "NewCls", "clearance": 0.3, "priority": 2, "tuning_profile": "p1"})
        cp["net_settings"]["classes"][2]["clearance"] = 0.9  # UnusedHV (0 nets)
        cp["net_settings"]["classes"][1]["tuning_profile"] = "dp50"  # Fine non-scalar field
        cp["net_settings"]["classes"][0]["via_diameter"] = 0.7
        cp["net_settings"]["netclass_assignments"]["/SIG"] = ["NewCls"]  # slash near-match to SIG
        cp["net_settings"]["netclass_assignments"]["GHOST"] = ["Fine"]   # no match at all
        cp["net_settings"]["netclass_assignments"]["GND"] = ["Fine", "NewCls"]  # membership change, same effective
        del cp["net_settings"]["netclass_assignments"]["OLD_NET"]
        cp["net_settings"]["netclass_patterns"].append({"pattern": "NOPE_*", "netclass": "Fine"})
        cp["net_settings"]["netclass_patterns"].append({"pattern": "CLK", "netclass": "NewCls"})
        cp["board"]["design_settings"]["rule_severities"]["track_width"] = "warning"
        cp["board"]["design_settings"]["rule_severities"]["clearance"] = "error"
        cp["board"]["design_settings"]["drc_exclusions"] = ["clearance|no-uuid-here"]
        rec2, _ = self.compare(bp, cp)
        ids2 = {c["change_id"]: c for c in rec2["rule_changes"]["changes"]}
        self.assertEqual(ids2["net_class:NewCls"]["change_type"], "added")
        self.assertEqual(ids2["net_class:UnusedHV:clearance"]["scope_status"], "proven_unused")
        self.assertEqual(ids2["net_class:Fine:tuning_profile"]["scope_status"], "possible")
        self.assertEqual(ids2["netclass_assignment:/SIG"]["scope_status"], "unresolved")
        self.assertIn("SIG", ids2["netclass_assignment:/SIG"]["possible_nets"])
        self.assertEqual(ids2["netclass_assignment:GHOST"]["scope_status"], "proven_unused")
        self.assertEqual(ids2["netclass_pattern:NOPE_*->Fine"]["scope_status"], "proven_unused")
        self.assertEqual(ids2["drc_severity:track_width"]["scope_status"], "board_wide")
        self.assertEqual(ids2["drc_exclusion:" + rr._canonical_sha256({"exclusion": "clearance|no-uuid-here"})[:12]]["scope_status"], "unresolved")

        # When a net class clearance is shadowed by a stricter custom rule, report proven_no_effective_change.
        strict_dru = '(version 1)\n(rule "all_sig" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.5mm)))\n'
        cp_sh = copy.deepcopy(base_project_398())
        cp_sh["net_settings"]["classes"][0]["clearance"] = 0.15
        rec_sh, _ = self.compare(base_project_398(), cp_sh, strict_dru, strict_dru)
        self.assertEqual(rec_sh["rule_changes"]["changes"][0]["scope_status"], "proven_no_effective_change")

        # When DRU file is invalid, simultaneous project/rule changes stay unresolved.
        bad_dru = '(version 1)\n(rule "bad" (constraint via_drill (min 0.3mm)))\n'
        rec_inv, _ = self.compare(bp, cp, None, bad_dru)
        self.assertEqual(rec_inv["rule_changes"]["status"], "incomplete")
        self.assertTrue(all(c["scope_status"] in ("unresolved", "board_wide")
                            for c in rec_inv["rule_changes"]["changes"]))

    def test_validation_errors_malformed_projects_dru_and_approvals(self):
        # Malformed DRU constructs (exercises parser diagnostics without crashing).
        proj = base_project_398()
        bad_drus = [
            '(version 1 2)\n(unknown_form x)\n(rule)\n"bare_atom"\n',
            '(version 1)\n(rule "r" (layer F.Cu) (layer B.Cu) (priority nope) (severity bogus) (condition) '
            '(constraint) (constraint disallow bogus_item (nested)) (constraint zone_connection bad) '
            '(constraint assertion) (constraint min_resolved_spokes abc) (constraint via_count (min abc)) '
            '(constraint track_angle (min bad)) (constraint solder_paste_rel_margin (opt bad)) '
            '(constraint clearance bare_arg (bad_key 1mm) (min)) (constraint via_span F.Cu B.Cu))\n',
            '(version 1)\n(rule "r" (condition "A.Footprint == \'U1\' && (A.NetName == \'SIG\'") (constraint clearance (min 0.2mm)))\n',
            '(version 1)\n(rule "r" (condition "A.NetName == \'SIG\' $") (constraint clearance (min 0.2mm)))\n',
            '(version 1)\n(rule "r" (layer) (priority) (severity) (constraint clearance (min 0.2mm)))\n',
            '(version 1)\n(rule "unterminated',
        ]
        for idx, bd in enumerate(bad_drus):
            with self.subTest(idx=idx):
                rec, _ = self.compare(proj, proj, None, bd)
                self.assertEqual((rec["rule_changes"]["status"], rec["rule_changes"]["all_clear"]), ("incomplete", False))
                self.assertTrue(rec["rule_changes"]["incomplete_reasons"])

        # Malformed project JSON / invalid field types raise ReviewRecordError cleanly.
        self.write_snapshot(self.cand_dir, proj, None)
        bad_projects = [
            "{", "[]",
            {"board": 1},
            {"board": {"design_settings": 1}},
            {"board": {"design_settings": {"rules": 1}}},
            {"board": {"design_settings": {"rule_severities": 1}}},
            {"board": {"design_settings": {"rule_severities": {"clearance": 1}}}},
            {"board": {"design_settings": {"drc_exclusions": 1}}},
            {"board": {"design_settings": {"drc_exclusions": [1]}}},
            {"net_settings": 1},
            {"net_settings": {"classes": 1}},
            {"net_settings": {"classes": [1]}},
            {"net_settings": {"netclass_patterns": 1}},
            {"net_settings": {"netclass_patterns": [1]}},
            {"net_settings": {"netclass_assignments": 1}},
        ]
        for idx, bp in enumerate(bad_projects):
            with self.subTest(bad_project=idx):
                p = os.path.join(self.tmp.name, f"bad_{idx}.kicad_pro")
                with open(p, "w", encoding="utf-8") as f:
                    f.write(bp if isinstance(bp, str) else json.dumps(bp))
                with self.assertRaises(rr.ReviewRecordError):
                    rr.build_record(self.path("demo.run.json", self.cand_dir),
                                    audit_path=self.path("audit.json", self.cand_dir),
                                    baseline_project=p)

        # Invalid option combinations, baseline-custom-rules alone, baseline-audit mismatch, bad approvals,
        # and failing baseline router audit.
        dru_only = os.path.join(self.tmp.name, "only.kicad_dru")
        with open(dru_only, "w", encoding="utf-8") as f:
            f.write('(version 1)\n(rule "r" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.25mm)))\n')
        rec_dru = rr.build_record(
            self.path("demo.run.json", self.cand_dir),
            audit_path=self.path("audit.json", self.cand_dir),
            baseline_custom_rules=dru_only,
        )
        self.assertEqual(rec_dru["rule_changes"]["baseline"]["project"]["status"], "absent")
        self.assertEqual(rec_dru["rule_changes"]["baseline"]["custom_rules"]["status"], "present")

        self.write_snapshot(self.base_dir, proj, None)
        with self.assertRaisesRegex(rr.ReviewRecordError, "cannot be combined"):
            rr.load_baseline_snapshot(self.path("demo.run.json", self.base_dir), dru_only)

        wrong_audit = os.path.join(self.tmp.name, "wrong_audit.json")
        with open(wrong_audit, "w", encoding="utf-8") as f:
            json.dump(dict(AUDIT, input_board_sha256="0" * 64), f)
        with self.assertRaisesRegex(rr.ReviewRecordError, "baseline audit file is not of this routed board"):
            rr.build_record(
                self.path("demo.run.json", self.cand_dir),
                audit_path=self.path("audit.json", self.cand_dir),
                baseline_project=self.path("demo.kicad_pro", self.base_dir),
                baseline_audit_path=wrong_audit,
            )

        for bad_app in ({"approvals": "bad"}, {"approvals": [1]}):
            ap = os.path.join(self.tmp.name, "bad_app.json")
            with open(ap, "w", encoding="utf-8") as f:
                json.dump(bad_app, f)
            with self.assertRaises(rr.ReviewRecordError):
                rr._load_rule_approvals(ap)

        # Approval omitting hash or with mismatched board_sha256 is marked stale.
        cand_mod = copy.deepcopy(proj)
        cand_mod["net_settings"]["classes"][0]["clearance"] = 0.15
        rec_m, _ = self.compare(proj, cand_mod)
        req = rec_m["rule_changes"]["changes"][0]["approval"]["required_hashes"]
        rec_om, _ = self.compare(proj, cand_mod, approvals={"approvals": [
            {"change_id": "net_class:Default:clearance", "reviewer": "A", "date": "2026-12-25",
             "decision": "approved", "reason": "ok", "board_sha256": "0" * 64}
        ]})
        self.assertEqual(rec_om["rule_changes"]["changes"][0]["approval"]["status"], "stale")
        self.assertTrue(any("board_sha256" in s for s in rec_om["rule_changes"]["changes"][0]["approval"]["stale_reasons"]))
        rec_unk_dec, _ = self.compare(proj, cand_mod, approvals={"approvals": [
            dict(req, change_id="net_class:Default:clearance", reviewer="A", date="2026-12-25",
                 decision="maybe", reason="ok")
        ]})
        self.assertEqual(rec_unk_dec["rule_changes"]["changes"][0]["approval"]["status"], "incomplete")

        # Failing baseline router audit surfaces cleanly as incomplete rather than crashing.
        bad_router = Audits.router(self, "print('bad dru', file=sys.stderr)\nsys.exit(1)\n")
        aud, err = rr._run_baseline_audit(
            bad_router, self.path("demo.routed.kicad_pcb", self.cand_dir),
            {"status": "present", "text": json.dumps(proj)}, {"status": "present", "text": "(version 1)"},
        )
        self.assertIsNone(aud)
        self.assertIn("baseline audit failed", err)
        with mock.patch.object(kr, "run_hidden", side_effect=OSError("no exe")):
            aud2, err2 = rr._run_baseline_audit(
                bad_router, self.path("demo.routed.kicad_pcb", self.cand_dir),
                {"status": "absent", "text": None}, {"status": "absent", "text": None},
            )
        self.assertIsNone(aud2)
        self.assertIn("cannot run baseline audit", err2)

    def test_rule_changes_deterministic_and_html_escaped(self):
        base_proj = base_project_398()
        cand_proj = copy.deepcopy(base_proj)
        cand_proj["net_settings"]["classes"][0]["clearance"] = 0.15
        dru_cand = '(version 1)\n(rule "<b>r1</b>" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.15mm)))\n'
        rec1, page1 = self.compare(base_proj, cand_proj, None, dru_cand)
        self.assertIn("&lt;b&gt;r1&lt;/b&gt;", page1)
        self.assertNotIn("<b>r1</b>", page1)
        # Second independent folder pair produces byte-identical JSON and HTML.
        b2 = os.path.join(self.tmp.name, "baseline_2")
        c2 = os.path.join(self.tmp.name, "candidate_2")
        os.makedirs(b2)
        os.makedirs(c2)
        self.write_snapshot(b2, base_proj, None)
        self.write_snapshot(c2, cand_proj, dru_cand)
        rec2 = rr.build_record(
            self.path("demo.run.json", c2),
            audit_path=self.path("audit.json", c2),
            baseline_project=self.path("demo.kicad_pro", b2),
        )
        self.assertEqual(rr.record_json(rec1), rr.record_json(rec2))
        self.assertEqual(rr.record_html(rec1), rr.record_html(rec2))

    @unittest.skipUnless(shutil.which("kicad-cli"), "needs kicad-cli")
    def test_live_kicad_10_effective_clearance_and_five_seeded_changes(self):
        """Verify all five seeded changes and effective clearance boundaries against live KiCad 10.0.9."""
        kicad_ver = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
        self.assertEqual(kicad_ver, "10.0.9")

        def run_kicad_drc(proj, dru=None, gap_mm=0.17, severity_all=False):
            with tempfile.TemporaryDirectory() as td:
                stem = os.path.join(td, "probe")
                pcb = fixed_copper_board().replace("10.37", f"{10.0 + 0.2 + gap_mm:.4f}")
                with open(stem + ".kicad_pcb", "w", encoding="utf-8", newline="\n") as f:
                    f.write(pcb)
                with open(stem + ".kicad_pro", "w", encoding="utf-8", newline="\n") as f:
                    json.dump(proj, f)
                if dru is not None:
                    with open(stem + ".kicad_dru", "w", encoding="utf-8", newline="\n") as f:
                        f.write(dru)
                out = os.path.join(td, "drc.json")
                cmd = ["kicad-cli", "pcb", "drc", "--format", "json", "--units", "mm",
                       *(["--severity-all"] if severity_all else []), "-o", out, stem + ".kicad_pcb"]
                proc = subprocess.run(cmd, capture_output=True, text=True)
                self.assertEqual(proc.returncode, 0, proc.stderr)
                with open(out, encoding="utf-8") as f:
                    return json.load(f)

        base_proj = base_project_398()
        # Baseline: 0.20 mm clearance fails at 0.17 mm gap, passes at 0.21 mm gap.
        base_drc = run_kicad_drc(base_proj, gap_mm=0.17)
        self.assertIn("clearance", [v["type"] for v in base_drc["violations"]])
        self.assertNotIn("clearance", [v["type"] for v in run_kicad_drc(base_proj, gap_mm=0.21)["violations"]])

        # (1) Class clearance 0.20 -> 0.15 mm: KiCad passes at 0.17 mm and fails at 0.14 mm!
        cand1 = copy.deepcopy(base_proj)
        cand1["net_settings"]["classes"][0]["clearance"] = 0.15
        self.assertNotIn("clearance", [v["type"] for v in run_kicad_drc(cand1, gap_mm=0.17)["violations"]])
        self.assertIn("clearance", [v["type"] for v in run_kicad_drc(cand1, gap_mm=0.14)["violations"]])
        rec1, _ = self.compare(base_proj, cand1)
        lim1 = [e for e in rec1["rule_changes"]["changes"][0]["effective_limit_changes"] if e["net"] == "SIG"][0]
        self.assertEqual((lim1["baseline_value"], lim1["candidate_value"]), (0.2, 0.15))

        # (2) Reassign SIG -> Fine (0.15 mm): KiCad passes at 0.17 mm and fails at 0.14 mm!
        cand2 = copy.deepcopy(base_proj)
        cand2["net_settings"]["netclass_assignments"]["SIG"] = ["Fine"]
        self.assertNotIn("clearance", [v["type"] for v in run_kicad_drc(cand2, gap_mm=0.17)["violations"]])
        self.assertIn("clearance", [v["type"] for v in run_kicad_drc(cand2, gap_mm=0.14)["violations"]])
        rec2, _ = self.compare(base_proj, cand2)
        lim2 = [e for e in rec2["rule_changes"]["changes"][0]["effective_limit_changes"] if e["net"] == "SIG"][0]
        self.assertEqual((lim2["baseline_value"], lim2["candidate_value"]), (0.2, 0.15))

        # (3) Reverse overlapping custom rules: loose->strict (0.20 mm) fails at 0.17 mm; strict->loose (0.15 mm) passes!
        dru_base = ('(version 1)\n'
                    '(rule "loose" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.15mm)))\n'
                    '(rule "strict" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.20mm)))\n')
        dru_cand = ('(version 1)\n'
                    '(rule "strict" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.20mm)))\n'
                    '(rule "loose" (condition "A.NetName == \'SIG\'") (constraint clearance (min 0.15mm)))\n')
        self.assertIn("clearance", [v["type"] for v in run_kicad_drc(base_proj, dru_base, gap_mm=0.17)["violations"]])
        self.assertNotIn("clearance", [v["type"] for v in run_kicad_drc(base_proj, dru_cand, gap_mm=0.17)["violations"]])
        self.assertIn("clearance", [v["type"] for v in run_kicad_drc(base_proj, dru_cand, gap_mm=0.14)["violations"]])
        rec3, _ = self.compare(base_proj, base_proj, dru_base, dru_cand)
        lim3 = [e for e in rec3["rule_changes"]["changes"][0]["effective_limit_changes"] if e["net"] == "SIG"][0]
        self.assertEqual((lim3["baseline_value"], lim3["candidate_value"]), (0.2, 0.15))

        # (4) DRC severity clearance -> ignore: KiCad reports 0 clearance violations at 0.17 mm!
        cand4 = copy.deepcopy(base_proj)
        cand4["board"]["design_settings"]["rule_severities"]["clearance"] = "ignore"
        self.assertNotIn("clearance", [v["type"] for v in run_kicad_drc(cand4, gap_mm=0.17)["violations"]])
        rec4, _ = self.compare(base_proj, cand4)
        self.assertEqual(rec4["rule_changes"]["changes"][0]["change_id"], "drc_severity:clearance")

        # (5) DRC exclusion on SIG and GND track UUIDs: KiCad excludes the clearance violation at 0.17 mm!
        cand5 = copy.deepcopy(base_proj)
        cand5["board"]["design_settings"]["drc_exclusions"] = [
            "clearance|5000000|10000000|00000000-0000-4000-8000-000000000001|00000000-0000-4000-8000-000000000002"
        ]
        drc5_all = run_kicad_drc(cand5, gap_mm=0.17, severity_all=True)
        clr5 = [v for v in drc5_all["violations"] if v["type"] == "clearance"]
        self.assertTrue(clr5 and all(v.get("excluded") for v in clr5), clr5)
        rec5, _ = self.compare(base_proj, cand5)
        self.assertEqual(rec5["rule_changes"]["changes"][0]["proven_nets"], ["GND", "SIG"])


def _zoned_board(zone_block):
    return (
        '(kicad_pcb (version 20241229) (generator "test") (generator_version "10.0")\n'
        '  (general (thickness 1.6))\n'
        '  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))\n'
        '  (setup (pad_to_mask_clearance 0))\n'
        '  (net 0 "") (net 1 "GND") (net 2 "SIG")\n'
        '  (gr_rect (start 0 0) (end 30 30) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))\n'
        '  (footprint "t:P1" (layer "F.Cu") (at 5 15)\n'
        '    (property "Reference" "J1" (at 0 -2) (layer "F.SilkS"))\n'
        '    (pad "1" smd rect (at 0 0) (size 1.5 1.5) (layers "F.Cu") (net 1 "GND")))\n'
        '  (footprint "t:P2" (layer "F.Cu") (at 25 15)\n'
        '    (property "Reference" "J2" (at 0 -2) (layer "F.SilkS"))\n'
        '    (pad "1" smd rect (at 0 0) (size 1.5 1.5) (layers "F.Cu") (net 1 "GND")))\n'
        '  (footprint "t:P3" (layer "F.Cu") (at 15 15)\n'
        '    (property "Reference" "J3" (at 0 -2) (layer "F.SilkS"))\n'
        '    (pad "1" smd rect (at 0 0) (size 1.5 1.5) (layers "F.Cu") (net 2 "SIG")))\n'
        '  (footprint "t:P4" (layer "F.Cu") (at 15 22)\n'
        '    (property "Reference" "J4" (at 0 -2) (layer "F.SilkS"))\n'
        '    (pad "1" smd rect (at 0 0) (size 1.5 1.5) (layers "F.Cu") (net 2 "SIG")))\n'
        '  (segment (start 15 15) (end 15 22) (width 0.3) (layer "F.Cu") (net 2))\n'
        + zone_block + ')\n'
    )


class ZoneFillDrcTests(Run):
    """Plan item 414: opt-in saved-fill versus refilled-zone DRC comparison."""

    def _make_zone_run(self, folder, pcb_text, *, pro_data=None, dru_text=None):
        os.makedirs(folder, exist_ok=True)
        self.put("source.kicad_pcb", pcb_text, folder)
        self.put("router.exe", "a router", folder)
        for stem in ("demo", "demo.routed"):
            self.put(stem + ".kicad_pcb", pcb_text, folder)
            if pro_data is not None:
                self.put(stem + ".kicad_pro", pro_data, folder)
            if dru_text is not None:
                self.put(stem + ".kicad_dru", dru_text, folder)
        self.put("demo.ses", "(session demo)", folder)
        self.put("demo.route.json", ROUTE, folder)
        self.put("demo.unrouted.drc.json", drc_report([], []), folder)
        self.put("demo.routed.drc.json", drc_report([], []), folder)
        self.finish(folder)
        return folder

    def test_default_omits_zone_fill_drc_and_no_zones_reports_cleanly(self):
        rec_default = rr.build_record(self.path("demo.run.json"), audit_path=self.path("audit.json"))
        self.assertIsNone(rec_default["zone_fill_drc"])
        self.assertEqual(schema_errors(rec_default, SCHEMA), [])
        self.assertNotIn("Saved-fill versus refilled-zone DRC", rr.record_html(rec_default))

        rec_no_zones = rr.build_record(
            self.path("demo.run.json"),
            audit_path=self.path("audit.json"),
            compare_zone_fill_drc_flag=True,
        )
        zfd = rec_no_zones["zone_fill_drc"]
        self.assertEqual(zfd["status"], "no_zones")
        self.assertFalse(zfd["zones_present"])
        self.assertFalse(zfd["stale_fill_detected"])
        self.assertEqual(schema_errors(rec_no_zones, SCHEMA), [])
        html = rr.record_html(rec_no_zones)
        self.assertIn("No copper zones are present", html)
        self.assertNotIn("<script", html.lower())

    def test_missing_or_failing_kicad_cli_reports_not_run(self):
        zpcb = _zoned_board(
            '  (zone (net 1) (net_name "GND") (layer "F.Cu") (hatch edge 0.5)\n'
            '    (connect_pads (clearance 0.3)) (min_thickness 0.25) (fill yes)\n'
            '    (polygon (pts (xy 2 2) (xy 28 2) (xy 28 28) (xy 2 28)))\n'
            '    (filled_polygon (layer "F.Cu") (pts (xy 2 2) (xy 8 2) (xy 8 28) (xy 2 28))))\n'
        )
        folder = self._make_zone_run(os.path.join(self.tmp.name, "missing_kcli"), zpcb)
        with mock.patch.object(kr, "run_hidden", side_effect=OSError(2, "No such file")):
            rec = rr.build_record(
                os.path.join(folder, "demo.run.json"),
                audit_path=os.path.join(folder, "audit.json"),
                compare_zone_fill_drc_flag=True,
            )
        zfd = rec["zone_fill_drc"]
        self.assertEqual(zfd["status"], "not run")
        self.assertTrue(zfd["zones_present"])
        self.assertIsNone(zfd["stale_fill_detected"])
        self.assertIn("cannot run kicad-cli", zfd["reason"])
        self.assertTrue(any("did not run" in line for line in rec["not_shown"]))
        self.assertEqual(schema_errors(rec, SCHEMA), [])
        html = rr.record_html(rec)
        self.assertIn("Comparison did not run", html)

        fail_proc = mock.Mock(returncode=1, stdout="", stderr="broken board")
        with mock.patch.object(kr, "run_hidden", return_value=fail_proc):
            rec_fail = rr.build_record(
                os.path.join(folder, "demo.run.json"),
                audit_path=os.path.join(folder, "audit.json"),
                compare_zone_fill_drc_flag=True,
            )
        self.assertEqual(rec_fail["zone_fill_drc"]["status"], "not run")
        self.assertIn("exit 1", rec_fail["zone_fill_drc"]["reason"])
        self.assertEqual(schema_errors(rec_fail, SCHEMA), [])

    def test_mocked_saved_only_and_refilled_only_deltas_and_html_safety(self):
        zpcb = _zoned_board(
            '  (zone (net 1) (net_name "GND") (layer "F.Cu") (hatch edge 0.5)\n'
            '    (connect_pads (clearance 0.3)) (min_thickness 0.25) (fill yes)\n'
            '    (polygon (pts (xy 2 2) (xy 28 2) (xy 28 28) (xy 2 28)))\n'
            '    (filled_polygon (layer "F.Cu") (pts (xy 2 2) (xy 8 2) (xy 8 28) (xy 2 28))))\n'
        )
        folder = self._make_zone_run(os.path.join(self.tmp.name, "mocked_delta"), zpcb)
        common_v = violation("silk_overlap", "u-common", "Same <item>")
        saved_v = violation("clearance", "u-saved", "Stale fill <short>")
        refill_v = violation("clearance", "u-refill", "Refill <gap>")

        def fake_run(cmd, **kwargs):
            out_path = cmd[cmd.index("--output") + 1]
            data = drc_report(
                [common_v, refill_v] if "--refill-zones" in cmd else [common_v, saved_v],
                [] if "--refill-zones" in cmd else ["GND"],
            )
            with open(out_path, "w", encoding="utf-8") as f:
                json.dump(data, f)
            return mock.Mock(returncode=0, stdout="", stderr="")

        with mock.patch.object(kr, "run_hidden", side_effect=fake_run):
            rec = rr.build_record(
                os.path.join(folder, "demo.run.json"),
                audit_path=os.path.join(folder, "audit.json"),
                compare_zone_fill_drc_flag=True,
            )
        zfd = rec["zone_fill_drc"]
        self.assertEqual(zfd["status"], "complete")
        self.assertTrue(zfd["stale_fill_detected"])
        self.assertEqual(len(zfd["saved_only"]), 1)
        self.assertEqual(len(zfd["refilled_only"]), 1)
        self.assertEqual(zfd["unchanged"], 1)
        self.assertEqual((zfd["saved_unconnected"], zfd["refilled_unconnected"]), (1, 0))
        self.assertEqual(schema_errors(rec, SCHEMA), [])
        self.assertTrue(any("Refill zones in KiCad" in line for line in rec["not_shown"]))
        html = rr.record_html(rec)
        self.assertIn("Stale fill detected: yes", html)
        self.assertIn("Stale fill &lt;short&gt;", html)
        self.assertIn("Refill &lt;gap&gt;", html)
        self.assertNotIn("<script", html.lower())
        self.assertNotIn("http://", html.lower())
        self.assertNotIn("https://", html.lower())

    @unittest.skipUnless(shutil.which("kicad-cli"), "needs kicad-cli")
    def test_live_kicad_10_0_9_stale_zone_fill_hides_and_clears_violations(self):
        kicad_ver = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
        if os.environ.get("KR_REQUIRE_LIVE"):
            self.assertTrue(kicad_ver.startswith("10.0.9"), f"Expected KiCad 10.0.9, got {kicad_ver}")

        # (a) Stale fill hides clearance violations until KiCad refills the zone.
        #     Saved fill sits in the corner (2..4, 2..4) far from all pads -> 0 violations;
        #     after KiCad refills the GND zone, custom physical_clearance 2 mm fails on the refilled pour!
        pcb_hidden = _zoned_board(
            '  (zone (net 1) (net_name "GND") (layer "F.Cu") (hatch edge 0.5)\n'
            '    (connect_pads (clearance 0.2)) (min_thickness 0.25)\n'
            '    (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))\n'
            '    (polygon (pts (xy 2 2) (xy 28 2) (xy 28 28) (xy 2 28)))\n'
            '    (filled_polygon (layer "F.Cu") (pts (xy 2 2) (xy 4 2) (xy 4 4) (xy 2 4))))\n'
        )
        dru_hidden = (
            '(version 1)\n'
            '(rule "phys" (condition "A.Type == \'Zone\'") '
            '(constraint physical_clearance (min 2.0mm)))\n'
        )
        folder_a = self._make_zone_run(os.path.join(self.tmp.name, "live_hidden"), pcb_hidden, dru_text=dru_hidden)
        tracked_a = ["source.kicad_pcb", "demo.kicad_pcb", "demo.routed.kicad_pcb",
                     "demo.kicad_dru", "demo.routed.kicad_dru", "demo.run.json"]
        before_hashes_a = {f: kr.file_sha256(os.path.join(folder_a, f)) for f in tracked_a}

        out_json_a = os.path.join(folder_a, "a.review.json")
        out_html_a = os.path.join(folder_a, "a.review.html")
        buf_a = io.StringIO()
        with contextlib.redirect_stdout(buf_a):
            rc_a = rr.main([
                os.path.join(folder_a, "demo.run.json"),
                "--audit-json", os.path.join(folder_a, "audit.json"),
                "--compare-zone-fill-drc",
                "--json", out_json_a,
                "--html", out_html_a,
            ])
        self.assertEqual(rc_a, 0)
        summary_a = json.loads(buf_a.getvalue())
        self.assertTrue(summary_a["stale_fill_detected"])
        with open(out_json_a, encoding="utf-8") as f:
            rec_a = json.load(f)
        self.assertEqual(schema_errors(rec_a, SCHEMA), [])
        zfd_a = rec_a["zone_fill_drc"]
        self.assertEqual(zfd_a["status"], "complete")
        self.assertTrue(zfd_a["zones_present"])
        self.assertTrue(zfd_a["stale_fill_detected"])
        self.assertEqual(zfd_a["saved"]["violations"], 0)
        self.assertGreater(zfd_a["refilled"]["violations"], 0)
        self.assertEqual(zfd_a["saved_only"], [])
        self.assertGreater(len(zfd_a["refilled_only"]), 0)
        self.assertTrue(any(v["type"] == "clearance" for v in zfd_a["refilled_only"]))
        with open(out_html_a, encoding="utf-8") as f:
            html_a = f.read()
        self.assertIn("Saved-fill versus refilled-zone DRC", html_a)
        self.assertIn("Stale fill detected: yes", html_a)
        self.assertNotIn("<script", html_a.lower())
        self.assertNotIn("http://", html_a.lower())
        self.assertNotIn("https://", html_a.lower())
        for f_name in tracked_a:
            self.assertEqual(kr.file_sha256(os.path.join(folder_a, f_name)), before_hashes_a[f_name], f_name)

        # (b) Stale fill overlaps SIG copper and creates clearance errors that clear completely after refill.
        pcb_clears = _zoned_board(
            '  (zone (net 1) (net_name "GND") (layer "F.Cu") (hatch edge 0.5)\n'
            '    (connect_pads (clearance 0.3)) (min_thickness 0.25)\n'
            '    (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))\n'
            '    (polygon (pts (xy 2 2) (xy 28 2) (xy 28 28) (xy 2 28)))\n'
            '    (filled_polygon (layer "F.Cu") (pts (xy 2 2) (xy 28 2) (xy 28 28) (xy 2 28))))\n'
        )
        folder_b = self._make_zone_run(os.path.join(self.tmp.name, "live_clears"), pcb_clears)
        tracked_b = ["source.kicad_pcb", "demo.kicad_pcb", "demo.routed.kicad_pcb", "demo.run.json"]
        before_hashes_b = {f: kr.file_sha256(os.path.join(folder_b, f)) for f in tracked_b}

        out_json_b = os.path.join(folder_b, "b.review.json")
        out_html_b = os.path.join(folder_b, "b.review.html")
        buf_b = io.StringIO()
        with contextlib.redirect_stdout(buf_b):
            rc_b = rr.main([
                os.path.join(folder_b, "demo.run.json"),
                "--audit-json", os.path.join(folder_b, "audit.json"),
                "--compare-zone-fill-drc",
                "--json", out_json_b,
                "--html", out_html_b,
            ])
        self.assertEqual(rc_b, 0)
        with open(out_json_b, encoding="utf-8") as f:
            rec_b = json.load(f)
        self.assertEqual(schema_errors(rec_b, SCHEMA), [])
        zfd_b = rec_b["zone_fill_drc"]
        self.assertEqual(zfd_b["status"], "complete")
        self.assertTrue(zfd_b["stale_fill_detected"])
        self.assertGreater(zfd_b["saved"]["violations"], 0)
        self.assertEqual(zfd_b["refilled"]["violations"], 0)
        self.assertGreater(len(zfd_b["saved_only"]), 0)
        self.assertTrue(all(v["type"] == "clearance" for v in zfd_b["saved_only"]))
        self.assertEqual(zfd_b["refilled_only"], [])
        for f_name in tracked_b:
            self.assertEqual(kr.file_sha256(os.path.join(folder_b, f_name)), before_hashes_b[f_name], f_name)


class SecondRefillTests(Run):
    """Item 448. The second refill must use the saved result of the first refill."""

    def setUp(self):
        super().setUp()
        board = _zoned_board(
            '  (zone (net 1) (net_name "GND") (layer "F.Cu") (hatch edge 0.5)\n'
            '    (connect_pads (clearance 0.3)) (min_thickness 0.25)\n'
            '    (fill yes (thermal_gap 0.4) (thermal_bridge_width 0.4))\n'
            '    (polygon (pts (xy 2 2) (xy 28 2) (xy 28 28) (xy 2 28))))\n'
        ).replace('(net 2 "SIG")))', '(net 2 "SIG") (teardrops (enabled yes))))')
        self.put("demo.routed.kicad_pcb", board)
        self.put("demo.routed.kicad_dru", "(version 1)\n")
        self.finish()

    def compare(self):
        def hashes():
            return {p.name: kr.file_sha256(p) for p in Path(self.dir).iterdir()}

        before = hashes()
        record = self.record(compare_zone_fill_drc_flag=True)
        self.assertEqual(hashes(), before)
        self.assertEqual(schema_errors(json.loads(rr.record_json(record)), SCHEMA), [])
        self.assertEqual(record["zone_fill_drc"]["status"], "complete", record["zone_fill_drc"])
        check = record["zone_fill_drc"]["stability"]
        page = rr.record_html(record)
        self.assertIn("Second zone refill", page)
        self.assertIn(check["status"], page)
        return check, page

    def test_second_export_failure(self):
        for failure in ("exit", "no save", "no report", "bad report", "empty report", "DRC change"):
            with self.subTest(failure=failure):
                passes = []

                def run(cmd, **kwargs):
                    report = Path(cmd[cmd.index("--output") + 1])
                    pcb = Path(cmd[-1])
                    data = drc_report([], ["GND"])
                    if "--refill-zones" in cmd:
                        self.assertIn("--save-board", cmd)
                        passes.append(pcb)
                        if len(passes) == 1:
                            pcb.write_text("first export")
                        else:
                            self.assertEqual(pcb.read_text(), "first export")
                            if failure == "exit":
                                return mock.Mock(returncode=1, stderr="cannot refill <zone>")
                            if failure != "no save":
                                pcb.write_text("second export")
                            if failure == "no report":
                                return mock.Mock(returncode=0)
                            if failure == "bad report":
                                report.write_text("{")
                                return mock.Mock(returncode=0)
                            if failure == "empty report":
                                data = {}
                            if failure == "DRC change":
                                data = drc_report([], ["SIG"])
                    report.write_text(json.dumps(data))
                    return mock.Mock(returncode=0)

                empty = {"copper": {}, "zone": {}, "teardrop": {}, "teardrop outline": {},
                         "pad group": [], "pad contact": []}
                with mock.patch.object(kr, "run_hidden", side_effect=run), \
                        mock.patch.object(kr, "zone_fill_snapshot", return_value=empty):
                    check, page = self.compare()
                self.assertEqual(len(passes), 2)
                self.assertIsNotNone(check["pass_1"])
                if failure == "DRC change":
                    self.assertEqual(check["status"], "changed")
                    self.assertEqual(check["first_difference"]["kind"], "DRC")
                    self.assertEqual(check["first_difference"]["net"], "GND")
                    self.assertEqual(check["first_difference"]["layer"], "F.Cu")
                    self.assertEqual(check["first_difference"]["x_nm"], 1000000)
                    self.assertIn("Pad 3 [GND]", page)
                else:
                    self.assertEqual(check["status"], "incomplete")
                    self.assertIn("pass 2", check["reason"])
                    self.assertIsNone(check["pass_2"])
                    self.assertIsNone(check["first_difference"])
                    if failure == "exit":
                        self.assertIn("cannot refill &lt;zone&gt;", page)

    def test_drc_order_and_identifiers(self):
        a, b = violation("short", "1"), violation("gap", "2")
        before = rr._refill_drc(drc_report([a, b], ["SIG", "GND"]))
        a["items"][0]["uuid"] = "new"
        self.assertEqual(before, rr._refill_drc(drc_report([b, a], ["GND", "SIG"])))
        self.assertNotEqual(before, rr._refill_drc(drc_report([b, a, a], ["GND", "SIG"])))

    def test_live_thermal_teardrops_and_changes(self):
        if not shutil.which("kicad-cli") or kr.use_no_swig():
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("The refill check needs kicad-cli and the KiCad Python module.")
            self.skipTest("needs KiCad 10.0.9")
        real_run = kr.run_hidden
        exports = []

        def run(cmd, **kwargs):
            pcb = Path(cmd[-1])
            if "--refill-zones" in cmd:
                self.assertIn("--save-board", cmd)
                if exports:
                    self.assertEqual(pcb.read_bytes(), exports[0])
                for ext in (".kicad_pro", ".kicad_dru"):
                    self.assertEqual(pcb.with_suffix(ext).read_bytes(), Path(self.path("demo.routed" + ext)).read_bytes())
            proc = real_run(cmd, **kwargs)
            if "--refill-zones" in cmd:
                exports.append(pcb.read_bytes())
            return proc

        with mock.patch.object(kr, "run_hidden", side_effect=run):
            check, page = self.compare()
        self.assertEqual(len(exports), 2)
        self.assertEqual(check["status"], "stable", check)
        self.assertIsNone(check["first_difference"])
        self.assertEqual(check["pass_1"], check["pass_2"])
        self.assertEqual(check["pass_1"]["teardrops"], 2)
        self.assertEqual(check["pass_1"]["pad_contacts"], 4)
        self.assertEqual(check["pass_1"]["pad_groups"], 2)
        self.assertIn("<td>2</td>", page)

        def snapshot(text):
            path = self.path("edited.kicad_pcb")
            self.put("edited.kicad_pcb", text)
            return kr.zone_fill_snapshot(path)

        text = exports[1].decode()
        original = snapshot(text)
        shuffled = re.sub(r'\(uuid "[^"]+"\)', "", text)
        start, end = shuffled.index("\n\t(zone"), shuffled.rindex("\n\t(zone")
        stop = shuffled.index("\n\t)", end) + 3
        shuffled = shuffled[:start] + shuffled[end:stop] + shuffled[start:end] + shuffled[stop:]
        self.assertIsNone(kr.first_fill_difference(original, snapshot(shuffled)))

        # Change the net of one pad. All fill polygons retain their exact coordinates.
        start = text.index('(footprint "t:P1"')
        moved = snapshot(text[:start] + text[start:].replace('(net "GND")', '(net "SIG")', 1))
        self.assertEqual(kr.first_fill_difference(original, moved),
                         dict(kind="pad contact", net="GND", layer="F.Cu", x_nm=5000000, y_nm=15000000,
                              object="J1 pad 1"))
        split = dict(original, **{"pad group": [(p,) for group in original["pad group"] for p in group]})
        self.assertEqual(kr.first_fill_difference(original, split)["kind"], "pad group")

        for net, kind in (("SIG", "teardrop"), ("GND", "zone")):
            start = text.index(f'(net "{net}")', text.index("\n\t(zone"))
            start = text.index("(filled_polygon", start)
            stop = text.index("\n\t\t)", start)
            changed = snapshot(text[:start] + text[stop + 4:])
            diff = kr.first_fill_difference(original, changed)
            self.assertEqual((diff["kind"], diff["layer"], diff["net"]), (kind, "F.Cu", net))
            self.assertTrue(2000000 <= diff["x_nm"] <= 28000000)
            self.assertTrue(2000000 <= diff["y_nm"] <= 28000000)

        # A track on a different layer can change without a change in pad groups.
        extra = '(segment (start 5 5) (end 6 5) (width 0.3) (layer "B.Cu") (net "SIG"))'
        added = snapshot(text.rstrip()[:-1] + extra + ")")
        diff = kr.first_fill_difference(original, added)
        self.assertEqual((diff["kind"], diff["layer"], diff["net"]), ("copper", "B.Cu", "SIG"))

        def rectangle(net, low, high):
            points = f"(pts (xy {low} 5) (xy {high} 5) (xy {high} 6) (xy {low} 6))"
            return (f'(zone (net "{net}") (layer "B.Cu") (hatch edge 0.5) (min_thickness 0.25)'
                    f' (fill yes) (polygon {points}) (filled_polygon (layer "B.Cu") {points}))')

        base = text.rstrip()[:-1]
        whole = snapshot(base + rectangle("GND", 5, 7) + ")")
        halves = snapshot(base + rectangle("GND", 6, 7) + rectangle("GND", 5, 6) + ")")
        self.assertIsNone(kr.first_fill_difference(whole, halves))
        reassigned = snapshot(base + rectangle("SIG", 5, 7) + ")")
        diff = kr.first_fill_difference(whole, reassigned)
        self.assertEqual((diff["kind"], diff["layer"], diff["net"]), ("zone", "B.Cu", "GND"))
        self.assertIn(diff["x_nm"], (5000000, 7000000))
        self.assertIn(diff["y_nm"], (5000000, 6000000))


if __name__ == "__main__":
    unittest.main()
