#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 412. Compare human notes on two revisions of a synthetic design."""
import copy
import json
import os
from pathlib import Path
import shutil
import subprocess
import unittest
from unittest import mock

from test_review_record import Run, SCHEMA, kr, rr, schema_errors
import review_anchors as anchors


def board(second=False):
    parts = []
    for i in range(1, 9):
        if second and i in (7, 8):
            continue
        x = 30 if second and i == 1 else i
        ref = "R33" if second and i == 3 else f"R{i}"
        parts.append(f'''(footprint "X" (layer "F.Cu") (at {x} 0) (uuid "f{i}")
          (property "Reference" "{ref}")
          (pad "1" smd rect (at 0 1) (size 1 1) (layers "F.Cu") (net "N{i}") (uuid "p{i}")))''')
        if i in (5, 6):
            width = "0.35" if second else "0.25"
            parts.append(f'(segment (start {i} 1) (end {i} 5) (width {width}) (layer "F.Cu") (net "N{i}"))')
    return '(kicad_pcb (version 20260206) (layers (0 "F.Cu" signal) (2 "B.Cu" signal))' + "".join(parts) + ')'


def schematic(second=False):
    symbols = []
    for i in (2, 4, 9, 10):
        x = 42 if second and i == 2 else i
        ref = "R44" if second and i == 4 else f"R{i}"
        symbol = f'''(symbol (lib_id "X") (at {x} 0 0) (uuid "s{i}") (pin "1" (uuid "pin{i}"))
          (property "Reference" "{ref}")
          (instances (project "demo" (path "/sheet" (reference "{ref}") (unit 1)))))'''
        symbols.append(symbol)
        if second and i == 9:
            symbols.append(symbol)
    return '(kicad_sch (version 20260306) (generator "eeschema")' + "".join(symbols) + ')'


