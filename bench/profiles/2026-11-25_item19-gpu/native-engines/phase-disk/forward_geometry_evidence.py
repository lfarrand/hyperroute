# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify the staged directed geometry, returned pops and live scalar callbacks."""
from contextlib import ExitStack
from hashlib import sha256
import json
import struct
from zipfile import ZipFile

from forward_geometry_study import ROOT, selected
from patch_frontier_evidence import reopen_patch, words
from plane_packet_evidence import commits, fields, verify_packet


def staged_masks(dense, original_digest):
    raw = words(dense)
    original = bytearray(dense)
    masks = {}
    for base, (stride, count, key, _) in fields(raw):
        if key and key[0] == "node" and key[3] == 7:
            _, tile, layer, _ = key
            for offset in range(count):
                index = base + stride * offset
                value = raw[index]
                if value & ~0xff01:
                    raise ValueError("unexpected geometry field bits")
                struct.pack_into("<I", original, index*4, value & 1)
                masks[layer, tile, offset] = value >> 8
    if sha256(original).hexdigest() != original_digest:
        raise ValueError("original staged fields differ")
    return masks


def check_mask(geometry, exact, blockers, staged, callback):
    requested, allowed = geometry & 255, geometry >> 8
    if (allowed != requested & staged or requested.bit_count() != exact + blockers
            or min(exact, blockers) < 0 or bool(exact) != bool(callback & 2)
            or (callback & 1 and not blockers)):
        raise ValueError("committed geometry decisions differ")


def study(read, log):
    observations = {}
    used = {}
    live = commits(log)
    for line in log.splitlines():
        tag, _, data = line.partition(" ")
        if tag not in ("hr_edge_used", "hr_edge_prepared", "hr_edge_clock", "hr_plane_packet"):
            continue
        ordinal, part, *values = map(int, data.split())
        table = used if tag == "hr_edge_used" else observations
        key = (ordinal, part, values.pop(0)) if tag == "hr_edge_used" else (ordinal, part, tag)
        if key in table or min(values) < 0:
            raise ValueError("duplicate or invalid geometry record")
        table[key] = values
    rows = []
    with ExitStack() as stack:
        def archive(name):
            return stack.enter_context(ZipFile(ROOT / f"m4-{name}.zip"))

        prior, fixed, sparse, longer, traces = map(archive, (
            "current-labels", "patch-frontier", "priority-patch-tiles", "long-patch-prefix", "pop-callbacks"))
        samples = {(r["ordinal"], r["part"]): r for r in json.loads(prior.read("summary.json"))["samples"]}
        for ordinal, part, old_count in selected(prior):
            sample = samples[ordinal, part]
            stem = f"{ordinal}-{part}"
            dense = read(f"tiles-{stem}.bin")
            packet = read(f"packet-{stem}.bin")
            size = verify_packet(packet, dense)
            if observations.pop((ordinal, part, "hr_plane_packet")) != [
                    size[k] for k in ("descriptors", "packet_bytes", "cold_bytes", "reused_fields", "dense_bytes")]:
                raise ValueError("native transfer differs")
            masks = staged_masks(dense, sample["staged_sha256"])
            name = f"tiles-{stem}.device"
            result = read(name)
            if not result[8:].startswith(prior.read(name)[8:]):
                raise ValueError("previous prefix changed")
            mask = traces.read(f"callbacks-{ordinal}.bin")
            start = 8193 if part == 0 else 3*len(mask)//4
            oracle = fixed.read(f"capture/patch-{stem}.oracle")
            limit = 1024 if old_count >= 128 else 128
            if limit == 1024:
                oracle += longer.read(f"patch-{stem}.oracle")
            record, pops = reopen_patch(sparse.read(f"tiles-{stem}.bin"), oracle, result, mask, start,
                                         limit=limit, queue_events=[])
            batch, *events = live.pop((ordinal, part))
            if batch.split()[1:] != list(map(str, (ordinal, part, len(pops), record["stop"], len(dense)))):
                raise ValueError("live batch differs")
            nx, ny = struct.unpack_from("<2I", dense, 12)
            exact_used = blockers_used = denied = 0
            for i, (event, pop) in enumerate(zip(events, pops, strict=True), start):
                *identity, probes = map(int, event.split()[1:])
                if identity != [ordinal, part, i, pop[1]<<32 | pop[0], pop[2], pop[4]] or not pop[2] <= probes <= 11:
                    raise ValueError("live commit differs")
                layer, cell = divmod(pop[0], nx*ny)
                y, x = divmod(cell, nx)
                tile = y//8 * ((nx+7)//8) + x//8
                geometry, exact, blockers = used.pop((ordinal, part, i), (0, 0, 0))
                check_mask(geometry, exact, blockers, masks[layer, tile, (y%8)*8+x%8], mask[i-1])
                exact_used += exact
                blockers_used += blockers
                denied += (geometry & 255).bit_count() - (geometry >> 8).bit_count()
            exact_prepared, blockers_prepared, gather = observations.pop((ordinal, part, "hr_edge_prepared"))
            timing = observations.pop((ordinal, part, "hr_edge_clock"))
            labels = ("setup_ns", "pack_ns", "allocate_ns", "command_encode_ns", "command_sync_ns", "read_ns")
            rows.append(dict(phase=sample["phase"], window=ordinal, part=part, holdout=int(sample["holdout"]),
                             previous_pops=old_count, committed=len(pops), stop=record["stop"], boundary=record["boundary"],
                             previous_bytes=sample["packet_bytes"], input_bytes=len(packet), exact_prepared=exact_prepared,
                             blockers_prepared=blockers_prepared, exact_used=exact_used, blockers_used=blockers_used,
                             denied=denied, gather_ns=gather, **dict(zip(labels, timing, strict=True))))
    if live or used or observations:
        raise ValueError("unmatched geometry observations")
    return rows
