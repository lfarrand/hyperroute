# SPDX-License-Identifier: AGPL-3.0-or-later
"""Account for every raw queue retirement and independently replay six complete builds."""
from bisect import insort
import csv
import json
import struct
from zipfile import ZipFile

from corner_batch_bound import ROOT, activation_trace, block_time, clock_trials, verified_trace

SAMPLES = (8, 13, 303, 304, 749, 761)
FIELDS = ("build", "width", "height", "guard", "pushes", "pops", "stale", "cap",
          "batches", "staged", "interrupted", "conflicts")
HIST = tuple(f"settled_{i}" for i in range(33))


def replay(events, width, height, guarded, *, skip_stale_footprints=False):
    pending = []
    proposal = []
    closed = set()
    histogram = [0]*33
    useful = staged = interrupted = conflicts = batches = 0
    settled = []
    for kind, key in struct.iter_unpack("<QQ", events):
        node = key & 0xffffffff
        if kind == 0:
            closed.discard(node)  # An improving write sets seen and clears settled.
            insort(pending, key)
            continue
        if kind not in (1, 2, 3) or not pending or key != pending[0]:
            raise ValueError("raw priority differs")
        if (kind == 2) != (node in closed):
            raise ValueError("stale classification differs")
        head = (key, skip_stale_footprints and node in closed)
        if not proposal or proposal[0] != head:
            interrupted += bool(proposal)
            if batches:
                histogram[useful] += 1
            useful = 0
            proposal = []
            points = []
            for other in pending[:32]:
                candidate = other & 0xffffffff
                if skip_stale_footprints and candidate in closed:
                    proposal.append((other, True))
                    continue
                x, y = candidate % width, candidate // width % height
                if guarded and any(max(abs(x-i), abs(y-j)) <= 2 for i, j in points):
                    conflicts += 1
                    break
                proposal.append((other, False))
                points.append((x, y))
            staged += len(proposal)
            batches += 1
        proposal.pop(0)
        pending.pop(0)
        if kind == 1:
            useful += 1
            settled.append(node)
            closed.add(node)
    if batches:
        histogram[useful] += 1
    return settled, [batches, staged, interrupted, conflicts, *histogram]


def study(read, log):
    original = list(csv.DictReader((ROOT/"corner-batch-bound.csv").read_text().splitlines()))
    with ZipFile(ROOT/"m4-corner-via-offers.zip") as archive:
        digest = json.loads(archive.read("counts.json"))["matched_corner_trace_sha256"]
    with ZipFile(ROOT.parent/"field-profile/m4-distance-comparison.zip") as archive:
        meta = json.loads(archive.read("comparison.json"))["rows"]
    traces = verified_trace(None, meta, digest, select=SAMPLES)
    lines = [line for line in log.splitlines() if line.startswith("hr_pending ")]
    if len(lines) != 2*len(original) or len(original) != len(meta):
        raise ValueError("incomplete pending queue census")
    rows = []
    for i, line in enumerate(lines):
        row = dict(zip((*FIELDS, *HIST), map(int, line.split()[1:]), strict=True))
        b, guard = row["build"], row["guard"]
        old = original[i//2]
        settled = int(old["settled"])
        if ((b, guard) != (i//2+1, i % 2) or (row["width"], row["height"]) != (863, 297)
                or min(row.values()) < 0 or row["pushes"] < row["pops"]
                or row["pops"] != settled + row["cap"] + row["stale"]
                or row["cap"] != int(not meta[b-1]["exhausted"] and meta[b-1]["ok"])
                or row["pops"] > row["staged"] or row["staged"] > 32*row["batches"]
                or sum(row[k] for k in HIST) != row["batches"]
                or sum(n*row[k] for n, k in enumerate(HIST)) != settled):
            raise ValueError(f"inconsistent build {b} policy {guard}")
        if guard and any(row[k] != rows[-1][k] for k in ("pushes","pops","stale","cap")):
            raise ValueError("the policies saw different queue events")
        if b in traces:
            events = read(f"pending-{b}.bin")
            seq, counts = replay(events, row["width"], row["height"], guard)
            if (seq != [v for v, _ in struct.iter_unpack("<2I", traces[b][2])]
                    or len(events) != 16*(row["pushes"]+row["pops"])
                    or counts != [row[k] for k in ("batches","staged","interrupted","conflicts",*HIST)]):
                raise ValueError("sampled batch replay differs")
        rows.append(dict(window=int(old["window"]), phase=old["phase"], settled=settled, **row))
    return rows


def phase_totals(rows):
    totals = []
    for phase in ("negotiation", "endgame", "second chance", "cleanup"):
        for guard in (0, 1):
            group = [r for r in rows if r["phase"] == phase and r["guard"] == guard]
            totals.append(dict(phase=phase, guard=guard, builds=len(group),
                               **{k:sum(r[k] for r in group) for k in ("settled", *FIELDS[4:], *HIST)}))
    return totals


def budgets(totals):
    modes, calls = activation_trace()
    rows = []
    for trial, records in clock_trials():
        block_ns = sum(block_time(c, r) for m, c, r in zip(modes, calls, records, strict=True)
                       if m["phase"] == "second chance")
        for t in totals:
            if t["phase"] == "second chance":
                rows.append(dict(**trial, guard=t["guard"], block_ns=block_ns, batches=t["batches"],
                                 half_build_ns_per_batch=0.5*block_ns/t["batches"]))
    return rows

def stale_footprints(read, rows):
    samples = []
    for row in rows:
        b = row["build"]
        if b not in SAMPLES or row["guard"] != 1:
            continue
        seq, counts = replay(read(f"pending-{b}.bin"), row["width"], row["height"], True,
                             skip_stale_footprints=True)
        if len(seq) != row["settled"]:
            raise ValueError("stale-aware replay lost settlements")
        samples.append(dict(build=b, phase=row["phase"], window=row["window"], settled=len(seq),
                            guarded_batches=row["batches"], stale_aware_batches=counts[0],
                            staged=counts[1], interrupted=counts[2], conflicts=counts[3],
                            **dict(zip(HIST, counts[4:], strict=True))))
    return samples
