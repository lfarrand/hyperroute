#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Unit and live KiCad 10.0.9 tests for tools/agent_mcp_bench.py (Wave 95, Item 1112)."""
from __future__ import annotations

import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
TOOLS = ROOT / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

import agent_mcp_bench as bench  # noqa: E402

EXPECTED_BRIEFS = (
    "thermocouple_logger",
    "usbc_charger",
    "can_node",
    "motor_driver",
    "sensor_breakout",
    "audio_preamp",
)


def _clean_drc(version: str = "10.0.9", warnings: int = 0) -> dict:
    violations = [
        {"type": "silk_over_copper", "severity": "warning", "description": "warn", "items": []}
        for _ in range(warnings)
    ]
    return {
        "$schema": "https://schemas.kicad.org/drc.v1.json",
        "coordinate_units": "mm",
        "included_severities": ["error", "warning", "exclusion"],
        "kicad_version": version,
        "schematic_parity": [],
        "source": "board.kicad_pcb",
        "unconnected_items": [],
        "violations": violations,
    }


def _clean_erc(version: str = "10.0.9", warnings: int = 0) -> dict:
    violations = [
        {"type": "pin_not_connected", "severity": "warning", "description": "warn", "items": []}
        for _ in range(warnings)
    ]
    return {
        "$schema": "https://schemas.kicad.org/erc.v1.json",
        "coordinate_units": "mm",
        "included_severities": ["error", "warning", "exclusion"],
        "kicad_version": version,
        "sheets": [{"path": "/", "uuid_path": "/root", "violations": violations}],
        "source": "board.kicad_sch",
    }


def _silk_report(readable: int, total: int, *, gate_passed: bool | None = None,
                 zero_copper: bool = True) -> dict:
    pct = round(100.0 * readable / total, 2) if total > 0 else 100.0
    rep = {
        "readable_count": readable,
        "total_count": total,
        "readable_pct": pct,
        "min_readable_pct": 95.0,
        "zero_copper_mutations": zero_copper,
        "after": {"readable_count": readable, "total_count": total, "readable_pct": pct},
    }
    if gate_passed is not None:
        rep["gate_passed"] = gate_passed
    return rep


def _write_complete_bundle(bundle_dir: Path, *, with_manifest: bool = True,
                           manifest_nested: bool = False) -> dict[str, str]:
    bundle_dir.mkdir(parents=True, exist_ok=True)
    hashes: dict[str, str] = {}
    for idx, fname in enumerate(bench.REQUIRED_DELIVERABLES):
        data = f"deliverable-{idx}-{fname}-payload\n".encode("utf-8")
        fpath = bundle_dir / fname
        fpath.write_bytes(data)
        hashes[fname] = bench.sha256_bytes(data)
    if with_manifest:
        if manifest_nested:
            manifest = {"files": {k: {"sha256": v} for k, v in hashes.items()}}
        else:
            manifest = {"sha256": hashes}
        (bundle_dir / "manifest.json").write_text(bench.pretty_json(manifest), encoding="utf-8")
    return hashes


