#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Pure-Python unit tests for tools/paired_bench.py (Plan item 51; no KiCad needed)."""
import contextlib
import io
import json
import os
import signal
import sys
import tempfile
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.normpath(os.path.join(HERE, "..", "..", "tools"))
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import ab_bench  # noqa: E402
import paired_bench as pb  # noqa: E402


def _write_text(path, text):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    return path


def _make_fake_board(root, name, pcb_body="(kicad_pcb (version 20240108))", pro_rules=None, dru_text=None):
    """Create a synthetic .kicad_pcb (and optional .kicad_pro / .kicad_dru) in `root`."""
    pcb = _write_text(os.path.join(root, f"{name}.kicad_pcb"), pcb_body + "\n")
    if pro_rules is not None:
        pro = os.path.join(root, f"{name}.kicad_pro")
        _write_text(pro, json.dumps({"board": {"design_settings": {"rules": pro_rules}}}, indent=2) + "\n")
    if dru_text is not None:
        _write_text(os.path.join(root, f"{name}.kicad_dru"), dru_text)
    return pcb


def _make_fake_exe(root, name, payload):
    path = os.path.join(root, name)
    _write_text(path, payload)
    return path


def _make_fake_exporter(version_tag="v1"):
    """Deterministic fake PCB -> DSN exporter that embeds export_dir in the `(pcb ...)` header."""
    def export(pcb_path, export_dir, keep_pours=False):
        os.makedirs(export_dir, exist_ok=True)
        stem = os.path.splitext(os.path.basename(pcb_path))[0]
        pcb_digest = pb.sha256_file(pcb_path)[:16]
        dsn_path = os.path.join(export_dir, f"{stem}.dsn")
        dsn_text = (
            f'(pcb "{dsn_path}"\n'
            f'  (resolution um 10)\n'
            f'  (structure (layer F.Cu) (keep_pours {int(keep_pours)}) (tag {version_tag}) (src {pcb_digest}))\n'
            f')\n'
        )
        _write_text(dsn_path, dsn_text)
        return dsn_path

    return export


def _make_fake_arm_runner(call_log, overrides=None, fail_on=None, signal_on=None):
    """Deterministic fake arm runner writing real .ses and .route.json artifacts into work_dir."""
    overrides = overrides or {}
    fail_on = fail_on or {}
    signal_on = signal_on or set()

    def runner(board_info, arm_cfg, work_dir, verification_mode):
        os.makedirs(work_dir, exist_ok=True)
        bname = board_info["board"]
        aname = arm_cfg["name"]
        call_log.append((bname, aname, arm_cfg["worker_count"], list(arm_cfg["options"]), verification_mode["verify"]))

        if (bname, aname) in signal_on:
            raise pb.PairedRunInterrupted(f"simulated signal on {bname}/{aname}")

        ses_path = os.path.join(work_dir, f"{bname}.ses")
        rep_path = os.path.join(work_dir, f"{bname}.route.json")

        if (bname, aname) in fail_on:
            err = fail_on[(bname, aname)]
            rec = {
                "arm": aname,
                "arm_key": arm_cfg["arm_key"],
                "status": "error",
                "returncode": 1,
                "wall_s": 0.05,
                "cpu_s": 0.04,
                "router_seconds": None,
                "session_sha256": None,
                "expansions": None,
                "searches": None,
                "connections": None,
                "connections_routed": None,
                "stopped_early": None,
                "score": None,
                "new_violations": None,
                "copper": None,
                "error": err,
            }
            return rec, {}

        # Session body depends deterministically on board, rules, DSN, exe hash, options, verification mode.
        # Vary volatile wall_s by call count to prove canonical ledger strips volatile timing fields.
        seed = {
            "board": bname,
            "dsn_sha256": board_info["dsn_sha256"],
            "rules_sha256": board_info["rules_sha256"],
            "exe_sha256": arm_cfg["executable_sha256"],
            "options": arm_cfg["options"],
            "arm_rules": arm_cfg["explicit_rule_args"],
            "verify": verification_mode,
        }
        ov = overrides.get((bname, aname))
        if callable(ov):
            ov = ov(len(call_log), arm_cfg)
        if isinstance(ov, dict) and "session_salt" in ov:
            seed["salt"] = ov["session_salt"]
        body_hash = pb.sha256_canonical(seed)[:16]
        ses_text = (
            f'(session "{ses_path}"\n'
            f'  (base_design "{board_info["dsn_path"]}")\n'
            f'  (routes (network_out (net N1 (wire (path F.Cu 200 0 0 1000 {body_hash})))))\n'
            f')\n'
        )
        _write_text(ses_path, ses_text)
        exps = (ov or {}).get("expansions", 1000 + len(bname) * 10)
        searches = (ov or {}).get("searches", 50)
        routed = (ov or {}).get("connections_routed", 10)
        stopped_early = (ov or {}).get("stopped_early", False)
        rep = {
            "seconds": round(0.11 + 0.01 * len(call_log), 4),
            "expansions": exps,
            "searches": searches,
            "connections": 10,
            "connections_routed": routed,
            "stopped_early": stopped_early,
        }
        _write_text(rep_path, json.dumps(rep))
        rec = {
            "arm": aname,
            "arm_key": arm_cfg["arm_key"],
            "status": "ok",
            "returncode": 0,
            "wall_s": round(0.20 + 0.03 * len(call_log), 4),
            "cpu_s": round(0.15 + 0.02 * len(call_log), 4),
            "router_seconds": rep["seconds"],
            "session_sha256": (ov or {}).get("session_sha256", ab_bench.session_hash(ses_path)),
            "expansions": exps,
            "searches": searches,
            "connections": 10,
            "connections_routed": routed,
            "stopped_early": stopped_early,
            "score": {"routed": routed, "total": 10} if verification_mode["verify"] == "drc" else None,
            "new_violations": (ov or {}).get("new_violations", [] if verification_mode["verify"] == "drc" else None),
            "copper": {"vias": 2} if verification_mode["verify"] == "drc" else None,
            "error": None,
        }
        return rec, {"ses": ses_path, "report": rep_path}

    return runner


