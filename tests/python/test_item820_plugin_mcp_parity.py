# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline editor, adversarial review, single-undo and live stdio contracts."""
import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace as NS
import unittest
from unittest import mock

PLUGIN = Path(__file__).resolve().parents[2] / "kicad_plugin" / "hyperroute_ipc"
sys.path.insert(0, str(PLUGIN))
import ai_copilot as ai
import mcp_onboarding_bridge as bridge


SHA = "a" * 64
ROI = (0, 0, 5, 6, "F.Cu")


def point(x, y):
    return NS(x=x * 1000000, y=y * 1000000)


class Live:
    digest = SHA

    def __init__(self):
        self.board = mock.Mock()
        self.board.get_nets.return_value = [NS(name="GND"), NS(name="CLK")]
        self.board.get_shapes.return_value = [NS(id=NS(value="edge"))]
        self.board.get_item_bounding_box.return_value = [NS(pos=point(0, 0), size=point(20, 10))]
        self.board.get_pads.return_value = [
            NS(id=NS(value=uid), position=point(x, 3), padstack=NS(layers=[layer]))
            for uid, x, layer in (("p1", 2, 0), ("p2", 8, 0), ("p3", 3, 31))]
        self.focus_connection = mock.Mock()
        self.pan_and_zoom = mock.Mock(return_value={"supported": True})
        self.parts = [dict(ref="U1", id="u", pads=[
            dict(name="A-1", id="p1", net="GND"), dict(name="2", id="p2", net="CLK")]),
            dict(ref="R1", id="r", pads=[dict(name="1", id="p3", net="GND")])]

    def fingerprint(self):
        return self.digest

    def edge_cut_ids(self):
        return ["edge"]

    def selection(self):
        return {"GND"}, {"U1"}

    def footprints(self):
        return self.parts

    def layers_by_name(self):
        return {"F.Cu": 0, "B.Cu": 31}

    def copper_records(self):
        return [dict(id="t", kind="track", layer="F.Cu", net="GND",
                     start=[1000000, 2000000], end=[9000000, 2000000]),
                dict(id="v", kind="via", layer_span=["F.Cu", "B.Cu"], net="GND", pos=[2000000, 4000000]),
                dict(id="b", kind="track", layer="B.Cu", net="CLK", start=[0, 0], end=[0, 10])]


