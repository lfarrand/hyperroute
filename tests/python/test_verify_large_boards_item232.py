# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
from contextlib import ExitStack
from pathlib import Path
from types import SimpleNamespace
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import verify_large_boards_item232 as v


class EvidenceTests(unittest.TestCase):
    def setUp(self):
        self.results = v.read(v.OUT / "results.json")
        self.summary = v.read(v.OUT / "explain_unrouted_summary.json")
        self.row = self.results["boards"][v.BOARDS[0]]
        self.ledger = self.summary["boards"][v.BOARDS[0]]

    def test_committed_record(self):
        v.validate(self.results, self.summary)
        boards = self.results["boards"]
        self.assertEqual([boards[n]["total"] for n in v.BOARDS], [3462, 3231, 1331, 1667, 2209, 2544])
        self.assertEqual(sum(r["routed"] for r in boards.values()), 13423)
        self.assertEqual(sum(r["open"] for r in boards.values()), self.summary["open"])
        self.assertEqual(self.summary["causes"], {"no terminal": 872, "blocked by other nets": 148, "static": 1})
        for name, row in boards.items():
            with self.subTest(board=name):
                self.assertEqual(row["rnd"]["ses_sha256"], row["run1"]["ses_sha256"])
                for field in ("routed", "vias", "routed_signatures"):
                    self.assertEqual(row["rnd"][field], row[field])

    def test_reject_mutations(self):
        for obj, key, bad in [
            (self.row, "new_drc", 1), (self.row["rnd"], "new_drc", 1),
            (self.row["run2"], "ses_sha256", "0" * 64),
            (self.row["run1"], "stopped_early", True), (self.row["run1"], "peak_rss_mib", 0),
            (self.row, "count_method", "kicad-cli"), (self.row, "total", 499),
            (self.row, "baseline_drc", 499), (self.row, "open", 0),
            (self.ledger, "connections", []), (self.ledger, "causes", {}), (self.ledger, "pad_explanations", {}),
            (self.summary, "open", 0), (self.results, "kicad_version", "10.0.8"),
        ]:
            with self.subTest(key=key), patch.dict(obj, {key: bad}), self.assertRaises(ValueError):
                v.validate(self.results, self.summary)

    def test_replaced_or_duplicated_violation(self):
        row = self.results["boards"]["kintex-410t-devboard"]
        old = row["baseline_signatures"]
        self.assertGreater(len(set(old)), 1)
        for replacement in ("new|item", old[-1]):
            with patch.dict(row, routed_signatures=[replacement, *old[1:]]), self.assertRaisesRegex(
                    ValueError, "new DRC violations"):
                v.validate(self.results, self.summary)

    def test_missing_board(self):
        for record in self.results, self.summary:
            with patch.dict(record["boards"]), self.assertRaisesRegex(ValueError, "board set"):
                del record["boards"][v.BOARDS[-1]]
                v.validate(self.results, self.summary)


def component(name, net="A", code=1):
    return SimpleNamespace(m_Uuid=SimpleNamespace(AsString=lambda: name), GetNetCode=lambda: code,
                           GetNetname=lambda: net)


def board_fixture():
    a, b, c, d = [component(s) for s in "abcd"]
    graph = Mock()
    graph.GetConnectedItems.side_effect = lambda p: [a, b] if p in [a, b] else [p]
    board = Mock()
    board.GetConnectivity.return_value = graph
    board.GetPads.return_value = [a, b, c, component("unused", code=0)]
    board.GetTracks.return_value = [d]
    pads = {key: (("A", key), False) for key in "abc"}
    return board, pads


class LivePathTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)

    def test_drc_truncation(self):
        path = self.path / "drc.json"
        data = dict(kicad_version=v.KICAD, violations=[], unconnected_items=[{}] * 499)
        drc = dict(report=path, violations=0, signatures=[], unconnected_truncated=True)
        v.write(path, data)
        self.assertEqual(v.check_drc(drc, 1001), 499)
        with self.assertRaisesRegex(ValueError, "exact connectivity"):
            v.check_drc(drc, 498)
        data["violations"] = [{"type": "clearance"}] * 499
        drc.update(violations=499, signatures=["clearance|"] * 499)
        v.write(path, data)
        with self.assertRaisesRegex(ValueError, "incomplete DRC"):
            v.check_drc(drc, 1001)

    def test_fail_on_unexplained_component_or_timeout(self):
        with self.assertRaisesRegex(ValueError, "no explanation"):
            v.explain({"A": [["a"], ["b"]]}, dict(unrouted_details=[]))
        with self.assertRaisesRegex(ValueError, "stopped early"):
            v.check_stop(dict(stopped_early=True, time_limit_phase="route"))

    def test_pad_explanations_are_not_connection_counts(self):
        groups = {"A": [["a"], ["b"], ["c", "d"]], "B": [["e"]]}
        report = dict(unrouted_details=[dict(net="A", explain=[
            dict(pad="b", kind="no terminal"), dict(pad="c", kind="static"),
            dict(pad="d", kind="no terminal")])])
        edges = v.explain(groups, report)
        self.assertEqual([(e["anchor"], e["pad"], e["cause"]) for e in edges],
                         [("a", "d", "no terminal"), ("a", "b", "no terminal")])

    @patch("builtins.print")
    def test_serial_pipeline_and_rescore(self, _print):
        router = self.path / "hyperroute"
        router.write_bytes(b"fixture")
        out = self.path / "results"
        work = self.path / "scratch"
        args = ["--router", str(router), "--work", str(work), "--output", str(out)]
        entries = [dict(file=f"{name}/design.kicad_pcb") for name in v.BOARDS]
        board, pads = board_fixture()
        calls = []

        def prepare(source, folder):
            path = Path(folder) / Path(source).name
            path.parent.mkdir()
            path.write_bytes(b"baseline")
            path.with_suffix(".dsn").write_bytes(b"input")
            return str(path), str(path.with_suffix(".dsn"))

        def process(cmd, **kwargs):
            self.assertNotIn("--time-limit-s", cmd)
            ses = Path(cmd[cmd.index("--output") + 1])
            calls.append(ses.parent.name)
            ses.write_bytes(b"session")
            Path(cmd[cmd.index("-o") + 1]).write_text("2048\n")
            details = [dict(net="A", explain=[dict(pad="c", kind="no terminal")])]
            report = dict(workers=2, expansions=100, stopped_early=False, time_limit_phase=None,
                          unrouted_details=details if "--explain-unrouted" in cmd else [])
            report.update(large_pages={"requested": False}, nets_skipped=0, used_fab_floor_escalation=False)
            if v.RND in cmd:
                report["rnd_endgame"] = dict(rnd_decompose=True, rnd_regions=2, rnd_portals_placed=1)
            v.write(Path(cmd[cmd.index("--report") + 1]), report)
            return SimpleNamespace(returncode=2)

        def connectivity(path):
            return dict(unconnected=2 if Path(path).parent.name in calls else 700,
                        unconnected_source="pcbnew", off_board_pads=[])

        def drc(path):
            count = min(499, connectivity(path)["unconnected"])
            report = Path(path).with_suffix(".drc.json")
            open_item = {
                "type": "unconnected_items",
                "severity": "error",
                "description": "Missing connection",
                "items": [{"description": "Pad 1 [A]", "pos": {"x": 1.0, "y": 1.0}}],
            }
            raw = dict(
                kicad_version=v.KICAD,
                coordinate_units="mm",
                included_severities=["error", "warning"],
                violations=[],
                unconnected_items=[open_item] * count,
            )
            v.write(report, raw)
            return dict(violations=0, signatures=[], report=report,
                        unconnected_truncated=count == 499, physical_report=raw)

        def version_or_help(cmd, **kwargs):
            if cmd[0] == "kicad-cli":
                return v.KICAD
            if cmd[1] == "--version":
                return "commit: " + v.BASE
            return "--explain-unrouted --rnd-decompose"

        pcb = Mock()
        pcb.GetBuildVersion.return_value = v.KICAD
        pcb.LoadBoard.return_value = board
        with ExitStack() as stack:
            for obj, method, value in [
                (v.rt, "_pcbnew", pcb), (v.rt, "use_no_swig", False),
                (v.rt, "open_nets", {"A": 2}), (v.rt, "project_rules", []), (v.rt, "import_ses", None),
                (v.rt, "copper_stats", {"vias": 8}), (v.gap, "pad_evidence", (pads, {}, [])),
                (v.corpus, "load", {"boards": entries}), (v.corpus, "for_bench", {"boards": entries}),
            ]:
                stack.enter_context(patch.object(obj, method, return_value=value))
            for obj, method, fn in [
                (v.rt, "prepare", prepare), (v.rt, "connection_counts", connectivity),
                (v.rt, "drc", drc), (v.subprocess, "run", process),
                (v.subprocess, "check_output", version_or_help),
            ]:
                stack.enter_context(patch.object(obj, method, side_effect=fn))
            v.main(args)
            v.main(args + ["--rescore"])
            self.assertEqual(calls, ["run1", "run2"] * 6 + ["rnd"] * 6)
            self.assertEqual(v.read(out / "explain_unrouted_summary.json")["causes"],
                             {"isolated copper": 6, "no terminal": 6})
            (work / v.BOARDS[0] / "run2/design.ses").write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "session mismatch"):
                v.main(args + ["--rescore"])


if __name__ == "__main__":
    unittest.main()