class Review(Run):
    def setUp(self):
        super().setUp()
        self.base = self.path("baseline.json")
        self.notes = self.path("notes.json")
        self.sheet = "demo.schematic/demo.kicad_sch"
        # The synthetic symbols have no KiCad libraries. The live case runs the real ERC.
        original_erc = rr.run_erc
        self.erc = mock.patch.object(rr, "run_erc", side_effect=lambda _: original_erc(self.path("absent.kicad_pcb")))
        self.erc.start()
        self.addCleanup(self.erc.stop)
        self.design(board(), schematic())
        self.baseline = self.record(include_anchors=True)
        self.put("baseline.json", self.baseline)
        self.catalog = self.baseline["review_anchors"]

    def design(self, pcb, sch):
        self.put("demo.routed.kicad_pcb", pcb)
        self.finish()
        Path(self.path(self.sheet)).parent.mkdir(exist_ok=True)
        self.put(self.sheet, sch)
        run = self.load("demo.run.json")
        run["files"][self.sheet] = kr.file_sha256(self.path(self.sheet))
        self.put("demo.run.json", run)

    def obj(self, **identity):
        obj, = [o for o in self.catalog["objects"] if identity.items() <= o.items()]
        return obj

    def point(self):
        return dict(view="pcb", document=self.catalog["document"], kind="point", x_mm=0, y_mm=-1.5, layer="F.Cu")

    def write(self, *targets):
        data = dict(schema="hyperroute-review-notes", schema_version=1, revision=self.catalog["revision"],
                    notes=[dict(anchor=a, note="<script> & check", disposition="accepted") for a in targets])
        self.put("notes.json", data)
        return data

    def migrate(self):
        return self.record(review_notes=self.notes, baseline_review=self.base)["review_anchors"]

    def test_ten_targets(self):
        old = self.write(self.obj(uuid="f1"), self.obj(uuid="s2"), self.obj(uuid="f3"), self.obj(uuid="s4"),
                         self.obj(uuid="p5"), self.obj(net="N6"), self.obj(uuid="f7"), self.obj(uuid="p8"),
                         self.obj(uuid="s9"), self.obj(uuid="s10"))
        self.design(board(True), schematic(True))
        original = {p: p.read_bytes() for p in Path(self.dir).rglob("*") if p.is_file()}
        args = ["--audit-json", self.path("audit.json"), "--review-notes", self.notes, "--baseline-review", self.base]
        outputs = []
        for _ in range(2):
            rc, _, err = self.main(*args)
            self.assertEqual((rc, err), (0, ""))
            outputs.append([Path(self.path("demo.review." + ext)).read_bytes() for ext in ("json", "html")])
        self.assertEqual(outputs[0], outputs[1])
        self.assertEqual(original, {p: p.read_bytes() for p in original})
        record, page = json.loads(outputs[0][0]), outputs[0][1].decode()
        self.assertEqual(schema_errors(record, SCHEMA), [])
        self.assertFalse(any(record["reviewer"].values()))
        section = record["review_anchors"]
        self.assertEqual(section["history"], old)
        self.assertTrue(section["revision_changed"])
        self.assertEqual(section["changed_inputs"], ["board", "schematic"])
        rows = section["results"]
        self.assertEqual([r["state"] for r in rows], ["moved"] * 2 + ["changed_underneath"] * 4
                         + ["orphaned"] * 2 + ["ambiguous", "current"])
        self.assertEqual([r["stale"] for r in rows], [True] * 9 + [False])
        self.assertEqual([r["orphaned"] for r in rows], [False] * 6 + [True] * 3 + [False])
        self.assertEqual([r["target"] for r in rows[6:9]], [None] * 3)
        self.assertEqual([r["target"]["ref"] for r in rows[:4]], ["R1", "R2", "R33", "R44"])
        self.assertEqual(rows[-1]["target"], self.obj(uuid="s10"))
        for row, reason in zip(rows, ["moved", "moved", "renamed", "renamed", "connected_copper_changed",
                                      "connected_copper_changed", "no_match", "no_match", "multiple_matches"]):
            self.assertIn(reason, row["reasons"])
            self.assertIn(reason, page)
        self.assertIn("&lt;script&gt;", page)
        self.assertNotIn("<script>", page)
        self.assertIn("Stale. Review again.", page)

    def test_revision_guard_rules_coverage_and_point(self):
        data = self.write(self.obj(uuid="f1"), self.point())
        self.put("README.md", "Unrelated")
        self.assertFalse(self.migrate()["revision_changed"])
        self.assertFalse(any(r["stale"] for r in self.record(review_notes=self.notes)["review_anchors"]["results"]))
        self.design(board(True), schematic())
        self.fails("revision_changed", review_notes=self.notes)
        self.assertIn("board_changed_at_unverified_point", self.migrate()["results"][1]["reasons"])
        self.put("demo.kicad_dru", '(version 1)\n(rule "distance" (constraint clearance (min 1mm)))')
        self.design(board(), schematic())
        self.assertEqual([r["reasons"] for r in self.migrate()["results"]],
                         [["rules_changed", "ruleset_changed"]] * 2)
        audit = self.load("audit.json")
        audit["verdict"] = {"checks_not_run": ["example"]}
        self.put("audit.json", audit)
        self.assertIn("coverage_changed", self.migrate()["results"][0]["reasons"])
        for key in data["revision"]:
            bad = copy.deepcopy(data)
            bad["revision"][key] = "a" * 64
            self.put("notes.json", bad)
            self.fails("revision_changed", review_notes=self.notes, baseline_review=self.base)

    def test_fallback_path_split_and_fingerprint(self):
        self.write(self.obj(uuid="f1"), self.obj(uuid="s2"), self.obj(uuid="p3"))
        self.design(board().replace('"f1"', '"new"').replace('(uuid "p3")', ''),
                    schematic().replace('"/sheet"', '"/other"'))
        rows = self.migrate()["results"]
        self.assertEqual([r["reasons"] for r in rows], [["uuid_changed"], ["no_match"], ["uuid_changed"]])
        self.design(board().replace('"f1"', '"new"').replace('(size 1 1)', '(size 2 1)'),
                    schematic())
        self.assertIsNone(self.migrate()["results"][0]["target"])
        self.assertIn("geometry_changed", self.migrate()["results"][2]["reasons"])
        self.design(board().replace('"N1"', '"OTHER"'), schematic())
        self.assertIn("connectivity_changed", self.migrate()["results"][0]["reasons"])
        net = self.obj(net="N6")
        other = self.obj(net="N5")
        split = dict(net, endpoints=net["endpoints"] + other["endpoints"])
        self.assertEqual(anchors._match(split, [net, other]), (None, "split_net"))
        self.assertEqual(anchors._match(dict(self.obj(uuid="f1"), uuid=None), self.catalog["objects"])[0]["uuid"], "f1")

    def test_refuse_invalid_or_unsafe_inputs(self):
        self.fails("requires", baseline_review=self.base)
        self.put("notes.json", "[]")
        self.fails("JSON object", review_notes=self.notes)
        self.put("notes.json", '{"notes":[], "notes":[]}')
        self.fails("Duplicate", review_notes=self.notes)
        data = self.write(self.point())
        self.fails("baseline review", review_notes=self.notes, baseline_review=self.path("audit.json"))
        code, _, err = self.main("--audit-json", self.path("audit.json"), "--review-notes", self.notes,
                                 "--baseline-review", self.base, "--json", self.base)
        self.assertEqual(code, 1)
        self.assertIn("separate output", err)
        for change in ({"schema_version": True}, {"notes": [None]}, {"notes": [{"anchor": {}, "note": " "}]},
                       {"extra": 1}):
            self.put("notes.json", dict(data, **change))
            self.fails("Invalid", review_notes=self.notes)
        for change in ({"x_mm": True}, {"layer": ""}, {"view": "schematic"}, {"uuid": "s2"}):
            self.write(dict(self.point(), **change))
            self.fails("coordinates", review_notes=self.notes)
        self.write(dict(self.point(), x_mm=float("inf")))
        self.fails("Cannot read", review_notes=self.notes)
        self.write(dict(self.obj(uuid="s2"), connectivity="f" * 64))
        self.fails("fingerprint", review_notes=self.notes)
        self.assertTrue(schema_errors(dict(data, extra=1), SCHEMA["$defs"]["review_notes"]))
        self.design(board(), "(wrong)")
        self.fails("Invalid schematic", include_anchors=True)

    def test_refuse_a_damaged_catalog(self):
        self.write(self.obj(uuid="f1"))
        for change in (None, {"view": "other"}, {"view": "schematic", "kind": "pad"},
                       {"view": "pcb", "document": self.catalog["document"], "kind": "other"}):
            bad = copy.deepcopy(self.baseline)
            bad["review_anchors"]["objects"].append(change)
            self.put("baseline.json", bad)
            self.fails("Invalid baseline object", review_notes=self.notes, baseline_review=self.base)
        bad = copy.deepcopy(self.baseline)
        bad["files"]["output_board"]["sha256"] = "0" * 64
        self.put("baseline.json", bad)
        self.fails("revision_changed", review_notes=self.notes, baseline_review=self.base)
        del bad["review_anchors"]["revision"]["rules"]
        self.put("baseline.json", bad)
        self.fails("Invalid baseline revision", review_notes=self.notes, baseline_review=self.base)

    def test_never_reuse_another_identity(self):
        self.write(self.obj(uuid="f1"))
        self.design(board().replace('"f2"', '"other"').replace('"f1"', '"f2"'), schematic())
        row, = self.migrate()["results"]
        self.assertEqual(row["reasons"], ["uuid_belongs_to_another_object"])
        self.assertIsNone(row["target"])
        self.write(self.obj(net="N1"))
        self.design(board().replace('(version 20260206)', '(version 20260206) (net 1 "N1") (net 2 "N1")'),
                    schematic())
        self.assertEqual(self.migrate()["results"][0]["state"], "ambiguous")

    def test_legacy_net_and_no_whole_board_approval(self):
        self.design(board().replace('(version 20260206)', '(version 20260206) (net 1 "N5")')
                    .replace('(net "N5")', '(net 1)').replace('(net "N2")', ''), schematic())
        record = self.record(include_anchors=True)
        self.assertNotIn("<h2>Review notes", rr.record_html(record))
        self.catalog = record["review_anchors"]
        data = self.write(self.obj(net="N5"), self.point())
        del data["notes"][0]["note"]
        del data["notes"][1]["disposition"]
        self.put("notes.json", data)
        updated = self.record(review_notes=self.notes)
        self.assertEqual(schema_errors(updated, SCHEMA), [])
        self.assertEqual([r["state"] for r in updated["review_anchors"]["results"]], ["current", "current"])
        self.assertIn("accepted", rr.record_html(updated))
        self.assertFalse(any(updated["reviewer"].values()))
        self.assertEqual(len(self.obj(net="N5")["endpoints"]), 1)

    def test_live_kicad(self):
        demos = kr.find_demo_root()
        if not shutil.which("kicad-cli") or not demos:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("KiCad or its demos are absent")
            self.skipTest("This test needs KiCad and its demos")
        self.assertEqual(subprocess.check_output(["kicad-cli", "version"], text=True).strip(), "10.0.9")
        self.erc.stop()
        demo = Path(demos) / "ecc83" / "ecc83-pp"
        self.design(demo.with_suffix(".kicad_pcb").read_text(encoding="utf-8"),
                    demo.with_suffix(".kicad_sch").read_text(encoding="utf-8"))
        record = self.record(include_anchors=True)
        self.assertEqual(record["open_pins"]["erc"]["status"], "complete", record["open_pins"]["erc"])
        self.catalog = record["review_anchors"]
        self.assertEqual(self.catalog["revision"]["schematic"][self.sheet], kr.file_sha256(self.path(self.sheet)))
        self.assertEqual({o["view"] for o in self.catalog["objects"]}, {"pcb", "schematic"})
        self.write(*self.catalog["objects"])
        self.put("baseline.json", record)
        rows = self.migrate()["results"]
        self.assertEqual([r["target"] for r in rows], self.catalog["objects"])
        self.assertFalse(any(r["stale"] for r in rows))


if __name__ == "__main__":
    unittest.main()
