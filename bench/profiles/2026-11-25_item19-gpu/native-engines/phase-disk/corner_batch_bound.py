# SPDX-License-Identifier: AGPL-3.0-or-later
"""Bound consecutive backward batches from the original settled corner and distance stream."""
import csv
import hashlib
import io
import json
import lzma
from pathlib import Path
import struct
import sys
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parent


def verified_trace(dest, expected, digest):
    checksum = hashlib.sha256()
    with lzma.open(ROOT.parent / "field-profile/m4-coarse-distances.bin.xz") as source:
        def take(size):
            data = source.read(size)
            if len(data) != size:
                raise ValueError("truncated distance data")
            checksum.update(data)
            dest.write(data)
            return data

        for index, row in enumerate(expected):
            if take(4) != b"HRD1" or row["build"] != index:
                raise ValueError("invalid build order")
            header = struct.unpack("<10I", take(40))
            if list(header[1:5]) != row["bounds"] or header[5] != row["no_track_layers"]:
                raise ValueError("changed grid or layer mask")
            take(32)
            for count, label in zip(header[-2:], ("goals", "sources")):
                if hashlib.sha256(take(4*count)).hexdigest() != row[label+"_sha256"]:
                    raise ValueError("changed request nodes")
            count, ok, exhausted = struct.unpack("<3I", take(12))
            if (count, ok, exhausted) != (row["settled"], row["ok"], row["exhausted"]):
                raise ValueError("changed stop or settlement count")
            if hashlib.sha256(take(8*count)).hexdigest() != row["order_sha256"]:
                raise ValueError("settlement stream differs")
        if source.read(1) or checksum.hexdigest() != digest:
            raise ValueError("complete corner trace differs")


def study():
    with ZipFile(ROOT / "m4-corner-via-offers.zip") as archive:
        phases = json.loads(archive.read("counts.json"))
    with ZipFile(ROOT.parent / "field-profile/m4-distance-comparison.zip") as archive:
        expected = json.loads(archive.read("comparison.json"))["rows"]
    with ZipFile(ROOT / "studypc-live-queue-prefix.zip") as archive:
        report = json.loads(archive.read("checks/video-0-hip.json"))
    with TemporaryDirectory() as tmp:
        path = Path(tmp)
        with (path / "trace").open("w+b") as trace:
            verified_trace(trace, expected, phases["matched_corner_trace_sha256"])
            trace.seek(0)
            subprocess.run(["c++", "-O2", "-std=c++20", str(ROOT / "corner_batch_bound.cpp"),
                            "-o", str(path / "bounds")], check=True)
            raw = subprocess.check_output([path / "bounds", str(report["grid_nx"]), str(report["grid_ny"]), "4"],
                                          stdin=trace, text=True)
    rows = []
    for line, build, phase in zip(raw.splitlines(), expected, phases["builds"], strict=True):
        settled, batches, largest, singletons, full, unbounded, max_unbounded, singles_unbounded, _ = map(int, line.split(","))
        if settled != build["settled"] or not unbounded <= batches <= settled:
            raise ValueError("inconsistent batch partition")
        rows.append(dict(window=phase["window"], phase=phase["phase"], settled=settled, batches_32=batches,
                         largest_32=largest, singletons_32=singletons, full_32=full, batches_unlimited=unbounded,
                         largest_unlimited=max_unbounded, singletons_unlimited=singles_unbounded))
    return rows


def as_csv(rows):
    output = io.StringIO()
    writer = csv.DictWriter(output, rows[0], lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)
    return output.getvalue()


def clock_budgets(rows):
    """Grant half of each complete block-stage time to the most optimistic width-32 schedule."""
    from activation_stages import observed, split_clock
    from clock_modes import window_modes
    from window_budget import oracle, reconcile

    ids = oracle()
    modes = window_modes()
    with ZipFile(ROOT / "m4-activation-stages.zip") as archive:
        records = archive.read("audit/checks/video-0-metal.log").decode().splitlines()
        calls = observed(records, modes)
    by_window = {r["window"]: r for r in rows}
    if len(by_window) != len(rows):
        raise ValueError("repeated backward window")
    for i, (mode, activity) in enumerate(zip(modes, calls, strict=True)):
        count = sum(expanded for _, fine, _, expanded in activity if not fine)
        row = by_window.get(i)
        if count != (row["settled"] if row else 0) or (row and mode["phase"] != row["phase"]):
            raise ValueError("settlements differ from independent activation trace")
    totals = sum(r["batches_32"] for r in rows if r["phase"] == "second chance")
    budgets = []
    with ZipFile(ROOT / "studypc-window-clocks.zip") as archive:
        for line in archive.read("timings/runs.jsonl").splitlines():
            run = json.loads(line)
            stem = f"timings/video-{run['round']}-{run['mode']}"
            stderr = archive.read(stem+".stderr")
            if hashlib.sha256(stderr).hexdigest() != run["stderr_sha256"]:
                raise ValueError("changed StudyPC clock trace")
            records = [s for s in stderr.decode().splitlines() if s.startswith("hr_window_clock\t")]
            phases = json.loads(archive.read(stem+".json"))["phases"]
            budget = reconcile(records, ids, phases)
            block_ns = 0
            for mode, activity, record in zip(modes, calls, records, strict=True):
                if mode["phase"] == "second chance":
                    _, coarse, _, suffix_coarse = map(int, record.split()[-4:])
                    split = split_clock(activity, coarse, suffix_coarse)
                    if split["mixed"]:
                        raise ValueError("unassigned mixed backward time")
                    block_ns += split["block_only"]
            budgets.append(dict(engine=run["mode"], round=run["round"], negotiation_s=budget["negotiation"]["phase_s"],
                                second_chance_s=budget["second chance"]["phase_s"], combined_s=budget["combined"]["phase_s"],
                                whole_s=run["wall_s"], second_chance_block_ns=block_ns, min_batches=totals,
                                ns_per_batch_at_2x=block_ns/(2*totals)))
    return budgets


if __name__ == "__main__":
    rows = study()
    if sys.argv[1:] == ["--clocks"]:
        rows = clock_budgets(rows)
    elif sys.argv[1:]:
        raise SystemExit("usage: corner_batch_bound.py [--clocks]")
    print(as_csv(rows), end="")
