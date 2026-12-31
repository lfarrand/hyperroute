# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline regression checks for the unsigned Linux release evidence (item 137)."""
import hashlib
import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
SWEEP = ROOT / "bench/sweeps/2026-12-30_item137-ub1-linux-release-dryrun"
sys.path.insert(0, str(ROOT / "tools"))
import check_local_paths  # noqa: E402


class LinuxReleaseRecord(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.raw = (SWEEP / "results.json").read_bytes()
        cls.record = json.loads(cls.raw)
        cls.readme = (SWEEP / "README.md").read_text(encoding="utf-8")
        cls.a, cls.b = (cls.record["paths"][key] for key in ("a", "b"))

    def test_pinned_builds(self):
        r = self.record
        self.assertEqual(set(r), {"schema", "commit", "source_date_epoch", "version", "platform",
                                  "signature", "tools", "kicad", "pc_record", "threads",
                                  "release_tests", "paths"})
        # Counts must be JSON integers. In Python, False and 0.0 also compare equal to zero.
        def check_types(value):
            if isinstance(value, dict):
                for child in value.values():
                    check_types(child)
            elif isinstance(value, list):
                for child in value:
                    check_types(child)
            else:
                self.assertIn(type(value), (str, int))

        check_types(r)
        self.assertEqual(r["schema"], 1)
        self.assertEqual(r["commit"], "2829a362f608ff4308aba81e9cd347aa33ee9af8")
        self.assertEqual(r["source_date_epoch"], 1798626354)
        self.assertRegex(r["version"], r"^\d+\.\d+\.\d+$")
        self.assertEqual((r["platform"], r["signature"]), ("linux-x86_64", "unsigned"))
        self.assertEqual(set(r["tools"]), {"cmake", "compiler", "ninja", "catch2", "python", "zlib"})
        self.assertEqual(set(r["paths"]), {"a", "b"})
        for key in ("source", "build"):
            self.assertNotEqual(len(self.a[key]), len(self.b[key]))
        for run in (self.a, self.b):
            self.assertEqual(set(run), {"source", "build", "ctest", "files", "extracted_router_sha256",
                                        "boards", "prompt_probe"})
            self.assertNotEqual(run["source"], run["build"])

    def test_full_ctest_and_release_suite(self):
        for run, passed in ((self.a, 5626), (self.b, 5628)):
            counts = run["ctest"]
            self.assertEqual((counts["passed"], counts["skipped"]), (passed, 26))
            self.assertEqual(set(counts), {"passed", "skipped", "failed", "serial_retry"})
            self.assertEqual(counts["passed"] + counts["skipped"] + counts["failed"], 5660)
            self.assertEqual(counts["failed"], len(counts["serial_retry"]))
            self.assertTrue(set(counts["serial_retry"].values()) <= {"passed", "failed", "skipped"})
            failed = {name for name, status in counts["serial_retry"].items() if status == "failed"}
            self.assertEqual(failed, {
                "KiCad plots rotated artwork and detects changes on a partly covered back stencil",
                "python_prompt_to_pcb", "python_prompt_end_to_end",
            })
            self.assertEqual(run["prompt_probe"], {
                "cli_exit": 1, "pcm_exit": 1, "staged_cli_tests_passed": 29,
            })
        suite = self.record["release_tests"]
        self.assertEqual({name.split(".")[0] for name in suite}, {
            "test_checks", "test_pcm_release", "test_reproducible_release",
            "test_release_jobset", "test_release_manifest", "test_ai_release_dossier",
            "test_ai_e2e_hardware_qa", "test_gui_options", "test_plugin_tabs",
        })
        self.assertEqual(sum(suite.values()), 205)
        for count in suite.values():
            self.assertGreater(count, 0)

    def test_all_release_bytes(self):
        # This is a historical release. A subsequent version bump must not rename its files.
        suffix = f"v{self.record['version']}-{self.record['platform']}"
        expected = {"hyperroute", "PCM/metadata.json", "linux-x86_64.manifest.json",
                    f"hyperroute-kicad-pcm-{suffix}.metadata.json"}
        for prefix in ("hyperroute", "hyperroute-kicad-plugin", "hyperroute-kicad-pcm"):
            for extension in ("zip", "sbom.json", "provenance.json"):
                expected.add(f"{prefix}-{suffix}.{extension}")
        files = self.a["files"]
        self.assertEqual(set(files), expected)
        self.assertEqual(files, self.b["files"])
        for name, item in files.items():
            with self.subTest(file=name):
                self.assertEqual(set(item), {"bytes", "sha256"})
                self.assertGreater(item["bytes"], 0)
                self.assertRegex(item["sha256"], r"^[0-9a-f]{64}$")
        for run in (self.a, self.b):
            self.assertEqual(run["extracted_router_sha256"], files["hyperroute"]["sha256"])

    def test_live_sessions_against_pc_record(self):
        self.assertEqual(self.record["pc_record"], "0038")
        reference, = (ROOT / "bench/history/pc").glob("0038_*.json")
        pc = json.loads(reference.read_bytes())
        self.assertEqual(self.record["kicad"], pc["kicad"])
        self.assertEqual(pc["kicad"], "10.0.9")
        self.assertEqual(self.record["threads"], 16)
        by_name = {row["board"]: row for row in pc["routers"]["hyperroute"]}
        self.assertEqual(set(self.a["boards"]), {"ecc83-pp", "pic_programmer", "complex_hierarchy"})
        self.assertEqual(self.a["boards"], self.b["boards"])
        for name, row in self.a["boards"].items():
            with self.subTest(board=name):
                reference_fields = {"connections", "routed", "router_routed", "expansions", "session_sha256"}
                self.assertEqual(set(row), reference_fields | {
                    "baseline_violations", "violations", "new_violations", "unconnected",
                    "session_bytes", "signatures", "canonical_dsn_sha256",
                })
                for field in reference_fields:
                    self.assertEqual(row[field], by_name[name][field], field)
                self.assertGreater(row["session_bytes"], 0)
                self.assertEqual(row["routed"], row["connections"])
                self.assertRegex(row["canonical_dsn_sha256"], r"^[0-9a-f]{64}$")
                self.assertEqual(row["new_violations"], 0)
                self.assertEqual(row["unconnected"], 0)
                existing = ["silk_overlap"] if name == "complex_hierarchy" else []
                self.assertEqual([sig.split("|")[0] for sig in row["signatures"]], existing)
                self.assertEqual(row["baseline_violations"], len(existing))
                self.assertEqual(row["violations"], len(existing))

    def test_readme_matches_record(self):
        r = self.record
        for value in (hashlib.sha256(self.raw).hexdigest(), r["commit"], *r["tools"].values(),
                      f"SOURCE_DATE_EPOCH={r['source_date_epoch']}", f"KiCad {r['kicad']}",
                      f"--threads {r['threads']}", f"[{r['pc_record']}]"):
            self.assertIn(value, self.readme)
        expected = []
        for key, run in self.record["paths"].items():
            c = run["ctest"]
            expected.append(f"| {key.upper()} | `{run['source']}` | `{run['build']}` | "
                            f"{c['passed']} | {c['skipped']} | {c['failed']} |")
        retries = [run["ctest"]["serial_retry"] for run in (self.a, self.b)]
        for name in sorted(set(retries[0]) | set(retries[1])):
            expected.append(f"| `{name}` | {retries[0].get(name, '—')} | {retries[1].get(name, '—')} |")
        for name, item in self.a["files"].items():
            expected.append(f"| `{name}` | {item['bytes']} | `{item['sha256']}` |")
        for name, row in self.a["boards"].items():
            expected.append(f"| `{name}` | {row['routed']}/{row['connections']} | {row['expansions']} | "
                            f"{row['baseline_violations']} | {row['violations']} | {row['new_violations']} | "
                            f"{row['unconnected']} | {row['session_bytes']} | `{row['session_sha256']}` |")
        suite = self.record["release_tests"]
        expected.extend(f"| `{name}` | {count} |" for name, count in suite.items())
        expected.append(f"| Total | {sum(suite.values())} |")
        actual = [line for line in self.readme.splitlines()
                  if line.startswith(("| A |", "| B |", "| `", "| Total |"))]
        self.assertEqual(actual, expected)

    def test_portable_text(self):
        for path in (SWEEP / "README.md", SWEEP / "results.json", Path(__file__)):
            data = path.read_bytes()
            self.assertEqual(check_local_paths.matches(data), [])
            self.assertNotIn(b"\r", data)
            self.assertTrue(data.endswith(b"\n"))
        for text in (self.readme, json.dumps(self.record)):
            self.assertNotRegex(text, r"(?:^|[\s`\"])(?:/|[A-Za-z]:[\\/])")


if __name__ == "__main__":
    unittest.main()
