# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline checks for the item 217 M1 Max placement record."""
import hashlib
import itertools
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SWEEPS = ROOT / "bench/sweeps"
REUSE = ROOT / "tests/fixtures/reuse-target.kicad_pcb"
M5 = SWEEPS / "2026-12-29_item217-m5max-metal-placer/results.json"
M1 = SWEEPS / "2026-12-30_item217-m1max-metal-placer/results.json"


def dense_board():
    """Keep the two locked headers and stage 18 parts outside a 12 x 11 mm outline."""
    text = REUSE.read_text(encoding="utf-8")
    text = text.replace("(end 80 60)", "(end 62 31)")
    text = text.replace("(at 55 55 90)", "(at 55 29 90)").replace("(at 55 25 90)", "(at 55 22 90)")
    start = text.index('  (footprint "Test:TestPoint"')
    template = text[start:text.rindex(")")]
    copies = []
    for i in range(16):
        part = template.replace('024"', f'{24 + i:03d}"').replace('"TP1"', f'"TP{i + 1}"')
        if i % 2:
            part = part.replace('"VCC"', '"GND"')
        copies.append(part)
    return (text[:start] + "".join(copies) + ")\n").encode()


def inspect_pcb(path):
    """Measure written poses separately from the copper and the native legality report."""
    sys.path.insert(0, str(ROOT / "tools"))
    try:
        import placement_eval as pe
    finally:
        sys.path.pop(0)

    board = pe.parse_kicad_pcb(path.read_text(encoding="utf-8"))
    poses = []
    boxes = []
    overhangs = []
    outside = 0
    for fp in sorted(board.footprints, key=lambda part: part.ref):
        if not fp.courtyards or not fp.pads:
            raise ValueError(f"Missing courtyard or pads on {fp.ref}")
        poses.append([fp.ref, fp.layer, fp.x_mm, fp.y_mm, fp.angle_deg])
        boxes.append(pe._channel_box(fp, fp.x_mm, fp.y_mm, fp.angle_deg))
        if not pe._channel_inside(boxes[-1][1], board.outline_edges):
            overhangs.append(fp.ref)
        # Decision 35 counts a part as off board if any of its pads crosses the edge.
        for pad in fp.pads:
            if pad.pad_angle_deg % 90:
                raise ValueError("The fixture requires quarter-turn pads")
            w, h = pad.size_x_mm, pad.size_y_mm
            if pad.pad_angle_deg % 180:
                w, h = h, w
            x, y = pad.board_x_mm, pad.board_y_mm
            if not pe._channel_inside((x - w/2, y - h/2, x + w/2, y + h/2), board.outline_edges):
                outside += 1
                break
    return {
        "parts": len(poses),
        "placement_sha256": hashlib.sha256(json.dumps(poses, separators=(",", ":")).encode()).hexdigest(),
        "courtyard_overlaps": sum(pe._channel_overlap(a, b) for a, b in itertools.combinations(boxes, 2)),
        "out_of_bounds": outside,
        "courtyard_overhangs": overhangs,
    }


