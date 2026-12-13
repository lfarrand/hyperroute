"""Score the declared settlement experiment without using hosted times."""
import json
import os
from pathlib import Path

captures, output = Path("captures"), Path("verdict")
output.mkdir()
arms = {}
commits = {}
determinism = []
for arm in ("main", "pr98", "experiment"):
    arms[arm] = {}
    for suite, expected in (("demos", 8), ("krt", 21)):
        data = json.loads((captures / f"settlement-{arm}-{suite}" / "capture.json").read_text())
        commits[arm] = data["source"]
        if data["arm"] != arm or data["suite"] != suite or len(data["repeats"]) != 2:
            raise RuntimeError(f"{arm}/{suite} does not have both runs")
        left, right = data["repeats"]
        if left.keys() != right.keys() or len(left) != expected or arms[arm].keys() & left.keys():
            raise RuntimeError(f"{arm}/{suite} board roster is inconsistent")
        for name, one in left.items():
            other = right[name]
            if any(one[k] != other[k] for k in ("ses_sha256", "expansions", "native", "router")):
                determinism.append([arm, name])
            arms[arm][name] = dict(one, repeat_drc=other["drc"])
if any(values.keys() != arms["main"].keys() for values in arms.values()):
    raise RuntimeError("Controls and experiment do not cover the same 29 boards")
lines = ["# PR 98 settlement priority on 29 boards", "",
         f"Sources: {commits}. Hosted timing is omitted.", "",
         "| Board | KiCad routed main / #98 / experiment | Router routed main / #98 / experiment | "
         "Route-induced DRC main / #98 / experiment (both runs) | "
         "Expansions main / #98 / experiment | Experiment delta vs #98 | SES equal to #98 |",
         "| --- | --- | --- | --- | --- | ---: | --- |"]
losses, drc = {}, {}
for name in arms["main"]:
    main, base, trial = (arms[a][name] for a in ("main", "pr98", "experiment"))
    rows = (main, base, trial)
    if trial["native"][0] < base["native"][0] or trial["router"][0] < base["router"][0]:
        losses[name] = [base["native"], trial["native"], base["router"], trial["router"]]
    if trial["drc"] or trial["repeat_drc"]:
        drc[name] = [trial["drc"], trial["repeat_drc"]]
    native, router = (" / ".join("/".join(map(str, r[k])) for r in rows) for k in ("native", "router"))
    violations = " / ".join(f"{r['drc']},{r['repeat_drc']}" for r in rows)
    expansions = " / ".join(f"{r['expansions']:,}" for r in rows)
    delta = trial["expansions"] - base["expansions"]
    same = trial["ses_sha256"] == base["ses_sha256"]
    lines.append(f"| {name} | {native} | {router} | {violations} | {expansions} | {delta:+,} | {same} |")
ulx = arms["experiment"]["ulx3s"]["native"]
changed = {n: [arms[a]["ulx3s"]["unconnected_nets"].get(n, 0) for a in ("main", "pr98", "experiment")]
           for n in sorted(set().union(*(b["ulx3s"]["unconnected_nets"] for b in arms.values())))}
changed = {n: counts for n, counts in changed.items() if len(set(counts)) != 1}
passed = ulx[0] >= 609 and ulx[1] == 827 and not losses and not drc and not determinism
status = dict(passed=passed, commits=commits, ulx3s=ulx, losses=losses, new_drc=drc,
              determinism_failures=determinism, ulx3s_unconnected_by_net=changed, arms=arms)
(output / "verdict.json").write_text(json.dumps(status, indent=2) + "\n")
lines.extend(["", f"Pass: {passed}. ulx3s: {ulx[0]}/{ulx[1]}.",
              f"Regressions vs #98: {losses}.", f"Boards with route-induced DRC: {drc}.",
              f"Determinism failures: {determinism}.", f"ulx3s changed native opens by net: {changed}."])
report = "\n".join(lines) + "\n"
(output / "report.md").write_text(report)
with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as summary:
    summary.write(report)
