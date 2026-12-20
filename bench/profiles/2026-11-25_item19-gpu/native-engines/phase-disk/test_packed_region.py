# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from packed_region_evidence import ROOT, study
from packed_region_study import prepare
from test_backward_global import logical_report, session_hash
from clock_modes import window_modes
from handoff_budget import source_windows
from mode_coverage import checked_windows


class PackedRegionTests(unittest.TestCase):
    def test_both_complete_prefixes(self):
        with ZipFile(ROOT / "m4-backward-packed-rows.zip") as a:
            rows = study(a.read, a.read("audit/checks/video-0-metal.log").decode())
            self.assertEqual(as_csv(rows), (ROOT / "backward-packed-rows-runs.csv").read_text())
            self.assertEqual(as_csv(rows), a.read("prefixes.csv").decode())
            for window, count in ((20413, 24), (20818, 25)):
                parts = [r for r in rows if r["window"] == window]
                self.assertEqual(len(parts), count)
                self.assertEqual(sum(r["settled"] for r in parts), 256)

    def test_source_settings_and_route(self):
        with (ZipFile(ROOT / "m4-backward-packed-rows.zip") as a,
              ZipFile(ROOT / "m4-backward-regions.zip") as prior, TemporaryDirectory() as tmp):
            pins = json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(), [*pins, "archive-sha256.json"])
            for name, digest in pins.items():
                self.assertEqual(sha256(a.read(name)).hexdigest(), digest, name)
            root = Path(tmp)
            src = root / "src"
            src.mkdir()
            for name in ("resident_regions.hpp", "backward_patch.mm"):
                (src / name).write_bytes(prior.read("audit/source/src/" + name))
            prepare(root)
            for f in src.iterdir():
                self.assertEqual(f.read_bytes(), a.read("audit/source/src/" + f.name))
            log = a.read("audit/checks/video-0-metal.log").decode().splitlines()
            self.assertEqual(log.count("hr_backward_device Apple M4 Pro"), 1)
            self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
            self.assertEqual(a.read("corners.sha256"), prior.read("corners.sha256"))
            for name in ("audit/imports/video.json", "audit/imports/checked.json"):
                self.assertEqual(json.loads(a.read(name)), json.loads(prior.read(name)))
            ses = root / "video.ses"
            ses.write_bytes(a.read("audit/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(ses), json.loads(a.read("audit/imports/video.json"))["session"])
            name = "audit/checks/video-0-metal.json"
            rep = json.loads(a.read(name))
            self.assertEqual(logical_report(rep), logical_report(json.loads(prior.read(name))))
            n = sum(p["seconds"] for p in rep["phases"] if p["phase"].startswith("negotiate "))
            s, = [p["seconds"] for p in rep["phases"] if p["phase"] == "second chance"]
            self.assertEqual(json.loads(a.read("route.json")), dict(negotiation_s=n, second_chance_s=s,
                             combined_s=n+s, router_s=rep["seconds"], whole_s=json.loads(a.read("process.json"))["wall_ns"]/1e9))

    def test_occupancy_destinations_and_field_encodings(self):
        import struct
        from packed_region_evidence import unpack
        from spatial_refill import RegionStore

        def check(data, ids):
            store = RegionStore()
            wire = struct.pack(f"<{len(data)}I", *data)
            unpack(wire, store, [[], [], [], [], ids])
            return [int.from_bytes(store.tables[4][i], "little") for i in ids]

        dest = 100
        ids = [dest, dest+1, dest+2]
        for mode, payload, expected in (
                (0, [], [0, 0, 0]), (1, [42], [42]*3), (2, [3, 5, 8], [3, 5, 8]),
                (3, [2, 10, 36], [10, 11, 12]), (3, [33, 18, 2, 0, 9], [18, 9, 18])):
            self.assertEqual(check([1, dest, 0, (mode<<10) | (4<<7) | 3, *payload], ids), expected)
        fmt = (4<<7) | 3
        for packet in ([1, dest+1, 0, fmt], [0], [2, dest, 0, fmt, dest, 0, fmt],
                       [1, dest, 0, fmt | (3<<10), 33, 0, 8, 0],
                       [1, dest, 0, fmt | (3<<10), 34, 0]):
            with self.assertRaises(ValueError):
                check(packet, ids)
