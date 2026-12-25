# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Checks of centre lines in the Gerber plot frame."""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(__file__))), "tools"))
import fab_outline as outline
from kicad_noswig import parse_sexpr


def box(x, y, w, h):
    return [[x, y, x+w, y], [x+w, y, x+w, y+h], [x+w, y+h, x, y+h], [x, y+h, x, y]]


OUTER = box(0, 0, 10000, 10000)
CIRCLE = [6000, 5000, 6000, 5000, 5000, 5000, 1]


def check(rows, reference=None):
    return outline.check([{"role": "profile", "profile_draws_um": rows}], reference)


class TestProfile(unittest.TestCase):
    def assert_fault(self, reason, rows, reference=None):
        fault, = check(rows, reference)
        self.assertEqual(fault["code"], "release.outline_" + reason)
        self.assertEqual(len(fault["position_um"]), 2)

    def test_plot_frame_and_footprint_rotation(self):
        board, = parse_sexpr("""(kicad_pcb (setup (aux_axis_origin 100 80))
          (gr_rect (start 100 80) (end 110 70) (layer "Edge.Cuts"))
          (gr_circle (center 0 0) (end 2 0) (layer "F.SilkS"))
          (footprint "slot" (at 104 75 90)
            (fp_circle (center 0 1) (end 0 2) (layer "Edge.Cuts"))))""")
        self.assertEqual(outline.board_draws(board), OUTER + [CIRCLE])

    def test_board_arc_and_reversed_split_plot(self):
        board, = parse_sexpr("""(kicad_pcb
          (gr_arc (start 1 0) (mid 0 -1) (end -1 0) (layer "Edge.Cuts"))
          (gr_line (start -1 0) (end 1 0) (layer "Edge.Cuts")))""")
        ref = outline.board_draws(board)
        plot = [[-1000, 0, 0, 1000, 0, 0, -1], [1000, 0, 0, 1000, 0, 0, 1],
                [0, 0, 1000, 0], [0, 0, -1000, 0]]
        self.assertEqual(check(plot, ref), [])
        self.assert_fault("mismatch", [[1000, 0, -1000, 0, 0, 0, -1], plot[2], plot[3]], ref)

    def test_gap_is_not_the_comparison_tolerance(self):
        for gap in (.001, 1, 5):
            self.assert_fault("gap", OUTER[:-1] + [[0, 10000, 0, gap]])
        self.assertEqual(check(box(1, 0, 10000, 10000), OUTER), [])
        self.assert_fault("mismatch", box(1.001, 0, 10000, 10000), OUTER)
        self.assert_fault("mismatch", box(.8, .8, 10000, 10000), OUTER)

    def test_cutouts_and_tangencies(self):
        ref = OUTER + [CIRCLE]
        self.assertEqual(check(ref[::-1], ref), [])
        self.assert_fault("mismatch", OUTER, ref)
        self.assert_fault("mismatch", ref, OUTER)
        self.assert_fault("mismatch", OUTER + box(.2, 200, .4, 3), OUTER)
        self.assert_fault("containment", ref + box(4800, 4800, 400, 400))
        self.assert_fault("containment", OUTER + box(12000, 0, 1000, 1000))
        self.assert_fault("crossing", ref + box(4000, 6000, 2000, 1000))
        self.assert_fault("crossing", ref + [[8000, 5000, 8000, 5000, 7000, 5000, 1]])
        self.assert_fault("crossing", ref + [[7800, 5000, 7800, 5000, 6800, 5000, 1]])
        self.assert_fault("duplicate", OUTER + [[1000, 0, 4000, 0]])
        self.assert_fault("duplicate", ref + [[4000, 5000, 4000, 5000, 5000, 5000, -1]])

    def test_each_cutout_has_its_own_boundary(self):
        slot = box(.2, 200, .4, 3)
        reference = OUTER + slot
        for x, y in ((9999.4, 200), (.2, 7200), (5000, 7200), (1.201, 200)):
            with self.subTest(x=x, y=y):
                self.assert_fault("mismatch", OUTER + box(x, y, .4, 3), reference)
        self.assertEqual(check(OUTER + box(1.2, 200, .4, 3), reference), [])
        self.assert_fault("mismatch", OUTER, reference)
        self.assert_fault("mismatch", reference, OUTER)
        # All points on the short slot are close to the long slot. The converse fails.
        self.assert_fault("mismatch", OUTER + box(.2, 200, .4, 1), reference)
        self.assert_fault("mismatch", reference, OUTER + box(.2, 200, .4, 1))

    def test_cutout_cannot_cover_a_notch_in_the_outer_edge(self):
        # The cutout moved by exactly 1 um. The new notch extends 1.2 um into the board.
        outer = OUTER[:3] + [[0, 10000, 0, 203], [0, 203, 1.2, 203], [1.2, 203, 1.2, 202],
                             [1.2, 202, 0, 202], [0, 202, 0, 0]]
        a = outer + box(1.3, 200, .5, 10)
        b = OUTER + box(.3, 200, .5, 10)
        self.assert_fault("mismatch", a, b)
        self.assert_fault("mismatch", b, a)

    def test_complete_matching_with_competing_cutouts(self):
        def slots(xs):
            return [edge for x in xs for edge in box(x, 200, .2, 3)]

        # Only the first plot cutout can use the second board cutout.
        for board in ((100, 101.4), (101.4, 100)):
            for plot in ((100.7, 99.4), (99.4, 100.7)):
                self.assertEqual(check(slots(plot) + OUTER, OUTER + slots(board)), [])
        # Every cutout has a candidate, but two of them need the same one.
        a, b = slots((100, 110, 110.5)), slots((100.1, 100.6, 110.2))
        self.assert_fault("mismatch", OUTER + a, b + OUTER)
        self.assert_fault("mismatch", b + OUTER, OUTER + a)

    def test_cutout_order_direction_and_subdivision(self):
        slot = box(.2, 200, .4, 3)
        reverse = [row[2:] + row[:2] for row in slot[::-1]]
        split = [[4000, 5000, 6000, 5000, 5000, 5000, -1],
                 [6000, 5000, 4000, 5000, 5000, 5000, -1]]
        plot = split + reverse + OUTER[1:] + [[0, 0, 5000, 0], [10000, 0, 5000, 0]]
        self.assertEqual(check(plot, OUTER + slot + [CIRCLE]), [])

    def test_circle_tolerance_and_interior_deviation(self):
        self.assertEqual(check([[1001, 0, 1001, 0, 0, 0, 1]], [[1000, 0, 1000, 0, 0, 0, -1]]), [])
        self.assert_fault("mismatch", [[1001.001, 0, 1001.001, 0, 0, 0, 1]],
                          [[1000, 0, 1000, 0, 0, 0, 1]])
        # The endpoints agree. Only the middle of the arc is outside the band.
        self.assert_fault("mismatch", [[0, 0, 10000, 0, 5000, 10000000, 1], *OUTER[1:]], OUTER)

    def test_reject_unsupported_shapes_and_ink(self):
        for shape in ('gr_unknown', 'gr_curve (pts (xy 0 0) (xy 1 1) (xy 2 2) (xy 3 3))'):
            board, = parse_sexpr(f'(kicad_pcb ({shape} (layer "Edge.Cuts")))')
            with self.assertRaisesRegex(ValueError, "Edge.Cuts"):
                outline.board_draws(board)
        layer = {"role": "profile", "profile_draws_um": OUTER, "invalid_profile_ink": True}
        self.assertEqual(outline.check([layer])[0]["code"], "release.outline_mismatch")
        self.assertEqual(outline.check([layer, layer])[0]["code"], "release.outline_wrong_layer")
        self.assert_fault("duplicate", OUTER + [[0, 0, 0, 0]])

    def test_no_profile_and_conflicting_roles(self):
        self.assertEqual(outline.check([], OUTER)[0]["position_um"], [0, 0])
        layer = {"role": "copper", "file_function": "Profile,NP", "first_draw_um": [300, 400]}
        self.assertEqual(outline.check([layer])[0]["position_um"], [300, 400])
        self.assert_fault("mismatch", OUTER, [])
        self.assert_fault("mismatch", OUTER, OUTER[:-1])
        self.assert_fault("mismatch", [[100, 0, 0, 50, 0, 0, 1]])
        self.assert_fault("mismatch", [[100, 0, 100.1, 0, 0, 0, 1]])
