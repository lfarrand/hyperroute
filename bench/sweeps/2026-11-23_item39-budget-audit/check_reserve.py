"""Score the pinned step 18 experiment, including policies that fail the routing targets."""
import argparse
import hashlib
import json
import re
from pathlib import Path

from check_capture import CLASSIFIER, ledger, load, matched_pads, plain_net_name, require, session_hash
from ci_regression import check
from kicad_roundtrip import project_rules

HERE = Path(__file__).resolve().parent
MAIN = "07d9e0378e72788f83e5e1485e28fdba498c6c73"
# Reproduce the gate verdict archived with the step 18 capture.
GATE_BASELINES = load(HERE, "step18-gate-baselines.json")
BASELINES = GATE_BASELINES["regression"]
FULL_BASELINES = GATE_BASELINES["full"]
TRIAL = "5e86ae68698afc1c728f1e332c0022ca59ccb0a2"
RESERVES = {"repair": 20_000_000, "cleanup second chance": 16_000_000}
TARGETS = {"video": 1357, "kit-dev-coldfire-xilinx_5213": 518}


WORK_FIELDS = ("expansions", "searches", "connections_routed")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def complete_run(row):
    return ("error" not in row and row.get("timed_out") is False
            and type(row.get("router_exit")) is int and row["router_exit"] in (0, 2)
            and row["router"].get("stopped_early") is False)


def qualification_failures(name, base, trial, same_session):
    reasons = []
    if trial["router"]["connections_routed"] < base["router"]["connections_routed"]:
        reasons.append("router routed count regressed")
    if trial["class_width_issues"]:
        reasons.append("class width violations")
    if trial["off_board"]["router_agrees"] is not True:
        reasons.append("off-board pad disagreement")
    if name not in TARGETS and not same_session:
        reasons.append("non-target session changed")
    return reasons


def determinism_failures(data, expected, scored_dir, *, targets=False):
    """Bind determinism results to the actual scored inputs, sessions and router work."""
    rows = data["rows"]
    require(len(rows) == len(expected) and {row["board"] for row in rows} == set(expected),
            "incomplete or duplicate determinism boards")
    require(isinstance(data["failures"], list), "malformed determinism failures")
    failures = list(data["failures"])
    if targets:
        executable = (scored_dir / "router-sha256.txt").read_text().strip()
        require(re.fullmatch(r"[a-f0-9]{64}", executable) and data["executable_sha256"] == executable
                and data["router_head"] == TRIAL, "target determinism executable or source differs")
    for row in rows:
        name = row["board"]
        board = expected[name]
        capture = scored_dir / ("capture" if name in FULL_BASELINES else "gate-rules")
        work = board["router"]
        session = digest(capture / (name + ".ses"))

        def matches(run):
            return (run.get("sha256") == session and all(type(run.get(field)) is int and
                    run[field] == work[field] for field in WORK_FIELDS))

        if row.get("ok") is not True or not matches(row):
            failures.append(f"{name}: determinism row failed or differs from scored session/work")
        if targets:
            require(row["dsn_sha256"] == digest(capture / (name + ".dsn")), f"{name}: target DSN differs")
            require(type(row.get("original_workers")) is int and row["original_workers"] == work["workers"]
                    and row["max_scratch_mb"] == 8192, f"{name}: unexpected original workers or replay scratch cap")
            if row["supplementary_score"] != board["score"] or row["supplementary_new_violations"]:
                failures.append(f"{name}: scratch-qualified scoring differs or adds DRC violations")
            require(row["project_args"] == project_rules(capture / (name + ".dsn")),
                    f"{name}: replay project options differ from scored project")
            workers = {"scored": 8, "1t": 1, "8t-a": 8, "8t-b": 8}
            require(set(row["runs"]) == workers.keys(), f"{name}: missing target worker runs")
            for tag, count in workers.items():
                run = row["runs"][tag]
                if (not matches(run) or type(run.get("workers")) is not int or run["workers"] != count
                        or run.get("stopped_early") is not False or type(run.get("router_exit")) is not int
                        or run["router_exit"] != board["router_exit"]):
                    failures.append(f"{name}/{tag}: worker run failed or differs from scored result")
    return failures


