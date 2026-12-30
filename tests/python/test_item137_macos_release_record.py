# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the archived M4 Pro dry run without needing macOS or KiCad."""
import json
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[2]
SWEEP = ROOT / "bench/sweeps/2026-12-30_item137-m4pro-macos-arm64-release-dryrun"
RECORD = json.loads((SWEEP / "results.json").read_bytes())
PATHS = RECORD["paths"]
SHA256 = re.compile(r"[0-9a-f]{64}")


def test_unsigned_macos_record():
    assert RECORD["schema"] == 1
    assert RECORD["commit"] == "ea3fdcd7a5bbe9025348bd0de59318fc67143e77"
    assert RECORD["platform"] == "macos-arm64"
    assert RECORD["signature"] == "unsigned"
    assert set(PATHS) == {"A", "B"}
    env = RECORD["environment"]
    assert env["kicad_cli"] == env["pcbnew"] == "10.0.9"
    for path in PATHS.values():
        assert path["golden"] == {"passed": 3, "assertions": 164, "hash_mismatches": 0}
        suite = path["pytest"]
        assert suite["passed"] == sum(suite["passed_by_module"].values()) == 152
        assert suite["failed"] == 0 and suite["skipped"] == 1


def test_two_complete_matching_artifact_sets():
    suffix = f"v{RECORD['release']}-macos-arm64"
    expected = {"hyperroute", "macos-arm64.manifest.json", f"hyperroute-kicad-pcm-{suffix}.metadata.json"}
    for prefix in ("hyperroute", "hyperroute-kicad-plugin", "hyperroute-kicad-pcm"):
        expected.update(f"{prefix}-{suffix}.{ext}" for ext in ("zip", "sbom.json", "provenance.json"))
    artifacts = RECORD["artifacts"]
    assert set(artifacts) == expected
    assert len({pair["A"] for pair in artifacts.values()}) == len(expected)
    for name, pair in artifacts.items():
        assert set(pair) == {"A", "B"}
        assert SHA256.fullmatch(pair["A"]) and pair["A"] == pair["B"], name


def test_all_extracted_routers_are_system_only_arm64():
    members = {"cli/hyperroute", "pcm/plugins/bin/hyperroute",
               "plugin/hyperroute/bin/hyperroute", "plugin/hyperroute_ipc/bin/hyperroute"}
    for key, path in PATHS.items():
        assert set(path["binaries"]) == members
        for binary in path["binaries"].values():
            assert binary["sha256"] == RECORD["artifacts"]["hyperroute"][key]
            assert binary["file"] == "Mach-O 64-bit executable arm64"
            assert binary["signature"] == "adhoc" and binary["codesign_verify_exit"] == 0
            assert binary["rpaths"] == []
            assert binary["libraries"]
            for lib in binary["libraries"]:
                assert lib.startswith(("/usr/lib/", "/System/Library/Frameworks/"))
                assert ".." not in Path(lib).parts
    assert PATHS["A"]["binaries"] == PATHS["B"]["binaries"]


def test_live_sessions_match_pc_0038_without_new_errors_or_opens():
    reference, = (ROOT / "bench/history/pc").glob("0038_*.json")
    pc = json.loads(reference.read_bytes())
    assert RECORD["baseline"] == {"file": reference.relative_to(ROOT).as_posix(), "commit": pc["commit"]}
    rows = {row["board"]: row for row in pc["routers"]["hyperroute"]}
    for path in PATHS.values():
        assert set(path["live"]) == {"cli", "pcm"}
        for runs in path["live"].values():
            assert set(runs) == {"ecc83-pp", "pic_programmer", "complex_hierarchy"}
            for name, run in runs.items():
                assert SHA256.fullmatch(run["session_sha256"])
                for field in ("connections", "routed", "router_routed", "expansions", "session_sha256"):
                    assert run[field] == rows[name][field], (name, field)
                assert run["routed"] == run["connections"]
                assert run["new_violations"] == run["opens"] == 0
                assert run["baseline_errors"] == run["routed_errors"] == (1 if name == "complex_hierarchy" else 0)


def test_standalone_prompt_diagnostic_was_recorded():
    for path in PATHS.values():
        assert set(path["prompt"]) == {"cli", "pcm"}
        for probe in path["prompt"].values():
            assert probe["exit"] == 1 and probe["helper_present"] is False
            assert "tools/prompt_to_pcb.py" in probe["stderr"]
