#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the native board reader and the results of each readback (item 145)."""
from contextlib import redirect_stderr
from dataclasses import dataclass
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = Path(__file__).resolve().parents[1] / "fixtures"
FUZZ_DIR = ROOT / "fuzz"
BOARDS = (
    "arc-pair.kicad_pcb",
    "reuse-reference.kicad_pcb",
    "reuse-target.kicad_pcb",
    "native-stackup-vias-zones.kicad_pcb",
)
READBACKS = ["readback unchanged", "readback edit 0", "readback edit 1", "readback edit 2"]
REFUSAL = "refused kicad_sch"


def supported_kicad(version):
    """Ubuntu adds a package revision to the upstream build number."""
    return version == "10.0.9" or version.startswith(("10.0.9-", "10.0.9+"))


@dataclass
class Results:
    attempted: int = 0
    readbacks: int = 0
    expected_refusals: int = 0
    invariant_failures: int = 0
    crashes: int = 0
    skipped: int = 0

    def record(self, name, returncode, events):
        self.attempted += 1
        expected = [REFUSAL] if name == "--refusal" else READBACKS
        if returncode or events != expected:
            if returncode < 0 or returncode >= 0x80000000:
                self.crashes += 1
            else:
                self.invariant_failures += 1
            return False
        if name == "--refusal":
            self.expected_refusals += 1
        else:
            self.readbacks += len(events)
        return True

    def passed(self):
        return (self.readbacks > 0 and self.readbacks == len(BOARDS) * len(READBACKS)
                and self.expected_refusals == 1
                and self.invariant_failures == self.crashes == self.skipped == 0)


def run_suite(driver, directory):
    """Count a board only after all of its writes pass."""
    results = Results()
    for name in (*BOARDS, "--refusal"):
        arg = name if name == "--refusal" else directory / name
        if name != "--refusal" and not arg.is_file():
            print(f"Missing board: {arg}", file=sys.stderr)
            results.skipped += 1
            continue
        try:
            result = subprocess.run([driver, arg], capture_output=True, text=True, timeout=30)
        except subprocess.TimeoutExpired:
            print(f"{name}: timeout", file=sys.stderr)
            results.record(name, 1, [])
            continue
        if not results.record(name, result.returncode, result.stdout.splitlines()):
            print(f"{name}: exit {result.returncode}\n{result.stdout}{result.stderr}", file=sys.stderr)
    return results