def _write_jsonl(path: Path, events: list[dict]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = [json.dumps(ev) for ev in events]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _synthetic_clean_pcb() -> str:
    return """(kicad_pcb (version 20240108) (generator "test") (generator_version "8.0")
  (general (thickness 1.6))
  (paper "A4")
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (37 "F.SilkS" user "F.Silkscreen")
    (36 "B.SilkS" user "B.Silkscreen")
    (44 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (gr_rect (start 0 0) (end 30 30) (stroke (width 0.15) (type solid)) (fill none) (layer "Edge.Cuts"))
  (footprint "R_0603" (layer "F.Cu") (at 10 10)
    (property "Reference" "R1" (at 0 -2.5 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "10k" (at 0 2.5 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask"))
  )
  (footprint "C_0603" (layer "F.Cu") (at 20 10)
    (property "Reference" "C1" (at 0 -2.5 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask"))
  )
)
"""


def _synthetic_faulted_pcb() -> str:
    # Two overlapping pads on different nets => guaranteed KiCad 10.0.9 DRC errors (shorting_items).
    return """(kicad_pcb (version 20240108) (generator "test") (generator_version "8.0")
  (general (thickness 1.6))
  (paper "A4")
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (37 "F.SilkS" user "F.Silkscreen")
    (44 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (net 1 "VCC")
  (net 2 "GND")
  (gr_rect (start 0 0) (end 30 30) (stroke (width 0.15) (type solid)) (fill none) (layer "Edge.Cuts"))
  (footprint "R_0603" (layer "F.Cu") (at 10 10)
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.5 0) (size 1.0 1.0) (layers "F.Cu" "F.Mask") (net 2 "GND"))
  )
)
"""


def _synthetic_clean_sch() -> str:
    return """(kicad_sch (version 20231120) (generator "test") (generator_version "8.0")
  (uuid "11111111-1111-4111-8111-111111111111")
  (paper "A4")
  (lib_symbols)
  (sheet_instances (path "/" (page "1")))
)
"""


def _synthetic_faulted_sch() -> str:
    # Two output pins wired directly together => guaranteed KiCad 10.0.9 ERC error (pin_to_pin).
    return """(kicad_sch (version 20231120) (generator "test") (generator_version "8.0")
  (uuid "22222222-2222-4222-8222-222222222222")
  (paper "A4")
  (lib_symbols
    (symbol "Test:OutDrv"
      (in_bom yes) (on_board yes)
      (property "Reference" "U" (at 0 2.54 0) (effects (font (size 1.27 1.27))))
      (property "Value" "OutDrv" (at 0 -2.54 0) (effects (font (size 1.27 1.27))))
      (symbol "OutDrv_1_1"
        (pin output line (at 2.54 0 180) (length 2.54)
          (name "OUT" (effects (font (size 1.27 1.27))))
          (number "1" (effects (font (size 1.27 1.27))))
        )
      )
    )
  )
  (symbol (lib_id "Test:OutDrv") (at 50.8 50.8 0) (unit 1) (in_bom yes) (on_board yes)
    (uuid "33333333-3333-4333-8333-333333333333")
    (property "Reference" "U1" (at 50.8 48.26 0) (effects (font (size 1.27 1.27))))
    (property "Value" "OutDrv" (at 50.8 53.34 0) (effects (font (size 1.27 1.27))))
    (pin "1" (uuid "33333333-3333-4333-8333-333333333334"))
  )
  (symbol (lib_id "Test:OutDrv") (at 63.5 50.8 180) (unit 1) (in_bom yes) (on_board yes)
    (uuid "44444444-4444-4444-8444-444444444444")
    (property "Reference" "U2" (at 63.5 48.26 0) (effects (font (size 1.27 1.27))))
    (property "Value" "OutDrv" (at 63.5 53.34 0) (effects (font (size 1.27 1.27))))
    (pin "1" (uuid "44444444-4444-4444-8444-444444444445"))
  )
  (wire (pts (xy 53.34 50.8) (xy 60.96 50.8)) (stroke (width 0) (type default))
    (uuid "55555555-5555-4555-8555-555555555555"))
  (sheet_instances (path "/" (page "1")))
)
"""


class BriefSuiteTests(unittest.TestCase):
    def test_shipped_brief_suite_is_valid_and_complete(self):
        suite = bench.load_brief_suite(bench.DEFAULT_BRIEFS_PATH)
        self.assertEqual(suite["schema_version"], 1)
        self.assertEqual(suite["kicad_version"], "10.0.9")
        self.assertEqual(tuple(suite["required_deliverables"]), bench.REQUIRED_DELIVERABLES)
        ids = tuple(b["brief_id"] for b in suite["briefs"])
        self.assertEqual(ids, EXPECTED_BRIEFS)
        for brief in suite["briefs"]:
            self.assertEqual(brief["brief_sha256"], bench.compute_brief_sha256(brief))
            self.assertGreaterEqual(len(brief["functional_blocks"]), 4)

    def test_brief_suite_validation_rejects_tampering_and_bad_schemas(self):
        raw_suite = json.loads(bench.DEFAULT_BRIEFS_PATH.read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            with self.assertRaises(bench.BenchmarkError):
                bench.load_brief_suite(root / "missing.json")

            bad_json = root / "bad.json"
            bad_json.write_text("{not json", encoding="utf-8")
            with self.assertRaises(bench.BenchmarkError):
                bench.load_brief_suite(bad_json)

            cases = [
                [],
                {**raw_suite, "schema_version": 99},
                {**raw_suite, "required_deliverables": ["gerbers.zip"]},
                {**raw_suite, "briefs": []},
                {**raw_suite, "briefs": ["not-a-dict"]},
                {**raw_suite, "briefs": [{**raw_suite["briefs"][0], "brief_id": ""}]},
                {**raw_suite, "briefs": [raw_suite["briefs"][0], raw_suite["briefs"][0]]},
                {**raw_suite, "briefs": [{k: v for k, v in raw_suite["briefs"][0].items() if k != "prompt"}]},
                {**raw_suite, "briefs": [{**raw_suite["briefs"][0], "prompt": "   "}]},
                {**raw_suite, "briefs": [{**raw_suite["briefs"][0], "functional_blocks": [{}]}]},
                {**raw_suite, "briefs": [{**raw_suite["briefs"][0], "required_deliverables": ["bom.csv"]}]},
                {**raw_suite, "briefs": [{**raw_suite["briefs"][0], "brief_sha256": "not-hex"}]},
                {**raw_suite, "briefs": [{**raw_suite["briefs"][0], "prompt": "tampered prompt"}]},
                {**raw_suite, "suite_sha256": "0" * 64},
            ]
            for idx, payload in enumerate(cases):
                p = root / f"case_{idx}.json"
                p.write_text(json.dumps(payload), encoding="utf-8")
                with self.assertRaises(bench.BenchmarkError, msg=f"case {idx} should fail"):
                    bench.load_brief_suite(p)


class PricingAndTranscriptTests(unittest.TestCase):
    def test_pricing_default_custom_and_cost_math(self):
        pricing = bench.load_pricing_config()
        # claude-sonnet-4: prompt=3.0, completion=15.0, cached=0.3 per 1M
        # 100k prompt (40k cached -> 60k uncached), 20k completion:
        # (60000*3 + 40000*0.3 + 20000*15) / 1e6 = (180000 + 12000 + 300000)/1e6 = 0.492
        cost = bench.compute_normalized_cost("claude-sonnet-4", 100_000, 20_000, 40_000, pricing)
        self.assertEqual(cost, 0.492)

        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "pricing.json"
            p.write_text(json.dumps({
                "pricing_version": "custom-v1",
                "rates": {
                    "custom-model": {
                        "prompt_per_1m_usd": 2.0,
                        "completion_per_1m_usd": 8.0,
                        "cached_per_1m_usd": 0.5,
                    }
                },
            }), encoding="utf-8")
            custom = bench.load_pricing_config(p)
            self.assertEqual(custom["pricing_version"], "custom-v1")
            self.assertEqual(bench.compute_normalized_cost("custom-model", 500_000, 100_000, 100_000, custom), 1.65)

            # Error cases
            with self.assertRaises(bench.BenchmarkError):
                bench.load_pricing_config(Path(td) / "nope.json")
            for idx, bad in enumerate([
                "{bad",
                "[]",
                json.dumps({"pricing_version": "", "rates": {"m": {}}}),
                json.dumps({"pricing_version": "v1", "rates": {}}),
                json.dumps({"pricing_version": "v1", "rates": {"m": "bad"}}),
                json.dumps({"pricing_version": "v1", "rates": {"m": {
                    "prompt_per_1m_usd": -1, "completion_per_1m_usd": 1, "cached_per_1m_usd": 0
                }}}),
            ]):
                bp = Path(td) / f"bad_p_{idx}.json"
                bp.write_text(bad, encoding="utf-8")
                with self.assertRaises(bench.BenchmarkError):
                    bench.load_pricing_config(bp)

        with self.assertRaises(bench.BenchmarkError):
            bench.compute_normalized_cost("claude-sonnet-4", True, 10, 0, pricing)  # type: ignore[arg-type]
        with self.assertRaises(bench.BenchmarkError):
            bench.compute_normalized_cost("claude-sonnet-4", -1, 10, 0, pricing)
        with self.assertRaises(bench.BenchmarkError):
            bench.compute_normalized_cost("claude-sonnet-4", 100, 10, 101, pricing)
        with self.assertRaises(bench.BenchmarkError):
            bench.compute_normalized_cost("unknown-model", 100, 10, 0, pricing)

    def test_transcript_parses_structured_and_jsonrpc_events(self):
        with tempfile.TemporaryDirectory() as td:
            tr = Path(td) / "trace.jsonl"
            _write_jsonl(tr, [
                {"type": "session_meta", "arm": "hyperroute_mcp", "brief_id": "can_node",
                 "model_id": "claude-sonnet-4", "wall_time_s": 10.5},
                {"type": "tool_call", "tool": "read_pcb", "ok": True, "duration_s": 0.4},
                {"type": "tool_call", "name": "route", "isError": True, "duration_s": 1.2},
                {"type": "tool_call", "tool": "route", "status": "ok", "duration_s": 2.0},
                {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "place", "arguments": {}}},
                {"jsonrpc": "2.0", "id": 1, "result": {"isError": False}},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "emc_audit", "arguments": {}}},
                {"jsonrpc": "2.0", "id": 2, "error": {"code": -32000, "message": "boom"}},
                {"type": "llm_turn", "prompt_tokens": 12000, "completion_tokens": 3000, "cached_tokens": 4000},
                {"type": "usage", "usage": {"input_tokens": 8000, "output_tokens": 1500, "cache_read_input_tokens": 2000}},
                {"type": "session_end", "wall_time_s": 14.25},
            ])
            stats = bench.parse_transcript_jsonl(tr)
            self.assertEqual(stats["tool_call_count"], 5)
            self.assertEqual(stats["failed_tool_call_count"], 2)
            self.assertEqual(stats["tool_breakdown"]["route"], {"calls": 2, "failed": 1})
            self.assertEqual(stats["tool_breakdown"]["emc_audit"], {"calls": 1, "failed": 1})
            self.assertEqual(stats["tool_breakdown"]["place"], {"calls": 1, "failed": 0})
            self.assertEqual(stats["prompt_tokens"], 20000)
            self.assertEqual(stats["completion_tokens"], 4500)
            self.assertEqual(stats["cached_tokens"], 6000)
            self.assertEqual(stats["total_tokens"], 24500)
            self.assertEqual(stats["wall_time_s"], 14.25)

            # Duration sum fallback when no explicit wall_time_s is present
            tr2 = Path(td) / "trace2.jsonl"
            tr2.write_text("\n" + json.dumps({"type": "tool_call", "tool": "read_pcb", "ok": True, "duration_s": 1.5}) + "\n", encoding="utf-8")
            stats2 = bench.parse_transcript_jsonl(tr2)
            self.assertEqual(stats2["wall_time_s"], 1.5)

    def test_transcript_validation_errors(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            with self.assertRaises(bench.BenchmarkError):
                bench.parse_transcript_jsonl(root / "missing.jsonl")
            bad_files = [
                "\n  \n",
                "{bad json}\n",
                "[]\n",
                json.dumps({"type": "session_meta", "wall_time_s": -1}) + "\n",
                json.dumps({"type": "session_end", "wall_time_s": "bad"}) + "\n",
                json.dumps({"type": "tool_call", "tool": ""}) + "\n",
                json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {}}) + "\n",
                json.dumps({"type": "llm_turn", "usage": "not-dict"}) + "\n",
                json.dumps({"type": "llm_turn", "prompt_tokens": -5}) + "\n",
                json.dumps({"type": "llm_turn", "prompt_tokens": 10, "cached_tokens": 11}) + "\n",
                json.dumps({"type": "tool_call", "tool": "x", "duration_s": -0.5}) + "\n",
            ]
            for idx, content in enumerate(bad_files):
                p = root / f"bad_{idx}.jsonl"
                p.write_text(content, encoding="utf-8")
                with self.assertRaises(bench.BenchmarkError, msg=f"bad transcript {idx}"):
                    bench.parse_transcript_jsonl(p)


