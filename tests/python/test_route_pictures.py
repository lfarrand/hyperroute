#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit, workflow, and live KiCad 10.0.9 tests for `tools/route_pictures.py` (plan item 323)."""
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import route_pictures as rp  # noqa: E402
import visual_report as vr  # noqa: E402

WORKFLOW_PATH = os.path.join(ROOT, ".github", "workflows", "route-pictures.yml")
CI_PATH = os.path.join(ROOT, ".github", "workflows", "ci.yml")
AGENTS_PATH = os.path.join(ROOT, "AGENTS.md")


def _sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def _read_text(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def _read_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def _make_pcb_text(*, sig_mid_y=10.0, add_via=False):
    via_line = (
        '\t(via (at 20 10) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1) (uuid "v-1"))\n'
        if add_via else ""
    )
    return (
        '(kicad_pcb (version 20240108) (generator "test")\n'
        '\t(layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))\n'
        '\t(net 0 "")\n'
        '\t(net 1 "SIG_A")\n'
        '\t(net 2 "GND")\n'
        '\t(gr_rect (start 0 0) (end 40 25) (layer "Edge.Cuts") (stroke (width 0.1)))\n'
        '\t(footprint "R_0603" (layer "F.Cu") (at 10 10)\n'
        '\t\t(property "Reference" "R1")\n'
        '\t\t(pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG_A"))\n'
        '\t\t(pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 2 "GND"))\n'
        '\t)\n'
        '\t(footprint "R_0603" (layer "F.Cu") (at 30 10)\n'
        '\t\t(property "Reference" "R2")\n'
        '\t\t(pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG_A"))\n'
        '\t\t(pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 2 "GND"))\n'
        '\t)\n'
        f'\t(segment (start 10 10) (end 20 {sig_mid_y}) (width 0.25) (layer "F.Cu") (net 1) (uuid "s-1"))\n'
        f'\t(segment (start 20 {sig_mid_y}) (end 30 10) (width 0.25) (layer "F.Cu") (net 1) (uuid "s-2"))\n'
        f'{via_line}'
        ')\n'
    )


def _write_fake_board_set(root_dir, names=("ecc83-pp", "complex_hierarchy", "pic_programmer", "StickHub", "interf_u")):
    paths = []
    for name in names:
        pcb = os.path.join(root_dir, f"{name}.kicad_pcb")
        pro = os.path.join(root_dir, f"{name}.kicad_pro")
        with open(pcb, "w", encoding="utf-8", newline="\n") as f:
            f.write(_make_pcb_text())
        with open(pro, "w", encoding="utf-8", newline="\n") as f:
            f.write(f'{{"board": "{name}"}}\n')
        paths.append(pcb)
    return paths


def _assert_offline_html(testcase, html_text, *, allow_svg_xmlns=False):
    testcase.assertNotIn("<script", html_text.lower())
    cleaned = html_text
    if allow_svg_xmlns:
        cleaned = cleaned.replace('xmlns="http://www.w3.org/2000/svg"', "")
    testcase.assertIsNone(re.search(r"https?://", cleaned, re.IGNORECASE), "unexpected external URL in offline HTML")


def _git(cwd, *args):
    proc = subprocess.run(["git", *args], cwd=cwd, capture_output=True, text=True, check=True)
    return proc.stdout.strip()


class ValidationTests(unittest.TestCase):
    def test_validate_pr_number(self):
        self.assertEqual(rp.validate_pr_number(""), "")
        self.assertEqual(rp.validate_pr_number("  "), "")
        self.assertEqual(rp.validate_pr_number("42"), "42")
        for bad in ("0", "-1", "12a", "12; rm -rf /", "refs/pull/1/head"):
            with self.subTest(bad=bad):
                with self.assertRaises(rp.RoutePicturesError):
                    rp.validate_pr_number(bad)

    def test_validate_git_ref(self):
        for ok in ("main", "feature/route-1", "deadbeef" * 5, "v0.3.0-rc1", "refs/heads/main"):
            self.assertEqual(rp.validate_git_ref(ok), ok)
        for bad in ("", "  ", "--upload-pack=sh", "a..b", "a@{0}", "a b", "bad;id", "ref/", "ref.lock", "a$b"):
            with self.subTest(bad=bad):
                with self.assertRaises(rp.RoutePicturesError):
                    rp.validate_git_ref(bad)

    def test_resolve_commits_rejects_conflicting_or_missing_head(self):
        with self.assertRaisesRegex(rp.RoutePicturesError, "not both"):
            rp.resolve_commits(".", base_ref="main", head_ref="feat", pr_number="12")
        with self.assertRaisesRegex(rp.RoutePicturesError, "specify pr_number or head_ref"):
            rp.resolve_commits(".", base_ref="main", head_ref="", pr_number="")


class GitAndBuildTests(unittest.TestCase):
    def _init_repo(self, folder):
        _git(folder, "init", "-b", "main")
        _git(folder, "config", "user.name", "Test User")
        _git(folder, "config", "user.email", "test@example.invalid")
        with open(os.path.join(folder, "a.txt"), "w", encoding="utf-8") as f:
            f.write("base\n")
        _git(folder, "add", "a.txt")
        _git(folder, "commit", "-m", "base")
        base_sha = _git(folder, "rev-parse", "HEAD")

        _git(folder, "checkout", "-b", "feature")
        with open(os.path.join(folder, "a.txt"), "w", encoding="utf-8") as f:
            f.write("head\n")
        _git(folder, "add", "a.txt")
        _git(folder, "commit", "-m", "feature")
        head_sha = _git(folder, "rev-parse", "HEAD")

        _git(folder, "checkout", "main")
        with open(os.path.join(folder, "b.txt"), "w", encoding="utf-8") as f:
            f.write("main advance\n")
        _git(folder, "add", "b.txt")
        _git(folder, "commit", "-m", "advance main")
        main_sha = _git(folder, "rev-parse", "HEAD")
        return base_sha, head_sha, main_sha

    def test_resolve_commits_and_prepare_worktrees_local_and_fetch(self):
        with tempfile.TemporaryDirectory() as tmp:
            remote_dir = os.path.join(tmp, "remote.git")
            repo_dir = os.path.join(tmp, "repo")
            work_dir = os.path.join(tmp, "work")
            os.makedirs(repo_dir)
            base_sha, head_sha, main_sha = self._init_repo(repo_dir)

            same = rp.resolve_commits(repo_dir, base_ref="main", head_ref="main", fetch=False)
            self.assertEqual(same.base_commit, main_sha)
            self.assertEqual(same.head_commit, main_sha)

            pair = rp.resolve_commits(repo_dir, base_ref="main", head_ref="feature", fetch=False)
            self.assertEqual(pair.base_commit, base_sha)
            self.assertEqual(pair.head_commit, head_sha)

            meta_path, meta = rp.prepare_worktrees(repo_dir, pair, work_dir)
            self.assertTrue(os.path.isfile(meta_path))
            self.assertEqual(_git(meta["base_src"], "rev-parse", "HEAD"), base_sha)
            self.assertEqual(_git(meta["head_src"], "rev-parse", "HEAD"), head_sha)
            meta_path2, _ = rp.prepare_worktrees(repo_dir, pair, work_dir)
            self.assertEqual(meta_path, meta_path2)
            rp.remove_worktrees(repo_dir, work_dir)
            self.assertFalse(os.path.exists(meta["base_src"]))

            _git(tmp, "clone", "--bare", repo_dir, remote_dir)
            _git(remote_dir, "update-ref", "refs/pull/77/head", head_sha)
            clone_dir = os.path.join(tmp, "clone")
            _git(tmp, "clone", remote_dir, clone_dir)
            pr_pair = rp.resolve_commits(clone_dir, base_ref="main", pr_number="77", fetch=True)
            self.assertEqual(pr_pair.base_commit, base_sha)
            self.assertEqual(pr_pair.head_commit, head_sha)
            self.assertEqual(pr_pair.pr_number, "77")

            local_pair = rp.resolve_commits(
                clone_dir, base_ref=main_sha, head_ref=main_sha, fetch=True,
            )
            self.assertEqual(local_pair.base_commit, main_sha)
            self.assertEqual(local_pair.head_commit, main_sha)

    def test_build_router_success_and_failure_modes(self):
        with tempfile.TemporaryDirectory() as tmp:
            src_dir = os.path.join(tmp, "src")
            build_dir = os.path.join(tmp, "build")
            os.makedirs(src_dir)
            os.makedirs(build_dir)
            seen_cmds = []

            def fake_run_ok(cmd, **_kwargs):
                seen_cmds.append(cmd)
                if "--build" in cmd:
                    with open(os.path.join(build_dir, "hyperroute"), "wb") as f:
                        f.write(b"fake-bin")
                return subprocess.CompletedProcess(cmd, 0, stdout="ok", stderr="")

            with mock.patch.object(rp.shutil, "which", side_effect=lambda name: f"/usr/bin/{name}"), \
                 mock.patch.object(rp.kr, "run_hidden", side_effect=fake_run_ok):
                exe = rp.build_router(src_dir, build_dir, side="head", commit="abcdef1234567890", jobs=2, use_ccache=True)
            self.assertTrue(exe.endswith("hyperroute"))
            self.assertIn("-G", seen_cmds[0])
            self.assertIn("-DCMAKE_CXX_COMPILER_LAUNCHER=ccache", seen_cmds[0])

            def fake_run_fail(cmd, **_kwargs):
                if "--build" in cmd:
                    return subprocess.CompletedProcess(cmd, 2, stdout="", stderr="compiler error in router.cpp")
                return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

            with mock.patch.object(rp.shutil, "which", return_value=None), \
                 mock.patch.object(rp.kr, "run_hidden", side_effect=fake_run_fail):
                with self.assertRaisesRegex(rp.RoutePicturesError, r"build base hyperroute \(111122223333\).*router\.cpp"):
                    rp.build_router(src_dir, os.path.join(tmp, "b2"), side="base", commit="1111222233334444")

            empty_build = os.path.join(tmp, "empty-build")
            os.makedirs(empty_build)
            with mock.patch.object(rp.shutil, "which", return_value=None), \
                 mock.patch.object(rp.kr, "run_hidden", return_value=subprocess.CompletedProcess([], 0, "", "")):
                with self.assertRaisesRegex(rp.RoutePicturesError, "produced no router binary"):
                    rp.build_router(src_dir, empty_build, side="head", commit="9999888877776666")

    def test_demo_board_discovery_and_kicad_version(self):
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(rp.RoutePicturesError):
                rp.find_demo_root(os.path.join(tmp, "missing"))
            with self.assertRaisesRegex(rp.RoutePicturesError, "missing small demo board"):
                rp.resolve_small_demo_boards(tmp)
            for rel in rp.SMALL_DEMOS:
                full = os.path.join(tmp, *rel.split("/"))
                os.makedirs(os.path.dirname(full), exist_ok=True)
                with open(full, "w", encoding="utf-8") as f:
                    f.write("(kicad_pcb)")
            found = rp.resolve_small_demo_boards(tmp)
            self.assertEqual(len(found), 5)

        with mock.patch.object(rp.shutil, "which", return_value="/usr/bin/kicad-cli"), \
             mock.patch.object(rp.kr, "run_hidden", return_value=subprocess.CompletedProcess([], 0, "10.0.9\n", "")):
            self.assertEqual(rp.detect_kicad_version(), "10.0.9")
        with mock.patch.object(rp.shutil, "which", return_value=None):
            self.assertEqual(rp.detect_kicad_version(), "unknown")


class ComparisonAndErrorTests(unittest.TestCase):
    def _make_fakes(
        self,
        *,
        changed_boards=(),
        fail_prepare_board=None,
        fail_route_board=None,
        fail_route_side=None,
        fail_route_mode="error",
        fail_materialize_board=None,
    ):
        def fake_prepare(board_path, shared_dir):
            name = os.path.splitext(os.path.basename(board_path))[0]
            if fail_prepare_board == name:
                raise RuntimeError("prepare crashed")
            stripped = os.path.join(shared_dir, f"{name}.kicad_pcb")
            dsn = os.path.join(shared_dir, f"{name}.dsn")
            with open(stripped, "w", encoding="utf-8", newline="\n") as f:
                f.write(_make_pcb_text())
            with open(dsn, "w", encoding="utf-8", newline="\n") as f:
                f.write(f"(pcb {name})\n")
            return stripped, dsn, []

        def fake_route(dsn_path, side_dir, router, rule_options, router_args, route_timeout, board_name, side):
            if fail_route_board == board_name and fail_route_side == side:
                if fail_route_mode == "exception":
                    raise RuntimeError("boom during route")
                if fail_route_mode == "missing_ses":
                    return {"ses": os.path.join(side_dir, "missing.ses"), "route_json": None, "route_data": None}
                raise rp.RoutePicturesError(f"route failed on {board_name} ({side}): router exited with 1")
            changed = side == "head" and (board_name in changed_boards)
            ses_path = os.path.join(side_dir, f"{board_name}.ses")
            route_json = os.path.join(side_dir, f"{board_name}.route.json")
            with open(ses_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(f"(session {board_name} {'changed' if changed else 'base'})\n")
            route_data = {"connections": 2, "connections_routed": 2, "connections_off_board": 0}
            with open(route_json, "w", encoding="utf-8", newline="\n") as f:
                json.dump(route_data, f)
            return {
                "ses": ses_path,
                "route_json": route_json,
                "route_data": route_data,
                "router_exit": 0,
                "route_seconds": 0.12,
            }

        def fake_materialize(stripped_pcb, shared_dir, base_route, head_route, board_name):
            if fail_materialize_board == board_name:
                raise RuntimeError("import failed")
            out = {}
            for side, rinfo in (("base", base_route), ("head", head_route)):
                side_dir = os.path.dirname(rinfo["ses"])
                changed = side == "head" and (board_name in changed_boards)
                routed_pcb = os.path.join(side_dir, f"{board_name}.routed.kicad_pcb")
                drc_json = os.path.join(side_dir, f"{board_name}.routed.drc.json")
                with open(routed_pcb, "w", encoding="utf-8", newline="\n") as f:
                    f.write(_make_pcb_text(sig_mid_y=15.0 if changed else 10.0, add_via=changed))
                with open(drc_json, "w", encoding="utf-8", newline="\n") as f:
                    json.dump({"violations": [], "unconnected_items": []}, f)
                out[side] = {
                    "routed_pcb": routed_pcb,
                    "drc_json": drc_json,
                    "metrics": {
                        "routed": 2,
                        "connections": 2,
                        "unconnected": 0,
                        "off_board": 0,
                        "vias": 1 if changed else 0,
                        "track_mm": 24.5 if changed else 20.0,
                        "new_drc_violations": 0,
                        "route_seconds": 0.12,
                    },
                }
            return out

        return fake_prepare, fake_route, fake_materialize

    def test_same_commit_reports_all_five_boards_unchanged(self):
        with tempfile.TemporaryDirectory() as tmp:
            boards = _write_fake_board_set(tmp)
            out_dir = os.path.join(tmp, "out")
            prep, route, mat = self._make_fakes()
            mat_calls = []
            report_calls = []

            def spy_mat(*args):
                mat_calls.append(args)
                return mat(*args)

            def spy_report(*args, **kwargs):
                report_calls.append((args, kwargs))
                return vr.generate_visual_report(*args, **kwargs)

            idx = rp.route_and_compare_boards(
                boards,
                base_router="BASE_BIN",
                head_router="HEAD_BIN",
                base_commit="1111111111111111111111111111111111111111",
                head_commit="1111111111111111111111111111111111111111",
                out_dir=out_dir,
                kicad_version="10.0.9",
                prepare_fn=prep,
                route_fn=route,
                materialize_fn=spy_mat,
                report_generator=spy_report,
            )
            self.assertEqual(mat_calls, [])
            self.assertEqual(report_calls, [])
            self.assertEqual(idx["counts"], {"total": 5, "changed": 0, "unchanged": 5, "failed": 0})
            self.assertEqual(idx["unchanged_boards"], ["ecc83-pp", "complex_hierarchy", "pic_programmer", "StickHub", "interf_u"])
            self.assertEqual(idx["changed_boards"], [])
            self.assertEqual(idx["failed_boards"], [])

            html_text = _read_text(os.path.join(out_dir, "index.html"))
            md_text = _read_text(os.path.join(out_dir, "summary.md"))
            _assert_offline_html(self, html_text, allow_svg_xmlns=False)
            self.assertIn("1111111111111111111111111111111111111111", html_text)
            self.assertIn('data-all-unchanged="true"', html_text)
            for entry in idx["boards"]:
                self.assertIn(entry["board"], html_text)
                self.assertIn(entry["board"], md_text)
                self.assertIn(entry["inputs"]["board"]["sha256"], html_text)
                self.assertIn(entry["inputs"]["dsn"]["sha256"], html_text)
                self.assertIn(entry["sessions"]["base_sha256"], html_text)
                self.assertEqual(entry["sessions"]["base_sha256"], entry["sessions"]["head_sha256"])

    def test_changed_board_generates_visual_report_with_provenance(self):
        with tempfile.TemporaryDirectory() as tmp:
            boards = _write_fake_board_set(tmp)
            out_dir = os.path.join(tmp, "out")
            base_sha = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
            head_sha = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
            prep, route, mat = self._make_fakes(changed_boards=("pic_programmer",))
            idx = rp.route_and_compare_boards(
                boards,
                base_router="BASE_BIN",
                head_router="HEAD_BIN",
                base_commit=base_sha,
                head_commit=head_sha,
                out_dir=out_dir,
                pr_number="323",
                kicad_version="10.0.9",
                prepare_fn=prep,
                route_fn=route,
                materialize_fn=mat,
            )
            self.assertEqual(idx["counts"], {"total": 5, "changed": 1, "unchanged": 4, "failed": 0})
            self.assertEqual(idx["changed_boards"], ["pic_programmer"])
            self.assertEqual(idx["unchanged_boards"], ["ecc83-pp", "complex_hierarchy", "StickHub", "interf_u"])

            diff_html_path = os.path.join(out_dir, "pic_programmer.diff.html")
            diff_json_path = os.path.join(out_dir, "pic_programmer.diff.json")
            self.assertTrue(os.path.isfile(diff_html_path))
            self.assertTrue(os.path.isfile(diff_json_path))
            self.assertFalse(os.path.exists(os.path.join(out_dir, "ecc83-pp.diff.html")))

            diff_html = _read_text(diff_html_path)
            _assert_offline_html(self, diff_html, allow_svg_xmlns=True)
            svgs = re.findall(r"<svg\b[^>]*>.*?</svg>", diff_html, flags=re.S)
            self.assertGreaterEqual(len(svgs), 2)
            for raw in svgs:
                ET.fromstring(raw)

            pic_entry = next(b for b in idx["boards"] if b["board"] == "pic_programmer")
            self.assertIn("SIG_A", pic_entry["diff"]["net_names"])
            self.assertIn('id="panel-route-provenance"', diff_html)
            self.assertIn('href="index.html"', diff_html)
            self.assertIn("#323", diff_html)
            self.assertIn(base_sha, diff_html)
            self.assertIn(head_sha, diff_html)
            self.assertIn(pic_entry["inputs"]["board"]["sha256"], diff_html)
            self.assertIn(pic_entry["inputs"]["dsn"]["sha256"], diff_html)
            self.assertIn(pic_entry["sessions"]["base_sha256"], diff_html)
            self.assertIn(pic_entry["sessions"]["head_sha256"], diff_html)
            self.assertNotEqual(pic_entry["sessions"]["base_sha256"], pic_entry["sessions"]["head_sha256"])

            diff_json = _read_json(diff_json_path)
            self.assertEqual(diff_json["html_sha256"], _sha256_bytes(diff_html.encode("utf-8")))
            self.assertEqual(diff_json["route_pictures"]["base_commit"], base_sha)
            self.assertEqual(diff_json["route_pictures"]["head_commit"], head_sha)
            self.assertEqual(diff_json["route_pictures"]["pr_number"], "323")

            index_html = _read_text(os.path.join(out_dir, "index.html"))
            _assert_offline_html(self, index_html, allow_svg_xmlns=False)
            self.assertIn('href="pic_programmer.diff.html"', index_html)
            for name in ("ecc83-pp", "complex_hierarchy", "StickHub", "interf_u"):
                self.assertIn(name, index_html)

    def test_route_prepare_import_and_comparison_failures_name_board(self):
        with tempfile.TemporaryDirectory() as tmp:
            dsn = os.path.join(tmp, "StickHub.dsn")
            with open(dsn, "w", encoding="utf-8") as f:
                f.write("(pcb StickHub)\n")
            with mock.patch.object(rp.kr, "router_command", return_value=("hyperroute", ["fake"])), \
                 mock.patch.object(rp.kr, "run_tree", return_value=(None, "", "")):
                with self.assertRaisesRegex(rp.RoutePicturesError, r"StickHub \(head\): router timed out"):
                    rp._default_route_side(dsn, tmp, "bin", [], [], 10, "StickHub", "head")
            with mock.patch.object(rp.kr, "router_command", return_value=("hyperroute", ["fake"])), \
                 mock.patch.object(rp.kr, "run_tree", return_value=(1, "", "fatal error")):
                with self.assertRaisesRegex(rp.RoutePicturesError, r"StickHub \(base\): router exited with 1: fatal error"):
                    rp._default_route_side(dsn, tmp, "bin", [], [], 10, "StickHub", "base")

        scenarios = [
            {"fail_prepare_board": "StickHub"},
            {"fail_route_board": "StickHub", "fail_route_side": "base", "fail_route_mode": "error"},
            {"fail_route_board": "StickHub", "fail_route_side": "head", "fail_route_mode": "exception"},
            {"fail_route_board": "StickHub", "fail_route_side": "base", "fail_route_mode": "missing_ses"},
            {"fail_route_board": "StickHub", "fail_route_side": "head", "fail_route_mode": "missing_ses"},
            {"changed_boards": ("StickHub",), "fail_materialize_board": "StickHub"},
        ]
        for cfg in scenarios:
            with self.subTest(cfg=cfg), tempfile.TemporaryDirectory() as tmp:
                boards = _write_fake_board_set(tmp, names=("ecc83-pp", "StickHub"))
                out_dir = os.path.join(tmp, "out")
                prep, route, mat = self._make_fakes(**cfg)
                idx = rp.route_and_compare_boards(
                    boards,
                    base_router="BASE_BIN",
                    head_router="HEAD_BIN",
                    base_commit="111111111111",
                    head_commit="222222222222",
                    out_dir=out_dir,
                    kicad_version="10.0.9",
                    prepare_fn=prep,
                    route_fn=route,
                    materialize_fn=mat,
                )
                self.assertEqual(idx["failed_boards"], ["StickHub"])
                self.assertEqual(idx["unchanged_boards"], ["ecc83-pp"])
                err_buf = io.StringIO()
                out_buf = io.StringIO()
                with mock.patch.object(sys, "stderr", err_buf), mock.patch.object(sys, "stdout", out_buf):
                    rc = rp._finish_index(idx)
                self.assertEqual(rc, 1)
                self.assertIn("StickHub", err_buf.getvalue())
                self.assertIn("StickHub", _read_text(os.path.join(out_dir, "index.html")))
                self.assertIn("StickHub", _read_text(os.path.join(out_dir, "summary.md")))

        for bad_gen, expected_text in (
            (mock.Mock(side_effect=vr.VisualReportError("corrupt board")), "comparison failed on pic_programmer"),
            (mock.Mock(return_value={}), "visual_report produced no output"),
        ):
            with self.subTest(expected=expected_text), tempfile.TemporaryDirectory() as tmp:
                boards = _write_fake_board_set(tmp, names=("pic_programmer",))
                out_dir = os.path.join(tmp, "out")
                prep, route, mat = self._make_fakes(changed_boards=("pic_programmer",))
                idx = rp.route_and_compare_boards(
                    boards,
                    base_router="BASE_BIN",
                    head_router="HEAD_BIN",
                    base_commit="111111111111",
                    head_commit="222222222222",
                    out_dir=out_dir,
                    kicad_version="10.0.9",
                    prepare_fn=prep,
                    route_fn=route,
                    materialize_fn=mat,
                    report_generator=bad_gen,
                )
                self.assertEqual(idx["failed_boards"], ["pic_programmer"])
                self.assertIn(expected_text, idx["boards"][0]["error"])

    def test_board_list_validation_and_cli_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaisesRegex(rp.RoutePicturesError, "no boards"):
                rp.route_and_compare_boards(
                    [], base_router="A", head_router="B", base_commit="1", head_commit="2", out_dir=tmp,
                )
            with self.assertRaisesRegex(rp.RoutePicturesError, "duplicate board name"):
                rp.route_and_compare_boards(
                    [os.path.join(tmp, "a", "dup.kicad_pcb"), os.path.join(tmp, "b", "dup.kicad_pcb")],
                    base_router="A", head_router="B", base_commit="1", head_commit="2", out_dir=tmp,
                )

            err_buf = io.StringIO()
            with mock.patch.object(sys, "stderr", err_buf):
                rc = rp.main([
                    "compare",
                    "--base-router", "A",
                    "--head-router", "B",
                    "--base-commit", "111",
                    "--head-commit", "222",
                    "--out", os.path.join(tmp, "out"),
                    "--pr-number", "not-a-number",
                    "--boards", os.path.join(tmp, "missing.kicad_pcb"),
                ])
            self.assertEqual(rc, 1)
            self.assertIn("invalid pull request number", err_buf.getvalue())

            err_buf = io.StringIO()
            with mock.patch.object(sys, "stderr", err_buf):
                rc = rp.main(["run-prepared", "--work-dir", tmp, "--out", os.path.join(tmp, "out2")])
            self.assertEqual(rc, 1)
            self.assertIn("commits metadata not found", err_buf.getvalue())

            prep, route, mat = self._make_fakes()
            out_missing = os.path.join(tmp, "out-missing")
            idx_missing = rp.route_and_compare_boards(
                [os.path.join(tmp, "ghost_board.kicad_pcb")],
                base_router="BASE_BIN",
                head_router="HEAD_BIN",
                base_commit="111",
                head_commit="222",
                out_dir=out_missing,
                kicad_version="10.0.9",
                prepare_fn=prep,
                route_fn=route,
                materialize_fn=mat,
            )
            self.assertEqual(idx_missing["failed_boards"], ["ghost_board"])
            self.assertIn("ghost_board", idx_missing["boards"][0]["error"])

            bad_html = os.path.join(tmp, "bad.html")
            with open(bad_html, "w", encoding="utf-8") as f:
                f.write("<html><body>no header</body></html>")
            with self.assertRaisesRegex(rp.RoutePicturesError, "no </header>"):
                rp.inject_provenance_panel(
                    bad_html,
                    {
                        "board": "demo",
                        "inputs": {"board": None, "project": None, "custom_rules": None, "dsn": None},
                        "sessions": {"base_sha256": "a", "head_sha256": "b"},
                        "base": {},
                        "head": {},
                    },
                    base_commit="111",
                    head_commit="222",
                    pr_number="",
                    kicad_version="10.0.9",
                )

    def test_cli_subcommands_happy_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo_dir = os.path.join(tmp, "repo")
            work_dir = os.path.join(tmp, "work")
            out_dir = os.path.join(tmp, "out")
            os.makedirs(repo_dir)
            _git(repo_dir, "init", "-b", "main")
            _git(repo_dir, "config", "user.name", "Test User")
            _git(repo_dir, "config", "user.email", "test@example.invalid")
            with open(os.path.join(repo_dir, "f.txt"), "w", encoding="utf-8") as f:
                f.write("x\n")
            _git(repo_dir, "add", "f.txt")
            _git(repo_dir, "commit", "-m", "init")
            sha = _git(repo_dir, "rev-parse", "HEAD")

            out_buf = io.StringIO()
            with mock.patch.object(sys, "stdout", out_buf):
                rc = rp.main([
                    "prepare-worktrees",
                    "--repo", repo_dir,
                    "--work-dir", work_dir,
                    "--base-ref", "main",
                    "--default-head", sha,
                ])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(out_buf.getvalue())["base_commit"], sha)

            boards = _write_fake_board_set(tmp, names=("ecc83-pp",))
            prep, route, mat = self._make_fakes()
            out_buf = io.StringIO()
            with mock.patch.object(rp, "build_router", side_effect=["BASE_BIN", "HEAD_BIN"]), \
                 mock.patch.object(rp, "_default_prepare", side_effect=lambda bp, sd, _r: prep(bp, sd)), \
                 mock.patch.object(rp, "_default_route_side", side_effect=route), \
                 mock.patch.object(rp, "_default_materialize_changed", side_effect=lambda *a: mat(*a[:5])), \
                 mock.patch.object(rp, "detect_kicad_version", return_value="10.0.9"), \
                 mock.patch.object(sys, "stdout", out_buf):
                rc = rp.main([
                    "run-prepared",
                    "--work-dir", work_dir,
                    "--out", out_dir,
                    "--boards", *boards,
                ])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(out_buf.getvalue())["counts"]["unchanged"], 1)

            out_buf = io.StringIO()
            with mock.patch.object(rp, "_default_prepare", side_effect=lambda bp, sd, _r: prep(bp, sd)), \
                 mock.patch.object(rp, "_default_route_side", side_effect=route), \
                 mock.patch.object(rp, "_default_materialize_changed", side_effect=lambda *a: mat(*a[:5])), \
                 mock.patch.object(rp, "detect_kicad_version", return_value="10.0.9"), \
                 mock.patch.object(sys, "stdout", out_buf):
                rc = rp.main([
                    "compare",
                    "--base-router", "BASE_BIN",
                    "--head-router", "HEAD_BIN",
                    "--base-commit", sha,
                    "--head-commit", sha,
                    "--out", os.path.join(tmp, "out-cmp"),
                    "--boards", *boards,
                ])
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(out_buf.getvalue())["counts"]["unchanged"], 1)
            rp.remove_worktrees(repo_dir, work_dir)


