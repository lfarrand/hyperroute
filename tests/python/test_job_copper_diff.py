# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 276. Set KR_UNDO_DEMOS to KiCad's demo root for the item 171 replay."""

import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import job_copper_diff as audit  # noqa: E402


def board(*items):
    return "(kicad_pcb (net 1 \"A\") (net 2 \"B\") " + "\n".join(items) + ")"


TRACK = '(segment (start 1 2) (end 3 2) (width 0.25) (layer "F.Cu") (net 1) (uuid t))'
VIA = '(via (at 3 2) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "B") (uuid v))'
ZONE = ('(zone (net 1) (net_name "A") (layer "F.Cu") (uuid z) '
        '(polygon (pts (xy 0 0) (xy 4 0) (xy 0 4))) '
        '(filled_polygon (layer "F.Cu") (pts (xy 0 0) (xy 3 0) (xy 0 3))))')
ARC = '(arc (start 1 2) (mid 2 3) (end 3 2) (width 0.2) (layer "F.Cu") (net 2) (tstamp a))'


def snap(*items):
    return audit.snapshot(board(*items))


class JobCopperDiffTest(unittest.TestCase):
    def test_unrelated_net_is_visible_in_the_job(self):
        before = snap(ARC, VIA)
        other_zone = ZONE.replace('(net 1) (net_name "A")', '(net 2) (net_name "B")')
        after = snap(TRACK, ARC.replace("mid 2 3", "mid 2 4"), other_zone)
        report = audit.job_report(before, after, expected_nets=["A"])
        self.assertEqual(report["unexpected_nets"], ["B"])
        edits = report["by_net"]["B"]
        self.assertEqual(edits["added"][0]["uuid"], "z")
        self.assertEqual(edits["removed"][0]["data"], VIA)
        self.assertEqual(edits["changed"][0]["before"]["data"], ARC)
        self.assertEqual(edits["changed"][0]["after"]["kind"], "arc")
        self.assertIn("mid 2 4", edits["changed"][0]["after"]["data"])
        summary = audit.format_summary(report)
        for line in ('Net "B" (unexpected)', "added zone z", "removed via v", "changed arc a", "mid 2 4"):
            self.assertIn(line, summary)
        self.assertNotIn("undo_restored", report)

    def test_all_actions_keep_exact_geometry_and_net(self):
        for item, kind, net, old, new in ((TRACK, "track", "A", "0.25", "0.250001"),
                                         (VIA, "via", "B", "0.3", "0.31"),
                                         (ZONE, "zone", "A", "xy 0 3", "xy 0 2")):
            with self.subTest(kind=kind):
                removed = item.replace("(uuid ", "(uuid old-")
                added = item.replace("(uuid ", "(uuid new-")
                changed = item.replace(old, new)
                edits = audit.copper_diff(snap(item, removed), snap(changed, added))["by_net"][net]
                self.assertEqual([x["data"] for x in edits["added"]], [added])
                self.assertEqual([x["data"] for x in edits["removed"]], [removed])
                self.assertEqual(len(edits["changed"]), 1)
                pair = edits["changed"][0]
                self.assertEqual(pair["before"]["kind"], kind)
                self.assertEqual(pair["before"]["data"], item)
                self.assertEqual(pair["after"]["data"], changed)

    def test_net_move_shows_both_names_and_numeric_name_is_not_a_code(self):
        report = audit.job_report(snap(TRACK), snap(TRACK.replace("(net 1)", '(net "2")')), expected_nets=["A"])
        self.assertEqual(report["unexpected_nets"], ["2"])
        self.assertIn('track t on "A" -> track t on "2"', audit.format_summary(report))
        for net in ("A", "2"):
            pair = report["by_net"][net]["changed"][0]
            self.assertEqual((pair["before"]["net"], pair["after"]["net"]), ("A", "2"))

    def test_clean_undo_and_reordered_copies(self):
        before = snap(TRACK, VIA, ZONE, ARC)
        undone = audit.snapshot(board(ARC, ZONE, VIA, TRACK).replace(" (", "\n  ("))
        self.assertEqual(before.sha256, undone.sha256)
        self.assertEqual(len(before.sha256), 64)
        report = audit.job_report(before, snap(VIA), undo=undone)
        self.assertIs(report["undo_restored"], True)
        self.assertEqual(report["before_sha256"], report["undo_sha256"])
        self.assertIsNone(report["error"])
        self.assertEqual(report["residual"]["by_net"], {})
        self.assertIn("Undo restored", audit.format_summary(report))

    def test_stray_track_or_via_is_an_error_even_outside_the_job(self):
        for item, kind, net in ((TRACK, "track", "A"), (VIA, "via", "B")):
            with self.subTest(kind=kind):
                report = audit.job_report(snap(), snap(ZONE), undo=snap(item))
                self.assertIs(report["undo_restored"], False)
                self.assertNotEqual(report["before_sha256"], report["undo_sha256"])
                self.assertTrue(report["error"])
                self.assertEqual(report["residual"]["by_net"][net]["added"][0]["data"], item)
                self.assertIn("ERROR", audit.format_summary(report))
                self.assertIn("added " + kind, audit.format_summary(report))

    def test_missing_and_modified_copper_after_undo(self):
        report = audit.verify_undo(snap(TRACK, ZONE), snap(ZONE.replace("xy 0 3", "xy 0 2")))
        edits = report["residual"]["by_net"]["A"]
        self.assertEqual(edits["removed"][0]["data"], TRACK)
        self.assertEqual(edits["changed"][0]["before"]["data"], ZONE)
        self.assertFalse(report["undo_restored"])

    def test_pad_or_rule_edit_alone_fails_undo(self):
        for record in ('(footprint "R" (pad "1" smd rect (at 1 1)))', '(setup (pad_to_mask_clearance 0.1))'):
            report = audit.job_report(snap(TRACK), snap(), undo=snap(TRACK, record))
            self.assertTrue(report["error"])
            self.assertTrue(report["residual"]["board_state_changed"])
            self.assertEqual(report["residual"]["by_net"], {})
            self.assertIn("Board state", audit.format_summary(report))

    def test_footprint_zone_and_duplicate_anonymous_objects(self):
        plain = '(via (at 2 3))'
        fp = '(footprint "R" (uuid r) %s)'
        diff = audit.job_report(snap(fp % "", plain), snap(fp % ZONE, plain, plain))
        self.assertFalse(diff["board_state_changed"])
        self.assertEqual(diff["by_net"]["A"]["added"][0]["footprint"], "r")
        self.assertIn("added zone z in footprint r", audit.format_summary(diff))
        self.assertEqual([item["data"] for item in diff["by_net"][""]["added"]], [plain])

    def test_empty_job_and_one_expected_net_name(self):
        empty = audit.job_report(snap(), snap())
        self.assertEqual(empty["before_sha256"], empty["after_sha256"])
        self.assertEqual(empty["by_net"], {})
        self.assertIn("No changes", audit.format_summary(empty))
        signal = TRACK.replace("(net 1)", '(net "AB")')
        report = audit.job_report(snap(), snap(signal, VIA), expected_nets="AB")
        self.assertEqual(report["unexpected_nets"], ["B"])

    def test_no_silent_identity_collision_or_bad_board(self):
        with self.assertRaisesRegex(ValueError, "duplicate copper UUID"):
            snap(TRACK, TRACK)
        for data in ("", "(other)", board() + board()):
            with self.assertRaisesRegex(ValueError, "one kicad_pcb"):
                audit.snapshot(data)

    def test_identical_json_across_repeated_reports(self):
        left = audit.job_report(snap(TRACK, ARC), snap(VIA, ZONE), expected_nets=[])
        right = audit.job_report(snap(ARC, TRACK), snap(ZONE, VIA), expected_nets=[])
        self.assertEqual(audit.format_json(left), audit.format_json(right))
        self.assertEqual(json.loads(audit.format_json(left)), left)
        self.assertEqual(left["unexpected_nets"], ["A", "B"])

    def test_live_copy_and_file_cli(self):
        class Live:
            def save_copy(self, path):
                Path(path).write_text(board(ARC), encoding="utf-8")

        self.assertEqual(audit.capture_live(Live()), snap(ARC))
        with tempfile.TemporaryDirectory() as folder:
            first, second = (Path(folder) / f"{n}.kicad_pcb" for n in (1, 2))
            first.write_text(board(), encoding="utf-8")
            second.write_text(board(VIA), encoding="utf-8")
            for last, code in ((first, 0), (second, 1)):
                with contextlib.redirect_stdout(io.StringIO()) as out:
                    self.assertEqual(audit.main([str(first), str(second), str(last), "--net", "A", "--json"]), code)
                report = json.loads(out.getvalue())
                self.assertEqual(report["unexpected_nets"], ["B"])
                self.assertEqual(report["undo_restored"], code == 0)


