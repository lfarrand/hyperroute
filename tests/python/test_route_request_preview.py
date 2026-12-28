# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline route request tests for pytest and CTest."""
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from uuid import UUID

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import route_request_preview as request  # noqa: E402


def uid(i):
    return str(UUID(int=i, version=4))


def board_text(extra=""):
    parts = ['(kicad_pcb (version 20260206) (generator "pcbnew")',
             '(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))',
             '(gr_rect (start 0 0) (end 20 20) (stroke (width 0.1) (type solid)) '
             '(fill no) (layer "Edge.Cuts"))']
    for i, (x, y, net) in enumerate([(3, 3, "/a/CLK"), (10, 3, "/a/CLK"), (17, 3, "/a/CLK"),
                                     (3, 9, "/b/CLK"), (17, 9, "/b/CLK")], 1):
        parts.append(f'(footprint "Lib:J" (layer "F.Cu") (at {x} {y}) '
                     f'(property "Reference" "J{i}" (at 0 0) (layer "F.SilkS")) '
                     f'(pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.5) '
                     f'(layers "*.Cu") (net "{net}") (uuid "{uid(i)}")))')
    return "\n".join(parts + [extra, ")"]) + "\n"


def opens(*pairs):
    return [{"items": [{"uuid": uid(i)} for i in pair]} for pair in pairs]


def session(net="/b/CLK", end=170000):
    return (f'(session job (routes (resolution um 10) (network_out (net "{net}" '
            f'(wire (path F.Cu 2500 30000 -90000 {end} -90000))))))')


class RequestTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "board.kicad_pcb"
        self.path.write_bytes(board_text().encode())
        self.project = self.path.with_suffix(".kicad_pro")
        self.project.write_bytes(b'{"board":{"design_settings":{"rules":{"min_clearance":0.2}}}}')
        self.revision = request.Revision.read(self.path)
        # Trace DNS, sockets and process starts even on rejected inputs.
        for module, name in [(socket, "getaddrinfo"), (socket, "gethostbyname"), (socket, "socket"),
                             (subprocess, "Popen"), (os, "system")]:
            guard = patch.object(module, name, side_effect=AssertionError(name))
            mock = guard.start()
            self.addCleanup(guard.stop)
            self.addCleanup(mock.assert_not_called)
        self.report = opens((1, 2), (2, 3), (4, 5))
        self.job = request.RouteRequests(self.revision, self.report)
        self.reply = {"revision": self.job.digest, "connections": [2]}

    def assert_candidates(self, answer, reason):
        self.assertIsInstance(answer, request.Clarification)
        self.assertEqual(answer.reason, reason)
        self.assertTrue(answer.prompt)
        self.assertEqual([(e.pad_a.ref, e.pad_b.ref, e.net) for e in answer.candidates],
                         [("J1", "J2", "/a/CLK"), ("J2", "J3", "/a/CLK"), ("J4", "J5", "/b/CLK")])
        with self.assertRaises(ValueError):
            self.job.confirm(answer, confirmed=True)

    def test_count_is_neither_a_net_count_nor_an_order(self):
        for count in (1, 2, 3, 4):
            self.assert_candidates(self.job.last(f"Route the last {count} connections"), "count")
        with self.assertRaises(ValueError):
            self.job.last("Route the last 3 connections; write board")
        self.assertEqual(self.job.resolve(count=1, nets=["/b/CLK"]),
                         self.job.resolve(endpoints=[self.job.connections[2]]))
        reply = dict(self.reply, connections=[0, 1, 2])
        self.assert_candidates(self.job.model_reply(reply, enabled=True, count=3), "count")

    def test_ambiguous_leaf_name_shows_every_match(self):
        self.assert_candidates(self.job.resolve(nets=["CLK"]), "ambiguous")
        with self.assertRaisesRegex(ValueError, "No open net"):
            self.job.resolve(nets=["/a/CLK", "MISSING"])

    def test_copper_contact_changes_exact_open_groups(self):
        track = (f'(segment (start 3 3) (end 10 3) (width 0.25) (layer "F.Cu") '
                 f'(net "/a/CLK") (uuid "{uid(6)}"))')
        self.path.write_bytes(board_text(track).encode())
        rev = request.Revision.read(self.path)
        with self.assertRaisesRegex(ValueError, "separate"):
            request.RouteRequests(rev, self.report)
        job = request.RouteRequests(rev, self.report[1:])
        self.assertEqual(job.last("Route the last 2 connections"),
                         job.resolve(nets=["/b/CLK", "/a/CLK"]))
        self.assertEqual(job.connections[0].pad_a, request.Pad("J2", "1", uid(2)))
        with self.assertRaisesRegex(ValueError, "identify"):
            request.RouteRequests(rev, opens((6, 3), (4, 5)))

    def test_reject_incomplete_unknown_closed_cross_net_and_duplicate_edges(self):
        for report in [[], opens((1, 9)), opens((1, 1)), opens((1, 4)), opens((1,)),
                       opens((1, 2), (2, 1), (4, 5))]:
            with self.subTest(report=report), self.assertRaises(ValueError):
                request.RouteRequests(self.revision, report)
        with patch.object(request.ns, "open_count", return_value=None), self.assertRaises(ValueError):
            request.RouteRequests(self.revision, self.report)

    def test_track_endpoints_need_one_unique_pad_group(self):
        stub = (f'(segment (start 3 3) (end 5 3) (width 0.25) (layer "F.Cu") '
                f'(net "/a/CLK") (uuid "{uid(6)}"))')
        island = (f'(segment (start 6 14) (end 8 14) (width 0.25) (layer "F.Cu") '
                  f'(net "OTHER") (uuid "{uid(7)}"))')
        self.path.write_bytes(board_text(stub + island).encode())
        report = opens((6, 2), (2, 3), (4, 5))
        job = request.RouteRequests(request.Revision.read(self.path), report)
        self.assertEqual(job.connections, self.job.connections)
        self.path.write_bytes(board_text(stub + island.replace(uid(7), uid(6))).encode())
        with self.assertRaisesRegex(ValueError, "UUID"):
            request.RouteRequests(request.Revision.read(self.path), report)
        self.path.write_bytes(board_text(stub.replace(f'(uuid "{uid(6)}")', "")).encode())
        with self.assertRaisesRegex(ValueError, "UUID"):
            request.RouteRequests(request.Revision.read(self.path), report)

    def test_no_open_connections_never_selects_all_nets(self):
        self.path.write_bytes(board_text().split("(footprint", 1)[0].encode() + b")")
        job = request.RouteRequests(request.Revision.read(self.path), [])
        answer = job.last("Route the last 1 connection")
        self.assertEqual(answer.reason, "count")
        self.assertEqual(answer.candidates, ())
        with self.assertRaises(ValueError):
            job.confirm(answer, confirmed=True)

    def test_no_silent_expansion_from_one_edge_to_a_net(self):
        first, second, _ = self.job.connections
        partial = self.job.resolve(endpoints=[first])
        self.assertEqual(partial.reason, "whole_net")
        self.assertEqual(partial.candidates, (first, second))
        with self.assertRaises(ValueError):
            self.job.confirm(request.Selection(self.job.digest, (first,)), confirmed=True)
        self.assertEqual(self.job.resolve(endpoints=[second, first]), self.job.resolve(nets=["/a/CLK"]))
        with self.assertRaisesRegex(ValueError, "revision"):
            self.job.resolve(endpoints=[request.Connection(first.pad_a, second.pad_b, first.net)])

    def test_board_project_and_new_rules_invalidate_confirmation(self):
        selection = self.job.resolve(nets=["/b/CLK"])
        for path in (self.path, self.project, self.path.with_suffix(".kicad_dru")):
            before = path.read_bytes() if path.exists() else None
            path.write_bytes((before or b"") + b"\n")
            with self.assertRaisesRegex(ValueError, "Stale"):
                self.job.confirm(selection, confirmed=True)
            if before is None:
                path.unlink()
            else:
                path.write_bytes(before)

    def test_digest_also_binds_the_exact_report_and_board_path(self):
        other = request.RouteRequests(self.revision, opens((1, 3), (2, 3), (4, 5)))
        self.assertNotEqual(other.digest, self.job.digest)
        with self.assertRaisesRegex(ValueError, "stale"):
            other.model_reply(self.reply, enabled=True)
        copy = self.path.with_name("copy.kicad_pcb")
        copy.write_bytes(self.revision.board)
        copy.with_suffix(".kicad_pro").write_bytes(self.project.read_bytes())
        other = request.RouteRequests(request.Revision.read(copy), self.report)
        with self.assertRaises(ValueError):
            other.confirm(self.job.resolve(nets=["/b/CLK"]), confirmed=True)

    def test_model_and_confirmation_are_separate_and_default_off(self):
        with self.assertRaisesRegex(ValueError, "off"):
            self.job.model_reply(self.reply)
        selection = self.job.model_reply(self.reply, enabled=True)
        with self.assertRaisesRegex(ValueError, "Confirm"):
            self.job.confirm(selection)
        with self.assertRaises(ValueError):
            self.job.confirm(selection, confirmed=1)
        with self.assertRaises(ValueError):
            self.job.confirm(self.reply, confirmed=True)
        for kwargs in [{}, {"nets": "CLK"}, {"nets": [{}]}, {"count": True},
                       {"endpoints": ["J1"]}, {"count": -1}]:
            with self.assertRaises(ValueError):
                self.job.resolve(**kwargs)

    def test_model_cannot_supply_commands_edits_or_approval(self):
        payloads = ["route /b/CLK", "sh -c whoami", None, {}, ["CLK"]]
        for key in ("command", "rules", "write", "apply", "confirmed", "argv"):
            payloads.append(dict(self.reply, **{key: "write copper"}))
        for value in (True, [], [True], [-1], [3], [1, 1], ["2; cmd"], [{"command": "run"}],
                      [2, {"rules": {}}], ["$(touch x)"], [2.0]):
            payloads.append(dict(self.reply, connections=value))
        with patch.object(request.Revision, "_replace") as replace, patch.object(Path, "write_bytes") as write:
            for reply in payloads:
                with self.subTest(reply=reply), self.assertRaises(ValueError):
                    self.job.model_reply(reply, enabled=True)
            replace.assert_not_called()
            write.assert_not_called()
        self.revision.check()
        self.assertEqual(set(self.path.parent.iterdir()), {self.path, self.project})

    def test_identical_manual_and_model_argv_dsn_and_net_file(self):
        manual = self.job.resolve(nets=["/b/CLK", "/a/CLK"])
        translated = self.job.model_reply(dict(self.reply, connections=[1, 2, 0]), enabled=True)
        self.assertEqual(translated, manual)
        plan = self.job.confirm(translated, confirmed=True)
        self.assertEqual(plan, self.job.confirm(manual, confirmed=True))
        self.assertEqual(plan.nets_txt, b"/a/CLK\n/b/CLK\n")
        self.assertEqual(plan.argv, ("hyperroute", "--input", "job.dsn", "--output", "job.ses",
                                     "--report", "job.route.json", "--min-clearance-um", "200.0",
                                     "--only-nets", "@nets.txt"))
        self.addCleanup(os.chdir, os.getcwd())
        os.chdir(self.path.parent)
        request.rt.export_for_routing(str(self.path), "job.dsn", reader=request.rt.BoardReader(True))
        self.assertEqual(plan.dsn, Path("job.dsn").read_bytes())
        self.revision.check()

    def test_no_preview_if_export_loses_a_target(self):
        with patch.object(request.ordered.session_copper, "dsn_nets", return_value=set()):
            with self.assertRaisesRegex(ValueError, "DSN"):
                self.job.confirm(self.job.resolve(nets=["/b/CLK"]), confirmed=True)

    def test_separate_approval_for_each_change_set(self):
        plan = self.job.confirm(self.job.model_reply(self.reply, enabled=True), confirmed=True)
        with self.assertRaisesRegex(ValueError, "unselected"):
            plan.review(session("/a/CLK"))

        def check_copy(path, report, *, refill, save, kicad_cli):
            self.assertNotEqual(Path(path), self.path)
            board = request.ns.parse_board(Path(path).read_text(encoding="utf-8"))
            groups = request.ns.pad_components(board)
            return {"violations": [], "unconnected_items": [
                {"items": [{"description": f"Pad 1 [{net}] of J1 on F.Cu"}]}
                for net, pieces in groups.items() for _ in pieces[1:]]}

        with patch.object(request.ordered.preview, "_run_kicad_drc", side_effect=check_copy):
            first = plan.review(session(end=90000))
            second = plan.review(session())
            self.assertIsNone(first.accept([]))
            self.revision.check()
            self.assertNotEqual(first.candidate(plan.nets), second.candidate(plan.nets))
            undo = second.accept(plan.nets)
            self.assertEqual(self.path.read_bytes(), second.candidate(plan.nets))
            with self.assertRaisesRegex(ValueError, "Stale"):
                first.accept(plan.nets)
            undo.undo()
            self.revision.check()


if __name__ == "__main__":
    unittest.main()
