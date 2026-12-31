# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks for the two unsigned item 137 macOS builds."""
import json
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
RECORD = ROOT / "bench/sweeps/2026-12-30_item137-m1max-macos-release-dryrun/results.json"
COMMIT = "2829a362f608ff4308aba81e9cd347aa33ee9af8"
CLI = "hyperroute-v0.1.0-macos-arm64.zip"
PLUGIN = "hyperroute-kicad-plugin-v0.1.0-macos-arm64.zip"
PCM = "hyperroute-kicad-pcm-v0.1.0-macos-arm64.zip"


class MacReleaseRecord(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = json.loads(RECORD.read_bytes())
        cls.builds = cls.record["builds"]

    def test_unsigned_builds(self):
        self.assertEqual(self.record["commit"], COMMIT)
        self.assertEqual(self.record["platform"], "macos-arm64")
        self.assertIs(self.record["signed"], False)
        self.assertIs(self.record["notarized"], False)
        self.assertEqual([b["attempt"] for b in self.builds], ["a", "b"])
        for b in self.builds:
            self.assertEqual(b["signature"], "unsigned")
            self.assertEqual(b["mach_o_signature"], "adhoc")
            self.assertIsNone(b["team_identifier"])
            self.assertEqual(b["installed_gui_and_icon"], "pass")
            self.assertEqual(b["router_sha256"], b["extracted_sha256"])
            self.assertRegex(b["router_sha256"], r"^[0-9a-f]{64}$")
            self.assertEqual(b["ctest_failed"], 0)
            self.assertGreater(b["ctest_passed"], 0)
            self.assertEqual(b["ctest_total"], b["ctest_passed"] + b["ctest_skipped"])

    def test_reproducible_archives_and_records(self):
        self.assertIs(self.record["reproducible"], True)
        expected = {CLI, PLUGIN, PCM, "macos-arm64.manifest.json", PCM[:-4] + ".metadata.json"}
        for name in (CLI, PLUGIN, PCM):
            expected.update(name[:-4] + suffix for suffix in (".sbom.json", ".provenance.json"))
        first, second = self.builds
        self.assertNotEqual(first["source"], second["source"])
        self.assertNotEqual(first["build"], second["build"])
        self.assertEqual(self.record["verification"]["check_reproducible_files"], len(expected))
        self.assertEqual(set(first["sha256"]), expected)
        for digest in first["sha256"].values():
            self.assertRegex(digest, r"^[0-9a-f]{64}$")
        self.assertEqual(first["sha256"], second["sha256"])
        self.assertEqual(first["router_sha256"], second["router_sha256"])

    def test_release_tools(self):
        for b in self.builds:
            checks = b["checks"]
            for name in ("check_release_zip", "verify_release_zip", "final_release_zip",
                         "build_pcm_package", "verify_pcm_package", "build_release_attestation",
                         "verify_attestation"):
                with self.subTest(build=b["attempt"], step=name):
                    self.assertEqual(checks[name]["exit_code"], 0)
                    self.assertEqual(checks[name]["stderr"], "")
            for step in ("check_release_zip", "build_pcm_package", "build_release_attestation"):
                self.assertEqual(checks[step]["verdict"], "pass")
            for step in ("check_release_zip", "verify_release_zip", "final_release_zip"):
                self.assertCountEqual(checks[step]["stdout"].splitlines(), ["ok: " + CLI, "ok: " + PLUGIN])
            for step in ("build_release_attestation", "verify_attestation"):
                self.assertEqual(checks[step]["stdout"], "macos-arm64 router: unsigned\n")

    def test_pcm_round_trips_match_pc_record(self):
        reference, = (ROOT / "bench/history/pc").glob("0038_*.json")
        self.assertEqual(self.record["reference"]["record"], reference.relative_to(ROOT).as_posix())
        rows = json.loads(reference.read_bytes())["routers"]["hyperroute"]
        demo, = (r for r in rows if r["board"] == "ecc83-pp")
        self.assertEqual(self.record["reference"]["session_sha256"], demo["session_sha256"])
        for b in self.builds:
            live = b["live"]
            for path, digest in demo["inputs"].items():
                if path.endswith((".kicad_pro", ".kicad_pcb")):
                    self.assertEqual(live["inputs_sha256"][Path(path).name], digest)
            self.assertEqual(live["board"], demo["board"])
            self.assertEqual(live["archive"], PCM)
            self.assertEqual(live["member"], "plugins/bin/hyperroute")
            self.assertEqual(live["router_exit"], 0)
            for key in ("kicad_cli", "pcbnew", "dsn_host_version"):
                self.assertEqual(live[key], "10.0.9")
            self.assertEqual(live["session_sha256"], demo["session_sha256"])
            self.assertEqual(live["routed"], demo["connections"])
            self.assertEqual(live["connections"], demo["connections"])
            for field in ("baseline_violations", "routed_violations", "live_kicad_new_drc"):
                self.assertIs(type(live[field]), int)
                self.assertEqual(live[field], 0)

    def test_no_home_paths(self):
        self.assertNotRegex(json.dumps(self.record).lower(), r"[/\\]+(?:users|home|tmp|private|volumes)[/\\]+")


if __name__ == "__main__":
    unittest.main()