class SecretRedactionTests(unittest.TestCase):
    def test_redaction_strips_all_secret_types_and_local_paths(self):
        # Construct synthetic local paths dynamically so check_local_paths.py stays clean.
        mac_home = "/" + "Users" + "/alice/secret_project/board.kicad_pcb"
        lin_home = "/" + "home" + "/bob/work/file.sch"
        win_home = "C:\\" + "Users" + "\\carol\\pcb\\board.kicad_pcb"
        wsl_home = "\\\\wsl$\\Ubuntu\\" + "home" + "\\dave\\proj"

        fake_sk = "sk-proj-" + "AbCdEfGhIjKlMnOpQrStUvWx123456"
        fake_aiza = "AIza" + "SyD1234567890abcdefGHIJKL"
        fake_ghp = "ghp_" + "1234567890abcdefghijklmnop"
        fake_bearer = "Bearer " + "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.sig"

        payload = {
            "headers": {
                "Authorization": fake_bearer,
                "x-api-key": "super_secret_header_value_999",
                "api_key": "",
            },
            "log": (
                f"openai={fake_sk} google={fake_aiza} gh={fake_ghp} "
                f"auth=Authorization: Basic dXNlcjpwYXNz "
                f"hdr=x-api-key: raw_key_value_12345 "
                f"paths=({mac_home}, {lin_home}, {win_home}, {wsl_home})"
            ),
            "tuple_val": (fake_sk, fake_bearer),
            "empty": "",
        }
        redacted = bench.redact_data(payload)
        serialized = bench.pretty_json(redacted)
        self.assertEqual(bench.find_secret_leaks(serialized), [])
        bench.assert_no_secret_leaks(serialized)
        self.assertNotIn("AbCdEfGhIjKlMnOpQrStUvWx", serialized)
        self.assertNotIn("SyD1234567890", serialized)
        self.assertNotIn("1234567890abcdefghij", serialized)
        self.assertNotIn("super_secret_header_value_999", serialized)
        self.assertNotIn("raw_key_value_12345", serialized)
        self.assertNotIn("alice", serialized)
        self.assertNotIn("bob", serialized)
        self.assertNotIn("carol", serialized)
        self.assertNotIn("dave", serialized)

        # Unredacted text MUST raise SecretLeakError for every leak class
        for sample, expected_cat in (
            (fake_sk, "sk_api_key"),
            (fake_aiza, "google_aiza_key"),
            (fake_ghp, "github_token"),
            (fake_bearer, "bearer_token"),
            ("x-api-key: rawsecret12345", "auth_header_secret"),
            (mac_home, "local_user_home_path"),
        ):
            self.assertIn(expected_cat, bench.find_secret_leaks(sample))
            with self.assertRaises(bench.SecretLeakError):
                bench.assert_no_secret_leaks(sample)

    def test_export_redacted_transcript(self):
        fake_sk = "sk-ant-" + "99887766554433221100AABBCC"
        mac_home = "/" + "Users" + "/eve/private/board.kicad_pcb"
        with tempfile.TemporaryDirectory() as td:
            src = Path(td) / "raw.jsonl"
            dst = Path(td) / "out" / "redacted.jsonl"
            src.write_text(
                "\n"
                + json.dumps({"type": "tool_call", "tool": "read_pcb", "path": mac_home, "api_key": fake_sk})
                + "\n",
                encoding="utf-8",
            )
            info = bench.export_redacted_transcript(src, dst)
            self.assertEqual(info["line_count"], 1)
            out_text = dst.read_text(encoding="utf-8")
            self.assertEqual(bench.find_secret_leaks(out_text), [])
            self.assertNotIn("eve", out_text)
            self.assertNotIn("998877665544", out_text)

            with self.assertRaises(bench.BenchmarkError):
                bench.export_redacted_transcript(Path(td) / "missing.jsonl", dst)
            bad = Path(td) / "bad.jsonl"
            bad.write_text("{broken\n", encoding="utf-8")
            with self.assertRaises(bench.BenchmarkError):
                bench.export_redacted_transcript(bad, dst)


