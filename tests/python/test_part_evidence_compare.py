"""Offline checks for the part evidence report."""

import contextlib
from decimal import Decimal
import io
import json
from pathlib import Path
import socket
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import part_evidence_compare as tool
import service_isolation


PART = dict(order_code="AX12-I-TR", package="QFN-16", revision="B")
HEADER = "Order code|Package|Revision|Attribute|Min|Typical|Max|Unit|Conditions\n"
LINE = "AX12-I-TR|QFN-16|B|dropout||110|200|mV|25 C"
URL = "https://maker.example/sheet.pdf"


def row(**changes):
    return dict(dict(part=PART, permitted=True, attribute="dropout", limit="max",
                     value="0.20", unit="V", conditions="25 C", source="catalog", field="Voltage"),
                **changes)


def request(*, distributor=None, manufacturer=None, part=PART):
    return dict(part=part, required=[dict(attribute="dropout", limit="max")],
                distributor=[row(part=part)] if distributor is None else distributor,
                manufacturer=[] if manufacturer is None else manufacturer)


def result(report, limit="max"):
    return next(item for item in report["results"] if item["limit"] == limit)


class Compare(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.sheet = self.folder / "local.txt"

    def table(self, text, data=None):
        self.sheet.write_text(text, encoding="utf-8")
        return tool.compare(request() if data is None else data, datasheet=self.sheet)

    def test_exact_identity_on_both_sides_and_page_citation(self):
        other = dict(PART, order_code="AX12-C-TU")
        variants = [other, dict(PART, order_code="AX12-I"), dict(PART, order_code="AX12-I-TR2"),
                    dict(PART, package="QFN-32"), dict(PART, revision="b")]
        data = request(distributor=[row()] + [row(part=p, value="9") for p in variants])
        first = HEADER + "\n".join("|".join(p.values()) + "|dropout|||900|mV|25 C" for p in variants)
        document = first + "\f" + HEADER + LINE
        report = self.table(document, data)
        self.assertEqual(report["part"], PART)
        value = result(report)
        self.assertEqual(value["status"], "match")
        self.assertEqual(len(value["distributor"]), 1)
        self.assertEqual(value["distributor"][0]["field"], "Voltage")
        self.assertEqual(value["manufacturer"], [
            dict(value="200", unit="mV", scale_power_10=-3, si_value="0.200", si_unit="V",
                 source=str(self.sheet), page=2, field="line 2, max", conditions="25 C")])
        second = result(self.table(document, request(part=other)))
        self.assertEqual(second["status"], "conflict")
        self.assertEqual([m["value"] for m in second["manufacturer"]], ["900"])

    def test_no_match_from_a_file_name_or_a_partial_identity(self):
        self.sheet = self.folder / "AX12-I-TR.txt"
        for old, new in (("I-TR", "I-TU"), ("I-TR", "C-TR"), ("QFN-16", "QFN-8"), ("|B|", "|A|")):
            with self.subTest(new=new):
                item = result(self.table(HEADER + LINE.replace(old, new)))
                self.assertEqual(item["status"], "missing")
                self.assertEqual(item["manufacturer"], [])

    def test_limits_are_independent_even_when_the_numbers_are_equal(self):
        report = self.table(HEADER + LINE.replace("||110|200|", "|50|200||"))
        self.assertEqual(result(report)["status"], "missing")
        self.assertEqual(result(report)["manufacturer"], [])
        for limit, value in [("min", "50"), ("typical", "200")]:
            self.assertEqual(result(report, limit)["manufacturer"][0]["value"], value)
            self.assertEqual(result(report, limit)["distributor"], [])
        typical = row(limit="typical", source="maker")
        data = request(manufacturer=[typical])
        self.assertEqual(result(tool.compare(data))["manufacturer"], [])

    def test_decimal_conversion_with_no_rounding(self):
        cases = [("200", "mV", "0.2", "V", "V"), ("1.25", "uF", "1250", "nF", "F"),
                 ("2", "µF", "2000", "nF", "F"), ("3", "mOhm", ".003", "Ohm", "Ohm"),
                 ("15", "mA", "0.015", "A", "A"), ("0", "mΩ", "0", "Ohm", "Ohm")]
        for value, unit, other, other_unit, si in cases:
            with self.subTest(unit=unit):
                data = request(distributor=[row(value=value, unit=unit)],
                               manufacturer=[row(value=other, unit=other_unit, source="maker")])
                item = result(tool.compare(data))
                self.assertEqual(item["status"], "match")
                a, b = item["distributor"][0], item["manufacturer"][0]
                self.assertEqual(a["si_unit"], si)
                self.assertEqual(Decimal(a["si_value"]), Decimal(b["si_value"]))
                self.assertEqual((a["value"], a["unit"]), (value, unit))
        long = "0.2000000000000000000000000000001"
        item = result(tool.compare(request(manufacturer=[row(value=long)])))
        self.assertEqual(item["status"], "conflict")
        self.assertEqual(item["manufacturer"][0]["si_value"], long)

    def test_conflicts_and_missing_conditions(self):
        for changes, status in [({"value": "0.19"}, "conflict"), ({"unit": "A"}, "conflict"),
                                ({"conditions": "85 C"}, "conflict"), ({"conditions": ""}, "missing"),
                                ({"conditions": None, "value": "0.18"}, "conflict")]:
            with self.subTest(changes=changes):
                item = result(tool.compare(request(manufacturer=[row(**changes)])))
                self.assertEqual(item["status"], status)
        data = request(manufacturer=[row(source="first"), row(source="second", value="0.30")])
        item = result(tool.compare(data))
        self.assertEqual(item["status"], "conflict")
        self.assertEqual([m["source"] for m in item["manufacturer"]], ["first", "second"])

    def test_scanned_table_and_bad_rows_have_no_value(self):
        for sheet in ["", "Scan only", HEADER + "AX12-I-TR|QFN-16",
                      HEADER + LINE.replace("110|200", "|2?0"), HEADER + LINE.replace("mV", "MV?")]:
            with self.subTest(sheet=sheet):
                report = self.table(sheet)
                self.assertEqual(result(report)["status"], "unreadable_table")
                self.assertEqual(result(report)["manufacturer"], [])
                self.assertEqual(report["unreadable_table"][0]["page"], 1)
        missing = result(self.table(HEADER + LINE.replace("110|200", "-|-")))
        self.assertEqual(missing["status"], "missing")

    def test_spaces_are_safe_only_with_an_explicit_limit_on_each_row(self):
        line = LINE.replace("||110|", "|max|")
        text = (HEADER.replace("Min|Typical|Max", "Limit|Value") + line).replace("|", "   ")
        self.assertEqual(result(self.table(text))["status"], "match")
        for bad in (text.replace("max", "unknown"), (HEADER + LINE).replace("|", "  ")):
            item = result(self.table(bad))
            self.assertEqual(item["status"], "unreadable_table")
            self.assertEqual(item["manufacturer"], [])

    def test_a_different_header_cannot_put_a_typical_value_in_the_maximum_column(self):
        swapped = HEADER.replace("Typical|Max", "Max|Typical")
        report = self.table(HEADER + swapped + LINE)
        self.assertEqual(result(report)["status"], "unreadable_table")
        self.assertEqual(result(report)["manufacturer"], [])

    def test_a_scanned_page_prevents_agreement_but_preserves_known_conflicts(self):
        report = self.table(HEADER + LINE + "\f")
        self.assertEqual(result(report)["status"], "unreadable_table")
        self.assertEqual(report["unreadable_table"][0]["page"], 2)
        conflict = self.table(HEADER + LINE.replace("200", "210") + "\f")
        self.assertEqual(result(conflict)["status"], "conflict")
        self.assertEqual(conflict["unreadable_table"][0]["page"], 2)

    def test_compare_all_conditions_and_keep_rows_with_the_same_source(self):
        hot = row(value="0.25", conditions="85 C")
        data = request(distributor=[row(), hot], manufacturer=[hot, row()])
        self.assertEqual(result(tool.compare(data))["status"], "match")
        data["manufacturer"].append(row(conditions="85 C"))
        self.assertEqual(result(tool.compare(data))["status"], "conflict")
        data["manufacturer"] = None
        with self.assertRaises(ValueError):
            tool.compare(data)

    def test_local_pdf_uses_the_existing_reader(self):
        pdf = self.folder / "maker.pdf"
        document = {"pages": [{"text": ""}]}
        with mock.patch.object(tool.layout_template, "read_pdf", return_value=document) as reader:
            self.assertEqual(result(tool.compare(request(), datasheet=pdf))["status"], "unreadable_table")
            reader.assert_called_once_with(pdf)
            header = HEADER.replace("Min|Typical|Max", "Limit|Value")
            document["pages"][0]["text"] = (header + LINE.replace("||110|", "|Max|")).replace("|", "\t")
            self.assertEqual(result(tool.compare(request(), datasheet=pdf))["status"], "match")
            reader.side_effect = tool.layout_template.TemplateError("Cannot read the PDF.")
            report = tool.compare(request(), datasheet=pdf)
            self.assertEqual(result(report)["status"], "unreadable_table")
            self.assertIn("Cannot read", report["unreadable_table"][0]["reason"])

    def test_permitted_data_stays_in_memory_and_requires_review(self):
        data = request(distributor=[row(permitted=False, source="blocked"), row(permitted=1, source="blocked"),
                                    row(cacheable=False, source="restricted")],
                       manufacturer=[row(page=3, source="maker")])
        data["accepted"] = True
        data["review_required"] = False
        with mock.patch.object(Path, "open", side_effect=AssertionError("Disk access")), \
                mock.patch("builtins.open", side_effect=AssertionError("Disk access")):
            report = tool.compare(data)
        self.assertNotIn("blocked", json.dumps(report))
        self.assertEqual(result(report)["distributor"][0]["source"], "restricted")
        self.assertEqual(result(report)["status"], "match")
        self.assertIs(report["review_required"], True)
        self.assertIs(report["accepted"], False)

    def test_repeat_offline_with_no_network_or_service_process(self):
        data = request()
        data["fetch_pdf"] = URL
        self.sheet.write_text(HEADER + LINE, encoding="utf-8")
        path = self.folder / "input.json"
        path.write_text(json.dumps(data), encoding="utf-8")
        reports = []
        with mock.patch.object(socket, "getaddrinfo") as dns, mock.patch.object(socket, "socket") as sock, \
                mock.patch.object(service_isolation.subprocess, "Popen") as start:
            for _ in range(2):
                with contextlib.redirect_stdout(io.StringIO()) as output:
                    self.assertEqual(tool.main([str(path), "--datasheet", str(self.sheet)]), 0)
                reports.append(output.getvalue())
            dns.assert_not_called()
            sock.assert_not_called()
            start.assert_not_called()
        self.assertEqual(reports[0], reports[1])
        self.assertEqual(result(json.loads(reports[0]))["status"], "match")
        self.assertEqual(set(self.folder.iterdir()), {path, self.sheet})

    def test_bad_request_stops_before_consent(self):
        consent = mock.Mock(return_value=True)
        for data in [None, {}, request(part=None), dict(request(), required=[]),
                     request(distributor=[None]), request(distributor=[row(limit="nominal")]),
                     request(distributor=[row(value="NaN")]), request(distributor=[row(field=" ")]),
                     request(distributor=[row(page=True)]), request(distributor=[row(unit="X")])]:
            with self.subTest(data=data), self.assertRaises(ValueError):
                tool.compare(data, fetch_pdf=URL, consent=consent)
        consent.assert_not_called()
        self.sheet.write_text('{"part": {}, "part": {}}', encoding="utf-8")
        with contextlib.redirect_stderr(io.StringIO()) as errors, self.assertRaises(SystemExit):
            tool.main([str(self.sheet)])
        self.assertIn("duplicate JSON key", errors.getvalue())

    def test_approval_is_for_one_get_only(self):
        consent = mock.Mock(side_effect=[True, False])
        page = mock.Mock()
        page.extract_text.return_value = HEADER + LINE
        module = SimpleNamespace(PdfReader=mock.Mock(return_value=SimpleNamespace(pages=[page])),
                                 __version__="5.1")
        with mock.patch.object(service_isolation.subprocess, "Popen") as start, \
                mock.patch.dict(sys.modules, pypdf=module):
            with self.assertRaises(service_isolation.ServiceError):
                tool.compare(request(), fetch_pdf=URL)
            start.assert_not_called()
            child = start.return_value
            child.returncode = 0
            child.communicate.return_value = (b'[200, {}]' + b'\n%PDF-1.6', None)
            report = tool.compare(request(), fetch_pdf=URL, consent=consent)
            self.assertEqual(result(report)["manufacturer"][0]["source"], URL)
            self.assertEqual(result(report)["status"], "match")
            self.assertEqual(module.PdfReader.call_args.args[0].getvalue(), b"%PDF-1.6")
            with self.assertRaises(service_isolation.ServiceError):
                tool.compare(request(), fetch_pdf=URL, consent=consent)
            start.assert_called_once()
            self.assertEqual(consent.call_count, 2)
            preview = json.loads(consent.call_args.args[0])
            self.assertEqual((preview["url"], preview["method"], preview["fields"]), (URL, "GET", None))
            self.assertNotIn(PART["order_code"], consent.call_args.args[0])

    def test_bad_download_never_supplies_a_value(self):
        with mock.patch.object(tool.Service, "request") as get:
            get.return_value = (200, {}, b"not a PDF")
            self.assertEqual(result(tool.compare(request(), fetch_pdf=URL))["status"], "unreadable_table")
            get.return_value = (200, {}, b"%PDF-1.7")
            with mock.patch.dict(sys.modules, pypdf=None):
                report = tool.compare(request(), fetch_pdf=URL)
            self.assertEqual(result(report)["manufacturer"], [])
            self.assertIn("Cannot read", report["unreadable_table"][0]["reason"])


if __name__ == "__main__":
    unittest.main()
