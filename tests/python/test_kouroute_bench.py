# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline tests for the KouRoute board comparison."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import kouroute_bench as kb  # noqa: E402

VIA = '(via (at 1 2) (layers "F.Cu" "B.Cu") (size 1) (locked yes) (uuid "v"))'
BOARD = ('(kicad_pcb (layers (0 "F.Cu" signal)) (footprint "R" (at 1 2) '
         '(pad "1" smd rect (size 2 2) (net "A"))) ' + VIA + ')')
TRACK = '(segment (start 0 0) (end 1 2) (width 1) (uuid "t"))'
OPEN = dict(type="unconnected_items", severity="error",
            items=[dict(uuid="a", description="Pad 1", pos=dict(x=1, y=2)),
                   dict(uuid="b", description="Pad 2", pos=dict(x=3, y=4))])
FAULT = dict(type="solder_mask_bridge", severity="error",
             items=[dict(uuid="v", description="Via [A]", pos=dict(x=1, y=2))])


def report(board, opens=(), errors=()):
    return dict(source=board.name, kicad_version=kb.KICAD, coordinate_units="mm", violations=list(errors),
                included_severities=["error"], ignored_checks=[], unconnected_items=list(opens))


def item(uid, layers=(0,), position=(1, 2)):
    obj = Mock()
    obj.m_Uuid.AsString.return_value = uid
    obj.GetNetname.return_value = "A"
    obj.GetClass.return_value = "PAD"
    obj.GetLayerSet.return_value.CuStack.return_value = layers
    obj.GetPosition.return_value = position
    obj.HitTest.side_effect = lambda pos: pos == position
    return obj


