"""Historical item 40 cases and session evidence checks (no routing required)."""
import copy
import csv
import json
import os
import sys
import tempfile
import unittest
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EVIDENCE = ROOT / "bench/sweeps/2026-11-23_item40-reverse-paths"
sys.path.insert(0, str(EVIDENCE))
import audit
import judge
import recheck
from kicad_roundtrip import sexpr_parse


class HistoricalPaths(unittest.TestCase):
    def test_ledger_matches_every_original_explanation_and_geometry_row(self):
        with (EVIDENCE / "historical-cases.tsv").open(encoding="utf-8", newline="") as f:
            rows = list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))
        self.assertEqual(Counter(r["board"] for r in rows), judge.BOARDS)
        for board in judge.BOARDS:
            report = judge.load(judge.HISTORY / "runs" / f"default_{board}.route.json")
            geometry = judge.load(judge.HISTORY / "causes" / f"{board}.causes.json")
            by_pad = {(g["net"], g["pad"]): g for g in geometry["pads"]}
            raw = {(n["net"], e["pad"]): e for n in report["unrouted_details"] for e in n["explain"]
                   if e["kind"] == "blocked by other nets" and e["conflict_cells"] == 0 and e["reverse_cells"] > 0}
            selected = [r for r in rows if r["board"] == board]
            self.assertEqual({(r["net"], r["pad"]) for r in selected}, set(raw))
            self.assertEqual(len(raw), len(selected))
            for r in selected:
                identity = r["net"], r["pad"]
                with self.subTest(board=board, identity=identity):
                    e, g = raw[identity], by_pad[identity]
                    self.assertEqual((r["cause"], r["how"]), ("reverse-only", "shown"))
                    self.assertEqual([float(r[k]) for k in ("pad_x_mm", "pad_y_mm", "length_mm")],
                                     [e["x_mm"], e["y_mm"], e["path_mm"]])
                    self.assertEqual([int(r[k]) for k in ("vias", "forward_cells", "reverse_cells")],
                                     [e["path_vias"], 0, e["reverse_cells"]])
                    blockers = [[b["net"], b["cells"], b["reverse_cells"]] for b in e["blockers"]]
                    self.assertEqual(json.loads(r["blockers_net_forward_reverse"]), blockers)
                    self.assertEqual((r["footprint"], float(r["pitch_mm"]), float(r["gap_mm"])),
                                     (g["footprint"], g["pitch_mm"], g["gap_mm"]))
                    self.assertEqual(r["tight_pitch"] == "yes", g["class"] == "fine-pitch")
                    self.assertEqual(sum(b[2] for b in blockers), e["reverse_cells"])
            self.assertEqual(sum(r["tight_pitch"] == "yes" for r in selected), 22 if board == "video" else 6)

    def test_replay_requires_same_diagnostics_and_expansions(self):
        report = judge.load(judge.HISTORY / "runs/default_video.route.json")
        self.assertEqual(len(judge.check_replay(report, copy.deepcopy(report), "video")), 29)
        for field in ("expansions", "searches", "connections_routed"):
            with self.subTest(field=field), self.assertRaisesRegex(ValueError, field):
                judge.check_replay(report, dict(report, **{field: report[field] - 1}), "video")
        moved = copy.deepcopy(report)
        moved["unrouted_details"][0]["explain"][0]["x_mm"] += 0.1
        with self.assertRaisesRegex(ValueError, "unrouted_details"):
            judge.check_replay(report, moved, "video")

    def test_duplicate_lines_and_multiple_inserts_restore_exact_session(self):
        base = ["(session\n", "  (wire a)\n", "  (via a)\n", ")\n"]
        trial = [*base[:2], base[1], "  (wire b)\n", base[2], "  (via b)\n", base[3]]
        insertions = judge.inserted_lines(base, trial)
        self.assertEqual(judge.restore(base, insertions), "".join(trial).encode())
        for wrong in (base, trial[1:], [*base[:-1], "(foo)\n", base[-1]]):
            with self.assertRaises(ValueError):
                judge.inserted_lines(base, wrong)

    def test_copper_audit_rejects_wrong_net_length_via_or_removed_control(self):
        base = "(session a (routes (resolution um 10) (network_out (net B (wire (path top 20 0 0 5 5))) NET)))"
        trial_net = "(net A (wire (path top 20 0 0 10000 0)) (via span 10000 0))"
        control = audit.session_copper(base.replace("NET", ""))
        trial = audit.session_copper(base.replace("NET", trial_net))
        e = dict(path_mm=1.0, path_vias=1)
        self.assertEqual(audit.check_geometry(control, trial, "A", e), dict(length_mm=1.0, segments=1, vias=1))
        for identity, fields, message in (("B", e, "candidate net"), ("A", dict(e, path_mm=2.0), "length"),
                                          ("A", dict(e, path_vias=0), "via count")):
            with self.assertRaisesRegex(ValueError, message):
                audit.check_geometry(control, trial, identity, fields)
        with self.assertRaisesRegex(ValueError, "altered baseline"):
            audit.check_geometry(trial, control, "A", e)
        duplicate = dict(net="A", explain=[dict(pad="U1-1", conflict_cells=0, reverse_cells=3)] * 2)
        with self.assertRaisesRegex(ValueError, "duplicate reverse-only"):
            judge.cases(dict(unrouted_details=[duplicate]))

    def test_diagonal_path_length_reproduces_the_archived_precision(self):
        from decimal import Decimal

        coordinates = " ".join(f"{i} {i}" for i in range(11))
        path = f"(net A (wire (path top 20 {coordinates})))"
        session = "(session a (routes (resolution um 10) (network_out {})))"
        control = audit.session_copper(session.format(""))
        trial = audit.session_copper(session.format(path))
        expected = float(Decimal(2).sqrt() * 10) / 10000
        measured = audit.check_geometry(control, trial, "A", dict(path_mm=expected, path_vias=0))
        self.assertEqual(measured["length_mm"], expected)

    def test_aggregate_requires_both_complete_boards_and_all_35_archive_keys(self):
        from unittest.mock import patch
        import aggregate
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            data = {}
            for board in judge.BOARDS:
                report = judge.load(judge.HISTORY / "runs" / f"default_{board}.route.json")
                rows = [dict(net=net, pad=pad, judgment="clean") for net, pad in judge.cases(report)]
                data[board] = dict(board=board, cases=rows)
            with patch.object(aggregate, "audit", side_effect=lambda name, path: data[name]):
                (root / "video").mkdir()
                with self.assertRaisesRegex(ValueError, "missing complete board"):
                    aggregate.aggregate(root)
                (root / "kit-dev-coldfire-xilinx_5213").mkdir()
                data["video"]["cases"][0]["judgment"] = "refused"
                summary = aggregate.aggregate(root)
                self.assertEqual((summary["count"], summary["clean"], summary["refused"]), (35, 34, 1))
                data["video"]["cases"][0]["pad"] = "wrong-pad"
                with self.assertRaisesRegex(ValueError, "historical identities"):
                    aggregate.aggregate(root)
                data["video"]["cases"].pop()
                with self.assertRaisesRegex(ValueError, "incomplete board"):
                    aggregate.aggregate(root)

    def test_shorted_net_order_only_is_interchangeable(self):
        def report(a, b, uid):
            return dict(coordinate_units="mm", unconnected_items=[], violations=[dict(type="shorting_items", severity="error",
                                         description=f"Items shorting two nets (nets {a} and {b})",
                                         items=[dict(uuid=uid, pos=dict(x=1.0, y=2.0))])])
        base = recheck.drc_findings(report("A", "B", "id1"))
        self.assertEqual(base, recheck.drc_findings(report("B", "A", "id1")))
        self.assertNotEqual(base, recheck.drc_findings(report("A", "C", "id1")))
        self.assertNotEqual(base, recheck.drc_findings(report("B", "A", "id2")))

    def test_open_items_preserve_endpoint_identity_position_units_and_multiplicity(self):
        ends = [dict(uuid="a", pos=dict(x=1, y=2)), dict(uuid="b", pos=dict(x=3, y=4))]
        entry = dict(type="unconnected_items", items=ends)
        report = dict(coordinate_units="mm", violations=[], unconnected_items=[entry, entry])
        signature = recheck.drc_findings(report)
        reversed_entry = dict(entry, items=ends[::-1])
        self.assertEqual(signature, recheck.drc_findings(dict(report, unconnected_items=[reversed_entry, entry])))
        for endpoint in (dict(ends[0], uuid="c"), dict(ends[0], pos=dict(x=11, y=2))):
            changed = dict(entry, items=[endpoint, ends[1]])
            self.assertNotEqual(signature, recheck.drc_findings(dict(report, unconnected_items=[entry, changed])))
        self.assertNotEqual(signature, recheck.drc_findings(dict(report, unconnected_items=[entry])))
        with self.assertRaisesRegex(ValueError, "coordinate units"):
            recheck.drc_findings(dict(report, coordinate_units="in"))

    def test_open_items_resolve_same_copper_island_and_reject_other_island_or_bogus_track(self):
        ses = (
            "(session fixture\n(routes (resolution um 10) (network_out\n"
            "  (net /UTXD2\n"
            "    (wire (path B.Cu 200 1288627 -974513 1253913 -939800))\n"
            "    (wire (path B.Cu 200 1253913 -939800 1220000 -939800))\n"
            "    (wire (path B.Cu 200 1500000 -900000 1510000 -900000))\n"
            "  )\n"
            "  (net +5V\n"
            "    (wire (path B.Cu 200 1475921 -1115786 1475921 -1141186))\n"
            "    (via V 1475921 -1115786)\n"
            "  )\n"
            ")))\n"
        )
        layers = ["top_copper", "In1.Cu", "In2.Cu", "B.Cu"]
        islands = recheck.copper_islands(audit.session_copper(ses), layers)

        u1 = "1080e3cc-2c79-5fa8-a18d-36bb9d276d11"
        u2 = "9d480ef7-fb89-5bef-aa0c-067483aec72a"
        u3 = "7fc606f8-bae6-52c6-bec5-e61c4fce3ff8"
        u4 = "668802ed-7b36-5763-b691-68f1e77c998f"
        u_other = "11111111-2222-4333-8444-555555555555"

        pad_utxd2 = dict(description="Pad 29 [/UTXD2] of U102 on top_copper",
                         pos=dict(x=127.707, y=96.973), uuid="8e778747-f43b-4c6a-99db-2096c8d79543")
        track_a = dict(description="Track [/UTXD2] on B.Cu, length 3.5560 mm",
                       pos=dict(x=128.8627, y=97.4513), uuid=u1)
        track_b = dict(description="Track [/UTXD2] on B.Cu, length 4.9092 mm",
                       pos=dict(x=125.3913, y=93.98), uuid=u2)
        track_other_island = dict(description="Track [/UTXD2] on B.Cu, length 1.0000 mm",
                                  pos=dict(x=150.0, y=90.0), uuid=u_other)

        pad_5v = dict(description="Pad 20 [+5V] of U24 on top_copper",
                      pos=dict(x=141.28, y=103.29), uuid="740223b0-aeb4-48c4-a415-208be0fcf35b")
        track_5v = dict(description="Track [+5V] on B.Cu, length 2.5400 mm",
                        pos=dict(x=147.5921, y=111.5786), uuid=u3)
        via_5v = dict(description="Via [+5V] on top_copper - B.Cu",
                      pos=dict(x=147.5921, y=111.5786), uuid=u4)

        def open_report(items_list, violations=None):
            return dict(
                coordinate_units="mm",
                violations=violations or [],
                unconnected_items=[dict(type="unconnected_items", severity="error",
                                        description="Missing connection between items", items=pair)
                                   for pair in items_list],
            )

        # Same connected island: Track-A vs Track-B and Track vs connected Via compare equal.
        r1 = open_report([[pad_utxd2, track_a], [pad_5v, track_5v]])
        r2 = open_report([[pad_utxd2, track_b], [pad_5v, via_5v]])
        self.assertNotEqual(recheck.drc_findings(r1), recheck.drc_findings(r2))
        self.assertEqual(recheck.drc_findings(r1, islands), recheck.drc_findings(r2, islands))

        # A track on a different disconnected copper island of the SAME net must differ.
        r_other = open_report([[pad_utxd2, track_other_island], [pad_5v, track_5v]])
        self.assertNotEqual(recheck.drc_findings(r1, islands), recheck.drc_findings(r_other, islands))

        # Changing a Pad endpoint UUID or position must still differ.
        moved_pad = dict(pad_utxd2, pos=dict(x=127.708, y=96.973))
        renamed_pad = dict(pad_utxd2, uuid="00000000-0000-4000-8000-000000000000")
        for bad_pad in (moved_pad, renamed_pad):
            self.assertNotEqual(recheck.drc_findings(r1, islands),
                                recheck.drc_findings(open_report([[bad_pad, track_a], [pad_5v, track_5v]]), islands))

        # Violations are NEVER canonicalized by copper island, even for tracks on the same island.
        v1 = [dict(type="clearance", severity="error", description="Clearance violation", items=[track_a])]
        v2 = [dict(type="clearance", severity="error", description="Clearance violation", items=[track_b])]
        self.assertNotEqual(recheck.drc_findings(open_report([], v1), islands),
                            recheck.drc_findings(open_report([], v2), islands))

        # Fabricated position, invalid UUID, malformed pos, non-numeric coord, or extra keys must raise.
        bogus_pos = dict(track_a, pos=dict(x=1.2345, y=6.789))
        bogus_via = dict(via_5v, pos=dict(x=1.2345, y=6.789))
        bad_uuid = dict(track_a, uuid="not-a-uuid")
        bad_pos = dict(track_a, pos=dict(x=128.8627))
        bool_pos = dict(track_a, pos=dict(x=True, y=97.4513))
        extra_key = dict(track_a, extra="tampered")
        for invalid in (bogus_pos, bogus_via, bad_uuid, bad_pos, bool_pos, extra_key):
            with self.assertRaises(ValueError):
                recheck.drc_findings(open_report([[pad_utxd2, invalid]]), islands)
        with self.assertRaises(ValueError):
            recheck.copper_islands((3, Counter()), layers)

    def test_archived_verified_capture_passes_full_35_case_audit(self):
        import aggregate
        import tarfile
        import zipfile

        raw_sources = judge.load(EVIDENCE / "raw-capture/sources.json")
        for board, meta in raw_sources["boards"].items():
            archive = EVIDENCE / "raw-capture" / f"{board}.zip"
            self.assertEqual(archive.stat().st_size, meta["bytes"])
            self.assertEqual(judge.sha(archive), meta["sha256"])

        verified_dir = EVIDENCE / "verified-capture"
        sources = judge.load(verified_dir / "sources.json")
        self.assertEqual(sources["raw_capture_run"], raw_sources["run"])
        self.assertEqual(sources["raw_capture_head"], raw_sources["head"])
        for key, meta in sources["artifacts"].items():
            archive = verified_dir / meta["file"]
            self.assertEqual(archive.stat().st_size, meta["bytes"])
            self.assertEqual(judge.sha(archive), meta["sha256"])

        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for board in judge.BOARDS:
                board_zip = verified_dir / f"board-{board}.zip"
                board_dir = root / board
                board_dir.mkdir()
                with zipfile.ZipFile(board_zip) as zf:
                    tar_path = root / f"{board}.tar.xz"
                    tar_path.write_bytes(zf.read(f"{board}.tar.xz"))
                with tarfile.open(tar_path) as tf:
                    tf.extractall(board_dir, filter="data")

            summary = aggregate.aggregate(root)
            self.assertEqual((summary["count"], summary["clean"], summary["refused"]), (35, 8, 27))
            by_board = {b["board"]: b for b in summary["boards"]}
            self.assertEqual(sum(c["judgment"] == "clean" for c in by_board["video"]["cases"]), 7)
            self.assertEqual(sum(c["judgment"] == "refused" for c in by_board["video"]["cases"]), 22)
            self.assertEqual(sum(c["judgment"] == "clean" for c in by_board["kit-dev-coldfire-xilinx_5213"]["cases"]), 1)
            self.assertEqual(sum(c["judgment"] == "refused" for c in by_board["kit-dev-coldfire-xilinx_5213"]["cases"]), 5)
            committed_path = verified_dir / "all-35.json"
            committed = judge.load(committed_path)
            self.assertEqual(summary, committed)
            with zipfile.ZipFile(verified_dir / "all-35.zip") as zf:
                self.assertEqual(zf.read("all-35.json"), committed_path.read_bytes())

    def test_native_tool_exit_retains_reports_and_continues(self):
        from unittest.mock import patch
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            cases = [dict(file=f"trial-{i}.ses", net=f"N{i}", pad="U1-1") for i in (1, 2)]
            judge.save(root / "judgments.json", {"cases": cases})

            def run_case(source, evidence, net, pad, folder):
                folder.mkdir(parents=True)
                judge.save(folder / "control.drc.json", {"net": net})
                if net == "N1":
                    raise SystemExit("KiCad import failed")
                judge.save(folder / "candidate.drc.json", {"net": net})
                return {"net": net}

            receipts = root / "receipts"
            with patch.object(recheck, "recheck", side_effect=run_case), self.assertRaisesRegex(ValueError, "trial-1"):
                recheck.recheck_all(root / "video.kicad_pcb", root, root / "work", receipts)
            self.assertEqual(judge.load(receipts / "failures.json"), {"trial-1": "KiCad import failed"})
            self.assertTrue((receipts / "trial-1/control.drc.json").is_file())
            self.assertEqual(judge.load(receipts / "trial-2/receipt.json"), {"net": "N2"})

    def test_native_identity_is_repeatable_without_changing_copper_or_static_fields(self):
        from native_ids import canonical_board
        uuids = [f"10000000-0000-4000-8000-{i:012d}".encode() for i in range(6)]
        def track(width, uid):
            return (b'\t(segment\n\t\t(width ' + width + b')\n\t\t(uuid "' + uid + b'")\n\t)\n')
        static = b'(kicad_pcb\n\t(property "keep" "this")\n'
        left = static + track(b"0.2", uuids[0]) + track(b"0.3", uuids[1]) + track(b"0.2", uuids[2]) + b')\n'
        right = static + track(b"0.2", uuids[4]) + track(b"0.2", uuids[5]) + track(b"0.3", uuids[3]) + b')\n'
        canonical = canonical_board(left)
        self.assertEqual(canonical, canonical_board(right))
        self.assertEqual(canonical, canonical_board(canonical))
        self.assertTrue(canonical.startswith(static))
        self.assertEqual(canonical.count(b"(width 0.2)"), 2)
        self.assertNotEqual(canonical, canonical_board(left.replace(b"(width 0.3)", b"(width 0.4)")))
        with self.assertRaisesRegex(ValueError, "referenced"):
            canonical_board(left + b'(group (members "' + uuids[0] + b'"))\n')

    def test_native_bottom_via_land_can_change_a_clearance_verdict(self):
        try:
            import pcbnew as k
        except ImportError:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("native via regression requires pcbnew")
            self.skipTest("requires KiCad and its Python module")
        from geometry import checked_import, native_copper, segment
        from kicad_roundtrip import drc

        def pt(x, y):
            return k.VECTOR2I(k.FromMM(x), k.FromMM(y))

        def track(board, net, layer, a, b):
            item = k.PCB_TRACK(board)
            item.SetLayer(layer)
            item.SetStart(pt(*a))
            item.SetEnd(pt(*b))
            item.SetWidth(k.FromMM(0.25))
            item.SetNetCode(board.FindNet(net).GetNetCode())
            board.Add(item)

        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            board = k.BOARD()
            board.SetCopperLayerCount(4)
            for net in ("A", "B"):
                board.Add(k.NETINFO_ITEM(board, net))
            corners = [(5, 5), (20, 5), (20, 20), (5, 20), (5, 5)]
            for start, end in zip(corners, corners[1:]):
                edge = k.PCB_SHAPE(board)
                edge.SetShape(k.SHAPE_T_SEGMENT)
                edge.SetLayer(k.Edge_Cuts)
                edge.SetStart(pt(*start))
                edge.SetEnd(pt(*end))
                edge.SetWidth(k.FromMM(0.05))
                board.Add(edge)
            via = k.PCB_VIA(board)
            via.SetPosition(pt(10, 10))
            via.SetViaType(k.VIATYPE_THROUGH)
            via.SetLayerPair(k.F_Cu, k.B_Cu)
            via.SetWidth(k.FromMM(1.20))
            via.SetDrill(k.FromMM(0.30))
            via.SetNetCode(board.FindNet("B").GetNetCode())
            board.Add(via)
            track(board, "B", k.F_Cu, (10, 10), (10.5, 10))
            track(board, "B", k.B_Cu, (10, 10), (10, 8))
            track(board, "A", k.B_Cu, (8, 10.745), (9, 10.745))
            control = folder / "control.kicad_pcb"
            self.assertTrue(k.SaveBoard(str(control), board))
            self.assertEqual(drc(str(control))["violation_types"], {})
            base = native_copper(k, control)
            expected = Counter()
            segment(expected, "B.Cu", 250000, (9000000, 10745000), (10000000, 10745000))
            track(board, "A", k.B_Cu, (9, 10.745), (10, 10.745))
            exact = folder / "exact.kicad_pcb"
            self.assertTrue(k.SaveBoard(str(exact), board))
            from native_ids import stabilize
            before = native_copper(k, exact)
            stabilize(exact)
            self.assertEqual(before, native_copper(k, exact))
            checked_import(base, native_copper(k, exact), expected, "A")
            self.assertEqual(drc(str(exact))["violation_types"], {"clearance": 1})

            via.Padstack().SetMode(k.PADSTACK.MODE_FRONT_INNER_BACK)
            for layer in (k.F_Cu, k.In1_Cu, k.B_Cu):
                via.SetWidth(layer, k.FromMM(0.60 if layer == k.B_Cu else 1.20))
            altered = folder / "altered.kicad_pcb"
            self.assertTrue(k.SaveBoard(str(altered), board))
            self.assertEqual(drc(str(altered))["violation_types"], {})
            with self.assertRaisesRegex(ValueError, "complete board"):
                checked_import(base, native_copper(k, altered), expected, "A")

    def test_ordered_trace_checks_layer_width_endpoints_and_via_span(self):
        from geometry import fingerprint, segment, ses_delta, trace_copper
        base = "(session S (routes (resolution um 10) (network_out (net A COPPER))))"
        drawn = ("(wire (path top 20 0 0 10 0)) (via V 10 0) "
                 "(wire (path bottom 31 10 0 20 0 20 10))")
        trace = [[0, 0, 0, 0, 0, 20, 0], [1, 0, 0, 10, 0, 0, 0],
                 [1, 0, 1, 10, 0, 31, 0], [2, 0, 1, 20, 0, 31, 0], [2, 1, 1, 20, 10, 0, 0]]
        row = dict(net="A", layers=["top", "bottom"], via=["V", 0, 1, 500000, 250000],
                   trace=dict(endpoint_membership=[0, 1, 1, 0], nodes=trace))
        correct = fingerprint(trace_copper(row, 10))

        def native_like(session):
            scale, copper = audit.session_copper(base.replace("COPPER", session))
            return fingerprint(ses_delta(copper, row, scale))

        self.assertEqual(correct, native_like(drawn))
        for bad in (drawn.replace("top 20", "bottom 20"), drawn.replace("bottom 31", "bottom 30"),
                    drawn.replace(" 0 0 10 0", " 0 1 10 1"), drawn.replace("via V 10 0", "via V 10 1")):
            self.assertNotEqual(correct, native_like(bad))
        other_stack = dict(row, via=["V", 0, 1, 500000, 200000])
        self.assertNotEqual(correct, fingerprint(trace_copper(other_stack, 10)))
        # Splitting an imported straight segment preserves the same interval and width.
        whole, split = Counter(), Counter()
        segment(whole, "top", 20, (0, 0), (2000, 2000))
        segment(split, "top", 20, (0, 0), (1000, 1000))
        segment(split, "top", 20, (2000, 2000), (1000, 1000))
        self.assertEqual(fingerprint(whole), fingerprint(split))
        with self.assertRaisesRegex(ValueError, "terminal"):
            trace_copper(dict(row, trace=dict(nodes=trace, endpoint_membership=[0, 0, 0, 1])), 10)

    def test_absent_and_changed_rules_have_distinct_fingerprints(self):
        with tempfile.TemporaryDirectory() as folder:
            board = Path(folder) / "video.kicad_pcb"
            self.assertEqual(judge.rule_hashes(board), {".kicad_pro": None, ".kicad_dru": None})
            board.with_suffix(".kicad_pro").write_bytes(b"original")
            saved = judge.rule_hashes(board)
            board.with_suffix(".kicad_pro").write_bytes(b"changed")
            self.assertNotEqual(saved, judge.rule_hashes(board))

    def test_saved_candidate_is_graded_separately_and_rechecks_without_routing(self):
        # The KiCad boundary is a fixture here. The hosted demo runs supply the native judgments.
        from types import SimpleNamespace
        from unittest.mock import patch

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            capture, source_dir, history = root / "capture", root / "demo", root / "history/runs"
            for folder in (capture, source_dir, history):
                folder.mkdir(parents=True)
            source = source_dir / "video.kicad_pcb"
            source.write_bytes(b"fixture")
            source.with_suffix(".kicad_pro").write_bytes(b"project rules")
            source.with_suffix(".kicad_dru").write_bytes(b"custom rules")

            def prepare(original, destination):
                target = Path(destination) / "video.kicad_pcb"
                target.write_bytes(Path(original).read_bytes())
                for suffix in judge.RULES:
                    target.with_suffix(suffix).write_bytes(Path(original).with_suffix(suffix).read_bytes())
                target.with_suffix(".dsn").write_text(f'(pcb "{target.with_suffix(".dsn").as_posix()}"\n(body x))\n',
                                                      encoding="utf-8")
                return str(target), str(target.with_suffix(".dsn"))

            prepare(source, capture)
            explanation = dict(pad="U1-1", conflict_cells=0, reverse_cells=1, path_mm=1.0, path_vias=0)
            report = dict.fromkeys(("connections", "connections_routed", "grid_um", "grid_nx", "grid_ny",
                                    "searches", "expansions", "nets_dropped_by_verifier"), 1)
            report["unrouted_details"] = [dict(net="A", explain=[explanation])]
            judge.save(history / "default_video.route.json", report)
            judge.save(capture / "video.route.json", report)
            baseline = ("(session fixture\n(routes (resolution um 1) (network_out (net A\n"
                        "  (wire (path top 20 0 0 1000 0))\n))))\n")
            added = "  (wire (path top 20 1000 0 2000 0))\n"
            trial = baseline.replace("))))\n", added + "))))\n")
            (capture / "video.ses").write_text(baseline, encoding="utf-8")
            (capture / "trial-1.ses").write_text(trial, encoding="utf-8")
            index = dict(net="A", pad="U1-1", file="trial-1.ses", layers=["top"], via=None,
                         trace=dict(endpoint_membership=[1, 0, 0, 1],
                                    nodes=[[0, 0, 0, 1000, 0, 20, 0], [1, 0, 0, 2000, 0, 0, 0]]))
            (capture / "video.ses.cases.jsonl").write_text(json.dumps(index) + "\n", encoding="utf-8")
            states = {}

            def import_session(board, session, target):
                dest = Path(target)
                states[str(dest)] = added in Path(session).read_text(encoding="utf-8")
                dest.write_text("(kicad_pcb (version 1))", encoding="utf-8")
                for suffix in judge.RULES:
                    dest.with_suffix(suffix).write_bytes(Path(board).with_suffix(suffix).read_bytes())

            def drc(board, target):
                candidate = states[board]
                raw = dict(source=Path(board).name, coordinate_units="mm", included_severities=["error"], kicad_version="10.0.8",
                           violations=[dict(type="clearance")] if candidate else [],
                           unconnected_items=[] if candidate else [{}])
                judge.save(Path(target), raw)
                types, unconnected = judge.native_counts(raw)
                return dict(violations=sum(types.values()), violation_types=types, unconnected=unconnected)

            def copper(board):
                return dict(track_mm=(1 + (offnet_length[0] + native_length[0]) / 1e6) if states[board] else 1.5,
                            vias=0, tracks=2 + int(states[board]))

            judge.save(history / "default_video.json", [dict(board="video", drc=dict(unconnected=1),
                                                            copper=dict(track_mm=1.5, vias=0, tracks=2))])
            def physical_board(filename):
                length = native_length[0]
                tracks = [("A", 0, 1_000_000), ("B", 0, offnet_length[0] if states[str(filename)] else 500_000)]
                if states[str(filename)]:
                    tracks.append(("A", 1_000_000, 1_000_000 + length))
                def segment(net, a, b):
                    return SimpleNamespace(GetNetname=lambda: net, GetClass=lambda: "PCB_TRACK",
                                           GetLayer=lambda: 0, GetWidth=lambda: 20_000,
                                           GetStart=lambda: SimpleNamespace(x=a, y=0),
                                           GetEnd=lambda: SimpleNamespace(x=b, y=0))
                return SimpleNamespace(GetTracks=lambda: [segment(net, a, b) for net, a, b in tracks],
                                       GetLayerName=lambda layer: "top",
                                       GetEnabledLayers=lambda: SimpleNamespace(CuStack=lambda: [0]))

            native_length = [1_000_000]
            offnet_length = [500_000]
            manifest = dict(board="video", source_sha256=judge.sha(source), rules_sha256=judge.rule_hashes(source),
                            dsn_sha256=judge.sha(capture / "video.dsn"), kicad_package="10.0.8")
            judge.save(capture / "input-manifest.json", manifest)
            kicad = SimpleNamespace(sexpr_parse=sexpr_parse, prepare=prepare, import_ses=import_session, drc=drc, copper_stats=copper)
            modules = {"kicad_roundtrip": kicad, "pcbnew": SimpleNamespace(Version=lambda: "10.0.8", LoadBoard=physical_board)}
            output = capture / "evidence"
            with patch.dict(sys.modules, modules), patch.object(judge, "HISTORY", history.parent), \
                    patch.dict(judge.BOARDS, video=1), patch.object(audit, "HISTORY", history.parent):
                judge.judge(source, capture, output)
                record = judge.load(output / "judgments.json")
                with self.assertRaises(FileNotFoundError):
                    audit.audit("video", capture)
                recheck.recheck_all(source, output, root / "all", capture / "reimports")
                verdict, = audit.audit("video", capture)["cases"]
                import reuse_capture
                with patch.object(reuse_capture, "HISTORY", history.parent):
                    reuse_capture.reuse(source, capture, root / "reused")
                for name in ("video.dsn", "trial-1.ses", "video.route.json", "video.ses.cases.jsonl"):
                    self.assertEqual((root / "reused" / name).read_bytes(), (capture / name).read_bytes())
                staged = capture / "reimports/fresh.dsn"
                raw_fresh = staged.read_bytes()
                staged.write_bytes(b'(pcb "/other/video.dsn"\n' + raw_fresh.split(b"\n", 1)[1])
                with self.assertRaisesRegex(ValueError, "owner receipt"):
                    audit.audit("video", capture)
                staged.write_bytes(raw_fresh)
                raw_receipt = capture / "reimports/trial-1/receipt.json"
                valid_receipt = judge.load(raw_receipt)
                for invalid in (None, "", "f" * 63, "z" * 64):
                    changed = copy.deepcopy(record)
                    changed["cases"][0].update(control_native_board_sha256=invalid, trial_native_board_sha256=invalid)
                    judge.save(output / "judgments.json", changed)
                    judge.save(raw_receipt, dict(valid_receipt, native_board_sha256={"control": invalid, "candidate": invalid}))
                    with self.assertRaisesRegex(ValueError, "invalid native board SHA-256"):
                        audit.audit("video", capture)
                judge.save(output / "judgments.json", record)
                judge.save(raw_receipt, dict(valid_receipt, fresh_dsn="0" * 64))
                with self.assertRaisesRegex(ValueError, "raw hash differs"):
                    audit.audit("video", capture)
                judge.save(raw_receipt, valid_receipt)
                self.assertEqual(verdict["judgment"], "refused")
                self.assertEqual(verdict["native_report_sha256"], judge.sha(output / "trial-1.drc.json"))
                self.assertEqual(verdict["control_report_sha256"], judge.sha(output / "control.drc.json"))
                session = capture / "trial-1.ses"
                session.rename(capture / "other.ses")
                with self.assertRaisesRegex(ValueError, "trial files differ"):
                    audit.audit("video", capture)
                (capture / "other.ses").rename(session)
                case, = record["cases"]
                self.assertEqual((case["net"], case["pad"], case["violations"], case["unconnected"]),
                                 ("A", "U1-1", 1, 0))
                recheck.recheck(source, output, "A", "U1-1", root / "recheck")
                self.assertEqual((root / "recheck/candidate.ses").read_bytes(),
                                 (capture / "trial-1.ses").read_bytes())
                with self.assertRaises(FileExistsError):
                    recheck.recheck(source, output, "A", "U1-1", root / "recheck")
                # A truncated native import still increases total rounded length; require all copper.
                native_length[0] = 100_000
                with self.assertRaisesRegex(ValueError, "native import differs"):
                    judge.judge(source, capture, root / "partial-native-import")
                native_length[0] = 1_000_000
                # The candidate is complete and board-wide length increases, but B loses a blocker.
                offnet_length[0] = 100_000
                with self.assertRaisesRegex(ValueError, "complete board"):
                    judge.judge(source, capture, root / "lost-blocker")
                with self.assertRaises(ValueError):
                    recheck.recheck(source, output, "A", "U1-1", root / "lost-blocker-recheck")
                offnet_length[0] = 500_000
                # A displaced wire has the same net, length and via count. The captured path rejects it.
                misplaced = trial.replace("1000 0 2000 0", "5000 0 6000 0")
                (capture / "trial-1.ses").write_text(misplaced, encoding="utf-8")
                with self.assertRaisesRegex(ValueError, "searched path"):
                    judge.judge(source, capture, root / "moved-path")
                (capture / "trial-1.ses").write_text(trial, encoding="utf-8")
                # A changed native report with identical counts and error types must fail admission.
                raw_path = output / "trial-1.drc.json"
                raw_bytes = raw_path.read_bytes()
                altered = judge.load(raw_path)
                altered["violations"][0]["items"] = [dict(pos=dict(x=123, y=456))]
                judge.save(raw_path, altered)
                with self.assertRaisesRegex(ValueError, "hash differs from adjudication"):
                    audit.audit("video", capture)
                record["cases"][0]["native_drc_sha256"] = judge.sha(raw_path)
                judge.save(output / "judgments.json", record)
                with self.assertRaisesRegex(ValueError, "independent native DRC"):
                    audit.audit("video", capture)
                with self.assertRaisesRegex(ValueError, "violation items"):
                    recheck.recheck(source, output, "A", "U1-1", root / "altered-report")
                raw_path.write_bytes(raw_bytes)
                record["cases"][0]["native_drc_sha256"] = judge.sha(raw_path)
                judge.save(output / "judgments.json", record)
                # Compare each input digest and sidecar presence with the separately staged manifest.
                for key in ("source_sha256", "dsn_sha256", "rules_sha256"):
                    changed = copy.deepcopy(record)
                    if key == "rules_sha256":
                        changed[key][".kicad_dru"] = None
                    else:
                        changed[key] = "0" * 64
                    judge.save(output / "judgments.json", changed)
                    with self.assertRaisesRegex(ValueError, "input fingerprints"):
                        audit.audit("video", capture)
                judge.save(output / "judgments.json", record)
                routed = output / "routed-input.dsn"
                original_dsn = routed.read_bytes()
                routed.write_bytes(original_dsn.replace(b"body x", b"body y"))
                changed = dict(record, dsn_sha256=judge.sha(routed))
                judge.save(capture / "input-manifest.json", dict(manifest, dsn_sha256=judge.sha(routed)))
                changed["input_manifest_sha256"] = judge.sha(capture / "input-manifest.json")
                judge.save(output / "judgments.json", changed)
                with self.assertRaisesRegex(ValueError, "independently exported DSN"):
                    audit.audit("video", capture)
                with self.assertRaisesRegex(ValueError, "fresh export"):
                    recheck.recheck(source, output, "A", "U1-1", root / "substituted-dsn")
                routed.write_bytes(original_dsn)
                judge.save(capture / "input-manifest.json", manifest)
                case["sha256"] = "0" * 64
                judge.save(output / "judgments.json", record)
                with self.assertRaisesRegex(ValueError, "restored trial session differs"):
                    recheck.recheck(source, output, "A", "U1-1", root / "corrupt")
                self.assertFalse((root / "corrupt").exists())
                source.with_suffix(".kicad_dru").write_bytes(b"other custom rules")
                with self.assertRaisesRegex(ValueError, "custom rules differ"):
                    recheck.recheck(source, output, "A", "U1-1", root / "wrong-rules")

    def test_native_report_requires_both_error_and_open_lists(self):
        self.assertEqual(recheck.native_counts(dict(violations=[dict(type="shorting_items")] * 2,
                                                    unconnected_items=[{}])), ({"shorting_items": 2}, 1))
        with self.assertRaises(KeyError):
            recheck.native_counts(dict(unconnected_items=[]))
        with self.assertRaises(ValueError):
            recheck.native_counts(dict(violations=None, unconnected_items=[]))


if __name__ == "__main__":
    unittest.main()