class FailClosedEvaluatorsTests(unittest.TestCase):
    def test_drc_fail_closed_cases(self):
        # Clean report with warning + excluded error passes DRC completeness with 0 errors
        rep = _clean_drc(warnings=2)
        rep["violations"].append({"type": "clearance", "severity": "error", "excluded": True})
        rep["schematic_parity"].append({"type": "extra", "severity": "error", "excluded": True})
        res = bench.evaluate_drc_report(rep)
        self.assertTrue(res["complete"])
        self.assertFalse(res["capped"])
        self.assertEqual(res["errors"], 0)
        self.assertEqual(res["warnings"], 2)
        self.assertEqual(res["excluded_count"], 1)

        # Missing / malformed / non-dict
        self.assertFalse(bench.evaluate_drc_report(None)["complete"])
        with tempfile.TemporaryDirectory() as td:
            self.assertFalse(bench.evaluate_drc_report(Path(td) / "nope.json")["complete"])
            bad = Path(td) / "bad.json"
            bad.write_text("{bad", encoding="utf-8")
            self.assertFalse(bench.evaluate_drc_report(bad)["complete"])
            arr = Path(td) / "arr.json"
            arr.write_text("[]", encoding="utf-8")
            self.assertFalse(bench.evaluate_drc_report(arr)["complete"])

        # Bad flags, version mismatch, severity scope, malformed lists, unknown severity, parity error
        self.assertFalse(bench.evaluate_drc_report({**_clean_drc(), "truncated": True})["complete"])
        self.assertTrue(bench.evaluate_drc_report({**_clean_drc(), "drc_truncated": True})["capped"])
        self.assertFalse(bench.evaluate_drc_report({**_clean_drc(), "complete": False})["complete"])
        self.assertFalse(bench.evaluate_drc_report({**_clean_drc(), "status": "failed"})["complete"])
        self.assertFalse(bench.evaluate_drc_report({**_clean_drc(), "kicad_version": ""})["complete"])
        self.assertFalse(bench.evaluate_drc_report(_clean_drc(version="9.0.1"))["complete"])
        self.assertFalse(bench.evaluate_drc_report({**_clean_drc(), "included_severities": ["error"]})["complete"])
        self.assertFalse(bench.evaluate_drc_report({**_clean_drc(), "violations": "bad"})["complete"])
        self.assertFalse(bench.evaluate_drc_report({**_clean_drc(), "violations": ["bad"]})["complete"])
        self.assertFalse(bench.evaluate_drc_report({
            **_clean_drc(), "violations": [{"type": "x", "severity": "info"}]
        })["complete"])
        self.assertFalse(bench.evaluate_drc_report({**_clean_drc(), "schematic_parity": ["bad"]})["complete"])
        self.assertFalse(bench.evaluate_drc_report({**_clean_drc(), "unconnected_items": ["bad"]})["complete"])

        # Type cap (199) and unconnected cap (499)
        capped_type = {
            **_clean_drc(),
            "violations": [{"type": "clearance", "severity": "error"} for _ in range(bench.DRC_TYPE_CAP)],
        }
        r_cap = bench.evaluate_drc_report(capped_type)
        self.assertFalse(r_cap["complete"])
        self.assertTrue(r_cap["capped"])

        capped_open = {
            **_clean_drc(),
            "unconnected_items": [{"type": "unconnected_items", "severity": "error"} for _ in range(bench.DRC_OPEN_CAP)],
        }
        r_open = bench.evaluate_drc_report(capped_open)
        self.assertFalse(r_open["complete"])
        self.assertTrue(r_open["capped"])

    def test_erc_fail_closed_cases(self):
        rep = _clean_erc(warnings=1)
        rep["sheets"][0]["violations"].append({"type": "power_pin_not_driven", "severity": "error", "excluded": True})
        res = bench.evaluate_erc_report(rep)
        self.assertTrue(res["complete"])
        self.assertEqual(res["errors"], 0)
        self.assertEqual(res["warnings"], 1)
        self.assertEqual(res["excluded_count"], 1)

        self.assertFalse(bench.evaluate_erc_report(None)["complete"])
        self.assertFalse(bench.evaluate_erc_report({**_clean_erc(), "erc_truncated": True})["complete"])
        self.assertFalse(bench.evaluate_erc_report({**_clean_erc(), "complete": False})["complete"])
        self.assertFalse(bench.evaluate_erc_report({**_clean_erc(), "status": "timeout"})["complete"])
        self.assertFalse(bench.evaluate_erc_report({**_clean_erc(), "kicad_version": None})["complete"])
        self.assertFalse(bench.evaluate_erc_report(_clean_erc(version="8.0.5"))["complete"])
        self.assertFalse(bench.evaluate_erc_report({**_clean_erc(), "included_severities": ["error"]})["complete"])
        self.assertFalse(bench.evaluate_erc_report({**_clean_erc(), "sheets": []})["complete"])
        self.assertFalse(bench.evaluate_erc_report({**_clean_erc(), "sheets": ["bad"]})["complete"])
        self.assertFalse(bench.evaluate_erc_report({
            **_clean_erc(), "sheets": [{"path": "/", "violations": ["bad"]}]
        })["complete"])
        self.assertFalse(bench.evaluate_erc_report({
            **_clean_erc(), "sheets": [{"path": "/", "violations": [{"type": "x", "severity": "mystery"}]}]
        })["complete"])

        erc_cap = {
            **_clean_erc(),
            "sheets": [{"path": "/", "violations": [
                {"type": "pin_not_connected", "severity": "error"} for _ in range(bench.ERC_TYPE_CAP)
            ]}],
        }
        r_cap = bench.evaluate_erc_report(erc_cap)
        self.assertFalse(r_cap["complete"])
        self.assertTrue(r_cap["capped"])

    def test_silkscreen_item_1111_and_direct_pcb_parser(self):
        # Item 1111 report (top-level & `after`-only fallback)
        r1 = bench.evaluate_silkscreen_report(_silk_report(337, 344, gate_passed=True))
        self.assertTrue(r1["complete"])
        self.assertEqual(r1["readable_count"], 337)
        self.assertEqual(r1["total_count"], 344)
        self.assertEqual(r1["readable_pct"], 97.97)
        self.assertTrue(r1["gate_passed"])

        r_after = bench.evaluate_silkscreen_report({"after": {"readable_count": 38, "total_count": 341}})
        self.assertTrue(r_after["complete"])
        self.assertEqual(r_after["readable_pct"], 11.14)
        self.assertFalse(r_after["gate_passed"])

        # Fail-closed invalid cases
        self.assertFalse(bench.evaluate_silkscreen_report(None)["complete"])
        self.assertFalse(bench.evaluate_silkscreen_report(_silk_report(10, 10, zero_copper=False))["complete"])
        self.assertFalse(bench.evaluate_silkscreen_report({"readable_count": "x", "total_count": 5})["complete"])
        self.assertFalse(bench.evaluate_silkscreen_report({"readable_count": 12, "total_count": 10})["complete"])
        self.assertFalse(bench.evaluate_silkscreen_report({
            "readable_count": 5, "total_count": 10, "readable_pct": 99.0
        })["complete"])

        # Direct PCB parser: clean, overlapping pad/ref, hidden ref, legacy fp_text, B.SilkS, malformed/missing
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            self.assertFalse(bench.evaluate_silkscreen_report(None, pcb_path=root / "nope.kicad_pcb")["complete"])
            bad_pcb = root / "bad.kicad_pcb"
            bad_pcb.write_text("(not_a_pcb 1 2)\n", encoding="utf-8")
            self.assertFalse(bench.parse_pcb_silkscreen_direct(bad_pcb)["complete"])

            mixed_pcb = root / "mixed.kicad_pcb"
            mixed_pcb.write_text("""(kicad_pcb (version 20240108)
  (footprint "R_0603" (at 10 10)
    (property "Reference" "R1" (at 0 -3) (layer "F.SilkS") (effects (font (size 1 1))))
    (property "Reference" "HIDDEN" (at 0 0) (layer "F.SilkS") (hide yes))
    (property "Reference" "FAB" (at 0 0) (layer "F.Fab"))
    (pad "1" smd rect (at 0 0) (size 1.5 1.5) (layers "F.Cu" "F.Mask"))
  )
  (footprint "R_0603" (at 20 10)
    (fp_text reference "R2" (at 0 0) (layer "F.SilkS") (effects (font (size 1 1))))
    (pad "1" smd rect (at 0 0) (size 2.0 2.0) (layers "*.Cu" "F.Mask" "B.Mask"))
  )
  (footprint "R_0603" (at 30 10)
    (property "Reference" "R3" (at 0 3) (layer "B.SilkS") (effects (font (size 1 1))))
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "B.Cu" "B.Mask"))
  )
)
""", encoding="utf-8")
            r_direct = bench.evaluate_silkscreen_report(None, pcb_path=mixed_pcb)
            self.assertTrue(r_direct["complete"])
            self.assertEqual(r_direct["source_format"], "direct_pcb")
            # R1 (clean F.SilkS) and R3 (clean B.SilkS) readable; R2 overlaps pad => 2/3
            self.assertEqual(r_direct["total_count"], 3)
            self.assertEqual(r_direct["readable_count"], 2)
            self.assertEqual(r_direct["readable_pct"], 66.67)

    def test_production_bundle_verifier(self):
        self.assertFalse(bench.verify_production_bundle(None)["complete"])
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            self.assertFalse(bench.verify_production_bundle(root / "missing")["complete"])

            b1 = root / "b1"
            hashes = _write_complete_bundle(b1, with_manifest=True, manifest_nested=False)
            res1 = bench.verify_production_bundle(b1)
            self.assertTrue(res1["complete"])
            self.assertEqual(res1["present_count"], 6)

            b2 = root / "b2"
            _write_complete_bundle(b2, with_manifest=True, manifest_nested=True)
            self.assertTrue(bench.verify_production_bundle(b2)["complete"])

            # Missing file
            (b2 / "schematic.pdf").unlink()
            r_miss = bench.verify_production_bundle(b2)
            self.assertFalse(r_miss["complete"])
            self.assertIn("schematic.pdf", r_miss["missing_files"])

            # 0-byte deliverable
            (b2 / "schematic.pdf").write_bytes(b"")
            r_empty = bench.verify_production_bundle(b2)
            self.assertFalse(r_empty["complete"])
            self.assertIn("schematic.pdf", r_empty["empty_files"])

            # Hash mismatch
            bad_hashes = dict(hashes)
            bad_hashes["bom.csv"] = "0" * 64
            r_hash = bench.verify_production_bundle(b1, expected_sha256=bad_hashes)
            self.assertFalse(r_hash["complete"])
            self.assertIn("bom.csv", r_hash["hash_mismatches"])

            # Malformed manifest.json
            (b1 / "manifest.json").write_text("{bad", encoding="utf-8")
            self.assertFalse(bench.verify_production_bundle(b1)["complete"])

            # Symlink escaping bundle_dir rejected fail-closed
            outside = root / "outside.pdf"
            outside.write_bytes(b"outside")
            b3 = root / "b3"
            _write_complete_bundle(b3, with_manifest=False)
            (b3 / "schematic.pdf").unlink()
            (b3 / "schematic.pdf").symlink_to(outside)
            r_sym = bench.verify_production_bundle(b3)
            self.assertFalse(r_sym["complete"])
            self.assertIn("schematic.pdf", r_sym["missing_files"])

    def test_evaluate_board_run_fail_closed_kill_criteria(self):
        suite = bench.load_brief_suite()
        brief = suite["by_id"]["thermocouple_logger"]
        pricing = bench.load_pricing_config()
        tstats = {
            "tool_call_count": 10,
            "failed_tool_call_count": 0,
            "tool_breakdown": {"read_pcb": {"calls": 10, "failed": 0}},
            "prompt_tokens": 10000,
            "completion_tokens": 2000,
            "cached_tokens": 2000,
            "total_tokens": 12000,
            "wall_time_s": 42.0,
            "transcript_sha256": "a" * 64,
        }
        with tempfile.TemporaryDirectory() as td:
            bdir = Path(td) / "bundle"
            _write_complete_bundle(bdir)
            good_bundle = bench.verify_production_bundle(bdir)
            good_drc = bench.evaluate_drc_report(_clean_drc())
            good_erc = bench.evaluate_erc_report(_clean_erc())
            good_silk = bench.evaluate_silkscreen_report(_silk_report(40, 40))

            # Clean pass
            ok = bench.evaluate_board_run(
                arm=bench.ARM_HYPERROUTE, brief=brief, model_id="claude-sonnet-4",
                timing_mode="replay", transcript_stats=tstats, pricing=pricing,
                drc=good_drc, erc=good_erc, readable_part_names=good_silk,
                production_bundle=good_bundle,
            )
            self.assertTrue(ok["passed"])
            self.assertEqual(ok["failure_reasons"], [])

            # Bad timing_mode raises
            with self.assertRaises(bench.BenchmarkError):
                bench.evaluate_board_run(
                    arm=bench.ARM_HYPERROUTE, brief=brief, model_id="claude-sonnet-4",
                    timing_mode="bogus", transcript_stats=tstats, pricing=pricing,
                    drc=good_drc, erc=good_erc, readable_part_names=good_silk,
                    production_bundle=good_bundle,
                )

            # DRC error > 0
            drc_err = bench.evaluate_drc_report({
                **_clean_drc(), "violations": [{"type": "clearance", "severity": "error"}]
            })
            r_drc_err = bench.evaluate_board_run(
                arm=bench.ARM_BASELINE, brief=brief, model_id="claude-sonnet-4",
                timing_mode="replay", transcript_stats=tstats, pricing=pricing,
                drc=drc_err, erc=good_erc, readable_part_names=good_silk,
                production_bundle=good_bundle,
            )
            self.assertFalse(r_drc_err["passed"])
            self.assertIn("drc_errors:1", r_drc_err["failure_reasons"])

            # DRC unconnected > 0 & schematic parity error > 0
            drc_open = bench.evaluate_drc_report({
                **_clean_drc(),
                "unconnected_items": [{"type": "unconnected_items", "severity": "error"}],
                "schematic_parity": [{"type": "missing_footprint", "severity": "error"}],
            })
            r_open = bench.evaluate_board_run(
                arm=bench.ARM_BASELINE, brief=brief, model_id="claude-sonnet-4",
                timing_mode="replay", transcript_stats=tstats, pricing=pricing,
                drc=drc_open, erc=good_erc, readable_part_names=good_silk,
                production_bundle=good_bundle,
            )
            self.assertFalse(r_open["passed"])
            self.assertIn("drc_unconnected:1", r_open["failure_reasons"])
            self.assertIn("drc_schematic_parity_errors:1", r_open["failure_reasons"])

            # ERC error > 0
            erc_err = bench.evaluate_erc_report({
                **_clean_erc(),
                "sheets": [{"path": "/", "violations": [{"type": "pin_to_pin", "severity": "error"}]}],
            })
            r_erc_err = bench.evaluate_board_run(
                arm=bench.ARM_BASELINE, brief=brief, model_id="claude-sonnet-4",
                timing_mode="replay", transcript_stats=tstats, pricing=pricing,
                drc=good_drc, erc=erc_err, readable_part_names=good_silk,
                production_bundle=good_bundle,
            )
            self.assertFalse(r_erc_err["passed"])
            self.assertIn("erc_errors:1", r_erc_err["failure_reasons"])

            # Missing DRC, missing ERC, missing silkscreen, missing bundle, missing wall time
            tstats_no_time = {**tstats, "wall_time_s": None}
            r_all_miss = bench.evaluate_board_run(
                arm=bench.ARM_BASELINE, brief=brief, model_id="claude-sonnet-4",
                timing_mode="replay", transcript_stats=tstats_no_time, pricing=pricing,
                drc=bench.evaluate_drc_report(None),
                erc=bench.evaluate_erc_report(None),
                readable_part_names=bench.evaluate_silkscreen_report(None),
                production_bundle=bench.verify_production_bundle(None),
            )
            self.assertFalse(r_all_miss["passed"])
            for expected_reason in (
                "wall_time_missing",
                "drc_missing",
                "erc_missing",
                "silkscreen_report_missing",
                "production_bundle_dir_missing",
            ):
                self.assertIn(expected_reason, r_all_miss["failure_reasons"])


