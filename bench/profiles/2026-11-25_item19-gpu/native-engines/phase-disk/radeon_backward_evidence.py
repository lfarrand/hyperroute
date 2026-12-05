# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen each live Radeon refill and compare its device answers to the independent Metal route."""
import csv
import json
import math
import struct
from zipfile import ZipFile

from backward_prefetch import ROOT
from block_dictionary import pinned


def study(read, log, *, retain_signed_events=False):
    tags = ("hr_backward_patch", "hr_prefetch", "hr_global_mirror", "hr_radeon_walk")
    events = {}
    devices = []
    for text in log.splitlines():
        tag, _, body = text.partition(" ")
        if tag == "hr_backward_hip":
            devices.append(body)
        if tag in tags:
            build, part, *data = body.split()
            key = (int(build), int(part), tag)
            if key in events:
                raise ValueError("duplicate backward event")
            events[key] = data
    if len(devices) != 2 or any("AMD Radeon RX 9070 XT gfx1201" not in v for v in devices):
        raise ValueError("wrong device for one of the two builds")
    rows = []
    with ZipFile(ROOT/"m4-backward-prefetch.zip") as prior:
        pins = json.loads(prior.read("archive-sha256.json"))
        for r in csv.DictReader(pinned(prior, pins, "prefixes.csv").decode().splitlines()):
            build, part = int(r["build"]), int(r["dispatch"])
            stem = f"{build}-part-{part}.bin"
            if part==1:
                for side in ("initial","final"):
                    f = f"global-{build}-{side}.bin"
                    if read(f) != pinned(prior,pins,f):
                        raise ValueError("initial or final heap changed")
            rank = read("rank-"+stem)
            if rank != pinned(prior,pins,"rank-"+stem):
                raise ValueError("GPU-ranked keys differ from independent CPU order")
            wire = read("packed-"+stem)
            if wire != pinned(prior,pins,"packed-"+stem):
                raise ValueError("real packed first-use data differs")
            answer = read("answer-"+stem)
            if answer != pinned(prior,pins,"changes-"+stem)[64:]:
                raise ValueError("Radeon settlement, status or mutation stream differs")
            count, returned, regions, rank_ns = map(int, events.pop((build,part,"hr_prefetch")))
            entry,n,reason,sent,handback,gather,setup,host,sync,apply = map(int, events.pop((build,part,"hr_backward_patch")))
            pack, upload, unpack_ms, walk_ms = events.pop((build,part,"hr_radeon_walk"))
            mirror, verify = map(int, events.pop((build,part,"hr_global_mirror")))
            raw_cfg = pinned(prior,pins,"region-"+stem)
            spans, = struct.unpack_from("<I",raw_cfg,18*4)
            if (count != returned or count*8 != len(rank) or regions != int(r["regions"])
                    or entry != int(r["entry"]) or n != int(r["settled"]) or (n,reason) != struct.unpack_from("<2I",answer)
                    or len(wire)+spans*12 != sent or len(answer) != handback or host != int(pack)+int(upload)
                    or not all(math.isfinite(float(t)) for t in (unpack_ms,walk_ms))
                    or (not retain_signed_events and min(float(unpack_ms),float(walk_ms))<0)
                    or min(gather-rank_ns,setup,host,sync,apply,mirror,verify)<0):
                raise ValueError("invalid Radeon counts, bytes or clocks")
            rows.append(dict(window=int(r["window"]),build=build,dispatch=part,entry=entry,settled=n,regions=regions,
                             packed_bytes=len(wire),span_bytes=spans*12,rank_bytes=len(rank),answer_bytes=len(answer),
                             gather_ns=gather,rank_within_gather_ns=rank_ns,setup_ns=setup,pack_ns=int(pack),
                             upload_ns=int(upload),command_sync_ns=sync,device_unpack_ms=float(unpack_ms),
                             device_walk_ms=float(walk_ms),read_apply_ns=apply,scalar_mirror_ns=mirror,
                             validation_ns=verify,mutations=int(r["mutations"])))
    if events:
        raise ValueError("unmatched Radeon event")
    return rows
