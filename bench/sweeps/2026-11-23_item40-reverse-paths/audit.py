"""Verify a full downloaded hosted handoff before admitting any native verdicts."""
import argparse
import hashlib
import math
import re
import sys
from geometry import digest, fingerprint, ses_delta, session_copper, trace_copper
from pathlib import Path

from recheck import checked_dsn_header, copper_islands, drc_findings, dsn_body
from judge import BOARDS, HISTORY, check_replay, load, native_counts, restore, save, sha

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))



def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_geometry(control, trial, net, explanation):
    scale, before = control
    trial_scale, after = trial
    require(scale == trial_scale and not before - after, "altered baseline copper or resolution")
    extra = list((after - before).elements())
    require(extra and all(owner == net for owner, _ in extra), "unexpected candidate net")
    length = 0.0
    vias = segments = 0
    for _, primitive in extra:
        if primitive[0] == "via":
            vias += 1
            continue
        _, _, width, *coordinates = primitive
        require(int(width) > 0 and len(coordinates) >= 4 and not len(coordinates) % 2, "malformed path")
        points = list(zip(map(int, coordinates[::2]), map(int, coordinates[1::2])))
        segments += len(points) - 1
        length += math.fsum(math.dist(a, b) for a, b in zip(points, points[1:])) / (scale * 1000)
    # Rounding each endpoint to the SES lattice can perturb a segment by sqrt(2) units.
    # The historical path_mm display independently rounds to the nearest 0.001 mm.
    tolerance = math.sqrt(2) * segments / (scale * 1000) + 0.000500001
    require(abs(length - explanation["path_mm"]) <= tolerance, "candidate length differs")
    require(vias == explanation["path_vias"], "candidate via count differs")
    return {"length_mm": length, "segments": segments, "vias": vias}


def raw_drc(path, source):
    raw = load(path)
    require(raw["source"] == source and raw["kicad_version"] == "10.0.8", "wrong native board or version")
    require(raw["included_severities"] == ["error"], "unexpected DRC severity filter")
    return native_counts(raw)


