"""Re-import one saved candidate and its control under the matching KiCad project rules."""
import argparse
import hashlib
import json
from pathlib import Path

from judge import load, native_counts, restore, rule_hashes, sha
from geometry import checked_import, digest, native_copper, session_copper, trace_copper


def violation_items(report):
    """Re-import assigns fresh item UUIDs. Match the complete error type, rule, location and items."""
    def ordered(entries):
        return sorted(json.dumps(entry, sort_keys=True) for entry in entries)
    errors = []
    for violation in report["violations"]:
        signature = dict(violation)
        signature["items"] = ordered([{k: v for k, v in item.items() if k != "uuid"}
                                      for item in violation.get("items", [])])
        errors.append(signature)
    return ordered(errors)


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

    rows = [json.loads(line) for line in (evidence / "traces.jsonl").read_text().splitlines()]
    row, = (r for r in rows if (r["net"], r["pad"]) == (net, pad))
    if case["trace_sha256"] != digest(row):
        raise ValueError("captured trace differs")
    control = evidence / "control.drc.json"
    saved = evidence / case["drc_file"]
    if sha(control) != case["control_drc_sha256"] or sha(saved) != case["native_drc_sha256"]:
        raise ValueError("saved native report hash differs from adjudication")
    expected = trace_copper(row, session_copper(trial.decode("utf-8"))[0])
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
        saved_report = control if label == "control" else saved
        if violation_items(load(raw)) != violation_items(load(saved_report)):
            raise ValueError(f"{label}: native violation items differ")
        print(f"{label}: {sum(types.values())} DRC errors, {unconnected} opens; {raw}")

    imported = checked_import(native_copper(pcbnew, work / "control.kicad_pcb", net),
                              native_copper(pcbnew, work / "candidate.kicad_pcb", net), expected)
    if imported != case["native_import"]:
        raise ValueError("native import differs from saved adjudication")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "evidence", "work"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--net", required=True)
    parser.add_argument("--pad", required=True)
    args = parser.parse_args()
    recheck(args.source, args.evidence, args.net, args.pad, args.work)
