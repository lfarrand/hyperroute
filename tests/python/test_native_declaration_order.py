# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for Plan item 309: native declaration-order permutation, metrics, live routing, and gate."""
import hashlib
import json
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import determinism  # noqa: E402

NATIVE_FIXTURES = [
    ROOT / "tests" / "fixtures" / "native_order" / "kicad" / "native_order_cross.kicad_pcb",
    ROOT / "tests" / "fixtures" / "native_order" / "altium" / "native_order_cross.PcbDoc",
    ROOT / "tests" / "fixtures" / "native_order" / "allegro" / "native_order_cross.brd",
]
CROSS_FIXTURES = [
    ROOT / "tests" / "fixtures" / "cross_format" / "kicad" / "hr_crossfmt_4l.kicad_pcb",
    ROOT / "tests" / "fixtures" / "cross_format" / "altium" / "hr_crossfmt_4l.PcbDoc",
    ROOT / "tests" / "fixtures" / "cross_format" / "allegro" / "hr_crossfmt_4l.brd",
]


class NativePermuters(unittest.TestCase):
    def test_kicad_permute_distinct_and_keeps_net_zero(self):
        path = NATIVE_FIXTURES[0]
        raw = path.read_text(encoding="utf-8")
        groups, fp_pads = determinism.kicad_declaration_spans(raw)
        self.assertGreaterEqual(len(groups["net"]), 5)
        self.assertGreaterEqual(len(groups["footprint"]), 2)
        self.assertGreaterEqual(len(groups["segment"]), 2)
        self.assertGreaterEqual(len(groups["via"]), 2)
        self.assertTrue(any(len(p) >= 2 for p in fp_pads))
        outs = [determinism.permute_kicad_pcb(raw, s) for s in (0, 1, 2)]
        self.assertEqual(len(set(outs)), 3)
        self.assertEqual(outs[0], determinism.permute_kicad_pcb(raw, 0))
        for txt in outs:
            self.assertIn('(net 0 "")', txt)
        with self.assertRaises(ValueError):
            determinism.kicad_declaration_spans("(kicad_pcb (net 1 \"A\")")

    def test_altium_cfb_and_permute_binary_and_pipe_pads(self):
        for path in (NATIVE_FIXTURES[1], CROSS_FIXTURES[1]):
            raw = path.read_bytes()
            major, streams = determinism._read_cfb(raw)
            self.assertIn(major, (3, 4))
            self.assertIn("Nets6/Data", streams)
            rebuilt = determinism._write_cfb(streams, major_version=major)
            _, streams2 = determinism._read_cfb(rebuilt)
            self.assertEqual(streams, streams2)
            outs = [determinism.permute_altium_pcbdoc(raw, s) for s in (0, 1, 2)]
            self.assertEqual(len({hashlib.sha256(b).hexdigest() for b in outs}), 3)
            self.assertEqual(outs[0], determinism.permute_altium_pcbdoc(raw, 0))

        # Exercise pipe-format Pads6/Data and UniqueIDPrimitiveInformation/Data remapping.
        pipe_streams = {
            "Nets6/Data": determinism._join_pipe_records([b"|NAME=N0|\x00", b"|NAME=N1|\x00"]),
            "Components6/Data": determinism._join_pipe_records([b"|SOURCEDESIGNATOR=U1|\x00", b"|SOURCEDESIGNATOR=U2|\x00"]),
            "Pads6/Data": determinism._join_pipe_records([
                b"|NAME=1|NETINDEX=0|COMPONENT=0|\x00",
                b"|NAME=2|NETINDEX=1|COMPONENT=1|\x00",
            ]),
            "UniqueIDPrimitiveInformation/Data": determinism._join_pipe_records([
                b"|PRIMITIVEINDEX=0|PRIMITIVEOBJECTID=Pad|UNIQUEID=P0|\x00",
                b"|PRIMITIVEINDEX=1|PRIMITIVEOBJECTID=Pad|UNIQUEID=P1|\x00",
            ]),
        }
        pipe_cfb = determinism._write_cfb(pipe_streams)
        perm_pipe = determinism.permute_altium_pcbdoc(pipe_cfb, 1)
        _, p_streams = determinism._read_cfb(perm_pipe)
        self.assertEqual(len(determinism._split_pipe_records(p_streams["Pads6/Data"])), 2)
        self.assertEqual(len(determinism._split_pipe_records(p_streams["UniqueIDPrimitiveInformation/Data"])), 2)

        with self.assertRaises(ValueError):
            determinism._read_cfb(b"not-a-cfb-file")

    def test_allegro_permute_distinct_le_and_errors(self):
        for path in (NATIVE_FIXTURES[2], CROSS_FIXTURES[2]):
            raw = path.read_bytes()
            outs = [determinism.permute_allegro_brd(raw, s) for s in (0, 1, 2)]
            self.assertEqual(len({hashlib.sha256(b).hexdigest() for b in outs}), 3)
            self.assertEqual(outs[0], determinism.permute_allegro_brd(raw, 0))
            self.assertEqual(len(outs[0]), len(raw))

        with self.assertRaises(ValueError):
            determinism.permute_allegro_brd(b"short", 0)
        with self.assertRaises(ValueError):
            determinism.permute_allegro_brd(b"\x00" * 112, 0)

    def test_native_variance_metrics_and_require_identical(self):
        good = {
            "returncode": 0,
            "sha256": "abc123",
            "report": {
                "routing": {
                    "routed": True,
                    "verify_violations": 0,
                    "all_nets_connected": True,
                    "preserved_copper_ok": True,
                    "connections_routed": 9,
                    "vias": 2,
                    "track_mm": 101.5,
                    "expansions": 420,
                    "searches": 12,
                    "stopped_early": False,
                }
            },
        }
        m = determinism.native_variance_metrics(good)
        self.assertEqual(m["connections_routed"], 9)
        self.assertEqual(m["vias"], 2)
        self.assertEqual(m["track_mm"], 101.5)
        self.assertEqual(m["expansions"], 420)
        self.assertEqual(m["searches"], 12)

        bad_viol = json.loads(json.dumps(good))
        bad_viol["report"]["routing"]["verify_violations"] = 1
        with self.assertRaises(ValueError):
            determinism.native_variance_metrics(bad_viol)

        # Fake runner returning two different sessions fails under --require-identical.
        counter = {"n": 0}

        def fake_runner(cmd, timeout):
            counter["n"] += 1
            ses = cmd[cmd.index("--output") + 1]
            rep = cmd[cmd.index("--cross-format-report") + 1]
            Path(ses).write_text(f"(session s{counter['n']})\n", encoding="utf-8")
            Path(rep).write_text(json.dumps({
                "routing": {
                    "routed": True,
                    "verify_violations": 0,
                    "all_nets_connected": True,
                    "preserved_copper_ok": True,
                    "connections_routed": 9,
                    "vias": counter["n"],
                    "track_mm": 100.0 + counter["n"],
                    "expansions": 100,
                    "searches": 5,
                    "stopped_early": False,
                }
            }), encoding="utf-8")
            return 0, "", ""

        with tempfile.TemporaryDirectory() as td:
            out_dir = Path(td) / "out"
            rc = determinism.main([
                "--router", "fake",
                "--permutations", "2", "--seed", "0", "--require-identical",
                "--out-dir", str(out_dir),
                str(NATIVE_FIXTURES[0]),
            ], runner=fake_runner)
            self.assertEqual(rc, 1)
            res = json.loads((out_dir / "results.json").read_text(encoding="utf-8"))
            self.assertTrue(any("sha256 differs" in f for f in res["failures"]))

    def test_cli_board_keys_and_guards(self):
        keys = determinism._board_keys(NATIVE_FIXTURES)
        self.assertEqual(keys, [
            "native_order_cross_kicad",
            "native_order_cross_altium",
            "native_order_cross_allegro",
        ])
        with self.assertRaises(SystemExit):
            determinism.main(["--router", "r", "--require-identical", str(NATIVE_FIXTURES[0])])
        with self.assertRaises(SystemExit):
            determinism.main([
                "--router", "r", "--permutations", "2", "--out-dir", "x",
                "--json", "board.kicad_pcb", str(NATIVE_FIXTURES[0]),
            ])


