# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and live KiCad 10.0.9 tests for --schematic-parity and schema pre-flight (plan item 198)."""
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from unittest import mock

TOOLS_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "tools"))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import kicad_noswig as noswig
import kicad_roundtrip as kr
import native_roundtrip_check as nrc


def _find_demo_root():
    for cand in (
        "/usr/share/kicad/demos",
        "/usr/local/share/kicad/demos",
        "C:/Program Files/KiCad/10.0/share/kicad/demos",
    ):
        if os.path.isdir(cand):
            return cand
    return None


def _has_kicad_cli():
    return shutil.which("kicad-cli") is not None


class SchematicSchemaPreflightTests(unittest.TestCase):
    def test_parse_header_and_hierarchical_subsheets(self):
        root_text = (
            '(kicad_sch (version 20260306) (generator "eeschema") (generator_version "10.0")\n'
            '  (sheet (at 10 10) (size 20 20)\n'
            '    (property "Sheetname" "Power")\n'
            '    (property "Sheetfile" "sub/power.kicad_sch")\n'
            '  )\n'
            '  (sheet (at 40 10) (size 20 20)\n'
            '    (property "Sheet name" "Legacy")\n'
            '    (property "Sheet file" "legacy.kicad_sch")\n'
            '  )\n'
            ')\n'
        )
        parsed = noswig.parse_schematic_header_and_sheets(root_text)
        self.assertEqual(parsed["version"], 20260306)
        self.assertEqual(parsed["generator_version"], "10.0")
        self.assertEqual(parsed["subsheets"], ["sub/power.kicad_sch", "legacy.kicad_sch"])

        with self.assertRaises(ValueError):
            noswig.parse_schematic_header_and_sheets("(kicad_pcb (version 20260206))")

    def test_inspect_no_schematic_and_supported_hierarchy(self):
        with tempfile.TemporaryDirectory() as td:
            pcb = os.path.join(td, "demo.kicad_pcb")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write('(kicad_pcb (version 20260206) (generator "pcbnew"))\n')

            no_sch = noswig.inspect_schematic_schema(pcb)
            self.assertFalse(no_sch["present"])
            self.assertEqual(no_sch["status"], "no_schematic")
            self.assertIsNone(no_sch["refusal_code"])

            res_no_sch = noswig.run_schematic_parity(pcb)
            self.assertFalse(res_no_sch["checked"])
            self.assertEqual(res_no_sch["status"], "no_schematic")
            self.assertTrue(res_no_sch["passed"])

            res_req = noswig.run_schematic_parity(pcb, require_schematic=True)
            self.assertEqual(res_req["status"], "missing_schematic")
            self.assertFalse(res_req["passed"])

            os.makedirs(os.path.join(td, "sub"), exist_ok=True)
            with open(os.path.join(td, "demo.kicad_sch"), "w", encoding="utf-8") as f:
                f.write(
                    '(kicad_sch (version 20260101) (generator "eeschema") (generator_version "10.0")\n'
                    '  (sheet (property "Sheetfile" "sub/child.kicad_sch"))\n'
                    '  (sheet (property "Sheetfile" "missing.kicad_sch"))\n'
                    '  (sheet (property "Sheetfile" "../escape.kicad_sch"))\n'
                    ')\n'
                )
            with open(os.path.join(td, "sub", "child.kicad_sch"), "w", encoding="utf-8") as f:
                f.write('(kicad_sch (version 20260306) (generator "eeschema") (generator_version "10.0"))\n')

            info = noswig.inspect_schematic_schema(pcb)
            self.assertTrue(info["present"])
            self.assertEqual(info["status"], "supported")
            self.assertIsNone(info["refusal_code"])
            self.assertEqual(info["observed_max_version"], 20260306)
            self.assertEqual(len(info["sheets"]), 2)
            self.assertEqual(info["missing_sheets"], ["missing.kicad_sch"])

            # Copy companion schematics preserves root + hierarchical sub-sheet.
            dst_dir = os.path.join(td, "copied")
            dst_pcb = os.path.join(dst_dir, "demo.kicad_pcb")
            self.assertTrue(noswig.copy_companion_schematics(pcb, dst_pcb))
            self.assertTrue(os.path.isfile(os.path.join(dst_dir, "demo.kicad_sch")))
            self.assertTrue(os.path.isfile(os.path.join(dst_dir, "sub", "child.kicad_sch")))

    def test_refuses_20261031_root_and_subsheet_without_calling_kicad_cli(self):
        with tempfile.TemporaryDirectory() as td:
            pcb = os.path.join(td, "board.kicad_pcb")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write('(kicad_pcb (version 20260206) (generator "pcbnew"))\n')
            with open(os.path.join(td, "board.kicad_sch"), "w", encoding="utf-8") as f:
                f.write('(kicad_sch (version 20261031) (generator "eeschema") (generator_version "10.99"))\n')

            # Must refuse deterministically BEFORE invoking kicad-cli.
            def _forbid_cli(*_args, **_kwargs):
                raise AssertionError("kicad-cli must not be called on schematic_schema_mismatch")

            sp = noswig.run_schematic_parity(pcb, run_hidden_fn=_forbid_cli)
            self.assertFalse(sp["checked"])
            self.assertFalse(sp["passed"])
            self.assertEqual(sp["status"], "refused")
            self.assertEqual(sp["refusal_code"], "schematic_schema_mismatch")
            self.assertIn("20261031", sp["detail"])

            # kicad_roundtrip.drc(..., schematic_parity=True) also refuses before kicad-cli.
            with mock.patch.object(kr, "run_hidden", side_effect=_forbid_cli):
                drc_res = kr.drc(pcb, schematic_parity=True)
            self.assertEqual(drc_res["refusal_code"], "schematic_schema_mismatch")
            self.assertEqual(drc_res["schematic_parity"]["refusal_code"], "schematic_schema_mismatch")
            self.assertFalse(drc_res["schematic_parity"]["passed"])

            # CLI main returns exit code 1 on refusal.
            buf = io.StringIO()
            with mock.patch.object(kr, "run_hidden", side_effect=_forbid_cli), redirect_stdout(buf):
                rc = kr.main(["kicad_roundtrip.py", "drc", pcb, "--schematic-parity"])
            self.assertEqual(rc, 1)
            payload = json.loads(buf.getvalue())
            self.assertEqual(payload["refusal_code"], "schematic_schema_mismatch")

            # Also verify hierarchical sub-sheet newer version (20261031) triggers refusal.
            with open(os.path.join(td, "board.kicad_sch"), "w", encoding="utf-8") as f:
                f.write(
                    '(kicad_sch (version 20260101) (generator "eeschema")\n'
                    '  (sheet (property "Sheetfile" "sub.kicad_sch"))\n'
                    ')\n'
                )
            with open(os.path.join(td, "sub.kicad_sch"), "w", encoding="utf-8") as f:
                f.write('(kicad_sch (version 20261031) (generator "eeschema") (generator_version "10.99"))\n')

            sub_info = noswig.inspect_schematic_schema(pcb)
            self.assertEqual(sub_info["status"], "refused")
            self.assertEqual(sub_info["refusal_code"], "schematic_schema_mismatch")
            self.assertEqual(sub_info["mismatched_sheets"][0]["file"], "sub.kicad_sch")

            # Unparseable schematic also refuses cleanly.
            with open(os.path.join(td, "sub.kicad_sch"), "w", encoding="utf-8") as f:
                f.write("(kicad_sch (unterminated")
            bad_info = noswig.inspect_schematic_schema(pcb)
            self.assertEqual(bad_info["refusal_code"], "schematic_schema_mismatch")

    def test_mocked_kicad_cli_parity_and_stderr_netlist_refusal(self):
        with tempfile.TemporaryDirectory() as td:
            pcb = os.path.join(td, "mock.kicad_pcb")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write('(kicad_pcb (version 20260206) (generator "pcbnew"))\n')
            with open(os.path.join(td, "mock.kicad_sch"), "w", encoding="utf-8") as f:
                f.write('(kicad_sch (version 20260101) (generator "eeschema"))\n')

            def _fake_mismatch(cmd, **_kwargs):
                out_idx = cmd.index("--output") + 1
                with open(cmd[out_idx], "w", encoding="utf-8") as out_f:
                    json.dump(
                        {
                            "coordinate_units": "mm",
                            "included_severities": ["error", "warning"],
                            "violations": [
                                {
                                    "type": "silk_overlap",
                                    "severity": "warning",
                                    "description": "warn",
                                    "items": [{"description": "Silk line on F.SilkS", "pos": {"x": 1.0, "y": 2.0}}],
                                },
                                {
                                    "type": "shorting_items",
                                    "severity": "error",
                                    "description": "err",
                                    "items": [{"description": "Pad 1 [A] of R1 on F.Cu", "pos": {"x": 3.0, "y": 4.0}}],
                                },
                            ],
                            "unconnected_items": [],
                            "schematic_parity": [
                                {
                                    "type": "net_conflict",
                                    "severity": "warning",
                                    "description": "Pad net (GND) doesn't match net given by schematic (VCC)",
                                    "items": [{"description": "PTH pad 1 of C1", "uuid": "u-1"}],
                                }
                            ],
                        },
                        out_f,
                    )
                return subprocess.CompletedProcess(cmd, 0, "", "")

            with mock.patch.object(kr, "run_hidden", side_effect=_fake_mismatch):
                res = kr.drc(pcb, schematic_parity=True)
            # Only error-severity DRC violations count in res["violations"], while schematic parity reports net_conflict.
            self.assertEqual(res["violations"], 1)
            self.assertEqual(res["violation_types"], {"shorting_items": 1})
            self.assertTrue(res["schematic_parity"]["checked"])
            self.assertFalse(res["schematic_parity"]["passed"])
            self.assertEqual(res["schematic_parity"]["net_conflict_count"], 1)
            self.assertEqual(res["schematic_parity"]["parity_types"], {"net_conflict": 1})

            def _fake_stderr_refusal(cmd, **_kwargs):
                out_idx = cmd.index("--output") + 1
                with open(cmd[out_idx], "w", encoding="utf-8") as out_f:
                    json.dump(
                        {
                            "coordinate_units": "mm",
                            "included_severities": ["error", "warning"],
                            "violations": [],
                            "unconnected_items": [],
                            "schematic_parity": [],
                        },
                        out_f,
                    )
                return subprocess.CompletedProcess(
                    cmd, 0, "", "Failed to fetch schematic netlist for parity tests.\n"
                )

            sp_ref = noswig.run_schematic_parity(pcb, run_hidden_fn=_fake_stderr_refusal)
            self.assertEqual(sp_ref["refusal_code"], "schematic_schema_mismatch")
            self.assertFalse(sp_ref["passed"])

            with mock.patch.object(kr, "run_hidden", side_effect=_fake_stderr_refusal):
                kr_ref = kr.drc(pcb, schematic_parity=True)
            self.assertEqual(kr_ref["refusal_code"], "schematic_schema_mismatch")
            self.assertFalse(kr_ref["schematic_parity"]["passed"])

            # No companion schematic path through kicad_roundtrip.drc(..., schematic_parity=True).
            os.remove(os.path.join(td, "mock.kicad_sch"))
            with mock.patch.object(kr, "run_hidden", side_effect=_fake_mismatch):
                no_sch_res = kr.drc(pcb, schematic_parity=True)
            self.assertEqual(no_sch_res["schematic_parity"]["status"], "no_schematic")
            self.assertTrue(no_sch_res["schematic_parity"]["passed"])

            # native_roundtrip_check.check_schematic_parity_roundtrip handles no_schematic and refused cleanly.
            no_sch_rt = nrc.check_schematic_parity_roundtrip(None, pcb, "", td, "mock")
            self.assertEqual(no_sch_rt["status"], "no_schematic")
            self.assertTrue(no_sch_rt["parity_ok"])

            with open(os.path.join(td, "mock.kicad_sch"), "w", encoding="utf-8") as f:
                f.write('(kicad_sch (version 20261031) (generator "eeschema"))\n')
            ref_rt = nrc.check_schematic_parity_roundtrip(None, pcb, "", td, "mock")
            self.assertEqual(ref_rt["status"], "refused")
            self.assertEqual(ref_rt["refusal_code"], "schematic_schema_mismatch")
            self.assertFalse(ref_rt["parity_ok"])

            # kicad_roundtrip.main("run", ..., "--schematic-parity") exercises schematic_parity forwarding.
            with open(os.path.join(td, "mock.kicad_sch"), "w", encoding="utf-8") as f:
                f.write('(kicad_sch (version 20260101) (generator "eeschema"))\n')
            with mock.patch.object(kr, "run", return_value={"schematic_parity": {"passed": False}}) as mock_run:
                buf = io.StringIO()
                with redirect_stdout(buf):
                    rc_run = kr.main(["kicad_roundtrip.py", "run", pcb, td, "router", "--schematic-parity"])
                self.assertEqual(rc_run, 1)
                self.assertTrue(mock_run.call_args.kwargs["schematic_parity"])

            # Exercise noswig.run_schematic_parity clean pass, nonzero error, and copy_companion_schematics False.
            def _fake_clean_parity(cmd, **_kwargs):
                out_idx = cmd.index("--output") + 1
                with open(cmd[out_idx], "w", encoding="utf-8") as out_f:
                    json.dump(
                        {
                            "coordinate_units": "mm",
                            "included_severities": ["error", "warning"],
                            "violations": [],
                            "unconnected_items": [],
                            "schematic_parity": [],
                        },
                        out_f,
                    )
                return subprocess.CompletedProcess(cmd, 0, "", "")

            clean_sp = noswig.run_schematic_parity(
                pcb, os.path.join(td, "sp_out.json"), run_hidden_fn=_fake_clean_parity
            )
            self.assertTrue(clean_sp["checked"])
            self.assertTrue(clean_sp["passed"])
            self.assertEqual(clean_sp["status"], "passed")

            def _fake_fail_cli(cmd, **_kwargs):
                return subprocess.CompletedProcess(cmd, 2, "", "boom")

            with self.assertRaises(RuntimeError):
                noswig.run_schematic_parity(pcb, run_hidden_fn=_fake_fail_cli)

            no_sch_pcb = os.path.join(td, "nosch.kicad_pcb")
            with open(no_sch_pcb, "w", encoding="utf-8") as f:
                f.write('(kicad_pcb (version 20260206) (generator "pcbnew"))\n')
            self.assertFalse(noswig.copy_companion_schematics(no_sch_pcb, os.path.join(td, "dst.kicad_pcb")))

            # Exercise native_roundtrip_check.check_schematic_parity_roundtrip mocked supported flow and missing CLI.
            with self.assertRaises(RuntimeError):
                nrc.check_schematic_parity_roundtrip(None, pcb, '(kicad_pcb (version 20260206))\n', td, "mock")

            with mock.patch.object(noswig, "run_schematic_parity", return_value=clean_sp):
                rt_mock = nrc.check_schematic_parity_roundtrip(
                    "kicad-cli", pcb, '(kicad_pcb (version 20260206) (generator "pcbnew"))\n', td, "mock"
                )
            self.assertTrue(rt_mock["checked"])
            self.assertTrue(rt_mock["parity_ok"])
            self.assertEqual(rt_mock["status"], "passed")

            # Exercise kicad_roundtrip.run(..., schematic_parity=True) wiring directly with stubs.
            out_run = os.path.join(td, "run_out")
            os.makedirs(out_run, exist_ok=True)
            stripped = os.path.join(out_run, "mock.kicad_pcb")
            dsn = os.path.join(out_run, "mock.dsn")
            ses = os.path.join(out_run, "mock.ses")
            with open(stripped, "w", encoding="utf-8") as f:
                f.write('(kicad_pcb (version 20260206) (generator "pcbnew"))\n')
            with open(dsn, "w", encoding="utf-8") as f:
                f.write("(pcb mock)\n")
            with open(ses, "w", encoding="utf-8") as f:
                f.write("(session mock)\n")
            fake_drc = {
                "violations": 0, "violation_types": {}, "signatures": [],
                "unconnected": 0, "unconnected_nets": {}, "report": os.path.join(out_run, "mock.drc.json"),
                "schematic_parity": clean_sp,
            }
            with mock.patch.object(kr, "prepare", return_value=(stripped, dsn)), \
                 mock.patch.object(kr, "project_rules", return_value=[]), \
                 mock.patch.object(kr, "run_tree", return_value=(0, "", "")), \
                 mock.patch.object(kr, "session_usable", return_value=True), \
                 mock.patch.object(kr, "import_ses", return_value=None), \
                 mock.patch.object(kr, "drc", return_value=fake_drc), \
                 mock.patch.object(kr, "scored", return_value=({"unconnected": 0}, {})), \
                 mock.patch.object(kr, "copper_stats", return_value={}), \
                 mock.patch.object(kr, "class_width_issues", return_value=[]), \
                 mock.patch.object(kr, "original_routing", return_value=None):
                run_res = kr.run(pcb, out_run, "router", [], schematic_parity=True)
            self.assertTrue(run_res["schematic_parity"]["passed"])


