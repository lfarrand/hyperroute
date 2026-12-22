# SPDX-License-Identifier: AGPL-3.0-or-later
"""Decode each actual upload by destination and compare all retained bytes before the search."""
from collections import Counter
import csv
import json
import struct
from zipfile import ZipFile

from block_dictionary import ROOT, pinned
from resident_regions_evidence import records
from spatial_refill import NAMES, STRIDES, RegionStore, addresses


def unpack(wire, store, indices):
    words = [x for x, in struct.iter_unpack("<I", wire)]
    groups = words[0]
    pos = 1 + 3*groups
    if pos > len(words):
        raise ValueError("truncated row descriptors")
    data_start = pos
    missing = [{i for i in keys if i not in table}
               for keys, table in zip(indices, store.tables, strict=True)]
    sizes = Counter()
    modes = Counter()
    for g in range(groups):
        dest, offset, fmt = words[1+3*g:4+3*g]
        kind, n = (fmt >> 7) & 7, fmt & 127
        if kind >= len(NAMES) or not 1 <= n <= 64 or offset != pos-data_start:
            raise ValueError("invalid packed row")
        fields = max(1, STRIDES[kind]//4)
        if fmt >> (10 + 2*fields):
            raise ValueError("unexpected field mode bits")
        start = pos
        columns = []
        for f in range(fields):
            mode = (fmt >> (10 + 2*f)) & 3
            label = ("zero", "constant", "literal", "frame")[mode]
            if mode == 0:
                values = [0]*n
            elif mode == 1:
                values = [words[pos]]*n
                pos += 1
            elif mode == 2:
                values = words[pos:pos+n]
                pos += n
            else:
                bits, base = words[pos:pos+2]
                pos += 2
                if bits == 33:
                    label = "exceptions"
                    low, high = words[pos:pos+2]
                    mask = low | high << 32
                    if mask >> n:
                        raise ValueError("extra exception mask bits")
                    pos += 2
                    values = [base]*n
                    for i in range(n):
                        if (mask >> i) & 1:
                            values[i] = words[pos]
                            pos += 1
                else:
                    if not 1 <= bits <= 32:
                        raise ValueError("invalid field bit width")
                    length = (bits*n + 31)//32
                    stream = int.from_bytes(wire[4*pos:4*(pos+length)], "little")
                    if stream >> (bits*n):
                        raise ValueError("nonzero trailing field bits")
                    values = [base + ((stream >> (i*bits)) & ((1 << bits)-1)) for i in range(n)]
                    pos += length
            modes[label] += 1
            columns.append(values)
        sizes[NAMES[kind]] += 4*(3 + pos-start)
        for i, row in enumerate(zip(*columns, strict=True)):
            key = dest+i
            if key not in missing[kind]:
                raise ValueError("unexpected or duplicate destination")
            missing[kind].remove(key)
            store.tables[kind][key] = struct.pack("<H" if kind == 4 else f"<{fields}I", *row)
    if pos != len(words) or any(missing):
        raise ValueError("incomplete packed first-use records")
    return groups, sizes, modes


def study(read, log):
    native = {}
    for line in log.splitlines():
        tag, _, tail = line.partition(" ")
        if tag in ("hr_packed_rows", "hr_backward_patch", "hr_global_mirror"):
            build, part, *data = map(int, tail.split())
            if (build, part, tag) in native:
                raise ValueError("duplicate command")
            native[build, part, tag] = data
    rows = []
    with ZipFile(ROOT/"m4-backward-regions.zip") as old:
        pins = json.loads(old.read("archive-sha256.json"))
        for prev in csv.DictReader(pinned(old, pins, "prefixes.csv").decode().splitlines()):
            build, seq = int(prev["build"]), int(prev["dispatch"])
            if seq == 1:
                store = RegionStore()
                for side in ("initial", "final"):
                    name = f"global-{build}-{side}.bin"
                    if read(name) != pinned(old, pins, name):
                        raise ValueError("pending heap differs")
            stem = f"{build}-part-{seq}.bin"
            raw = pinned(old, pins, "region-" + stem)
            # The mutation file also pins the actual gather and local handback digests.
            changes = read("changes-" + stem)
            if changes != pinned(old, pins, "changes-" + stem):
                raise ValueError("gather, output or mutations differ")
            config = struct.unpack_from("<28I", raw)
            keys = addresses(config)
            wire = read("packed-" + stem)
            groups, sizes, modes = unpack(wire, store, keys)
            pos = 112
            for table, ids in zip(store.tables, keys, strict=True):
                reconstructed = b"".join(table[i] for i in ids)
                if raw[pos:pos+len(reconstructed)] != reconstructed:
                    raise ValueError("decoded resident records differ")
                pos += len(reconstructed)
            if pos+12*config[18] != len(raw):
                raise ValueError("unmatched input fields")
            _, mutations, _ = records(changes)
            for e in mutations:
                store.update(*e)
            entry, settled, reason, sent, returned, gather, setup, host, sync, apply = native.pop((build, seq, "hr_backward_patch"))
            packed_groups, size, clear, encode, upload = native.pop((build, seq, "hr_packed_rows"))
            if ([entry, settled, reason, returned] != [int(prev[k]) for k in ("entry", "settled", "reason", "returned_bytes")]
                    or groups != packed_groups or size != len(wire)
                    or clear != (2*((config[5]*config[23]+3)//4)*4 if seq == 1 else 0)
                    or sent != 120 + 12*config[18] + (size if groups else 0)
                    or host != encode + upload or sum(sizes.values())+4 != size):
                raise ValueError("native accounting differs")
            mirror, verify = native.pop((build, seq, "hr_global_mirror")) if settled else (None, None)
            rows.append(dict(window=int(prev["window"]), build=build, dispatch=seq, entry=entry, settled=settled,
                             groups=groups, original_input_bytes=int(prev["input_bytes"]),
                             input_bytes=sent, returned_bytes=returned, device_clear_bytes=clear,
                             **{k+"_bytes": sizes[k] for k in NAMES},
                             **{k+"_fields": modes[k] for k in ("zero","constant","literal","exceptions","frame")},
                             gather_ns=gather, setup_ns=setup, pack_ns=encode, upload_encode_ns=upload,
                             command_sync_ns=sync, read_apply_ns=apply, mirror_ns=mirror, validation_ns=verify))
    if native:
        raise ValueError("extra native commands")
    return rows
