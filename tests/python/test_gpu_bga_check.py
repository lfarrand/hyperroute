# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks for the synthetic GPU2 board comparison."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from experiments.gpu_bga import check


def board(nets):
    pads = []
    for i, name in enumerate([*nets, ""]):
        net = f'(net "{name}")' if name else ""
        pads.append(f'(pad "{i}" smd circle (at {i} 0) (size 0.4 0.4) (layers "F.Cu") {net})')
    return ('(kicad_pcb (version 20260206) (layers (0 "F.Cu" signal) (2 "B.Cu" signal))'
            '(footprint "BGA" (layer "F.Cu") (at 1 1) (property "Reference" "U1")'
            + "".join(pads) + '))')


class BoardCheck(unittest.TestCase):
    def compare(self, after, layers=2):
        with tempfile.TemporaryDirectory() as directory:
            stem = Path(directory) / f"synthetic-{layers}"
            Path(f"{stem}-before.kicad_pcb").write_text(board("AABB"), encoding="utf-8")
            Path(f"{stem}-after.kicad_pcb").write_text(board(after), encoding="utf-8")
            # Both reports have no DRC errors. The complete before count is independent of the list.
            report = dict(violations=0, violation_types={}, signatures=[], unconnected=0)
            with patch.object(check, "drc", side_effect=[dict(report, unconnected=1), report]), \
                    patch.object(check, "unconnected_count", side_effect=[2, 0]) as count, \
                    contextlib.redirect_stdout(io.StringIO()):
                check.check_board(directory, "10.0.9", layers, "", 2)
                self.assertEqual([c.kwargs for c in count.call_args_list], [{"off_board": False}] * 2)

    def test_same_pads_with_unused_pad_and_truncated_list(self):
        with patch.object(check, "use_no_swig", return_value=True), \
                patch.object(check, "_pcbnew", side_effect=AssertionError("unexpected SWIG import")):
            self.compare("AABB")

    def test_accepts_matching_module_version(self):
        with patch.object(check, "use_no_swig", return_value=False), patch.object(check, "_pcbnew") as module:
            module.return_value.GetBuildVersion.return_value = "10.0.9"
            self.compare("AABB")
            module.return_value.GetBuildVersion.assert_called_once_with()

    def test_accepts_ubuntu_package_suffix(self):
        with patch.object(check, "use_no_swig", return_value=False), patch.object(check, "_pcbnew") as module:
            module.return_value.GetBuildVersion.return_value = "10.0.9-10.0.9~ubuntu24.04.1"
            self.compare("AABB")

    def test_screen_checks_all_three_boards(self):
        with patch.object(check, "run_hidden") as run, patch.object(check, "check_board") as inspect:
            run.return_value.stdout = "10.0.9\n"
            check.main("screen", "boards")
            self.assertEqual([c.args[2:] for c in inspect.call_args_list],
                             [(8, "", 300), (16, "", 300), (16, "-carrier", 5000)])

    def test_rejects_wrong_board_despite_zero_opens(self):
        with patch.object(check, "use_no_swig", return_value=True):
            for after, layers in (("AA", 2), ("AAAB", 2), ("ABAB", 2), ("AABB", 4)):
                with self.subTest(after=after, layers=layers), self.assertRaisesRegex(SystemExit, "pads|layers"):
                    self.compare(after, layers)

    def test_rejects_wrong_module_version(self):
        with patch.object(check, "use_no_swig", return_value=False), patch.object(check, "_pcbnew") as module:
            module.return_value.GetBuildVersion.return_value = "10.0.8"
            with self.assertRaisesRegex(SystemExit, "pcbnew.*10.0.8"):
                self.compare("AABB")


if __name__ == "__main__":
    unittest.main()
