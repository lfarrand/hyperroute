#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests of the review record (plan item 277). They need no KiCad: small files stand in for a run."""
import contextlib
import copy
import io
import json
import os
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
                          self.path("router.exe", folder), kr.project_rules(self.path("demo.kicad_pcb", folder)),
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
        self.assertEqual(self.record()["drc"]["input"]["violations"], 0)


class Audits(Run):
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
                         {"commutation_loop_audit", "copper_density", "copper_overlap", "diff_channels", "insulation", "kicad_rules",
                          "net_bounds", "passive_ratings", "placement_intent", "protection_checks", "sense_tap_audit",
                          "unread_custom_rules", "via_currents", "vmin_signoff"})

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
        self.assertEqual((code, line["nets_open"], line["new_drc"], line["findings"]), (0, 1, 2, 1))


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
        script = "import sys, kicad_roundtrip as kr; kr.prepare(sys.argv[1], sys.argv[2])"
        for board in ("cap_chain", "esp_prog", "fb_t2q_human"):
            with self.subTest(board=board), tempfile.TemporaryDirectory() as tmp:
                source = os.path.join(ROOT, "bench", "corpus", "krt", board + ".kicad_pcb")
                hashes = []
                for name in ("a", "b"):
                    with mock.patch.dict(os.environ, PYTHONPATH=TOOLS):
                        self.run_tool("-c", script, source, os.path.join(tmp, name))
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


if __name__ == "__main__":
    unittest.main()
