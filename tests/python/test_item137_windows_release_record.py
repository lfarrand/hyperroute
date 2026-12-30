# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the archived Windows dry run without rebuilding or installing KiCad."""
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
SWEEP = ROOT / "bench/sweeps/2026-12-30_item137-studypc-windows-x86_64-release-dryrun"
RECORD = json.loads((SWEEP / "results.json").read_bytes())
PATHS = RECORD["paths"]
ARTIFACTS = RECORD["artifacts"]
BOARDS = {"ecc83-pp", "pic_programmer", "complex_hierarchy"}


def test_unsigned_windows_run():
    assert RECORD["schema"] == 1 and RECORD["items"] == [137, 20]
    assert RECORD["commit"] == "ea3fdcd7a5bbe9025348bd0de59318fc67143e77"
    assert RECORD["platform"] == "windows-x86_64"
    assert RECORD["signature"] == "unsigned"
    assert RECORD["source_date_epoch"] == 1798654482 and RECORD["zero_ar_date"] == 1
    env = RECORD["environment"]
    assert (env["host"], env["slot"]) == ("StudyPC", "in use")
    assert env["kicad_cli"] == env["pcbnew"] == "10.0.9"
    assert set(PATHS) == {"A", "B"}
    for path in PATHS.values():
        ctest = path["ctest"]
        assert ctest["passed"] + ctest["skipped"] + ctest["failed"] == 5414
        assert ctest["failed"] == len(ctest["failed_names"]) == len(set(ctest["failed_ids"]))
        assert sorted(ctest["serial_passed_ids"]) == sorted(ctest["failed_ids"])
        golden = path["golden"]
        assert (golden["cases"], golden["assertions"], golden["mismatches"]) == (3, 164, 0)
        assert golden["fnv1a"] == {
            "crossing": "0x654bfb51ba711c29",
            "smd-4-layer": "0x26d319b74fa4269b",
            "reverse-conflict": "0xd1f50581d2f7b657",
        }
        assert path["pytest"] == {"passed": 197, "failed": 0, "skipped": 3, "subtests_passed": 464}


def test_all_twelve_files_are_reproducible():
    suffix = f'{RECORD["release"]}-windows-x86_64'
    stems = [f"hyperroute-{kind}{suffix}" for kind in ("", "kicad-plugin-", "kicad-pcm-")]
    expected = {stem + ext for stem in stems for ext in (".zip", ".sbom.json", ".provenance.json")}
    expected.update({"hyperroute.exe", "windows-x86_64.manifest.json", stems[2] + ".metadata.json"})
    assert set(ARTIFACTS) == expected
    readme = (SWEEP / "README.md").read_text(encoding="utf-8")
    for name, hashes in ARTIFACTS.items():
        assert set(hashes) == {"A", "B"}
        assert re.fullmatch("[0-9a-f]{64}", hashes["A"])
        assert hashes["A"] == hashes["B"], name
        assert f'| `{name}` | `{hashes["A"]}` | `{hashes["B"]}` |' in readme


def test_all_pe_members_are_the_x64_router():
    members = {
        ("cli", "hyperroute.exe"),
        ("manual", "hyperroute/bin/hyperroute.exe"),
        ("manual", "hyperroute_ipc/bin/hyperroute.exe"),
        ("pcm", "plugins/bin/hyperroute.exe"),
    }
    for arm, path in PATHS.items():
        binaries = path["binaries"]
        assert len(binaries) == len(members)
        assert {(b["archive"], b["member"]) for b in binaries} == members
        for binary in binaries:
            assert binary["machine"] == "0x8664"
            assert binary["sha256"] == ARTIFACTS["hyperroute.exe"][arm]
            assert binary["timestamp"] == "0xa730d19a"


def test_only_windows_and_release_runtime_imports():
    system = {"ADVAPI32", "KERNEL32", "SETUPAPI", "SHELL32", "USERENV", "WS2_32"}
    runtime = {"MSVCP140", "MSVCP140_2", "MSVCP140_ATOMIC_WAIT", "VCRUNTIME140", "VCRUNTIME140_1"}
    crt = "convert environment filesystem heap locale math runtime stdio string".split()
    expected = {name + ".dll" for name in system | runtime}
    expected.update(f"api-ms-win-crt-{name}-l1-1-0.dll" for name in crt)
    assert sorted(RECORD["common_imports"]) == sorted(expected)


def test_extracted_sessions_match_pc_0038():
    baseline, = (ROOT / "bench/history/pc").glob("0038_*.json")
    assert RECORD["baseline"] == baseline.relative_to(ROOT).as_posix()
    pc = json.loads(baseline.read_bytes())["routers"]["hyperroute"]
    reference = {row["board"]: row for row in pc}
    assert RECORD["threads"] == 16 and RECORD["large_pages"] is False
    for path in PATHS.values():
        assert set(path["live"]) == {"cli", "pcm"}
        for rows in path["live"].values():
            assert set(rows) == BOARDS
            for name, row in rows.items():
                assert row == PATHS["A"]["live"]["pcm"][name]
                for field in ("routed", "router_routed", "connections", "expansions", "session_sha256"):
                    assert row[field] == reference[name][field], (name, field)
                for field in ("session_sha256", "dsn_sha256"):
                    assert re.fullmatch("[0-9a-f]{64}", row[field])
                assert row["workers"] == (9 if name == "ecc83-pp" else 16)
                assert row["routed"] == row["connections"]
                assert row["opens"] == row["drc_opens"] == row["new_violations"] == 0
                assert row["baseline_errors"] == row["routed_errors"] == int(name == "complex_hierarchy")


def test_standalone_prompt_gap_at_the_recorded_commit():
    for path in PATHS.values():
        assert set(path["prompt"]) == {"cli", "pcm"}
        for probe in path["prompt"].values():
            assert probe["exit"] == 1 and probe["helper"] is False
            assert "install tools/prompt_to_pcb.py" in probe["stderr"]
