#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks for item 134. Do not start a router or load a board."""
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import variant_matrix as vm  # noqa: E402


def score(n, **kwargs):
    return dict(dict(measure="kicad", connections=20, routed=n, new_violations=0,
                     vias=0, expansions=0, seconds=0), **kwargs)


def raw(n):
    clean = {"signatures": [], "violations": 0, "violation_types": {}}
    return dict(router_exit=2, router_kind="hyperroute", timed_out=False, route_seconds=1.5,
                class_width_issues=[], router=dict(expansions=15, connections_routed=20, stopped_early=False),
                score=dict(connections=20, routed=n, unconnected=20 - n), copper=dict(vias=2),
                drc=clean, unrouted_baseline=clean, new_violations=[])


class VariantMatrix(unittest.TestCase):
    def test_three_boards_two_variants(self):
        boards = dict.fromkeys("abc", "fixture")
        runs = {"default": dict(zip(boards, map(score, (7, 9, 0)))),
                "other": dict(zip(boards, map(score, (12, 6, 0))))}
        result = vm.compare(boards, runs)
        summary = result["summary"]
        self.assertEqual(summary["totals"], {"default": 16, "other": 18})
        self.assertEqual(summary["best_single"], "other")
        self.assertEqual((summary["oracle"], summary["gap"], summary["gain_over_default"]), (21, 3, 5))
        rows = result["boards"]
        self.assertEqual([r["winner"] for r in rows.values()], ["other", "default", "default"])
        self.assertEqual([r["attempts"]["other"]["delta"] for r in rows.values()], [5, -3, 0])

    def test_exclude_the_whole_board_and_never_award_a_false_tie(self):
        boards = dict.fromkeys("abcde", "fixture")
        runs = {"default": dict.fromkeys(boards, score(10)),
                "other": {"a": score(20, new_violations=1), "b": score(20, measure="router"),
                          "c": score(20, error="crash"), "d": score(20, connections=21)}}
        summary = vm.compare(boards, runs)["summary"]
        self.assertEqual(summary["attempts"], dict(valid=5, skipped=1, dirty=1, unverified=2, failed=1))
        self.assertEqual(summary["compared"], 0)
        self.assertNotIn("oracle", summary)
        runs["default"]["a"] = score(10, error="crash")
        runs["other"]["a"] = score(10, error="crash")
        runs["other"]["b"] = score(10)
        summary = vm.compare(boards, runs)["summary"]
        self.assertEqual(summary["totals"], {"default": 10, "other": 10})
        self.assertEqual(summary["best_single"], "default")
        self.assertEqual(summary["excluded"], 4)

    def test_require_complete_kicad_result(self):
        self.assertEqual(vm.attempt(vm.from_bench(raw(4)))["routed"], 4)
        for key in ("score", "router", "new_violations", "drc", "unrouted_baseline", "copper", "route_seconds"):
            row = raw(4)
            del row[key]
            self.assertEqual(vm.attempt(vm.from_bench(row))["status"], "unverified", key)
        for changes in (dict(router_exit=1), dict(timed_out=True), dict(router=dict(stopped_early=True))):
            self.assertEqual(vm.attempt(vm.from_bench(dict(raw(4), **changes)))["status"], "failed")
        for changes in (dict(score=dict(connections=20, routed=10, unconnected=11)),
                        dict(route_seconds=float("nan")), dict(class_width_issues=["bad"]),
                        dict(off_board={"router_agrees": False}), dict(copper={"vias": False})):
            self.assertEqual(vm.attempt(vm.from_bench(dict(raw(4), **changes)))["status"], "unverified")
        row = raw(5)
        for n, status in [(1, "dirty"), (vm.DRC_TYPE_CAP, "unverified")]:
            row["drc"] = dict(violations=n, signatures=["short"] * n, violation_types={"short": n})
            row["new_violations"] = ["short"] * n
            self.assertEqual(vm.attempt(vm.from_bench(row))["status"], status)
        row["drc"] = dict(violations=1, signatures=["short"], violation_types={"short": 1})
        row["new_violations"] = []
        self.assertEqual(vm.attempt(vm.from_bench(row))["status"], "unverified")

    def test_reject_duplicate_and_unexpected_results(self):
        for names in ["aa", "ab"]:
            with self.assertRaises(ValueError):
                vm.index([dict(board=name) for name in names], {"a"})

    @mock.patch.object(vm.kr, "run_hidden", side_effect=AssertionError("unexpected process"))
    def test_saved_screen(self, _run):
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()):
            out = Path(tmp) / "screen"
            self.assertEqual(vm.main(["--screen", "--out", str(out)]), 0)
            result = vm.load(out / "matrix.json")
        saved = vm.ROOT / "bench/sweeps/2026-12-19_item134-variant-matrix/matrix.json"
        self.assertEqual(result, vm.load(saved))
        summary = result["summary"]
        self.assertEqual(summary["totals"], dict(default=6735, pass_rollback=6742, prune_unroutable=6747))
        self.assertEqual((summary["oracle"], summary["gap"], summary["gain_over_default"]), (6755, 8, 20))
        self.assertEqual(result["item_135"], "pending")
        self.assertEqual(result["omitted"], ["portfolio", "parallel_astar", "global_route"])
        rows = result["boards"]
        self.assertEqual(rows["orangecrab_ext_pll"]["attempts"]["prune_unroutable"]["delta"], -8)
        self.assertEqual(sum(r["group"] == "fb_t2q" for r in rows.values()), 4)

    @mock.patch.object(vm.bench, "demo_boards")
    @mock.patch.object(Path, "is_file", return_value=True)
    def test_only_development_paths(self, _is_file, demos):
        boards = vm.development_boards()
        demos.return_value = [name + ".kicad_pcb" for name in vm.bench.DEMOS]
        paths = vm.inputs(boards)
        self.assertEqual([p.stem for p in paths], list(boards))
        self.assertTrue(all(p.parent == vm.ROOT / "bench/corpus/krt" for p in paths[8:]))
        with self.assertRaises(ValueError):
            vm.inputs(dict(boards, **{"../other": "krt"}))
        demos.return_value.pop()
        with self.assertRaises(ValueError):
            vm.inputs(boards)

    def test_screen_refuses_a_mismatched_control(self):
        boards = vm.development_boards()
        load = vm.load

        def changed(path):
            data = load(path)
            if path == vm.ROOT / vm.C12:
                data["configs"]["pass_rollback"]["boards"][0]["delta_routed"] += 1
            return data

        with mock.patch.object(vm, "load", side_effect=changed), self.assertRaisesRegex(ValueError, "control mismatch"):
            vm.screen(boards)

    @mock.patch.object(vm, "check_kicad")
    @mock.patch.object(vm, "inputs", return_value=[])
    @mock.patch.object(vm.kr, "run_hidden")
    def test_fixed_commands_and_decision_boundary(self, run, _inputs, _check):
        boards = vm.development_boards()
        self.assertEqual(list(boards.values()).count("krt"), 21)
        self.assertEqual(list(boards.values()).count("demos"), 8)

        def write_results(cmd, check):
            self.assertTrue(check)
            path = Path(cmd[cmd.index("--json") + 1])
            self.assertEqual(cmd[cmd.index("--") + 1:], ["--threads", "32", *vm.FLAGS[path.stem]])
            rows = [dict(raw(0), board=board) for board in boards]
            if path.stem == "portfolio":
                rows[0] = dict(raw(gain), board=rows[0]["board"])
            if missing and path.stem == "parallel_astar":
                rows.pop()
            path.write_text(json.dumps(rows), encoding="utf-8")

        run.side_effect = write_results
        for gain, missing, expected in [(14, False, "stop"), (15, False, "study"), (15, True, "pending")]:
            with tempfile.TemporaryDirectory() as tmp:
                out = Path(tmp) / "out"
                with contextlib.redirect_stdout(io.StringIO()):
                    code = vm.main(["--router", __file__, "--commit", "a" * 40, "--out", str(out)])
                self.assertEqual(code, int(missing))
                result = vm.load(out / "matrix.json")
                self.assertEqual(result["item_135"], expected)
                self.assertEqual(result["summary"]["attempts"]["skipped"], int(missing))
                self.assertEqual(result["summary"]["compared"], 29 - int(missing))
        self.assertEqual(run.call_count, 18)

    def test_project_rule_change_invalidates_inputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "source.txt"
            path.write_text("unchanged", encoding="utf-8")
            before = vm.fingerprint(Path(__file__), [path])
            path.with_suffix(".kicad_dru").write_text("changed", encoding="utf-8")
            self.assertNotEqual(vm.fingerprint(Path(__file__), [path]), before)

    @mock.patch.object(vm.sys, "platform", "win32")
    @mock.patch.object(vm.kr, "use_no_swig", return_value=False)
    @mock.patch.object(vm.kr, "_pcbnew")
    @mock.patch.object(vm.kr, "run_hidden")
    def test_version_gate(self, run, pcbnew, _backend):
        run.return_value.stdout = "10.0.9\n"
        pcbnew.return_value.GetBuildVersion.return_value = "10.0.9"
        vm.check_kicad()
        pcbnew.return_value.GetBuildVersion.return_value = "other"
        with self.assertRaises(ValueError):
            vm.check_kicad()


if __name__ == "__main__":
    unittest.main()