class M1MaxRecord(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = json.loads(M1.read_bytes())
        cls.boards = cls.record["boards"]
        cls.reference = json.loads(M5.read_bytes())

    def test_inputs_and_machine(self):
        record = self.record
        self.assertEqual(record["schema_version"], 1)
        self.assertEqual(record["base"], "2829a362f608ff4308aba81e9cd347aa33ee9af8")
        self.assertEqual(record["device"], "Apple M1 Max")
        self.assertEqual(record["driver"], "Version 27.3.1 (Build 26C91)")
        self.assertEqual(record["kicad"], "10.0.9")
        self.assertEqual(record["kicad"], self.reference["kicad"])
        self.assertEqual(record["machine_state"], "in use")
        self.assertIs(record["unstripped_demo_refused"], True)
        self.assertEqual(record["settings"], dict(place="all", place_rounds=1, seed=1, threads=1, starts=8))
        self.assertEqual(set(self.boards), {"reuse-target", "ecc83-pp", "dense"})
        self.assertEqual(self.boards["reuse-target"]["input_sha256"], hashlib.sha256(REUSE.read_bytes()).hexdigest())
        self.assertEqual(self.boards["dense"]["input_sha256"], hashlib.sha256(dense_board()).hexdigest())
        self.assertRegex(self.boards["ecc83-pp"]["project_sha256"], r"^[a-f0-9]{64}$")

    def test_dense_input_exercises_both_geometry_checks(self):
        with tempfile.TemporaryDirectory() as work:
            board = Path(work) / "dense.kicad_pcb"
            board.write_bytes(dense_board())
            info = inspect_pcb(board)
        self.assertEqual(info["parts"], 20)
        self.assertEqual(info["out_of_bounds"], 18)
        self.assertEqual(info["courtyard_overlaps"], 120)

    def hashes(self, row):
        keys = ("placement_sha256", "pcb_sha256", "report_sha256")
        for key in keys:
            self.assertRegex(row[key], r"^[0-9a-f]{64}$")
        return {key: row[key] for key in keys}

    def test_default_and_metal_repeats(self):
        for name, board in self.boards.items():
            with self.subTest(board=name):
                self.assertNotIn("gpu_placement", board["cpu_default"])
                self.assertEqual(board["portable_default"], self.hashes(board["cpu_default"]))
                metal = board["metal"]
                hashes = self.hashes(metal)
                self.assertEqual(board["metal_runs"], [hashes] * 5)
                self.assertEqual(board["metal_four_threads"], hashes)
                gpu = metal["gpu_placement"]
                self.assertEqual(gpu["device"], self.record["device"])
                self.assertEqual(gpu["driver"], self.record["driver"])
                self.assertEqual(gpu["variant"], "metal-grid-lse")
                self.assertEqual((gpu["fallback_reason"], gpu["error"]), ("", ""))
                self.assertEqual((gpu["starts"], gpu["scored"]), (8, 8))
                self.assertIn(gpu["selected_start"], range(8))
                self.assertEqual(gpu["routed_connections"], metal["connections_routed"])
                self.assertEqual(gpu["total_connections"], metal["connections"])
                self.assertEqual(gpu["vias"], metal["vias"])
                self.assertAlmostEqual(gpu["wirelength_um"] / 1000, metal["total_length_mm"], places=4)
                self.assertAlmostEqual(board["hpwl_delta_mm"], metal["hpwl_mm"] - board["cpu_default"]["hpwl_mm"])

    def test_placement_and_routing(self):
        for name, parts, connections in (("reuse-target", 5, 3), ("ecc83-pp", 15, 20), ("dense", 20, 18)):
            for arm in ("cpu_default", "metal"):
                with self.subTest(board=name, arm=arm):
                    row = self.boards[name][arm]
                    self.assertEqual(row["parts"], parts)
                    self.assertIs(row["placement_legal"], True)
                    overhangs = ["P1", "P2", "P3", "P4"] if name == "ecc83-pp" else []
                    self.assertEqual(row["courtyard_overhangs"], overhangs)
                    for key in ("courtyard_overlaps", "out_of_bounds", "placement_violations",
                                "verifier_violations", "kicad_violations", "kicad_unconnected_items"):
                        self.assertIs(type(row[key]), int, key)
                        self.assertEqual(row[key], 0, key)
                    self.assertEqual(row["connections_routed"], connections)
                    self.assertEqual(row["connections"], connections)
                    for key in ("hpwl_mm", "total_length_mm", "expansions"):
                        self.assertGreater(row[key], 0, key)

    def test_shared_boards_against_m5_record(self):
        self.assertEqual(self.record["m5_reference"], {k: self.reference[k] for k in ("base", "compiler", "kicad")})
        self.assertIsNone(self.boards["dense"]["m5_metal"])
        for name in ("reuse-target", "ecc83-pp"):
            with self.subTest(board=name):
                board, ref = self.boards[name], self.reference[name]
                self.assertEqual(board["input_sha256"], ref["input_sha256"])
                for key, value in ref["baseline"].items():
                    self.assertEqual(board["cpu_default"][key], value, key)
                self.assertEqual(board["m5_metal"], ref["metal_1"])
                # These two boards matched across devices. Other inputs need not.
                for key, value in ref["metal_1"].items():
                    if key not in ("gpu_placement", "report_sha256"):
                        self.assertEqual(board["metal"][key], value, key)
                for key, value in ref["metal_1"]["gpu_placement"].items():
                    if key not in ("device", "driver"):
                        self.assertEqual(board["metal"]["gpu_placement"][key], value, key)


if __name__ == "__main__":
    unittest.main()
