# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline tests for ordered selection. Run with unittest, pytest or CTest."""
import json
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from kicad_plugin import ordered_selection as job  # noqa: E402


def footprint(ref, x):
    pads = "\n".join(
        f'(pad "{i}" thru_hole circle (at 0 {i * 3}) (size 1 1) (drill 0.5) '
        f'(layers "*.Cu") (net "{net}"))'
        for i, net in enumerate(("A", "B", "CLK", "GND"), 1))
    return f'''(footprint "Lib:J" (layer "F.Cu") (at {x} 0)
      (property "Reference" "{ref}" (at 0 0) (layer "F.SilkS")) {pads})'''


BOARD = f'''(kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 20 20) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
 {footprint("J1", 3)}
 {footprint("J2", 17)}
 (segment (start 3 12) (end 5 12) (width 0.25) (layer "F.Cu") (net "GND"))
 (via (at 5 12) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "GND"))
 (zone (net "GND") (layer "B.Cu") (polygon (pts (xy 2 14) (xy 18 14) (xy 18 18) (xy 2 18))))
)'''
PROJECT = {"net_settings": {"classes": [{"name": "Default"}, {"name": "Fast"}],
                            "netclass_assignments": {"B": ["Fast"], "A": "Fast"}}}
RULES = [{"net_class": "Fast", "priority": 1}, {"net": "CLK", "priority": 5},
         {"net": "B", "priority": -2}]


class Editor(job.hr_core.hr_kicad.LiveBoard):
    """Use the production commit wrapper with a recording IPC transport."""

    def __init__(self):
        self.text = BOARD
        self.board = Mock(edit_generation=0)
        self.board.create_items.side_effect = self.create
        self._capture_created_items = Mock()

    def create(self, items):
        self.text = job.preview._native_changes(job.ns.parse_board(self.text), {"add": items})
        return items

    def path(self):
        return None

    def fingerprint(self):
        return self.text

    def save_copy(self, path):
        Path(path).write_bytes(self.text.encode())
        Path(path).with_suffix(".kicad_pro").write_text(json.dumps(PROJECT), encoding="utf-8")

    def plan(self, changes):
        return changes["add"], changes["remove"], []


