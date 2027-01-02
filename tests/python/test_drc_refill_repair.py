# SPDX-License-Identifier: AGPL-3.0-or-later
"""Checks for the private KiCad repair."""
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import drc_refill_repair as tool  # noqa: E402


KEY = "00000000-0000-4000-8000-000000000023"
SEGMENT = f'(segment (start 0 0) (end 1 0) (width 0.25) (layer "F.Cu") (net "A") (uuid "{KEY}"))'
ERROR = dict(type="clearance", description="Custom clearance area", severity="error",
             items=[dict(uuid=KEY, description="Track [A] on F.Cu, length 1.0000 mm", pos=dict(x=0, y=0))])
DATA = dict(kicad_version="10.0.9", coordinate_units="mm", violations=[ERROR], unconnected_items=[])


class Repair(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name) / "base.kicad_pcb"
        self.base.write_text("(kicad_pcb)")
        self.target = self.base.with_name("target.kicad_pcb")
        self.saved = f"(kicad_pcb\r\n{SEGMENT})".encode()
        self.target.write_bytes(self.saved)

    def test_preexisting_error_and_repeated_objects(self):
        self.assertEqual(tool.complete(DATA), [ERROR])
        self.assertEqual(tool.difference([ERROR, ERROR], [ERROR]), [ERROR])
        self.assertEqual(tool.difference([ERROR], [ERROR]), [])
        width_err = dict(ERROR, type="track_width")
        # One below each measured KiCad 10.0.9 limit passes: 198 general, 498 clearance, 498 opens.
        self.assertEqual(len(tool.complete(dict(DATA, violations=[width_err] * 198))), 198)
        self.assertEqual(len(tool.complete(dict(DATA, violations=[ERROR] * 498))), 498)
        self.assertEqual(len(tool.complete(dict(DATA, unconnected_items=[ERROR] * 498))), 1)
        # At each measured limit raises ValueError.
        for fields in (dict(truncated=True), dict(coordinate_units="in"),
                       dict(violations=[width_err] * 199),
                       dict(violations=[ERROR] * 499),
                       dict(unconnected_items=[ERROR] * 499)):
            with self.assertRaises(ValueError):
                tool.complete(dict(DATA, **fields))
        with self.assertRaises(KeyError):
            tool.complete({})

    def test_ambiguous_object_before_load(self):
        self.target.write_text(f"(kicad_pcb {SEGMENT} {SEGMENT})")
        with self.assertRaisesRegex(ValueError, "Ambiguous object ID"):
            tool.records(self.target)

    def test_identity_geometry_and_pairs(self):
        _, tracks = tool.records(self.target)
        self.assertIn(KEY + ' "A" "F.Cu" 0 0', tool.hits([ERROR], tracks))
        with self.assertRaisesRegex(ValueError, "Unknown object"):
            tool.hits([ERROR], {})
        self.assertEqual(tool.hits([ERROR], {}, blockers=True).strip(), "0")
        self.assertTrue(all(tool.pair(s) for s in ("USB+", "USB-", "RX_N", "TX_P1")))
        self.assertFalse(tool.pair("OPEN"))
        with self.assertRaisesRegex(ValueError, "Protected"):
            tool.preserve(tool.identity(self.target), {})
        tool.preserve_groups([[1, 2], [3]], [[1, 2, 3]])
        with self.assertRaisesRegex(ValueError, "Lost"):
            tool.preserve_groups([[1, 2]], [[1], [2]])

    def test_new_stubs_have_stable_unique_ids(self):
        changes = {KEY: [(0, 0, 0, 500000), (0, 500000, 1000000, 500000), (1000000, 500000, 1000000, 0)]}
        tool.write_trial(self.target, self.base, changes)
        ids = tool.identity(self.base)
        self.assertEqual(len(ids), 3)
        self.assertIn("(end 0.000000 0.500000)", ids[KEY])
        tool.write_trial(self.target, self.base, changes)
        self.assertEqual(ids, tool.identity(self.base))
        self.assertEqual(self.saved, self.target.read_bytes())

    def test_failed_retry_and_second_refill_rollback(self):
        def attempt(original, target, helper, pairs, limits, work, report):
            report["findings"] = [ERROR]
            trial = work / "trial.kicad_pcb"
            trial.write_bytes(target.read_bytes())
            tool.confirm(trial, [], {}, [[[1, 2]]], {})
            return trial

        for reports, delta, reason in (([[], [ERROR]], None, "second refill found"),
                                      ([[], []], {"kind": "zone"}, "changed copper")):
            with patch.object(tool, "execute", attempt), patch.object(tool, "refill", side_effect=reports), \
                 patch.object(tool, "snapshot", return_value={"uuid groups": [[1, 2]]}), \
                 patch.object(tool.rt, "first_fill_difference", return_value=delta):
                report = tool.repair(self.base, self.target, Path("helper"))
            self.assertEqual(report["findings"], [ERROR])
            self.assertIn(reason, report["rejections"][0])
            self.assertTrue(report["rollback"])
            self.assertEqual(self.saved, self.target.read_bytes())
        with patch.object(tool, "execute", side_effect=RuntimeError("Failed retry")):
            report = tool.repair(self.base, self.target, Path("helper"))
        self.assertEqual(report["rejections"], ["Failed retry"])
        self.assertTrue(report["rollback"])
        self.assertEqual(self.saved, self.target.read_bytes())

    def test_rejection_protocol_and_early_exit(self):
        report = dict(rejections=[])
        process = Mock(stdin=io.StringIO(), stdout=io.StringIO(
            f"trial 1\n{KEY} 0 0 1 0\nend\nreject Failed retry\nresult 0 1\n"))
        process.wait.return_value = 0
        self.assertFalse(tool.exchange(process, "request\n", lambda _: ("Failed retry", "0\n"), report))
        self.assertEqual(report, dict(rejections=["Failed retry"], expansions=1))
        for out in ("", "trial 1\n", "result 1 0\n"):
            process.stdout = io.StringIO(out)
            with self.assertRaises(ValueError):
                tool.exchange(process, "", None, report)

    def test_blocker_requires_a_shared_finding(self):
        extra = "00000000-0000-4000-8000-000000000024"
        self.target.write_text(f"(kicad_pcb {SEGMENT} {SEGMENT.replace(KEY, extra)})")
        tracks = tool.identity(self.target)
        tracks[KEY] = "old position"
        conflict = dict(ERROR, items=ERROR["items"] + [dict(ERROR["items"][0], uuid=extra)])
        with patch.object(tool, "refill", return_value=[conflict]):
            reason, blockers = tool.confirm(self.target, [], {}, [], tracks)
        self.assertIn("Custom clearance area", reason)
        self.assertIn(extra, blockers)
        self.assertNotIn(KEY, blockers)

    def test_second_refill_changes_a_track(self):
        def change(path):
            if path.read_bytes() == self.saved:
                path.write_bytes(self.saved + b" ")
            else:
                path.write_bytes(self.saved.replace(b"(end 1 0)", b"(end 2 0)"))
            return []

        with patch.object(tool, "refill", side_effect=change), \
             patch.object(tool, "snapshot", return_value={"uuid groups": []}):
            with self.assertRaisesRegex(ValueError, "changed a track"):
                tool.confirm(self.target, [], {}, [], {})

    def test_only_clean_trial_replaces_target(self):
        def accept(original, target, helper, pairs, limits, work, report):
            trial = work / "trial.kicad_pcb"
            trial.write_bytes(b"checked")
            return trial
        with patch.object(tool, "execute", accept):
            report = tool.repair(self.base, self.target, Path("helper"))
        self.assertTrue(report["accepted"])
        self.assertEqual(self.target.read_bytes(), b"checked")


