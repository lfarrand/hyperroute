# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 625. Separate physical evidence, preference and each use of a local example."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import circuit_memory as cm
import local_certification as cert


def fault(x=2):
    return dict(type="clearance", severity="error", items=[dict(uuid="trace", pos=dict(x=x, y=1))])


def drc(items, opens=()):
    return dict(violations=items, unconnected_items=list(opens), coordinate_units="mm", kicad_version="10.0.9")


class Certificates(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.project = self.root / "design"
        self.project.mkdir()
        self.other = self.root / "elsewhere"
        self.other.mkdir()
        self.before = self.project / "input.kicad_pcb"
        self.after = self.project / "edit.kicad_pcb"
        self.rules = self.before.with_suffix(".kicad_pro")
        self.rules.write_bytes(b"{}")
        self.before.write_bytes(b"original")
        self.after.write_bytes(b"corrected")
        self.memory = cm.CircuitMemory(self.root / "library", self.project, allow_read=["lab"], allow_write=["lab"])
        self.ledger = cert.Ledger(self.memory)
        self.args = dict(family="power", decision="D1", revision="r1", change="Move trace",
                         source=self.before, proposal=self.after, reviewed=self.snapshot(), preference="accepted",
                         review_id="review-1", applicability=dict.fromkeys(cert.SOLVERS, False),
                         checker=Path(__file__), kicad=Path(__file__), target=cert.fault_id("violations", fault()))
        self.reports = {"before": drc([fault()]), "after": drc([])}
        self.native = dict(before=dict(violations=1, opens=0), after=dict(violations=0, opens=0),
                           preserved=True, locks_and_setup=True)

    def snapshot(self):
        return cert.snapshot(self.project, self.before, self.after)

    def grant(self, **flags):
        self.ledger.grant("power", "local rights", **dict(dict(capture=True, retrieval=True), **flags))

    def run_check(self, *args):
        if args[1] != "pcb":
            return cm.canonical_json(self.native)
        board = args[-1]
        self.assertNotIn(self.project, board.parents)
        self.assertEqual(board.with_suffix(".kicad_pro").read_bytes(), b"{}")
        if "--save-board" in args:
            self.assertIn("--refill-zones", args)
            board.write_bytes(board.read_bytes() + b" saved")
        else:
            self.assertTrue(board.read_bytes().endswith(b" saved"))
        output = args[args.index("--output") + 1]
        output.write_bytes(cm.canonical_json(self.reports[board.parent.name]))

    def certify(self, **overrides):
        with mock.patch.object(cert, "_run", side_effect=self.run_check):
            return self.ledger.certify(**dict(self.args, **overrides))

    def rows(self, purpose="retrieval", family="power", **kwargs):
        body, sha = self.ledger.export(family, purpose, **kwargs)
        self.assertEqual(hashlib.sha256(body).hexdigest(), sha)
        self.assertEqual(cm.canonical_json(json.loads(body)), body)
        return json.loads(body)["examples"]

    def test_deny_by_default_and_require_independent_consent(self):
        with self.assertRaises(PermissionError):
            self.certify()
        with self.assertRaises(ValueError):
            self.grant(training=1)
        self.grant()
        with self.assertRaises(PermissionError):
            self.certify(family="other")
        key = self.certify()["id"]
        self.assertEqual([row["id"] for row in self.rows()], [key])
        for purpose in ("use", "evaluation", "training", "synthetic_derivation"):
            self.assertFalse(self.rows(purpose))
        self.assertFalse(self.rows(family="other"))
        self.assertFalse(self.rows(recipient=self.other))
        self.grant(retrieval=False, training=True, share_with=[self.other])
        self.assertFalse(self.rows("training"))
        self.assertTrue(self.certify()["id"])
        self.assertFalse(self.rows())
        self.assertEqual(len(self.rows("training", recipient=self.other)), 1)
        self.assertFalse(self.rows("training", recipient=self.root))
        other = cm.CircuitMemory(self.memory.library, self.other, allow_read=["lab"])
        self.assertEqual(json.loads(cert.Ledger(other).export("power", "training")[0])["examples"], [])

    def test_canonical_order_proof_and_restart(self):
        self.grant(training=True)
        keys = [self.certify(decision=name)["id"] for name in ("d2", "d1", "d2")]
        self.assertEqual(keys[0], keys[2])
        self.assertEqual([r["id"] for r in self.rows()], sorted(set(keys)))
        record = self.rows()[0]["example"]
        self.assertEqual(record["inputs"], self.snapshot())
        self.assertEqual(record["reports"]["before"]["violations"], [self.args["target"]])
        self.assertEqual(record["label"], "positive")
        self.assertEqual(record["reasons"], ["verified change"])
        self.assertEqual(self.ledger.export("power", "training"),
                         cert.Ledger(self.memory).export("power", "training"))

    def test_same_count_moved_violation_and_explicit_negative(self):
        self.grant(training=True)
        self.reports["after"] = drc([fault(3)])
        for params in ({}, dict(approve_negative=True), dict(preference="rejected")):
            self.assertIsNone(self.certify(**params)["id"])
        self.assertFalse(self.rows("training"))
        result = self.certify(preference="rejected", approve_negative=True)
        self.assertEqual(result["reasons"], ["new DRC violation"])
        self.assertEqual(self.rows("training")[0]["example"]["label"], "negative")
        self.assertFalse(self.rows())
        self.reports["after"] = drc([])
        self.assertIsNone(self.certify(preference="rejected", approve_negative=True)["id"])

    def test_target_open_cpu_lock_and_missing_evidence(self):
        self.grant()
        for report in (drc([fault()]), drc([], [fault()])):
            self.reports["after"] = report
            self.assertIsNone(self.certify()["id"])
        self.reports["after"] = drc([])
        for field in ("opens", "violations"):
            with mock.patch.dict(self.native["after"], {field: 1}):
                self.assertIsNone(self.certify()["id"])
        for field in ("preserved", "locks_and_setup"):
            with mock.patch.dict(self.native, {field: False}):
                self.assertIsNone(self.certify()["id"])
        for params in (dict(target="unseen"), dict(applicability={}),
                       dict(applicability=dict(self.args["applicability"], si=True))):
            with self.assertRaises(ValueError):
                self.certify(**params)
        self.reports["after"]["kicad_version"] = "10.0.8"
        with self.assertRaises(ValueError):
            self.certify()
        self.assertFalse(self.rows())

    def test_rules_source_and_revision_must_remain_current(self):
        self.grant()
        self.certify()
        for file in (self.rules, self.before, self.after):
            original = file.read_bytes()
            file.write_bytes(original + b" changed")
            self.assertFalse(self.rows())
            with self.assertRaises(ValueError):
                self.certify()
            file.write_bytes(original)
        self.after.with_suffix(".kicad_dru").write_bytes(b"different")
        self.assertFalse(self.rows())
        with self.assertRaisesRegex(ValueError, "Different project rules"):
            self.certify()

    def test_all_solvers_bounds_convergence_and_identity(self):
        self.grant()
        def measure(board):
            return dict(board_sha256=cert._file_hash(board), evidence_id="report-1", version="1",
                        scope="test", units="V", value=5, minimum=4, maximum=6, error=1, converged=True)

        self.args.update(applicability=dict.fromkeys(cert.SOLVERS, True))
        solvers = dict.fromkeys(cert.SOLVERS, measure)
        for changes in (dict(converged=False), dict(error=1.01), dict(board_sha256="stale"),
                        dict(error=-1), dict(value=float("inf")), dict(units="")):
            solvers["si"] = lambda board: dict(measure(board), **changes)
            with self.assertRaises(ValueError):
                self.certify(solvers=solvers)
        solvers["si"] = lambda board: dict(measure(board), value=9)
        self.assertIsNone(self.certify(solvers=solvers)["id"])
        solvers["si"] = measure
        self.assertTrue(self.certify(solvers=solvers)["id"])

    def test_tombstone_blocks_all_generations_and_derivatives(self):
        self.grant(training=True, synthetic_derivation=True)
        key = self.certify()["id"]
        self.certify(parents=[key], decision="child")
        self.assertEqual(len(self.rows("training")), 2)
        self.ledger.revoke_project()
        self.assertIsNone(self.ledger.audit()[-1]["grant"])
        self.assertFalse(self.rows())
        self.assertFalse(self.rows("training"))
        self.grant(training=True, synthetic_derivation=True)
        self.assertFalse(self.rows())
        with self.assertRaises(ValueError):
            self.certify(parents=[key])
        self.assertNotEqual(key, self.certify()["id"])

    def test_revoke_one_parent_and_refuse_corrupt_certificate(self):
        self.grant(training=True, synthetic_derivation=True)
        parent = self.certify()["id"]
        self.certify(parents=[parent], decision="child")
        other = self.certify(decision="independent")["id"]
        self.ledger.revoke(parent)
        self.assertEqual([row["id"] for row in self.rows("training")], [other])
        with self.ledger._ledger() as db:
            db.execute("UPDATE certificates SET body=? WHERE id=?", (b"{}", other))
        self.assertFalse(self.rows())

    def test_no_revocation_race_between_scratch_and_commit(self):
        self.grant()
        def withdraw(*args):
            result = self.run_check(*args)
            if args[1] != "pcb":
                self.ledger.revoke_project()
            return result

        with mock.patch.object(cert, "_run", side_effect=withdraw), self.assertRaisesRegex(ValueError, "consent"):
            self.ledger.certify(**self.args)
        self.assertFalse(self.rows())

    def test_scratch_board_with_real_checkers(self):
        checker = os.environ.get("KR_LOCAL_CHECK")
        kicad = os.environ.get("KR_KICAD_CLI") or shutil.which("kicad-cli")
        if not checker or not kicad:
            if os.environ.get("KR_REQUIRE_LIVE"):
                self.fail("Missing KiCad or native checker")
            self.skipTest("Set KR_LOCAL_CHECK and KR_KICAD_CLI for the live board check")
        self.grant()
        pcb = (ROOT / "tests/fixtures/native-front.kicad_pcb").read_text(encoding="utf-8")
        # Use a single two-pad net. Let KiCad assign the permanent object IDs once.
        start = pcb.index('    (footprint "Sensor"')
        end = pcb.index('    (gr_rect')
        pcb = (pcb[:start] + pcb[end:]).replace('"RETURN"', '"SENSE"')
        self.before.write_bytes(pcb.encode())
        report = self.root / "drc.json"
        cert._run(kicad, "pcb", "drc", "--format", "json", "--units", "mm", "--severity-all",
                  "--refill-zones", "--save-board", "--output", report, self.before)
        faults = cert._drc(json.loads(report.read_bytes()))
        self.assertEqual(len(faults["unconnected_items"]), 1)
        original = self.before.read_bytes()
        segment = b'(segment (start 5 7) (end 5 10) (width 0.25) (layer "F.Cu") (net "SENSE"))'
        self.after.write_bytes(original.rstrip()[:-1] + segment + b")")
        inputs = self.snapshot()
        self.args.update(target=faults["unconnected_items"][0], reviewed=inputs,
                         change="Connect both header pads", checker=checker, kicad=kicad)
        result = self.ledger.certify(**self.args)
        self.assertEqual(result["reasons"], ["verified change"])
        native = self.rows()[0]["example"]["native"]
        self.assertEqual(native["before"]["opens"], 1)
        self.assertEqual(native["after"], dict(opens=0, violations=0))
        self.assertEqual(self.snapshot(), inputs)


if __name__ == "__main__":
    unittest.main()
