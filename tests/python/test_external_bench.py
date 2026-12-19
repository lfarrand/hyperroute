# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline fixtures for the external suite adapters. No network or router process."""
from collections import Counter
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import external_bench as eb  # noqa: E402


class Scores(unittest.TestCase):
    def test_two_boards(self):
        # A replaces a clearance error. B retains a baseline error but adds none.
        for name, old, new, added, identity_pass in [
                ("A", "clearance|x", "clearance|y", ["clearance|y"], False),
                ("B", "short|x", "short|x", [], True)]:
            with self.subTest(board=name):
                row = {"drc": {"signatures": [new]}, "unrouted_baseline": {"signatures": [old]},
                       "score": {"unconnected": 0}}
                ours = eb.hyperroute_score(row)
                self.assertEqual(ours["new_violations"], added)
                self.assertEqual(ours["pass"], identity_pass)
                koppar = eb.suite_score("koppar", 3, 0, Counter([new.split("|")[0]]),
                                        Counter(clearance=1))
                self.assertEqual(koppar["net_new"], int(name == "B"))
                self.assertEqual(koppar["pass"], name == "A")
                self.assertFalse(eb.suite_score("pcb-corpus", 3, 0, 1)["pass"])
                self.assertFalse(eb.suite_score("pcbworld", {"n": 4}, {"n": 1}, 1)["pass"])

    def test_open_connections_units_and_multiplicity(self):
        k = eb.suite_score("zap25", 3, 1, Counter(short=2), Counter(short=1, clearance=2))
        self.assertEqual(k["added_by_type"], {"short": 1})
        self.assertEqual(k["completion_pct"], 66.67)
        self.assertFalse(k["pass"])
        self.assertEqual(eb.suite_score("pcb-corpus", 3, 1, 0)["routed"], 0.6667)
        self.assertEqual(eb.suite_score("pcb-corpus", 2, 3, 0)["routed"], 0)
        self.assertTrue(eb.suite_score("pcb-corpus", 0, 0, 0)["pass"])
        score = eb.hyperroute_score({"drc": {"signatures": ["x", "x"]},
                                      "unrouted_baseline": {"signatures": ["x"]},
                                      "score": {"unconnected": 0}})
        self.assertEqual(score["new_violations"], ["x"])

    def test_d3_uses_groups_instead_of_ratsnest(self):
        before = {"a": 4, "b": 2}
        result = eb.suite_score("pcbworld", before, {"a": 2, "b": 1}, 0)
        self.assertEqual(result, {"required": 4, "made": 3, "routability": 0.75,
                                  "pass": False, "errors": 0})
        self.assertTrue(eb.suite_score("pcbworld", {"n": 1}, {"n": 1}, 0)["pass"])
        for invalid in ({"a": 4}, {"a": 5, "b": 1}, {"a": 0, "b": 1}):
            with self.assertRaises(ValueError):
                eb.suite_score("pcbworld", before, invalid, 0)

    def test_pad_groups_follow_a_chain_of_tracks(self):
        board = mock.Mock()
        a, b, c, track = [mock.Mock() for _ in range(4)]
        for index, item in enumerate((a, b, c, track)):
            item.GetNetname.return_value = "N"
            item.m_Uuid.AsString.return_value = str(index)
            item.GetClass.return_value = "PCB_TRACK" if item is track else "PAD"
        board.GetPads.return_value = [a, b, c]
        conn = board.GetConnectivity.return_value
        conn.GetConnectedItems.side_effect = lambda pad: [track, b, a] if pad in (a, b) else [c]
        self.assertEqual(eb.pad_groups(board), {"N": 2})


