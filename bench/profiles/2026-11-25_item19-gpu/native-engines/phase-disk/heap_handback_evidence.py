# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay independent CPU offers against the complete host queues at live Metal boundaries."""
import heapq
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from patch_frontier_evidence import decode_rows, words
from plane_packet_evidence import commits


def snapshot(blob):
    if len(blob)<16 or len(blob)%8:
        raise ValueError("invalid heap snapshot")
    pivot, size = struct.unpack_from("<QQ", blob)
    if 16+8*size != len(blob):
        raise ValueError("heap extent differs")
    keys = list(struct.unpack_from(f"<{size}Q", blob, 16))
    if keys!=sorted(keys):
        raise ValueError("unordered host snapshot")
    return pivot, keys


def replay(initial, terminal, rows):
    pivot, heap = snapshot(initial)
    final_pivot, expected = snapshot(terminal)
    # The initial snapshot was taken immediately after the host took the first accepted node.
    popped = [rows[0][1]<<32 | rows[0][0]]
    pushes = 0
    for i, row in enumerate(rows):
        target = row[1]<<32 | row[0]
        if i:
            while heap:
                key = heapq.heappop(heap)
                popped.append(key)
                if key==target:
                    break
                if key>target:
                    raise ValueError("CPU accepted key absent from full heap")
            else:
                raise ValueError("CPU prefix exhausted the heap")
        for pos in range(7,len(row),6):
            heapq.heappush(heap, row[pos+1]<<32 | row[pos])
            pushes += 1
    if sorted(heap)!=expected or max(pivot,max(popped))!=final_pivot:
        raise ValueError("live final heap or radix pivot differs from CPU replay")
    return len(popped), pushes


def check_run(read, log):
    root=Path(__file__).resolve().parent
    records = [list(map(int,s.split()[1:])) for s in log.splitlines() if s.startswith("hr_heap_exit ")]
    result=[]
    with (ZipFile(root/"m4-queue-prefix.zip") as prior, ZipFile(root/"m4-long-patch-prefix.zip") as longer,
          ZipFile(root/"m4-patch-frontier.zip") as fixed):
        prev=json.loads(prior.read("summary.json"))["samples"]
        if commits(log)!=commits(prior.read("live/checks/video-0-metal.log").decode()):
            raise ValueError("device commit sequence changed")
        for s, record in zip(prev,records,strict=True):
            ordinal,part=s["ordinal"],s["part"]
            st=f"{ordinal}-{part}"
            wire=f"packet-{st}.bin"
            device=f"tiles-{st}.device"
            if read(wire)!=prior.read(wire) or read(device)!=prior.read(device):
                raise ValueError("device input or answer changed")
            inp = words(prior.read(f"tiles-{st}.bin"))
            keys = [inp[30+2*i] | (inp[31+2*i]<<32) for i in range(inp[26])]
            enter=read(f"tiles-{st}.entry-heap")
            leave=read(f"tiles-{st}.exit-heap")
            enter_pivot,enter_keys=snapshot(enter)
            exit_pivot,exit_keys=snapshot(leave)
            if enter_keys[:len(keys)-1]!=keys[1:] or (inp[27] and enter_keys[len(keys)-1]!=(inp[28]|inp[29]<<32)):
                raise ValueError("supplied queue or exclusion limit differs from original full heap")
            name=f"patch-{st}.oracle"
            rows=decode_rows(words(fixed.read("capture/"+name)+longer.read(name)))[:s["committed"]]
            pops,pushes=replay(enter,leave,rows)
            o,p,n,retired,survived,advance=record
            if ((o,p,n)!=(ordinal,part,pops) or not 1<=retired<=len(keys) or not 0<=survived<=pushes
                    or advance not in (0,1) or pops-retired!=pushes-survived):
                raise ValueError("inconsistent host queue reduction")
            result.append(dict(ordinal=o,part=p,phase=s["phase"],holdout=s["holdout"],committed=len(rows),
                               initial_heap=len(enter_keys),final_heap=len(exit_keys),initial_pivot=enter_pivot,
                               final_pivot=exit_pivot,original_retired=retired,generated_survivors=survived,
                               pivot_advance=advance,original_pops=pops,original_pushes=pushes,
                               host_pops=retired+advance,host_pushes=survived+advance,
                               extra_result_bytes=8+8*pops+4*len(rows)))
    return result
