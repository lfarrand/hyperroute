# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare the joined Metal regions to every pop and mutation of the independent heap."""
import csv
from hashlib import sha256
import json
import struct
from zipfile import ZipFile

from block_dictionary import ROOT, pinned
from spatial_refill import addresses, NAMES, STRIDES, RegionStore


def records(changes):
    count, reason, node, pending, words = struct.unpack_from("<5I", changes, 64)
    end = 84 + 12*count
    pops = changes[84:end]
    if len(changes) != end + 4*words:
        raise ValueError("mutation stream length differs")
    at = end
    events = []
    while at < len(changes):
        tag, = struct.unpack_from("<I", changes, at)
        kind = tag & 3
        start = at + 4
        at = start + (0, 8, 4, 12)[kind]
        if at > len(changes):
            raise ValueError("truncated mutation")
        events.append((kind, tag >> 2, changes[start:at]))
    return pops, events, (count, reason, node, pending)


def reference():
    by_build = {}
    with (ZipFile(ROOT / "m4-backward-global-queue.zip") as dense,
          ZipFile(ROOT / "m4-backward-mutations.zip") as old):
        pins = json.loads(dense.read("archive-sha256.json"))
        mpins = json.loads(old.read("archive-sha256.json"))
        for row in csv.DictReader(pinned(dense, pins, "prefixes.csv").decode().splitlines()):
            build, seq = int(row["build"]), int(row["dispatch"])
            stem = f"{build}-part-{seq}.bin"
            cfg = struct.unpack_from("<28I", pinned(dense, pins, "global-" + stem))
            ids = addresses(cfg)
            pops, events, _ = records(pinned(old, mpins, "changes-" + stem))
            steps, mutations = by_build.setdefault(build, (bytearray(), []))
            steps.extend(pops)
            mutations.extend((k, ids[(0, 0, 3, 1)[k]][i], payload) for k, i, payload in events)
    return by_build


def verify_patch(raw, changes, indices, events):
    """Rebuild the native handback and project global mutations into the local packet."""
    cfg = struct.unpack_from("<28I", raw)
    spans = []
    pos = 112
    for stride, keys in zip(STRIDES, indices, strict=True):
        size = len(keys)*stride
        spans.append(bytearray(raw[pos:pos + size]))
        pos += size
    if pos + 12*cfg[18] != len(raw) or sha256(raw).digest() != changes[:32]:
        raise ValueError("gathered input digest differs")
    local = {p: {key: i for i, key in enumerate(indices[p])} for p in (0, 1, 3)}
    for kind, key, payload in events:
        plane = (0, 0, 3, 1)[kind]
        index = local[plane].get(key)
        if index is None:
            continue
        at = STRIDES[plane]*index
        data = spans[plane]
        if kind < 2:
            flags, = struct.unpack_from("<I", data, at + 4)
            if kind == 1:
                data[at + 8:at + 16] = payload[4:8] + payload[:4]
            struct.pack_into("<I", data, at + 4, (flags & 1) | 2 if kind == 1 else flags | 4)
        elif kind == 2:
            data[at:at + 8] = struct.pack("<I", 1) + payload
        else:
            data[at + 16:at + 32] = payload[:4] + struct.pack("<I", 1) + payload[4:]
    count, = struct.unpack_from("<I", changes, 64)
    end = 84 + 12*count
    after = changes[64:80] + changes[84:end] + spans[0] + spans[1] + spans[3]
    if sha256(after).digest() != changes[32:64]:
        raise ValueError("local handback digest differs")


def study(read, log):
    events = {}
    for line in log.splitlines():
        tag, _, tail = line.partition(" ")
        if tag in ("hr_region_bytes", "hr_backward_patch", "hr_global_mirror"):
            build, part, *data = map(int, tail.split())
            if (build, part, tag) in events:
                raise ValueError("duplicate dispatch")
            events[build, part, tag] = data
    originals = reference()
    rows = []
    with ZipFile(ROOT / "m4-backward-global-queue.zip") as dense:
        pins = json.loads(dense.read("archive-sha256.json"))
        for build, window in ((614, 20413), (679, 20818)):
            for side in ("initial", "final"):
                name = f"global-{build}-{side}.bin"
                if read(name) != pinned(dense, pins, name):
                    raise ValueError("pending key multiset differs")
            store, decoder = RegionStore(), RegionStore()
            all_pops, all_events = originals[build]
            pops_done = steps_done = 0
            seq = 0
            while pops_done < 256:
                seq += 1
                stem = f"{build}-part-{seq}.bin"
                raw = read("region-" + stem)
                changes = read("changes-" + stem)
                wire, counts, indices = store.encode(raw)
                rebuilt, _ = decoder.decode(wire)
                if rebuilt != raw or any(counts[name + "_changed"] for name in NAMES):
                    raise ValueError("resident operand changed without a device write")
                pops, updates, (count, reason, node, pending) = records(changes)
                verify_patch(raw, changes, indices, updates)
                if (pops != all_pops[12*pops_done:12*(pops_done + count)]
                        or updates != all_events[steps_done:steps_done + len(updates)]):
                    raise ValueError("ordered settlement or global mutation differs")
                entry, num, stop, sent, returned, gather, setup, upload, sync, apply = events.pop((build, seq, "hr_backward_patch"))
                if (entry, num, stop, returned) != (8192 + pops_done, count, reason, len(changes) - 64):
                    raise ValueError("native command differs")
                cold, *fields, nx, ny = events.pop((build, seq, "hr_region_bytes"))
                cfg = struct.unpack_from("<28I", raw)
                expected_cold = 2*cfg[5]*cfg[23] if seq == 1 else 0
                expected_fields = [counts[n + "_new"] * stride for n, stride in zip(NAMES, STRIDES, strict=True)]
                for p in (0, 1):
                    expected_fields[p] += counts[NAMES[p] + "_new"] // cfg[4]
                if ((nx, ny) != (3445, 1181) or fields != expected_fields or cold != expected_cold
                        or sent != sum(fields) + 120 + 12*cfg[18] + cold):
                    raise ValueError("native input accounting differs")
                for update in updates:
                    store.update(*update)
                    decoder.update(*update)
                pops_done += count
                steps_done += len(updates)
                mirror, verify = events.pop((build, seq, "hr_global_mirror")) if count else (None, None)
                rows.append(dict(build=build, window=window, dispatch=seq, entry=entry, settled=count,
                                 reason=reason, next_node=node, pending=pending, cold_directory_bytes=cold,
                                 input_bytes=sent, returned_bytes=returned, gathered_bytes=len(raw),
                                 modeled_packed_bytes=len(wire), gather_ns=gather, setup_ns=setup,
                                 upload_ns=upload, command_sync_ns=sync, read_apply_ns=apply,
                                 mirror_ns=mirror, validation_ns=verify, **counts))
            if len(all_pops) != 12*pops_done or len(all_events) != steps_done:
                raise ValueError("incomplete retained search")
    if events:
        raise ValueError("unmatched native dispatch")
    return rows