class WorkflowSecurityTests(unittest.TestCase):
    def setUp(self):
        self.workflow = _read_text(WORKFLOW_PATH)
        self.code = "\n".join(line for line in self.workflow.splitlines() if not line.lstrip().startswith("#"))

    def test_trigger_is_workflow_dispatch_only_and_never_pull_request_target(self):
        self.assertNotIn("pull_request_target", self.code)
        m = re.search(r"^on:[^\n]*\n((?:[ ]+[^\n]*\n|\s*\n)*)", self.code + "\n", re.M)
        self.assertIsNotNone(m)
        triggers = re.findall(r"^  (\w+):", m.group(1), re.M)
        self.assertEqual(triggers, ["workflow_dispatch"])

    def test_permissions_are_contents_read_only(self):
        self.assertRegex(self.code, r"(?m)^permissions:\n  contents: read\n")
        self.assertNotIn(": write", self.code)
        self.assertNotIn("pull-requests:", self.code)
        self.assertNotIn("git push", self.code)

    def test_inputs_passed_via_env_not_interpolated_in_run_blocks(self):
        for match in re.finditer(r"run:\s*(?:\|\n((?:[ ]{10,}[^\n]*\n|\s*\n)*)|([^\n]+))", self.code):
            script = match.group(1) or match.group(2) or ""
            self.assertNotIn("${{ inputs.", script)
        self.assertIn("INPUT_PR_NUMBER: ${{ inputs.pr_number }}", self.code)
        self.assertIn("INPUT_BASE_REF: ${{ inputs.base_ref }}", self.code)
        self.assertIn("INPUT_HEAD_REF: ${{ inputs.head_ref }}", self.code)
        self.assertIn("--unset-all", self.code)

    def test_uses_pinned_kicad_and_uploads_artifact(self):
        ci_text = _read_text(CI_PATH)
        uses_re = re.compile(r"uses:\s*(lfarrand/kicad-packages@[0-9a-f]{40})\s*\n\s*with:\s*\n\s*version:\s*\"([^\"]+)\"")
        self.assertEqual(uses_re.findall(self.code), uses_re.findall(ci_text))
        self.assertIn("uses: actions/upload-artifact@v7", self.code)
        self.assertIn("route-pictures-out/", self.code)

    def test_required_checks_in_agents_unchanged(self):
        agents = _read_text(AGENTS_PATH)
        self.assertIn("**Ten checks are required on `main`**", agents)
        self.assertNotIn("route-pictures", _read_text(CI_PATH).split("jobs:", 1)[1].split("kicad-roundtrip:", 1)[0])