class Adapter(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.addCleanup(eb.rt.set_no_swig, None)
        self.work = Path(tmp.name).resolve()
        self.router = self.work / "hyperroute.exe"
        self.router.write_bytes(b"offline fixture")

    def write(self, name, text):
        path = self.work / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    @unittest.skipUnless(os.environ.get("KR_EXTERNAL_KICAD_PYTHON"), "optional installed KiCad fixture")
    def test_pad_groups_on_existing_arc_and_two_segment_tracks(self):
        python = Path(os.environ["KR_EXTERNAL_KICAD_PYTHON"])
        eb.check_versions(python)
        board = Path(__file__).resolve().parents[1] / "fixtures/arc-pair.kicad_pcb"
        eb.rt.set_no_swig(True)
        stripped, _ = eb.rt.prepare(str(board), str(self.work / "stripped"))
        self.assertEqual(eb.read_groups(python, stripped), {"DP_P": 2, "DP_N": 2})
        self.assertEqual(eb.read_groups(python, board), {"DP_P": 1, "DP_N": 1})

    def test_pinned_fetch_rejects_archive_escape_and_wrong_revision(self):
        pin = eb.SOURCES["koppar"][1]
        for i, (prefix, path) in enumerate([(pin, "boards/manifest.json"), ("other", "file"), (pin, "../out")]):
            buf = io.BytesIO()
            with zipfile.ZipFile(buf, "w") as z:
                z.writestr(f"autorouter-bench-{prefix}/{path}", "test")
            buf.seek(0)
            dest = self.work / str(i)
            dest.mkdir()
            with mock.patch.object(eb.urllib.request, "urlopen", return_value=buf) as fetch:
                if i:
                    with self.assertRaises(ValueError):
                        eb.fetch(dest, "koppar")
                    self.assertFalse((dest / "out").exists())
                else:
                    eb.fetch(dest, "koppar")
                    self.assertEqual((dest / "koppar" / path).read_text(), "test")
                    self.assertIn(pin, fetch.call_args.args[0])

    def test_d3_test_only_and_preparation(self):
        d3 = {k: {"train": ["other"], "test": [f"{i}_{k}{i}" for i in range(n)]}
              for k, n in (("easy", 99), ("medium", 10), ("hard", 10))}
        self.write("world/configs/datasets/d3.json", json.dumps(d3))
        rows = eb.manifest(self.work, "pcbworld")
        self.assertEqual(len(rows), 119)
        self.assertEqual(rows[-1]["id"], "9_hard9")
        self.write("pcbench/PCBs/easy0/processed.kicad_pcb", "board")
        guide = self.write("world/tools/datagen/pcbench_prep/make_guide.py",
                           "helper = Path('/tmp/_make_guide_refill_helper.py')")
        with mock.patch.object(eb, "command") as cmd:
            eb.prepare(self.work, "pcbworld", rows[:1], self.router)
            self.assertEqual(cmd.call_count, 4)
            self.assertIn("--no-index", cmd.call_args_list[0].args[0])
            self.assertIn("_guide_v3", cmd.call_args.args[0])
            self.assertNotIn("/tmp/", guide.read_text())
            self.assertTrue((self.work / "selected/easy0/processed.kicad_pcb").exists())
        self.write("guides/easy0/processed_v9_guide_v3.kicad_pcb", "guide")
        self.write("guides/easy0/processed_v9_guide_v3.kicad_pro", "rules")
        board = eb.stage(self.work, "pcbworld", "0_easy0", self.work / "in")
        self.assertEqual(board.read_text(), "guide")
        row = {"timed_out": False, "router_exit": 0, "score": {"unconnected": 0},
               "drc": {"signatures": [], "violations": 0}, "unrouted_baseline": {"signatures": []}}
        with mock.patch.object(eb, "read_groups", side_effect=[{"a": 3}, {"a": 1}]), \
                mock.patch.object(eb.rt, "run", return_value=row):
            result = eb.one(self.work, "pcbworld", "0_easy0", self.work / "out", self.router, self.router, 90)
        self.assertTrue(result["suite_score"]["pass"])
        self.assertEqual(result["suite_score"]["made"], 2)
        d3["easy"]["test"].pop()
        self.write("world/configs/datasets/d3.json", json.dumps(d3))
        with self.assertRaises(ValueError):
            eb.manifest(self.work, "pcbworld")

    def test_koppar_manifests_rules_and_reference(self):
        for suite, suffix, count in (("koppar", "", 8), ("zap25", "-zap25", 25)):
            boards = [{"name": str(i), "home": "upstream", "licence": "MIT"} for i in range(count)]
            self.write(f"koppar/boards/manifest{suffix}.json", json.dumps({"boards": boards}))
            rows = eb.manifest(self.work, suite)
            self.assertEqual(len(rows), count)
            with mock.patch.object(eb, "command") as cmd:
                eb.prepare(self.work, suite, rows, self.router)
                self.assertEqual(cmd.call_args.kwargs["env"]["BOARD_SET"], suffix.lstrip("-"))
        self.write("boards/0/circuit.reference.kicad_pcb", "source")
        self.write("boards/0/circuit.kicad_pro", "rules")
        errors = [{"severity": "error", "type": "short"}, {"severity": "warning", "type": "other"},
                  {"severity": "error", "type": "excluded", "excluded": True}]
        path = self.write("errors.json", json.dumps({"violations": errors}))
        row = {"router_exit": 0, "timed_out": False, "score": {"unconnected": 0},
               "drc": {"report": str(path), "signatures": ["short|a"]},
               "unrouted_baseline": {"signatures": []}}
        with mock.patch.object(eb.rt, "run", return_value=row) as route, \
                mock.patch.object(eb.rt, "drc", return_value={"report": str(path)}), \
                mock.patch.object(eb, "command") as measure:
            measure.return_value.stdout = '__RESULT__{"unconnected": 0}'
            result = eb.one(self.work, "koppar", "0", self.work / "in", self.router, self.router, 1200)
            self.assertFalse(route.call_args.kwargs["keep_pours"])
            self.assertEqual(result["suite_score"]["errors"], 1)
            self.assertTrue(result["suite_score"]["pass"])
            self.assertFalse(result["hyperroute"]["pass"])

    def test_corpus_replay_preserves_failed_rows_and_project(self):
        work = self.work / "new"
        rows = [{"id": str(i), "repo": "example/repo", "commit": "abc", "path": "board",
                 "licence": "MIT", "ref_drv": i} for i in range(3)]

        def fetch(dest, key):
            self.assertEqual(key, "corpus")
            self.write("new/corpus/manifest.json", json.dumps(rows))
            for i in range(2):
                folder = f"new/corpus/boards/{i}/"
                self.write(folder + "unrouted.kicad_pcb", "unfilled")
                self.write(folder + "board.kicad_pro", "project")
                self.write(folder + "board.kicad_dru", "custom")

        ok = {"router_exit": 2, "timed_out": False, "score": {"unconnected": 1},
              "drc": {"unconnected": 1, "violations": 0, "signatures": []},
              "unrouted_baseline": {"signatures": []}}
        timeout = {"router_exit": None, "timed_out": True, "error": "timeout"}
        with mock.patch.dict(eb.SETS, {"pcb-corpus": (3, 600, ("corpus",))}), \
                mock.patch.object(eb, "fetch", side_effect=fetch), \
                mock.patch.object(eb.rt, "run_hidden") as hidden, \
                mock.patch.object(eb.rt, "drc", return_value={"unconnected": 4}) as drc, \
                mock.patch.object(eb.rt, "run", side_effect=[ok, timeout]) as route:
            hidden.return_value.stdout = "10.0.9\n"
            args = ["pcb-corpus", "--scratch", str(work), "--router", str(self.router)]
            self.assertEqual(eb.main(args), 1)
            self.assertFalse(drc.call_args.kwargs["refill"])
            self.assertEqual(route.call_args.kwargs, {"keep_pours": True, "route_timeout": 600, "refill": True})
            self.assertEqual(route.call_args.args[3], [])
            self.assertTrue(eb.rt.use_no_swig())
        report = eb.load(work / "results.json")
        self.assertEqual(report["replay_argv"][2:], args)
        self.assertEqual(report["totals"], {"unscored": 2, "attempts": 3, "suite_pass": 0, "identity_pass": 0})
        self.assertEqual(report["rows"][0]["suite_score"]["routed"], 0.75)
        self.assertEqual(report["rows"][1]["error"], "timeout")
        self.assertIn("FileNotFoundError", report["rows"][2]["error"])
        self.assertEqual((work / "0/board.kicad_dru").read_text(), "custom")
        self.assertEqual((work / "0/board.kicad_pro").read_text(), "project")

    def test_refuse_unsafe_runs_before_download(self):
        with mock.patch.object(eb, "fetch") as fetch, contextlib.redirect_stderr(io.StringIO()):
            for suite, work, extra in [("pcb-corpus", eb.ROOT / "unsafe", []),
                                       ("pcb-corpus", self.work, []), ("koppar", self.work / "new", []),
                                       ("zap25", self.work / "new", ["--cap", "2"]),
                                       ("pcbworld", self.work / "new", [])]:
                with self.assertRaises(SystemExit):
                    eb.main([suite, "--router", str(self.router), "--scratch", str(work), *extra])
            fetch.assert_not_called()
        with mock.patch.object(eb, "command") as check:
            check.return_value.stdout = "9.0.8"
            with self.assertRaises(ValueError):
                eb.check_versions(self.router)


if __name__ == "__main__":
    unittest.main()
