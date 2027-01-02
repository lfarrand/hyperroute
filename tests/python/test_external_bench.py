# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline fixtures for the external suite adapters. No network or router process."""
from collections import Counter
import contextlib
import hashlib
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
                       "score": {"connections": 3, "unconnected": 0}}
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
        self.assertEqual(eb.suite_score("koppar", 0, 2, Counter(), Counter())["completion_pct"], 0.0)
        self.assertEqual(eb.suite_score("koppar", 2, 3, Counter(), Counter())["completion_pct"], 0.0)
        self.assertEqual(eb.suite_score("pcb-corpus", 3, 1, 0)["routed"], 0.6667)
        self.assertEqual(eb.suite_score("pcb-corpus", 2, 3, 0)["routed"], 0)
        self.assertEqual(eb.suite_score("pcb-corpus", 0, 2, 0)["routed"], 0.0)
        self.assertTrue(eb.suite_score("pcb-corpus", 0, 0, 0)["pass"])
        score = eb.hyperroute_score({"drc": {"signatures": ["x", "x"]},
                                      "unrouted_baseline": {"signatures": ["x"]},
                                      "score": {"connections": 3, "unconnected": 0}})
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
        with self.assertRaises(ValueError):
            eb.suite_score("pcbworld", {"n": 2}, {"n": 1}, -1)
        with self.assertRaises(ValueError):
            eb.suite_score("pcb-corpus", -1, 0, 0)
        with self.assertRaises(ValueError):
            eb.suite_score("pcb-corpus", 1, 0, -1)
        with self.assertRaises(ValueError):
            eb.suite_score("koppar", 1, 0, Counter(), None)

    def test_truncated_drc_and_disqualified_runs_cannot_pass(self):
        clearance_cap = eb.rt.drc_limit("clearance")
        capped = Counter(clearance=clearance_cap)
        koppar = eb.suite_score("koppar", 4, 0, capped, capped)
        self.assertEqual(koppar["net_new"], 0)
        self.assertFalse(koppar["pass"])
        self.assertEqual(koppar["drc_truncated"], ["clearance"])
        # One below clearance cap (498) is not truncated, while track_width caps at 199.
        below_clr = Counter(clearance=clearance_cap - 1)
        self.assertTrue(eb.suite_score("koppar", 4, 0, below_clr, below_clr)["pass"])
        capped_w = Counter(track_width=eb.rt.drc_limit("track_width"))
        self.assertFalse(eb.suite_score("koppar", 4, 0, capped_w, capped_w)["pass"])

        corpus = eb.suite_score("pcb-corpus", 4, 0, 0, truncated=True)
        self.assertFalse(corpus["pass"])
        self.assertTrue(corpus["drc_truncated"])

        d3 = eb.suite_score("pcbworld", {"n": 2}, {"n": 1}, 0, truncated=True)
        self.assertFalse(d3["pass"])
        self.assertTrue(d3["drc_truncated"])

        trunc_row = {
            "drc": {"signatures": [], "violation_types": {"clearance": clearance_cap}},
            "unrouted_baseline": {"signatures": []},
            "score": {"connections": 3, "unconnected": 0},
        }
        hr = eb.hyperroute_score(trunc_row)
        self.assertFalse(hr["pass"])
        self.assertEqual(hr["drc_truncated"], ["clearance"])

        timed_out = eb.hyperroute_score({
            "drc": {"signatures": []},
            "unrouted_baseline": {"signatures": []},
            "score": {"connections": 3, "unconnected": 0},
            "timed_out": True,
            "router_exit": None,
        })
        self.assertFalse(timed_out["pass"])
        self.assertEqual(timed_out["disqualified"], "timeout")

        bad_exit = eb.hyperroute_score({
            "drc": {"signatures": []},
            "unrouted_baseline": {"signatures": []},
            "score": {"connections": 3, "unconnected": 0},
            "timed_out": False,
            "router_exit": 3,
        })
        self.assertFalse(bad_exit["pass"])
        self.assertEqual(bad_exit["disqualified"], "router_exit_3")

    def test_a_board_without_a_connection_on_the_board_cannot_pass(self):
        # All pads are outside the outline that HyperRoute reads: 0 of 0 connections, 5 not counted.
        empty = eb.hyperroute_score({
            "drc": {"signatures": []},
            "unrouted_baseline": {"signatures": []},
            "score": {"connections": 0, "unconnected": 0, "off_board": 5},
            "router_exit": 0,
        })
        self.assertFalse(empty["pass"])
        self.assertEqual(empty["disqualified"], "no_connection_on_board")
        whole = {"connections": 3, "unconnected": 0, "pass": True}
        part = {"connections": 3, "unconnected": 1, "pass": False}
        totals = eb.run_totals([{"hyperroute": h} for h in (empty, whole, part)] + [{"error": "x"}], 4)
        self.assertEqual(totals["no_connection_on_board"], 1)
        self.assertEqual(totals["not_complete"], 3)
        self.assertEqual(totals["identity_pass"], 1)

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


