"""Check an isolated replay against the historical diagnostics, then run native KiCad DRC.

Run with KiCad's Python and the historical kicad_roundtrip module on PYTHONPATH.
The capture directory is disposable. Evidence output must be a new directory.
"""
import argparse
import hashlib
import json
import shutil

from native_ids import stabilize

from geometry import checked_import, digest, native_copper, session_copper, trace_copper, ses_delta, fingerprint
from pathlib import Path

HISTORY = Path(__file__).resolve().parent.parent / "2026-11-22_completeness-gaps"
BOARDS = {"video": 29, "kit-dev-coldfire-xilinx_5213": 6}
RULES = (".kicad_pro", ".kicad_dru")


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def save(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8", newline="\n")


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def rule_hashes(board):
    return {ext: sha(board.with_suffix(ext)) if board.with_suffix(ext).exists() else None
            for ext in RULES}


def cases(report):
    selected = {}
    for n in report["unrouted_details"]:
        for e in n["explain"]:
            if e["conflict_cells"] == 0 and e["reverse_cells"] > 0:
                key = n["net"], e["pad"]
                if key in selected:
                    raise ValueError(f"duplicate reverse-only explanation: {key}")
                selected[key] = e
    return selected


def check_replay(original, replay, board):
    for key in ("unrouted_details", "connections", "connections_routed", "grid_um",
                "grid_nx", "grid_ny", "searches", "expansions", "nets_dropped_by_verifier"):
        if original[key] != replay[key]:
            raise ValueError(f"{board}: replay differs from archived {key}")
    selected = cases(original)
    if len(selected) != BOARDS[board]:
        raise ValueError(f"{board}: unexpected reverse-only count {len(selected)}")
    return selected


def inserted_lines(base, trial):
    """The trial writer only inserts copper. Store its exact bytes as line insertions."""
    i = 0
    additions = []
    for line in trial:
        if i < len(base) and base[i] == line:
            i += 1
        elif line.lstrip().startswith(("(wire ", "(via ", "(net ", "(padstack ", "(shape ", "(attach ", ")")):
            additions.append([i, line])
        else:
            raise ValueError(f"unexpected session change: {line[:90]}")
    if i != len(base) or not any(line.lstrip().startswith(("(wire ", "(via ")) for _, line in additions):
        raise ValueError("trial failed the insertion-only copper check")
    return additions


def restore(base, additions):
    lines = base.copy()
    for offset, line in reversed(additions):
        lines.insert(offset, line)
    return "".join(lines).encode("utf-8")


def native_counts(raw):
    from collections import Counter
    if not isinstance(raw["violations"], list) or not isinstance(raw["unconnected_items"], list):
        raise ValueError("incomplete native DRC report")
    return dict(Counter(v["type"] for v in raw["violations"])), len(raw["unconnected_items"])


def judge(source, capture, output):
    import kicad_roundtrip as kr
    import pcbnew

    board = source.stem
    original_path = HISTORY / "runs" / f"default_{board}.route.json"
    original = load(original_path)
    report = capture / f"{board}.route.json"
    selected = check_replay(original, load(report), board)
    baseline = capture / f"{board}.ses"
    index = [json.loads(s) for s in (capture / f"{board}.ses.cases.jsonl").read_text().splitlines()]
    if len(index) != len(selected) or {(r["net"], r["pad"]) for r in index} != set(selected):
        raise ValueError("trial index does not cover precisely the original reverse-only cases")
    output.mkdir(parents=True, exist_ok=False)
    shutil.copyfile(capture / f"{board}.ses.cases.jsonl", output / "traces.jsonl")
    stripped = capture / source.name
    rules = rule_hashes(source)
    if not rules[".kicad_pro"] or rule_hashes(stripped) != rules:
        raise ValueError("missing project or stripped board rules differ from source")
    base_lines = baseline.read_bytes().decode().splitlines(keepends=True)
    shutil.copyfile(baseline, output / "baseline.ses")
    shutil.copyfile(report, output / "replay.route.json")
    shutil.copyfile(capture / f"{board}.dsn", output / "routed-input.dsn")
    scorefile = "default_video.json" if board == "video" else "default_7boards.json"
    historical_score = next(r for r in load(HISTORY / "runs" / scorefile) if r["board"] == board)

    def inspect(session, label):
        result = capture / f"{label}.kicad_pcb"
        kr.import_ses(str(stripped), str(session), str(result))
        if rule_hashes(result) != rules:
            raise ValueError(f"{label}: imported board does not have the pinned project rules")
        board_hash = stabilize(result)
        drc = output / f"{label}.drc.json"
        summary = kr.drc(str(result), str(drc))
        types, unconnected = native_counts(load(drc))
        if (types, unconnected) != (summary["violation_types"], summary["unconnected"]):
            raise ValueError(f"{label}: native counts differ from the reporting harness")
        return summary, kr.copper_stats(str(result)), board_hash

    control, copper, control_board_hash = inspect(baseline, "control")
    control_report_sha = sha(output / "control.drc.json")
    control_ses_sha = sha(baseline)
    native_control = native_copper(pcbnew, capture / "control.kicad_pcb")
    scale, baseline_items = session_copper("".join(base_lines))
    if control["violations"] or control["unconnected"] != historical_score["drc"]["unconnected"]:
        raise ValueError("native control differs from the clean historical session")
    if copper != historical_score["copper"]:
        raise ValueError(f"native control copper differs: {copper} != {historical_score['copper']}")
    result = {"board": board, "kicad": pcbnew.Version(), "source_sha256": sha(source),
              "rules_sha256": rules, "dsn_sha256": sha(capture / f"{board}.dsn"),
              "historical_report_sha256": sha(original_path), "replay_report_sha256": sha(report),
              "baseline_ses_sha256": sha(baseline), "control_unconnected": control["unconnected"],
              "control_copper": copper, "cases": []}
    for row in index:
        session = capture / row["file"]
        label = session.stem
        trial = session.read_bytes()
        additions = inserted_lines(base_lines, trial.decode().splitlines(keepends=True))
        if restore(base_lines, additions) != trial:
            raise ValueError(f"{label}: saved insertions cannot restore the adjudicated session")
        scale2, trial_items = session_copper(trial.decode("utf-8"))
        net = row["net"]
        expected = trace_copper(row, scale)
        if scale != scale2 or baseline_items - trial_items or fingerprint(expected) != fingerprint(
                ses_delta(trial_items - baseline_items, row, scale)):
            raise ValueError(f"{label}: emitted geometry differs from the searched path")
        drc, stats, trial_board_hash = inspect(session, label)
        imported = checked_import(native_control, native_copper(pcbnew, capture / f"{label}.kicad_pcb"), expected, net)
        if stats["track_mm"] <= copper["track_mm"] and stats["vias"] <= copper["vias"]:
            raise ValueError(f"{label}: no added copper observed after import")
        result["cases"].append(dict(net=row["net"], pad=row["pad"], cause="reverse-only", how="shown",
                                    file=row["file"], sha256=sha(session), insertions=additions,
                                    native_import=imported, trace_sha256=digest(row),
                                    control_native_board_sha256=control_board_hash, trial_native_board_sha256=trial_board_hash,
                                    control_ses_sha256=control_ses_sha, control_drc_sha256=control_report_sha,
                                    native_drc_sha256=sha(output / f"{label}.drc.json"),
                                    drc_file=f"{label}.drc.json", violations=drc["violations"],
                                    violation_types=drc["violation_types"], unconnected=drc["unconnected"],
                                    copper=stats))
    inputs = load(capture / "input-manifest.json")
    for key in ("board", "source_sha256", "dsn_sha256", "rules_sha256"):
        if result[key] != inputs[key]:
            raise ValueError(f"input disagrees with pre-route manifest: {key}")
    result["input_manifest_sha256"] = sha(capture / "input-manifest.json")
    save(output / "judgments.json", result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "capture", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    judge(args.source, args.capture, args.output)