def rows(folder, head):
    require((folder / "router-head.txt").read_text().strip() == head, f"{folder}: wrong router head")
    require((folder / "classifier-head.txt").read_text().strip() == CLASSIFIER, f"{folder}: wrong classifier")
    data = load(folder, "bench.json")
    indexed = {r["board"]: r for r in data}
    require(len(data) == len(indexed) and indexed.keys() == FULL_BASELINES.keys(), f"{folder}: incomplete suite")
    for name, row in indexed.items():
        require(complete_run(row),
                f"{folder}/{name}: incomplete run")
    return indexed


def former_clear_pads(previous, base, trial, detail):
    matched = {}
    for edge in detail["connections"]:
        if edge["match"] == "endpoint":
            e = detail["explanations"][edge["explanation"]]
            key = (e["net"], e["pad"])
            require(key not in matched, f"duplicate endpoint match: {key}")
            matched[key] = edge["cause"]
    explained = {(e["net"], e["pad"]) for e in detail["explanations"]}
    deficits = [{plain_net_name(n["net"]): n["missing"] for n in row["router"]["unrouted_details"]}
                for row in (base, trial)]
    result = []
    for item in previous:
        net, pad = item["net"], item["pad"]
        status = matched.get((net, pad))
        if status is None:
            status = "open explanation without endpoint match" if (net, pad) in explained else "absent from open explanations"
        result.append(dict(net=net, pad=pad, observed=status, main_net_missing=deficits[0].get(net, 0),
                           trial_net_missing=deficits[1].get(net, 0)))
    return result