class CanvasTests(unittest.TestCase):
    def setUp(self):
        self.live = Live()
        self.worker = mock.Mock(badge=ai.LOCAL)
        self.render = mock.Mock()
        self.ctrl = ai.PluginCopilotController(
            self.live, self.worker, finding=dict(id="f", nets=["GND"], location_mm=dict(x_mm=1, y_mm=9)),
            lasso=dict(selection=ROI), render=self.render)

    def test_click_to_zoom_exact_ids_and_clipped_viewport(self):
        c = self.ctrl
        for link, ids in (("[pad:U1-A-1]", ["p1"]), ("[net:GND]", ["p1", "p3", "t", "v"]),
                          ("[ref:R1]", ["r"])):
            self.assertTrue(c.jump(link, c.focus))
            self.live.focus_connection.assert_called_with(ids, None)
        c.zoom_finding(dict(refdes="U1", pad="2", net="CLK"))
        self.live.focus_connection.assert_called_with(["p2"], None)
        c.jump("[finding:f]", c.focus)
        self.live.focus_connection.assert_called_with(["p1", "p3", "t", "v"], dict(
            center_mm=dict(x_mm=1, y_mm=9),
            zoom_bbox_mm=dict(x_min_mm=0, y_min_mm=7, x_max_mm=3, y_max_mm=10)))
        c.zoom_finding(dict(x_mm=10, y_mm=5, layer="B.Cu"))
        self.assertEqual(self.live.pan_and_zoom.call_args.args[0]["layer"], "B.Cu")
        self.live.pan_and_zoom.return_value = {"supported": False}
        c.zoom_finding(dict(x_mm=2, y_mm=3, layer="F.Cu"))
        self.live.focus_connection.assert_called_with(["p1"], None)
        with self.assertRaisesRegex(ValueError, "viewport"):
            c.zoom_finding(dict(x_mm=2, y_mm=3, layer="B.Cu"))

    def test_unknown_ambiguous_outside_or_stale_never_focus(self):
        for bad in ({}, dict(ref="X1"), dict(pad="1"), dict(ref="R1", net="CLK"),
                    dict(ref="U1", pad="2", net="GND"), dict(net="unknown"), dict(net=""),
                    dict(board_sha256="", ref="U1"), dict(nets="GND"), dict(layer="x", ref="R1"),
                    dict(x_mm=True, y_mm=1), dict(x_mm=20.01, y_mm=1), dict(x_mm=0),
                    dict(x_mm=0, y_mm=float("nan"))):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                self.ctrl.zoom_finding(bad)
        self.live.parts.append(self.live.parts[0])
        with self.assertRaises(ValueError):
            self.ctrl.zoom_finding(dict(ref="U1"))
        self.live.board.get_shapes.return_value = []
        with self.assertRaisesRegex(ValueError, "outline"):
            self.ctrl.zoom_finding(dict(x_mm=0, y_mm=0))
        self.live.focus_connection.assert_not_called()
        self.live.pan_and_zoom.assert_not_called()

    def infer(self, request, callback, **options):
        self.request = request
        callback(self.reply)
        return {"cancelled": False}

    def test_lasso_only_scoped_metadata_and_verified_anchors(self):
        c = self.ctrl
        self.reply = '[{"item":0,"text":"Inspect pad"}]'
        self.worker.infer_stream.side_effect = self.infer
        text, badge = c.inspect_selection()
        self.assertEqual(badge, ai.ESTIMATE)
        self.assertIn("[anchor:0]", text)
        scope = json.loads(self.request["prompt"].splitlines()[2])
        self.assertEqual(scope["bounds_mm"], list(ROI[:4]))
        self.assertEqual(len(scope["items"]), 3)
        for outside in ("R1", "CLK", "B.Cu", "9.0"):
            self.assertNotIn(outside, self.request["prompt"])
        anchor = self.render.call_args.args[0][0]["anchor"]
        self.assertEqual(anchor["board_sha256"], SHA)
        self.assertTrue(c.jump("[anchor:0]", c.focus))
        self.live.board.begin_commit.assert_not_called()
        self.worker.infer_vision.side_effect = self.infer
        c.visual_lasso(ROI, self.render, image=(2, 1, bytes(8)), projector=("model", SHA))
        self.assertEqual(self.request["rgba_hex"], "00" * 8)
        self.assertEqual(self.request["roi_bounds_mm"], list(ROI[:4]))
        self.assertNotIn("image_path", self.request)
        self.assertNotIn("CLK", self.request["geometry_context"])

    def test_lasso_focus_uses_one_track_and_rejects_unknown_ids(self):
        self.reply = '[{"item":0,"text":"Check the track"}]'
        self.worker.infer_stream.side_effect = self.infer
        self.ctrl.visual_lasso((4, 1, 5, 4, "F.Cu"), self.render)
        anchor = self.render.call_args.args[0][0]["anchor"]
        self.ctrl.zoom_finding(anchor)
        self.assertEqual(self.live.focus_connection.call_args.args[0], ["t"])
        for bad in [dict(object_uuid="other"), dict(object_uuid="t", net="GND")]:
            with self.assertRaises(ValueError):
                self.ctrl.zoom_finding(bad)

    def test_copy_review_links_only_known_items_and_preserves_original(self):
        import route_preview
        with tempfile.TemporaryDirectory() as tmp:
            original = Path(tmp) / "board.kicad_pcb"
            original.write_text("original")
            original.with_suffix(".kicad_dru").write_text("rules")
            self.live.path = lambda: str(original)
            self.live.kicad_binary = lambda name: name
            self.live.save_copy = lambda path: Path(path).write_text("unsaved")

            def check(board, report, **kwargs):
                self.assertEqual(Path(board).read_text(), "unsaved")
                self.assertEqual(Path(board).with_suffix(".kicad_dru").read_text(), "rules")
                issue = dict(severity="error", type="clearance", description="Too close")
                return dict(violations=[dict(issue, items=[dict(uuid="t")])], unconnected_items=[issue])

            with mock.patch.object(route_preview, "_run_kicad_drc", check):
                text, badge = self.ctrl.review_selection()
            self.assertEqual(badge, ai.SOLVER)
            self.assertIn("2 issues", text)
            self.assertIn("[anchor:0]", text)
            self.assertTrue(self.ctrl.jump("[anchor:0]", self.ctrl.focus))
            self.assertEqual(self.live.focus_connection.call_args.args[0], ["t"])
            self.assertEqual(original.read_text(), "original")
            self.live.path = lambda: None
            with self.assertRaises(ValueError):
                self.ctrl.review_board()

    def test_lasso_clips_tracks_with_both_ends_outside(self):
        self.live.copper_records = lambda: [
            dict(layer="F.Cu", net="GND", start=[0, 2000000], end=[15000000, 2000000]),
            dict(layer="F.Cu", net="CLK", start=[0, 9000000], end=[15000000, 9000000]),
            dict(layer="F.Cu", net="CLK", start=[0, 0], end=[1000000, 1000000])]
        items = self.ctrl.canvas.crop((4, 1, 5, 4, "F.Cu"))["items"]
        self.assertEqual(len(items), 1)
        self.assertEqual(items[0]["segment_mm"], [[4, 2], [5, 2]])

    def test_offline_lasso_uses_the_live_selection_on_the_active_layer(self):
        live = self.live
        live.selected_graphics = lambda: []
        live.board.get_selection.return_value = [object()]
        live.board.get_active_layer.return_value = 0
        ctrl = ai.PluginCopilotController(live, ai.NativeWorkerBridge(), render=self.render)
        text, badge = ctrl.inspect_selection()
        self.assertIn("Local geometry only", text)
        self.assertIn("[anchor:0]", text)
        self.assertEqual(badge, ai.UNKNOWN)
        self.render.assert_called_once()
        live.board.get_item_bounding_box.return_value = [None]
        with self.assertRaisesRegex(ValueError, "bounds"):
            ctrl.inspect_selection()
        live.board.get_selection.return_value = []
        with self.assertRaisesRegex(ValueError, "Select"):
            ctrl.inspect_selection()

    def test_default_lasso_uses_kicad_selected_graphics(self):
        self.live.selected_graphics = mock.Mock(return_value=[
            dict(layer="F.Cu", points_mm=[[0, 0], [5, 6], [1, 3]])])
        self.ctrl.lasso = None
        self.reply = "[]"
        self.worker.infer_stream.side_effect = self.infer
        self.ctrl.inspect_selection()
        self.assertEqual(json.loads(self.request["prompt"].splitlines()[2])["bounds_mm"], [0, 0, 5, 6])
        self.live.selected_graphics.return_value = []
        self.live.board.get_selection.return_value = []
        with self.assertRaises(ValueError):
            self.ctrl.inspect_selection()

    def test_lasso_rejects_injected_anchors_stale_cancelled_and_bad_crop(self):
        c = self.ctrl
        for box in ((1, 1, 1, 1, "F.Cu"), (0, 0, 3, 5, "X"), (-1, 0, 3, 5, "F.Cu"),
                    (10, 7, 11, 8, "F.Cu")):
            with self.assertRaises(ValueError):
                c.visual_lasso(box, self.render)
        with self.assertRaises(ValueError):
            c.visual_lasso(ROI, self.render, image=(2, 2, b""), projector=("m", SHA))
        self.worker.infer_stream.assert_not_called()
        self.worker.infer_stream.return_value = {"cancelled": True}
        with self.assertRaises(ai.WorkerError):
            c.inspect_selection()
        self.worker.infer_stream.side_effect = self.infer
        for self.reply in ('{}', '[{"item":true,"text":"x"}]', '[{"item":-1,"text":"x"}]',
                           '[{"item":0,"text":"[net:CLK]"}]', '[{"item":1,"x_mm":9,"text":"x"}]',
                           '[{"item":1,"text":"ok"},{"item":99,"text":"bad"}]'):
            with self.assertRaises(ai.WorkerError):
                c.inspect_selection()

        def stale(payload, callback):
            self.live.digest = "b" * 64
            callback("[]")
            return dict(cancelled=False)

        self.worker.infer_stream.side_effect = stale
        with self.assertRaisesRegex(ValueError, "Stale"):
            c.inspect_selection()
        self.render.assert_not_called()

    def test_red_team_severity_thresholds_missing_measurements_and_anchor(self):
        row = dict(board_sha256=SHA, anchor=dict(ref="U1"), drop_mv=80, max_drop_mv=50,
                   plane_splits=1, unprotected_inputs=2, junction_c=101, max_junction_c=100,
                   clearance_mm=0.15, required_mm=0.2, pin_conflicts=1, obsolete_parts=1)
        c = self.ctrl
        c.measurements = [row]
        cards = c.red_team([row])
        self.assertEqual([x["severity"] for x in cards], ["critical"] * 3 + ["high"] * 3 + ["warning"])
        self.assertEqual({x["rule"] for x in cards},
                         {"power", "thermal", "clearance", "return", "esd", "pinmux", "supply"})
        self.assertEqual(c.review_selection(), c.review_selection())
        c.jump("[anchor:0]", c.focus)
        self.live.focus_connection.assert_called_with(["u"], None)
        missing = dict(board_sha256=SHA, anchor=dict(ref="R1"), pin_conflicts=0)
        self.assertEqual([x["severity"] for x in c.red_team([missing])], ["unassessed"] * 6 + ["pass"])
        self.assertEqual(c.red_team([row, missing]), c.red_team([missing, row]))
        for change in (dict(plane_splits=0.5), dict(max_drop_mv=float("nan")),
                       dict(board_sha256="other"), dict(anchor=dict(ref="missing"))):
            with self.assertRaises(ValueError):
                c.red_team([dict(row, **change)])

    def test_bom_citation_hash_limits_missing_and_nonlocal(self):
        row = dict(ref="U1", mpn="P-23", voltage=4, current=2, thermal=100)
        pdf = b"%PDF-1.7\nfixture"
        rating = dict(page=2, bbox=[0, .2, 1, .7], max=4)
        source = dict(sha256=hashlib.sha256(pdf).hexdigest(), pages=2, voltage=rating,
                      current=dict(rating, max=1.5), thermal=dict(rating, max=120))
        with tempfile.TemporaryDirectory() as tmp:
            def read(entry=row):
                return self.ctrl.check_bom([entry], tmp, {"P-23": source})[0]["ratings"]
            self.assertEqual({x["status"] for x in read().values()}, {"unassessed"})
            missing = self.ctrl.check_bom([row], Path(tmp) / "missing", {})
            self.assertEqual(missing[0]["ratings"]["voltage"]["status"], "unassessed")
            file = Path(tmp) / "P-23.pdf"
            file.write_bytes(pdf)
            index = Path(tmp) / "bom.json"
            payload = dict(entries=[row], index={"P-23": source}, board_sha256=SHA)
            index.write_text(json.dumps(payload))
            text, _ = self.ctrl.verify_index(index)
            self.assertIn("[ref:U1]", text)
            self.assertIn("exceeded", text)
            index.write_text(json.dumps(dict(payload, board_sha256="b" * 64)))
            with self.assertRaises(ValueError):
                self.ctrl.verify_index(index)
            ratings = read()
            self.assertEqual([r["status"] for r in ratings.values()], ["pass", "exceeded", "pass"])
            self.assertEqual(ratings["thermal"]["bbox"], rating["bbox"])
            self.assertEqual(ratings["current"]["page"], 2)
            for invalid in (dict(page=True), dict(page=3), dict(bbox=[0, 0, 3, 1]), dict(max=-1)):
                with mock.patch.dict(rating, invalid), self.assertRaises(ValueError):
                    read()
            for invalid in (dict(mpn="../P-23"), dict(mpn="https://invalid"), dict(ref="R99")):
                with self.assertRaises(ValueError):
                    read(dict(row, **invalid))
            file.write_bytes(pdf + b"changed")
            self.assertEqual(read()["current"]["status"], "unassessed")
            file.write_bytes(b"html")
            self.assertEqual(read()["current"]["status"], "unassessed")
            if os.name != "nt":
                file.unlink()
                file.symlink_to(Path(tmp) / "other")
                self.assertEqual(read()["voltage"]["status"], "unassessed")


