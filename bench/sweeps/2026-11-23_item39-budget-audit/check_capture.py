"""Compare the two extracted item39 CI artifacts and print the phase and matched-pad ledger."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
from ab_bench import session_hash
from bench import DEMOS
from kicad_roundtrip import plain_net_name

PHASES = ("second chance", "repair", "cleanup second chance")
HEADS = ("5e8046bb4e5b0f4e67953258a3aa6b5fac5d1c3b", "eb5553be3401a28e52433fe64669ee3611ad22ee")
CLASSIFIER = "3383e1f5ed03a15ef194aa41cfeedc61770a5619"
REPAIR_EXHAUSTED = "rip-up repair stopped at its work budget"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def initial_limit(phases):
    # The budget includes fine and backward-heuristic expansions. The older JSON
    # groups backward-heuristic and corridor work in its coarse counter. Use both
    # bounds; accept a computed limit only if this split cannot change it.
    fine = total = 0
    for p in phases:
        if p["phase"] in ("endgame", "second chance"):
            break
        e, c = p["expansions"], p["coarse_expansions"]
        require(type(e) is int and type(c) is int and 0 <= c <= e, "invalid pre-endgame work")
        fine += e - c
        total += e
    lo, hi = (max(65_000_000, int(0.1 * n)) for n in (fine, total))
    require(lo == hi, "shared limit cannot be independently resolved from aggregated coarse work")
    return lo


def ledger(report, reserves=None):
    used = 0
    summary = {}
    by_net = {}
    shared = initial_limit(report["phases"])
    for p in report["phases"]:
        phase = p["phase"]
        if phase not in PHASES:
            require("budget" not in p, f"unexpected budget in {phase}")
            continue
        require(phase not in summary, f"duplicate phase {phase}")
        b = p["budget"]
        limit = b["limit"]
        expected = shared
        if reserves and phase in reserves:
            expected = max(expected, used + reserves[phase])
        require(limit == expected and b["used_before"] == used, f"{phase}: broken opening balance")
        repair = phase == "repair"
        passes = range(3) if repair else (2, 3)  # capture uses the default three repair rounds
        states = ("admitted", "denied", "unvisited") if repair else ("admitted", "denied")
        counts = Counter()
        inner = 0
        previous_round = -1
        stopped_round = False
        seen_units = set()
        denied_nets = set()
        for unit in b["units"]:
            state, spent = unit["state"], unit["spent"]
            require(unit["used_before"] == used and spent >= 0, f"{phase}: discontinuous charge")
            require(type(unit["pass"]) is int and unit["pass"] in passes, f"{phase}: invalid pass or round")
            require(state in states, f"{phase}: invalid unit state")
            key = (unit["net"], unit["pass"])
            require(key not in seen_units, f"{phase}: repeated net and pass")
            seen_units.add(key)
            if repair:
                round_number = unit["pass"]
                require(round_number >= previous_round, "repair: out-of-order round")
                if round_number != previous_round:
                    stopped_round = False
                require(not stopped_round or state == "unvisited", "repair: visited a net after the round stopped")
                stopped_round = state != "admitted"
                previous_round = round_number
            else:
                require(unit["net"] not in denied_nets, f"{phase}: continued after net denial")
                if state == "denied":
                    denied_nets.add(unit["net"])
                if unit["pass"] == 2:
                    require((unit["net"], 3) not in seen_units, f"{phase}: reversed pass order")
            denials = unit["inner_denials"]
            require(type(denials) is int and denials >= 0, f"{phase}: invalid inner denial count")
            if denials:
                require(repair and state == "admitted" and used + spent >= limit,
                        f"{phase}: inner denial outside an admitted, exhausted repair")
            require((used < limit) == (state == "admitted"), f"{phase}: invalid admission")
            require(state == "admitted" or spent == 0,
                    f"{phase}: unstarted work has a charge")
            counts[state] += 1
            inner += denials
            used += spent
            by_net.setdefault(plain_net_name(unit["net"]), {}).setdefault(phase, []).append(unit)
        require(used == b["used_after"], f"{phase}: charge does not reconcile")
        if repair:
            require((REPAIR_EXHAUSTED in report["notes"]) == (used >= limit),
                    "repair: exhaustion note disagrees with closing balance")
        charge = used - b["used_before"]
        require(charge <= p["expansions"], f"{phase}: charge exceeds phase work")
        if phase != "second chance":
            require(charge >= p["expansions"] - p["coarse_expansions"], f"{phase}: missing fine work")
        summary[phase] = dict(searches=p["searches"], phase_expansions=p["expansions"], limit=limit,
                              available=max(0, limit - b["used_before"]), charged=charge,
                              remaining=max(0, limit - used), overrun=max(0, used - limit),
                              requests=counts["admitted"] + counts["denied"], grants=counts["admitted"],
                              denials=counts["denied"], unvisited=counts["unvisited"], inner_denials=inner)
    require(tuple(summary) == PHASES, "missing or repeated default phase")
    return summary, by_net


def load(folder, name):
    return json.loads((folder / name).read_text(encoding="utf-8"))


def matched_pads(detail):
    return sorted((detail["explanations"][c["explanation"]]["net"], detail["explanations"][c["explanation"]]["pad"])
                  for c in detail["connections"] if c["cause"] == "no-blocker" and c["match"] == "endpoint")


def compare(control, profile):
    names = {Path(b).name for b in DEMOS}
    folders = (control, profile)
    gaps, scores = [], []
    for folder, head in zip(folders, HEADS):
        require((folder / "router-head.txt").read_text().strip() == head, "wrong router head")
        require((folder / "classifier-head.txt").read_text().strip() == CLASSIFIER, "wrong classifier head")
        gap = load(folder, "gaps.json")
        rows = load(folder, "bench.json")
        require(set(gap) == names and len(rows) == len(names) and {r["board"] for r in rows} == names,
                "incomplete demo suite")
        for row in rows:
            code = row.get("router_exit")
            require("error" not in row and row.get("timed_out") is False and type(code) is int and code in (0, 2),
                    f"{row['board']}: incomplete benchmark run at {head[:7]} "
                    f"(exit={code}, timed_out={row.get('timed_out')}, error={row.get('error')})")
        gaps.append(gap)
        scores.append({r["board"]: r for r in rows})
    result = {}
    for name in sorted(names):
        captures = [f / "capture" for f in folders]
        dsns = [(d / (name + ".dsn")).read_bytes().split(b"\n", 1)[1] for d in captures]
        sessions = [session_hash(d / (name + ".ses")) for d in captures]
        require(dsns[0] == dsns[1] and sessions[0] == sessions[1], f"{name}: DSN or SES differs")
        reports = [load(d, name + ".route.json") for d in captures]
        for r in reports:
            require(r["stopped_early"] is False, f"{name}: run stopped early")
        for key in ("connections", "connections_routed", "searches", "expansions", "unrouted_details"):
            require(reports[0][key] == reports[1][key], f"{name}: changed {key}")
        phase_counts = [[(p["phase"], p["searches"], p["expansions"], p["coarse_expansions"]) for p in r["phases"]]
                        for r in reports]
        require(phase_counts[0] == phase_counts[1], f"{name}: changed phase work")
        require(all("budget" not in p for p in reports[0]["phases"]), f"{name}: control reported a ledger")
        a, b = (s[name] for s in scores)
        require(a["score"] == b["score"] and a["new_violations"] == b["new_violations"] == [],
                f"{name}: KiCad score or DRC")
        require((REPAIR_EXHAUSTED in reports[0]["notes"]) == (REPAIR_EXHAUSTED in reports[1]["notes"]),
                f"{name}: repair exhaustion changed")
        summary, by_net = ledger(reports[1])
        for gap, score in zip(gaps, (a, b)):
            detail = gap[name]
            counts = dict(Counter(c["cause"] for c in detail["connections"]))
            require(detail["counts"] == counts and len(detail["connections"]) == detail["kicad_all_open"]
                    and detail["kicad_on_board_open"] == score["score"]["unconnected"]
                    and detail["kicad_all_open"] - detail["excluded_connections"] == detail["kicad_on_board_open"],
                    f"{name}: inconsistent classifier counts")
        require(gaps[0][name]["counts"] == gaps[1][name]["counts"], f"{name}: classifier counts changed")
        pads = matched_pads(gaps[1][name])
        require(pads == matched_pads(gaps[0][name]), f"{name}: matched pads changed")
        result[name] = dict(score=b["score"], new_violations=0, ses_body_sha256=sessions[1],
                            dsn_body_sha256=hashlib.sha256(dsns[1]).hexdigest(), phases=summary,
                            clear_pads=[dict(net=n, pad=p, net_units=by_net.get(n, {})) for n, p in pads])
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("control", type=Path)
    parser.add_argument("profile", type=Path)
    args = parser.parse_args()
    print(json.dumps(compare(args.control, args.profile), indent=2))
