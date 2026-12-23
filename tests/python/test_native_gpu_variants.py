# SPDX-License-Identifier: AGPL-3.0-or-later
"""Route one board with each GPU variant and each failure, on the emulated modules (plan item 210).

CTest runs this file only in a build with -DKR_GPU_ENGINES=emulated. The modules run the price
kernel on the CPU under the names of the metal and hip modules, so no GPU is necessary.
"""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROUTER = os.environ.get("KR_ROUTER")
CHECK = os.environ.get("KR_GPU_CHECK")
BOARD = Path(__file__).resolve().parents[1] / "fixtures/rejected-seed.dsn"


@unittest.skipUnless(ROUTER and CHECK, "needs a build with -DKR_GPU_ENGINES=emulated")
class EmulatedVariants(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cpu, report, _ = cls.route(HR_GPU_ENGINE="cpu")
        assert report["gpu"]["status"] == "cpu_selected", report["gpu"]

    @staticmethod
    def environment(settings):
        clean = {k: v for k, v in os.environ.items() if not k.startswith("HR_GPU_")}
        return {**clean, **settings}

    @classmethod
    def route(cls, *options, expect=(0, 2), **settings):
        with tempfile.TemporaryDirectory() as folder:
            session, report = Path(folder, "board.ses"), Path(folder, "board.json")
            run = subprocess.run([ROUTER, "--input", BOARD, "--output", session, "--report", report, *options],
                                 capture_output=True, text=True, env=cls.environment(settings), timeout=300)
            if run.returncode not in expect:
                raise AssertionError(f"exit code {run.returncode}: {run.stderr}")
            data = json.loads(report.read_text(encoding="utf-8")) if report.exists() else None
            return session.read_bytes() if session.exists() else None, data, run.stderr

    def workload(self, report):
        (work,) = report["gpu"]["workloads"]
        self.assertEqual((work["name"], work["class"]), ("cell_prices", "A"))
        return work

    def test_each_forced_variant_gives_the_same_session(self):
        for engine, variant in (("metal", "metal-shared"), ("hip", "hip-staged"), ("hip", "hip-mapped")):
            for threads in ("1", "4"):
                with self.subTest(variant=variant, threads=threads):
                    session, report, _ = self.route("--threads", threads, HR_GPU_VARIANT=variant, HR_GPU_VERIFY="1")
                    self.assertEqual(session, self.cpu)
                    self.assertEqual((report["gpu"]["status"], report["gpu"]["engine"]), ("active", engine))
                    self.assertEqual(report["gpu"]["device"]["name"], "CPU emulation of " + engine)
                    work = self.workload(report)
                    self.assertEqual((work["variant"], work["selection"]), (variant, "forced"))
                    self.assertGreater(work["batches"], 0)
                    self.assertGreater(work["results_used"], 0)

    def test_calibration_selects_the_faster_variant(self):
        for slow, fast in (("hip-staged", "hip-mapped"), ("hip-mapped", "hip-staged")):
            with self.subTest(slow=slow):
                session, report, _ = self.route(HR_GPU_EMULATED_SLOW=slow)
                self.assertEqual(session, self.cpu)
                work = self.workload(report)
                self.assertEqual((work["variant"], work["selection"]), (fast, "fastest"))
                self.assertEqual([v["class_test"] for v in work["variants"]], ["passed", "passed"])

    def test_wrong_bits_never_reach_the_router(self):
        session, report, _ = self.route(HR_GPU_ENGINE="hip", HR_GPU_EMULATED_WRONG="hip-staged")
        self.assertEqual(session, self.cpu)
        work = self.workload(report)
        self.assertEqual((work["variant"], work["selection"]), ("hip-mapped", "only"))
        self.assertEqual(work["variants"][0]["class_test"], "failed")
        self.assertIn("binary32 mismatch", work["variants"][0]["reason"])

        session, report, _ = self.route(HR_GPU_EMULATED_WRONG="hip-staged,hip-mapped,metal-shared")
        self.assertEqual(session, self.cpu)
        self.assertEqual((report["gpu"]["status"], report["gpu"]["engine"]), ("unavailable", "cpu"))
        self.assertEqual(self.workload(report)["variant"], "cpu")

    def test_a_clear_flag_removes_the_variant(self):
        _, report, _ = self.route(HR_GPU_EMULATED_ABSENT="hip")
        self.assertEqual(self.workload(report)["variant"], "metal-shared")
        session, report, _ = self.route(HR_GPU_EMULATED_ABSENT="hip", HR_GPU_EMULATED_CLEAR="unified_memory")
        self.assertEqual(session, self.cpu)
        self.assertEqual(report["gpu"]["status"], "unavailable")
        self.assertIn("metal-shared: needs unified_memory", report["gpu"]["reason"])

    def test_a_failure_during_the_route_gives_the_cpu_result(self):
        # The class test and the calibration use batches 1 to 9. The route starts with batch 10.
        for variant in ("metal-shared", "hip-staged", "hip-mapped"):
            for batch in ("10", "12"):
                with self.subTest(variant=variant, batch=batch):
                    session, report, log = self.route("--threads", "1", HR_GPU_VARIANT=variant,
                                                      HR_GPU_EMULATED_FAIL=f"{variant}:{batch}")
                    self.assertEqual(session, self.cpu)
                    self.assertEqual(report["gpu"]["status"], "failed")
                    self.assertEqual(report["gpu"]["reason"], "native GPU command failed")
                    self.assertIn("continuing on CPU", log)
                    work = self.workload(report)
                    self.assertEqual((work["variant"], work["batches"]), (variant, int(batch) - 9))

    def test_a_named_engine_or_variant_must_be_available(self):
        for settings in ({"HR_GPU_ENGINE": "cuda"}, {"HR_GPU_VARIANT": "no-such-variant"},
                         {"HR_GPU_ENGINE": "metal", "HR_GPU_VARIANT": "hip-staged"},
                         {"HR_GPU_VARIANT": "hip-staged", "HR_GPU_EMULATED_WRONG": "hip-staged"}):
            with self.subTest(settings=settings):
                session, _, log = self.route(expect=(1,), **settings)
                self.assertIsNone(session)
                self.assertIn("cannot open GPU engine", log)

    def test_the_check_program_prints_the_report(self):
        run = subprocess.run([CHECK, "hip", "hip-mapped"], capture_output=True, text=True,
                             env=self.environment({"HR_GPU_EMULATED_CLEAR": "float64"}), timeout=60)
        self.assertEqual(run.returncode, 0, run.stderr)
        report = json.loads(run.stdout.splitlines()[0])
        self.assertEqual(report["workloads"][0]["variant"], "hip-mapped")
        flags = report["device"]["flags"]
        self.assertEqual((flags["float64"], flags["int64"], flags["conservative_raster"]), (False, True, None))


if __name__ == "__main__":
    unittest.main()