class ReplayAndParityTests(unittest.TestCase):
    def _build_replay_fixture(self, root: Path, *, brief_ids=EXPECTED_BRIEFS) -> Path:
        suite = bench.load_brief_suite()
        arms = {bench.ARM_HYPERROUTE: {"runs": []}, bench.ARM_BASELINE: {"runs": []}}
        fake_sk = "sk-proj-" + "LeakCheckToken1234567890"
        fake_home = "/" + "Users" + "/tester/local_pcb/design.kicad_pcb"

        for idx, bid in enumerate(brief_ids):
            brief = suite["by_id"][bid]
            # HyperRoute arm: fewer tool calls, lower tokens, 0 DRC/ERC, 98% readable silkscreen, complete bundle
            hr_dir = root / bench.ARM_HYPERROUTE / bid
            _write_jsonl(hr_dir / "transcript.jsonl", [
                {"type": "session_meta", "arm": bench.ARM_HYPERROUTE, "brief_id": bid,
                 "brief_sha256": brief["brief_sha256"], "model_id": "claude-sonnet-4",
                 "debug_path": fake_home, "x-api-key": fake_sk},
                {"type": "tool_call", "tool": "read_pcb", "ok": True},
                {"type": "tool_call", "tool": "place", "ok": True},
                {"type": "tool_call", "tool": "route", "ok": True},
                {"type": "tool_call", "tool": "release_jobset", "ok": True},
                {"type": "llm_turn", "prompt_tokens": 20000 + idx * 1000, "completion_tokens": 4000, "cached_tokens": 10000},
                {"type": "session_end", "wall_time_s": 12.0 + idx},
            ])
            (hr_dir / "drc.json").write_text(bench.pretty_json(_clean_drc()), encoding="utf-8")
            (hr_dir / "erc.json").write_text(bench.pretty_json(_clean_erc()), encoding="utf-8")
            (hr_dir / "silkscreen.json").write_text(bench.pretty_json(_silk_report(49, 50, gate_passed=True)), encoding="utf-8")
            _write_complete_bundle(hr_dir / "bundle")
            arms[bench.ARM_HYPERROUTE]["runs"].append({
                "brief_id": bid,
                "transcript": f"{bench.ARM_HYPERROUTE}/{bid}/transcript.jsonl",
                "drc_json": f"{bench.ARM_HYPERROUTE}/{bid}/drc.json",
                "erc_json": f"{bench.ARM_HYPERROUTE}/{bid}/erc.json",
                "silkscreen_json": f"{bench.ARM_HYPERROUTE}/{bid}/silkscreen.json",
                "bundle_dir": f"{bench.ARM_HYPERROUTE}/{bid}/bundle",
            })

            # Baseline arm: more tool calls, higher tokens, 1 DRC error on last board, 20% readable silkscreen
            bs_dir = root / bench.ARM_BASELINE / bid
            _write_jsonl(bs_dir / "transcript.jsonl", [
                {"type": "session_meta", "arm": bench.ARM_BASELINE, "brief_id": bid,
                 "brief_sha256": brief["brief_sha256"], "model_id": "claude-sonnet-4"},
                *[{"type": "tool_call", "tool": f"kicad_step_{k}", "ok": (k != 3)} for k in range(10)],
                {"type": "llm_turn", "prompt_tokens": 60000 + idx * 2000, "completion_tokens": 10000, "cached_tokens": 10000},
                {"type": "session_end", "wall_time_s": 35.0 + idx},
            ])
            bs_drc = _clean_drc(warnings=1)
            if idx == len(brief_ids) - 1:
                bs_drc["violations"].append({"type": "clearance", "severity": "error"})
            (bs_dir / "drc.json").write_text(bench.pretty_json(bs_drc), encoding="utf-8")
            (bs_dir / "erc.json").write_text(bench.pretty_json(_clean_erc()), encoding="utf-8")
            (bs_dir / "silkscreen.json").write_text(bench.pretty_json(_silk_report(10, 50, gate_passed=False)), encoding="utf-8")
            _write_complete_bundle(bs_dir / "bundle")
            arms[bench.ARM_BASELINE]["runs"].append({
                "brief_id": bid,
                "transcript": f"{bench.ARM_BASELINE}/{bid}/transcript.jsonl",
                "drc_json": f"{bench.ARM_BASELINE}/{bid}/drc.json",
                "erc_json": f"{bench.ARM_BASELINE}/{bid}/erc.json",
                "silkscreen_json": f"{bench.ARM_BASELINE}/{bid}/silkscreen.json",
                "bundle_dir": f"{bench.ARM_BASELINE}/{bid}/bundle",
            })

        manifest = {
            "model_id": "claude-sonnet-4",
            "kicad_version": "10.0.9",
            "arms": arms,
        }
        mpath = root / "manifest.json"
        mpath.write_text(bench.pretty_json(manifest), encoding="utf-8")
        return mpath

    def test_deterministic_full_6_board_replay_and_zero_leaks(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            manifest_path = self._build_replay_fixture(root)

            j1, m1 = root / "out1" / "report.json", root / "out1" / "report.md"
            j2, m2 = root / "out2" / "report.json", root / "out2" / "report.md"
            tr_dir = root / "redacted_transcripts"

            r1 = bench.run_replay(manifest_path, json_out=j1, md_out=m1, redacted_transcripts_dir=tr_dir)
            r2 = bench.run_replay(manifest_path, json_out=j2, md_out=m2)

            # Byte-identical deterministic outputs across repeated runs
            self.assertEqual(j1.read_bytes(), j2.read_bytes())
            self.assertEqual(m1.read_bytes(), m2.read_bytes())
            self.assertEqual(r1, r2)

            # Summary checks
            self.assertEqual(r1["timing_mode"], "replay")
            self.assertFalse(r1["speed_claim_valid"])
            self.assertEqual(r1["summary"][bench.ARM_HYPERROUTE]["boards_passed"], 6)
            self.assertEqual(r1["summary"][bench.ARM_BASELINE]["boards_passed"], 5)
            self.assertEqual(r1["summary"][bench.ARM_HYPERROUTE]["total_tool_calls"], 24)
            self.assertEqual(r1["summary"][bench.ARM_BASELINE]["total_tool_calls"], 60)
            self.assertEqual(r1["summary"]["delta"]["tool_calls_reduction_pct"], 60.0)
            self.assertEqual(r1["summary"][bench.ARM_HYPERROUTE]["readable_part_names_pct"], 98.0)
            self.assertEqual(r1["summary"][bench.ARM_BASELINE]["readable_part_names_pct"], 20.0)

            # Zero secret or home-path leaks across JSON, Markdown, and redacted transcripts
            self.assertEqual(bench.find_secret_leaks(j1.read_text(encoding="utf-8")), [])
            self.assertEqual(bench.find_secret_leaks(m1.read_text(encoding="utf-8")), [])
            for tr in (tr_dir / bench.ARM_HYPERROUTE).glob("*.jsonl"):
                self.assertEqual(bench.find_secret_leaks(tr.read_text(encoding="utf-8")), [])
            self.assertIn("Fail-Closed Failure Reasons", m1.read_text(encoding="utf-8"))
            self.assertIn("no exclusive speed claim", m1.read_text(encoding="utf-8"))

    def test_parity_enforcement_refuses_mismatches(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            manifest_path = self._build_replay_fixture(root, brief_ids=("thermocouple_logger", "can_node"))
            base_manifest = json.loads(manifest_path.read_text(encoding="utf-8"))

            # 1. Mismatched brief_sha256
            m_sha = json.loads(json.dumps(base_manifest))
            m_sha["arms"][bench.ARM_BASELINE]["runs"][0]["brief_sha256"] = "f" * 64
            p_sha = root / "m_sha.json"
            p_sha.write_text(json.dumps(m_sha), encoding="utf-8")
            with self.assertRaises(bench.ParityError):
                bench.run_replay(p_sha)

            # 2. Mismatched model_id
            m_mod = json.loads(json.dumps(base_manifest))
            m_mod["arms"][bench.ARM_BASELINE]["model_id"] = "gpt-5"
            p_mod = root / "m_mod.json"
            p_mod.write_text(json.dumps(m_mod), encoding="utf-8")
            with self.assertRaises(bench.ParityError):
                bench.run_replay(p_mod)

            # 3. Mismatched judge_config (different DRC flags)
            m_jdg = json.loads(json.dumps(base_manifest))
            m_jdg["arms"][bench.ARM_BASELINE]["judge_config"] = {"drc_flags": ["--severity-error"]}
            p_jdg = root / "m_jdg.json"
            p_jdg.write_text(json.dumps(m_jdg), encoding="utf-8")
            with self.assertRaises(bench.ParityError):
                bench.run_replay(p_jdg)

            # 4. Mismatched brief set
            m_set = json.loads(json.dumps(base_manifest))
            m_set["arms"][bench.ARM_BASELINE]["runs"].pop()
            p_set = root / "m_set.json"
            p_set.write_text(json.dumps(m_set), encoding="utf-8")
            with self.assertRaises(bench.ParityError):
                bench.run_replay(p_set)

            # 5. Replay timing_mode refusal if arm tries to claim live_exclusive
            m_tm = json.loads(json.dumps(base_manifest))
            m_tm["arms"][bench.ARM_HYPERROUTE]["timing_mode"] = "live_exclusive"
            p_tm = root / "m_tm.json"
            p_tm.write_text(json.dumps(m_tm), encoding="utf-8")
            with self.assertRaises(bench.BenchmarkError):
                bench.run_replay(p_tm)

            # 6. Direct compare_arms parity edge cases
            suite = bench.load_brief_suite()
            valid = bench.run_replay(manifest_path)
            hr_boards = [row[bench.ARM_HYPERROUTE] for row in valid["boards"]]
            bs_boards = [row[bench.ARM_BASELINE] for row in valid["boards"]]
            good_hr = {"arm": bench.ARM_HYPERROUTE, "model_id": "claude-sonnet-4", "timing_mode": "replay",
                       "judge_config": valid["judge_config"], "boards": hr_boards}
            good_bs = {"arm": bench.ARM_BASELINE, "model_id": "claude-sonnet-4", "timing_mode": "replay",
                       "judge_config": valid["judge_config"], "boards": bs_boards}

            with self.assertRaises(bench.ParityError):
                bench.compare_arms(suite, "bad", good_bs)  # type: ignore[arg-type]
            with self.assertRaises(bench.ParityError):
                bench.compare_arms(suite, {**good_hr, "arm": "wrong"}, good_bs)
            with self.assertRaises(bench.ParityError):
                bench.compare_arms(suite, good_hr, {**good_bs, "timing_mode": "live_in_use"})
            with self.assertRaises(bench.ParityError):
                bench.compare_arms(
                    suite,
                    {**good_hr, "boards": [{**hr_boards[0], "brief_id": "unknown_brief"}]},
                    {**good_bs, "boards": [{**bs_boards[0], "brief_id": "unknown_brief"}]},
                )
            with self.assertRaises(bench.ParityError):
                bench.compare_arms(
                    suite,
                    {**good_hr, "boards": [{**hr_boards[0], "model_id": "gpt-5"}, hr_boards[1]]},
                    good_bs,
                )
            with self.assertRaises(bench.ParityError):
                bench.compare_arms(
                    suite,
                    {**good_hr, "boards": [{**hr_boards[0], "timing_mode": "live_in_use"}, hr_boards[1]]},
                    good_bs,
                )
            with self.assertRaises(bench.ParityError):
                bench.compare_arms(
                    suite,
                    {**good_hr, "boards": [hr_boards[0], hr_boards[0]]},
                    good_bs,
                )

    def test_replay_manifest_error_paths_and_cli(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            with self.assertRaises(bench.BenchmarkError):
                bench.run_replay(root / "missing.json")
            for idx, content in enumerate([
                "{bad",
                "[]",
                json.dumps({"arms": {}}),
                json.dumps({"arms": {bench.ARM_HYPERROUTE: {"runs": []}, bench.ARM_BASELINE: {"runs": []}}}),
                json.dumps({"model_id": "claude-sonnet-4", "arms": {
                    bench.ARM_HYPERROUTE: {"runs": []}, bench.ARM_BASELINE: {"runs": []}
                }}),
                json.dumps({"model_id": "claude-sonnet-4", "arms": {
                    bench.ARM_HYPERROUTE: {"runs": ["bad"]}, bench.ARM_BASELINE: {"runs": ["bad"]}
                }}),
                json.dumps({"model_id": "claude-sonnet-4", "arms": {
                    bench.ARM_HYPERROUTE: {"runs": [{"brief_id": "bogus"}]},
                    bench.ARM_BASELINE: {"runs": [{"brief_id": "bogus"}]},
                }}),
                json.dumps({"model_id": "claude-sonnet-4", "arms": {
                    bench.ARM_HYPERROUTE: {"runs": [{"brief_id": "can_node"}]},
                    bench.ARM_BASELINE: {"runs": [{"brief_id": "can_node"}]},
                }}),
            ]):
                p = root / f"bad_m_{idx}.json"
                p.write_text(content, encoding="utf-8")
                with self.assertRaises(bench.BenchmarkError, msg=f"bad manifest {idx}"):
                    bench.run_replay(p)

            # CLI tests
            buf_err = io.StringIO()
            with mock.patch("sys.stderr", buf_err):
                self.assertEqual(bench.main(["--mode", "replay"]), 1)
                self.assertEqual(bench.main(["--mode", "live"]), 1)

            manifest_path = self._build_replay_fixture(root / "cli_run", brief_ids=("sensor_breakout",))
            buf_out = io.StringIO()
            with mock.patch("sys.stdout", buf_out):
                rc = bench.main(["--mode", "replay", "--manifest", str(manifest_path)])
            self.assertEqual(rc, 0)
            parsed = json.loads(buf_out.getvalue())
            self.assertEqual(parsed["suite"]["board_count"], 1)


class LiveKiCadAndOrchestrationTests(unittest.TestCase):
    def test_kicad_detection_and_error_branches(self):
        with mock.patch.object(bench.shutil, "which", return_value=None), \
             mock.patch.object(bench.os.path, "isfile", return_value=False):
            self.assertIsNone(bench.detect_kicad_cli())
            self.assertIsNone(bench.detect_kicad_cli("/nonexistent/kicad-cli"))

        with mock.patch.object(bench.subprocess, "run", side_effect=OSError("no exec")):
            self.assertIsNone(bench.detect_kicad_version("kicad-cli"))
        with mock.patch.object(bench.subprocess, "run", return_value=subprocess.CompletedProcess([], 1, "", "err")):
            self.assertIsNone(bench.detect_kicad_version("kicad-cli"))
        with mock.patch.object(bench, "detect_kicad_version", return_value=None):
            with self.assertRaises(bench.BenchmarkError):
                bench._ensure_kicad_version("kicad-cli", "10.0.9")
        with mock.patch.object(bench, "detect_kicad_version", return_value="9.0.0"):
            with self.assertRaises(bench.BenchmarkError):
                bench._ensure_kicad_version("kicad-cli", "10.0.9")

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            # Missing pcb/sch returns fail-closed missing report
            self.assertFalse(bench.run_kicad_drc("kicad-cli", root / "nope.kicad_pcb", root / "d.json")["complete"])
            self.assertFalse(bench.run_kicad_erc("kicad-cli", root / "nope.kicad_sch", root / "e.json")["complete"])

            # Non-zero CLI return code -> fail-closed cli_failed
            pcb = root / "a.kicad_pcb"
            sch = root / "a.kicad_sch"
            pcb.write_text(_synthetic_clean_pcb(), encoding="utf-8")
            sch.write_text(_synthetic_clean_sch(), encoding="utf-8")
            (root / "sym-lib-table").write_text("(sym_lib_table)\n", encoding="utf-8")
            with mock.patch.object(bench, "_ensure_kicad_version", return_value="10.0.9"), \
                 mock.patch.object(bench.subprocess, "run", return_value=subprocess.CompletedProcess([], 2, "", "fail")):
                r_d = bench.run_kicad_drc("kicad-cli", pcb, root / "d.json", refill_zones=True, schematic_parity=True)
                r_e = bench.run_kicad_erc("kicad-cli", sch, root / "e.json")
                self.assertFalse(r_d["complete"])
                self.assertIn("drc_cli_failed(rc=2)", r_d["reasons"])
                self.assertFalse(r_e["complete"])
                self.assertIn("erc_cli_failed(rc=2)", r_e["reasons"])

    def test_live_kicad_10_0_9_clean_and_faulted_and_live_mode(self):
        kicad_cli = bench.detect_kicad_cli()
        kicad_ver = bench.detect_kicad_version(kicad_cli) if kicad_cli else None
        if not kicad_cli or kicad_ver != "10.0.9":
            self.skipTest(f"kicad-cli 10.0.9 not available (found {kicad_ver!r})")

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            clean_pcb = root / "clean.kicad_pcb"
            fault_pcb = root / "fault.kicad_pcb"
            clean_sch = root / "clean.kicad_sch"
            fault_sch = root / "fault.kicad_sch"
            clean_pcb.write_text(_synthetic_clean_pcb(), encoding="utf-8")
            fault_pcb.write_text(_synthetic_faulted_pcb(), encoding="utf-8")
            clean_sch.write_text(_synthetic_clean_sch(), encoding="utf-8")
            fault_sch.write_text(_synthetic_faulted_sch(), encoding="utf-8")

            d_clean = bench.run_kicad_drc(kicad_cli, clean_pcb, root / "d_clean.json")
            self.assertTrue(d_clean["complete"])
            self.assertEqual(d_clean["errors"], 0)
            self.assertEqual(d_clean["unconnected"], 0)
            self.assertEqual(d_clean["kicad_version"], "10.0.9")

            d_fault = bench.run_kicad_drc(kicad_cli, fault_pcb, root / "d_fault.json")
            self.assertTrue(d_fault["complete"])
            self.assertGreater(d_fault["errors"], 0)

            e_clean = bench.run_kicad_erc(kicad_cli, clean_sch, root / "e_clean.json")
            self.assertTrue(e_clean["complete"])
            self.assertEqual(e_clean["errors"], 0)
            self.assertEqual(e_clean["kicad_version"], "10.0.9")

            e_fault = bench.run_kicad_erc(kicad_cli, fault_sch, root / "e_fault.json")
            self.assertTrue(e_fault["complete"])
            self.assertGreater(e_fault["errors"], 0)

            # Live end-to-end orchestration with stub drivers (clean hyperroute vs faulted baseline)
            driver_script = root / "stub_driver.py"
            driver_script.write_text(
                "import json, pathlib, sys\n"
                "mode, brief_json, out_dir, bundle_dir, transcript = sys.argv[1:6]\n"
                "out = pathlib.Path(out_dir); bnd = pathlib.Path(bundle_dir)\n"
                "brief = json.loads(pathlib.Path(brief_json).read_text())\n"
                "if mode == 'crash': sys.exit(3)\n"
                "if mode == 'no_transcript': sys.exit(0)\n"
                "(out / 'board.kicad_pcb').write_text("
                + repr(_synthetic_clean_pcb()) + " if mode == 'clean' else " + repr(_synthetic_faulted_pcb()) + ")\n"
                "(out / 'board.kicad_sch').write_text("
                + repr(_synthetic_clean_sch()) + " if mode == 'clean' else " + repr(_synthetic_faulted_sch()) + ")\n"
                "if mode == 'clean':\n"
                "  for f in ['gerbers.zip','drill.drl','bom.csv','pick_and_place.csv','board_3d.step','schematic.pdf']:\n"
                "    (bnd / f).write_bytes(b'ok-' + f.encode())\n"
                "  (out / 'silkscreen.json').write_text(json.dumps({'readable_count':2,'total_count':2,'readable_pct':100.0,'gate_passed':True}))\n"
                "secret = 'sk-proj-' + 'LiveSecretToken1234567890'\n"
                "events = [\n"
                "  {'type':'session_meta','brief_sha256':brief['brief_sha256'],'x-api-key':secret},\n"
                "  {'type':'tool_call','tool':'read_pcb','ok':True},\n"
                "  {'type':'llm_turn','prompt_tokens':10000,'completion_tokens':2000,'cached_tokens':2000},\n"
                "]\n"
                "pathlib.Path(transcript).write_text('\\n'.join(json.dumps(e) for e in events) + '\\n')\n",
                encoding="utf-8",
            )

            hr_cmd = json.dumps([sys.executable, str(driver_script), "clean",
                                 "{brief_json}", "{out_dir}", "{bundle_dir}", "{transcript}"])
            bs_cmd = [sys.executable, str(driver_script), "fault",
                      "{brief_json}", "{out_dir}", "{bundle_dir}", "{transcript}"]
            j_out = root / "live_out" / "report.json"
            m_out = root / "live_out" / "report.md"

            rc = bench.main([
                "--mode", "live",
                "--model-id", "claude-sonnet-4",
                "--hyperroute-cmd", hr_cmd,
                "--baseline-cmd", json.dumps(bs_cmd),
                "--work-dir", str(root / "live_work"),
                "--brief-ids", "sensor_breakout",
                "--timing-mode", "live_in_use",
                "--kicad-cli", kicad_cli,
                "--json-out", str(j_out),
                "--md-out", str(m_out),
            ])
            self.assertEqual(rc, 0)
            rep = json.loads(j_out.read_text(encoding="utf-8"))
            self.assertEqual(rep["timing_mode"], "live_in_use")
            self.assertFalse(rep["speed_claim_valid"])
            self.assertEqual(rep["summary"][bench.ARM_HYPERROUTE]["boards_passed"], 1)
            self.assertEqual(rep["summary"][bench.ARM_BASELINE]["boards_passed"], 0)
            self.assertEqual(bench.find_secret_leaks(j_out.read_text(encoding="utf-8")), [])
            self.assertEqual(bench.find_secret_leaks(m_out.read_text(encoding="utf-8")), [])

            # Also verify live_exclusive + failing driver & missing transcript fail-closed
            import shlex
            rep_crash = bench.run_live(
                hyperroute_cmd=(
                    f"{shlex.quote(sys.executable)} {shlex.quote(str(driver_script))} crash "
                    "{brief_json} {out_dir} {bundle_dir} {transcript}"
                ),
                baseline_cmd=[sys.executable, str(driver_script), "no_transcript",
                              "{brief_json}", "{out_dir}", "{bundle_dir}", "{transcript}"],
                model_id="claude-sonnet-4",
                work_dir=root / "live_crash",
                brief_ids=["can_node"],
                timing_mode="live_exclusive",
                kicad_cli=kicad_cli,
            )
            self.assertTrue(rep_crash["speed_claim_valid"])
            self.assertIn("driver_exit_code:3", rep_crash["boards"][0][bench.ARM_HYPERROUTE]["failure_reasons"])
            self.assertIn("transcript_missing", rep_crash["boards"][0][bench.ARM_BASELINE]["failure_reasons"])
            self.assertIn("exclusive live timing slot", bench.render_markdown(rep_crash))

    def test_live_mode_argument_validation(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            with self.assertRaises(bench.BenchmarkError):
                bench.run_live(hyperroute_cmd="echo hi", baseline_cmd="echo hi",
                               model_id="claude-sonnet-4", work_dir=root, timing_mode="replay")
            with self.assertRaises(bench.BenchmarkError):
                bench.run_live(hyperroute_cmd="echo hi", baseline_cmd="echo hi",
                               model_id="", work_dir=root, timing_mode="live_in_use")
            with mock.patch.object(bench, "detect_kicad_cli", return_value=None):
                with self.assertRaises(bench.BenchmarkError):
                    bench.run_live(hyperroute_cmd="echo hi", baseline_cmd="echo hi",
                                   model_id="claude-sonnet-4", work_dir=root, timing_mode="live_in_use")
            with mock.patch.object(bench, "detect_kicad_cli", return_value="kicad-cli"), \
                 mock.patch.object(bench, "_ensure_kicad_version", return_value="10.0.9"):
                with self.assertRaises(bench.BenchmarkError):
                    bench.run_live(hyperroute_cmd="echo hi", baseline_cmd="echo hi",
                                   model_id="claude-sonnet-4", work_dir=root, brief_ids=["unknown_id"])
                with self.assertRaises(bench.BenchmarkError):
                    bench.run_live(hyperroute_cmd="[1, 2]", baseline_cmd="echo hi",
                                   model_id="claude-sonnet-4", work_dir=root, brief_ids=["can_node"])
                with self.assertRaises(bench.BenchmarkError):
                    bench.run_live(hyperroute_cmd="   ", baseline_cmd="echo hi",
                                   model_id="claude-sonnet-4", work_dir=root, brief_ids=["can_node"])


if __name__ == "__main__":
    unittest.main()
