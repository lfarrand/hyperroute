# SPDX-License-Identifier: AGPL-3.0-or-later
"""Regressions for interpreting ulx3s's native reports on equal or changed copper."""
from copy import deepcopy
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

import pcbnew as p

from matched_native import classify, connectivity_ok
from replay_hosted import compare_arms, replay_arm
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

    def test_restored_stripped_rp3_mask_witness_exceeds_every_signed_control(self):
        sample = deepcopy(self.controls["reimport-1"])
        self.assertIn("reimport-1", classify(sample, self.controls)["matching_controls"])
        for view in sample["views"].values():
            restored, = view["only_left"]
            self.assertIn("8e50c73c-3a09-42e0-b53a-c02f4723abaf", restored)
            self.assertIn("/power/P3V3", restored)
            self.assertEqual(view["only_left"].pop(restored), 1)
        result = classify(sample, self.controls)
        self.assertTrue(result["review"])
        self.assertFalse(result["matching_controls"])
        excess = {k: sum(n for witness, n in v["views"]["aperture_net"]["only_right"].items()
                         if json.loads(witness)[0] == "solder_mask_bridge")
                  for k, v in result["compared_with_controls"].items()}
        self.assertEqual(excess, {"windows": 9, "reimport-1": 1, "reimport-2": 9, "reimport-3": 1})

    def test_same_copper_zero_clearance_can_replace_one_short_on_the_exact_overlap(self):
        ref = self.controls["windows"]
        sample = deepcopy(ref)
        pair = next(k for k in sample["shorts"] if "PCB_TRACK" in k and "8cfecd9d" in k)
        old = next(k for k in sample["views"]["physical"]["only_right"]
                   if json.loads(k)[0] == "shorting_items" and key(json.loads(k)[2]) == pair)
        clearance = key(["clearance", "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)", json.loads(pair)])
        del sample["shorts"][pair]
        for view in sample["views"].values():
            del view["only_right"][old]
            view["only_right"][clearance] = 1
        self.assertFalse(classify(sample, {"windows": ref})["review"])
        changed_copper = dict(sample, copper_multiset_sha256="different")
        self.assertTrue(classify(changed_copper, {"windows": ref})["review"])
        for view in sample["views"].values():
            view["only_right"][clearance] += 1
        self.assertTrue(classify(sample, {"windows": ref})["review"])

    def test_esp_fiducial_repairs_cannot_pay_for_a_third_physical_short(self):
        controls = json.loads(Path(__file__).with_name("esp_prog-controls.json").read_text())["controls"]
        repaired = deepcopy(controls["windows"])
        self.assertFalse(classify(repaired, controls)["review"])
        for view in repaired["views"].values():
            entries = view["only_right"]
            targets = [k for k in entries if "a66154ca-f352-4c46-85cc-f8f40e022877" in k]
            self.assertEqual(len(targets), 2)
            for k in targets:
                del entries[k]
            self.assertEqual(sum(entries.values()), 4)
        repaired["copper_multiset_sha256"] = "changed candidate copper"
        self.assertFalse(classify(repaired, controls)["review"])
        witness = next(k for k in repaired["views"]["physical"]["only_right"]
                       if json.loads(k)[0] == "shorting_items" and '"via"' in k)
        pair = key(json.loads(witness)[2])
        repaired["shorts"][pair] += 1
        for view in repaired["views"].values():
            view["only_right"][witness] += 1
        self.assertEqual(sum(repaired["views"]["physical"]["only_right"].values()), 5)
        result = classify(repaired, controls)
        self.assertEqual(result["unseen_physical_shorts"], {pair: 1})
        self.assertFalse(result["matching_controls"])
        self.assertTrue(result["review"])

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

    def test_combined_comparison_uses_the_alias_arm_as_its_reference(self):
        def arm(sample, native, routed, expansions):
            return dict(samples={"original": dict(snapshot=sample, score={"routed": native})},
                        router_routed=routed, expansions=expansions, ses_sha256=str(expansions))
        main = arm(self.controls["windows"], 609, 645, 100)
        alias_only = arm(self.controls["reimport-1"], 611, 648, 97)
        integrated = arm(self.controls["reimport-1"], 610, 647, 101)
        contrasts = [compare_arms(base, integrated) for base in (main, alias_only)]
        self.assertEqual([(c["native_routed_delta"], c["router_routed_delta"], c["expansion_delta"])
                          for c in contrasts], [(1, 2, 1), (-1, -1, 4)])
        self.assertFalse(contrasts[1]["samples"]["original"]["review"])

    def test_replay_refuses_a_different_hosted_run(self):
        with TemporaryDirectory() as td:
            directory = Path(td) / "pr100-conditional-land-main"
            directory.mkdir()
            (directory / "workflow-run.txt").write_text("other run")
            with self.assertRaisesRegex(ValueError, "wrong workflow-run"):
                replay_arm(Path(td), "main")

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
