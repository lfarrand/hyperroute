"""Score the pinned step 18 experiment, including policies that fail the routing targets."""
import argparse
import hashlib
import json
from pathlib import Path

from check_capture import CLASSIFIER, ledger, load, matched_pads, plain_net_name, require, session_hash
from ci_regression import BASELINES, FULL_BASELINES, check

HERE = Path(__file__).resolve().parent
MAIN = "07d9e0378e72788f83e5e1485e28fdba498c6c73"
TRIAL = "5e86ae68698afc1c728f1e332c0022ca59ccb0a2"
RESERVES = {"repair": 20_000_000, "cleanup second chance": 16_000_000}
TARGETS = {"video": 1357, "kit-dev-coldfire-xilinx_5213": 518}


def rows(folder, head):
    require((folder / "router-head.txt").read_text().strip() == head, f"{folder}: wrong router head")
    require((folder / "classifier-head.txt").read_text().strip() == CLASSIFIER, f"{folder}: wrong classifier")
    data = load(folder, "bench.json")
    indexed = {r["board"]: r for r in data}
    require(len(data) == len(indexed) and indexed.keys() == FULL_BASELINES.keys(), f"{folder}: incomplete suite")
    for name, row in indexed.items():
        require("error" not in row and row.get("timed_out") is False and type(row.get("router_exit")) is int
                and row["router_exit"] in (0, 2) and row["router"]["stopped_early"] is False,
                f"{folder}/{name}: incomplete run")
    return indexed


def former_clear_pads(previous, base, trial, detail):
    matched = {}
    for edge in detail["connections"]:
        if edge["match"] == "endpoint":
            e = detail["explanations"][edge["explanation"]]
            matched[(e["net"], e["pad"])] = edge["cause"]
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
            return [(p["phase"], p["searches"], p["expansions"]) for p in row["router"]["phases"] if p["phase"] != "export"]
        require(routing_work(trial) == routing_work(expl), f"{name}: reporting changed routing work")
        phases, _ = ledger(expl["router"], reserves=RESERVES)
        detail = gaps[name]
        require(detail["kicad_on_board_open"] == trial["score"]["unconnected"], f"{name}: classifier score differs")
        clear = matched_pads(detail)
        require(len(clear) == detail["counts"].get("no-blocker", 0), f"{name}: unassigned clear pad")
        before, after = base["router"]["expansions"], trial["router"]["expansions"]
        target = TARGETS.get(name, base["score"]["routed"])
        reasons = []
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
    for label, folder, data in (("control", control, controls), ("reserve", reserve, trials)):
        for filename, baselines in (("regression", BASELINES), ("full", FULL_BASELINES)):
            gate_rows = list(data.values())
            if filename == "regression":
                rule_rows = load(folder, "rules.json")
                require({r["board"] for r in rule_rows} == set(BASELINES) - set(FULL_BASELINES)
                        and len(rule_rows) == 3, f"{label}: incomplete synthetic gate fixtures")
                gate_rows.extend(rule_rows)
            failures = check(gate_rows, baselines)
            recorded = [line[6:] for line in (folder / (filename + ".txt")).read_text().splitlines() if line.startswith("FAIL: ")]
            require(sorted(recorded) == sorted(failures), f"{label}/{filename}: hosted and replayed gate differ")
            gates[label + "_" + filename] = failures
    determinism = load(reserve, "determinism.json")
    require({row["board"] for row in determinism["rows"]} == set(BASELINES), "incomplete small-demo determinism")
    return dict(boards=results, gates=gates, determinism=determinism)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("control", "reserve", "explained"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    print(json.dumps(evaluate(args.control, args.reserve, args.explained), indent=2))
