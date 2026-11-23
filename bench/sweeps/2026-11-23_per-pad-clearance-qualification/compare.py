# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare completed Windows bench.py rows with the 9557422 control. Does not run a router."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
from kicad_roundtrip import violation_signature


def read(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def compare(board, row):
    name = board["board"]
    baseline = board["baseline"]
    if row["router_kind"] != "hyperroute" or row.get("error") or row["timed_out"] or row["router_exit"] not in (0, 2):
        raise ValueError(f"{name}: incomplete round trip")
    router = row["router"]
    if router["stopped_early"]:
        raise ValueError(f"{name}: router stopped early")
    dsn, ses = Path(router["input"]), Path(router["output"])
    if dsn.name != name + ".dsn" or ses.name != name + ".ses":
        raise ValueError(f"{name}: report names a different board")
    header, newline, body = dsn.read_text(encoding="utf-8").partition("\n")
    if not newline or not header.startswith("(pcb ") or not header.rstrip('"').endswith(dsn.name):
        raise ValueError(f"{name}: invalid DSN design header")
    body_hash = hashlib.sha256(body.encode("utf-8")).hexdigest()
    ses_hash = hashlib.sha256(ses.read_bytes()).hexdigest()
    before = read(row["unrouted_baseline"]["report"])["violations"]
    after = read(row["drc"]["report"])["violations"]
    stripped_signatures = sorted(violation_signature(v) for v in before)
    serialized = json.dumps(stripped_signatures, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    same_stripped = hashlib.sha256(serialized).hexdigest() == baseline["stripped_signatures_sha256"]
    remaining = Counter(stripped_signatures)
    positive_ids = {p["uuid"] for p in board["positive_pads"]}
    new_items = []
    pad_hits = Counter()
    for violation in after:
        signature = violation_signature(violation)
        if remaining[signature]:
            remaining[signature] -= 1
            continue
        new_items.append(signature)
        for uuid in positive_ids.intersection(i.get("uuid") for i in violation["items"]):
            pad_hits[uuid] += 1
    if Counter(new_items) != Counter(row["new_violations"]):
        raise ValueError(f"{name}: saved native reports disagree with the benchmark")
    measured = dict(kicad_routed=row["score"]["routed"], kicad_total=row["score"]["connections"],
                    router_routed=router["connections_routed"], router_total=router["connections"],
                    expansions=router["expansions"], drc_before=len(before), drc_after=len(after),
                    new_drc=len(new_items))
    # File the Windows count verbatim. New minus gone equals routed minus stripped.
    baseline_gone = baseline["drc_before"] + baseline["new_drc"] - baseline["drc_after"]
    gone_items = sorted(remaining.elements())
    delta = {key: value - baseline[key] for key, value in measured.items()}
    measured["gone_drc"] = len(gone_items)
    delta["gone_drc"] = len(gone_items) - baseline_gone
    body_matches = body_hash == board["candidate_export"]["dsn_body_sha256"]
    ses_matches = ses_hash == baseline["ses_sha256"]
    reasons = []
    if not router["large_pages"]["requested"] or row["pour_nets"]:
        reasons.append("routing options differ from the Windows baseline")
    if not body_matches:
        reasons.append("candidate DSN differs from audited export")
    if not same_stripped or delta["new_drc"] > 0 or delta["gone_drc"]:
        reasons.append("stripped signatures or native multiplicities changed; inspect both directions")
    if delta["kicad_total"] or delta["router_total"] or delta["kicad_routed"] < 0 or delta["router_routed"] < 0:
        reasons.append("connection population changed or routed count fell")
    if not positive_ids and (not ses_matches or any(delta.values())):
        reasons.append("expected unchanged control differs")
    if pad_hits:
        reasons.append("a physical pad with a local floor has a new native violation")
    physical = None
    if name == "ulx3s":
        from native_contacts import assess, snapshot
        controls = read(HERE / "ulx3s-controls.json")
        if controls["ses_sha256"] != baseline["ses_sha256"]:
            raise ValueError("ulx3s controls are for a different Windows session")
        sample = snapshot(before, after, dsn.with_suffix(".kicad_pcb"), dsn.with_suffix(".routed.kicad_pcb"))
        physical = assess(sample, controls["controls"])
        physical["candidate"] = sample
        references = physical["compared_with_controls"]
        if ses_matches and not references["windows"]["same_routed_copper"]:
            raise ValueError("ulx3s: saved session matches Windows but native routed copper differs")
        if references["windows"]["graphic_contacts"]["only_right"]:
            reasons.append("new physical copper contact with an RP1/RP3 graphic")
        if physical["unseen_physical_shorts"]:
            reasons.append("physical short absent from equal-copper controls, or increased contact multiplicity")
        if all(any(r["views"]["physical"].values()) for r in references.values()):
            reasons.append("physical witnesses differ from every equal-copper control; inspect additions and losses")
    return dict(board=name, suite=board["suite"], measured=measured, delta_from_windows_9557422=delta,
                gone_drc_signatures=gone_items, physical_contact_review=physical,
                native_stripped_signatures_match=same_stripped, new_drc_signatures=new_items,
                new_drc_by_type=dict(Counter(s.split("|", 1)[0] for s in new_items)),
                new_drc_on_positive_pad_uuids=dict(pad_hits), dsn_body_sha256=body_hash,
                dsn_matches_audited_export=body_matches, ses_sha256=ses_hash,
                ses_matches_windows_9557422=ses_matches, review=reasons)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--demos", required=True, type=Path, help="eight raw bench.py rows")
    parser.add_argument("--krt", required=True, type=Path, help="21 raw bench.py rows")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    inventory = read(HERE / "inventory.json")
    results = []
    for suite, path in (("demos", args.demos), ("krt-boards", args.krt)):
        expected = [b for b in inventory["boards"] if b["suite"] == suite]
        rows = read(path)
        by_name = {r["board"]: r for r in rows}
        if len(rows) != len(by_name) or set(by_name) != {b["board"] for b in expected}:
            raise ValueError(f"{suite}: missing, extra or duplicate boards")
        results.extend(compare(b, by_name[b["board"]]) for b in expected)
    report = dict(baseline_source=inventory["baseline_source"],
                  demos_run_sha256=hashlib.sha256(args.demos.read_bytes()).hexdigest(),
                  krt_run_sha256=hashlib.sha256(args.krt.read_bytes()).hexdigest(), boards=results)
    args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    flagged = [r["board"] for r in results if r["review"]]
    print(f"{len(results)} compared; review: {', '.join(flagged) or 'none'}")
    return int(bool(flagged))


if __name__ == "__main__":
    sys.exit(main())