@unittest.skipUnless(os.environ.get("KR_UNDO_DEMOS"), "requires KiCad demo root and pcbnew")
class DemoUndoTest(unittest.TestCase):
    def test_apply_and_one_undo_on_eight_demos(self):
        # Item 171's in-memory adapter exercises real pcbnew save, edit and reload.
        # This is an offline replay, not a test of the editor's Undo button.
        from bench import DEMOS
        from test_route_preview import PcbnewLiveBoardAdapter
        import pcbnew

        self.assertEqual(len(DEMOS), 8)
        for demo in DEMOS:
            with self.subTest(demo=demo):
                path = Path(os.environ["KR_UNDO_DEMOS"]) / (demo + ".kicad_pcb")
                self.assertTrue(path.is_file(), path)
                live = PcbnewLiveBoardAdapter(str(path))
                net = min(str(n) for n in live.board.GetNetsByName().keys() if str(n))
                before = audit.capture_live(live)
                layer = live.board.GetLayerName(pcbnew.F_Cu)
                job = {"add": [{"kind": "track", "net": net, "layer": layer, "width": 250000,
                                "start": [1000000, 1000000], "end": [2000000, 1000000]}], "remove": []}
                self.assertEqual(live.apply(job, [], "Item 276 test"), (1, 0))
                after = audit.capture_live(live)
                live.undo()
                report = audit.job_report(before, after, expected_nets=[net], undo=audit.capture_live(live))
                print(demo, audit.format_json(report), flush=True)
                self.assertNotEqual(before.sha256, after.sha256)
                self.assertEqual(report["unexpected_nets"], [])
                self.assertEqual([x["kind"] for x in report["by_net"][net]["added"]], ["track"])
                self.assertTrue(report["undo_restored"], audit.format_summary(report))
                self.assertFalse(live.undo_stack)


if __name__ == "__main__":
    unittest.main()
