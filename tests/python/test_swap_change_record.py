# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Live KiCad 10.0.9 and offline tests for swap change records, (was_is ...),
inverse reversion, and post-apply schematic-netlist vs board parity (plan item 260)."""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

TOOLS_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "tools"))
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import kicad_noswig as noswig

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE", "0") == "1"


def _find_router():
    cand = os.environ.get("KR_ROUTER") or os.environ.get("HYPERROUTE_BIN")
    if cand and os.path.isfile(cand):
        return cand
    return None


def _has_kicad_cli():
    return shutil.which("kicad-cli") is not None


def _has_pcbnew():
    try:
        import pcbnew  # noqa: F401
        return True
    except ImportError:
        return False


def _sha256_file(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


FIXTURE_SCH = """(kicad_sch
  (version 20260101)
  (generator "eeschema")
  (generator_version "10.0")
  (uuid "11111111-1111-4111-8111-111111111111")
  (paper "A4")
  (lib_symbols
    (symbol "Test:Quad"
      (exclude_from_sim no)
      (in_bom yes)
      (on_board yes)
      (property "Reference" "U" (at 0 5 0) (effects (font (size 1.27 1.27))))
      (property "Value" "Quad" (at 0 -5 0) (effects (font (size 1.27 1.27))))
      (property "Footprint" "Test:FP4" (at 0 0 0) (effects (font (size 1.27 1.27)) hide))
      (symbol "Quad_1_1"
        (rectangle (start -5.08 5.08) (end 5.08 -5.08) (stroke (width 0.254) (type default)) (fill (type background)))
        (pin bidirectional line (at -7.62 2.54 0) (length 2.54) (name "P1" (effects (font (size 1.27 1.27)))) (number "1" (effects (font (size 1.27 1.27)))))
        (pin bidirectional line (at -7.62 -2.54 0) (length 2.54) (name "P2" (effects (font (size 1.27 1.27)))) (number "2" (effects (font (size 1.27 1.27)))))
        (pin bidirectional line (at 7.62 2.54 180) (length 2.54) (name "P3" (effects (font (size 1.27 1.27)))) (number "3" (effects (font (size 1.27 1.27)))))
        (pin bidirectional line (at 7.62 -2.54 180) (length 2.54) (name "P4" (effects (font (size 1.27 1.27)))) (number "4" (effects (font (size 1.27 1.27)))))
      )
    )
  )
  (wire (pts (xy 40.64 52.54) (xy 48.26 52.54)) (stroke (width 0) (type default)) (uuid "22222222-2222-4222-8222-222222222201"))
  (wire (pts (xy 40.64 57.62) (xy 48.26 57.62)) (stroke (width 0) (type default)) (uuid "22222222-2222-4222-8222-222222222202"))
  (wire (pts (xy 63.5 52.54) (xy 71.12 52.54)) (stroke (width 0) (type default)) (uuid "22222222-2222-4222-8222-222222222203"))
  (wire (pts (xy 63.5 57.62) (xy 71.12 57.62)) (stroke (width 0) (type default)) (uuid "22222222-2222-4222-8222-222222222204"))
  (label "D0" (at 43.18 52.54 0) (effects (font (size 1.27 1.27))) (uuid "33333333-3333-4333-8333-333333333301"))
  (label "D1" (at 43.18 57.62 0) (effects (font (size 1.27 1.27))) (uuid "33333333-3333-4333-8333-333333333302"))
  (label "D0" (at 68.58 52.54 0) (effects (font (size 1.27 1.27))) (uuid "33333333-3333-4333-8333-333333333303"))
  (label "D1" (at 68.58 57.62 0) (effects (font (size 1.27 1.27))) (uuid "33333333-3333-4333-8333-333333333304"))
  (symbol (lib_id "Test:Quad") (at 55.88 55.08 0) (unit 1) (exclude_from_sim no) (in_bom yes) (on_board yes) (dnp no)
    (uuid "44444444-4444-4444-8444-444444444401")
    (property "Reference" "U1" (at 55.88 48 0) (effects (font (size 1.27 1.27))))
    (property "Value" "Quad" (at 55.88 62 0) (effects (font (size 1.27 1.27))))
    (property "Footprint" "Test:FP4" (at 55.88 55.08 0) (effects (font (size 1.27 1.27)) hide))
    (pin "1" (uuid "55555555-5555-4555-8555-555555555501"))
    (pin "2" (uuid "55555555-5555-4555-8555-555555555502"))
    (pin "3" (uuid "55555555-5555-4555-8555-555555555503"))
    (pin "4" (uuid "55555555-5555-4555-8555-555555555504"))
    (instances (project "swap_fixture" (path "/11111111-1111-4111-8111-111111111111" (reference "U1") (unit 1))))
  )
)
"""

FIXTURE_PCB = """(kicad_pcb
  (version 20260206)
  (generator "pcbnew")
  (generator_version "10.0")
  (general (thickness 1.6))
  (paper "A4")
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (25 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (net 1 "/D0")
  (net 2 "/D1")
  (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type default)) (layer "Edge.Cuts") (uuid "66666666-6666-4666-8666-666666666601"))
  (footprint "Test:FP4"
    (layer "F.Cu")
    (uuid "77777777-7777-4777-8777-777777777701")
    (at 15 10)
    (property "Reference" "U1" (at 0 -4) (layer "F.SilkS") (uuid "77777777-7777-4777-8777-777777777702"))
    (property "Value" "Quad" (at 0 4) (layer "F.SilkS") (uuid "77777777-7777-4777-8777-777777777703"))
    (path "/44444444-4444-4444-8444-444444444401")
    (pad "1" smd rect (at -4 -2) (size 1 1) (layers "F.Cu") (net 1 "/D0") (uuid "88888888-8888-4888-8888-888888888801"))
    (pad "2" smd rect (at -4 2) (size 1 1) (layers "F.Cu") (net 2 "/D1") (uuid "88888888-8888-4888-8888-888888888802"))
    (pad "3" smd rect (at 4 -2) (size 1 1) (layers "F.Cu") (net 1 "/D0") (uuid "88888888-8888-4888-8888-888888888803"))
    (pad "4" smd rect (at 4 2) (size 1 1) (layers "F.Cu") (net 2 "/D1") (uuid "88888888-8888-4888-8888-888888888804"))
  )
)
"""

CONTRACT_JSON = json.dumps({
    "schema_version": 1,
    "groups": [
        {"name": "left_pins", "type": "pins", "ref": "U1", "pins": ["1", "2"]},
    ],
})

MOVES_JSON = json.dumps({
    "schema_version": 1,
    "moves": [
        {"from": "U1:1", "to": "U1:2"},
        {"from": "U1:2", "to": "U1:1"},
    ],
})


def _swap_left_labels_in_sch(sch_text):
    """Apply the KiCad label-swap back-annotation on the left two wires (pins 1 and 2)."""
    a = '(label "D0" (at 43.18 52.54 0)'
    b = '(label "D1" (at 43.18 57.62 0)'
    if a in sch_text and b in sch_text:
        return sch_text.replace(a, "__TMP_A__").replace(b, '(label "D0" (at 43.18 57.62 0)').replace(
            "__TMP_A__", '(label "D1" (at 43.18 52.54 0)'
        )
    a2 = '(label "D1" (at 43.18 52.54 0)'
    b2 = '(label "D0" (at 43.18 57.62 0)'
    return sch_text.replace(a2, "__TMP_A__").replace(b2, b).replace("__TMP_A__", a)


class SwapChangeRecordLiveTests(unittest.TestCase):
    def _run_router(self, args):
        router = _find_router()
        self.assertIsNotNone(router, "KR_ROUTER must point to the built hyperroute binary")
        return subprocess.run([router] + args, capture_output=True, text=True, check=False)

    def test_offline_forward_and_inverse_restore_board_bytes(self):
        router = _find_router()
        if router is None:
            self.skipTest("KR_ROUTER not set")
        with tempfile.TemporaryDirectory(prefix="hr-item260-offline-") as td:
            pcb_p = os.path.join(td, "swap_fixture.kicad_pcb")
            contract_p = os.path.join(td, "contract.json")
            moves_p = os.path.join(td, "moves.json")
            change_p = os.path.join(td, "change.json")
            swapped_p = os.path.join(td, "swapped.kicad_pcb")
            reverted_p = os.path.join(td, "reverted.kicad_pcb")
            with open(pcb_p, "w", encoding="utf-8", newline="\n") as f:
                f.write(FIXTURE_PCB)
            with open(contract_p, "w", encoding="utf-8", newline="\n") as f:
                f.write(CONTRACT_JSON)
            with open(moves_p, "w", encoding="utf-8", newline="\n") as f:
                f.write(MOVES_JSON)

            init_sha = _sha256_file(pcb_p)
            r_gen = self._run_router([
                "--input", pcb_p,
                "--swap-contract", contract_p,
                "--swap-permutation", moves_p,
                "--swap-change-record", change_p,
                "--output", swapped_p,
            ])
            self.assertEqual(r_gen.returncode, 0, r_gen.stderr)
            with open(change_p, encoding="utf-8") as f:
                rec = json.load(f)
            self.assertTrue(rec["accepted"])
            self.assertEqual(rec["kicad_version"], "10.0.9")
            self.assertEqual(rec["board_sha256_before"], init_sha)
            self.assertEqual(rec["board_sha256_after"], _sha256_file(swapped_p))
            self.assertIn("(was_is", rec["forward"]["was_is_ses"])
            self.assertIn("(pins U1-1 U1-2)", rec["forward"]["was_is_ses"])
            self.assertIn("(pins U1-2 U1-1)", rec["inverse"]["was_is_ses"])

            r_rev = self._run_router([
                "--input", swapped_p,
                "--revert-swap-record", change_p,
                "--output", reverted_p,
            ])
            self.assertEqual(r_rev.returncode, 0, r_rev.stderr)
            rev_report = json.loads(r_rev.stdout)
            self.assertTrue(rev_report["matches_expected_sha256"])
            self.assertEqual(_sha256_file(reverted_p), init_sha)

    def test_live_kicad10_netlist_parity_was_is_and_inverse_revert(self):
        router = _find_router()
        if router is None or not _has_kicad_cli():
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 requires both KR_ROUTER and kicad-cli 10.0.9")
            self.skipTest("live KiCad 10.0.9 test requires KR_ROUTER and kicad-cli")

        with tempfile.TemporaryDirectory(prefix="hr-item260-live-") as td:
            sch_p = os.path.join(td, "swap_fixture.kicad_sch")
            pcb_p = os.path.join(td, "swap_fixture.kicad_pcb")
            pro_p = os.path.join(td, "swap_fixture.kicad_pro")
            net_p = os.path.join(td, "swap_fixture.net")
            contract_p = os.path.join(td, "contract.json")
            moves_p = os.path.join(td, "moves.json")
            change_p = os.path.join(td, "change.json")
            swapped_p = os.path.join(td, "swap_fixture.swapped.kicad_pcb")
            reverted_p = os.path.join(td, "swap_fixture.reverted.kicad_pcb")

            with open(sch_p, "w", encoding="utf-8", newline="\n") as f:
                f.write(FIXTURE_SCH)
            with open(pcb_p, "w", encoding="utf-8", newline="\n") as f:
                f.write(FIXTURE_PCB)
            with open(pro_p, "w", encoding="utf-8", newline="\n") as f:
                f.write("{}\n")
            with open(contract_p, "w", encoding="utf-8", newline="\n") as f:
                f.write(CONTRACT_JSON)
            with open(moves_p, "w", encoding="utf-8", newline="\n") as f:
                f.write(MOVES_JSON)

            init_pcb_sha = _sha256_file(pcb_p)
            init_sch_sha = _sha256_file(sch_p)

            def export_netlist():
                proc = subprocess.run(
                    ["kicad-cli", "sch", "export", "netlist", "--format", "kicadsexpr", "-o", net_p, sch_p],
                    capture_output=True, text=True, check=False,
                )
                self.assertEqual(proc.returncode, 0, proc.stderr)

            # 1. Initial project passes both HyperRoute netlist comparison and Item 198 schematic parity.
            export_netlist()
            r_cmp0 = self._run_router(["--input", pcb_p, "--compare-schematic-netlist", net_p])
            self.assertEqual(r_cmp0.returncode, 0, r_cmp0.stdout + r_cmp0.stderr)
            self.assertTrue(json.loads(r_cmp0.stdout)["matched"])
            p0 = noswig.run_schematic_parity(pcb_p, require_schematic=True)
            self.assertTrue(p0["passed"], p0)

            # 2. Generate forward+inverse change record and apply forward swap to board.
            r_gen = self._run_router([
                "--input", pcb_p,
                "--swap-contract", contract_p,
                "--swap-permutation", moves_p,
                "--swap-change-record", change_p,
                "--output", swapped_p,
            ])
            self.assertEqual(r_gen.returncode, 0, r_gen.stderr)
            shutil.copyfile(swapped_p, pcb_p)

            # 3. Before schematic back-annotation, BOTH comparator and Item 198 detect the 2 pin mismatches.
            r_cmp_pre = self._run_router(["--input", pcb_p, "--compare-schematic-netlist", net_p])
            self.assertEqual(r_cmp_pre.returncode, 2, r_cmp_pre.stdout)
            pre_diff = json.loads(r_cmp_pre.stdout)
            self.assertFalse(pre_diff["matched"])
            self.assertEqual(pre_diff["difference_count"], 2)
            p_pre = noswig.run_schematic_parity(pcb_p, require_schematic=True)
            self.assertFalse(p_pre["passed"])
            self.assertEqual(p_pre["net_conflict_count"], 2)

            # 4. Route a Specctra DSN with --swap-was-is and verify KiCad 10.0.9 imports the (was_is ...) SES cleanly.
            dsn_p = os.path.join(td, "swap_fixture.dsn")
            ses_p = os.path.join(td, "swap_fixture.ses")
            if _has_pcbnew():
                import pcbnew
                b_exp = pcbnew.LoadBoard(pcb_p)
                self.assertTrue(pcbnew.ExportSpecctraDSN(b_exp, dsn_p))
                r_ses = self._run_router(["--input", dsn_p, "--output", ses_p, "--swap-was-is", change_p])
                self.assertEqual(r_ses.returncode, 0, r_ses.stderr)
                with open(ses_p, encoding="utf-8") as f:
                    ses_txt = f.read()
                self.assertIn("(was_is\n    (pins U1-1 U1-2)\n    (pins U1-2 U1-1)\n  )", ses_txt)
                b_imp = pcbnew.LoadBoard(pcb_p)
                self.assertTrue(pcbnew.ImportSpecctraSES(b_imp, ses_p))
            elif REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 requires pcbnew for ImportSpecctraSES verification")

            # 5. Apply matching schematic back-annotation: BOTH comparator and Item 198 parity pass!
            with open(sch_p, encoding="utf-8") as f:
                sch_before = f.read()
            with open(sch_p, "w", encoding="utf-8", newline="\n") as f:
                f.write(_swap_left_labels_in_sch(sch_before))
            export_netlist()
            r_cmp_post = self._run_router(["--input", pcb_p, "--compare-schematic-netlist", net_p])
            self.assertEqual(r_cmp_post.returncode, 0, r_cmp_post.stdout + r_cmp_post.stderr)
            self.assertTrue(json.loads(r_cmp_post.stdout)["matched"])
            p_post = noswig.run_schematic_parity(pcb_p, require_schematic=True)
            self.assertTrue(p_post["passed"], p_post)

            # 6. Apply the inverse record and revert schematic: project files return byte-for-byte to first state!
            r_rev = self._run_router([
                "--input", pcb_p,
                "--revert-swap-record", change_p,
                "--output", reverted_p,
            ])
            self.assertEqual(r_rev.returncode, 0, r_rev.stderr)
            shutil.copyfile(reverted_p, pcb_p)
            with open(sch_p, encoding="utf-8") as f:
                sch_swapped = f.read()
            with open(sch_p, "w", encoding="utf-8", newline="\n") as f:
                f.write(_swap_left_labels_in_sch(sch_swapped))

            self.assertEqual(_sha256_file(pcb_p), init_pcb_sha)
            self.assertEqual(_sha256_file(sch_p), init_sch_sha)
            export_netlist()
            r_cmp_rev = self._run_router(["--input", pcb_p, "--compare-schematic-netlist", net_p])
            self.assertEqual(r_cmp_rev.returncode, 0, r_cmp_rev.stdout + r_cmp_rev.stderr)
            self.assertTrue(json.loads(r_cmp_rev.stdout)["matched"])
            p_rev = noswig.run_schematic_parity(pcb_p, require_schematic=True)
            self.assertTrue(p_rev["passed"], p_rev)


if __name__ == "__main__":
    unittest.main()
