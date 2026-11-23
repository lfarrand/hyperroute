# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Regression tests for bench/profiles/2026-11-22_video-single-thread/analyze_video.py."""
import importlib.util
import os
import subprocess
import sys
import unittest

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

    def test_committed_profile_reproduces_documented_figures(self):
        p = subprocess.run([sys.executable, SCRIPT], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("4w=1.0786x  32w=1.0792x", p.stdout)
        self.assertIn("neg_exp_est=19.90x, whole_exp_est=3.11x", p.stdout)
        self.assertIn("main=90.13%, workers=9.87% (tot/main=1.109x)", p.stdout)
        self.assertIn("1 active threads:  31,411 polls ( 95.86% of polls)", p.stdout)


if __name__ == "__main__":
    unittest.main()
