"""Bisect the aliases on the same control binary and saved ulx3s DSN."""
from collections import defaultdict
from functools import lru_cache
from pathlib import Path
import csv
import gzip
import hashlib
import json
import os
import subprocess
import sys

root = Path.cwd()
tools = Path(__file__).resolve().parent
evidence = root / "evidence"
expected = json.loads((tools / "expected.json").read_text())
src, build = root / "control-src", root / "control-build"
target = "FTDI_nDTR"

# A seeded power-net tree can exceed csv's default 128 KiB field limit.
csv.field_size_limit(16 * 1024 * 1024)


def call(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


call("git", "worktree", "add", "--detach", str(src), expected["main"]["source"])
call(sys.executable, str(tools / "instrument.py"), str(src))
(evidence / "instrumentation.patch").write_bytes(subprocess.check_output(["git", "-C", str(src), "diff"]))
call("cmake", "-S", str(src), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
     "-DKR_BUILD_TESTS=OFF", "-DKR_WERROR=ON")
call("cmake", "--build", str(build), "--target", "hyperroute", "--parallel", "2")
dsn = gzip.decompress((tools / "main.dsn.gz").read_bytes())
assert hashlib.sha256(dsn).hexdigest() == expected["main"]["dsn_sha256"]


def rows(path):
    with path.open(encoding="utf-8") as stream:
        yield from csv.reader(stream, delimiter="\t", quoting=csv.QUOTE_NONE)


trials = []


@lru_cache(maxsize=None)
def run(ids):
    out = evidence / f"trial-{len(trials):03d}"
    out.mkdir()
    (out / "selection").write_text(" ".join(map(str, ids)))
    (out / "ulx3s.dsn").write_bytes(dsn)
    args = [str(build / "hyperroute"), "--input", "ulx3s.dsn", "--output", "ulx3s.ses",
            "--report", "report.json", "--large-pages", "--threads", "32", "--profile-nets"]
    with (out / "route.log").open("w") as log:
        result = subprocess.run(args, cwd=out, stdout=log, stderr=subprocess.STDOUT,
                                timeout=1600, env={**os.environ, "KR_ULX_TRACE": "trace.tsv",
                                                   "KR_ULX_ALIAS_SELECTION": "selection"})
    if result.returncode not in (0, 2):
        raise RuntimeError(f"{out.name}: router exited {result.returncode}")
    report = json.loads((out / "report.json").read_text())
    blockers = []
    transaction = None
    for kind, *values in rows(out / "trace.tsv"):
        if kind == "blockers" and values[:2] == ["repair", target]:
            blockers.append(values[2:])
        if kind == "transaction" and values[:2] == ["0", target]:
            transaction = dict(kept=bool(int(values[2])), before=int(values[3]), after=int(values[5]))
            break
    trial = dict(ids=ids, folder=out.name, blockers=blockers[0] if blockers else None,
                 transaction=transaction,
                 routed=report["connections_routed"], total=report["connections"],
                 expansions=report["expansions"],
                 ses_sha256=hashlib.sha256((out / "ulx3s.ses").read_bytes()).hexdigest())
    # Flush each result so a job cutoff still leaves the search record.
    trials.append(trial)
    (evidence / "trials.json").write_text(json.dumps(trials, indent=2) + "\n")
    print(trial, flush=True)
    return trial


baseline = run(())
catalog = [(int(i), n, pad) for i, n, pad in rows(evidence / baseline["folder"] / "aliases.tsv")]
nets = defaultdict(list)
for i, net, pad in catalog:
    nets[net].append(i)
if len(catalog) != 36 or len(nets) != 14:
    raise RuntimeError(f"unexpected alias catalog: {len(catalog)} references across {len(nets)} nets")
complete = run(tuple(i for i, _, _ in catalog))
for name, trial in (("main", baseline), ("candidate", complete)):
    spec = expected[name]
    if (trial["ses_sha256"], trial["routed"], trial["total"], trial["expansions"]) != (
            spec["ses_sha256"], spec["expected"]["connections_routed"], spec["expected"]["connections"],
            spec["expected"]["expansions"]):
        raise RuntimeError(f"{name} endpoint did not reproduce the saved replay")


def changed(groups):
    ids = tuple(sorted(i for group in groups for i in group))
    trial = run(ids)
    return trial["blockers"] is not None and set(trial["blockers"]) != set(baseline["blockers"])


def minimize(groups):
    """Test halves and complements, then verify single-removal minimality."""
    granularity = 2
    while len(groups) > 1:
        size = (len(groups) + granularity - 1) // granularity
        spans = [(i, i + size) for i in range(0, len(groups), size)]
        options = [groups[a:b] for a, b in spans] + [groups[:a] + groups[b:] for a, b in spans]
        result = next((g for g in options if g and changed(g)), None)
        if result is not None:
            groups = result
            granularity = max(2, granularity - 1)
        elif granularity >= len(groups):
            break
        else:
            granularity = min(len(groups), granularity * 2)
    return groups


if not changed(list(nets.values())):
    raise RuntimeError("full removal did not change the blocker set")
groups = minimize(list(nets.values()))
ids = tuple(g[0] for g in minimize([(i,) for group in groups for i in group]))
if len(ids) > 1:
    # A singleton is globally smallest, so look outside the bisected branch too.
    singleton = next((i for i, _, _ in catalog if changed([(i,)])), None)
    if singleton is not None:
        ids = (singleton,)
final = run(tuple(sorted(ids)))


def copper(trial):
    ordered = {}
    for kind, *v in rows(evidence / trial["folder"] / "trace.tsv"):
        if kind == "phase":
            phase = v[0]
            ordered[phase] = defaultdict(list)
        elif kind == "edge":
            ordered[phase][v[0]].append(tuple(v[1:]))
    return ordered


before, after = copper(baseline), copper(final)
first = None
for phase in before:
    if phase not in after:
        break
    names = sorted(n for n in before[phase].keys() | after[phase].keys()
                   if sorted(before[phase][n]) != sorted(after[phase][n]))
    if names:
        first = phase, names
        break
if first is None:
    raise RuntimeError("blocker change had no phase-level copper divergence")
phase, names = first


def searches(trial):
    by_net = defaultdict(list)
    for p, net, seeded, found, index, pad, sources, tree in rows(
            evidence / trial["folder"] / "first-search.tsv"):
        # The snapshot of pass N is emitted when pass N+1 opens.
        if p == phase and net in names:
            by_net[net].append(dict(seeded=seeded, found=found, index=index, pad=pad,
                                    sources=sources, tree=tree))
    return by_net


a, b = searches(baseline), searches(final)
search_deltas = {}
for net in names:
    if a[net] == b[net]:
        continue
    first_search = next((i for i, (old, new) in enumerate(zip(a[net], b[net])) if old != new),
                        min(len(a[net]), len(b[net])))
    search_deltas[net] = [first_search + 1, a[net][first_search:first_search + 1],
                         b[net][first_search:first_search + 1]]
summary = dict(control=baseline, all_aliases_removed=complete, minimum_found=final,
               aliases=[row for row in catalog if row[0] in ids],
               first_changed_copper=dict(phase=phase, nets=names), first_search_deltas=search_deltas)
(evidence / "isolation.json").write_text(json.dumps(summary, indent=2) + "\n")
with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as out:
    out.write(f"### ulx3s alias isolation\n\n"
              f"One-minimal subset found: {summary['aliases']}. "
              f"First changed copper snapshot: {phase}, nets {names}. "
              f"Control blockers {baseline['blockers']}; reduced-subset blockers {final['blockers']}.\n\n"
              f"See isolation.json for the first differing source pad and source/tree node sets. "
              f"No intermediate DRC runs or timing claims.\n")
