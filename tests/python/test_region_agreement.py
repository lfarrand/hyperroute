# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import region_agreement as ra


FROZEN_SHA256 = {
    "labels.json": "654710cdfd350ba5c8cf78a18477d92587711657f8dcfb85d764fd50143ee3e1",
    "buildbotics.json": "a3dfec30c4066331d88938947f7de6fe1166e8ac20d7170c3153504af2a1afcc",
    "empty.kicad_pcb": "c433c8201be94b0ae439e29da8f4f572142e5d3dfc0b33f9511c2e0728ff0747",
    "empty.svg": "6322677bbbc92839663227796ec8726e9189698205e87c3883d0452ba6071f2c",
    "mixed.kicad_pcb": "bba8f4d48715a14f65b81622e0e31869068e898b218d475d0a6695296f4bef1c",
    "motor_hbridge.kicad_pcb": "ad0b6e96efaa2c61546c286fd2b35a625be3f45d7d692004b51ade484a3ed446",
    "motor_hbridge.json": "95fff82a8524b7054d6baab4459b95e98ebed8c7f9d78f13781f2b03be722dc9",
    "motor_hbridge.svg": "4959bb60b66e2443ec57a0c4b99b17a9b8b1b84662ac0e1910115afba99c3a33",
}


class RegionAgreement(unittest.TestCase):
    def test_frozen_files_sha256(self):
        for name, expected in FROZEN_SHA256.items():
            digest = sha256((ra.LABELS / name).read_bytes()).hexdigest()
            self.assertEqual(digest, expected, f"Frozen file changed: {name}")

    def test_split_and_anchors(self):
        cases = json.loads((ra.LABELS / "labels.json").read_text(encoding="utf-8"))
        by_name = {Path(c["file"]).stem: c for c in cases}
        self.assertEqual(len(cases), 29)
        self.assertEqual(len(by_name), 29)
        self.assertEqual({c["split"] for c in cases}, {"calibration", "verification"})
        self.assertEqual({c["split"] for key, c in by_name.items() if key.startswith("fb_t2q_")},
                         {"verification"})
        self.assertEqual(by_name["flat_hierarchy"]["split"], by_name["pic_programmer"]["split"])
        motor = by_name["splitflap_driver"]
        self.assertEqual(motor["split"], "calibration")
        self.assertEqual(set(motor["channels"]), set("ABCDEF"))
        for channel, (connector, *drivers) in motor["channels"].items():
            self.assertEqual(len(drivers), 4)
            self.assertTrue(connector.startswith("J"))
            for phase in "ABCD":
                self.assertEqual(motor["nets"][f"/OUT_{channel}_PHASE_{phase}"], "switching_node")
        self.assertEqual(motor["channels"]["B"][1:], ["U2", "U2", "U6", "U6"])
        self.assertEqual(motor["channels"]["E"][1:], ["U8", "U8", "U10", "U10"])

    def test_separate_motor_verification(self):
        case = json.loads((ra.LABELS / "buildbotics.json").read_text(encoding="utf-8"))
        self.assertEqual(case["split"], "verification")
        self.assertEqual(case["source"]["sha256"],
                         "ebb04cd1dbe209d47549058fcfb60bf4d0a0e031e51e54984329804ec1b61733")
        self.assertEqual(case["driver_pins"]["outputs"], [37, 30, 28, 21])
        self.assertEqual(set(case["channels"]), set("0123"))
        logic = [case["controller"]]
        nets = {}
        # Read the switch pairs in connector pin order, not reference order.
        for key, row in enumerate(("U1 J1 Q1 Q2 Q3 Q4", "U9 J7 Q12 Q14 Q11 Q13",
                                   "U11 J8 Q16 Q18 Q15 Q17", "U12 J9 Q20 Q22 Q19 Q21")):
            channel = case["channels"][str(key)]
            self.assertEqual([channel["driver"], channel["connector"], *channel["switches"]],
                             row.split())
            self.assertEqual(case["regions"][f"motor{key}"], ["power", row])
            logic.extend(channel["buffers"])
            for signal in ("step", "dir", "cs"):
                nets[f"/Microprocessor/{signal}_{key}"] = "control_or_enable"
            for switch, pin in zip(channel["switches"], ("S1", "D1", "S1", "D1")):
                nets[f"Net-({switch}A-{pin})"] = "switching_node"
        self.assertCountEqual(logic, ["U3", "U17", "U18", "U19", "U20", "U21", "U22", "U23", "U24"])
        self.assertEqual(case["regions"]["logic"], ["digital", " ".join(logic)])
        self.assertEqual(case["nets"], nets)

    def test_missing_evidence_merged_blocks_and_unlabelled_cases(self):
        case = dict(regions={"a": ["power", "U1 U2"], "b": ["power", "U3"], "c": ["digital", "U4"]},
                    nets={"CLK": "clock_or_high_speed", "A": "unknown", "B": "power_rail", "M": "ambiguous"},
                    excluded={"J1": "ambiguous", "X1": "unknown"})
        report = dict(total_parts=7, total_nets=5, nets=[dict(name="B", role="digital_signal")],
                      regions=[dict(kind="power", member_refs=["U1", "U2", "U3", "J1", "C1"],
                                    evidence=dict(has_evidence=True)),
                               dict(kind="digital", member_refs=["U4"], evidence=dict(has_evidence=False))])
        counts, errors = ra.score(case, report)
        self.assertEqual((counts["part_ok"], counts["part"], counts["part_missing"]), (3, 4, 1))
        self.assertEqual((counts["region_ok"], counts["region_missing"]), (0, 1))
        self.assertEqual((counts["net"], counts["net_missing"], counts["net_unknown"], counts["net_ambiguous"]),
                         (2, 1, 1, 1))
        self.assertIn("region a | power U1 U2 | power U1 U2 U3", errors)
        self.assertIn("part U4 | digital | unclassified", errors)
        self.assertIn("net B | power_rail | digital_signal", errors)
        self.assertEqual(len(errors), 6)
        self.assertIn("3/4 | 0/3 | 0/2 | 7/5 | 1/1 | 1/1 | 1/1/1", ra.summary("example", "fixture", counts))
        empty_counts, _ = ra.score(dict(regions={}, nets={}, excluded={}),
                                   dict(total_parts=0, total_nets=0, nets=[], regions=[]))
        self.assertIn("| n/a | n/a | n/a |", ra.summary("none", "fixture", empty_counts))
        case["excluded"]["U2"] = "unknown"
        with self.assertRaisesRegex(ValueError, "U2"):
            ra.score(case, report)

    def test_export_and_cli_error_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            dest = Path(tmp) / "out.svg"
            bad_proc = mock.Mock(returncode=1, stderr=b"boom")
            with mock.patch.object(ra, "run_hidden", return_value=bad_proc):
                with self.assertRaisesRegex(RuntimeError, "boom"):
                    ra.export(Path("fake"), Path("board.kicad_pcb"), dest)

            def write_diff(cmd, **_kwargs):
                svg = Path(cmd[cmd.index("--floorplan-svg") + 1])
                rep = Path(cmd[cmd.index("--report") + 1])
                svg.write_bytes(b"<svg/>" if svg.name == "1.svg" else b"<svg id=\"2\"/>")
                rep.write_bytes(b"{}")
                return mock.Mock(returncode=0, stderr=b"")

            with mock.patch.object(ra, "run_hidden", side_effect=write_diff):
                with self.assertRaisesRegex(ValueError, "second export"):
                    ra.export(Path("fake"), Path("board.kicad_pcb"), dest)

            def write_non_svg(cmd, **_kwargs):
                svg = Path(cmd[cmd.index("--floorplan-svg") + 1])
                rep = Path(cmd[cmd.index("--report") + 1])
                svg.write_bytes(b"<html/>")
                rep.write_bytes(b"{}")
                return mock.Mock(returncode=0, stderr=b"")

            with mock.patch.object(ra, "run_hidden", side_effect=write_non_svg):
                with self.assertRaisesRegex(ValueError, "SVG document"):
                    ra.export(Path("fake"), Path("board.kicad_pcb"), dest)

            with mock.patch.object(ra, "export", side_effect=RuntimeError("fail")):
                with self.assertRaises(SystemExit):
                    ra.measure(Path("fake"), Path(tmp), Path(tmp),
                               [dict(file="fixture/empty.kicad_pcb", split="fixture",
                                     regions={}, nets={}, excluded={})])

            with mock.patch.object(ra, "measure") as mocked_measure,                  mock.patch.object(sys, "argv", ["region_agreement.py", "--router", "r",
                                                 "--demos", tmp, "--out", str(Path(tmp) / "out")]):
                ra.main()
                mocked_measure.assert_called_once()
                self.assertEqual(len(mocked_measure.call_args[0][3]), 30)

    def test_read_only_exports(self):
        exe = os.environ.get("KR_ROUTER")
        if not exe:
            self.skipTest("Set KR_ROUTER to the built program")
        with tempfile.TemporaryDirectory() as tmp:
            dest = Path(tmp) / "empty.svg"
            empty, digest = ra.export(exe, ra.LABELS / "empty.kicad_pcb", dest)
            self.assertEqual(empty["total_parts"], 1)
            self.assertFalse(empty["regions"][0]["evidence"]["has_evidence"])
            self.assertEqual(digest, FROZEN_SHA256["empty.svg"])
            self.assertEqual(dest.read_bytes(), (ra.LABELS / "empty.svg").read_bytes())

            # Clean-room multi-channel H-bridge / BLDC motor verification fixture.
            motor_case = json.loads((ra.LABELS / "motor_hbridge.json").read_text(encoding="utf-8"))
            motor_svg = Path(tmp) / "motor_hbridge.svg"
            motor_rep, motor_digest = ra.export(exe, ra.LABELS / "motor_hbridge.kicad_pcb", motor_svg)
            self.assertEqual(motor_digest, FROZEN_SHA256["motor_hbridge.svg"])
            self.assertEqual(motor_svg.read_bytes(), (ra.LABELS / "motor_hbridge.svg").read_bytes())
            svg_text = motor_svg.read_text(encoding="utf-8")
            for marker in ('class="back"', 'class="back dnp"', 'fill="url(#back)"',
                           'class="holes"', 'class="cutouts"', 'class="envelope"',
                           "MotorHBridge", "MotorBLDC", "Controller"):
                self.assertIn(marker, svg_text)
            motor_counts, motor_errors = ra.score(motor_case, motor_rep)
            self.assertEqual((motor_counts["part_ok"], motor_counts["part"]), (13, 13))
            self.assertEqual((motor_counts["region_ok"], motor_counts["region"]), (3, 3))
            self.assertEqual((motor_counts["net_ok"], motor_counts["net"]), (14, 14))
            self.assertEqual((motor_counts["part_ambiguous"], motor_counts["part_unknown"]), (1, 1))
            self.assertEqual(motor_counts["net_unknown"], 1)
            self.assertEqual(len(motor_errors), 0)

            # Verify 1t == 4t determinism on motor_hbridge and splitflap_driver.
            for label, board_path in (
                ("motor_hbridge", ra.LABELS / "motor_hbridge.kicad_pcb"),
                ("splitflap_driver", ra.ROOT / "bench/corpus/krt/splitflap_driver.kicad_pcb"),
            ):
                digests = {}
                for threads in (1, 4):
                    svg_p = Path(tmp) / f"{label}_{threads}t.svg"
                    rep_p = Path(tmp) / f"{label}_{threads}t.json"
                    proc = ra.run_hidden(
                        [str(exe), "--pcb-in", str(board_path), "--threads", str(threads),
                         "--floorplan-svg", str(svg_p), "--no-floorplan-signals",
                         "--report", str(rep_p)],
                        capture_output=True,
                    )
                    self.assertEqual(proc.returncode, 0, proc.stderr.decode(errors="replace"))
                    digests[threads] = (
                        sha256(svg_p.read_bytes()).hexdigest(),
                        sha256(rep_p.read_bytes()).hexdigest(),
                    )
                self.assertEqual(digests[1], digests[4], f"1t != 4t determinism mismatch on {label}")

            cases = json.loads((ra.LABELS / "labels.json").read_text(encoding="utf-8"))
            motor = next(c for c in cases if c["file"].endswith("/splitflap_driver.kicad_pcb"))
            ra.measure(exe, None, Path(tmp), [motor, motor_case])
            rows = (Path(tmp) / "results.md").read_text(encoding="utf-8")
            self.assertIn("| splitflap_driver | calibration | 16/16 | 5/5 | 53/53 | 65/83 |", rows)
            self.assertIn("| motor_hbridge | verification | 13/13 | 3/3 | 14/14 |", rows)
            self.assertIn("Verification target of 90% on labelled parts is met.", rows)
            self.assertIn("splitflap_driver.svg", (Path(tmp) / "svg.sha256").read_text(encoding="utf-8"))
            self.assertIn("<title>U10</title>", (Path(tmp) / "splitflap_driver.svg").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
