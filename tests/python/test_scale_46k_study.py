# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 294. Exercise the scaling study without a router or KiCad installation."""
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import scale_46k_study as study

RECORD = ROOT / "bench/sweeps/2026-12-30_item294-video-scaling-46k-ub4/results.json"


def phase(name, seconds, expansions):
    return dict(phase=name, seconds=seconds, expansions=expansions, searches=1,
                coarse_expansions=0, memory={"peak_working_set_bytes": 2**20})


class Fits(unittest.TestCase):
    def test_exact_powers_and_zero_samples(self):
        for power in (1, 1.5, 2):
            fit = study.power_law([(n, 7 * n ** power) for n in study.SCALES] + [(64, 0)])
            self.assertEqual(fit["n"], 6)
            self.assertAlmostEqual(fit["alpha"], power)
            self.assertAlmostEqual(fit["C"], 7)
            self.assertAlmostEqual(fit["r2"], 1)
        self.assertIsNone(study.power_law([(1, 0), (2, 42)]))
        self.assertIsNone(study.power_law([(1, 2), (2, 2)])["r2"])
        self.assertAlmostEqual(study.power_law([(1, 1), (2, 2), (4, 2)])["r2"], .75)

    def test_via_trace_totals(self):
        attempt = dict(mode="return_pair", outcome="no_path", net="a", old_vias=2, new_vias=2,
                       expansions=11, coarse_expansions=2, searches=1)
        source = phase("via pair removal", .5, 33)
        source["via_attempts"] = [attempt, dict(attempt, net="b"), dict(attempt, outcome="cap_hit")]
        profile = study.phase_profile(source)
        self.assertNotIn("via_attempts", profile)
        self.assertEqual(profile["expansions"], 33)
        self.assertEqual([a["attempts"] for a in profile["via_attempt_totals"]], [1, 2])
        self.assertEqual([a["expansions"] for a in profile["via_attempt_totals"]], [11, 22])

    def test_rank_like_for_like(self):
        rows = []
        for n in study.SCALES:
            runs = []
            for threads, coefficient in ((4, 1), (4, 3), (1, 1)):
                phases = [phase("setup", n, n**2),
                          phase("negotiate 1", coefficient * n**1.5, n),
                          phase("negotiate 2", coefficient * n**1.5, n)]
                if n >= 16:
                    phases.append(phase("optional", n**4, 0))
                runs.append(dict(threads=threads, phases=phases, seconds=n, expansions=n,
                                 peak_rss_mib=n))
            rows.append(dict(scale=n, connections=n, runs=runs))
        fits = study.growth(rows, 4)
        self.assertEqual(fits["fastest"]["seconds"], "negotiate")
        self.assertEqual(fits["fastest"]["expansions"], "setup")
        self.assertIsNone(fits["fastest"]["coarse_expansions"])
        self.assertEqual(fits["phases"]["optional"]["seconds"]["n"], 2)
        self.assertAlmostEqual(fits["phases"]["negotiate"]["seconds"]["C"], 4)
        self.assertAlmostEqual(study.growth(rows, 1)["phases"]["negotiate"]["seconds"]["C"], 2)


class Determinism(unittest.TestCase):
    def setUp(self):
        self.runs = [dict(threads=t, ses_sha256="a" * 64, expansions=20, routed=1, open=2, vias=3,
                          searches=4, commit="test")
                     for t in (4, 4, 1)]

    def test_repeat_and_parity_mismatch(self):
        for index, reason in ((1, "repeat"), (2, "1t != Nt")):
            with self.subTest(index=index):
                runs = self.runs.copy()
                runs[index] = dict(runs[index], ses_sha256="b" * 64)
                with self.assertRaisesRegex(ValueError, reason):
                    study.check_runs(runs, 4)
        self.runs[2]["expansions"] += 1
        with self.assertRaisesRegex(ValueError, "expansions"):
            study.check_runs(self.runs, 4)

    def test_incomplete_invalid_and_duplicate(self):
        self.assertEqual(study.check_runs(self.runs[:1], 4), dict(repeat=None, parity=None))
        self.assertEqual(study.check_runs(self.runs[:2], 4), dict(repeat=True, parity=None))
        with self.assertRaisesRegex(ValueError, "serial"):
            study.check_runs(self.runs[:2] * 2, 4)
        for run in self.runs:
            run["ses_sha256"] = ""
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            study.check_runs(self.runs, 4)


