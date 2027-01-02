# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 171. Replay the same track and pour requests offline and in a private PCB editor."""
import contextlib
import hashlib
import json
import os
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

_THIS_DIR = str(Path(__file__).resolve().parent)
if _THIS_DIR not in sys.path:
    sys.path.insert(0, _THIS_DIR)

import test_route_preview as fixture
from test_route_preview import hr_kicad, rp


def board_text(right, routed=False):
    """The old segment joins two pads. The two routes and the wider pour each close one open."""
    pads = [(10, 10, 1), (15, 10, 1), (25, 10, 1), (10, 20, 2), (25, 20, 2),
            (10, 5, 3), (25, 5, 3)]
    nets = ["", "SIG", "GND", "AUX"]
    body = [fixture._kicad_pad_fp(f"R{i}", x, y, n, nets[n], str(500 + i))
            for i, (x, y, n) in enumerate(pads, 1)]
    body.append(fixture._kicad_segment(10, 10, 15, 10, 1, "0001"))
    if routed:
        body.extend([fixture._kicad_segment(15, 10, 25, 10, 1, "0002"),
                     fixture._kicad_segment(10, 5, 25, 5, 3, "0003")])
    zone = fixture._kicad_zone(2, "GND", [(5, 16), (right, 16), (right, 30), (5, 30)], "0101")
    body.append(zone.replace("connect_pads (", "connect_pads yes ("))
    # Embedded test footprints have no external library to check.
    return fixture._kicad_board_shell(nets, "\n".join(body)).replace("Synthetic:Pad1", "Pad1")


def proposal(seed):
    before, after = board_text(22), board_text(28 + seed, routed=True)
    tracks = hr_kicad.diff_native_segments(before, after)
    zones = hr_kicad.diff_native_zones(before, after)
    return {key: tracks[key] + zones[key] for key in ("add", "remove")}


def expected_copper(right, routed=False):
    """Independent of the native delta and preview digests. All positions are in nm."""
    tracks = [fixture.make_track("SIG", "F.Cu", 10, 10, 15, 10)]
    if routed:
        tracks += [fixture.make_track("SIG", "F.Cu", 15, 10, 25, 10),
                   fixture.make_track("AUX", "F.Cu", 10, 5, 25, 5)]
    x = right * 1_000_000
    zone = dict(kind="zone", net="GND", layers=["F.Cu"], priority=0, name="",
                clearance=300000, min_thickness=250000, pad_connection="solid",
                outline=[[5000000, 16000000], [x, 16000000], [x, 30000000], [5000000, 30000000]])
    return tracks + [zone]


