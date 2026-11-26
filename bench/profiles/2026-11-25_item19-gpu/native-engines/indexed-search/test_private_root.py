# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import json
from pathlib import Path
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
            with self.assertRaisesRegex(ValueError, "invalid time"):
                measurements("ready AMD Radeon RX 9070 XT\nresident nan 1 3\nresident 1 1 3", gold)
