# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the Item 225 record offline without reading or routing a board."""
import hashlib
import json
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[2]
RECORD = ROOT / "bench/sealed_eval/2026-12-30_item225-heldout2/results.json"
DIGEST = re.compile(r"[0-9a-f]{64}")


def test_sealed_eval_record():
    record = json.loads(RECORD.read_text(encoding="utf-8"))
    assert record["schema_version"] == 1
    assert record["proposal_id"] == "item225-v03-defaults-crtp-heldout2-2026-12-30"
    assert record["frozen_commit"] == "781b00cf1f837f46d9635caf2e2ea65081c12a5d"
    assert record["kicad_version"] == "10.0.9" and record["KR_NO_SWIG"] == 0
    assert record["control_options"] == ["--pass-rollback"]
    assert record["candidate_options"] == record["control_options"] + [
        "--conflict-repair", "--post-smooth-recovery", "--route-tidy", "--pour-layer-cost",
    ]
    assert record["corpus_status"] == "OPENED & RETIRED"
    assert record["utc_started_at"] < record["utc_finished_at"]
    assert DIGEST.fullmatch(record["router_binary_sha256"])
    manifest = (ROOT / "bench/corpus/heldout2/manifest.json").read_bytes()
    assert hashlib.sha256(manifest).hexdigest() == record["corpus_manifest_sha256"]
    entries = json.loads(manifest)["boards"]
    rows = record["boards"]
    total = record["aggregate"]
    assert len(entries) == len(rows) == total["valid_pairs"] == total["deterministic"] == 20
    assert len({row["board"] for row in rows}) == 20
    # Each of the three sessions must preserve the observed failure on these boards.
    # Every other session must have zero new DRC errors.
    failures = {
        "chaos_papagali": {"track_width": 199},
        "raspberry-pi-power-hub": {"drill_out_of_range": 47},
        "stm32c5-evaluation-board": {"via_diameter": 26},
    }
    for row, entry in zip(rows, entries):
        for field in ("board", "sha256", "project_sha256", "strata"):
            assert row[field] == entry[field]
        assert row["valid_pair"] and row["deterministic"] and row["byte_identical"]
        for arm, threads in (("control", 12), ("candidate_12t", 12), ("candidate_1t", 1)):
            run = row[arm]
            assert run["threads"] == threads and run["status"] == "ok"
            assert run["rules_match"] and not run["stopped_early"] and not run["large_pages_requested"]
            assert run["new_drc_violations"] == sum(run["new_drc_by_type"].values())
            assert run["routed_conns"] + run["opens"] == row["connections"]
            assert run["clean_conns"] == run["routed_conns"] - run["drc_invalidated_conns"]
            assert run["new_drc_by_type"] == failures.get(row["board"], {})
            assert run["pad_identities_preserved"] and run["clean_conns"] == run["independent_clean_conns"]
            assert run["vias"] >= 0 and run["wire_length_mm"] >= 0
            assert run["total_expansions"] == run["main_expansions"] + run["recovery_expansions"]
            assert DIGEST.fullmatch(run["ses_sha256"])
        assert row["candidate_12t"]["ses_sha256"] == row["candidate_1t"]["ses_sha256"]
        assert row["delta"]["clean_conns"] == row["candidate_12t"]["clean_conns"] - row["control"]["clean_conns"]
    changes = [row["delta"]["clean_conns"] for row in rows]
    assert total["delta"]["clean_conns"] == sum(changes)
    assert total["losses"] == sum(delta < 0 for delta in changes)
    for arm in ("control", "candidate_12t"):
        for metric, value in total[arm].items():
            assert round(sum(row[arm][metric] for row in rows), 1) == value
    assert record["drc_clean_pairs"]["valid_pairs"] == 20 - len(failures)
    zero_new_drc = all(row[arm]["new_drc_violations"] == 0
                       for row in rows for arm in ("control", "candidate_12t"))
    assert record["gates"]["zero_new_drc"] == zero_new_drc
    passed = zero_new_drc and min(changes) >= 0 and sum(changes) > 0
    assert record["verdict"] == ("PASS_FOR_V03_DEFAULTS" if passed else "REJECT_KEEP_CURRENT_DEFAULTS")
