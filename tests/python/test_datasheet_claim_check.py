"""Offline data sheet evidence and independent circuit predicate checks."""
from __future__ import annotations

import contextlib
import copy
import hashlib
import io
import json
from pathlib import Path
import socket
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import datasheet_claim_check as tool


QUOTE = "EN requires a pull-up of at least 1 kΩ."
SHEET = ("Cover\nAC42|QFN|A|Wrong page.\fOrder code|Package|Revision|Statement\n"
         "AC42|SOIC|A|Use an external clamp.\nAC42|QFN|A|" + QUOTE + "\n"
         "AC420|QFN|A|Different order code.\nAC42|QFN|B|Changed limit.")


class ClaimTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.sheet = self.root / "maker.txt"
        self.sheet.write_bytes(SHEET.encode())
        self.snapshot = {"parts": {}, "nets": {}}
        self.review = {"claims": []}
        for index in ("1", "2"):
            ref, resistor, net = "U" + index, "R" + index, "EN" + index
            part = dict(order_code="AC42", package="QFN", revision="A")
            self.snapshot["parts"][ref] = dict(part, pins={"3": net})
            self.snapshot["parts"][resistor] = dict(pins={"1": net, "2": "VDD"},
                                                    facts={"ohm": 470})
            self.snapshot["nets"][net] = {"facts": {"voltage_V": 3.3, "strap": "high"}}
            self.review["claims"].append(dict(
                part, id="pull" + index, ref=ref, pin="3", net=net, document="maker.txt",
                sha256=hashlib.sha256(self.sheet.read_bytes()).hexdigest(), page=2,
                quotation=QUOTE, condition=dict(source=resistor, fact="ohm", op="<", value=1000)))
        self.claim = self.review["claims"][0]

    def check(self):
        return tool.check(self.snapshot, self.review, root=self.root)

    def first(self):
        return self.check()["findings"][0]

    def unproven(self):
        report = self.check()
        row = report["findings"][0]
        self.assertEqual(row["status"], "unproven")
        self.assertIsNone(row["dependency_sha256"])
        self.assertIn("U1", report["unchecked_parts"])
        return row

    def dismiss(self):
        self.review["dismissals"] = [
            dict(id=row["id"], dependency_sha256=row["dependency_sha256"],
                 reason="Approved for the current prototype.")
            for row in self.check()["findings"]]

    def test_confirmed_requires_both_checks_and_keeps_citation(self):
        result = self.first()
        self.assertEqual(result["claim"], self.claim)
        self.assertEqual(result["document_sha256"], self.claim["sha256"])
        self.assertEqual(result["page_check"], "verified")
        self.assertEqual(result["circuit_check"], "holds")
        self.assertEqual(result["actual"], 470)
        self.assertEqual(result["status"], "confirmed")
        self.assertEqual(self.check()["unchecked_parts"], ["R1", "R2"])

    def test_quotation_alone_and_fabricated_actual_are_unproven(self):
        self.snapshot["parts"]["R1"].pop("facts")
        self.claim["actual"] = 470
        row = self.unproven()
        self.assertEqual(row["page_check"], "verified")
        self.assertEqual(row["circuit_check"], "missing_or_incompatible_fact")
        self.claim.pop("condition")
        self.unproven()

    def test_wrong_page_identity_revision_or_words(self):
        for change in (dict(page=1), dict(page=0), dict(page=3), dict(page=True),
                       dict(quotation="Use an external clamp."), dict(quotation="Changed limit."),
                       dict(quotation="Different order code."), dict(quotation=QUOTE[:-1]),
                       dict(quotation=" "), dict(quotation=QUOTE.replace(" ", "  ")),
                       dict(order_code="AC420"), dict(package="SOIC"), dict(revision="B"),
                       dict(sha256="0" * 64), dict(document="absent.txt")):
            with self.subTest(change=change), mock.patch.dict(self.claim, change):
                row = self.unproven()
                self.assertEqual(row["circuit_check"], "holds")
                self.assertNotEqual(row["page_check"], "verified")

    def test_changed_bytes_even_on_another_page(self):
        self.sheet.write_bytes(b"New cover\n" + self.sheet.read_bytes())
        self.assertEqual(self.unproven()["page_check"], "missing_or_wrong_document")

    def test_missing_order_code_in_design_or_claim(self):
        for record in (self.snapshot["parts"]["U1"], self.claim):
            with mock.patch.dict(record):
                del record["order_code"]
                self.assertEqual(self.unproven()["page_check"], "missing_or_wrong_order_code")

    def test_unchecked_inventory_includes_partially_checked_and_unmentioned_parts(self):
        self.review["claims"].append(dict(self.claim, id="extra", condition=None))
        self.assertEqual(self.check()["unchecked_parts"], ["R1", "R2", "U1"])
        self.claim["ref"] = "UNKNOWN"
        self.unproven()
        self.review["claims"].clear()
        self.assertEqual(self.check()["unchecked_parts"], sorted(self.snapshot["parts"]))

    def test_fault_condition_boundary_and_wrong_connection(self):
        self.snapshot["parts"]["R1"]["facts"]["ohm"] = 1000
        self.assertEqual(self.first()["status"], "not_confirmed")
        self.assertEqual(self.first()["circuit_check"], "does_not_hold")
        for change in (dict(pin="4"), dict(net="EN2"), dict(pin=None)):
            with mock.patch.dict(self.claim, change):
                self.assertEqual(self.unproven()["circuit_check"], "pin_net_unverified")
        self.claim["condition"]["source"] = "R2"
        self.assertEqual(self.unproven()["circuit_check"], "source_not_connected")

    def test_net_measurements_straps_and_part_operating_limits(self):
        condition = self.claim["condition"]
        condition.update(source="net", fact="voltage_V", op=">", value=3.0)
        self.assertEqual(self.first()["status"], "confirmed")
        condition.update(fact="strap", op="==", value="low")
        self.assertEqual(self.first()["status"], "not_confirmed")
        condition.update(op="!=")
        self.assertEqual(self.first()["status"], "confirmed")
        self.snapshot["parts"]["U1"]["facts"] = {"temperature_C": 85}
        condition.update(source="U1", fact="temperature_C", op=">=", value=85)
        self.assertEqual(self.first()["status"], "confirmed")

    def test_no_truthiness_coercion_or_expressions_from_input(self):
        for change in (dict(op="eval"), dict(op=None), dict(value=True), dict(value="470"),
                       dict(value=None), dict(value=float("inf")), dict(source=""),
                       dict(fact=""), dict(extra="or true"), dict(source="net", fact="strap")):
            with self.subTest(change=change), mock.patch.dict(self.claim["condition"], change):
                self.unproven()
        self.snapshot["parts"]["R1"]["facts"]["ohm"] = 0
        self.assertEqual(self.first()["status"], "confirmed")

    def test_dismissal_expires_only_for_the_changed_resistor(self):
        self.dismiss()
        self.assertEqual([r["status"] for r in self.check()["findings"]], ["dismissed"] * 2)
        self.snapshot["parts"]["R1"]["facts"]["ohm"] = 680
        report = self.check()
        self.assertEqual([r["status"] for r in report["findings"]], ["confirmed", "dismissed"])
        self.assertEqual([d["state"] for d in report["dismissals"]], ["expired", "current"])
        self.assertEqual(report["dismissals"][0]["reason"], self.review["dismissals"][0]["reason"])
        self.snapshot["parts"]["R1"]["pins"]["1"] = "OTHER"
        self.unproven()
        self.assertEqual(self.check()["dismissals"][0]["state"], "expired")

    def test_dismissal_bound_to_part_claim_document_and_presence(self):
        self.dismiss()
        with mock.patch.dict(self.snapshot["parts"]["U1"], {"variant": "production"}):
            self.assertEqual(self.first()["status"], "confirmed")
        with mock.patch.dict(self.claim["condition"], {"value": 900}):
            self.assertEqual(self.first()["status"], "confirmed")
        self.sheet.write_bytes(self.sheet.read_bytes() + b"\n")
        self.claim["sha256"] = hashlib.sha256(self.sheet.read_bytes()).hexdigest()
        self.assertEqual(self.first()["status"], "confirmed")
        self.review["claims"].clear()
        self.assertEqual([d["state"] for d in self.check()["dismissals"]], ["expired"] * 2)

    def test_two_pins_on_the_same_device_have_independent_decisions(self):
        pins = self.snapshot["parts"]["U1"]["pins"]
        pins["4"] = "EN2"
        self.review["claims"][1].update(ref="U1", pin="4")
        self.dismiss()
        pins["4"] = "EN3"
        self.assertEqual([r["status"] for r in self.check()["findings"]], ["dismissed", "unproven"])
        self.assertIn("U1", self.check()["unchecked_parts"])
        self.snapshot["parts"]["R1"]["pins"]["2"] = "VDD5"
        self.assertEqual(self.first()["status"], "confirmed")

    def test_only_the_selected_net_measurement_affects_its_dismissal(self):
        self.claim["condition"].update(source="net", fact="voltage_V", op=">", value=3.0)
        self.dismiss()
        facts = self.snapshot["nets"]["EN1"]["facts"]
        facts["strap"] = "low"
        self.assertEqual(self.first()["status"], "dismissed")
        facts["voltage_V"] = 3.6
        self.assertEqual(self.first()["status"], "confirmed")

    def test_invalid_records_are_rejected(self):
        self.dismiss()
        self.review["dismissals"][0]["reason"] = " "
        with self.assertRaisesRegex(ValueError, "reason"):
            self.check()
        for snapshot, review in (({}, {}), ([], {}), ({"parts": {"U1": None}}, {}),
                                 (self.snapshot, {"claims": {}}),
                                 (self.snapshot, {"claims": [self.claim] * 2})):
            with self.assertRaises(ValueError):
                tool.check(snapshot, review, root=self.root)

    def test_local_files_only(self):
        for value in ("../maker.txt", "/maker.txt", "https://example.com/doc", "//host/share",
                      r"\\host\share", "C:maker.txt", None):
            with self.subTest(value=value), mock.patch.dict(self.claim, {"document": value}):
                self.unproven()
        self.sheet.write_bytes(b"\xff")
        self.assertEqual(self.unproven()["page_check"], "unreadable_document")
        with mock.patch.object(tool.layout_template, "MAX_PDF_BYTES", 0):
            self.unproven()

    def test_real_pdf_page_and_package(self):
        from test_layout_template import Sheets
        sheets = Sheets()
        self.addCleanup(sheets.doCleanups)
        sheets.setUp()
        quote = "EN requires a pull-up of at least 1000 ohms."
        pdf = sheets.sheet("maker.pdf", ["AC42|SOIC|A|" + quote, "AC42|QFN|A|" + quote])
        (self.root / pdf.name).write_bytes(pdf.read_bytes())
        self.claim.update(document=pdf.name, sha256=hashlib.sha256(pdf.read_bytes()).hexdigest(),
                          quotation=quote)
        self.assertEqual(self.first()["status"], "confirmed")
        self.claim["page"] = 1
        self.unproven()

    def test_pdf_reader_gets_only_the_hashed_bytes(self):
        def read_pdf(path):
            self.assertEqual(path.read_bytes(), b"%PDF-local")
            return {"pages": [{"text": text} for text in SHEET.split("\f")]}

        pdf = self.root / "maker.pdf"
        pdf.write_bytes(b"%PDF-local")
        self.claim.update(document=pdf.name, sha256=hashlib.sha256(pdf.read_bytes()).hexdigest())
        with mock.patch.object(tool.layout_template, "read_pdf", side_effect=read_pdf):
            self.assertEqual(self.first()["status"], "confirmed")
        with mock.patch.object(tool.layout_template, "read_pdf",
                               side_effect=tool.layout_template.TemplateError("unreadable")):
            self.unproven()

    def test_repeatable_offline_cli_and_duplicate_key_rejection(self):
        snapshot, review = self.root / "snapshot.json", self.root / "review.json"
        snapshot.write_text(json.dumps(self.snapshot), encoding="utf-8")
        original = copy.deepcopy(self.review)
        outputs = []
        with mock.patch.object(socket, "getaddrinfo", side_effect=AssertionError("DNS")), \
                mock.patch.object(socket, "socket", side_effect=AssertionError("network")), \
                mock.patch("subprocess.Popen", side_effect=AssertionError("agent")):
            for _ in range(2):
                review.write_text(json.dumps(self.review), encoding="utf-8")
                with contextlib.redirect_stdout(io.StringIO()) as output:
                    self.assertEqual(tool.main([str(snapshot), str(review)]), 0)
                outputs.append(output.getvalue())
                self.review["claims"].reverse()
        self.assertEqual(outputs[0], outputs[1])
        self.assertEqual(json.loads(outputs[0]), self.check())
        self.assertEqual(self.review, original)
        review.write_text('{"claims": [], "claims": []}', encoding="utf-8")
        with contextlib.redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(tool.main([str(snapshot), str(review)]), 2)
        self.assertIn("duplicate JSON key", errors.getvalue())


if __name__ == "__main__":
    unittest.main()
