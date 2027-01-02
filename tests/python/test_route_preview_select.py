# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline tests for selected preview nets. Run with pytest or CTest."""
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
from uuid import UUID

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import route_preview_select as select  # noqa: E402

NETS = ("A", "B", "C", "RX_P", "RX_N")
MM = 1_000_000


def board_text():
    parts = ['(kicad_pcb (version 20260206) (generator "pcbnew")',
             '(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))',
             '(gr_rect (start 0 0) (end 20 20) (stroke (width 0.1) (type solid)) '
             '(fill no) (layer "Edge.Cuts"))']
    for x in (3, 17):
        parts.append(f'(footprint "Lib:J" (layer "F.Cu") (at {x} 0) '
                     f'(property "Reference" "J{x}" (at 0 0) (layer "F.SilkS"))')
        for i, net in enumerate(NETS, 1):
            uid = UUID(int=x * 10 + i, version=4)
            parts.append(f'(pad "{i}" thru_hole circle (at 0 {3*i}) (size 1 1) (drill 0.5) '
                         f'(layers "*.Cu") (net "{net}") (uuid "{uid}"))')
        parts.append(')')
    parts.append('(segment (start 3 9) (end 5 9) (width 0.25) (layer "F.Cu") (net "C"))')
    parts.append(')')
    return "\r\n".join(parts) + "\r\n"


def track(net, end=17):
    y = (NETS.index(net) + 1) * 3 * MM
    return dict(kind="track", net=net, layer="F.Cu", start=[3 * MM, y],
                end=[end * MM, y], width=250000)


def routed():
    return {"add": [track(n) for n in NETS[:3]], "remove": [track("C", 5)]}


def open_item(name):
    return {
        "type": "unconnected_items",
        "severity": "error",
        "items": [{"description": f"Pad 1 [{name}] of J3 on F.Cu", "uuid": f"open-{name}",
                   "pos": {"x": 3.0, "y": 3.0}}],
    }


def drc_payload(violations=(), unconnected_items=()):
    return {
        "kicad_version": "10.0.9",
        "coordinate_units": "mm",
        "included_severities": ["error", "warning"],
        "violations": list(violations),
        "unconnected_items": list(unconnected_items),
    }


class SelectionTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "candidate.kicad_pcb"
        self.original = board_text().encode()
        self.path.write_bytes(self.original)
        self.pro = self.path.with_suffix(".kicad_pro")
        self.dru = self.path.with_suffix(".kicad_dru")
        self.pro.write_bytes(b'{"net_settings": {}}')
        self.dru.write_bytes(b'(version 1)\n')
        self.rev = select.Revision.read(self.path)
        self.checked = []
        checker = patch.object(select.preview, "_run_kicad_drc", side_effect=self.check_copy)
        self.drc = checker.start()
        self.addCleanup(checker.stop)

    def check_copy(self, path, report, *, refill, save, kicad_cli):
        path = Path(path)
        self.assertTrue(refill and save)
        self.assertNotEqual(path, self.path)
        self.assertEqual(path.with_suffix(".kicad_pro").read_bytes(), self.rev.rules[0])
        self.assertEqual(path.with_suffix(".kicad_dru").read_bytes(), self.rev.rules[1])
        self.checked.append(path.read_bytes())
        board = select.ns.parse_board(path.read_text(encoding="utf-8"))
        groups = select.ns.pad_components(board)
        return drc_payload([], [
            open_item(n) for n, components in groups.items() for _ in components[1:]])

    def test_keep_two_reject_third_add_and_removal_one_atomic_edit_and_undo(self):
        changes = routed()
        job = select.RoutePreview(self.rev, changes)
        self.assertEqual([r["status"] for r in job.rows], ["routed"] * 3)
        changes["add"][2]["net"] = "A"  # Caller edits after preview must have no effect.
        original_hash = hashlib.sha256(self.original).digest()
        with patch.object(select.os, "replace", wraps=os.replace) as replace:
            undo = job.accept(iter(["B", "A"]))
            self.assertEqual(replace.call_count, 1)
            actual = self.path.read_bytes()
            self.assertEqual(self.checked, [self.original, job.candidate(["A", "B", "C"]),
                                            self.original, actual])
            self.assertTrue(actual.startswith(self.original[:-3]))
            board = select.ns.parse_board(actual.decode())
            self.assertEqual([(t["net"], t["end_nm"][0]) for t in board["tracks"]],
                             [("C", 5 * MM), ("A", 17 * MM), ("B", 17 * MM)])
            undo.undo()
            self.assertEqual(replace.call_count, 2)
        self.assertEqual(original_hash, hashlib.sha256(self.path.read_bytes()).digest())
        self.assertEqual(self.path.read_bytes(), self.original)
        with self.assertRaisesRegex(ValueError, "Stale"):
            undo.undo()

    def test_selected_removal_and_no_unselected_additions(self):
        job = select.RoutePreview(self.rev, routed())
        job.accept(["C"])
        tracks = select.ns.parse_board(self.path.read_text())["tracks"]
        self.assertEqual([(t["net"], t["end_nm"]) for t in tracks], [("C", (17 * MM, 9 * MM))])

    def test_refuse_discarded_copper_even_if_the_delta_writer_leaks_it(self):
        job = select.RoutePreview(self.rev, routed())
        leaked = job.candidate(["A", "C"]).decode()
        with patch.object(select.preview, "_native_changes", return_value=leaked):
            with self.assertRaisesRegex(ValueError, "outside the selection"):
                job.accept(["A"])
        self.assertEqual(self.drc.call_count, 2)
        self.assertEqual(self.path.read_bytes(), self.original)

    def test_metrics_and_open_unchanged_net(self):
        via = dict(kind="via", net="B", pos=[6 * MM, 6 * MM], diameter=600000, drill=300000)
        job = select.RoutePreview(self.rev, {"add": [track("A"), track("B", 6), via]}, nets=["C"])
        self.assertEqual([(r["net"], r["status"], r["open_connections"], r["added_length_mm"],
                           r["via_count"]) for r in job.rows],
                         [("A", "routed", 0, 14, 0), ("B", "partial", 1, 3, 1), ("C", "open", 1, 0, 0)])
        self.assertIsNone(job.accept(["C"]))
        job.accept(["B"])
        self.assertEqual(len(select.ns.parse_board(self.path.read_text())["vias"]), 1)

    def test_discard_all_is_byte_identical_and_does_not_replace(self):
        job = select.RoutePreview(self.rev, routed())
        self.assertEqual(job.candidate([]), self.original)
        with patch.object(select.os, "replace") as replace:
            self.assertIsNone(job.accept([]))
            replace.assert_not_called()
        self.assertEqual(self.drc.call_count, 2)
        self.assertEqual(self.path.read_bytes(), self.original)

    def test_automatic_pair_even_if_mate_absent_from_preview(self):
        for names in (["RX_P"], ["RX_N"], ["RX_P", "RX_N"]):
            job = select.RoutePreview(self.rev, {"add": [track(n) for n in names]})
            self.assertEqual(job.rows[0]["pair_mates"], sorted(set(NETS[3:]) - {job.rows[0]["net"]}))
            with self.assertRaisesRegex(ValueError, "together"):
                job.accept(names[:1])
            self.assertEqual(self.path.read_bytes(), self.original)
        job.accept(NETS[3:])
        self.assertIn(b'(net "RX_N") (uuid', self.path.read_bytes())
        self.assertEqual(len(select.ns.parse_board(self.path.read_text())["tracks"]), 3)

    def test_declared_pair_and_overlapping_dependencies(self):
        job = select.RoutePreview(self.rev, routed(), pairs=[("A", "B")], dependencies=[("B", "C")])
        self.assertEqual(job.rows[1]["pair_mates"], ["A"])
        self.assertEqual(job.rows[1]["dependent_groups"], [["B", "C"]])
        for names in (["A"], ["A", "B"], ["B", "C"], ["C"]):
            with self.assertRaisesRegex(ValueError, "together"):
                job.accept(names)
        self.assertEqual(self.drc.call_count, 2)
        job.accept(["A", "B", "C"])
        self.assertEqual(self.path.read_bytes(), job.candidate(["C", "B", "A"]))

    def test_bad_inputs_never_edit(self):
        for kwargs in ({"pairs": [("A", "B", "C")]}, {"dependencies": [("A", "X")]},
                       {"dependencies": ["AB"]}, {"nets": ["missing"]}):
            with self.assertRaises(ValueError):
                select.RoutePreview(self.rev, routed(), **kwargs)
        with self.assertRaisesRegex(ValueError, "Incomplete session"):
            select.RoutePreview(self.rev, {"skipped": ["bad wire"]})
        job = select.RoutePreview(self.rev, routed())
        for names in (["RX_P"], "AB", ["A", "absent"]):
            with self.assertRaises(ValueError):
                job.accept(names)
        self.assertEqual(self.path.read_bytes(), self.original)

    def test_refuse_ambiguous_names_before_drc(self):
        self.path.write_bytes(self.original.replace(b'"A"', b'"A/B"').replace(b'"B"', b'"A{slash}B"'))
        with self.assertRaisesRegex(ValueError, "Ambiguous"):
            select.RoutePreview(select.Revision.read(self.path), {"add": [track("C")]})
        self.drc.assert_not_called()

    def test_absent_rules_and_single_unpaired_name(self):
        self.pro.unlink()
        self.dru.unlink()
        self.path.write_bytes(self.original.replace(b'"RX_N"', b'"D"'))
        self.rev = select.Revision.read(self.path)
        self.drc.side_effect = None
        self.drc.return_value = drc_payload([], [])
        job = select.RoutePreview(self.rev, {"add": [track("RX_P")]})
        self.assertEqual(job.rows[0]["pair_mates"], [])
        job.accept(["RX_P"])
        self.assertFalse(self.pro.exists() or self.dru.exists())

    def test_board_and_each_rule_file_stale_before_accept(self):
        job = select.RoutePreview(self.rev, routed())
        for path in (self.path, self.pro, self.dru):
            old = path.read_bytes()
            path.write_bytes(old + b" ")
            with self.assertRaisesRegex(ValueError, "Stale"):
                job.accept(["A"])
            self.assertEqual(path.read_bytes(), old + b" ")
            path.write_bytes(old)
        self.dru.unlink()
        with self.assertRaisesRegex(ValueError, "Stale"):
            job.accept(["B"])
        rev = select.Revision.read(self.path)
        self.dru.write_bytes(b"")
        with self.assertRaisesRegex(ValueError, "Stale"):
            select.RoutePreview(rev, routed())
        self.assertEqual(self.drc.call_count, 2)

    def test_rule_edit_during_verification_blocks_replace(self):
        job = select.RoutePreview(self.rev, routed())

        def mutate(*args, **kwargs):
            report = self.check_copy(*args, **kwargs)
            self.dru.write_bytes(b"changed")
            return report

        self.drc.side_effect = mutate
        with self.assertRaisesRegex(ValueError, "Stale"):
            job.accept(["B"])
        self.assertEqual(self.path.read_bytes(), self.original)

    def test_undo_refuses_to_overwrite_another_edit(self):
        undo = select.RoutePreview(self.rev, routed()).accept(["A"])
        other = self.path.read_bytes() + b" "
        self.path.write_bytes(other)
        with self.assertRaisesRegex(ValueError, "Stale"):
            undo.undo()
        self.assertEqual(self.path.read_bytes(), other)

    def test_drc_checks_identity_and_multiplicity_after_selection(self):
        job = select.RoutePreview(self.rev, routed())
        old = {"type": "clearance", "severity": "error",
               "items": [{"description": "Pad 1 [A] of J3", "uuid": "old", "pos": {"x": 3.0, "y": 3.0}}]}
        new = {"type": "clearance", "severity": "error",
               "items": [{"description": "Pad 2 [B] of J3", "uuid": "new", "pos": {"x": 3.0, "y": 6.0}}]}
        for violations in ([new], [old, old], [old]):
            self.drc.side_effect = [drc_payload(rows, []) for rows in ([old], violations)]
            if violations == [old]:
                job.accept(["A"])
            else:
                with self.assertRaisesRegex(ValueError, "New DRC violations.*clearance"):
                    job.accept(["A"])
                self.assertEqual(self.path.read_bytes(), self.original)

    def test_more_opens_on_selected_or_unselected_net(self):
        job = select.RoutePreview(self.rev, routed())
        for name in ("A", "B"):
            self.drc.side_effect = [drc_payload([], [open_item("A")]),
                                    drc_payload([], [open_item(name)])]
            with self.assertRaisesRegex(ValueError, "More open connections"):
                job.accept(["A"])
        self.assertEqual(self.path.read_bytes(), self.original)

    def test_reject_incomplete_counts_and_failed_refill(self):
        for items in ([{}], [open_item("A")] * select.ns.DRC_UNCONNECTED_CAP):
            with self.assertRaisesRegex(ValueError, "identify all"):
                select._opens({"unconnected_items": items})
        with patch.object(select.preview, "prepare_kicad_preview_artifacts",
                          return_value={"zones_refilled": False, "verification_errors": ["failed"]}):
            with self.assertRaisesRegex(ValueError, "failed"):
                select.RoutePreview(self.rev, routed())
        self.assertEqual(self.path.read_bytes(), self.original)

    def test_reject_lost_pad_group_even_with_equal_open_count(self):
        job = select.RoutePreview(self.rev, routed())
        result = select._inspect(self.rev, job.candidate(["A"]))
        groups = result["after_snapshot"]["pad_groups_by_net"]
        groups["A"] = result["before_snapshot"]["pad_groups_by_net"]["A"]
        with patch.object(select, "_inspect", return_value=result):
            with self.assertRaisesRegex(ValueError, "Lost pad connection on A"):
                job.accept(["A"])
            result["after_snapshot"]["pads"].clear()
            with self.assertRaisesRegex(ValueError, "missing"):
                job.accept(["A"])
        self.assertEqual(self.path.read_bytes(), self.original)

    def test_atomic_save_failure_preserves_board(self):
        job = select.RoutePreview(self.rev, routed())
        with patch.object(select.os, "replace", side_effect=OSError("read only")):
            with self.assertRaisesRegex(OSError, "read only"):
                job.accept(["A"])
        self.assertEqual(self.path.read_bytes(), self.original)


if __name__ == "__main__":
    unittest.main()