class PCBenchRecord(unittest.TestCase):
    folder = eb.ROOT / "bench/sweeps/2026-12-26_item289-pcbench"

    def test_new_errors_include_timeout_sessions_with_a_measurement(self):
        rows = eb.load(self.folder / "pcbench.json")["rows"]
        report = (self.folder / "README.md").read_text(encoding="utf-8")
        self.assertEqual(len(rows), 1182)
        for key, router in (("hr", "HyperRoute"), ("fr", "Freerouting")):
            results = [row[key] for row in rows]
            self.assertEqual(sum(r["status"] == "sealed" for r in results), 8)
            measured = [r for r in results if "new" in r]
            scored = [r for r in measured if r["status"] == "scored"]
            expired = [r for r in measured if r["status"] == "timeout"]
            self.assertEqual(len(scored) + len(expired), len(measured))
            self.assertFalse(any(r["pass"] for r in results if r["status"] != "scored"))
            fractions = [f"{sum(r['new'] > 0 for r in group)}/{len(group):,}"
                         for group in (scored, expired, measured)]
            self.assertIn(f"| {router} | " + " | ".join(fractions) + " |", report)

    def test_replay_runs_one_board_at_a_time(self):
        report = (self.folder / "README.md").read_text(encoding="utf-8")
        commands = [line for line in report.splitlines() if "tools/external_bench.py pcbench" in line]
        self.assertEqual(len(commands), 2)
        for command in commands:
            args = command.split()
            self.assertEqual(args[args.index("--jobs") + 1], "1")
        self.assertNotIn("ProcessPoolExecutor", report)


