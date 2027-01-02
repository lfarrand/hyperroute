# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for KiCad IPC route preview (items 63 and 171).

PreviewReplayTest compares each action with a separate model of the board and its undo history.
The editor test uses Xvfb and kipy to check two successive Undo commands.

Offline tests (run everywhere, no KiCad required) cover:
- Equal-total fixtures where one connection closes and another opens: both nets reported,
  selecting each row highlights the exact right physical pads despite zero net-total delta.
- Per-net copper diff overlay distinguishing unchanged, added, moved, and removed tracks and vias,
  plus deterministic 2D canvas scene & SVG rendering.
- Existing vs newly introduced DRC violation separation with board (x_mm, y_mm) coordinates,
  Apply blocking on new DRC or verification failure, and Apply allowance when only existing DRC
  remains.
- Discard preserving unsaved edits verbatim, stale board / .kicad_dru / .kicad_pro / editor
  Board Setup rule edits invalidating Apply, and single-undo-step Apply + one-Undo restore.
- IPC plugin routing action wiring (`route_unrouted`, `route_selected_nets`,
  `reroute_selected_parts`), `WxUi.preview`, `LogUi.preview`, and `hr_bridge.py preview`.

Live KiCad 10 tests (mandatory when KR_REQUIRE_LIVE=1; run whenever pcbnew + kicad-cli are
available) exercise real `pcbnew` + `ZONE_FILLER` + `kicad-cli pcb drc --refill-zones` on
synthetic KiCad boards covering equal-total offsetting changes, zone-dependent connections
refilled on both comparison copies, existing vs newly introduced DRC violations, Discard
preserving unsaved edits, editing board/rules after preview invalidating Apply, and Apply +
single Undo restoring original copper verbatim.
"""
import contextlib
import copy
import hashlib
import io
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
PLUGIN = os.path.join(ROOT, "kicad_plugin", "hyperroute_ipc")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, PLUGIN)

import connectivity_score as cs  # noqa: E402
import hr_bridge  # noqa: E402
import hr_core  # noqa: E402
import hr_kicad  # noqa: E402
import hr_ui  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402
import route_preview as rp  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_PCBNEW = True
except Exception:  # noqa: BLE001
    HAVE_PCBNEW = False

try:
    import kipy  # noqa: F401
    HAVE_KIPY = True
except ImportError:
    HAVE_KIPY = False


def _find_kicad_cli():
    exe = shutil.which("kicad-cli")
    if exe:
        return exe
    for cand in (r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe", r"C:\Program Files\KiCad\bin\kicad-cli.exe"):
        if os.path.isfile(cand):
            return cand
    return None


KICAD_CLI = _find_kicad_cli()
HAVE_KICAD = HAVE_PCBNEW and KICAD_CLI is not None
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def make_pad(uid, ref, num, x_mm, y_mm, net, layers=("F.Cu",)):
    return {
        "uuid": uid,
        "ref": ref,
        "pad_number": num,
        "x_nm": round(x_mm * 1e6),
        "y_nm": round(y_mm * 1e6),
        "layers": list(layers),
        "net": net,
        "off_board": False,
    }


def make_track(net, layer, x0_mm, y0_mm, x1_mm, y1_mm, width_mm=0.25):
    return {
        "kind": "track",
        "net": net,
        "layer": layer,
        "width": round(width_mm * 1e6),
        "start": [round(x0_mm * 1e6), round(y0_mm * 1e6)],
        "end": [round(x1_mm * 1e6), round(y1_mm * 1e6)],
    }


def make_via(net, x_mm, y_mm, dia_mm=0.6, drill_mm=0.3, layers=("F.Cu", "B.Cu")):
    return {
        "kind": "via",
        "net": net,
        "pos": [round(x_mm * 1e6), round(y_mm * 1e6)],
        "diameter": round(dia_mm * 1e6),
        "drill": round(drill_mm * 1e6),
        "layers": list(layers),
        "padstack": "Via[0-1]_600:300_um",
    }


def make_drc_report(violations=(), unconnected_items=(), *,
                    severities=("error", "warning"), version="10.0.9", units="mm"):
    rep = {
        "coordinate_units": units,
        "violations": list(violations),
        "unconnected_items": list(unconnected_items),
    }
    if version is not None:
        rep["kicad_version"] = version
    if severities is not None:
        rep["included_severities"] = list(severities)
    return rep


def make_drc_viol(vtype, desc, items, severity="error"):
    return {"type": vtype, "severity": severity, "description": desc, "items": items}


def make_drc_item(desc, uid, x_mm, y_mm, net=None):
    it = {"description": desc, "uuid": uid, "pos": {"x": x_mm, "y": y_mm}}
    if net is not None:
        it["net"] = net
    return it


class StatefulMockLive:
    """In-memory mock LiveBoard supporting unsaved edits, single-commit undo, and rules tracking."""

    def __init__(self, board_path=None, copper=None, *, editor_pro_rules=None, fail_plan=None, fail_apply=None):
        self.saved_path = board_path
        self.copper = list(copper or [])
        self.unsaved_edits = ["unsaved_initial_track"]
        self.saved_disk_writes = 0
        self.undo_stack = []
        self.commits = []
        self.editor_pro_rules = editor_pro_rules
        self._rules_rev = "rules-v1"
        self.fail_plan = fail_plan
        self.fail_apply = fail_apply
        self._selection = ({"NET_CLOSE"}, {"R1"})
        self.edit_generation = 0
        self.zone_support = True

    def supports_native_zone_commit(self):
        return self.zone_support

    def move(self, *, revert=False):
        if revert:
            self.unsaved_edits.pop()
        else:
            self.unsaved_edits.append("move")
        if self.edit_generation is not None:
            self.edit_generation += 1

    def path(self):
        return self.saved_path

    def selection(self):
        return self._selection

    def kicad_binary(self, name):
        return None

    def has_pours(self):
        return True

    def fingerprint(self):
        payload = json.dumps({"copper": self.copper, "unsaved": self.unsaved_edits}, sort_keys=True)
        return hashlib.sha256(payload.encode("utf-8")).hexdigest()

    def rules_fingerprint(self):
        return self._rules_rev

    def save_copy(self, path):
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write("(kicad_pcb)\n")
        if self.editor_pro_rules is not None:
            pro_path = os.path.splitext(path)[0] + ".kicad_pro"
            with open(pro_path, "w", encoding="utf-8") as f:
                json.dump(self.editor_pro_rules, f)

    def plan(self, changes):
        if self.fail_plan is not None:
            raise self.fail_plan
        return copy.deepcopy(changes.get("add") or []), copy.deepcopy(changes.get("remove") or []), []

    def apply(self, create, remove, message):
        if self.fail_apply is not None:
            raise self.fail_apply
        if not create and not remove:
            return 0, 0
        self.undo_stack.append(copy.deepcopy(self.copper))
        self.commits.append((message, len(create), len(remove)))
        for rem in remove:
            for idx, cur in enumerate(self.copper):
                if cur == rem:
                    self.copper.pop(idx)
                    break
        self.copper.extend(copy.deepcopy(create))
        if self.edit_generation is not None:
            self.edit_generation += 1
        return len(create), len(remove)

    def undo(self):
        if not self.undo_stack:
            raise RuntimeError("undo stack is empty")
        self.copper = self.undo_stack.pop()
        if self.edit_generation is not None:
            self.edit_generation += 1


# ---------------------------------------------------------------------------
# 1. Equal-total offsetting changes & exact pad highlighting (offline)
# ---------------------------------------------------------------------------

class EqualTotalPadGroupSelectionTest(unittest.TestCase):
    @staticmethod
    def _equal_total_preview(reverse=False, revision="rev-eq", errors=(), route_report=None):
        pads = [
            make_pad("u-close-1", "R1", "1", 10.0, 10.0, "NET_CLOSE", ("F.Cu",)),
            make_pad("u-close-2", "R2", "1", 25.0, 10.0, "NET_CLOSE", ("F.Cu",)),
            make_pad("u-open-1", "R3", "1", 10.0, 25.0, "NET_OPEN", ("F.Cu",)),
            make_pad("u-open-2", "R4", "1", 25.0, 25.0, "NET_OPEN", ("F.Cu",)),
        ]
        t_open = make_track("NET_OPEN", "F.Cu", 10.0, 25.0, 25.0, 25.0)
        t_close = make_track("NET_CLOSE", "F.Cu", 10.0, 10.0, 25.0, 10.0)
        before_snap = {
            "board": "equal_total",
            "pads": pads,
            "pad_groups_by_net": {
                "NET_CLOSE": [["u-close-1"], ["u-close-2"]],
                "NET_OPEN": [["u-open-1", "u-open-2"]],
            },
            "kicad_unconnected": 1,
            "copper_items": [t_open],
        }
        after_snap = {
            "board": "equal_total",
            "pads": pads,
            "pad_groups_by_net": {
                "NET_CLOSE": [["u-close-1", "u-close-2"]],
                "NET_OPEN": [["u-open-1"], ["u-open-2"]],
            },
            "kicad_unconnected": 1,
            "copper_items": [t_close],
        }
        if reverse:
            before_snap, after_snap = after_snap, before_snap
            t_close, t_open = t_open, t_close
        changes = {"add": [t_close], "remove": [t_open], "kept": 0, "skipped": []}
        preview = rp.build_route_preview(
            "equal_total",
            "route_unrouted",
            before_snap,
            after_snap,
            before_drc=make_drc_report(),
            after_drc=make_drc_report(),
            reviewed_changes=changes,
            board_revision=revision, verification_errors=errors, route_report=route_report,
        )
        return preview, changes

    def test_equal_total_lists_both_nets_and_selects_exact_pads(self):
        preview, changes = self._equal_total_preview()
        conn = preview["connectivity"]
        self.assertEqual(conn["opens_before"], 1)
        self.assertEqual(conn["opens_after"], 1)
        self.assertEqual(conn["opens_delta"], 0)
        self.assertEqual(conn["connected_before"], 1)
        self.assertEqual(conn["connected_after"], 1)
        self.assertEqual(conn["connected_delta"], 0)
        self.assertTrue(conn["equal_total_with_offsetting_changes"])
        self.assertEqual(conn["joined_group_events"], 1)
        self.assertEqual(conn["split_group_events"], 1)

        groups = preview["changed_pad_groups"]
        self.assertEqual(len(groups), 2)
        by_net = {g["net"]: (idx, g) for idx, g in enumerate(groups)}
        self.assertEqual(set(by_net), {"NET_CLOSE", "NET_OPEN"})
        self.assertEqual(by_net["NET_CLOSE"][1]["change_kind"], "joined")
        self.assertEqual(by_net["NET_OPEN"][1]["change_kind"], "split")

        live = StatefulMockLive()
        ctrl = rp.RoutePreviewController(
            preview,
            live=live,
            action="route_unrouted",
            action_label="Route unrouted",
            initial_state=rp.capture_board_state(live),
            reviewed_changes=changes,
        )

        # Selecting NET_CLOSE row highlights R1-1 and R2-1 exclusively.
        sel_close = ctrl.select_pad_group(by_net["NET_CLOSE"][0])
        self.assertEqual(sel_close["net"], "NET_CLOSE")
        self.assertEqual([p["pad_id"] for p in sel_close["highlighted_pads"]], ["u-close-1", "u-close-2"])
        self.assertEqual([p["label"] for p in sel_close["highlighted_pads"]], ["R1-1", "R2-1"])
        self.assertEqual(ctrl.canvas_scene()["highlighted_pad_ids"], ["u-close-1", "u-close-2"])
        svg_close = ctrl.render_svg()
        self.assertIn('class="highlighted-pad" data-pad-id="u-close-1"', svg_close)
        self.assertIn('class="highlighted-pad" data-pad-id="u-close-2"', svg_close)
        self.assertNotIn('class="highlighted-pad" data-pad-id="u-open-1"', svg_close)

        # Selecting NET_OPEN row highlights R3-1 and R4-1 exclusively.
        sel_open = ctrl.select_pad_group(by_net["NET_OPEN"][0])
        self.assertEqual(sel_open["net"], "NET_OPEN")
        self.assertEqual([p["pad_id"] for p in sel_open["highlighted_pads"]], ["u-open-1", "u-open-2"])
        self.assertEqual([p["label"] for p in sel_open["highlighted_pads"]], ["R3-1", "R4-1"])
        self.assertEqual(ctrl.canvas_scene()["highlighted_pad_ids"], ["u-open-1", "u-open-2"])

        with self.assertRaises(IndexError):
            ctrl.select_pad_group(99)

        # Summary and table rows include offsetting-changes note and both nets.
        summary = ctrl.format_summary()
        self.assertIn("Total connections are unchanged", summary)
        self.assertIn("NET_CLOSE", summary)
        self.assertIn("NET_OPEN", summary)
        rows = rp.pad_group_table_rows(preview)
        self.assertEqual(len(rows), 2)
        net_rows, ordered = rp.net_copper_table_rows(preview)
        self.assertEqual(set(ordered), {"NET_CLOSE", "NET_OPEN"})
        self.assertEqual(len(net_rows), 2)

    def test_single_multipad_net_equal_total_offsetting_changes(self):
        pads = [
            make_pad("p1", "U1", "1", 1.0, 1.0, "BUS", ("F.Cu",)),
            make_pad("p2", "U1", "2", 2.0, 1.0, "BUS", ("F.Cu",)),
            make_pad("p3", "U2", "1", 10.0, 5.0, "BUS", ("B.Cu",)),
            make_pad("p4", "U2", "2", 12.0, 5.0, "BUS", ("B.Cu",)),
        ]
        prev = rp.build_route_preview(
            "single_net",
            "route_selected_nets",
            {"pads": pads, "pad_groups_by_net": {"BUS": [["p1", "p2"], ["p3"], ["p4"]]}, "copper": {"tracks": 1, "vias": 0, "track_mm": 1.0}},
            {"pads": pads, "pad_groups_by_net": {"BUS": [["p1"], ["p2"], ["p3", "p4"]]}, "copper": {"tracks": 1, "vias": 0, "track_mm": 2.0}},
            before_drc=make_drc_report(),
            after_drc=make_drc_report(),
            reviewed_changes={"add": [], "remove": []},
        )
        self.assertTrue(prev["connectivity"]["equal_total_with_offsetting_changes"])
        kinds = {g["change_kind"]: g["pad_ids"] for g in prev["changed_pad_groups"]}
        self.assertEqual(kinds, {"joined": ["p3", "p4"], "split": ["p1", "p2"]})
        self.assertEqual(prev["copper"]["totals"]["before_tracks"], 1)
        self.assertEqual(prev["copper"]["totals"]["after_tracks"], 1)


# ---------------------------------------------------------------------------
# Replay preview requests and check the complete undo history.
# ---------------------------------------------------------------------------

class PreviewReplayTest(unittest.TestCase):
    """Compare every prefix with a model that uses no controller state or digests."""

    def replay(self, actions, *, inspect=True, notifications=True):
        tracks = [make_track("NET_OPEN", "F.Cu", 10, 25, 25, 25),
                  make_track("NET_CLOSE", "F.Cu", 10, 10, 25, 10)]
        live = StatefulMockLive(copper=[copy.deepcopy(tracks[0])])
        if not notifications:
            live.edit_generation = None
        inputs = {"variant": "A", "loads": [1], "settings": {"threads": 1}}
        copper, edits, rules, commits = 0, 0, 1, 0
        history = []
        revision = 0
        approved = None
        ctrl = pending = None

        def start(fail=False):
            state = rp.begin_preview(live, inputs=lambda: rp.preview_inputs(**inputs))
            preview, changes = EqualTotalPadGroupSelectionTest._equal_total_preview(
                reverse=bool(copper), revision=state["board_revision"],
                errors=["second check failed"] if fail else ())
            summary = preview["connectivity"]
            self.assertEqual(summary["complete_nets_before"], summary["complete_nets_after"])
            self.assertEqual((summary["joined_group_events"], summary["split_group_events"]), (1, 1))
            return dict(preview=preview, live=live, action="route_unrouted",
                        initial_state=state, reviewed_changes=changes)

        for i, action in enumerate(actions):
            prefix = " ".join(actions[:i + 1])
            if action in ("preview", "replace", "fail"):
                revision += 1
                ctrl = rp.RoutePreviewController(**start(action == "fail"))
                approved = None if action == "fail" else (revision, 1 - copper)
            elif action == "start":
                revision += 1
                pending = start()
                pending_revision = revision
                approved = None
            elif action == "late" and pending:
                # The older worker finishes after cancellation or replacement.
                if pending_revision != revision:
                    late = rp.RoutePreviewController(**pending)
                    self.assertFalse(late.apply()["applied"], prefix)
                    pending = None
            elif action == "cancel":
                revision += 1
                if pending:
                    rp.cancel_preview(live, pending["initial_state"])
                if ctrl:
                    rp.cancel_preview(live, ctrl.initial_state)
                approved = None
            elif action == "discard" and ctrl:
                ctrl.discard()
                approved = None
            elif action == "edit":
                live.move()
                edits += 1
                approved = None
            elif action == "revert" and edits:
                live.move(revert=True)
                edits -= 1
                approved = None
            elif action == "move-back":
                # Both events occur between controller reads.
                live.move()
                live.move(revert=True)
                if notifications:
                    approved = None
            elif action == "rules":
                rules += 1
                live._rules_rev = "rules-v%d" % rules
                approved = None
            elif action == "apply" and ctrl:
                result = ctrl.apply()
                self.assertEqual(result["applied"], approved is not None, prefix)
                if approved is not None:
                    self.assertEqual(approved[0], revision, prefix)
                    history.append(copper)
                    copper = approved[1]
                    commits += 1
                    approved = None
            elif action == "undo" and history:
                live.undo()
                copper = history.pop()
                approved = None
            if ctrl and inspect:
                self.assertEqual(ctrl.check_apply_readiness()["can_apply"], approved is not None, prefix)
            self.assertEqual(live.copper, [tracks[copper]], prefix)
            self.assertEqual(live.undo_stack, [[tracks[n]] for n in history], prefix)
            self.assertEqual(len(live.commits), commits, prefix)
            self.assertEqual(live.unsaved_edits, ["unsaved_initial_track"] + ["move"] * edits, prefix)
            self.assertEqual(live.rules_fingerprint(), "rules-v%d" % rules, prefix)
            self.assertEqual(live.saved_disk_writes, 0, prefix)

    def replay_zones(self, actions):
        # The model stores complete board contents. The adapter receives only a delta.
        live = StatefulMockLive()
        track = make_track("GND", "F.Cu", 2, 2, 5, 2)
        zone = {"kind": "zone", "net": "GND", "layers": ["F.Cu"],
                "outline": [[1000000, 1000000], [8000000, 1000000], [8000000, 8000000]],
                "priority": 0, "clearance": 300000, "min_thickness": 250000,
                "pad_connection": "thermal", "name": ""}
        expected = []
        history = []
        commits = 0
        approved = None
        ctrl = None
        for i, action in enumerate(actions):
            prefix = " ".join(actions[:i + 1])
            if action in ("zones", "unsupported"):
                live.zone_support = action == "zones"
                state = rp.begin_preview(live, inputs=lambda: rp.preview_inputs(settings={}))
                changes = {"add": [], "remove": []}
                changes["remove" if expected else "add"] = copy.deepcopy([track, zone])
                snap = {"pads": [], "copper_items": []}
                preview = rp.build_route_preview(
                    "zones", "route_unrouted", snap, snap, reviewed_changes=changes,
                    before_drc=make_drc_report(), after_drc=make_drc_report(),
                    board_revision=state["board_revision"], zone_count_before=int(bool(expected)),
                    zone_count_after=int(not expected))
                ctrl = rp.RoutePreviewController(preview, live=live, action="route_unrouted",
                                                 initial_state=state, reviewed_changes=changes)
                self.assertIn("GND on F.Cu", ctrl.format_summary(), prefix)
                approved = ([] if expected else [track, zone]) if action == "zones" else None
            elif action == "move-back":
                live.move()
                live.move(revert=True)
                approved = None
            elif action == "tamper":
                ctrl.reviewed_changes["add"][1]["priority"] += 1
                approved = None
            elif action == "cancel":
                rp.cancel_preview(live, ctrl.initial_state)
                approved = None
            elif action == "apply":
                result = ctrl.apply()
                self.assertEqual(result["applied"], approved is not None, prefix)
                if approved is not None:
                    history.append(expected)
                    expected = approved
                    commits += 1
                    approved = None
            elif action == "undo" and history:
                live.undo()
                expected = history.pop()
                approved = None
            elif action in ("rollback", "partial"):
                # Exercise the real IPC transaction after the zone removal succeeds.
                host = mock.Mock()
                original = copy.deepcopy(live.copper)

                def remove_zone(items):
                    live.copper.remove(items[1])
                    raise RuntimeError("track removal failed")

                host.remove_items.side_effect = remove_zone
                if action == "partial":
                    host.drop_commit.side_effect = RuntimeError("drop failed")
                else:
                    host.drop_commit.side_effect = lambda commit: setattr(live, "copper", original)
                adapter = hr_kicad.LiveBoard(types.SimpleNamespace(get_board=lambda: host))
                with mock.patch.object(live, "apply", side_effect=adapter.apply):
                    result = ctrl.apply()
                    self.assertFalse(result["applied"], prefix)
                    if action == "partial":
                        self.assertIn("drop failed", result["message"], prefix)
                        self.assertFalse(ctrl.apply()["applied"], prefix)
                        expected = [track]
                        approved = None
                    else:
                        self.assertIsNone(result["rollback_error"], prefix)
                    host.begin_commit.assert_called_once()
                    host.drop_commit.assert_called_once()
            self.assertEqual(live.copper, expected, prefix)
            self.assertEqual(live.undo_stack, history, prefix)
            self.assertEqual(len(live.commits), commits, prefix)
            self.assertEqual(ctrl.check_apply_readiness()["can_apply"], approved is not None, prefix)

    def test_seeded_zone_transactions(self):
        for seed in range(16):
            rng = random.Random(seed)
            blocks = ["zones apply apply unsupported apply zones rollback apply undo undo", "unsupported apply",
                      "zones cancel apply", "zones move-back apply", "zones tamper apply"]
            rng.shuffle(blocks)
            with self.subTest(seed=seed):
                self.replay_zones((" ".join(blocks) + " zones apply zones partial apply").split())

    def test_model_detects_unapproved_zone(self):
        # Inject a different zone after approval. The write count still matches.
        plan = StatefulMockLive.plan

        def wrong_zone(live, changes):
            create, remove, notes = plan(live, changes)
            create[1]["priority"] += 1
            return create, remove, notes

        with mock.patch.object(StatefulMockLive, "plan", wrong_zone):
            with self.assertRaisesRegex(AssertionError, "zones apply"):
                self.replay_zones(["zones", "apply"])

    def test_zone_support_lost_during_plan_blocks_the_first_write(self):
        plan = StatefulMockLive.plan

        def lose_support(live, changes):
            live.zone_support = False
            return plan(live, changes)

        with mock.patch.object(StatefulMockLive, "plan", lose_support):
            live = StatefulMockLive()
            state = rp.capture_board_state(live)
            changes = {"add": [{"kind": "zone", "net": "GND"}]}
            snap = {"pads": [], "copper_items": []}
            for refill in (False, True):
                preview = rp.build_route_preview(
                    "zones", "route_unrouted", snap, snap, reviewed_changes=changes,
                    before_drc=make_drc_report(), after_drc=make_drc_report(), zones_refilled=refill)
                ctrl = rp.RoutePreviewController(preview, live=live, action="route_unrouted",
                                                 initial_state=state, reviewed_changes=changes)
                result = ctrl.apply()
                self.assertFalse(result["applied"])
                self.assertIn("one undo step" if refill else "zone refill", result["message"])
                self.assertEqual((live.copper, live.undo_stack), ([], []))

    def test_edit_notifications_and_digest_only_host(self):
        for notifications in (True, False):
            with self.subTest(notifications=notifications):
                self.replay("preview move-back apply".split(), notifications=notifications)
                self.replay("preview edit revert apply".split(), notifications=notifications)
        live = StatefulMockLive()
        live.edit_generation = None
        live.board = types.SimpleNamespace(edit_generation=lambda: 0)
        state = rp.capture_board_state(live)
        live.board.edit_generation = 2
        self.assertFalse(rp.compare_board_states(state, rp.capture_board_state(live))[0])
        with self.assertRaisesRegex(ValueError, "during the read"):
            rp.capture_board_state(live, initial_generation=0)
        live.board.edit_generation = -1
        with self.assertRaisesRegex(ValueError, "Invalid board edit counter"):
            rp.capture_board_state(live)

    def test_changed_or_unreadable_inputs_retire_approval(self):
        with tempfile.TemporaryDirectory() as work:
            board = os.path.join(work, "test.kicad_pcb")
            sidecar = os.path.join(work, "loads.json")
            for field in ("board", "sidecar", "variant", "loads", "settings", "missing", "denied", "copper"):
                with self.subTest(field=field):
                    for path in (board, sidecar):
                        with open(path, "wb") as f:
                            f.write(b"1")
                    inputs = dict(settings={"threads": 1}, variant="A", loads=[1], sidecars=[sidecar])
                    live = StatefulMockLive(board)
                    state = rp.begin_preview(live, original_path=board, inputs=lambda: rp.preview_inputs(**inputs))
                    preview, changes = EqualTotalPadGroupSelectionTest._equal_total_preview(
                        revision=state["board_revision"])
                    ctrl = rp.RoutePreviewController(
                        preview, live=live, action="route_unrouted", initial_state=state,
                        original_path=board, reviewed_changes=changes)
                    self.assertTrue(ctrl.check_apply_readiness()["can_apply"])
                    if field in ("board", "sidecar"):
                        with open(board if field == "board" else sidecar, "wb") as f:
                            f.write(b"2")
                    elif field == "missing":
                        os.remove(sidecar)
                    elif field == "denied":
                        with mock.patch("builtins.open", side_effect=PermissionError("access denied")):
                            self.assertIn("access denied", ctrl.apply()["message"])
                    elif field == "copper":
                        ctrl.reviewed_changes["add"].clear()
                    else:
                        inputs[field] = {"variant": "B", "loads": [2], "settings": {"threads": 2}}[field]
                    self.assertFalse(ctrl.apply()["applied"])
                    self.assertEqual((live.copper, live.undo_stack, live.commits), ([], [], []))

    def test_empty_change_or_failed_check_without_diagnostics_blocks_apply(self):
        for empty in (True, False):
            with self.subTest(empty=empty):
                live = StatefulMockLive()
                changes = {"add": [] if empty else [make_track("A", "F.Cu", 0, 0, 1, 0)], "remove": []}
                snap = {"pads": [], "pad_groups_by_net": {}, "copper_items": []}
                preview = rp.build_route_preview("demo", "route_unrouted", snap, snap,
                                                 before_drc=make_drc_report(), after_drc=make_drc_report(),
                                                 reviewed_changes=changes)
                if not empty:
                    preview["verification"] = {"ok": False, "errors": []}
                ctrl = rp.RoutePreviewController(preview, live=live, action="route_unrouted",
                                                 initial_state=rp.capture_board_state(live), reviewed_changes=changes)
                result = ctrl.apply()
                self.assertFalse(result["applied"])
                self.assertIn("no copper changes" if empty else "verification did not pass", result["message"])
                self.assertEqual((live.copper, live.undo_stack), ([], []))

    def test_cancel_while_planning_stops_the_first_write(self):
        live = StatefulMockLive()
        state = rp.begin_preview(live, inputs=lambda: rp.preview_inputs(settings={}))
        preview, changes = EqualTotalPadGroupSelectionTest._equal_total_preview(revision=state["board_revision"])
        ctrl = rp.RoutePreviewController(preview, live=live, action="route_unrouted",
                                         initial_state=state, reviewed_changes=changes)
        plan = live.plan

        def cancel(changes):
            rp.cancel_preview(live, state)
            return plan(changes)

        with mock.patch.object(live, "plan", side_effect=cancel):
            self.assertTrue(ctrl.apply()["stale"])
        self.assertEqual((live.copper, live.undo_stack, live.commits), ([], [], []))

    def test_selector_and_current_files_contribute_to_the_result_key(self):
        with tempfile.TemporaryDirectory() as work:
            name = os.path.join(work, "input")
            for flag, prefix in (("--only-nets", "@"), ("--currents-file", "")):
                with self.subTest(flag=flag):
                    args = [flag, prefix + name]
                    with open(name, "w") as f:
                        f.write("1")
                    before = rp.routing_inputs(args, {})
                    with open(name, "w") as f:
                        f.write("2")
                    self.assertNotEqual(rp.routing_inputs(args, {}), before)

    def test_failed_second_write_never_claims_a_clean_rollback(self):
        for mode in ("exception", "short count", "drop failed"):
            with self.subTest(mode=mode):
                preview, changes = EqualTotalPadGroupSelectionTest._equal_total_preview()
                live = StatefulMockLive(copper=changes["remove"])
                ctrl = rp.RoutePreviewController(
                    preview, live=live, action="route_unrouted", initial_state=rp.capture_board_state(live),
                    reviewed_changes=changes)

                def partial(create, remove, message):
                    live.copper.remove(remove[0])
                    if mode == "short count":
                        return 0, 1
                    error = RuntimeError("create failed")
                    if mode == "drop failed":
                        error.rollback_error = RuntimeError("drop failed")
                    raise error

                with mock.patch.object(live, "apply", side_effect=partial) as apply:
                    result = ctrl.apply()
                    self.assertFalse(result["applied"])
                    self.assertIn("did not confirm rollback", result["message"])
                    self.assertIn("drop failed" if mode == "drop failed" else "partial write",
                                  result["message"].lower())
                    self.assertIsNotNone(result["rollback_error"])
                    self.assertFalse(ctrl.apply()["applied"])
                    apply.assert_called_once()

    def test_replacement_during_setup_keeps_the_new_input_reader(self):
        live = StatefulMockLive()

        def start_replacement():
            rp.begin_preview(live, inputs=lambda: "new")
            return "old"

        first = rp.begin_preview(live, inputs=start_replacement)
        rp.cancel_preview(live, first)
        self.assertEqual(live._preview_inputs(), "new")

    def test_refused_replacement_retires_even_a_delayed_success(self):
        # A failed worker can leave the previous session and comparison copies in place.
        # A new revision must not give approval to the old copper.
        for embedded, code, obj in ((False, "input.read", "a.dsn"), (True, "preflight.rules", "wire_via")):
            with self.subTest(embedded=embedded):
                live = StatefulMockLive(copper=[make_track("NET_OPEN", "F.Cu", 10, 25, 25, 25)])
                before = live.fingerprint()
                refusal = {"ok": False, "code": code, "object": obj, "completed_outputs": []}

                def start():
                    return rp.begin_preview(live, inputs=lambda: rp.preview_inputs(settings={}))

                def finish(state, report=None):
                    preview, changes = EqualTotalPadGroupSelectionTest._equal_total_preview(
                        revision=state["board_revision"], route_report=report if embedded else None)
                    if embedded and report is refusal:
                        self.assertFalse(preview["can_apply_static"])
                    return rp.RoutePreviewController(
                        preview, live=live, action="route_unrouted", initial_state=state,
                        reviewed_changes=changes, report=None if embedded else report)

                first = start()
                approved = finish(first, {"ok": True})
                self.assertTrue(approved.check_apply_readiness()["can_apply"])
                second = start()
                rp.cancel_preview(live, first)
                self.assertFalse(approved.apply()["applied"])
                delayed = finish(second)
                self.assertTrue(delayed.check_apply_readiness()["can_apply"])
                rejected = finish(second, refusal)
                # The refusal must retire the request before any UI readiness check.
                with mock.patch.object(live, "plan", wraps=live.plan) as plan:
                    self.assertFalse(delayed.apply()["applied"])
                    self.assertFalse(rejected.check_apply_readiness(recheck_live=False)["can_apply"])
                    result = rejected.apply()
                    self.assertFalse(result["applied"])
                    self.assertIn(code, result["message"])
                    self.assertIn(obj, result["message"])
                    plan.assert_not_called()
                third = start()
                self.assertFalse(finish(second, refusal).apply()["applied"])
                self.assertTrue(finish(third).check_apply_readiness()["can_apply"])
                self.assertEqual(live.fingerprint(), before)
                self.assertEqual((live.commits, live.undo_stack, live.saved_disk_writes), ([], [], 0))

    def test_missing_second_output_cannot_reuse_previous_artifacts(self):
        with tempfile.TemporaryDirectory() as work:
            with open(os.path.join(work, "artifacts.json"), "w", encoding="utf-8") as f:
                json.dump({"old": True}, f)
            runner = mock.Mock(return_value=types.SimpleNamespace(returncode=0))
            with self.assertRaisesRegex(RuntimeError, "did not write"):
                rp.prepare_preview_via_bridge("copy.kicad_pcb", {}, work, "python", runner=runner)
            self.assertTrue(os.path.isfile(os.path.join(work, "changes.json")))

    def test_seeded_sequences(self):
        actions = "preview replace start late edit revert rules cancel discard fail apply apply undo".split()
        for seed in range(16):
            rng = random.Random(seed)
            with self.subTest(seed=seed):
                self.replay(["preview"] + [rng.choice(actions) for _ in range(48)])

    def test_short_replays(self):
        for sequence in (
            "preview edit revert apply",
            "start replace late apply apply undo apply",
            "start cancel late",
            "preview cancel apply",
            "preview discard apply",
            "fail apply preview apply replace apply undo undo",
            "preview rules apply",
        ):
            with self.subTest(sequence=sequence):
                self.replay(sequence.split())

    def test_model_detects_stale_acceptance(self):
        with mock.patch.object(rp.RoutePreviewController, "recheck_live_state", return_value=(True, [], None)):
            with self.assertRaisesRegex(AssertionError, "preview edit apply"):
                self.replay(["preview", "edit", "apply"], inspect=False)

    def test_separate_plugin_processes_and_adapters_stay_isolated(self):
        with tempfile.TemporaryDirectory() as work:
            board = os.path.join(work, "shared.kicad_pcb")
            with open(board, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)\n")
            shared_work = os.path.join(work, "shared_work")
            os.makedirs(shared_work)
            fake_router = os.path.join(work, "fake_router.py")
            with open(fake_router, "w", encoding="utf-8") as f:
                f.write(
                    "import json, os, sys\n"
                    "a = sys.argv[1:]\n"
                    "opt = {a[i]: a[i + 1] for i in range(len(a) - 1) if a[i].startswith('--')}\n"
                    "y_unit = int(os.environ['TEST_Y_UNIT'])\n"
                    "ses = ('(session s (routes (resolution um 10) (network_out (net NET_CLOSE '\n"
                    "       f'(wire (path F.Cu 2500 50000 {y_unit} 150000 {y_unit}))))))')\n"
                    "with open(opt['--output'], 'w', encoding='utf-8') as out:\n"
                    "    out.write(ses)\n"
                    "rep = {'connections': 1, 'connections_routed': 1, 'nets_complete': 1,\n"
                    "       'nets_to_route': 1, 'seconds': 0.1, 'notes': [], 'existing_violations': []}\n"
                    "with open(opt['--report'], 'w', encoding='utf-8') as out:\n"
                    "    json.dump(rep, out)\n"
                )
            worker = os.path.join(work, "ipc_worker.py")
            with open(worker, "w", encoding="utf-8") as f:
                f.write(
                    "import json, os, sys, types\n"
                    "from unittest import mock\n"
                    "root, board, shared_work, fake_router, mode = sys.argv[1:6]\n"
                    "cancel_route = mode == 'cancel'\n"
                    "sys.path.insert(0, os.path.join(root, 'kicad_plugin', 'hyperroute_ipc'))\n"
                    "sys.path.insert(0, os.path.join(root, 'tools'))\n"
                    "sys.path.insert(0, os.path.join(root, 'tests', 'python'))\n"
                    "import hr_core, kicad_roundtrip as rt, test_route_preview as trp\n"
                    "def export_runner(cmd, **kw):\n"
                    "    with open(cmd[4], 'w', encoding='utf-8') as df:\n"
                    "        df.write('(pcb x (resolution um 10) (network (net NET_CLOSE (pins R1-1 R2-1))) (wiring))\\n')\n"
                    "    return types.SimpleNamespace(returncode=0, stdout=json.dumps({'pour_nets': []}) + '\\n', stderr='')\n"
                    "def fake_artifacts(copy_path, changes, preview_dir, kicad_python, kicad_cli):\n"
                    "    pads = [trp.make_pad('p1', 'R1', '1', 5.0, 5.0, 'NET_CLOSE'),\n"
                    "            trp.make_pad('p2', 'R2', '1', 15.0, 5.0, 'NET_CLOSE')]\n"
                    "    return {\n"
                    "        'before_board_path': copy_path, 'after_board_path': copy_path,\n"
                    "        'before_snapshot': {'pads': pads, 'pad_groups_by_net': {'NET_CLOSE': [['p1'], ['p2']]}, 'copper_items': []},\n"
                    "        'after_snapshot': {'pads': pads, 'pad_groups_by_net': {'NET_CLOSE': [['p1', 'p2']]}, 'copper_items': changes['add']},\n"
                    "        'before_drc': trp.make_drc_report(), 'after_drc': trp.make_drc_report(),\n"
                    "        'zones_refilled': True, 'zone_count_before': 0, 'zone_count_after': 0,\n"
                    "        'pour_count': 0, 'verification_errors': [],\n"
                    "    }\n"
                    "captured = {}\n"
                    "class CaptureUi:\n"
                    "    supports_preview = True\n"
                    "    def progress(self, title):\n"
                    "        return types.SimpleNamespace(\n"
                    "            update=lambda text: not (cancel_route and text == 'Routing'),\n"
                    "            pump=lambda: True, close=lambda: None)\n"
                    "    def info(self, text): pass\n"
                    "    def error(self, text): pass\n"
                    "    def preview(self, ctrl):\n"
                    "        captured['workdir'] = ctrl.workdir\n"
                    "        captured['initial_state'] = ctrl.initial_state\n"
                    "        captured['board_revision'] = ctrl.preview['board_revision']\n"
                    "        captured['changes_digest'] = ctrl.preview['changes_digest']\n"
                    "        ctrl.discard()\n"
                    "        return ctrl.status\n"
                    "real_rc = rt.router_command\n"
                    "def cmd_patch(router, *a, **kw):\n"
                    "    k, argv = real_rc(router, *a, **kw)\n"
                    "    return k, [sys.executable, fake_router] + argv[1:]\n"
                    "live = trp.StatefulMockLive(board)\n"
                    "with mock.patch.object(rt, 'find_router', return_value='/bin/hyperroute'), \\\n"
                    "        mock.patch.object(rt, 'router_command', cmd_patch):\n"
                    "    code = hr_core.run('route_unrouted', live, CaptureUi(), {}, shared_work,\n"
                    "                       runner=export_runner, preview_builder=fake_artifacts, poll_s=0)\n"
                    "captured['code'] = code\n"
                    "captured['files'] = sorted(os.listdir(captured['workdir']))\n"
                    "print(json.dumps(captured))\n"
                )

            procs = [
                subprocess.Popen(
                    [sys.executable, worker, ROOT, board, shared_work, fake_router, mode],
                    env=dict(os.environ, TEST_Y_UNIT=str(y_unit)),
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                )
                for y_unit, mode in ((-50000, "ok"), (-70000, "ok"), (-90000, "cancel"))
            ]
            outputs = []
            for p in procs:
                out, err = p.communicate(timeout=120)
                self.assertEqual(p.returncode, 0, err)
                outputs.append(json.loads(out.strip().splitlines()[-1]))

            dirs = [o["workdir"] for o in outputs]
            self.assertEqual(len(set(dirs)), 3)
            for idx, dpath in enumerate(dirs):
                self.assertEqual(os.path.dirname(dpath), shared_work)
                self.assertTrue(os.path.isfile(os.path.join(dpath, "shared.kicad_pcb")))
                self.assertTrue(os.path.isfile(os.path.join(dpath, "shared.dsn")))
                self.assertTrue(os.path.isfile(os.path.join(dpath, "shared.ses")))
                self.assertTrue(os.path.isfile(os.path.join(dpath, "shared.route.json")))
                self.assertEqual(os.path.exists(os.path.join(dpath, "cancel")), idx == 2)
            self.assertFalse(os.path.exists(os.path.join(shared_work, "cancel")))

            owners = [o["initial_state"]["owner"] for o in outputs]
            revs = [o["board_revision"] for o in outputs]
            self.assertEqual([o["initial_state"]["generation"] for o in outputs], [1, 1, 1])
            self.assertEqual(len(set(owners)), 3)
            self.assertEqual(len(set(revs)), 3)
            self.assertNotEqual(outputs[0]["changes_digest"], outputs[1]["changes_digest"])

            # Two adapters use the same board.
            t0 = make_track("NET_OPEN", "F.Cu", 10.0, 25.0, 25.0, 25.0)
            t_a = make_track("NET_CLOSE", "F.Cu", 10.0, 10.0, 25.0, 10.0)
            t_b = make_track("NET_CLOSE", "F.Cu", 10.0, 12.0, 25.0, 12.0)

            class SharedBoardBacking:
                def __init__(self):
                    self.copper = [copy.deepcopy(t0)]
                    self.undo_stack = []
                    self.commits = []

            class AdapterView(StatefulMockLive):
                def __init__(self, backing):
                    super().__init__(board)
                    self.copper = backing.copper
                    self.undo_stack = backing.undo_stack
                    self.commits = backing.commits

                def apply(self, create, remove, message):
                    self.undo_stack.append(copy.deepcopy(self.copper))
                    for rem in remove:
                        self.copper.remove(rem)
                    for add in create:
                        self.copper.append(copy.deepcopy(add))
                    self.commits.append((message, len(create), len(remove)))
                    return len(create), len(remove)

                def undo(self):
                    prev = self.undo_stack.pop()
                    self.copper[:] = prev

            backing = SharedBoardBacking()
            live_a = AdapterView(backing)
            live_b = AdapterView(backing)
            shared_inputs = lambda: rp.preview_inputs(settings={"threads": 1})
            state_a = rp.begin_preview(live_a, original_path=board, inputs=shared_inputs)
            state_b = rp.begin_preview(live_b, original_path=board, inputs=shared_inputs)
            self.assertEqual((state_a["generation"], state_b["generation"]), (1, 1))
            self.assertNotEqual(state_a["owner"], state_b["owner"])
            self.assertNotEqual(state_a["board_revision"], state_b["board_revision"])

            prev_a, _ = EqualTotalPadGroupSelectionTest._equal_total_preview(revision=state_a["board_revision"])
            changes_a = {"add": [t_a], "remove": [t0], "kept": 0, "skipped": []}
            prev_a["changes_digest"] = rp._digest(changes_a)
            prev_b, _ = EqualTotalPadGroupSelectionTest._equal_total_preview(revision=state_b["board_revision"])
            changes_b = {"add": [t_b], "remove": [t0], "kept": 0, "skipped": []}
            prev_b["changes_digest"] = rp._digest(changes_b)

            ctrl_a = rp.RoutePreviewController(
                prev_a, live=live_a, action="route_unrouted", initial_state=state_a,
                original_path=board, reviewed_changes=changes_a)
            ctrl_b = rp.RoutePreviewController(
                prev_b, live=live_b, action="route_unrouted", initial_state=state_b,
                original_path=board, reviewed_changes=changes_b)

            # Adapter B cannot cancel a request on adapter A.
            rp.cancel_preview(live_a, state_b)
            self.assertTrue(ctrl_a.check_apply_readiness()["can_apply"])

            # The revision of preview B does not match request A.
            cross_rev = rp.RoutePreviewController(
                prev_b, live=live_a, action="route_unrouted", initial_state=state_a,
                original_path=board, reviewed_changes=changes_b)
            res_cross_rev = cross_rev.apply()
            self.assertFalse(res_cross_rev["applied"])
            self.assertIn("another request", res_cross_rev["message"])

            # Adapter A rejects request B and keeps request A.
            cross_owner = rp.RoutePreviewController(
                prev_b, live=live_a, action="route_unrouted", initial_state=state_b,
                original_path=board, reviewed_changes=changes_b)
            res_cross_owner = cross_owner.apply()
            self.assertFalse(res_cross_owner["applied"])
            self.assertTrue(res_cross_owner["stale"])
            self.assertIn("another plugin instance", res_cross_owner["message"])
            self.assertTrue(ctrl_a.check_apply_readiness()["can_apply"])

            # A forged generation state without an owner cannot match a fresh adapter.
            fresh_live = AdapterView(backing)
            forged = dict(state_a)
            forged.pop("owner")
            forged_ctrl = rp.RoutePreviewController(
                prev_a, live=fresh_live, action="route_unrouted", initial_state=forged,
                original_path=board, reviewed_changes=changes_a)
            self.assertFalse(forged_ctrl.apply()["applied"])

            # The digest for A must not match the copper from B.
            swapped = rp.RoutePreviewController(
                prev_a, live=live_a, action="route_unrouted", initial_state=state_a,
                original_path=board, reviewed_changes=changes_b)
            res_swap = swapped.apply()
            self.assertFalse(res_swap["applied"])
            self.assertIn("differs from the reviewed changes", res_swap["message"])

            # After Apply on A, adapter B must reject its old result.
            res_a = ctrl_a.apply()
            self.assertTrue(res_a["applied"], res_a)
            self.assertEqual(backing.copper, [t_a])
            self.assertEqual(len(backing.commits), 1)
            res_b = ctrl_b.apply()
            self.assertFalse(res_b["applied"])
            self.assertTrue(res_b["stale"])
            self.assertEqual(backing.copper, [t_a])
            self.assertEqual(len(backing.commits), 1)

            # One Undo restores the original copper.
            live_a.undo()
            self.assertEqual(backing.copper, [t0])

class PerNetCopperDiffOverlayTest(unittest.TestCase):
    def test_distinguishes_added_moved_removed_and_unchanged_tracks_and_vias(self):
        # Unchanged track (reversed endpoints + 0.4 um rounding in after), moved track (shifted 1 mm in Y),
        # removed far track, added far track (>10 mm away so NOT paired as moved),
        # plus unchanged/moved/removed/added vias.
        t_keep_b = make_track("{slash}SPI_MOSI", "F.Cu", 10.0, 10.0, 20.0, 10.0, 0.25)
        t_keep_a = {
            "kind": "track", "net": "/SPI_MOSI", "layer": "F.Cu", "width": 250200,
            "start": [20_000_300, 10_000_000], "end": [10_000_000, 10_000_200],
        }
        t_mov_b = make_track("/SPI_MOSI", "F.Cu", 10.0, 15.0, 20.0, 15.0, 0.25)
        t_mov_a = make_track("/SPI_MOSI", "F.Cu", 10.0, 16.0, 20.0, 16.0, 0.25)
        t_rem = make_track("/SPI_MOSI", "B.Cu", 2.0, 2.0, 4.0, 2.0, 0.25)
        t_add = make_track("/SPI_MOSI", "B.Cu", 40.0, 40.0, 45.0, 40.0, 0.25)
        t_other = make_track("GND", "F.Cu", 1.0, 1.0, 5.0, 1.0, 0.4)

        v_keep = make_via("/SPI_MOSI", 20.0, 10.0)
        v_mov_b = make_via("/SPI_MOSI", 20.0, 15.0)
        v_mov_a = make_via("/SPI_MOSI", 20.0, 16.0)
        v_rem = make_via("/SPI_MOSI", 2.0, 2.0)
        v_add = make_via("/SPI_MOSI", 45.0, 40.0)
        v_other = make_via("GND", 5.0, 1.0)

        before_cu = [t_keep_b, t_mov_b, t_rem, t_other, v_keep, v_mov_b, v_rem, v_other]
        after_cu = [t_keep_a, t_mov_a, t_add, t_other, v_keep, v_mov_a, v_add, v_other]

        pads = [
            make_pad("p1", "U1", "1", 10.0, 10.0, "/SPI_MOSI", ("F.Cu",)),
            make_pad("p2", "U2", "1", 45.0, 40.0, "/SPI_MOSI", ("B.Cu",)),
        ]
        prev = rp.build_route_preview(
            "overlay_board",
            "route_selected_nets",
            {"pads": pads, "pad_groups_by_net": {"/SPI_MOSI": [["p1"], ["p2"]]}, "copper_items": before_cu},
            {"pads": pads, "pad_groups_by_net": {"/SPI_MOSI": [["p1", "p2"]]}, "copper_items": after_cu},
            before_drc=make_drc_report(),
            after_drc=make_drc_report(),
            reviewed_changes={"add": [t_mov_a, t_add, v_mov_a, v_add], "remove": [t_mov_b, t_rem, v_mov_b, v_rem]},
        )

        spi = prev["copper"]["per_net"]["/SPI_MOSI"]
        c = spi["counts"]
        self.assertEqual((c["unchanged_tracks"], c["moved_tracks"], c["removed_tracks"], c["added_tracks"]), (1, 1, 1, 1))
        self.assertEqual((c["unchanged_vias"], c["moved_vias"], c["removed_vias"], c["added_vias"]), (1, 1, 1, 1))
        # Conservation invariants
        self.assertEqual(c["before_tracks"], c["unchanged_tracks"] + c["moved_tracks"] + c["removed_tracks"])
        self.assertEqual(c["after_tracks"], c["unchanged_tracks"] + c["moved_tracks"] + c["added_tracks"])
        self.assertEqual(c["before_vias"], c["unchanged_vias"] + c["moved_vias"] + c["removed_vias"])
        self.assertEqual(c["after_vias"], c["unchanged_vias"] + c["moved_vias"] + c["added_vias"])

        self.assertEqual(prev["copper"]["changed_nets"], ["/SPI_MOSI"])

        live = StatefulMockLive()
        ctrl = rp.RoutePreviewController(
            prev, live=live, action="route_selected_nets", initial_state=rp.capture_board_state(live),
            reviewed_changes={"add": [], "remove": []},
        )
        ov_net = ctrl.select_net("{slash}SPI_MOSI")
        self.assertEqual(ov_net["net"], "/SPI_MOSI")
        self.assertEqual(len(ov_net["moved"]), 2)
        self.assertEqual(len(ov_net["added"]), 2)
        self.assertEqual(len(ov_net["removed"]), 2)
        self.assertEqual(len(ov_net["unchanged"]), 2)

        svg = ctrl.render_svg()
        for cls in ("context-track", "context-via", "unchanged-track", "unchanged-via",
                    "removed-track", "removed-via", "moved-before-track", "moved-before-via",
                    "moved-after-track", "moved-after-via", "added-track", "added-via"):
            self.assertIn('class="%s"' % cls, svg)

        # Selecting None returns board-wide changed-nets overlay
        ov_all = ctrl.select_net(None)
        self.assertIsNone(ov_all["net"])
        self.assertEqual(ov_all["nets"], ["/SPI_MOSI"])


# ---------------------------------------------------------------------------
# 3. Existing vs new DRC violations & Apply blocking
# ---------------------------------------------------------------------------

class DrcSeparationAndApplyGateTest(unittest.TestCase):
    def _build_drc_preview(self, *, include_new_drc=True, ver_errors=(), pad_drift=False):
        pads_before = [
            make_pad("p-sig-1", "U1", "1", 10.0, 10.0, "SIG"),
            make_pad("p-sig-2", "U2", "1", 20.0, 10.0, "SIG"),
            make_pad("p-old-1", "U3", "1", 30.0, 30.0, "OLD_A"),
            make_pad("p-old-2", "U4", "1", 31.0, 30.0, "OLD_B"),
        ]
        pads_after = copy.deepcopy(pads_before)
        if pad_drift:
            pads_after[0]["x_nm"] += 500_000

        existing_v = make_drc_viol(
            "clearance", "Clearance violation (net OLD_A vs OLD_B)",
            [make_drc_item("Track [OLD_A] on F.Cu", "t-old-a", 30.2, 30.0),
             make_drc_item("Track [OLD_B] on F.Cu", "t-old-b", 30.4, 30.0)],
        )
        resolved_v = make_drc_viol(
            "dangling_via", "Dangling via on SIG",
            [make_drc_item("Via [SIG]", "v-old-sig", 12.0, 12.0)],
        )
        new_v = make_drc_viol(
            "track_width", "Track width too small (0.05 mm < 0.20 mm)",
            [make_drc_item("Track [SIG] on F.Cu", "t-new-narrow", 15.0, 10.0)],
        )

        before_drc = make_drc_report([existing_v, existing_v, resolved_v])
        after_viols = [existing_v, existing_v] + ([new_v] if include_new_drc else [])
        after_drc = make_drc_report(after_viols)

        t_sig = make_track("SIG", "F.Cu", 10.0, 10.0, 20.0, 10.0, 0.05 if include_new_drc else 0.25)
        changes = {"add": [t_sig], "remove": [], "kept": 0, "skipped": []}
        preview = rp.build_route_preview(
            "drc_board",
            "route_unrouted",
            {"pads": pads_before, "pad_groups_by_net": {"SIG": [["p-sig-1"], ["p-sig-2"]]}, "copper_items": []},
            {"pads": pads_after, "pad_groups_by_net": {"SIG": [["p-sig-1", "p-sig-2"]]}, "copper_items": [t_sig]},
            before_drc=before_drc,
            after_drc=after_drc,
            reviewed_changes=changes,
            verification_errors=ver_errors,
        )
        return preview, changes

    def test_separates_existing_new_and_resolved_drc_and_blocks_apply_on_new(self):
        preview, changes = self._build_drc_preview(include_new_drc=True)
        drc = preview["drc"]
        self.assertEqual(drc["counts"]["existing"], 2)
        self.assertEqual(drc["counts"]["new"], 1)
        self.assertEqual(drc["counts"]["resolved"], 1)
        self.assertEqual(drc["new"][0]["type"], "track_width")
        self.assertEqual(drc["new"][0]["nets"], ["SIG"])
        self.assertEqual(drc["new"][0]["location_mm"], {"x_mm": 15.0, "y_mm": 10.0})
        self.assertEqual(drc["existing"][0]["location_mm"], {"x_mm": 30.3, "y_mm": 30.0})
        self.assertFalse(preview["can_apply_static"])

        live = StatefulMockLive()
        ctrl = rp.RoutePreviewController(
            preview, live=live, action="route_unrouted", initial_state=rp.capture_board_state(live),
            reviewed_changes=changes,
        )
        # Selecting the new DRC finding highlights it at its exact board location.
        sel = ctrl.select_drc_finding("new", 0)
        self.assertEqual(sel["location_mm"], {"x_mm": 15.0, "y_mm": 10.0})
        self.assertEqual(ctrl.selected_net, "SIG")
        svg = ctrl.render_svg()
        self.assertIn('class="drc-new drc-focus"', svg)
        self.assertIn('class="drc-existing"', svg)

        # Selecting existing DRC finding separately works; bad kind/index raises.
        ex = ctrl.select_drc_finding("existing", 0)
        self.assertEqual(ex["status"], "existing")
        with self.assertRaises(ValueError):
            ctrl.select_drc_finding("resolved", 0)
        with self.assertRaises(IndexError):
            ctrl.select_drc_finding("new", 5)

        # Apply is blocked with a clear explanation and ZERO mutations!
        res = ctrl.apply()
        self.assertFalse(res["applied"])
        self.assertIn("1 new DRC violation", res["message"])
        self.assertIn("track_width", res["message"])
        self.assertIn("15.000, 10.000", res["message"])
        self.assertEqual(live.commits, [])
        self.assertEqual(ctrl.status, "open")
        self.assertEqual(len(rp.drc_table_rows(drc["new"])), 1)

    def test_conflict_payload_rejects_apply_even_with_clean_reviewed_copper(self):
        for source in ("report", "nested", "preview", "late"):
            preview, changes = self._build_drc_preview(include_new_drc=False)
            self.assertTrue(preview["can_apply_static"])
            live = StatefulMockLive()
            report = {"conflict_preview": {"apply_allowed": False, "conflict_count": 1}}
            if source == "nested":
                preview["route_report"] = report
            if source == "preview":
                preview["apply_allowed"] = False
            ctrl = rp.RoutePreviewController(
                preview, live=live, action="route_unrouted", initial_state=rp.capture_board_state(live),
                reviewed_changes=changes, report=report if source == "report" else None,
            )
            if source == "late":
                ctrl.preview["route_report"] = report
            else:
                self.assertFalse(ctrl.preview["can_apply_static"])
            res = ctrl.apply()
            self.assertFalse(res["applied"])
            self.assertIn("read-only", res["message"])
            self.assertEqual(live.commits, [])

    def test_existing_drc_alone_allows_apply(self):
        preview, changes = self._build_drc_preview(include_new_drc=False)
        self.assertEqual(preview["drc"]["counts"]["existing"], 2)
        self.assertEqual(preview["drc"]["counts"]["new"], 0)
        self.assertTrue(preview["can_apply_static"])
        live = StatefulMockLive()
        ctrl = rp.RoutePreviewController(
            preview, live=live, action="route_unrouted", initial_state=rp.capture_board_state(live),
            reviewed_changes=changes,
        )
        res = ctrl.apply()
        self.assertTrue(res["applied"])
        self.assertEqual(res["created"], 1)
        self.assertEqual(len(live.commits), 1)

    def test_pair_tune_allows_retry_after_clean_rollback(self):
        live = StatefulMockLive(fail_apply=RuntimeError("write failed"))
        ctrl = rp.DiffPairTunePreviewController(
            "USB", {}, {}, {"add": [make_track("D+", "F.Cu", 1, 1, 2, 1)]},
            live=live, initial_state=rp.capture_board_state(live),
        )
        result = ctrl.apply()
        self.assertFalse(result["applied"])
        self.assertIn("unchanged", result["message"])
        live.fail_apply = None
        self.assertTrue(ctrl.apply()["applied"])

    def test_pair_tune_blocks_retry_if_rollback_fails(self):
        error = RuntimeError("write failed")
        error.rollback_error = RuntimeError("drop failed")
        live = StatefulMockLive(fail_apply=error)
        changes = {"add": [make_track("D+", "F.Cu", 1, 1, 2, 1)]}
        ctrl = rp.DiffPairTunePreviewController(
            "USB", {}, {}, changes, live=live, initial_state=rp.capture_board_state(live),
        )
        result = ctrl.apply()
        self.assertFalse(result["applied"])
        self.assertIn("rollback", result["message"])
        self.assertIn("write failed", result["message"])
        self.assertIn("drop failed", result["message"])
        self.assertNotIn("unchanged", result["message"])
        self.assertNotEqual(ctrl.status, "open")
        live.fail_apply = None
        self.assertFalse(ctrl.apply()["applied"])
        self.assertEqual(live.commits, [])

    def test_verification_failure_plan_failure_and_rollback_errors_block_apply(self):
        # 1. Pad identity drift fails verification
        preview, changes = self._build_drc_preview(include_new_drc=False, pad_drift=True)
        self.assertFalse(preview["verification"]["ok"])
        live = StatefulMockLive()
        ctrl = rp.RoutePreviewController(
            preview, live=live, action="route_unrouted", initial_state=rp.capture_board_state(live),
            reviewed_changes=changes,
        )
        res = ctrl.apply()
        self.assertFalse(res["applied"])
        self.assertIn("pad identity mismatch", res["message"])
        self.assertEqual(live.commits, [])

        # 2. Missing DRC / explicit verification error blocks Apply
        preview2, changes2 = self._build_drc_preview(include_new_drc=False, ver_errors=["missing net X"])
        ctrl2 = rp.RoutePreviewController(
            preview2, live=live, action="route_unrouted", initial_state=rp.capture_board_state(live),
            reviewed_changes=changes2,
        )
        res2 = ctrl2.apply()
        self.assertFalse(res2["applied"])
        self.assertIn("missing net X", res2["message"])

        # 3. live.plan failure refuses cleanly
        clean_prev, clean_changes = self._build_drc_preview(include_new_drc=False)
        bad_plan_live = StatefulMockLive(fail_plan=ValueError("track not found"))
        ctrl3 = rp.RoutePreviewController(
            clean_prev, live=bad_plan_live, action="route_unrouted",
            initial_state=rp.capture_board_state(bad_plan_live), reviewed_changes=clean_changes,
        )
        res3 = ctrl3.apply()
        self.assertFalse(res3["applied"])
        self.assertIn("track not found", res3["message"])

        # 4. live.apply error (both clean rollback and rollback_error)
        err = RuntimeError("KiCad refused")
        bad_apply_live = StatefulMockLive(fail_apply=err)
        ctrl4 = rp.RoutePreviewController(
            clean_prev, live=bad_apply_live, action="route_unrouted",
            initial_state=rp.capture_board_state(bad_apply_live), reviewed_changes=clean_changes,
        )
        res4 = ctrl4.apply()
        self.assertFalse(res4["applied"])
        self.assertIn("the board is unchanged", res4["message"])

        err_rb = RuntimeError("KiCad refused")
        err_rb.rollback_error = RuntimeError("drop failed")
        bad_rb_live = StatefulMockLive(fail_apply=err_rb)
        ctrl5 = rp.RoutePreviewController(
            clean_prev, live=bad_rb_live, action="route_unrouted",
            initial_state=rp.capture_board_state(bad_rb_live), reviewed_changes=clean_changes,
        )
        res5 = ctrl5.apply()
        self.assertFalse(res5["applied"])
        self.assertIn("did not confirm rollback", res5["message"])
        self.assertIn("drop failed", res5["message"])


# ---------------------------------------------------------------------------
# 4. Discard, stale board/rules detection, and single-undo Apply (offline)
# ---------------------------------------------------------------------------

class DiscardStaleAndSingleUndoTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name
        self.board_path = os.path.join(self.d, "proj.kicad_pcb")
        self.dru_path = os.path.join(self.d, "proj.kicad_dru")
        self.pro_path = os.path.join(self.d, "proj.kicad_pro")
        with open(self.board_path, "w", encoding="utf-8") as f:
            f.write("(kicad_pcb original)\n")
        with open(self.dru_path, "w", encoding="utf-8") as f:
            f.write('(version 1)\n(rule "base" (constraint clearance (min 0.2mm)))\n')
        self.pro_data = {"board": {"design_settings": {"rules": {"min_clearance": 0.2}}}, "net_settings": {"classes": []}}
        with open(self.pro_path, "w", encoding="utf-8") as f:
            json.dump(self.pro_data, f)

    def _make_controller(self, live):
        work = os.path.join(self.d, "work")
        os.makedirs(work, exist_ok=True)
        copy_path = os.path.join(work, "proj.kicad_pcb")
        live.save_copy(copy_path)
        hr_core.bring_rules(self.board_path, copy_path)
        initial_state = rp.capture_board_state(live, original_path=self.board_path, copy_path=copy_path)

        pads = [make_pad("p1", "R1", "1", 5.0, 5.0, "SIG"), make_pad("p2", "R2", "1", 15.0, 5.0, "SIG")]
        t_new = make_track("SIG", "F.Cu", 5.0, 5.0, 15.0, 5.0)
        changes = {"add": [t_new], "remove": [], "kept": len(live.copper), "skipped": []}
        prev = rp.build_route_preview(
            "proj", "route_unrouted",
            {"pads": pads, "pad_groups_by_net": {"SIG": [["p1"], ["p2"]]}, "copper_items": list(live.copper)},
            {"pads": pads, "pad_groups_by_net": {"SIG": [["p1", "p2"]]}, "copper_items": list(live.copper) + [t_new]},
            before_drc=make_drc_report(),
            after_drc=make_drc_report(),
            reviewed_changes=changes,
            board_revision=initial_state["board_revision"],
        )
        ctrl = rp.RoutePreviewController(
            prev, live=live, action="route_unrouted", action_label="Route unrouted",
            initial_state=initial_state, reviewed_changes=changes,
            original_path=self.board_path, workdir=work,
        )
        return ctrl, t_new

    def test_pair_tune_rechecks_unsaved_board_setup_rules(self):
        for initial_rules in (self.pro_data, None):
            with self.subTest(initial_rules=initial_rules), tempfile.TemporaryDirectory() as work:
                live = StatefulMockLive(self.board_path, editor_pro_rules=initial_rules)
                board_copy = os.path.join(work, "pair.kicad_pcb")
                live.save_copy(board_copy)
                state = rp.capture_board_state(live, original_path=self.board_path, copy_path=board_copy)
                ctrl = rp.DiffPairTunePreviewController(
                    "USB", {}, {}, {"add": [make_track("D+", "F.Cu", 1, 1, 2, 1)]},
                    live=live, initial_state=state, original_path=self.board_path, workdir=work,
                )
                self.assertTrue(ctrl.check_apply_readiness()["can_apply"])
                live.editor_pro_rules = copy.deepcopy(self.pro_data)
                live.editor_pro_rules["board"]["design_settings"]["rules"]["min_clearance"] = 0.5
                readiness = ctrl.check_apply_readiness()
                self.assertTrue(readiness["stale"])
                self.assertIn("board setup rules", " ".join(readiness["reasons"]))
                self.assertFalse(ctrl.apply()["applied"])
                self.assertEqual(live.commits, [])
                ctrl.discard()
                self.assertFalse(ctrl.check_apply_readiness()["can_apply"])

    def test_discard_preserves_unsaved_edits_and_never_mutates(self):
        unsaved_track = make_track("UNSAVED", "F.Cu", 1.0, 1.0, 2.0, 1.0)
        live = StatefulMockLive(self.board_path, copper=[unsaved_track], editor_pro_rules=copy.deepcopy(self.pro_data))
        ctrl, _ = self._make_controller(live)
        before_copper = copy.deepcopy(live.copper)
        with open(self.board_path, encoding="utf-8") as f:
            before_disk = f.read()

        out = ctrl.discard()
        self.assertTrue(out["discarded"])
        self.assertEqual(ctrl.status, "discarded")
        self.assertEqual(live.copper, before_copper)
        self.assertEqual(live.unsaved_edits, ["unsaved_initial_track"])
        self.assertEqual(live.commits, [])
        with open(self.board_path, encoding="utf-8") as f:
            self.assertEqual(f.read(), before_disk)

        # Applying after discard is refused.
        again = ctrl.apply()
        self.assertFalse(again["applied"])
        self.assertIn("already discarded", again["message"])

    def test_zone_apply_checks_capability_refill_and_new_project_rules(self):
        live = StatefulMockLive(self.board_path)
        live.zone_support = False
        ctrl, _ = self._make_controller(live)
        ctrl.reviewed_changes["add"].append({"kind": "zone", "net": "GND", "layers": ["F.Cu"]})
        ctrl._changes_digest = rp._digest(ctrl.reviewed_changes)
        ctrl.preview["comparison_copies"]["zones_refilled"] = False
        summary = ctrl.format_summary()
        self.assertIn("Native zone add: GND on F.Cu", summary)
        self.assertIn("cannot commit native zones", summary)
        self.assertIn("need a zone refill", summary)
        live.supports_native_zone_commit = lambda: True
        ctrl.preview["comparison_copies"]["zones_refilled"] = True
        self.assertTrue(ctrl.check_apply_readiness(recheck_live=False)["can_apply"])
        ctrl.initial_state = rp.capture_board_state(live, original_path=self.board_path)
        live.editor_pro_rules = self.pro_data
        result = ctrl.apply()
        self.assertTrue(result["stale"])
        self.assertIn("board setup rules", result["message"])
        self.assertFalse(live.commits)

    def test_editing_board_or_any_rules_after_preview_invalidates_apply(self):
        # 1. Live board edited
        live = StatefulMockLive(self.board_path, editor_pro_rules=copy.deepcopy(self.pro_data))
        ctrl, _ = self._make_controller(live)
        live.copper.append(make_track("EDIT", "F.Cu", 3.0, 3.0, 4.0, 3.0))
        res = ctrl.apply()
        self.assertFalse(res["applied"])
        self.assertTrue(res["stale"])
        self.assertIn("live board was edited", res["message"])
        self.assertEqual(live.commits, [])

        # 2. Custom rules .kicad_dru edited
        live2 = StatefulMockLive(self.board_path, editor_pro_rules=copy.deepcopy(self.pro_data))
        ctrl2, _ = self._make_controller(live2)
        with open(self.dru_path, "w", encoding="utf-8") as f:
            f.write('(version 1)\n(rule "tight" (constraint clearance (min 0.4mm)))\n')
        res2 = ctrl2.apply()
        self.assertFalse(res2["applied"])
        self.assertTrue(res2["stale"])
        self.assertIn(".kicad_dru", res2["message"])

        # 3. Saved .kicad_pro design rules edited
        live3 = StatefulMockLive(self.board_path, editor_pro_rules=copy.deepcopy(self.pro_data))
        ctrl3, _ = self._make_controller(live3)
        changed_pro = copy.deepcopy(self.pro_data)
        changed_pro["board"]["design_settings"]["rules"]["min_clearance"] = 0.35
        with open(self.pro_path, "w", encoding="utf-8") as f:
            json.dump(changed_pro, f)
        res3 = ctrl3.apply()
        self.assertFalse(res3["applied"])
        self.assertTrue(res3["stale"])
        self.assertIn(".kicad_pro", res3["message"])

        # 4. Unsaved editor Board Setup rules edited in KiCad
        live4 = StatefulMockLive(self.board_path, editor_pro_rules=copy.deepcopy(self.pro_data))
        ctrl4, _ = self._make_controller(live4)
        live4.editor_pro_rules["board"]["design_settings"]["rules"]["min_clearance"] = 0.5
        res4 = ctrl4.apply()
        self.assertFalse(res4["applied"])
        self.assertTrue(res4["stale"])
        self.assertIn("board setup rules in KiCad", res4["message"])

        # 5. live.rules_fingerprint() changed
        live5 = StatefulMockLive(self.board_path, editor_pro_rules=copy.deepcopy(self.pro_data))
        ctrl5, _ = self._make_controller(live5)
        live5._rules_rev = "rules-v2"
        res5 = ctrl5.apply()
        self.assertFalse(res5["applied"])
        self.assertTrue(res5["stale"])
        self.assertIn("live board design rules", res5["message"])

    def test_observed_edit_then_revert_requires_a_new_preview(self):
        live = StatefulMockLive(self.board_path, editor_pro_rules=self.pro_data)
        ctrl, _ = self._make_controller(live)
        live.unsaved_edits.append("move")
        self.assertTrue(ctrl.check_apply_readiness()["stale"])
        live.unsaved_edits.pop()
        self.assertFalse(ctrl.apply()["applied"])
        self.assertEqual((live.copper, live.undo_stack, live.commits), ([], [], []))
        fresh, _ = self._make_controller(live)
        self.assertTrue(fresh.apply()["applied"])

    def test_clean_apply_is_one_undo_step_and_one_undo_restores_original_copper(self):
        orig_track = make_track("UNSAVED", "F.Cu", 1.0, 1.0, 2.0, 1.0)
        live = StatefulMockLive(self.board_path, copper=[orig_track], editor_pro_rules=copy.deepcopy(self.pro_data))
        ctrl, t_new = self._make_controller(live)
        orig_snapshot = copy.deepcopy(live.copper)

        res = ctrl.apply()
        self.assertTrue(res["applied"])
        self.assertEqual(res["created"], 1)
        self.assertEqual(res["removed"], 0)
        self.assertEqual(len(live.commits), 1)
        self.assertEqual(live.copper, [orig_track, t_new])

        # Second apply is refused (already applied).
        self.assertFalse(ctrl.apply()["applied"])

        # One single Undo restores original copper verbatim!
        live.undo()
        self.assertEqual(live.copper, orig_snapshot)
        self.assertEqual(live.undo_stack, [])


# ---------------------------------------------------------------------------
# 5. IPC plugin wiring, WxUi.preview, LogUi.preview, and hr_bridge preview
# ---------------------------------------------------------------------------

class FakeWxPreview:
    """Minimal wx stand-in exercising every widget and event in WxUi.preview()."""
    PD_APP_MODAL, PD_CAN_ABORT, PD_ELAPSED_TIME = 1, 2, 4
    OK, ICON_INFORMATION, ICON_ERROR = 1, 2, 4
    DEFAULT_DIALOG_STYLE, RESIZE_BORDER, STAY_ON_TOP = 1, 2, 4
    LC_REPORT, LC_SINGLE_SEL, LIST_AUTOSIZE_USEHEADER = 1, 2, -2
    EVT_LIST_ITEM_SELECTED, EVT_BUTTON, EVT_PAINT, EVT_CHOICE, EVT_CHECKBOX = "sel", "btn", "paint", "choice", "chk"
    VERTICAL, HORIZONTAL, EXPAND, ALL, CLOSE, ID_CLOSE, ID_OK, ID_CANCEL = 1, 2, 4, 8, 16, 99, 100, 101
    PENSTYLE_SOLID, PENSTYLE_SHORT_DASH = 100, 103
    TRANSPARENT_BRUSH = "transparent"

    def __init__(self, script_fn):
        self.log = []
        self.drawn = []
        self.script_fn = script_fn
        self.widgets = {"lists": [], "buttons": {}, "checkboxes": {}, "choice": None, "canvas": None, "dialog": None}
        wx = self

        class Colour:
            def __init__(self, r, g, b):
                self.rgb = (r, g, b)

        class Pen:
            def __init__(self, colour, width=1, style=100):
                self.colour, self.width, self.style = colour, width, style

        class Brush:
            def __init__(self, colour):
                self.colour = colour

        class PaintDC:
            def __init__(self, panel):
                pass
            def SetBackground(self, brush):
                wx.drawn.append(("bg", brush.colour.rgb))
            def Clear(self):
                wx.drawn.append(("clear",))
            def SetPen(self, pen):
                wx.drawn.append(("pen", pen.colour.rgb, pen.width, pen.style))
            def SetBrush(self, brush):
                wx.drawn.append(("brush", brush))
            def SetTextForeground(self, colour):
                wx.drawn.append(("foreground", colour.rgb))
            def GetTextExtent(self, text):
                return (len(text) * 7, 12)
            def DrawText(self, text, x, y):
                wx.drawn.append(("label", text, x, y))
            def DrawLine(self, x0, y0, x1, y1):
                wx.drawn.append(("line", x0, y0, x1, y1))
            def DrawCircle(self, x, y, r):
                wx.drawn.append(("circle", x, y, r))

        class StaticText:
            def __init__(self, parent, label=""):
                self.label = label
            def SetLabel(self, text):
                self.label = text

        class Choice:
            def __init__(self, parent, choices=()):
                self.choices, self.sel, self.handler = list(choices), 0, None
                wx.widgets["choice"] = self
            def SetSelection(self, idx):
                self.sel = idx
            def GetSelection(self):
                return self.sel
            def Bind(self, evt, handler):
                self.handler = handler

        class Panel:
            def __init__(self, parent, size=(800, 260)):
                self.size, self.paint_handler, self.refreshes = size, None, 0
                if size in ((980, 260), (800, 320)):
                    wx.widgets["canvas"] = self
            def SetSizer(self, s):
                pass
            def GetClientSize(self):
                return self.size
            def Bind(self, evt, handler):
                if evt == wx.EVT_PAINT:
                    self.paint_handler = handler
                    wx.widgets["canvas"] = self
            def Refresh(self):
                self.refreshes += 1
                if self.paint_handler:
                    self.paint_handler(None)

        class Notebook:
            def __init__(self, parent):
                self.pages = []
            def AddPage(self, page, title):
                self.pages.append((title, page))

        class CheckBox:
            def __init__(self, parent, label=""):
                self.label, self.value, self.handler = label, False, None
                wx.widgets["checkboxes"][label] = self
            def SetValue(self, val):
                self.value = bool(val)
            def GetValue(self):
                return self.value
            def Bind(self, evt, handler):
                self.handler = handler

        class ListCtrl:
            def __init__(self, parent, style=0):
                self.columns, self.rows, self.handler = [], {}, None
                wx.widgets["lists"].append(self)
            def ClearAll(self):
                self.columns.clear()
                self.rows.clear()
            def InsertColumn(self, i, name):
                self.columns.append(name)
            def InsertItem(self, r, text):
                self.rows[r] = [text]
            def SetItem(self, r, c, text):
                self.rows[r].append(text)
            def SetColumnWidth(self, i, w):
                pass
            def Bind(self, evt, handler):
                self.handler = handler

        class Button:
            def __init__(self, parent, bid, label):
                self.bid, self.label, self.handler = bid, label, None
                wx.widgets["buttons"][label] = self
            def Bind(self, evt, handler):
                self.handler = handler

        class BoxSizer:
            def __init__(self, orient):
                pass
            def Add(self, *a):
                pass

        class Dialog:
            def __init__(self, parent, title, size, style):
                self.title = title
                wx.widgets["dialog"] = self
                wx.log.append(("dialog", title))
            def SetSizer(self, s):
                pass
            def ShowModal(self):
                wx.script_fn(wx)
            def EndModal(self, code):
                wx.log.append(("end", code))
            def Destroy(self):
                wx.log.append(("destroy",))

        self.Colour, self.Pen, self.Brush, self.PaintDC = Colour, Pen, Brush, PaintDC
        self.StaticText, self.Choice, self.CheckBox, self.Panel, self.Notebook = StaticText, Choice, CheckBox, Panel, Notebook
        self.ListCtrl, self.Button, self.BoxSizer, self.Dialog = ListCtrl, Button, BoxSizer, Dialog

    def App(self):
        return "app"

    def MessageBox(self, text, title, style):
        self.log.append(("message", text, title, style))


class IpcFlowAndUiIntegrationTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name

    def test_conflict_preview_only_draws_and_never_imports_a_session(self):
        draft = {
            "apply_allowed": False, "net": "SIG", "source": "J1-1", "target": "J2-3",
            "path": [{"layer": "F.Cu", "x_um": 1000, "y_um": -3500},
                     {"layer": "F.Cu", "x_um": 7000, "y_um": -3500},
                     {"layer": "B.Cu", "x_um": 7000, "y_um": -3500}],
            "conflict_count": 1,
            "markers": [{"layer": "F.Cu", "x_um": 3000, "y_um": -3500,
                         "kind": "short", "net": "GND", "id": "pad/2", "object": "U1-4"}],
        }
        for bad in (dict(draft, apply_allowed=True), dict(draft, conflict_count=2), dict(draft, path=[])):
            with self.assertRaisesRegex(ValueError, "read-only"):
                rp.conflict_scene(bad)
        scene = rp.conflict_scene(draft)
        self.assertIs(scene["apply_allowed"], False)
        self.assertNotIn("add", scene)
        with self.assertRaisesRegex(ValueError, "read-only"):
            rp.RoutePreviewController(scene, live=StatefulMockLive(), action="route_unrouted",
                                      initial_state={}, reviewed_changes={})
        self.assertEqual(scene["conflict_path"][0], {"x_mm": 1, "y_mm": 3.5, "layer": "F.Cu"})
        self.assertEqual(scene["markers"][0]["x_mm"], 3)

        def inspect(wx):
            self.assertEqual(set(wx.widgets["buttons"]), {"Close"})
            self.assertEqual(wx.widgets["lists"][0].rows[0],
                             ["1", "short", "U1-4", "pad/2", "GND", "F.Cu", "3.000000", "3.500000"])
            wx.widgets["canvas"].Refresh()
            self.assertEqual([x[0] for x in wx.drawn if x[0] in ("line", "circle", "label")],
                             ["line", "circle", "circle", "label"])

        hr_ui.WxUi(FakeWxPreview(inspect)).conflict_preview(scene)
        # Both faces of the same via can have a finding at the same pixel.
        marker = dict(draft["markers"][0], x_um=7000)
        stacked = rp.conflict_scene(dict(draft, conflict_count=2, markers=[marker, dict(marker, layer="B.Cu")]))
        wx = FakeWxPreview(lambda w: w.widgets["canvas"].Refresh())
        hr_ui.WxUi(wx).conflict_preview(stacked)
        self.assertEqual([item[1] for item in wx.drawn if item[0] == "label"], ["1, 2"])
        self.assertEqual(len(wx.widgets["lists"][0].rows), 2)
        live = StatefulMockLive()
        before = live.fingerprint()
        out = io.StringIO()
        ui = hr_ui.LogUi(os.path.join(self.d, "log"), out)
        report = {"conflict_preview": draft}

        def export(board, dsn, *args, **kwargs):
            Path(dsn).write_text("(pcb test)", encoding="utf-8")
            return [], sys.executable

        def route(cmd, *args):
            Path(cmd[cmd.index("--output") + 1]).write_text("(session legal)", encoding="utf-8")
            Path(cmd[cmd.index("--report") + 1]).write_text(json.dumps(report), encoding="utf-8")
            return 2, ""

        with mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                mock.patch.object(hr_core, "export_dsn_async", side_effect=export), \
                mock.patch.object(hr_core, "_run_with_cancel", side_effect=route), \
                mock.patch.object(hr_core.session_copper, "changes") as convert:
            env = {"HYPERROUTE_ARGS": "--preview-conflicts SIG", "HYPERROUTE_PREVIEW": "0"}
            for setting in ("0", "1"):
                env["HYPERROUTE_PREVIEW"] = setting
                self.assertEqual(hr_core.run("route_unrouted", live, ui, env, self.d), 2)
            self.assertIn("U1-4", out.getvalue())
            for config in ({}, env):
                with self.assertRaisesRegex(hr_core.Problem, "read-only"):
                    hr_core.run_multi_candidate_preview("route_unrouted", live, ui, config, self.d, [{}])
            report["conflict_preview"] = {"apply_allowed": False, "reason": "No open connection"}
            hr_core.run("route_unrouted", live, ui, env, self.d)
            self.assertIn("No open connection", out.getvalue())
            report.clear()
            with self.assertRaisesRegex(hr_core.Problem, "no conflict preview"):
                hr_core.run("route_unrouted", live, ui, env, self.d)
            convert.assert_not_called()
        self.assertEqual(live.fingerprint(), before)
        self.assertEqual(live.commits, [])
        self.assertEqual(live.saved_disk_writes, 0)

    def _make_sample_controller(self, *, with_new_drc=False):
        pads = [
            make_pad("p1", "R1", "1", 5.0, 5.0, "NET_A"),
            make_pad("p2", "R2", "1", 15.0, 5.0, "NET_A"),
            make_pad("p3", "R3", "1", 5.0, 15.0, "NET_B"),
            make_pad("p4", "R4", "1", 15.0, 15.0, "NET_B"),
        ]
        t_b = make_track("NET_B", "F.Cu", 5.0, 15.0, 15.0, 15.0)
        t_a = make_track("NET_A", "F.Cu", 5.0, 5.0, 15.0, 5.0)
        v_a = make_via("NET_A", 10.0, 5.0)
        ex_v = make_drc_viol("clearance", "Old error", [make_drc_item("Track [NET_B]", "u-old", 10.0, 15.0)])
        new_v = make_drc_viol("clearance", "New error", [make_drc_item("Track [NET_A]", "u-new", 10.0, 5.0)])
        before_drc = make_drc_report([ex_v])
        after_drc = make_drc_report([ex_v] + ([new_v] if with_new_drc else []))
        changes = {"add": [t_a, v_a], "remove": [t_b], "kept": 0, "skipped": []}
        prev = rp.build_route_preview(
            "demo", "route_unrouted",
            {"pads": pads, "pad_groups_by_net": {"NET_A": [["p1"], ["p2"]], "NET_B": [["p3", "p4"]]}, "copper_items": [t_b]},
            {"pads": pads, "pad_groups_by_net": {"NET_A": [["p1", "p2"]], "NET_B": [["p3"], ["p4"]]}, "copper_items": [t_a, v_a]},
            before_drc=before_drc, after_drc=after_drc, reviewed_changes=changes,
        )
        live = StatefulMockLive(copper=[t_b])
        ctrl = rp.RoutePreviewController(
            prev, live=live, action="route_unrouted", action_label="Route unrouted",
            initial_state=rp.capture_board_state(live), reviewed_changes=changes,
        )
        return ctrl, live

    def test_should_preview_env_and_ui_matrix(self):
        log_ui = hr_ui.LogUi(os.path.join(self.d, "l.log"), io.StringIO())
        wx_ui = hr_ui.WxUi(FakeWxPreview(lambda w: None))
        self.assertFalse(hr_core.should_preview(log_ui, {}))
        self.assertTrue(hr_core.should_preview(wx_ui, {}))
        self.assertTrue(hr_core.should_preview(log_ui, {"HYPERROUTE_PREVIEW": "1"}))
        self.assertTrue(hr_core.should_preview(log_ui, {"HYPERROUTE_PREVIEW": "true"}))
        self.assertFalse(hr_core.should_preview(wx_ui, {"HYPERROUTE_PREVIEW": "0"}))
        self.assertFalse(hr_core.should_preview(wx_ui, {"HYPERROUTE_PREVIEW": "off"}))

    def test_log_ui_preview_writes_summary_and_discards_safely(self):
        ctrl, live = self._make_sample_controller()
        buf = io.StringIO()
        ui = hr_ui.LogUi(os.path.join(self.d, "preview.log"), buf)
        status = ui.preview(ctrl)
        self.assertEqual(status, "discarded")
        self.assertEqual(live.commits, [])
        self.assertIn("Route Preview: Route unrouted (demo)", buf.getvalue())
        self.assertIn("NET_A", buf.getvalue())

    def test_wx_ui_preview_selections_paint_apply_and_discard(self):
        # 1. Interactive inspection + clean Apply
        ctrl, live = self._make_sample_controller(with_new_drc=False)

        def drive_apply(wx):
            wx.widgets["canvas"].Refresh()
            wx.widgets["lists"][0].handler(types.SimpleNamespace(GetIndex=lambda: -1))  # guard deselect
            wx.widgets["lists"][0].handler(types.SimpleNamespace(GetIndex=lambda: 0))   # pad group
            wx.widgets["lists"][1].handler(types.SimpleNamespace(GetIndex=lambda: 0))   # net copper
            wx.widgets["lists"][2].handler(types.SimpleNamespace(GetIndex=lambda: -1))  # guard empty new DRC
            wx.widgets["lists"][3].handler(types.SimpleNamespace(GetIndex=lambda: 0))   # existing DRC
            wx.widgets["choice"].SetSelection(1)
            wx.widgets["choice"].handler(None)
            wx.widgets["buttons"]["Apply"].handler(None)

        wx = FakeWxPreview(drive_apply)
        status = hr_ui.WxUi(wx).preview(ctrl)
        self.assertEqual(status, "applied")
        self.assertEqual(len(live.commits), 1)
        self.assertTrue(any(d[0] == "line" for d in wx.drawn))
        self.assertTrue(any(d[0] == "circle" for d in wx.drawn))
        self.assertIn(("end", FakeWxPreview.ID_OK), wx.log)

        # 2. Blocked Apply (new DRC) shows error, then Discard closes without mutating
        ctrl2, live2 = self._make_sample_controller(with_new_drc=True)

        def drive_blocked_then_discard(wx2):
            wx2.widgets["lists"][2].handler(types.SimpleNamespace(GetIndex=lambda: 0))  # new DRC
            wx2.widgets["buttons"]["Apply"].handler(None)
            wx2.widgets["buttons"]["Discard"].handler(None)

        wx2 = FakeWxPreview(drive_blocked_then_discard)
        status2 = hr_ui.WxUi(wx2).preview(ctrl2)
        self.assertEqual(status2, "discarded")
        self.assertEqual(live2.commits, [])
        self.assertTrue(any(e[0] == "message" and "new DRC violation" in e[1] for e in wx2.log))
        self.assertIn(("end", FakeWxPreview.ID_CANCEL), wx2.log)

        # 3. Closing window via X discards cleanly
        ctrl3, live3 = self._make_sample_controller(with_new_drc=False)
        wx3 = FakeWxPreview(lambda w: None)
        self.assertEqual(hr_ui.WxUi(wx3).preview(ctrl3), "discarded")
        self.assertEqual(live3.commits, [])

    def test_portfolio_refuses_missing_unverified_or_corrupt_sessions(self):
        for report in ({}, {"ok": False, "portfolio_pareto": {"frontier": [{}]}},
                       {"portfolio_pareto": {"frontier": [{"ses": "bad", "ses_sha256": "wrong"}]}}):
            with self.assertRaises(hr_core.Problem):
                list(hr_core._portfolio_sessions(report))

    def test_hr_core_run_wires_preview_for_all_three_routing_actions(self):
        fake_router_py = os.path.join(self.d, "fake_router.py")
        with open(fake_router_py, "w", encoding="utf-8") as f:
            f.write(
                'import json, sys\n'
                'a = sys.argv[1:]\n'
                'opt = {a[i]: a[i+1] for i in range(len(a)-1) if a[i].startswith("--")}\n'
                'open(opt["--output"], "w").write("(session s (routes (resolution um 10) '
                '(network_out (net NET_CLOSE (wire (path F.Cu 2500 50000 -50000 150000 -50000))))))")\n'
                'json.dump({"connections": 1, "connections_routed": 1, "nets_complete": 1, '
                '"nets_to_route": 1, "seconds": 0.1, "notes": [], "existing_violations": []}, '
                'open(opt["--report"], "w"))\n'
            )

        def export_runner(cmd, **kw):
            with open(cmd[4], "w", encoding="utf-8") as f:
                f.write('(pcb x (resolution um 10) (network (net NET_CLOSE (pins R1-1 R2-1))) (wiring))\n')
            return types.SimpleNamespace(returncode=0, stdout='{"pour_nets": []}\n', stderr="")

        def fake_artifacts(copy_path, changes, preview_dir, kicad_python, kicad_cli):
            pads = [make_pad("p1", "R1", "1", 5.0, 5.0, "NET_CLOSE"), make_pad("p2", "R2", "1", 15.0, 5.0, "NET_CLOSE")]
            return {
                "before_board_path": copy_path,
                "after_board_path": copy_path,
                "before_snapshot": {"pads": pads, "pad_groups_by_net": {"NET_CLOSE": [["p1"], ["p2"]]}, "copper_items": []},
                "after_snapshot": {"pads": pads, "pad_groups_by_net": {"NET_CLOSE": [["p1", "p2"]]}, "copper_items": changes["add"]},
                "before_drc": make_drc_report(),
                "after_drc": make_drc_report(),
                "zones_refilled": True,
                "zone_count_before": 0,
                "zone_count_after": 0,
                "pour_count": 0,
                "verification_errors": [],
            }

        class PreviewTestUi:
            supports_preview = True
            def __init__(self, decision):
                self.decision, self.infos, self.seen_actions = decision, [], []
            def progress(self, title):
                return types.SimpleNamespace(update=lambda t: True, pump=lambda: True, close=lambda: None)
            def info(self, text):
                self.infos.append(text)
            def error(self, text):
                self.infos.append("ERROR: " + text)
            def preview(self, controller):
                self.seen_actions.append(controller.action)
                if self.decision == "apply":
                    controller.apply()
                else:
                    controller.discard()
                return controller.status

        open(os.path.join(self.d, "b.kicad_pcb"), "w").close()
        real_rc = rt.router_command

        def cmd_patch(router, *a, **kw):
            k, argv = real_rc(router, *a, **kw)
            return k, [sys.executable, fake_router_py] + argv[1:]

        with mock.patch.object(rt, "find_router", return_value="/bin/hyperroute"), \
                mock.patch.object(rt, "router_command", cmd_patch):
            for action in ("route_unrouted", "route_selected_nets", "reroute_selected_parts"):
                work = os.path.join(self.d, "w_" + action)
                os.makedirs(work, exist_ok=True)
                live = StatefulMockLive(os.path.join(self.d, "b.kicad_pcb"))
                ui = PreviewTestUi("apply")
                code = hr_core.run(action, live, ui, {}, work, runner=export_runner, poll_s=0,
                                   preview_builder=fake_artifacts)
                self.assertEqual(code, 0)
                self.assertEqual(ui.seen_actions, [action])
                self.assertEqual(len(live.commits), 1)
                self.assertTrue(ui.infos)

            # Distinct portfolio sessions must reach separate DRC previews. Only the
            # reviewed member may be applied, even when the automatic choice differs.
            def portfolio(cmd, *args):
                rows = []
                for index, width in enumerate((2500, 3000)):
                    session = ("(session s (routes (resolution um 10) (network_out (net NET_CLOSE "
                               "(wire (path F.Cu %d 50000 -50000 150000 -50000))))))" % width)
                    rows.append(dict(attempt_index=index, open_connections=0, via_count=index,
                                     total_length_nm=10000001 - index, is_default_selection=index == 0,
                                     connections=1, nets_to_route=1, nets_complete=1, ses=session,
                                     ses_sha256=hashlib.sha256(session.encode()).hexdigest()))
                with open(cmd[cmd.index("--report") + 1], "w") as f:
                    json.dump(dict(seconds=1, portfolio_pareto=dict(frontier=rows)), f)
                with open(cmd[cmd.index("--output") + 1], "w") as f:
                    f.write(rows[0]["ses"])
                return 0, ""

            def choose(controller):
                self.assertEqual(controller.active_index, 0)
                self.assertIn("automatic", controller.active_label)
                self.assertEqual(len(controller.candidates), 2)
                first = controller.active_controller.reviewed_changes
                controller.select_candidate(1)
                self.assertIn("1 vias", controller.active_label)
                self.assertNotEqual(first, controller.active_controller.reviewed_changes)
                self.assertTrue(controller.apply()["applied"])
                self.assertEqual(live.copper, controller.active_controller.reviewed_changes["add"])

            live = StatefulMockLive(os.path.join(self.d, "b.kicad_pcb"))
            ui = PreviewTestUi("apply")
            ui.preview = choose
            env = {"HYPERROUTE_ARGS": "--portfolio 4 --portfolio-pareto"}
            with mock.patch.object(hr_core, "_run_with_cancel", portfolio):
                self.assertEqual(hr_core.run("route_unrouted", live, ui, env, work, runner=export_runner,
                                             preview_builder=fake_artifacts), 0)
                self.assertEqual(len(live.commits), 1)
                with self.assertRaisesRegex(hr_core.Problem, "preview enabled"):
                    hr_core.run("route_unrouted", live, ui, dict(env, HYPERROUTE_PREVIEW="0"), work,
                                runner=export_runner, preview_builder=fake_artifacts)
                self.assertEqual(len(live.commits), 1)

                # Cancelling while building a later preview discards the whole set.
                progress = ui.progress("preview")
                progress.pump = mock.Mock(side_effect=[True, False])
                ui.progress = lambda title: progress
                self.assertEqual(hr_core.run("route_unrouted", live, ui, env, work, runner=export_runner,
                                             preview_builder=fake_artifacts), 2)
                self.assertEqual(len(live.commits), 1)

            # Discard path commits nothing and returns 2.
            work_d = os.path.join(self.d, "w_discard")
            os.makedirs(work_d, exist_ok=True)
            live_d = StatefulMockLive(os.path.join(self.d, "b.kicad_pcb"))
            ui_d = PreviewTestUi("discard")
            code_d = hr_core.run("route_unrouted", live_d, ui_d, {}, work_d, runner=export_runner, poll_s=0,
                                 preview_builder=fake_artifacts)
            self.assertEqual(code_d, 2)
            self.assertEqual(live_d.commits, [])
            self.assertEqual(ui_d.infos, [])

            # Preview builder failure raises Problem and leaves board untouched.
            work_f = os.path.join(self.d, "w_fail")
            os.makedirs(work_f, exist_ok=True)
            live_f = StatefulMockLive(os.path.join(self.d, "b.kicad_pcb"))
            with self.assertRaises(hr_core.Problem) as exc:
                hr_core.run("route_unrouted", live_f, PreviewTestUi("apply"), {}, work_f, runner=export_runner,
                            poll_s=0, preview_builder=lambda *a: (_ for _ in ()).throw(RuntimeError("drc crashed")))
            self.assertIn("Could not prepare route preview", str(exc.exception))
            self.assertEqual(live_f.commits, [])

            # Regression: saved .kicad_pro exists on disk while save_copy() does not write a .kicad_pro,
            # AND default preview_builder=None runs through prepare_preview_via_bridge without false stale.
            orig_board = os.path.join(self.d, "with_pro.kicad_pcb")
            with open(orig_board, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)\n")
            with open(os.path.join(self.d, "with_pro.kicad_pro"), "w", encoding="utf-8") as f:
                json.dump({"board": {"design_settings": {"rules": {"min_clearance": 0.2}}}}, f)

            def export_and_preview_runner(cmd, **kw):
                if cmd[2] == "export":
                    return export_runner(cmd, **kw)
                out_idx = cmd.index("--out-json") + 1
                with open(cmd[3], encoding="utf-8") as _:
                    pass
                with open(cmd[out_idx], "w", encoding="utf-8") as f:
                    json.dump(fake_artifacts(cmd[3], {"add": [make_track("NET_CLOSE", "F.Cu", 5, 5, 15, 5)],
                                                      "remove": []}, cmd[5], cmd[0], None), f)
                return types.SimpleNamespace(returncode=0, stdout='{"ok": true}\n', stderr="")

            work_pro = os.path.join(self.d, "w_pro")
            os.makedirs(work_pro, exist_ok=True)
            live_pro = StatefulMockLive(orig_board)
            ui_pro = PreviewTestUi("apply")
            code_pro = hr_core.run("route_unrouted", live_pro, ui_pro, {}, work_pro,
                                   runner=export_and_preview_runner, poll_s=0)
            self.assertEqual(code_pro, 0)
            self.assertEqual(len(live_pro.commits), 1)

            # A new Cancel before or after the builder closes the request.
            for cancel_at in ("before", "after", "routing"):
                with self.subTest(cancel_at=cancel_at):
                    live = StatefulMockLive(orig_board)
                    ui = PreviewTestUi("apply")
                    ui.progress = lambda title: types.SimpleNamespace(
                        update=lambda text: not (
                            (cancel_at == "before" and text.startswith("Preparing")) or
                            (cancel_at == "routing" and text == "Routing")),
                        pump=lambda: cancel_at != "after" or not builder.called, close=lambda: None)
                    builder = mock.Mock(side_effect=fake_artifacts)
                    code = hr_core.run("route_unrouted", live, ui, {}, work_pro,
                                       runner=export_runner, preview_builder=builder, poll_s=0)
                    self.assertEqual(builder.call_count, int(cancel_at != "before"))
                    self.assertEqual(code, 0 if cancel_at == "routing" else 2)
                    self.assertEqual(len(ui.seen_actions), int(cancel_at == "routing"))
                    self.assertEqual(len(live.undo_stack), int(cancel_at == "routing"))

    def test_review_regressions_item_nets_merge_and_stale_recheck_banner(self):
        # 1. Resolved DRC finding on a removed track resolves its net from before_snapshot["item_nets"].
        pads = [make_pad("p1", "R1", "1", 5.0, 5.0, "NET_A"), make_pad("p2", "R2", "1", 15.0, 5.0, "NET_A")]
        removed_t = make_track("NET_A", "F.Cu", 5.0, 5.0, 15.0, 5.0)
        v_old = make_drc_viol("clearance", "Old short", [make_drc_item("Track on F.Cu", "u-removed", 10.0, 5.0)])
        prev = rp.build_route_preview(
            "demo", "route_unrouted",
            {"pads": pads, "pad_groups_by_net": {"NET_A": [["p1", "p2"]]},
             "copper_items": [removed_t], "item_nets": {"u-removed": "NET_A"}},
            {"pads": pads, "pad_groups_by_net": {"NET_A": [["p1"], ["p2"]]},
             "copper_items": [], "item_nets": {}},
            before_drc=make_drc_report([v_old]), after_drc=make_drc_report(),
            reviewed_changes={"add": [], "remove": [removed_t], "kept": 0, "skipped": []},
        )
        self.assertEqual(len(prev["drc"]["resolved"]), 1)
        self.assertEqual(prev["drc"]["resolved"][0]["nets"], ["NET_A"])

        # 2. Stale recheck cleans old recheck.kicad_pro and format_summary(recheck_live=False) surfaces block reasons.
        work = os.path.join(self.d, "recheck_stale")
        os.makedirs(work, exist_ok=True)
        copy_pcb = os.path.join(work, "board.kicad_pcb")
        live = StatefulMockLive(os.path.join(self.d, "board.kicad_pcb"), copper=[removed_t],
                                editor_pro_rules={"board": {"design_settings": {"rules": {"min_clearance": 0.2}}}})
        open(live.path(), "w").close()
        live.save_copy(copy_pcb)
        init_state = rp.capture_board_state(live, original_path=live.path(), copy_path=copy_pcb)
        ctrl = rp.RoutePreviewController(
            prev, live=live, action="route_unrouted", initial_state=init_state,
            reviewed_changes={"add": [], "remove": [removed_t]},
            original_path=live.path(), workdir=work,
        )
        # Mutate editor rules -> Apply blocks -> format_summary(recheck_live=False) shows stale reason.
        live.editor_pro_rules = {"board": {"design_settings": {"rules": {"min_clearance": 0.35}}}}
        res = ctrl.apply()
        self.assertFalse(res["applied"])
        self.assertTrue(res["stale"])
        banner = ctrl.format_summary(recheck_live=False)
        self.assertIn("Apply blocked", banner)
        self.assertIn("stale preview", banner)

        # If a subsequent save_copy no longer emits .kicad_pro, stale recheck.kicad_pro must be cleared first.
        live.editor_pro_rules = None
        res2 = ctrl.apply()
        self.assertFalse(res2["applied"])
        self.assertTrue(res2["stale"])
        self.assertFalse(os.path.exists(os.path.join(work, "_apply_recheck", "recheck.kicad_pro")))

    def test_bridge_preview_subcommand_and_via_bridge_helper(self):
        # Usage & arg parsing errors
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(hr_bridge.main(["preview", "only_two"]), 64)
            self.assertEqual(hr_bridge.main(["preview", "b", "c", "o", "--bogus"]), 64)
            self.assertEqual(hr_bridge.main(["preview", "b", "c", "o", "--out-json"]), 64)
        # Successful mocked hr_bridge preview
        out_dir = os.path.join(self.d, "b_prev")
        os.makedirs(out_dir)
        changes_p = os.path.join(out_dir, "changes.json")
        out_json = os.path.join(out_dir, "art.json")
        with open(changes_p, "w", encoding="utf-8") as f:
            json.dump({"add": [], "remove": []}, f)
        fake_art = {"before_snapshot": {}, "after_snapshot": {}, "verification_errors": []}
        buf = io.StringIO()
        with mock.patch.object(rp, "prepare_kicad_preview_artifacts", return_value=fake_art) as prep, \
                contextlib.redirect_stdout(buf):
            rc = hr_bridge.main(["preview", "b.kicad_pcb", changes_p, out_dir, "--out-json", out_json,
                                 "--kicad-cli", "/usr/bin/kicad-cli"])
        self.assertEqual(rc, 0)
        prep.assert_called_once()
        self.assertEqual(json.loads(buf.getvalue())["ok"], True)
        with open(out_json, encoding="utf-8") as f:
            self.assertEqual(json.load(f), fake_art)

        # Error inside prepare_kicad_preview_artifacts returns 1
        err_buf = io.StringIO()
        with mock.patch.object(rp, "prepare_kicad_preview_artifacts", side_effect=RuntimeError("boom")), \
                contextlib.redirect_stderr(err_buf):
            rc_err = hr_bridge.main(["preview", "b.kicad_pcb", changes_p, out_dir])
        self.assertEqual(rc_err, 1)
        self.assertIn("preview failed: boom", err_buf.getvalue())

        # prepare_preview_via_bridge happy path + error paths
        vb_dir = os.path.join(self.d, "vb")
        def ok_runner(cmd, **kw):
            out_idx = cmd.index("--out-json") + 1
            with open(cmd[out_idx], "w", encoding="utf-8") as f:
                json.dump(fake_art, f)
            return types.SimpleNamespace(returncode=0, stdout='{"ok": true}\n', stderr="")

        got = rp.prepare_preview_via_bridge("b.kicad_pcb", {"add": [], "remove": []}, vb_dir, "py",
                                            kicad_cli="/bin/kicad-cli", runner=ok_runner)
        self.assertEqual(got, fake_art)
        with self.assertRaisesRegex(RuntimeError, "exit 1"):
            rp.prepare_preview_via_bridge("b.kicad_pcb", {"add": [], "remove": []}, vb_dir, "py",
                                          runner=lambda c, **kw: types.SimpleNamespace(returncode=1, stdout="", stderr="bad"))
        with self.assertRaisesRegex(RuntimeError, "failed to launch"):
            rp.prepare_preview_via_bridge("b.kicad_pcb", {"add": [], "remove": []}, vb_dir, "py",
                                          runner=lambda c, **kw: (_ for _ in ()).throw(OSError("missing")))
        vb_missing = os.path.join(self.d, "vb_missing")
        with self.assertRaisesRegex(RuntimeError, "did not write"):
            rp.prepare_preview_via_bridge("b.kicad_pcb", {"add": [], "remove": []}, vb_missing, "py",
                                          runner=lambda c, **kw: types.SimpleNamespace(returncode=0, stdout="{}", stderr=""))


# ---------------------------------------------------------------------------
# 6. Live KiCad 10 tests (pcbnew + ZONE_FILLER + kicad-cli DRC)
# ---------------------------------------------------------------------------

def _kicad_board_shell(nets, body, w=50, h=35):
    net_lines = "\n".join(f'\t(net {i} "{name}")' for i, name in enumerate(nets))
    return f"""(kicad_pcb
\t(version 20260206)
\t(generator "pcbnew")
\t(generator_version "10.0")
\t(general (thickness 1.6) (legacy_teardrops no))
\t(paper "A4")
\t(layers
\t\t(0 "F.Cu" signal)
\t\t(2 "B.Cu" signal)
\t\t(1 "F.Mask" user)
\t\t(3 "B.Mask" user)
\t\t(13 "F.Paste" user)
\t\t(15 "B.Paste" user)
\t\t(5 "F.SilkS" user "F.Silkscreen")
\t\t(7 "B.SilkS" user "B.Silkscreen")
\t\t(25 "Edge.Cuts" user)
\t\t(31 "F.CrtYd" user "F.Courtyard")
\t\t(29 "B.CrtYd" user "B.Courtyard")
\t\t(35 "F.Fab" user)
\t\t(33 "B.Fab" user)
\t)
\t(setup
\t\t(pad_to_mask_clearance 0.05)
\t\t(allow_soldermask_bridges_in_footprints no)
\t)
{net_lines}
\t(gr_rect (start 0 0) (end {w} {h})
\t\t(stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")
\t\t(uuid "a0000001-0000-4000-8000-000000000001"))
{body}
)
"""


def _kicad_pad_fp(ref, x, y, net_id, net_name, uid, size=1.0, layer="F.Cu"):
    mask = "F.Mask" if layer == "F.Cu" else "B.Mask"
    silk = "F.SilkS" if layer == "F.Cu" else "B.SilkS"
    return f"""\t(footprint "Synthetic:Pad1" (layer "{layer}") (at {x} {y})
\t\t(uuid "a0000001-0000-4000-8000-00000000{uid}0")
\t\t(property "Reference" "{ref}" (at 0 -1.5 0) (layer "{silk}") (hide yes)
\t\t\t(uuid "a0000001-0000-4000-8000-00000000{uid}1") (effects (font (size 1 1) (thickness 0.15))))
\t\t(attr smd)
\t\t(pad "1" smd rect (at 0 0) (size {size} {size}) (layers "{layer}" "{mask}")
\t\t\t(net {net_id} "{net_name}") (uuid "a0000001-0000-4000-8000-00000000{uid}2"))
\t)"""


def _kicad_segment(x0, y0, x1, y1, net_id, uid, width=0.25, layer="F.Cu"):
    return (f'\t(segment (start {x0} {y0}) (end {x1} {y1}) (width {width}) '
            f'(layer "{layer}") (net {net_id}) (uuid "a0000002-0000-4000-8000-00000000{uid}"))')


def _kicad_zone(net_id, net_name, pts, uid, clearance=0.3, min_thickness=0.25, layer="F.Cu"):
    pts_str = " ".join(f"(xy {x} {y})" for x, y in pts)
    return f"""\t(zone (net {net_id}) (net_name "{net_name}") (layer "{layer}")
\t\t(uuid "a0000003-0000-4000-8000-00000000{uid}")
\t\t(hatch edge 0.5)
\t\t(connect_pads (clearance {clearance}))
\t\t(min_thickness {min_thickness})
\t\t(filled_areas_thickness no)
\t\t(fill (thermal_gap 0.3) (thermal_bridge_width 0.3))
\t\t(polygon (pts {pts_str}))
\t)"""


def _write_project_pro(board_path, clearance_mm=0.2, min_track_width_mm=0.2):
    pro_path = os.path.splitext(board_path)[0] + ".kicad_pro"
    data = {
        "board": {
            "design_settings": {
                "rules": {
                    "min_clearance": clearance_mm,
                    "min_track_width": min_track_width_mm,
                    "min_copper_edge_clearance": 0.3,
                }
            }
        },
        "net_settings": {
            "classes": [{
                "name": "Default",
                "clearance": clearance_mm,
                "track_width": max(0.25, min_track_width_mm),
                "via_diameter": 0.6,
                "via_drill": 0.3,
            }]
        },
    }
    with open(pro_path, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2)
    return pro_path


class PcbnewLiveBoardAdapter:
    """In-memory pcbnew.BOARD stand-in for KiCad's live editor (unsaved edits + 1-step Undo)."""

    def __init__(self, board_path):
        self.board_path = board_path
        self.board = pcbnew.LoadBoard(board_path)
        self.undo_stack = []
        self.commits = []

    def path(self):
        return self.board_path

    def kicad_binary(self, name):
        return KICAD_CLI if name == "kicad-cli" else None

    def has_pours(self):
        return any(not z.GetIsRuleArea() for z in self.board.Zones())

    def copper_signature(self):
        cu_layers = list(self.board.GetEnabledLayers().CuStack())
        items = []
        for t in self.board.GetTracks():
            net = t.GetNetname()
            if t.GetClass() == "PCB_VIA":
                p = t.GetPosition()
                dia = int(t.GetWidth(cu_layers[0])) if cu_layers else 0
                items.append(("via", net, int(p.x), int(p.y), dia, int(t.GetDrillValue())))
            else:
                s, e = t.GetStart(), t.GetEnd()
                a, b = sorted(((int(s.x), int(s.y)), (int(e.x), int(e.y))))
                items.append(("track", net, self.board.GetLayerName(t.GetLayer()), a, b, int(t.GetWidth())))
        return sorted(items)

    def fingerprint(self):
        fps = []
        for fp in self.board.GetFootprints():
            p = fp.GetPosition()
            fps.append((fp.GetReference(), int(p.x), int(p.y)))
        payload = json.dumps({"copper": self.copper_signature(), "fps": sorted(fps)}, sort_keys=True)
        return hashlib.sha256(payload.encode("utf-8")).hexdigest()

    def save_copy(self, path):
        # Saves the live in-memory board (including unsaved edits!) to `path` without touching board_path.
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        if not pcbnew.SaveBoard(path, self.board):
            raise RuntimeError("SaveBoard failed")
        rt.copy_project_rules(self.board_path, path)

    def add_unsaved_track(self, net_name, x0_mm, y0_mm, x1_mm, y1_mm, width_mm=0.25, layer="F.Cu"):
        t = pcbnew.PCB_TRACK(self.board)
        t.SetStart(pcbnew.VECTOR2I(round(x0_mm * 1e6), round(y0_mm * 1e6)))
        t.SetEnd(pcbnew.VECTOR2I(round(x1_mm * 1e6), round(y1_mm * 1e6)))
        t.SetWidth(round(width_mm * 1e6))
        t.SetLayer(pcbnew.F_Cu if layer == "F.Cu" else pcbnew.B_Cu)
        t.SetNetCode(self.board.FindNet(net_name).GetNetCode())
        self.board.Add(t)

    def plan(self, changes):
        return copy.deepcopy(changes), [], []

    def apply(self, create_changes, _remove, message):
        # Snapshot exact in-memory board before committing (one undo step).
        with tempfile.TemporaryDirectory() as td:
            snap_path = os.path.join(td, "undo_snap.kicad_pcb")
            pcbnew.SaveBoard(snap_path, self.board)
            with open(snap_path, "rb") as f:
                snap_bytes = f.read()
        added, removed, errs = rp.apply_changes_to_pcbnew_board(pcbnew, self.board, create_changes)
        if errs:
            raise ValueError("; ".join(errs))
        self.undo_stack.append(snap_bytes)
        self.commits.append((message, added, removed))
        return added, removed

    def undo(self):
        snap_bytes = self.undo_stack.pop()
        with tempfile.TemporaryDirectory() as td:
            snap_path = os.path.join(td, "restore.kicad_pcb")
            with open(snap_path, "wb") as f:
                f.write(snap_bytes)
            self.board = pcbnew.LoadBoard(snap_path)


class NativePluginTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.work = self.root / "work"
        self.work.mkdir()
        self.env = {"HYPERROUTE": os.environ.get("KR_ROUTER", ""),
                    "HYPERROUTE_PREVIEW": "0", "HYPERROUTE_ARGS": "--threads 1 --time-limit-s 0"}
        for patcher in (
            mock.patch.dict(sys.modules, {"pcbnew": None}),
            mock.patch.dict(os.environ, {"KR_NO_SWIG": "1"}),
        ):
            patcher.start()
            self.addCleanup(patcher.stop)

    @unittest.skipUnless(os.environ.get("KR_ROUTER") and KICAD_CLI, "Real router and KiCad CLI required")
    def test_tab_actions_use_the_real_router_and_check_the_private_board(self):
        board = self.root / "demo.kicad_pcb"
        body = "\n".join([_kicad_pad_fp("J1", 5, 5, 1, "SIG", "001"),
                          _kicad_pad_fp("J2", 20, 5, 1, "SIG", "002")])
        source = _kicad_board_shell(["", "SIG"], body)
        board.write_text(source, encoding="utf-8")
        _write_project_pro(str(board))
        live = StatefulMockLive(str(board))
        live.save_copy = lambda path: shutil.copyfile(board, path)
        ui = hr_ui.LogUi(out=io.StringIO())
        reviewed = []

        def review(ctrl):
            self.assertEqual(ctrl.preview["drc"]["new"], [])
            self.assertTrue(ctrl.reviewed_changes["add"])
            ready = ctrl.check_apply_readiness()
            self.assertTrue(ready["can_apply"], ready)
            reviewed.append(ctrl.action)
            ctrl.discard()

        ui.preview = review
        for choice in ("autoroute", "plan"):
            with self.subTest(choice=choice):
                ui.settings_tabs = lambda ctrl: choice
                code = hr_core.run_with_settings_tabs(live, ui, self.env, str(self.work))
                self.assertEqual(code, 2)
                plan_reports = sorted(self.work.glob("preview-*/demo.plan.report.json"))
                self.assertEqual(len(plan_reports), 1, plan_reports)
                plan_reports[0].unlink()
                self.assertEqual(board.read_text(encoding="utf-8"), source)
                self.assertFalse(live.commits)
        self.assertEqual(reviewed, ["route_unrouted", "route_unrouted"])

    @unittest.skipUnless(HAVE_KIPY, "kicad-python required")
    def test_inline_zone_commit_with_real_ipc_types(self):
        from kipy.board_types import Net, ZoneConnectionStyle
        from kipy.proto.board import board_types_pb2 as bt

        source = '(kicad_pcb (version 20260206))'
        zone = ('(zone (net "GND") (layer "F.Cu") (priority 3) (connect_pads yes (clearance 0.2)) '
                '(min_thickness 0.25) (polygon (pts (xy 1 1) (xy 4 1) (xy 1 4))))')
        changes = hr_kicad.diff_native_zones(source, source[:-1] + zone + ")")
        net = Net()
        net.name = "GND"
        board = mock.Mock()
        board.get_nets.return_value = [net]
        board.get_enabled_layers.return_value = [bt.BL_F_Cu]
        # The pic_programmer demo uses a custom name in the DSN.
        board.get_layer_name.return_value = "top_layer"
        board.get_zones.return_value = []
        live = hr_kicad.LiveBoard(types.SimpleNamespace(get_board=lambda: board))
        self.assertEqual(live.layers_by_name(), {"top_layer": bt.BL_F_Cu, "F.Cu": bt.BL_F_Cu})
        create, remove, notes = live.plan(changes)
        self.assertEqual(notes, [])
        self.assertEqual(len(create), 1)
        new = create[0]
        self.assertEqual(new.connection.zone_connection, ZoneConnectionStyle.ZCS_FULL)
        self.assertEqual(new.clearance, 200000)
        self.assertEqual(new.priority, 3)
        self.assertEqual(live._existing_zone_points(new), list(map(tuple, changes["add"][0]["outline"])))
        board.create_items.return_value = [new]
        self.assertEqual(live.apply(create, remove, "Add zone"), (1, 0))
        board.begin_commit.assert_called_once_with()
        board.create_items.assert_called_once_with([new])
        board.push_commit.assert_called_once_with(board.begin_commit.return_value, "Add zone")
        board.get_zones.return_value = [new]
        self.assertEqual(live.plan({"remove": changes["add"]})[1], [new])
        board.create_items.return_value = []
        with self.assertRaisesRegex(RuntimeError, "Partial write"):
            live.apply(create, remove, "Add zone")
        board.drop_commit.assert_called_once_with(board.begin_commit.return_value)
        self.assertEqual(board.push_commit.call_count, 1)

        # The two thermal connection modes must stay distinct in the preview and the editor.
        pth = zone.replace("connect_pads yes", "connect_pads thru_hole_only")
        thermal = zone.replace("connect_pads yes", "connect_pads")
        pair = hr_kicad.extract_native_zones("(kicad_pcb " + thermal + pth + ")")
        self.assertEqual([z["pad_connection"] for z in pair], ["thermal", "thru_hole_only"])
        preview = rp._native_changes(rt._noswig().parse_board(_kicad_board_shell(["", "GND"], "")), {"add": pair})
        self.assertEqual([z["pad_connection"] for z in hr_kicad.extract_native_zones(preview)],
                         ["thermal", "thru_hole_only"])
        zones = live.plan({"add": pair})[0]
        self.assertEqual(zones[1].connection.zone_connection, ZoneConnectionStyle.ZCS_PTH_THERMAL)
        board.get_zones.return_value = zones
        self.assertIs(live.plan({"remove": [pair[1]]})[1][0], zones[1])

    @unittest.skipUnless(os.environ.get("KR_ROUTER") and HAVE_KIPY and KICAD_CLI, "Router, KiCad CLI and kicad-python required")
    def test_fb_t2q_human_selected_part_one_undo(self):
        """Stage the move on a copy. The mock editor commits the move and copper together."""
        from kipy.board_types import Net, Track, Via, Zone
        from kipy.proto.board import board_types_pb2 as bt

        ns = rt._noswig()
        src = Path(ROOT) / "bench" / "corpus" / "krt" / "fb_t2q_human.kicad_pcb"
        original = self.root / src.name
        shutil.copyfile(src, original)
        rt.copy_project_rules(str(src), str(original))
        before = original.read_bytes()
        staged = self.root / "moved.kicad_pcb"
        ns.move_part(str(original), str(staged), "R6", -1.5, 1.5, copy_rules_fn=rt.copy_project_rules)
        moved = staged.read_bytes()
        self.assertNotEqual(before, moved)
        data = ns.parse_board(before.decode("utf-8"))
        layers = {bt.BL_F_Cu: "F.Cu", bt.BL_B_Cu: "B.Cu"}
        nets = []
        for name in data["net_order"]:
            net = Net()
            net.name = name
            nets.append(net)

        class Editor:
            def __init__(self):
                self.document = before
                self.items = []
                self.undo_stack = []
                self.events = []

            def get_nets(self): return nets
            def get_enabled_layers(self): return list(layers)
            def get_layer_name(self, lid): return layers[lid]
            def get_tracks(self): return [it for it in self.items if isinstance(it, Track)]
            def get_vias(self): return [it for it in self.items if isinstance(it, Via)]
            def get_zones(self): return [it for it in self.items if isinstance(it, Zone)]

            def begin_commit(self):
                self.events.append("begin")
                snapshot = (self.document, list(self.items))
                self.document = moved
                return snapshot

            def remove_items(self, items):
                self.events.append("remove")
                for it in items:
                    self.items.remove(it)

            def create_items(self, items):
                self.events.append("create")
                self.items.extend(items)

            def push_commit(self, commit, message):
                self.events.append(message)
                self.undo_stack.append(commit)

            def drop_commit(self, commit):
                self.document, self.items = commit

            def undo(self):
                self.document, self.items = self.undo_stack.pop()

            def state(self):
                return self.document, [it.proto.SerializeToString(deterministic=True) for it in self.items]

        editor = Editor()
        live = hr_kicad.LiveBoard(types.SimpleNamespace(get_board=lambda: editor))
        # Populate the editor with the real corpus geometry and distinct IPC item IDs.
        tracks = hr_kicad.extract_native_segments(before.decode("utf-8"))
        vias = [dict(kind="via", net=v["net"], pos=v["pos_nm"], diameter=v["size_nm"], drill=v["drill_nm"])
                for v in data["vias"]]
        zones = hr_kicad.extract_native_zones(before.decode("utf-8"))
        editor.items, _, _ = live.plan({"add": tracks + vias + zones})
        for idx, item in enumerate(editor.items):
            item.id.value = str(idx)
        # IPC Track excludes arcs. They remain in the native document.
        self.assertEqual(len(editor.get_tracks()), sum(t["kind"] == "segment" for t in data["tracks"]))
        self.assertEqual(len(editor.get_zones()), len(data["zones"]))
        initial = editor.state()
        live.board_identity = lambda: rp.read_provenance_snapshot_from_file(str(original))["board_identity"]
        live.path = lambda: str(original)
        live.selection = lambda: (set(), {"R6"})
        live.fingerprint = lambda: hashlib.sha256(moved).hexdigest()
        live.save_copy = lambda path: shutil.copyfile(staged, path)
        def approve(controller):
            self.assertEqual(controller.preview["drc"]["new"], [])
            self.assertIn("<svg", controller.render_svg())
            result = controller.apply()
            self.assertTrue(result["applied"], result)

        self.env["HYPERROUTE_PREVIEW"] = "1"
        ui = hr_ui.LogUi(out=io.StringIO())
        ui.preview = approve
        with mock.patch.object(live, "plan", wraps=live.plan) as plan:
            code = hr_core.run("reroute_selected_parts", live, ui, self.env, str(self.work))
        self.assertIn(code, (0, 2))  # The cut-down public board has open GND connections.
        preview_dirs = sorted(self.work.glob("preview-*"))
        self.assertEqual(len(preview_dirs), 1, preview_dirs)
        self.assertEqual((preview_dirs[0] / "parts.txt").read_text().strip(), "R6")
        report = json.loads((preview_dirs[0] / src.with_suffix(".route.json").name).read_text(encoding="utf-8"))
        self.assertTrue(any("dangling" in n for n in report["notes"]))
        self.assertGreater(report["connections_routed"], 0)
        delta = plan.call_args.args[0]
        self.assertFalse(delta["skipped"])
        self.assertGreater(delta["kept"], 0)
        for key in ("add", "remove"):
            self.assertTrue(any(it["kind"] == "track" and it["net"].endswith("/SZQ") for it in delta[key]))
        self.assertEqual(editor.events, ["begin", "remove", "create", "HyperRoute: Re-route selected parts"])
        self.assertNotEqual(editor.state()[1], initial[1])
        self.assertEqual(len(editor.items), len(initial[1]) + len(delta["add"]) - len(delta["remove"]))
        self.assertEqual(editor.document, moved)
        editor.undo()
        self.assertEqual(editor.state(), initial)
        self.assertEqual(editor.undo_stack, [])
        self.assertEqual(original.read_bytes(), before)
        self.assertEqual(src.read_bytes(), before)

    def test_native_zone_removal_checks_each_rule(self):
        ns = rt._noswig()
        base = ns.parse_board(_kicad_board_shell(["", "GND"], ""))
        zone = _kicad_zone(1, "GND", [(1, 1), (5, 1), (5, 5)], "0001", clearance=0)
        zone = zone.replace("(connect_pads ", "(connect_pads thru_hole_only ")
        item, = hr_kicad.extract_native_zones(_kicad_board_shell(["", "GND"], zone))
        self.assertEqual(item["net"], "GND")
        self.assertEqual(item["clearance"], 0)
        self.assertEqual(item["pad_connection"], "thru_hole_only")

        # Rule areas with identical net, layers, outline, and rules are excluded.
        rule_area_zone = zone.replace(
            "(polygon ",
            "(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) "
            "(copperpour not_allowed) (footprints allowed)) (polygon ",
        )
        rule_only = ns.parse_board(_kicad_board_shell(["", "GND"], rule_area_zone))
        with self.assertRaisesRegex(ValueError, "Missing or ambiguous zone"):
            rp._native_changes(rule_only, {"remove": [item]})
        with_both = ns.parse_board(_kicad_board_shell(["", "GND"], rule_area_zone + "\n" + zone))
        after_copper_removed = rp._native_changes(with_both, {"remove": [item]})
        self.assertEqual(hr_kicad.extract_native_zones(after_copper_removed), [])
        self.assertEqual(sum(z["is_rule_area"] for z in ns.parse_board(after_copper_removed)["zones"]), 1)

        # Identical coincident copper zones are rejected as ambiguous.
        coincident = ns.parse_board(rp._native_changes(base, {"add": [item, item]}))
        with self.assertRaisesRegex(ValueError, "Missing or ambiguous zone"):
            rp._native_changes(coincident, {"remove": [item]})

        # Changing any one of the four rules (or zone name) separately blocks removal; missing field is ambiguous on a pair.
        for key, value in (("priority", 1), ("clearance", 1), ("min_thickness", 250001),
                           ("pad_connection", "thermal"), ("name", "GND_B")):
            with self.subTest(rule=key):
                other = dict(item, **{key: value})
                one = ns.parse_board(rp._native_changes(base, {"add": [other]}))
                with self.assertRaisesRegex(ValueError, "Missing or ambiguous zone"):
                    rp._native_changes(one, {"remove": [item]})
                pair = ns.parse_board(rp._native_changes(one, {"add": [item]}))
                partial = dict(item)
                del partial[key]
                with self.assertRaisesRegex(ValueError, "ambiguous zone"):
                    rp._native_changes(pair, {"remove": [partial]})
                remaining = rp._native_changes(pair, {"remove": [item]})
                self.assertEqual(hr_kicad.extract_native_zones(remaining), [other])

        # Unknown or null pad_connection raises ValueError (never uncaught KeyError), on add and remove.
        one_item = ns.parse_board(rp._native_changes(base, {"add": [item]}))
        for invalid in ("unknown", None):
            with self.subTest(invalid_pad_connection=invalid):
                with self.assertRaisesRegex(ValueError, "Invalid zone pad connection on GND"):
                    rp._native_changes(base, {"add": [dict(item, pad_connection=invalid)]})
                with self.assertRaisesRegex(ValueError, "Invalid zone pad connection on GND"):
                    rp._native_changes(one_item, {"remove": [dict(item, pad_connection=invalid)]})

        # Missing layers or incomplete outline fail cleanly with ValueError.
        no_layers = dict(item)
        del no_layers["layers"]
        with self.assertRaisesRegex(ValueError, "Missing zone layers on GND"):
            rp._native_changes(one_item, {"remove": [no_layers]})
        with self.assertRaisesRegex(ValueError, "Incomplete zone outline on GND"):
            rp._native_changes(one_item, {"remove": [dict(item, outline=[[1, 1], [2, 2]])]})
        with self.assertRaisesRegex(ValueError, "Incomplete zone outline on GND"):
            rp._native_changes(base, {"add": [dict(item, outline=[[1, 1]])]})

    @unittest.skipUnless(KICAD_CLI, "KiCad CLI required")
    def test_native_preview_reports_invalid_zone_pad_connection(self):
        src = self.root / "zones.kicad_pcb"
        zone = _kicad_zone(1, "GND", [(1, 1), (5, 1), (5, 5)], "0001")
        original = _kicad_board_shell(["", "GND"], zone)
        src.write_text(original, encoding="utf-8")
        _write_project_pro(str(src))
        item, = hr_kicad.extract_native_zones(original)
        for invalid in ("unknown", None):
            with self.subTest(connection=invalid):
                changes = {"remove": [item], "add": [dict(item, pad_connection=invalid)]}
                art = rp.prepare_kicad_preview_artifacts(
                    str(src), str(self.work / ("invalid_%s" % invalid)),
                    changes=changes, kicad_cli=KICAD_CLI, refill_zones=False,
                )
                self.assertEqual(art["verification_errors"], ["Invalid zone pad connection on GND"])
                self.assertEqual(Path(art["after_board_path"]).read_text(encoding="utf-8"), original)
                self.assertEqual(src.read_text(encoding="utf-8"), original)
                prev = rp.build_route_preview(
                    "zones", "route_unrouted", art["before_snapshot"], art["after_snapshot"],
                    before_drc=art["before_drc"], after_drc=art["after_drc"],
                    reviewed_changes=changes, verification_errors=art["verification_errors"],
                    zones_refilled=True,
                )
                live = StatefulMockLive(str(src))
                ctrl = rp.RoutePreviewController(
                    prev, live=live, action="route_unrouted",
                    initial_state=rp.capture_board_state(live, original_path=str(src)),
                    reviewed_changes=changes, original_path=str(src),
                )
                res = ctrl.apply()
                self.assertFalse(res["applied"])
                self.assertIn("Invalid zone pad connection on GND", res["message"])
                self.assertEqual(live.commits, [])

    def test_native_delta_preserves_other_copper_and_rejects_uncertain_removal(self):
        ns = rt._noswig()
        text = _kicad_board_shell(["", "SIG"], _kicad_segment(5, 5, 10, 5, 1, "0001"))
        board = ns.parse_board(text)
        add = [make_track("SIG", "F.Cu", 10, 5, 20, 5), make_via("SIG", 20, 5)]
        updated = rp._native_changes(board, {"add": add})
        self.assertIn(_kicad_segment(5, 5, 10, 5, 1, "0001"), updated)
        parsed = ns.parse_board(updated)
        self.assertEqual(len(parsed["tracks"]), 2)
        self.assertEqual(len(parsed["vias"]), 1)
        restored = rp._native_changes(parsed, {"remove": add})
        self.assertEqual(hr_kicad.extract_native_segments(restored), hr_kicad.extract_native_segments(text))
        self.assertFalse(ns.parse_board(restored)["vias"])
        for bad in (dict(add[0], net="other"), dict(add[0], layer="In3.Cu"), dict(add[1], drill=None)):
            with self.assertRaises(ValueError):
                rp._native_changes(board, {"add": [bad]})
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            rp._native_changes(board, {"remove": [add[0]]})
        twin = dict(add[0], width=add[0]["width"] + 1)
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            rp._native_changes(ns.parse_board(rp._native_changes(parsed, {"add": [twin]})), {"remove": [add[0]]})

    @unittest.skipUnless(KICAD_CLI, "KiCad CLI required")
    def test_bridge_export_preview_render_and_native_zone(self):
        board = self.root / "preview.kicad_pcb"
        body = "\n".join([_kicad_pad_fp("J1", 5, 5, 1, "SIG", "001"),
                          _kicad_pad_fp("J2", 20, 5, 1, "SIG", "002"),
                          _kicad_pad_fp("J3", 10, 20, 2, "GND", "003")])
        original = _kicad_board_shell(["", "SIG", "GND"], body)
        board.write_text(original, encoding="utf-8")
        _write_project_pro(str(board))
        dsn = self.root / "preview.dsn"
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(hr_bridge.main(["export", str(board), str(dsn)]), 0)
        self.assertIn("SIG", dsn.read_text(encoding="utf-8"))
        zone = _kicad_zone(2, "GND", [(5, 15), (25, 15), (25, 25), (5, 25)], "0003")
        native = original.rstrip()[:-1] + zone + ")"
        changes = hr_kicad.diff_native_zones(original, native)
        self.assertEqual(len(changes["add"]), 1)
        changes["add"].append(make_track("SIG", "F.Cu", 5, 5, 20, 5))
        change_path = self.root / "changes.json"
        change_path.write_text(json.dumps(changes), encoding="utf-8")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(hr_bridge.main(["preview", str(board), str(change_path), str(self.work),
                                             "--kicad-cli", KICAD_CLI]), 0)
        art = json.loads((self.work / "artifacts.json").read_text(encoding="utf-8"))
        self.assertEqual(art["verification_errors"], [])
        self.assertEqual((art["zone_count_before"], art["zone_count_after"]), (0, 1))
        for key in ("before_snapshot", "after_snapshot"):
            self.assertEqual(art[key]["unconnected_source"], "kicad-cli")
        self.assertIn("filled_polygon", Path(art["after_board_path"]).read_text(encoding="utf-8"))
        preview = rp.build_route_preview("preview", "route_unrouted", art["before_snapshot"], art["after_snapshot"],
                                         before_drc=art["before_drc"], after_drc=art["after_drc"],
                                         reviewed_changes=changes)
        self.assertEqual(preview["drc"]["new"], [])
        self.assertIn("<svg", rp.render_overlay_svg(preview))
        self.assertEqual(board.read_text(encoding="utf-8"), original)

    @unittest.skipUnless(os.environ.get("KR_ROUTER") and KICAD_CLI, "Real router and KiCad CLI required")
    def test_native_pair_inspection_and_skew_preview(self):
        # Synthetic asymmetric launch on the positive leg, followed by a coupled run.
        parts = []
        for i, (net, y) in enumerate([("DP_P", 14), ("DP_N", 14.5)], 1):
            for j, x in enumerate((8, 40)):
                ref = 2 * i + j
                parts.append(_kicad_pad_fp("J%d" % ref, x, y, i, net, "%03d" % ref, size=0.3))
            pts = [(8, y), (12, y), (40, y)]
            if i == 1:
                pts[1:1] = [(9, 13.5), (10, 13.5), (10.5, y)]
            for j, (start, end) in enumerate(zip(pts, pts[1:])):
                parts.append(_kicad_segment(*start, *end, i, "%04d" % (10 * i + j), width=0.3))
        pair = self.root / "pair.kicad_pcb"
        pair.write_text(_kicad_board_shell(["", "DP_P", "DP_N"], "\n".join(parts)), encoding="utf-8")
        _write_project_pro(str(pair), 0.15, 0.15)
        live = StatefulMockLive(str(pair))
        live._selection = ({"DP_P", "DP_N"}, set())
        def save(path):
            shutil.copyfile(pair, path)
            rt.copy_project_rules(str(pair), path)

        live.save_copy = save
        ui = hr_ui.LogUi(out=io.StringIO())
        def review(ctrl):
            self.assertFalse(ctrl.check_apply_readiness()["stale"])
            self.assertEqual(ctrl.new_drc_findings, [])
            ctrl.discard()

        ui.pair_tuner_preview = review
        ctrl = hr_core.inspect_and_tune_selected_pair(live, ui, self.env, str(self.work))
        self.assertEqual(ctrl.status, "discarded")
        self.assertEqual(live.commits, [])
        self.assertEqual(ctrl.pair_name, "DP")
        self.assertTrue(ctrl.tune_report["modified"])
        self.assertIn("0.325 mm", ctrl.format_summary())
        self.assertIn("selected = " + ctrl.tune_report["selected_kind"], ctrl.format_summary())
        selected = [row for row in ctrl.candidate_rows() if row[2] == "yes"]
        self.assertEqual(len(selected), 1)
        self.assertGreater(float(selected[0][4]), 0)
        self.assertTrue(ctrl.reviewed_changes["add"])
        self.assertTrue(ctrl.reviewed_changes["remove"])
        self.assertTrue(any(row[0] == "uncoupled_run" for row in ctrl.finding_rows()))


@unittest.skipUnless(HAVE_KICAD or REQUIRE_LIVE, "KiCad pcbnew and kicad-cli are required")
class LiveKiCadRoutePreviewTest(unittest.TestCase):
    def setUp(self):
        if not HAVE_KICAD:
            self.fail("KR_REQUIRE_LIVE=1 but KiCad pcbnew or kicad-cli is missing")
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.d = self.tmp.name

    def test_live_equal_total_one_closes_one_opens_selects_exact_pads(self):
        body = "\n".join([
            _kicad_pad_fp("R1", 10, 10, 1, "NET_CLOSE", "001"),
            _kicad_pad_fp("R2", 25, 10, 1, "NET_CLOSE", "002"),
            _kicad_pad_fp("R3", 10, 22, 2, "NET_OPEN", "003"),
            _kicad_pad_fp("R4", 25, 22, 2, "NET_OPEN", "004"),
            _kicad_segment(10, 22, 25, 22, 2, "0001"),
        ])
        src = os.path.join(self.d, "eq.kicad_pcb")
        with open(src, "w", encoding="utf-8") as f:
            f.write(_kicad_board_shell(["", "NET_CLOSE", "NET_OPEN"], body))
        _write_project_pro(src)

        changes = {
            "add": [make_track("NET_CLOSE", "F.Cu", 10.0, 10.0, 25.0, 10.0, 0.25)],
            "remove": [make_track("NET_OPEN", "F.Cu", 10.0, 22.0, 25.0, 22.0, 0.25)],
            "kept": 0,
            "skipped": [],
        }
        art = rp.prepare_kicad_preview_artifacts(src, os.path.join(self.d, "prev"), changes=changes,
                                                 kicad_cli=KICAD_CLI, refill_zones=True)
        self.assertEqual(art["verification_errors"], [])
        prev = rp.build_route_preview(
            "eq", "route_unrouted", art["before_snapshot"], art["after_snapshot"],
            before_drc=art["before_drc"], after_drc=art["after_drc"], reviewed_changes=changes,
            zones_refilled=art["zones_refilled"],
        )
        self.assertEqual(prev["connectivity"]["opens_before"], 1)
        self.assertEqual(prev["connectivity"]["opens_after"], 1)
        self.assertTrue(prev["connectivity"]["equal_total_with_offsetting_changes"])
        self.assertEqual(prev["drc"]["counts"]["new"], 0)

        by_net = {g["net"]: (i, g) for i, g in enumerate(prev["changed_pad_groups"])}
        self.assertEqual(set(by_net), {"NET_CLOSE", "NET_OPEN"})
        self.assertEqual(by_net["NET_CLOSE"][1]["change_kind"], "joined")
        self.assertEqual(by_net["NET_OPEN"][1]["change_kind"], "split")

        live = StatefulMockLive(src)
        ctrl = rp.RoutePreviewController(prev, live=live, action="route_unrouted",
                                         initial_state=rp.capture_board_state(live), reviewed_changes=changes)
        sel_c = ctrl.select_pad_group(by_net["NET_CLOSE"][0])
        self.assertEqual(sorted(p["label"] for p in sel_c["highlighted_pads"]), ["R1-1", "R2-1"])
        sel_o = ctrl.select_pad_group(by_net["NET_OPEN"][0])
        self.assertEqual(sorted(p["label"] for p in sel_o["highlighted_pads"]), ["R3-1", "R4-1"])

    def test_live_zone_dependent_connection_refills_both_comparison_copies(self):
        # Hourglass GND copper pour on F.Cu (initially UNFILLED): left lobe holds J1-1 (10,16),
        # right lobe holds J2-1 (34,16), joined by a 1.3 mm narrow neck spanning y=[15.35, 16.65].
        # Routing SIG cleanly at y=6 keeps GND connected on BOTH refilled copies; routing SIG
        # across the narrow neck at x=22 splits the refilled GND zone into two islands!
        hourglass = [
            (6, 11), (18, 11), (18, 15.35), (26, 15.35), (26, 11), (38, 11),
            (38, 21), (26, 21), (26, 16.65), (18, 16.65), (18, 21), (6, 21),
        ]
        body = "\n".join([
            _kicad_pad_fp("J1", 10, 16, 1, "GND", "101"),
            _kicad_pad_fp("J2", 34, 16, 1, "GND", "102"),
            _kicad_pad_fp("R1", 22, 6, 2, "SIG", "103"),
            _kicad_pad_fp("R2", 22, 26, 2, "SIG", "104"),
            _kicad_zone(1, "GND", hourglass, "0001", clearance=0.45, min_thickness=0.25),
        ])
        src = os.path.join(self.d, "zone_dep.kicad_pcb")
        with open(src, "w", encoding="utf-8") as f:
            f.write(_kicad_board_shell(["", "GND", "SIG"], body))
        _write_project_pro(src, clearance_mm=0.25)

        # Case A: SIG routed around the outside of the GND pour (via x=42) -> GND stays connected
        # on BOTH refilled copies (even though src on disk had an UNFILLED zone!).
        clean_changes = {
            "add": [
                make_track("SIG", "F.Cu", 22.0, 6.0, 42.0, 6.0, 0.25),
                make_track("SIG", "F.Cu", 42.0, 6.0, 42.0, 26.0, 0.25),
                make_track("SIG", "F.Cu", 42.0, 26.0, 22.0, 26.0, 0.25),
            ],
            "remove": [],
        }
        art_clean = rp.prepare_kicad_preview_artifacts(
            src, os.path.join(self.d, "prev_zone_clean"), changes=clean_changes,
            kicad_cli=KICAD_CLI, refill_zones=True,
        )
        self.assertEqual(art_clean["verification_errors"], [])
        self.assertEqual(art_clean["pour_count"], 1)
        prev_clean = rp.build_route_preview(
            "zone_dep", "route_unrouted", art_clean["before_snapshot"], art_clean["after_snapshot"],
            before_drc=art_clean["before_drc"], after_drc=art_clean["after_drc"],
            reviewed_changes=clean_changes, zones_refilled=True, pour_count=art_clean["pour_count"],
        )
        # Before refill GND would be open, so opens_before==1 proves before_copy refilled GND!
        self.assertEqual(prev_clean["connectivity"]["opens_before"], 1)
        self.assertEqual(prev_clean["connectivity"]["opens_after"], 0)
        self.assertEqual(prev_clean["drc"]["counts"]["new"], 0)
        self.assertEqual([(g["net"], g["change_kind"]) for g in prev_clean["changed_pad_groups"]], [("SIG", "joined")])

        # Case B: SIG track cuts straight through the 1.3 mm GND pour neck -> refilling zones on
        # after_copy splits GND! Equal total opens (1 -> 1), BOTH SIG (joined) and GND (split) shown!
        cut_changes = {
            "add": [make_track("SIG", "F.Cu", 22.0, 6.0, 22.0, 26.0, 0.6)],
            "remove": [],
        }
        art_cut = rp.prepare_kicad_preview_artifacts(
            src, os.path.join(self.d, "prev_zone_cut"), changes=cut_changes,
            kicad_cli=KICAD_CLI, refill_zones=True,
        )
        prev_cut = rp.build_route_preview(
            "zone_dep", "route_unrouted", art_cut["before_snapshot"], art_cut["after_snapshot"],
            before_drc=art_cut["before_drc"], after_drc=art_cut["after_drc"],
            reviewed_changes=cut_changes, zones_refilled=True, pour_count=art_cut["pour_count"],
        )
        self.assertEqual(prev_cut["connectivity"]["opens_before"], 1)
        self.assertEqual(prev_cut["connectivity"]["opens_after"], 1)
        self.assertTrue(prev_cut["connectivity"]["equal_total_with_offsetting_changes"])
        kinds = {g["net"]: g["change_kind"] for g in prev_cut["changed_pad_groups"]}
        self.assertEqual(kinds, {"SIG": "joined", "GND": "split"})

    def test_live_existing_vs_new_drc_violation_and_apply_blocking(self):
        # Pre-existing violation: OLD_A runs at y=8 (U1-1..U2-1, width 0.25 -> edge at y=8.125);
        # OLD_B pad U3-1 at (15, 8.70) (1.0x1.0 mm -> edge at y=8.20) is 0.075 mm from OLD_A (< 0.20 mm
        # clearance), producing one unambiguous pre-existing KiCad DRC clearance error on before_copy.
        body = "\n".join([
            _kicad_pad_fp("U1", 10, 8, 1, "OLD_A", "201"),
            _kicad_pad_fp("U2", 20, 8, 1, "OLD_A", "202"),
            _kicad_pad_fp("U3", 15, 8.70, 2, "OLD_B", "203"),
            _kicad_pad_fp("R1", 10, 24, 3, "SIG", "205"),
            _kicad_pad_fp("R2", 25, 24, 3, "SIG", "206"),
            _kicad_pad_fp("G1", 17, 19, 4, "GUARD", "207"),
            _kicad_segment(10, 8, 20, 8, 1, "0101", width=0.25),
        ])
        src = os.path.join(self.d, "drc_live.kicad_pcb")
        with open(src, "w", encoding="utf-8") as f:
            f.write(_kicad_board_shell(["", "OLD_A", "OLD_B", "SIG", "GUARD"], body))
        _write_project_pro(src, clearance_mm=0.2, min_track_width_mm=0.2)

        # Clean route of SIG at y=24 (well clear of GUARD at y=19) -> existing DRC kept, 0 new DRC!
        clean_changes = {"add": [make_track("SIG", "F.Cu", 10.0, 24.0, 25.0, 24.0, 0.25)], "remove": []}
        art_ok = rp.prepare_kicad_preview_artifacts(src, os.path.join(self.d, "drc_ok"), changes=clean_changes,
                                                    kicad_cli=KICAD_CLI, refill_zones=True)
        prev_ok = rp.build_route_preview(
            "drc_live", "route_unrouted", art_ok["before_snapshot"], art_ok["after_snapshot"],
            before_drc=art_ok["before_drc"], after_drc=art_ok["after_drc"], reviewed_changes=clean_changes,
        )
        self.assertGreaterEqual(prev_ok["drc"]["counts"]["existing"], 1)
        self.assertEqual(prev_ok["drc"]["counts"]["new"], 0)
        self.assertTrue(prev_ok["can_apply_static"])

        # Violating route of SIG (too narrow 0.08 mm < 0.20 mm min track width AND colliding with GUARD pad!)
        bad_changes = {
            "add": [
                make_track("SIG", "F.Cu", 10.0, 24.0, 17.0, 19.0, 0.08),
                make_track("SIG", "F.Cu", 17.0, 19.0, 25.0, 24.0, 0.08),
            ],
            "remove": [],
        }
        art_bad = rp.prepare_kicad_preview_artifacts(src, os.path.join(self.d, "drc_bad"), changes=bad_changes,
                                                     kicad_cli=KICAD_CLI, refill_zones=True)
        prev_bad = rp.build_route_preview(
            "drc_live", "route_unrouted", art_bad["before_snapshot"], art_bad["after_snapshot"],
            before_drc=art_bad["before_drc"], after_drc=art_bad["after_drc"], reviewed_changes=bad_changes,
        )
        self.assertGreaterEqual(prev_bad["drc"]["counts"]["existing"], 1)
        self.assertGreaterEqual(prev_bad["drc"]["counts"]["new"], 1)
        self.assertFalse(prev_bad["can_apply_static"])
        first_new = prev_bad["drc"]["new"][0]
        self.assertIsNotNone(first_new["location_mm"])
        self.assertIn("x_mm", first_new["location_mm"])

        live = PcbnewLiveBoardAdapter(src)
        ctrl = rp.RoutePreviewController(prev_bad, live=live, action="route_unrouted",
                                         initial_state=rp.capture_board_state(live, original_path=src),
                                         reviewed_changes=bad_changes, original_path=src)
        res = ctrl.apply()
        self.assertFalse(res["applied"])
        self.assertIn("new DRC violation", res["message"])
        self.assertEqual(live.commits, [])

    def test_live_discard_unsaved_edits_stale_apply_and_single_undo_restore(self):
        body = "\n".join([
            _kicad_pad_fp("R1", 10, 10, 1, "SIG", "301"),
            _kicad_pad_fp("R2", 25, 10, 1, "SIG", "302"),
            _kicad_pad_fp("U1", 10, 24, 2, "UNSAVED_NET", "303"),
            _kicad_pad_fp("U2", 25, 24, 2, "UNSAVED_NET", "304"),
        ])
        src = os.path.join(self.d, "live_edit.kicad_pcb")
        dru = os.path.join(self.d, "live_edit.kicad_dru")
        with open(src, "w", encoding="utf-8") as f:
            f.write(_kicad_board_shell(["", "SIG", "UNSAVED_NET"], body))
        _write_project_pro(src, clearance_mm=0.2, min_track_width_mm=0.2)
        with open(dru, "w", encoding="utf-8") as f:
            f.write('(version 1)\n(rule "base" (constraint clearance (min 0.2mm)))\n')
        with open(src, "rb") as f:
            orig_disk_bytes = f.read()

        live = PcbnewLiveBoardAdapter(src)
        # Designer makes an UNSAVED edit in KiCad's editor (not written to `src` on disk!).
        live.add_unsaved_track("UNSAVED_NET", 10.0, 24.0, 25.0, 24.0, 0.25)
        with open(src, "rb") as f:
            self.assertEqual(f.read(), orig_disk_bytes)
        unsaved_copper_before = live.copper_signature()
        self.assertEqual(len(unsaved_copper_before), 1)

        changes = {
            "add": [
                make_track("SIG", "F.Cu", 10.0, 10.0, 17.5, 10.0, 0.25),
                make_via("SIG", 17.5, 10.0, 0.6, 0.3),
                make_track("SIG", "B.Cu", 17.5, 10.0, 25.0, 10.0, 0.25),
                make_via("SIG", 25.0, 10.0, 0.6, 0.3),
            ],
            "remove": [],
            "kept": 1,
            "skipped": [],
        }

        def make_live_controller(tag):
            work = os.path.join(self.d, "work_" + tag)
            os.makedirs(work, exist_ok=True)
            copy_path = os.path.join(work, "live_edit.kicad_pcb")
            before_fp = live.fingerprint()
            live.save_copy(copy_path)
            hr_core.bring_rules(src, copy_path)
            init_state = rp.capture_board_state(live, original_path=src, copy_path=copy_path, board_fingerprint=before_fp)
            # Exercise the real hr_bridge.py preview subprocess!
            art = rp.prepare_preview_via_bridge(
                copy_path, changes, os.path.join(work, "preview"), sys.executable, kicad_cli=KICAD_CLI
            )
            self.assertEqual(art["verification_errors"], [])
            prev = rp.build_route_preview(
                "live_edit", "route_unrouted", art["before_snapshot"], art["after_snapshot"],
                before_drc=art["before_drc"], after_drc=art["after_drc"], reviewed_changes=changes,
                board_revision=init_state["board_revision"], zones_refilled=art["zones_refilled"],
                before_board_path=art["before_board_path"], after_board_path=art["after_board_path"],
            )
            return rp.RoutePreviewController(
                prev, live=live, action="route_unrouted", action_label="Route unrouted",
                initial_state=init_state, reviewed_changes=changes, original_path=src, workdir=work,
            )

        # 1. Discard preserves unsaved edits and never modifies/saves board on disk.
        c_discard = make_live_controller("discard")
        # Preview saw the unsaved track on UNSAVED_NET (so opens_before == 1 for SIG only, not 2!).
        self.assertEqual(c_discard.preview["connectivity"]["opens_before"], 1)
        self.assertEqual(c_discard.preview["connectivity"]["opens_after"], 0)
        self.assertEqual(c_discard.preview["drc"]["counts"]["new"], 0)
        c_discard.discard()
        self.assertEqual(live.copper_signature(), unsaved_copper_before)
        self.assertEqual(live.commits, [])
        with open(src, "rb") as f:
            self.assertEqual(f.read(), orig_disk_bytes)

        # 2. Editing live board after preview invalidates Apply (keep UNSAVED_NET connected).
        c_stale_board = make_live_controller("stale_board")
        live.add_unsaved_track("UNSAVED_NET", 10.0, 24.0, 10.0, 27.0, 0.25)
        res_sb = c_stale_board.apply()
        self.assertFalse(res_sb["applied"])
        self.assertTrue(res_sb["stale"])
        self.assertIn("live board was edited", res_sb["message"])
        self.assertEqual(live.commits, [])

        # 3. Editing .kicad_dru after preview invalidates Apply.
        c_stale_dru = make_live_controller("stale_dru")
        with open(dru, "w", encoding="utf-8") as f:
            f.write('(version 1)\n(rule "tight" (constraint clearance (min 0.35mm)))\n')
        res_sd = c_stale_dru.apply()
        self.assertFalse(res_sd["applied"])
        self.assertTrue(res_sd["stale"])
        self.assertIn(".kicad_dru", res_sd["message"])
        self.assertEqual(live.commits, [])

        # 4. Clean Apply commits exact reviewed copper in ONE undo step, and ONE Undo restores original copper!
        pre_apply_copper = live.copper_signature()
        c_apply = make_live_controller("apply")
        res_ok = c_apply.apply()
        self.assertTrue(res_ok["applied"], res_ok)
        self.assertEqual(res_ok["created"], 4)
        self.assertEqual(res_ok["removed"], 0)
        self.assertEqual(len(live.commits), 1)
        self.assertEqual(len(live.copper_signature()), len(pre_apply_copper) + 4)

        # Verify applied board via fresh KiCad DRC + connectivity!
        applied_check = os.path.join(self.d, "applied_check.kicad_pcb")
        live.save_copy(applied_check)
        applied_snap = cs.extract_kicad_board_snapshot(applied_check, refill=True)
        self.assertEqual(applied_snap["kicad_unconnected"], 0)
        applied_drc = rp._run_kicad_drc(applied_check, os.path.join(self.d, "applied.drc.json"),
                                        refill=True, kicad_cli=KICAD_CLI)
        self.assertEqual([v for v in applied_drc["violations"] if v.get("severity", "error") == "error"], [])

        # ONE Undo restores the exact pre-Apply copper (including unsaved edits!), disk untouched!
        live.undo()
        self.assertEqual(live.copper_signature(), pre_apply_copper)
        with open(src, "rb") as f:
            self.assertEqual(f.read(), orig_disk_bytes)

    def test_apply_changes_to_pcbnew_board_error_branches(self):
        body = "\n".join([
            _kicad_pad_fp("R1", 10, 10, 1, "SIG", "401"),
            _kicad_segment(10, 10, 20, 10, 1, "0401", width=0.25),
            '\t(via (at 15 15) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) '
            '(uuid "a0000004-0000-4000-8000-000000000001"))',
            '\t(via (at 15 15) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1) '
            '(uuid "a0000004-0000-4000-8000-000000000002"))',
        ])
        src = os.path.join(self.d, "errs.kicad_pcb")
        with open(src, "w", encoding="utf-8") as f:
            f.write(_kicad_board_shell(["", "SIG"], body))
        board = pcbnew.LoadBoard(src)
        bad_changes = {
            "add": [
                make_track("NO_NET", "F.Cu", 1.0, 1.0, 2.0, 1.0),
                make_track("SIG", "In9.Cu", 1.0, 1.0, 2.0, 1.0),
                {"kind": "via", "net": "SIG", "pos": [5_000_000, 5_000_000], "padstack": "V", "diameter": None, "drill": None},
            ],
            "remove": [
                make_track("SIG", "F.Cu", 40.0, 40.0, 41.0, 40.0),
                {"kind": "via", "net": "SIG", "pos": [15_000_000, 15_000_000], "diameter": None, "drill": None},
            ],
        }
        added, removed, errs = rp.apply_changes_to_pcbnew_board(pcbnew, board, bad_changes)
        self.assertEqual((added, removed), (0, 0))
        self.assertEqual(len(errs), 5)

        # Clean removal of a specific via size succeeds!
        ok_rem = {"add": [], "remove": [make_via("SIG", 15.0, 15.0, 0.8, 0.4)]}
        added2, removed2, errs2 = rp.apply_changes_to_pcbnew_board(pcbnew, board, ok_rem)
        self.assertEqual((added2, removed2, errs2), (0, 1, []))

    def test_zone_removal_requires_one_match_with_the_same_rules(self):
        src = Path(self.d, "zones.kicad_pcb")
        src.write_text(_kicad_board_shell(["", "GND"], ""), encoding="utf-8")
        zone = _kicad_zone(1, "GND", [(1, 1), (5, 1), (5, 5)], "0001", clearance=0)
        zone = zone.replace("(connect_pads ", "(connect_pads thru_hole_only ")
        item, = hr_kicad.extract_native_zones(_kicad_board_shell(["", "GND"], zone))
        self.assertEqual(item["net"], "GND")
        self.assertEqual(item["clearance"], 0)
        self.assertEqual(item["pad_connection"], "thru_hole_only")

        # Rule areas are excluded even with identical net, layers, outline, and rules.
        rule_area_zone = zone.replace(
            "(polygon ",
            "(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) "
            "(copperpour not_allowed) (footprints allowed)) (polygon ",
        )
        ra_src = Path(self.d, "rule_area.kicad_pcb")
        ra_src.write_text(_kicad_board_shell(["", "GND"], rule_area_zone), encoding="utf-8")
        ra_board = pcbnew.LoadBoard(str(ra_src))
        self.assertEqual(
            rp.apply_changes_to_pcbnew_board(pcbnew, ra_board, {"remove": [item]}),
            (0, 0, ["expected one matching zone for GND"]),
        )
        self.assertEqual(len(ra_board.Zones()), 1)
        self.assertEqual(rp.apply_changes_to_pcbnew_board(pcbnew, ra_board, {"add": [item]}), (1, 0, []))
        self.assertEqual(len(ra_board.Zones()), 2)
        self.assertEqual(rp.apply_changes_to_pcbnew_board(pcbnew, ra_board, {"remove": [item]}), (0, 1, []))
        self.assertEqual(len(ra_board.Zones()), 1)
        self.assertTrue(ra_board.Zones()[0].GetIsRuleArea())

        # Coincident identical zones are rejected as ambiguous without mutating the board.
        dup_board = pcbnew.LoadBoard(str(src))
        self.assertEqual(rp.apply_changes_to_pcbnew_board(pcbnew, dup_board, {"add": [item, item]}), (2, 0, []))
        self.assertEqual(
            rp.apply_changes_to_pcbnew_board(pcbnew, dup_board, {"remove": [item]}),
            (0, 0, ["expected one matching zone for GND"]),
        )
        self.assertEqual(len(dup_board.Zones()), 2)

        for key, value in (("priority", 1), ("clearance", 100000),
                           ("min_thickness", 200000), ("pad_connection", "thermal"), ("name", "GND_B")):
            with self.subTest(rule=key):
                board = pcbnew.LoadBoard(str(src))

                def change(**changes):
                    return rp.apply_changes_to_pcbnew_board(pcbnew, board, changes)

                other = dict(item, **{key: value})
                self.assertEqual(change(add=[other]), (1, 0, []))
                other_id = board.Zones()[0].m_Uuid.AsString()
                for invalid in ("invalid", None):
                    self.assertEqual(
                        change(add=[dict(item, pad_connection=invalid)], remove=[other]),
                        (0, 0, ["invalid zone pad connection for GND"]),
                    )
                    self.assertEqual(
                        change(remove=[dict(item, pad_connection=invalid)]),
                        (0, 0, ["invalid zone pad connection for GND"]),
                    )
                    self.assertEqual([z.m_Uuid.AsString() for z in board.Zones()], [other_id])
                refused = (0, 0, ["expected one matching zone for GND"])
                self.assertEqual(change(remove=[item]), refused)
                self.assertEqual(change(add=[item]), (1, 0, []))
                zones = board.Zones()
                self.assertEqual(len(zones), 2)
                added = next(z for z in zones if z.m_Uuid.AsString() != other_id)
                self.assertEqual(added.GetPadConnection(), pcbnew.ZONE_CONNECTION_THT_THERMAL)
                self.assertEqual(added.GetLocalClearance(), 0)
                partial = dict(item)
                del partial[key]
                self.assertEqual(change(remove=[partial]), refused)
                self.assertEqual(len(board.Zones()), 2)
                self.assertEqual(change(remove=[item]), (0, 1, []))
                self.assertEqual([z.m_Uuid.AsString() for z in board.Zones()], [other_id])

    def test_native_zone_and_track_on_comparison_copy(self):
        old = _kicad_zone(1, "GND", [(1, 1), (5, 1), (5, 5)], "0001")
        new = _kicad_zone(1, "GND", [(2, 2), (8, 2), (8, 8)], "0002")
        src = Path(self.d, "zone_track.kicad_pcb")
        src.write_text(_kicad_board_shell(["", "GND"], old), encoding="utf-8")
        board = pcbnew.LoadBoard(str(src))
        old_item, = hr_kicad.extract_native_zones(_kicad_board_shell(["", "GND"], old))
        new_item, = hr_kicad.extract_native_zones(_kicad_board_shell(["", "GND"], new))
        changes = {
            "add": [new_item, make_track("GND", "F.Cu", 1, 1, 5, 1)],
            "remove": [old_item],
        }

        # Invalid zone layers/outline and invalid removal refuse with 0 mutations.
        bad = {
            "add": [dict(new_item, layers=["In9.Cu"])],
            "remove": [dict(old_item, priority=9)],
        }
        added, removed, errors = rp.apply_changes_to_pcbnew_board(pcbnew, board, bad)
        self.assertEqual((added, removed, len(errors)), (0, 0, 2))
        self.assertEqual(len(board.Zones()), 1)
        self.assertEqual(len(board.GetTracks()), 0)

        # Missing layers or short outline on removal also refuse cleanly with 0 mutations.
        no_layers = dict(old_item)
        del no_layers["layers"]
        self.assertEqual(
            rp.apply_changes_to_pcbnew_board(pcbnew, board, {"remove": [no_layers]}),
            (0, 0, ["invalid zone layers for GND"]),
        )
        self.assertEqual(
            rp.apply_changes_to_pcbnew_board(pcbnew, board, {"remove": [dict(old_item, outline=[[1, 1]])]}),
            (0, 0, ["invalid zone outline for GND"]),
        )
        self.assertEqual(len(board.Zones()), 1)

        # The same copy accepts the exact zone and track after refusal, and cleanly removes the added zone.
        self.assertEqual(rp.apply_changes_to_pcbnew_board(pcbnew, board, changes), (2, 1, []))
        self.assertEqual(len(board.Zones()), 1)
        self.assertEqual(len(board.GetTracks()), 1)
        self.assertEqual(
            rp.apply_changes_to_pcbnew_board(pcbnew, board, {"remove": changes["add"][:1]}),
            (0, 1, []),
        )
        self.assertEqual(len(board.Zones()), 0)

    @unittest.skipUnless(REQUIRE_LIVE or (HAVE_KIPY and shutil.which("Xvfb") and shutil.which("pcbnew")),
                         "The editor check needs Xvfb, pcbnew and kipy")
    def test_editor_preview_cancel_discard_apply_and_undo(self):
        from ipc_headless_check import Editor

        src = os.path.join(self.d, "editor.kicad_pcb")
        body = "\n".join([
            _kicad_pad_fp("R1", 10, 10, 1, "SIG", "501"),
            _kicad_pad_fp("R2", 25, 10, 1, "SIG", "502"),
            _kicad_segment(10, 10, 15, 10, 1, "0001"),
        ])
        with open(src, "w", encoding="utf-8") as f:
            f.write(_kicad_board_shell(["", "SIG"], body))
        _write_project_pro(src)
        editor = Editor(src, self.d)
        self.addCleanup(editor.stop)
        editor.start()
        live = hr_kicad.LiveBoard(editor.kicad)
        original = editor.copper()
        self.assertIn("SIG", original)
        # This edit must stay directly below the one approved commit.
        editor.strip()
        self.assertEqual(editor.copper(), {})
        changes = {"add": [make_track("SIG", "F.Cu", 10, 10, 25, 10)], "remove": []}

        def request():
            folder = tempfile.mkdtemp(dir=self.d)
            path = os.path.join(folder, "editor.kicad_pcb")
            live.save_copy(path)
            state = rp.begin_preview(live, inputs=lambda: rp.preview_inputs(settings={}),
                                     original_path=src, copy_path=path)
            art = rp.prepare_kicad_preview_artifacts(path, folder, changes=changes, kicad_cli=KICAD_CLI)
            preview = rp.build_route_preview(
                "editor", "route_unrouted", art["before_snapshot"], art["after_snapshot"],
                before_drc=art["before_drc"], after_drc=art["after_drc"],
                verification_errors=art["verification_errors"], zones_refilled=art["zones_refilled"],
                reviewed_changes=changes, board_revision=state["board_revision"])
            ctrl = rp.RoutePreviewController(preview, live=live, action="route_unrouted",
                                             initial_state=state, reviewed_changes=changes,
                                             original_path=src, workdir=folder)
            ready = ctrl.check_apply_readiness()
            self.assertTrue(ready["can_apply"], ready)
            return ctrl

        cancelled = request()
        rp.cancel_preview(live, cancelled.initial_state)
        self.assertTrue(cancelled.apply()["stale"])
        discarded = request()
        discarded.discard()
        self.assertFalse(discarded.apply()["applied"])
        late = request()
        approved = request()
        self.assertTrue(late.apply()["stale"])
        self.assertEqual(editor.copper(), {})
        result = approved.apply()
        self.assertTrue(result["applied"], result)
        self.assertFalse(approved.apply()["applied"])
        self.assertEqual(editor.copper(), {"SIG": [("track", "F.Cu", 10000000, 10000000,
                                                     25000000, 10000000, 250000)]})
        editor.undo()
        self.assertEqual(editor.copper(), {})
        editor.undo()
        self.assertEqual(editor.copper(), original)

    def test_live_separate_process_preview_and_apply_isolation(self):
        body = "\n".join([
            _kicad_pad_fp("R1", 10, 10, 1, "SIG_A", "501"),
            _kicad_pad_fp("R2", 25, 10, 1, "SIG_A", "502"),
            _kicad_pad_fp("R3", 10, 22, 2, "SIG_B", "503"),
            _kicad_pad_fp("R4", 25, 22, 2, "SIG_B", "504"),
        ])
        src = os.path.join(self.d, "iso_live.kicad_pcb")
        with open(src, "w", encoding="utf-8") as f:
            f.write(_kicad_board_shell(["", "SIG_A", "SIG_B"], body))
        _write_project_pro(src, clearance_mm=0.2, min_track_width_mm=0.2)
        with open(src, "rb") as f:
            orig_disk_bytes = f.read()

        shared_work = os.path.join(self.d, "shared_live_work")
        os.makedirs(shared_work)
        changes_a = {"add": [make_track("SIG_A", "F.Cu", 10.0, 10.0, 25.0, 10.0, 0.25)], "remove": [], "kept": 0, "skipped": []}
        changes_b = {"add": [make_track("SIG_B", "F.Cu", 10.0, 22.0, 25.0, 22.0, 0.25)], "remove": [], "kept": 0, "skipped": []}

        worker = os.path.join(self.d, "live_iso_worker.py")
        with open(worker, "w", encoding="utf-8") as f:
            f.write(
                "import json, os, sys, tempfile\n"
                "root, src, shared_work, kicad_cli = sys.argv[1:5]\n"
                "changes = json.loads(sys.argv[5])\n"
                "sys.path.insert(0, os.path.join(root, 'kicad_plugin', 'hyperroute_ipc'))\n"
                "sys.path.insert(0, os.path.join(root, 'tools'))\n"
                "sys.path.insert(0, os.path.join(root, 'tests', 'python'))\n"
                "import hr_core, route_preview as rp, test_route_preview as trp\n"
                "live = trp.PcbnewLiveBoardAdapter(src)\n"
                "pdir = tempfile.mkdtemp(prefix='preview-', dir=shared_work)\n"
                "copy_path = os.path.join(pdir, 'iso_live.kicad_pcb')\n"
                "before_fp = live.fingerprint()\n"
                "live.save_copy(copy_path)\n"
                "state = rp.begin_preview(live, original_path=src, copy_path=copy_path, board_fingerprint=before_fp,\n"
                "                         inputs=lambda: rp.preview_inputs(settings={'threads': 1}))\n"
                "hr_core.bring_rules(src, copy_path)\n"
                "art = rp.prepare_preview_via_bridge(copy_path, changes, pdir, sys.executable, kicad_cli=kicad_cli)\n"
                "prev = rp.build_route_preview('iso_live', 'route_unrouted', art['before_snapshot'], art['after_snapshot'],\n"
                "                              before_drc=art['before_drc'], after_drc=art['after_drc'],\n"
                "                              reviewed_changes=changes, board_revision=state['board_revision'],\n"
                "                              zones_refilled=art['zones_refilled'])\n"
                "print(json.dumps({'pdir': pdir, 'owner': state['owner'], 'generation': state['generation'],\n"
                "                  'board_revision': state['board_revision'], 'changes_digest': prev['changes_digest'],\n"
                "                  'verification_errors': art['verification_errors'], 'new_drc': prev['drc']['counts']['new'],\n"
                "                  'can_apply_static': prev['can_apply_static']}))\n"
            )

        procs = [
            subprocess.Popen(
                [sys.executable, worker, ROOT, src, shared_work, KICAD_CLI, json.dumps(ch)],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            )
            for ch in (changes_a, changes_b)
        ]
        res = []
        for p in procs:
            out, err = p.communicate(timeout=180)
            self.assertEqual(p.returncode, 0, err)
            res.append(json.loads(out.strip().splitlines()[-1]))

        self.assertNotEqual(res[0]["pdir"], res[1]["pdir"])
        self.assertNotEqual(res[0]["owner"], res[1]["owner"])
        self.assertNotEqual(res[0]["board_revision"], res[1]["board_revision"])
        self.assertNotEqual(res[0]["changes_digest"], res[1]["changes_digest"])
        for r in res:
            self.assertEqual(r["generation"], 1)
            self.assertEqual(r["verification_errors"], [])
            self.assertEqual(r["new_drc"], 0)
            self.assertTrue(r["can_apply_static"])
            self.assertTrue(os.path.isfile(os.path.join(r["pdir"], "artifacts.json")))
            self.assertTrue(os.path.isfile(os.path.join(r["pdir"], "changes.json")))

        # Only one adapter can apply a result to this revision of the board.
        live_a = PcbnewLiveBoardAdapter(src)
        live_b = PcbnewLiveBoardAdapter(src)
        live_b.board = live_a.board
        live_b.undo_stack = live_a.undo_stack
        live_b.commits = live_a.commits
        pre_copper = live_a.copper_signature()

        def build_ctrl(live, ch, tag):
            pdir = os.path.join(shared_work, "live_" + tag)
            os.makedirs(pdir, exist_ok=True)
            copy_p = os.path.join(pdir, "iso_live.kicad_pcb")
            fp = live.fingerprint()
            live.save_copy(copy_p)
            st = rp.begin_preview(live, original_path=src, copy_path=copy_p, board_fingerprint=fp,
                                  inputs=lambda: rp.preview_inputs(settings={"threads": 1}))
            hr_core.bring_rules(src, copy_p)
            art = rp.prepare_preview_via_bridge(copy_p, ch, pdir, sys.executable, kicad_cli=KICAD_CLI)
            prev = rp.build_route_preview("iso_live", "route_unrouted", art["before_snapshot"], art["after_snapshot"],
                                          before_drc=art["before_drc"], after_drc=art["after_drc"],
                                          reviewed_changes=ch, board_revision=st["board_revision"],
                                          zones_refilled=art["zones_refilled"])
            return rp.RoutePreviewController(prev, live=live, action="route_unrouted", initial_state=st,
                                             reviewed_changes=ch, original_path=src, workdir=pdir), st, prev

        ctrl_a, st_a, prev_a = build_ctrl(live_a, changes_a, "a")
        ctrl_b, st_b, prev_b = build_ctrl(live_b, changes_b, "b")
        self.assertNotEqual(st_a["board_revision"], st_b["board_revision"])

        rp.cancel_preview(live_a, st_b)
        cross = rp.RoutePreviewController(prev_b, live=live_a, action="route_unrouted", initial_state=st_b,
                                          reviewed_changes=changes_b, original_path=src, workdir=ctrl_b.workdir)
        self.assertTrue(cross.apply()["stale"])

        ok_a = ctrl_a.apply()
        self.assertTrue(ok_a["applied"], ok_a)
        self.assertEqual(len(live_a.commits), 1)
        copper_after_a = live_a.copper_signature()
        self.assertEqual(len(copper_after_a), len(pre_copper) + 1)

        stale_b = ctrl_b.apply()
        self.assertFalse(stale_b["applied"])
        self.assertTrue(stale_b["stale"])
        self.assertEqual(live_a.copper_signature(), copper_after_a)
        self.assertEqual(len(live_a.commits), 1)

        live_a.undo()
        self.assertEqual(live_a.copper_signature(), pre_copper)
        with open(src, "rb") as f:
            self.assertEqual(f.read(), orig_disk_bytes)


# ---------------------------------------------------------------------------
# 7. Real kicad-python (kipy) protobuf adapter integration (runs in CI)
# ---------------------------------------------------------------------------

@unittest.skipUnless(HAVE_KIPY or REQUIRE_LIVE, "kicad-python is not installed")
class LiveKipyAdapterPreviewTest(unittest.TestCase):
    def test_kipy_live_board_single_commit_and_stale_detection(self):
        from google.protobuf.any_pb2 import Any
        from kipy.board_types import Net
        from kipy.proto.board import board_types_pb2 as bt
        from kipy.proto.common.commands import editor_commands_pb2 as ec
        from kipy.proto.common.types import DocumentSpecifier

        def pack(msg):
            a = Any()
            a.Pack(msg)
            return a

        track_pb = bt.Track()
        track_pb.id.value = "t-existing"
        track_pb.start.x_nm, track_pb.end.x_nm = 1000, 2000
        others = [track_pb]
        log = []

        class Client:
            def send(self, command, response):
                r = response()
                if isinstance(command, ec.GetItems) and len(command.types) > 1:
                    r.items.extend(pack(m) for m in others)
                return r

        class Board:
            name = "kipy_demo.kicad_pcb"
            client = Client()
            document = DocumentSpecifier()
            def get_project(self): return types.SimpleNamespace(path="")
            def save_as(self, path, overwrite, include_project): log.append(("save_as", path))
            def get_enabled_layers(self): return [bt.BL_F_Cu, bt.BL_B_Cu]
            def get_layer_name(self, layer): return {bt.BL_F_Cu: "F.Cu", bt.BL_B_Cu: "B.Cu"}[layer]
            def get_nets(self):
                n = Net()
                n.name = "SIG"
                return [n]
            def get_tracks(self): return []
            def get_vias(self): return []
            def begin_commit(self):
                log.append(("begin",))
                return "c1"
            def remove_items(self, items): log.append(("remove", len(items)))
            def create_items(self, items): log.append(("create", len(items)))
            def push_commit(self, commit, msg): log.append(("push", commit, msg))
            def drop_commit(self, commit): log.append(("drop", commit))

        live = hr_kicad.LiveBoard(types.SimpleNamespace(get_board=lambda: Board()))
        init = rp.capture_board_state(live)
        t_add = make_track("SIG", "F.Cu", 5.0, 5.0, 15.0, 5.0)
        pads = [make_pad("p1", "R1", "1", 5.0, 5.0, "SIG"), make_pad("p2", "R2", "1", 15.0, 5.0, "SIG")]
        changes = {"add": [t_add], "remove": [], "kept": 0, "skipped": []}
        prev = rp.build_route_preview(
            "kipy_demo", "route_unrouted",
            {"pads": pads, "pad_groups_by_net": {"SIG": [["p1"], ["p2"]]}, "copper_items": []},
            {"pads": pads, "pad_groups_by_net": {"SIG": [["p1", "p2"]]}, "copper_items": [t_add]},
            before_drc=make_drc_report(), after_drc=make_drc_report(), reviewed_changes=changes,
        )

        # 1. Clean Apply commits in ONE kipy begin/create/push sequence
        ctrl = rp.RoutePreviewController(prev, live=live, action="route_unrouted", action_label="Route unrouted",
                                         initial_state=init, reviewed_changes=changes)
        res = ctrl.apply()
        self.assertTrue(res["applied"])
        self.assertEqual(log, [("begin",), ("create", 1), ("push", "c1", "HyperRoute: Route unrouted")])

        # 2. Mutating a protobuf track invalidates Apply via LiveBoard.fingerprint()
        ctrl2 = rp.RoutePreviewController(prev, live=live, action="route_unrouted", action_label="Route unrouted",
                                          initial_state=init, reviewed_changes=changes)
        track_pb.end.x_nm = 9000
        res2 = ctrl2.apply()
        self.assertFalse(res2["applied"])
        self.assertTrue(res2["stale"])


class Item1061DisplayFilterAndApplyGateTest(unittest.TestCase):
    """Item 1061: Display filters stay strictly separate from Apply permission and physical DRC gate."""

    def _build_controller(self, before_drc, after_drc, *, copper=()):
        pads = [
            make_pad("p1", "R1", "1", 5.0, 5.0, "SIG"),
            make_pad("p2", "R2", "1", 15.0, 5.0, "SIG"),
        ]
        t_add = make_track("SIG", "F.Cu", 5.0, 5.0, 15.0, 5.0)
        changes = {"add": [t_add], "remove": [], "kept": len(copper), "skipped": []}
        prev = rp.build_route_preview(
            "filter_board",
            "route_unrouted",
            {"pads": pads, "pad_groups_by_net": {"SIG": [["p1"], ["p2"]]}, "copper_items": list(copper)},
            {"pads": pads, "pad_groups_by_net": {"SIG": [["p1", "p2"]]}, "copper_items": list(copper) + [t_add]},
            before_drc=before_drc,
            after_drc=after_drc,
            reviewed_changes=changes,
        )
        live = StatefulMockLive(copper=list(copper))
        ctrl = rp.RoutePreviewController(
            prev,
            live=live,
            action="route_unrouted",
            action_label="Route unrouted",
            initial_state=rp.capture_board_state(live),
            reviewed_changes=changes,
        )
        return ctrl, live, t_add

    def test_hiding_warnings_in_display_filter_and_wx_ui_still_refuses_apply_and_keeps_board_unchanged(self):
        orig = make_track("KEEP", "F.Cu", 1.0, 1.0, 2.0, 1.0)
        new_warning = make_drc_viol(
            "track_dangling",
            "Track has unconnected end",
            [make_drc_item("Track [SIG] on F.Cu", "u-warn-1", 12.0, 5.0)],
            severity="warning",
        )
        ex_warning = make_drc_viol(
            "silk_overlap",
            "Silkscreen overlap",
            [make_drc_item("Ref R1", "u-ex-warn", 3.0, 3.0)],
            severity="warning",
        )
        ctrl, live, _ = self._build_controller(
            make_drc_report([ex_warning]),
            make_drc_report([ex_warning, new_warning]),
            copper=[orig],
        )
        before_fp = live.fingerprint()
        before_copper = copy.deepcopy(live.copper)

        # Default display shows the new warning and blocks Apply.
        self.assertEqual(len(ctrl.visible_drc_findings("new")), 1)
        self.assertEqual(ctrl.preview["drc"]["counts"]["new"], 1)
        self.assertEqual(ctrl.preview["drc"]["counts"]["new_warnings"], 1)
        self.assertEqual(ctrl.preview["drc"]["counts"]["new_errors"], 0)
        self.assertFalse(ctrl.check_apply_readiness()["can_apply"])

        # Hide DRC warnings via display filter -> UI lists and SVG hide warnings,
        # YET Apply is STILL refused and the board remains 100% unchanged!
        ctrl.set_drc_display_filter(show_warnings=False)
        self.assertEqual(ctrl.visible_drc_findings("new"), [])
        self.assertEqual(ctrl.visible_drc_findings("existing"), [])
        self.assertEqual(ctrl.canvas_scene()["drc_markers"], [])
        self.assertNotIn('class="drc-new', ctrl.render_svg())
        ready = ctrl.check_apply_readiness()
        self.assertFalse(ready["can_apply"])
        self.assertTrue(any("1 new DRC violation" in r for r in ready["reasons"]))
        res = ctrl.apply()
        self.assertFalse(res["applied"])
        self.assertEqual(live.copper, before_copper)
        self.assertEqual(live.commits, [])
        self.assertEqual(live.undo_stack, [])
        self.assertEqual(live.fingerprint(), before_fp)

        # Exercise WxUi.preview toggling the warning display checkbox OFF and clicking Apply!
        ctrl_ui, live_ui, _ = self._build_controller(
            make_drc_report([ex_warning]),
            make_drc_report([ex_warning, new_warning]),
            copper=[orig],
        )
        ui_fp = live_ui.fingerprint()

        def hide_warnings_and_try_apply(wx):
            cb = wx.widgets["checkboxes"]["Show DRC warnings (display filter only)"]
            self.assertTrue(cb.GetValue())
            self.assertEqual(len(wx.widgets["lists"][2].rows), 1)
            cb.SetValue(False)
            cb.handler(None)
            # Warning hidden in the UI list, yet clicking Apply MUST still be refused!
            self.assertEqual(len(wx.widgets["lists"][2].rows), 0)
            wx.widgets["buttons"]["Apply"].handler(None)
            wx.widgets["buttons"]["Discard"].handler(None)

        wx_obj = FakeWxPreview(hide_warnings_and_try_apply)
        status = hr_ui.WxUi(wx_obj).preview(ctrl_ui)
        self.assertEqual(status, "discarded")
        self.assertEqual(live_ui.copper, [orig])
        self.assertEqual(live_ui.commits, [])
        self.assertEqual(live_ui.undo_stack, [])
        self.assertEqual(live_ui.fingerprint(), ui_fp)
        self.assertTrue(any(e[0] == "message" and "new DRC violation" in e[1] for e in wx_obj.log))

        # Selecting a visible error when a warning precedes it maps to the exact error (not the hidden warning).
        new_error = make_drc_viol(
            "track_width",
            "Track too narrow",
            [make_drc_item("Track [SIG] on F.Cu", "u-err-1", 14.0, 5.0)],
            severity="error",
        )
        ctrl_mix, live_mix, _ = self._build_controller(
            make_drc_report(),
            make_drc_report([new_warning, new_error]),
            copper=[orig],
        )

        def select_visible_error_after_hiding_warnings(wx):
            cb = wx.widgets["checkboxes"]["Show DRC warnings (display filter only)"]
            cb.SetValue(False)
            cb.handler(None)
            self.assertEqual(len(wx.widgets["lists"][2].rows), 1)
            wx.widgets["lists"][2].handler(types.SimpleNamespace(GetIndex=lambda: 0))
            self.assertEqual(ctrl_mix.highlighted_drc["type"], "track_width")
            wx.widgets["buttons"]["Apply"].handler(None)
            wx.widgets["buttons"]["Discard"].handler(None)

        hr_ui.WxUi(FakeWxPreview(select_visible_error_after_hiding_warnings)).preview(ctrl_mix)
        self.assertEqual(live_mix.commits, [])

        # MultiCandidatePreviewController display filter also never unlocks Apply.
        multi = rp.MultiCandidatePreviewController([{"label": "warn-cand", "controller": ctrl}])
        multi.set_drc_display_filter(show_warnings=False)
        self.assertEqual(multi.visible_drc_findings("new"), [])
        self.assertFalse(multi.apply()["applied"])
        self.assertEqual(live.commits, [])

    def test_incomplete_or_capped_drc_refuses_apply_and_clean_control_applies(self):
        orig = make_track("KEEP", "F.Cu", 1.0, 1.0, 2.0, 1.0)
        v_clr = lambda i: make_drc_viol("clearance", f"c{i}", [make_drc_item("Track [SIG]", f"c{i}", float(i), 1.0)])
        v_tw = lambda i: make_drc_viol("track_width", f"w{i}", [make_drc_item("Track [SIG]", f"w{i}", float(i), 2.0)])
        v_open = make_drc_viol("unconnected_items", "open", [make_drc_item("Pad 1 [SIG]", "o1", 1.0, 1.0)])

        # Every incomplete or capped DRC case MUST block Apply and leave the board untouched.
        blocked_cases = {
            "missing_severities_in": (make_drc_report(severities=None), make_drc_report()),
            "missing_severities_out": (make_drc_report(), make_drc_report(severities=None)),
            "error_only_out": (make_drc_report(), make_drc_report(severities=["error"])),
            "null_report_in": (None, make_drc_report()),
            "null_report_out": (make_drc_report(), None),
            "capped_clearance_out": (make_drc_report(), make_drc_report([v_clr(i) for i in range(499)])),
            "capped_general_in": (make_drc_report([v_tw(i) for i in range(199)]), make_drc_report()),
            "capped_opens_in": (make_drc_report(unconnected_items=[v_open] * 499), make_drc_report()),
            "capped_opens_out": (make_drc_report(), make_drc_report(unconnected_items=[v_open] * 499)),
        }
        for name, (before_drc, after_drc) in blocked_cases.items():
            with self.subTest(case=name):
                ctrl, live, _ = self._build_controller(before_drc, after_drc, copper=[orig])
                fp = live.fingerprint()
                self.assertEqual(ctrl.preview["drc"]["verdict"], "unknown")
                self.assertFalse(ctrl.preview["drc"]["complete"])
                self.assertFalse(ctrl.preview["can_apply_static"])
                self.assertIsNone(ctrl.preview["drc"]["counts"]["new"])
                res = ctrl.apply()
                self.assertFalse(res["applied"])
                self.assertEqual(live.copper, [orig])
                self.assertEqual(live.commits, [])
                self.assertEqual(live.fingerprint(), fp)

        # Clean control (complete KiCad 10.0.9 evidence, one below every cap, pre-existing warning ok) CAN apply!
        pre_warn = make_drc_viol("silk_overlap", "preexisting", [make_drc_item("R1", "u-pre", 1.0, 2.0)], severity="warning")
        ctrl_ok, live_ok, t_add = self._build_controller(
            make_drc_report([pre_warn], unconnected_items=[v_open] * 498),
            make_drc_report([pre_warn], unconnected_items=[]),
            copper=[orig],
        )
        self.assertEqual(ctrl_ok.preview["drc"]["verdict"], "clean")
        self.assertTrue(ctrl_ok.preview["drc"]["complete"])
        self.assertTrue(ctrl_ok.check_apply_readiness()["can_apply"])
        applied = ctrl_ok.apply()
        self.assertTrue(applied["applied"], applied)
        self.assertEqual(live_ok.copper, [orig, t_add])
        self.assertEqual(len(live_ok.commits), 1)
        # Single Undo restores original copper verbatim.
        live_ok.undo()
        self.assertEqual(live_ok.copper, [orig])


if __name__ == "__main__":
    unittest.main()