class NativeBoardChecks(unittest.TestCase):
    def test_kicad_package_versions(self):
        for version in ("10.0.9", "10.0.9-10.0.9~ubuntu24.04.1", "10.0.9+dfsg1"):
            self.assertTrue(supported_kicad(version), version)
        for version in ("", "10.0.8", "10.0.90", "10.0.9rc1", "10.0.10-1", "11.0.0"):
            self.assertFalse(supported_kicad(version), version)

    def test_thermal_family_controls(self):
        source = FUZZ_DIR / "kicad_pcb_corpus/05_thermal_family.kicad_pcb"
        text = source.read_text(encoding="utf-8")
        for old, new, field in (
            ("(front yes)", "(front no)", "via tenting"),
            ("(back no)", "(back yes)", "via tenting"),
            ("via micro", "via blind", "via"),
            ('"In2.Cu" "B.Cu"', '"In1.Cu" "B.Cu"', "via"),
            ('"F.Cu" "In1.Cu" "B.Cu"', '"F.Cu" "B.Cu"', "zone"),
            ("(priority 3)", "(priority 0)", "zone"),
            ("connect_pads thru_hole_only", "connect_pads yes", "zone"),
            ("thermal_gap 0.35", "thermal_gap 0.25", "zone"),
            ("thermal_bridge_width 0.4", "thermal_bridge_width 0.5", "zone"),
            ("thermal_gap 0.2", "thermal_gap 0.1", "pad on U1"),
            ("thermal_bridge_width 0.3", "thermal_bridge_width 0.1", "pad on U1"),
        ):
            with self.subTest(old=old), tempfile.TemporaryDirectory() as temp:
                self.assertIn(old, text)
                changed = Path(temp) / "changed.kicad_pcb"
                changed.write_text(text.replace(old, new, 1), encoding="utf-8")
                result = subprocess.run([DRIVER, source, changed], capture_output=True,
                                        text=True, timeout=30)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn("readback mismatch: " + field, result.stderr)

    def test_layer_edits(self):
        from native_board_geometry import check_layers
        check_layers(DRIVER)

    def test_stackup_vias_zones_edits(self):
        from native_board_geometry import check_stackup_vias_zones
        check_stackup_vias_zones(DRIVER)

    def test_placement_edits(self):
        from native_board_geometry import check_geometry
        for side in ("front", "back"):
            with self.subTest(side=side):
                check_geometry(DRIVER, side)

    def test_placement_controls(self):
        from native_board_geometry import BEFORE, compare
        original = (FIXTURES / "native-back.kicad_pcb").read_text(encoding="utf-8")
        for old, new, item in (
            ("(at 1 1.5 -90)", "(at 1 2 -90)", "pad U1 2"),
            ('(net "RETURN")', '(net "SENSE")', "pad J1 2"),
            ("(width 0.25)", "(width 0.3)", "segment SENSE"),
        ):
            with self.subTest(item=item), tempfile.TemporaryDirectory() as temp:
                changed = Path(temp) / "changed.kicad_pcb"
                self.assertIn(old, original)
                changed.write_text(original.replace(old, new, 1), encoding="utf-8")
                result = subprocess.run([DRIVER, "--geometry", changed], capture_output=True,
                                        text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stderr)
                with self.assertRaisesRegex(ValueError, item):
                    compare("control", BEFORE["back"], result.stdout.splitlines())

    def test_stackup_vias_zones_controls(self):
        source = FIXTURES / "native-stackup-vias-zones.kicad_pcb"
        text = source.read_text(encoding="utf-8")
        for old, new, field in (
            ("(drill 0.4)", "(drill 0.45)", "via"),
            ('(via blind (at 10 7) (size 0.6) (drill 0.3) (layers "F.Cu" "In1.Cu")',
             '(via blind (at 10 7) (size 0.6) (drill 0.3) (layers "F.Cu" "In2.Cu")', "via"),
            ('(via blind (at 14 7) (size 0.5) (drill 0.25) (layers "In1.Cu" "In2.Cu")',
             '(via blind (at 14 7) (size 0.55) (drill 0.25) (layers "In1.Cu" "In2.Cu")', "via"),
            ("(priority 1)", "(priority 2)", "zone"),
            ("(clearance 0.2)", "(clearance 0.25)", "zone"),
            ("(xy 3 10)", "(xy 4 10)", "zone"),
            ("(xy 4 11)", "(xy 5 11)", "zone"),
            ("(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) "
             "(copperpour not_allowed) (footprints allowed))", "", "zone"),
            ("(thickness 0.035)", "(thickness 0.07)", "stackup"),
            ("(epsilon_r 4.2)", "(epsilon_r 4.6)", "stackup"),
            ('(material "FR4")', '(material "RO4350B")', "stackup"),
            ("(thickness 0.015)", "(thickness 0.02)", "stackup"),
        ):
            with self.subTest(old=old), tempfile.TemporaryDirectory() as temp:
                self.assertIn(old, text)
                changed = Path(temp) / "changed.kicad_pcb"
                changed.write_text(text.replace(old, new, 1), encoding="utf-8")
                result = subprocess.run([DRIVER, source, changed], capture_output=True,
                                        text=True, timeout=30)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn("readback mismatch: " + field, result.stderr)

    def test_fuzz_dictionary_and_corpus(self):
        dict_file = FUZZ_DIR / "kicad_pcb.dict"
        self.assertTrue(dict_file.is_file(), f"Missing dictionary: {dict_file}")
        dict_text = dict_file.read_text(encoding="utf-8")
        for token in ('"kicad_pcb"', '"stackup"', '"dielectric"', '"via"', '"blind"', '"zone"',
                      '"keepout"', '"filled_polygon"', '"backdrill"', '"addsublayer"', '"tenting"',
                      '"front"', '"back"', '"micro"', '"thermal_gap"', '"thermal_bridge_width"'):
            self.assertIn(token, dict_text)

        corpus_dir = FUZZ_DIR / "kicad_pcb_corpus"
        seeds = sorted(corpus_dir.glob("*.kicad_pcb"))
        self.assertGreaterEqual(len(seeds), 7)
        valid_count = 0
        refusal_count = 0
        for seed in seeds:
            with self.subTest(seed=seed.name), tempfile.TemporaryDirectory() as temp:
                copies = Path(temp) / "edits"
                result = subprocess.run([DRIVER, "--copies", seed, copies], capture_output=True,
                                        text=True, timeout=30)
                if "refusal" in seed.name:
                    self.assertEqual(result.returncode, 3, result.stderr)
                    if "version" in seed.name:
                        self.assertIn("version", result.stderr)
                        self.assertIn("invalid_header", result.stderr)
                    else:
                        self.assertIn("kicad_sch", result.stderr)
                    refusal_count += 1
                else:
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stdout.splitlines(), READBACKS)
                    valid_count += 1
        print(f"Native seeds: attempted={len(seeds)} readbacks={valid_count * len(READBACKS)} "
              f"expected_refusals={refusal_count}", flush=True)
        self.assertGreaterEqual(valid_count, 5)
        self.assertGreaterEqual(refusal_count, 2)

    def test_readbacks(self):
        results = run_suite(DRIVER, FIXTURES)
        print(results, flush=True)
        self.assertTrue(results.passed())

    def test_missing_input(self):
        with tempfile.TemporaryDirectory() as empty, redirect_stderr(io.StringIO()) as errors:
            results = run_suite(DRIVER, Path(empty))
        for name in BOARDS:
            self.assertIn(name, errors.getvalue())
        self.assertEqual(results.skipped, len(BOARDS))
        self.assertFalse(results.passed())

    def test_no_readbacks(self):
        results = Results()
        self.assertTrue(results.record("--refusal", 0, [REFUSAL]))
        self.assertFalse(results.passed())
        self.assertFalse(results.record(BOARDS[0], 0, []))
        self.assertEqual(results.readbacks, 0)
        self.assertEqual(results.invariant_failures, 1)

    def test_incomplete_or_incorrect_report(self):
        for code, events in ((0, READBACKS[:-1]), (0, READBACKS + ["mismatch"]),
                             (0, [REFUSAL]), (1, READBACKS), (-1, READBACKS)):
            with self.subTest(code=code, events=events):
                results = Results()
                self.assertFalse(results.record(BOARDS[0], code, events))
                self.assertEqual(results.crashes, int(code < 0))
                self.assertFalse(results.passed())

    def test_public_board_features(self):
        original = (FIXTURES / BOARDS[0]).read_text(encoding="utf-8")
        setup = """(setup (stackup
            (layer "F.Mask" (type "Top Solder Mask") (thickness 0.01))
            (layer "F.Cu" (type "copper") (thickness 0.035))
            (layer "dielectric 1" (type "core") (material "FR4") (thickness 1.53))
            (layer "B.Cu" (type "copper") (thickness 0.035))))"""
        extra = """
            (property "Project" "keep")
            (property "Revision" "old")
            (via (at 9 14) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net "DP_P"))
            (zone (net "DP_P") (layer "F.Cu")
                (polygon (pts (xy 6 11) (xy 15 11) (xy 15 16)))
                (filled_polygon (layer "F.Cu") (pts (xy 7 12) (xy 14 12) (xy 14 15))))
        )"""
        text = original.replace("(setup (pad_to_mask_clearance 0))", setup).rstrip()[:-1] + extra
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / "source.kicad_pcb"
            source.write_text(text, encoding="utf-8")
            copies = Path(temp) / "copies"
            args = [DRIVER, "--copies", source, copies]
            result = subprocess.run(args, capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.splitlines(), READBACKS)
            for mode in range(3):
                saved = (copies / f"{mode}.kicad_pcb").read_text(encoding="utf-8")
                self.assertIn('(property "Project" "keep")', saved)
                self.assertIn(f"(zone_connect {mode})", saved)
            missing = subprocess.run(args[:-1], capture_output=True, text=True, timeout=30)
            self.assertEqual(missing.returncode, 2)
            self.assertIn("Usage:", missing.stderr)
            again = subprocess.run(args, capture_output=True, text=True, timeout=30)
            self.assertEqual(again.returncode, 1)
            self.assertIn("already exists", again.stderr)
            self.assertEqual(source.read_text(encoding="utf-8"), text)
            for old, new, field in (
                ("0.035", "0.045", "stackup"),
                ("FR4", "FR5", "stackup"),
                ("0.01", "0.02", "stackup"),
                ("drill 0.4", "drill 0.5", "via"),
                ("xy 6 11", "xy 8 11", "zone"),
                ("xy 14 12", "xy 13 12", "zone"),
            ):
                with self.subTest(old=old):
                    changed = Path(temp) / "changed.kicad_pcb"
                    changed.write_text(text.replace(old, new), encoding="utf-8")
                    result = subprocess.run([DRIVER, source, changed], capture_output=True,
                                            text=True, timeout=30)
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertIn("readback mismatch: " + field, result.stderr)

    def test_refused_copy_names_the_token(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / "wrong.kicad_pcb"
            source.write_text("(kicad_sch)", encoding="utf-8")
            result = subprocess.run([DRIVER, "--copies", source, Path(temp) / "copies"],
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 3)
            self.assertIn("kicad_sch", result.stderr)

    def test_changed_models(self):
        source = FIXTURES / BOARDS[0]
        text = source.read_text(encoding="utf-8")
        # Test both a new net and a reassignment that keeps the net table intact.
        for old, new, field in (
            ('(net "DP_N")', '(net "ALT")', "net"),
            ('(net "DP_N")', '(net "DP_P")', "segment"),
            ('(at 0 0.6)', '(at 0 0.7)', "pad on U2"),
            ('(mid 10 12)', '(mid 10 13)', "arc"),
        ):
            with self.subTest(field=field), tempfile.TemporaryDirectory() as temp:
                before, found, after = text.rpartition(old)
                self.assertTrue(found)
                changed = Path(temp) / "changed.kicad_pcb"
                changed.write_text(before + new + after, encoding="utf-8")
                result = subprocess.run([DRIVER, source, changed], capture_output=True,
                                        text=True, timeout=30)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn("readback mismatch: " + field, result.stderr)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("Supply the path to fuzz_kicad_pcb.")
    DRIVER = sys.argv.pop(1)
    unittest.main()
