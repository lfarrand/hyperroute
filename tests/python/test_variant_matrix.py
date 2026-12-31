#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks for item 134. Do not start a router or load a board."""
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import variant_matrix as vm  # noqa: E402


def score(n, **kwargs):
    return dict(dict(measure="kicad", connections=20, routed=n, new_violations=0,
                     vias=0, expansions=0, seconds=0), **kwargs)


def drc(count=0):
    fault = dict(type="short", severity="error", items=[dict(uuid="a", description="Pad 1", pos=dict(x=1, y=2))])
    return vm.kr.drc_summary(dict(coordinate_units="mm", included_severities=["error", "warning"],
                                  violations=[fault] * count, unconnected_items=[]), "board.json")


def raw(n):
    clean = drc()
    return dict(router_exit=2, router_kind="hyperroute", timed_out=False, route_seconds=1.5,
                class_width_issues=[], router=dict(expansions=15, connections_routed=20, stopped_early=False),
                score=dict(connections=20, routed=n, unconnected=20 - n), copper=dict(vias=2),
                drc=clean, unrouted_baseline=clean, new_violations=[], refill_routed=True)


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
            row["drc"] = drc(n)
            row["new_violations"] = row["drc"]["signatures"]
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

    @mock.patch.object(vm, "check_program", mock.Mock())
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

    @mock.patch.object(vm, "check_kicad")
    @mock.patch.object(vm, "inputs", return_value=[])
    @mock.patch.object(vm.kr, "run_hidden")
    def test_program_commit_is_checked_before_the_first_route(self, run, _inputs, _check):
        """Plan item 362: a program that is not a build of --commit must not start a route."""
        boards = vm.development_boards()
        commit = "a" * 40
        reply = {}
        routes = []

        def runner(cmd, **_kwargs):
            if cmd[1:] == ["--version"]:
                if reply.get("raises"):
                    raise reply["raises"]
                return subprocess.CompletedProcess(cmd, reply.get("code", 0), reply["out"], "")
            routes.append(cmd)
            row = raw(0)
            if reply["key"] is not None:
                row["router"]["commit"] = reply["key"]
            Path(cmd[cmd.index("--json") + 1]).write_text(
                json.dumps([dict(row, board=board) for board in boards]), encoding="utf-8")

        run.side_effect = runner

        def start(**answer):
            reply.clear()
            reply.update(answer)
            routes.clear()
            err = io.StringIO()
            with tempfile.TemporaryDirectory() as tmp:
                out = Path(tmp) / "out"
                with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
                    try:
                        code = vm.main(["--router", __file__, "--commit", commit, "--out", str(out)])
                    except SystemExit as e:
                        code = e.code
                summary = vm.load(out / "matrix.json")["summary"] if out.exists() else None
            return code, len(routes), summary, err.getvalue()

        first = "hyperroute 0.1.0\n"
        # The correct commit, and a program from before item 362 that gives no commit.
        for out, key in [(first + f"commit: {commit}\n", commit), (first, None),
                         (f"hyperroute 0.1.0\r\ncommit: {commit}\r\n", commit)]:
            with self.subTest(accepted=out):
                code, started, summary, err = start(out=out, key=key)
                self.assertEqual((code, started, err), (0, len(vm.FLAGS), ""))
                self.assertEqual(summary["attempts"]["valid"], 29 * len(vm.FLAGS))

        for found, message in [("b" * 40, f"gives commit {'b' * 40}, but --commit is {commit}"),
                               (commit + "-dirty", "local changes"),
                               ("unknown", f"-DKR_BUILD_COMMIT={commit}"),
                               ("v0.1.0", f"gives commit v0.1.0, but --commit is {commit}")]:
            with self.subTest(refused=found):
                code, started, summary, err = start(out=first + f"commit: {found}\n", key=found)
                self.assertEqual((code, started, summary), (2, 0, None))  # no route and no output directory
                self.assertIn(message, err)

        for answer, message in [(dict(out="other 1.0\n"), "exit code 0 and 'other 1.0'"),
                                (dict(out="", code=3), "exit code 3"),
                                (dict(out=first + f"commit: {commit}\n", code=4), "exit code 4"),
                                (dict(raises=OSError("not a program")), "not a program")]:
            with self.subTest(broken=message):
                code, started, summary, err = start(**answer)
                self.assertEqual((code, started, summary), (2, 0, None))
                self.assertIn(message, err)

    def test_a_refused_row_gives_the_commit_as_the_reason(self):
        commit = "a" * 40
        for found in ("b" * 40, commit + "-dirty", "unknown", "v0.1.0"):
            row = raw(4)
            row["router"]["commit"] = found
            with self.subTest(found=found):
                cell = vm.attempt(vm.from_bench(row, expected_commit=commit))
                self.assertEqual((cell["status"], cell.get("reason")), ("unverified", f"commit {found} is not {commit}"))
        for found in (commit, None):
            row = raw(4)
            if found:
                row["router"]["commit"] = found
            cell = vm.attempt(vm.from_bench(row, expected_commit=commit))
            self.assertEqual((cell["status"], cell.get("reason")), ("valid", None))

    def test_help_gives_the_commit_rule(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), self.assertRaises(SystemExit):
            vm.main(["--help"])
        text = " ".join(out.getvalue().split())
        self.assertIn("-DKR_BUILD_COMMIT=<sha>", text)
        self.assertIn("(built before plan item 362) is accepted", text)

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

    def test_reject_duplicate_json_keys(self):
        samples = [
            '{"new_violations": ["short"], "new_violations": []}',
            '{"drc": {"violations": 1, "violations": 0}}',
            '{"commit": "' + "a" * 40 + '", "commit": "' + "b" * 40 + '"}',
        ]
        with tempfile.TemporaryDirectory() as tmp:
            for idx, text in enumerate(samples):
                path = Path(tmp) / f"dup_{idx}.json"
                path.write_text(text, encoding="utf-8")
                with self.subTest(idx=idx), self.assertRaisesRegex(ValueError, "Duplicate JSON key"):
                    vm.load(path)

    @mock.patch.object(vm, "check_program", mock.Mock())
    @mock.patch.object(vm, "check_kicad")
    @mock.patch.object(vm, "inputs", return_value=[])
    @mock.patch.object(vm.kr, "run_hidden")
    def test_collect_rejects_duplicate_keys_and_mixed_commits(self, run, _inputs, _check):
        boards = vm.development_boards()
        with self.assertRaisesRegex(ValueError, "40-character"):
            vm.collect(Path(__file__), Path("unused"), "short")

        def write_dup(cmd, check):
            path = Path(cmd[cmd.index("--json") + 1])
            row = json.dumps(dict(raw(0), board=next(iter(boards))))
            path.write_text("[" + row.replace('"new_violations": []', '"new_violations": ["short"], "new_violations": []', 1) + "]",
                            encoding="utf-8")

        run.side_effect = write_dup
        with tempfile.TemporaryDirectory() as tmp, self.assertRaisesRegex(ValueError, "Duplicate JSON key"):
            vm.collect(Path(__file__), Path(tmp) / "dup", "a" * 40)

        def write_mixed_commit(cmd, check):
            path = Path(cmd[cmd.index("--json") + 1])
            rows = [dict(raw(0), board=board, commit="a" * 40) for board in boards]
            if path.stem == "portfolio":
                rows[0] = dict(raw(20), board=rows[0]["board"], commit="b" * 40)
            path.write_text(json.dumps(rows), encoding="utf-8")

        run.side_effect = write_mixed_commit
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()):
            out = Path(tmp) / "mixed"
            code = vm.main(["--router", __file__, "--commit", "a" * 40, "--out", str(out)])
            result = vm.load(out / "matrix.json")
        self.assertEqual(code, 1)
        self.assertEqual(result["item_135"], "pending")
        self.assertEqual(result["summary"]["compared"], 28)
        self.assertEqual(result["summary"]["attempts"]["unverified"], 1)

    def test_reject_mixed_commits_and_unexpected_boards(self):
        boards = dict.fromkeys("ab", "demos")
        commit_a, commit_b = "a" * 40, "b" * 40
        runs = {"default": {"a": score(10, commit=commit_a), "b": score(10, commit=commit_a)},
                "other": {"a": score(15, commit=commit_b), "b": score(12, commit=commit_a)}}
        result = vm.compare(boards, runs)
        self.assertEqual(result["summary"]["compared"], 1)
        self.assertEqual(result["summary"]["totals"], {"default": 10, "other": 12})
        self.assertEqual(result["boards"]["a"]["attempts"]["other"]["status"], "unverified")
        self.assertEqual(result["boards"]["a"]["attempts"]["other"]["reason"], "different source commit")

        mixed_boards = {"default": {"a": score(10, commit=commit_a), "b": score(10, commit=commit_b)},
                        "other": {"a": score(12, commit=commit_a), "b": score(12, commit=commit_b)}}
        with self.assertRaisesRegex(ValueError, "Mixed source commits"):
            vm.compare(boards, mixed_boards)

        partial_commit = {"default": {"a": score(10, commit=commit_a), "b": score(10)},
                          "other": {"a": score(12, commit=commit_a), "b": score(12)}}
        with self.assertRaisesRegex(ValueError, "Mixed source commits"):
            vm.compare(boards, partial_commit)

        with self.assertRaisesRegex(ValueError, "Unexpected boards"):
            vm.compare({"a": "demos"}, {"default": {"a": score(10), "heldout_1": score(10)}})
        with self.assertRaisesRegex(ValueError, "board map"):
            vm.compare({"a": "demos"}, {"default": []})
        self.assertEqual(vm.attempt(score(10, commit="not-a-sha"))["status"], "unverified")

    def test_reject_malformed_and_unverified_drc_inputs(self):
        self.assertEqual(vm.attempt("bad")["status"], "unverified")
        self.assertEqual(vm.attempt(vm.from_bench("bad"))["status"], "unverified")
        self.assertEqual(vm.attempt(score(10, new_violations=0, violation_types={"short": 1}))["status"], "unverified")
        self.assertEqual(vm.attempt(score(10, new_violations=vm.DRC_TYPE_CAP,
                                          violation_types={"short": vm.DRC_TYPE_CAP}))["status"], "unverified")
        self.assertEqual(vm.attempt(score(10, new_violations=1, violation_types={"short": 1}))["status"], "dirty")

        for bad_index in ({}, ["bad"], [{"board": 7}]):
            with self.subTest(bad_index=bad_index), self.assertRaises(ValueError):
                vm.index(bad_index, {"a"})

        ok_row = raw(4)
        ok_row["off_board"] = {"router_agrees": True}
        ok_row["router"]["large_pages"] = {"status": "off"}
        ok_row["pour_nets"] = []
        ok_row["refill_baseline"] = False
        ok_row["refill_routed"] = True
        self.assertEqual(vm.attempt(vm.from_bench(ok_row))["status"], "valid")

        unverified_cases = [
            dict(drc={"signatures": [], "violations": False, "violation_types": {}}),
            dict(unrouted_baseline={"signatures": [], "violations": False, "violation_types": {}}),
            dict(drc={"signatures": ["clearance|u1"], "violations": 1, "violation_types": {"short": 1}},
                 unrouted_baseline={"signatures": ["clearance|u1"], "violations": 1, "violation_types": {"short": 1}}),
            dict(drc={"signatures": [{"bad": 1}], "violations": 1, "violation_types": {"short": 1}}),
            dict(drc={"signatures": [123], "violations": 1, "violation_types": {"short": 1}},
                 unrouted_baseline={"signatures": [123], "violations": 1, "violation_types": {"short": 1}}),
            dict(drc={"signatures": [""], "violations": 1, "violation_types": {"": 1}},
                 unrouted_baseline={"signatures": [""], "violations": 1, "violation_types": {"": 1}}),
            dict(score=["bad"]),
            dict(router=["bad"]),
            dict(drc=["bad"]),
            dict(unrouted_baseline=["bad"]),
            dict(copper=["bad"]),
            dict(off_board=["bad"]),
            dict(off_board={"router_agrees": 0}),
            dict(off_board={"router_agrees": 1}),
            dict(router=dict(raw(4)["router"], large_pages={"status": "partial"})),
            dict(pour_nets=["GND"]),
            dict(refill_baseline=True),
            dict(refill_routed=False),
            dict(drc=dict(signatures=[], violations=0, violation_types={})),
            dict(drc=dict(drc(), incomplete=True), new_violations=None),
            dict(score={"connections": False, "routed": 0, "unconnected": 0}),
            dict(commit="a" * 40, router=dict(raw(4)["router"], commit="b" * 40)),
        ]
        for idx, changes in enumerate(unverified_cases):
            with self.subTest(idx=idx):
                self.assertEqual(vm.attempt(vm.from_bench(dict(raw(4), **changes)))["status"], "unverified")

        self.assertEqual(vm.attempt(vm.from_bench(dict(raw(4), router_exit=False)))["status"], "failed")

    def test_screen_rejects_mixed_control_commits_and_unverified_or_incomplete_rows(self):
        boards = vm.development_boards()
        orig_load = vm.load

        def mixed_control(path):
            data = orig_load(path)
            if path == vm.ROOT / vm.CONTROLS["krt"]:
                data["commit"] = "69c26b7" + "f" * 33
            return data

        with mock.patch.object(vm, "load", side_effect=mixed_control), self.assertRaisesRegex(ValueError, "Wrong C12 control"):
            vm.screen(boards)

        def bool_delta(path):
            data = orig_load(path)
            if path == vm.ROOT / vm.C12:
                data["configs"]["pass_rollback"]["boards"][0]["delta_routed"] = False
            return data

        with mock.patch.object(vm, "load", side_effect=bool_delta), self.assertRaisesRegex(ValueError, "control mismatch"):
            vm.screen(boards)

        for label, mutate in [
            ("router_measure", lambda r: r.__setitem__("measure", "router")),
            ("large_pages_partial", lambda r: r.__setitem__("large_pages_status", "partial")),
            ("missing_new_drc", lambda r: r.pop("new_drc")),
        ]:
            def altered(path, fn=mutate):
                data = orig_load(path)
                if path == vm.ROOT / vm.C12:
                    fn(data["configs"]["pass_rollback"]["boards"][0])
                return data

            with self.subTest(label=label), mock.patch.object(vm, "load", side_effect=altered):
                result = vm.screen(boards)
                self.assertEqual(result["summary"]["compared"], 28)
                self.assertEqual(result["summary"]["excluded"], 1)
                self.assertEqual(result["boards"]["ecc83-pp"]["attempts"]["pass_rollback"]["status"], "unverified")

        def missing_board(path):
            data = orig_load(path)
            if path == vm.ROOT / vm.C12:
                data["configs"]["prune_unroutable"]["boards"].pop()
            return data

        with mock.patch.object(vm, "load", side_effect=missing_board), tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "incomplete"
            with contextlib.redirect_stdout(io.StringIO()):
                code = vm.main(["--screen", "--out", str(out)])
            result = vm.load(out / "matrix.json")
        self.assertEqual(code, 1)
        self.assertEqual(result["item_135"], "pending")
        self.assertEqual(result["summary"]["compared"], 28)
        self.assertEqual(result["summary"]["excluded"], 1)
        self.assertEqual(result["summary"]["attempts"]["skipped"], 1)


if __name__ == "__main__":
    unittest.main()
