# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the dated SVGs against their source measurements and the committed copies."""

import io
import json
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from contextlib import redirect_stderr
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import qualification_graphs as charts  # noqa: E402


def labels(image):
    root = ET.fromstring(image)
    return [node.text for node in root.findall(".//{http://www.w3.org/2000/svg}text")]


class QualificationGraphs(unittest.TestCase):
    def test_artifacts_are_current_offline_and_byte_reproducible(self):
        charts.main(["--check"])
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            charts.main([], out)
            files = sorted(out.glob("*.svg"))
            self.assertEqual(len(files), 4)
            for path in files:
                image = path.read_bytes()
                self.assertEqual(image, (charts.OUT / path.name).read_bytes())
                self.assertNotIn(b"\r", image)
                self.assertNotIn(b"href=", image)
                self.assertTrue(labels(image))
            files[0].write_bytes(b"stale")
            files[1].unlink()
            err = io.StringIO()
            with redirect_stderr(err), self.assertRaises(SystemExit) as result:
                charts.main(["--check"], out)
            self.assertEqual(result.exception.code, 2)
            self.assertIn(files[0].name, err.getvalue())
            self.assertIn(files[1].name, err.getvalue())
            self.assertEqual(files[0].read_bytes(), b"stale")
            self.assertFalse(files[1].exists())

    def test_extract_matches_committed_sweeps(self):
        data = json.loads(charts.SNAPSHOT.read_bytes())
        slot1, slot2, slot3, slot4, scale = [ROOT / path for _, path in data["sources"]]

        def read(folder, name):
            return json.loads((folder / name).read_bytes())

        baseline = read(slot4, "baseline_29boards.json")
        self.assertEqual(data["revision"], baseline["commit"])
        boards = []
        for board in baseline["boards"]:
            k = board["kicad"]
            boards.append([board["suite"], board["board"], k["kicad_routed"], k["kicad_connections"],
                           k["new_violations"], board["wall_s"], k["kicad_vias"], board["expansions"]])
        self.assertEqual(data["boards"], boards)

        spice = read(slot1, "item639_spice_arena.json")["cases"]["100000_tran"]["summary"]
        video = read(slot2, "item291_corridor_profile.json")["boards"]["video"]["variants"]
        thermal = read(slot4, "items_96_745_819_958.json")["item96"]["thermal_placement_superposition_2000p"]
        workloads = {}
        for file, key in [("items_832_833_zen5_rdna4.json", "zen5_workloads"),
                          ("items_212_213_216.json", "workloads"),
                          ("items_870_871_studio_rt.json", "render_workloads")]:
            for row in read(slot3, file)[key]:
                workloads[row["workload"]] = row["arms"]

        def medians(name, *arms):
            return [workloads[name][arm]["timing"]["median_ms"] for arm in arms]

        self.assertEqual([[slot, item, ref, test] for slot, item, _, ref, test in data["screens"]], [
            [1, 639, spice["0"]["median_ms"], spice["16"]["median_ms"]],
            [2, 291, video["default"]["wall_median_ms"], video["corridor"]["wall_median_ms"]],
            [3, 833, *medians("item833_zen5_spatial_compact_2M", "scalar", "avx512")],
            [3, 216, *medians("item216_amd_clearance_large_16k_x_4k", "cpu", "gpu_vulkan")],
            [3, 213, *medians("item213_zerocopy_wave_ring_large_256x256x4", "cpu", "gpu_hip")],
            [3, 212, *medians("item212_exact_raster_large_512x512x4", "cpu", "gpu_hip")],
            [4, 96, thermal["1t"]["timing_ms"]["median"], thermal["16t"]["timing_ms"]["median"]],
        ])
        self.assertEqual([data["studio_2048x1400_256spp_ms"]],
                         medians("item870_studio_2048x1400_256spp_gpu_gate", "gpu_vulkan_256spp"))

        scaling = []
        for row in read(scale, "results.json")["rows"]:
            runs = row["runs"]
            routed, = {run["routed"] for run in runs}
            single, = [run["peak_rss_mib"] for run in runs if run["threads"] == 1]
            peak = max(run["peak_rss_mib"] for run in runs if run["threads"] == 4)
            scaling.append([row["scale"], row["connections"], routed, single, peak, row["grid_um"]])
        self.assertEqual(data["scaling"], scaling)

    def test_default_counts_match_the_two_history_records(self):
        data = json.loads(charts.SNAPSHOT.read_bytes())
        for suite, series, prefix in [("demo", "pc", "0038"), ("krt", "krt-boards", "0032")]:
            record, = (ROOT / "bench/history" / series).glob(prefix + "_*.json")
            old = json.loads(record.read_bytes())["routers"]["hyperroute"]
            self.assertCountEqual([(b["board"], b["routed"], b["connections"], b["new_violations"], b["vias"])
                                   for b in old],
                                  [(r[1], r[2], r[3], r[4], r[6]) for r in data["boards"] if r[0] == suite])
        values = labels(charts.baseline(data))
        for value in ("156.08 s", "309.63 s", "465.71 s", "6,729 / 7,523", "15/29", "794"):
            self.assertIn(value, values)
        self.assertEqual(values.count("0"), 3)

    def test_ratios_keep_the_slowdown_and_rt_uses_absolute_time(self):
        data = json.loads(charts.SNAPSHOT.read_bytes())
        values = labels(charts.screens(data))
        self.assertEqual([s for s in values if s.endswith("×")],
                         ["10.52×", "0.87×", "9.84×", "18.00×", "16.94×", "9.30×", "10.05×"])
        self.assertIn("2.884 s", values[-1])
        values = labels(charts.metal())
        self.assertEqual([s for s in values if s.endswith("×")],
                         ["1.11×", "1.21×", "1.09×", "1.23×", "1.10×", "1.23×"])
        self.assertEqual(values.count("128 × 128 × 64"), 2)
        self.assertEqual(values.count("129 × 129 × 65"), 1)

    def test_missing_or_different_fields_do_not_produce_a_ratio(self):
        with patch.object(Path, "read_bytes", return_value=b'{"samples": []}'):
            with self.assertRaisesRegex(ValueError, "five matching"):
                charts.field_times("incomplete", "large")

    def test_scaling_uses_peak_four_thread_rss_without_elapsed_times(self):
        values = labels(charts.scaling(json.loads(charts.SNAPSHOT.read_bytes())))
        self.assertIn("46,656", values)
        self.assertIn("9,124.14", values)
        self.assertEqual(values.count("32×"), 2)
        self.assertFalse(any(s.endswith(" s") for s in values))


if __name__ == "__main__":
    unittest.main()
