# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline checks for the part matrix, the independent grader and the bench gate."""
from contextlib import redirect_stderr
import copy
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import physics_verify_matrix as matrix


BOARD = """(kicad_pcb (net 1 "GND")
  (footprint "IC" (property "Reference" "U1")
    (pad "1" smd rect (net "IN")) (pad "2" smd rect (net 1)))
  (footprint "R" (fp_text reference "R1")
    (pad "1" smd rect (net "OUT")) (pad "2" smd rect (net 1 "GND")))
  (footprint "Q" (property "Reference" "Q1")
    (pad "1" smd rect (net "SW")) (pad "2" smd rect (net "GND")))
  (footprint "C" (property "Reference" "C1") (attr smd exclude_from_bom))
  (footprint "C" (property "Reference" "C2") (attr smd dnp))
  (footprint "C" (property "Reference" "C3") (dnp yes)))"""


def finding(ref, net, thermal=False):
    fact, limit, quote = (("temperature_C", 80, "Maximum temperature 80 C.") if thermal
                          else ("voltage_V", 5, "Maximum voltage 5 V."))
    digest = hashlib.sha256(f"Cover\fA|SMD||{quote}".encode()).hexdigest()
    claim = dict(id=ref, ref=ref, pin="1", net=net, order_code="A", package="SMD",
                 document=ref + ".txt", sha256=digest, page=2, quotation=quote,
                 condition=dict(source="net", fact=fact, op=">", value=limit))
    return dict(id=ref, claim=claim, page_check="verified", circuit_check="does_not_hold",
                status="not_confirmed", actual=0, document_sha256=digest, dependency_sha256=None)


def check(ref, physics="steady_state", risk="medium"):
    model = dict(source_V=[8, 10], series_ohm=100, load_ohm=100)
    if physics == "thermal":
        model = dict(ambient_C=20, power_W=[2, 3], theta_C_per_W=[25, 30])
    if physics in ("signal_integrity", "transient"):
        model.update(source_V=[8, 20], capacitance_F=0.02, sample_s=1, steps=1)
    return dict(ref=ref, physics=physics, claim=ref, state="simulated", ports=["1", "2"],
                model=model, risk=risk)