class TestHelpersAndAtomicIO(unittest.TestCase):
    def test_safe_slug_and_signal_exit(self):
        self.assertEqual(pb.safe_slug("pic_programmer"), "pic_programmer")
        self.assertEqual(pb.safe_slug("my board/v1:a"), "my_board_v1_a")
        self.assertEqual(pb.safe_slug("CON"), "_CON")
        self.assertEqual(pb.safe_slug("nul"), "_nul")
        self.assertEqual(pb.safe_slug("com1"), "_com1")
        with self.assertRaises(ValueError):
            pb.safe_slug("")
        with self.assertRaises(ValueError):
            pb.safe_slug("...")

        self.assertFalse(pb._is_signal_exit(None))
        self.assertFalse(pb._is_signal_exit(0))
        self.assertFalse(pb._is_signal_exit(1))
        self.assertFalse(pb._is_signal_exit(2))
        self.assertTrue(pb._is_signal_exit(-15))
        self.assertTrue(pb._is_signal_exit(143))
        self.assertTrue(pb._is_signal_exit(130))

    def test_atomic_write_and_copy_clean_up_on_failure(self):
        with tempfile.TemporaryDirectory() as td:
            target = os.path.join(td, "state.json")
            pb.atomic_write_json(target, {"v": 1})
            data, err = pb.load_json_safe(target)
            self.assertIsNone(err)
            self.assertEqual(data, {"v": 1})

            # Failure during replace must keep previous file intact and leave no .tmp files.
            with mock.patch.object(pb, "_atomic_replace", side_effect=OSError("simulated disk full")):
                with self.assertRaises(OSError):
                    pb.atomic_write_json(target, {"v": 2})
            data2, err2 = pb.load_json_safe(target)
            self.assertIsNone(err2)
            self.assertEqual(data2, {"v": 1})
            self.assertEqual(os.listdir(td), ["state.json"])

            # atomic_copy_file success and failure cleanup
            src = _write_text(os.path.join(td, "src.txt"), "hello world")
            dst = os.path.join(td, "dst.txt")
            pb.atomic_copy_file(src, dst)
            with open(dst, encoding="utf-8") as f:
                self.assertEqual(f.read(), "hello world")
            with mock.patch.object(pb, "_atomic_replace", side_effect=OSError("copy boom")):
                with self.assertRaises(OSError):
                    pb.atomic_copy_file(src, dst)
            self.assertEqual(sorted(os.listdir(td)), ["dst.txt", "src.txt", "state.json"])

    def test_atomic_replace_retries_permission_error_on_windows(self):
        calls = {"n": 0}

        def flaky_replace(src, dst):
            calls["n"] += 1
            if calls["n"] < 3:
                raise PermissionError("antivirus lock")
            return None

        with mock.patch.object(pb.os, "name", "nt"), \
             mock.patch.object(pb.os, "replace", side_effect=flaky_replace), \
             mock.patch.object(pb.bench.time, "sleep"):
            pb._atomic_replace("a", "b")
        self.assertEqual(calls["n"], 3)

        with mock.patch.object(pb.os, "name", "nt"), \
             mock.patch.object(pb.os, "replace", side_effect=PermissionError("stuck")), \
             mock.patch.object(pb.bench.time, "sleep"):
            with self.assertRaises(PermissionError):
                pb._atomic_replace("a", "b")

    def test_move_retries_are_bounded_and_preserve_partial_destinations(self):
        with tempfile.TemporaryDirectory() as tmp:
            for platform, partial, tries in (("nt", False, 5), ("nt", True, 1), ("posix", False, 1)):
                dst = tmp if partial else os.path.join(tmp, "missing")
                with mock.patch.object(pb.os, "name", platform), \
                        mock.patch.object(pb.shutil, "move", side_effect=PermissionError("locked")) as move, \
                        mock.patch.object(pb.bench.time, "sleep") as sleep, self.assertRaises(PermissionError):
                    pb.bench.retry_locked(pb.shutil.move, "src", dst)
                self.assertEqual(move.call_count, tries)
                self.assertEqual(sleep.call_count, tries - 1)

    def test_fsync_dir_posix_paths(self):
        with mock.patch.object(pb.os, "name", "posix"), \
             mock.patch.object(pb.os, "O_DIRECTORY", 0, create=True), \
             mock.patch.object(pb.os, "open", return_value=42) as m_open, \
             mock.patch.object(pb.os, "fsync") as m_fsync, \
             mock.patch.object(pb.os, "close") as m_close:
            pb._fsync_dir("/tmp/x")
        m_open.assert_called_once()
        m_fsync.assert_called_once_with(42)
        m_close.assert_called_once_with(42)

        with mock.patch.object(pb.os, "name", "posix"), \
             mock.patch.object(pb.os, "O_DIRECTORY", 0, create=True), \
             mock.patch.object(pb.os, "open", side_effect=OSError("unsupported")):
            pb._fsync_dir("/tmp/x")  # best-effort, never raises

    def test_load_json_safe_and_cleanup_stale_temps(self):
        with tempfile.TemporaryDirectory() as td:
            self.assertEqual(pb.cleanup_stale_temps(os.path.join(td, "missing")), 0)
            _write_text(os.path.join(td, ".alpha.json.123.tmp"), "partial")
            _write_text(os.path.join(td, ".keep"), "ok")
            _write_text(os.path.join(td, "real.json"), "[1, 2, 3]")
            _write_text(os.path.join(td, "bad.json"), "{broken")

            self.assertEqual(pb.cleanup_stale_temps(td), 1)
            self.assertEqual(sorted(os.listdir(td)), [".keep", "bad.json", "real.json"])

            d, err = pb.load_json_safe(os.path.join(td, "real.json"), expect_dict=True)
            self.assertIsNone(d)
            self.assertIn("expected JSON object", err)
            d2, err2 = pb.load_json_safe(os.path.join(td, "real.json"), expect_dict=False)
            self.assertIsNone(err2)
            self.assertEqual(d2, [1, 2, 3])
            d3, err3 = pb.load_json_safe(os.path.join(td, "bad.json"))
            self.assertIsNone(d3)
            self.assertIn("JSONDecodeError", err3)
            d4, err4 = pb.load_json_safe(os.path.join(td, "nope.json"))
            self.assertIsNone(d4)
            self.assertIn("FileNotFoundError", err4)


