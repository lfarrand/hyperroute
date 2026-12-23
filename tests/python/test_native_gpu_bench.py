# SPDX-License-Identifier: AGPL-3.0-or-later
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

source = Path(__file__).resolve().parents[2] / "experiments/native_gpu/bench.py"
spec = importlib.util.spec_from_file_location("native_gpu_bench", source)
bench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bench)


class NativeScreen(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.router = root / "hyperroute"
        self.router.write_bytes(b"router")
        ext = ".dll" if os.name == "nt" else ".so"
        (root / ("hr_gpu_hip" + ext)).write_bytes(b"module")
        self.inputs = root / "inputs"
        dsns = self.inputs / "ab/dsns"
        dsns.mkdir(parents=True)
        boards = {}
        for name in ("one", "two"):
            path = dsns / (name + ".dsn")
            path.write_text(name)
            boards[name] = {"dsn_sha256": bench.digest(path), "project_rules": []}
        (self.inputs / "input-manifest.json").write_text(json.dumps({"boards": boards}))
        self.out = root / "out"

    @staticmethod
    def route(args, env, **kwargs):
        Path(args[args.index("--output") + 1]).write_bytes(b"copper\n")
        Path(args[args.index("--report") + 1]).write_text(json.dumps({
            "connections": 5, "connections_routed": 4, "expansions": 12, "searches": 6,
            "large_pages": {"status": "unsupported"},
        }))
        output = "native GPU prices 0 batches, 0 consumed"
        if env["HR_GPU_ENGINE"] == "hip":
            variant = env.get("HR_GPU_VARIANT", "hip-staged")
            output = f"HyperRoute GPU hip on test device (variant {variant})\nnative GPU prices 2 batches, 12 consumed"
        return subprocess.CompletedProcess(args, 2, stderr=output)

    def screen(self, *extra, route=None, boards=("one", "two")):
        args = ["bench.py", str(self.router), str(self.inputs), str(self.out), "hip", *boards, *extra]
        with patch.object(sys, "argv", args), patch.object(subprocess, "run", side_effect=route or self.route) as run:
            with contextlib.redirect_stdout(io.StringIO()):
                bench.main()
            return run.call_count

    def test_resume_revalidates_saved_routes_and_preserves_order(self):
        self.assertEqual(self.screen(), 12)
        journal = self.out / "runs.jsonl"
        rows = journal.read_bytes().splitlines(keepends=True)
        journal.write_bytes(b"".join(rows[:-1]) + rows[-1][:16])
        self.assertEqual(self.screen("--resume"), 1)
        self.assertEqual(journal.read_bytes().splitlines(keepends=True)[:-1], rows[:-1])
        self.assertEqual(self.screen("--resume"), 0)
        with self.assertRaisesRegex(ValueError, "settings differ"):
            self.screen("--resume", boards=("two", "one"))
        (self.out / "one-1-cpu.ses").write_bytes(b"different copper\n")
        with self.assertRaisesRegex(ValueError, "Inconsistent completed trial"):
            self.screen("--resume")

    def test_saved_device_diagnostics_are_bound_to_each_trial(self):
        self.assertEqual(self.screen("--save-stderr", boards=("one",)), 6)
        rows = list(map(json.loads, (self.out / "runs.jsonl").read_bytes().splitlines()))
        for row in rows:
            log = self.out / f"one-{row['round']}-{row['mode']}.stderr"
            self.assertEqual(bench.digest(log), row["stderr_sha256"])
            self.assertEqual("on test device" in log.read_text(), row["mode"] == "hip")
        self.assertEqual(self.screen("--resume", "--save-stderr", boards=("one",)), 0)
        log.write_text("changed")
        with self.assertRaisesRegex(ValueError, "device diagnostic differs"):
            self.screen("--resume", "--save-stderr", boards=("one",))

    def test_mapped_experiment_rotates_all_three_arms(self):
        self.assertEqual(self.screen("--compare-hip-memory", boards=("one",)), 9)
        rows = list(map(json.loads, (self.out / "runs.jsonl").read_text().splitlines()))
        self.assertEqual([r["mode"] for r in rows],
                         ["hip", "hip-mapped", "cpu", "hip-mapped", "cpu", "hip", "cpu", "hip", "hip-mapped"])
        with self.assertRaisesRegex(ValueError, "settings differ"):
            self.screen("--resume", boards=("one",))

    def test_mapped_experiment_rejects_a_module_that_ran_a_different_variant(self):
        def ignores_the_request(args, env, **kwargs):
            return self.route(args, {k: v for k, v in env.items() if k != "HR_GPU_VARIANT"}, **kwargs)

        with self.assertRaisesRegex(ValueError, "unexpected variant for one/hip-mapped"):
            self.screen("--compare-hip-memory", route=ignores_the_request, boards=("one",))

    def test_other_screens_leave_the_variant_to_the_module(self):
        requested = []

        def route(args, env, **kwargs):
            requested.append(env.get("HR_GPU_VARIANT"))
            return self.route(args, env, **kwargs)

        self.assertEqual(self.screen(route=route, boards=("one",)), 6)
        self.assertEqual(set(requested), {None})

    def test_deferred_screen_records_both_activation_outcomes(self):
        def route(args, env, **kwargs):
            run = self.route(args, env, **kwargs)
            if env.get("HR_GPU_DEFER_INIT") == "1":
                if Path(args[args.index("--input") + 1]).stem == "one":
                    run.stderr = "native GPU prices 0 batches, 0 consumed"
                run.stderr = "native GPU activation deferred to 10000000 fine expansions\n" + run.stderr
            return run

        self.assertEqual(self.screen("--compare-deferred", route=route), 18)
        rows = list(map(json.loads, (self.out / "runs.jsonl").read_text().splitlines()))
        for r in rows:
            expected = r["mode"] == "hip" or (r["mode"] == "hip-deferred" and r["board"] == "two")
            self.assertEqual(r["device_opened"], expected)
        with self.assertRaisesRegex(ValueError, "settings differ"):
            self.screen("--compare-hip-memory", "--resume")

    def test_comparison_pins_both_hosts_and_the_shared_module(self):
        folder = self.router.parent / "candidate"
        folder.mkdir()
        candidate = folder / self.router.name
        candidate.write_bytes(b"other router")
        module = next(self.router.parent.glob("hr_gpu_hip.*"))
        copy = folder / module.name
        copy.write_bytes(module.read_bytes())
        observed = []

        def route(args, env, **kwargs):
            observed.append((args[0], env["HR_GPU_ENGINE"]))
            return self.route(args, env, **kwargs)

        flags = ["--compare-router", str(candidate)]
        self.assertEqual(self.screen(*flags, route=route), 24)
        rows = list(map(json.loads, (self.out / "runs.jsonl").read_text().splitlines()))
        self.assertEqual({row["mode"] for row in rows}, {"cpu", "hip", "candidate-cpu", "candidate-hip"})
        for (exe, engine), row in zip(observed, rows):
            self.assertEqual(exe, (candidate if row["mode"].startswith("candidate-") else self.router).resolve())
            self.assertEqual(engine, row["mode"].split("-")[-1])
            self.assertEqual(row["device_opened"], engine == "hip")
        self.assertEqual(self.screen(*flags, "--resume"), 0)
        candidate.write_bytes(b"rebuilt")
        with self.assertRaisesRegex(ValueError, "settings differ"):
            self.screen(*flags, "--resume")
        copy.write_bytes(b"rebuilt module")
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            self.screen(*flags, "--resume")

    def test_rejects_unavailable_driver(self):
        def missing(args, **kwargs):
            run = self.route(args, **kwargs)
            run.stderr = "native GPU prices 0 batches, 0 consumed"
            return run

        with self.assertRaisesRegex(ValueError, "missing native engine evidence"):
            self.screen(route=missing)
        self.assertFalse((self.out / "runs.jsonl").exists())


if __name__ == "__main__":
    unittest.main()
