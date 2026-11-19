# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/kicad_roundtrip.py and tools/bench.py (no KiCad needed)."""
import contextlib
import io
import json
import os
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))

import bench  # noqa: E402
import bench_history as bh  # noqa: E402
import other_routers as orr  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import ci_regression  # noqa: E402
import determinism  # noqa: E402
import rule_corpus  # noqa: E402


def viol(vtype, *uuids):
    return {"type": vtype, "items": [{"uuid": u, "description": "x"} for u in uuids]}


class ViolationIdentity(unittest.TestCase):
    def test_signature_ignores_item_order(self):
        self.assertEqual(kr.violation_signature(viol("clearance", "b", "a")),
                         kr.violation_signature(viol("clearance", "a", "b")))

    def test_signature_falls_back_to_description(self):
        v = {"type": "t", "items": [{"description": "pad 1"}]}
        self.assertEqual(kr.violation_signature(v), "t|pad 1")

    def test_removed_violation_does_not_hide_a_new_one(self):
        base = {"signatures": [kr.violation_signature(viol("clearance", "a", "b"))]}
        routed = {"signatures": [kr.violation_signature(viol("clearance", "c", "d"))]}
        self.assertEqual(len(kr.new_violations(routed, base)), 1)

    def test_multiplicity_is_respected(self):
        s = kr.violation_signature(viol("silk_overlap", "a"))
        self.assertEqual(kr.new_violations({"signatures": [s, s]}, {"signatures": [s]}), [s])
        self.assertEqual(kr.new_violations({"signatures": [s]}, {"signatures": [s, s]}), [])


class FileIdentity(unittest.TestCase):
    def test_same_file_through_aliases(self):
        with tempfile.TemporaryDirectory() as d:
            f = os.path.join(d, "board.kicad_pcb")
            open(f, "w").close()
            self.assertTrue(kr.same_file(f, os.path.join(d, ".", "board.kicad_pcb")))
            self.assertFalse(kr.same_file(f, os.path.join(d, "other.kicad_pcb")))
            if hasattr(os, "symlink"):
                try:
                    link = os.path.join(d, "linkdir")
                    os.symlink(d, link)
                except OSError:
                    return  # symlinks unavailable (e.g. Windows without privilege)
                self.assertTrue(kr.same_file(f, os.path.join(link, "board.kicad_pcb")))
                self.assertTrue(kr.same_file(os.path.join(d, "new.ses"), os.path.join(link, "new.ses")))

    def test_project_rules_follow_the_board_stem(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "a.kicad_pcb")
            with open(os.path.join(d, "a.kicad_pro"), "w") as f:
                json.dump({"board": {"design_settings": {"rules": {"min_copper_edge_clearance": 0.3,
                                                                    "min_clearance": 0.15,
                                                                    "min_hole_clearance": 0.25,
                                                                    "min_hole_to_hole": 0.2}}}}, f)
            dst = os.path.join(d, "out", "a.routed.kicad_pcb")
            os.makedirs(os.path.dirname(dst))
            open(os.path.join(d, "out", "a.routed.kicad_dru"), "w").write("stale")
            kr.copy_project_rules(src, dst)
            self.assertTrue(os.path.exists(os.path.join(d, "out", "a.routed.kicad_pro")))
            self.assertFalse(os.path.exists(os.path.join(d, "out", "a.routed.kicad_dru")))  # stale one removed
            args = kr.project_rules(src)
            self.assertEqual(args[args.index("--edge-clearance-um") + 1], "300.0")
            self.assertIn("--hole-to-hole-um", args)
            self.assertEqual(kr.project_rules(os.path.join(d, "missing.kicad_pcb")), [])


class RouterCommands(unittest.TestCase):
    def test_hyperroute_gets_rules_and_report(self):
        kind, cmd = kr.router_command("build/hyperroute", "b.dsn", "b.ses", "b.json", ["--edge-clearance-um", "300"], ["-v"])
        self.assertEqual(kind, "hyperroute")
        self.assertEqual(cmd, ["build/hyperroute", "--input", "b.dsn", "--output", "b.ses", "--report", "b.json",
                               "--edge-clearance-um", "300", "-v"])

    def test_jar_is_freerouting_run_headless(self):
        old = os.environ.pop("KR_JAVA", None)
        try:
            kind, cmd = kr.router_command("tools/Freerouting-2.2.4.JAR", "b.dsn", "b.ses", "b.json", ["--x"], ["-mp", "20"])
            self.assertEqual(kind, "freerouting")
            self.assertEqual(cmd, ["java", "-jar", "tools/Freerouting-2.2.4.JAR", "-de", "b.dsn", "-do", "b.ses",
                                   "--gui.enabled=false", "-da", "-mp", "20"])
            os.environ["KR_JAVA"] = "/opt/jdk25/bin/java"
            _, cmd = kr.router_command("fr.jar", "b.dsn", "b.ses", "b.json", [], [])
            self.assertEqual(cmd[0], "/opt/jdk25/bin/java")
        finally:
            os.environ.pop("KR_JAVA", None)
            if old is not None:
                os.environ["KR_JAVA"] = old

    def test_template_substitutes_placeholders(self):
        kind, cmd = kr.router_command("/opt/fast route/fr -de {dsn} -do {ses} --report={report}",
                                      "a b.dsn", "o.ses", "r.json", ["--rules-only-for-kr"], ["-v"])
        self.assertEqual(kind, "template")  # quoting is shlex's: a path with spaces needs quotes
        self.assertEqual(cmd, ["/opt/fast", "route/fr", "-de", "a b.dsn", "-do", "o.ses", "--report=r.json", "-v"])
        _, cmd = kr.router_command("'/opt/fast route/fr' {dsn} -o {ses}", "x.dsn", "y.ses", "r", [], [])
        self.assertEqual(cmd, ["/opt/fast route/fr", "x.dsn", "-o", "y.ses"])

    def test_windows_paths_keep_their_backslashes(self):
        self.assertEqual(kr.split_command(r"C:\Py\python.exe C:\a\r.py {pcb} {pcb_out}", windows=True),
                         [r"C:\Py\python.exe", r"C:\a\r.py", "{pcb}", "{pcb_out}"])
        self.assertEqual(kr.split_command('"C:\\Program Files\\fr.exe" -de {dsn} \'x y\'', windows=True),
                         ["C:\\Program Files\\fr.exe", "-de", "{dsn}", "x y"])
        self.assertEqual(kr.split_command("'/opt/a b/fr' {dsn}", windows=False), ["/opt/a b/fr", "{dsn}"])

    def test_quoted_paths_survive_splitting(self):
        for windows in (False, True):
            arg = kr.quote_arg("/tmp/my routers/fr.jar" if not windows else r"C:\my routers\fr.jar", windows=windows)
            parts = kr.split_command(f"java -jar {arg} -de {{dsn}}", windows=windows)
            self.assertEqual(parts[2], "/tmp/my routers/fr.jar" if not windows else r"C:\my routers\fr.jar")
        self.assertEqual(kr.quote_arg(r"C:\tools\fr.exe", windows=True), r"C:\tools\fr.exe")

    def test_template_needs_ses(self):
        with self.assertRaises(ValueError):
            kr.router_command("tool {dsn}", "a.dsn", "a.ses", "r", [], [])

    def test_board_template(self):
        kind, cmd = kr.router_command("python3 r.py {pcb} {pcb_out} --x", "a.dsn", "a.ses", "r", ["--kr-only"], ["-v"],
                                      pcb="in.kicad_pcb", pcb_out="out.kicad_pcb")
        self.assertEqual((kind, cmd), ("template-pcb", ["python3", "r.py", "in.kicad_pcb", "out.kicad_pcb", "--x", "-v"]))
        with self.assertRaises(ValueError):
            kr.router_command("r {pcb_out}", "a.dsn", "a.ses", "r", [], [], pcb="i", pcb_out="o")
        with self.assertRaises(ValueError):
            kr.router_command("r {pcb} {pcb_out}", "a.dsn", "a.ses", "r", [], [])

    def test_kinds(self):
        self.assertEqual(kr.router_kind("build/hyperroute"), "hyperroute")
        self.assertEqual(kr.router_kind("x/FR.Jar"), "freerouting")
        self.assertEqual(kr.router_kind("autoroute {dsn} -o {ses}"), "template")
        self.assertEqual(kr.router_kind("krt {pcb} {pcb_out}"), "template-pcb")
        self.assertEqual(kr.split_label("python3 /x/autoroute.py {pcb} {pcb_out}")[0], "python3")


class Labels(unittest.TestCase):
    def test_explicit_label(self):
        self.assertEqual(kr.split_label("fast=/opt/fr -de {dsn} -do {ses}"), ("fast", "/opt/fr -de {dsn} -do {ses}"))
        self.assertEqual(kr.split_label("kr-v9=build/hyperroute"), ("kr-v9", "build/hyperroute"))

    def test_label_from_file_name(self):
        self.assertEqual(kr.split_label("build/hyperroute"), ("hyperroute", "build/hyperroute"))
        self.assertEqual(kr.split_label("/x/freerouting-2.5.0.jar"), ("freerouting-2.5.0", "/x/freerouting-2.5.0.jar"))
        self.assertEqual(kr.split_label("/opt/bin/autoroute {dsn} -o {ses}")[0], "autoroute")

    def test_equals_in_a_path_is_not_a_label(self):
        self.assertEqual(kr.split_label("/tmp/a=b/hyperroute"), ("hyperroute", "/tmp/a=b/hyperroute"))
        self.assertEqual(kr.split_label("tool --opt=1 {dsn} {ses}")[0], "tool")


class Scoring(unittest.TestCase):
    def test_score(self):
        self.assertEqual(kr.score(200, 12), {"connections": 200, "routed": 188, "unconnected": 12, "percent": 94.0})

    def test_score_of_nothing_to_route(self):
        self.assertEqual(kr.score(0, 0)["percent"], 100.0)

    def test_run_options(self):
        self.assertEqual(kr.split_run_options(["--keep-pours", "--route-timeout", "60", "-v"]), (True, 60.0, ["-v"]))
        self.assertEqual(kr.split_run_options(["--route-timeout=7.5"]), (False, 7.5, []))
        self.assertEqual(kr.split_run_options(["--route-timeout"]), (False, None, ["--route-timeout"]))
        self.assertEqual(kr.split_run_options([]), (False, None, []))


FAKE_ROUTER = """import sys, time
dsn, ses, mode = sys.argv[1], sys.argv[2], sys.argv[3]
if mode in ("ok", "partial-exit", "slow-with-file"):
    open(ses, "w").write("(session x)")
if mode == "slow-with-file" or mode == "slow":
    time.sleep(30)
sys.exit(3 if mode in ("partial-exit", "fail") else 0)
"""


