# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 447. Independent KiCad probes and failure cases for the read-only pair inventory."""
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import check_diff_pairs as dp  # noqa: E402

ROUTER = os.environ.get("KR_ROUTER")
LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1" or (ROUTER and shutil.which("kicad-cli"))
CONTROL = ("HR_CONTROL_P", "HR_CONTROL_N")
PAIR = ("CLK_P", "CLK_N")
INVENTORY = json.dumps(dict(schema_version=1, nets=PAIR, pairs=[
    dict(net_p=PAIR[0], net_n=PAIR[1], name="CLK", source="name", convention="_P/_N")]))


class Controls(unittest.TestCase):
    def test_failure_never_means_no(self):
        for version, results in [(dp.VERSION, [set()]), (dp.VERSION, [{CONTROL}, {CONTROL}]),
                                 (dp.VERSION, [OSError("DRC failed")]), ("10.0.8", [])]:
            with self.subTest(version=version, results=results), \
                    patch.object(dp, "command", side_effect=[INVENTORY, version]), \
                    patch.object(dp, "probe", side_effect=results), contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(dp.main(["--router", "test", "board.kicad_pcb"]), 2)
                report = json.loads(out.getvalue())
                self.assertEqual(report["control"], "unknown")
                self.assertTrue(report["errors"])
                self.assertEqual(report["pairs"][0]["recognition"], "unknown")
                self.assertEqual(report["pairs"][0]["difference"], "unknown")

    def test_the_control_cannot_mask_a_real_name(self):
        inventory = json.loads(INVENTORY)
        inventory["nets"].append("hr_control_p")
        control = ("HR_CONTROL__P", "HR_CONTROL__N")
        with tempfile.TemporaryDirectory() as tmp, \
                patch.object(dp, "command", side_effect=[json.dumps(inventory), dp.VERSION]), \
                patch.object(dp, "probe", side_effect=[{control, PAIR}, set()]) as probe:
            report = dp.check(Path(tmp) / "pair.kicad_pcb", "test")
            self.assertEqual(report["control"], "verified")
            self.assertEqual(probe.call_args_list[0].args[0], [control, PAIR])

    def test_bad_scope_control_does_not_erase_recognition(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(dp, "command", side_effect=[INVENTORY, dp.VERSION]), \
                patch.object(dp, "probe", side_effect=[{CONTROL, PAIR}, set(), set()]):
            board = Path(tmp) / "pair.kicad_pcb"
            board.with_suffix(".kicad_dru").write_text(
                '(version 1)\n(rule x (layer outer) (constraint diff_pair_gap (min 0.1mm)))', encoding="utf-8")
            report = dp.check(board, "test")
            row = report["pairs"][0]
            self.assertTrue(report["errors"])
            self.assertEqual(row["recognition"], "yes")
            self.assertEqual(row["rule_scope"], [dict(rule="x", line=2, result="unknown")])

    def test_drc_must_identify_the_two_tracks(self):
        _, tracks = dp.board_text([PAIR, CONTROL], 300)
        items = [dict(uuid=uid, description=f"Track [{net}]") for uid, (_, net) in tracks.items()]
        valid = [dict(type="track_width", items=[item]) for item in items]
        for violations in ([], valid[:-1], valid + [dict(type="clearance")],
                           valid + [dict(type=dp.GAP, items=items[:1])],
                           valid + [dict(type=dp.GAP, items=items[1:3])],
                           valid + [dict(type="track_width", items=[dict(items[0], description="Track [OTHER]")])]):
            with self.subTest(violations=violations), self.assertRaises(ValueError):
                dp.gap_hits(dict(source="gap.kicad_pcb", kicad_version=dp.VERSION, violations=violations), tracks)

    def test_only_the_gap_changes(self):
        pairs = [CONTROL, ('/A/"Bus"+', '/A/"Bus"-')]
        narrow, tracks = dp.board_text(pairs, 300)
        wide, wide_tracks = dp.board_text(pairs, 500)
        self.assertEqual(tracks, wide_tracks)
        self.assertEqual(narrow.replace("5.5)", "5.7)").replace("10.5)", "10.7)"), wide)
        self.assertIn(r'(net "/A/\"Bus\"+")', narrow)

    def test_additional_candidates_never_create_intent(self):
        inventory = dict(nets=["DM", "DP", "RX_N2", "MISO", "TX_DP", "TX_DN"], pairs=[])
        rows = dp.candidates(inventory)
        self.assertEqual(inventory["pairs"], [])
        self.assertEqual([(r["net_p"], r["net_n"], r["missing"]) for r in rows],
                         [("DP", "DM", []), ("RX_P2", "RX_N2", ["RX_P2"]), ("TX_DP", "TX_DN", [])])

    def test_mates_must_share_the_complete_path(self):
        for pos, neg in (("_P", "_N"), ("_p", "_n"), ("_POS", "_NEG"), ("_pos", "_neg"),
                         ("_T", "_C"), ("_t", "_c"), ("+", "-"), ("P12", "N12")):
            with self.subTest(pos=pos):
                names = ["/A/SIG" + pos, "/B/SIG" + neg]
                rows = dp.candidates(dict(nets=names, pairs=[]))
                self.assertEqual([(r["net_p"], r["net_n"], r["missing"]) for r in rows],
                                 [(names[0], "/A/SIG" + neg, ["/A/SIG" + neg]),
                                  ("/B/SIG" + pos, names[1], ["/B/SIG" + pos])])
                for row in rows:
                    self.assertEqual((row["source"], row["difference"], row["recognition"]),
                                     ("candidate", "missing_mate", "unknown"))

    def test_dp_alternatives_and_shared_mates(self):
        for legs, expected in [
            (["DP"], [("DM", ["DM"]), ("DN", ["DN"])]),
            (["DN"], [("DN", ["DP"])]),
            (["DM"], [("DM", ["DP"])]),
            (["DN", "DM"], [("DM", ["DP"]), ("DN", ["DP"])]),
            (["DP", "DM"], [("DM", [])]),
            (["DP", "DN"], [("DN", [])]),
            (["DP", "DN", "DM"], [("DM", []), ("DN", [])]),
        ]:
            with self.subTest(legs=legs):
                stem = "/bank/A/USB_"
                nets = [stem + leg for leg in legs]
                rows = dp.candidates(dict(nets=nets, pairs=[]))
                self.assertEqual([(r["net_p"], r["net_n"], r["missing"]) for r in rows],
                                 [(stem + "DP", stem + n, [stem + m for m in missing]) for n, missing in expected])
                self.assertTrue(all(r["source"] == "candidate" for r in rows))
                self.assertEqual(rows, dp.candidates(dict(nets=nets[::-1], pairs=[])))

    def test_real_pn_match_also_suppresses_a_missing_dm(self):
        rows = dp.candidates(dict(nets=["USBDP", "USBDN"], pairs=[]))
        self.assertEqual([(r["net_p"], r["net_n"], r["missing"]) for r in rows], [("USBDP", "USBDN", [])])

    def test_shared_mate_preserves_both_sources_and_one_alternative(self):
        pair = dict(net_p="/A/X_DP", net_n="/A/X_DN", name="X", convention="_DP/_DN")
        inventory = dict(nets=["/A/X_DP", "/A/X_DN", "/A/X_DM", "/B/X_DP"],
                         pairs=[dict(pair, source="name"), dict(pair, source="explicit")])
        rows = dp.candidates(inventory)
        self.assertEqual([(r["source"], r["net_n"], r["missing"]) for r in rows],
                         [("candidate", "/A/X_DM", []), ("explicit", "/A/X_DN", []), ("name", "/A/X_DN", []),
                          ("candidate", "/B/X_DM", ["/B/X_DM"]), ("candidate", "/B/X_DN", ["/B/X_DN"])])
        self.assertEqual(inventory["pairs"], [dict(pair, source="name"), dict(pair, source="explicit")])

    def test_no_missing_mate_for_ordinary_words(self):
        nets = ["GND", "V_IN1_TEST", "SLEEP", "RETURN", "MAIN", "RESET", "VCC", "POS", "NEG", "input", "sync"]
        self.assertEqual(dp.candidates(dict(nets=nets, pairs=[])), [])


@unittest.skipUnless(LIVE, "needs KR_ROUTER and KiCad 10.0.9")
class KiCadRecognition(unittest.TestCase):
    def test_all_conventions_and_explicit_intent(self):
        # All ten native conventions, in discovery order. The expected verdict
        # comes from KiCad, independently of the name convention in HyperRoute.
        expected = [
            ("/sheet/D+", "/sheet/D-", "yes"), ("CLK_P", "CLK_N", "yes"),
            ("low_p", "low_n", "no"), ("A_POS", "A_NEG", "no"), ("b_pos", "b_neg", "no"),
            ("Y_DP", "Y_DN", "yes"), ("USB_DP", "USB_DM", "no"),
            ("X_T", "X_C", "no"), ("z_t", "z_c", "no"), ("REFP", "REFN", "yes"),
        ]
        names = [net for p, n, _ in expected for net in (p, n)]
        names += ["/bank/LANEP12", "/bank/LANEN12", "RISING", "FALLING", "ALONE_P",
                  "/A/SIG_POS", "/B/SIG_NEG", "MISS_T", "NORETURN_DN", "ALONE_DP", "Y_DM"]
        nets = "".join(f'(net {i} "{name}")\n' for i, name in enumerate(names, 1))
        properties = ""
        for name, p, n in (("user", "RISING", "FALLING"), ("declared", *PAIR), ("absent", "ALONE_P", "ALONE_N")):
            value = f'(hr_diff_pair (version 1) (name "{name}") (net_p "{p}") (net_n "{n}"))'
            properties += f'(property "hyperroute.diff_pair.{name}" {json.dumps(value)})\n'
        with tempfile.TemporaryDirectory() as tmp:
            board = Path(tmp) / "example.kicad_pcb"
            board.write_text(f'(kicad_pcb (version 20260206) (generator "test") {nets}{properties})', encoding="utf-8")
            board.with_suffix(".kicad_pro").write_text("{}", encoding="utf-8")
            board.with_suffix(".kicad_dru").write_text(
                """(version 1)
(rule "only clock" (condition "A.NetName == 'CLK_*'") (constraint diff_pair_gap (min 0.15mm)))
""", encoding="utf-8")
            before = {p.name: p.read_bytes() for p in board.parent.iterdir()}
            with contextlib.redirect_stdout(io.StringIO()) as out:
                code = dp.main([str(board), "--router", ROUTER])
            report = json.loads(out.getvalue())
            self.assertEqual(code, 0, report["errors"])
            self.assertEqual(report["control"], "verified")
            self.assertEqual(before, {p.name: p.read_bytes() for p in board.parent.iterdir()})
            missing = [(r["net_p"], r["net_n"]) for r in report["pairs"] if r["difference"] == "missing_mate"]
            self.assertEqual(missing, [("/A/SIG_POS", "/A/SIG_NEG"), ("/B/SIG_POS", "/B/SIG_NEG"),
                                       ("ALONE_DP", "ALONE_DM"), ("ALONE_DP", "ALONE_DN"),
                                       ("ALONE_P", "ALONE_N"), ("MISS_T", "MISS_C"), ("NORETURN_DP", "NORETURN_DN")])
            shared = [(r["source"], r["net_n"], r["recognition"]) for r in report["pairs"] if r["net_p"] == "Y_DP"]
            self.assertEqual(shared, [("candidate", "Y_DM", "no"), ("name", "Y_DN", "yes")])
            by_source = {(r["source"], r["net_p"]): r for r in report["pairs"]
                         if not r["missing"] or r["source"] == "explicit"}
            for p, n, verdict in expected:
                with self.subTest(p=p):
                    row = by_source["name", p]
                    self.assertEqual(row["net_n"], n)
                    self.assertEqual(row["recognition"], verdict)
                    self.assertEqual(row["difference"], "none" if verdict == "yes" else "hyperroute_only")
            self.assertEqual(by_source["candidate", "/bank/LANEP12"]["difference"], "kicad_only")
            self.assertEqual(by_source["explicit", "RISING"]["difference"], "hyperroute_only")
            self.assertEqual(by_source["explicit", "CLK_P"]["recognition"], "yes")
            self.assertEqual(by_source["explicit", "ALONE_P"]["missing"], ["ALONE_N"])
            self.assertEqual(by_source["explicit", "ALONE_P"]["recognition"], "unknown")
            for p, scope in (("CLK_P", "included"), ("/sheet/D+", "excluded"), ("USB_DP", "unknown")):
                self.assertEqual(by_source["name", p]["rule_scope"],
                                 [dict(rule="only clock", line=2, result=scope)])


if __name__ == "__main__":
    unittest.main()
