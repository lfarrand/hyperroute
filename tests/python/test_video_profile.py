# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Regression tests for bench/profiles/2026-11-22_video-single-thread/analyze_video.py."""
import contextlib
import importlib.util
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
PROF_DIR = os.path.join(ROOT, "bench", "profiles", "2026-11-22_video-single-thread")
SCRIPT = os.path.join(PROF_DIR, "analyze_video.py")


def _load_module():
    spec = importlib.util.spec_from_file_location("analyze_video", SCRIPT)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


av = _load_module()


class VideoProfileAnalysis(unittest.TestCase):
    def test_basename_handles_windows_and_posix_paths(self):
        self.assertEqual(av._basename(r"D:\github\hyperroute\src\router_search.cpp"), "router_search.cpp")
        self.assertEqual(av._basename("/home/lee/hyperroute/src/router_search.cpp"), "router_search.cpp")
        self.assertEqual(av._basename(r"C:\Program Files\MSVC\crt\src\stl\vector_algorithms.cpp"), "vector_algorithms.cpp")
        self.assertEqual(av._basename("router_search.cpp"), "router_search.cpp")
        self.assertEqual(av._basename(""), "")
        self.assertEqual(av._basename(None), "")

    def test_vector_algorithms_leaves_attribute_to_route_connection_caller(self):
        win_router = r"D:\github\hyperroute\src\router_search.cpp"
        win_stl = r"D:\a\_work\1\s\src\vctools\crt\github\stl\src\vector_algorithms.cpp"
        for leaf_fn in ("?A0x958f0304::_Byte_length", "__std_max_element_8"):
            leaf = [{"FunctionName": leaf_fn, "FileName": win_stl, "Line": 71}]
            stack = leaf + [
                {"FunctionName": "std::max<double>", "FileName": r"C:\VC\include\algorithm", "Line": 9821},
                {
                    "FunctionName": "kr::grid_router::GridRouter::route_connection::<lambda_0>::operator()",
                    "FileName": win_router,
                    "Line": 2603,
                },
                {
                    "FunctionName": "kr::grid_router::GridRouter::route_net",
                    "FileName": win_router,
                    "Line": 2700,
                },
            ]
            self.assertEqual(av.classify_func(leaf, stack), "route_conn_sort", leaf_fn)
            self.assertTrue(
                av.find_router_caller(stack).startswith("router_search.cpp:2603 (kr::grid_router::GridRouter::route_connection"),
                av.find_router_caller(stack),
            )

    def test_vector_algorithms_leaves_attribute_to_nearest_make_corridor_caller(self):
        """make_corridor is called by route_connection; nearest router caller must win."""
        win_router = r"D:\github\hyperroute\src\router_search.cpp"
        win_stl = r"D:\a\_work\1\s\src\vctools\crt\github\stl\src\vector_algorithms.cpp"
        for leaf_fn in ("?A0x958f0304::_Byte_length", "__std_max_element_8"):
            leaf = [{"FunctionName": leaf_fn, "FileName": win_stl, "Line": 71}]
            stack = leaf + [
                {"FunctionName": "std::max<double>", "FileName": r"C:\VC\include\algorithm", "Line": 9821},
                {
                    "FunctionName": "kr::grid_router::GridRouter::make_corridor::<lambda_0>::operator()",
                    "FileName": win_router,
                    "Line": 2408,
                },
                {
                    "FunctionName": "kr::grid_router::GridRouter::route_connection",
                    "FileName": win_router,
                    "Line": 2650,
                },
            ]
            self.assertEqual(av.classify_func(leaf, stack), "make_corridor", leaf_fn)
            self.assertTrue(
                av.find_router_caller(stack).startswith("router_search.cpp:2408 (kr::grid_router::GridRouter::make_corridor"),
                av.find_router_caller(stack),
            )

    def test_vector_algorithms_leaves_attribute_to_search_window_and_obstacle_legality(self):
        win_router = r"D:\github\hyperroute\src\router_search.cpp"
        win_stl = r"D:\a\_work\1\s\src\vctools\crt\github\stl\src\vector_algorithms.cpp"
        leaf = [{"FunctionName": "__std_sort_8", "FileName": win_stl, "Line": 400}]
        sw_stack = leaf + [
            {"FunctionName": "kr::grid_router::GridRouter::search_window::<lambda_1>", "FileName": win_router, "Line": 1304},
            {"FunctionName": "kr::grid_router::GridRouter::route_connection", "FileName": win_router, "Line": 2650},
        ]
        self.assertEqual(av.classify_func(leaf, sw_stack), "search_window_core")
        obs_stack = leaf + [
            {"FunctionName": "kr::grid_router::GridRouter::edge_blocker::<lambda_0>", "FileName": win_router, "Line": 47},
            {"FunctionName": "kr::grid_router::GridRouter::route_connection", "FileName": win_router, "Line": 2650},
        ]
        self.assertEqual(av.classify_func(leaf, obs_stack), "obstacle_legality")
        other_stack = leaf + [
            {"FunctionName": "kr::grid_router::GridRouter::other_helper", "FileName": win_router, "Line": 10},
        ]
        self.assertEqual(av.classify_func(leaf, other_stack), "other_sort")

    def test_classify_phase_matches_actual_worker_pool_symbols(self):
        """WorkerPool queue/loop methods (work, take_own, steal, park) map to negotiate, while
        pool construction inside allocate() stays static_build."""
        self.assertEqual(
            av.classify_phase([
                "kr::WorkerPool::take_own(struct kr::WorkerPool::Slot &, unsigned __int64 &)",
                "kr::WorkerPool::work(unsigned __int64)",
                "kr::WorkerPool::park(unsigned __int64)",
            ]),
            "negotiate",
        )
        self.assertEqual(
            av.classify_phase(["kr::WorkerPool::steal(unsigned __int64, unsigned __int64 &)"]),
            "negotiate",
        )
        self.assertEqual(
            av.classify_phase([
                "kr::WorkerPool::WorkerPool(unsigned __int64)",
                "kr::grid_router::GridRouter::allocate(void)",
            ]),
            "static_build",
        )

    def test_analyze_cpu_prof_symbolizes_and_aggregates_phases_components_callers(self):
        """End-to-end integration test of analyze_cpu_prof(..., exe=...) with mocked llvm-symbolizer."""
        base = 0x140000000
        win_router = r"D:\github\hyperroute\src\router_search.cpp"
        win_neg = r"D:\github\hyperroute\src\router_negotiate.cpp"
        win_end = r"D:\github\hyperroute\src\router_endgame.cpp"
        win_sched = r"D:\github\hyperroute\src\scheduler.hpp"
        win_stl = r"D:\a\_work\1\s\src\vctools\crt\github\stl\src\vector_algorithms.cpp"
        # RVAs -> mocked llvm-symbolizer JSON Symbol lists
        sym_table = {
            100: [{"FunctionName": "?A0x958f0304::_Byte_length", "FileName": win_stl, "Line": 71}],
            200: [{"FunctionName": "__std_max_element_8", "FileName": win_stl, "Line": 120}],
            300: [{"FunctionName": "kr::grid_router::GridRouter::route_connection::<lambda_0>::operator()", "FileName": win_router, "Line": 2603}],
            400: [{"FunctionName": "kr::grid_router::GridRouter::make_corridor::<lambda_0>::operator()", "FileName": win_router, "Line": 2408}],
            500: [{"FunctionName": "kr::grid_router::GridRouter::route_pass", "FileName": win_neg, "Line": 410}],
            600: [{"FunctionName": "kr::grid_router::GridRouter::via_check", "FileName": win_router, "Line": 670}],
            700: [{"FunctionName": "kr::grid_router::GridRouter::second_chance", "FileName": win_end, "Line": 88}],
            800: [{"FunctionName": "kr::WorkerPool::take_own(struct kr::WorkerPool::Slot &, unsigned __int64 &)", "FileName": win_sched, "Line": 209}],
            801: [{"FunctionName": "kr::WorkerPool::work(unsigned __int64)", "FileName": win_sched, "Line": 229}],
            802: [{"FunctionName": "kr::WorkerPool::park(unsigned __int64)", "FileName": win_sched, "Line": 200}],
            803: [{"FunctionName": "kr::WorkerPool::steal(unsigned __int64, unsigned __int64 &)", "FileName": win_sched, "Line": 217}],
        }
        # Total = 100 samples:
        #  - 40 negotiate (M, 1 active): _Byte_length -> route_connection -> route_pass
        #  - 20 negotiate (W, 2 active): __std_max_element_8 -> make_corridor -> route_connection -> route_pass
        #  -  6 negotiate (W, 2 active): ext -> take_own -> work -> park
        #  -  4 negotiate (W, 2 active): ext -> steal
        #  - 30 second_chance (M, 1 active): via_check -> second_chance
        prof = {
            "wall_s": 10.0,
            "ticks": 1000,
            "samples": 100,
            "pe_image_base": base,
            "main_cycles": 800,
            "worker_cycles": 200,
            "thread_count_seen": 4,
            "concurrency_hist": {"1": 900, "2": 100},
            "concurrency_wall_us": {"1": 8500000, "2": 1500000},
            "stacks": {
                "M|1|100,300,500": 40,
                "W|2|200,400,300,500": 20,
                "W|2|ext,800,801,802": 6,
                "W|2|ext,803": 4,
                "M|1|600,700": 30,
            },
        }

        def fake_run(cmd, input, capture_output, text, check):
            self.assertIn("-e", cmd)
            self.assertEqual(cmd[cmd.index("-e") + 1], "fake_hyperroute.exe")
            out_lines = []
            for ln in input.splitlines():
                rva = int(ln, 16) - base
                out_lines.append(json.dumps({"Address": ln, "Symbol": sym_table[rva]}))
            return subprocess.CompletedProcess(cmd, 0, stdout="\n".join(out_lines) + "\n", stderr="")

        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "prof.json")
            with open(p, "w", encoding="utf-8") as f:
                json.dump(prof, f)
            buf = io.StringIO()
            with mock.patch.object(av.subprocess, "run", side_effect=fake_run), contextlib.redirect_stdout(buf):
                av.analyze_cpu_prof(p, exe="fake_hyperroute.exe", sym_exe="fake-sym")
        out = buf.getvalue()
        # Concurrency wall_us + cycle totals
        self.assertIn("main=80.00%, workers=20.00% (tot/main=1.250x)", out)
        self.assertIn("1 active threads:     900 polls ( 90.00% of polls | wall= 85.00%)", out)
        # Phase shares: negotiate=70% (40/70=57.1% 1-active & main_tid), second_chance=30% (100% 1-active & main_tid)
        self.assertIn("negotiate         :  70.00% (    70) | 1-active-poll= 57.1% | main_tid= 57.1%", out)
        self.assertIn("second_chance     :  30.00% (    30) | 1-active-poll=100.0% | main_tid=100.0%", out)
        # Component-by-phase shares:
        # route_connection gets only the 40 _Byte_length samples (40% all, 40/70=57.14% neg), NOT make_corridor's 20
        self.assertIn("route_connection (dist_to_pad + tree) : 40.00% | 57.14% |  0.00% |  0.00% |  0.00%", out)
        self.assertIn("via_check                             : 30.00% |  0.00% | 100.00% |  0.00% |  0.00%", out)
        self.assertIn("WorkerPool sync / OS / CRT            : 10.00% | 14.29% |  0.00% |  0.00% |  0.00%", out)
        self.assertIn("other (via_walk, make_corridor, ...)  : 20.00% | 28.57% |  0.00% |  0.00% |  0.00%", out)
        # Caller breakdown normalized across Windows backslash PDB paths (40% + 20% = 60%)
        self.assertIn("Callers of std::sort / vector_algorithms (total=60.00%):", out)
        self.assertIn("40.00% (   40)  router_search.cpp:2603 (kr::grid_router::GridRouter::route_connection::<", out)
        self.assertIn("20.00% (   20)  router_search.cpp:2408 (kr::grid_router::GridRouter::make_corridor::<lam", out)
        # Leaf lines including external frame
        self.assertIn("30.00% (    30)  router_search.cpp:670 (kr::grid_router::GridRouter::via_check)", out)
        self.assertIn("10.00% (    10)  external (pool_sync_ext)", out)

    def test_committed_profile_reproduces_documented_figures(self):
        p = subprocess.run([sys.executable, SCRIPT], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("4w=1.0786x  32w=1.0792x", p.stdout)
        self.assertIn("neg_exp_est=19.90x, whole_exp_est=3.11x", p.stdout)
        self.assertIn("main=90.13%, workers=9.87% (tot/main=1.109x)", p.stdout)
        self.assertIn("1 active threads:  31,411 polls ( 95.86% of polls)", p.stdout)


if __name__ == "__main__":
    unittest.main()