@unittest.skipUnless(_has_kicad_cli() and _find_demo_root() is not None, "KiCad 10.0.9 CLI and demos required")
class LiveKiCadSchematicParityTests(unittest.TestCase):
    def test_seeded_net_mismatch_and_20261031_refusal_live(self):
        demo_root = _find_demo_root()
        src_dir = os.path.join(demo_root, "pic_programmer")
        with tempfile.TemporaryDirectory() as td:
            work = os.path.join(td, "pic_programmer")
            shutil.copytree(src_dir, work)
            pcb = os.path.join(work, "pic_programmer.kicad_pcb")
            sch = os.path.join(work, "pic_programmer.kicad_sch")

            # Clean demo passes live kicad-cli --schematic-parity with zero issues.
            clean = kr.drc(pcb, schematic_parity=True)
            self.assertTrue(clean["schematic_parity"]["checked"])
            self.assertTrue(clean["schematic_parity"]["passed"])
            self.assertEqual(clean["schematic_parity"]["parity_violations"], 0)
            self.assertEqual(clean["schematic_parity"]["net_conflict_count"], 0)

            # Strict native_roundtrip_check auto-enables schematic parity when companion .kicad_sch exists.
            kcli = nrc.find_kicad_cli()
            rt_clean = nrc.check_board(pcb, kicad_cli=kcli, run_drc=True, strict=True)
            self.assertTrue(rt_clean["ok"])
            self.assertTrue(rt_clean["schematic_parity"]["active"])
            self.assertTrue(rt_clean["schematic_parity"]["checked"])
            self.assertTrue(rt_clean["schematic_parity"]["parity_ok"])

            # Seed a schematic-vs-PCB net mismatch on a footprint pad.
            with open(pcb, encoding="utf-8") as f:
                pcb_txt = f.read()
            fp_pos = pcb_txt.find("(footprint ")
            self.assertGreater(fp_pos, 0)
            nets = []
            for m in re.finditer(r'\(net\s+"([^"]+)"\)', pcb_txt[fp_pos:]):
                if m.group(1) and m.group(1) not in nets:
                    nets.append(m.group(1))
                if len(nets) >= 2:
                    break
            self.assertEqual(len(nets), 2)
            target = f'(net "{nets[0]}")'
            repl = f'(net "{nets[1]}")'
            idx = pcb_txt.find(target, fp_pos)
            self.assertGreater(idx, 0)
            with open(pcb, "w", encoding="utf-8", newline="") as f:
                f.write(pcb_txt[:idx] + repl + pcb_txt[idx + len(target):])

            mismatch = kr.drc(pcb, schematic_parity=True)
            self.assertTrue(mismatch["schematic_parity"]["checked"])
            self.assertFalse(mismatch["schematic_parity"]["passed"])
            self.assertGreaterEqual(mismatch["schematic_parity"]["net_conflict_count"], 1)
            self.assertIn("net_conflict", mismatch["schematic_parity"]["parity_types"])

            rt_mismatch = nrc.check_board(pcb, kicad_cli=kcli, run_drc=False, schematic_parity=True, strict=True)
            self.assertFalse(rt_mismatch["ok"])
            self.assertFalse(rt_mismatch["schematic_parity"]["parity_ok"])

            # Upgrade schematic header to KiCad 10.99 (20261031) -> named schematic_schema_mismatch refusal.
            with open(sch, encoding="utf-8") as f:
                sch_txt = f.read()
            with open(sch, "w", encoding="utf-8", newline="") as f:
                f.write(re.sub(r"\(version\s+\d+\)", "(version 20261031)", sch_txt, count=1))

            refused = kr.drc(pcb, schematic_parity=True)
            self.assertEqual(refused["refusal_code"], "schematic_schema_mismatch")
            self.assertEqual(refused["schematic_parity"]["refusal_code"], "schematic_schema_mismatch")
            self.assertFalse(refused["schematic_parity"]["passed"])

            rt_refused = nrc.check_board(pcb, kicad_cli=kcli, run_drc=False, schematic_parity=True, strict=True)
            self.assertFalse(rt_refused["ok"])
            self.assertEqual(rt_refused["schematic_parity"]["refusal_code"], "schematic_schema_mismatch")

    def test_installed_kicad_demos_with_companion_schematics_run_cleanly(self):
        demo_root = _find_demo_root()
        kcli = nrc.find_kicad_cli()
        # Representative KiCad 10.0.9 demos with companion root and hierarchical schematics.
        checked_demos = (
            "pic_programmer/pic_programmer",
            "stickhub/StickHub",
            "complex_hierarchy/complex_hierarchy",
            "ecc83/ecc83-pp",
        )
        rows = []
        for rel in checked_demos:
            pcb = os.path.join(demo_root, *rel.split("/")) + ".kicad_pcb"
            if not os.path.isfile(pcb):
                continue
            row = nrc.check_board(pcb, suite="demos", kicad_cli=kcli, run_drc=False, schematic_parity=True)
            rows.append(row)
            self.assertTrue(row["schematic_parity"]["checked"], rel)
            self.assertIsNone(row["schematic_parity"]["refusal_code"], rel)
            self.assertTrue(row["schematic_parity"]["parity_ok"], rel)
            self.assertEqual(row["schematic_parity"]["original"]["net_conflict_count"], 0, rel)
            self.assertTrue(row["schematic_parity"]["roundtrip_preserved"], rel)
        self.assertGreaterEqual(len(rows), 3)
        report = nrc.build_report(rows)
        self.assertEqual(report["summary"]["schematic_parity_checked"], len(rows))
        self.assertEqual(report["summary"]["schematic_parity_ok"], len(rows))
        self.assertEqual(report["summary"]["schematic_parity_refused"], 0)


if __name__ == "__main__":
    unittest.main()
