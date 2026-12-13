# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen the enlarged entry queue and compare every committed offer with the saved CPU continuation."""
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from current_label_evidence import staged_input
from long_prefix_evidence import transfer_budget
from patch_frontier_evidence import reopen_patch, words
from patch_queue_prefix import cases
from plane_packet_evidence import commits, verify_packet


def check_run(read, log):
    root = Path(__file__).resolve().parent
    events = commits(log)
    counts = [list(map(int, line.split()[1:])) for line in log.splitlines()
              if line.startswith("hr_queue_prefix ")]
    results = []
    with (ZipFile(root/"m4-patch-occupancy-halo.zip") as halo, ZipFile(root/"m4-long-patch-prefix.zip") as extended,
          ZipFile(root/"m4-patch-frontier.zip") as first, ZipFile(root/"m4-pop-callbacks.zip") as callbacks):
        for before, census in zip(cases(), counts, strict=True):
            ordinal, part = before["ordinal"], before["part"]
            stem = f"{ordinal}-{part}"
            raw = read(f"tiles-{stem}.bin")
            buf = words(raw)
            expected, _ = staged_input(halo.read(f"tiles-{stem}.bin"))
            old = words(expected)
            n = buf[26]
            a, b, pending, examined, logged = census
            if ((a, b) != (ordinal, part) or n != logged or n != min(1024, 1+pending)
                    or not min(1024, pending) <= examined <= pending or buf[27] != int(pending>=1024)):
                raise ValueError("invalid queue extraction accounting")
            if (buf[:26] != old[:26] or buf[30:30+2*256] != old[30:30+2*256]
                    or buf[30+2*256:32+2*256] != old[28:30] or buf[30+2*n:] != old[30+2*256:]):
                raise ValueError("original keys, excluded key, tiles or labels changed")
            packet = read(f"packet-{stem}.bin")
            verify_packet(packet, raw)
            # The independent reader needs the writable region only. Occupancy in the halo
            # is already checked by the CPU reference's exact via answers in every row.
            nt = buf[15]//8
            end = 30+2*n+72+8*buf[5]+3*buf[25]+(2*buf[20]+1)**2+nt+nt*64*(6+9*buf[5])
            tiled = (2, *buf[1:12], 0, *buf[13:end])
            reference = first.read(f"capture/patch-{stem}.oracle") + extended.read(f"patch-{stem}.oracle")
            device = read(f"tiles-{stem}.device")
            if not device[8:].startswith(extended.read(f"tiles-{stem}.device")[8:]):
                raise ValueError("previous exact prefix differs")
            mask = callbacks.read(f"callbacks-{ordinal}.bin")
            start = 8193 if part == 0 else 3*len(mask)//4
            sample, rows = reopen_patch(struct.pack(f"<{len(tiled)}I", *tiled), reference, device, mask, start,
                                        limit=1024, queue_events=[], max_keys=1024)
            batch, *committed = events.pop((ordinal, part))
            if batch.split()[1:] != list(map(str, (ordinal, part, len(rows), sample["stop"], len(raw)))):
                raise ValueError("live batch differs")
            for i, (line, row) in enumerate(zip(committed, rows, strict=True)):
                values = list(map(int, line.split()[1:]))
                if values[:6] != [ordinal, part, start+i, row[1]<<32|row[0], row[2], row[4]] or not row[2]<=values[6]<=11:
                    raise ValueError("live accepted key, offer count, via work or heuristic probes differ")
            sample.update(pending=pending, examined=examined, supplied=n, input_bytes=len(packet),
                          earlier_pops=before["committed"], phase=before["phase"], holdout=before["holdout"])
            results.append(sample)
    if events:
        raise ValueError("unexpected additional dispatch")
    return results


def paired_budget(samples):
    with ZipFile(Path(__file__).with_name("m4-current-labels.zip")) as previous:
        original = json.loads(previous.read("summary.json"))["samples"]
    paired = {(s["ordinal"], s["part"]):dict(s, input_bytes=s["packet_bytes"])
              for s in original if s["committed"] >= 128}
    replacement = {(s["ordinal"], s["part"]):s for s in samples}
    if len(paired)!=14 or len(replacement)!=5 or not replacement.keys() <= paired.keys():
        raise ValueError("paired sample differs")
    paired.update(replacement)
    return transfer_budget(list(paired.values()))
