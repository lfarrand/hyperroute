#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for Topola and GridLess external router adapters (Plan item 238)."""
import hashlib
import json
import os
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import benchmark_graph  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import other_routers as orr  # noqa: E402


class FakeGit:
    """Minimal git and cargo stub for offline Topola/GridLess manifest tests."""

    def __init__(self, tags=(), describe="2d92f8d", fail_urls=(), fail_build=False):
        self.tags = list(tags)
        self.describe = describe
        self.fail_urls = set(fail_urls)
        self.fail_build = fail_build
        self.calls = []

    def __call__(self, cmd, cwd=None):
        self.calls.append((list(cmd), cwd))
        if cmd[:2] == ["git", "ls-remote"]:
            if cmd[-1] in self.fail_urls:
                raise RuntimeError(f"unable to access '{cmd[-1]}': 504")
            return "".join(f"deadbeef\trefs/tags/{t}\n" for t in self.tags)
        if cmd[:2] == ["git", "clone"]:
            os.makedirs(os.path.join(cmd[-1], ".git"), exist_ok=True)
            return ""
        if "rev-parse" in cmd:
            return "2d92f8d\n"
        if "describe" in cmd:
            return self.describe + "\n"
        if cmd[0] == "cargo":
            if self.fail_build:
                raise RuntimeError("cargo build failed: compile error")
            rel = os.path.join(cwd, "target", "release")
            os.makedirs(rel, exist_ok=True)
            exe = ".exe" if os.name == "nt" else ""
            pkg = cmd[cmd.index("-p") + 1]
            bin_name = "topola" if pkg == "topola-cli" else "gridless"
            with open(os.path.join(rel, bin_name + exe), "wb") as f:
                f.write(f"fake-{bin_name}-bin".encode("utf-8"))
            return ""
        return ""


class TopolaAndGridLessManifestTests(unittest.TestCase):
    def test_specs_and_graph_registration(self):
        self.assertIn("topola", orr.ROUTERS)
        self.assertIn("gridless", orr.ROUTERS)
        self.assertEqual(orr.ROUTERS["topola"]["repo"], "https://codeberg.org/topola/topola.git")
        self.assertEqual(orr.ROUTERS["topola"]["mirrors"], ["https://github.com/mikwielgus/topola.git"])
        self.assertEqual(orr.ROUTERS["topola"]["licence"], "MIT")
        self.assertEqual(orr.ROUTERS["topola"]["build"], ["cargo", "build", "--release", "-p", "topola-cli"])
        self.assertEqual(kr.router_kind(orr.ROUTERS["topola"]["template"]), "template")

        self.assertEqual(orr.ROUTERS["gridless"]["repo"], "https://github.com/bat654321/GridLess.git")
        self.assertEqual(orr.ROUTERS["gridless"]["licence"], "MIT")
        self.assertEqual(orr.ROUTERS["gridless"]["build"], ["cargo", "build", "--release", "-p", "gridless-cli"])
        self.assertEqual(kr.router_kind(orr.ROUTERS["gridless"]["template"]), "template-pcb")

        self.assertEqual(list(benchmark_graph.NAMES), ["hyperroute", *orr.ROUTERS])
        self.assertEqual(benchmark_graph.NAMES["topola"], "Topola")
        self.assertEqual(benchmark_graph.NAMES["gridless"], "GridLess")

    def test_binary_paths_and_mirror_fallback(self):
        with tempfile.TemporaryDirectory(prefix="router dir ") as d:
            self.assertTrue(orr.router_binary_path("topola", d).endswith(("topola", "topola.exe")))
            self.assertTrue(orr.router_binary_path("gridless", d).endswith(("gridless", "gridless.exe")))

            # Primary Codeberg fails (504) -> falls back to official GitHub mirror.
            git = FakeGit(tags=[], describe="2d92f8d", fail_urls={"https://codeberg.org/topola/topola.git"})
            entry = orr.update_one("topola", orr.ROUTERS["topola"], d, runner=git)
            self.assertEqual(entry["source"], "https://codeberg.org/topola/topola")
            self.assertEqual(entry["mirror_used"], "https://github.com/mikwielgus/topola")
            self.assertEqual(entry["binary_sha256"], hashlib.sha256(b"fake-topola-bin").hexdigest())
            argv = kr.split_command(entry["template"])
            self.assertIn("run-topola", argv)
            self.assertEqual(argv[argv.index("--topola-dir") + 1], os.path.join(d, "topola"))
            self.assertIn("{dsn}", argv)
            self.assertIn("{ses}", argv)

            # All repos failing raises RuntimeError.
            git_all_fail = FakeGit(
                fail_urls={
                    "https://codeberg.org/topola/topola.git",
                    "https://github.com/mikwielgus/topola.git",
                },
            )
            with self.assertRaises(RuntimeError):
                orr.update_one("topola", orr.ROUTERS["topola"], d, runner=git_all_fail)

    def test_gridless_update_and_release_tag(self):
        with tempfile.TemporaryDirectory(prefix="router dir ") as d:
            git = FakeGit(tags=["v0.1.0", "v0.2.0"], describe="v0.2.0")
            entry = orr.update_one("gridless", orr.ROUTERS["gridless"], d, runner=git, releases=True)
            self.assertEqual(entry["label"], "gridless")
            self.assertEqual(entry["version"], "0.2.0")
            self.assertEqual(entry["licence"], "MIT")
            self.assertNotIn("mirror_used", entry)
            self.assertEqual(entry["binary_sha256"], hashlib.sha256(b"fake-gridless-bin").hexdigest())
            argv = kr.split_command(entry["template"])
            self.assertIn("run-gridless", argv)
            self.assertEqual(argv[argv.index("--gridless-dir") + 1], os.path.join(d, "gridless"))
            self.assertIn("{pcb}", argv)
            self.assertIn("{pcb_out}", argv)


