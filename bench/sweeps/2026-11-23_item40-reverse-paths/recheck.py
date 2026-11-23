"""Re-import one saved candidate and its control under the matching KiCad project rules."""
import argparse
import hashlib
import json
import re
import shutil

from native_ids import stabilize
from pathlib import Path

from judge import load, native_counts, restore, rule_hashes, sha
from geometry import checked_import, digest, native_copper, session_copper, trace_copper


def drc_findings(report):
    """Compare complete violations and opens from native millimetre reports."""
    if report.get("coordinate_units") != "mm":
        raise ValueError("unexpected native DRC coordinate units")
    def ordered(entries):
        return sorted(json.dumps(entry, sort_keys=True) for entry in entries)
    def finding(entry):
        signature = dict(entry)
        if "items" in entry:
            signature["items"] = ordered(entry["items"])
        return signature

    errors = []
    for violation in report["violations"]:
        signature = finding(violation)
        if violation.get("type") == "shorting_items":
            detail = re.fullmatch(r"Items shorting two nets \(nets (.+)\)", violation.get("description", ""))
            if detail and detail[1].count(" and ") == 1:
                signature["description"] = "Items shorting two nets (nets " + " and ".join(
                    sorted(detail[1].split(" and "))) + ")"
        errors.append(signature)
    return ordered(errors), ordered(finding(entry) for entry in report["unconnected_items"])


def checked_dsn_header(header, board_name):
    match = re.fullmatch(rb'\(pcb (?:"([^"\r\n]+)"|([^()\s"]+))\r?', header)
    if not match:
        raise ValueError("malformed DSN header")
    filename = (match[1] or match[2]).replace(b"\\", b"/").rsplit(b"/", 1)[-1]
    if filename != (board_name + ".dsn").encode("utf-8"):
        raise ValueError("unexpected board name in DSN header")


def split_dsn(path, board_name):
    header, sep, body = path.read_bytes().partition(b"\n")
    checked_dsn_header(header, board_name)
    if not sep or not body:
        raise ValueError("missing DSN body")
    return header, body


def dsn_body(path, board_name):
    return split_dsn(path, board_name)[1]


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
    stripped, fresh_dsn = kr.prepare(str(source), str(work))
    routed_dsn = evidence / "routed-input.dsn"
    fresh = Path(fresh_dsn)
    header, body = split_dsn(fresh, source.stem)
    if sha(routed_dsn) != record["dsn_sha256"] or dsn_body(routed_dsn, source.stem) != body:
        raise ValueError("routed DSN differs from fresh export of source board")
    body_sha = hashlib.sha256(body).hexdigest()
    session = work / "candidate.ses"
    session.write_bytes(trial)
    board_hashes = {}
    for label, ses, expected_types, expected_open, expected_copper in (
        ("control", baseline, {}, record["control_unconnected"], record["control_copper"]),
        ("candidate", session, case["violation_types"], case["unconnected"], case["copper"]),
    ):
        board = work / f"{label}.kicad_pcb"
        kr.import_ses(stripped, str(ses), str(board))
        if rule_hashes(board) != record["rules_sha256"]:
            raise ValueError(f"{label}: project rules differ")
        board_hashes[label] = stabilize(board)
        field = "control_native_board_sha256" if label == "control" else "trial_native_board_sha256"
        if board_hashes[label] != case[field]:
            raise ValueError(f"{label}: complete canonical native board hash differs after re-import")
        raw = work / f"{label}.drc.json"
        kr.drc(str(board), str(raw))
        types, unconnected = native_counts(load(raw))
        if (types, unconnected, kr.copper_stats(str(board))) != (expected_types, expected_open, expected_copper):
            raise ValueError(f"{case['file']} {label}: expected {expected_types}, {expected_open} opens, {expected_copper}; "
                             f"native DRC gave {types}, {unconnected} opens, {kr.copper_stats(str(board))}")
        saved_report = control if label == "control" else saved
        if drc_findings(load(raw)) != drc_findings(load(saved_report)):
            raise ValueError(f"{label}: native violation items or unconnected endpoints differ")
        print(f"{label}: {sum(types.values())} DRC errors, {unconnected} opens; {raw}")

    imported = checked_import(native_copper(pcbnew, work / "control.kicad_pcb"),
                              native_copper(pcbnew, work / "candidate.kicad_pcb"), expected, net)
    if imported != case["native_import"]:
        raise ValueError("native import differs from saved adjudication")

    return dict(net=net, pad=pad, trial=case["sha256"], control=sha(baseline), native_import=imported, native_board_sha256=board_hashes,
                routed_dsn=sha(routed_dsn), fresh_dsn=sha(fresh), fresh_header_hex=header.hex(), dsn_body=body_sha,
                control_report=sha(work / "control.drc.json"), candidate_report=sha(work / "candidate.drc.json"))


def recheck_all(source, evidence, work, receipts):
    from judge import save
    receipts.mkdir(parents=True, exist_ok=False)
    cases = load(evidence / "judgments.json")["cases"]
    failures = {}
    for i, case in enumerate(cases):
        label = Path(case["file"]).stem
        folder = work / label
        dest = receipts / label
        dest.mkdir()
        try:
            receipt = recheck(source, evidence, case["net"], case["pad"], folder)
        except (ValueError, OSError, SystemExit) as error:
            failures[label] = str(error)
            for report in folder.glob("*.drc.json"):
                shutil.copyfile(report, dest / report.name)
            continue
        for filename in ("control.drc.json", "candidate.drc.json"):
            shutil.copyfile(folder / filename, dest / filename)
        if i == 0:
            shutil.copyfile(folder / (source.stem + ".dsn"), receipts / "fresh.dsn")
            save(receipts / "fresh-source.json", {k: case[k] for k in ("file", "net", "pad")})
        save(dest / "receipt.json", receipt)
    if failures:
        save(receipts / "failures.json", failures)
        raise ValueError(f"independent native rechecks failed: {failures}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "evidence", "work"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--net")
    parser.add_argument("--pad")
    parser.add_argument("--all", dest="receipts", type=Path, help="recheck all cases and stage the native receipts here")
    args = parser.parse_args()
    if args.receipts and args.net is None and args.pad is None:
        recheck_all(args.source, args.evidence, args.work, args.receipts)
    elif not args.receipts and args.net is not None and args.pad is not None:
        recheck(args.source, args.evidence, args.net, args.pad, args.work)
    else:
        parser.error("supply --all RECEIPTS or both --net and --pad")
