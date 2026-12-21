# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercise the CLI without routing or measuring elapsed time."""
from contextlib import redirect_stdout
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import fit_estimate as model
from kicad_roundtrip import run_hidden


def synthetic_dsn(nx, ny, layers, connections):
    """Match the recorded grid at 100 um pitch and one tree with N+1 terminals."""
    width, height = (nx - 5) * 100, (ny - 5) * 100
    stack = " ".join(f"(layer L{i} (type signal))" for i in range(layers))
    parts = " ".join(f"(place P{i} {500 + i % 100 * 100} {500 + i // 100 * 100} front 0)"
                     for i in range(connections + 1))
    pins = " ".join(f"P{i}-1" for i in range(connections + 1))
    return f"""(pcb test.dsn (resolution um 1) (unit um)
      (structure {stack} (boundary (path pcb 0 0 0 {width} 0 {width} {height} 0 {height} 0 0))
        (rule (width 100) (clearance 100)))
      (placement (component TP {parts}))
      (library (image TP (pin pad 1 0 0)) (padstack pad (shape (circle L0 60))))
      (network (net N (pins {pins}))))"""


class OfflineEstimate(unittest.TestCase):
    def test_license_headers(self):
        for source in (Path(__file__), Path(model.__file__)):
            with self.subTest(source=source.name):
                self.assertIn("# SPDX-License-Identifier: AGPL-3.0-or-later",
                              source.read_text(encoding="utf-8").splitlines()[:2])

    def test_archived_ranges(self):
        training, previous = model.samples()
        self.assertEqual(model.FIT[:2], ("0034", "0027"))
        self.assertEqual(model.PREVIOUS[:2], ("0033", "0026"))
        fixed = model.fit(training.values())
        self.assertEqual(fixed, (1.50943151, 0.50142740, -3.31064096, 0.04825024))
        self.assertEqual(training["tigard"][3], 311)  # KiCad counts 290.
        self.assertEqual(model.misses(training, lambda _: fixed), [
            ("fb_t2q_fresh", 0.63, 18.14, 18.17),
        ])
        self.assertEqual(model.misses(previous, lambda _: fixed), [
            ("multichannel_mixer-unrouted", 1.01, 29.25, 0.98),
            ("fb_t2q_fresh", 0.63, 18.14, 22.06),
            ("fb_t2q_pairs", 0.63, 18.14, 19.78),
        ])

    def test_family_exclusion(self):
        training, previous = model.samples()
        folds = model.family_fits(training)
        self.assertEqual(len(folds), 26)
        bus = {"fb_t2q_fresh", "fb_t2q_human", "fb_t2q_pairs", "fb_t2q_pairs2"}
        self.assertEqual(folds["fb_t2q"], model.fit([v for k, v in training.items() if k not in bus]))

        def held_out(name):
            return folds[model.family(name)]

        expected = bus | {"multichannel_mixer-unrouted", "tigard"}
        for rows in (training, previous):
            outside = model.misses(rows, held_out)
            self.assertEqual({row[0] for row in outside}, expected)
            for name, lo, hi, _ in outside:
                if name in bus:
                    self.assertEqual((lo, hi), (0.65, 8.23))

    def test_reject_incompatible_sources(self):
        with self.assertRaisesRegex(ValueError, "commit"):
            model.records((model.PREVIOUS[0], *model.FIT[1:]))
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            model.by_board([{"board": "a"}, {"board": "a"}])
        with self.assertRaisesRegex(ValueError, "shared DSN"):
            model.check_families({"fb_t2q_fresh": "same", "tigard": "same"})

    def test_report_output(self):
        buf = io.StringIO()
        with redirect_stdout(buf):
            model.report()
        text = buf.getvalue()
        self.assertIn("Fit: pc/0034, krt-boards/0027. Previous: pc/0033, krt-boards/0026.", text)
        self.assertIn("Fixed fit, current: 28/29", text)
        self.assertIn("Fixed fit, previous: 26/29", text)
        self.assertIn("Leave one family out, current: 23/29", text)
        self.assertIn("Leave one family out, previous: 23/29", text)
        self.assertIn("multichannel_mixer-unrouted:", text)
        self.assertIn("tigard:", text)

    def test_samples_rejects_mismatched_inputs(self):
        training, hashes = model.checked_records(model.FIT)
        bad_hashes = dict(hashes)
        bad_hashes["tigard"] = "0" * 64
        with mock.patch.object(model, "checked_records", side_effect=[(training, hashes), (training, bad_hashes)]):
            with self.assertRaisesRegex(ValueError, "different inputs"):
                model.samples()


class Estimate(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.board = Path(temp.name) / "in.dsn"

    def cli(self, *args, code=0):
        result = run_hidden([os.environ["KR_ROUTER"], *map(str, args)], cwd=self.board.parent,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertEqual(result.returncode, code, result.stderr)
        self.assertEqual(list(self.board.parent.iterdir()), [self.board])
        return result.stdout

    def test_printed_intervals(self):
        training = model.records(model.FIT)
        previous = model.records(model.PREVIOUS)
        fit = model.fit(training.values())
        hits = [0, 0]
        for name, row in training.items():
            with self.subTest(board=name):
                nx, ny, layers, n, _ = row
                self.assertEqual(row[:-1], previous[name][:-1])
                self.board.write_text(synthetic_dsn(nx, ny, layers, n), encoding="utf-8")
                out = self.cli("--input", self.board, "--grid-um", "100", "--estimate")
                self.assertIn(f"Grid cells: {nx * ny * layers}\nCopper layers: {layers}\nConnections: {n}\n", out)
                # The synthetic tree uses one worker, even for a board with many connections.
                mib = (nx * ny * (46 * layers + 12) + 1048575) // 1048576
                self.assertIn(f"Estimated peak RAM: {mib} MiB", out)
                self.assertIn("pc/0034, krt-boards/0027", out)
                lo, hi = model.interval(fit, row)
                self.assertIn(f"Estimated time: {lo:.2f} to {hi:.2f} s", out)
                for i, record in enumerate((row, previous[name])):
                    hits[i] += lo <= record[-1] <= hi
        self.assertGreaterEqual(min(hits), 26)

    def test_rules_and_errors(self):
        data = synthetic_dsn(205, 105, 2, 1)
        self.board.write_text(data, encoding="utf-8")
        args = ["--estimate", "--input", self.board]
        out = self.cli(*args, "--skip-net", "N", "--net-width-um", "N=125")
        self.assertIn("Connections: 0\n", out)
        self.assertEqual(self.board.read_text(encoding="utf-8"), data)
        self.cli("--estimate", code=64)
        self.cli(*args, "--estimate", code=64)
        self.cli(*args, "--output", "out.ses", code=64)
        self.cli("--report", "out.json", *args, code=64)
        self.cli("--input", self.board, "--output", "--estimate", code=64)
        self.cli(*args, "--live", code=64)
        self.cli(*args, "--input", self.board, code=64)
        self.board.write_text("(pcb empty (structure (layer F.Cu (type signal))))", encoding="utf-8")
        self.cli(*args, code=1)
        self.board.write_text("(pcb broken", encoding="utf-8")
        self.cli(*args, code=1)


if __name__ == "__main__":
    unittest.main()
