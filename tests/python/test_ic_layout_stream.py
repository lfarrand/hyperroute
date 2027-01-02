#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Independent Python verification tests for HyperRoute Item 1077 GDSII and OASIS streams.

Builds/locates the `hyperroute` CLI binary, exports a full hierarchical analog IC layout to both
GDSII (.gds) and OASIS (.oas) via `--export-ic-stream`, verifies with `--verify-ic-stream`, and
cross-checks byte-for-byte geometry, grid, hierarchy, labels, AREF/OASIS repetitions, transforms,
top cell, and `stream_sha256` using independent readers (`gdstk` and `klayout.db`).
"""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import verify_ic_stream as vis  # noqa: E402


def find_hyperroute_bin() -> str | None:
    env_bin = os.environ.get("HYPERROUTE_BIN")
    if env_bin and os.path.isfile(env_bin):
        return env_bin
    for rel in (
        "build/hyperroute",
        "build-werror/hyperroute",
        "build-cov/hyperroute",
        "build/Release/hyperroute",
        "build/hyperroute.exe",
    ):
        cand = os.path.join(ROOT, rel)
        if os.path.isfile(cand):
            return cand
    return None


def make_synthetic_layout_json(pdk_manifest_rel: str) -> dict:
    """Create a rich, on-grid hierarchical kr.analog-ic-layout.v1 JSON document exercising:
    - Hierarchical subcells (diff_pair instantiated in ota_top with MY and R90 transforms)
    - Active + dummy PCell devices with D4 orientations (R0, MY, R90, MX)
    - Multi-cut contact arrays (rows=2, cols=3 -> AREF / OASIS repetition)
    - Multi-layer Manhattan metal routes (met1, met2 -> PATH)
    - Cell ports + device terminal net labels (-> TEXT)
    - Exact 5 DBU manufacturing grid at 1000 DBU/um on pdk_synth180.
    """
    return {
        "schema": "kr.analog-ic-layout.v1",
        "name": "py_independent_stream_ota",
        "pdk_id": "synthfoundry-open180-1.0.0-1p5m",
        "pdk_manifest": pdk_manifest_rel,
        "schematic_path": "",
        "schematic_name": "ota_py_test",
        "schematic_revision_sha256": "a" * 64,
        "dbu_per_um": 1000,
        "grid_step_dbu": 5,
        "top_cell": "ota_top",
        "cells": [
            {
                "name": "diff_pair",
                "boundary": {"x1": 0, "y1": 0, "x2": 6000, "y2": 4000},
                "ports": [
                    {
                        "name": "INP",
                        "net": "INP",
                        "layer_purpose": {"layer": "met1", "purpose": "drawing"},
                        "bbox": {"x1": 200, "y1": 1800, "x2": 600, "y2": 2200},
                        "is_port": True,
                    },
                    {
                        "name": "INN",
                        "net": "INN",
                        "layer_purpose": {"layer": "met1", "purpose": "drawing"},
                        "bbox": {"x1": 5400, "y1": 1800, "x2": 5800, "y2": 2200},
                        "is_port": True,
                    },
                ],
                "devices": [
                    {
                        "instance_id": "M_INP_0",
                        "role": "active",
                        "schematic_uid_path": "/X_DIFF/M_INP",
                        "schematic_hier_path": "/X_DIFF/M_INP",
                        "device_name": "nmos_1v8",
                        "pcell_name": "pcell_nmos_1v8",
                        "w_dbu": 2000,
                        "l_dbu": 180,
                        "nf": 2,
                        "m_units": 1,
                        "transform": {"x_dbu": 1000, "y_dbu": 1000, "orientation": "R0"},
                        "local_bbox": {"x1": 0, "y1": 0, "x2": 1000, "y2": 2000},
                        "terminals": [
                            {
                                "name": "G",
                                "net": "INP",
                                "layer_purpose": {"layer": "poly", "purpose": "drawing"},
                                "bbox": {"x1": 400, "y1": 0, "x2": 600, "y2": 2000},
                                "is_port": False,
                            }
                        ],
                        "shapes": [
                            {
                                "id": "gate_0",
                                "net": "INP",
                                "layer_purpose": {"layer": "poly", "purpose": "drawing"},
                                "bbox": {"x1": 400, "y1": 0, "x2": 600, "y2": 2000},
                                "role": "gate",
                            },
                            {
                                "id": "sd_0",
                                "net": "TAIL",
                                "layer_purpose": {"layer": "met1", "purpose": "drawing"},
                                "bbox": {"x1": 0, "y1": 200, "x2": 300, "y2": 1800},
                                "role": "source_drain",
                            },
                        ],
                        "dummy_tie_net": "",
                    },
                    {
                        "instance_id": "M_INN_0",
                        "role": "active",
                        "schematic_uid_path": "/X_DIFF/M_INN",
                        "schematic_hier_path": "/X_DIFF/M_INN",
                        "device_name": "nmos_1v8",
                        "pcell_name": "pcell_nmos_1v8",
                        "w_dbu": 2000,
                        "l_dbu": 180,
                        "nf": 2,
                        "m_units": 1,
                        "transform": {"x_dbu": 5000, "y_dbu": 1000, "orientation": "MY"},
                        "local_bbox": {"x1": 0, "y1": 0, "x2": 1000, "y2": 2000},
                        "terminals": [
                            {
                                "name": "G",
                                "net": "INN",
                                "layer_purpose": {"layer": "poly", "purpose": "drawing"},
                                "bbox": {"x1": 400, "y1": 0, "x2": 600, "y2": 2000},
                                "is_port": False,
                            }
                        ],
                        "shapes": [
                            {
                                "id": "gate_0",
                                "net": "INN",
                                "layer_purpose": {"layer": "poly", "purpose": "drawing"},
                                "bbox": {"x1": 400, "y1": 0, "x2": 600, "y2": 2000},
                                "role": "gate",
                            },
                            {
                                "id": "sd_0",
                                "net": "TAIL",
                                "layer_purpose": {"layer": "met1", "purpose": "drawing"},
                                "bbox": {"x1": 0, "y1": 200, "x2": 300, "y2": 1800},
                                "role": "source_drain",
                            },
                        ],
                        "dummy_tie_net": "",
                    },
                ],
                "subcells": [],
                "well_ties": [],
                "guard_rings": [],
                "contacts_vias": [
                    {
                        "id": "via_arr_1",
                        "kind": "via",
                        "net": "TAIL",
                        "target_instance_id": "M_INP_0",
                        "target_terminal": "S",
                        "bottom_layer": {"layer": "met1", "purpose": "drawing"},
                        "top_layer": {"layer": "met2", "purpose": "drawing"},
                        "center": {"x": 3000, "y": 2000},
                        "cut_width_dbu": 200,
                        "cut_height_dbu": 200,
                        "rows": 2,
                        "cols": 3,
                        "pitch_x_dbu": 400,
                        "pitch_y_dbu": 400,
                    }
                ],
                "routes": [
                    {
                        "id": "rt_tail_m2",
                        "net": "TAIL",
                        "layer_purpose": {"layer": "met2", "purpose": "drawing"},
                        "p1": {"x": 1000, "y": 2000},
                        "p2": {"x": 5000, "y": 2000},
                        "width_dbu": 300,
                        "symmetric_mate": True,
                    }
                ],
                "shapes": [
                    {
                        "id": "ring_bot",
                        "net": "VSS",
                        "layer_purpose": {"layer": "met1", "purpose": "drawing"},
                        "bbox": {"x1": 0, "y1": 0, "x2": 6000, "y2": 400},
                        "role": "guard_ring",
                    }
                ],
                "matching_groups": [],
            },
            {
                "name": "ota_top",
                "boundary": {"x1": 0, "y1": 0, "x2": 14000, "y2": 10000},
                "ports": [
                    {
                        "name": "VDD",
                        "net": "VDD",
                        "layer_purpose": {"layer": "met3", "purpose": "drawing"},
                        "bbox": {"x1": 0, "y1": 9000, "x2": 14000, "y2": 9600},
                        "is_port": True,
                    }
                ],
                "devices": [],
                "subcells": [
                    {
                        "instance_id": "X_DIFF_A",
                        "cell_name": "diff_pair",
                        "transform": {"x_dbu": 1000, "y_dbu": 1000, "orientation": "R0"},
                        "net_map": {"INP": "INP", "INN": "INN"},
                    },
                    {
                        "instance_id": "X_DIFF_B",
                        "cell_name": "diff_pair",
                        "transform": {"x_dbu": 13000, "y_dbu": 1000, "orientation": "MY"},
                        "net_map": {"INP": "INP", "INN": "INN"},
                    },
                ],
                "well_ties": [],
                "guard_rings": [],
                "contacts_vias": [],
                "routes": [
                    {
                        "id": "rt_vdd_m3",
                        "net": "VDD",
                        "layer_purpose": {"layer": "met3", "purpose": "drawing"},
                        "p1": {"x": 1000, "y": 9300},
                        "p2": {"x": 13000, "y": 9300},
                        "width_dbu": 400,
                        "symmetric_mate": False,
                    }
                ],
                "shapes": [],
                "matching_groups": [],
            },
        ],
        "revision_history": [
            {
                "layout_revision": 1,
                "schematic_revision_sha256": "a" * 64,
                "parent_layout_sha256": "",
                "change_summary": "Python cross-check fixture",
            }
        ],
    }


class TestIcLayoutStreamIndependent(unittest.TestCase):
    def test_independent_gdstk_and_klayout_crosscheck(self):
        hr_bin = find_hyperroute_bin()
        if hr_bin is None:
            self.skipTest("hyperroute binary not found; set HYPERROUTE_BIN or build first")
        readers = vis.available_readers()
        if not readers:
            self.skipTest("Neither gdstk nor klayout.db installed in this Python interpreter")

        pdk_manifest = os.path.realpath(
            os.path.join(ROOT, "tests", "fixtures", "pdk_synth180", "pdk_manifest.json")
        )
        with tempfile.TemporaryDirectory(prefix="hr_1077_py_") as td_raw:
            td = os.path.realpath(td_raw)
            pdk_rel = os.path.relpath(pdk_manifest, td)
            layout_path = os.path.join(td, "ota_layout.json")
            with open(layout_path, "w", encoding="utf-8") as f:
                json.dump(make_synthetic_layout_json(pdk_rel), f, indent=2)

            # Export GDSII and OASIS via hyperroute CLI
            gds_out = os.path.join(td, "ota.gds")
            gds_audit = os.path.join(td, "ota.gds.audit.json")
            oas_out = os.path.join(td, "ota.oas")
            oas_audit = os.path.join(td, "ota.oas.audit.json")

            for fmt, out_file, aud_file in (
                ("gdsii", gds_out, gds_audit),
                ("oasis", oas_out, oas_audit),
            ):
                job_file = os.path.join(td, f"job_{fmt}.json")
                with open(job_file, "w", encoding="utf-8") as f:
                    json.dump(
                        {
                            "schema": "kr.ic-stream-job.v1",
                            "layout_path": "ota_layout.json",
                            "format": fmt,
                            "required_format": fmt,
                            "output_path": os.path.basename(out_file),
                            "audit_output_path": os.path.basename(aud_file),
                        },
                        f,
                    )
                cp = subprocess.run(
                    [hr_bin, "--export-ic-stream", job_file],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(cp.returncode, 0, msg=f"{fmt} export failed: {cp.stdout}\n{cp.stderr}")
                rep = json.loads(cp.stdout)
                self.assertTrue(rep["ok"])
                self.assertTrue(rep["audit"]["verified"])

                # Native --verify-ic-stream on both binary stream and audit JSON
                for target in (out_file, aud_file):
                    vp = subprocess.run(
                        [hr_bin, "--verify-ic-stream", target],
                        capture_output=True,
                        text=True,
                        check=False,
                    )
                    self.assertEqual(vp.returncode, 0, msg=f"verify {target}: {vp.stdout}\n{vp.stderr}")
                    vrep = json.loads(vp.stdout)
                    self.assertTrue(vrep["valid"])

            # Independent cross-check of GDSII and OASIS against each other + audit records
            gds_report = vis.verify_stream(gds_out, audit_path=gds_audit, compare_path=oas_out, grid_step_dbu=5)
            self.assertTrue(gds_report["ok"], msg=f"GDSII independent check failed: {gds_report}")
            self.assertEqual(gds_report["format"], "gdsii")
            self.assertEqual(gds_report["dbu_per_um"], 1000)
            self.assertEqual(gds_report["top_cells"], ["ota_top"])

            oas_report = vis.verify_stream(oas_out, audit_path=oas_audit, compare_path=gds_out, grid_step_dbu=5)
            self.assertTrue(oas_report["ok"], msg=f"OASIS independent check failed: {oas_report}")
            self.assertEqual(oas_report["format"], "oasis")
            self.assertEqual(oas_report["dbu_per_um"], 1000)
            self.assertEqual(oas_report["top_cells"], ["ota_top"])

            # Direct source-layout comparison: verify exact labels, transforms, paths, and 2x3 AREF offsets
            for path, fmt in ((gds_out, "gdsii"), (oas_out, "oasis")):
                for reader_fn in (vis.read_with_gdstk, vis.read_with_klayout):
                    parsed = reader_fn(path, fmt)
                    self.assertEqual(parsed["dbu_per_um"], 1000)
                    self.assertEqual(parsed["top_cells"], ["ota_top"])
                    top_c = parsed["cells"]["ota_top"]
                    self.assertIn((40, 0, "VDD", 7000, 9300), top_c["texts"])
                    self.assertIn((40, 0, 400, ((1000, 9300), (13000, 9300))), top_c["paths"])
                    # Subcell placements: R0 at (1000, 1000) and MY (mirror_x=True, 180 deg) at (13000, 1000)
                    self.assertIn(("diff_pair", 1000, 1000, False, 0.0, 1.0), top_c["srefs"])
                    self.assertIn(("diff_pair", 13000, 1000, True, 180.0, 1.0), top_c["srefs"])
                    diff_c = parsed["cells"]["diff_pair"]
                    self.assertIn((20, 0, "INP", 400, 2000), diff_c["texts"])
                    self.assertIn((20, 0, "INN", 5600, 2000), diff_c["texts"])
                    self.assertIn((30, 0, 300, ((1000, 2000), (5000, 2000))), diff_c["paths"])
                    # 2x3 via contact array at center (3000, 2000), pitch (400, 400) -> origin (2600, 1800)
                    self.assertEqual(len(diff_c["arefs"]), 1)
                    aref = diff_c["arefs"][0]
                    self.assertEqual(aref[1:3], (2600, 1800))
                    self.assertEqual(
                        aref[6],
                        ((0, 0), (0, 400), (400, 0), (400, 400), (800, 0), (800, 400)),
                    )

            # Verify CLI entrypoint of tools/verify_ic_stream.py
            self.assertEqual(vis.main([gds_out, "--audit", gds_audit, "--compare", oas_out, "--grid-step-dbu", "5"]), 0)
            self.assertEqual(vis.main([oas_out, "--audit", oas_audit, "--compare", gds_out, "--grid-step-dbu", "5"]), 0)

            # Verify subcell top_cell selection ('diff_pair')
            sub_out = os.path.join(td, "diff_pair.oas")
            sub_audit = os.path.join(td, "diff_pair.oas.audit.json")
            sub_job = os.path.join(td, "job_sub.json")
            with open(sub_job, "w", encoding="utf-8") as f:
                json.dump(
                    {
                        "schema": "kr.ic-stream-job.v1",
                        "layout_path": "ota_layout.json",
                        "format": "oasis",
                        "top_cell": "diff_pair",
                        "output_path": "diff_pair.oas",
                        "audit_output_path": "diff_pair.oas.audit.json",
                    },
                    f,
                )
            cp_sub = subprocess.run([hr_bin, "--export-ic-stream", sub_job], capture_output=True, text=True)
            self.assertEqual(cp_sub.returncode, 0, msg=cp_sub.stdout + cp_sub.stderr)
            sub_rep = vis.verify_stream(sub_out, audit_path=sub_audit, grid_step_dbu=5)
            self.assertTrue(sub_rep["ok"], msg=str(sub_rep))
            self.assertEqual(sub_rep["top_cells"], ["diff_pair"])

            # Verify tampered stream fails both native --verify-ic-stream and verify_ic_stream.py
            tampered = os.path.join(td, "tampered.gds")
            shutil.copyfile(gds_out, tampered)
            with open(tampered, "r+b") as f:
                b = bytearray(f.read())
                b[-10] ^= 0x01
                f.seek(0)
                f.write(b)
            tampered_rep = vis.verify_stream(tampered, audit_path=gds_audit, grid_step_dbu=5)
            self.assertFalse(tampered_rep["ok"])
            self.assertTrue(any("stream_sha256 mismatch" in e for e in tampered_rep["errors"]))
            self.assertEqual(vis.main([tampered, "--audit", gds_audit]), 1)

            # Verify bad file error path in verify_ic_stream.py
            bad_file = os.path.join(td, "bad.bin")
            with open(bad_file, "wb") as f:
                f.write(b"NOT_A_STREAM")
            self.assertEqual(vis.main([bad_file]), 1)


if __name__ == "__main__":
    unittest.main()
