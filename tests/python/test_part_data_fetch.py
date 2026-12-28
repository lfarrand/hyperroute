#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Deterministic unit tests for tools/part_data_fetch.py (zero live network)."""

from __future__ import annotations

from contextlib import redirect_stderr, redirect_stdout
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
TOOLS_DIR = ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import part_data_fetch as pdf  # noqa: E402


def jlc_row(mpn: str, **changes) -> dict:
    return {
        "model": mpn, "lcsc": "C12345", "manufacturer": "Example", "package": "0603",
        "category": "Resistors", "specs": {"Resistance": "10kΩ"}, "prices": [],
        **changes,
    }


def jlc_reply(mpn: str, *rows: dict) -> dict:
    return {"mpn": mpn, "results": list(rows), "total": len(rows),
            "exact": True, "ambiguous": len(rows) > 1}


class MockProviderState:
    def __init__(self) -> None:
        self.requests: list[tuple[str, dict, dict]] = []
        self.fail_next_429 = 0
        self.return_malformed_json = False
        self.return_rpc_error = False
        self.return_uncited_zenode = False
        self.echo_secret_error = False
        self.zenode_use_headers_only = False
        self.jlcpcb_parts: dict[str, dict] = {}
        self.digikey_parts: dict[str, dict] = {}
        self.zenode_parts: dict[str, dict] = {}


def start_mock_server(state: MockProviderState) -> tuple[ThreadingHTTPServer, str]:
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, format: str, *args) -> None:  # noqa: A002
            return

        def do_POST(self) -> None:
            length = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(length).decode("utf-8")
            body = json.loads(raw) if raw else {}
            hdrs = {k.lower(): v for k, v in self.headers.items()}
            state.requests.append((self.path, hdrs, body))

            if state.fail_next_429 > 0:
                state.fail_next_429 -= 1
                self.send_response(429)
                self.send_header("Content-Type", "application/json")
                self.end_headers()
                self.wfile.write(b'{"error":"rate limited"}')
                return

            if state.return_malformed_json:
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.end_headers()
                self.wfile.write(b"{not valid json")
                return

            if self.path == "/mcp":
                method = body.get("method")
                rpc_id = body.get("id", 1)
                if state.return_rpc_error:
                    self._write_json(200, {"jsonrpc": "2.0", "id": rpc_id, "error": {"code": -32000, "message": "boom"}})
                    return
                if method == "initialize":
                    self._write_json(
                        200,
                        {"jsonrpc": "2.0", "id": rpc_id, "result": {"protocolVersion": "2025-03-26"}},
                        extra_headers={"Mcp-Session-Id": "sess-test-123"},
                    )
                    return
                if method == "notifications/initialized":
                    self.send_response(202)
                    self.end_headers()
                    return
                if method == "tools/call":
                    params = body.get("params") or {}
                    tname = params.get("name")
                    args = params.get("arguments") or {}
                    mpn = str(args.get("mpn") or "")
                    if tname == "jlc_get_part":
                        payload = state.jlcpcb_parts.get(mpn, {
                            "error": "No match", "availability": "unknown_outside_snapshot",
                        })
                        result = {"content": [{"type": "text", "text": json.dumps(payload)}]}
                    elif tname == "digikey_get_part":
                        payload = state.digikey_parts.get(args.get("part_number"), {"error": "No match"})
                        result = {"structuredContent": payload}
                    else:
                        result = {"isError": True, "content": [{"type": "text", "text": "Unknown tool"}]}
                    self._write_json(200, {"jsonrpc": "2.0", "id": rpc_id, "result": result})
                    return
                self._write_json(404, {"error": "unknown mcp method"})
                return

            if self.path == "/api/v1/parts/datasheet-query":
                auth = hdrs.get("authorization", "")
                if state.echo_secret_error:
                    self._write_json(401, {"error": f"bad auth header {auth}"})
                    return
                mpn = str(body.get("mpn") or "")
                part = state.zenode_parts.get(mpn)
                if state.return_uncited_zenode and part is not None:
                    part = dict(part)
                    part.pop("datasheet_ref", None)
                    part.pop("source_url", None)
                    part.pop("citation", None)
                if state.zenode_use_headers_only:
                    self._write_json(
                        200,
                        {"part": part},
                        extra_headers={"X-Zenode-Records": "1", "X-Zenode-Spend-Cents": "3.5"},
                    )
                else:
                    self._write_json(
                        200,
                        {"part": part, "usage": {"records": 1 if part else 0, "ai_spend_cents": 2.25}},
                    )
                return

            self._write_json(404, {"error": "not found"})

        def _write_json(self, code: int, obj: dict, extra_headers: dict | None = None) -> None:
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            for k, v in (extra_headers or {}).items():
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(raw)

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    port = server.server_address[1]
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return server, f"http://127.0.0.1:{port}"


class TestThermalTables(unittest.TestCase):
    def test_select_package_and_pin_count(self) -> None:
        text = "Metric QFN-16 QFN-32 Unit\nRθJA 42.5 31 °C/W\nTJmax 125 150 °C"
        rows = list(pdf._thermal_rows(text, "QFN-32"))
        self.assertEqual([row[:3] for row in rows], [
            ("theta_ja_c_per_w", 31, "nominal"), ("t_j_max_c", 150, "exact_max")])
        self.assertEqual(rows[0][3], "Metric QFN-16 QFN-32 Unit\nRθJA 42.5 31 °C/W")
        for package in ("", "QFN", "QFN-3", "QFN-24"):
            self.assertEqual(list(pdf._thermal_rows(text, package)), [])
        self.assertEqual(list(pdf._thermal_rows(text.replace("QFN-16", "QFN-32"), "QFN-32")), [])

    def test_multi_domain_tables_and_typical_rejection(self) -> None:
        text = (
            "Document: AO3400A Rev. 8.0\n"
            "Table 1 Electrical Characteristics (SOT-23-3)\n"
            "Parameter Min Typ Max Unit Conditions\n"
            "VDS - - 30 V TA=25C\n"
            "ID - - 5.7 A TA=25C,VGS=10V\n"
            "RDS(ON) - 18 26.5 mOhm VGS=10V,ID=5.7A,TJ=25C\n"
            "PD - - 1.4 W TA=25C\n"
            "Table 2 Trap Typical Only\n"
            "Parameter Typ Unit\n"
            "RDS(ON) 18 mOhm\n"
            "IMAX 5.7 A\n"
            "PMAX 1.4 W\n"
            "VF 0.35 V\n"
            "VDS 30 V\n"
            "DCRMAX 115 mOhm\n"
            "Table 3 Missing Max Cell\n"
            "Parameter Typ Max Unit\n"
            "RDS(ON) 18 - mOhm\n"
            "VF 0.35 - V\n"
            "VIN 3.3 - V\n"
            "Table 4 Unit Prefix Case Sensitivity\n"
            "Parameter Value Unit\n"
            "Rnom 10 kOhm\n"
            "Cnom 22 uF\n"
            "Lnom 3.3 uH\n"
            "Table 5 Megaohm Check\n"
            "Parameter Value Unit\n"
            "Rnom 1 MOhm\n"
        )
        rows = list(pdf._thermal_rows(text, "SOT-23-3"))
        by_name = [(r[0], r[1], r[2]) for r in rows]
        self.assertIn(("v_in_max_v", 30.0, "exact_max"), by_name)
        self.assertIn(("max_current_a", 5.7, "exact_max"), by_name)
        self.assertIn(("rds_on_max_ohm", 0.0265, "exact_max"), by_name)
        self.assertIn(("max_power_w", 1.4, "exact_max"), by_name)
        self.assertIn(("nominal_resistance_ohm", 10000.0, "nominal"), by_name)
        self.assertIn(("nominal_resistance_ohm", 1000000.0, "nominal"), by_name)
        self.assertIn(("nominal_capacitance_f", 2.2e-5, "nominal"), by_name)
        self.assertIn(("nominal_inductance_h", 3.3e-6, "nominal"), by_name)
        # Ensure zero typical-only max fields leaked from Table 2 or Table 3.
        self.assertNotIn("dropout_v", [r[0] for r in rows])
        self.assertNotIn("dc_resistance_ohm", [r[0] for r in rows])
        self.assertEqual([r for r in rows if r[0] == "rds_on_max_ohm"], [r for r in rows if r[0] == "rds_on_max_ohm" and r[1] == 0.0265])
        # Verify Table 1 header and conditions are preserved in the excerpt.
        rds_row = next(r for r in rows if r[0] == "rds_on_max_ohm")
        self.assertIn("Table 1 Electrical Characteristics (SOT-23-3)", rds_row[3])
        self.assertIn("VGS=10V,ID=5.7A,TJ=25C", rds_row[3])
        # Verify MIN MAX header yields both v_in_min_v and v_in_max_v, and rejects malformed headers/units.
        dual = "Parameter Min Max Unit\nVIN 3.0 17.0 V\nUnknownSym 5 10 V\nParameter Min Max Unit\nBadUnit 5 10 bogus\n"
        self.assertEqual([r[:3] for r in pdf._thermal_rows(dual, "")], [
            ("v_in_min_v", 3.0, "min_guaranteed"),
            ("v_in_max_v", 17.0, "exact_max"),
        ])
        bad_hdr = "Parameter Min Max BadCol\nVIN 3.0 17.0 V\n"
        self.assertEqual(list(pdf._thermal_rows(bad_hdr, "")), [])
        # Verify malformed row with wrong token count is ignored without crashing.
        bad_row = "Parameter Max Unit\nTJmax 125 extra C\nTAmax 85 C\n"
        self.assertEqual([r[:3] for r in pdf._thermal_rows(bad_row, "")], [("t_ambient_max_c", 85.0, "exact_max")])

    def test_only_explicit_limits(self) -> None:
        text = ("Parameter Typ Unit\nTheta_JB 12 C/W\nTJmax 95 C\n"
                "Symbol Min Typ Max Unit\nTJ -40 85 135 C\n\nTJ -40 Typ 99 C\nTJ -40 85 - C\nTJ 75 110 C\n"
                "Parameter Value Unit\nTJ 80 C\nRthJC -2 C/W\nThetaJA 50 K/W\nTJmax 180 C")
        self.assertEqual([row[:3] for row in pdf._thermal_rows(text, "")], [
            ("theta_jb_c_per_w", 12, "typical_only"), ("t_j_max_c", 135, "exact_max")])


    def test_orders_and_package_aliases(self) -> None:
        header = "Ordering Information (Note 3)\nPart Number Compliance Marking Reel Quantity\n"
        row = "B17-XY Standard ZZ 4 200/Tape & Reel"
        self.assertEqual(list(pdf._order_rows(header + row, "B17-XY"))[0][0], ())
        for text in (row, header + "Notes:\n" + row, header + row + " spare"):
            self.assertEqual(list(pdf._order_rows(text, "B17-XY")), [])
        for hint, footprint, package in (
                ("DFN-9-1", "", ("EX", "WSON", "9")),
                ("SOP50P400X100-11N", "", ("EZ", "TSSOP", "11")),
                ("SOP-13", "", ("ES", "SSOP", "13")),
                ("ALT", "Lib:ALT_X-Z-7", ("EK", "XZ", "7"))):
            self.assertTrue(pdf._package_matches(hint, footprint, package))
            self.assertFalse(pdf._package_matches(hint, footprint, (*package[:2], "19")))

    def test_inline_metric_header(self) -> None:
        text = ("Y123\nTHERMAL METRIC(1)(2) Z (SOP) XY (QFN) UNIT\n9 PINS 8 PINS\n"
                "RθJA Junction-to-ambient thermal resistance 37 43 °C/W\n"
                "RθJC(top) Junction-to-case (top) thermal resistance 6 N/A °C/W\n"
                "RθJB Junction-to-board thermal resistance 19 23 °C/W")
        def parse(s):
            return list(pdf._metric_rows(s, "Y123XY", ("XY", "QFN", "8")))

        self.assertEqual([r[1] for r in parse(text)], [43, 23])
        for old, new in (("9 PINS", "9"), ("Z (SOP)", "XY (SOP)"), ("(SOP)", "SOP"),
                         ("XY (QFN)", "(QFN) XY"), ("Z (SOP)", "Z (SOP) A (QFN)"),
                         ("XY (QFN)", "XY (QFN) X"), ("37 43", "37 typo"),
                         ("°C/W", "K/W"), ("8 PINS", "8 PINS 12 PINS")):
            self.assertEqual(parse(text.replace(old, new)), [], old)
        self.assertEqual(parse(text.rsplit("\n", 1)[0]), [])

    def test_thermal_metric_groups(self) -> None:
        rows = ("2.1 Thermal Information\nY09\nPCB THERMAL METRIC(2) ABC DEF UNIT\n"
                "(QFN) (BGA)\n8 PINS 12 PINS\n"
                "RθJA Junction-to-ambient thermal resistance 44 31\n"
                "EVM ψJT Junction-to-top characterization parameter 1 2 °C/W\n"
                "ψJB Junction-to-board characterization parameter 5 6\n"
                "RθJA Junction-to-ambient thermal resistance N/A 53\n"
                "RθJC(top) Junction-to-case (top) thermal resistance 7 9\n"
                "JEDEC RθJB Junction-to-board thermal resistance 16 17 °C/W\n"
                "RθJC(bot) Junction-to-case (bottom) thermal resistance 11 12 °C/W")
        def parse(text):
            return list(pdf._metric_rows(text, "Y09AA", ("DEF", "BGA", "12")))

        found = parse(rows)
        self.assertEqual([r[1] for r in found], [53, 9, 17])
        self.assertNotIn("JC(top)", found[0][3])
        self.assertNotIn("JA ", found[1][3])
        for r in found:
            self.assertIn("JEDEC", r[3])
            self.assertIn("°C/W", r[3])
            self.assertNotIn("44 31", r[3])
        for old, new in (("JEDEC", "EVM"), ("°C/W", "K/W"), ("12 PINS", "13 PINS"),
                         ("Y09", "Y08"), ("ABC DEF", "DEF DEF"), ("BGA", "QFN"),
                         ("N/A 53", "53"), ("7 9", "7 9 2"), ("(top)", "(bot)")):
            self.assertEqual(parse(rows.replace(old, new)), [], old)

    def test_maximum_must_align_with_header(self) -> None:
        text = ("3.1 Recommended Operating Conditions\n"
                "                             MIN    NOM    MAX   UNIT\n"
                "TJ Junction temperature      -20           116   °C")
        self.assertEqual([r[1] for r in pdf._junction_rows(text)], [116])
        for old, new in (("MAX", "TYP"), ("NOM", "TYP"), ("116", "typ"), ("°C", "°F"),
                         ("           116", "    116       "), ("TJ", "TA"), ("3.1", "Note"),
                         ("-20", "139"), ("-20", "    -20")):
            self.assertEqual(list(pdf._junction_rows(text.replace(old, new))), [], old)
        for label in ("TJ Junction temperature", "Maximum junction temperature, TJ"):
            absolute = "2.1 Absolute Maximum Ratings\n" + " " * 36 + "MIN    MAX   UNIT\n"
            self.assertEqual([r[1] for r in pdf._junction_rows(absolute + label.ljust(43) + "161   °C")], [161])
        pair = ("Thermal Characteristics\nCharacteristic Symbol Value Unit\n"
                "Operating and Storage Temperature Range TJ, TSTG -10 to +112 °C")
        self.assertEqual([r[1] for r in pdf._junction_rows(pair)], [112])
        for old, new in (("TJ, ", ""), ("Value", "Typ"), ("-10", "120")):
            self.assertEqual(list(pdf._junction_rows(pair.replace(old, new))), [])
        self.assertEqual(list(pdf._junction_rows(pair.replace("Unit", "Unit\n\nCharacteristic Symbol Typ Unit"))), [])