class Adapter:
    document = "board"

    def __init__(self):
        self.editor = mock.Mock()
        self.state = {"width": 1}
        self.editor.begin_commit.side_effect = self.snapshot
        self.editor.drop_commit.side_effect = self.restore
        self.drc = mock.Mock(return_value=["old"])
        self.write = mock.Mock(side_effect=self.stage)

    def restore(self, state):
        self.state = state

    def snapshot(self):
        return copy.deepcopy(self.state)

    def simulate(self, state, edit):
        state.update(edit)
        return state

    def stage(self, edit):
        self.state.update(edit)
        return True


class GhostTests(unittest.TestCase):
    def setUp(self):
        self.host = Adapter()
        self.diff = ai.GhostDiff(self.host)
        self.edit = dict(width=2)

    def approved(self):
        self.diff.preview("board", self.edit)
        return self.diff.approve(user_approved=True)

    def test_preview_isolated_approval_single_use_and_undo(self):
        for document in ("board", "schematic"):
            self.host.document = document
            proposal = dict(document=document, edit=self.edit)
            c = ai.PluginCopilotController(Live(), None, edit_adapter=self.host, proposal=proposal)
            with self.assertRaises(ValueError):
                c.approve_patch(user_approved=True)
            self.assertIn("Ghost Diff", c.preview_patch()[0])
            with self.assertRaises(ValueError):
                c.apply_patch()
            self.host.write.assert_not_called()
            c.preview_patch()
            token = c.approve_patch(user_approved=True)
            self.assertEqual(c.apply_patch(token)[1], ai.SOLVER)
            self.assertEqual(self.host.state["width"], 2)
            self.host.editor.push_commit.assert_called_once_with({"width": 1}, "HyperRoute Auto-Fix")
            self.assertEqual(self.host.drc.call_count, 7)
            self.host.restore(self.host.editor.push_commit.call_args.args[0])
            with self.assertRaises(ValueError):
                c.apply_patch(token)
            self.host = Adapter()

    def test_reject_implicit_wrong_discarded_or_replayed_approval(self):
        for doc, edit in (("unknown", self.edit), ("board", {}), ("board", dict(width=1)),
                          ("schematic", self.edit)):
            with self.assertRaises(ValueError):
                self.diff.preview(doc, edit)
        self.diff.preview("board", self.edit)
        with self.assertRaises(ValueError):
            self.diff.approve(user_approved=1)
        token = self.approved()
        for wrong in (object(), token, None):
            with self.assertRaises(ValueError):
                self.diff.apply(wrong)
        token = self.approved()
        self.diff.discard()
        with self.assertRaises(ValueError):
            self.diff.apply(token)
        self.host.editor.begin_commit.assert_not_called()

    def test_display_and_input_mutation_cannot_change_approved_edit(self):
        card = self.diff.preview("board", self.edit)
        card["after"]["width"] = self.edit["width"] = 10
        self.diff.apply(self.diff.approve(user_approved=True))
        self.assertEqual(self.host.state, dict(width=2))

    def test_preview_blocks_replacement_and_duplicate_before_approval(self):
        for result in (["new"], ["old", "old"], None):
            self.host.drc.side_effect = [["old"], result]
            with self.assertRaises(ValueError):
                self.diff.preview("board", self.edit)
            with self.assertRaises(ValueError):
                self.diff.approve(user_approved=True)
        self.host.drc.side_effect = [["old", "old"], ["old"]]
        card = self.diff.preview("board", self.edit)
        self.assertEqual(card["drc"], dict(before=2, after=1, resolved=["old"], new=[]))
        self.host.editor.begin_commit.assert_not_called()

    def test_no_commit_when_drc_unknown_new_replaced_duplicate_or_stale(self):
        for result in (None, True, [""], ["new"], ["old", "old"]):
            token = self.approved()
            self.host.drc.side_effect = [["old"], result]
            with self.assertRaises(ValueError):
                self.diff.apply(token)
            self.host.drc.side_effect = None
        token = self.approved()
        self.host.state["width"] = 3
        with self.assertRaisesRegex(ValueError, "Stale"):
            self.diff.apply(token)
        self.host.editor.begin_commit.assert_not_called()
        self.host.write.assert_not_called()

    def test_undo_group_required_and_every_failed_stage_drops(self):
        with mock.patch.object(self.host.editor, "drop_commit", None), self.assertRaises(ValueError):
            self.diff.apply(self.approved())
        with mock.patch.object(self.host.editor, "begin_commit", return_value=None), self.assertRaises(RuntimeError):
            self.diff.apply(self.approved())
        self.host.write.assert_not_called()
        for failure in ("exception", "partial", "wrong", "regression", "verify", "push", "refused"):
            with self.subTest(failure=failure):
                host = Adapter()
                self.diff = ai.GhostDiff(host)
                if failure in ("exception", "partial", "wrong"):
                    def fail(edit):
                        host.state["width"] = 5
                        if failure == "exception":
                            raise OSError("IPC failed")
                        return failure == "wrong"
                    host.write.side_effect = fail
                elif failure in ("verify", "regression"):
                    host.drc.side_effect = [[], [], [], [], OSError("DRC") if failure == "verify" else ["new"]]
                elif failure == "push":
                    host.editor.push_commit.side_effect = OSError("rejected")
                else:
                    host.editor.push_commit.return_value = False
                with self.assertRaises((OSError, RuntimeError)):
                    self.diff.apply(self.approved())
                host.editor.drop_commit.assert_called_once_with(dict(width=1))
                self.assertEqual(host.state, dict(width=1))

    def test_unconfirmed_rollback_is_not_reported_as_success(self):
        self.host.editor.drop_commit.side_effect = None
        self.host.editor.drop_commit.return_value = False
        self.host.editor.push_commit.side_effect = OSError("lost")
        with self.assertRaisesRegex(RuntimeError, "rollback unconfirmed"):
            self.diff.apply(self.approved())


class OnboardingTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="test project ")
        self.addCleanup(folder.cleanup)
        self.project = Path(folder.name)
        (self.project / "sample.txt").write_bytes(b"local project")

    def test_live_stdio_health_check(self):
        # Retain Popen's public exit status as evidence that run reaped this child.
        children = []
        spawn = subprocess.Popen

        def record(*args, **kwargs):
            child = spawn(*args, **kwargs)
            children.append(child)
            return child

        with mock.patch.object(subprocess, "Popen", record):
            report = bridge.health_check(self.project)
        self.assertEqual([child.returncode for child in children], [0])
        self.assertTrue(all(s.closed for s in (children[0].stdin, children[0].stdout, children[0].stderr)))
        self.assertTrue(report["read_only"])
        self.assertIn(report["probe"], report["tools"])
        self.assertEqual(report["transport"], "stdio")
        budget = report["discovery"]
        self.assertEqual(budget["tokens"], max((budget["bytes"] + 3) // 4, budget["words"]))
        self.assertLess(budget["tokens"], 2000)
        self.assertNotIn("sample.txt", str(report))
        self.assertEqual(list(self.project.iterdir()), [self.project / "sample.txt"])

    def test_configs_round_trip_and_match_launch(self):
        command = bridge._command(self.project)
        self.assertEqual(command[0], str(Path(sys.executable).resolve()))
        self.assertEqual(command[4], str((PLUGIN.parents[1] / "tools/hyperroute_mcp_server.py").resolve()))
        self.assertEqual(command[-4:], ["--project", str(self.project.resolve()), "--compact", "--read-only"])
        for client in bridge.CLIENTS:
            raw = bridge.export_config(client, self.project)
            self.assertEqual(raw, bridge.export_config(client, self.project / "."))
            self.assertNotIn("://", raw)
            self.assertNotIn("--allow-writes", raw)
            if client == "codex":
                if sys.version_info >= (3, 11):
                    import tomllib
                    cfg = tomllib.loads(raw)["mcp_servers"]["hyperroute"]
                else:
                    cfg = dict((k, json.loads(v)) for k, v in
                               (line.split(" = ") for line in raw.splitlines()[1:]))
            elif client == "vscode":
                cfg = json.loads(raw)["servers"]["hyperroute"]
                self.assertEqual(cfg["type"], "stdio")
            elif client == "stdio":
                cfg = json.loads(raw)
            else:
                cfg = json.loads(raw)["mcpServers"]["hyperroute"]
            self.assertEqual([cfg["command"], *cfg["args"]], command)

    def test_no_remote_uris_or_unvalidated_client(self):
        with mock.patch.object(subprocess, "run") as run:
            for path in ("relative", "https://invalid/project", "file:/tmp", "//server/share", r"\\host\share",
                         "tcp:123", "ssh:user@host", "file\nname", "${workspaceFolder}", "%TEMP%"):
                with self.subTest(path=path), self.assertRaises(ValueError):
                    bridge.export_config("codex", path)
                with self.assertRaises(ValueError):
                    bridge.health_check(path)
            with mock.patch.object(bridge, "_SERVER", "ws://invalid"), self.assertRaises(ValueError):
                bridge.health_check(self.project)
            with self.assertRaises(ValueError):
                bridge.export_config("unsupported", self.project)
            with self.assertRaises(ValueError):
                bridge.health_check(self.project / "sample.txt")
            with self.assertRaises(ValueError):
                bridge.health_check(self.project, timeout=0)
            run.assert_not_called()

    def test_budget_strict_boundary_and_words(self):
        self.assertEqual(bridge.discovery_budget(b"x" * 7996)["tokens"], 1999)
        for data in (b"x" * 7997, b"x " * 2000, b""):
            with self.assertRaises(ValueError):
                bridge.discovery_budget(data)

    def test_untrusted_or_incomplete_json_rpc_responses(self):
        good = subprocess.run(bridge._command(self.project), input=b"", capture_output=True, check=True)
        with mock.patch.object(subprocess, "run", return_value=good) as run:
            with self.assertRaisesRegex(ValueError, "frames"):
                bridge.health_check(self.project)
        args, options = run.call_args
        self.assertNotIn("PATH", options["env"])
        self.assertEqual([json.loads(line)["method"] for line in options["input"].splitlines()],
                         ["initialize", "notifications/initialized", "tools/list", "tools/call"])
        wire = subprocess.run(*args, **options).stdout
        lines = wire.splitlines(keepends=True)
        for index, key, value in ((0, "protocolVersion", "other"), (1, "tools", []),
                                  (1, "tools", [{}]), (1, "nextCursor", "more"),
                                  (2, "isError", True), (2, "structuredContent", {"read_only": False})):
            frames = lines.copy()
            parsed = json.loads(frames[index])
            parsed["result"][key] = value
            frames[index] = json.dumps(parsed, separators=(",", ":")).encode() + b"\n"
            good.stdout = b"".join(frames)
            with mock.patch.object(subprocess, "run", return_value=good), self.assertRaises(ValueError):
                bridge.health_check(self.project)
        for line in (b'{"id":1,"id":2}', b'{"jsonrpc":"2.0","id":true,"result":{}}',
                     b'{"jsonrpc":"2.0","id":1,"error":{}}'):
            with self.assertRaises(ValueError):
                bridge._result(line, 1)

    def test_timeout_reaps_child(self):
        with self.assertRaises(subprocess.TimeoutExpired):
            bridge.health_check(self.project, timeout=1e-6)


if __name__ == "__main__":
    unittest.main()