class Adapter(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.src = self.root / "example.kicad_pcb"
        self.src.write_text(BOARD, encoding="utf-8")
        self.src.with_suffix(".kicad_pro").write_bytes(b'{"board": {}}')
        self.src.with_suffix(".kicad_dru").write_bytes(b"(version 1)")
        self.initial = kb.hashes(self.src)
        self.pcb = Mock(PCB_VIA_T=5)
        self.pcb.GetBuildVersion.return_value = "10.0.9-test"
        self.pcb.LoadBoard.side_effect = self.load
        self.pcb.SaveBoard.side_effect = self.save
        self.tool = dict(driver="driver", version="0.5.0")
        self.case = "ok"
        self.calls = []
        self.strip = patch.object(kb.rt, "strip_for_routing").start()
        self.addCleanup(patch.stopall)
        patch.object(kb.rt, "run_tree", side_effect=self.process).start()

    def save(self, path, board):
        board.Remove.assert_called_once()
        board.Add.assert_called_once_with(board.Remove.call_args.args[0])
        Path(path).write_text(BOARD, encoding="utf-8")
        return True

    def load(self, path):
        board = Mock()
        pads = [item("a"), item("b")]
        routed = Path(path).name.startswith("final")
        board.GetPads.return_value = pads
        board.GetDrawings.return_value = []
        board.Zones.return_value = []
        if routed and self.case != "open":
            board.GetConnectivity.return_value.GetConnectedItems.return_value = pads
        else:
            board.GetConnectivity.return_value.GetConnectedItems.side_effect = lambda pad: [pad]
        via = item("v")
        via.Type.return_value = 5
        via.IsLocked.return_value = True
        tracks = [via]
        if routed:
            track = item("t")
            track.Type.return_value = 1
            track.GetLength.return_value = 450
            tracks.append(track)
            if self.case == "same_open":
                track.GetClass.return_value = "PCB_TRACK"
                board.GetConnectivity.return_value.GetConnectedItems.side_effect = (
                    lambda pad: [pad, track] if pad is pads[0] else [pad])
            if self.case == "in_pad":
                extra = item("via2")
                extra.Type.return_value = 5
                tracks.append(extra)
        board.GetTracks.return_value = tracks
        return board

    def process(self, cmd, timeout, cwd=None):
        opens = [OPEN] if self.case in ("open", "other_open", "same_open") else []
        errors = [FAULT] if self.case in ("error", "existing") else []
        if cmd[0] == "kicad-cli":
            self.assertIn("--refill-zones", cmd)
            self.assertIn("--all-track-errors", cmd)
            board = Path(cmd[-1])
            if board.name.startswith("stripped"):
                raw = report(board, [OPEN], errors if self.case == "existing" else [])
                if self.case == "cap":
                    raw["unconnected_items"] = [OPEN] * kb.rt._noswig().DRC_UNCONNECTED_CAP
            else:
                raw = report(board, opens, errors)
                if self.case == "ignored":
                    raw["ignored_checks"] = [{"key": "clearance"}]
            self.assertIn("--severity-warning", cmd)
            raw["included_severities"].append("warning")
            if board.name.startswith("final") and self.case == "warning":
                raw["violations"].append(dict(FAULT, severity="warning"))
            if self.case == "incomplete":
                raw["complete"] = False
            kb.write(Path(cmd[-2]), raw)
            return 0, "checked", ""
        root = Path(cwd)
        self.calls.append(root)
        self.assertEqual(cmd[2], "route")
        self.assertIn("--keep-tracks", cmd)
        self.assertIn("--no-render", cmd)
        self.assertEqual(timeout, 17)
        source = root / cmd[3]
        self.assertEqual(kb.hashes(source), self.initial)
        self.assertFalse(json.loads((root / "policy.json").read_bytes())["via_in_pad"])
        out = root / "final.kicad_pcb"
        self.assertFalse(out.exists())
        if self.case == "timeout":
            return None, "started", "time limit"
        if self.case == "missing":
            return 1, "", "no board"
        if self.case == "crash":
            return 3, "", "error"
        kb.stage(source, out)
        if self.case == "rules":
            out.with_suffix(".kicad_dru").unlink()
        if self.case == "input":
            source.with_suffix(".kicad_pro").write_bytes(b"{}")
        text = BOARD[:-1] + TRACK + ")"
        if len(self.calls) == 2:
            text = text.replace('"t"', '"u"').replace("(start 0 0) (end 1 2)", "(start 1 2) (end 0 0)")
            if self.case == "different":
                text = text.replace("(width 1)", "(width 2)")
        if self.case == "moved":
            text = text.replace("(at 1 2)", "(at 2 2)", 1)
        if self.case == "pad":
            text = text.replace("(size 2 2)", "(size 1 2)")
        if self.case == "lost":
            text = text.replace(VIA, "")
        if self.case == "blind":
            text = text[:-1] + VIA.replace('"v"', '"via2"').replace("(via ", "(via blind ") + ")"
        if self.case == "in_pad":
            text = text[:-1] + VIA.replace('"v"', '"via2"') + ")"
        out.write_text(text, encoding="utf-8")
        if self.case == "stale":
            os.utime(out, (1, 1))
        raw = report(out, opens, errors)
        if self.case == "same_open":
            raw["unconnected_items"] = [dict(OPEN, items=[dict(uuid="t"), dict(uuid="b")])]
        if self.case == "other_open":
            raw["unconnected_items"] = [dict(OPEN, items=[dict(uuid="x"), dict(uuid="a")])]
        if self.case == "false_error":
            raw["violations"] = [FAULT]
            errors = [FAULT]
        if self.case == "truncated":
            raw.pop("violations")
        kb.write(root / "final_drc.json", raw)
        cycle = dict(tracks=1, vias=1 + int(self.case == "in_pad"), unconnected=len(opens),
                     routing_errors=0, seconds=1.5)
        result = dict(**cycle, cycles=[dict(cycle, cycle=1)], open_before=1, version="0.5.0",
                      kicad=kb.KICAD, other_errors=len(errors), warnings=0,
                      types={"solder_mask_bridge": 1} if errors else {})
        if self.case == "count":
            result["vias"] = 9
        if self.case == "short":
            result.pop("cycles")
        kb.write(root / "final_result.json", result)
        return int(bool(opens)), "routed", ""

    def check(self, case, status):
        self.case = case
        self.calls.clear()
        record = kb.benchmark(self.src, self.root / case, self.tool, self.pcb, 2, 17)
        self.assertEqual(kb.hashes(self.src), self.initial)
        self.assertEqual(record["status"], status, record)
        self.assertEqual(len(set(self.calls)), 2)
        for row in record["runs"]:
            self.assertEqual(row["status"], status, row)
            self.assertIn("stderr.log", row["files"])
        return record

    def test_complete(self):
        record = self.check("ok", "complete")
        self.assertNotIn("router", json.loads((self.calls[0] / "policy.json").read_bytes()))
        self.assertTrue(record["deterministic"])
        a, b = record["runs"]
        self.assertNotEqual(a["files"]["final.kicad_pcb"], b["files"]["final.kicad_pcb"])
        self.assertEqual(a["groups"], {"A": [["a", "b"]]})
        self.assertEqual(a["length_nm"], 450)
        self.assertEqual(a["vias_in_pads"], 1)
        self.assertEqual(record["input"], self.initial)
        self.assertEqual(record["stripped"], self.initial)
        self.assertEqual(record["baseline"]["open_connections"], 1)
        self.assertEqual(a["open_connections"], 0)

    def test_exit_one_needs_final_board(self):
        row = self.check("open", "partial")["runs"][0]
        self.assertEqual((row["exit"], row["open_connections"]), (1, 1))
        self.assertIn("Missing", self.check("missing", "tool_failure")["runs"][0]["reason"])

    def test_open_can_end_on_a_track_connected_to_the_same_pad(self):
        record = self.check("same_open", "partial")
        self.assertTrue(record["deterministic"])
        self.assertEqual(record["runs"][0]["unconnected"], ["unconnected_items|a|b"])
        self.assertEqual(record["runs"][0]["open_connections"], 1)

    def test_exit_zero_with_another_error(self):
        row = self.check("error", "partial")["runs"][0]
        self.assertEqual(row["exit"], 0)
        self.assertEqual(row["new_violations"], [kb.rt.violation_signature(FAULT)])

    def test_referee_keeps_warnings_and_refuses_incomplete_results(self):
        row = self.check("warning", "partial")["runs"][0]
        self.assertEqual(row["new_violations"], [kb.rt.violation_signature(dict(FAULT, severity="warning"))])
        failed = self.check("incomplete", "tool_failure")["runs"][0]
        self.assertIn("Incomplete referee reports", failed["reason"])

    def test_existing_error_is_not_a_clean_result(self):
        row = self.check("existing", "partial")["runs"][0]
        self.assertEqual(row["violations"], [kb.rt.violation_signature(FAULT)])
        self.assertEqual(row["new_violations"], [])

    def test_incomplete_baseline_excludes_input_before_routing(self):
        self.case = "cap"
        record = kb.benchmark(self.src, self.root / "cap", self.tool, self.pcb, 2, 17)
        self.assertEqual(record["status"], "unsupported_input")
        self.assertIn("unconnected items", record["reason"])
        self.assertFalse(self.calls)

    def test_incomplete_report_settings(self):
        for key, value in (("included_severities", ["warning"]), ("ignored_checks", None)):
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "DRC check settings"):
                kb.check_report(dict(report(self.src), **{key: value}), self.src)

    def test_bad_rule_text_is_not_left_to_the_cli(self):
        for text in ('(version 1) (rule "bad" (condition', '(version 1) (rule "empty")', ''):
            with self.subTest(text=text), self.assertRaisesRegex(kb.Unsupported, "kicad_dru"):
                self.src.with_suffix(".kicad_dru").write_text(text, encoding="utf-8")
                kb.prepare(self.src, self.root, self.pcb)
        self.assertFalse(self.calls)

    def test_invalid_projects_do_not_start_the_router(self):
        for index, content in enumerate((b"{", b'{"board": null}')):
            self.src.with_suffix(".kicad_pro").write_bytes(content)
            record = kb.benchmark(self.src, self.root / str(index), self.tool, self.pcb, 2, 17)
            self.assertEqual(record["status"], "unsupported_input")
            self.assertIn("project", record["reason"])
        self.assertFalse(self.calls)

    def test_wrong_referee_is_a_failure_not_an_unsupported_board(self):
        with patch.object(kb, "referee", side_effect=ValueError("Wrong KiCad version")):
            record = kb.benchmark(self.src, self.root / "wrong", self.tool, self.pcb, 2, 17)
        self.assertEqual(record["status"], "tool_failure")
        self.assertEqual(record["reason"], "Wrong KiCad version")
        self.assertFalse(self.calls)

    def test_length_does_not_depend_on_track_order(self):
        board = self.load(self.src)
        tracks = [Mock() for _ in range(3)]
        for track, length in zip(tracks, (100000000.0, 0.1, 0.1)):
            track.GetLength.return_value = length
        board.GetTracks.return_value = tracks
        self.pcb.LoadBoard.side_effect = None
        self.pcb.LoadBoard.return_value = board
        a = kb.referee(self.src, self.pcb)
        tracks.reverse()
        other = self.root / "other.kicad_pcb"
        kb.stage(self.src, other)
        b = kb.referee(other, self.pcb)
        self.assertEqual(a["length_nm"], 100000000.2)
        self.assertEqual(a["length_nm"], b["length_nm"])

    def test_timeout_and_failures_have_no_clean_score(self):
        self.assertIsNone(self.check("timeout", "timeout")["deterministic"])
        for case, reason in [("crash", "exit 3"), ("rules", "rules"), ("stale", "stale"),
                             ("input", "policy"), ("count", "counts"), ("truncated", "violations"),
                             ("short", "cycles"), ("in_pad", "via in a pad"),
                             ("false_error", "violations disagree"), ("blind", "through via"),
                             ("ignored", "Ignored checks"), ("other_open", "open connections disagree")]:
            with self.subTest(case=case):
                record = self.check(case, "tool_failure")
                self.assertIsNone(record["deterministic"])
                self.assertIn(reason, record["runs"][0]["reason"])

    def test_fixed_objects(self):
        for case in ("moved", "pad", "lost"):
            row = self.check(case, "tool_failure")["runs"][0]
            self.assertNotIn("groups", row)
            self.assertIn("final_checked.json", row["files"])
            if case == "lost":
                self.assertEqual(row["lost_or_changed_copper"], ["v"])
            else:
                self.assertEqual(row["changed_objects"], {"footprint": 2})

    def test_missing_rules(self):
        for ext in (".kicad_dru", ".kicad_pro"):
            self.src.with_suffix(ext).unlink()
            row = kb.benchmark(self.src, self.root / ext, self.tool, self.pcb, 2, 17, ext == ".kicad_dru")
            self.assertEqual(row["status"], "unsupported_input")
            self.assertIn(ext, row["reason"])
            self.assertFalse(self.calls)

    def test_repeat_changes(self):
        record = self.check("different", "complete")
        self.assertFalse(record["deterministic"])
        self.assertEqual(record["differences"], ["copper_sha256"])
        a = record["runs"][0]
        b = dict(a, vias=2, violations=["short|a"])
        self.assertEqual(kb.compare([a, b])["differences"], ["vias", "violations"])

    def test_missing_pad_in_referee(self):
        baseline = {"groups": {"A": [["a"], ["b"]]}}
        final = {"groups": {"A": [["a"]]}, "report": {}}
        with self.assertRaisesRegex(ValueError, "Pad membership"):
            kb.evaluate({}, {}, baseline, final, {})

    def test_via_has_to_touch_a_common_layer(self):
        self.assertFalse(kb.via_in_pad(item("v"), [item("a", (2,)), item("b", position=(5, 5))]))
        self.assertTrue(kb.via_in_pad(item("v", (0, 2)), [item("a", (2,))]))

    def test_clearance_limit_and_component_identity(self):
        fault = dict(FAULT, type="clearance")
        kb.check_report(report(self.src, errors=[fault] * 498), self.src)
        with self.assertRaises(kb.TruncatedReport):
            kb.check_report(report(self.src, errors=[fault] * 499), self.src)
        source = dict(OPEN, items=[dict(uuid="t", pos=dict(x=0, y=2)), dict(uuid="b")])
        self.assertEqual(kb.identities([source], {"t": "a"}), ["unconnected_items|a|b"])

    def test_drc_caps_and_bad_board(self):
        for data in (report(self.src, errors=[FAULT] * kb.rt.DRC_TYPE_CAP),
                     report(self.src, [OPEN] * kb.rt._noswig().DRC_UNCONNECTED_CAP),
                     dict(report(self.src), truncated=True),
                     report(Path("other.kicad_pcb")), dict(report(self.src), violations=[{}])):
            with self.assertRaises(ValueError):
                kb.check_report(data, self.src)
        self.src.write_bytes(b"(kicad_pcb (via (at 1 1)))")
        with self.assertRaisesRegex(ValueError, "UUID"):
            kb.inventory(self.src)

    def test_complex_files(self):
        info = dict(licence="BSD", size_bytes={self.src.name: self.src.stat().st_size},
                    sha256={self.src.with_suffix(k).name: v for k, v in self.initial.items()})
        kb.verify_complex(self.src, info)
        with self.assertRaisesRegex(kb.Unsupported, "licence"):
            kb.verify_complex(self.src, dict(info, licence=None))
        with self.assertRaisesRegex(kb.Unsupported, "project hash"):
            kb.verify_complex(self.src, dict(info, sha256={self.src.name: self.initial[".kicad_pcb"]}))
        info["sha256"][self.src.name] = "0" * 64
        with self.assertRaisesRegex(kb.Unsupported, "SHA-256"):
            kb.verify_complex(self.src, info)
        self.src.write_bytes(b"version https://git-lfs.github.com/spec/v1\n")
        with self.assertRaisesRegex(kb.Unsupported, "Git LFS"):
            kb.verify_complex(self.src, info)

    def test_cli(self):
        tool = self.root / "tool"
        tool.mkdir()
        (tool / ("pfr.exe" if os.name == "nt" else "pfr")).write_bytes(b"engine")
        out = self.root / "out"
        with patch.dict(sys.modules, pcbnew=self.pcb, numpy=Mock(__version__="2")), \
                patch.object(kb.subprocess, "check_output", side_effect=["10.0.9", "", "0.5.0", "abc"]):
            status = kb.main(["--board", str(self.src), "--out", str(out), "--checkout", str(tool),
                              "--build", "cc -O2", "--timeout", "17", "--first-pass"])
        self.assertEqual(status, 0)
        settings = json.loads((out / "01-example/1/policy.json").read_bytes())
        self.assertEqual((settings["cycles"], settings["router"]), (1, {"iterations": 1}))
        self.assertFalse(settings["via_in_pad"])
        self.assertEqual(json.loads((out / "tool.json").read_bytes())["commit"], "abc")
        self.assertTrue(json.loads((out / "summary.json").read_bytes())["boards"][0]["deterministic"])
        for name, count in (("demos", 8), ("krt", 21), ("complex", 19)):
            self.assertEqual(len(kb.inputs(Mock(board=None, suite=name))), count)