class RunPipeline(unittest.TestCase):
    """kicad_roundtrip.run with KiCad stubbed out: which router outcomes get scored."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        d = self.tmp.name
        self.script = os.path.join(d, "fake_router.py")
        with open(self.script, "w") as f:
            f.write(FAKE_ROUTER)
        self.saved = {n: getattr(kr, n) for n in ("prepare", "drc", "import_ses", "copper_stats", "project_rules",
                                                  "unconnected_count", "finish_routed_board", "class_width_issues")}
        self.refills = []
        out = os.path.join(d, "out")

        def prepare(board, outdir, keep_pours=False):
            os.makedirs(outdir, exist_ok=True)
            stripped, dsn = os.path.join(outdir, "b.kicad_pcb"), os.path.join(outdir, "b.dsn")
            open(dsn, "w").close()
            open(stripped, "w").close()
            return (stripped, dsn, ["GND"]) if keep_pours else (stripped, dsn)

        def drc(path, report=None, refill=False):
            routed = path.endswith(".routed.kicad_pcb")
            sigs = ["clearance|u1|u2"] if routed else []
            return {"unconnected": 3 if routed else 10, "signatures": sigs, "violations": len(sigs),
                    "report": path[:-len(".kicad_pcb")] + (".drc.json" if routed else ".unrouted.drc.json")}

        def unconnected_count(path, refill=False):
            self.refills.append((os.path.basename(path), refill))
            return 3 if path.endswith(".routed.kicad_pcb") else 10

        kr.prepare = prepare
        kr.drc = drc
        kr.import_ses = lambda b, s, o: open(o, "w").close() or o
        kr.copper_stats = lambda p: {"tracks": 1, "track_mm": 2.0, "vias": 3}
        kr.class_width_issues = lambda p: []
        kr.project_rules = lambda b: []
        kr.unconnected_count = unconnected_count
        kr.finish_routed_board = lambda stripped, routed: self.refills.append(("finished", routed))
        self.out = out

    def tearDown(self):
        for n, f in self.saved.items():
            setattr(kr, n, f)
        self.tmp.cleanup()

    def run_mode(self, mode, timeout=None, keep_pours=False):
        router = f"{sys.executable} {self.script} {{dsn}} {{ses}} {mode}"
        return kr.run("/boards/b.kicad_pcb", self.out, router, [], keep_pours=keep_pours, route_timeout=timeout)

    def test_success_is_scored_by_kicad(self):
        r = self.run_mode("ok", keep_pours=True)
        self.assertNotIn("error", r)
        self.assertEqual(r["router_kind"], "template")
        self.assertEqual(r["score"]["routed"], 7)
        self.assertEqual(r["new_violations"], ["clearance|u1|u2"])
        self.assertEqual(r["copper"]["vias"], 3)
        self.assertEqual(r["pour_nets"], ["GND"])
        self.assertFalse(r["timed_out"])
        self.assertNotIn("router", r)  # only hyperroute writes a report

    def test_round_trip_stages_are_timed_apart(self):
        r = self.run_mode("ok")
        st = r["stages"]
        self.assertEqual(sorted(st), sorted(["export", "route", "baseline_drc", "import", "drc", "score"]))
        self.assertTrue(all(v >= 0 for v in st.values()))
        self.assertEqual(st["route"], r["route_seconds"])
        share = kr.round_trip_share(st)
        self.assertTrue(0 <= share <= 1)
        # A router that fails stops the clock after the baseline DRC: no import or DRC stage.
        bad = self.run_mode("no-session")
        self.assertIn("error", bad)
        self.assertEqual(sorted(bad["stages"]), ["baseline_drc", "export", "route"])
        self.assertIsNone(kr.round_trip_share(bad["stages"]))

    def test_round_trip_share(self):
        self.assertAlmostEqual(kr.round_trip_share({"export": 1, "route": 6, "import": 1, "drc": 2}), 0.4)
        self.assertIsNone(kr.round_trip_share({}))
        self.assertIsNone(kr.round_trip_share(None))
        self.assertIsNone(kr.round_trip_share({"export": 0, "route": 0, "import": 0, "drc": 0}))

    def test_template_with_a_session_counts_despite_its_exit_code(self):
        r = self.run_mode("partial-exit")
        self.assertEqual(r["router_exit"], 3)
        self.assertIn("score", r)

    def test_no_session_is_an_error(self):
        r = self.run_mode("fail")
        self.assertEqual(r["error"], "router exited with 3")
        self.assertNotIn("score", r)

    def test_timeout_keeps_a_session_on_disk(self):
        r = self.run_mode("slow-with-file", timeout=2)
        self.assertTrue(r["timed_out"])
        self.assertIsNone(r["router_exit"])
        self.assertEqual(r["score"]["routed"], 7)
        self.assertLess(r["route_seconds"], 20)

    def test_timeout_without_a_session(self):
        r = self.run_mode("slow", timeout=2)
        self.assertEqual(r["error"], "timeout")

    def test_board_writing_router(self):
        script = os.path.join(self.tmp.name, "board_router.py")
        with open(script, "w") as f:
            f.write("import shutil, sys\nopen(sys.argv[2], 'w').write('(kicad_pcb)')\n")
        r = kr.run("/boards/b.kicad_pcb", self.out, f"{sys.executable} {script} {{pcb}} {{pcb_out}}", [])
        self.assertEqual(r["router_kind"], "template-pcb")
        self.assertEqual(r["score"]["routed"], 7)
        self.assertIn(("b.routed.kicad_pcb", True), self.refills)  # its own pours are refilled
        self.assertTrue(any(x[0] == "finished" for x in self.refills))

    def test_rescore_from_saved_boards(self):
        r = self.run_mode("ok")
        r["score"] = {"routed": -1}
        rows = kr.rescore([r, {"board": "x", "error": "timeout"}])
        self.assertEqual(rows[0]["score"]["routed"], 7)
        self.assertEqual(rows[1], {"board": "x", "error": "timeout"})
        os.remove(os.path.join(self.out, "b.routed.kicad_pcb"))
        r["score"] = "kept"
        self.assertEqual(kr.rescore([r])[0]["score"], "kept")  # no board on disk: left alone

    def test_rescore_command_keeps_a_single_result_a_single_result(self):
        path = os.path.join(self.tmp.name, "one.json")
        with open(path, "w") as f:
            json.dump({"board": "b", "error": "timeout"}, f)
        self.assertEqual(kr.main(["x", "rescore", path]), 0)
        with open(path) as f:
            self.assertEqual(json.load(f), {"board": "b", "error": "timeout"})
        with open(path, "w") as f:
            json.dump([{"board": "b", "error": "timeout"}], f)
        self.assertEqual(kr.main(["x", "rescore", path]), 0)
        with open(path) as f:
            self.assertEqual(json.load(f), [{"board": "b", "error": "timeout"}])

    def test_stale_session_is_never_scored(self):
        os.makedirs(self.out, exist_ok=True)
        with open(os.path.join(self.out, "b.ses"), "w") as f:
            f.write("(old session)")
        r = self.run_mode("fail")
        self.assertIn("error", r)


class Table(unittest.TestCase):
    def row(self, label, board, routed, conns, secs, new=(), timed_out=False):
        return {"board": board, "label": label, "route_seconds": secs, "timed_out": timed_out,
                "score": kr.score(conns, conns - routed), "copper": {"vias": 4, "track_mm": 12.5},
                "new_violations": list(new)}

    def test_rows_and_totals(self):
        rows = [self.row("kr", "a", 10, 10, 1.0), self.row("fr", "a", 8, 10, 30.0, new=["clearance|x|y"], timed_out=True),
                self.row("kr", "b", 5, 10, 2.0), {"board": "b", "label": "fr", "error": "timeout", "route_seconds": 99}]
        md = bench.table(rows)
        self.assertIn("| a | kr | 10/10 | 100.0 | 1.00 | 4 | 12.5 | 0 |", md)
        self.assertIn('| a | fr | 8/10 | 80.0 | 30.00 (cap) | 4 | 12.5 | 1 {"clearance": 1} |', md)
        self.assertIn("| b | fr | timeout |", md)
        self.assertIn("| kr | 2/2 | 15/20 (75.0%) | 3.0 | 0 |", md)
        # fr timed out on b: it counts as nothing routed against the 10 connections kr saw there
        self.assertIn("| fr | 1/2 | 8/20 (40.0%) | 30.0 | 1 |", md)

    def test_main_runs_every_router_on_every_board(self):
        calls = []

        def fake_run_tree(cmd, timeout):
            calls.append((cmd, timeout))
            board, router = os.path.splitext(os.path.basename(cmd[3]))[0], cmd[5]
            if board == "slow":
                return None, "", ""
            if board == "broken":
                return 1, "", "Traceback: boom"
            row = {"board": board, "route_seconds": 1.5, "score": kr.score(10, 2), "new_violations": [],
                   "copper": {"vias": 1, "track_mm": 3.0}, "timed_out": False}
            return 0, "noise\n" + json.dumps(row) + "\n", ""

        saved_rt, saved_argv = bench.run_tree, sys.argv
        bench.run_tree = fake_run_tree
        try:
            with tempfile.TemporaryDirectory() as d:
                js, md = os.path.join(d, "r.json"), os.path.join(d, "r.md")
                sys.argv = ["bench.py", "--out", d, "--json", js, "--md", md, "--route-timeout", "60", "--keep-pours",
                            "--router", "build/hyperroute", "--router", "fr=/x/fr.jar", "--router", "ar=ar {dsn} -o {ses}",
                            "/b/ok.kicad_pcb", "/b/slow.kicad_pcb", "/b/broken.kicad_pcb", "--", "--time-limit-s", "5"]
                self.assertEqual(bench.main(), 0)
                rows = json.load(open(js))
                self.assertEqual(len(rows), 9)
                self.assertEqual([r["label"] for r in rows[:3]], ["hyperroute", "fr", "ar"])
                self.assertEqual(rows[3]["error"], "timeout")
                self.assertEqual(rows[3]["label"], "hyperroute")
                self.assertEqual(rows[3]["route_seconds"], 960)
                self.assertIn("boom", rows[6]["error"])
                self.assertIn("| hyperroute | 1/3 | 8/10 (80.0%)", open(md, encoding="utf-8").read())
        finally:
            bench.run_tree, sys.argv = saved_rt, saved_argv
        kr_cmd, timeout = calls[0]
        self.assertEqual(timeout, 960)  # route cap + 900 s for prepare and DRC
        self.assertEqual(kr_cmd[-2:], ["--time-limit-s", "5"])  # extra options reach hyperroute only
        self.assertIn("--keep-pours", kr_cmd)
        self.assertEqual(kr_cmd[kr_cmd.index("--route-timeout") + 1], "60.0")
        self.assertNotIn("--time-limit-s", calls[1][0])
        self.assertEqual(calls[1][0][4], os.path.join(d, "fr"))  # one output folder per router
        self.assertEqual(calls[2][0][5], "ar {dsn} -o {ses}")

    def test_parse_threads(self):
        self.assertEqual(bench.parse_threads("1,2,4"), [1, 2, 4])
        self.assertEqual(bench.parse_threads(" 8, 1 ,8"), [8, 1])  # distinct, in the order given
        for bad in ("", "0", "1,x", "-2", "1.5", "1,,2"):
            with self.assertRaises(bench.argparse.ArgumentTypeError):
                bench.parse_threads(bad)

    def test_stage_and_sweep_tables(self):
        rows = [{"board": "a", "label": "hr-t1", "threads": 1, "route_seconds": 10.0, "score": kr.score(10, 0),
                 "router": {"seconds": 8.0, "expansions": 500},
                 "stages": {"export": 1.0, "route": 10.0, "import": 1.0, "drc": 3.0}},
                {"board": "a", "label": "hr-t4", "threads": 4, "route_seconds": 4.0, "score": kr.score(10, 0),
                 "router": {"seconds": 2.0, "expansions": 500},
                 "stages": {"export": 1.0, "route": 4.0}},
                {"board": "a", "label": "hr-t8", "threads": 8, "error": "timeout", "route_seconds": 9.0}]
        st = bench.stage_table(rows)
        self.assertIn("| a | hr-t1 | 1.00 | 10.00 | 1.00 | 3.00 | 33% |", st)
        self.assertIn("| a | hr-t4 | 1.00 | 4.00 |  |  |  |", st)  # an incomplete row has no share
        for r in rows:
            r["sweep_router"] = "hr"
        sw = bench.sweep_table(rows)
        self.assertIn("| a | hr | 1 | 10.00 | 8.00 | 1.00x | 500 | 10/10 |", sw)
        self.assertIn("| a | hr | 4 | 4.00 | 2.00 | 4.00x | 500 | 10/10 |", sw)
        self.assertIn("| a | hr | 8 | 9.00 |  |  |  | / |", sw)
        self.assertNotIn("| b |", bench.sweep_table([{"board": "b", "label": "x"}]))  # rows of no sweep are left out
        # A first count without a result: the base is the first count that has one.
        sw = bench.sweep_table([dict(rows[2], threads=1), dict(rows[1], threads=2), dict(rows[0], threads=4)])
        self.assertIn("| a | hr | 2 | 4.00 | 2.00 | 1.00x |", sw)
        self.assertIn("| a | hr | 4 | 10.00 | 8.00 | 0.25x |", sw)
        # Two routers swept on one board: each is measured against its own first count
        # (review: the second used the first's baseline, and the rows looked alike).
        other = [dict(rows[0], sweep_router="old", router={"seconds": 16.0, "expansions": 900}),
                 dict(rows[1], sweep_router="old", router={"seconds": 8.0, "expansions": 900})]
        sw = bench.sweep_table(rows[:2] + other)
        self.assertIn("| a | hr | 1 | 10.00 | 8.00 | 1.00x |", sw)
        self.assertIn("| a | old | 1 | 10.00 | 16.00 | 1.00x |", sw)
        self.assertIn("| a | old | 4 | 4.00 | 8.00 | 2.00x |", sw)

    def test_thread_sweep_runs_each_count(self):
        calls = []

        def fake_run_tree(cmd, timeout):
            calls.append(cmd)
            t = int(cmd[cmd.index("--threads") + 1])
            row = {"board": "ok", "route_seconds": 8.0 / t, "score": kr.score(10, 0), "new_violations": [],
                   "router": {"seconds": 6.0 / t, "expansions": 42},
                   "stages": {"export": 1.0, "route": 8.0 / t, "import": 0.5, "drc": 2.0}}
            return 0, json.dumps(row) + "\n", ""

        saved_rt, saved_argv = bench.run_tree, sys.argv
        bench.run_tree = fake_run_tree
        try:
            with tempfile.TemporaryDirectory() as d:
                js, md = os.path.join(d, "r.json"), os.path.join(d, "r.md")
                sys.argv = ["bench.py", "--out", d, "--json", js, "--md", md, "--router", "build/hyperroute",
                            "--threads", "1,2,4", "/b/ok.kicad_pcb", "--", "--time-limit-s", "5"]
                self.assertEqual(bench.main(), 0)
                with open(js, encoding="utf-8") as f:
                    rows = json.load(f)
                self.assertEqual([(r["label"], r["threads"]) for r in rows],
                                 [("hyperroute-t1", 1), ("hyperroute-t2", 2), ("hyperroute-t4", 4)])
                with open(md, encoding="utf-8") as f:
                    text = f.read()
                self.assertIn("| ok | hyperroute | 4 | 2.00 | 1.50 | 4.00x | 42 | 10/10 |", text)
                self.assertEqual(rows[0]["sweep_router"], "hyperroute")
                self.assertIn("| ok | hyperroute-t1 | 1.00 | 8.00 | 0.50 | 2.00 | 30% |", text)
                self.assertEqual(calls[0][4], os.path.join(d, "hyperroute-t1"))  # a folder per count
                self.assertEqual(calls[2][-4:], ["--time-limit-s", "5", "--threads", "4"])
                # Only hyperroute sweeps, and the sweep owns --threads.
                for argv in (["bench.py", "--router", "fr=/x/fr.jar", "--threads", "1,2", "/b/ok.kicad_pcb"],
                             ["bench.py", "--router", "build/hyperroute", "--threads", "1,2", "/b/ok.kicad_pcb",
                              "--", "--threads", "3"],
                             ["bench.py", "--router", "build/hyperroute", "--threads", "0", "/b/ok.kicad_pcb"]):
                    sys.argv = argv
                    with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                        bench.main()
        finally:
            bench.run_tree, sys.argv = saved_rt, saved_argv

    def test_others_manifest_adds_routers_with_versions(self):
        seen = []

        def fake_run_tree(cmd, timeout):
            seen.append(cmd[5])
            row = {"board": "ok", "route_seconds": 1.0, "score": kr.score(4, 0), "new_violations": []}
            return 0, json.dumps(row) + "\n", ""

        saved_rt, saved_argv = bench.run_tree, sys.argv
        bench.run_tree = fake_run_tree
        try:
            with tempfile.TemporaryDirectory() as d:
                man = os.path.join(d, "routers.json")
                with open(man, "w") as f:
                    json.dump({"routers": [{"label": "fastroute", "version": "0.1.14", "commit": "19c3b75",
                                            "template": "/f -de {dsn} -do {ses} --max-time={time_limit}"}]}, f)
                js = os.path.join(d, "r.json")
                sys.argv = ["bench.py", "--out", d, "--json", js, "--route-timeout", "100", "--others", man, "/b/ok.kicad_pcb"]
                self.assertEqual(bench.main(), 0)
                rows = json.load(open(js))
                self.assertEqual(rows[0]["router_version"], "0.1.14 (19c3b75)")
                sys.argv = ["bench.py", "/b/ok.kicad_pcb"]
                with self.assertRaises(SystemExit):
                    bench.main()  # no routers at all
        finally:
            bench.run_tree, sys.argv = saved_rt, saved_argv
        self.assertEqual(seen, ["/f -de {dsn} -do {ses} --max-time=90"])

    def test_duplicate_labels_are_rejected(self):
        saved = sys.argv
        sys.argv = ["bench.py", "--router", "a/hyperroute", "--router", "b/hyperroute", "x.kicad_pcb"]
        try:
            with self.assertRaises(SystemExit):
                bench.main()
        finally:
            sys.argv = saved

    def test_violation_types(self):
        self.assertEqual(bench.violation_types(["a|1", "a|2", "b|3"]), {"a": 2, "b": 1})


class ProcessTree(unittest.TestCase):
    def test_timeout_kills_grandchildren(self):
        with tempfile.TemporaryDirectory() as d:
            marker = os.path.join(d, "alive")
            # child spawns a grandchild that would write the marker after 3 s
            grandchild = f"import time; time.sleep(3); open({marker!r}, 'w').close()"
            child = f"import subprocess, sys, time; subprocess.Popen([sys.executable, '-c', {grandchild!r}]); time.sleep(30)"
            t0 = time.time()
            code, _, _ = bench.run_tree([sys.executable, "-c", child], timeout=1)
            self.assertIsNone(code)
            self.assertLess(time.time() - t0, 10)
            time.sleep(4)
            self.assertFalse(os.path.exists(marker), "grandchild survived the timeout")

    @unittest.skipIf(os.name == "nt", "POSIX process groups; Windows uses taskkill /T")
    def test_outer_timeout_kills_a_nested_router_group(self):
        """bench.py's whole-board timeout must also stop the router that kicad_roundtrip started
        in a session of its own."""
        with tempfile.TemporaryDirectory() as d:
            marker = os.path.join(d, "alive")
            router = f"import time; time.sleep(4); open({marker!r}, 'w').close()"
            worker = (f"import sys; sys.path.insert(0, {os.path.join(HERE, '..', '..', 'tools')!r}); "
                      f"import kicad_roundtrip as kr; kr.install_cleanup_handler(); "
                      f"kr.run_tree([sys.executable, '-c', {router!r}], 60)")
            t0 = time.time()
            code, _, _ = bench.run_tree([sys.executable, "-c", worker], timeout=1.5)
            self.assertIsNone(code)
            self.assertLess(time.time() - t0, 10)
            time.sleep(5)
            self.assertFalse(os.path.exists(marker), "the nested router outlived the outer timeout")

    @unittest.skipIf(os.name == "nt", "POSIX signals")
    def test_ctrl_c_also_stops_the_router(self):
        import signal
        import subprocess
        with tempfile.TemporaryDirectory() as d:
            marker = os.path.join(d, "alive")
            router = f"import time; time.sleep(4); open({marker!r}, 'w').close()"
            worker = (f"import sys; sys.path.insert(0, {os.path.join(HERE, '..', '..', 'tools')!r}); "
                      f"import kicad_roundtrip as kr; kr.install_cleanup_handler(); "
                      f"kr.run_tree([sys.executable, '-c', {router!r}], 60)")
            proc = subprocess.Popen([sys.executable, "-c", worker], start_new_session=True)
            time.sleep(1.5)
            proc.send_signal(signal.SIGINT)
            self.assertEqual(proc.wait(timeout=10), 128 + signal.SIGINT)
            time.sleep(4)
            self.assertFalse(os.path.exists(marker), "the router outlived Ctrl-C")

    def test_timeout_returns_partial_output(self):
        code, out, _ = bench.run_tree([sys.executable, "-u", "-c", "import time; print('so far', flush=True); time.sleep(30)"],
                                      timeout=2)
        self.assertIsNone(code)
        self.assertIn("so far", out)

    def test_normal_exit_returns_output(self):
        code, out, _ = bench.run_tree([sys.executable, "-c", "print('hi')"], timeout=30)
        self.assertEqual(code, 0)
        self.assertEqual(out.strip(), "hi")


class DsnKeepouts(unittest.TestCase):
    def test_polygon_is_closed_and_flipped(self):
        line = kr.dsn_keepout_line("wire_keepout", "F.Cu", [(0, 0), (2000000, 0), (2000000, 1000000)])
        self.assertEqual(line, '    (wire_keepout "" (polygon F.Cu 0  0 0  2000 0  2000 -1000  0 0))')

    def test_already_closed_polygon_is_not_doubled(self):
        line = kr.dsn_keepout_line("via_keepout", "B.Cu", [(0, 0), (1000, 0), (1000, 1000), (0, 0)])
        self.assertEqual(line.count("  0 0"), 2)

    def test_layer_names_are_quoted_when_needed(self):
        self.assertEqual(kr.dsn_token("top_layer"), "top_layer")
        self.assertEqual(kr.dsn_token("In1.Cu"), "In1.Cu")
        self.assertEqual(kr.dsn_token("My layer"), '"My layer"')
        self.assertEqual(kr.dsn_token('bad"name'), '"badname"')
        self.assertEqual(kr.dsn_token(""), '""')
        self.assertIn('"Inner 1"', kr.dsn_keepout_line("keepout", "Inner 1", [(0, 0), (1, 0), (1, 1)]))

    def test_bad_input_is_rejected(self):
        with self.assertRaises(ValueError):
            kr.dsn_keepout_line("pour", "F.Cu", [(0, 0), (1, 0), (1, 1)])
        with self.assertRaises(ValueError):
            kr.dsn_keepout_line("keepout", "F.Cu", [(0, 0), (1, 0)])

    def test_inject_goes_inside_structure(self):
        dsn = "(pcb x\n  (structure\n    (layer F.Cu)\n  )\n)\n"
        out = kr.inject_structure(dsn, ["    (wire_keepout A)", "    (via_keepout B)"])
        self.assertEqual(out, "(pcb x\n  (structure\n    (wire_keepout A)\n    (via_keepout B)\n    (layer F.Cu)\n  )\n)\n")
        self.assertEqual(kr.inject_structure(dsn, []), dsn)
        with self.assertRaises(ValueError):
            kr.inject_structure("(pcb x)", ["a"])
        with self.assertRaises(ValueError):
            kr.inject_structure("(pcb x (structure", ["a"])


class CustomRules(unittest.TestCase):
    DRU = """(version 1)
