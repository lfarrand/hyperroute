# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline selected-region and workflow tests. No KiCad process required."""
import sys
import unittest
from dataclasses import replace
from pathlib import Path
from types import SimpleNamespace as Obj
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "kicad_plugin" / "hyperroute_ipc"))
import hr_kicad
import route_selected_region as region


def point(x, y):
    return Obj(x=x, y=y)


def box(x, y, w, h):
    return Obj(pos=point(x, y), size=point(w, h))


def track(net, a, b, width=2):
    return Obj(start=point(*a), end=point(*b), width=width, net=Obj(name=net))


class Board:
    def __init__(self):
        self.selection = [Obj(bounds=box(0, 0, 1, 1)), Obj(bounds=box(8, 9, 2, 1))]
        self.pads = [Obj(net=Obj(name=n), bounds=box(x, 5, 4, 4))
                     for n, x in (("PAD", -4), ("", 5), ("OUT", 11))]
        self.tracks = [track("LINE", (-3, 5), (16, 5)), track("MISS", (9, -8), (18, 1)),
                       track("GRAZE", (-9, 11), (20, 11)), track("PAD", (3, 4), (4, 5)),
                       Obj(net=Obj(name="ARC"), mid=point(0, 0), bounds=box(4, 4, 2, 2))]
        self.vias = [Obj(net=Obj(name=n), position=point(x, y), diameter=4)
                     for n, x, y in (("VIA", 12, 5), ("CORNER", 12, 12))]
        self.events = []

    def get_item_bounding_box(self, items):
        return [i.bounds for i in items]

    def get_selection(self):
        return self.selection

    def get_layer_name(self, layer):
        return layer

    def get_pads(self):
        return self.pads

    def get_tracks(self):
        return self.tracks

    def get_vias(self):
        return self.vias

    def begin_commit(self):
        self.events.append("begin")
        return 9

    def remove_items(self, items):
        self.events.append(("remove", items))

    def create_items(self, items):
        self.events.append(("create", items))
        return items

    def push_commit(self, token, message):
        self.events.append(("push", token, message))

    def drop_commit(self, token):
        self.events.append(("drop", token))


class RegionTests(unittest.TestCase):
    def setUp(self):
        self.board = Board()
        self.live = hr_kicad.LiveBoard(Obj(get_board=lambda: self.board))
        self.live.fingerprint = Mock(return_value="rev1")
        self.live.plan = Mock(return_value=(["new"], ["old"], ["inspect"]))
        self.live._capture_created_items = Mock()

    def test_selection(self):
        self.assertEqual(region.selected_box(self.board), (0, 0, 10, 10))
        self.assertEqual(region.candidate_nets(self.board), ("ARC", "GRAZE", "LINE", "PAD", "VIA"))
        self.assertEqual(region.candidate_nets(self.board, (50, 50, 44, 44)), ())
        self.board.pads.clear()
        self.board.tracks.clear()
        self.assertEqual(region.candidate_nets(self.board), ("VIA",))

    def test_rectangle(self):
        rect = Obj(layer="User.Drawings", top_left=point(0, 10), bottom_right=point(10, 0))
        self.board.selection = [rect]
        self.assertEqual(region.selected_box(self.board), (0, 0, 10, 10))
        self.assertIn("LINE", region.candidate_nets(self.board))
        rect.layer = "F.Cu"
        with self.assertRaises(ValueError):
            region.selected_box(self.board)

    def test_empty_and_incomplete(self):
        self.board.selection = []
        with self.assertRaises(ValueError):
            region.selected_box(self.board)
        with self.assertRaises(ValueError):
            region.RegionBoard(self.live, (50, 50, 45, 45))
        self.board.selection = [Obj(bounds=None)]
        with self.assertRaises(ValueError):
            region.selected_box(self.board)
        self.assertFalse(self.board.events)

    def test_apply_once(self):
        live = region.RegionBoard(self.live)
        self.assertIs(live.board, self.board)
        self.assertEqual(live.selection(), (set(live.nets), set()))
        diff = live.preview({"add": [{"net": "LINE"}], "remove": [{"net": "PAD"}]})
        self.assertIn("not confined", diff.notes[0])
        self.assertEqual(diff.create, ("new",))
        self.assertEqual(diff.remove, ("old",))
        self.assertFalse(self.board.events)
        self.assertEqual(live.commit(diff), (1, 1))
        with self.assertRaises(ValueError):
            live.commit(diff)
        self.assertEqual(self.board.events, ["begin", ("remove", ["old"]), ("create", ["new"]),
                                            ("push", 9, "HyperRoute: route selected region")])

    def test_rejected_and_rolled_back(self):
        live = region.RegionBoard(self.live)
        with self.assertRaises(ValueError):
            live.preview({"remove": [{"net": "OUT"}]})
        diff = live.preview({"add": [{"net": "VIA"}]})
        with self.assertRaises(ValueError):
            live.commit(replace(diff, nets=()))
        self.live.fingerprint.return_value = "rev2"
        with self.assertRaises(ValueError):
            live.commit(diff)
        self.assertFalse(self.board.events)
        self.live.fingerprint.return_value = "rev1"
        diff = live.preview({"add": [{"net": "VIA"}]})
        self.board.create_items = Mock(return_value=[])
        with self.assertRaises(RuntimeError):
            live.commit(diff)
        self.assertEqual(self.board.events, ["begin", ("remove", ["old"]), ("drop", 9)])

    def test_action_requires_preview(self):
        ui = Mock()

        def run(action, env, make_live, make_ui):
            self.assertEqual(action, "route_selected_nets")
            self.assertEqual(env["HYPERROUTE_PREVIEW"], "1")
            self.assertIs(make_ui(env), ui)
            self.assertIn("PAD", make_live(None).selection()[0])
            return 2

        core = Obj(main=run, hr_ui=Obj(make_ui=lambda env: ui))
        with patch.dict(sys.modules, hr_core=core), patch.object(hr_kicad, "LiveBoard", return_value=self.live):
            self.assertEqual(region.main(), 2)
        ui.info.assert_called_once_with(region.NOTE)

    def test_offline_skills(self):
        for name in ("hyperroute-board-prep", "hyperroute-route-signoff"):
            guide = (ROOT / "skills" / name / "SKILL.md").read_text(encoding="utf-8")
            self.assertTrue(guide.startswith("---\nname: " + name + "\n"))
            for term in ("offline", "KiCad 10.0.9", "kicad-cli pcb drc", "--audit-board", "--pcb-in",
                         "--pcb-out", "--report"):
                self.assertIn(term, guide)
            self.assertNotRegex(guide.lower(), r"://|www\.|\b(curl|wget|ssh|fetch|upload|download|pip|clone)\b")


if __name__ == "__main__":
    unittest.main()
