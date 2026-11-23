"""Validate the second item 11 screen controls before interpreting the acceptance gate."""
import hashlib
import json
import sys
import zipfile
from pathlib import Path

from compare import BOARDS, load


def first_pass(row):
    return next(p for p in row["router"]["phases"] if p["phase"] == "negotiate 1")


def check(root, archive):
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
        traced = (trace["score"]["routed"], replay["connections_routed"], replay["expansions"],
                  trace["score"]["connections"], replay["connections"], digest)
        if (trace["board"] != "interf_u" or traced != scores["interf_u"] or trace["new_violations"] != []
                or trace["timed_out"] or replay["stopped_early"] or trace["router_exit"] not in (0, 2)):
            raise ValueError(f"{arm}: profiling changed the interf_u result")
        traces[arm] = first_pass(trace)
        reports[arm] = rows

    baseline = reports["reference-default"]
    guided = reports["candidate-guided"]
    for arm, hashes in inputs.items():
        if hashes != inputs["reference-default"]:
            raise ValueError(f"{arm}: DSN inputs differ")
    for board in sorted(BOARDS):
        a, b = first_pass(baseline[board]), first_pass(guided[board])
        for field in ("expansions", "searches", "conflict_nets", "batches", "batched_nets", "solo_reroutes"):
            if a[field] != b[field]:
                raise ValueError(f"{board}: first-pass {field} differs from default")
    fields = ("net_columns", "nets", "conflict_columns", "conflicts")
    for field in fields:
        expected = traces["reference-default"][field]
        if not expected or expected != traces["candidate-guided"][field]:
            raise ValueError(f"interf_u: first-pass {field} differs from default")
    if traces["reference-guided"]["conflicts"] == traces["reference-default"]["conflicts"]:
        raise ValueError("interf_u: incumbent guide did not distinguish fixture arms")
    if not any("global-route corridors:" in n for n in guided["interf_u"]["router"]["notes"]):
        raise ValueError("interf_u: no later global-corridor use reported")
    print("Pinned controls reproduced. All four arms used identical demo DSNs. "
          "The candidate reproduced ordinary first-pass work on eight demos and the detailed "
          "interf_u pass trace, then used global corridors.")


if __name__ == "__main__":
    check(Path(sys.argv[1]), Path(sys.argv[2]))