class OrderedSelectionTests(unittest.TestCase):
    def setUp(self):
        self.live = Editor()
        self.board = job.ns.parse_board(BOARD)
        self.calls = []
        self.drc = {
            "physical_report": {
                "kicad_version": "10.0.9",
                "coordinate_units": "mm",
                "included_severities": ["error", "warning"],
                "violations": [],
                "unconnected_items": [],
            },
            "signatures": [],
            "unconnected_truncated": False,
            "unconnected_nets": {"B": 1},
        }

    def test_explicit_and_region_including_zone_and_pad_edge(self):
        for selector, name in [({"net": "B"}, "B"),
                               ({"region": [2400000, 2900000, 2500000, 3100000]}, "A"),
                               ({"region": [9000000, 15000000, 9100000, 15100000]}, "GND")]:
            with self.subTest(selector=selector):
                self.assertEqual(job.resolve_selection(self.board, [dict(selector, priority=-3)]),
                                 [{"net_name": name, "priority": -3}])

    def test_refuse_names_that_cannot_identify_one_net(self):
        self.board["net_to_classes"].update({" A": ["Default"], 'A"B': ["Default"], "A''B": ["Default"]})
        for name in (" A", 'A"B', "A''B"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                job.resolve_selection(self.board, [{"net": name, "priority": 0}])

    def test_invalid_or_empty_selection_never_routes(self):
        for rules in [[], [{}], [{"net": "A", "priority": True}], [{"net": "A", "priority": 0.5}],
                      [{"net": "missing", "priority": 0}], [{"net_class": "bad", "priority": 1}],
                      [{"region": [1, 2, 1, 3], "priority": 2}], [{"region": [1, 1, 3, 3], "priority": 1}],
                      [{"parts": "J1", "priority": 0}], [{"net": "A", "net_class": "Fast", "priority": 1}]]:
            with self.subTest(rules=rules), self.assertRaises(ValueError):
                job.resolve_selection(self.board, rules)

    def simulate_router(self, cmd, **kwargs):
        def arg(option):
            return cmd[cmd.index(option) + 1]

        name = Path(arg("--only-nets")[1:]).read_text(encoding="utf-8").rstrip("\n")
        dsn = Path(arg("--input")).read_text(encoding="utf-8")
        existing = job.session_copper.dsn_items(dsn)
        self.calls.append((name, set(existing)))
        # KiCad DSN resolution is 10 units per um. Repeat the two original items
        # and all earlier tracks. Leave B open.
        via = next(item[1] for item in existing["GND"] if item[0] == "via")
        nets = [f'(net GND (wire (path F.Cu 2500 30000 -120000 50000 -120000)) '
                f'(via "{via}" 50000 -120000))']
        for net, y in (("CLK", -90000), ("A", -30000)):
            if net in existing or name == net:
                nets.append(f'(net {net} (wire (path F.Cu 2000 30000 {y} 170000 {y})))')
        Path(arg("--output")).write_text(
            '(session job (routes (resolution um 10) (network_out ' + " ".join(nets) + ')))',
            encoding="utf-8")
        Path(arg("--report")).write_text(json.dumps({"unrouted_nets": ["B"] if name == "B" else []}))
        return Mock(returncode=2 if name == "B" else 0)

    def route(self, rules=RULES):
        with patch.object(job.rt, "drc", return_value=self.drc), \
                patch.object(job.rt, "run_hidden", side_effect=self.simulate_router):
            return job.route_selected(self.live, "hyperroute", rules)

    def test_order_class_overlap_summary_determinism_and_one_undo(self):
        outputs = []
        for rules in (RULES, RULES, list(reversed(RULES))):
            self.live = Editor()
            self.calls.clear()
            result = self.route(rules)
            self.assertEqual(result["plan"]["order"], [
                {"net_name": "CLK", "priority": 5}, {"net_name": "A", "priority": 1},
                {"net_name": "B", "priority": 1}])
            self.assertEqual(self.calls, [("CLK", {"GND"}), ("A", {"GND", "CLK"}),
                                          ("B", {"GND", "CLK", "A"})])
            self.assertEqual(result["routed_nets"], ["CLK", "A"])
            self.assertEqual(result["open_nets"], ["B"])
            self.assertEqual(result["unchanged_item_count"], 3)
            self.assertEqual(result["before_sha256"], result["after_sha256"])
            self.assertEqual(len(result["before_sha256"]), 64)
            for item in ("segment", "via", "zone"):
                line = next(s for s in BOARD.splitlines() if s.startswith(" (" + item))
                self.assertIn(line, self.live.text)
            ipc = self.live.board
            ipc.begin_commit.assert_called_once_with()
            ipc.create_items.assert_called_once()
            ipc.remove_items.assert_not_called()
            ipc.push_commit.assert_called_once_with(ipc.begin_commit.return_value, job.UNDO_LABEL)
            ipc.drop_commit.assert_not_called()
            outputs.append((json.dumps(result).encode(), self.live.text.encode()))
        self.assertEqual(outputs[0], outputs[1])
        self.assertEqual(outputs[0], outputs[2])

    def test_unchanged_complete_net_is_not_a_new_route(self):
        with patch.object(job, "_route_one",
                          return_value=({"add": [], "remove": []}, False)):
            result = self.route([{"net": "A", "priority": 0}])
        self.assertEqual(result["routed_nets"], [])
        self.assertEqual(result["open_nets"], [])
        self.live.board.begin_commit.assert_not_called()

    def test_kicad_detects_an_open_net_even_if_the_router_reports_success(self):
        self.drc["unconnected_nets"]["A"] = 1
        result = self.route()
        self.assertEqual(result["open_nets"], ["A", "B"])
        self.assertEqual(result["routed_nets"], ["CLK"])

    def test_incomplete_reports_abort_the_job(self):
        self.drc["unconnected_truncated"] = True
        with self.assertRaisesRegex(ValueError, "open nets"):
            self.route()
        with patch.object(job.session_copper, "changes", return_value={"skipped": ["bad wire"]}), \
                self.assertRaisesRegex(ValueError, "bad wire"):
            self.route()
        self.live.board.begin_commit.assert_not_called()

    def test_each_locked_item_byte_matters(self):
        locked = job._locked(self.board, {"CLK"})
        for old, new in [("0.25", "0.250"), ("size 0.6", "size 0.7"), ("18 18", "18 17")]:
            changed = job.ns.parse_board(BOARD.replace(old, new))
            self.assertNotEqual(job._locked(changed, {"CLK"}), locked)

    def test_refuse_unselected_delta_before_commit(self):
        for key in ("add", "remove"):
            delta = {"add": [], "remove": [], "skipped": []}
            delta[key].append({"net": "GND", "kind": "zone"})
            with patch.object(job.session_copper, "changes", return_value=delta), \
                    self.assertRaisesRegex(ValueError, "locked copper"):
                self.route()
        self.live.board.begin_commit.assert_not_called()

    def test_recheck_live_bytes_after_commit(self):
        def corrupt(items):
            result = self.live.create(items)
            self.live.text = self.live.text.replace("0.25", "0.250")
            return result
        self.live.board.create_items.side_effect = corrupt
        with self.assertRaisesRegex(RuntimeError, "Undo"):
            self.route()

    def test_stale_board_and_drc_refused_before_commit(self):
        with patch.object(self.live, "fingerprint", side_effect=["before", "after"]), \
                self.assertRaisesRegex(ValueError, "edited"):
            self.route()
        with patch.object(job.rt, "drc_comparison",
                          return_value=(["clearance"], {"new_physical_verdict": "new", "reasons": []})), \
                self.assertRaisesRegex(ValueError, "DRC"):
            self.route()
        with patch.object(job.rt, "drc_comparison",
                          return_value=(None, {"new_physical_verdict": "unknown", "reasons": ["missing"]})), \
                self.assertRaisesRegex(ValueError, "incomplete"):
            self.route()
        self.live.board.begin_commit.assert_not_called()

    def test_refuse_zone_edit_missing_from_editor_fingerprint(self):
        def edit_zone(changes):
            self.live.text = self.live.text.replace("18 18", "18 17")
            return changes["add"], changes["remove"], []

        with patch.object(self.live, "fingerprint", return_value="same"), \
                patch.object(self.live, "plan", side_effect=edit_zone), \
                self.assertRaisesRegex(ValueError, "before apply"):
            self.route()
        self.live.board.begin_commit.assert_not_called()

    def test_short_write_rolls_back_whole_job(self):
        self.live.board.create_items.side_effect = lambda items: items[:1]
        with self.assertRaisesRegex(RuntimeError, "Partial write"):
            self.route()
        self.live.board.drop_commit.assert_called_once_with(self.live.board.begin_commit.return_value)
        self.live.board.push_commit.assert_not_called()


if __name__ == "__main__":
    unittest.main()
