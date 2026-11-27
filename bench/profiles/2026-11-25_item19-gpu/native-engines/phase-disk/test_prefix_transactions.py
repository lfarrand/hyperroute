# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
import io
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from prefix_transactions import budgets, collect, write_csv
from prefix_wave import wave_kernel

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