class OutcomeSeparationTests(unittest.TestCase):
    """Verify build failure, crash, and time limit are reported as separate results."""

    def _make_fake_bin(self, root, label):
        rdir = os.path.join(root, label)
        rel = os.path.join(rdir, "target", "release")
        os.makedirs(rel, exist_ok=True)
        exe = ".exe" if os.name == "nt" else ""
        bpath = os.path.join(rel, label + exe)
        with open(bpath, "wb") as f:
            f.write(f"bin-{label}".encode("utf-8"))
        return rdir, bpath

    def test_update_reports_build_failure_separately(self):
        for label in ("topola", "gridless"):
            with self.subTest(router=label), tempfile.TemporaryDirectory() as d:
                git = FakeGit(fail_build=True)
                path, manifest = orr.update(d, only={label}, runner=git)
                self.assertEqual(manifest["routers"], [])
                self.assertIn(label, manifest["failed"])
                self.assertEqual(manifest["outcomes"][label]["outcome"], orr.OUTCOME_BUILD_FAILURE)
                self.assertEqual(manifest["outcomes"][label]["stage"], "build")
                self.assertEqual(orr.classify_result(manifest=manifest, label=label), orr.OUTCOME_BUILD_FAILURE)
                self.assertEqual(orr.load_manifest(path, 300), [])

    def test_adapters_separate_build_failure_crash_time_limit_and_ok(self):
        for label, runner_fn, ext in (
            ("topola", orr.run_topola, ".ses"),
            ("gridless", orr.run_gridless, ".kicad_pcb"),
        ):
            with self.subTest(router=label), tempfile.TemporaryDirectory() as d:
                inp = os.path.join(d, "board" + (".dsn" if label == "topola" else ".kicad_pcb"))
                with open(inp, "w", encoding="utf-8") as f:
                    f.write("(input)")

                # 1) Build failure: missing compiled binary.
                empty_dir = os.path.join(d, "unbuilt")
                os.makedirs(empty_dir, exist_ok=True)
                out_build = os.path.join(d, "build_fail" + ext)
                prov_build = os.path.join(d, "build_fail.route.json")
                rc_build = runner_fn(empty_dir, inp, out_build, time_limit=30, provenance_path=prov_build)
                self.assertEqual(rc_build, 127)
                self.assertFalse(os.path.exists(out_build))
                with open(prov_build, encoding="utf-8") as f:
                    pb = json.load(f)
                self.assertEqual(pb["outcome"], orr.OUTCOME_BUILD_FAILURE)
                self.assertEqual(pb["failed_stage"], "build")
                self.assertEqual(orr.classify_result(row={"provenance": pb}), orr.OUTCOME_BUILD_FAILURE)

                rdir, _ = self._make_fake_bin(d, label)

                # 1b) Build failure: binary cannot execute (OSError).
                prov_os = os.path.join(d, "os_fail.route.json")

                def raise_oserror(cmd, timeout):
                    raise OSError("Exec format error")

                rc_os = runner_fn(rdir, inp, out_build, time_limit=30, provenance_path=prov_os,
                                  stage_runner=raise_oserror)
                self.assertEqual(rc_os, 127)
                with open(prov_os, encoding="utf-8") as f:
                    pos = json.load(f)
                self.assertEqual(pos["outcome"], orr.OUTCOME_BUILD_FAILURE)
                self.assertEqual(pos["failed_stage"], "build")

                # 2) Crash: non-zero exit (Rust panic 101) — partial output must not be promoted.
                out_crash = os.path.join(d, "crash" + ext)
                prov_crash = os.path.join(d, "crash.route.json")

                def fake_panic(cmd, timeout):
                    staged = cmd[cmd.index("-o") + 1]
                    with open(staged, "w", encoding="utf-8") as f:
                        f.write("truncated")
                    return 101, "", "thread 'main' panicked"

                rc_crash = runner_fn(rdir, inp, out_crash, time_limit=30, provenance_path=prov_crash,
                                     stage_runner=fake_panic)
                self.assertEqual(rc_crash, 101)
                self.assertFalse(os.path.exists(out_crash))
                with open(prov_crash, encoding="utf-8") as f:
                    pc = json.load(f)
                self.assertEqual(pc["outcome"], orr.OUTCOME_CRASH)
                self.assertEqual(pc["exit_code"], 101)
                self.assertIsNone(pc["signal"])
                self.assertEqual(pc["failed_stage"], "route")
                self.assertEqual(orr.classify_result(row={"provenance": pc}), orr.OUTCOME_CRASH)

                # 2b) Crash: fatal signal (-11 SIGSEGV).
                prov_sig = os.path.join(d, "sig.route.json")

                def fake_sigsegv(cmd, timeout):
                    return -11, "", ""

                rc_sig = runner_fn(rdir, inp, out_crash, time_limit=30, provenance_path=prov_sig,
                                   stage_runner=fake_sigsegv)
                self.assertEqual(rc_sig, 139)
                with open(prov_sig, encoding="utf-8") as f:
                    ps = json.load(f)
                self.assertEqual(ps["outcome"], orr.OUTCOME_CRASH)
                self.assertEqual(ps["exit_code"], -11)
                self.assertEqual(ps["signal"], 11)
                self.assertEqual(orr.classify_result(row={"provenance": ps}), orr.OUTCOME_CRASH)

                # 3) Time limit: runner returns None.
                out_timeout = os.path.join(d, "timeout" + ext)
                prov_timeout = os.path.join(d, "timeout.route.json")

                def fake_timeout(cmd, timeout):
                    self.assertEqual(timeout, 15)
                    return None, "", ""

                rc_to = runner_fn(rdir, inp, out_timeout, time_limit=15, provenance_path=prov_timeout,
                                  stage_runner=fake_timeout)
                self.assertEqual(rc_to, 124)
                self.assertFalse(os.path.exists(out_timeout))
                with open(prov_timeout, encoding="utf-8") as f:
                    pt = json.load(f)
                self.assertEqual(pt["outcome"], orr.OUTCOME_TIME_LIMIT)
                self.assertTrue(pt["timed_out"])
                self.assertIsNone(pt["exit_code"])
                self.assertEqual(pt["failed_stage"], "route")
                self.assertEqual(orr.classify_result(row={"provenance": pt}), orr.OUTCOME_TIME_LIMIT)

                # 4) No output: exit 0 but wrote nothing.
                prov_empty = os.path.join(d, "empty.route.json")
                rc_empty = runner_fn(rdir, inp, out_timeout, time_limit=15, provenance_path=prov_empty,
                                     stage_runner=lambda cmd, timeout: (0, "", ""))
                self.assertEqual(rc_empty, 1)
                with open(prov_empty, encoding="utf-8") as f:
                    pe = json.load(f)
                self.assertEqual(pe["outcome"], orr.OUTCOME_NO_OUTPUT)

                # 5) Success: exit 0 with usable output.
                out_ok = os.path.join(d, "ok" + ext)
                prov_ok = os.path.join(d, "ok.route.json")
                body = '(session "board" (routes))' if label == "topola" else '(kicad_pcb (segment (uuid "u1")))'

                def fake_ok(cmd, timeout):
                    staged = cmd[cmd.index("-o") + 1]
                    with open(staged, "w", encoding="utf-8") as f:
                        f.write(body)
                    return 0, "done", ""

                rc_ok = runner_fn(rdir, inp, out_ok, time_limit=30, provenance_path=prov_ok,
                                  stage_runner=fake_ok)
                self.assertEqual(rc_ok, 0)
                self.assertTrue(os.path.isfile(out_ok))
                with open(prov_ok, encoding="utf-8") as f:
                    pok = json.load(f)
                self.assertEqual(pok["outcome"], orr.OUTCOME_OK)
                self.assertIsNone(pok["failed_stage"])
                self.assertEqual(pok["output_sha256"], hashlib.sha256(body.encode("utf-8")).hexdigest())
                self.assertIsNotNone(pok["copper_sha256"])
                self.assertEqual(orr.classify_result(row={"provenance": pok}), orr.OUTCOME_OK)

                # All four core outcomes must be strictly distinct values.
                distinct = {pb["outcome"], pc["outcome"], pt["outcome"], pok["outcome"]}
                self.assertEqual(distinct, {"build_failure", "crash", "time_limit", "ok"})

    def test_kicad_roundtrip_error_labels_for_build_crash_and_timeout(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "tiny.kicad_pcb")
            with open(board, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)")
            stripped = os.path.join(d, "tiny.stripped.kicad_pcb")
            dsn = os.path.join(d, "tiny.dsn")
            with open(stripped, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)")
            with open(dsn, "w", encoding="utf-8") as f:
                f.write("(pcb tiny)")

            cases = [
                ("build_failure", 127, {"backend": "cpu", "outcome": "build_failure", "failed_stage": "build", "stages": []}, "build_failure"),
                ("crash_exit", 101, {"backend": "cpu", "outcome": "crash", "exit_code": 101, "signal": None, "failed_stage": "route", "stages": []}, "crash (exit 101)"),
                ("crash_sig", 139, {"backend": "cpu", "outcome": "crash", "exit_code": -11, "signal": 11, "failed_stage": "route", "stages": []}, "crash (signal 11)"),
                ("time_limit", 124, {"backend": "cpu", "outcome": "time_limit", "timed_out": True, "failed_stage": "route", "stages": []}, "timeout"),
            ]
            for name, rc, prov_payload, expected_err in cases:
                with self.subTest(case=name):
                    outdir = os.path.join(d, name)
                    os.makedirs(outdir, exist_ok=True)
                    report_path = os.path.join(outdir, "tiny.route.json")

                    def fake_run_tree(cmd, timeout):
                        with open(report_path, "w", encoding="utf-8") as f:
                            json.dump(prov_payload, f)
                        return rc, "", ""

                    with mock.patch.object(kr, "prepare", return_value=(stripped, dsn)), \
                         mock.patch.object(kr, "project_rules", return_value=[]), \
                         mock.patch.object(kr, "drc", return_value={"violations": 0, "signatures": []}), \
                         mock.patch.object(kr, "run_tree", side_effect=fake_run_tree):
                        row = kr.run(board, outdir, "fake_topola --provenance {report} {dsn} {ses}", [])
                    self.assertEqual(row["error"], expected_err)
                    self.assertEqual(row["provenance"]["outcome"], prov_payload["outcome"])
                    if name == "time_limit":
                        self.assertTrue(row["timed_out"])


