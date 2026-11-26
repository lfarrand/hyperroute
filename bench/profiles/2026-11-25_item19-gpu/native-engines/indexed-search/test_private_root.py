# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import json
from pathlib import Path
import itertools
import struct
from subprocess import CompletedProcess
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from root_screen import measurements, run
from root_traffic import analyze, HIGH


class PrivateRootTest(unittest.TestCase):
    def test_occupancy_counts_decrease_stale_and_same_lane(self):
        key = lambda f, n: (f << 32) | n
        a, smaller, b, c = key(9, 0), key(1, 0), key(4, 32), key(18, 1)
        ops = [a, b, c, smaller, HIGH | smaller, HIGH | b, HIGH | a, HIGH | c]
        trace = [f"pop {HIGH | k}" for k in [smaller, b, c]] + ["end"]
        r = analyze(struct.pack("<8Q", *ops), 64, 1, 1, iter(trace))
        self.assertEqual((r["accepted"], r["decreases"], r["selection_root_reads"]), (3, 1, 5))
        self.assertEqual(r["nonempty_lanes_at_pop"][1:3], [1, 2])
        with self.assertRaisesRegex(ValueError, "differs"):
            analyze(struct.pack("<8Q", *ops), 64, 1, 1, iter(["end"]))

    def test_reopen_completed_screen_without_launching(self):
        with TemporaryDirectory() as temp:
            root = Path(temp)
            trace = "window\nend\n"
            suites = ["first_pass", "congested"]
            blob = root / "w.bin"
            blob.write_bytes(b"test fixture")
            digest = hashlib.sha256(blob.read_bytes()).hexdigest()
            (root / "pc-refill-replay.json").write_text(json.dumps({"inputs": {s: {blob.name: digest} for s in suites}}))
            gold = dict(rows=1, trace=hashlib.sha256(trace.encode()).hexdigest(), path_nodes=3)
            expected = root / "expected.json"
            expected.write_text(json.dumps({"suites": {s: gold for s in suites}}))
            for name in ("private.exe", "control.exe", "amdhip64_7.dll", "amd_comgr.dll"):
                (root / name).write_bytes(name.encode())
            def emulate(args, *, input, **kwargs):
                stdout = "ready AMD Radeon RX 9070 XT\n"
                if input == "audit\n":
                    args[1].write_bytes(trace.replace("\n", "\r\n").encode())
                    stdout += "audit 1.5 1 3\n"
                else:
                    stdout += "resident 1.6 1 3\nresident 1.5 1 3\n"
                return CompletedProcess(args, 0, stdout, "")
            out = root / "runs"
            args = (root, {s: root for s in suites}, expected, out)
            with patch("root_screen.subprocess.run", side_effect=emulate) as launch:
                run(*args)
                self.assertEqual(launch.call_count, 32)
                run(*args)
                self.assertEqual(launch.call_count, 32)
                trial = out / "4-first_pass-control.json"
                bad = json.loads(trial.read_bytes())
                bad["ms"] = 0
                trial.write_text(json.dumps(bad))
                with self.assertRaisesRegex(ValueError, "saved trial"):
                    run(*args)
            (root / "fence.exe").write_bytes(b"fence")
            fence_out = root / "fence-runs"
            with patch("root_screen.subprocess.run", side_effect=emulate) as launch:
                run(root, args[1], expected, fence_out, "fence", out)
                self.assertEqual(launch.call_count, 30)
                for suite in suites:
                    for ext in ("log", "trace"):
                        name = f"{suite}-control.{ext}"
                        self.assertEqual((fence_out / name).read_bytes(), (out / name).read_bytes())
                (out / "congested-control.log").write_text("wrong device\naudit 1.5 1 3\n")
                with self.assertRaisesRegex(ValueError, "prior control audit log"):
                    run(root, args[1], expected, fence_out, "fence", out)
            (root / "seeds.exe").write_bytes(b"seeds")
            settings = json.loads((out / "settings.json").read_bytes())
            settings["images"]["lazy.exe"] = settings["images"]["control.exe"]
            prior = root / "prior"
            prior.mkdir()
            (prior / "settings.json").write_text(json.dumps(settings))
            for suite in suites:
                (prior / f"{suite}-lazy.trace").write_text(trace)
            def seed_response(args, *, input, **kwargs):
                if input == "audit\n":
                    self.assertEqual(args[0].name, "seeds.exe")
                    return emulate(args, input=input, **kwargs)
                stdout = "ready AMD Radeon RX 9070 XT\n"
                stdout += "".join(f"{m} 1.5 1 3\n" for m in input.splitlines())
                return CompletedProcess(args, 0, stdout, "")
            seed_out = root / "seed-runs"
            with patch("root_screen.time.perf_counter", side_effect=itertools.count()), \
                    patch("root_screen.subprocess.run", side_effect=seed_response) as launch:
                for _ in range(2):
                    run(root, args[1], expected, seed_out, "seeds", prior)
                    self.assertEqual(launch.call_count, 30)
                sample = json.loads((seed_out / "2-congested-seeds.json").read_bytes())
                self.assertEqual(sample["order"], ["upload", "resident"])
                self.assertEqual(sample["process_ms"], 1000)
                self.assertEqual(sample["resident_ms"], sample["upload_ms"])
                (prior / "first_pass-lazy.trace").write_text("bad")
                with self.assertRaisesRegex(ValueError, "prior control"):
                    run(root, args[1], expected, seed_out, "seeds", prior)
            with self.assertRaisesRegex(ValueError, "invalid time"):
                measurements("ready AMD Radeon RX 9070 XT\nresident nan 1 3\nresident 1 1 3", gold)


class PackedMinimumTest(unittest.TestCase):
    def test_live_denominator_and_bit_width(self):
        from live_band_report import summarize
        log = "hr_priority_band 3 4 2 5 10 1 2 4 1 3\nhr_priority_band 2 2 2 3 0 0 0 1 0 0"
        report = {"expansions": 18, "phases": [{"expansions": 18, "coarse_expansions": 5}]}
        result = summarize(log, report)
        self.assertEqual(result["total"]["accepted"], 13)
        self.assertEqual(result["total"]["windows"], 2)
        self.assertEqual(result["total"]["active_windows"], 1)
        with self.assertRaisesRegex(ValueError, "bit|invalid"):
            summarize(log.replace("2 5 10", "2 6 10"), report)
        with self.assertRaisesRegex(ValueError, "fine expansions"):
            summarize(log.splitlines()[1], report)

    def test_packed_arm_has_balanced_rounds(self):
        from root_screen import order
        jobs = order(("first_pass", "congested"), "packed")
        self.assertEqual(len(jobs), 28)
        self.assertCountEqual(jobs, [(r, s, a) for r in range(1, 8) for s in ("first_pass", "congested")
                                     for a in ("control", "packed")])
