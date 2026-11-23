# SPDX-License-Identifier: AGPL-3.0-or-later
"""Regressions for interpreting ulx3s's native reports on equal or changed copper."""
from copy import deepcopy
import json
from pathlib import Path
import unittest

import pcbnew as p

from matched_native import classify, connectivity_ok
from native_contacts import ULX3S_GRAPHICS, assess, copper, graphic_contacts, key, report_views


class TestPhysicalControls(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.controls = json.loads(Path(__file__).with_name("ulx3s-controls.json").read_text())["controls"]

    def test_equal_copper_can_gain_and_lose_report_multiplicities(self):
        windows = self.controls["windows"]
        for name, added, gone, physical, aperture in (
                ("windows", 20, 0, (0, 0), (0, 0)),
                ("reimport-1", 24, 1, (6, 9), (6, 9)),
                ("reimport-2", 20, 0, (2, 2), (2, 2)),
                ("reimport-3", 24, 1, (7, 10), (6, 9))):
            with self.subTest(name=name):
                sample = self.controls[name]
                counts = sample["stripped_to_routed_uuid"]
                self.assertEqual((added, gone), (sum(counts["only_right"].values()), sum(counts["only_left"].values())))
                self.assertEqual(added - gone, sample["routed_total"] - sample["stripped_total"])
                result = assess(sample, {"windows": windows})["compared_with_controls"]["windows"]
                self.assertTrue(result["same_routed_copper"])
                self.assertEqual(len(windows["graphic_contacts"]), 2)
                self.assertEqual(result["graphic_contacts"], {"only_left": {}, "only_right": {}})
                for view, expected in (("physical", physical), ("aperture_net", aperture)):
                    self.assertEqual(expected, tuple(sum(result["views"][view][side].values())
                                                     for side in ("only_left", "only_right")))

    def test_matched_workflow_accepts_all_four_equal_copper_controls(self):
        for name, sample in self.controls.items():
            with self.subTest(name=name):
                self.assertEqual(classify(sample, self.controls)["review"], [])
        sample = deepcopy(self.controls["windows"])
        masks = sample["views"]["aperture_net"]["only_right"]
        original = next(k for k in masks if json.loads(k)[0] == "solder_mask_bridge")
        del masks[original]
        masks[key(["solder_mask_bridge", ["new-aperture"], [["Track", "+3V3"]]])] = 1
        self.assertTrue(classify(sample, self.controls)["review"])

    def test_matched_workflow_requires_both_routed_floors_and_totals(self):
        for native, native_total, routed, total, expected in (
                (609, 827, 645, 867, True), (610, 827, 646, 867, True),
                (608, 827, 645, 867, False), (609, 827, 644, 867, False),
                (609, 826, 645, 867, False), (609, 827, 645, 866, False)):
            self.assertEqual(connectivity_ok("ulx3s", dict(routed=native, connections=native_total),
                                             dict(connections_routed=routed, connections=total)), expected)

    def test_lower_count_still_flags_new_geometry_and_repeated_short(self):
        candidate = deepcopy(self.controls["windows"])
        original = next(pair for pair in candidate["shorts"] if "PCB_TRACK" in pair and "Polygon" in pair)
        pair = json.loads(original)
        track = next(item for item in pair if item[0] == "PCB_TRACK")
        track[4][0][0] += 1  # Same net, layer, width and graphic, changed endpoint by one nm.
        novel = key(sorted(pair, key=key))
        candidate["shorts"] = {novel: 1}
        self.assertLess(sum(candidate["shorts"].values()), sum(self.controls["windows"]["shorts"].values()))
        self.assertEqual(assess(candidate, self.controls)["unseen_physical_shorts"], {novel: 1})
        self.assertIn("unseen physical short or increased multiplicity", classify(candidate, self.controls)["review"])
        peak = max(s["shorts"].get(original, 0) for s in self.controls.values())
        candidate["shorts"] = {original: peak + 1}
        self.assertEqual(assess(candidate, self.controls)["unseen_physical_shorts"], {original: 1})

    def test_mask_group_pairs_net_and_aperture_but_keeps_full_track_shape(self):
        mask = dict(uuid="aperture", description="Polygon of RP3 on B.Mask", pos=dict(x=3, y=4))
        track = dict(uuid="track-1", description="Track [+3V3] on B.Cu, length 1.0000 mm")
        report = dict(type="solder_mask_bridge", description="Bridge", items=[mask, track])
        shape = ["PCB_TRACK", "+3V3", "B.Cu", 200000, [[0, 0], [1000000, 0]]]
        left, _ = report_views([report], {"track-1": shape})
        track["uuid"] = "track-2"
        right, _ = report_views([report], {"track-2": shape})
        self.assertEqual(left, right)
        shape[-1][1][0] += 1
        moved, _ = report_views([report], {"track-2": shape})
        self.assertNotEqual(left["physical"], moved["physical"])
        self.assertEqual(left["aperture_net"], moved["aperture_net"])
        track["description"] = track["description"].replace("+3V3", "+1V1")
        shape[1] = "+1V1"
        changed, _ = report_views([report], {"track-2": shape})
        self.assertNotEqual(left["aperture_net"], changed["aperture_net"])
        with self.assertRaisesRegex(ValueError, "missing"):
            report_views([report], {})

    def test_graphic_overlap_uses_native_copper_layers_and_shapes_without_drc_labels(self):
        board = p.BOARD()
        for index, uuid in enumerate(sorted(ULX3S_GRAPHICS)):
            fp = p.FOOTPRINT(board)
            board.Add(fp)
            rectangle = p.PCB_SHAPE(fp)
            rectangle.SetUuid(p.KIID(uuid))
            rectangle.SetShape(p.SHAPE_T_RECT)
            rectangle.SetFilled(True)
            rectangle.SetLayer(p.B_Cu)
            rectangle.SetStart(p.VECTOR2I(index * 10000000, 0))
            rectangle.SetEnd(p.VECTOR2I(index * 10000000 + 2000000, 2000000))
            fp.Add(rectangle)
        track = p.PCB_TRACK(board)
        track.SetWidth(200000)
        track.SetStart(p.VECTOR2I(-1000000, 1000000))
        track.SetEnd(p.VECTOR2I(3000000, 1000000))
        track.SetLayer(p.F_Cu)
        board.Add(track)
        self.assertFalse(graphic_contacts(board, copper(board)))
        track.SetLayer(p.B_Cu)
        found = graphic_contacts(board, copper(board))
        self.assertEqual(sum(found.values()), 1)
        self.assertEqual(json.loads(next(iter(found)))[0], sorted(ULX3S_GRAPHICS)[0])
        track.Move(p.VECTOR2I(0, 5000000))
        self.assertFalse(graphic_contacts(board, copper(board)))


if __name__ == "__main__":
    unittest.main()