def audit(board, handoff):
    import json
    evidence = handoff / "evidence"
    record = load(evidence / "judgments.json")
    require(set(record["rules_sha256"]) == {".kicad_pro", ".kicad_dru"}, "missing rule inventory")
    hashes = [record["rules_sha256"][".kicad_pro"], record["source_sha256"], record["dsn_sha256"]]
    if record["rules_sha256"][".kicad_dru"] is not None:
        hashes.append(record["rules_sha256"][".kicad_dru"])
    require(all(isinstance(h, str) and re.fullmatch(r"[0-9a-f]{64}", h) for h in hashes),
            "missing input fingerprint")
    inputs = handoff / "input-manifest.json"
    manifest = load(inputs)
    require(record["input_manifest_sha256"] == sha(inputs) and "10.0.8" in manifest["kicad_package"]
            and all(manifest[k] == record[k] for k in ("board", "source_sha256", "dsn_sha256", "rules_sha256")),
            "input fingerprints differ from the independently staged pre-route manifest")
    orig = HISTORY / "runs" / f"default_{board}.route.json"
    report = handoff / f"{board}.route.json"
    require(record["board"] == board and record["historical_report_sha256"] == sha(orig), "wrong archive")
    require(sha(report) == record["replay_report_sha256"] == sha(evidence / "replay.route.json"), "wrong replay")
    selected = check_replay(load(orig), load(report), board)
    index = [json.loads(s) for s in (handoff / f"{board}.ses.cases.jsonl").read_text().splitlines()]
    require((handoff / f"{board}.ses.cases.jsonl").read_bytes() == (evidence / "traces.jsonl").read_bytes(),
            "capture trace index differs")
    traces = {(r["net"], r["pad"]): r for r in index}
    expected = {k: r["file"] for k, r in traces.items()}
    identities = {(r["net"], r["pad"]): r["file"] for r in record["cases"]}
    require(len(index) == len(record["cases"]) == len(selected) == len(set(expected.values()))
            and identities == expected and set(expected) == set(selected), "partial or duplicate candidate coverage")
    require(set(expected.values()) == {p.name for p in handoff.glob("trial-*.ses")}, "trial files differ from index")
    baseline = handoff / f"{board}.ses"
    require(sha(baseline) == sha(evidence / "baseline.ses") == record["baseline_ses_sha256"], "wrong control SES")
    control = evidence / "control.drc.json"
    historical_scores = load(HISTORY / "runs" / ("default_video.json" if board == "video" else "default_7boards.json"))
    score, = (row for row in historical_scores if row["board"] == board)
    require(raw_drc(control, "control.kicad_pcb") == ({}, score["drc"]["unconnected"])
            and record["control_unconnected"] == score["drc"]["unconnected"]
            and record["control_copper"] == score["copper"], "wrong native control")
    text = baseline.read_bytes().decode("utf-8")
    lines = text.splitlines(keepends=True)
    copper = session_copper(text)
    staged = evidence / "routed-input.dsn"
    body = dsn_body(staged, board)
    body_hash = hashlib.sha256(body).hexdigest()
    reimports = handoff / "reimports"
    fresh = reimports / "fresh.dsn"
    require(sha(staged) == manifest["dsn_sha256"] and dsn_body(fresh, board) == body,
            "actual routed DSN differs from manifest or independently exported DSN")
    require({p.name for p in reimports.iterdir() if p.is_dir()} == {Path(v).stem for v in expected.values()},
            "incomplete independent native re-imports")
    owner = load(reimports / "fresh-source.json")
    require(owner == {k: record["cases"][0][k] for k in ("file", "net", "pad")}, "wrong staged export owner")
    verdicts = []
    control_board_hash = record["cases"][0].get("control_native_board_sha256")
    control_islands_cache = {}
    for case in record["cases"]:
        net, pad, filename = case["net"], case["pad"], case["file"]
        require(re.fullmatch(r"trial-[1-9][0-9]*\.ses", filename), "unexpected session name")
        trial = handoff / filename
        data = restore(lines, case["insertions"])
        require(data == trial.read_bytes() and sha(trial) == case["sha256"], "wrong trial SES")
        replayed = session_copper(data.decode("utf-8"))
        geometry = check_geometry(copper, replayed, net, selected[net, pad])
        row = traces[net, pad]
        searched = fingerprint(trace_copper(row, copper[0]))
        require(case["trace_sha256"] == digest(row)
                and searched == fingerprint(ses_delta(replayed[1] - copper[1], row, copper[0]))
                and case["native_import"]["delta"] == searched, "candidate differs from captured search or native import")
        require(all(re.fullmatch(r"[0-9a-f]{64}", case["native_import"][k]) for k in ("before", "after")),
                "missing native import fingerprints")
        require(set(case["copper"]) == {"vias", "tracks", "track_mm"}, "missing native copper stats")
        label = trial.stem
        require(case["drc_file"] == label + ".drc.json", "wrong trial report name")
        drc = evidence / case["drc_file"]
        require(case["native_drc_sha256"] == sha(drc) and case["control_drc_sha256"] == sha(control)
                and case["control_ses_sha256"] == sha(baseline), "native report or control hash differs from adjudication")
        types, opens = raw_drc(drc, label + ".kicad_pcb")
        require((types, sum(types.values()), opens) ==
                (case["violation_types"], case["violations"], case["unconnected"]), "wrong trial DRC counts")
        folder = reimports / label
        receipt = load(folder / "receipt.json")
        header = bytes.fromhex(receipt["fresh_header_hex"])
        checked_dsn_header(header, board)
        require(hashlib.sha256(header + b"\n" + body).hexdigest() == receipt["fresh_dsn"],
                "fresh DSN raw hash differs from independent receipt")
        if filename == owner["file"]:
            require(sha(fresh) == receipt["fresh_dsn"], "staged fresh DSN raw hash differs from owner receipt")
        expected_boards = {"control": case.get("control_native_board_sha256"),
                           "candidate": case.get("trial_native_board_sha256")}
        require(all(isinstance(value, str) and re.fullmatch(r"[0-9a-f]{64}", value)
                    for value in expected_boards.values()), "invalid native board SHA-256")
        require(expected_boards["control"] == control_board_hash, "inconsistent control board SHA-256")
        require(receipt["net"] == net and receipt["pad"] == pad and receipt["trial"] == sha(trial)
                and receipt["control"] == sha(baseline) and receipt["native_import"] == case["native_import"]
                and receipt.get("native_board_sha256") == expected_boards
                and receipt["routed_dsn"] == sha(staged) and receipt["dsn_body"] == body_hash,
                "independent re-import does not match the captured case")
        layer_key = tuple(row["layers"])
        if layer_key not in control_islands_cache:
            control_islands_cache[layer_key] = copper_islands(copper, row["layers"])
        trial_islands = copper_islands(replayed, row["layers"])
        for filename, source, primary, counts, field, islands in (
            ("control.drc.json", "control.kicad_pcb", control, ({}, record["control_unconnected"]),
             "control_report", control_islands_cache[layer_key]),
            ("candidate.drc.json", "candidate.kicad_pcb", drc, (types, opens), "candidate_report", trial_islands),
        ):
            independent = folder / filename
            require(sha(independent) == receipt[field] and raw_drc(independent, source) == counts
                    and drc_findings(load(independent), islands) == drc_findings(load(primary), islands),
                    "independent native DRC differs from adjudication")
        verdicts.append(dict(net=net, pad=pad, judgment="refused" if types else "clean",
                             native_error_types=types, open_connections=opens, geometry=geometry,
                             independent_receipt_sha256=sha(folder / "receipt.json"),
                             independent_report_sha256=receipt["candidate_report"], search_trace_sha256=digest(row), native_geometry=case["native_import"],
                             session_sha256=case["sha256"], native_report_sha256=sha(drc),
                             control_session_sha256=record["baseline_ses_sha256"], control_report_sha256=sha(control)))
    return dict(board=board, historical_geometry_association="ambiguous: original vertices unavailable",
                scope="KiCad verdicts apply to diagnostic-matched reconstructed sessions",
                source_sha256=record["source_sha256"], rules_sha256=record["rules_sha256"],
                dsn_sha256=record["dsn_sha256"], historical_report_sha256=sha(orig), replay_report_sha256=sha(report),
                cases=verdicts)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=BOARDS)
    parser.add_argument("handoff", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    result = audit(args.board, args.handoff)
    if args.output.exists():
        parser.error("choose a new output file")
    save(args.output, result)