class RepeatabilityAndDispatchTests(unittest.TestCase):
    def test_repeatability_ses_and_pcb_with_uuid_variance(self):
        with tempfile.TemporaryDirectory() as d:
            ses1 = os.path.join(d, "a1.ses")
            ses2 = os.path.join(d, "a2.ses")
            ses3 = os.path.join(d, "a3.ses")
            for p, content in ((ses1, "(session a (wire 1))"), (ses2, "(session a (wire 1))"),
                               (ses3, "(session a (wire 2))")):
                with open(p, "w", encoding="utf-8") as f:
                    f.write(content)

            score_row = {
                "score": {"connections": 5, "routed": 5, "unconnected": 0, "off_board": 0},
                "copper": {"vias": 1, "tracks": 4, "track_mm": 10.0},
                "new_violations": [],
                "provenance": {"outcome": "ok"},
            }
            rep_same = orr.check_repeatability(score_row, score_row, ses1, ses2, is_pcb=False)
            self.assertTrue(rep_same["raw_identical"])
            self.assertTrue(rep_same["copper_identical"])
            self.assertTrue(rep_same["score_identical"])
            self.assertTrue(rep_same["deterministic"])

            rep_diff = orr.check_repeatability(score_row, score_row, ses1, ses3, is_pcb=False)
            self.assertFalse(rep_diff["raw_identical"])
            self.assertFalse(rep_diff["copper_identical"])
            self.assertFalse(rep_diff["deterministic"])

            # KiCad PCB differing only in UUIDs: raw_identical=False, copper_identical=True.
            pcb1 = os.path.join(d, "b1.kicad_pcb")
            pcb2 = os.path.join(d, "b2.kicad_pcb")
            with open(pcb1, "w", encoding="utf-8") as f:
                f.write('(kicad_pcb (segment (start 0 0) (end 1 1) (uuid "1111")))\n')
            with open(pcb2, "w", encoding="utf-8") as f:
                f.write('(kicad_pcb (segment (start 0 0) (end 1 1) (uuid "2222")))\n')
            rep_uuid = orr.check_repeatability(score_row, score_row, pcb1, pcb2, is_pcb=True)
            self.assertFalse(rep_uuid["raw_identical"])
            self.assertTrue(rep_uuid["copper_identical"])
            self.assertTrue(rep_uuid["score_identical"])
            self.assertFalse(rep_uuid["deterministic"])

            # Non-ok runs leave deterministic as None and record both outcomes.
            crash_row = {"error": "crash (exit 101)", "provenance": {"outcome": "crash"}}
            timeout_row = {"error": "timeout", "timed_out": True, "provenance": {"outcome": "time_limit"}}
            rep_fail = orr.check_repeatability(crash_row, timeout_row)
            self.assertIsNone(rep_fail["deterministic"])
            self.assertFalse(rep_fail["same_outcome"])
            self.assertEqual((rep_fail["outcome_1"], rep_fail["outcome_2"]), ("crash", "time_limit"))

    def test_classify_result_fallbacks_and_cli_dispatch(self):
        self.assertEqual(orr.classify_result(row={"timed_out": True}), orr.OUTCOME_TIME_LIMIT)
        self.assertEqual(orr.classify_result(row={"error": "build_failure"}), orr.OUTCOME_BUILD_FAILURE)
        self.assertEqual(orr.classify_result(row={"router_exit": 2}), orr.OUTCOME_CRASH)
        self.assertEqual(orr.classify_result(row={"score": {"routed": 1}}), orr.OUTCOME_OK)
        self.assertEqual(orr.classify_result(row={}), orr.OUTCOME_NO_OUTPUT)
        self.assertEqual(orr.classify_result(manifest={"failed": {"topola": "boom"}}, label="topola"),
                         orr.OUTCOME_BUILD_FAILURE)
        self.assertEqual(orr.classify_result(manifest={"failed": {}}, label="topola"), orr.OUTCOME_OK)
        self.assertIsNone(orr.canonical_copper_sha256("/no/such/path", is_pcb=True))

        with mock.patch.object(orr, "run_topola", return_value=0) as m_top:
            rc = orr.main(["run-topola", "--topola-dir", "/tmp/t", "--time-limit", "120",
                           "--provenance", "/tmp/p.json", "a.dsn", "a.ses"])
            self.assertEqual(rc, 0)
            m_top.assert_called_once_with("/tmp/t", "a.dsn", "a.ses", time_limit=120.0, provenance_path="/tmp/p.json")

        with mock.patch.object(orr, "run_gridless", return_value=0) as m_gl:
            rc = orr.main(["run-gridless", "--gridless-dir", "/tmp/g", "--time-limit", "120",
                           "--provenance", "/tmp/p.json", "a.kicad_pcb", "b.kicad_pcb"])
            self.assertEqual(rc, 0)
            m_gl.assert_called_once_with("/tmp/g", "a.kicad_pcb", "b.kicad_pcb",
                                         time_limit=120.0, provenance_path="/tmp/p.json")


if __name__ == "__main__":
    unittest.main()
