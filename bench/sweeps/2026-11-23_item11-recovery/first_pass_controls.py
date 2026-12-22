"""Validate the second item 11 screen controls before interpreting the acceptance gate."""
import hashlib
import json
import sys
import zipfile
from pathlib import Path

from compare import BOARDS, load


def first_pass(row):
    return next(p for p in row["router"]["phases"] if p["phase"] == "negotiate 1")


def routing_expansions(plain, explained):
    """Charge explain_net's extra export searches separately from the routing comparison."""
    base, traced = plain["phases"], explained["phases"]
    names = [p["phase"] for p in base]
    if names != [p["phase"] for p in traced] or names.count("export") != 1:
        raise ValueError("profile replay changed phase boundaries")
    export = names.index("export")
    for field in ("expansions", "coarse_expansions", "searches"):
        before = [p.get(field, 0) for p in base]
        after = [p.get(field, 0) for p in traced]
        if before[export] or after[export] < 0 or any(a != b for i, (a, b) in
                                                     enumerate(zip(before, after)) if i != export):
            raise ValueError(f"profile replay changed routing {field}")
        if field != "coarse_expansions" and (sum(before) != plain[field] or sum(after) != explained[field]):
            raise ValueError(f"profile replay has inconsistent {field} total")
    return explained["expansions"] - traced[export].get("expansions", 0)


def check(root, archive, ordinary_pass=1):
    if ordinary_pass not in (1, 2, "selective"):
        raise ValueError("unknown guidance fixture")
    reference_arm = "reference-default" if ordinary_pass == 1 else "reference-guided"
    reports = {}
    traces = {}
    inputs = {}
    for arm in ("reference-default", "reference-guided", "candidate-default", "candidate-guided"):
        folder = root / ("item11-" + arm)
        scores = load(folder)
        rows = {r["board"]: r for r in json.loads((folder / "rows.json").read_text())}
        inputs[arm] = (folder / "inputs.sha256").read_text().splitlines()
        if len(inputs[arm]) != len(BOARDS):
            raise ValueError(f"{arm}: missing DSN fingerprints")
        if arm.startswith("reference"):
            with zipfile.ZipFile(archive / (folder.name + ".zip")) as z:
                old_rows = {r["board"]: r for r in json.loads(z.read("rows.json"))}
                old_hashes = dict(line.split(maxsplit=1)[::-1] for line in
                                  z.read("sessions.sha256").decode().splitlines())
            for board, r in old_rows.items():
                old = (r["score"]["routed"], r["router"]["connections_routed"], r["router"]["expansions"],
                       r["score"]["connections"], r["router"]["connections"], old_hashes[f"results/{board}.ses"])
                if old != scores[board]:
                    raise ValueError(f"{arm}/{board}: archived control changed")

        trace, = json.loads((folder / "interf-profile.json").read_text())
        replay = trace["router"]
        digest = hashlib.sha256((folder / "trace/interf_u.ses").read_bytes()).hexdigest()
        traced = (trace["score"]["routed"], replay["connections_routed"],
                  routing_expansions(rows["interf_u"]["router"], replay),
                  trace["score"]["connections"], replay["connections"], digest)
        if (trace["board"] != "interf_u" or traced != scores["interf_u"] or trace["new_violations"] != []
                or trace["timed_out"] or replay["stopped_early"] or trace["router_exit"] not in (0, 2)):
            raise ValueError(f"{arm}: profiling changed the interf_u result")
        if arm == "candidate-guided":
            candidate_trace = trace
        traces[arm] = first_pass(trace)
        reports[arm] = rows

    baseline = reports[reference_arm]
    guided = reports["candidate-guided"]
    for arm, hashes in inputs.items():
        if hashes != inputs["reference-default"]:
            raise ValueError(f"{arm}: DSN inputs differ")
    for board in sorted(BOARDS):
        a, b = first_pass(baseline[board]), first_pass(guided[board])
        for field in ("expansions", "searches", "conflict_nets", "batches", "batched_nets", "solo_reroutes"):
            if a[field] != b[field]:
                raise ValueError(f"{board}: first-pass {field} differs from {reference_arm}")
    fields = ("net_columns", "nets", "conflict_columns", "conflicts")
    for field in fields:
        expected = traces[reference_arm][field]
        if not expected or expected != traces["candidate-guided"][field]:
            raise ValueError(f"interf_u: first-pass {field} differs from {reference_arm}")
    if traces["reference-guided"]["conflicts"] == traces["reference-default"]["conflicts"]:
        raise ValueError("interf_u: incumbent guide did not distinguish fixture arms")
    if not any("global-route corridors:" in n for n in guided["interf_u"]["router"]["notes"]):
        raise ValueError("interf_u: no later global-corridor use reported")
    if ordinary_pass == 2:
        # With the incumbent seed, the intervention must be visible for exactly pass two.
        prefix = "item 11 corridor attempts through pass "
        counts = {}
        for note in candidate_trace["router"]["notes"]:
            if note.startswith(prefix):
                step, total = note[len(prefix):].split("=")
                counts[int(step)] = int(total)
        if not (counts[1] > 0 and counts[2] == counts[1] and counts[3] > counts[2]):
            raise ValueError("interf_u: expected guided/ordinary/guided corridor attempts")
    print(f"Archived controls and input DSNs matched. Candidate pass one matched {reference_arm} "
          f"on eight demos and on the per-net interf_u trace. Intervention: {ordinary_pass}.")


if __name__ == "__main__":
    check(Path(sys.argv[1]), Path(sys.argv[2]), int(sys.argv[3]) if len(sys.argv) > 3 else 1)