class Adapter(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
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
        stripped, _ = eb.rt.prepare(str(board), str(self.work / "stripped"), reader=eb.READER)
        self.assertEqual(eb.read_groups(python, stripped), {"DP_P": 2, "DP_N": 2})
        self.assertEqual(eb.read_groups(python, board), {"DP_P": 1, "DP_N": 1})

    def test_ubuntu_pcbnew_build_keeps_the_package_revision(self):
        build = "10.0.9-10.0.9~ubuntu24.04.1"
        with mock.patch.object(eb, "command") as check:
            for version in (build, "10.0.9-rc1", "10.0.90", "10.0.9-10.0.8~ubuntu24.04.1"):
                check.side_effect = [mock.Mock(stdout=v) for v in ("10.0.9", version)]
                if version == build:
                    self.assertEqual(eb.check_versions(self.router), {"kicad-cli": "10.0.9", "pcbnew": build})
                else:
                    with self.assertRaises(ValueError):
                        eb.check_versions(self.router)
            check.side_effect = [mock.Mock(stdout=build)]
            with self.assertRaises(ValueError):
                eb.check_versions(None)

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
        row = {"timed_out": False, "router_exit": 0, "score": {"connections": 3, "unconnected": 0}, "gap_counts": {},
               "drc": {"signatures": [], "violations": 0}, "unrouted_baseline": {"signatures": []}}
        with mock.patch.object(eb, "read_groups", side_effect=[{"a": 3}, {"a": 1}]), \
                mock.patch.object(eb.rt, "run", return_value=row):
            result = eb.one(self.work, "pcbworld", "0_easy0", self.work / "out", self.router, self.router, 90)
        self.assertTrue(result["suite_score"]["pass"])
        self.assertEqual(result["suite_score"]["made"], 2)
        self.assertEqual(result["gap_counts"], {})
        d3["easy"]["test"].pop()
        self.write("world/configs/datasets/d3.json", json.dumps(d3))
        with self.assertRaises(ValueError):
            eb.manifest(self.work, "pcbworld")

    def test_d3_rejected_board_keeps_the_preparation_error_in_the_denominator(self):
        failed = {"name": "sample", "status": "failed",
                  "violations": [{"type": "npth_inside_courtyard"}] * 2}
        self.write("guides/_failures.json", json.dumps([failed]))
        report = {"suite": "pcbworld", "expected": 1, "cap_seconds": 1200}
        with mock.patch.object(eb.rt, "run") as route:
            code = eb.run_set(report, self.work, [{"id": "0001_sample"}], self.router,
                              self.router, dev_boards=[])
            route.assert_not_called()
        self.assertEqual(code, 1)
        self.assertEqual(report["rows"][0]["error"],
                         "ValueError: PCBWorld preparation failed for 0001_sample (npth_inside_courtyard=2)")
        for key in ("attempts", "unscored", "unique_boards"):
            self.assertEqual(report["totals"][key], 1)
        for key in ("suite_pass", "identity_pass"):
            self.assertEqual(report["totals"][key], 0)

        with self.assertRaisesRegex(FileNotFoundError, "Missing PCBWorld guide for 0002_other"):
            eb.stage(self.work, "pcbworld", "0002_other", self.work / "missing")

    def test_a_held_out_board_is_refused_and_stays_in_the_count(self):
        d3 = {k: {"train": [], "test": [f"{i}_{k}{i}" for i in range(n)]}
              for k, n in (("easy", 99), ("medium", 10), ("hard", 10))}
        d3["easy"]["test"][1] = "0057_tepmachcha_tepmachcha"
        self.write("world/configs/datasets/d3.json", json.dumps(d3))
        rows = eb.manifest(self.work, "pcbworld")
        self.assertEqual([r["sealed"] for r in rows if "sealed" in r], ["tepmachcha"])
        self.assertEqual(eb.sealed_board("festlv/mavbridge@abc/board.kicad_pcb"), "mavbridge")
        self.assertEqual(eb.sealed_board("https://github.com/devnithw/stm32-devboard"), "stm32_board")
        self.assertIsNone(eb.sealed_board("festlv/other@abc/board.kicad_pcb"))

        self.write("pcbench/PCBs/easy0/processed.kicad_pcb", "board")
        self.write("world/tools/datagen/pcbench_prep/make_guide.py",
                   "helper = Path('/tmp/_make_guide_refill_helper.py')")
        with mock.patch.object(eb, "command"):
            eb.prepare(self.work, "pcbworld", rows[:2], self.router)
        self.assertEqual([p.name for p in (self.work / "selected").iterdir()], ["easy0"])

        report = {"suite": "pcbworld", "expected": 1, "cap_seconds": 1200}
        with mock.patch.object(eb.rt, "run") as route, contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(eb.run_set(report, self.work, rows[1:2], self.router, self.router, dev_boards=[]), 1)
            route.assert_not_called()
        self.assertIn("held-out board", report["rows"][0]["error"])
        for key in ("refused_sealed", "unscored", "unique_boards", "not_complete"):
            self.assertEqual(report["totals"][key], 1)

    def test_manifest_rejects_case_collisions_and_duplicate_d3_stems(self):
        boards = [{"name": f"board{i}", "home": "https://example.com/b", "licence": "MIT"} for i in range(8)]
        boards[1]["name"] = "Board0"
        self.write("koppar/boards/manifest.json", json.dumps({"boards": boards}))
        with self.assertRaisesRegex(ValueError, "Duplicate or case-colliding"):
            eb.manifest(self.work, "koppar")

        boards[1]["name"] = "bad."
        self.write("koppar/boards/manifest.json", json.dumps({"boards": boards}))
        with self.assertRaisesRegex(ValueError, "Invalid board name"):
            eb.manifest(self.work, "koppar")

        self.write("koppar/boards/manifest.json", json.dumps({"boards": boards[:-1]}))
        with self.assertRaisesRegex(ValueError, "Missing or extra"):
            eb.manifest(self.work, "koppar")

        d3 = {k: {"train": [], "test": [f"{i}_{k}{i}" for i in range(n)]}
              for k, n in (("easy", 99), ("medium", 10), ("hard", 10))}
        d3["medium"]["test"][0] = "99_EASY0"
        self.write("world/configs/datasets/d3.json", json.dumps(d3))
        with self.assertRaisesRegex(ValueError, "Duplicate PCBWorld design"):
            eb.manifest(self.work, "pcbworld")

        d3["medium"]["test"][0] = "nounderscore"
        self.write("world/configs/datasets/d3.json", json.dumps(d3))
        with self.assertRaisesRegex(ValueError, "Invalid PCBWorld board name"):
            eb.manifest(self.work, "pcbworld")

        d3["medium"]["test"][0] = "0_.."
        self.write("world/configs/datasets/d3.json", json.dumps(d3))
        with self.assertRaisesRegex(ValueError, "Invalid PCBWorld board name"):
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
        row = {"router_exit": 0, "timed_out": False, "score": {"connections": 3, "unconnected": 0},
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

        bad_path = self.write("bad.json", json.dumps({"violations": "not-a-list"}))
        with self.assertRaises(ValueError):
            eb.errors({"report": str(bad_path)})

    def test_koppar_truncated_reference_and_timeout_disqualification(self):
        self.write("boards/0/circuit.reference.kicad_pcb", "source-0")
        self.write("boards/0/circuit.kicad_pro", "rules")
        clearance_cap = eb.rt.drc_limit("clearance")
        many = [{"severity": "error", "type": "clearance"} for _ in range(clearance_cap)]
        path = self.write("capped.json", json.dumps({"violations": many}))
        row = {"router_exit": 0, "timed_out": False, "score": {"connections": 3, "unconnected": 0},
               "drc": {"report": str(path), "signatures": [f"clearance|{i}" for i in range(clearance_cap)],
                       "violation_types": {"clearance": clearance_cap}},
               "unrouted_baseline": {"signatures": [], "violation_types": {"short": eb.DRC_TYPE_CAP}}}
        with mock.patch.object(eb.rt, "run", return_value=row), \
                mock.patch.object(eb.rt, "drc", return_value={"report": str(path)}), \
                mock.patch.object(eb, "command") as measure:
            measure.return_value.stdout = '__RESULT__{"unconnected": 0}'
            result = eb.one(self.work, "koppar", "0", self.work / "trunc", self.router, self.router, 1200)
        self.assertFalse(result["suite_score"]["pass"])
        self.assertFalse(result["hyperroute"]["pass"])
        self.assertEqual(result["drc_truncated"]["routed"], ["clearance"])
        self.assertEqual(result["drc_truncated"]["unrouted_baseline"], ["short"])
        self.assertEqual(result["drc_truncated"]["reference"], ["clearance"])

        clean_path = self.write("clean.json", json.dumps({"violations": []}))
        timed_out_row = {"router_exit": None, "timed_out": True, "score": {"connections": 3, "unconnected": 0},
                         "drc": {"report": str(clean_path), "signatures": [], "violation_types": {}},
                         "unrouted_baseline": {"signatures": [], "violation_types": {}}}
        with mock.patch.object(eb.rt, "run", return_value=timed_out_row), \
                mock.patch.object(eb.rt, "drc", return_value={"report": str(clean_path)}), \
                mock.patch.object(eb, "command") as measure:
            measure.return_value.stdout = '__RESULT__{"unconnected": 0}'
            timed = eb.one(self.work, "koppar", "0", self.work / "timed", self.router, self.router, 1200)
        self.assertFalse(timed["suite_score"]["pass"])
        self.assertEqual(timed["suite_score"]["disqualified"], "timeout")
        self.assertFalse(timed["hyperroute"]["pass"])

        exit3_row = {**timed_out_row, "timed_out": False, "router_exit": 3}
        with mock.patch.object(eb.rt, "run", return_value=exit3_row), \
                mock.patch.object(eb.rt, "drc", return_value={"report": str(clean_path)}), \
                mock.patch.object(eb, "command") as measure:
            measure.return_value.stdout = '__RESULT__{"unconnected": 0}'
            exited = eb.one(self.work, "koppar", "0", self.work / "exit3", self.router, self.router, 1200)
        self.assertFalse(exited["suite_score"]["pass"])
        self.assertEqual(exited["suite_score"]["disqualified"], "router_exit_3")
        self.assertFalse(exited["hyperroute"]["pass"])

    def test_dev_board_identities_and_overlap_matching(self):
        demo_pcb = self.write("demos/video.kicad_pcb", "(kicad_pcb video-demo)")
        devs = eb.load_dev_boards(demo_paths=[demo_pcb])
        self.assertEqual(len(devs), 29)
        self.assertEqual(sum(d["suite"] == "demo" for d in devs), 8)
        self.assertEqual(sum(d["suite"] == "krt" for d in devs), 21)

        krt_watchy = next(d for d in devs if d["board"] == "watchy")
        video_hash = hashlib.sha256(b"(kicad_pcb video-demo)").hexdigest()

        by_hash = eb.find_dev_overlaps(
            {"id": "renamed_board", "source": "https://example.com/unknown"},
            devs,
            board_hashes=(krt_watchy["sha256"],),
        )
        self.assertEqual(by_hash, [{"board": "watchy", "suite": "krt", "matched_by": ["sha256"]}])

        by_demo_hash = eb.find_dev_overlaps(
            {"id": "mystery", "source": "https://example.com/unknown"},
            devs,
            board_hashes=(video_hash,),
        )
        self.assertEqual(by_demo_hash, [{"board": "video", "suite": "demo", "matched_by": ["sha256"]}])

        by_repo = eb.find_dev_overlaps(
            {"id": "custom_glasgow", "source": "GlasgowEmbedded/glasgow@deadbeef/hardware/g.kicad_pcb"},
            devs,
        )
        self.assertEqual(by_repo, [{"board": "glasgow_revC", "suite": "krt", "matched_by": ["source_repo"]}])

        by_url = eb.find_dev_overlaps(
            {"id": "tigard", "source": "https://github.com/tigard-tools/tigard.git"},
            devs,
        )
        self.assertEqual(by_url, [{"board": "tigard", "suite": "krt", "matched_by": ["board_name", "source_repo"]}])

        by_d3 = eb.find_dev_overlaps(
            {"id": "12_pic_programmer", "split": "easy", "source": "PCBench/PCBs/pic_programmer"},
            devs,
        )
        self.assertEqual(by_d3, [{"board": "pic_programmer", "suite": "demo", "matched_by": ["board_name"]}])

        by_path = eb.find_dev_overlaps(
            {"id": "ext_77", "source": "someone/repo@abc/boards/StickHub.kicad_pcb"},
            devs,
        )
        self.assertEqual(by_path, [{"board": "StickHub", "suite": "demo", "matched_by": ["board_name"]}])

        none = eb.find_dev_overlaps(
            {"id": "novel_sensor_v2", "source": "example/novel-sensor@123/sensor.kicad_pcb"},
            devs,
        )
        self.assertEqual(none, [])

    def test_duplicate_content_stripped_and_overlap_do_not_distort_totals(self):
        work = self.work / "dedup"
        work.mkdir()
        # Four boards:
        # 0: novel_a (passes)
        # 1: novel_a_copy (exact byte-identical input to 0, passes -> must NOT inflate unique pass count)
        # 2: novel_a_routed_variant (different source PCB bytes, same stripped board + same rules -> exact duplicate)
        # 3: glasgow_ext (overlaps KRT glasgow_revC by repo, same board bytes as 0? no, distinct board, passes)
        # 4: novel_a_other_rules (same board PCB bytes as 0, different .kicad_pro -> distinct task, same_board_as)
        manifest_rows = [
            {"id": "novel_a", "source": "acme/a@1/a.kicad_pcb", "licence": "MIT", "clean_reference": True},
            {"id": "novel_a_copy", "source": "acme/b@2/b.kicad_pcb", "licence": "MIT", "clean_reference": True},
            {"id": "novel_a_variant", "source": "acme/c@3/c.kicad_pcb", "licence": "MIT", "clean_reference": True},
            {"id": "glasgow_ext", "source": "GlasgowEmbedded/glasgow@4/g.kicad_pcb", "licence": "0BSD", "clean_reference": True},
            {"id": "novel_a_rules", "source": "acme/a@1/a.kicad_pcb", "licence": "MIT", "clean_reference": True},
            {"id": "novel_a_stripped_rules", "source": "acme/d@5/d.kicad_pcb", "licence": "MIT", "clean_reference": True},
        ]
        specs = [
            ("novel_a", "pcb-A", "pro-1", "stripped-A", "ref-A"),
            ("novel_a_copy", "pcb-A", "pro-1", "stripped-A", "ref-A"),
            ("novel_a_variant", "pcb-A-pre", "pro-1", "stripped-A", "ref-A-pre"),
            ("glasgow_ext", "pcb-G", "pro-G", "stripped-G", "ref-G"),
            ("novel_a_rules", "pcb-A", "pro-2", "stripped-A", "ref-A"),
            ("novel_a_stripped_rules", "pcb-A-other", "pro-3", "stripped-A", "ref-A-other"),
        ]
        for board_id, pcb, pro, _stripped, ref in specs:
            folder = f"dedup/corpus/boards/{board_id}/"
            self.write(folder + "unrouted.kicad_pcb", pcb)
            self.write(folder + "board.kicad_pcb", ref)
            self.write(folder + "board.kicad_pro", pro)

        none_open = self.write("none_open.json", json.dumps({"unconnected_items": []}))
        four_open = self.write("four_open.json", json.dumps({"unconnected_items": [{}] * 4}))
        stripped_by_idx = {str(i): spec[3] for i, spec in enumerate(specs)}

        def fake_run(board_path, outdir, router, args, **kwargs):
            idx = Path(board_path).parent.name
            out = Path(outdir)
            out.mkdir(parents=True, exist_ok=True)
            (out / "board.kicad_pcb").write_text(stripped_by_idx[idx], encoding="utf-8")
            return {
                "router_exit": 0, "timed_out": False, "score": {"connections": 3, "unconnected": 0},
                "drc": {"report": str(none_open), "violations": 0, "signatures": [], "violation_types": {}},
                "unrouted_baseline": {"signatures": [], "violation_types": {}},
            }

        report = {"suite": "pcb-corpus", "expected": 6, "cap_seconds": 600}
        devs = eb.load_dev_boards(demo_paths=())
        with mock.patch.object(eb.rt, "run", side_effect=fake_run), \
                mock.patch.object(eb.rt, "drc", return_value={"report": str(four_open), "violation_types": {}}):
            code = eb.run_set(report, work, manifest_rows, self.router, None, dev_boards=devs)
        self.assertEqual(code, 0)
        self.assertTrue((work / "results.json").is_file())
        self.assertFalse((work / "partial.json").exists())
        saved = eb.load(work / "results.json")
        self.assertEqual(saved["status"], "complete")
        self.assertEqual(saved["rows"][1]["duplicate_of"], "novel_a")
        self.assertEqual(saved["rows"][1]["duplicate_reason"], "identical_input")
        self.assertEqual(saved["rows"][2]["duplicate_of"], "novel_a")
        self.assertEqual(saved["rows"][2]["duplicate_reason"], "identical_stripped_input")
        self.assertEqual(saved["rows"][4]["same_board_as"], "novel_a")
        self.assertEqual(saved["rows"][4]["same_source_as"], "novel_a")
        self.assertEqual(saved["rows"][5]["same_board_as"], "novel_a")
        self.assertEqual(saved["rows"][3]["dev_overlap"][0]["board"], "glasgow_revC")
        self.assertEqual(saved["totals"], {
            "expected": 6,
            "attempts": 6,
            "missing_expected": 0,
            "unique_boards": 4,
            "duplicate_boards": 2,
            "dev_overlap_boards": 1,
            "disjoint_unique_boards": 3,
            "unscored": 0,
            "refused_sealed": 0,
            "truncated_drc": 0,
            "timed_out": 0,
            "no_connection_on_board": 0,
            "not_complete": 0,
            "suite_pass": 4,
            "identity_pass": 4,
            "disjoint_suite_pass": 3,
            "disjoint_identity_pass": 3,
            "raw_suite_pass": 6,
            "raw_identity_pass": 6,
        })
        self.assertEqual(len(saved["identities"]["exact_duplicates"]), 2)
        self.assertEqual(len(saved["identities"]["same_board_different_rules"]), 2)
        self.assertEqual(len(saved["identities"]["same_source"]), 1)
        self.assertEqual(len(saved["identities"]["dev_overlaps"]), 1)

        # Refusing to overwrite results.json on replay into the same directory.
        with self.assertRaises(FileExistsError):
            eb.run_set({"suite": "pcb-corpus", "expected": 6, "cap_seconds": 600},
                       work, manifest_rows, self.router, None, dev_boards=devs)

    def test_truncated_run_and_existing_artifact_dir_refusal(self):
        work = self.work / "partial_run"
        work.mkdir()
        self.write("partial_run/corpus/boards/b0/unrouted.kicad_pcb", "pcb-0")
        self.write("partial_run/corpus/boards/b0/board.kicad_pro", "pro-0")
        rows = [{"id": "b0", "source": "acme/b0@1/b0.kicad_pcb", "licence": "MIT", "clean_reference": True}]
        report = {"suite": "pcb-corpus", "expected": 3, "cap_seconds": 600}
        with mock.patch.object(eb.rt, "run", side_effect=RuntimeError("crash")):
            code = eb.run_set(report, work, rows, self.router, None, dev_boards=[])
        self.assertEqual(code, 1)
        self.assertFalse((work / "results.json").exists())
        partial = eb.load(work / "partial.json")
        self.assertEqual(partial["status"], "partial")
        self.assertEqual(partial["totals"]["missing_expected"], 2)
        self.assertEqual(partial["totals"]["unscored"], 1)
        # Input hashes are preserved even when rt.run raises after staging.
        self.assertIn("board_sha256", partial["rows"][0])
        self.assertIn("RuntimeError: crash", partial["rows"][0]["error"])

        # Refusing to overwrite an existing per-board artifact directory.
        with self.assertRaises(FileExistsError):
            eb.run_set({"suite": "pcb-corpus", "expected": 1, "cap_seconds": 600},
                       work, rows, self.router, None, dev_boards=[])

    def test_a_run_in_parts_keeps_each_row_and_repeats_only_a_stopped_board(self):
        work = self.work / "parts"
        rows = [{"id": f"b{i}", "repo": "acme/b", "commit": "1", "path": f"b{i}", "licence": "MIT",
                 "ref_drv": 0} for i in range(3)]

        def fetch(dest, key):
            self.write("parts/corpus/manifest.json", json.dumps(rows))

        def run(calls, clock, *extra):
            def one(work, suite, name, folder, router, python, cap, threads):
                folder.mkdir()
                calls.append(name)
                if name == "b1":
                    raise KeyError("a fault of one board")
                return {"hyperroute": {"pass": True, "connections": 3, "unconnected": 0}, "suite_score": {"pass": True}}
            with mock.patch.dict(eb.SETS, {"pcb-corpus": (3, 600, ("corpus",))}), \
                    mock.patch.object(eb, "fetch", side_effect=fetch) as get, \
                    mock.patch.object(eb, "check_versions", return_value={"kicad-cli": "10.0.9"}), \
                    mock.patch.object(eb.time, "monotonic", side_effect=clock), \
                    mock.patch.object(eb, "one", side_effect=one), contextlib.redirect_stdout(io.StringIO()):
                code = eb.main(["pcb-corpus", "--scratch", str(work), "--router", str(self.router), *extra])
            return code, get.call_count

        calls = []
        self.assertEqual(run(calls, [], "--prepare-only"), (0, 1))
        self.assertEqual(calls, [])
        # The first part ends after two boards. The third board starts in the next part.
        self.assertEqual(run(calls, [0, 1, 2, 61], "--resume", "--part-minutes", "1"), (1, 0))
        self.assertEqual(calls, ["b0", "b1"])
        self.assertFalse((work / "results.json").exists())
        self.assertEqual(eb.load(work / "partial.json")["totals"]["missing_expected"], 1)
        (work / "0/row.json").unlink()  # as after a stop in the middle of a board
        (work / "0/log").write_text("first")
        self.assertEqual(run(calls, [], "--resume"), (1, 0))
        self.assertEqual(calls, ["b0", "b1", "b0", "b2"])
        self.assertEqual((work / "0.stopped-1/log").read_text(), "first")
        report = eb.load(work / "results.json")
        self.assertEqual([r["id"] for r in report["rows"]], ["b0", "b1", "b2"])
        self.assertIn("KeyError", report["rows"][1]["error"])
        self.assertEqual((report["totals"]["unscored"], report["totals"]["raw_identity_pass"]), (1, 2))
        self.assertEqual(report["rows"][0]["threads"], 16)

        (work / "results.json").unlink()
        self.router.write_bytes(b"another router")
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()) as err:
            run(calls, [], "--resume")
        self.assertIn("router_sha256", err.getvalue())
        with self.assertRaisesRegex(ValueError, "holds b0"):
            eb.saved_rows(work, [{"id": "other"}], True)

    def test_parallel_boards_give_the_rows_in_manifest_order(self):
        work = self.work / "parallel"
        work.mkdir()
        rows = [{"id": f"b{i}", "source": f"acme/b{i}@1/b.kicad_pcb"} for i in range(3)]
        report = {"suite": "pcb-corpus", "expected": 3, "cap_seconds": 600}
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(eb.run_set(report, work, rows, self.router, None, dev_boards=[], jobs=2), 1)
        saved = eb.load(work / "results.json")["rows"]
        self.assertEqual([r["id"] for r in saved], ["b0", "b1", "b2"])
        self.assertTrue(all("FileNotFoundError" in r["error"] for r in saved))

    def test_the_tool_and_the_suite_scripts_run_isolated(self):
        out = eb.command([sys.executable, "-I", eb.__file__, "--help"], capture_output=True, text=True).stdout
        self.assertIn("--part-minutes", out)
        self.write("suite/helper.py", "VALUE = 7")
        self.write("suite/json.py", "raise SystemExit('the suite replaced a standard module')")
        script = self.write("suite/run.py", "import json, sys, helper; print(json.dumps([helper.VALUE, *sys.argv[1:]]))")
        out = eb.command(eb.suite_script(script, "--workers", 2), cwd=self.work / "suite",
                         capture_output=True, text=True).stdout
        self.assertEqual(json.loads(out), [7, "--workers", "2"])

    def test_corpus_replay_preserves_failed_rows_and_project(self):
        work = self.work / "new"
        rows = [{"id": str(i), "repo": f"example/repo{i}", "commit": "abc", "path": "board",
                 "licence": "MIT", "ref_drv": i} for i in range(3)]

        def fetch(dest, key):
            self.assertEqual(key, "corpus")
            self.write("new/corpus/manifest.json", json.dumps(rows))
            for i in range(2):
                folder = f"new/corpus/boards/{i}/"
                self.write(folder + "unrouted.kicad_pcb", f"unfilled-{i}")
                self.write(folder + "board.kicad_pro", "project")
                self.write(folder + "board.kicad_dru", "custom")

        # KiCad cuts its list of open connections at 499 entries, and drc() then gives no count.
        cut = self.write("cut.json", json.dumps({"unconnected_items": [{}] * 499}))
        one_open = self.write("one_open.json", json.dumps({"unconnected_items": [{}]}))
        ok = {"router_exit": 2, "timed_out": False, "score": {"connections": 3, "unconnected": 1},
              "drc": {"report": str(one_open), "unconnected": 1, "violations": 0, "signatures": []},
              "unrouted_baseline": {"signatures": []}}
        timeout = {"router_exit": None, "timed_out": True, "error": "timeout"}
        with mock.patch.dict(eb.SETS, {"pcb-corpus": (3, 600, ("corpus",))}), \
                mock.patch.object(eb, "fetch", side_effect=fetch), \
                mock.patch.object(eb.rt, "run_hidden") as hidden, \
                mock.patch.object(eb.rt, "drc", return_value={
                    "report": str(cut), "unconnected": None, "unconnected_truncated": True}) as drc, \
                mock.patch.object(eb.rt, "run", side_effect=[ok, timeout]) as route:
            hidden.return_value.stdout = "10.0.9\n"
            args = ["pcb-corpus", "--scratch", str(work), "--router", str(self.router)]
            self.assertEqual(eb.main(args), 1)
            self.assertFalse(drc.call_args.kwargs["refill"])
            self.assertEqual(route.call_args.kwargs, {"keep_pours": True, "route_timeout": 600, "refill": True,
                                                       "reader": eb.READER})
            self.assertEqual(route.call_args.args[3], ["--threads", "16", "--explain-unrouted"])
            self.assertTrue(eb.rt.use_no_swig(eb.READER))
        report = eb.load(work / "results.json")
        self.assertEqual(report["replay_argv"][2:], args)
        self.assertEqual(report["totals"]["unscored"], 2)
        self.assertEqual(report["totals"]["attempts"], 3)
        self.assertEqual(report["totals"]["unique_boards"], 3)
        self.assertEqual(report["totals"]["truncated_drc"], 1)
        self.assertEqual(report["totals"]["timed_out"], 1)
        self.assertEqual(report["totals"]["not_complete"], 3)
        self.assertEqual(report["totals"]["suite_pass"], 0)
        self.assertEqual(report["totals"]["identity_pass"], 0)
        self.assertEqual(report["rows"][0]["suite_score"]["connections"], 499)
        self.assertEqual(report["rows"][0]["suite_score"]["open"], 1)
        self.assertEqual(report["rows"][0]["drc_truncated"], {"initial": ["unconnected_items"]})
        self.assertEqual(report["rows"][1]["error"], "timeout")
        self.assertIn("FileNotFoundError", report["rows"][2]["error"])
        self.assertEqual((work / "0/board.kicad_dru").read_text(), "custom")
        self.assertEqual((work / "0/board.kicad_pro").read_text(), "project")

    def test_refuse_unsafe_runs_before_download(self):
        with mock.patch.object(eb, "fetch") as fetch, contextlib.redirect_stderr(io.StringIO()):
            for suite, work, extra in [("pcb-corpus", eb.ROOT / "unsafe", []),
                                       ("pcb-corpus", self.work, []), ("koppar", self.work / "new", []),
                                       ("pcb-corpus", self.work / "new", ["--resume"]),
                                       ("pcb-corpus", self.work / "new", ["--jobs", "0"]),
                                       ("zap25", self.work / "new", ["--cap", "2"]),
                                       ("pcbworld", self.work / "new", [])]:
                with self.assertRaises(SystemExit):
                    eb.main([suite, "--router", str(self.router), "--scratch", str(work), *extra])
            fetch.assert_not_called()
        with mock.patch.object(eb, "command") as check:
            check.return_value.stdout = "9.0.8"
            with self.assertRaises(ValueError):
                eb.check_versions(self.router)

    def test_pcbench_manifest_licences_and_heldout_refusal(self):
        specs = [
            ("alpha_board", {"source": "https://github.com/acme/alpha", "layers": 2, "CAD version": "KiCad 4",
                             "licenses": {"spdx_id": "MIT", "name": "MIT License"}}),
            ("beta_board", {"source": "https://github.com/acme/beta", "layers": 4, "CAD version": "KiCad 5",
                            "licenses": [{"name": "Apache-2.0"}]}),
            ("gamma_board", {"source": "https://github.com/DAI-Maker-Lab/tepmachcha", "licenses": None}),
            ("tepmachcha_tepmachcha", {"source": "https://github.com/DAI-Maker-Lab/tepmachcha",
                                       "licenses": "MIT"}),
        ]
        for name, meta in specs:
            self.write(f"pcbench/PCBs/{name}/processed.kicad_pcb", "(kicad_pcb (version 4) (setup (trace_min 0.15)))")
            self.write(f"pcbench/PCBs/{name}/metadata.json", json.dumps(meta))
        with mock.patch.dict(eb.SETS, {"pcbench": (4, None, ("pcbench",))}):
            rows = eb.manifest(self.work, "pcbench")
        self.assertEqual([r["id"] for r in rows], ["alpha_board", "beta_board", "gamma_board", "tepmachcha_tepmachcha"])
        self.assertEqual(rows[0]["licence"], "MIT")
        self.assertEqual(rows[0]["upstream_source"], "https://github.com/acme/alpha")
        self.assertEqual(rows[0]["layers"], 2)
        self.assertEqual(rows[1]["licence"], "Apache-2.0")
        self.assertIn("unspecified", rows[2]["licence"])
        # The same upstream repository can contain other boards. Use the exact PCBench path.
        self.assertNotIn("sealed", rows[2])
        self.assertEqual(rows[3]["sealed"], "tepmachcha")

        with self.assertRaises(FileNotFoundError):
            eb.manifest(self.work / "empty", "pcbench")

    def test_pcbench_same_rules_for_both_routers(self):
        board = "(kicad_pcb (version 4) (setup (trace_min 0.13) (trace_clearance 0.17)))"
        self.write("pcbench/PCBs/a/processed.kicad_pcb", board)
        inputs = []
        for label in ("hyperroute", "fr.jar"):
            with mock.patch.object(eb.rt, "run", return_value={
                    "timed_out": True, "router_exit": None, "error": "timeout"}) as route:
                row = eb.one(self.work, "pcbench", "a", self.work / label, label, None, 60, threads=2)
            self.assertEqual(row["error"], "timeout")
            self.assertEqual(route.call_args.kwargs["route_timeout"], 60)
            self.assertEqual(route.call_args.kwargs["reader"], eb.PCBNEW_READER)
            inputs.append(row["input_sha256"])
            project = eb.load(self.work / label / "board.kicad_pro")
            rules = project["board"]["design_settings"]["rules"]
            self.assertEqual((rules["min_track_width"], rules["min_clearance"]), (0.13, 0.17))
        self.assertEqual(inputs[0], inputs[1])
        self.assertFalse(eb.suite_score("pcbench", 0, 0, 0)["pass"])

    def test_pcbench_keeps_unreadable_boards_and_freerouting_provenance(self):
        work = self.work / "pcbench_run"
        src = self.work / "pcbench_src"
        valid_pcb = "(kicad_pcb (version 4) (setup (trace_min 0.15) (trace_clearance 0.15)))"
        self.write("pcbench_src/PCBs/b0_ok/processed.kicad_pcb", valid_pcb)
        self.write("pcbench_src/PCBs/b1_corrupt/processed.kicad_pcb", "not a valid kicad file")
        (src / "PCBs/b2_missing").mkdir(parents=True, exist_ok=True)
        self.write("pcbench_src/PCBs/b3_fr_fail/processed.kicad_pcb", valid_pcb)
        self.write("pcbench_src/PCBs/tepmachcha_tepmachcha/processed.kicad_pcb", valid_pcb)

        jar = self.work / "freerouting-2.6.0.jar"
        jar.write_bytes(b"fake-jar")

        def fake_run(board_path, outdir, router, args, **kwargs):
            self.assertEqual(kwargs["reader"], eb.PCBNEW_READER)
            self.assertFalse(kwargs["keep_pours"])
            self.assertFalse(kwargs["refill"])
            self.assertEqual(args, ["--router.max_threads=4"])
            idx = Path(board_path).parent.name
            out = Path(outdir)
            out.mkdir(parents=True, exist_ok=True)
            (out / "board.kicad_pcb").write_text("stripped-" + idx, encoding="utf-8")
            if idx == "3":
                return {
                    "router_exit": 1, "timed_out": False, "route_seconds": 0.4,
                    "error": "router exited with 1: DSN parse error",
                    "provenance": {"backend": "jvm", "failed_stage": "route"},
                }
            (out / "board.dsn").write_bytes(b"board")
            (out / "board.ses").write_text("(session b)", encoding="utf-8")
            return {
                "router_exit": 0, "timed_out": False, "route_seconds": 1.2,
                "score": {"connections": 10, "routed": 10, "unconnected": 0, "percent": 100.0},
                "copper": {"vias": 3, "track_mm": 42.5},
                "provenance": {"backend": "jvm", "failed_stage": None},
                "drc": {"violations": 0, "signatures": [], "violation_types": {}},
                "unrouted_baseline": {"signatures": [], "violation_types": {}},
            }

        with mock.patch.dict(eb.SETS, {"pcbench": (5, None, ("pcbench",))}), \
                mock.patch.object(eb, "check_versions", return_value={"kicad-cli": "10.0.9"}), \
                mock.patch.object(eb, "fetch", side_effect=lambda dest, key: src.rename(dest / key)), \
                mock.patch.object(eb.rt, "run", side_effect=fake_run), \
                contextlib.redirect_stdout(io.StringIO()):
            code = eb.main([
                "pcbench", "--scratch", str(work),
                "--router", str(jar), "--cap", "60", "--threads", "4",
            ])
        self.assertEqual(code, 1)
        report = eb.load(work / "results.json")
        self.assertEqual(report["router_kind"], "freerouting")
        self.assertEqual(len(report["rows"]), 5)
        self.assertIn("not a KiCad board", report["rows"][1]["error"])
        self.assertIn("Missing PCBench", report["rows"][2]["error"])
        self.assertIn("DSN parse error", report["rows"][3]["error"])
        self.assertIn("Refused", report["rows"][4]["error"])
        self.assertTrue(report["rows"][0]["suite_score"]["complete"])
        self.assertTrue(report["rows"][0]["suite_score"]["pass"])
        self.assertTrue(report["rows"][0]["hyperroute"]["pass"])
        self.assertEqual(report["rows"][0]["dsn_sha256"], hashlib.sha256(b"board").hexdigest())
        self.assertEqual(report["rows"][0]["provenance"]["backend"], "jvm")
        self.assertEqual(report["rows"][3]["provenance"]["failed_stage"], "route")
        self.assertEqual(report["totals"]["attempts"], 5)
        self.assertEqual(report["totals"]["unscored"], 4)
        self.assertEqual(report["totals"]["refused_sealed"], 1)
        self.assertEqual(report["totals"]["suite_pass"], 1)
        self.assertEqual(report["totals"]["identity_pass"], 1)
        # Only HyperRoute accepts exit code 2.
        fr_exit2 = eb.hyperroute_score({
            "drc": {"signatures": []},
            "unrouted_baseline": {"signatures": []},
            "score": {"connections": 5, "unconnected": 0},
            "router_exit": 2,
        }, router_kind="freerouting")
        self.assertFalse(fr_exit2["pass"])
        self.assertEqual(fr_exit2["disqualified"], "router_exit_2")

        self.assertFalse(eb.suite_score("pcbench", 5, 0, 0, truncated=True)["pass"])
        with self.assertRaises(ValueError):
            eb.suite_score("pcbench", -1, 0, 0)


if __name__ == "__main__":
    unittest.main()
