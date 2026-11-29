# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile terminal-box audits with saved batch memberships and the StudyPC sample."""
from collections import defaultdict
import json
from pathlib import Path
from zipfile import ZipFile

from profile_sites import sampled_phases


def counts(log, report):
    fields = ("queries", "original_terminal_visits", "prepared_boxes", "setup_terminal_visits")
    rows = {}
    for line in log.splitlines():
        if not line.startswith("hr_terminal_box "):
            continue
        name, *raw = line.removeprefix("hr_terminal_box ").rsplit(" ", len(fields))
        if name in rows:
            raise ValueError("duplicate terminal-box phase")
        row = dict(zip(fields, map(int, raw), strict=True))
        if min(row.values()) < 0:
            raise ValueError("negative terminal-box count")
        rows[name] = row
    if list(rows) != [p["phase"] for p in report["phases"]]:
        raise ValueError("terminal-box phase sequence differs")
    return rows


def batch_queries(sizes, capacity=32, lookahead=256):
    # An under-capacity batch considered every remaining net up to the lookahead limit.
    # Full batches may have stopped early and cannot be reconstructed from sizes alone.
    remaining = sum(sizes)
    queries = 0
    for size in sizes:
        if not 0 < size < capacity or size > lookahead:
            raise ValueError("batch size does not determine the number scanned")
        queries += min(remaining, lookahead)
        remaining -= size
    return queries


def check_video(rows):
    engines = Path(__file__).resolve().parent.parent
    with ZipFile(engines / "indexed-search/m4-video-batches.zip") as z:
        data = json.loads(z.read("span.json"))
        report = json.loads(z.read("checks/video-0-metal.json"))
    sizes = defaultdict(list)
    for batch in data["batches"]:
        sizes[batch["phase"]].append(batch["size"])

    def terminal_frame(frames):
        # Include inlined coordinate decoding and Box::add only under this exact source line.
        return next((f for f in frames if (f["FunctionName"] or "").startswith("kr::grid_router::GridRouter::net_window(")
                     and f["Line"] == 149), frames[0])

    result = []
    sampled = {p["phase"]: p for p in sampled_phases(terminal_frame)}
    for phase in report["phases"]:
        name = phase["phase"]
        if name not in sampled:
            continue
        groups = sizes.get(name, [])
        if len(groups) != phase["batches"] or sum(groups) != phase["batched_nets"]:
            raise ValueError("saved batch counts disagree with the phase report")
        queries = batch_queries(groups)
        if queries != rows[name]["queries"]:
            raise ValueError(f"terminal-box count disagrees with independent batches in {name}")
        sample = sampled[name]
        loop_samples = sum(s["samples"] for s in sample["sites"]
                           if s["file"] == "router_negotiate.cpp" and s["line"] == 149)
        result.append(dict(phase=name, batches=len(groups), scheduled_nets=sum(groups),
                           batch_queries=queries, original_terminal_visits=rows[name]["original_terminal_visits"],
                           active_samples=sample["samples"], terminal_loop_samples=loop_samples))
    return result
