# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks for the demo ledger and its KiCad boundary."""
import contextlib
import copy
import io
import json
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import demo_open_ledger as ledger  # noqa: E402


def clean_report():
    return dict(kicad_version=ledger.KICAD, signatures=[],
                physical_report=dict(coordinate_units="mm", included_severities=["error", "warning"],
                                     violations=[], unconnected_items=[]))


class DemoLedger(unittest.TestCase):
    def setUp(self):
        self.data = ledger.read(ledger.REFERENCE)
        self.boards = self.data["boards"]
        self.stick = self.boards["StickHub"]
        self.edge = self.stick["opens"][0]
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)
        self.saved = self.work / "run.json"

    def cli(self, *args):
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()) as errors:
            result = ledger.main(list(map(str, args)))
        return result, errors.getvalue()

    def test_published_record(self):
        ledger.validate(self.data)
        self.assertEqual(ledger.REFERENCE.read_bytes(), ledger.canonical(self.data).encode())
        history = ledger.read(next((ROOT / "bench/history/pc").glob("0038_*.json")))
        pc = {r["board"]: r for r in history["routers"]["hyperroute"]}
        self.assertEqual(self.boards.keys(), pc.keys())
        self.assertEqual(len(pc), 8)
        self.assertEqual(self.data["unaccounted_opens"], 0)
        for name, b in self.boards.items():
            floor = ledger.ci_regression.FULL_BASELINES[name]
            self.assertEqual((b["routed"], b["router_routed"], b["expansions"]),
                             (floor["kicad"], floor["routed"], floor["expansions"]))
            self.assertEqual(b["total"], pc[name]["connections"])
            self.assertEqual(b["ses_sha256"], pc[name]["session_sha256"])
            self.assertEqual(b["new_drc"], 0)
            self.assertEqual(len(b["opens"]), b["total"] - b["routed"])
        entries = [e for b in self.boards.values() for e in b["opens"]]
        self.assertEqual(sum(b["total"] for b in self.boards.values()), 2835)
        self.assertEqual(len(entries), 30)
        self.assertEqual(sum(e["local_path"] == "verified" for e in entries), 7)
        self.assertEqual(sum(e["category"] == "no-blocker" for e in entries), 3)
        self.assertEqual(self.boards["multichannel_mixer-unrouted"]["off_board"], 40)
        self.assertEqual(self.cli("--verify", "--saved", ledger.REFERENCE), (0, ""))

    def test_cli_rejects_bad_evidence(self):
        for field, value, message in [
            ("new_drc", 1, "new DRC"), ("routed", 221, "floor"), ("router_routed", 221, "floor"),
            ("opens", self.stick["opens"][1:], "unaccounted"),
            ("opens", [self.edge] * 4, "unaccounted"), ("ses_sha256", "0" * 64, "differs"),
        ]:
            with self.subTest(field=field), mock.patch.dict(self.stick, {field: value}):
                self.saved.write_text(json.dumps(self.data), encoding="utf-8")
                code, error = self.cli("--verify", "--saved", self.saved)
                self.assertEqual(code, 1)
                self.assertIn(message, error)

    def test_missing_or_forged_evidence(self):
        probe = self.stick["probes"]["nets"][self.edge["net"]]
        clear = next(e for e in self.boards["video"]["opens"] if e["category"] == "no-blocker")
        for obj, field, value in [
            (self.data, "unaccounted_opens", 1), (self.data, "kicad", "unknown"),
            (self.data, "pours", "kept"), (self.data, "boards", {"StickHub": self.stick}),
            (self.edge, "physical_cause", ""), (self.edge, "physical_cause", "unverified"),
            (self.edge["explain"], "blockers", []), (self.edge["explain"], "scope", ""),
            (self.edge["source"], "width_mm", 0), (self.edge, "ratsnest", []),
            (self.edge["neck"], "gap_nm", -1), (self.stick["probes"], "new_drc", 1),
            (probe, "isolated_connected", False), (clear["explain"], "conflict_cells", 1),
        ]:
            with self.subTest(field=field), mock.patch.dict(obj, {field: value}):
                with self.assertRaises(ValueError):
                    ledger.validate(self.data)

    def test_same_total_changed_pad(self):
        other = copy.deepcopy(self.data)
        changed = other["boards"]["StickHub"]["opens"][0]
        changed["target"]["pad"] = "U1.13"
        changed["ratsnest"][1] = ["U1.13"]
        with self.assertRaisesRegex(ValueError, "StickHub: ledger differs"):
            ledger.verify(other, self.data)

    def test_bad_files_and_usage(self):
        for text in ("{", "null", "[]", '{"schema":1,"schema":2}', '{"schema":1}'):
            self.saved.write_text(text, encoding="utf-8")
            self.assertEqual(self.cli("--verify", "--saved", self.saved)[0], 1)
            self.assertEqual(self.cli("--verify", "--saved", ledger.REFERENCE, "--reference", self.saved)[0], 1)
        with self.assertRaises(SystemExit):
            self.cli("--router", "router", "--verify")

    def test_live_command_and_canonical_output(self):
        api = mock.Mock()
        api.GetBuildVersion.return_value = self.data["kicad"]
        version = SimpleNamespace(stdout="commit: " + self.data["commit"] + "\n")
        rows = [{"board": name} for name in self.boards]
        (self.work / "default.json").write_text(json.dumps(rows), encoding="utf-8")
        with mock.patch.object(ledger.rt, "_pcbnew", return_value=api), \
                mock.patch.object(ledger.rt, "use_no_swig", return_value=False), \
                mock.patch.object(ledger.rt, "run_hidden", return_value=version) as run, \
                mock.patch.object(ledger, "board_record", side_effect=list(self.boards.values())):
            self.assertEqual(self.cli("--router", "router", "--work", self.work,
                                      "--output", self.saved, "--verify"), (0, ""))
            self.assertEqual(self.saved.read_bytes(), ledger.REFERENCE.read_bytes())
            command = run.call_args.args[0]
            self.assertIn("--demos", command)
            self.assertIn("--explain-unrouted", command)
            self.assertNotIn("--keep-pours", command)
            version.stdout = version.stdout.strip() + "-dirty"
            self.assertEqual(self.cli("--router", "router", "--work", self.work, "--verify")[0], 1)

    def test_trial_checks_imported_session(self):
        drc = clean_report()
        pcb = self.work / "StickHub.kicad_pcb"
        def route(command, **kwargs):
            Path(command[command.index("--output") + 1]).touch()
            return SimpleNamespace(returncode=2, stderr="")

        with mock.patch.object(ledger.rt, "run_hidden", side_effect=route) as run, \
                mock.patch.object(ledger.rt, "import_ses") as apply, \
                mock.patch.object(ledger.rt, "drc", return_value=drc), \
                mock.patch.object(ledger.rt, "class_width_issues", return_value=[]):
            args = ("router", self.work, "StickHub", "local", ["--c10-pad-recovery"], clean_report())
            output, ses = ledger.run_trial(*args)
            apply.assert_called_once_with(str(pcb), str(ses), str(output))
            drc["physical_report"]["violations"] = [
                dict(type="clearance", severity="error", items=[dict(description="Via", pos=dict(x=0, y=0))])]
            with self.assertRaisesRegex(ValueError, "trial DRC"):
                ledger.run_trial(*args)
            drc["physical_report"].update(violations=[], truncated=True)
            with self.assertRaisesRegex(ValueError, "trial DRC"):
                ledger.run_trial(*args)
            run.side_effect = None
            run.return_value = SimpleNamespace(returncode=2, stderr="")
            with self.assertRaisesRegex(ValueError, "missing session"):
                ledger.run_trial(*args)

    def test_recovery_must_preserve_every_wire(self):
        a, b = self.work / "a.ses", self.work / "b.ses"
        wire = "(wire (path F.Cu 200 0 0 1000 0))"
        for path, count in ((a, 2), (b, 1)):
            path.write_text(f"(session s (routes (resolution um 10) (network_out (net n {wire * count}))))")
        ledger.unchanged_copper(b, a)
        with self.assertRaisesRegex(ValueError, "moved"):
            ledger.unchanged_copper(a, b)


    def test_generate_track_endpoint_from_video_evidence(self):
        """Replay one real video edge through the KiCad object and report interfaces."""
        edge = next(e for e in self.boards["video"]["opens"] if e["net"] == "/TVG3")
        net = edge["net"]
        api, board, isolated = mock.Mock(), mock.Mock(), mock.Mock()
        api.LoadBoard.side_effect = [board, board, isolated]
        board.GetLayerName.side_effect = lambda layer: layer

        def pad(data, name):
            p = mock.Mock()
            ref, number = data["pad"].split(".")
            p.GetParentFootprint.return_value.GetReference.return_value = ref
            p.GetNumber.return_value = number
            p.m_Uuid.AsString.return_value = data["pad"]
            p.GetNetname.return_value = name
            p.GetLayerSet.return_value.CuStack.return_value = [data["layer"]]
            p.GetPosition.return_value = SimpleNamespace(x=data["x_mm"] * 1e6, y=data["y_mm"] * 1e6)
            p.GetSize.return_value = SimpleNamespace(x=data["width_mm"] * 1e6, y=data["height_mm"] * 1e6)
            p.GetShape.return_value = data["shape"]
            p.GetOrientationDegrees.return_value = data["angle_deg"]
            return p

        src, dst = pad(edge["source"], net), pad(edge["target"], net)
        adjacent = pad(edge["neck"]["neighbour"], edge["neck"]["net"])
        src.GetParentFootprint.return_value.Pads.return_value = [src, adjacent]
        src.GetEffectiveShape.return_value.Collide.side_effect = lambda other, n: n > edge["neck"]["gap_nm"]
        track = SimpleNamespace(m_Uuid=SimpleNamespace(AsString=lambda: "track"), GetNetname=lambda: net)
        board.GetPads.return_value = isolated.GetPads.return_value = [src, dst, adjacent]
        board.GetTracks.return_value = [track]
        board.GetConnectivity.return_value.GetConnectedItems.side_effect = (
            lambda item: [track, dst] if item is track else [item])
        isolated.GetConnectivity.return_value.GetConnectedItems.return_value = [src, dst]

        ends = [dict(description=f"Pad 71 [{net}] of U10", uuid=edge["source"]["pad"]),
                dict(description=f"Track [{net}] on In2.Cu", uuid="track")]
        detail = dict(edge["explain"], scoped_core={"statement": edge["explain"]["scope"]}, net=net)
        gap = dict(net=net, match="endpoint", cause=edge["category"], endpoints=ends[::-1], explanation=0)
        gaps = dict(connections=[gap], kicad_on_board_open=1, explanations=[detail],
                    net_count_differences={}, unmatched_explanations=[])
        (self.work / "video.gaps.json").write_text(json.dumps(gaps))
        (self.work / "video.dsn").write_text(
            '(host_version "10.0.9") (unit um) (structure (rule (width 200) (clearance 200)))')
        (self.work / "video.drc.json").write_text(json.dumps({"unconnected_items": [{"items": ends}]}))
        pcb, ses = self.work / "video.kicad_pcb", self.work / "video.ses"
        ses.write_text("(session video (routes (resolution um 10)))")
        drc = dict(clean_report(), unconnected=1, unconnected_nets={net: 1})
        report = dict(stopped_early=False, large_pages={"requested": False}, connections=1,
                      connections_routed=0, expansions=110, phases=[dict(phase="explain", expansions=10)])
        score = dict(count_method=dict(connections="pcbnew", unconnected="pcbnew"), connections=1,
                     unconnected=1, routed=0, off_board=0)
        row = dict(board="video", router_exit=2, timed_out=False, score=score, router=report, pour_nets=[],
                   class_width_issues=[], off_board=dict(router_agrees=True), drc=drc, unrouted_baseline=drc,
                   command=["python", "roundtrip", "run", "board", "out", "router", "--explain-unrouted"],
                   new_violations=[], session_sha256=ledger.rt.file_sha256(ses))
        with mock.patch.object(ledger, "run_trial", return_value=(pcb, ses)) as trial:
            result = ledger.board_record(api, "router", self.work, row)
        expected = dict(edge, ratsnest=[[edge["source"]["pad"]], [edge["target"]["pad"]]])
        self.assertEqual(result["opens"], [expected])
        self.assertEqual(result["expansions"], 100)
        self.assertEqual([c.args[4] for c in trial.call_args_list],
                         [["--c10-pad-recovery"], ["--only-nets", net]])
        # KiCad may choose the pad itself instead of a track at the same junction.
        ends[1]["uuid"] = edge["target"]["pad"]
        by_id = {p.m_Uuid.AsString(): p for p in (src, dst)}
        self.assertEqual(ledger.connection(board, by_id, gap, detail, 600000, result["probes"]), expected)
        row["new_violations"] = ["clearance"]
        with self.assertRaisesRegex(ValueError, "new DRC"):
            ledger.board_record(api, "router", self.work, row)


if __name__ == "__main__":
    unittest.main()