class TestKeyInputsAndDiffs(unittest.TestCase):
    def test_dsn_hash_ignores_only_design_header_path(self):
        with tempfile.TemporaryDirectory() as td:
            d1 = _write_text(os.path.join(td, "a.dsn"), '(pcb "/tmp/dir1/demo.dsn"\n  (resolution um 10))\n')
            d2 = _write_text(os.path.join(td, "b.dsn"), '(pcb "C:\\\\other\\\\demo.dsn"\n  (resolution um 10))\n')
            d3 = _write_text(os.path.join(td, "c.dsn"), '(pcb demo_bare\n  (resolution um 10))\n')
            d4 = _write_text(os.path.join(td, "d.dsn"), '(pcb "/tmp/dir1/demo.dsn"\n  (resolution um 20))\n')
            self.assertEqual(pb.dsn_hash(d1), pb.dsn_hash(d2))
            self.assertEqual(pb.dsn_hash(d1), pb.dsn_hash(d3))
            self.assertNotEqual(pb.dsn_hash(d1), pb.dsn_hash(d4))
            self.assertEqual(pb.normalize_dsn_header(b"not a dsn"), b"not a dsn")

    def test_resolve_and_hash_executable(self):
        with tempfile.TemporaryDirectory() as td:
            exe = _make_fake_exe(td, "router.bin", "binary-v1")
            self.assertEqual(pb.resolve_executable(exe), os.path.abspath(exe))
            h1 = pb.executable_hash(exe)
            _write_text(exe, "binary-v2")
            self.assertNotEqual(h1, pb.executable_hash(exe))

            # Template command with {dsn} / {ses}
            tpl1 = f'"{exe}" --in {{dsn}} --out {{ses}}'
            tpl2 = f'"{exe}" --fast --in {{dsn}} --out {{ses}}'
            self.assertNotEqual(pb.executable_hash(tpl1), pb.executable_hash(tpl2))

            # PATH lookup for executable and template
            with mock.patch.object(pb.shutil, "which", return_value=exe):
                self.assertEqual(pb.resolve_executable("hyperroute"), os.path.abspath(exe))
                self.assertEqual(pb.resolve_executable("hyperroute {dsn} {ses}"), os.path.abspath(exe))

            with self.assertRaises(ValueError):
                pb.resolve_executable("   ")
            with self.assertRaises(FileNotFoundError):
                pb.resolve_executable(os.path.join(td, "nonexistent_router_xyz"))

    def test_normalize_arm_args(self):
        w, src, opts, rules = pb.normalize_arm_args(
            ["--threads", "4", "--escape-planner", "--min-clearance-um=250", "--skip-net", "GND", "--threads=8"]
        )
        self.assertEqual((w, src), (8, "arm_args"))
        self.assertEqual(opts, ["--escape-planner"])
        self.assertEqual(rules, ["--min-clearance-um", "250", "--skip-net", "GND"])

        w2, src2, _, _ = pb.normalize_arm_args(["--wide-batch"], default_threads=6)
        self.assertEqual((w2, src2), (6, "cli_threads"))

        w3, src3, _, _ = pb.normalize_arm_args([])
        self.assertEqual(src3, "host_cpu_count")
        self.assertGreaterEqual(w3, 1)

        for bad in (
            ["--input", "a.dsn"],
            ["--output=a.ses"],
            ["--report", "r.json"],
            ["--threads"],
            ["--threads", "0"],
            ["--threads=abc"],
            ["--min-clearance-um"],
        ):
            with self.assertRaises(ValueError):
                pb.normalize_arm_args(bad)
        with self.assertRaises(ValueError):
            pb.normalize_arm_args([], default_threads=0)
        with self.assertRaises(ValueError):
            pb.normalize_arm_args([], default_threads=True)

    def test_detect_kicad_build_and_verification_mode(self):
        class Proc:
            def __init__(self, rc, out):
                self.returncode = rc
                self.stdout = out

        with mock.patch.dict(sys.modules, {"pcbnew": None}):
            self.assertEqual(pb.detect_kicad_build(run_cmd=lambda *a, **kw: Proc(0, "10.0.8\n")), "10.0.8")
            self.assertEqual(pb.detect_kicad_build(run_cmd=lambda *a, **kw: (_ for _ in ()).throw(OSError("no cli"))), "unavailable")

        fake_pcbnew = types.SimpleNamespace(Version=lambda: "10.0.8")
        with mock.patch.dict(os.environ, KR_NO_SWIG="1"), mock.patch.object(pb.kr, "_NO_SWIG", None), \
                mock.patch.object(pb.kr, "_pcbnew", side_effect=AssertionError("legacy API call")):
            self.assertEqual(pb.detect_kicad_build(run_cmd=lambda *a, **kw: Proc(0, "10.0.9")), "10.0.9")

        with mock.patch.dict(sys.modules, {"pcbnew": fake_pcbnew}), mock.patch.object(pb.kr, "_NO_SWIG", False):
            self.assertEqual(pb.detect_kicad_build(run_cmd=lambda *a, **kw: Proc(0, "10.0.8")), "10.0.8")
            self.assertEqual(
                pb.detect_kicad_build(run_cmd=lambda *a, **kw: Proc(0, "10.0.9")),
                "kicad-cli 10.0.9; pcbnew 10.0.8",
            )
            self.assertEqual(pb.detect_kicad_build(run_cmd=lambda *a, **kw: Proc(1, "")), "10.0.8")

        vm = pb.make_verification_mode(verify="drc", keep_pours=True, explain_unrouted=True, route_timeout=60)
        self.assertEqual(vm, {
            "verify": "drc",
            "keep_pours": True,
            "refill": None,
            "explain_unrouted": True,
            "route_timeout": 60.0,
        })
        vm2 = pb.make_verification_mode(verify="drc", keep_pours=True, refill=False)
        self.assertFalse(vm2["refill"])
        with self.assertRaises(ValueError):
            pb.make_verification_mode(verify="bogus")
        with self.assertRaises(ValueError):
            pb.make_verification_mode(route_timeout=0)
        with self.assertRaises(ValueError):
            pb.make_verification_mode(route_timeout=True)

    def test_diff_key_specs_edge_cases(self):
        self.assertEqual(pb.diff_key_specs(None, {}), ["previous checkpoint missing pair_key_spec"])
        base_spec = {
            "schema_version": 1,
            "board": "b",
            "board_sha256": "b1",
            "rules_sha256": "r1",
            "rules_detail": {"kicad_pro_sha256": "p1", "kicad_dru_sha256": None, "derived_project_rules": [], "explicit_rule_args": []},
            "dsn_sha256": "d1",
            "kicad_build": "10.0.8",
            "verification_mode": pb.make_verification_mode(),
            "arms": [
                {"name": "a", "executable_sha256": "e1", "options": [], "explicit_rule_args": [], "worker_count": 4, "worker_count_source": "cli_threads"},
            ],
        }
        changed = json.loads(json.dumps(base_spec))
        changed["schema_version"] = 2
        changed["arms"][0]["worker_count_source"] = "arm_args"
        reasons = pb.diff_key_specs(base_spec, changed)
        self.assertTrue(any("schema_version" in r for r in reasons))
        self.assertTrue(any("worker_count_source" in r for r in reasons))

        renamed = json.loads(json.dumps(base_spec))
        renamed["arms"][0]["name"] = "b"
        self.assertTrue(any("arms changed" in r for r in pb.diff_key_specs(base_spec, renamed)))

        mystery = json.loads(json.dumps(base_spec))
        mystery["extra"] = 123
        self.assertEqual(pb.diff_key_specs(base_spec, mystery), ["pair_key_spec changed"])

    def test_failed_or_missing_exports_never_verify_a_pair(self):
        for status, rc, digest, key in [
            ("ok", 0, None, "missing_exports"),
            ("error", 1, None, "errors"),
            ("crash", -11, None, "crashes"),
            ("refused", 2, None, "clean_refusals"),
            ("skipped", None, None, "skipped_checks"),
        ]:
            with self.subTest(status=status):
                arms = {a: {"status": status, "returncode": rc, "session_sha256": digest}
                        for a in ("base", "cand")}
                result = pb.compare_pair_arms("b", list(arms), arms)
                self.assertFalse(result["all_ok"])
                self.assertFalse(result["verified_match"])
                self.assertFalse(result["sessions_match"])
                self.assertFalse(result["expansions_match"])
                self.assertFalse(result["routed_match"])
                counts = result["counts"]
                self.assertEqual(counts["attempts"], 0 if status == "skipped" else 2)
                self.assertEqual(counts["successes"], 2 if rc == 0 else 0)
                self.assertEqual(counts["valid_results"], 0)
                self.assertEqual(counts[key], 2)

    def test_equal_but_absent_metrics_and_board_only_exports_do_not_verify(self):
        for record in (dict(session_sha256="same"), dict(board_export=True)):
            arms = {name: dict(record, status="ok", returncode=0) for name in ("a", "b")}
            comparison = pb.compare_pair_arms("demo", list(arms), arms)
            self.assertTrue(comparison["all_ok"])
            self.assertFalse(comparison["verified_match"])
            self.assertFalse(comparison["routed_match"])
            self.assertFalse(comparison["expansions_match"])
            self.assertEqual(comparison["counts"]["valid_results"], 0)
            self.assertEqual(comparison["counts"]["unverified"], 2)

    def test_zero_counts_verify_but_invalid_counts_do_not(self):
        record = dict(status="ok", returncode=0, session_sha256="same",
                      expansions=0, connections_routed=0, score={"total": 0, "routed": 0},
                      new_violations=[])
        arms = {"base": record, "candidate": dict(record, returncode=2)}
        result = pb.compare_pair_arms("b", list(arms), arms)
        self.assertTrue(result["verified_match"])
        self.assertEqual(result["counts"]["valid_results"], 2)
        self.assertEqual(result["counts"]["successes"], 1)
        for bad in (None, False, -1, "0"):
            with self.subTest(bad=bad):
                invalid = {a: dict(record, expansions=bad) for a in arms}
                comp = pb.compare_pair_arms("b", list(invalid), invalid)
                self.assertFalse(comp["verified_match"])
                self.assertEqual(comp["counts"]["unverified"], 2)

    def test_skips_and_failures_are_separate(self):
        arms = {"a": dict(status="skipped"), "b": dict(status="error", returncode=1)}
        result = pb.compare_pair_arms("b", list(arms), arms)
        self.assertEqual(result["failed_arms"], ["b"])
        self.assertEqual(result["counts"]["skipped_checks"], 1)
        self.assertEqual(result["counts"]["errors"], 1)
        self.assertFalse(result["all_ok"])
        self.assertFalse(result["verified_match"])

    def test_compare_pair_arms_flags_none_vs_value(self):
        arms = {
            "base": {"status": "ok", "returncode": 0, "session_sha256": "aaa", "expansions": 100, "connections_routed": 5},
            "cand": {"status": "ok", "returncode": 0, "session_sha256": "aaa", "expansions": None, "connections_routed": None},
        }
        comp = pb.compare_pair_arms("b1", ["base", "cand"], arms)
        self.assertTrue(comp["all_ok"])
        self.assertTrue(comp["sessions_match"])
        self.assertEqual(comp["counts"]["valid_results"], 1)
        self.assertEqual(comp["counts"]["unverified"], 1)
        self.assertFalse(comp["expansions_match"])
        self.assertFalse(comp["routed_match"])
        self.assertEqual(len(comp["differences"]), 2)