class MatrixTests(unittest.TestCase):
    def setUp(self):
        self.report = dict(schema="hyperroute-datasheet-claim-check", schema_version=1,
                           findings=[finding("U1", "IN"), finding("R1", "OUT"),
                                     finding("Q1", "SW", thermal=True)])
        self.checks = [check("U1"), check("R1"), check("Q1", "thermal"),
                       dict(ref="U1", physics="thermal", state="ruled_out", reason="No heat source.")]
        self.checks[1]["model"]["source_V"] = [11, 12]

    def record(self):
        return matrix.ledger(BOARD, self.report, self.checks)

    def next_card(self, passed):
        return matrix.next_card(BOARD, self.report, self.checks, passed)

    def test_complete_matrix_and_three_grades(self):
        record = self.record()
        self.assertEqual(record["fitted"], ["C1", "Q1", "R1", "U1"])
        self.assertEqual(record["dnp"], ["C2", "C3"])
        cells = record["cells"]
        self.assertEqual([(c["ref"], c["physics"]) for c in cells],
                         [(ref, physics) for ref in record["fitted"] for physics in matrix.PHYSICS])
        self.assertEqual([c["state"] for c in cells[:4]], ["unassessed"] * 4)
        self.assertEqual(cells[-1]["state"], "ruled_out")
        self.assertEqual(cells[-1]["reason"], "No heat source.")
        graded = {c["ref"]: (c["interval"], c["verdict"]) for c in cells if c["state"] == "simulated"}
        self.assertEqual(graded, {"U1": ([4, 5], "satisfied"), "R1": ([5.5, 6], "violated"),
                                  "Q1": ([70, 110], "unresolved")})
        self.assertEqual(len(cells[7]["runs"]), 4)
        self.assertEqual(cells[12]["citation"], self.report["findings"][0]["claim"])
        self.assertEqual(cells[12]["nets"], ["IN", "GND"])

    def test_explicit_dnp_overrides_the_attribute(self):
        for flag, fitted in (("(attr smd dnp) (dnp no)", True), ("(attr smd dnp) (dnp false)", True),
                             ("(dnp)", False), ("(dnp true)", False)):
            with self.subTest(flag=flag):
                board = BOARD.replace("(attr smd dnp)", flag)
                record = matrix.ledger(board, self.report, [])
                self.assertEqual("C2" in record["fitted"], fitted)
                self.assertEqual("C2" in record["dnp"], not fitted)
                cells = [c["physics"] for c in record["cells"] if c["ref"] == "C2"]
                self.assertEqual(cells, list(matrix.PHYSICS) if fitted else [])

    def test_reject_ambiguous_dnp_flags(self):
        for flag in ("(dnp maybe)", "(dnp yes) (dnp no)", "(dnp (yes))", "(dnp no yes)"):
            with self.subTest(flag=flag), self.assertRaisesRegex(ValueError, "DNP flag on C3"):
                matrix.ledger(BOARD.replace("(dnp yes)", flag), self.report, [])

    def test_reject_integer_document_digest(self):
        row = self.report["findings"][0]
        row["document_sha256"] = row["claim"]["sha256"] = 10 ** 63
        with self.assertRaisesRegex(ValueError, "unverified evidence"):
            self.record()

    def test_reject_extra_condition_key(self):
        self.report["findings"][0]["claim"]["condition"]["extra"] = 1
        with self.assertRaisesRegex(ValueError, "fault condition"):
            self.record()

    def test_minimum_includes_equality(self):
        self.report["findings"][0]["actual"] = 5
        claim = self.report["findings"][0]["claim"]
        claim.update(quotation="A|SMD||Minimum voltage 5 V.")
        claim["condition"]["op"] = "<"
        for source, expected in ((8, "violated"), ([8, 10], "unresolved"), (10, "satisfied")):
            self.checks[0]["model"]["source_V"] = source
            self.assertEqual(self.record()["cells"][12]["verdict"], expected)

    def test_two_time_meshes_at_each_corner(self):
        self.checks = [check("U1", "transient")]
        cell = self.record()["cells"][13]
        self.assertEqual([r["steps"] for r in cell["runs"]], [1, 2, 1, 2])
        self.assertAlmostEqual(cell["interval"][0], 2)
        self.assertAlmostEqual(cell["interval"][1], 50 / 9)
        self.assertEqual(cell["verdict"], "unresolved")

    def test_cannot_drop_a_part_or_override_a_result(self):
        for board in ("(kicad_pcb)", "(pcb)", BOARD.replace("C1", "U1"),
                      BOARD.replace("C1", ""), BOARD.replace('(pad "2"', '(pad "1"')):
            with self.subTest(board=board), self.assertRaises(ValueError):
                matrix.ledger(board, self.report, [])
        for row in (dict(check("U1"), verdict="satisfied"), dict(check("U1"), limit=30),
                    dict(check("U1"), runs=[]), dict(check("U1"), ports=["2", "1"]),
                    dict(check("U1"), ports=["1", "1"]), check("C2"), check("U1", "unknown"),
                    dict(self.checks[-1], reason="  ")):
            with self.subTest(row=row), self.assertRaises(ValueError):
                matrix.ledger(BOARD, self.report, [row])
        self.checks.append(self.checks[0])
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            self.record()

    def test_reject_wrong_limit_evidence_and_bad_models(self):
        for change in (dict(page_check="missing_page"), dict(circuit_check="pin_net_unverified"),
                       dict(actual=7), dict(actual=True), dict(status="confirmed"),
                       dict(status="unproven"), dict(document_sha256="a" * 64)):
            report = copy.deepcopy(self.report)
            report["findings"][0].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                matrix.ledger(BOARD, report, self.checks)
        claim = self.report["findings"][0]["claim"]
        for change in (dict(quotation="Typical voltage 5 V."), dict(quotation="Maximum voltage 50 V."),
                       dict(quotation="B|SMD||Maximum voltage 5 V."),
                       dict(condition=dict(claim["condition"], value=6)), dict(pin="2"), dict(net="GND")):
            report = copy.deepcopy(self.report)
            report["findings"][0]["claim"].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                matrix.ledger(BOARD, report, self.checks)
        for change in (dict(steps=True), dict(steps=4097), dict(series_ohm=0), dict(sample_s=[]),
                       dict(source_V=[4, 3]), dict(source_V=float("nan")), dict(value=1),
                       dict(load_ohm=1e308, series_ohm=1e308), dict(capacitance_F=1e308)):
            row = check("U1", "transient")
            row["model"].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                matrix.ledger(BOARD, self.report, [row])

    def test_malformed_inputs_are_not_empty_reviews(self):
        for report in ({}, dict(self.report, findings=self.report["findings"] * 2)):
            with self.assertRaises(ValueError):
                matrix.ledger(BOARD, report, [])
        with self.assertRaises(ValueError):
            matrix.ledger(BOARD, self.report, {})
        self.checks[2]["model"]["power_W"] = 1e308
        with self.assertRaisesRegex(ValueError, "not finite"):
            self.record()

    def test_power_gate_and_risk_order(self):
        self.checks[1]["model"]["source_V"] = [8, 12]
        self.checks.extend([check("R1", "transient", "low"), check("U1", "transient", "high"),
                            check("U1", "signal_integrity")])
        record = self.record()
        plan = matrix.bench_plan(record)
        cards = plan["cards"]
        unresolved = {(c["ref"], c["physics"]) for c in record["cells"] if c["verdict"] == "unresolved"}
        self.assertEqual([(c["ref"], c["physics"]) for c in cards if "ref" in c and c["ref"] == "C1"],
                         [("C1", p) for p in matrix.PHYSICS])
        self.assertEqual({(c["ref"], c["physics"]) for c in cards if "ref" in c}, unresolved)
        self.assertEqual([c["phase"] for c in cards if c["phase"] != "unpowered"],
                         ["power_up", "dc", "dynamic", "dynamic", "rf", "thermal"])
        self.assertEqual([c["ref"] for c in cards if c["phase"] == "dynamic"], ["U1", "R1"])
        passed = []
        for i, card in enumerate(cards):
            self.assertEqual(self.next_card(passed), card)
            self.assertEqual(card["requires_pass"], i or None)
            passed.append(dict(ledger_sha256=plan["ledger_sha256"], step=i + 1, passed=True))
        self.assertIsNone(self.next_card(passed))
        cards.pop(0)
        self.assertEqual(self.next_card([])["phase"], "unpowered")
        for bypass in (passed[1:], passed[:1] + passed[2:], [dict(passed[0], passed=False)],
                       [dict(passed[0], step=True)], passed[:1] * 2, passed + passed[:1]):
            with self.assertRaises(ValueError):
                self.next_card(bypass)
        self.checks[0]["model"]["load_ohm"] = 99
        with self.assertRaisesRegex(ValueError, "this ledger"):
            self.next_card(passed[:1])

    def test_violation_blocks_power_and_missing_checks_stay_unpowered(self):
        record = self.record()
        plan = matrix.bench_plan(record)
        self.assertEqual(plan["faults"], [dict(ref="R1", physics="steady_state")])
        passed = [dict(step=c["step"], passed=True, ledger_sha256=plan["ledger_sha256"])
                  for c in plan["cards"] if c["phase"] == "unpowered"]
        with self.assertRaisesRegex(ValueError, "Keep power off"):
            self.next_card(passed)
        with self.assertRaises(ValueError):
            self.next_card(passed + [dict(passed[0], step=len(passed) + 1)])
        self.report["findings"][0].update(circuit_check="holds", status="confirmed", actual=6)
        self.assertIn(dict(ref="U1", physics="steady_state"), matrix.bench_plan(self.record())["faults"])
        self.checks = []
        cards = matrix.bench_plan(self.record())["cards"]
        self.assertEqual(len(cards), 17)
        self.assertTrue(all(c["phase"] == "unpowered" for c in cards))

    def test_replay_detects_edits_and_escapes_html(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            self.checks[-1]["reason"] = "<script>alert(1)</script>"
            args = [root / name for name in ("board.kicad_pcb", "report.json", "checks.json", "out")]
            for path, data in zip(args, (BOARD, json.dumps(self.report), json.dumps(self.checks))):
                path.write_text(data, encoding="utf-8")
            args = list(map(str, args))
            self.assertEqual(matrix.main(args), 0)
            expected = matrix.artifacts(BOARD, self.report, self.checks[::-1])
            self.assertIn(b"&lt;script&gt;", expected["ledger.html"])
            self.assertEqual(matrix.main(args + ["--verify"]), 0)
            for name, original in expected.items():
                path = root / "out" / name
                self.assertEqual(path.read_bytes(), original)
                edits = [original + b" "]
                if name == "ledger.json":
                    for change in (dict(limit=30), dict(ports=["2", "1"]), dict(verdict="violated")):
                        saved = json.loads(original)
                        saved["cells"][12].update(change)
                        edits.append(matrix._json(saved))
                    saved = json.loads(original)
                    saved["cells"][12]["runs"][0]["value"] = 0
                    edits.append(matrix._json(saved))
                for edit in edits:
                    path.write_bytes(edit)
                    with redirect_stderr(io.StringIO()) as errors:
                        self.assertEqual(matrix.main(args + ["--verify"]), 2)
                    self.assertIn(name, errors.getvalue())
                    self.assertEqual(path.read_bytes(), edit)
                path.write_bytes(original)


if __name__ == "__main__":
    unittest.main()