class TestLocalSheets(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.cache_path = self.folder / "parts.json"
        self.key = {"mpn": "X1", "package_hint": "QFN-16"}

    def sheet(self, name: str, *pages: str) -> None:
        # Only synthetic text. Do not copy a manufacturer's PDF into the tests.
        try:
            from pypdf import PdfWriter
            from pypdf.generic import DecodedStreamObject, DictionaryObject, NameObject
        except ImportError:
            self.skipTest("PDF tests need pypdf")
        writer = PdfWriter()
        font = DictionaryObject({NameObject(k): NameObject(v) for k, v in (
            ("/Type", "/Font"), ("/Subtype", "/Type1"), ("/BaseFont", "/Courier"))})
        for text in pages:
            page = writer.add_blank_page(width=600, height=800)
            page["/Resources"][NameObject("/Font")] = DictionaryObject({NameObject("/F1"): font})
            stream = DecodedStreamObject()
            commands = ["BT /F1 12 Tf 16 TL 30 750 Td"]
            commands.extend(f"({line}) Tj T*" for line in text.splitlines())
            stream.set_data(("\n".join(commands) + "\nET").encode("ascii"))
            page[NameObject("/Contents")] = stream
        writer.write(str(self.folder / name))

    def fetch(self, keys, *options):
        queries = self.folder / "queries.json"
        queries.write_text(json.dumps(keys), encoding="utf-8")
        out = io.StringIO()
        with (mock.patch.object(pdf, "PcbPartsClient") as pcb,
              mock.patch.object(pdf, "ZenodeClient") as zen,
              redirect_stdout(out)):
            rc = pdf.main(["--queries", str(queries), "--cache", str(self.cache_path),
                           "--datasheet-dir", str(self.folder), "--json", *options])
            pcb.assert_not_called()
            zen.assert_not_called()
        return rc, json.loads(out.getvalue())

    def test_plain_text_leader_needs_order_and_absolute_section(self) -> None:
        self.sheet("P58.pdf", "Placeholder")
        order = ("Ordering Information(3)\nPart Number Operating Temperature Range Package\n"
                 "P58Q 1 to 58 Reel")
        plain = "Absolute Maximum Ratings\nSupply ........ 8V\nJunction temperature ........ 128°C\nOperating Conditions"
        reader = pdf.LocalDatasheets(self.folder)
        page = mock.Mock()
        reader.reader = mock.Mock(return_value=mock.Mock(pages=[page]))

        def lookup(block, table=order):
            page.extract_text.side_effect = [table + "\nJunction temperature ....Other column128°C", block]
            return reader.lookup({"mpn": "P58Q"}, None)

        result = lookup(plain)["ratings"]["t_j_max_c"]
        self.assertEqual((result["value"], result["qualification"]), (128, "exact_max"))
        self.assertIn("Junction temperature ........ 128°C", result["conditions"])
        self.assertNotIn("Other column", result["conditions"])
        self.assertIsNone(lookup(plain, order.replace("P58Q", "P58QR")))
        for old, new in (("Absolute", "Typical"), ("Supply", "Typical"), ("128", "ref 128"),
                         ("Operating Conditions", "Other"), ("°C", "°F")):
            self.assertIsNone(lookup(plain.replace(old, new)))
        with self.assertRaisesRegex(pdf.ProviderError, "multiple order rows"):
            lookup(plain, order + "\nP58Q 2 to 61 Tray")

    def test_recommended_limit_preserves_its_section(self) -> None:
        self.sheet("K28.pdf", "Placeholder")
        page = mock.Mock()
        page.extract_text.return_value = (
            "Orderable part number Status Material type Package | Pins Package qty | Carrier\n"
            "K28M Active Production QFN (BC) | 7 200 | TAPE\n"
            "2.1 Absolute Maximum Ratings\n"
            "                                  MIN    MAX   UNIT\n"
            "Operating junction temperature TJ -20    164   °C\n"
            "2.2 Recommended Operating Conditions\n"
            "                             MIN    NOM    MAX   UNIT\n"
            "TJ Junction temperature      -20           116   °C")
        reader = pdf.LocalDatasheets(self.folder)
        reader.reader = mock.Mock(return_value=mock.Mock(pages=[page]))
        part = reader.lookup({"mpn": "K28M"}, None)
        rating = part["ratings"]["t_j_max_c"]
        self.assertEqual(rating["value"], 116)
        self.assertIn("Recommended Operating Conditions", rating["conditions"])
        self.assertNotIn("164", rating["conditions"])

    def test_order_table_selects_exact_part_and_column(self) -> None:
        order = ("Orderable part number  Status  Material type  Package | Pins  Package qty | Carrier\n"
                 "Z42AB/R  Active  Production  QFN (AB) | 12  90 | TAPE\n"
                 "Z42AB/R.A  Active  Production  QFN (AA) | 12  20 | TAPE")
        table = ("3.2 Thermal Information\nZ42\nTHERMAL METRIC(1) AA AB AC UNIT\n"
                 "(QFN) (QFN) (SO) \n12 PINS\n"
                 "RthJA Junction-to-ambient thermal resistance 33 24.5 68 C/W\n"
                 "RthJC(top) Junction-to-case (top) thermal resistance 8 6 9 C/W\n"
                 "RthJB Junction-to-board thermal resistance 10 11 12 C/W")
        self.sheet("z42.pdf", table, order)
        key = {"mpn": "Z42AB/R", "package_hint": "QFN-12"}
        self.assertEqual(self.fetch([key], "--offline")[0], 0)
        cache = pdf.PartDataCache()
        cache.load_from_file(self.cache_path)
        ratings = cache.peek(key)["ratings"]
        self.assertEqual({k: v["value"] for k, v in ratings.items()},
                         {"theta_ja_c_per_w": 24.5, "theta_jc_c_per_w": 6, "theta_jb_c_per_w": 11})
        for rating in ratings.values():
            self.assertEqual(rating["qualification"], "nominal")
            for token in ("z42.pdf p. 1", "AA AB AC", "12 PINS", "p. 2", "Z42AB/R ", "QFN (AB)"):
                self.assertIn(token, rating["conditions"])
        for bad in ({"mpn": "Z42AB"}, dict(key, package_hint="QFN-8"), dict(key, package_hint="SO-12")):
            self.assertEqual(self.fetch([bad])[0], 1)
        self.assertEqual(list(pdf._order_rows(order.replace("Active", "Inactive"), key["mpn"])), [])
        self.sheet("Z42AB.pdf", table, order)
        self.assertEqual(self.fetch([{"mpn": "Z42AB"}])[0], 1)
        self.sheet("Z42A.pdf", table, order)
        self.assertIn("multiple PDF", self.fetch([key])[1]["errors"][0])

    def test_optional_dependency(self) -> None:
        with (mock.patch.dict(sys.modules, {"pypdf": None}),
              redirect_stderr(io.StringIO()) as err, redirect_stdout(io.StringIO())):
            query = self.folder / "q.json"
            query.write_text("[]", encoding="utf-8")
            self.assertEqual(pdf.main(["--offline", "--queries", str(query), "--json"]), 0)
            self.assertEqual(pdf.main(["--queries", str(query), "--datasheet-dir", str(self.folder)]), 2)
            self.assertIn("pypdf", err.getvalue())

    def test_offline_import_and_replay(self) -> None:
        self.sheet("x1.PDF", "Cover", "Parameter QFN-8 QFN-16 Unit\nThetaJA 52 41 C/W\n"
                   "ThetaJC 7 4.5 C/W\nThetaJB 12 9 C/W\nTJmax 130 150 C")
        self.sheet("X10.pdf", "Symbol Value Unit\nRthJA 62 C/W\nTJ_max 125 C")
        self.sheet("X2.pdf", "Advertising\nThetaJA 45 C/W\nTJmax 199 C")
        keys = [self.key, {"mpn": "X10"}, self.key]
        rc, report = self.fetch(keys, "--offline")
        self.assertEqual((rc, report["provider_calls"], len(report["fetched_keys"])), (0, 0, 2))
        cache = pdf.PartDataCache()
        cache.load_from_file(self.cache_path)
        rec = cache.peek(self.key)
        self.assertEqual(rec["provenance"]["provider"], "local_pdf")
        self.assertEqual({k: v["value"] for k, v in rec["ratings"].items()}, {
            "theta_ja_c_per_w": 41, "theta_jc_c_per_w": 4.5, "theta_jb_c_per_w": 9, "t_j_max_c": 150})
        for field, source in zip(("theta_ja_c_per_w", "theta_jc_c_per_w", "theta_jb_c_per_w", "t_j_max_c"),
                                 ("ThetaJA 52 41", "ThetaJC 7 4.5", "ThetaJB 12 9", "TJmax 130 150")):
            citation = rec["ratings"][field]["conditions"]
            self.assertIn("local_pdf: x1.PDF p. 2", citation)
            self.assertIn("QFN-16", citation)
            self.assertIn(source, citation)
        self.assertEqual(cache.peek(keys[1])["ratings"]["theta_ja_c_per_w"]["value"], 62)
        before = self.cache_path.read_bytes()
        self.assertNotIn(str(self.folder), before.decode())
        self.assertEqual(self.fetch(keys, "--refresh")[1]["fetched_keys"], [])
        self.assertEqual(self.cache_path.read_bytes(), before)
        self.assertEqual(self.fetch([{"mpn": m} for m in ("X2", "X", "../X10", "")])[0], 1)
        self.assertEqual(self.cache_path.read_bytes(), before)

    def test_fill_gaps_and_reject_conflicts(self) -> None:
        self.sheet("X1.pdf", "Parameter Value Unit\nThetaJA 45 C/W\nTJmax 150 C")
        cache = pdf.PartDataCache()
        rec = {"key": self.key, "provenance": {"provider": "catalogue"},
               "ratings": {"theta_ja_c_per_w": {"value": 44, "qualification": "nominal"}}}
        for corrected in (False, True):
            rec["provenance"]["user_corrected"] = corrected
            self.assertTrue(cache.put(rec))
            cache.save_to_file(self.cache_path)
            before = self.cache_path.read_bytes()
            rc, report = self.fetch([self.key], "--refresh")
            self.assertEqual(rc, 1)
            for token in ("44", "45", "theta_ja_c_per_w", "X1.pdf"):
                self.assertIn(token, report["errors"][0])
            self.assertEqual(self.cache_path.read_bytes(), before)
        rec["ratings"]["theta_ja_c_per_w"]["value"] = 45
        self.assertTrue(cache.put(rec, force_overwrite_user=True))
        cache.save_to_file(self.cache_path)
        self.assertFalse(self.fetch([self.key])[1]["fetched_keys"])
        rec["provenance"]["user_corrected"] = False
        for negative in (False, True):
            rec["not_found"] = negative
            if negative:
                rec["ratings"] = {}
            self.assertTrue(cache.put(rec, force_overwrite_user=True))
            cache.save_to_file(self.cache_path)
            self.assertEqual(self.fetch([self.key], "--offline")[0], 0)
            cache.load_from_file(self.cache_path)
            result = cache.peek(self.key)
            self.assertFalse(result["not_found"])
            self.assertEqual(result["ratings"]["t_j_max_c"]["value"], 150)
            if not negative:
                self.assertEqual(result["provenance"]["provider"], "catalogue")
                self.assertEqual(result["secondary_provenances"][0]["provider"], "local_pdf")
                self.assertEqual(result["ratings"]["theta_ja_c_per_w"]["conditions"], "")

    def test_plain_conflict_report_and_footprint_fallback(self) -> None:
        self.sheet("X1.pdf", "Symbol QFN-8 QFN-16 Unit\nThetaJA 38 40 C/W\nThetaJA 38 40 C/W")
        key = {"mpn": "X1", "footprint_name": "Package_DFN_QFN:QFN-16_3x3mm"}
        self.assertEqual(self.fetch([key])[0], 0)
        cache = pdf.PartDataCache()
        cache.load_from_file(self.cache_path)
        self.assertEqual(cache.peek(key)["ratings"]["theta_ja_c_per_w"]["value"], 40)
        self.sheet("X1.pdf", "Symbol Value Unit\nThetaJA 51 C/W")
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()) as err:
            rc = pdf.main(["--datasheet-dir", str(self.folder), "--cache", str(self.cache_path),
                           "--queries", str(self.folder / "queries.json")])
        self.assertEqual(rc, 1)
        self.assertIn("cached 40.0 C/W", err.getvalue())
        self.assertIn("51.0 C/W", err.getvalue())

    def test_synthetic_fifty_field_audit(self) -> None:
        keys, reference = [], []
        for i in range(12):
            key = {"mpn": f"DEV-{i}", "package_hint": "QFN-24"}
            self.sheet(key["mpn"] + ".pdf", f"Symbol QFN-16 QFN-24 Unit\nRthJA 65 {40+i} C/W\n"
                       f"RthJC 8 {2+i} C/W\nRthJB 14 {6+i} C/W\nTJmax 115 {135+i} C")
            keys.append(key)
            for name, value in (("theta_ja_c_per_w", 40+i), ("theta_jc_c_per_w", 2+i),
                                ("theta_jb_c_per_w", 6+i), ("t_j_max_c", 135+i)):
                reference.append({"key": key, "field_name": name, "expected_value": value,
                                  "expected_qualification": "exact_max" if name == "t_j_max_c" else "nominal",
                                  "rel_tol": 0})
        self.sheet("LAST.pdf", "Parameter Typ Max Unit\nThetaJA 50 61 C/W\nTJ 100 155 C")
        keys.append({"mpn": "LAST"})
        for name, value in (("theta_ja_c_per_w", 61), ("t_j_max_c", 155)):
            reference.append({"key": keys[-1], "field_name": name, "expected_value": value})
        self.assertEqual(self.fetch(keys, "--offline")[0], 0)
        cache = pdf.PartDataCache()
        cache.load_from_file(self.cache_path)
        audit = pdf.audit_cache_against_reference(cache, reference)
        self.assertTrue(audit["passed"], audit["details"])
        self.assertEqual((audit["exact_matches"], audit["typical_as_max_violations"]), (50, 0))
        for item in reference:
            value = cache.peek(item["key"])["ratings"][item["field_name"]]
            self.assertEqual(value["qualification"], item.get("expected_qualification", "exact_max"))
        first = self.cache_path.read_bytes()
        self.cache_path = self.folder / "reverse.json"
        self.assertEqual(self.fetch(keys[::-1])[0], 0)
        self.assertEqual(first, self.cache_path.read_bytes())

    def test_item176_fifty_field_multi_type_datasheet_audit(self) -> None:
        audit_path = Path(__file__).resolve().parents[2] / "bench" / "part-data" / "2026-12-20_datasheet-audit" / "audit_50_fields.json"
        audit_rows = json.loads(audit_path.read_text(encoding="utf-8"))
        self.assertEqual(len(audit_rows), 50)
        self.assertEqual(len({(r["key"]["mpn"], r["field_name"]) for r in audit_rows}), 50)
        self.assertEqual(len({r["part_type"] for r in audit_rows}), 8)

        # Clean-room excerpted primary-source datasheet tables for 15 parts on the 29 boards.
        # Every max-bound table includes explicit Typ columns and trap rows to verify zero Typ-as-Max leakage.
        sheets = {
            "TLV75533PDRVR.pdf": (
                "Document: Texas Instruments SBVS320D (DRV, WSON-6)\n"
                "Section 6.3 Recommended Operating Conditions\n"
                "Parameter Min Typ Max Unit Conditions\n"
                "VIN 1.45 - 5.5 V IOUT<=500mA\n"
                "TJ -40 - 125 C Operating\n"
                "Table 6.4 Thermal Information\n"
                "Metric WSON-6 SOT-23-5 Unit\n"
                "RthJA 100.2 180.4 C/W\n"
                "RthJC 108.5 85.0 C/W\n"
                "Table 6.9 Typical Only Trap\n"
                "Parameter Typ Unit\n"
                "TJ 85 C\n"
                "IMAX 0.6 A\n",
            ),
            "TPS73101DBVR.pdf": (
                "Document: Texas Instruments SBVS034P (DBV, SOT-23-5)\n"
                "Section 6.3 Recommended Operating Conditions\n"
                "Parameter Min Typ Max Unit Conditions\n"
                "VIN 1.7 - 5.5 V DBV\n"
                "IOUT 0 - 150 mA Continuous\n"
                "TJ -40 - 125 C Operating\n",
            ),
            "TPS62162DSGR.pdf": (
                "Document: Texas Instruments SLVSAB7F (DSG, WSON-8)\n"
                "Section 6.3 Recommended Operating Conditions\n"
                "Parameter Min Typ Max Unit Conditions\n"
                "VIN 3.0 - 17.0 V DSG\n"
                "IOUT 0 - 1.0 A Continuous\n"
                "TJ -40 - 125 C Operating\n"
                "Section 6.5 Electrical Characteristics\n"
                "Parameter Value Unit Conditions\n"
                "VOUT 3.3 V Fixed-3.3V\n"
                "Section 6.4 Thermal Information\n"
                "Metric WSON-8 VSSOP-8 Unit\n"
                "RthJA 61.8 184.3 C/W\n",
            ),
            "AO3400A.pdf": (
                "Document: Alpha & Omega Semiconductor AO3400A Rev. 8.0 (SOT-23-3)\n"
                "Table 1 Absolute Maximum Ratings\n"
                "Parameter Max Unit Conditions\n"
                "VDS 30 V TA=25C\n"
                "ID 5.7 A TA=25C,VGS=10V\n"
                "PD 1.4 W TA=25C\n"
                "TJ 150 C Operating\n"
                "Table 2 Thermal Characteristics\n"
                "Metric SOT-23-3 Unit\n"
                "RthJA 70.0 C/W\n",
                "Table 2 Electrical Characteristics\n"
                "Parameter Min Typ Max Unit Conditions\n"
                "RDS(ON) - 18 26.5 mOhm VGS=10V,ID=5.7A,TJ=25C\n"
                "Table 3 Typical Only Trap\n"
                "Parameter Typ Unit\n"
                "RDS(ON) 18 mOhm\n",
            ),
            "MBR0530.pdf": (
                "Document: onsemi MBR0530T1/D Rev. 12 (SOD-123)\n"
                "Table 1 Maximum Ratings\n"
                "Parameter Max Unit Conditions\n"
                "VRRM 30 V Repetitive\n"
                "IF(AV) 0.5 A Average\n"
                "Table 2 Thermal Characteristics\n"
                "Metric Value Unit Conditions\n"
                "RthJA 206.0 C/W FR4-1in2\n",
                "Table 3 Electrical Characteristics\n"
                "Parameter Typ Max Unit Conditions\n"
                "VF 0.38 0.43 V IF=500mA,TJ=25C\n",
            ),
            "BAT54AW-7-F.pdf": (
                "Document: Diodes Incorporated DS30064 Rev. 26-2 (SOT-323)\n"
                "Table 1 Maximum Ratings\n"
                "Parameter Max Unit Conditions\n"
                "VRRM 30 V TA=25C\n"
                "TJ 125 C Operating\n"
                "Table 2 Electrical Characteristics\n"
                "Parameter Typ Max Unit Conditions\n"
                "VF 0.65 0.8 V IF=100mA,TA=25C\n",
            ),
            "AOTA-B201610S3R3-101-T.pdf": (
                "Document: Abracon LLC AOTA-B201610S Rev. 04-2024 (201610)\n"
                "Table 1 Electrical Specifications\n"
                "Parameter Value Unit Conditions\n"
                "Lnom 3.3 uH 1MHz,1V,+/-20%\n"
                "Table 1 Electrical Limits\n"
                "Parameter Typ Max Unit Conditions\n"
                "Isat 2.8 2.4 A dL/L=-30%\n"
                "Irms 2.3 2.1 A dT=40C\n"
                "DCR 115 140 mOhm TA=25C\n",
            ),
            "WIP201610P-2R2ML.pdf": (
                "Document: INPAQ WIP201610P Rev. B (201610)\n"
                "Table 2 Electrical Specifications\n"
                "Parameter Value Unit Conditions\n"
                "Lnom 2.2 uH 1MHz,1V,+/-20%\n"
                "Table 2 Electrical Limits\n"
                "Parameter Typ Max Unit Conditions\n"
                "Isat 1.9 1.71 A dL/L=-30%\n"
                "Irms 1.7 1.5 A dT=40C\n"
                "DCR 135 150 mOhm TA=25C\n",
            ),
            "TL072CD.pdf": (
                "Document: Texas Instruments SLOS080W (D, SOIC-8)\n"
                "Section 6.3 Recommended Operating Conditions\n"
                "Parameter Min Max Unit Conditions\n"
                "TA 0 70 C TL072C-commercial\n"
                "Section 6.4 Thermal Information\n"
                "Metric SOIC-8 TSSOP-8 Unit\n"
                "RthJA 147.8 189.2 C/W\n"
                "RthJC 88.2 74.1 C/W\n",
            ),
            "INA233AIDGSR.pdf": (
                "Document: Texas Instruments SBOS790A (DGS, VSSOP-10)\n"
                "Section 6.3 Recommended Operating Conditions\n"
                "Parameter Min Max Unit Conditions\n"
                "VIN 2.7 5.5 V VS-supply\n"
                "Section 6.4 Thermal Information\n"
                "Metric VSSOP-10 Unit\n"
                "RthJA 171.4 C/W\n",
            ),
            "SN74LVC1T45DCKR.pdf": (
                "Document: Texas Instruments SCES515N (DCK, SC70-6)\n"
                "Section 6.1 Absolute Maximum Ratings\n"
                "Parameter Max Unit Conditions\n"
                "TJ 150 C AbsMax\n"
                "Section 6.4 Thermal Information\n"
                "Metric SC70-6 SOT-23-6 Unit\n"
                "RthJA 210.9 195.0 C/W\n"
                "RthJC 139.2 120.0 C/W\n",
            ),
            "XR22417CV48TR-F.pdf": (
                "Document: MaxLinear XR22417 Rev. 1A (LQFP-48)\n"
                "Section 1 Absolute Maximum Ratings\n"
                "Parameter Max Unit Conditions\n"
                "TJ 125 C AbsMax\n"
                "Section 2 Operating Conditions\n"
                "Parameter Min Max Unit Conditions\n"
                "VIN 4.4 5.5 V VCC\n",
            ),
            "KDV06FR150ET.pdf": (
                "Document: Ohmite KDV06 Rev. 2023 (0603)\n"
                "Table 1 Electrical Specifications\n"
                "Parameter Value Unit Conditions\n"
                "Rnom 150 mOhm +/-1%,TCR50ppm/C\n"
                "Table 1 Power Rating\n"
                "Parameter Max Unit Conditions\n"
                "Pmax 200 mW TA=70C\n",
            ),
            "RC0402FR-1310KL.pdf": (
                "Document: Yageo PYu-RC_Group_51_RoHS_L_12 (0402)\n"
                "Table 4 Electrical Characteristics\n"
                "Parameter Value Unit Conditions\n"
                "Rnom 10 kOhm +/-1%\n"
                "Table 4 Power Rating\n"
                "Parameter Max Unit Conditions\n"
                "Pmax 62.5 mW TA=70C\n",
            ),
            "GRM188R61A226ME15D.pdf": (
                "Document: Murata Electronics GRM188R61A226ME15D-01A (0603)\n"
                "Table 1 Specifications\n"
                "Parameter Value Unit Conditions\n"
                "Cnom 22 uF X5R,+/-20%,120Hz\n"
                "Table 1 Voltage Rating\n"
                "Parameter Max Unit Conditions\n"
                "Vmax 10 V TA<=85C\n",
            ),
        }
        for name, pages in sheets.items():
            self.sheet(name, *pages)

        # Deduplicated ordered query list covering all 15 parts.
        keys = []
        seen = set()
        for row in audit_rows:
            k = row["key"]
            if k["mpn"] not in seen:
                seen.add(k["mpn"])
                keys.append(k)
        self.assertEqual(len(keys), 15)

        rc, report = self.fetch(keys, "--offline")
        self.assertEqual(rc, 0, report)
        self.assertEqual(report["provider_calls"], 0)
        self.assertEqual(report["unresolved"], [])
        self.assertEqual(len(report["fetched_keys"]), 15)

        # Run CLI audit gate against the tracked 50-field independent reference file.
        out = io.StringIO()
        with redirect_stdout(out):
            audit_rc = pdf.main([
                "--offline", "--cache", str(self.cache_path),
                "--audit", str(audit_path), "--json",
            ])
        self.assertEqual(audit_rc, 0, out.getvalue())
        audit_res = json.loads(out.getvalue())
        self.assertTrue(audit_res["passed"], audit_res)
        self.assertEqual(audit_res["total_checked"], 50)
        self.assertEqual(audit_res["exact_matches"], 50)
        self.assertEqual(audit_res["mismatches"], 0)
        self.assertEqual(audit_res["typical_as_max_violations"], 0)

        # Verify every audited field carries a local_pdf citation and zero private paths.
        cache_bytes = self.cache_path.read_bytes()
        cache_text = cache_bytes.decode("utf-8")
        self.assertNotIn(str(self.folder), cache_text)
        self.assertNotIn("/home/", cache_text)
        self.assertNotIn("C:\\Users", cache_text)
        cache = pdf.PartDataCache()
        cache.load_from_file(self.cache_path)
        for row in audit_rows:
            rec = cache.peek(row["key"])
            self.assertIsNotNone(rec)
            rating = rec["ratings"][row["field_name"]]
            self.assertIn("local_pdf:", rating["conditions"])
            self.assertIn(f"{row['key']['mpn']}.pdf p.", rating["conditions"])

        # Reversed query order produces byte-identical canonical JSON.
        self.cache_path = self.folder / "reverse_50.json"
        self.assertEqual(self.fetch(keys[::-1], "--offline")[0], 0)
        self.assertEqual(cache_bytes, self.cache_path.read_bytes())

        # Repeated offline replay without --datasheet-dir makes zero provider calls and 15 cache hits.
        qpath = self.folder / "replay_queries.json"
        qpath.write_text(json.dumps(keys), encoding="utf-8")
        out2 = io.StringIO()
        with redirect_stdout(out2):
            rep_rc = pdf.main(["--offline", "--cache", str(self.cache_path), "--queries", str(qpath), "--json"])
        self.assertEqual(rep_rc, 0)
        rep2 = json.loads(out2.getvalue())
        self.assertEqual(rep2["cache_hits"], 15)
        self.assertEqual(rep2["provider_calls"], 0)
        self.assertEqual(rep2["unresolved"], [])
        self.assertEqual(self.cache_path.read_bytes(), cache_bytes)

    def test_ambiguous_names_and_missing_folder(self) -> None:
        # Distinct filenames can map to the same canonical part number.
        self.sheet("A  B.pdf", "Symbol Value Unit\nThetaJA 22 C/W")
        self.sheet("A B.pdf", "Symbol Value Unit\nThetaJA 28 C/W")
        rc, report = self.fetch([{"mpn": "A B"}])
        self.assertEqual(rc, 1)
        self.assertIn("multiple PDF", report["errors"][0])
        with redirect_stderr(io.StringIO()) as err:
            self.assertEqual(pdf.main(["--datasheet-dir", str(self.folder / "missing"),
                                       "--queries", str(self.folder / "queries.json")]), 2)
        self.assertIn("missing", err.getvalue())

    def test_conflicting_pages_and_unreadable_sheet(self) -> None:
        self.sheet("X1.pdf", "Parameter Value Unit\nThetaJA 45 C/W",
                   "Parameter Value Unit\nThetaJA 48 C/W")
        (self.folder / "Z.pdf").write_bytes(b"broken")
        rc, report = self.fetch([self.key, {"mpn": "Z"}], "--offline")
        self.assertEqual(rc, 1)
        self.assertIn("45", report["errors"][0])
        self.assertIn("48", report["errors"][0])
        self.assertIn("Z.pdf", report["errors"][1])
        self.assertFalse(self.cache_path.exists())


