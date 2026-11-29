# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
import hashlib
import io
import json
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from prefix_transactions import budgets, collect, write_csv
from prefix_wave import measured_batches, wave_kernel, wave_runner
from radeon_prefix_evidence import check_cpu_prefixes, check_run, synchronized_intervals

ROOT = Path(__file__).resolve().parent
COUNTERS = ("batches", "proposals", "retired", "committed", "preempted", "label_conflicts",
            "site_conflicts", "valid_conflicts", "stale")


@unittest.skipUnless(shutil.which("c++"), "requires C++20")
class PrefixTransactions(unittest.TestCase):
    def test_state_queue_and_probes_for_every_policy(self):
        rows = collect()
        self.assertEqual(len(rows), 41 * 21)
        for filename, data in (("prefix-transactions.csv", rows), ("prefix-transaction-budgets.csv", budgets(rows))):
            result = io.StringIO()
            write_csv(data, result)
            self.assertEqual(result.getvalue(), (ROOT / filename).read_text())

    def test_radeon_proposal_and_commit_match_independent_implementation(self):
        with (ZipFile(ROOT / "studypc-live-queue-prefix.zip") as pc,
              ZipFile(ROOT / "m4-queue-prefix.zip") as packets,
              TemporaryDirectory() as tmp):
            path = Path(tmp)
            serial = pc.read("source/src/prefix_search.hip.hpp").decode()
            (path / "serial.hpp").write_text(serial)
            (path / "prefix_search.hip.hpp").write_text(wave_kernel(serial))
            subprocess.run(["c++", "-std=c++20", "-O2", "-ffp-contract=off", "-I", str(path),
                            str(ROOT / "prefix_wave_check.cpp"), "-o", str(path / "check")], check=True)
            rows = csv.DictReader((ROOT / "prefix-transactions.csv").read_text().splitlines())
            for row in rows:
                if (row["suite"], row["validation"], row["width"]) != ("queue", "offers", "32"):
                    continue
                stem = "tiles-{ordinal}-{part}".format(**row)
                for ext in (".bin", ".device"):
                    (path / (stem+ext)).write_bytes(packets.read(stem+ext))
                counts = subprocess.check_output([path / "check", path / (stem+".bin"), path / (stem+".device")],
                                                 text=True).split()
                self.assertEqual(counts, [row[k] for k in COUNTERS], stem)


class NativeRadeonTransactions(unittest.TestCase):
    def test_complete_route_and_five_schedules(self):
        with (ZipFile(ROOT / "studypc-live-wave-offers.zip") as wave,
              ZipFile(ROOT / "studypc-live-queue-prefix.zip") as original,
              ZipFile(ROOT / "m4-queue-prefix.zip") as dense):
            hashes = json.loads(wave.read("archive-sha256.json"))
            self.assertCountEqual(wave.namelist(), [*hashes, "archive-sha256.json"])
            for name, expected in hashes.items():
                self.assertEqual(hashlib.sha256(wave.read(name)).hexdigest(), expected, name)
            for name, generate in (("prefix_search.hip.hpp", wave_kernel), ("radeon_prefix_run.hip", wave_runner)):
                source = original.read("source/src/" + name).decode()
                self.assertEqual(wave.read(name).decode(), generate(source))

            downloads = json.loads(wave.read("download-pins.json"))

            def capture(name):
                archive = dense if name.startswith("tiles-") and name.endswith(".bin") else wave
                data = archive.read(name)
                self.assertEqual(hashlib.sha256(data).hexdigest(), downloads[name], name)
                return data

            log = wave.read("checks/video-0-hip.log").decode()
            samples = check_run(capture, log)
            summary = json.loads(wave.read("summary.json"))
            self.assertEqual(samples, summary["samples"])
            self.assertEqual(synchronized_intervals(log, samples), summary["synchronized"])
            self.assertEqual(measured_batches(log, samples), summary["waves"])
            cpu = original.read("cpu-checks/video-0-hip.log").decode()
            self.assertEqual(check_cpu_prefixes(cpu, samples), summary["cpu"])
            report = json.loads(wave.read("checks/video-0-hip.json"))
            process = json.loads(wave.read("process.json"))
            self.assertIn(process["returncode"], (0, 2))
            negotiation = sum(p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate "))
            chance, = (p["seconds"] for p in report["phases"] if p["phase"] == "second chance")
            self.assertEqual(summary["route"], dict(
                negotiation_s=negotiation, second_chance_s=chance, combined_s=negotiation + chance,
                router_s=report["seconds"], whole_s=process["wall_ns"] / 1e9))

            record = next(line for line in log.splitlines() if line.startswith("hr_prefix_schedule "))
            tokens = record.split()
            tokens[6] = str(int(tokens[6]) + 1)  # One extra speculative proposal.
            with self.assertRaisesRegex(ValueError, "device batch counters"):
                measured_batches(log.replace(record, " ".join(tokens), 1), samples)
