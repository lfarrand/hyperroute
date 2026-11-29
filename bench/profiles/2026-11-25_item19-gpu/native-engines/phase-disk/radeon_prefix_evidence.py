# SPDX-License-Identifier: AGPL-3.0-or-later
"""Validate complete Radeon dispatches and join their measured intervals to original HIP controls."""
import json
import math
from pathlib import Path
from zipfile import ZipFile

from plane_packet_evidence import commits


def event_issue(decode_us, search_us, enclosing_us):
    """Keep the raw HIP event values and identify physically inconsistent splits."""
    if min(decode_us, search_us) < 0:
        return "negative event duration"
    # All host and event fields are printed to the nearest 0.001 microseconds.
    if decode_us + search_us > enclosing_us + 0.002:
        return "events exceed enclosing host interval"
    return None


def check_run(read, log):
    root = Path(__file__).resolve().parent
    with ZipFile(root/"m4-queue-prefix.zip") as mac:
        prior = json.loads(mac.read("summary.json"))
        scalar_clock = [r for r in prior["transfer_budget"] if r["engine"] == "hip"]
        reference = mac.read("live/checks/video-0-metal.log").decode()
        if commits(log) != commits(reference):
            raise ValueError("device keys, offers, cache work or probe counts differ")
        device = [s for s in log.splitlines() if s.startswith("hr_prefix_device ")]
        if len(device) != 1 or not device[0].startswith("hr_prefix_device AMD Radeon RX 9070 XT gfx1201"):
            raise ValueError("unexpected prefix device")
        transfer = [s.split()[1:] for s in log.splitlines() if s.startswith("hr_prefix_cost ")]
        integration = [s.split()[1:] for s in log.splitlines() if s.startswith("hr_prefix_integration ")]
        fields = ("packing_us", "device_setup_us", "upload_us", "launch_to_header_us", "return_us",
                  "gpu_decode_us", "gpu_search_us", "host_call_us")
        rows = []
        for s, cost, owner in zip(prior["samples"], transfer, integration, strict=True):
            key = s["ordinal"], s["part"]
            if tuple(map(int, cost[:2])) != key or tuple(map(int, owner[:2])) != key:
                raise ValueError("out of order handoff measurements")
            stem = f"{key[0]}-{key[1]}"
            for name in (f"tiles-{stem}.bin", f"packet-{stem}.bin", f"tiles-{stem}.device"):
                if read(name) != mac.read(name):
                    raise ValueError(f"Radeon bytes differ from independently checked M4 data in {name}")
            if list(map(int,cost[2:4])) != [s["input_bytes"], 8+4*(73+12)*s["committed"]]:
                raise ValueError("transfer count differs")
            times = dict(zip(fields,map(float,cost[4:]),strict=True))
            times["gather_us"],times["integrated_us"] = map(float,owner[2:])
            host_times = [t for field, t in times.items() if field not in ("gpu_decode_us", "gpu_search_us")]
            if (not all(math.isfinite(t) for t in times.values()) or min(host_times) < 0
                    or times["host_call_us"] > times["integrated_us"]
                    or times["integrated_us"] < times["gather_us"]+times["host_call_us"]-0.002):
                raise ValueError("invalid measured interval")
            issue = event_issue(times["gpu_decode_us"], times["gpu_search_us"], times["launch_to_header_us"])
            integration_budget = [r[s["phase"]]["integration_ns_per_pop"]*s["committed"]/1000
                                  for r in scalar_clock]
            rows.append(dict(ordinal=key[0],part=key[1],phase=s["phase"],holdout=s["holdout"],
                             committed=s["committed"],upload_bytes=int(cost[2]),return_bytes=int(cost[3]),
                             control_integration_allowance_us=integration_budget, event_issue=issue, **times))
    return rows


def check_cpu_prefixes(log, samples):
    """The CPU uses the normal fine expansion with the same HIP pricing elsewhere in the route."""
    records = [s.split()[1:] for s in log.splitlines() if s.startswith("hr_prefix_cpu ")]
    if any(s.startswith(("hr_patch_commit ", "hr_prefix_device ", "hr_prefix_cost ")) for s in log.splitlines()):
        raise ValueError("device prefix used in CPU reference")
    comparisons = []
    for row, record in zip(samples, records, strict=True):
        if list(map(int,record[:3])) != [row["ordinal"],row["part"],row["committed"]] or len(record)!=4:
            raise ValueError("CPU prefix extent differs")
        host = float(record[3])
        if not math.isfinite(host) or host <= 0:
            raise ValueError("invalid CPU prefix time")
        comparisons.append(dict(ordinal=row["ordinal"], part=row["part"], cpu_expansion_us=host,
                                device_search_us=row["gpu_search_us"] if row["event_issue"] is None else None, device_integrated_us=row["integrated_us"]))
    return comparisons


def synchronized_intervals(log, samples):
    """Pair explicitly synchronized host intervals with packet identity and total duration."""
    records = [line.split()[1:] for line in log.splitlines() if line.startswith("hr_prefix_sync ")]
    result = []
    for row, record in zip(samples, records, strict=True):
        if len(record) != 5 or list(map(int, record[:2])) != [row["upload_bytes"], row["committed"]]:
            raise ValueError("synchronized interval belongs to another packet")
        times = list(map(float, record[2:]))
        if (not all(math.isfinite(t) and t >= 0 for t in times)
                or abs(sum(times) - row["launch_to_header_us"]) > 0.0021):
            raise ValueError("synchronized intervals do not reconcile with host clock")
        result.append(dict(ordinal=row["ordinal"], part=row["part"], decode_sync_us=times[0],
                           search_sync_us=times[1], header_us=times[2]))
    return result
