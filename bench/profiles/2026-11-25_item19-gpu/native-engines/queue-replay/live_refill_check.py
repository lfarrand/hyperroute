# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile every large video refill with the prior size profile and saved device fixtures."""
from collections import defaultdict
import json
from pathlib import Path
from zipfile import ZipFile

here = Path(__file__).parent


def counts(log):
    events = []
    totals = [0] * 4
    rows = 0
    devices = []
    for line in log.splitlines():
        if line.startswith("hr_live_refill_total "):
            numbers = list(map(int, line.split()[1:]))
            if len(numbers) != 4 or min(numbers) < 0:
                raise ValueError("invalid refill totals")
            totals = [a + b for a, b in zip(totals, numbers)]
            rows += 1
        elif line.startswith("hr_live_refill_checked "):
            source, n, minimum, mask = map(int, line.split()[1:])
            if not (1 <= source <= 64 and 262144 <= n <= 0xffffffff and
                    0 <= minimum < 1 << 64 and 0 <= mask < 1 << (source - 1)):
                raise ValueError("invalid checked refill")
            events.append(dict(source_bucket=source, keys=n, minimum=minimum, mask=mask))
        elif line.startswith("hr_live_refill_device "):
            devices.append(line.removeprefix("hr_live_refill_device "))
        elif line.startswith("hr_live_refill"):
            raise ValueError(f"unexpected refill diagnostic: {line}")
    calls, keys, checked, fallbacks = totals
    if fallbacks or bool(calls) != bool(devices) or bool(calls) != bool(rows):
        raise ValueError("unexpected fallback, missing device or incomplete totals")
    return dict(calls=calls, keys=keys, survivors_checked=checked, devices=devices, events=events)


def verify_video(audit, release, device):
    checked, live = counts(audit), counts(release)
    events = checked["events"]
    if not events or live["events"] or live["survivors_checked"] or any(
        r["calls"] != len(events) or r["keys"] != sum(e["keys"] for e in events)
        or set(r["devices"]) != {device} for r in (checked, live)
    ) or checked["survivors_checked"] != checked["keys"] - checked["calls"]:
        raise ValueError("live and audited calls do not reconcile")
    with ZipFile(here / "m4-video-refill-sizes.zip") as z:
        histogram = json.loads(z.read("counts.json"))["bins"]
    by_width = defaultdict(list)
    for event in events:
        by_width[event["keys"].bit_length()].append(event)
    if set(by_width) != {int(k) for k in histogram if histogram[k]["minimum_size"] >= 262144}:
        raise ValueError("eligible size intervals differ")
    with ZipFile(here / "m4-refill-partitions.zip") as z:
        captures = json.loads(z.read("checked.json"))
    for width, items in by_width.items():
        sizes = [i["keys"] for i in items]
        ref = histogram[str(width)]
        if (len(sizes), sum(sizes), max(sizes)) != (ref["calls"], ref["entries"], ref["maximum"]):
            raise ValueError("whole-video histogram differs")
        fixture, = (r for r in captures if r["keys"].bit_length() == width)
        mask = sum(1 << (i - 1) for i, count in enumerate(fixture["counts"]) if i and count)
        if items[0] != dict(source_bucket=fixture["source_bucket"], keys=fixture["keys"],
                            minimum=fixture["minimum"], mask=mask):
            raise ValueError("first live refill differs from the captured disposition")
    return dict(audit=checked, release=live)
