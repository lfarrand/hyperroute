# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen the published via-mask results and exercise the reader with offline fixtures."""
import csv
from hashlib import sha256
import io
import json
import subprocess
import sys
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

import via_release_attribution as via


class ReleaseAttributionTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.settings, cls.gold, cls.checks, cls.profiles = via.load_checks()
        cls.fixture = ZipFile(via.ROOT / "studypc-terminal-box-all-board-timings.zip")
        cls.addClassCleanup(cls.fixture.close)

    def test_checked_phase_shares_and_unobserved_builds(self):
        rows = {(r["board"], r["metric"]): r for r in self.profiles}
        self.assertEqual(len(self.checks), 29)
        self.assertEqual(len(rows), len(self.profiles))
        self.assertEqual(len(rows), 29 * 14)
        empty = rows["qfn_underpad_coupling", "negotiation"]
        self.assertEqual((empty["iterations"], empty["phase_searches"], empty["check_metric_s"]), (0, 0, 0))
        self.assertIsNone(empty["diag_builds"])
        chance = rows["video", "second chance"]
        self.assertEqual(chance["iterations"], 15)
        self.assertAlmostEqual(chance["check_pct_router"], 100 * 24.7847 / 132.159)
        self.assertEqual((chance["diag_block_calls"], chance["diag_fine_calls"], chance["diag_builds"],
                          chance["diag_skipped_visits"]), (459, 80, 456, 62166375))
        self.assertEqual(rows["video", "negotiation"]["diag_builds"], 0)
        self.assertIsNone(rows["video", via.WHOLE]["check_metric_s"])
        self.assertAlmostEqual(rows["video", via.COMBINED]["check_metric_s"], 110.50354)

    def fixture_inputs(self, folder):
        def read(name):
            return self.fixture.read(folder + "/" + name)
        raw = read("runs.jsonl")
        keys = [(r["board"], r["round"], r["mode"]) for r in map(json.loads, raw.splitlines())]
        # This substitution is local to the test. The CLI always pins the verified via-mask image.
        fixture_settings = dict(self.settings, router=json.loads(read("settings.json"))["candidate_router"])
        return read, raw, dict.fromkeys(keys, "clean"), fixture_settings

    def test_preceding_candidate_is_rejected_by_release_pins(self):
        read, raw, audit, _ = self.fixture_inputs("suite-1")
        with self.assertRaisesRegex(ValueError, "images"):
            via.read_trials(read, self.settings, self.gold, self.checks, audit, raw)

    def test_all_348_fixture_trials_and_partial_overlap(self):
        samples, audit = {}, {}
        for folder in ("suite-1", "suite-2"):
            read, raw, states, fixture_settings = self.fixture_inputs(folder)
            samples.update(via.read_trials(read, fixture_settings, self.gold, self.checks, states, raw))
            audit.update(states)
        self.assertEqual(len(samples), 348)
        audit["video", 2, "cpu"] = "overlap"
        audit["video", 1, "candidate-cpu"] = "unknown"
        for r in range(1, 4):
            audit["video", r, "candidate-hip"] = "unknown"
        results = list(via.joined_ranges(self.profiles, samples, audit))
        self.assertEqual(len(results), 29 * 14 * 2)
        by_key = {(r["board"], r["engine"], r["metric"]): r for r in results}
        joined = by_key["video", "cpu", via.COMBINED]
        self.assertEqual((joined["control_clean_n"], joined["candidate_clean_n"], joined["paired_saving_clean_n"]),
                         (2, 2, 1))
        control = samples["video", 3, "cpu"]
        candidate = samples["video", 3, "candidate-cpu"]
        self.assertAlmostEqual(joined["paired_saving_median_s"],
                               control[via.COMBINED] - candidate[via.COMBINED])
        self.assertAlmostEqual(candidate[via.COMBINED], candidate["negotiation"] + candidate["second chance"])
        other = by_key["video", "cpu", via.REMAINDER]
        residual = [(samples["video", r, "cpu"][via.WHOLE] -
                     sum(samples["video", r, "cpu"][p] for p in ("endgame", "second chance", "cleanup")))
                    for r in (1, 3)]
        self.assertAlmostEqual(other["control_minimum_s"], min(residual))
        self.assertAlmostEqual(other["control_maximum_s"], max(residual))
        pct = [100 * value / samples["video", r, "cpu"][via.WHOLE] for r, value in zip((1, 3), residual)]
        self.assertAlmostEqual(other["control_median_pct_process"], median(pct))
        missing = by_key["video", "hip", via.WHOLE]
        self.assertEqual(missing["candidate_clean_n"], 0)
        self.assertIsNone(missing["candidate_median_s"])
        self.assertIsNone(missing["paired_saving_median_s"])
        self.assertEqual(by_key["fb_t2q_pairs", "hip", "second chance"]["paired_saving_clean_n"], 3)

    def test_refuses_changed_order_missing_audit_or_different_report(self):
        read, raw, states, settings = self.fixture_inputs("suite-1")
        def run(reader, journal, audit):
            via.read_trials(reader, settings, self.gold, self.checks, audit, journal)
        lines = raw.splitlines(keepends=True)
        with self.assertRaisesRegex(ValueError, "ordered"):
            run(read, b"".join([lines[1], lines[0], *lines[2:]]), states)
        with self.assertRaisesRegex(ValueError, "ordered"):
            run(read, raw, {})
        def changed(name):
            if name.endswith("-hip.json"):
                report = json.loads(read(name))
                report["work"]["via_checks"] += 1
                return json.dumps(report).encode()
            return read(name)
        with self.assertRaisesRegex(ValueError, "differs"):
            run(changed, raw, states)

    def test_overlap_assessments_are_unique_and_bound_to_raw_journal(self):
        digest = sha256(b"journal").hexdigest()
        with TemporaryDirectory() as tmp:
            path = Path(tmp) / "audit.csv"
            header = "journal_sha256,board,round,mode,status,evidence\n"
            row = f"{digest},ulx3s,2,cpu,overlap,KiCad host observation\n"
            path.write_text(header + row)
            self.assertEqual(via.audit_rows(path, digest), {("ulx3s", 2, "cpu"): "overlap"})
            for data in (row + row, row.replace(digest, "other"), row.replace("overlap", "assumed"),
                         row.replace("KiCad host observation", "")):
                path.write_text(header + data)
                with self.assertRaises(ValueError):
                    via.audit_rows(path, digest)

    def test_range_relation_requires_three_clean_pairs_and_disjoint_ranges(self):
        profile = {"board": "synthetic", "metric": "negotiation"}
        audit = {("synthetic", rnd, arm): "clean" for rnd in range(1, 4) for arm in via.MODES}
        for offset, relation in ((-3, "candidate lower"), (3, "candidate higher"), (2, "ranges overlap")):
            samples = {k: {"negotiation": 10 + k[1] + (offset if k[2].startswith("candidate-") else 0),
                           via.WHOLE: 30} for k in audit}
            result = list(via.joined_ranges([profile], samples, audit))
            self.assertEqual([r["clean_range_relation"] for r in result], [relation] * 2)
        audit["synthetic", 1, "cpu"] = "unknown"
        first = next(via.joined_ranges([profile], samples, audit))
        self.assertEqual(first["clean_range_relation"], "fewer than three clean pairs")

    def test_cli_requires_the_full_manifest_and_known_overlap(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            command = [sys.executable, "-B", str(via.ROOT / "via_release_attribution.py"),
                       "--timings", tmp, "--audit", str(folder / "audit.csv")]
            (folder / "settings.json").write_text('{"boards": {}}')
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("expected all 29 boards", result.stderr)
            (folder / "settings.json").write_text(json.dumps({"boards": list(self.checks)}))
            (folder / "runs.jsonl").write_bytes(b"")
            (folder / "audit.csv").write_text("journal_sha256,board,round,mode,status,evidence\n")
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("documented ulx3s", result.stderr)

    def test_published_join_reopens_via_mask_archive_and_recovery(self):
        with (ZipFile(via.CHECKS) as checks,
              ZipFile(via.ROOT / "studypc-via-lanes-all-board-timings.zip") as run,
              TemporaryDirectory() as tmp):
            for archive in (checks, run):
                manifest = json.loads(archive.read("archive-sha256.json"))
                self.assertCountEqual(archive.namelist(), [*manifest, "archive-sha256.json"])
                for name, digest in manifest.items():
                    self.assertEqual(sha256(archive.read(name)).hexdigest(), digest, name)

            def read(name):
                return run.read("timings/" + name)
            raw = read("runs.jsonl")
            digest = sha256(raw).hexdigest()
            self.assertEqual(digest, "93b63c1202c0d8fbed88097be2926034283790f9650e39357d887535ed65aab3")
            recovery = json.loads(run.read("resume-v1/verified.json"))
            lines = raw.splitlines(keepends=True)
            self.assertEqual((len(lines), recovery["rows"]), (348, 132))
            self.assertEqual(sha256(b"".join(lines[:132])).hexdigest(), recovery["journal_sha256"])
            self.assertEqual(sha256(read("settings.json")).hexdigest(), recovery["settings_sha256"])
            self.assertEqual(json.loads(run.read("trial-results.json"))["journal_sha256"], digest)
            self.assertEqual(list(json.loads(read("settings.json"))["boards"]), list(self.checks))
            audit_path = Path(tmp) / "trial-observations.csv"
            audit_path.write_bytes(run.read("trial-observations.csv"))
            audit = via.audit_rows(audit_path, digest)
            self.assertEqual(audit["ulx3s", 2, "cpu"], "overlap")
            samples = via.read_trials(read, self.settings, self.gold, self.checks, audit, raw)
            output = io.StringIO()
            ranges = list(via.joined_ranges(self.profiles, samples, audit))
            self.assertEqual(len(ranges), 812)
            writer = csv.DictWriter(output, fieldnames=ranges[0], lineterminator="\n")
            writer.writeheader()
            writer.writerows(ranges)
            self.assertEqual(output.getvalue(), (via.ROOT / "via_release_attribution_ranges.csv").read_text())

            # Independently recover clean pairs from active host samples and the three
            # affected release phases. Include boards whose routes fell between samples.
            observed, intersected = set(), set()
            for poll in json.loads(run.read("host-samples.json")):
                sessions = {job["session"] for job in poll["jobs"] if "session" in job}
                observed.update(sessions)
                if any(job["lane_root"] is None for job in poll["jobs"]):
                    intersected.update(sessions)
            by_trial = {}
            for row in map(json.loads, lines):
                board, rnd, mode = key = (row["board"], row["round"], row["mode"])
                stem = f"{board}-{rnd}-{mode}"
                session = f"timings/{stem}.ses"
                expected = "overlap" if session in intersected else "clean" if session in observed else "unknown"
                self.assertEqual(audit[key], expected, key)
                if expected == "clean":
                    phases = {p["phase"]: p["seconds"] for p in json.loads(read(stem + ".json"))["phases"]}
                    affected = phases["endgame"] + phases["second chance"] + phases["cleanup"]
                    by_trial[key] = {via.WHOLE: row["wall_s"], via.REMAINDER: row["wall_s"] - affected}
            for row in ranges:
                board, engine, metric = row["board"], row["engine"], row["metric"]
                if metric not in (via.WHOLE, via.REMAINDER):
                    continue
                pairs = []
                for rnd in (1, 2, 3):
                    control = by_trial.get((board, rnd, engine))
                    candidate = by_trial.get((board, rnd, "candidate-" + engine))
                    if control is not None and candidate is not None:
                        pairs.append(control[metric] - candidate[metric])
                self.assertEqual(row["paired_saving_clean_n"], len(pairs))
                for name, op in (("minimum", min), ("median", median), ("maximum", max)):
                    actual = row[f"paired_saving_{name}_s"]
                    if pairs:
                        self.assertAlmostEqual(actual, op(pairs), places=10)
                    else:
                        self.assertIsNone(actual)

    def test_checked_csv_is_reproducible(self):
        output = io.StringIO()
        writer = csv.DictWriter(output, fieldnames=self.profiles[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(self.profiles)
        self.assertEqual(output.getvalue(), (via.ROOT / "via_release_attribution.csv").read_text())


if __name__ == "__main__":
    unittest.main()