def evaluate(control, reserve, explained):
    old = load(HERE, "step17-joined.json")
    controls, trials, explanations = rows(control, MAIN), rows(reserve, TRIAL), rows(explained, TRIAL)
    gaps = load(explained, "gaps.json")
    require(gaps.keys() == controls.keys(), "incomplete classifier data")
    results = {}
    for name in sorted(controls):
        base, trial, expl = (s[name] for s in (controls, trials, explanations))
        sessions = []
        for folder in (control, reserve, explained):
            capture = folder / "capture"
            body = (capture / (name + ".dsn")).read_bytes().split(b"\n", 1)[1]
            require(hashlib.sha256(body).hexdigest() == old[name]["dsn_body_sha256"], f"{name}: changed DSN body")
            sessions.append(session_hash(capture / (name + ".ses")))
        require(sessions[0] == old[name]["ses_body_sha256"] and base["score"] == old[name]["score"],
                f"{name}: control differs from step 17")
        require(sessions[1] == sessions[2] and trial["score"] == expl["score"]
                and len(trial["new_violations"]) == len(expl["new_violations"]), f"{name}: reporting changed outcome")
        for row in (base, trial, expl):
            require(sum(p["expansions"] for p in row["router"]["phases"]) == row["router"]["expansions"],
                    f"{name}: phase work does not reconcile")
        require(base["score"]["connections"] == trial["score"]["connections"]
                and base["router"]["connections"] == trial["router"]["connections"], f"{name}: changed score denominator")
        def routing_work(row):
            return [(p["phase"], p["searches"], p["expansions"], p["coarse_expansions"]) for p in row["router"]["phases"] if p["phase"] != "export"]
        require(routing_work(trial) == routing_work(expl), f"{name}: reporting changed routing work")
        phases, _ = ledger(expl["router"], reserves=RESERVES)
        detail = gaps[name]
        require(detail["kicad_on_board_open"] == trial["score"]["unconnected"], f"{name}: classifier score differs")
        clear = matched_pads(detail)
        require(len(clear) == detail["counts"].get("no-blocker", 0), f"{name}: unassigned clear pad")
        before, after = base["router"]["expansions"], trial["router"]["expansions"]
        target = TARGETS.get(name, base["score"]["routed"])
        reasons = qualification_failures(name, base, trial, sessions[0] == sessions[1])
        if trial["score"]["routed"] < target:
            reasons.append("KiCad routed floor")
        if after * 100 > before * (110 if name in TARGETS else 100):
            reasons.append("step 18 expansion ceiling")
        if trial["new_violations"]:
            reasons.append("new DRC violations")
        if clear:
            reasons.append("clear pads remain")
        if detail["counts"].get("indeterminate", 0) or detail["additional_on_board_connections"] or detail["unmatched_explanations"]:
            reasons.append("incomplete attribution")
        results[name] = dict(connections=trial["score"]["connections"], main_routed=base["score"]["routed"],
                             trial_routed=trial["score"]["routed"], main_expansions=before, trial_expansions=after,
                             unchanged_session=sessions[0] == sessions[1], trial_session_sha256=sessions[1],
                             new_violations=len(trial["new_violations"]), clear_pads=clear, phases=phases,
                             former_clear_pads=former_clear_pads(old[name]["clear_pads"], base, trial, detail),
                             classification=detail["counts"], failed_targets=reasons)
    gates = {}
    rules = {}
    for label, folder, data in (("control", control, controls), ("reserve", reserve, trials)):
        for filename, baselines in (("regression", BASELINES), ("full", FULL_BASELINES)):
            gate_rows = list(data.values())
            if filename == "regression":
                rule_rows = load(folder, "rules.json")
                require({r["board"] for r in rule_rows} == set(BASELINES) - set(FULL_BASELINES)
                        and len(rule_rows) == 3, f"{label}: incomplete synthetic gate fixtures")
                rules[label] = {r["board"]: r for r in rule_rows}
                for row in rule_rows:
                    require(complete_run(row), f"{label}/{row['board']}: incomplete rule-board run")
                gate_rows.extend(rule_rows)
            failures = check(gate_rows, baselines)
            recorded = [line[6:] for line in (folder / (filename + ".txt")).read_text().splitlines() if line.startswith("FAIL: ")]
            require(sorted(recorded) == sorted(failures), f"{label}/{filename}: hosted and replayed gate differ")
            gates[label + "_" + filename] = failures
    gate_failures = [f"{gate}: {reason}" for gate, reasons in gates.items() for reason in reasons]
    for name, trial in rules["reserve"].items():
        base = rules["control"][name]
        inputs = [directory / "gate-rules" / (name + ".dsn") for directory in (control, reserve)]
        bodies = [path.read_bytes().split(b"\n", 1)[1] for path in inputs]
        require(bodies[0] and bodies[0] == bodies[1], f"{name}: rule board input differs")
        sessions = [session_hash(directory / "gate-rules" / (name + ".ses")) for directory in (control, reserve)]
        if (sessions[0] != sessions[1] or base["score"] != trial["score"]
                or any(base["router"][k] != trial["router"][k] for k in (*WORK_FIELDS, "connections"))):
            gate_failures.append(f"{name}: rule board session, score or work changed")
    determinism = load(reserve, "determinism.json")
    small = {name: trials[name] for name in BASELINES if name in trials}
    small.update(rules["reserve"])
    gate_failures.extend(determinism_failures(determinism, small, reserve))
    target_runs = load(reserve, "determinism-targets.json")
    gate_failures.extend(determinism_failures(target_runs, {n: trials[n] for n in TARGETS}, reserve, targets=True))
    for name, result in results.items():
        gate_failures.extend(f"{name}: {reason}" for reason in result["failed_targets"])
    return dict(passed=not gate_failures, blocking_failures=gate_failures, boards=results, gates=gates,
                determinism=determinism, target_determinism=target_runs)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("control", "reserve", "explained"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--require-pass", action="store_true", help="exit unsuccessfully for a rejected policy")
    args = parser.parse_args(argv)
    try:
        result = evaluate(args.control, args.reserve, args.explained)
    except (KeyError, OSError, ValueError, IndexError, TypeError) as error:
        print(json.dumps(dict(passed=False, blocking_failures=[f"incomplete or invalid evidence: {error}"]), indent=2))
        return 1
    print(json.dumps(result, indent=2))
    return int(args.require_pass and not result["passed"])


if __name__ == "__main__":
    raise SystemExit(main())