class LiveNativeDeclarationOrder(unittest.TestCase):
    def test_three_declaration_orders_across_all_three_native_formats(self):
        router = os.environ.get("KR_ROUTER")
        if not router or not os.path.isfile(router):
            self.skipTest("KR_ROUTER not set")
        with tempfile.TemporaryDirectory() as td:
            out_dir = Path(td) / "sweep"
            summary = Path(td) / "summary.json"
            rc = determinism.main([
                "--router", router,
                "--permutations", "3",
                "--seed", "0",
                "--require-identical",
                "--threads", "4",
                "--out-dir", str(out_dir),
                "--json", str(summary),
                *(str(p) for p in NATIVE_FIXTURES),
                *(str(p) for p in CROSS_FIXTURES),
            ])
            self.assertEqual(rc, 0)
            data = json.loads(summary.read_text(encoding="utf-8"))
            self.assertEqual(data["failures"], [])
            self.assertEqual(len(data["rows"]), 6)
            for row in data["rows"]:
                with self.subTest(board=row["board"]):
                    self.assertEqual(len(row["runs"]), 3)
                    self.assertEqual(len({r["input_sha256"] for r in row["runs"]}), 3)
                    self.assertEqual(len({r["sha256"] for r in row["runs"]}), 1)
                    for metric in determinism.METRICS:
                        lo, hi = row["ranges"][metric]
                        self.assertEqual(lo, hi, f"{row['board']} {metric} varied: {lo}..{hi}")


class WeeklyDeterminismWorkflow(unittest.TestCase):
    def test_determinism_gate_workflow_shape(self):
        wf = ROOT / ".github" / "workflows" / "determinism-gate.yml"
        self.assertTrue(wf.is_file())
        text = wf.read_text(encoding="utf-8")
        self.assertIn("schedule:", text)
        self.assertIn("cron:", text)
        self.assertIn("workflow_dispatch:", text)
        self.assertIn("pull_request:", text)
        self.assertIn("tools/determinism.py", text)
        self.assertIn("--permutations 3", text)
        self.assertIn("--require-identical", text)
        self.assertIn(".kicad_pcb", text)
        self.assertIn(".PcbDoc", text)
        self.assertIn(".brd", text)
        self.assertIn("actions/upload-artifact@", text)


if __name__ == "__main__":
    unittest.main()
