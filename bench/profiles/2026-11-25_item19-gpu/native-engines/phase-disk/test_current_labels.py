# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import unittest
from zipfile import ZipFile

from current_label_evidence import check_run, staged_input
from plane_packet_evidence import budgets, fields, words


ROOT = Path(__file__).resolve().parent


class CurrentLabels(unittest.TestCase):
    def test_all_independent_inputs_and_device_prefixes(self):
        with ZipFile(ROOT/"m4-current-labels.zip") as archive:
            summary = json.loads(archive.read("summary.json"))
            samples = check_run(archive.read, archive.read("live/checks/video-0-metal.log").decode())
            self.assertEqual(samples, summary["samples"])
            self.assertEqual(budgets(samples), summary["transfer_budget"])

    def test_generation_and_persistent_bits(self):
        import struct
        with ZipFile(ROOT/"m4-patch-occupancy-halo.zip") as original:
            raw = bytearray(original.read("tiles-2074-0.bin"))
        source = words(raw)
        base = next(b for b, (_, _, key, _) in fields(source) if key and key[0] == "node" and key[-1] == 0)
        for stamp, expected in ((source[7], (123, 456, source[7], 0x12345fab)),
                                (source[7] ^ 2, (0, 0xffffffff, source[7] ^ 1, 0x12004f00))):
            struct.pack_into("<4I", raw, 4*base, 123, 456, stamp, 0x12345fab)
            staged, _ = staged_input(raw)
            self.assertEqual(struct.unpack_from("<4I", staged, 4*base), expected)

    def test_link_bound_uses_each_matching_hip_trial(self):
        import math
        link = json.loads((ROOT/"studypc-current-label-link.json").read_text())
        props = {p["KeyName"]: p["Data"] for p in link["device"]["properties"]}
        self.assertEqual(props["DEVPKEY_PciDevice_CurrentLinkSpeed"], 5)
        rate = 32 * props["DEVPKEY_PciDevice_CurrentLinkWidth"] * (128 / 130) / 8
        self.assertEqual(rate, link["one_way_GB_s_before_protocol"])
        with ZipFile(ROOT/"m4-current-labels.zip") as archive:
            budgets_by_trial = json.loads(archive.read("summary.json"))["transfer_budget"]
        hip = [r for r in budgets_by_trial if r["engine"] == "hip"]
        for source, case in zip(hip, link["trials"], strict=True):
            for key in ("round", "negotiation_s", "second_chance_s", "combined_s", "whole_s"):
                self.assertEqual(source[key], case[key])
            for phase in ("negotiation", "second chance"):
                row = case[phase]
                cost = source[phase]
                self.assertEqual(row["input_bytes"], cost["cold_input_bytes"])
                bytes_per_pop = rate * cost["integration_ns_per_pop"]
                limit = math.floor(bytes_per_pop * cost["selected_pops"])
                self.assertEqual(row["max_input_bytes"], limit)
                self.assertEqual(row["minimum_bytes_to_avoid"], row["input_bytes"] - limit)
                self.assertEqual(row["minimum_pops_at_same_bytes"], math.ceil(row["input_bytes"]/bytes_per_pop))
                self.assertGreater(row["minimum_bytes_to_avoid"], 0)
