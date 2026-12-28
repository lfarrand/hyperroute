"""Test the part comparison with local records only."""

from contextlib import redirect_stderr, redirect_stdout
from copy import deepcopy
import io
import json
from pathlib import Path
import socket
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import part_alternatives as tool


LIMITS = dict(voltage_v=25, current_a="1.2", power_w="0.5", temperature_min_c=-40,
              temperature_max_c=125, tolerance_pct="0.1", package="SOT-23",
              footprint="Q3", pin_map={"1": "G", "2": "S", "3": "D"})


def offer(units):
    return dict(source="Local record", status="cached", timestamp=940, available=units)


def part(code="AX-1", **changes):
    return dict(dict(deepcopy(LIMITS), mpn=code, lifecycle="active",
                     stock={"A": offer(10), "B": offer(12)}), **changes)


def request(*parts, **changes):
    return dict(dict(qty=10, sellers=["A", "B"], max_age_seconds=60,
                     required=deepcopy(LIMITS), candidates=list(parts)), **changes)


class Alternatives(unittest.TestCase):
    def setUp(self):
        for name in ("getaddrinfo", "create_connection", "socket"):
            guard = patch.object(socket, name, side_effect=AssertionError("Network request"))
            self.addCleanup(guard.stop)
            self.addCleanup(guard.start().assert_not_called)

    def check_row(self, candidate, color, text, table="matches"):
        report = tool.compare(request(candidate), now=1000)
        self.assertEqual(len(report["matches"]) + len(report["excluded"]), 1)
        row, = report[table]
        self.assertEqual(row["color"], color)
        self.assertEqual(row["circle"], "●")
        self.assertIn(text, row["label"])
        self.assertTrue(row["review_required"])
        self.assertEqual(row["evidence"], candidate)
        html = tool.render_html(report)
        self.assertIn("●</span> " + row["label"], html)
        self.assertIn("color:" + ("#d99000" if color == "amber" else color), html)
        return row

    def test_exact_limits_age_and_quantity(self):
        row = self.check_row(part(), "green", "All required sellers")
        self.assertEqual(row["sellers"], {"A": "Sufficient stock", "B": "Sufficient stock"})
        self.assertEqual(row["missing"], [])
        self.assertEqual(row["mismatches"], [])

    def test_one_shortage_is_sufficient_even_if_another_seller_has_no_data(self):
        for units in (0, 9):
            candidate = part()
            candidate["stock"]["B"].update(status="live", available=units, expected=100)
            candidate["stock"]["A"]["available"] = 1000
            row = self.check_row(candidate, "amber", "insufficient stock")
            self.assertEqual(row["sellers"]["B"], "Shortage")
            del candidate["stock"]["A"]
            row = self.check_row(candidate, "amber", "insufficient stock", "excluded")
            self.assertEqual(row["missing"], ["stock.A"])

    def test_no_stock_conclusion_from_incomplete_or_stale_data(self):
        for change, reason in ((dict(timestamp=939, available=0), "Stale stock data"),
                               (dict(timestamp=900), "Stale stock data"),
                               (dict(timestamp=1001), "Unknown time"),
                               (dict(timestamp=None), "Unknown time"),
                               (dict(available=None), "Unknown stock"),
                               (dict(available=False), "Unknown stock"),
                               (dict(available=-1), "Unknown stock"),
                               (dict(status="unknown"), "Unknown stock"),
                               (dict(source=""), "No source")):
            with self.subTest(change=change):
                candidate = part()
                candidate["stock"]["B"].update(change)
                row = self.check_row(candidate, "gray", "incomplete or stale", "excluded")
                self.assertEqual(row["sellers"]["B"], reason)
                self.assertEqual(row["missing"], ["stock.B"])
        row = self.check_row(part(stock=None), "gray", "incomplete", "excluded")
        self.assertEqual(row["missing"], ["stock.A", "stock.B"])

    def test_lifecycle_has_priority_over_stock(self):
        for state, label in (("obsolete", "Obsolete"), ("NRND", "Not recommended")):
            row = self.check_row(part(lifecycle=state), "red", label, "excluded")
            self.assertEqual(row["mismatches"], ["lifecycle"])
        for state in (None, "unknown", "unverified", " active", False):
            row = self.check_row(part(lifecycle=state), "gray", "Unknown lifecycle", "excluded")
            self.assertIn("lifecycle", row["missing"])
        self.check_row(part(lifecycle=None, stock={"B": offer(0)}),
                       "gray", "Unknown lifecycle", "excluded")

    def test_report_each_difference_even_when_the_part_is_obsolete(self):
        candidate = part(voltage_v=24, current_a="1.1999999999999999999999", power_w="0.49",
                         temperature_min_c=-39, temperature_max_c=124, tolerance_pct="0.10001",
                         package="SOT-223", footprint="Q4", lifecycle="obsolete",
                         pin_map={"1": "D", "2": "S", "3": "G", "4": "NC"})
        row = self.check_row(candidate, "red", "Obsolete", "excluded")
        self.assertCountEqual(row["mismatches"], [
            "voltage_v", "current_a", "power_w", "temperature_min_c", "temperature_max_c",
            "tolerance_pct", "package", "footprint", "pin_map.1", "pin_map.3", "pin_map.4",
            "lifecycle"])

    def test_reversed_pins_alone_exclude_an_active_part(self):
        candidate = part(pin_map={"3": "G", "2": "S", "1": "D"})
        report = tool.compare(request(candidate), now=1000)
        self.assertFalse(report["matches"])
        self.assertEqual(report["excluded"][0]["mismatches"], ["pin_map.1", "pin_map.3"])

    def test_missing_and_invalid_evidence_requires_review(self):
        for field in LIMITS:
            candidate = part()
            del candidate[field]
            row, = tool.compare(request(candidate), now=1000)["excluded"]
            self.assertEqual(row["missing"], [field])
            self.assertTrue(row["review_required"])
        candidate = part(power_w="NaN", current_a=True, package=" ", pin_map={"1": "G", "2": "S"})
        row, = tool.compare(request(candidate), now=1000)["excluded"]
        self.assertCountEqual(row["missing"], ["power_w", "current_a", "package", "pin_map.3"])

    def test_missing_signal_does_not_hide_a_different_signal(self):
        candidate = part(pin_map={"1": None, "2": "D", "3": "D"})
        row, = tool.compare(request(candidate), now=1000)["excluded"]
        self.assertEqual(row["missing"], ["pin_map.1"])
        self.assertEqual(row["mismatches"], ["pin_map.2"])

    def test_attribute_search_rank_and_exact_code(self):
        better = part("AX-10", voltage_v=50, current_a=3, power_w=1,
                      temperature_min_c=-55, temperature_max_c=150, tolerance_pct="0.01")
        data = request(part("AA", stock={"A": offer(0), "B": offer(50)}), better, part(),
                       part("ZZ", footprint="Q2"))
        report = tool.compare(data, now=1000)
        self.assertEqual([r["evidence"]["mpn"] for r in report["matches"]], ["AX-1", "AX-10", "AA"])
        self.assertEqual(report["excluded"][0]["mismatches"], ["footprint"])
        report = tool.compare(dict(data, mpn="AX-1"), now=1000)
        self.assertEqual([r["evidence"]["mpn"] for r in report["matches"]], ["AX-1"])
        self.assertFalse(report["excluded"])
        self.assertFalse(tool.compare(dict(data, mpn="ax-1"), now=1000)["matches"])

    def test_change_sellers_and_quantity_without_design_edits(self):
        data = request(part())
        before = deepcopy(data)
        for qty, sellers, color in ((11, ["A", "B"], "amber"), (11, ["B"], "green"),
                                    (10, ["A", "B"], "green")):
            report = tool.compare(dict(data, qty=qty, sellers=sellers), now=1000)
            self.assertEqual(report["matches"][0]["color"], color)
            self.assertTrue(report["selection_required"])
            self.assertTrue(report["approval_required"])
        self.assertEqual(data, before)

    def test_refuse_unsafe_requests(self):
        for change in (dict(qty=0), dict(qty=-1), dict(qty=True), dict(qty=1.5),
                       dict(sellers=[]), dict(sellers=["A", "A"]), dict(sellers=[" "]),
                       dict(sellers="A"), dict(max_age_seconds=-1), dict(mpn=""),
                       dict(required={}), dict(required={"voltage": 12}),
                       dict(required={"temperature_min_c": 5, "temperature_max_c": -5}),
                       dict(required={"pin_map": {}}), dict(required={"current_a": -1}),
                       dict(candidates=[{}]), dict(candidates=None)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                tool.compare(dict(request(part()), **change))
        with self.assertRaises(ValueError):
            tool.compare(None)
        with self.assertRaises(ValueError):
            tool.compare(request(part()), now=float("nan"))

    def test_cli_only_reads_local_input_and_escapes_the_table(self):
        with tempfile.TemporaryDirectory() as folder, patch.object(tool.time, "time", return_value=1000):
            root = Path(folder)
            path = root / "request.json"
            board = root / "test.kicad_pcb"
            schematic = root / "test.kicad_sch"
            board.write_bytes(b"(kicad_pcb)")
            schematic.write_bytes(b"(kicad_sch)")
            data = request(part("<script>"), board=str(board), schematic=str(schematic))
            path.write_text(json.dumps(data), encoding="utf-8")
            before = {p: p.read_bytes() for p in root.iterdir()}
            with redirect_stdout(io.StringIO()) as output:
                self.assertEqual(tool.main([str(path)]), 0)
            report = json.loads(output.getvalue())
            self.assertEqual(report["matches"][0]["color"], "green")
            with redirect_stdout(io.StringIO()) as output:
                tool.main([str(path), "--html"])
            self.assertIn("&lt;script&gt;", output.getvalue())
            self.assertNotIn("<script>", output.getvalue())
            self.assertIn("Select and approve", output.getvalue())
            self.assertEqual({p: p.read_bytes() for p in root.iterdir()}, before)
            path.write_text('{"qty":1,"qty":2}', encoding="utf-8")
            with redirect_stderr(io.StringIO()) as error, self.assertRaises(SystemExit):
                tool.main([str(path)])
            self.assertIn("duplicate JSON key", error.getvalue())


if __name__ == "__main__":
    unittest.main()
