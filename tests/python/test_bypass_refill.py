#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests of tools/bypass_refill.py. KiCad and the router are replaced."""
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import bypass_refill as tool  # noqa: E402


def loop(passed, name="u1_c1"):
    return {"name": name, "ic_supply_pin": "U1:1", "passed": passed, "reason": "OK" if passed else "too long"}


def _raw_drc(signatures=()):
    viols = []
    for idx, sig in enumerate(signatures):
        kind, _, tag = sig.partition("|")
        kind = kind or "clearance"
        tag = tag or sig
        viols.append({
            "type": kind,
            "severity": "error",
            "items": [{"description": f"Track [{tag}] on F.Cu", "uuid": f"u-{tag}-{idx}",
                       "pos": {"x": float(idx) if not tag.isalpha() else float(ord(tag[0])), "y": 1.0}}],
        })
    return {
        "kicad_version": "10.0.9",
        "coordinate_units": "mm",
        "included_severities": ["error", "warning"],
        "violations": viols,
        "unconnected_items": [],
    }


def board(*loops, signatures=(), nets=None, cut=False, physical_report=None):
    raw = _raw_drc(signatures) if physical_report is None else physical_report
    return {"physical_report": raw, "signatures": list(signatures),
            "open": nets or {}, "open_cut": cut, "loops": list(loops)}


class Choose(unittest.TestCase):
    def reason(self, control, trial, marked=(0,)):
        use_trial, reason = tool.choose(control, trial, list(marked))
        self.assertFalse(use_trial)
        return reason

    def test_a_recovered_loop_keeps_the_trial(self):
        control = board(loop(False), signatures=["a", "b"], nets={"GND": 2})
        trial = board(loop(True), signatures=["b"], nets={"GND": 2})
        self.assertEqual(tool.choose(control, trial, [0]), (True, ""))

    def test_each_regression_keeps_the_control(self):
        missed, passed = loop(False), loop(True)
        self.assertIn("meets the limit", self.reason(board(passed), board(passed)))
        # A loop without the mark gives no reason to change the board.
        self.assertIn("meets the limit", self.reason(board(passed, missed), board(passed, passed)))
        self.assertIn("adds 1 violation", self.reason(board(missed), board(passed, signatures=["a"])))
        self.assertIn("incomplete", self.reason(board(missed), board(passed, signatures=["clearance|x"] * 499)))
        self.assertIn("cut the list", self.reason(board(missed), board(passed, cut=True)))
        self.assertIn("net GND", self.reason(board(missed, nets={"GND": 1}), board(passed, nets={"GND": 2})))
        self.assertIn("breaks loop U1:1",
                      self.reason(board(missed, loop(True, "")), board(passed, loop(False, ""))))
        self.assertIn("No marked loop", self.reason(board(missed), board(missed)))


class Main(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dir = Path(temp.name)
        self.path("control.kicad_pcb").write_bytes(b"control\r\n")
        self.path("trial.kicad_pcb").write_bytes(b"trial\n")
        self.plan(True)
        self.drc_code, self.drc, self.audit = 0, _raw_drc(), True
        self.trial_passes = True

    def path(self, name):
        return self.dir / name

    def plan(self, marked):
        self.path("plan.json").write_text(json.dumps(
            {"decoupling_loops": [{"reserve_before_routing": marked}]}), encoding="utf-8")

    def fake_run(self, cmd, **_):
        if cmd[0] == "kicad-cli":
            self.assertIn("--refill-zones", cmd)
            self.assertIn("--save-board", cmd)
            self.assertNotIn(self.dir, Path(cmd[-1]).parents)  # The tool must not refill the input.
            if self.drc is not None:
                Path(cmd[cmd.index("--output") + 1]).write_text(json.dumps(self.drc), encoding="utf-8")
            return SimpleNamespace(returncode=self.drc_code, stderr="bad board")
        passed = self.trial_passes and "trial" in cmd[cmd.index("--pcb-in") + 1]
        out = Path(cmd[cmd.index("--audit-json") + 1])
        if self.audit:
            out.write_text(json.dumps({"sense_tap_audit": {"decoupling_loops": [loop(passed)]}}), encoding="utf-8")
        elif self.audit is None:
            out.write_text("{}", encoding="utf-8")
        return SimpleNamespace(returncode=3, stderr="bad audit")

    def main(self, *extra, output="out.kicad_pcb"):
        args = [f"--{k}={self.path(v)}" for k, v in (("control", "control.kicad_pcb"), ("trial", "trial.kicad_pcb"),
                                                     ("plan", "plan.json"), ("output", output))]
        text = io.StringIO()
        with patch.object(tool.rt, "run_hidden", self.fake_run), contextlib.redirect_stdout(text), \
                contextlib.redirect_stderr(text):
            self.assertEqual(tool.main([*args, "--router=hyperroute", *extra]), 0)
        return text.getvalue()

    def test_the_output_is_a_byte_copy(self):
        self.assertEqual(self.main(f"--report={self.path('r.json')}"), "kept trial\n")
        self.assertEqual(self.path("out.kicad_pcb").read_bytes(), b"trial\n")
        self.assertEqual(json.loads(self.path("r.json").read_text(encoding="utf-8"))["kept"], "trial")
        self.trial_passes = False
        self.assertTrue(self.main().startswith("kept control. No marked loop"))
        self.assertEqual(self.path("out.kicad_pcb").read_bytes(), b"control\r\n")

    def test_a_failed_check_stops_the_tool(self):
        self.drc_code = 1
        with self.assertRaisesRegex(SystemExit, "kicad-cli drc failed"):
            self.main()
        self.drc_code, self.drc = 0, None
        with self.assertRaisesRegex(SystemExit, "kicad-cli drc failed"):
            self.main()
        self.drc, self.audit = {}, False
        with self.assertRaisesRegex(SystemExit, "loop audit failed"):
            self.main()
        self.audit = None
        with self.assertRaisesRegex(SystemExit, "no decoupling loop"):
            self.main()
        self.assertFalse(self.path("out.kicad_pcb").exists())

    def test_bad_arguments(self):
        for output in ("control.kicad_pcb", "trial.kicad_pcb", "plan.json"):
            with self.assertRaises(SystemExit):
                self.main(output=output)
        with self.assertRaises(SystemExit):
            self.main(f"--report={self.path('out.kicad_pcb')}")
        self.plan(False)
        with self.assertRaises(SystemExit):
            self.main()
        self.assertEqual(self.path("control.kicad_pcb").read_bytes(), b"control\r\n")


if __name__ == "__main__":
    unittest.main()