class KiCadReferee(unittest.TestCase):
    def test_protected_copper_and_pad_groups(self):
        try:
            import pcbnew
        except ImportError:
            pcbnew = None
        if (not pcbnew or not shutil.which("kicad-cli")
                or pcbnew.GetBuildVersion().split("-")[0] != kb.KICAD
                or subprocess.check_output(["kicad-cli", "version"], text=True).strip() != kb.KICAD):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("The referee needs KiCad 10.0.9 and pcbnew")
            self.skipTest("Requires KiCad 10.0.9 and pcbnew")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "example.kicad_pcb"
            src.with_suffix(".kicad_pro").write_bytes(b'{"board": {}}')
            src.write_text("""(kicad_pcb (version 20241229) (generator "pcbnew")
              (net 1 "A")
              (gr_rect (start 0 0) (end 30 20) (layer "Edge.Cuts") (width 0.05))
              (zone (net 1) (net_name "A") (layer "B.Cu") (locked yes)
                (hatch edge 0.5) (connect_pads (clearance 0.2)) (min_thickness 0.2)
                (polygon (pts (xy 20 10) (xy 25 10) (xy 25 15) (xy 20 15))))
              (zone (net 0) (net_name "") (layer "F.Cu") (hatch edge 0.5)
                (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour not_allowed))
                (polygon (pts (xy 20 10) (xy 25 10) (xy 25 15) (xy 20 15))))
              (footprint "Test" (layer "F.Cu") (at 5 5)
                (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "A"))
                (pad "2" smd rect (at 5 0) (size 2 2) (layers "F.Cu") (net 1 "A"))
                (pad "3" smd rect (at 10 0) (size 2 2) (layers "F.Cu") (net 1 "A")))
              (via (locked yes) (at 5 5) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))
              (segment (locked yes) (start 5 5) (end 10 5) (width 0.3) (layer "F.Cu") (net 1))
              (segment (start 10 5) (end 15 5) (width 0.3) (layer "F.Cu") (net 1)))""", encoding="utf-8")
            stripped = kb.prepare(src, root, pcbnew)
            components = {}
            checked = kb.referee(stripped, pcbnew, components)
            self.assertEqual(sorted(map(len, checked["groups"]["A"])), [1, 2])
            self.assertEqual((checked["open_connections"], checked["tracks"], checked["length_nm"]),
                             (1, 1, 5_000_000))
            self.assertEqual((checked["vias"], checked["vias_in_pads"]), (1, 1))
            fixed, copper = kb.inventory(stripped)
            self.assertEqual(sum(n for s, n in fixed.items() if json.loads(s)[0] == "zone"), 2)
            self.assertEqual(sorted(obj[0] for obj in copper.values()), ["segment", "via"])
            connected = next(group for group in checked["groups"]["A"] if len(group) == 2)
            self.assertEqual({components[uid] for uid in copper}, {min(connected)})
            with self.assertRaisesRegex(ValueError, "protected copper"):
                kb.audit((fixed, copper), (fixed, {}), {})