class LiveKiCadRoutePicturesTests(unittest.TestCase):
    def _require_live_env(self):
        require_live = os.environ.get("KR_REQUIRE_LIVE") == "1"
        router = os.environ.get("KR_ROUTER") or os.environ.get("HYPERROUTE_BIN") or ""
        if not router or not os.path.isfile(router):
            msg = "Set KR_ROUTER to the built hyperroute binary for live route-pictures tests"
            if require_live:
                self.fail(msg)
            self.skipTest(msg)
        if not shutil.which("kicad-cli"):
            msg = "kicad-cli not found on PATH"
            if require_live:
                self.fail(msg)
            self.skipTest(msg)
        try:
            boards = rp.resolve_small_demo_boards()
        except rp.RoutePicturesError as exc:
            if require_live:
                self.fail(str(exc))
            self.skipTest(str(exc))
        return router, boards

    def test_live_same_commit_all_five_small_demos_unchanged(self):
        router, boards = self._require_live_env()
        with tempfile.TemporaryDirectory() as tmp:
            out_dir = os.path.join(tmp, "same-out")
            idx = rp.route_and_compare_boards(
                boards,
                base_router=router,
                head_router=router,
                base_commit="aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                head_commit="aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                out_dir=out_dir,
            )
            self.assertEqual(idx["counts"], {"total": 5, "changed": 0, "unchanged": 5, "failed": 0}, idx["boards"])
            self.assertEqual(idx["changed_boards"], [])
            self.assertEqual(
                idx["unchanged_boards"],
                ["ecc83-pp", "complex_hierarchy", "pic_programmer", "StickHub", "interf_u"],
            )
            html_text = _read_text(os.path.join(out_dir, "index.html"))
            _assert_offline_html(self, html_text, allow_svg_xmlns=False)
            for b in idx["boards"]:
                self.assertEqual(b["sessions"]["base_sha256"], b["sessions"]["head_sha256"])
                self.assertIn(b["board"], html_text)
                self.assertIn(b["sessions"]["base_sha256"], html_text)
                self.assertIn(b["inputs"]["dsn"]["sha256"], html_text)

    def test_live_via_cost_change_produces_diff_page(self):
        router, boards = self._require_live_env()
        selected = [b for b in boards if os.path.basename(b) in ("ecc83-pp.kicad_pcb", "pic_programmer.kicad_pcb")]
        self.assertEqual(len(selected), 2)
        with tempfile.TemporaryDirectory() as tmp:
            out_dir = os.path.join(tmp, "via-out")
            idx = rp.route_and_compare_boards(
                selected,
                base_router=router,
                head_router=router,
                base_commit="1111111111111111111111111111111111111111",
                head_commit="2222222222222222222222222222222222222222",
                out_dir=out_dir,
                head_args=("--via-cost", "200"),
            )
            self.assertEqual(idx["counts"]["failed"], 0, idx["boards"])
            self.assertGreaterEqual(idx["counts"]["changed"], 1, "via-cost change must change at least one board")
            changed_name = idx["changed_boards"][0]
            diff_html_path = os.path.join(out_dir, f"{changed_name}.diff.html")
            diff_json_path = os.path.join(out_dir, f"{changed_name}.diff.json")
            self.assertTrue(os.path.isfile(diff_html_path))
            self.assertTrue(os.path.isfile(diff_json_path))
            diff_html = _read_text(diff_html_path)
            _assert_offline_html(self, diff_html, allow_svg_xmlns=True)
            entry = next(b for b in idx["boards"] if b["board"] == changed_name)
            self.assertGreaterEqual(entry["diff"]["changed_nets"], 1)
            self.assertIn("1111111111111111111111111111111111111111", diff_html)
            self.assertIn("2222222222222222222222222222222222222222", diff_html)
            self.assertIn(entry["inputs"]["board"]["sha256"], diff_html)
            self.assertIn(entry["inputs"]["dsn"]["sha256"], diff_html)
            self.assertIn(entry["sessions"]["base_sha256"], diff_html)
            self.assertIn(entry["sessions"]["head_sha256"], diff_html)


if __name__ == "__main__":
    unittest.main()
