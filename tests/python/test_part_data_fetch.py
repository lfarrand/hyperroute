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
                if method == "tools/call":
                    params = body.get("params") or {}
                    tname = params.get("name")
                    args = params.get("arguments") or {}
                    mpn = str(args.get("mpn") or "")
                    if tname == "search_jlcpcb_parts":
                        part = state.jlcpcb_parts.get(mpn)
                        # Return via MCP text content wrapper to test text parsing path.
                        payload = {"part": part}
                        self._write_json(
                            200,
                            {
                                "jsonrpc": "2.0",
                                "id": rpc_id,
                                "result": {"content": [{"type": "text", "text": json.dumps(payload)}]},
                            },
                        )
                        return
                    if tname == "lookup_digikey_part":
                        part = state.digikey_parts.get(mpn)
                        self._write_json(
                            200,
                            {
                                "jsonrpc": "2.0",
                                "id": rpc_id,
                                "result": {"structuredContent": {"part": part}},
                            },
                        )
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

    def test_mcp_and_zenode_layered_resolution_and_zero_call_repeat(self) -> None:
        key = {
            "mpn": "TPS54302DDCR",
            "manufacturer": "Texas Instruments",
            "value": "TPS54302",
            "footprint_name": "Package_TO_SOT_SMD:SOT-23-6",
            "package_hint": "SOT-23-6",
        }
        # JLCPCB returns electrical ratings with a typical-vs-max note on Rds_on.
        self.state.jlcpcb_parts["TPS54302DDCR"] = {
            "role": "switching_regulator",
            "notes": "JLCPCB listing mixes typical and max Rds_on",
            "source_url": "https://pcbparts.dev/part/C12345",
            "ratings": {
                "max_current_a": {"value": 3.0, "qualification": "exact_max", "conditions": "cont"},
                "rds_on_max_ohm": {"value": 0.060, "qualification": "typical_only", "conditions": "25C typ"},
            },
            "pin_roles": {"1": "GND", "2": "SW", "3": "VIN"},
        }
        # Zenode supplies manufacturer-reviewed thermal ratings and true max Rds_on with citation.
        self.state.zenode_parts["TPS54302DDCR"] = {
            "role": "switching_regulator",
            "reviewed_by_manufacturer": True,
            "citation": {
                "document_page": "TI SLVSD21C Table 6.5 p.6",
                "source_url": "https://www.ti.com/lit/ds/symlink/tps54302.pdf",
                "excerpt": "R_thetaJA = 127 C/W, Tj_max = 150 C",
            },
            "ratings": {
                "rds_on_max_ohm": {"value": 0.085, "qualification": "exact_max", "conditions": "25C max"},
                "theta_ja_c_per_w": {"value": 127.0, "qualification": "nominal", "conditions": "high-K"},
                "t_j_max_c": {"value": 150.0, "qualification": "exact_max", "conditions": "abs max"},
            },
            "derating_curve": [
                {"temp_c": 25.0, "derating_factor": 1.0},
                {"temp_c": 150.0, "derating_factor": 0.0},
            ],
        }
        # Trigger one 429 retry to verify backoff/retry path works cleanly.
        self.state.fail_next_429 = 1

        cache = pdf.PartDataCache()
        pcbparts = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp", retry_delay_s=0.0)
        zenode = pdf.ZenodeClient(endpoint=f"{self.base_url}/api/v1", api_key="secret-zen-token", retry_delay_s=0.0)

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
        # Typical Rds_on was routed to dc_resistance_ohm, while true max Rds_on came from Zenode.
        self.assertAlmostEqual(rec["ratings"]["dc_resistance_ohm"]["value"], 0.060)
        self.assertEqual(rec["ratings"]["dc_resistance_ohm"]["qualification"], "typical_only")
        self.assertAlmostEqual(rec["ratings"]["rds_on_max_ohm"]["value"], 0.085)
        self.assertEqual(rec["ratings"]["rds_on_max_ohm"]["qualification"], "exact_max")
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

    def test_digikey_fallback_caps_negative_cache_and_ttl(self) -> None:
        self.state.digikey_parts["DK-ONLY-1"] = {
            "role": "inductor",
            "ratings": {"saturation_current_a": {"value": 4.2, "qualification": "nominal"}},
        }
        cache = pdf.PartDataCache()
        pcbparts = pdf.PcbPartsClient(
            endpoint=f"{self.base_url}/mcp",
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
        self.assertFalse(rep.resolved[pdf.canonical_part_key({"mpn": "DK-ONLY-1"})]["not_found"])
        self.assertTrue(rep.resolved[pdf.canonical_part_key({"mpn": "MISSING-PART"})]["not_found"])

        # Negative cache hit within 30 days, stale miss at 31 days.
        self.assertIsNotNone(cache.get({"mpn": "MISSING-PART"}, now_utc="2026-11-15T00:00:00Z", negative_ttl_days=30))
        self.assertIsNone(cache.get({"mpn": "MISSING-PART"}, now_utc="2026-12-02T00:00:00Z", negative_ttl_days=30))
        self.assertEqual(cache.stats.stale_misses, 1)

    def test_zenode_missing_key_secret_redaction_headers_and_uncited_rejection(self) -> None:
        with mock.patch.dict(os.environ, {}, clear=True):
            z_unset = pdf.ZenodeClient(endpoint=f"{self.base_url}/api/v1")
            self.assertFalse(z_unset.configured)
            with self.assertRaises(pdf.ProviderError) as ctx:
                z_unset.lookup({"mpn": "U1"}, ["theta_ja_c_per_w"], "2026-12-15T00:00:00Z")
            self.assertIn("ZENODE_API_KEY", str(ctx.exception))

        # Secret redaction on HTTP error that echoes Authorization header.
        secret = "zen-super-secret-999"
        self.state.echo_secret_error = True
        z_err = pdf.ZenodeClient(endpoint=f"{self.base_url}/api/v1", api_key=secret, retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError) as ctx:
            z_err.lookup({"mpn": "U1"}, ["theta_ja_c_per_w"], "2026-12-15T00:00:00Z")
        self.assertNotIn(secret, str(ctx.exception))
        self.assertIn("[REDACTED]", str(ctx.exception))
        self.state.echo_secret_error = False

        # Uncited datasheet answer must be rejected.
        self.state.zenode_parts["U1"] = {
            "role": "ic_other",
            "ratings": {"t_j_max_c": {"value": 150.0, "qualification": "exact_max"}},
        }
        self.state.return_uncited_zenode = True
        z_uncited = pdf.ZenodeClient(endpoint=f"{self.base_url}/api/v1", api_key=secret, retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError) as ctx:
            z_uncited.lookup({"mpn": "U1"}, ["t_j_max_c"], "2026-12-15T00:00:00Z")
        self.assertIn("uncited", str(ctx.exception))
        self.state.return_uncited_zenode = False

        # Header-only metered tracking + spend cap enforcement.
        self.state.zenode_parts["U1"]["datasheet_ref"] = "DS p.4"
        self.state.zenode_use_headers_only = True
        z_hdr = pdf.ZenodeClient(
            endpoint=f"{self.base_url}/api/v1",
            api_key=secret,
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
        c1 = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp", retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError):
            c1.lookup({"mpn": "X"}, "2026-12-15T00:00:00Z")
        self.state.return_malformed_json = False

        self.state.return_rpc_error = True
        c2 = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp", retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError):
            c2.lookup({"mpn": "X"}, "2026-12-15T00:00:00Z")
        self.state.return_rpc_error = False

    def test_cli_offline_refresh_audit_and_terms_summary(self) -> None:
        # 1. --terms-summary
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = pdf.main(["--terms-summary"])
        self.assertEqual(rc, 0)
        self.assertIn("pcbparts.dev", buf.getvalue())
        self.assertIn("ZENODE_API_KEY", buf.getvalue())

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
        self.state.jlcpcb_parts["CLI-PART-1"] = {
            "role": "resistor",
            "ratings": {"max_power_w": {"value": 0.1, "qualification": "exact_max"}},
        }
        qpath2 = self.tmp / "queries_live.json"
        qpath2.write_text(json.dumps([{"mpn": "CLI-PART-1"}]), encoding="utf-8")
        cli_cache = self.tmp / "cli_cache.json"
        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop("ZENODE_API_KEY", None)
            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = pdf.main([
                    "--cache", str(cli_cache),
                    "--queries", str(qpath2),
                    "--pcbparts-url", f"{self.base_url}/mcp",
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
        self.assertEqual(pdf._extract_mcp_tool_payload({"result": {"part": None}}), {"part": None})

        # pcbparts scalar rating + unknown role + max_calls cap
        rec_scalar = pdf._record_from_pcbparts_item(
            {"mpn": "S1"},
            {"role": "weird", "ratings": {"dc_resistance_ohm": 0.1, "unknown_k": 5, "max_current_a": "bad"}},
            "2026-12-15T00:00:00Z",
        )
        self.assertEqual(rec_scalar["role"], "unknown")
        self.assertAlmostEqual(rec_scalar["ratings"]["dc_resistance_ohm"]["value"], 0.1)

        capped_pcb = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp", max_calls=0, retry_delay_s=0.0)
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
            "ratings": {"max_power_w": {"value": 0.1, "qualification": "exact_max"}},
        })
        self.state.jlcpcb_parts["NORM-1"] = {
            "role": "resistor",
            "ratings": {"max_power_w": {"value": 0.125, "qualification": "exact_max"}},
        }
        pcb_cli = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp", retry_delay_s=0.0)
        rep_ref = pdf.resolve_parts([k_user, k_norm], c2, pcbparts=pcb_cli, refresh=True, now_utc="2026-12-15T00:00:00Z")
        self.assertEqual(rep_ref.cache_hits, 1)
        self.assertEqual(rep_ref.provider_calls, 1)
        self.assertAlmostEqual(c2.peek(k_user)["ratings"]["max_power_w"]["value"], 0.25)
        self.assertAlmostEqual(c2.peek(k_norm)["ratings"]["max_power_w"]["value"], 0.125)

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
        z_cap = pdf.ZenodeClient(endpoint=f"{self.base_url}/api/v1", api_key="k", max_calls=1, retry_delay_s=0.0)
        z_res = z_cap.lookup({"mpn": "ZTYP"}, ["theta_ja_c_per_w"], "2026-12-15T00:00:00Z")
        self.assertIsNotNone(z_res)
        self.assertTrue(z_res["provenance"]["typical_vs_max_warning"])
        self.assertNotIn("max_current_a", z_res["ratings"])
        with self.assertRaises(pdf.ProviderError):
            z_cap.lookup({"mpn": "ZTYP2"}, ["theta_ja_c_per_w"], "2026-12-15T00:00:00Z")

        # Network unreachable error retry path + 429 retry exhaustion
        self.state.fail_next_429 = 5
        c_retry = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp", retry_delay_s=0.0)
        with self.assertRaises(pdf.ProviderError):
            c_retry.lookup({"mpn": "X"}, "2026-12-15T00:00:00Z")
        self.state.fail_next_429 = 0

        # Resolve with provider failure + allow_defaults=True
        rep_fail = pdf.resolve_parts(
            [{"mpn": "FAIL-1"}],
            pdf.PartDataCache(),
            pcbparts=pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp", max_calls=0, retry_delay_s=0.0),
            allow_defaults=True,
            now_utc="2026-12-15T00:00:00Z",
        )
        self.assertEqual(rep_fail.unresolved, [])
        self.assertEqual(
            rep_fail.resolved[pdf.canonical_part_key({"mpn": "FAIL-1"})]["provenance"]["read_method"],
            "default",
        )


if __name__ == "__main__":
    unittest.main()
