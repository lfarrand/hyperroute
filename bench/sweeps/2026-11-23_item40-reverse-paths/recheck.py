"""Re-import one saved candidate and its control under the matching KiCad project rules."""
import argparse
import hashlib
from pathlib import Path

from judge import load, native_counts, restore, rule_hashes, sha


def recheck(source, evidence, net, pad, work):
    import kicad_roundtrip as kr
    import pcbnew

    record = load(evidence / "judgments.json")
    if pcbnew.Version() != record["kicad"]:
        raise ValueError("KiCad version differs from the replay")
    if source.stem != record["board"] or sha(source) != record["source_sha256"]:
        raise ValueError("source board differs from the recorded demo")
    if rule_hashes(source) != record["rules_sha256"]:
        raise ValueError("source project or custom rules differ")
    case, = (r for r in record["cases"] if (r["net"], r["pad"]) == (net, pad))
    baseline = evidence / "baseline.ses"
    if sha(baseline) != record["baseline_ses_sha256"]:
        raise ValueError("baseline session differs")
    trial = restore(baseline.read_bytes().decode("utf-8").splitlines(keepends=True), case["insertions"])
    if hashlib.sha256(trial).hexdigest() != case["sha256"]:
        raise ValueError("restored trial session differs")

    work.mkdir(parents=True, exist_ok=False)
    stripped, _ = kr.prepare(str(source), str(work))
    session = work / "candidate.ses"
    session.write_bytes(trial)
    for label, ses, expected_types, expected_open, expected_copper in (
        ("control", baseline, {}, record["control_unconnected"], record["control_copper"]),
        ("candidate", session, case["violation_types"], case["unconnected"], case["copper"]),
    ):
        board = work / f"{label}.kicad_pcb"
        kr.import_ses(stripped, str(ses), str(board))
        if rule_hashes(board) != record["rules_sha256"]:
            raise ValueError(f"{label}: project rules differ")
        raw = work / f"{label}.drc.json"
        kr.drc(str(board), str(raw))
        types, unconnected = native_counts(load(raw))
        if (types, unconnected, kr.copper_stats(str(board))) != (expected_types, expected_open, expected_copper):
            raise ValueError(f"{label}: saved judgment did not reproduce")
        print(f"{label}: {sum(types.values())} DRC errors, {unconnected} opens; {raw}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "evidence", "work"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--net", required=True)
    parser.add_argument("--pad", required=True)
    args = parser.parse_args()
    recheck(args.source, args.evidence, args.net, args.pad, args.work)