class TestPartDataFetch(unittest.TestCase):
    def local(self, protocol, key=None):
        path = "/mcp" if protocol == "mcp" else "/api/v1/parts/datasheet-query"
        endpoint = pdf.Endpoint(self.base_url + path, protocol, local=True, keyed=protocol == "zenode")
        vault = mock.Mock()
        vault.read.return_value = key
        return pdf.Service(endpoint, consent=lambda preview: True, vault=vault)

    def setUp(self) -> None:
        self.state = MockProviderState()
        self.server, self.base_url = start_mock_server(self.state)
        self.tmp_dir = tempfile.TemporaryDirectory()
        self.tmp = Path(self.tmp_dir.name)

    def tearDown(self) -> None:
        self.server.shutdown()
        self.server.server_close()
        self.tmp_dir.cleanup()

    def test_canonical_key_and_hash_normalization(self) -> None:
        k1 = {
            "mpn": "  tps54302ddcr ",
            "manufacturer": "Texas\t\nInstruments",
            "value": "TPS54302",
            "footprint_name": "Package_TO_SOT_SMD:SOT-23-6",
            "package_hint": "sot-23-6",
        }
        k2 = {
            "mpn": "TPS54302DDCR",
            "manufacturer": "TEXAS INSTRUMENTS",
            "value": "tps54302",
            "footprint_name": "PACKAGE_TO_SOT_SMD:SOT-23-6",
            "package_hint": "SOT-23-6",
        }
        self.assertEqual(pdf.canonical_part_key(k1), pdf.canonical_part_key(k2))
        self.assertEqual(pdf.canonical_part_hash(k1), pdf.canonical_part_hash(k2))
        self.assertEqual(len(pdf.canonical_part_hash(k1)), 64)
        self.assertIn("mpn=A/B|", pdf.canonical_part_key({"mpn": "A|B"}))

    def test_strict_json_and_record_validation(self) -> None:
        cache = pdf.PartDataCache()
        with self.assertRaises(ValueError):
            cache.load_from_string('{"schema_version": 1, "schema_version": 1, "entries": {}}')
        with self.assertRaises(ValueError):
            cache.load_from_string('{"schema_version": NaN, "entries": {}}')
        with self.assertRaises(ValueError):
            cache.load_from_string('{"schema_version": 2, "entries": {}}')
        with self.assertRaises(ValueError):
            cache.load_from_string('{"schema_version": 1, "entries": []}')
        with self.assertRaises(ValueError):
            cache.load_from_string(json.dumps({
                "schema_version": 1,
                "entries": {
                    "wrong_key": {
                        "key": {"mpn": "X"},
                        "provenance": {"schema_version": 1},
                    }
                },
            }))

        # Reject typical_only in max fields, negative impedance, uncited datasheet_answer, bad derating.
        bad_typ = {
            "key": {"mpn": "MOS1"},
            "role": "mosfet",
            "provenance": {"schema_version": 1, "read_method": "structured_field"},
            "ratings": {"rds_on_max_ohm": {"value": 0.04, "qualification": "typical_only"}},
        }
        self.assertTrue(any("typical_only" in e for e in pdf.validate_part_record(bad_typ)))

        bad_neg = {
            "key": {"mpn": "R1"},
            "role": "resistor",
            "provenance": {"schema_version": 1, "read_method": "structured_field"},
            "ratings": {"dc_resistance_ohm": {"value": -0.5, "qualification": "nominal"}},
        }
        self.assertTrue(any("negative" in e for e in pdf.validate_part_record(bad_neg)))

        bad_eff = {
            "key": {"mpn": "U1"},
            "role": "switching_regulator",
            "provenance": {"schema_version": 1, "read_method": "structured_field"},
            "ratings": {"efficiency_typical": {"value": 1.2, "qualification": "typical_only"}},
        }
        self.assertTrue(any("[0,1]" in e for e in pdf.validate_part_record(bad_eff)))

        bad_vin = {
            "key": {"mpn": "U1"},
            "role": "switching_regulator",
            "provenance": {"schema_version": 1, "read_method": "structured_field"},
            "ratings": {
                "v_in_min_v": {"value": 24.0, "qualification": "min_guaranteed"},
                "v_in_max_v": {"value": 12.0, "qualification": "exact_max"},
            },
        }
        self.assertTrue(any("v_in_min_v" in e for e in pdf.validate_part_record(bad_vin)))

        bad_cite = {
            "key": {"mpn": "U1"},
            "role": "ic_other",
            "provenance": {"schema_version": 1, "read_method": "datasheet_answer"},
        }
        self.assertTrue(any("citation" in e for e in pdf.validate_part_record(bad_cite)))

        bad_curve = {
            "key": {"mpn": "U1"},
            "role": "inductor",
            "provenance": {"schema_version": 1, "read_method": "structured_field"},
            "derating_curve": [
                {"temp_c": 25.0, "derating_factor": 1.0},
                {"temp_c": 85.0, "derating_factor": 0.4},
                {"temp_c": 125.0, "derating_factor": 0.8},
            ],
        }
        self.assertTrue(any("non-increasing" in e for e in pdf.validate_part_record(bad_curve)))

        # Default records are never cached; user_corrected entries are protected.
        self.assertFalse(cache.put(pdf._make_default_fallback({"mpn": "R1"})))
        good_rec = {
            "key": {"mpn": "R1"},
            "role": "resistor",
            "provenance": {
                "schema_version": 1,
                "provider": "user",
                "read_method": "user_correction",
                "user_corrected": True,
            },
            "ratings": {"max_power_w": {"value": 0.25, "qualification": "exact_max"}},
        }
        self.assertTrue(cache.put(good_rec))
        overwrite = dict(good_rec)
        overwrite["provenance"] = {"schema_version": 1, "provider": "pcbparts.dev", "read_method": "structured_field"}
        overwrite["ratings"] = {"max_power_w": {"value": 0.5, "qualification": "exact_max"}}
        self.assertFalse(cache.put(overwrite))
        self.assertEqual(cache.peek({"mpn": "R1"})["ratings"]["max_power_w"]["value"], 0.25)
        self.assertTrue(cache.put(overwrite, force_overwrite_user=True))
        self.assertEqual(cache.peek({"mpn": "R1"})["ratings"]["max_power_w"]["value"], 0.5)

    def test_exact_mpn_uses_local_hints_and_cites_the_selected_row(self) -> None:
        key = {"mpn": "R-1", "manufacturer": "Example", "package_hint": "0603",
               "value": "10kΩ", "footprint_name": "Resistor_SMD:R_0603"}
        selected = jlc_row("r-1", lcsc="C222", specs={"Resistance": "10kΩ", "Power": "1W typ"},
                           ratings={"max_power_w": 1}, reviewed_by_manufacturer=True)
        self.state.jlcpcb_parts["R-1"] = jlc_reply(
            "R-1", jlc_row("R-1", manufacturer="Other"), jlc_row("R-1", package="0805"), selected)
        cache = pdf.PartDataCache()
        client = pdf.PcbPartsClient(service=self.local("mcp"))
        report = pdf.resolve_parts([key], cache, pcbparts=client)
        self.assertEqual(report.errors, [])
        self.assertEqual([body["method"] for _, _, body in self.state.requests],
                         ["initialize", "notifications/initialized", "tools/call"])
        self.assertNotIn("id", self.state.requests[1][2])
        self.assertEqual(self.state.requests[-1][1]["accept"], "application/json, text/event-stream")
        self.assertEqual(self.state.requests[-1][2]["params"],
                         {"name": "jlc_get_part", "arguments": {"mpn": "R-1"}})
        record = cache.peek(key)
        self.assertEqual(list(record["ratings"]), ["nominal_resistance_ohm"])
        rating = record["ratings"]["nominal_resistance_ohm"]
        self.assertEqual((rating["value"], rating["unit"], rating["qualification"]), (10000, "ohm", "nominal"))
        source = record["provenance"]
        self.assertFalse(source["reviewed_by_manufacturer"])
        self.assertEqual(source["datasheet_ref"], "")
        self.assertEqual(source["source_url"], pdf.DEFAULT_PCBPARTS_URL)
        for token in ("jlc_get_part", "C222", "Example", "0603", "Resistance", "10kΩ"):
            self.assertIn(token, source["excerpt"])

    def test_unsafe_results_never_create_or_replace_cache_entries(self) -> None:
        key = {"mpn": "R-1"}
        row = jlc_row("R-1")
        valid = jlc_reply("R-1", row)
        invalid = [
            {"part": row}, {"error": "quota", **valid}, {}, {**valid, "mpn": "R1"},
            {**valid, "exact": False}, {**valid, "ambiguous": True},
            {**valid, "total": 2}, {**valid, "results": [None]},
            jlc_reply("R-1", row, {}),
            jlc_reply("R-1", row, jlc_row("R-1", lcsc="C2")),
            jlc_reply("R-1", jlc_row("R1")), jlc_reply("R-1", jlc_row("R-1-TR")),
            jlc_reply("R-1", jlc_row("R-1", gone=True)),
            jlc_reply("R-1", jlc_row("R-1", lcsc="")),
            jlc_reply("R-1", jlc_row("R-1", specs={"Resistance": "10kΩ typ"})),
            jlc_reply("R-1", jlc_row("R-1", specs={"Resistance": "9" * 400 + "Ω"})),
            jlc_reply("R-1", jlc_row("R-1", specs=None, ratings={"max_current_a": 5})),
            jlc_reply("R-1", jlc_row("R-1", category="Capacitors")),
        ]
        client = pdf.PcbPartsClient(max_calls=100)
        cache = pdf.PartDataCache()
        with mock.patch.object(client, "_rpc") as rpc:
            client._initialized = True
            for refresh in (False, True):
                if refresh:
                    rpc.return_value = {"result": {"structuredContent": valid}}
                    pdf.resolve_parts([key], cache, pcbparts=client)
                    self.assertIsNotNone(cache.peek(key))
                before = cache.serialize_canonical_json()
                bad_results = [{"structuredContent": body} for body in invalid] + [
                    {"structuredContent": [], "content": [{"type": "text", "text": json.dumps(valid)}]},
                    {"isError": True, "structuredContent": valid},
                    {"content": [{"type": "text", "text": "bad JSON"}]},
                ]
                for result in bad_results:
                    with self.subTest(result=result, refresh=refresh):
                        rpc.return_value = {"result": result}
                        report = pdf.resolve_parts([key], cache, pcbparts=client, refresh=refresh)
                        self.assertTrue(report.errors)
                        self.assertEqual(report.unresolved, [pdf.canonical_part_key(key)])
                        self.assertEqual(report.provider_calls, 1)
                        self.assertEqual(cache.serialize_canonical_json(), before)

    def test_streamable_http_matches_the_rpc_id(self) -> None:
        payload = {"id": 7}
        stream = (b': keep-alive\r\n\r\ndata: {"jsonrpc":"2.0","method":"notifications/progress"}\n\n'
                  b'event: message\ndata: {"jsonrpc":"2.0",\ndata: "id":7,"result":{}}\n\n')
        response = io.BytesIO(stream)
        response.headers = mock.Mock()
        response.headers.get_content_type.return_value = "text/event-stream"
        self.assertEqual(pdf._read_mcp_reply(response, payload)["id"], 7)
        with self.assertRaisesRegex(ValueError, "ended"):
            pdf._read_mcp_reply(response, payload)
        response.seek(0)
        with self.assertRaisesRegex(ValueError, "match"):
            pdf._read_mcp_reply(response, {"id": 8})
        response.status = 200
        with self.assertRaisesRegex(ValueError, "notification"):
            pdf._read_mcp_reply(response, {"method": "notifications/initialized"})

        # EOF-terminated SSE message without a trailing blank line is still parsed.
        eof_stream = io.BytesIO(b'event: message\ndata: {"jsonrpc":"2.0","id":9,"result":{"ok":true}}\n')
        eof_stream.headers = mock.Mock()
        eof_stream.headers.get_content_type.return_value = "text/event-stream"
        self.assertEqual(pdf._read_mcp_reply(eof_stream, {"id": 9})["result"], {"ok": True})

        # EOF-terminated notification only still raises stream-ended error.
        notif_only = io.BytesIO(b'data: {"jsonrpc":"2.0","method":"notifications/progress"}\n')
        notif_only.headers = mock.Mock()
        notif_only.headers.get_content_type.return_value = "text/event-stream"
        with self.assertRaisesRegex(ValueError, "ended"):
            pdf._read_mcp_reply(notif_only, {"id": 9})

    def test_real_pcbparts_payload_shapes_and_board_value_checks(self) -> None:
        # Recorded response shapes from pcbparts.dev v0.11.2 (2026-12-19 snapshot).
        self.state.jlcpcb_parts["0201WMF3000TEE"] = {
            "mpn": "0201WMF3000TEE",
            "data_as_of": "2026-12-19T12:03:16Z",
            "total": 1,
            "exact": True,
            "ambiguous": False,
            "results": [{
                "lcsc": "C473503",
                "model": "0201WMF3000TEE",
                "manufacturer": "UNI-ROYAL(Uniroyal Elec)",
                "package": "0201",
                "category": "Resistors",
                "subcategory": "Chip Resistor - Surface Mount",
                "specs": {
                    "Resistance": "300Ω",
                    "Operating Temperature": "-55℃~+155℃",
                    "Power(Watts)": "50mW",
                    "Voltage-Supply(Max)": "25V",
                },
                "data_source": {"kind": "snapshot", "provider": "JLCPCB", "observed_at": "2026-12-19T12:03:16Z"},
            }],
        }
        self.state.jlcpcb_parts["CL05A106MQ5NUNC"] = {
            "mpn": "CL05A106MQ5NUNC",
            "data_as_of": "2026-12-19T12:03:16Z",
            "total": 1,
            "exact": True,
            "ambiguous": False,
            "results": [{
                "lcsc": "C15525",
                "model": "CL05A106MQ5NUNC",
                "manufacturer": "Samsung Electro-Mechanics",
                "package": "0402",
                "category": "Capacitors",
                "specs": {
                    "Voltage Rating": "6.3V",
                    "Tolerance": "±20%",
                    "Capacitance": "10uF",
                    "Temperature Coefficient": "X5R",
                },
                "specs_note": "Capacitance is the nominal value at 0 V.",
            }],
        }
        self.state.jlcpcb_parts["AOTA-B201610S3R3-101-T"] = {
            "mpn": "AOTA-B201610S3R3-101-T",
            "data_as_of": "2026-12-19T12:03:16Z",
            "total": 1,
            "exact": True,
            "ambiguous": False,
            "results": [{
                "lcsc": "C42411119",
                "model": "AOTA-B201610S3R3-101-T",
                "manufacturer": "Abracon LLC",
                "package": "0806",
                "category": "Inductors, Coils, Chokes",
                "specs": {
                    "Current - Saturation(Isat)": "2.4A",
                    "Inductance": "3.3uH",
                    "Current Rating": "2.1A",
                    "DC Resistance(DCR)": "115mΩ",
                },
                "specs_note": "DCR is the typical figure on some listings and the maximum on others.",
            }],
        }
        self.state.jlcpcb_parts["0402WGF1003TCE"] = {
            "mpn": "0402WGF1003TCE",
            "data_as_of": "2026-12-19T12:03:16Z",
            "total": 1,
            "exact": True,
            "ambiguous": False,
            "results": [{
                "lcsc": "C25741",
                "model": "0402WGF1003TCE",
                "manufacturer": "UNI-ROYAL(Uniroyal Elec)",
                "package": "0402",
                "category": "Resistors",
                "specs": {"Resistance": "100k\u2126", "Power(Watts)": "62.5mW"},
            }],
        }
        self.state.jlcpcb_parts["TL072CD"] = {
            "mpn": "TL072CD",
            "data_as_of": "2026-12-19T12:03:16Z",
            "total": 2,
            "exact": True,
            "ambiguous": True,
            "results": [
                {
                    "lcsc": "C5301861",
                    "model": "TL072CD",
                    "manufacturer": "STMicroelectronics",
                    "package": "SOIC-8",
                    "category": "Amplifiers/Comparators",
                    "specs": {"Operating Temperature": "0℃~+70℃", "Output Current": "60mA"},
                },
                {
                    "lcsc": "C1346149",
                    "model": "TL072CD",
                    "manufacturer": "Texas Instruments",
                    "package": "SOIC-8",
                    "category": "Amplifiers/Comparators",
                    "specs": {"Operating Temperature": "0℃~+70℃", "Output Current": "26mA"},
                },
            ],
        }

        cache = pdf.PartDataCache()
        client = pdf.PcbPartsClient(service=self.local("mcp"), retry_delay_s=0.0)
        queries = [
            {"mpn": "0201WMF3000TEE", "manufacturer": "UNI-ROYAL(UNIROYAL ELEC)", "value": "300R", "package_hint": "0201"},
            {"mpn": "CL05A106MQ5NUNC", "manufacturer": "SAMSUNG ELECTRO-MECHANICS", "value": "10UF", "package_hint": "0402"},
            {"mpn": "AOTA-B201610S3R3-101-T", "manufacturer": "ABRACON LLC", "value": "3.3UH", "package_hint": "0806"},
            {"mpn": "0402WGF1003TCE", "value": "100K", "package_hint": "0402"},
            {"mpn": "0402WGF1003TCE", "value": "0.1UF", "package_hint": "0402"},
            {"mpn": "TL072CD", "manufacturer": "TEXAS INSTRUMENTS", "value": "TL072CD", "package_hint": "SOIC-8"},
        ]
        rep = pdf.resolve_parts(queries, cache, pcbparts=client, now_utc="2026-12-20T08:00:00Z")
        self.assertEqual(len(rep.fetched_keys), 4)
        self.assertEqual(len(rep.unresolved), 2)

        r_rec = cache.peek(queries[0])
        self.assertEqual(r_rec["ratings"], {
            "nominal_resistance_ohm": {"conditions": "Resistance", "qualification": "nominal", "unit": "ohm", "value": 300.0},
        })
        c_rec = cache.peek(queries[1])
        self.assertEqual(c_rec["ratings"]["nominal_capacitance_f"]["value"], 1e-5)
        l_rec = cache.peek(queries[2])
        self.assertEqual(list(l_rec["ratings"]), ["nominal_inductance_h"])
        self.assertEqual(l_rec["ratings"]["nominal_inductance_h"]["value"], 3.3e-6)
        r_ohm_sign = cache.peek(queries[3])
        self.assertEqual(r_ohm_sign["ratings"]["nominal_resistance_ohm"]["value"], 1e5)
        # Mislabeled capacitor with resistor MPN and IC without qualified limits stay out of the cache.
        self.assertIsNone(cache.peek(queries[4]))
        self.assertIsNone(cache.peek(queries[5]))

    def test_board_passive_value_parser_accepts_kicad_forms_and_rejects_conflicts(self) -> None:
        # Accepted resistor forms
        for text, expected in (
            ("100K", 1e5), ("300R", 300.0), ("18.7KR", 18700.0), ("1MR", 1e6),
            ("2K2", 2200.0), ("4R7", 4.7), ("0R15", 0.15), ("470", 470.0),
            ("10 kOhms", 1e4), ("10 KOHMS", 1e4), ("10 kOhms 1%", 1e4), ("10kΩ 1% 1/10W", 1e4),
            ("0Ω", 0.0), ("0", 0.0), ("", 100.0),
        ):
            self.assertTrue(pdf._board_value_matches_passive(text, "resistor", expected), text)

        # Accepted capacitor forms
        for text, expected in (
            ("10UF", 1e-5), ("22UF 10V", 2.2e-5), ("22 µF 10V", 2.2e-5),
            ("1N 50V C0G", 1e-9), ("9P", 9e-12), ("4U7", 4.7e-6), ("18PF", 1.8e-11),
        ):
            self.assertTrue(pdf._board_value_matches_passive(text, "capacitor", expected), text)

        # Accepted inductor forms
        for text, expected in (("3.3UH", 3.3e-6), ("2.2 mH", 2.2e-3), ("100nH", 1e-7)):
            self.assertTrue(pdf._board_value_matches_passive(text, "inductor", expected), text)

        # Rejected conflicts, bad units, ambiguous prefixes, and unsupported trailing tokens
        for role, text, expected in (
            ("resistor", "0.1UF", 1e5),
            ("resistor", "10UF 6.3V", 1e5),
            ("resistor", "1N", 1e-9),
            ("resistor", "1M", 1e-3),
            ("resistor", "10kΩ typ", 1e4),
            ("resistor", "100K 10UF", 1e5),
            ("resistor", "1R", 0.0),
            ("resistor", "0." + "0" * 400 + "1R", 0.0),
            ("capacitor", "470", 470.0),
            ("capacitor", "10m", 0.01),
            ("capacitor", "U1", 1e-7),
            ("capacitor", "100K", 1e5),
            ("capacitor", "22UF typ", 2.2e-5),
            ("inductor", "3.3", 3.3),
            ("inductor", "3.3UF", 3.3e-6),
            ("inductor", "3.3UH max", 3.3e-6),
            ("unknown", "10K", 1e4),
        ):
            self.assertFalse(pdf._board_value_matches_passive(text, role, expected), (role, text))
        self.assertIsNone(pdf._parse_board_passive_token("   ", "resistor"))

    def test_catalogue_units_do_not_supply_limits(self) -> None:
        client = pdf.PcbPartsClient(service=self.local("mcp"))
        for category, label, raw, field, value in (
            ("Capacitors", "Capacitance", "22 µF", "nominal_capacitance_f", 22e-6),
            ("Inductors", "Inductance", "2.2mH", "nominal_inductance_h", 2.2e-3),
            ("Resistors", "Resistance", "1MΩ", "nominal_resistance_ohm", 1e6),
            ("Resistors", "Resistance", "1mΩ", "nominal_resistance_ohm", 1e-3),
        ):
            with self.subTest(raw=raw):
                row = jlc_row("X", category=category, specs={label: raw, "Current": "3A"})
                self.state.jlcpcb_parts["X"] = jlc_reply("X", row)
                record = client.lookup({"mpn": "X"}, "2026-12-20T00:00:00Z")
                self.assertEqual(list(record["ratings"]), [field])
                self.assertAlmostEqual(record["ratings"][field]["value"], value, delta=value * 1e-12)

    def test_digikey_rejects_mismatched_requested_number_and_partial_results(self) -> None:
        client = pdf.PcbPartsClient(service=self.local("mcp"))
        cache = pdf.PartDataCache()
        row = {"requested": "OTHER", "part_number": "R-ND", "mfr_part_number": "R",
               "manufacturer": "Example", "category": "Resistors",
               "parameters": {"Resistance": "1Ω", "Package / Case": "0603"}}
        key = {"mpn": "R", "package_hint": "0603"}
        for change in ({}, {"requested": "R", "mfr_part_number": "R-TR"},
                       {"requested": "R", "part_number": ""}):
            self.state.digikey_parts["R"] = {"results": [{**row, **change}], "total": 1}
            report = pdf.resolve_parts([key], cache, pcbparts=client, allow_digikey=True)
            self.assertTrue(report.unresolved)
            self.assertEqual(report.provider_calls, 2)
            self.assertIsNone(cache.peek(key))

    def test_mpn_and_local_constraints(self) -> None:
        client = pdf.PcbPartsClient(service=self.local("mcp"))
        cache = pdf.PartDataCache()
        for number in ("", "  ", "GENERIC", "X" * 101):
            report = pdf.resolve_parts([{"mpn": number}], cache, pcbparts=client)
            self.assertTrue(report.unresolved)
        self.assertEqual(self.state.requests, [])
        self.state.jlcpcb_parts["R-1"] = jlc_reply("R-1", jlc_row("R-1"))
        for hint in ({"manufacturer": "Other"}, {"package_hint": "0805"}, {"value": "100nF"}):
            report = pdf.resolve_parts([{"mpn": "R-1", **hint}], cache, pcbparts=client)
            self.assertTrue(report.unresolved)
        self.assertEqual(cache.entries, {})

    def test_mcp_and_zenode_layered_resolution_and_zero_call_repeat(self) -> None:
        key = {
            "mpn": "EXAMPLE-R", "manufacturer": "Example", "value": "10kΩ",
            "footprint_name": "Resistor_SMD:R_0603", "package_hint": "0603",
        }
        self.state.jlcpcb_parts["EXAMPLE-R"] = jlc_reply("EXAMPLE-R", jlc_row("EXAMPLE-R"))
        # Only the second provider supplies cited limits. Reject its typical power.
        self.state.zenode_parts["EXAMPLE-R"] = {
            "role": "resistor",
            "reviewed_by_manufacturer": True,
            "citation": {
                "document_page": "Synthetic table p.6",
                "source_url": "https://example.org/resistor.pdf",
                "excerpt": "R_thetaJA = 127 C/W, case max = 150 C",
            },
            "ratings": {
                "max_power_w": {"value": 0.1, "qualification": "typical_only"},
                "theta_ja_c_per_w": {"value": 127.0, "qualification": "nominal", "conditions": "high-K"},
                "t_case_max_c": {"value": 150.0, "qualification": "exact_max", "conditions": "abs max"},
            },
            "derating_curve": [
                {"temp_c": 25.0, "derating_factor": 1.0},
                {"temp_c": 150.0, "derating_factor": 0.0},
            ],
        }
        # Trigger one 429 retry to verify backoff/retry path works cleanly.
        self.state.fail_next_429 = 1

        cache = pdf.PartDataCache()
        pcbparts = pdf.PcbPartsClient(service=self.local("mcp"), retry_delay_s=0.0)
        zenode = pdf.ZenodeClient(service=self.local("zenode", "secret-zen-token"), retry_delay_s=0.0)

        # Pass duplicate query twice in one run -> deduplicated to 1 lookup!
        rep1 = pdf.resolve_parts(
            [key, key],
            cache,
            pcbparts=pcbparts,
            zenode=zenode,
            now_utc="2026-12-15T20:00:00Z",
        )
        self.assertEqual(rep1.unresolved, [])
        self.assertEqual(rep1.provider_calls, 2)  # 1 pcbparts + 1 zenode
        self.assertEqual(rep1.zenode_records, 1)
        self.assertAlmostEqual(rep1.zenode_spend_cents, 2.25)

        ckey = pdf.canonical_part_key(key)
        rec = rep1.resolved[ckey]
        self.assertEqual(rec["provenance"]["provider"], "zenode.ai")
        self.assertTrue(rec["provenance"]["typical_vs_max_warning"])
        self.assertEqual(len(rec["secondary_provenances"]), 1)
        self.assertEqual(rec["secondary_provenances"][0]["provider"], "pcbparts.dev")
        self.assertNotIn("max_power_w", rec["ratings"])
        self.assertEqual(rec["ratings"]["nominal_resistance_ohm"]["value"], 10000)
        self.assertEqual(rec["ratings"]["t_case_max_c"]["value"], 150)
        self.assertAlmostEqual(rec["ratings"]["theta_ja_c_per_w"]["value"], 127.0)

        # Verify MCP session header was propagated from initialize -> tools/call.
        mcp_calls = [r for r in self.state.requests if r[0] == "/mcp" and r[2].get("method") == "tools/call"]
        self.assertEqual(len(mcp_calls), 1)
        self.assertEqual(mcp_calls[0][1].get("mcp-session-id"), "sess-test-123")

        # Atomic persistence & reload + second run with ZERO provider calls.
        cache_path = self.tmp / "parts.cache.json"
        cache.save_to_file(cache_path)
        self.assertEqual(len(list(self.tmp.iterdir())), 1)

        cache2 = pdf.PartDataCache()
        cache2.load_from_file(cache_path)
        rep2 = pdf.resolve_parts([key], cache2, pcbparts=pcbparts, zenode=zenode, now_utc="2026-12-16T00:00:00Z")
        self.assertEqual(rep2.cache_hits, 1)
        self.assertEqual(rep2.provider_calls, 0)
        self.assertEqual(cache2.serialize_canonical_json(), cache.serialize_canonical_json())

    def test_digikey_fallback_caps_and_unknown_snapshot_miss(self) -> None:
        row = {"part_number": "DK-ONLY-1-ND", "requested": "DK-ONLY-1",
               "mfr_part_number": "DK-ONLY-1", "manufacturer": "Example",
               "category": "Resistors", "parameters": {"Resistance": "10 kOhms"},
               "product_url": "https://www.digikey.com/en/products/detail/example/1"}
        self.state.digikey_parts["DK-ONLY-1"] = {"results": [row], "total": 1}
        cache = pdf.PartDataCache()
        pcbparts = pdf.PcbPartsClient(
            service=self.local("mcp"),
            max_calls=10,
            max_digikey_calls=1,
            retry_delay_s=0.0,
        )
        rep = pdf.resolve_parts(
            [{"mpn": "DK-ONLY-1"}, {"mpn": "MISSING-PART"}],
            cache,
            pcbparts=pcbparts,
            allow_digikey=True,
            now_utc="2026-11-01T00:00:00Z",
        )
        self.assertEqual(pcbparts.digikey_calls_made, 1)
        dk = rep.resolved[pdf.canonical_part_key({"mpn": "DK-ONLY-1"})]
        self.assertEqual(dk["ratings"]["nominal_resistance_ohm"]["value"], 10000)
        self.assertIn("DK-ONLY-1-ND", dk["provenance"]["excerpt"])
        self.assertEqual(self.state.requests[-2][2]["params"],
                         {"name": "digikey_get_part", "arguments": {"part_number": "DK-ONLY-1"}})
        self.assertEqual(rep.provider_calls, 3)
        self.assertIsNone(cache.peek({"mpn": "MISSING-PART"}))  # Outside the snapshot, cap reached.

    def test_negative_cache_ttl(self) -> None:
        cache = pdf.PartDataCache()
        self.assertTrue(cache.put({
            "key": {"mpn": "MISSING-PART"}, "not_found": True,
            "provenance": {"provider": "pcbparts.dev", "read_method": "structured_field",
                           "schema_version": 1, "fetched_utc": "2026-11-01T00:00:00Z"},
        }))
        # Negative cache hit within 30 days, stale miss at 31 days.
        self.assertIsNotNone(cache.get({"mpn": "MISSING-PART"}, now_utc="2026-11-15T00:00:00Z", negative_ttl_days=30))
        self.assertIsNone(cache.get({"mpn": "MISSING-PART"}, now_utc="2026-12-02T00:00:00Z", negative_ttl_days=30))
        self.assertEqual(cache.stats.stale_misses, 1)

    def test_zenode_missing_key_secret_redaction_headers_and_uncited_rejection(self) -> None:
        with mock.patch.dict(os.environ, {}, clear=True):
            z_unset = pdf.ZenodeClient(service=self.local("zenode"))
            with self.assertRaisesRegex(pdf.ProviderError, "No valid key"):
                z_unset.lookup({"mpn": "U1"}, ["theta_ja_c_per_w"], "2026-12-15T00:00:00Z")

        # Secret redaction on HTTP error that echoes Authorization header.
        secret = "zen-super-secret-999"
        self.state.echo_secret_error = True
        z_err = pdf.ZenodeClient(service=self.local("zenode", secret), retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError) as ctx:
            z_err.lookup({"mpn": "U1"}, ["theta_ja_c_per_w"], "2026-12-15T00:00:00Z")
        self.assertNotIn(secret, str(ctx.exception))
        self.assertIn("HTTP", str(ctx.exception))
        self.state.echo_secret_error = False

        # Uncited datasheet answer must be rejected.
        self.state.zenode_parts["U1"] = {
            "role": "ic_other",
            "ratings": {"t_j_max_c": {"value": 150.0, "qualification": "exact_max"}},
        }
        self.state.return_uncited_zenode = True
        z_uncited = pdf.ZenodeClient(service=self.local("zenode", secret), retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError) as ctx:
            z_uncited.lookup({"mpn": "U1"}, ["t_j_max_c"], "2026-12-15T00:00:00Z")
        self.assertIn("uncited", str(ctx.exception))
        cache = pdf.PartDataCache()
        report = pdf.resolve_parts([{"mpn": "U1"}], cache, zenode=z_uncited)
        self.assertEqual(report.provider_calls, 1)
        self.assertEqual(cache.stats.provider_calls, 1)
        self.assertIn("uncited", report.errors[0])
        self.assertIsNone(cache.peek({"mpn": "U1"}))
        self.state.return_uncited_zenode = False

        # Header-only metered tracking + spend cap enforcement.
        self.state.zenode_parts["U1"]["datasheet_ref"] = "DS p.4"
        self.state.zenode_use_headers_only = True
        z_hdr = pdf.ZenodeClient(
            service=self.local("zenode", secret),
            max_spend_cents=3.0,
            retry_delay_s=0.0,
        )
        rec = z_hdr.lookup({"mpn": "U1"}, ["t_j_max_c"], "2026-12-15T00:00:00Z")
        self.assertIsNotNone(rec)
        self.assertEqual(z_hdr.usage.records_returned, 1)
        self.assertAlmostEqual(z_hdr.usage.ai_spend_cents, 3.5)
        with self.assertRaises(pdf.ProviderError) as ctx:
            z_hdr.lookup({"mpn": "U2"}, ["t_j_max_c"], "2026-12-15T00:00:00Z")
        self.assertIn("spend cap", str(ctx.exception))

    def test_malformed_json_and_rpc_error_paths(self) -> None:
        self.state.return_malformed_json = True
        c1 = pdf.PcbPartsClient(service=self.local("mcp"), retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError):
            c1.lookup({"mpn": "X"}, "2026-12-15T00:00:00Z")
        self.state.return_malformed_json = False

        self.state.return_rpc_error = True
        c2 = pdf.PcbPartsClient(service=self.local("mcp"), retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError):
            c2.lookup({"mpn": "X"}, "2026-12-15T00:00:00Z")
        self.state.return_rpc_error = False
        with mock.patch.object(c2, "_rpc", return_value={"result": {}}) as rpc:
            with self.assertRaisesRegex(pdf.ProviderError, "initialization"):
                c2.initialize()
            rpc.assert_called_once()

    def test_public_cache_replays_offline_with_50_distinct_cited_fields(self) -> None:
        # Check the saved evidence. Only a separate comparison with the sheets checks accuracy.
        cache = pdf.PartDataCache()
        evidence = ROOT / "bench/part-data/2026-12-19"
        cache.load_from_file(evidence / "checked.json")
        fields = {}
        for record in cache.entries.values():
            source = record["provenance"]
            self.assertTrue(source["source_url"].startswith("https://"))
            self.assertTrue(source["datasheet_ref"])
            for name, rating in record["ratings"].items():
                key = (record["key"]["mpn"], name)
                self.assertEqual(rating["unit"], pdf.RATING_FIELD_SPECS[name][0])
                self.assertTrue(rating["conditions"])
                self.assertEqual(fields.setdefault(key, rating), rating)
        reference = pdf.strict_json_loads((evidence / "audit.json").read_text(encoding="utf-8"))
        self.assertEqual(len(reference), 50)
        self.assertEqual(set(fields), {(r["key"]["mpn"], r["field_name"]) for r in reference})
        self.assertEqual(len(fields), 50)
        audit = pdf.audit_cache_against_reference(cache, reference)
        self.assertEqual(audit["exact_matches"], 50, audit["details"])
        self.assertEqual(len(cache.entries), 18)
        with mock.patch.object(pdf.Service, "request", side_effect=AssertionError):
            queries = [r["key"] for r in cache.entries.values()]
            replay = pdf.resolve_parts(queries, cache, pcbparts=pdf.PcbPartsClient())
        self.assertEqual(replay.provider_calls, 0)
        self.assertEqual(replay.cache_hits, len(cache.entries))
        self.assertEqual(replay.resolved, cache.entries)

    def test_qualification_must_match_even_if_numbers_are_equal(self) -> None:
        key = {"mpn": "SYNTH"}
        cache = pdf.PartDataCache()
        record = {
            "key": key,
            "provenance": {"provider": "synthetic", "read_method": "structured_field"},
            "ratings": {"dc_resistance_ohm": {"value": 1.0, "qualification": "nominal"}},
        }
        self.assertTrue(cache.put(record))
        ref = {"key": key, "field_name": "dc_resistance_ohm", "expected_value": 1.0,
               "expected_qualification": "exact_max", "is_max_bound_field": False}
        result = pdf.audit_cache_against_reference(cache, [ref], max_allowed_mismatches=0)
        self.assertFalse(result["passed"])
        self.assertEqual(result["details"][0]["reason"], "qualification_mismatch")
        record["ratings"]["dc_resistance_ohm"].update(qualification="exact_max", unit="mohm")
        self.assertTrue(cache.put(record))
        result = pdf.audit_cache_against_reference(cache, [ref], max_allowed_mismatches=0)
        self.assertFalse(result["passed"])
        self.assertEqual(result["details"][0]["reason"], "unit_mismatch")
        record["ratings"]["dc_resistance_ohm"]["qualification"] = "typical_only"
        self.assertTrue(cache.put(record))
        result = pdf.audit_cache_against_reference(cache, [ref])
        self.assertFalse(result["passed"])
        self.assertEqual(result["typical_as_max_violations"], 1)

    def test_unreachable_provider_counts_attempt_without_caching_a_miss(self) -> None:
        key = {"mpn": "SYNTH"}
        cache = pdf.PartDataCache()
        client = pdf.PcbPartsClient(service=self.local("mcp"), retry_delay_s=0)
        client.initialize()
        with mock.patch.object(client.service, "request", side_effect=pdf.ProviderError("offline")):
            report = pdf.resolve_parts([key, key], cache, pcbparts=client)
        self.assertEqual(report.provider_calls, 1)
        self.assertEqual(cache.stats.provider_calls, 1)
        self.assertEqual(report.unresolved, [pdf.canonical_part_key(key)])
        self.assertIn("offline", report.errors[0])
        self.assertIsNone(cache.peek(key))

        self.state.jlcpcb_parts["SYNTH"] = jlc_reply("SYNTH", jlc_row("SYNTH"))
        found = pdf.resolve_parts([key, key], cache, pcbparts=client)
        self.assertEqual(found.provider_calls, 1)
        self.assertEqual(len(found.resolved), 1)
        saved = pdf.PartDataCache()
        saved.load_from_string(cache.serialize_canonical_json())
        with mock.patch.object(pdf.Service, "request", side_effect=AssertionError):
            replay = pdf.resolve_parts([key, key], saved, pcbparts=client)
        self.assertEqual(replay.provider_calls, 0)
        self.assertEqual(replay.resolved, found.resolved)

    def test_cli_offline_refresh_audit_and_terms_summary(self) -> None:
        # 1. --terms-summary
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = pdf.main(["--terms-summary"])
        self.assertEqual(rc, 0)
        self.assertIn("pcbparts.dev", buf.getvalue())
        self.assertIn("--store-key zenode", buf.getvalue())
        self.assertIn("24 hours", buf.getvalue())
        self.assertIn("https://zenode.ai/legal/terms", buf.getvalue())
        self.assertIn("https://pcbparts.dev/terms.html", buf.getvalue())

        # 2. Populate 25 parts (50 fields) and run --audit CLI (PASS <= 2/50, FAIL at 3/50 & typical-as-max).
        cache = pdf.PartDataCache()
        ref_fields = []
        for i in range(25):
            key = {"mpn": f"PART-{i}"}
            ok = cache.put({
                "key": key,
                "role": "inductor",
                "provenance": {"provider": "pcbparts.dev", "read_method": "structured_field", "schema_version": 1},
                "ratings": {
                    "max_current_a": {"value": 2.0 + 0.1 * i, "qualification": "exact_max"},
                    "dc_resistance_ohm": {"value": 0.02 + 0.001 * i, "qualification": "nominal"},
                },
            })
            self.assertTrue(ok)
            ref_fields.append({
                "key": key,
                "field_name": "max_current_a",
                "expected_value": 2.0 + 0.1 * i,
                "expected_qualification": "exact_max",
                "is_max_bound_field": True,
            })
            ref_fields.append({
                "key": key,
                "field_name": "dc_resistance_ohm",
                "expected_value": 0.02 + 0.001 * i,
                "expected_qualification": "nominal",
                "is_max_bound_field": False,
            })

        cache_path = self.tmp / "audit_cache.json"
        cache.save_to_file(cache_path)
        ref_path = self.tmp / "ref.json"
        ref_path.write_text(json.dumps({"fields": ref_fields}), encoding="utf-8")

        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = pdf.main(["--cache", str(cache_path), "--audit", str(ref_path), "--json"])
        self.assertEqual(rc, 0)
        audit_res = json.loads(buf.getvalue())
        self.assertTrue(audit_res["passed"])
        self.assertEqual(audit_res["exact_matches"], 50)

        # Introduce 3 mismatches -> FAIL (exit 1).
        for idx in range(3):
            ref_fields[idx]["expected_value"] = 99.0
        ref_path.write_text(json.dumps({"fields": ref_fields}), encoding="utf-8")
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = pdf.main(["--cache", str(cache_path), "--audit", str(ref_path)])
        self.assertEqual(rc, 1)
        self.assertIn("audit FAIL", buf.getvalue())

        # Typical-as-max violation -> immediate FAIL.
        typ_cache = pdf.PartDataCache()
        typ_cache.put({
            "key": {"mpn": "MOS-1"},
            "role": "mosfet",
            "provenance": {"provider": "pcbparts.dev", "read_method": "structured_field", "schema_version": 1},
            "ratings": {"dc_resistance_ohm": {"value": 0.03, "qualification": "typical_only"}},
        })
        styp = pdf.audit_cache_against_reference(
            typ_cache,
            [{
                "key": {"mpn": "MOS-1"},
                "field_name": "dc_resistance_ohm",
                "expected_value": 0.03,
                "expected_qualification": "exact_max",
                "is_max_bound_field": True,
            }],
        )
        self.assertFalse(styp["passed"])
        self.assertEqual(styp["typical_as_max_violations"], 1)

        # 3. --queries --offline CLI (hit + miss + --allow-defaults).
        qpath = self.tmp / "queries.json"
        qpath.write_text(json.dumps({"queries": [{"mpn": "PART-0"}, {"mpn": "NOT-IN-CACHE"}]}), encoding="utf-8")
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = pdf.main(["--cache", str(cache_path), "--queries", str(qpath), "--offline", "--json"])
        self.assertEqual(rc, 1)
        qres = json.loads(buf.getvalue())
        self.assertEqual(qres["cache_hits"], 1)
        self.assertEqual(qres["provider_calls"], 0)
        self.assertEqual(len(qres["unresolved"]), 1)

        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = pdf.main([
                "--cache", str(cache_path),
                "--queries", str(qpath),
                "--offline",
                "--allow-defaults",
            ])
        self.assertEqual(rc, 0)
        self.assertIn("unresolved=0", buf.getvalue())

        # 4. Live mock CLI run against loopback server populates cache.
        self.state.jlcpcb_parts["CLI-PART-1"] = jlc_reply("CLI-PART-1", jlc_row("CLI-PART-1"))
        qpath2 = self.tmp / "queries_live.json"
        qpath2.write_text(json.dumps([{"mpn": "CLI-PART-1"}]), encoding="utf-8")
        cli_cache = self.tmp / "cli_cache.json"
        with mock.patch.object(pdf, "confirm", return_value=True):
            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = pdf.main([
                    "--cache", str(cli_cache),
                    "--queries", str(qpath2),
                    "--service", "mcp", "--local-service", "--pcbparts-url", f"{self.base_url}/mcp",
                    "--json",
                ])
        self.assertEqual(rc, 0)
        self.assertTrue(cli_cache.exists())

        # 5. Missing action exits 2.
        err_buf = io.StringIO()
        with redirect_stderr(err_buf):
            rc = pdf.main([])
        self.assertEqual(rc, 2)

        # 6. Malformed cache / reference / queries files exit 2 cleanly.
        bad_file = self.tmp / "bad.json"
        bad_file.write_text("{broken", encoding="utf-8")
        with redirect_stderr(io.StringIO()):
            self.assertEqual(pdf.main(["--cache", str(bad_file), "--queries", str(qpath)]), 2)
            self.assertEqual(pdf.main(["--audit", str(bad_file)]), 2)
            self.assertEqual(pdf.main(["--queries", str(bad_file), "--offline"]), 2)
        not_list = self.tmp / "not_list.json"
        not_list.write_text('{"foo": 1}', encoding="utf-8")
        with redirect_stderr(io.StringIO()):
            self.assertEqual(pdf.main(["--audit", str(not_list)]), 2)
            self.assertEqual(pdf.main(["--queries", str(not_list), "--offline"]), 2)

    def test_validation_merge_refresh_and_transport_edge_cases(self) -> None:
        # ISO-8601 parsing variants
        self.assertIsNotNone(pdf._parse_iso8601_utc("2026-12-15"))
        self.assertIsNotNone(pdf._parse_iso8601_utc("2026-12-15T10:00:00"))
        self.assertIsNotNone(pdf._parse_iso8601_utc("2026-12-15T10:00:00+02:00"))
        self.assertIsNone(pdf._parse_iso8601_utc("not-a-date"))
        self.assertIsNone(pdf._parse_iso8601_utc(""))

        # Broad validation error branches
        self.assertTrue(pdf.validate_provenance("not-a-dict"))
        self.assertTrue(pdf.validate_provenance({"schema_version": 99, "provider": 123, "user_corrected": "yes"}))
        self.assertTrue(pdf.validate_part_record("not-a-dict"))  # type: ignore[arg-type]
        self.assertTrue(pdf.validate_part_record({
            "key": "bad",
            "role": "bogus",
            "not_found": "no",
            "secondary_provenances": "bad",
            "ratings": "bad",
            "derating_curve": "bad",
            "pin_roles": "bad",
        }))
        self.assertTrue(pdf.validate_part_record({
            "key": {"mpn": "A"},
            "role": "resistor",
            "provenance": {"schema_version": 1},
            "ratings": {
                "unknown_field": {"value": 1.0},
                "max_power_w": "bad",
                "dc_resistance_ohm": {"value": float("inf"), "qualification": "nominal"},
                "rms_current_a": {"value": 1.0, "qualification": "bogus_qual"},
                "dropout_v": None,
            },
            "derating_curve": [
                "not-a-dict",
                {"temp_c": "bad", "derating_factor": 1.0},
                {"temp_c": 25.0, "derating_factor": 1.5},
                {"temp_c": 25.0, "derating_factor": 0.5},
            ],
            "pin_roles": {"1": 42},
        }))

        # Cache loader rejects non-object root & invalid entry
        c = pdf.PartDataCache()
        with self.assertRaises(ValueError):
            c.load_from_string("[]")
        with self.assertRaises(ValueError):
            c.load_from_string(json.dumps({
                "schema_version": 1,
                "entries": {
                    pdf.canonical_part_key({"mpn": "A"}): {
                        "key": {"mpn": "A"},
                        "role": "bogus_role",
                        "provenance": {"schema_version": 1},
                    }
                },
            }))

        # MCP payload extraction edge cases
        with self.assertRaises(pdf.ProviderError):
            pdf._extract_mcp_tool_payload({"result": "bad"})
        with self.assertRaises(pdf.ProviderError):
            pdf._extract_mcp_tool_payload({"result": {"part": None}})

        capped_pcb = pdf.PcbPartsClient(service=self.local("mcp"), max_calls=0, retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError):
            capped_pcb.lookup({"mpn": "X"}, "2026-12-15T00:00:00Z")

        # Refresh preserves user_corrected, re-fetches normal entry
        c2 = pdf.PartDataCache()
        k_user = {"mpn": "USER-1"}
        k_norm = {"mpn": "NORM-1"}
        c2.put({
            "key": k_user,
            "role": "resistor",
            "provenance": {"provider": "user", "read_method": "user_correction", "user_corrected": True, "schema_version": 1},
            "ratings": {"max_power_w": {"value": 0.25, "qualification": "exact_max"}},
        })
        c2.put({
            "key": k_norm,
            "role": "resistor",
            "provenance": {"provider": "pcbparts.dev", "read_method": "structured_field", "schema_version": 1},
            "ratings": {"nominal_resistance_ohm": {"value": 5000, "qualification": "nominal"}},
        })
        self.state.jlcpcb_parts["NORM-1"] = jlc_reply("NORM-1", jlc_row("NORM-1"))
        pcb_cli = pdf.PcbPartsClient(service=self.local("mcp"), retry_delay_s=0.0)
        rep_ref = pdf.resolve_parts([k_user, k_norm], c2, pcbparts=pcb_cli, refresh=True, now_utc="2026-12-15T00:00:00Z")
        self.assertEqual(rep_ref.cache_hits, 1)
        self.assertEqual(rep_ref.provider_calls, 1)
        self.assertAlmostEqual(c2.peek(k_user)["ratings"]["max_power_w"]["value"], 0.25)
        self.assertAlmostEqual(c2.peek(k_norm)["ratings"]["nominal_resistance_ohm"]["value"], 10000)

        # Provider failure with allow_defaults=True vs False + merge typical->exact_max upgrade
        base_rec = {
            "key": {"mpn": "M1"},
            "role": "unknown",
            "provenance": {"provider": "pcbparts.dev", "read_method": "structured_field", "reviewed_by_manufacturer": False, "schema_version": 1},
            "ratings": {"dc_resistance_ohm": {"value": 0.05, "qualification": "typical_only"}},
        }
        inc_rec = {
            "key": {"mpn": "M1"},
            "role": "mosfet",
            "provenance": {"provider": "zenode.ai", "read_method": "datasheet_answer", "datasheet_ref": "p.3", "reviewed_by_manufacturer": False, "schema_version": 1},
            "ratings": {"dc_resistance_ohm": {"value": 0.06, "qualification": "exact_max"}},
            "pin_roles": {"1": "G"},
        }
        merged = pdf._merge_records(base_rec, inc_rec)
        self.assertEqual(merged["role"], "mosfet")
        self.assertEqual(merged["ratings"]["dc_resistance_ohm"]["qualification"], "exact_max")
        self.assertEqual(merged["pin_roles"]["1"], "G")

        # Audit missing entry and missing field
        audit_miss = pdf.audit_cache_against_reference(
            c2,
            [
                {"key": {"mpn": "GONE"}, "field_name": "max_power_w", "expected_value": 1.0},
                {"key": k_norm, "field_name": "theta_ja_c_per_w", "expected_value": 50.0},
            ],
            max_allowed_mismatches=0,
        )
        self.assertFalse(audit_miss["passed"])
        self.assertEqual(audit_miss["missing_fields"], 2)

        # Zenode max_calls cap and typical_only skipped in max field
        self.state.zenode_parts["ZTYP"] = {
            "role": "weird_role",
            "datasheet_ref": "DS p.2",
            "ratings": {
                "max_current_a": {"value": 2.0, "qualification": "typical_only"},
                "theta_ja_c_per_w": {"value": 45.0, "qualification": "nominal"},
            },
        }
        z_cap = pdf.ZenodeClient(service=self.local("zenode", "test-token-1"), max_calls=1, retry_delay_s=0.0)
        z_res = z_cap.lookup({"mpn": "ZTYP"}, ["theta_ja_c_per_w"], "2026-12-15T00:00:00Z")
        self.assertIsNotNone(z_res)
        self.assertTrue(z_res["provenance"]["typical_vs_max_warning"])
        self.assertNotIn("max_current_a", z_res["ratings"])
        with self.assertRaises(pdf.ProviderError):
            z_cap.lookup({"mpn": "ZTYP2"}, ["theta_ja_c_per_w"], "2026-12-15T00:00:00Z")

        # Network unreachable error retry path + 429 retry exhaustion
        self.state.fail_next_429 = 5
        c_retry = pdf.PcbPartsClient(service=self.local("mcp"), retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError):
            c_retry.lookup({"mpn": "X"}, "2026-12-15T00:00:00Z")
        self.state.fail_next_429 = 0

        # Resolve with provider failure + allow_defaults=True
        rep_fail = pdf.resolve_parts(
            [{"mpn": "FAIL-1"}],
            pdf.PartDataCache(),
            pcbparts=pdf.PcbPartsClient(service=self.local("mcp"), max_calls=0, retry_delay_s=0.0),
            allow_defaults=True,
            now_utc="2026-12-15T00:00:00Z",
        )
        self.assertEqual(rep_fail.unresolved, [])
        self.assertEqual(
            rep_fail.resolved[pdf.canonical_part_key({"mpn": "FAIL-1"})]["provenance"]["read_method"],
            "default",
        )

    def test_rated_voltage_and_dc_bias_schema(self) -> None:
        rec = {
            "key": {"mpn": "CAP-10V", "value": "10uF", "footprint_name": "C_0603", "package_hint": "0603"},
            "role": "capacitor",
            "provenance": {
                "provider": "manufacturer",
                "datasheet_ref": "Cap Datasheet p.2",
                "read_method": "datasheet_answer",
                "fetched_utc": "2026-12-25T00:00:00Z",
                "schema_version": 1,
            },
            "ratings": {
                "rated_voltage_v": {"value": 10.0, "qualification": "exact_max", "unit": "V", "conditions": "DC"},
            },
            "dc_bias_capacitance": {
                "qualification": "typical_only",
                "conditions": "1 kHz, 25 C",
                "source": "Manufacturer DC bias curve",
                "unit": "F",
                "points": [
                    {"dc_voltage_v": 0.0, "capacitance_f": 10e-6},
                    {"dc_voltage_v": 5.0, "capacitance_f": 5.5e-6},
                ],
            },
        }
        self.assertEqual(pdf.validate_part_record(rec), [])
        cache = pdf.PartDataCache()
        cache.put(rec)
        text = cache.serialize_canonical_json()
        self.assertIn('"rated_voltage_v"', text)
        self.assertIn('"dc_bias_capacitance"', text)
        cache2 = pdf.PartDataCache()
        cache2.load_from_string(text)
        self.assertEqual(cache2.serialize_canonical_json(), text)

        # Typical-only rated_voltage_v and non-increasing DC bias points are rejected.
        bad_typ = json.loads(json.dumps(rec))
        bad_typ["ratings"]["rated_voltage_v"]["qualification"] = "typical_only"
        self.assertTrue(pdf.validate_part_record(bad_typ))

        bad_pts = json.loads(json.dumps(rec))
        bad_pts["dc_bias_capacitance"]["points"] = [
            {"dc_voltage_v": 5.0, "capacitance_f": 5.5e-6},
            {"dc_voltage_v": 5.0, "capacitance_f": 4.0e-6},
        ]
        self.assertTrue(pdf.validate_part_record(bad_pts))

        # Omitted or explicit "unknown" qualification on dc_bias_capacitance is rejected.
        bad_omit_q = json.loads(json.dumps(rec))
        del bad_omit_q["dc_bias_capacitance"]["qualification"]
        errs_omit = pdf.validate_part_record(bad_omit_q)
        self.assertTrue(any("qualification" in e for e in errs_omit), errs_omit)

        bad_unk_q = json.loads(json.dumps(rec))
        bad_unk_q["dc_bias_capacitance"]["qualification"] = "unknown"
        errs_unk = pdf.validate_part_record(bad_unk_q)
        self.assertTrue(any("qualification" in e for e in errs_unk), errs_unk)


if __name__ == "__main__":
    unittest.main()