# high voltage
(rule "HV"
  (condition "A.NetClass == 'HV' && B.NetClass != 'HV'")
  (constraint clearance (min 2.5mm)))
(rule "HV again" (condition "A.hasNetclass('HV')") (constraint clearance (min 1mm)))
(rule "Power" (layer outer) (condition "A.NetClass == 'PWR*' || B.NetName == '/VIN'")
  (constraint track_width (min 0.8mm) (opt 1mm)))
(rule "board" (constraint clearance (min 8mil)) (constraint hole_clearance (min 0.3mm))
  (constraint edge_clearance (min 0.6mm)) (constraint track_width (min 0.15mm)))
(rule "vias" (condition "A.Type == 'Via'") (constraint clearance (min 0.4mm)))
(rule "no min" (condition "A.NetClass == 'X'") (constraint clearance (max 1mm)))
(rule "courtyard" (condition "A.NetClass == 'X'") (constraint courtyard_clearance (min 1mm)))
(rule "edge" (condition "A.NetClass == 'X'") (constraint edge_clearance (min 1mm)))
(rule "off" (condition "A.NetClass == 'OFF'") (constraint clearance (min 9mm)) (severity ignore))
(rule "odd" (condition "A.NetClass == 'Y'") (constraint clearance (min (1mm))))
(rule "dp" (condition "A.inDiffPair('*')") (constraint diff_pair_gap (min 0.2mm)))
(rule "drills" (constraint hole_to_hole (min 0.4mm)))
(rule "off2" (constraint via_diameter (min 9mm)) (severity ignore))
"""

    def floors(self, text):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "b.kicad_dru")
            with open(path, "w") as f:
                f.write(text)
            return kr.custom_rule_floors(path)

    def test_translates_what_it_can_and_reports_the_rest(self):
        args, notes = self.floors(self.DRU)
        self.assertEqual(args, [
            "--edge-clearance-um", "600.0", "--hole-clearance-um", "300.0", "--hole-to-hole-um", "400.0",
            "--min-clearance-um", "203.2",
            "--class-clearance-um", "HV=2500.0", "--class-width-um", "PWR*=800.0", "--net-width-um", "/VIN=800.0"])
        self.assertEqual(len(notes), 6, notes)
        self.assertIn("rule 'dp': diff_pair_gap is not applied by the router; KiCad's DRC still checks it", notes)
        self.assertFalse(any("courtyard" in n or "via_diameter" in n for n in notes))  # not routing / ignored
        self.assertTrue(any("'odd': clearance has no minimum" in n for n in notes))
        self.assertFalse(any("OFF" in a for a in args))  # severity ignore: KiCad doesn't check it
        self.assertTrue(any("'board': an unconditional track_width" in n for n in notes))
        self.assertTrue(any("'vias': clearance for condition" in n for n in notes))
        self.assertTrue(any("'no min': clearance has no minimum" in n for n in notes))
        self.assertTrue(any("'edge': edge_clearance for condition" in n for n in notes))

    def test_missing_and_broken_files(self):
        self.assertEqual(kr.custom_rule_floors("/nonexistent/x.kicad_dru"), ([], []))
        args, notes = self.floors("(rule (condition \"x\")")
        self.assertEqual(args, [])
        self.assertIn("can't read the custom rules", notes[0])
        self.assertEqual(self.floors(") ("), ([], ["b.kicad_dru: can't read the custom rules (unbalanced ')'); none applied"]))

    def test_lengths(self):
        self.assertEqual(kr.dru_length_um("0.5mm"), 500.0)
        self.assertEqual(kr.dru_length_um("2"), 2000.0)
        self.assertAlmostEqual(kr.dru_length_um("20mil"), 508.0)
        self.assertEqual(kr.dru_length_um("1e-1 mm"), 100.0)
        self.assertIsNone(kr.dru_length_um("5 furlongs"))
        self.assertIsNone(kr.dru_length_um("mm"))

    def test_conditions(self):
        t = kr._condition_targets
        self.assertEqual(t("A.NetClass == 'HV' && B.NetClass != 'HV'"), [("class", "HV")])
        self.assertEqual(t("A.hasNetclass('X') || B.NetName == '/N'"), [("class", "X"), ("net", "/N")])
        self.assertEqual(t("(A.NetClass == 'HV' && (B.Type == 'Pad' || B.Type == 'Via'))"), [("class", "HV")])
        self.assertEqual(t("(A.NetClass == 'A') || (B.NetClass == 'B')"), [("class", "A"), ("class", "B")])
        self.assertEqual(t("(A.NetClass == 'A') && (B.Type == 'Pad')"), [("class", "A")])
        self.assertEqual(t("A.NetClass == 'a || b'"), [("class", "a || b")])
        for c in ("A.Type == 'Via'", "!A.NetClass == 'HV'", "A.NetClass != 'HV'", "A.NetClass == 'HV' || A.Type == 'Pad'"):
            self.assertIsNone(t(c), c)

    def test_project_rules_merge_with_the_project_and_keep_the_strictest(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "a.kicad_pcb")
            with open(os.path.join(d, "a.kicad_pro"), "w") as f:
                json.dump({"board": {"design_settings": {"rules": {"min_copper_edge_clearance": 0.3,
                                                                    "min_clearance": 0.25}}}}, f)
            with open(os.path.join(d, "a.kicad_dru"), "w") as f:
                f.write(self.DRU)
            notes = []
            args = kr.project_rules(src, notes)
            self.assertEqual(args.count("--edge-clearance-um"), 1)
            self.assertEqual(args[args.index("--edge-clearance-um") + 1], "600.0")   # the rule's, stricter
            self.assertEqual(args[args.index("--min-clearance-um") + 1], "250.0")    # the project's, stricter
            self.assertIn("HV=2500.0", args)
            self.assertEqual(len(notes), 6)
            self.assertEqual(kr.merge_board_options(["--x", "--min-clearance-um", "1", "--min-clearance-um", "3", "y"]),
                             ["--x", "--min-clearance-um", "3.0", "y"])


class ClassWidths(unittest.TestCase):
    def test_issues(self):
        widths = {"Default": 250000, "POWER": 800000, "HV": 250000}
        tracks = [("VCC", "POWER", 800000, 3.0), ("VCC", "POWER", 250000, 1.0),   # full width somewhere: fine
                  ("VPP", "POWER", 250000, 2.0), ("VPP", "POWER", 250000, 1.0),   # never at class width
                  ("V5", "POWER", 250000, 2.0),                                   # short: may be all neck-down
                  ("SIG", "Default", 250000, 9.0), ("X", "Odd,Multi", 1, 9.0),
                  ("HT", "POWER,Default", 250000, 5.0),   # composite: held to its narrowest class, 0.25
                  ("HV2", "POWER,HV", 250000, 5.0)]       # composite of 0.8 and 0.25: 0.25 is fine
        self.assertEqual(kr.class_width_issues("b.kicad_pcb", tracks, widths),
                         ["VPP: widest track 0.250 mm, class width 0.800 mm"])
        self.assertEqual(kr.class_width_issues("b.kicad_pcb", [], widths), [])
        # The reference is the project's narrowest class, even with none of its nets routed.
        self.assertEqual(kr.class_width_issues("b.kicad_pcb", [("P", "POWER", 250000, 10.0)], widths),
                         ["P: widest track 0.250 mm, class width 0.800 mm"])
        wide = {"Default": 250000, "POWER": 800000, "PWR2": 600000}
        self.assertEqual(kr.class_width_issues("b.kicad_pcb", [("P", "POWER,PWR2", 250000, 5.0), ("S", "Default", 250000, 1.0)], wide),
                         ["P: widest track 0.250 mm, class width 0.600 mm"])
        self.assertEqual(kr.class_width_issues("b.kicad_pcb", tracks, {}), [])

    def test_widths_from_the_project(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "b.kicad_pcb")
            self.assertEqual(kr.class_track_widths(board), {})
            with open(os.path.join(d, "b.kicad_pro"), "w") as f:
                json.dump({"net_settings": {"classes": [{"name": "Default", "track_width": 0.25},
                                                        {"name": "P", "track_width": 0.8}, {"name": "x"}]}}, f)
            self.assertEqual(kr.class_track_widths(board), {"Default": 250000, "P": 800000})


class FakePad:
    def __init__(self, net):
        self.net = net

    def GetNetname(self):
        return self.net


class FakeFootprint:
    def __init__(self, nets):
        self.nets = nets

    def Pads(self):
        return [FakePad(n) for n in self.nets]


class FakeBoardPcbnew:
    """Just enough pcbnew for rule_corpus: LoadBoard -> footprints -> pads -> net names."""

    def __init__(self, footprints):
        self.footprints = footprints

    def LoadBoard(self, path):
        fps = self.footprints

        class B:
            def GetFootprints(self):
                return [FakeFootprint(n) for n in fps]
        return B()


class RuleCorpus(unittest.TestCase):
    COUNTS = {"GND": 9, "VCC": 6, "/A": 2, "/B": 2, "/C": 2, "/D": 3, "": 4}

    def test_choose_nets(self):
        self.assertEqual(rule_corpus.choose_nets(self.COUNTS, []), ("VCC", ["/A", "/B"]))
        self.assertEqual(rule_corpus.choose_nets(self.COUNTS, ["VCC", "/A"]), (None, ["/B", "/C"]))
        self.assertEqual(rule_corpus.choose_nets({"GND": 2, "AGND": 5}, []), (None, []))
        self.assertTrue(rule_corpus.is_ground("/sub/GND"))
        self.assertFalse(rule_corpus.is_ground("VCC"))

    def test_project_and_rules(self):
        pro = rule_corpus.make_project({}, "VCC", ["/A", "/B"])
        classes = {c["name"]: c for c in pro["net_settings"]["classes"]}
        self.assertEqual(classes["POWER"]["track_width"], rule_corpus.POWER_WIDTH_MM)
        self.assertIn("HV", classes)
        pats = pro["net_settings"]["netclass_patterns"]
        self.assertIn({"netclass": "POWER", "pattern": "VCC"}, pats)
        self.assertIn({"netclass": "HV", "pattern": "/B"}, pats)
        existing = {"net_settings": {"classes": [{"name": "Default", "clearance": 0.2, "track_width": 0.3},
                                                 {"name": "POWER", "track_width": 1.2}]}}
        pro = rule_corpus.make_project(existing, None, [])
        widths = {c["name"]: c["track_width"] for c in pro["net_settings"]["classes"]}
        self.assertEqual(widths, {"Default": 0.3, "POWER": 1.2, "HV": 0.3})  # never narrowed
        args, notes = [], []
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "x.kicad_dru")
            with open(path, "w") as f:
                f.write(rule_corpus.dru_text())
            args, notes = kr.custom_rule_floors(path)
        self.assertEqual(notes, [])  # everything the corpus asks for reaches the router
        self.assertEqual(args, ["--class-clearance-um", "HV=1500.0", "--class-width-um", "POWER=800.0"])

    def test_make_variant_and_main(self):
        fake = FakeBoardPcbnew([["GND", "VCC", "/A"], ["VCC", "/A", "/B", "/B", "VCC", "VCC", "VCC"]])
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "b.kicad_pcb")
            open(src, "w").write("(kicad_pcb)")
            with open(os.path.join(d, "b.kicad_pro"), "w") as f:
                json.dump({"net_settings": {"classes": [], "netclass_patterns": []}}, f)
            out = os.path.join(d, "out")
            path, chosen = rule_corpus.make_variant(src, out, pcbnew=fake)
            self.assertEqual(path, os.path.join(out, "b-rules.kicad_pcb"))
            self.assertEqual(chosen, {"power": "VCC", "hv": ["/A", "/B"]})
            self.assertTrue(os.path.exists(os.path.join(out, "b-rules.kicad_dru")))
            with open(os.path.join(out, "b-rules.kicad_pro")) as f:
                self.assertEqual(len(json.load(f)["net_settings"]["netclass_patterns"]), 3)
            src2 = os.path.join(d, "noproject.kicad_pcb")
            open(src2, "w").write("(kicad_pcb)")
            _, chosen = rule_corpus.make_variant(src2, out, pcbnew=FakeBoardPcbnew([["GND", "GND"]]))
            self.assertEqual(chosen, {"power": [], "hv": []})
        self.assertEqual(rule_corpus.main(["x"]), 64)
        self.assertEqual(rule_corpus.main(["x", "--help"]), 0)
        saved = rule_corpus.demo_paths
        try:
            rule_corpus.demo_paths = lambda: []
            self.assertEqual(rule_corpus.main(["x", "out", "--demos"]), 1)
        finally:
            rule_corpus.demo_paths = saved


class Regression(unittest.TestCase):
    BASE = {"a": {"routed": 10, "kicad": 9, "expansions": 1000, "seconds": 10.0},
            "b": {"routed": 5, "expansions": 0, "seconds": 0.0},  # no KiCad, work or time baseline yet
            "gone": {"routed": 1, "kicad": 1, "expansions": 1, "seconds": 1.0}}

    def ok(self, board, routed, expansions=1000, seconds=10.0, stopped=False, kicad=None):
        return {"board": board, "new_violations": [], "route_seconds": seconds,
                "score": {"routed": routed - 1 if kicad is None else kicad},
                "router": {"connections_routed": routed, "expansions": expansions, "seconds": seconds - 1,
                           "stopped_early": stopped}}

    def test_passes_at_or_inside_the_baselines(self):
        base = {k: v for k, v in self.BASE.items() if k != "gone"}
        rows = [self.ok("a", 10, expansions=1050, seconds=19.9), self.ok("b", 7, expansions=10 ** 9, seconds=999),
                self.ok("c", 0)]
        self.assertEqual(ci_regression.check(rows, base), [])

    def test_each_measure_turns_the_gate_red(self):
        base = {"a": self.BASE["a"]}
        cases = {
            "routed": (self.ok("a", 9, kicad=9), "a: routed 9, floor is 10"),
            "expansions": (self.ok("a", 10, expansions=1051), "a: 1051 A* expansions, 5.1% over the baseline 1000"),
            "wall time": (self.ok("a", 10, seconds=20.1), "a: 20.1 s, over the wall-time guard of 20.0 s"),
            "stopped early": (self.ok("a", 10, stopped=True), "a: stopped early"),
            "timed out": (dict(self.ok("a", 10), timed_out=True), "a: the router hit the harness's time cap"),
            "KiCad count": (self.ok("a", 10, kicad=8), "a: KiCad counts 8 routed, floor is 9"),
            "KiCad score missing": ({k: v for k, v in self.ok("a", 10).items() if k != "score"}, "a: KiCad counts None"),
            "new DRC": (dict(self.ok("a", 10), new_violations=["x"]), "a: 1 new DRC violations"),
            "class width": (dict(self.ok("a", 10), class_width_issues=["P: widest 0.2"]), "a: net class widths ignored"),
            "error": ({"board": "a", "error": "router exited with 1"}, "a: router exited with 1"),
            "no expansions": ({"board": "a", "new_violations": [], "score": {"routed": 9},
                               "router": {"connections_routed": 10}},
                              "a: the router reported no expansions"),
        }
        for what, (row, msg) in cases.items():
            with self.subTest(what):
                msgs = ci_regression.check([row], base)
                self.assertEqual(len(msgs), 1, msgs)
                self.assertTrue(msgs[0].startswith(msg), msgs)

    def test_missing_boards_and_unbaselined_ones(self):
        msgs = ci_regression.check([self.ok("c", 0, stopped=True)], self.BASE)
        self.assertIn("gone: missing from the results", msgs)
        self.assertIn("a: missing from the results", msgs)
        self.assertIn("c: stopped early (time limit or cancel), so its work can't be compared", msgs)

    def test_wall_time_is_the_whole_process(self):
        # The process took 30 s though routing itself reports 1 s: parsing or writing slowed.
        row = {"board": "a", "new_violations": [], "route_seconds": 30.0, "score": {"routed": 9},
               "router": {"connections_routed": 10, "expansions": 1000, "seconds": 1.0}}
        msgs = ci_regression.check([row], {"a": self.BASE["a"]})
        self.assertEqual(msgs, ["a: 30.0 s, over the wall-time guard of 20.0 s (baseline 10.0 s)"])
        del row["route_seconds"]  # older results: the router's own time
        self.assertEqual(ci_regression.check([row], {"a": self.BASE["a"]}), [])

    def test_suggestions(self):
        rows = [self.ok("a", 11, expansions=900, seconds=8.0), self.ok("b", 5, expansions=0),
                self.ok("c", 3), {"board": "a", "error": "x"}]
        lines = ci_regression.suggestions(rows, self.BASE)
        self.assertEqual(lines, ['    "a": {"routed": 11, "kicad": 10, "expansions": 900, "seconds": 8.0},',
                                 '    "b": {"routed": 5, "kicad": 4, "expansions": 0, "seconds": 10.0},'])  # a first KiCad floor
        self.assertEqual(ci_regression.suggestions([self.ok("a", 10, kicad=9)], self.BASE), [])
        self.assertEqual(len(ci_regression.suggestions([self.ok("a", 10, kicad=10)], self.BASE)), 1)

    def test_the_shipped_baselines_are_complete(self):
        boards = [(b, v) for s in ci_regression.BASELINE_SETS.values() for b, v in s.items()]
        self.assertIn("kit-dev-coldfire-xilinx_5213", ci_regression.PLANNER_BASELINES)
        for board, base in boards:
            self.assertGreater(base["routed"], 0, board)
            self.assertGreater(base["kicad"], 0, board)
            self.assertGreater(base["expansions"], 0, board)
            self.assertGreater(base["seconds"], 0, board)

    def test_main(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "r.json")
            with open(path, "w") as f:
                json.dump([self.ok(b, v["routed"], v["expansions"], v["seconds"], kicad=v["kicad"])
                           for b, v in ci_regression.BASELINES.items()], f)
            self.assertEqual(ci_regression.main(["x", path]), 0)
            with open(path, "w") as f:
                json.dump([self.ok(b, v["routed"] + 1, v["expansions"], v["seconds"], kicad=v["kicad"] + 1)
                           for b, v in ci_regression.BASELINES.items()], f)
            self.assertEqual(ci_regression.main(["x", path]), 0)  # an improvement passes (and prints new lines)
            with open(path, "w") as f:
                json.dump([], f)
            self.assertEqual(ci_regression.main(["x", path]), 1)
            self.assertEqual(ci_regression.main(["x"]), 64)

    def test_main_with_the_planner_baselines(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "r.json")
            rows = [self.ok(b, v["routed"], v["expansions"], v["seconds"], kicad=v["kicad"])
                    for b, v in ci_regression.PLANNER_BASELINES.items()]
            with open(path, "w") as f:
                json.dump(rows, f)
            self.assertEqual(ci_regression.main(["x", "--baselines", "escape-planner", path]), 0)
            # Against the default set the same rows miss every default board.
            self.assertEqual(ci_regression.main(["x", path]), 1)
            rows[0]["router"]["connections_routed"] -= 1
            with open(path, "w") as f:
                json.dump(rows, f)
            self.assertEqual(ci_regression.main(["x", "--baselines", "escape-planner", path]), 1)
            self.assertEqual(ci_regression.main(["x", "--baselines", "nope", path]), 64)
            self.assertEqual(ci_regression.main(["x", "--baselines"]), 64)

    RECORD = {"settings": "hyperroute with all threads and no time limit; pours stripped",
              "routers": {"hyperroute": [
                  {"board": "a", "routed": 9, "measure": "kicad", "expansions": 1000, "new_violations": 0},
                  {"board": "gone", "routed": 1, "measure": "kicad", "expansions": 1, "new_violations": 0}],
                  "other": [{"board": "a", "routed": 3, "measure": "kicad"}]}}

    def test_record_problems(self):
        base = {k: self.BASE[k] for k in ("a", "gone")}
        self.assertEqual(ci_regression.record_problems(self.RECORD, base), [])
        rec = json.loads(json.dumps(self.RECORD))
        a = rec["routers"]["hyperroute"][0]
        a["routed"] = 8
        self.assertEqual(ci_regression.record_problems(rec, base),
                         ["a: the record has KiCad counting 8 routed, the baseline 9"])
        a["routed"], a["measure"] = 9, "router"  # the router's own count is not KiCad's
        self.assertEqual(ci_regression.record_problems(rec, base),
                         ["a: the record has KiCad counting None routed, the baseline 9"])
        a["measure"], a["expansions"] = "kicad", 1001
        self.assertEqual(ci_regression.record_problems(rec, base), ["a: the record has 1001 expansions, the baseline 1000"])
        del a["expansions"]
        self.assertEqual(ci_regression.record_problems(rec, base), ["a: the record has None expansions, the baseline 1000"])
        a["expansions"] = 1000
        for bad in ({"new_violations": 2}, {"timed_out": True}, {"error": "timeout"}):
            with self.subTest(bad):
                rec2 = json.loads(json.dumps(rec))
                rec2["routers"]["hyperroute"][0].update(bad)
                self.assertEqual(ci_regression.record_problems(rec2, base),
                                 ["a: the record's run did not pass (new violations, a cap or an error)"])
        del rec["routers"]["hyperroute"][1]
        self.assertEqual(ci_regression.record_problems(rec, base), ["gone: not in the record"])
        self.assertEqual(ci_regression.record_problems({}, {"a": self.BASE["a"]}), ["a: not in the record"])
        # Another column of the same record is another router.
        self.assertEqual(ci_regression.record_problems(self.RECORD, {"a": self.BASE["a"]}, column="other"),
                         ["a: the record has KiCad counting 3 routed, the baseline 9",
                          "a: the record has None expansions, the baseline 1000"])

    def test_own_rows(self):
        ours, theirs = dict(self.ok("a", 10), label="hyperroute"), dict(self.ok("a", 2), label="freerouting")
        self.assertEqual(ci_regression.own_rows([ours, theirs]), [ours])
        self.assertEqual(ci_regression.own_rows([theirs, ours], label="freerouting"), [theirs])
        self.assertEqual(ci_regression.own_rows([dict(ours, label="hr-build")]), [dict(ours, label="hr-build")])
        self.assertEqual(ci_regression.own_rows([self.ok("a", 10)]), [self.ok("a", 10)])  # older results: no label
        self.assertEqual(ci_regression.own_rows([]), [])
        with tempfile.TemporaryDirectory() as d:  # a comparison run passes on our rows alone
            path = os.path.join(d, "r.json")
            rows = [dict(self.ok(b, v["routed"], v["expansions"], v["seconds"], kicad=v["kicad"]), label="hyperroute")
                    for b, v in ci_regression.BASELINES.items()]
            with open(path, "w") as f:
                json.dump(rows + [dict(self.ok(b, 0), label="other") for b in ci_regression.BASELINES], f)
            self.assertEqual(ci_regression.main(["x", path]), 0)

    def test_default_settings(self):
        self.assertTrue(ci_regression.default_settings(self.RECORD))
        self.assertFalse(ci_regression.default_settings(self.RECORD, column="other"))  # no expansions
        self.assertFalse(ci_regression.default_settings(dict(self.RECORD, settings="hyperroute --escape-planner")))
        self.assertFalse(ci_regression.default_settings({"settings": "", "routers": {}}))
        self.assertFalse(ci_regression.default_settings({}))

    def test_the_full_set_is_the_8_demos(self):
        full = ci_regression.FULL_BASELINES
        self.assertIs(ci_regression.BASELINE_SETS["full"], full)
        self.assertEqual(sorted(full), sorted(d.split("/")[1] for d in bench.DEMOS))
        self.assertEqual(len(full), 8)
        for board, base in full.items():
            # The router counts airwires and KiCad counts connections, so neither bounds the other:
            # only that both floors are there.
            self.assertEqual(sorted(base), ["expansions", "kicad", "routed", "seconds"], board)

    def test_the_full_set_agrees_with_the_default_set(self):
        # The five demos the per-pull-request gate also routes, at the same settings: one router,
        # one result. The seconds may differ: they were set on different days.
        shared = [b for b in ci_regression.FULL_BASELINES if b in ci_regression.BASELINES]
        self.assertEqual(len(shared), 5)
        for board in shared:
            for key in ("routed", "kicad", "expansions"):
                self.assertEqual(ci_regression.FULL_BASELINES[board][key], ci_regression.BASELINES[board][key],
                                 "%s %s: update FULL_BASELINES and BASELINES together" % (board, key))

    def test_the_full_set_agrees_with_the_newest_benchmark_record(self):
        history = os.path.join(HERE, "..", "..", "bench", "history")
        records = []
        for name in sorted(os.listdir(history)):
            with open(os.path.join(history, name), encoding="utf-8") as f:
                record = json.load(f)
            # A record of other boards (a corpus, a single board) says nothing about the 8 demos.
            boards = {r.get("board") for r in record.get("routers", {}).get("hyperroute", [])}
            if ci_regression.default_settings(record) and set(ci_regression.FULL_BASELINES) <= boards:
                records.append((name, record))
        self.assertTrue(records, "no benchmark record of the 8 demos at default settings")
        self.assertGreaterEqual(records[-1][0][:4], "0013")  # the scan reached the newest records
        name, newest = records[-1]
        self.assertEqual(ci_regression.record_problems(newest, ci_regression.FULL_BASELINES), [],
                         "FULL_BASELINES in tools/ci_regression.py and %s disagree: a change of output "
                         "updates the baselines from its own benchmark run" % name)

    def test_main_with_the_full_baselines(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "r.json")
            rows = [self.ok(b, v["routed"], v["expansions"], v["seconds"], kicad=v["kicad"])
                    for b, v in ci_regression.FULL_BASELINES.items()]
            with open(path, "w") as f:
                json.dump(rows, f)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(ci_regression.main(["x", "--baselines", "full", path]), 0)
            self.assertNotIn("FAIL", out.getvalue())
            self.assertNotIn("Baselines from this run", out.getvalue())  # nothing moved: nothing to paste
            video = [r for r in rows if r["board"] == "video"][0]
            video["score"]["routed"] -= 1  # copper lost on the way to KiCad, on a board only this set holds
            with open(path, "w") as f:
                json.dump(rows, f)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(ci_regression.main(["x", "--baselines", "full", path]), 1)
            self.assertIn("FAIL: video: KiCad counts %d routed, floor is %d"
                          % (ci_regression.FULL_BASELINES["video"]["kicad"] - 1, ci_regression.FULL_BASELINES["video"]["kicad"]),
                          out.getvalue())
            # The default set does not hold video, so the same rows pass nothing there but the five shared boards.
            self.assertEqual(ci_regression.main(["x", path]), 1)


class FakeRouter:
    """Stands in for run_tree + hyperroute: writes a session and report per call."""

    def __init__(self, sessions=None, reports=None, codes=None, write=True):
        self.sessions = sessions or {}   # threads -> session text
        self.reports = reports or {}     # threads -> extra report fields
        self.codes = codes or {}         # call index -> exit code (None = timeout)
        self.write = write
        self.calls = []

    def __call__(self, cmd, timeout):
        n = len(self.calls)
        self.calls.append(cmd)
        code = self.codes.get(n, 2)
        threads = int(cmd[cmd.index("--threads") + 1])
        if self.write and code in (0, 2):
            with open(cmd[cmd.index("--output") + 1], "w") as f:
                f.write(self.sessions.get(threads, "(session x)"))
            rep = {"connections_routed": 5, "expansions": 123, "searches": 7, "stopped_early": False}
            rep.update(self.reports.get(threads, {}))
            with open(cmd[cmd.index("--report") + 1], "w") as f:
                json.dump(rep, f)
        return code, "", "boom" if code not in (0, 2) else ""


class Determinism(unittest.TestCase):
    def run_check(self, fake, threads=4):
        with tempfile.TemporaryDirectory() as d:
            return determinism.check("hr", ["/x/board.dsn"], threads, ["--grid-um", "50"], runner=fake, workdir=d)

    def test_identical_runs_pass(self):
        fake = FakeRouter()
        rows, fails = self.run_check(fake)
        self.assertEqual(fails, [])
        self.assertEqual(len(fake.calls), 3)
        self.assertEqual([c[c.index("--threads") + 1] for c in fake.calls], ["4", "4", "1"])
        self.assertTrue(all(c[-2:] == ["--grid-um", "50"] for c in fake.calls))
        outs = [c[c.index("--output") + 1] for c in fake.calls]
        self.assertEqual({os.path.basename(o) for o in outs}, {"board.ses"})  # the header names the file
        self.assertEqual(len(set(outs)), 3)
        self.assertEqual(rows[0]["board"], "board")
        self.assertTrue(rows[0]["ok"])
        self.assertEqual(rows[0]["expansions"], 123)

    def test_a_different_session_fails(self):
        rows, fails = self.run_check(FakeRouter(sessions={1: "(session y)"}))
        self.assertEqual(fails, ["board: session differs between 4t-a and 1t"])
        self.assertFalse(rows[0]["ok"])

    def test_different_work_fails(self):
        _, fails = self.run_check(FakeRouter(reports={1: {"expansions": 124}}))
        self.assertEqual(fails, ["board: expansions differs between 4t-a (123) and 1t (124)"])

    def test_reports_must_carry_the_work(self):
        _, fails = self.run_check(FakeRouter(reports={4: {"searches": None}, 1: {"searches": None}}))
        self.assertEqual(len(fails), 3)
        self.assertTrue(all("report searches is None, not a count" in f for f in fails), fails)
        _, fails = self.run_check(FakeRouter(reports={1: {"expansions": -1}}))
        self.assertEqual(fails, ["board (1t): report expansions is -1, not a count"])
        _, fails = self.run_check(FakeRouter(reports={1: {"expansions": True}}))
        self.assertEqual(fails, ["board (1t): report expansions is True, not a count"])
        _, fails = self.run_check(FakeRouter(reports={1: {"stopped_early": None}}))
        self.assertEqual(fails, ["board (1t): report stopped_early is None, not true or false"])
        self.assertEqual(determinism.report_problems({"connections_routed": 1, "expansions": 2, "searches": 3,
                                                      "stopped_early": False}), [])

    def test_project_rules_per_board(self):
        fake = FakeRouter()
        with tempfile.TemporaryDirectory() as d:
            determinism.check("hr", ["/x/a.dsn", "/x/b.dsn"], 2, ["--via-cost", "3"], runner=fake, workdir=d,
                              rules=lambda dsn: ["--edge-clearance-um", "1" if dsn.endswith("a.dsn") else "2"])
        args = [c[c.index("--threads") + 2:] for c in fake.calls]
        self.assertEqual(args[0], ["--edge-clearance-um", "1", "--via-cost", "3"])
        self.assertEqual(args[3], ["--edge-clearance-um", "2", "--via-cost", "3"])

    def test_errors_and_early_stops_fail(self):
        _, fails = self.run_check(FakeRouter(codes={0: 1, 1: None}))
        self.assertTrue(fails[0].startswith("board (4t-a): router exited with 1: boom"), fails)
        self.assertEqual(fails[1], "board (4t-b): timeout")
        _, fails = self.run_check(FakeRouter(reports={4: {"stopped_early": True}}))
        self.assertEqual(len(fails), 2)
        self.assertTrue(all("stopped early" in f for f in fails))
        _, fails = self.run_check(FakeRouter(write=False))
        self.assertTrue(all("no usable output" in f for f in fails))

    def test_main(self):
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "det.json")
            self.assertEqual(determinism.main(["--router", "hr", "--threads", "3", "--json", out, "/x/b.dsn"],
                                              runner=FakeRouter()), 0)
            with open(out) as f:
                self.assertEqual(json.load(f)["failures"], [])
            self.assertEqual(determinism.main(["--router", "hr", "/x/b.dsn", "--", "--via-cost", "3"],
                                              runner=FakeRouter(sessions={1: "other"})), 1)
            for bad in (["--time-limit-s", "5"], ["--threads", "4"], ["--output=x.ses"], ["--report", "r"],
                        ["--input", "y.dsn"], ["--cancel-file", "c"]):
                with self.assertRaises(SystemExit):
                    determinism.main(["--router", "hr", "/x/b.dsn", "--"] + bad, runner=FakeRouter())
            # --project-rules: no project next to the DSN means no extra options.
            fake = FakeRouter()
            self.assertEqual(determinism.main(["--router", "hr", "--project-rules", "/x/b.dsn"], runner=fake), 0)
            self.assertEqual(fake.calls[0][fake.calls[0].index("--threads") + 2:], [])


class FakeGit:
    """Stands in for git/cargo: records commands, answers ls-remote and rev-parse."""

    def __init__(self, tags):
        self.tags, self.calls = tags, []

    def __call__(self, cmd, cwd=None):
        self.calls.append((cmd, cwd))
        if cmd[:2] == ["git", "ls-remote"]:
            return "".join(f"abc\trefs/tags/{t}\n" for t in self.tags)
        if cmd[:2] == ["git", "clone"]:
            os.makedirs(os.path.join(cmd[-1], ".git"))
        if "rev-parse" in cmd:
            return "1234abc\n"
        if "describe" in cmd:
            return self.describe
        return ""

    describe = "v0.1.14-12-g1234abc\n"


class OtherRouters(unittest.TestCase):
    def test_latest_release(self):
        self.assertEqual(orr.latest_release(["v1.9.0", "v2.10.1", "v2.9.9", "v3.0.0-rc1", "nightly"]), "v2.10.1")
        self.assertEqual(orr.latest_release(["0.2.0", "0.10.0"]), "0.10.0")
        self.assertIsNone(orr.latest_release(["snapshot", "v1.0-beta"]))
        self.assertIsNone(orr.latest_release([]))

    def test_paths_with_spaces_are_quoted(self):
        with tempfile.TemporaryDirectory() as base:
            d = os.path.join(base, "my routers")
            e = orr.update_one("krt", dict(orr.ROUTERS["krt"], python_deps=[]), d, runner=FakeGit([]))
            argv = kr.split_command(e["template"])
            self.assertEqual(argv[0], sys.executable)
            self.assertEqual(argv[1], os.path.join(d, "krt") + "/py_router/autoroute.py")
            self.assertEqual(argv[2:], ["{pcb}", "{pcb_out}"])

    def test_source_router_at_branch_tip_by_default(self):
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit(["v0.1.13", "v0.1.14"])
            e = orr.update_one("fastroute", orr.ROUTERS["fastroute"], d, runner=git)
            self.assertEqual(e["version"], "tip v0.1.14-12-g1234abc")
            self.assertTrue(any(c[-1] == "origin/HEAD" for c, _ in git.calls))

    def test_source_router_at_latest_release(self):
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit(["v0.1.13", "v0.1.14"])
            e = orr.update_one("fastroute", orr.ROUTERS["fastroute"], d, runner=git, releases=True)
            path = os.path.join(d, "fastroute")
            self.assertEqual(e["version"], "0.1.14")
            self.assertEqual(e["commit"], "1234abc")
            self.assertEqual(e["template"], path + "/target/release/fastroute -de {dsn} -do {ses} --max-time={time_limit}")
            cmds = [c for c, _ in git.calls]
            self.assertIn(["git", "-C", path, "checkout", "--quiet", "--force", "--detach", "v0.1.14"], cmds)
            self.assertIn((["cargo", "build", "--release", "-p", "fastroute"], path), git.calls)
            git.calls.clear()  # second update: no clone, just fetch and check out again
            orr.update_one("fastroute", orr.ROUTERS["fastroute"], d, runner=git, releases=True)
            self.assertFalse(any(c[:2] == ["git", "clone"] for c, _ in git.calls))
            self.assertTrue(any("fetch" in c for c, _ in git.calls))

    def test_source_router_without_releases_uses_the_tip(self):
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit([])
            git.describe = "1234abc\n"  # no tags at all: describe --always gives the commit
            e = orr.update_one("autoroute", orr.ROUTERS["autoroute"], d, runner=git, releases=True)
            self.assertEqual(e["version"], "tip (1234abc)")
            self.assertTrue(any(c[-1] == "origin/HEAD" for c, _ in git.calls))
            self.assertTrue(any("set-head" in c for c, _ in git.calls))

    def test_jar_router(self):
        with tempfile.TemporaryDirectory() as d:
            fetched = []

            def fetch(url, dest):
                fetched.append(url)
                open(dest, "w").close()

            old = os.environ.get("KR_JAVA")
            os.environ["KR_JAVA"] = "/jdk/bin/java"
            try:
                e = orr.update_one("freerouting", orr.ROUTERS["freerouting"], d, runner=FakeGit(["v2.4.1", "v2.5.0"]),
                                   fetch=fetch)
                orr.update_one("freerouting", orr.ROUTERS["freerouting"], d, runner=FakeGit(["v2.5.0"]), fetch=fetch)
            finally:
                if old is None:
                    os.environ.pop("KR_JAVA")
                else:
                    os.environ["KR_JAVA"] = old
            self.assertEqual(fetched, ["https://github.com/freerouting/freerouting/releases/download/v2.5.0/freerouting-2.5.0.jar"])
            self.assertEqual(e["version"], "2.5.0")
            self.assertTrue(e["template"].startswith("/jdk/bin/java -jar " + os.path.join(d, "freerouting-2.5.0.jar")))
            with self.assertRaises(RuntimeError):
                orr.update_one("freerouting", orr.ROUTERS["freerouting"], d, runner=FakeGit([]), fetch=fetch)

    def test_missing_python_deps_stop_the_build(self):
        spec = dict(orr.ROUTERS["krt"], python_deps=["json", "no_such_module_xyz"])
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit([])
            with self.assertRaises(RuntimeError) as cm:
                orr.update_one("krt", spec, d, runner=git)
            self.assertIn("no_such_module_xyz", str(cm.exception))
            self.assertFalse(any(c == spec["build"] for c, _ in git.calls))

    def test_pcb_routing_bridge_and_engine_are_both_in_the_checkout(self):
        # The template names the checkout twice (the bridge script and the engine): both must
        # become one quoted argument each, also under a folder with a space in its name.
        with tempfile.TemporaryDirectory() as base:
            d = os.path.join(base, "my routers")
            git = FakeGit([])
            e = orr.update_one("pcb-routing", dict(orr.ROUTERS["pcb-routing"], python_deps=[]), d, runner=git)
            path = os.path.join(d, "pcb-routing")
            self.assertEqual(kr.split_command(e["template"]),
                             [sys.executable, path + "/tools/kicad_route.py", "{pcb}", "-o", "{pcb_out}",
                              "--engine", path + "/target/release/pcb-routing"])
            self.assertNotIn("{dir}", e["template"])
            self.assertIn((["cargo", "build", "--release"], path), git.calls)
            self.assertEqual(e["source"], "https://github.com/9thAxis/pcb-routing")
            self.assertEqual(e["licence"], "MIT OR Apache-2.0")
            self.assertEqual(e["version"], "tip v0.1.14-12-g1234abc")
            self.assertEqual(kr.router_kind(e["template"]), "template-pcb")

    def test_pcb_routing_is_a_known_router(self):
        self.assertIn("pcb-routing", orr.ROUTERS)
        self.assertEqual(orr.ROUTERS["pcb-routing"]["python_deps"], ["pcbnew"])
        with tempfile.TemporaryDirectory() as d:
            path, m = orr.update(d, only={"pcb-routing"}, runner=FakeGit([]))
            if m["failed"]:  # no KiCad here: left out with the reason, as any router that fails
                self.assertIn("pcbnew", m["failed"]["pcb-routing"])
                self.assertEqual(m["routers"], [])
            else:
                self.assertEqual([r["label"] for r in m["routers"]], ["pcb-routing"])
                self.assertEqual(orr.load_manifest(path, 1190)[0][0], "pcb-routing")

    def test_a_missing_application_module_is_not_a_pip_install(self):
        # pcbnew ships with KiCad: telling the user to pip-install it would send them wrong.
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit([])
            spec = dict(orr.ROUTERS["pcb-routing"], python_deps=["no_such_module_xyz", "json"])
            saved = dict(orr.NOT_FROM_PIP)
            orr.NOT_FROM_PIP["no_such_module_xyz"] = "use the application's Python"
            try:
                with self.assertRaises(RuntimeError) as cm:
                    orr.update_one("pcb-routing", spec, d, runner=git)
                self.assertEqual(str(cm.exception), "pcb-routing: use the application's Python")
                spec["python_deps"] = ["no_such_module_xyz", "no_such_pip_package"]
                with self.assertRaises(RuntimeError) as cm:
                    orr.update_one("pcb-routing", spec, d, runner=git)
                self.assertEqual(str(cm.exception), "pcb-routing: use the application's Python; "
                                 "install the Python packages no_such_pip_package first")
            finally:
                orr.NOT_FROM_PIP.clear()
                orr.NOT_FROM_PIP.update(saved)
            self.assertFalse(any(c == spec["build"] for c, _ in git.calls))
            self.assertIn("pcbnew", orr.NOT_FROM_PIP)

    def test_only_accepts_and_rejects_labels(self):
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(SystemExit):
                orr.main(["update", d, "--only", "pcb-routing,nope"])

    def test_update_writes_manifest_and_load(self):
        with tempfile.TemporaryDirectory() as d:
            path, m = orr.update(d, only={"autoroute", "fastroute"}, runner=FakeGit(["v0.1.14"]), releases=True)
            self.assertEqual([r["label"] for r in m["routers"]], ["fastroute", "autoroute"])
            loaded = orr.load_manifest(path, 1190)
            self.assertEqual(loaded[0][0], "fastroute")
            self.assertTrue(loaded[0][1].endswith("--max-time=1190"))
            self.assertEqual(loaded[0][2], "0.1.14 (1234abc)")
            self.assertEqual(loaded[1][2], "0.1.14 (1234abc)")

            def broken(cmd, cwd=None):
                raise RuntimeError("network down")
            _, m = orr.update(d, only={"autoroute"}, runner=broken)
            self.assertEqual(m["routers"], [])
            self.assertIn("network down", m["failed"]["autoroute"])

    def test_run_raises_with_output(self):
        self.assertEqual(orr.run([sys.executable, "-c", "print('x')"]).strip(), "x")
        with self.assertRaises(RuntimeError):
            orr.run([sys.executable, "-c", "import sys; sys.exit(3)"])

    def test_java_probe(self):
        self.assertIsNone(orr.java_version("/no/such/java"))
        self.assertTrue(orr.find_java())

    def test_main_rejects_unknown_router(self):
        with self.assertRaises(SystemExit):
            orr.main(["update", "/tmp/x", "--only", "nope"])


def bench_row(board, routed, conns, secs, label=None, new=(), **extra):
    row = {"board": board, "route_seconds": secs, "score": {"routed": routed, "connections": conns},
           "new_violations": list(new), "copper": {"vias": 2, "tracks": 9, "track_mm": 10.0}}
    if label:
        row["label"] = label
    row.update(extra)
    return row


class History(unittest.TestCase):
    def test_condense_kicad_score(self):
        c = bh.condense(bench_row("video", 5, 9, 12.345, new=["clearance|a|b", "clearance|c|d"], timed_out=True))
        self.assertEqual(c, {"board": "video", "routed": 5, "connections": 9, "measure": "kicad", "seconds": 12.35,
                             "timed_out": True, "new_violations": 2, "violation_types": {"clearance": 2},
                             "vias": 2, "tracks": 9, "track_mm": 10.0})

    def test_truncation_comes_from_the_raw_drc_report(self):
        # 199 listed (the cap) but 100 of them were already on the unrouted board: 99 new
        row = bench_row("b", 5, 5, 1.0, new=["clearance|%d" % i for i in range(99)],
                        drc={"violation_types": {"clearance": 199, "track_width": 3}})
        c = bh.condense(row)
        self.assertEqual(c["drc_truncated"], ["clearance"])
        self.assertTrue(bh.capped(c))
        self.assertEqual(bh.cell(c), "5/5 ⚠99+")
        # a full DRC report that stayed under the cap is exact, whatever the new count
        c = bh.condense(bench_row("b", 5, 5, 1.0, new=["x|%d" % i for i in range(5)], drc={"violation_types": {"x": 5}}))
        self.assertNotIn("drc_truncated", c)
        self.assertFalse(bh.capped(dict(c, drc_truncated=[], violation_types={"x": 300})))

    def test_condense_old_router_report(self):
        c = bh.condense({"board": "b", "route_seconds": 9.0, "new_violations": [],
                         "router": {"connections_routed": 7, "connections": 8, "seconds": 1.234}})
        self.assertEqual((c["routed"], c["connections"], c["measure"], c["seconds"]), (7, 8, "router", 1.23))

    def test_condense_error(self):
        self.assertEqual(bh.condense({"board": "b", "error": "timeout", "route_seconds": 1200.0}),
                         {"board": "b", "error": "timeout", "seconds": 1200.0})
        self.assertEqual(bh.condense({"error": "x" * 300})["error"], "x" * 200)

    def test_unlabelled_rows_are_ours_and_rename(self):
        rows = [bench_row("a", 1, 1, 0.1), bench_row("a", 1, 1, 0.1, label="kr-v9"), bench_row("a", 1, 1, 0.1, label="fr")]
        self.assertEqual(sorted(bh.condense_run(rows)), ["fr", "hyperroute", "kr-v9"])
        self.assertEqual(sorted(bh.condense_run(rows[1:], {"kr-v9": "hyperroute"})), ["fr", "hyperroute"])

    def test_condense_schema_2_profile_and_stages(self):
        phases = [{"phase": "setup", "seconds": 0.01234, "expansions": 0, "searches": 0, "coarse_expansions": 0,
                   "batches": 0, "batched_nets": 0, "solo_reroutes": 0, "parallel_expansions": 0},
                  {"phase": "negotiate 1", "seconds": 2.5, "expansions": 800, "searches": 40, "coarse_expansions": 10,
                   "batches": 5, "batched_nets": 20, "solo_reroutes": 1, "parallel_expansions": 600}]
        row = bench_row("video", 5, 9, 3.0, router={"seconds": 2.6, "expansions": 800, "phases": phases},
                        stages={"export": 1.234, "route": 3.0, "import": 0.5, "drc": 2.0, "baseline_drc": 2.1,
                                "score": 4.0, "junk": 1})
        c = bh.condense(row)
        self.assertEqual(c["expansions"], 800)
        self.assertEqual(c["router_seconds"], 2.6)
        self.assertEqual(c["phases"], [{"phase": "setup", "seconds": 0.012},
                                       {"phase": "negotiate 1", "seconds": 2.5, "expansions": 800, "searches": 40,
                                        "coarse_expansions": 10, "batches": 5, "batched_nets": 20,
                                        "solo_reroutes": 1, "parallel_expansions": 600}])
        self.assertEqual(c["stages"], {"export": 1.23, "route": 3.0, "import": 0.5, "drc": 2.0, "baseline_drc": 2.1,
                                       "score": 4.0})
        # schema 1 rows (no profile, no stages) condense as before
        self.assertNotIn("phases", bh.condense(bench_row("a", 1, 1, 0.1)))
        self.assertNotIn("stages", bh.condense(bench_row("a", 1, 1, 0.1)))

    def test_phase_groups(self):
        g = bh.phase_groups([{"phase": "setup", "seconds": 1.0}, {"phase": "static build", "seconds": 2.0},
                             {"phase": "escape planning", "seconds": 0.5},
                             {"phase": "negotiate 1", "seconds": 3.0, "expansions": 100, "parallel_expansions": 40},
                             {"phase": "negotiate 2", "seconds": 1.0, "expansions": 100, "parallel_expansions": 10},
                             {"phase": "endgame", "seconds": 1.0, "expansions": 50},
                             {"phase": "second chance", "seconds": 1.0, "expansions": 5},
                             {"phase": "cleanup second chance", "seconds": 1.0, "expansions": 5},
                             {"phase": "repair", "seconds": 4.0, "expansions": 30},
                             {"phase": "cleanup", "seconds": 1.0, "expansions": 7}, {"phase": "smoothing", "seconds": 1.0},
                             {"phase": "export", "seconds": 0.25}, {"phase": "verify", "seconds": 0.25},
                             {"phase": "finish escapes", "seconds": 0.5}])
        self.assertEqual(g["setup"], {"seconds": 3.5, "expansions": 0})
        self.assertEqual(g["negotiation"], {"seconds": 4.0, "expansions": 200})
        self.assertEqual(g["second chance"], {"seconds": 2.0, "expansions": 10})
        self.assertEqual(g["cleanup"], {"seconds": 2.0, "expansions": 7})
        self.assertEqual(g["other"], {"seconds": 1.0, "expansions": 0})
        self.assertAlmostEqual(g["parallel"], 0.25)
        self.assertIsNone(bh.phase_groups([{"phase": "setup", "seconds": 1.0}])["parallel"])

    def test_schema_1_and_2_records_render_together(self):
        with tempfile.TemporaryDirectory() as d:
            hist, page = os.path.join(d, "history"), os.path.join(d, "page.md")
            r1, r2 = os.path.join(d, "r1.json"), os.path.join(d, "r2.json")
            with open(r1, "w") as f:
                json.dump([bench_row("ecc83-pp", 20, 20, 0.1)], f)
            phases = [{"phase": "setup", "seconds": 0.5}, {"phase": "negotiate 1", "seconds": 2.0, "expansions": 300,
                                                           "parallel_expansions": 150},
                      {"phase": "repair", "seconds": 1.5, "expansions": 100}]
            with open(r2, "w") as f:
                json.dump([bench_row("ecc83-pp", 20, 20, 4.5, router={"seconds": 4.0, "expansions": 400,
                                                                       "phases": phases},
                                     stages={"export": 1.0, "route": 4.5, "import": 0.5, "drc": 4.0}),
                           bench_row("video", 1, 2, 9.0)], f)
            common = ["--history", hist, "--page", page, "--machine", "m", "--kicad", "10"]
            self.assertEqual(bh.main(["record", r1, "--label", "old", "--commit", "aaaaaaa", "--date", "2026-11-16"]
                                     + common), 0)
            # Make the first record a real schema 1 file, as the ones in bench/history are.
            first = os.path.join(hist, sorted(os.listdir(hist))[0])
            with open(first, encoding="utf-8") as f:
                e = json.load(f)
            e["schema"] = 1
            with open(first, "w", encoding="utf-8") as f:
                json.dump(e, f)
            self.assertEqual(bh.main(["record", r2, "--label", "new", "--commit", "bbbbbbb", "--date", "2026-11-18"]
                                     + common), 0)
            entries = bh.load(hist)
            self.assertEqual([x["schema"] for x in entries], [1, 2])
            with open(page, encoding="utf-8") as f:
                text = f.read()
            self.assertIn("| old | 2026-11-16 | aaaaaaa | 20/20 |", text)
            self.assertIn("Phase profile:", text)
            self.assertIn("| ecc83-pp | 4.0 | 0.5 (0%) | 2.0 (75%) | 0.0 (0%) | 0.0 (0%) | 1.5 (25%) | 0.0 (0%) | "
                          "0.0 (0%) | 50% |", text)
            self.assertIn("| ecc83-pp | 1.00 | 4.50 | 0.50 | 4.00 | 55% |", text)
            # Only the new run has the tables; the old run's section has none, and video (no profile) no row.
            old_section = text[text.index("### old: 2026-11-16"):]
            self.assertNotIn("Phase profile:", old_section)
            self.assertNotIn("| video | 9.0 |", text)
            self.assertEqual(bh.main(["check", "--history", hist, "--page", page]), 0)

    def test_slug(self):
        self.assertEqual(bh.slug("PR #3"), "pr-3")
        self.assertEqual(bh.slug("###"), "run")

    def test_record_report_and_check(self):
        with tempfile.TemporaryDirectory() as d:
            hist, page = os.path.join(d, "history"), os.path.join(d, "page.md")
            r1, r2 = os.path.join(d, "r1.json"), os.path.join(d, "r2.json")
            with open(r1, "w") as f:
                json.dump([bench_row("ecc83-pp", 20, 20, 0.1), bench_row("video", 400, 1458, 600.0, timed_out=True),
                           {"board": "custom", "error": "router exited with 1"}], f)
            with open(r2, "w") as f:
                json.dump([bench_row("ecc83-pp", 20, 20, 0.05, label="kr"),
                           bench_row("video", 1300, 1458, 900.0, label="kr"),
                           {"board": "pic_programmer", "label": "kr", "error": "router exited with 1"},
                           bench_row("pic_programmer", 125, 125, 7.0, label="freerouting"),
                           bench_row("ecc83-pp", 19, 20, 4.0, label="freerouting", new=["clearance|x|y"]),
                           bench_row("video", 1458, 1458, 950.0, label="fast", new=["track_width|%d" % i for i in range(199)]),
                           {"board": "video", "label": "freerouting", "error": "timeout", "route_seconds": 1200}], f)
            common = ["--history", hist, "--page", page, "--machine", "test box", "--kicad", "10.0.8"]
            self.assertEqual(bh.main(["record", r1, "--label", "v0.1", "--commit", "51b8ab0deadbeef",
                                      "--date", "2026-11-16", "--settings", "1 thread"] + common), 0)
            self.assertEqual(bh.main(["record", r2, "--label", "PR #4", "--commit", "abcdef1", "--date", "2026-11-17",
                                      "--rename", "kr=hyperroute", "--notes", "With Freerouting.",
                                      "--version", "freerouting=2.5.0"] + common), 0)
            self.assertEqual(sorted(os.listdir(hist)), ["0001_2026-11-16_v0-1_51b8ab0.json", "0002_2026-11-17_pr-4_abcdef1.json"])
            with open(page, encoding="utf-8") as f:
                text = f.read()
            self.assertIn("| v0.1 | 2026-11-16 | 51b8ab0 | 20/20 |", text)
            self.assertIn("400/1458", text)
            self.assertIn("600.0 (cap)", text)
            self.assertIn("| custom |", text.replace("custom |", "custom |"))  # an extra board gets a column
            self.assertIn("error", text)
            self.assertIn("## Latest comparison with other routers: PR #4 (2026-11-17)", text)
            self.assertIn("| freerouting 2.5.0 | 19/20 ⚠1 |", text)
            self.assertIn("**freerouting** 2.5.0", text)
            self.assertIn("timeout", text)
            self.assertIn("With Freerouting.", text)
            self.assertIn("Settings: 1 thread.", text)
            # per-version tables, newest first, with the change against the version before
            self.assertLess(text.index("### PR #4: 2026-11-17, `abcdef1`"), text.index("### v0.1: 2026-11-16, `51b8ab0`"))
            self.assertIn("**hyperroute** (change against v0.1)", text)
            self.assertIn("| ecc83-pp | 20/20 | 100.0 | = | 0.1 | -0.1 | 2 | 10.0 | 0 |", text)
            self.assertIn("| ecc83-pp | 19/20 | 95.0 |  | 4.0 |  | 2 | 10.0 | 1 (clearance 1) |", text)
            self.assertIn("| video | timeout | | | 1200.0 (timeout) | | | | |", text)
            # a board without a result counts as nothing routed, against the connections others saw
            self.assertIn("| **total** | **144/1603** | 9.0 | | 11.0 | | | | 1 |", text)
            self.assertIn("144/1603 (9.0%), 1 without a result | 11.0 | 1 |", text)
            # the overview counts our failed board too, against the connections freerouting saw
            self.assertIn("| PR #4 | 2026-11-17 | abcdef1 | 20/20 | – | error |", text)
            self.assertIn("| 1320/1603 | 900.0 |", text)
            # kicad-cli lists at most 199 violations of a type: such counts are floors
            self.assertIn("1458/1458 ⚠199+", text)
            self.assertIn("| 950.0 | 199+ |", text)
            self.assertIn("199+ (track_width 199)", text)
            self.assertIn("| **total** | **420/1478** | 28.4 | | 600.1 | | | | 0 |", text)
            self.assertLess(text.index("**hyperroute** (change"), text.index("**freerouting**"))
            with self.assertRaises(SystemExit):
                bh.main(["record", r1, "--label", "x", "--commit", "c", "--version", "bad"] + common)
            self.assertEqual(bh.main(["check", "--history", hist, "--page", page]), 0)
            with open(page, "a", encoding="utf-8") as f:
                f.write("edited by hand\n")
            self.assertEqual(bh.main(["check", "--history", hist, "--page", page]), 1)
            os.remove(page)
            self.assertEqual(bh.main(["check", "--history", hist, "--page", page]), 1)
            with self.assertRaises(SystemExit):
                bh.main(["record", r1, "--label", "x", "--commit", "c", "--rename", "nope"] + common)

    def test_empty_history_renders(self):
        with tempfile.TemporaryDirectory() as d:
            text = bh.render(bh.load(os.path.join(d, "missing")))
            self.assertIn("# Benchmark history", text)
            self.assertNotIn("by version", text)

    def test_machine_and_kicad_probes(self):
        self.assertIn("logical CPUs", bh.machine_description())
        v = bh.kicad_version()
        self.assertTrue(v is None or isinstance(v, str))

    def test_committed_page_is_up_to_date(self):
        """docs/BENCHMARK_HISTORY.md must be regenerated whenever bench/history changes."""
        with open(bh.PAGE, encoding="utf-8", newline="") as f:
            self.assertEqual(f.read(), bh.render(bh.load()),
                             "run: python3 tools/bench_history.py report")


if __name__ == "__main__":
    unittest.main()