class TestResumablePairedBench(unittest.TestCase):
    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.root = self._td.name
        self.boards_dir = os.path.join(self.root, "boards")
        self.bin_dir = os.path.join(self.root, "bin")
        self.alpha = _make_fake_board(
            self.boards_dir,
            "alpha",
            pcb_body="(kicad_pcb (board alpha))",
            pro_rules={"min_clearance": 0.2},
            dru_text='(version 1)\n(rule "hv"\n  (constraint clearance (min 0.25mm))\n)\n',
        )
        self.beta = _make_fake_board(
            self.boards_dir,
            "beta",
            pcb_body="(kicad_pcb (board beta))",
            pro_rules={"min_clearance": 0.15},
            dru_text='(version 1)\n(rule "edge"\n  (constraint edge_clearance (min 0.4mm))\n)\n',
        )
        self.exe_base = _make_fake_exe(self.bin_dir, "router_base", "base-binary-v1")
        self.exe_cand = _make_fake_exe(self.bin_dir, "router_cand", "cand-binary-v1")
        self.arms = [
            ("base", self.exe_base, []),
            ("cand", self.exe_cand, ["--wide-batch"]),
        ]

    def tearDown(self):
        self._td.cleanup()

    def test_interrupt_between_arms_and_resume_matches_uninterrupted(self):
        """Plan item 51 Done when: interrupt between arms, restart, preserve incomplete attempt,
        rerun full interrupted pair, reuse completed earlier pairs, and match uninterrupted ledger & sessions."""
        out_clean = os.path.join(self.root, "out_clean")
        out_resumed = os.path.join(self.root, "out_resumed")

        clean_calls = []
        clean_ledger = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha, self.beta],
            out_dir=out_clean,
            threads=4,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(clean_calls),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(clean_ledger["provenance"]["run_status"], "complete")
        self.assertEqual(clean_ledger["cache_policy"], "checkpoint_reuse")
        self.assertEqual([(b, a) for b, a, *_ in clean_calls], [
            ("alpha", "base"), ("alpha", "cand"),
            ("beta", "base"), ("beta", "cand"),
        ])

        # First attempt in out_resumed: interrupt right after beta's 'base' arm finishes.
        part1_calls = []
        logs = []

        def interrupt_between_beta_arms(board_name, arm_name, rec):
            if board_name == "beta" and arm_name == "base":
                raise KeyboardInterrupt("simulated Ctrl-C between arms")

        with self.assertRaises(KeyboardInterrupt):
            pb.run_paired_benchmark(
                arms=self.arms,
                board_paths=[self.alpha, self.beta],
                out_dir=out_resumed,
                threads=4,
                kicad_build="10.0.8",
                arm_runner=_make_fake_arm_runner(part1_calls),
                exporter=_make_fake_exporter(),
                on_arm_complete=interrupt_between_beta_arms,
                log=logs.append,
            )

        self.assertEqual([(b, a) for b, a, *_ in part1_calls], [
            ("alpha", "base"), ("alpha", "cand"),
            ("beta", "base"),
        ])
        # Verify interrupted state on disk: alpha committed, beta staged only, partial ledger written.
        with open(os.path.join(out_resumed, "ledger.json"), encoding="utf-8") as f:
            partial_ledger = json.load(f)
        self.assertEqual(partial_ledger["provenance"]["run_status"], "interrupted")
        with self.assertRaisesRegex(ValueError, "intact"):
            pb._replay_pairs(partial_ledger)
        self.assertEqual([b["board"] for b in partial_ledger["canonical"]["boards"]], ["alpha"])
        self.assertTrue(os.path.isfile(os.path.join(out_resumed, "checkpoints", "pairs", "alpha.json")))
        self.assertFalse(os.path.isfile(os.path.join(out_resumed, "checkpoints", "pairs", "beta.json")))
        self.assertTrue(os.path.isfile(os.path.join(out_resumed, "checkpoints", "staging", "beta", "arm_base.json")))

        # Restart in out_resumed: alpha MUST be reused, beta MUST rerun BOTH arms cleanly,
        # and beta's incomplete attempt MUST be preserved under incomplete/beta/.
        part2_calls = []
        pair_events = []
        resumed_ledger = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha, self.beta],
            out_dir=out_resumed,
            threads=4,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(part2_calls),
            exporter=_make_fake_exporter(),
            on_pair_complete=lambda b, c, p: pair_events.append((b, p["resume_status"])),
            log=logs.append,
        )

        # Only beta was executed on resume, and BOTH arms of beta ran fresh!
        self.assertEqual([(b, a) for b, a, *_ in part2_calls], [
            ("beta", "base"), ("beta", "cand"),
        ])
        self.assertEqual(pair_events, [("alpha", "resumed"), ("beta", "rerun_after_interruption")])

        # Canonical ledger & canonical_sha256 MUST match uninterrupted run identically!
        self.assertEqual(pb.canonical_ledger(resumed_ledger), pb.canonical_ledger(clean_ledger))
        self.assertEqual(resumed_ledger["canonical_sha256"], clean_ledger["canonical_sha256"])

        # Committed session files on disk MUST match byte for byte (ignoring header path lines)!
        for board_name in ("alpha", "beta"):
            for arm_name in ("base", "cand"):
                ses_clean = os.path.join(out_clean, "artifacts", board_name, arm_name, f"{board_name}.ses")
                ses_resumed = os.path.join(out_resumed, "artifacts", board_name, arm_name, f"{board_name}.ses")
                self.assertEqual(ab_bench.session_hash(ses_clean), ab_bench.session_hash(ses_resumed))

        # Incomplete attempt MUST be preserved with forensic metadata.
        preserved = resumed_ledger["provenance"]["preserved_incomplete_attempts"]
        self.assertEqual(len(preserved), 1)
        self.assertEqual(preserved[0]["board"], "beta")
        self.assertEqual(preserved[0]["completed_arms"], ["base"])
        self.assertEqual(preserved[0]["missing_arms"], ["cand"])
        preserved_dir = os.path.join(out_resumed, *preserved[0]["preserved_path"].split("/"))
        self.assertTrue(os.path.isfile(os.path.join(preserved_dir, "arm_base.json")))
        self.assertTrue(os.path.isfile(os.path.join(preserved_dir, "preservation_reason.json")))
        self.assertFalse(os.path.exists(os.path.join(out_resumed, "checkpoints", "staging", "beta")))

        # A third run with identical inputs reuses BOTH boards with zero runner calls.
        part3_calls = []
        third_ledger = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha, self.beta],
            out_dir=out_resumed,
            threads=4,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(part3_calls),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(part3_calls, [])
        self.assertEqual(pb.canonical_ledger(third_ledger), pb.canonical_ledger(clean_ledger))
        self.assertTrue(all(b["reused"] for b in third_ledger["provenance"]["boards"]))

    def test_invalidation_on_every_one_of_the_8_key_inputs(self):
        """Changing ANY of the 8 Plan-item-51 inputs (especially a rule!) MUST invalidate the cached pair."""
        out_dir = os.path.join(self.root, "out_inv")

        def run_once(
            arms=None,
            threads=4,
            kicad_build="10.0.8",
            verify="session_only",
            keep_pours=False,
            refill=None,
            explain_unrouted=False,
            route_timeout=None,
            common_args=(),
            exporter_tag="v1",
        ):
            calls = []
            ledger = pb.run_paired_benchmark(
                arms=self.arms if arms is None else arms,
                board_paths=[self.alpha],
                out_dir=out_dir,
                threads=threads,
                common_args=common_args,
                verify=verify,
                keep_pours=keep_pours,
                refill=refill,
                explain_unrouted=explain_unrouted,
                route_timeout=route_timeout,
                kicad_build=kicad_build,
                arm_runner=_make_fake_arm_runner(calls),
                exporter=_make_fake_exporter(version_tag=exporter_tag),
            )
            return calls, ledger

        # Initial baseline run populates cache.
        calls0, l0 = run_once()
        self.assertEqual(len(calls0), 2)
        self.assertEqual(l0["provenance"]["boards"][0]["resume_status"], "fresh")

        # Sanity: unchanged rerun reuses cache.
        calls_same, l_same = run_once()
        self.assertEqual(calls_same, [])
        self.assertTrue(l_same["provenance"]["boards"][0]["reused"])

        # 1a. Changing .kicad_dru rule invalidates cached pair!
        _write_text(
            os.path.join(self.boards_dir, "alpha.kicad_dru"),
            '(version 1)\n(rule "hv"\n  (constraint clearance (min 0.40mm))\n)\n',
        )
        calls_dru, l_dru = run_once()
        self.assertEqual(len(calls_dru), 2)
        self.assertEqual(l_dru["provenance"]["boards"][0]["resume_status"], "rerun_after_invalidation")
        self.assertTrue(any("kicad_dru_sha256" in r for r in l_dru["provenance"]["boards"][0]["invalidation_reasons"]))
        self.assertEqual(len(l_dru["provenance"]["invalidated_checkpoints"]), 1)

        # 1b. Changing .kicad_pro rule invalidates cached pair!
        _write_text(
            os.path.join(self.boards_dir, "alpha.kicad_pro"),
            json.dumps({"board": {"design_settings": {"rules": {"min_clearance": 0.33}}}}) + "\n",
        )
        calls_pro, l_pro = run_once()
        self.assertEqual(len(calls_pro), 2)
        self.assertTrue(any("kicad_pro_sha256" in r for r in l_pro["provenance"]["boards"][0]["invalidation_reasons"]))

        # 1c. Adding explicit CLI rule floor (common_args) invalidates cached pair!
        calls_cli_rule, l_cli_rule = run_once(common_args=["--min-clearance-um", "350"])
        self.assertEqual(len(calls_cli_rule), 2)
        self.assertTrue(any("explicit_rule_args" in r for r in l_cli_rule["provenance"]["boards"][0]["invalidation_reasons"]))

        # 1d. Adding per-arm explicit rule floor invalidates cached pair!
        arms_rule = [("base", self.exe_base, []), ("cand", self.exe_cand, ["--wide-batch", "--net-width-um", "VCC=400"])]
        calls_arm_rule, l_arm_rule = run_once(arms=arms_rule, common_args=["--min-clearance-um", "350"])
        self.assertEqual(len(calls_arm_rule), 2)
        self.assertTrue(any("explicit_rule_args" in r for r in l_arm_rule["provenance"]["boards"][0]["invalidation_reasons"]))

        # Reset back to default arms/common_args so remaining checks isolate one input at a time.
        run_once()

        # 2. Changing board (.kicad_pcb) content invalidates cached pair!
        _write_text(self.alpha, "(kicad_pcb (board alpha) (rev 2))\n")
        calls_pcb, l_pcb = run_once()
        self.assertEqual(len(calls_pcb), 2)
        self.assertIn("board_sha256 changed", l_pcb["provenance"]["boards"][0]["invalidation_reasons"])

        # 3. Changing DSN content (exporter output) invalidates cached pair!
        calls_dsn, l_dsn = run_once(exporter_tag="v2")
        self.assertEqual(len(calls_dsn), 2)
        self.assertIn("dsn_sha256 changed", l_dsn["provenance"]["boards"][0]["invalidation_reasons"])

        # 4. Changing executable content invalidates cached pair!
        _write_text(self.exe_cand, "cand-binary-v2-patched")
        calls_exe, l_exe = run_once(exporter_tag="v2")
        self.assertEqual(len(calls_exe), 2)
        self.assertIn("arm 'cand' executable_sha256 changed", l_exe["provenance"]["boards"][0]["invalidation_reasons"])

        # 5. Changing router CLI options invalidates cached pair!
        arms_opt = [("base", self.exe_base, []), ("cand", self.exe_cand, ["--wide-batch", "--escape-planner"])]
        calls_opt, l_opt = run_once(arms=arms_opt, exporter_tag="v2")
        self.assertEqual(len(calls_opt), 2)
        self.assertTrue(any("options changed" in r for r in l_opt["provenance"]["boards"][0]["invalidation_reasons"]))

        # 6. Changing worker count (--threads) invalidates cached pair!
        calls_thr, l_thr = run_once(arms=arms_opt, threads=8, exporter_tag="v2")
        self.assertEqual(len(calls_thr), 2)
        self.assertTrue(any("worker_count changed" in r for r in l_thr["provenance"]["boards"][0]["invalidation_reasons"]))

        # 7. Changing KiCad build string invalidates cached pair!
        calls_kc, l_kc = run_once(arms=arms_opt, threads=8, kicad_build="10.0.9", exporter_tag="v2")
        self.assertEqual(len(calls_kc), 2)
        self.assertTrue(any("kicad_build changed" in r for r in l_kc["provenance"]["boards"][0]["invalidation_reasons"]))

        # 8. Changing verification mode invalidates cached pair!
        calls_vm, l_vm = run_once(
            arms=arms_opt,
            threads=8,
            kicad_build="10.0.9",
            verify="drc",
            keep_pours=True,
            explain_unrouted=True,
            route_timeout=120,
            exporter_tag="v2",
        )
        self.assertEqual(len(calls_vm), 2)
        reasons_vm = l_vm["provenance"]["boards"][0]["invalidation_reasons"]
        self.assertTrue(any("verification_mode.verify" in r for r in reasons_vm))
        self.assertTrue(any("verification_mode.keep_pours" in r for r in reasons_vm))
        self.assertTrue(any("verification_mode.explain_unrouted" in r for r in reasons_vm))
        self.assertTrue(any("verification_mode.route_timeout" in r for r in reasons_vm))

        # Every invalidation was archived under invalidated/alpha/ with unique filenames.
        inv_dir = os.path.join(out_dir, "invalidated", "alpha")
        self.assertGreaterEqual(len(os.listdir(inv_dir)), 10)

    def test_corrupt_checkpoint_tampered_artifact_and_post_commit_crash_recovery(self):
        out_dir = os.path.join(self.root, "out_recover")
        calls = []
        pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha],
            out_dir=out_dir,
            threads=4,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(calls),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(len(calls), 2)

        pair_file = os.path.join(out_dir, "checkpoints", "pairs", "alpha.json")
        with open(pair_file, encoding="utf-8") as f:
            committed = json.load(f)

        # Case 1: Stale temp file next to valid pair checkpoint -> cleaned up and reused.
        stale_tmp = os.path.join(out_dir, "checkpoints", "pairs", ".alpha.json.abandoned.tmp")
        _write_text(stale_tmp, "{half written")
        calls.clear()
        l1 = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha],
            out_dir=out_dir,
            threads=4,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(calls),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(calls, [])
        self.assertFalse(os.path.exists(stale_tmp))
        self.assertTrue(l1["provenance"]["boards"][0]["reused"])

        # Case 2: Crash right after atomic commit and before staging cleanup (same key -> valid & cleaned).
        staging_dir = os.path.join(out_dir, "checkpoints", "staging", "alpha")
        _write_text(os.path.join(staging_dir, "attempt.json"), json.dumps({"attempt_id": committed["attempt_id"]}))
        calls.clear()
        l2 = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha],
            out_dir=out_dir,
            threads=4,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(calls),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(calls, [])
        self.assertTrue(l2["provenance"]["boards"][0]["reused"])
        self.assertFalse(os.path.exists(staging_dir))

        # Case 2b: Crash right after commit, before staging cleanup, AND then a key input changes -> invalidated.
        _write_text(os.path.join(staging_dir, "attempt.json"), json.dumps({"attempt_id": committed["attempt_id"]}))
        calls.clear()
        l2b = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha],
            out_dir=out_dir,
            threads=8,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(calls),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(len(calls), 2)
        self.assertEqual(l2b["provenance"]["boards"][0]["resume_status"], "rerun_after_invalidation")

        # Case 3: Tampered committed .ses artifact -> detected as corrupt, archived, full pair rerun.
        ses_file = os.path.join(out_dir, "artifacts", "alpha", "base", "alpha.ses")
        _write_text(ses_file, "(session tampered)\n")
        # Also drop an obsolete artifact file to exercise stale-file cleanup in commit_pair.
        old_extra = os.path.join(out_dir, "artifacts", "alpha", "base", "obsolete.txt")
        _write_text(old_extra, "stale")
        calls.clear()
        l3 = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha],
            out_dir=out_dir,
            threads=8,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(calls),
            exporter=_make_fake_exporter(),
            log=lambda m: None,
        )
        self.assertEqual(len(calls), 2)
        self.assertEqual(l3["provenance"]["boards"][0]["resume_status"], "rerun_after_corrupt_checkpoint")
        self.assertFalse(os.path.exists(old_extra))

        # Case 4: Truncated/half-written pair JSON -> archived as corrupt, full pair rerun.
        _write_text(pair_file, '{"status": "complete", "pair_key": ')
        calls.clear()
        l4 = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha],
            out_dir=out_dir,
            threads=8,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(calls),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(len(calls), 2)
        self.assertEqual(l4["provenance"]["boards"][0]["resume_status"], "rerun_after_corrupt_checkpoint")

        # Case 5: Malformed pair JSON with wrong status -> corrupt & rerun.
        _write_text(pair_file, json.dumps({"status": "in_progress", "pair_key": "x"}))
        calls.clear()
        l5 = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha],
            out_dir=out_dir,
            threads=8,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(calls),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(len(calls), 2)
        self.assertEqual(l5["provenance"]["boards"][0]["resume_status"], "rerun_after_corrupt_checkpoint")

        # Case 6: Corrupt staging attempt.json and arm JSON -> preserved with corrupt_files details.
        store = pb.CheckpointStore(out_dir)
        os.makedirs(staging_dir, exist_ok=True)
        _write_text(os.path.join(staging_dir, "attempt.json"), "{corrupt")
        _write_text(os.path.join(staging_dir, "arm_base.json"), "{corrupt")
        move = pb.shutil.move
        with mock.patch.object(pb.os, "name", "nt"), mock.patch.object(pb.bench.time, "sleep") as sleep, \
                mock.patch.object(pb.shutil, "move", side_effect=[PermissionError(), mock.DEFAULT], wraps=move):
            meta = store.preserve_incomplete_staging("alpha", "alpha", ["base", "cand"])
            sleep.assert_called_once_with(0.01)
        self.assertFalse(os.path.exists(staging_dir))
        self.assertEqual(meta["completed_arms"], [])
        self.assertEqual(meta["missing_arms"], ["base", "cand"])
        self.assertEqual(len(meta["corrupt_files"]), 2)

        # Case 7: _verify_committed_artifacts edge cases
        ok, err = store._verify_committed_artifacts({}, ["base"])
        self.assertFalse(ok)
        self.assertIn("missing 'arms'", err)
        ok, err = store._verify_committed_artifacts({"arms": {}}, ["base"])
        self.assertFalse(ok)
        self.assertIn("missing arm", err)
        ok, err = store._verify_committed_artifacts(
            {"arms": {"base": {"session_sha256": "abc"}}, "artifact_relpaths": {}}, ["base"]
        )
        self.assertFalse(ok)
        self.assertIn("missing committed session path", err)
        ok, err = store._verify_committed_artifacts(
            {"arms": {"base": {"session_sha256": "abc"}}, "artifact_relpaths": {"base": {"ses": "artifacts/missing.ses"}}},
            ["base"],
        )
        self.assertFalse(ok)
        self.assertIn("missing on disk", err)
        # _unique_child_dir collision handling
        d_first = store._unique_child_dir(os.path.join(out_dir, "u"), "same")
        os.makedirs(d_first)
        d_second = store._unique_child_dir(os.path.join(out_dir, "u"), "same")
        self.assertTrue(d_second.endswith("same_1"))

    def test_timing_and_determinism_modes_always_execute_fresh(self):
        """Timing and determinism modes MUST ALWAYS execute fresh even when valid checkpoints exist."""
        out_dir = os.path.join(self.root, "out_fresh")

        # 1. Populate valid checkpoints in out_dir with paired mode.
        init_calls = []
        pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha, self.beta],
            out_dir=out_dir,
            threads=4,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(init_calls),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(len(init_calls), 4)
        alpha_ckpt_before = pb.sha256_file(os.path.join(out_dir, "checkpoints", "pairs", "alpha.json"))

        # 2. Timing mode MUST bypass checkpoints and execute every round fresh with rotation.
        timing_calls = []
        timing_logs = []
        t_ledger = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha, self.beta],
            out_dir=out_dir,
            mode="timing",
            rounds=2,
            threads=4,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(timing_calls),
            exporter=_make_fake_exporter(),
            log=timing_logs.append,
        )
        self.assertEqual(t_ledger["mode"], "timing")
        self.assertEqual(t_ledger["cache_policy"], "always_fresh")
        self.assertEqual(t_ledger["provenance"]["run_status"], "complete")
        # 2 rounds * 2 boards * 2 arms = 8 fresh executions
        self.assertEqual(len(timing_calls), 8)
        # Round 1: alpha (base, cand), beta (base, cand). Round 2: beta (cand, base), alpha (cand, base).
        self.assertEqual([(b, a) for b, a, *_ in timing_calls], [
            ("alpha", "base"), ("alpha", "cand"),
            ("beta", "base"), ("beta", "cand"),
            ("beta", "cand"), ("beta", "base"),
            ("alpha", "cand"), ("alpha", "base"),
        ])
        for bp in t_ledger["provenance"]["boards"]:
            self.assertEqual(bp["resume_status"], "always_fresh")
            self.assertFalse(bp["reused"])
            self.assertTrue(bp["checkpoint_bypassed"])
            self.assertEqual(bp["bypass_reason"], "timing trials always execute fresh")
            self.assertEqual(bp["rounds_executed"], 2)
        self.assertEqual(t_ledger["provenance"]["timing_summary"]["rounds"], 2)
        self.assertEqual(len(t_ledger["provenance"]["timing_summary"]["runs"]), 8)

        # 3. Determinism mode MUST bypass checkpoints and execute 3 trials (Nt-a, Nt-b, 1t) per arm per board.
        det_calls = []
        det_logs = []
        d_ledger = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha],
            out_dir=out_dir,
            mode="determinism",
            threads=4,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(det_calls),
            exporter=_make_fake_exporter(),
            log=det_logs.append,
        )
        self.assertEqual(d_ledger["mode"], "determinism")
        self.assertEqual(d_ledger["cache_policy"], "always_fresh")
        self.assertEqual(d_ledger["provenance"]["run_status"], "complete")
        self.assertTrue(d_ledger["provenance"]["determinism_summary"]["ok"])
        # 1 board * 2 arms * 3 trials (4t-a, 4t-b, 1t) = 6 fresh executions
        self.assertEqual([(b, a, t) for b, a, t, *_ in det_calls], [
            ("alpha", "base", 4), ("alpha", "base", 4), ("alpha", "base", 1),
            ("alpha", "cand", 4), ("alpha", "cand", 4), ("alpha", "cand", 1),
        ])
        bp = d_ledger["provenance"]["boards"][0]
        self.assertEqual(bp["resume_status"], "always_fresh")
        self.assertFalse(bp["reused"])
        self.assertTrue(bp["checkpoint_bypassed"])
        self.assertEqual(bp["bypass_reason"], "determinism trials always execute fresh")

        # Existing pair checkpoints were NOT modified by timing or determinism runs.
        alpha_ckpt_after = pb.sha256_file(os.path.join(out_dir, "checkpoints", "pairs", "alpha.json"))
        self.assertEqual(alpha_ckpt_before, alpha_ckpt_after)

        # 4. Determinism mode supports a single arm and flags non-determinism / stopped_early / missing hash / errors.
        nondet_calls = []
        nondet_ledger = pb.run_paired_benchmark(
            arms=[("cand", self.exe_cand, [])],
            board_paths=[self.alpha],
            mode="determinism",
            threads=1,  # max(2, 1) -> 2t-a, 2t-b, 1t
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner(
                nondet_calls,
                overrides={
                    ("alpha", "cand"): lambda n, cfg: {
                        "session_salt": f"diff-{n}",
                        "expansions": 100 + n,
                    }
                },
            ),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(nondet_ledger["provenance"]["run_status"], "failed")
        fails = nondet_ledger["provenance"]["determinism_summary"]["failures"]
        self.assertTrue(any("session differs" in f for f in fails))
        self.assertTrue(any("expansions differs" in f for f in fails))

        # stopped_early / missing session_sha256 / error failure paths in determinism & timing
        stopped_ledger = pb.run_paired_benchmark(
            arms=[("cand", self.exe_cand, [])],
            board_paths=[self.alpha],
            mode="determinism",
            threads=2,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner([], overrides={("alpha", "cand"): {"stopped_early": True}}),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(stopped_ledger["provenance"]["run_status"], "failed")
        self.assertTrue(any("stopped_early" in f for f in stopped_ledger["provenance"]["determinism_summary"]["failures"]))

        noses_ledger = pb.run_paired_benchmark(
            arms=[("cand", self.exe_cand, [])],
            board_paths=[self.alpha],
            mode="determinism",
            threads=2,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner([], overrides={("alpha", "cand"): {"session_sha256": None}}),
            exporter=_make_fake_exporter(),
        )
        self.assertTrue(any("missing session_sha256" in f for f in noses_ledger["provenance"]["determinism_summary"]["failures"]))

        err_det = pb.run_paired_benchmark(
            arms=[("cand", self.exe_cand, [])],
            board_paths=[self.alpha],
            mode="determinism",
            threads=2,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner([], fail_on={("alpha", "cand"): "boom"}),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(err_det["provenance"]["run_status"], "failed")

        err_timing = pb.run_paired_benchmark(
            arms=self.arms,
            board_paths=[self.alpha],
            mode="timing",
            rounds=1,
            threads=2,
            kicad_build="10.0.8",
            arm_runner=_make_fake_arm_runner([], fail_on={("alpha", "cand"): "crash"}),
            exporter=_make_fake_exporter(),
        )
        self.assertEqual(err_timing["provenance"]["run_status"], "failed")


class TestDefaultRunnersCollectionAndCLI(unittest.TestCase):
    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.root = self._td.name
        self.exe_a = _make_fake_exe(self.root, "router_a", "bin-a")
        self.exe_b = _make_fake_exe(self.root, "router_b", "bin-b")
        self.dsn_a = _write_text(
            os.path.join(self.root, "board_a.dsn"),
            '(pcb "board_a.dsn"\n  (resolution um 10))\n',
        )

    def tearDown(self):
        self._td.cleanup()

    def test_default_exporter(self):
        pcb = _make_fake_board(self.root, "exp_board")
        export_dir = os.path.join(self.root, "dsns")

        class Proc:
            def __init__(self, rc, stderr=""):
                self.returncode = rc
                self.stdout = ""
                self.stderr = stderr

        with mock.patch.object(pb.kr, "run_hidden", return_value=Proc(0)) as m_run:
            got = pb._default_exporter(pcb, export_dir, keep_pours=False)
        self.assertEqual(got, os.path.join(export_dir, "exp_board.dsn"))
        m_run.assert_called_once()

        with mock.patch.object(pb.kr, "run_hidden", return_value=Proc(1, "export failed")):
            with self.assertRaises(RuntimeError):
                pb._default_exporter(pcb, export_dir, keep_pours=False)

        with mock.patch.object(pb.kr, "prepare", return_value=("s", os.path.join(export_dir, "kp.dsn"), [])) as m_prep:
            got2 = pb._default_exporter(pcb, export_dir, keep_pours=True)
        self.assertTrue(got2.endswith("kp.dsn"))
        m_prep.assert_called_once()

    def test_default_arm_runner_session_only_and_drc(self):
        board_info = {
            "board": "board_a",
            "dsn_path": self.dsn_a,
            "pcb_path": None,
            "derived_project_rules": ["--min-clearance-um", "200"],
            "explicit_rule_args": ["--edge-clearance-um", "500"],
        }
        arm_cfg = {
            "name": "base",
            "exe": self.exe_a,
            "arm_key": "k1",
            "options": ["--wide-batch"],
            "explicit_rule_args": ["--min-clearance-um", "250"],
            "worker_count": 4,
            "worker_count_source": "cli_threads",
        }
        vm = pb.make_verification_mode(verify="session_only", explain_unrouted=True)
        work = os.path.join(self.root, "work_ses")

        def ok_proc(cmd, timeout):
            ses = cmd[cmd.index("--output") + 1]
            rep = cmd[cmd.index("--report") + 1]
            self.assertIn("--threads", cmd)
            self.assertIn("--explain-unrouted", cmd)
            # Merged strictest --min-clearance-um should be 250.0
            self.assertEqual(cmd[cmd.index("--min-clearance-um") + 1], "250.0")
            _write_text(ses, "(session a\n  (routes ok))\n")
            _write_text(rep, json.dumps({
                "seconds": 0.5, "expansions": 42, "searches": 7,
                "connections": 3, "connections_routed": 3, "stopped_early": False,
            }))
            return 0, 0.55, 0.45, ""

        rec, arts = pb._default_arm_runner(board_info, arm_cfg, work, vm, process_runner=ok_proc)
        self.assertEqual(rec["status"], "ok")
        self.assertEqual(rec["expansions"], 42)
        self.assertIn("ses", arts)
        self.assertIn("report", arts)

        # Signal exit raises PairedRunInterrupted
        with self.assertRaises(pb.PairedRunInterrupted):
            pb._default_arm_runner(board_info, arm_cfg, work, vm, process_runner=lambda c, t: (-15, 0.1, 0.0, ""))

        # Timeout (rc=None) and deterministic error (rc=1)
        rec_to, _ = pb._default_arm_runner(board_info, arm_cfg, work, vm, process_runner=lambda c, t: (None, 1.0, 0.0, ""))
        self.assertEqual(rec_to["status"], "timeout")
        rec_err, _ = pb._default_arm_runner(board_info, arm_cfg, work, vm, process_runner=lambda c, t: (1, 0.1, 0.0, "bad dsn"))
        self.assertEqual(rec_err["status"], "error")
        self.assertIn("bad dsn", rec_err["error"])

        # Missing/invalid report JSON
        rec_bad, _ = pb._default_arm_runner(board_info, arm_cfg, work, vm, process_runner=lambda c, t: (0, 0.1, 0.0, ""))
        self.assertEqual(rec_bad["status"], "missing_export")
        result = pb.compare_pair_arms("a", ["a", "b"], {"a": rec_bad, "b": rec_bad})
        self.assertEqual(result["counts"]["missing_exports"], 2)
        self.assertFalse(result["verified_match"])
        self.assertIn("missing or invalid output", rec_bad["error"])

        # DRC mode requires .kicad_pcb
        vm_drc = pb.make_verification_mode(verify="drc", keep_pours=True, refill=False)
        with self.assertRaises(ValueError):
            pb._default_arm_runner(board_info, arm_cfg, work, vm_drc)

        # DRC mode with .kicad_pcb and mocked roundtrip_runner
        pcb = _make_fake_board(self.root, "board_a")
        board_info_pcb = dict(board_info, pcb_path=pcb)
        work_drc = os.path.join(self.root, "work_drc")

        rec_crash, _ = pb._default_arm_runner(board_info, arm_cfg, work, vm,
                                               process_runner=lambda c, t: (-11, 0.1, 0.0, ""))
        self.assertEqual(rec_crash["status"], "crash")
        rec_missing, _ = pb._default_arm_runner(
            board_info_pcb, arm_cfg, work_drc, vm_drc, roundtrip_runner=lambda *a, **kw: {"router_exit": 0}
        )
        self.assertEqual(rec_missing["status"], "missing_export")

        def fake_rt(src_pcb, outdir, exe, rargs, keep_pours=False, route_timeout=None, refill=None):
            self.assertTrue(keep_pours)
            self.assertIs(refill, False)
            _write_text(os.path.join(outdir, "board_a.ses"), "(session x\n  (routes ok))\n")
            _write_text(os.path.join(outdir, "board_a.route.json"), "{}")
            _write_text(os.path.join(outdir, "board_a.routed.kicad_pcb"), "(kicad_pcb)")
            _write_text(os.path.join(outdir, "board_a.routed.drc.json"), "{}")
            return {
                "router_exit": 0,
                "route_seconds": 1.25,
                "timed_out": False,
                "router": {"seconds": 1.1, "expansions": 99, "searches": 5, "connections": 4, "connections_routed": 4, "stopped_early": False},
                "score": {"routed": 4, "total": 4},
                "new_violations": ["v2", "v1"],
                "copper": {"vias": 1},
            }

        rec_drc, arts_drc = pb._default_arm_runner(board_info_pcb, arm_cfg, work_drc, vm_drc, roundtrip_runner=fake_rt)
        self.assertEqual(rec_drc["status"], "ok")
        self.assertEqual(sorted(arts_drc.keys()), ["drc", "report", "routed_pcb", "ses"])
        self.assertEqual(pb.canonicalize_arm_result(rec_drc)["new_violations"], ["v1", "v2"])

        def run_with(**changes):
            return pb._default_arm_runner(
                board_info_pcb, arm_cfg, work_drc, vm_drc,
                roundtrip_runner=lambda *a, **kw: dict(fake_rt(*a, **kw), **changes),
            )[0]

        self.assertEqual(run_with(router_exit=-11)["status"], "crash")
        self.assertEqual(run_with(timed_out=True, router_exit=None)["status"], "timeout")
        self.assertEqual(run_with(new_violations=None)["status"], "missing_export")
        self.assertEqual(run_with(new_violations=[], score={"unconnected": 0})["status"], "ok")
        # A board export cannot use a session left in the work folder.
        board_only = run_with(router_kind="template-pcb")
        self.assertIsNone(board_only["session_sha256"])
        self.assertTrue(pb.canonicalize_arm_result(board_only)["board_export"])

        with self.assertRaises(pb.PairedRunInterrupted):
            pb._default_arm_runner(
                board_info_pcb, arm_cfg, work_drc, vm_drc,
                roundtrip_runner=lambda *a, **kw: {"router_exit": 143},
            )

    def test_collect_board_specs_and_prepare_arm_configs_validation(self):
        rules_json = _write_text(os.path.join(self.root, "rules.json"), json.dumps({"board_a": ["--min-width-um", "200"]}))
        dsn_dir = os.path.join(self.root, "dsns_in")
        os.makedirs(dsn_dir)
        _write_text(os.path.join(dsn_dir, "from_dir.dsn"), "(pcb x (resolution um 10))\n")
        _write_text(os.path.join(dsn_dir, "ignore.txt"), "x")

        specs = pb.collect_board_specs(board_paths=[self.dsn_a], dsn_dir=dsn_dir, rules_json=rules_json)
        self.assertEqual([s["board"] for s in specs], ["from_dir", "board_a"])
        self.assertEqual(specs[1]["explicit_rule_args"], ["--min-width-um", "200"])

        # Mocked boards_dir and demos discovery
        pcb_c = _make_fake_board(self.root, "corpus_b")
        pcb_d = _make_fake_board(self.root, "demo_b")
        with mock.patch.object(pb.bench, "corpus_boards", return_value=("krt", [(pcb_c, False)])), \
             mock.patch.object(pb.bench, "demo_boards", return_value=[pcb_d]):
            specs2 = pb.collect_board_specs(
                boards_dir="fake_corpus",
                demos=True,
                export_dir=os.path.join(self.root, "exp"),
                exporter=_make_fake_exporter(),
            )
        self.assertEqual([s["board"] for s in specs2], ["corpus_b", "demo_b"])

        # Validation error branches
        with self.assertRaises(ValueError):
            pb.collect_board_specs()
        with self.assertRaises(ValueError):
            pb.collect_board_specs(board_paths=[os.path.join(self.root, "bad.txt")])
        with self.assertRaises(FileNotFoundError):
            pb.collect_board_specs(board_paths=[os.path.join(self.root, "missing.dsn")])
        with self.assertRaises(ValueError):
            pb.collect_board_specs(board_paths=[self.dsn_a, self.dsn_a])
        with self.assertRaises(ValueError):
            pb.collect_board_specs(board_paths=[pcb_c], export_dir=None)

        with self.assertRaises(ValueError):
            pb.prepare_arm_configs([])
        with self.assertRaises(ValueError):
            pb.prepare_arm_configs([("bad name!", self.exe_a, [])])
        with self.assertRaises(ValueError):
            pb.prepare_arm_configs([("base", self.exe_a, []), ("BASE", self.exe_b, [])])

    def test_run_paired_benchmark_validation_errors(self):
        with self.assertRaises(ValueError):
            pb.run_paired_benchmark(arms=[("a", self.exe_a, [])], board_paths=[self.dsn_a], mode="bogus")
        with self.assertRaises(ValueError):
            pb.run_paired_benchmark(arms=[("a", self.exe_a, [])], board_paths=[self.dsn_a], mode="paired")
        with self.assertRaises(ValueError):
            pb.run_paired_benchmark(arms=[("a", self.exe_a, [])], board_paths=[self.dsn_a], mode="timing")
        with self.assertRaises(ValueError):
            pb.run_paired_benchmark(
                arms=[("a", self.exe_a, []), ("b", self.exe_b, [])],
                board_paths=[self.dsn_a],
                mode="timing",
                rounds=0,
                kicad_build="10.0.8",
            )
        with self.assertRaises(ValueError):
            pb.run_paired_benchmark(
                arms=[("a", self.exe_a, []), ("b", self.exe_b, [])],
                board_paths=[self.dsn_a],
                common_args=["--input", "x.dsn"],
                kicad_build="10.0.8",
            )
        with self.assertRaises(ValueError):
            pb.run_paired_benchmark(
                arms=[("a", self.exe_a, []), ("b", self.exe_b, [])],
                board_paths=[self.dsn_a],
                common_args=["--min-clearance-um"],
                kicad_build="10.0.8",
            )

    def test_cli_main_and_summary_and_error_codes(self):
        out_dir = os.path.join(self.root, "cli_out")
        ledger_file = os.path.join(self.root, "cli_ledger.json")
        calls = []

        # --help exits 0 cleanly
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            with self.assertRaises(SystemExit) as cm:
                pb.main(["--help"])
        self.assertEqual(cm.exception.code, 0)
        self.assertIn("--mode", buf.getvalue())

        # Matching arms with --require-identical -> exit 0, common args after `--` accepted
        same_exe_calls = []
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = pb.main(
                [
                    "--arm", f"base={self.exe_a}",
                    "--arm", f"cand={self.exe_a}",
                    "--out", out_dir,
                    "--ledger", ledger_file,
                    "--threads", "2",
                    "--kicad-build", "10.0.8",
                    "--require-identical",
                    "--quiet",
                    self.dsn_a,
                    "--", "--min-clearance-um=220", "--explain-unrouted",
                ],
                arm_runner=_make_fake_arm_runner(same_exe_calls),
            )
        self.assertEqual(rc, 0)
        self.assertIn("| same |", buf.getvalue())
        self.assertTrue(os.path.isfile(ledger_file))

        replay = os.path.join(self.root, "replay.json")
        with mock.patch.object(pb, "run_paired_benchmark", side_effect=AssertionError("router call")):
            self.assertEqual(pb.main(["--rescore", ledger_file, "--json", replay]), 0)
        again, error = pb.load_json_safe(replay)
        self.assertIsNone(error)
        self.assertEqual(again, pb.load_json_safe(ledger_file)[0])
        with open(ledger_file, "rb") as original, open(replay, "rb") as copy:
            self.assertEqual(copy.read(), original.read())
        self.assertTrue(again["canonical"]["boards"][0]["comparison"]["verified_match"])

        with contextlib.redirect_stdout(io.StringIO()) as summary:
            code = pb.main(
                ["--arm", f"base={self.exe_a}", "--arm", f"cand={self.exe_b}", "--require-identical",
                 "--out", os.path.join(self.root, "unverified"), "--kicad-build", "10.0.9", "--quiet", self.dsn_a],
                arm_runner=_make_fake_arm_runner([], overrides={("board_a", "base"): {"expansions": None}}),
            )
        self.assertEqual(code, 1)
        self.assertIn("| unverified |", summary.getvalue())

        # Differing arms with --require-identical -> exit 1 and DIFF in summary
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc_diff = pb.main(
                [
                    "--arm", f"base={self.exe_a}",
                    "--arm", f"cand={self.exe_b}",
                    "--out", os.path.join(self.root, "cli_diff"),
                    "--threads", "2",
                    "--kicad-build", "10.0.8",
                    "--require-identical",
                    "--quiet",
                    self.dsn_a,
                ],
                arm_runner=_make_fake_arm_runner(calls),
            )
        self.assertEqual(rc_diff, 1)
        self.assertIn("| DIFF |", buf.getvalue())

        # Failed arm -> exit 1 and FAIL / ERR in summary
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc_fail = pb.main(
                [
                    "--arm", f"base={self.exe_a}",
                    "--arm", f"cand={self.exe_b}",
                    "--out", os.path.join(self.root, "cli_fail"),
                    "--kicad-build", "10.0.8",
                    "--quiet",
                    self.dsn_a,
                ],
                arm_runner=_make_fake_arm_runner([], fail_on={("board_a", "cand"): "router failed"}),
            )
        self.assertEqual(rc_fail, 1)
        self.assertIn("ERR(error)", buf.getvalue())
        self.assertIn("| FAIL |", buf.getvalue())

        # A reproducible failure is still a failure, even if both arms failed alike.
        failed = os.path.join(self.root, "both_failed")
        with contextlib.redirect_stdout(io.StringIO()) as summary:
            code = pb.main(
                ["--arm", f"base={self.exe_a}", "--arm", f"cand={self.exe_b}", "--out", failed,
                 "--kicad-build", "10.0.9", "--quiet", self.dsn_a],
                arm_runner=_make_fake_arm_runner([], fail_on={("board_a", a): "no session" for a in ("base", "cand")}),
            )
        self.assertEqual(code, 1)
        self.assertIn("| FAIL |", summary.getvalue())
        failed_file = os.path.join(failed, "ledger.json")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(pb.main(["--rescore", failed_file]), 1)
        failed_ledger = pb.load_json_safe(failed_file)[0]
        comparison = failed_ledger["canonical"]["boards"][0]["comparison"]
        self.assertEqual(comparison["counts"]["errors"], 2)
        self.assertFalse(comparison["verified_match"])
        comparison["verified_match"] = True
        with self.assertRaisesRegex(ValueError, "intact"):
            pb._replay_pairs(failed_ledger)

        # Interrupted run -> exit 130
        err_buf = io.StringIO()
        with contextlib.redirect_stderr(err_buf):
            rc_int = pb.main(
                [
                    "--arm", f"base={self.exe_a}",
                    "--arm", f"cand={self.exe_b}",
                    "--out", os.path.join(self.root, "cli_int"),
                    "--kicad-build", "10.0.8",
                    "--quiet",
                    self.dsn_a,
                ],
                arm_runner=_make_fake_arm_runner([], signal_on={("board_a", "cand")}),
            )
        self.assertEqual(rc_int, 130)
        self.assertIn("interrupted", err_buf.getvalue())

        # Missing board file -> exit 2
        err_buf = io.StringIO()
        with contextlib.redirect_stderr(err_buf):
            rc_err = pb.main([
                "--arm", f"base={self.exe_a}",
                "--arm", f"cand={self.exe_b}",
                "--kicad-build", "10.0.8",
                os.path.join(self.root, "does_not_exist.dsn"),
            ])
        self.assertEqual(rc_err, 2)
        self.assertIn("error:", err_buf.getvalue())

        # CLI argument validation errors -> SystemExit(2)
        for bad_argv in (
            [],
            ["--arm", "not_a_spec"],
            ["--arm", f"only={self.exe_a}", self.dsn_a],
            ["--arm", f"a={self.exe_a}", "--arm", f"b={self.exe_b}", "--threads", "0", self.dsn_a],
            ["--arm", f"a={self.exe_a}", "--arm", f"b={self.exe_b}", "--rounds", "0", self.dsn_a],
            ["--arm", f"a={self.exe_a}", "--arm", f"b={self.exe_b}", "--route-timeout", "-1", self.dsn_a],
        ):
            with contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit) as cm:
                    pb.main(bad_argv)
            self.assertEqual(cm.exception.code, 2)

    def test_sigterm_handler_translation_posix(self):
        installed = {}

        def fake_signal(sig, handler):
            installed[sig] = handler

        with mock.patch.object(pb.os, "name", "posix"), \
             mock.patch.object(pb.signal, "getsignal", return_value=signal.SIG_DFL), \
             mock.patch.object(pb.signal, "signal", side_effect=fake_signal):
            prev = pb._install_sigterm_handler()
        self.assertEqual(prev, signal.SIG_DFL)
        with self.assertRaises(pb.PairedRunInterrupted):
            installed[signal.SIGTERM](signal.SIGTERM, None)


if __name__ == "__main__":
    unittest.main()