@unittest.skipUnless(os.environ.get("KR_REFILL_HELPER"), "The locked KiCad job supplies the helper")
class Live(unittest.TestCase):
    setUp = Repair.setUp

    def test_live_refill(self):
        fixture = ROOT / "tests/fixtures/netlist_check/open_and_short.kicad_pcb"
        text = fixture.read_text(encoding="utf-8").replace("(via (at 110", "(via (locked yes) (at 110")
        # Two copper zones have a gap on B.Cu. The new track crosses a rule area on F.Cu.
        zones = ""
        for i, (left, right) in enumerate(((101, 108), (109, 119))):
            zones += f"""(zone (net "GOOD") (layer "B.Cu")
                (uuid "00000000-0000-4000-8000-00000000004{i}")
                (hatch edge 0.5) (connect_pads yes (clearance 0.25)) (min_thickness 0.2)
                (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3) (island_removal_mode 1))
                (polygon (pts (xy {left} 101) (xy {right} 101) (xy {right} 119) (xy {left} 119))))"""
        zones += """(zone (net "") (layer "F.Cu") (name "Clearance")
            (uuid "00000000-0000-4000-8000-000000000042")
            (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.2)
            (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))
            (polygon (pts (xy 109 111.8) (xy 111 111.8) (xy 111 112.2) (xy 109 112.2))))"""
        text = text.rstrip()[:-1] + zones + ")"
        self.base.with_suffix(".kicad_pro").write_text("{}")
        self.base.with_suffix(".kicad_dru").write_text(
            """(version 1)
(rule "Custom clearance" (condition "A.intersectsArea('Clearance')") (constraint clearance (min 0.6mm)))
""")
        self.target.write_text(text)
        api = tool.rt._pcbnew()
        board = api.LoadBoard(str(self.target))
        self.assertTrue(api.SaveBoard(str(self.target), board))
        saved, tracks = tool.records(self.target)
        cut = tracks[KEY]
        self.base.write_text(saved[:cut.start] + saved[cut.end:], encoding="utf-8")
        helper = Path(os.environ["KR_REFILL_HELPER"])
        before = self.target.read_bytes()
        failure = tool.repair(self.base, self.target, helper, limits=(2, 10000, 1, 2))
        self.assertTrue(failure["rollback"], failure)
        self.assertEqual(before, self.target.read_bytes())
        report = tool.repair(self.base, self.target, helper, limits=(8, 4000000, 1, 128))
        self.assertTrue(report["accepted"], report)
        self.assertTrue(report["findings"])
        self.assertIn("expansions", failure, failure)
        self.assertNotEqual(before, self.target.read_bytes())
        self.assertIn("(locked yes)", tool.identity(self.target)["00000000-0000-4000-8000-000000000008"])


if __name__ == "__main__":
    unittest.main()