class ZoneReplay(unittest.TestCase):
    def request(self):
        folder = tempfile.mkdtemp(dir=self.root)
        path = os.path.join(folder, "review.kicad_pcb")
        self.live.save_copy(path)
        state = rp.begin_preview(self.live, inputs=lambda: rp.preview_inputs(settings={}),
                                 original_path=self.live.path(), copy_path=path)
        if self.editor:
            art = rp.prepare_kicad_preview_artifacts(path, folder, changes=self.changes)
            self.assertEqual(art["verification_errors"], [])
            self.assertEqual((art["zone_count_before"], art["zone_count_after"]), (1, 1))
        else:
            clean_drc = {
                "kicad_version": "10.0.9",
                "coordinate_units": "mm",
                "included_severities": ["error", "warning"],
                "violations": [],
                "unconnected_items": [],
            }
            art = dict(before_snapshot={"pads": [], "copper_items": self.before[:-1]},
                       after_snapshot={"pads": [], "copper_items": self.after[:-1]},
                       before_drc=clean_drc, after_drc=clean_drc,
                       zones_refilled=True, zone_count_before=1, zone_count_after=1, pour_count=1)
        preview = rp.build_route_preview("item171", "route_unrouted", **art,
                                         reviewed_changes=self.changes, board_revision=state["board_revision"])
        ctrl = rp.RoutePreviewController(preview, live=self.live, action="route_unrouted",
                                         initial_state=state, reviewed_changes=self.changes,
                                         original_path=self.live.path(), workdir=folder)
        ready = ctrl.check_apply_readiness()
        self.assertTrue(ready["can_apply"], ready)
        return ctrl

    def check_board(self, applied=False, *, drc=False):
        expected = self.after if applied else self.before
        if not self.editor:
            self.assertEqual(self.live.copper, expected)
            self.assertEqual(self.live.undo_stack, [self.before] if applied else [])
            self.assertEqual(len(self.live.commits), self.commits)
            self.assertEqual(self.live.saved_disk_writes, 0)
            return self.live.fingerprint()

        path = self.root / "readback.kicad_pcb"
        self.live.save_copy(str(path))
        raw = path.read_bytes()
        text = raw.decode("utf-8")
        self.assertCountEqual(hr_kicad.extract_native_segments(text), expected[:-1])
        self.assertEqual(hr_kicad.extract_native_zones(text), expected[-1:])
        self.assertEqual(self.source.read_bytes(), self.original)
        self.assertEqual([call[0] for call in self.trace.mock_calls],
                         ["begin_commit", "remove_items", "create_items", "push_commit"] * self.commits)
        if drc:
            report = self.root / "readback.json"
            subprocess.run(["kicad-cli", "pcb", "drc", "--refill-zones", "--format", "json",
                            "--output", str(report), str(path)], check=True, capture_output=True, text=True)
            findings = json.loads(report.read_text(encoding="utf-8"))
            self.assertEqual(findings["kicad_version"], self.version)
            self.assertEqual(findings["violations"], [])
            self.assertEqual(len(findings["unconnected_items"]), 0 if applied else 3)
        return hashlib.sha256(raw).hexdigest()

    def set_clearance(self, nm):
        if self.editor:
            project = self.editor.board.get_project()
            default, = project.get_net_classes()
            self.assertEqual(default.name, "Default")
            default.clearance = nm
            project.set_net_classes([default])
            self.assertEqual(project.get_net_classes()[0].clearance, nm)
        else:
            default = {"name": "Default", "clearance": nm / 1e6}
            self.live.editor_pro_rules = {"net_settings": {"classes": [default]}}

    def replay(self, seed):
        self.after = expected_copper(28 + seed, routed=True)
        self.changes = proposal(seed)
        actions = ["cancel", "discard", "rules", "commit"]
        random.Random(seed).shuffle(actions)
        initial = self.check_board()
        for action in actions:
            with self.subTest(seed=seed, action=action):
                ctrl = self.request()
                self.assertEqual(self.check_board(), initial)
                if action == "commit":
                    self.assertEqual(self.check_board(drc=True), initial)
                    fingerprint = self.live.fingerprint()
                    result = ctrl.apply()
                    self.assertTrue(result["applied"], result)
                    self.assertEqual((result["created"], result["removed"]), (3, 1))
                    self.commits += 1
                    applied = self.check_board(applied=True, drc=True)
                    self.assertNotEqual(applied, initial)
                    again = ctrl.apply()
                    self.assertFalse(again["applied"])
                    self.assertIn("already applied", again["message"])
                    self.assertEqual(self.check_board(applied=True), applied)
                    if self.editor:
                        created = self.trace.create_items.call_args.args[0]
                        removed = self.trace.remove_items.call_args.args[0]
                        self.assertCountEqual([type(it).__name__ for it in created], ["Track", "Track", "Zone"])
                        self.assertEqual([type(it).__name__ for it in removed], ["Zone"])
                        self.editor.undo()
                    else:
                        self.live.undo()
                    self.assertEqual(self.check_board(drc=True), initial)
                    self.assertEqual(self.live.fingerprint(), fingerprint)
                elif action == "rules":
                    self.set_clearance(260000)
                    self.assertEqual(self.check_board(), initial)
                    stale = ctrl.apply()
                    self.assertFalse(stale["applied"])
                    self.assertTrue(stale["stale"])
                    self.assertIn("board setup rules in KiCad changed", stale["message"])
                    self.assertEqual(self.check_board(), initial)
                    self.set_clearance(200000)
                    self.assertFalse(ctrl.apply()["applied"])
                elif action == "cancel":
                    rp.cancel_preview(self.live, ctrl.initial_state)
                    cancelled = ctrl.apply()
                    self.assertFalse(cancelled["applied"])
                    self.assertTrue(cancelled["stale"])
                    self.assertIn("cancelled", cancelled["message"])
                else:
                    self.assertEqual(ctrl.discard()["status"], "discarded")
                    discarded = ctrl.apply()
                    self.assertFalse(discarded["applied"])
                    self.assertIn("already discarded", discarded["message"])
                self.assertEqual(self.check_board(), initial)
        return initial

    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.before = expected_copper(22)
        self.editor = None
        self.commits = 0

    def test_offline_replay(self):
        for seed in range(16):
            self.live = fixture.StatefulMockLive(copper=expected_copper(22))
            self.commits = 0
            self.set_clearance(200000)
            self.replay(seed)

    @unittest.skipUnless(os.environ.get("KR_REQUIRE_LIVE") == "1", "Set KR_REQUIRE_LIVE=1 for PCB editor IPC")
    def test_editor_replay(self):
        from ipc_headless_check import Editor

        self.source = self.root / "item171.kicad_pcb"
        self.original = board_text(22).encode("utf-8")
        self.source.write_bytes(self.original)
        fixture._write_project_pro(str(self.source))
        self.editor = Editor(str(self.source), str(self.root))
        self.addCleanup(self.editor.stop)
        self.version = self.editor.start().split()[0]
        self.assertEqual(self.version, subprocess.check_output(["kicad-cli", "version"], text=True).strip())
        self.assertTrue(self.editor.socket.startswith("ipc:///"))
        self.live = hr_kicad.LiveBoard(self.editor.kicad)
        self.assertEqual(self.editor.board.get_project().get_net_classes()[0].clearance, 200000)
        self.trace = mock.Mock()
        # Observe the real IPC calls, including any attempted write on a rejected request.
        with contextlib.ExitStack() as stack:
            board = self.live.board
            for name in ("begin_commit", "remove_items", "create_items", "push_commit", "drop_commit"):
                spy = stack.enter_context(mock.patch.object(board, name, wraps=getattr(board, name)))
                self.trace.attach_mock(spy, name)
            original_hash = self.check_board()
            for seed in range(16):
                digest = self.replay(seed)
                self.assertEqual(digest, original_hash)
                self.assertEqual(self.commits, seed + 1)
                print(f"KiCad {self.version} seed={seed} restored_sha256={digest}", flush=True)


if __name__ == "__main__":
    unittest.main()