class Retry(unittest.TestCase):
    def test_wall(self):
        grid = dict(size=[9, 3], wall=[[3, y] for y in range(3)], nets={"A": [[1, 1], [4, 1], [7, 1]]},
                    passes=3, expansions=500)
        with tempfile.TemporaryDirectory() as tmp:
            src, out = Path(tmp) / "grid.json", Path(tmp) / "out"
            kb.write(src, grid)
            self.assertEqual(kb.main(["--retry-grid", str(src), "--out", str(out)]), 0)
            result = json.loads((out / "retries.json").read_bytes())
        self.assertEqual(set(result["strategies"]), {"selective", "full", "restart_failed_first"})
        for rows in result["strategies"].values():
            self.assertEqual([r["open_connections"] for r in rows], [2, 2, 2])
        for rows in kb.retry_test(**dict(grid, wall=[]))["strategies"].values():
            self.assertEqual(rows[0]["open_connections"], 0)

    def test_conflict_and_budget(self):
        nets = {"free": [(0, 0), (1, 0)], "x": [(0, 3), (6, 3)], "y": [(3, 0), (3, 6)]}
        result = kb.retry_test([7, 7], nets, [], 3, 500)
        arms = result["strategies"]
        self.assertEqual(arms["full"][1]["order"], ["free", "x", "y"])
        self.assertEqual(arms["selective"][1]["order"], ["x", "y"])
        self.assertEqual(arms["restart_failed_first"][1]["order"], ["x", "y", "free"])
        for rows in arms.values():
            self.assertEqual(rows[0]["conflicts"], 1)
            self.assertEqual(sum(r["expansions"] for r in rows), rows[-1]["total_expansions"])
            self.assertLessEqual(rows[-1]["total_expansions"], 500)
        for rows in kb.retry_test([7, 7], nets, [], 3, 4)["strategies"].values():
            self.assertEqual(rows[0]["total_expansions"], 4)
            self.assertGreater(rows[0]["open_connections"], 0)
            self.assertEqual(len(rows), 1)


if __name__ == "__main__":
    unittest.main()
