# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check current-generation uploads and complete device answers against independent captures."""
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from plane_packet_evidence import commits, fields, verify_packet, words


def staged_input(raw):
    original = words(raw)
    gen = original[7]
    staged = bytearray(raw)
    counts = Counter(current=0, obsolete=0, obsolete_with_net_flags=0)
    for base, (stride, length, key, _) in fields(original):
        if key is None or key[0] != "node" or key[-1] != 0:
            continue
        for i in range(base, base + length * stride, stride):
            if original[i + 2] == gen:
                counts["current"] += 1
                continue
            flags = original[i + 3]
            counts["obsolete"] += 1
            counts["obsolete_with_net_flags"] += bool(flags & 0x0f00)
            # g, parent, unequal stamp, persistent flag bits and original padding.
            struct.pack_into("<4I", staged, 4*i, 0, 0xffffffff, gen ^ 1, flags & 0xff00ef00)
    return bytes(staged), counts


def check_run(read, log):
    here = Path(__file__).resolve().parent
    actual = commits(log)
    records = [list(map(int, line.split()[1:])) for line in log.splitlines()
               if line.startswith("hr_plane_packet ")]
    rows = []
    with (ZipFile(here/"m4-patch-occupancy-halo.zip") as raw_inputs,
          ZipFile(here/"m4-plane-transfer.zip") as prior):
        saved = json.loads(prior.read("summary.json"))["samples"]
        old = commits(prior.read("live/checks/video-0-metal.log").decode())
        if len(saved) != 36 or len(actual) != 36 or actual != old:
            raise ValueError("committed frontier or heuristic probes differ")
        for sample, record in zip(saved, records, strict=True):
            ordinal, part = sample["ordinal"], sample["part"]
            stem = f"{ordinal}-{part}"
            raw = raw_inputs.read(f"tiles-{stem}.bin")
            packet = read(f"packet-{stem}.bin")
            output = read(f"tiles-{stem}.device")
            if (sha256(raw).hexdigest() != sample["input_sha256"]
                    or sha256(output).hexdigest() != sample["output_sha256"]):
                raise ValueError("original input or complete device answer differs")
            expected, counts = staged_input(raw)
            metrics = verify_packet(packet, expected)
            size = metrics["packet_bytes"]
            if record != [ordinal, part, metrics["descriptors"], size, size, 0, len(raw)]:
                raise ValueError("native packet record differs")
            rows.append(dict(ordinal=ordinal, part=part, phase=sample["phase"],
                             holdout=sample["holdout"], committed=sample["committed"],
                             **counts, **metrics, previous_bytes=sample["packet_bytes"],
                             previous_labels=sample["field_bytes"]["labels"],
                             staged_sha256=sha256(expected).hexdigest(),
                             output_sha256=sha256(output).hexdigest(), packet_sha256=sha256(packet).hexdigest()))
    return rows
