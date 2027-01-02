#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for repeatable benchmark records (plan item 283).

Covers portable commands, input and canonical DSN hashes, per-net results,
backward compatibility with historical records, strict and legacy repeat checks,
and a live KiCad 10.0.9 end-to-end record-and-repeat check when available.
"""
import contextlib
import hashlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import bench_history as bh  # noqa: E402
import bench_repeat as br  # noqa: E402
import check_local_paths as clp  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402


MINIMAL_STRIPPED_PCB = """(kicad_pcb (version 20241229) (generator "pcbnew")
  (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (net 0 "") (net 1 "SIG_A") (net 2 "SIG_B") (net 3 "ONE_PAD")
  (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))
  (footprint "Test:P" (layer "F.Cu") (at 5 5)
    (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG_A"))
    (pad "2" smd circle (at 0 5) (size 1 1) (layers "F.Cu") (net 2 "SIG_B"))
    (pad "3" smd circle (at 0 10) (size 1 1) (layers "F.Cu") (net 3 "ONE_PAD"))
  )
  (footprint "Test:P" (layer "F.Cu") (at 20 5)
    (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG_A"))
    (pad "2" smd circle (at 0 5) (size 1 1) (layers "F.Cu") (net 2 "SIG_B"))
  )
)
"""

MINIMAL_ROUTED_PCB = MINIMAL_STRIPPED_PCB[:-2] + """
  (segment (start 5 5) (end 20 5) (width 0.25) (layer "F.Cu") (net 1))
)
"""


def _sha_bytes(data):
    return hashlib.sha256(data).hexdigest()


def _write_text(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


class PortablePathsAndDsnHash(unittest.TestCase):
    def test_canonical_dsn_sha256_strips_only_header_directory(self):
        with tempfile.TemporaryDirectory() as d:
            a = os.path.join(d, "dir_a", "board.dsn")
            b = os.path.join(d, "dir_b", "board.dsn")
            c = os.path.join(d, "dir_c", "board.dsn")
            body = '  (parser\n    (string_quote ")\n  )\n)\n'
            _write_text(a, '(pcb "/tmp/dir_a/board.dsn"\n' + body)
            _write_text(b, '(pcb "C:\\temp\\dir_b\\board.dsn"\n' + body)
            _write_text(c, '(pcb "/tmp/dir_c/board.dsn"\n' + body.replace("parser", "Parser"))
            self.assertEqual(kr.canonical_dsn_sha256(a), kr.canonical_dsn_sha256(b))
            self.assertNotEqual(kr.canonical_dsn_sha256(a), kr.canonical_dsn_sha256(c))
            # Unquoted DSN header (SWIG-free exporter format) hashes cleanly too.
            u = os.path.join(d, "u", "board.dsn")
            _write_text(u, "(pcb /tmp/u/board.dsn\n" + body)
            self.assertIsNotNone(kr.canonical_dsn_sha256(u))
            self.assertIsNone(kr.canonical_dsn_sha256(os.path.join(d, "missing.dsn")))

    def test_portable_paths_and_commands_avoid_local_home_paths(self):
        with tempfile.TemporaryDirectory() as d:
            repo = os.path.join(d, "repo")
            demos = os.path.join(d, "demos")
            outdir = os.path.join(d, "out")
            board = os.path.join(demos, "ecc83", "ecc83-pp.kicad_pcb")
            pro = os.path.join(demos, "ecc83", "ecc83-pp.kicad_pro")
            plan = os.path.join(repo, "bench", "plan.json")
            dsn = os.path.join(outdir, "ecc83-pp.dsn")
            _write_text(board, "(kicad_pcb)")
            _write_text(pro, "{}")
            _write_text(plan, '{"version": 1}')
            _write_text(dsn, '(pcb "/tmp/x/ecc83-pp.dsn"\n)\n')

            self.assertEqual(
                kr.portable_input_path(board, repo_root=repo, demos_dir=demos, outdir=outdir),
                "{kicad_demos}/ecc83/ecc83-pp.kicad_pcb",
            )
            self.assertEqual(
                kr.portable_input_path(plan, repo_root=repo, demos_dir=demos, outdir=outdir),
                "bench/plan.json",
            )
            self.assertEqual(
                kr.portable_input_path(dsn, repo_root=repo, demos_dir=demos, outdir=outdir),
                "{outdir}/ecc83-pp.dsn",
            )

            cmd, opt_files = kr.portable_run_command(
                board,
                ["--threads", "16", "--plan", plan, f"--fab-profile={plan}", "--escape-planner"],
                keep_pours=True,
                no_swig=True,
                route_timeout=600,
                repo_root=repo,
                demos_dir=demos,
            )
            self.assertEqual(
                cmd,
                [
                    "python3", "tools/kicad_roundtrip.py", "--no-swig", "run",
                    "{kicad_demos}/ecc83/ecc83-pp.kicad_pcb", "{outdir}", "{router}",
                    "--keep-pours", "--route-timeout", "600",
                    "--threads", "16", "--plan", "bench/plan.json",
                    "--fab-profile=bench/plan.json", "--escape-planner",
                ],
            )
            self.assertEqual(opt_files, {"bench/plan.json": kr.file_sha256(plan)})
            inputs = kr.collect_run_inputs(board, dsn, opt_files, repo_root=repo, demos_dir=demos, outdir=outdir)
            self.assertEqual(
                sorted(inputs),
                [
                    "bench/plan.json",
                    "{kicad_demos}/ecc83/ecc83-pp.kicad_pcb",
                    "{kicad_demos}/ecc83/ecc83-pp.kicad_pro",
                    "{outdir}/ecc83-pp.dsn",
                ],
            )
            payload = json.dumps({"command": cmd, "inputs": inputs}).encode("utf-8")
            self.assertEqual(clp.matches(payload), [])

    def test_per_net_results_reports_routed_unrouted_and_skips_one_pad_nets(self):
        with tempfile.TemporaryDirectory() as d:
            stripped = os.path.join(d, "b.kicad_pcb")
            routed = os.path.join(d, "b.routed.kicad_pcb")
            _write_text(stripped, MINIMAL_STRIPPED_PCB)
            _write_text(routed, MINIMAL_ROUTED_PCB)
            nets = kr.per_net_results(stripped, routed)
            self.assertEqual(
                nets,
                {
                    "SIG_A": {"connections": 1, "routed": 1, "open": 0, "status": "routed"},
                    "SIG_B": {"connections": 1, "routed": 0, "open": 1, "status": "unrouted"},
                },
            )
            # Empty stub files return None instead of crashing stubbed tests.
            empty = os.path.join(d, "empty.kicad_pcb")
            _write_text(empty, "")
            self.assertIsNone(kr.per_net_results(empty, routed))
            self.assertIsNone(kr.per_net_results(stripped, os.path.join(d, "missing.kicad_pcb")))


class RecordEnrichmentAndCompat(unittest.TestCase):
    def test_condense_preserves_new_fields_and_stays_backward_compatible(self):
        old_row = {
            "board": "ecc83-pp",
            "score": {"routed": 20, "connections": 20, "unconnected": 0, "percent": 100.0},
            "route_seconds": 0.1,
            "new_violations": [],
            "copper": {"vias": 0, "tracks": 10, "track_mm": 50.0},
        }
        condensed_old = bh.condense(old_row)
        for key in ("command", "inputs", "kicad_version", "session_sha256", "nets"):
            self.assertNotIn(key, condensed_old)

        new_row = dict(
            old_row,
            command=["python3", "tools/kicad_roundtrip.py", "run", "{kicad_demos}/ecc83/ecc83-pp.kicad_pcb",
                     "{outdir}", "{router}"],
            inputs={"{kicad_demos}/ecc83/ecc83-pp.kicad_pcb": "a" * 64, "{outdir}/ecc83-pp.dsn": "b" * 64},
            kicad_version="10.0.9",
            session_sha256="c" * 64,
            nets={"GND": {"connections": 4, "routed": 4, "open": 0, "status": "routed"}},
        )
        condensed_new = bh.condense(new_row)
        self.assertEqual(condensed_new["command"], new_row["command"])
        self.assertEqual(condensed_new["inputs"], new_row["inputs"])
        self.assertEqual(condensed_new["kicad_version"], "10.0.9")
        self.assertEqual(condensed_new["session_sha256"], "c" * 64)
        self.assertEqual(condensed_new["nets"], new_row["nets"])

        # Error rows also keep command, inputs, and kicad_version when present.
        err_row = {"board": "bad", "error": "router exited with 1", "route_seconds": 1.2,
                   "command": new_row["command"], "inputs": new_row["inputs"], "kicad_version": "10.0.9"}
        condensed_err = bh.condense(err_row)
        self.assertEqual(condensed_err["command"], new_row["command"])
        self.assertEqual(condensed_err["inputs"], new_row["inputs"])
        self.assertEqual(condensed_err["kicad_version"], "10.0.9")

    def test_record_falls_back_to_row_kicad_version(self):
        with tempfile.TemporaryDirectory() as d:
            run_path = os.path.join(d, "run.json")
            hist = os.path.join(d, "history")
            row = {
                "board": "b",
                "score": {"routed": 1, "connections": 1, "unconnected": 0, "percent": 100.0},
                "route_seconds": 0.1,
                "new_violations": [],
                "kicad_version": "10.0.9",
                "session_sha256": "d" * 64,
                "command": ["python3", "tools/kicad_roundtrip.py", "run", "b.kicad_pcb", "{outdir}", "{router}"],
                "inputs": {"b.kicad_pcb": "e" * 64},
                "nets": {"N1": {"connections": 1, "routed": 1, "open": 0, "status": "routed"}},
            }
            _write_text(run_path, json.dumps([row]))
            with mock.patch.object(bh, "kicad_version", return_value=None):
                saved_path = bh.record(run_path, "test", "abcdef1", date="2026-12-25",
                                       machine="test", history=hist)
            with open(saved_path, encoding="utf-8") as f:
                saved = json.load(f)
            self.assertEqual(saved["kicad"], "10.0.9")
            self.assertEqual(saved["routers"]["hyperroute"][0]["session_sha256"], "d" * 64)

    def test_existing_pc_and_krt_records_load_and_flag_legacy_schema(self):
        pc_newest = br.newest_record_path(bh.HISTORY, "pc")
        krt_newest = br.newest_record_path(bh.HISTORY, "krt-boards")
        for path in (pc_newest, krt_newest):
            with open(path, encoding="utf-8") as f:
                rec = json.load(f)
            rows = rec["routers"]["hyperroute"]
            self.assertTrue(rows)
            # Pre-Item-283 records do not crash schema validation and report missing repeat fields cleanly.
            missing = br.validate_row_schema(rows[0], rec.get("kicad"))
            if "session_sha256" not in rows[0]:
                self.assertIn("command", missing)
                self.assertIn("inputs", missing)
                self.assertIn("session_sha256", missing)
                self.assertIn("nets", missing)


class RepeatVerification(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = os.path.join(self.tmp.name, "repo")
        self.demos = os.path.join(self.tmp.name, "demos")
        self.router = os.path.join(self.tmp.name, "fake_hyperroute")
        os.makedirs(os.path.join(self.root, "tools"), exist_ok=True)
        os.makedirs(os.path.join(self.root, "bench", "corpus", "krt"), exist_ok=True)
        _write_text(os.path.join(self.root, "tools", "kicad_roundtrip.py"), "# stub\n")
        _write_text(self.router, "#!/bin/sh\n")

        self.alpha_pcb = os.path.join(self.demos, "alpha", "alpha.kicad_pcb")
        self.alpha_pro = os.path.join(self.demos, "alpha", "alpha.kicad_pro")
        self.beta_pcb = os.path.join(self.root, "bench", "corpus", "krt", "beta.kicad_pcb")
        _write_text(self.alpha_pcb, "(kicad_pcb (version 20241229) alpha-v1)\n")
        _write_text(self.alpha_pro, '{"board": {"name": "alpha"}}\n')
        _write_text(self.beta_pcb, "(kicad_pcb (version 20241229) beta-v1)\n")

        self.alpha_dsn_body = '  (parser (string_quote "))\n  (network alpha)\n)\n'
        self.beta_dsn_body = '  (parser (string_quote "))\n  (network beta)\n)\n'
        self.alpha_ses = "(session alpha.ses\n  (routes alpha)\n)\n"
        self.beta_ses = "(session beta.ses\n  (routes beta)\n)\n"
        self.alpha_nets = {"GND": {"connections": 2, "routed": 2, "open": 0, "status": "routed"}}
        self.beta_nets = {"NET1": {"connections": 3, "routed": 2, "open": 1, "status": "partial"}}

        tmp_dsn_a = os.path.join(self.tmp.name, "ref_alpha.dsn")
        tmp_dsn_b = os.path.join(self.tmp.name, "ref_beta.dsn")
        _write_text(tmp_dsn_a, '(pcb "/ref/alpha.dsn"\n' + self.alpha_dsn_body)
        _write_text(tmp_dsn_b, '(pcb "/ref/beta.dsn"\n' + self.beta_dsn_body)

        self.record_data = {
            "schema": 2,
            "label": "repeatable fixture",
            "commit": "1234567890abcdef",
            "date": "2026-12-25",
            "machine": "test box",
            "kicad": "10.0.9",
            "settings": "default",
            "notes": "",
            "versions": {},
            "routers": {
                "hyperroute": [
                    {
                        "board": "alpha",
                        "routed": 2,
                        "connections": 2,
                        "measure": "kicad",
                        "router_routed": 2,
                        "seconds": 0.1,
                        "new_violations": 0,
                        "vias": 0,
                        "tracks": 2,
                        "track_mm": 10.0,
                        "expansions": 100,
                        "kicad_version": "10.0.9",
                        "session_sha256": _sha_bytes(self.alpha_ses.encode("utf-8")),
                        "command": [
                            "python3", "tools/kicad_roundtrip.py", "run",
                            "{kicad_demos}/alpha/alpha.kicad_pcb", "{outdir}", "{router}",
                        ],
                        "inputs": {
                            "{kicad_demos}/alpha/alpha.kicad_pcb": kr.file_sha256(self.alpha_pcb),
                            "{kicad_demos}/alpha/alpha.kicad_pro": kr.file_sha256(self.alpha_pro),
                            "{outdir}/alpha.dsn": kr.canonical_dsn_sha256(tmp_dsn_a),
                        },
                        "nets": self.alpha_nets,
                    },
                    {
                        "board": "beta",
                        "routed": 2,
                        "connections": 3,
                        "measure": "kicad",
                        "router_routed": 2,
                        "seconds": 0.2,
                        "new_violations": 0,
                        "vias": 1,
                        "tracks": 3,
                        "track_mm": 15.0,
                        "expansions": 250,
                        "kicad_version": "10.0.9",
                        "session_sha256": _sha_bytes(self.beta_ses.encode("utf-8")),
                        "command": [
                            "python3", "tools/kicad_roundtrip.py", "run",
                            "bench/corpus/krt/beta.kicad_pcb", "{outdir}", "{router}",
                        ],
                        "inputs": {
                            "bench/corpus/krt/beta.kicad_pcb": kr.file_sha256(self.beta_pcb),
                            "{outdir}/beta.dsn": kr.canonical_dsn_sha256(tmp_dsn_b),
                        },
                        "nets": self.beta_nets,
                    },
                ]
            },
        }
        self.record_path = os.path.join(self.tmp.name, "0001_2026-12-25_fixture_1234567.json")
        self._save_record(self.record_data)

    def tearDown(self):
        self.tmp.cleanup()

    def _save_record(self, data, path=None):
        target = path or self.record_path
        _write_text(target, json.dumps(data, indent=1) + "\n")
        return target

    def _make_runner(self, *, ses_override=None, dsn_override=None, nets_override=None,
                     exp_override=None, viol_override=None, fail_board=None, timeout_board=None,
                     bad_json_board=None, invoked=None):
        ses_override = ses_override or {}
        dsn_override = dsn_override or {}
        nets_override = nets_override or {}
        exp_override = exp_override or {}
        viol_override = viol_override or {}

        def runner(cmd, timeout):
            run_idx = cmd.index("run")
            board_path, outdir = cmd[run_idx + 1], cmd[run_idx + 2]
            board = os.path.splitext(os.path.basename(board_path))[0]
            if invoked is not None:
                invoked.append((board, list(cmd)))
            if board == timeout_board:
                return None, "", "timeout"
            if board == bad_json_board:
                return 1, "not json", "crashed"
            if board == fail_board:
                return 1, json.dumps({"board": board, "error": "router exited with 1"}), ""

            dsn_body = dsn_override.get(board, self.alpha_dsn_body if board == "alpha" else self.beta_dsn_body)
            ses_text = ses_override.get(board, self.alpha_ses if board == "alpha" else self.beta_ses)
            nets = nets_override.get(board, self.alpha_nets if board == "alpha" else self.beta_nets)
            exps = exp_override.get(board, 100 if board == "alpha" else 250)
            viols = viol_override.get(board, [])

            dsn_path = os.path.join(outdir, board + ".dsn")
            ses_path = os.path.join(outdir, board + ".ses")
            _write_text(dsn_path, f'(pcb "{dsn_path}"\n' + dsn_body)
            _write_text(ses_path, ses_text)
            base_raw = {
                "coordinate_units": "mm",
                "kicad_version": "10.0.9",
                "included_severities": ["error", "warning"],
                "violations": [],
                "unconnected_items": [],
            }
            routed_viols = [
                {
                    "type": v.split("|", 1)[0] if isinstance(v, str) and "|" in v else "clearance",
                    "severity": "error",
                    "items": [{"description": f"Track [{board}] {idx}", "uuid": f"u-{idx}",
                               "pos": {"x": float(idx), "y": 1.0}}],
                }
                for idx, v in enumerate(viols or ())
            ]
            routed_raw = dict(base_raw, violations=routed_viols)
            base_drc = kr.drc_summary(base_raw, os.path.join(outdir, board + ".unrouted.drc.json"))
            routed_drc = kr.drc_summary(routed_raw, os.path.join(outdir, board + ".routed.drc.json"))
            row = {
                "board": board,
                "kicad_version": "10.0.9",
                "session_sha256": kr.file_sha256(ses_path),
                "nets": nets,
                "unrouted_baseline": base_drc,
                "drc": routed_drc,
                "score": {"routed": 2, "connections": 2 if board == "alpha" else 3},
                "copper": {"vias": 0 if board == "alpha" else 1, "tracks": 2 if board == "alpha" else 3,
                           "track_mm": 10.0 if board == "alpha" else 15.0},
                "router": {"connections_routed": 2, "expansions": exps},
            }
            row["new_violations"], row["drc_comparison"] = kr.drc_comparison(row)
            return 0, json.dumps(row) + "\n", ""

        return runner

    def test_matching_record_passes_and_writes_json_and_md(self):
        invoked = []
        rep = br.repeat_record(
            self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(invoked=invoked), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertTrue(rep["ok"], rep)
        self.assertEqual(rep["failures"], [])
        self.assertEqual([b["board"] for b in rep["boards"]], ["alpha", "beta"])
        self.assertEqual([name for name, _ in invoked], ["alpha", "beta"])

        # CLI entry via bench_history.py repeat writes --json and --md cleanly.
        out_json = os.path.join(self.tmp.name, "repeat.json")
        out_md = os.path.join(self.tmp.name, "repeat.md")
        buf = io.StringIO()
        with mock.patch.object(br, "detect_kicad_version", return_value="10.0.9"), \
                mock.patch.object(kr, "run_tree", side_effect=self._make_runner()), \
                contextlib.redirect_stdout(buf):
            rc = bh.main([
                "repeat", self.record_path, "--router", self.router,
                "--demos-dir", self.demos, "--repo-root", self.root,
                "--json", out_json, "--md", out_md,
            ])
        self.assertEqual(rc, 0)
        self.assertIn("| alpha | PASS | strict |", buf.getvalue())
        self.assertTrue(os.path.isfile(out_json))
        self.assertTrue(os.path.isfile(out_md))

    def test_changing_one_input_byte_fails_and_names_the_board(self):
        # Plan item 283 required test: change one input byte in a test record -> fail and name the board.
        mutated = json.loads(json.dumps(self.record_data))
        key = "{kicad_demos}/alpha/alpha.kicad_pcb"
        orig = mutated["routers"]["hyperroute"][0]["inputs"][key]
        mutated["routers"]["hyperroute"][0]["inputs"][key] = ("0" if orig[0] != "0" else "1") + orig[1:]
        bad_record = self._save_record(mutated, os.path.join(self.tmp.name, "bad_hash.json"))

        invoked = []
        rep = br.repeat_record(
            bad_record, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(invoked=invoked), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep["ok"])
        self.assertTrue(any("alpha" in msg and "input hash mismatch" in msg for msg in rep["failures"]), rep["failures"])
        # Corrupted alpha is not routed; clean beta still runs and passes.
        self.assertEqual([name for name, _ in invoked], ["beta"])
        self.assertFalse(rep["boards"][0]["ok"])
        self.assertTrue(rep["boards"][1]["ok"])

        # Also test mutating one actual byte of beta's .kicad_pcb file on disk.
        with open(self.beta_pcb, "rb") as f:
            raw = bytearray(f.read())
        raw[-2] ^= 0x01
        with open(self.beta_pcb, "wb") as f:
            f.write(raw)
        invoked2 = []
        rep2 = br.repeat_record(
            self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(invoked=invoked2), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep2["ok"])
        self.assertTrue(any("beta" in msg and "input hash mismatch" in msg for msg in rep2["failures"]), rep2["failures"])
        self.assertEqual([name for name, _ in invoked2], ["alpha"])

    def test_mutated_session_byte_fails_and_names_the_board(self):
        rep = br.repeat_record(
            self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(ses_override={"beta": self.beta_ses + " "}),
            kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep["ok"])
        self.assertTrue(any("beta" in msg and "session mismatch" in msg for msg in rep["failures"]), rep["failures"])
        self.assertTrue(rep["boards"][0]["ok"])
        self.assertFalse(rep["boards"][1]["ok"])

    def test_mutated_dsn_byte_fails_and_names_the_board(self):
        rep = br.repeat_record(
            self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(dsn_override={"alpha": self.alpha_dsn_body.replace("alpha", "alphaX")}),
            kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep["ok"])
        self.assertTrue(any("alpha" in msg and "exported DSN hash mismatch" in msg for msg in rep["failures"]),
                        rep["failures"])

    def test_missing_input_file_fails_and_names_the_board(self):
        os.remove(self.alpha_pro)
        rep = br.repeat_record(
            self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep["ok"])
        self.assertTrue(any("alpha" in msg and "missing input" in msg for msg in rep["failures"]), rep["failures"])

    def test_per_net_diff_fails_and_names_board_and_net(self):
        changed_nets = {"NET1": {"connections": 3, "routed": 1, "open": 2, "status": "partial"}}
        rep = br.repeat_record(
            self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(nets_override={"beta": changed_nets}),
            kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep["ok"])
        self.assertTrue(any("beta" in msg and "NET1" in msg for msg in rep["failures"]), rep["failures"])
        self.assertIn("NET1", rep["boards"][1]["net_diffs"])
        # Missing nets dict also fails cleanly.
        rep2 = br.repeat_record(
            self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(nets_override={"alpha": None}),
            kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep2["ok"])
        self.assertTrue(any("alpha" in msg and "no per-net results" in msg for msg in rep2["failures"]))

    def test_kicad_version_expansions_drc_and_process_failures(self):
        rep_ver = br.repeat_record(
            self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(), kicad_version_fn=lambda: "10.0.8",
        )
        self.assertFalse(rep_ver["ok"])
        self.assertTrue(any("alpha" in m and "KiCad version mismatch" in m for m in rep_ver["failures"]))

        rep_exp = br.repeat_record(
            self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(exp_override={"alpha": 101}, viol_override={"beta": ["clearance|x"]}),
            kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep_exp["ok"])
        self.assertTrue(any("alpha" in m and "expansions mismatch" in m for m in rep_exp["failures"]))
        self.assertTrue(any("beta" in m and "new DRC violations mismatch" in m for m in rep_exp["failures"]))

        for kwargs, needle in (
            ({"timeout_board": "alpha"}, "timed out"),
            ({"bad_json_board": "alpha"}, "no JSON result"),
            ({"fail_board": "alpha"}, "repeat failed with error"),
        ):
            with self.subTest(needle=needle):
                rep = br.repeat_record(
                    self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
                    runner=self._make_runner(**kwargs), kicad_version_fn=lambda: "10.0.9",
                )
                self.assertFalse(rep["ok"])
                self.assertTrue(any("alpha" in m and needle in m for m in rep["failures"]), rep["failures"])

    def test_board_filter_and_command_overrides(self):
        invoked = []
        rep = br.repeat_record(
            self.record_path, self.router, boards=["beta"], demos_dir=self.demos, repo_root=self.root,
            route_timeout=300, threads=4, no_swig=True,
            runner=self._make_runner(invoked=invoked), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertTrue(rep["ok"], rep)
        self.assertEqual(len(invoked), 1)
        board, cmd = invoked[0]
        self.assertEqual(board, "beta")
        self.assertIn("--no-swig", cmd)
        self.assertIn("--route-timeout", cmd)
        self.assertIn("300", cmd)
        self.assertIn("--threads", cmd)
        self.assertIn("4", cmd)

        # Unknown board in --boards fails and names it.
        rep_missing = br.repeat_record(
            self.record_path, self.router, boards=["alpha,unknown_board"], demos_dir=self.demos,
            repo_root=self.root, runner=self._make_runner(), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep_missing["ok"])
        self.assertTrue(any("unknown_board" in m for m in rep_missing["failures"]))

    def test_legacy_record_refused_in_strict_mode_and_verified_with_allow_legacy(self):
        legacy = json.loads(json.dumps(self.record_data))
        legacy["corpus"] = {
            "name": "krt",
            "boards": [{"board": "beta", "file": "beta.kicad_pcb", "keep_pours": False}],
        }
        legacy["routers"]["hyperroute"] = [legacy["routers"]["hyperroute"][1]]
        for key in ("command", "inputs", "kicad_version", "session_sha256", "nets"):
            legacy["routers"]["hyperroute"][0].pop(key, None)
        legacy_path = self._save_record(legacy, os.path.join(self.tmp.name, "legacy.json"))

        strict_rep = br.repeat_record(
            legacy_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(strict_rep["ok"])
        self.assertTrue(any("beta" in m and "lacks repeatable fields" in m for m in strict_rep["failures"]))

        legacy_ok = br.repeat_record(
            legacy_path, self.router, demos_dir=self.demos, repo_root=self.root, allow_legacy=True,
            runner=self._make_runner(), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertTrue(legacy_ok["ok"], legacy_ok)
        self.assertEqual(legacy_ok["boards"][0]["mode"], "legacy_counts_only")

        legacy_bad = br.repeat_record(
            legacy_path, self.router, demos_dir=self.demos, repo_root=self.root, allow_legacy=True,
            runner=self._make_runner(exp_override={"beta": 999}), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(legacy_bad["ok"])
        self.assertTrue(any("beta" in m and "expansions mismatch" in m for m in legacy_bad["failures"]))

    def test_cli_error_paths_and_series_selection(self):
        hist = os.path.join(self.tmp.name, "hist")
        os.makedirs(os.path.join(hist, "pc"), exist_ok=True)
        shutil.copyfile(self.record_path, os.path.join(hist, "pc", "0001_2026-12-25_a_1234567.json"))
        self.assertTrue(br.newest_record_path(hist, "pc").endswith("0001_2026-12-25_a_1234567.json"))
        with self.assertRaises(ValueError):
            br.newest_record_path(hist, "missing-series")
        os.makedirs(os.path.join(hist, "empty"), exist_ok=True)
        with self.assertRaises(ValueError):
            br.newest_record_path(hist, "empty")

        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc = br.main(["--history", hist, "--series", "missing-series", "--router", self.router])
        self.assertEqual(rc, 1)
        self.assertIn("FAIL:", err.getvalue())

    def test_token_resolution_option_replacement_and_error_rows(self):
        # resolve_input_path & resolve_command_token edge cases
        with self.assertRaises(ValueError):
            br.resolve_input_path("{outdir}", repo_root=self.root)
        with self.assertRaises(ValueError):
            br.resolve_input_path("{outdir}/a.dsn", repo_root=self.root)
        with self.assertRaises(ValueError):
            br.resolve_input_path("{kicad_demos}/a.kicad_pcb", repo_root=self.root, demos_dir=None)
        with self.assertRaises(ValueError):
            br.resolve_command_token("{router}", repo_root=self.root, router=None)
        self.assertEqual(br.resolve_input_path("{outdir}", repo_root=self.root, outdir="/tmp/o"), "/tmp/o")
        self.assertTrue(br.resolve_input_path("{repo}/tools/bench.py", repo_root=self.root).endswith("bench.py"))
        self.assertEqual(br.resolve_input_path("~/x", repo_root=self.root), os.path.expanduser("~/x"))
        self.assertEqual(br.resolve_input_path(self.router, repo_root=self.root), self.router)
        self.assertTrue(
            br.resolve_command_token("--plan={repo}/tools/kicad_roundtrip.py", repo_root=self.root).startswith("--plan=")
        )
        self.assertTrue(
            br.resolve_command_token("--plan=tools/kicad_roundtrip.py", repo_root=self.root).endswith("kicad_roundtrip.py")
        )
        self.assertEqual(br.resolve_command_token("--unknown=val", repo_root=self.root), "--unknown=val")
        self.assertEqual(br.resolve_command_token("~/x", repo_root=self.root), os.path.expanduser("~/x"))
        self.assertEqual(br.resolve_command_token("{repo}/tools", repo_root=self.root), os.path.join(self.root, "tools"))

        # build_command replaces existing --route-timeout= and --threads flags
        cmd = br.build_command(
            ["python3", "tools/kicad_roundtrip.py", "run", "{kicad_demos}/alpha/alpha.kicad_pcb",
             "{outdir}", "{router}", "--route-timeout=120", "--threads", "16"],
            repo_root=self.root, demos_dir=self.demos, outdir="/tmp/o", router=self.router,
            route_timeout=450, threads=4, no_swig=True,
        )
        self.assertEqual(cmd[cmd.index("--route-timeout") + 1], "450")
        self.assertEqual(cmd[cmd.index("--threads") + 1], "4")
        self.assertEqual(br._effective_route_timeout(cmd), 450.0)
        self.assertEqual(br._effective_route_timeout(["--route-timeout=90"]), 90.0)
        self.assertIsNone(br._effective_route_timeout(["--route-timeout", "bad"]))
        self.assertIsNone(br._effective_route_timeout(["--route-timeout=bad"]))
        with self.assertRaises(ValueError):
            br.build_command([], repo_root=self.root)

        # check_input_hashes reports unresolvable {kicad_demos} cleanly naming board
        checked, fails = br.check_input_hashes(
            "alpha", {"{kicad_demos}/alpha/alpha.kicad_pcb": "a" * 64},
            repo_root=self.root, demos_dir=None, phase="pre",
        )
        self.assertFalse(checked[0]["ok"])
        self.assertTrue(any("alpha" in f for f in fails))

        # legacy_command_for_row handles demo board, keep_pours corpus board, and unknown board
        demo_cmd = br.legacy_command_for_row({}, {"board": "ecc83-pp"}, no_swig=True)
        self.assertIn("--no-swig", demo_cmd)
        self.assertIn("{kicad_demos}/ecc83/ecc83-pp.kicad_pcb", demo_cmd)
        pour_cmd = br.legacy_command_for_row(
            {"corpus": {"name": "krt", "boards": [{"board": "beta", "file": "beta.kicad_pcb", "keep_pours": True}]}},
            {"board": "beta"},
        )
        self.assertIn("--keep-pours", pour_cmd)
        with self.assertRaises(ValueError):
            br.legacy_command_for_row({}, {"board": "not_a_known_board"})

        # Recorded error row that unexpectedly succeeds fails naming board; missing router label raises ValueError
        with self.assertRaises(ValueError):
            br.repeat_record(self.record_path, self.router, label="other", demos_dir=self.demos, repo_root=self.root)

        err_rec = json.loads(json.dumps(self.record_data))
        err_rec["routers"]["hyperroute"] = [{
            "board": "alpha",
            "error": "router exited with 1",
            "kicad_version": "10.0.9",
            "command": err_rec["routers"]["hyperroute"][0]["command"],
            "inputs": {
                "{kicad_demos}/alpha/alpha.kicad_pcb": kr.file_sha256(self.alpha_pcb),
                "{kicad_demos}/alpha/alpha.kicad_pro": kr.file_sha256(self.alpha_pro),
            },
        }]
        err_path = self._save_record(err_rec, os.path.join(self.tmp.name, "err_rec.json"))
        rep_unexpected = br.repeat_record(
            err_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep_unexpected["ok"])
        self.assertTrue(any("alpha" in f and "repeat succeeded" in f for f in rep_unexpected["failures"]))

    def test_incomplete_or_null_drc_in_repeat_or_record_always_fails(self):
        # 1. Repeated run missing physical DRC evidence (e.g. error-only or null new_violations)
        #    MUST fail cleanly without TypeError on len(None).
        def incomplete_runner(cmd, timeout):
            run_idx = cmd.index("run")
            board_path, outdir = cmd[run_idx + 1], cmd[run_idx + 2]
            board = os.path.splitext(os.path.basename(board_path))[0]
            dsn_body = self.alpha_dsn_body if board == "alpha" else self.beta_dsn_body
            ses_text = self.alpha_ses if board == "alpha" else self.beta_ses
            nets = self.alpha_nets if board == "alpha" else self.beta_nets
            dsn_path = os.path.join(outdir, board + ".dsn")
            ses_path = os.path.join(outdir, board + ".ses")
            _write_text(dsn_path, f'(pcb "{dsn_path}"\n' + dsn_body)
            _write_text(ses_path, ses_text)
            bad_raw = {
                "coordinate_units": "mm",
                "kicad_version": "10.0.9",
                "included_severities": ["error"],
                "violations": [],
                "unconnected_items": [],
            }
            row = {
                "board": board,
                "kicad_version": "10.0.9",
                "session_sha256": kr.file_sha256(ses_path),
                "score": {"routed": 2, "connections": 2 if board == "alpha" else 3,
                          "unconnected": 0 if board == "alpha" else 1},
                "router": {"connections_routed": 2, "connections": 2 if board == "alpha" else 3,
                           "expansions": 100 if board == "alpha" else 250, "seconds": 0.1},
                "new_violations": None,
                "drc": kr.drc_summary(bad_raw, os.path.join(outdir, board + ".drc.json")),
                "unrouted_baseline": kr.drc_summary(bad_raw, os.path.join(outdir, board + ".base.json")),
                "nets": nets,
            }
            return 0, json.dumps(row), ""

        rep_bad_run = br.repeat_record(
            self.record_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=incomplete_runner, kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep_bad_run["ok"])
        self.assertTrue(any("incomplete or unknown DRC evidence" in f for f in rep_bad_run["failures"]),
                        rep_bad_run["failures"])

        # 2. Saved record with null new_violations MUST fail repeat check.
        null_rec = json.loads(json.dumps(self.record_data))
        null_rec["routers"]["hyperroute"][0]["new_violations"] = None
        null_path = self._save_record(null_rec, os.path.join(self.tmp.name, "null_drc_rec.json"))
        rep_null_rec = br.repeat_record(
            null_path, self.router, demos_dir=self.demos, repo_root=self.root,
            runner=self._make_runner(), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep_null_rec["ok"])
        self.assertTrue(any("recorded row has incomplete or unknown DRC evidence" in f for f in rep_null_rec["failures"]),
                        rep_null_rec["failures"])

        # Missing session file on repeat fails naming board
        def no_ses_runner(cmd, timeout):
            run_idx = cmd.index("run")
            board_path, outdir = cmd[run_idx + 1], cmd[run_idx + 2]
            board = os.path.splitext(os.path.basename(board_path))[0]
            dsn_path = os.path.join(outdir, board + ".dsn")
            _write_text(dsn_path, f'(pcb "{dsn_path}"\n' + self.beta_dsn_body)
            return 0, json.dumps({"board": board, "nets": self.beta_nets, "new_violations": [], "router": {"expansions": 250}}) + "\n", ""

        rep_noses = br.repeat_record(
            self.record_path, self.router, boards=["beta"], demos_dir=self.demos, repo_root=self.root,
            runner=no_ses_runner, kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep_noses["ok"])
        self.assertTrue(any("beta" in f and "no session file" in f for f in rep_noses["failures"]))

        # build_command ValueError in repeat_record (legacy unknown board) fails naming board
        unk_legacy = json.loads(json.dumps(self.record_data))
        unk_legacy["routers"]["hyperroute"] = [{"board": "mystery_board", "routed": 1, "connections": 1}]
        unk_path = self._save_record(unk_legacy, os.path.join(self.tmp.name, "unk_legacy.json"))
        rep_unk = br.repeat_record(
            unk_path, self.router, demos_dir=self.demos, repo_root=self.root, allow_legacy=True,
            runner=self._make_runner(), kicad_version_fn=lambda: "10.0.9",
        )
        self.assertFalse(rep_unk["ok"])
        self.assertTrue(any("mystery_board" in f for f in rep_unk["failures"]))


class LiveKiCadRepeat(unittest.TestCase):
    def test_live_record_and_byte_identical_repeat_on_two_real_demos(self):
        router = os.environ.get("KR_ROUTER")
        demos_root = kr.find_demo_root()
        have_kicad = bool(shutil.which("kicad-cli"))
        if not (router and os.path.isfile(router) and demos_root and have_kicad):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail(f"Live repeat test requires KR_ROUTER, kicad-cli, and KiCad demos "
                          f"(router={router!r}, demos={demos_root!r}, kicad-cli={have_kicad})")
            self.skipTest("Live repeat test requires KR_ROUTER, kicad-cli, and KiCad demos")

        boards = [
            os.path.join(demos_root, "ecc83", "ecc83-pp.kicad_pcb"),
            os.path.join(demos_root, "pic_programmer", "pic_programmer.kicad_pcb"),
        ]
        for b in boards:
            self.assertTrue(os.path.isfile(b), f"missing demo board {b}")

        with tempfile.TemporaryDirectory(prefix="hr-live-repeat-") as d:
            run_out = os.path.join(d, "bench-out")
            run_json = os.path.join(d, "run.json")
            hist = os.path.join(d, "history")
            page = os.path.join(d, "history.md")

            cmd = [
                sys.executable, os.path.join(ROOT, "tools", "bench.py"),
                "--router", router, "--out", run_out, "--json", run_json,
                "--route-timeout", "300",
            ] + boards
            code, _, stderr = kr.run_tree(cmd, 600)
            self.assertEqual(code, 0, stderr)

            record_path = bh.record(
                run_json, "live repeat test", "0000000", date="2026-12-25",
                machine="live test", history=hist, series="pc",
            )
            with open(record_path, encoding="utf-8") as f:
                raw_text = f.read()
            self.assertEqual(clp.matches(raw_text.encode("utf-8")), [])
            saved = json.loads(raw_text)
            rows = saved["routers"]["hyperroute"]
            self.assertEqual([r["board"] for r in rows], ["ecc83-pp", "pic_programmer"])
            for r in rows:
                self.assertEqual(br.validate_row_schema(r, saved.get("kicad")), [])
                self.assertEqual(sum(n["connections"] for n in r["nets"].values()), r["connections"])
                self.assertEqual(sum(n["routed"] for n in r["nets"].values()), r["routed"])
                self.assertEqual(sum(n["open"] for n in r["nets"].values()), r["connections"] - r["routed"])

            # Repeat from scratch into a separate directory -> byte-identical sessions and per-net results.
            rep = br.repeat_record(
                record_path, router, demos_dir=demos_root, repo_root=ROOT,
                out_dir=os.path.join(d, "repeat-out"),
            )
            self.assertTrue(rep["ok"], rep["failures"])
            self.assertEqual(len(rep["boards"]), 2)
            for b in rep["boards"]:
                self.assertEqual(b["expected_session_sha256"], b["actual_session_sha256"])

            # Mutate one input byte in a copy of the record -> repeat must fail and name the exact board.
            mutated = json.loads(raw_text)
            key = "{kicad_demos}/pic_programmer/pic_programmer.kicad_pcb"
            orig = mutated["routers"]["hyperroute"][1]["inputs"][key]
            mutated["routers"]["hyperroute"][1]["inputs"][key] = ("0" if orig[0] != "0" else "1") + orig[1:]
            bad_record = os.path.join(d, "mutated.json")
            _write_text(bad_record, json.dumps(mutated, indent=1) + "\n")
            rep_bad = br.repeat_record(bad_record, router, demos_dir=demos_root, repo_root=ROOT)
            self.assertFalse(rep_bad["ok"])
            self.assertTrue(
                any("pic_programmer" in m and "input hash mismatch" in m for m in rep_bad["failures"]),
                rep_bad["failures"],
            )


if __name__ == "__main__":
    unittest.main()