class Harness(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.work = self.root / "study"
        self.router = self.root / "router"
        self.router.write_bytes(b"binary")

    def test_cli(self):
        def export_or_estimate(cmd, **kwargs):
            if "--estimate" in cmd:
                dsn = Path(cmd[cmd.index("--input") + 1])
                n = 1 if dsn.stem == "video" else int(dsn.stem[6:-1])
                Path(cmd[-1]).write_text(json.dumps(dict(connections=1458*n, grid_um=100, cells=10)))
            else:
                self.assertEqual(kwargs["env"]["KR_NO_SWIG"], "0")
                name = Path(cmd[-2]).stem
                (self.work / (name + ".dsn")).write_bytes(b'(host_version "10.0.9")')

        def measure(cmd, folder):
            self.assertIn("--hole-clearance-um", cmd)
            n = int(folder.name.split("x")[0])
            Path(cmd[cmd.index("--output") + 1]).write_bytes(b"session")
            data = dict(connections=1458*n, connections_routed=1400*n, stopped_early=False,
                        expansions=10*n, searches=n, commit="test", verifier_violations=[], seconds=n, workers=1,
                        copper_audit={"vias": 2}, phases=[phase("setup", n, 10*n)])
            Path(cmd[cmd.index("--report") + 1]).write_text(json.dumps(data))
            return 2**21

        original = study.tiled_video.LAYOUTS
        with mock.patch.object(study.tiled_video, "generate") as generate, \
                mock.patch.object(study.kr, "run_hidden", side_effect=export_or_estimate), \
                mock.patch.object(study.kr, "project_rules", return_value=["--hole-clearance-um", "0"]), \
                mock.patch.object(study, "measure", side_effect=measure), redirect_stdout(io.StringIO()):
            generate.side_effect = lambda *_: self.assertEqual(study.tiled_video.LAYOUTS[32], (4, 8))
            study.main(["--work", str(self.work), "--video", str(self.root),
                        "--router", str(self.router), "--threads", "4"])
        self.assertIs(study.tiled_video.LAYOUTS, original)
        result = json.loads((self.work / "results.json").read_bytes())
        self.assertEqual(len(result["rows"]), 6)
        for row in result["rows"]:
            self.assertEqual(row["checks"], dict(repeat=True, parity=True))
            self.assertEqual(row["runs"][0]["peak_rss_mib"], 2)
            self.assertEqual(row["runs"][0]["open"], 58 * row["scale"])

    def test_refusals(self):
        with self.assertRaisesRegex(ValueError, "threads"):
            study.sweep(self.router, self.root, [], 1, None, "")
        row = dict(scale=1, dsn="video.dsn", connections=1458, rules=[], runs=[])
        with mock.patch.object(study.kr, "run_hidden"), mock.patch.object(study.tiled_video, "generate"):
            (self.root / "video.dsn").write_bytes(b'(host_version "noswig")')
            with self.assertRaisesRegex(ValueError, "pcbnew"):
                study.prepare(self.root, self.root)
            (self.root / "1x.estimate.json").write_text('{"connections": 1457}')
            with self.assertRaisesRegex(ValueError, "count"):
                study.dimensions(self.router, self.root, row, 4)

        def stopped(cmd, folder):
            (folder / "route.json").write_text('{"stopped_early":true}')
            return 10

        with mock.patch.object(study, "measure", side_effect=stopped):
            with self.assertRaisesRegex(ValueError, "incomplete"):
                study.route(self.router, self.root, row, 4)

    def test_linux_time(self):
        def fake_time(cmd, **kwargs):
            self.assertIn("%M", cmd)
            Path(cmd[cmd.index("-o") + 1]).write_text("345")
            return subprocess.CompletedProcess(cmd, int(cmd[-1]))

        with mock.patch.object(sys, "platform", "linux"), \
                mock.patch.object(subprocess, "run", side_effect=fake_time):
            self.assertEqual(study.measure(["router", "2"], self.root), 345 * 1024)
            with self.assertRaises(subprocess.CalledProcessError):
                study.measure(["router", "1"], self.root)

    def test_windows_peak_read_before_handle_closes(self):
        child = mock.Mock()
        child.wait.return_value = 0
        with mock.patch.object(sys, "platform", "win32"), \
                mock.patch.object(study.kr, "windows_job_process") as job, \
                mock.patch("local_circuit_runtime._peak", return_value=12345) as peak:
            job.return_value.__enter__.return_value = (child, None)
            self.assertEqual(study.measure(["router"], self.root), 12345)
            peak.assert_called_once_with(child)


class RecordedStudy(unittest.TestCase):
    def test_ub4(self):
        record = json.loads(RECORD.read_bytes())
        self.assertEqual(record["label"], study.LABEL)
        self.assertEqual(record["threads"], 4)
        rows = record["rows"]
        self.assertEqual([r["scale"] for r in rows], list(study.SCALES))
        self.assertEqual(len({r["dsn_sha256"] for r in rows}), 6)
        for row in rows:
            self.assertEqual(row["connections"], 1458 * row["scale"])
            self.assertRegex(row["dsn_sha256"], r"^[0-9a-f]{64}$")
            self.assertTrue(row["kicad"].startswith("10.0.9-"))
            self.assertEqual(row["checks"], study.check_runs(row["runs"], 4))
            self.assertEqual(row["checks"], dict(repeat=True, parity=True))
            for run in row["runs"]:
                self.assertEqual(run["commit"], "2829a362f608ff4308aba81e9cd347aa33ee9af8")
                self.assertEqual(run["routed"] + run["open"], row["connections"])
                self.assertGreaterEqual(run["open"], 0)
                self.assertEqual(run["workers"], run["threads"])
                for key in ("routed", "expansions", "searches", "vias", "seconds", "peak_rss_mib"):
                    self.assertGreater(run[key], 0)
                self.assertEqual(sum(p["expansions"] for p in run["phases"]), run["expansions"])
                for phase_row in run["phases"]:
                    self.assertLessEqual(phase_row["memory"]["peak_working_set_bytes"],
                                         run["peak_rss_mib"] * 2**20)
        for threads in (1, 4):
            fits = record["fits"][str(threads)]
            recomputed = study.growth(rows, threads)
            self.assertEqual(fits["fastest"], recomputed["fastest"])
            self.assertEqual(fits["scales"], list(study.SCALES))
            self.assertEqual(fits["phases"].keys(), recomputed["phases"].keys())
            for name, metrics in recomputed["phases"].items():
                for key, fit in metrics.items():
                    actual = fits["phases"][name][key]
                    if fit is None:
                        self.assertIsNone(actual)
                    else:
                        self.assertEqual(actual["n"], fit["n"])
                        self.assertAlmostEqual(actual["alpha"], fit["alpha"])
                        if fit["r2"] is not None:
                            self.assertAlmostEqual(actual["r2"], fit["r2"])


if __name__ == "__main__":
    unittest.main()
