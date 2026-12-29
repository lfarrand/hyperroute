#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline item 770 tests. All numbers are synthetic."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import ai_moe_kv_bench as bench  # noqa: E402


def observation(name, index):
    # The one numeric error repeats across rounds. The other numeric fact stays correct.
    kv, peak, rate = {"fp16": (3600, 9600, 40), "q8+fa": (1800, 7800, 41),
                      "q4+fa": (1000, 7000, 49), "moe": (1800, 5800, 22)}[name]
    actual = 3.2 if name == "q4+fa" else 3.3
    return {"peak_gpu_vram_mb": peak if index else 99999, "kv_gpu_vram_mb": kv,
            "idle_gpu_vram_mb": 0 if name == "moe" else peak, "peak_ram_mb": 12000,
            "cold_ttft_ms": 100 + index, "cached_ttft_ms": 10 + index,
            "kv_cache_hit_rate": 0.875, "decode_tok_per_sec": rate + index - 2 if index else 999,
            "known_facts": {"voltage": actual == 3.3, "resistance": True},
            "refusals": {"unseen": True}, "unsupported_displayed": 0}


class MatrixTest(unittest.TestCase):
    def setUp(self):
        self.arms = [{"name": "fp16", "kv_type": "fp16"},
                     {"name": "q8+fa", "kv_type": "q8_0", "flash_attn": True},
                     {"name": "q4+fa", "kv_type": "q4_0", "flash_attn": True},
                     {"name": "moe", "kv_type": "q8_0", "flash_attn": True,
                      "n_cpu_moe": 8, "idle_offload": True}]
        self.matrix = {"device": "StudyPC RX 9070 XT", "slot": "exclusive", "context": 8192,
                       "vram_budget_mb": 8000, "arms": self.arms}
        self.names = [a["name"] for a in self.arms]
        self.data = {name: [observation(name, i) for i in range(4)] for name in self.names}

    def report(self):
        return bench.run_matrix(self.matrix, lambda a, i, c: self.data[a.name][i], source="fixture")

    def test_interleaved_worker(self):
        requests = []

        def worker(command, *, input, **options):
            req = json.loads(input)
            requests.append(req)
            arm, index = req["arm"], req["round"]
            self.assertEqual(req["schema_version"], 1)
            self.assertEqual(options["timeout"], 600)
            self.assertIn("--offline", command)
            self.assertEqual(command[command.index("-c") + 1], "8192")
            if arm["name"] == "moe":
                self.assertTrue(arm["idle_offload"])
                self.assertEqual(command[-2:], ["--n-cpu-moe", "8"])
            row = observation(arm["name"], index)
            packet = {"telemetry": row, "timings": {"predicted_per_second": row.pop("decode_tok_per_sec")}}
            return subprocess.CompletedProcess(command, 0, json.dumps(packet))

        local = Path(__file__)
        with patch.object(bench.subprocess, "run", side_effect=worker):
            report = bench.run_matrix(self.matrix, bench.live_runner(local, local, local))
        self.assertEqual(report["schema_version"], 1)
        self.assertEqual(report["order"], [self.names, self.names[::-1], self.names])
        self.assertEqual([(r["arm"]["name"], r["round"]) for r in requests],
                         [(n, i) for i, order in enumerate([self.names] + report["order"]) for n in order])
        base, q8, q4, moe = report["arms"]
        self.assertEqual(base["status"], "OVER_BUDGET")
        self.assertEqual(base["kv_gpu_vram_mb"] / q8["kv_gpu_vram_mb"], 2)
        self.assertEqual(base["kv_gpu_vram_mb"] / q4["kv_gpu_vram_mb"], 3.6)
        self.assertEqual(q8["timing"]["decode_tok_per_sec"],
                         {"min": 40, "median": 41, "max": 42, "range": [40, 42], "spread": 2 / 41})
        self.assertEqual(q8["timing"]["cached_ttft_ms"]["median"], 12)
        self.assertEqual(q8["kv_cache_hit_rate"], 0.875)
        self.assertTrue(q8["parity_passed"])
        self.assertEqual(q8["status"], "RECOMMENDED")
        self.assertEqual(report["recommended"], "q8+fa")
        self.assertGreater(q4["tok_per_sec_per_gpu_mb"], q8["tok_per_sec_per_gpu_mb"])
        self.assertEqual(q4["known_fact_regressions"], 1)
        self.assertFalse(q4["parity_passed"])
        self.assertEqual(q4["status"], "PARITY_FAIL")
        self.assertEqual(moe["idle_gpu_vram_mb"], 0)
        self.assertTrue(moe["idle_passed"])
        self.assertEqual(moe["status"], "PASS")
        self.assertEqual(len(report["comparisons"]), 6)
        self.assertEqual(report["comparisons"][0]["decode_tok_per_sec"], "not resolved")
        self.assertEqual(report["comparisons"][1]["decode_tok_per_sec"], "q4+fa")

    def test_touching_ranges_and_lower_latency(self):
        for i, row in enumerate(self.data["q8+fa"]):
            row.update(decode_tok_per_sec=40 + i, cold_ttft_ms=80 + i)
        pair = self.report()["comparisons"][0]
        self.assertEqual(pair["decode_tok_per_sec"], "not resolved")
        self.assertEqual(pair["cold_ttft_ms"], "q8+fa")

    def test_any_measured_failure_blocks_recommendation(self):
        self.data["moe"][2]["idle_gpu_vram_mb"] = 1
        self.data["q8+fa"][3]["refusals"]["unseen"] = False
        report = self.report()
        self.assertIsNone(report["recommended"])
        self.assertEqual(report["arms"][3]["status"], "IDLE_FAIL")
        self.assertEqual(report["arms"][1]["refusal_regressions"], 1)
        self.assertFalse(report["arms"][1]["parity_passed"])
        self.data["moe"][2]["idle_gpu_vram_mb"] = 0
        self.data["moe"][1]["unsupported_displayed"] = 2
        moe = self.report()["arms"][3]
        self.assertEqual(moe["unsupported_displayed"], 2)
        self.assertEqual(moe["status"], "PARITY_FAIL")
        self.assertFalse(moe["parity_passed"])

    def test_in_use_is_default_and_withholds_speed(self):
        del self.matrix["slot"]
        report = self.report()
        self.assertFalse(report["speed_claims"])
        self.assertIsNone(report["recommended"])
        self.assertEqual(report["comparisons"], [])
        self.assertNotIn("timing", report["arms"][0])
        self.assertNotIn("tok_per_sec", json.dumps(report))
        table = bench.render_markdown_table(report)
        self.assertIn("Speed claims withheld", table)
        self.assertNotIn("RECOMMENDED", table)
        self.assertNotIn("TTFT", table)
        self.assertIn("PARITY_FAIL", table)

    def test_driver_can_only_downgrade_slot(self):
        row = self.data["q4+fa"][2]
        self.data["q4+fa"][2] = {"telemetry": row, "slot": "in_use"}
        self.assertEqual(self.report()["slot"], "in_use")
        self.assertFalse(self.report()["speed_claims"])
        self.matrix["slot"] = "in_use"
        self.data["q4+fa"][2]["slot"] = "exclusive"
        self.assertFalse(self.report()["speed_claims"])

    def test_reject_entire_matrix_before_launch(self):
        runner = Mock()
        for change in ({"rounds": 2}, {"slot": "shared"}, {"context": 0}, {"vram_budget_mb": -1},
                       {"arms": self.arms[1:]}, {"arms": self.arms * 2}, {"device": "bad|label"}):
            with self.subTest(change=change), self.assertRaises(ValueError):
                bench.run_matrix(dict(self.matrix, **change), runner)
        for change in ({"name": ""}, {"kv_type": "int8"}, {"n_cpu_moe": -1}, {"n_cpu_moe": True},
                       {"flash_attn": 1}, {"idle_offload": "no"}):
            with self.subTest(change=change), self.assertRaises(ValueError):
                bench.Arm(**dict(self.arms[0], **change))
        for i in (2, 1):
            self.arms[i]["flash_attn"] = False
            with self.assertRaisesRegex(ValueError, "V-cache requires FlashAttention"):
                bench.run_matrix(self.matrix, runner)
        runner.assert_not_called()

    def test_missing_cases_and_bad_samples_fail_closed(self):
        self.data["moe"][3]["known_facts"].pop("voltage")
        with self.assertRaisesRegex(ValueError, "mismatched known_facts"):
            self.report()
        for bad in (None, {"telemetry": []}, {"slot": "bad"}, {}, {"peak_ram_mb": float("inf")},
                    {"cold_ttft_ms": 0}, {"cached_ttft_ms": float("nan")},
                    {"idle_gpu_vram_mb": -1}, {"peak_gpu_vram_mb": 1}, {"kv_cache_hit_rate": 1.1},
                    {"known_facts": {}}, {"refusals": {"case": 1}}, {"unsupported_displayed": False}):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                if isinstance(bad, dict) and bad:
                    bad = dict(observation("fp16", 1), **bad)
                bench.parse_telemetry(bad)

    def test_flags(self):
        base = bench.Arm(**self.arms[0])
        self.assertEqual(bench.llama_args(base, "a b.gguf", 2048),
                         ["--offline", "--model", "a b.gguf", "--gpu-layers", "all",
                          "--seed", "0", "--temp", "0", "-c", "2048",
                          "--cache-type-k", "f16", "--cache-type-v", "f16", "-fa", "off"])
        arm = bench.Arm("all", "q4_0", True, "all", True)
        self.assertEqual(bench.llama_args(arm, "m", 4096)[-8:],
                         ["--cache-type-k", "q4_0", "--cache-type-v", "q4_0", "-fa", "on",
                          "-ot", r"blk\.[0-9]+\.ffn_.*_exps.*=CPU"])

    def test_fixture_cli_is_reproducible(self):
        with tempfile.TemporaryDirectory() as tmp:
            matrix, fixture, md = (Path(tmp) / s for s in ("matrix.json", "rows.json", "report.md"))
            matrix.write_text(json.dumps(self.matrix), encoding="utf-8")
            fixture.write_text(json.dumps(self.data), encoding="utf-8")
            outputs = []
            for _ in range(2):
                with redirect_stdout(io.StringIO()) as out:
                    bench.main([str(matrix), "--fixture", str(fixture), "--markdown", str(md)])
                outputs.append((out.getvalue(), md.read_bytes()))
            self.assertEqual(outputs[0], outputs[1])
            self.assertEqual(json.loads(outputs[0][0]), self.report())
            self.assertEqual(outputs[0][1].decode(), bench.render_markdown_table(self.report()))
            for fragment in ("fixture", "RECOMMENDED", "PARITY_FAIL", "not resolved", "41 [40..42] 4.88%"):
                self.assertIn(fragment.encode(), outputs[0][1])
            for args in (["--fixture", str(fixture), "--model", "x"], ["--driver", "missing"]):
                with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    bench.main([str(matrix)] + args)

    def test_real_driver_process_and_errors(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            script, matrix = root / "driver.py", root / "matrix.json"
            with self.assertRaisesRegex(ValueError, "local file"):
                bench.live_runner(script, matrix)
            matrix.write_text(json.dumps(dict(self.matrix, arms=self.arms[:2])), encoding="utf-8")
            script.write_text(
                "import json, sys\n"
                "req = json.load(sys.stdin)\n"
                "assert '--offline' in sys.argv and req['round'] in range(4)\n"
                f"print(json.dumps({self.data!r}[req['arm']['name']][req['round']]))\n",
                encoding="utf-8")
            with redirect_stdout(io.StringIO()) as out:
                bench.main([str(matrix), "--driver", str(script), "--model", str(matrix)])
            report = json.loads(out.getvalue())
            self.assertEqual(report["source"], "live")
            self.assertEqual(report["recommended"], "q8+fa")
            script.write_text("import sys\nsys.exit('no device')\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "driver exit 1: no device"):
                bench.live_runner(script, matrix)(bench.Arm("base", "fp16"), 0, 1024)


if __name__ == "__main__":
    unittest.main()
