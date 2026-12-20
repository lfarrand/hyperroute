#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for plan item 32's remaining PC experiments prep (no router runs, no KiCad needed)."""
import contextlib
import importlib.util
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
PREP_DIR = os.path.join(REPO, "bench", "sweeps", "2026-11-23_item32-remaining-prep")
TOOLS_DIR = os.path.join(REPO, "tools")
sys.path.insert(0, TOOLS_DIR)

import ab_bench  # noqa: E402
import bench  # noqa: E402


def load_run_item32():
    spec = importlib.util.spec_from_file_location("run_item32", os.path.join(PREP_DIR, "run_item32.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


run_item32 = load_run_item32()


class TestItem32Prep(unittest.TestCase):
    def test_manifest_is_valid_and_matches_29_boards_plus_synthetic_sealed(self):
        manifest = run_item32.load_manifest()
        self.assertEqual(run_item32.validate_manifest(manifest, repo_root=REPO), [])

        demo_stems = [os.path.basename(d) for d in bench.DEMOS]
        self.assertEqual(run_item32.resolve_board_set(manifest, "demos"), demo_stems)
        with open(os.path.join(REPO, "bench", "corpus", "krt", "corpus.json"), encoding="utf-8") as f:
            krt_stems = [b["board"] for b in json.load(f)["boards"]]
        self.assertEqual(run_item32.resolve_board_set(manifest, "krt"), krt_stems)
        self.assertEqual(len(run_item32.resolve_board_set(manifest, "all_29")), 29)
        self.assertEqual(run_item32.resolve_board_set(manifest, "synthetic_sealed"), ["StickHub-rules-sealed"])
        self.assertTrue(manifest["board_sets"]["synthetic_sealed"]["synthetic"])

        # Credited PR #69 JSON files match their recorded SHA-256 digests so nothing is repeated.
        for item in manifest["preexisting_credited"]["verified_files"]:
            repo_file = os.path.join(REPO, *item["repo_file"].split("/"))
            self.assertTrue(os.path.isfile(repo_file), repo_file)
            self.assertEqual(run_item32.file_sha256(repo_file), item["sha256"], item["repo_file"])

    def test_validate_manifest_catches_bad_configs(self):
        base = run_item32.load_manifest()
        bad_fp = json.loads(json.dumps(base))
        bad_fp["builds"]["clangcl-avx2"]["cxx_flags"] = "/arch:AVX2"
        self.assertTrue(any("/clang:-ffp-contract=off" in p for p in run_item32.validate_manifest(bad_fp, REPO)))

        bad_fma = json.loads(json.dumps(base))
        bad_fma["builds"]["msvc-avx2"]["cxx_flags"] = "/fp:precise /fp:contract /arch:AVX2"
        self.assertTrue(any("contraction" in p for p in run_item32.validate_manifest(bad_fma, REPO)))

        bad_lp = json.loads(json.dumps(base))
        bad_lp["jobs"][3]["router_args"] = ["--threads", "32", "--large-pages"]
        self.assertTrue(any("--large-pages" in p for p in run_item32.validate_manifest(bad_lp, REPO)))

        bad_rounds = json.loads(json.dumps(base))
        bad_rounds["jobs"][0]["rounds"] = 2
        self.assertTrue(any("at least 3" in p for p in run_item32.validate_manifest(bad_rounds, REPO)))

        bad_id = json.loads(json.dumps(base))
        bad_id["jobs"][0]["require_identical"] = False
        self.assertTrue(any("require_identical" in p for p in run_item32.validate_manifest(bad_id, REPO)))

    def test_cmake_sets_no_fp_contract_for_clang_cl(self):
        with open(os.path.join(REPO, "CMakeLists.txt"), encoding="utf-8") as f:
            cmake = f.read()
        self.assertIn('if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")', cmake)
        self.assertIn("target_compile_options(kr_core PUBLIC /clang:-ffp-contract=off)", cmake)

    def test_hoist_patch_applies_cleanly_and_preserves_invariants(self):
        patch_path = os.path.join(PREP_DIR, "hoist-9557422.patch")
        self.assertTrue(os.path.isfile(patch_path))
        with open(patch_path, encoding="utf-8") as f:
            text = f.read()
        self.assertIn("cx.met_edge = true;", text)
        self.assertIn("FlushExpansions", text)
        self.assertIn("(e_start + expansions) & 1023", text)
        self.assertIn("spec_cancel->load(std::memory_order_relaxed)", text)

        manifest = run_item32.load_manifest()
        commit = manifest["base_commit"]
        has_commit = subprocess.run(
            ["git", "-C", REPO, "cat-file", "-e", f"{commit}^{{commit}}"],
            capture_output=True,
        ).returncode == 0
        if has_commit:
            ok, msg = run_item32.check_patch_applicable(commit, patch_path, repo_root=REPO)
            self.assertTrue(ok, msg)

    def test_patch_preflight_uses_paths_relative_to_the_extracted_tree(self):
        with tempfile.TemporaryDirectory() as td:
            subprocess.run(["git", "init", "--quiet", td], check=True)
            os.mkdir(os.path.join(td, "src"))
            with open(os.path.join(td, "src", "router_search.cpp"), "wb") as source:
                source.write(b"original\n")
            subprocess.run(["git", "-C", td, "add", "src/router_search.cpp"], check=True)
            subprocess.run(["git", "-C", td, "-c", "user.name=Test",
                            "-c", "user.email=test@example.invalid", "-c", "commit.gpgSign=false",
                            "commit", "--quiet", "-m", "fixture"], check=True)
            patch = os.path.join(td, "candidate.patch")
            with open(patch, "wb") as output:
                output.write(b"--- a/src/router_search.cpp\n+++ b/src/router_search.cpp\n"
                             b"@@ -1 +1 @@\n-original\n+changed\n")

            ok, message = run_item32.check_patch_applicable("HEAD", patch, repo_root=td)
            self.assertTrue(ok, message)

    def test_ab_bench_commands_and_mocked_interleaved_run(self):
        manifest = run_item32.load_manifest()
        with tempfile.TemporaryDirectory() as td:
            # Verify generated ab_bench commands for every job in manifest.
            for job in manifest["jobs"]:
                cmd = run_item32.ab_bench_command(manifest, job, td, repo_root=REPO,
                                                  python_exe="py", windows=True)
                self.assertIn("--require-identical", cmd)
                self.assertIn("--rounds", cmd)
                self.assertEqual(cmd[cmd.index("--rounds") + 1], "3")
                self.assertIn("--dsn-dir", cmd)
                self.assertIn("--rules-json", cmd)
                self.assertEqual(cmd.count("--variant"), len(job["variants"]))
                if job["id"].startswith("exp3"):
                    self.assertNotIn("--large-pages", cmd)
                else:
                    self.assertIn("--large-pages", cmd)

            # End-to-end mocked ab_bench execution on two small mocked DSNs, verifying interleaving
            # and strict rejection when sessions differ.
            dsn_dir = os.path.join(td, "inputs", "dsns-29")
            os.makedirs(dsn_dir)
            for name in ("b1", "b2"):
                with open(os.path.join(dsn_dir, f"{name}.dsn"), "w", encoding="utf-8") as f:
                    f.write(f"(pcb {name})\n")
            rules_path = os.path.join(td, "inputs", "rules-29.json")
            with open(rules_path, "w", encoding="utf-8") as f:
                json.dump({"b1": ["--min-clearance-um", "100"], "b2": []}, f)

            seen_order = []

            def fake_router(cmd, timeout):
                exe = cmd[0]
                variant = os.path.basename(os.path.dirname(exe))
                dsn = os.path.splitext(os.path.basename(cmd[cmd.index("--input") + 1]))[0]
                seen_order.append((dsn, variant))
                ses = cmd[cmd.index("--output") + 1]
                rep = cmd[cmd.index("--report") + 1]
                with open(ses, "wb") as f:
                    f.write(f'(session "{ses}"\n  (base_design "{dsn}.dsn")\n  (routes (wire {dsn}))\n)\n'.encode())
                # The exp2 job requests large pages. Simulate one successful allocation.
                self.assertIn("--large-pages", cmd)
                page = 2 * 1024 * 1024
                pages = dict(requested=True, status="ok", first_refusal=None, page_bytes=page,
                             bytes=page, large_bytes=page, events=[dict(bytes=page, large_granted=True)],
                             arrays=[dict(name="grid", bytes=page, large_bytes=page, blocks=1,
                                          large_blocks=1, refused=0)])
                with open(rep, "w", encoding="utf-8") as f:
                    json.dump({"seconds": 0.5, "expansions": 42, "searches": 3,
                               "large_pages": pages,
                               "connections_routed": 2, "connections": 2, "stopped_early": False}, f)
                return 0, 0.5 if variant == "clang-base" else 0.4, 0.4, ""

            job = next(j for j in manifest["jobs"] if j["id"] == "exp2-hoist")
            argv = run_item32.ab_bench_command(manifest, job, td, repo_root=REPO, python_exe="py", windows=True)[2:]
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()) as err:
                rc = ab_bench.main(argv, runner=fake_router)
            self.assertEqual(rc, 0, err.getvalue())
            # 2 boards x 2 variants x 3 rounds = 12 runs; round 2 reverses board order and rotates variants.
            self.assertEqual(len(seen_order), 12)
            self.assertEqual(seen_order[:4], [("b1", "clang-base"), ("b1", "clang-hoist"),
                                              ("b2", "clang-base"), ("b2", "clang-hoist")])
            self.assertEqual(seen_order[4:8], [("b2", "clang-hoist"), ("b2", "clang-base"),
                                               ("b1", "clang-hoist"), ("b1", "clang-base")])

            # Session mismatch must fail with exit 1 under --require-identical.
            def diverging_router(cmd, timeout):
                rc0, w, c, e = fake_router(cmd, timeout)
                variant = os.path.basename(os.path.dirname(cmd[0]))
                if variant == "clang-hoist":
                    ses = cmd[cmd.index("--output") + 1]
                    with open(ses, "ab") as f:
                        f.write(b"(extra diff)\n")
                return rc0, w, c, e

            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                rc_bad = ab_bench.main(argv, runner=diverging_router)
            self.assertEqual(rc_bad, 1)
            with open(argv[argv.index("--json") + 1], encoding="utf-8") as f:
                summary = json.load(f)
            self.assertEqual(summary["failures"], [])
            for board in ("b1", "b2"):
                self.assertFalse(summary["boards"][board]["sessions_match"])
                self.assertTrue(summary["boards"][board]["expansions_match"])

    def test_prepare_inputs_build_and_run_jobs_mocked(self):
        manifest = run_item32.load_manifest()
        with tempfile.TemporaryDirectory() as td:
            # Create mocked .kicad_pcb inputs for all 8 demos and 21 KRT boards.
            demo_dir = os.path.join(td, "mock-demos")
            krt_dir = os.path.join(td, "mock-krt")
            os.makedirs(demo_dir)
            os.makedirs(krt_dir)
            demos = []
            for name in run_item32.resolve_board_set(manifest, "demos"):
                p = os.path.join(demo_dir, name + ".kicad_pcb")
                with open(p, "w", encoding="utf-8") as f:
                    f.write("(kicad_pcb)\n")
                demos.append(p)
            krts = []
            for name in run_item32.resolve_board_set(manifest, "krt"):
                p = os.path.join(krt_dir, name + ".kicad_pcb")
                with open(p, "w", encoding="utf-8") as f:
                    f.write("(kicad_pcb)\n")
                krts.append(p)

            work = os.path.join(td, "work")

            def fake_runner(cmd, cwd=None, capture=False, log_path=None, out_path=None, err_path=None):
                if len(cmd) >= 5 and cmd[1].endswith("kicad_roundtrip.py") and cmd[2] == "prepare":
                    stem = os.path.splitext(os.path.basename(cmd[3]))[0]
                    os.makedirs(cmd[4], exist_ok=True)
                    with open(os.path.join(cmd[4], stem + ".dsn"), "w", encoding="utf-8") as f:
                        f.write(f"(pcb {stem})\n")
                    return 0, "", ""
                if len(cmd) >= 5 and cmd[1].endswith("rule_corpus.py") and cmd[3] == "--sealed":
                    os.makedirs(cmd[2], exist_ok=True)
                    with open(os.path.join(cmd[2], "StickHub-rules-sealed.kicad_pcb"), "w", encoding="utf-8") as f:
                        f.write("(kicad_pcb sealed)\n")
                    return 0, "", ""
                if cmd[0] == "cmake" and "--build" in cmd:
                    bdir = cmd[2]
                    os.makedirs(bdir, exist_ok=True)
                    exe_name = "hyperroute.exe" if os.name == "nt" else "hyperroute"
                    with open(os.path.join(bdir, exe_name), "wb") as f:
                        f.write(b"fake-exe")
                    return 0, "", ""
                if cmd[0] == "cmake":
                    return 0, "", ""
                if len(cmd) >= 2 and cmd[1].endswith("ab_bench.py"):
                    if out_path:
                        with open(out_path, "w", encoding="utf-8") as f:
                            f.write("| board | ok |\n")
                    if err_path:
                        with open(err_path, "w", encoding="utf-8") as f:
                            f.write("=== Round 1/3 ===\n")
                    return 0, "", ""
                return 0, "", ""

            inv = run_item32.prepare_inputs(
                manifest, work, repo_root=REPO, python_exe="py", runner=fake_runner,
                demo_board_paths=demos, krt_board_paths=krts,
            )
            self.assertEqual(inv["real_board_count"], 29)
            self.assertEqual(inv["synthetic_board_count"], 1)
            self.assertEqual(len(os.listdir(os.path.join(work, "inputs", "dsns-29"))), 29)
            self.assertEqual(os.listdir(os.path.join(work, "inputs", "dsns-sealed")), ["StickHub-rules-sealed.dsn"])

            extracted = []

            def fake_extractor(commit, dest_dir, patch_path=None, repo_root=REPO, runner=fake_runner):
                os.makedirs(dest_dir, exist_ok=True)
                extracted.append((commit[:7], patch_path))

            prov = run_item32.build_all(
                manifest, work, repo_root=REPO, build_ids=["msvc-sse2", "clang-hoist"],
                runner=fake_runner, extractor=fake_extractor,
            )
            self.assertEqual(sorted(prov["builds"].keys()), ["clang-hoist", "msvc-sse2"])
            self.assertTrue(prov["builds"]["clang-hoist"]["sha256"])
            self.assertEqual(len(extracted), 2)

            run_item32.build_all(manifest, work, repo_root=REPO, build_ids=["clang-base"],
                                 runner=fake_runner, extractor=fake_extractor)
            with open(os.path.join(work, "provenance.json"), encoding="utf-8") as record:
                built = json.load(record)["builds"]
            self.assertEqual(set(built), {"msvc-sse2", "clang-hoist", "clang-base"})
            self.assertEqual(built["clang-hoist"], prov["builds"]["clang-hoist"])

            # Competing router process blocks run_jobs unless dry_run or allow_competing.
            busy_checker = lambda runner=None, windows=None: ['"hyperroute.exe","1234"']
            clear_checker = lambda runner=None, windows=None: []
            with self.assertRaisesRegex(RuntimeError, "timing slot occupied"):
                run_item32.run_jobs(manifest, work, repo_root=REPO, job_ids=["exp2-hoist"],
                                    runner=fake_runner, process_checker=busy_checker)

            dry = run_item32.run_jobs(manifest, work, repo_root=REPO, job_ids=["exp2-hoist"],
                                      dry_run=True, runner=fake_runner, process_checker=busy_checker)
            self.assertEqual(len(dry), 1)
            self.assertTrue(dry[0]["dry_run"])

            dsn_dir, _ = run_item32.input_paths(work, "all_29")
            expected = os.path.join(dsn_dir, "video.dsn")
            stale = os.path.join(dsn_dir, "obsolete.dsn")
            os.rename(expected, stale)
            with self.assertRaisesRegex(RuntimeError, "video.*obsolete"):
                run_item32.run_jobs(manifest, work, repo_root=REPO, job_ids=["exp2-hoist"],
                                    runner=fake_runner, process_checker=clear_checker)
            self.assertFalse(os.path.exists(os.path.join(work, "results", "exp2-hoist.exit")))
            os.rename(stale, expected)

            ran = run_item32.run_jobs(manifest, work, repo_root=REPO, job_ids=["exp2-hoist"],
                                      runner=fake_runner, process_checker=clear_checker)
            self.assertEqual(ran[0]["returncode"], 0)
            self.assertTrue(os.path.isfile(os.path.join(work, "results", "exp2-hoist.exit")))

            # CLI `plan` reports BUSY when competing router is present and exits 0.
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc = run_item32.main(["plan", "--work-root", work], runner=fake_runner, process_checker=busy_checker)
            self.assertEqual(rc, 0)
            self.assertIn("Timing slot: BUSY", buf.getvalue())
            self.assertIn("exp3a-norm-sealed [SYNTHETIC]", buf.getvalue())

            # CLI `build` refuses with exit 2 while competing router holds timing slot.
            err_buf = io.StringIO()
            with contextlib.redirect_stderr(err_buf):
                rc2 = run_item32.main(["build", "--work-root", work], runner=fake_runner, process_checker=busy_checker)
            self.assertEqual(rc2, 2)
            self.assertIn("competing router", err_buf.getvalue())

    def test_check_no_competing_router_parses_windows_and_posix(self):
        def win_busy(cmd, **kw):
            if "hyperroute.exe" in cmd[-1]:
                return 0, '"hyperroute.exe","999","Console","1","100,000 K"\n', ""
            return 0, 'INFO: No tasks are running which match the specified criteria.\n', ""

        def win_drc_busy(cmd, **kw):
            if "kicad-cli.exe" in cmd[-1]:
                return 0, '"kicad-cli.exe","888","Console","1","50,000 K"\n', ""
            return 0, 'INFO: No tasks are running which match the specified criteria.\n', ""

        win_clear = lambda cmd, **kw: (0, 'INFO: No tasks are running which match the specified criteria.\n', "")
        self.assertEqual(len(run_item32.check_no_competing_router(runner=win_busy, windows=True)), 1)
        self.assertEqual(len(run_item32.check_no_competing_router(runner=win_drc_busy, windows=True)), 1)
        self.assertEqual(run_item32.check_no_competing_router(runner=win_clear, windows=True), [])
        posix_busy = lambda cmd, **kw: (0, "123 /tmp/build/hyperroute --input a.dsn\n456 python3 run_item32.py plan\n", "")
        self.assertEqual(run_item32.check_no_competing_router(runner=posix_busy, windows=False),
                         ["123 /tmp/build/hyperroute --input a.dsn"])

    def test_process_lookup_failure_cannot_report_a_free_timing_slot(self):
        def denied(cmd, **kwargs):
            return 2, "", "access denied"

        for windows in (False, True):
            with self.subTest(windows=windows), self.assertRaisesRegex(RuntimeError, "access denied"):
                run_item32.check_no_competing_router(runner=denied, windows=windows)
        self.assertEqual(run_item32.check_no_competing_router(
            runner=lambda *args, **kwargs: (1, "", ""), windows=False), [])

    def test_dry_run_refuses_commands_that_would_modify_inputs_or_builds(self):
        with tempfile.TemporaryDirectory() as td:
            for command in ("all", "build", "prepare-inputs"):
                with self.subTest(command=command), contextlib.redirect_stderr(io.StringIO()):
                    with self.assertRaises(SystemExit) as error:
                        run_item32.main([command, "--dry-run", "--work-root", td],
                                        runner=self.fail, process_checker=self.fail)
                    self.assertEqual(error.exception.code, 2)
            self.assertEqual(os.listdir(td), [])

    def test_default_run_streams_to_files_and_extract_source(self):
        with tempfile.TemporaryDirectory() as td:
            out_p = os.path.join(td, "sub", "o.txt")
            err_p = os.path.join(td, "sub", "e.txt")
            rc, _, _ = run_item32._default_run(
                [sys.executable, "-c", "import sys; print('hi'); sys.stderr.write('lo\\n')"],
                out_path=out_p, err_path=err_p,
            )
            self.assertEqual(rc, 0)
            with open(out_p, encoding="utf-8") as f:
                self.assertEqual(f.read().strip(), "hi")
            with open(err_p, encoding="utf-8") as f:
                self.assertEqual(f.read().strip(), "lo")

            log_p = os.path.join(td, "sub", "combined.log")
            rc2, _, _ = run_item32._default_run(
                [sys.executable, "-c", "print('logged')"], log_path=log_p
            )
            self.assertEqual(rc2, 0)
            with open(log_p, encoding="utf-8") as f:
                self.assertEqual(f.read().strip(), "logged")

            manifest = run_item32.load_manifest()
            commit = manifest["base_commit"]
            has_commit = subprocess.run(
                ["git", "-C", REPO, "cat-file", "-e", f"{commit}^{{commit}}"],
                capture_output=True,
            ).returncode == 0
            if has_commit:
                dst = os.path.join(td, "extracted")
                run_item32.extract_source(
                    commit, dst,
                    patch_path="bench/sweeps/2026-11-23_item32-remaining-prep/hoist-9557422.patch",
                    repo_root=REPO,
                )
                with open(os.path.join(dst, "src", "router_search.cpp"), encoding="utf-8") as f:
                    patched = f.read()
                self.assertIn("FlushExpansions", patched)
                self.assertIn("cx.met_edge = true;", patched)


if __name__ == "__main__":
    unittest.main()
