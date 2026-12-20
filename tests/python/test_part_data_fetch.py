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

    def test_exact_mpn_uses_local_hints_and_cites_the_selected_row(self) -> None:
        key = {"mpn": "R-1", "manufacturer": "Example", "package_hint": "0603",
               "value": "10kΩ", "footprint_name": "Resistor_SMD:R_0603"}
        selected = jlc_row("r-1", lcsc="C222", specs={"Resistance": "10kΩ", "Power": "1W typ"},
                           ratings={"max_power_w": 1}, reviewed_by_manufacturer=True)
        self.state.jlcpcb_parts["R-1"] = jlc_reply(
            "R-1", jlc_row("R-1", manufacturer="Other"), jlc_row("R-1", package="0805"), selected)
        cache = pdf.PartDataCache()
        client = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp")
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
        client = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp", retry_delay_s=0.0)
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
        client = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp")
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
        client = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp")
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
        client = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp")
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
        with mock.patch.object(pdf.urllib.request, "urlopen", side_effect=AssertionError):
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
        client = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp", retry_delay_s=0)
        client.initialize()
        with mock.patch.object(pdf.urllib.request, "urlopen",
                               side_effect=pdf.urllib.error.URLError("offline")):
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
        with mock.patch.object(pdf.urllib.request, "urlopen", side_effect=AssertionError):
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
        self.assertIn("ZENODE_API_KEY", buf.getvalue())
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
        with self.assertRaises(pdf.ProviderError):
            pdf._extract_mcp_tool_payload({"result": {"part": None}})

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
            "ratings": {"nominal_resistance_ohm": {"value": 5000, "qualification": "nominal"}},
        })
        self.state.jlcpcb_parts["NORM-1"] = jlc_reply("NORM-1", jlc_row("NORM-1"))
        pcb_cli = pdf.PcbPartsClient(endpoint=f"{self.base_url}/mcp", retry_delay_s=0.0)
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
