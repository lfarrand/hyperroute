# SPDX-License-Identifier: AGPL-3.0-or-later
"""Encode newly visited backward operands by location and retain the device mutations."""
from collections import Counter
import csv
from hashlib import sha256
import json
import struct
import sys
from zipfile import ZipFile

from block_dictionary import ROOT, pinned

NAMES = ("vertex", "square", "cell", "site", "occupancy")
STRIDES = (20, 32, 12, 12, 2)


def addresses(config):
    x, y, w, h, layers, grid = config[:6]
    height = config[23]
    ox, oy, ow, oh = config[14:18]
    def rectangle(left, top, width, rows, pitch, layer_height, count):
        return [start + i for l in range(count) for j in range(top, top + rows)
                for start in [(l * layer_height + j) * pitch + left] for i in range(width)]
    return (rectangle(x, y, w + 1, h + 1, grid, height, layers),
            rectangle(x, y, w, h, grid, height, layers),
            rectangle(x*4, y*4, w*4, h*4, grid*4, height*4, layers),
            rectangle(x*4, y*4, w*4, h*4, grid*4, height*4, 1),
            rectangle(ox, oy, ow, oh, grid*4, height*4, 1))


def compress(records, stride):
    """Independent groups of up to 64 records, in 16- or 32-bit field planes."""
    unit = min(4, stride)
    chunks = []
    for start in range(0, len(records), 64):
        block = records[start:start + 64]
        for offset in range(0, stride, unit):
            values = [r[offset:offset + unit] for r in block]
            common, freq = Counter(values).most_common(1)[0]
            if freq == len(values):
                chunks.extend((b"\x00", common))
            elif unit + 8 + (len(values)-freq)*unit < len(values)*unit:
                mask = sum(1 << i for i, v in enumerate(values) if v != common)
                chunks.extend((b"\x02", common, struct.pack("<Q", mask)))
                chunks.extend(v for v in values if v != common)
            else:
                chunks.append(b"\x01")
                chunks.extend(values)
    return b"".join(chunks)


class Reader:
    def __init__(self, raw):
        self.raw = raw
        self.at = 0

    def take(self, size):
        start = self.at
        self.at += size
        if self.at > len(self.raw):
            raise ValueError("truncated spatial refill")
        return self.raw[start:self.at]


def decompress(reader, count, stride):
    unit = min(4, stride)
    records = []
    for offset in range(0, count, 64):
        n = min(count - offset, 64)
        block = [bytearray() for _ in range(n)]
        for _ in range(0, stride, unit):
            mode = reader.take(1)
            if mode == b"\x01":
                for record in block:
                    record.extend(reader.take(unit))
            elif mode in (b"\x00", b"\x02"):
                common = reader.take(unit)
                mask = int.from_bytes(reader.take(8), "little") if mode == b"\x02" else 0
                if mask >> n:
                    raise ValueError("out-of-range field mask")
                for i, record in enumerate(block):
                    record.extend(reader.take(unit) if mask & (1 << i) else common)
            else:
                raise ValueError("unknown spatial field encoding")
        records.extend(map(bytes, block))
    return records


class RegionStore:
    def __init__(self):
        self.tables = [{} for _ in NAMES]

    def encode(self, dense):
        cfg = struct.unpack_from("<28I", dense)
        indices = addresses(cfg)
        chunks = [dense[:112]]
        counts = {}
        pos = 112
        for name, stride, table, keys in zip(NAMES, STRIDES, self.tables, indices, strict=True):
            fresh, changed = [], []
            for i, key in enumerate(keys):
                value = dense[pos:pos + stride]
                pos += stride
                old = table.get(key)
                if old is None:
                    fresh.append(value)
                elif value != old:
                    changed.append(struct.pack("<I", i) + value)
                table[key] = value
            packed = compress(fresh, stride)
            chunks.extend([struct.pack("<I", len(changed)), *changed, packed])
            counts[name + "_new"] = len(fresh)
            counts[name + "_changed"] = len(changed)
            counts[name + "_packed"] = len(packed)
        if pos + 12*cfg[18] != len(dense):
            raise ValueError("invalid dense input size")
        chunks.append(dense[pos:])
        packet = b"".join(chunks)
        return packet + bytes(-len(packet) % 4), counts, indices

    def decode(self, wire):
        reader = Reader(wire)
        header = reader.take(112)
        cfg = struct.unpack("<28I", header)
        indices = addresses(cfg)
        parts = [header]
        for stride, table, keys in zip(STRIDES, self.tables, indices, strict=True):
            missing = [k for k in keys if k not in table]
            changed, = struct.unpack("<I", reader.take(4))
            for _ in range(changed):
                i, = struct.unpack("<I", reader.take(4))
                if i >= len(keys) or keys[i] not in table:
                    raise ValueError("invalid retained-record update")
                table[keys[i]] = reader.take(stride)
            table.update(zip(missing, decompress(reader, len(missing), stride), strict=True))
            parts.extend(table[k] for k in keys)
        parts.append(reader.take(12*cfg[18]))
        if wire[reader.at:] != bytes(-reader.at % 4):
            raise ValueError("invalid spatial padding")
        return b"".join(parts), indices

    def update(self, kind, key, payload):
        # Gather resets the temporary offer key and the two command-local via masks.
        plane = (0, 0, 3, 1)[kind]
        record = bytearray(self.tables[plane][key])
        if kind < 2:
            flags, = struct.unpack_from("<I", record, 4)
            if kind == 1:
                record[12:16] = payload[:4]
                flags = (flags & 1) | 2
            else:
                flags |= 4
            struct.pack_into("<I", record, 4, flags)
        elif kind == 2:
            record[:8] = struct.pack("<I", 1) + payload
        else:
            record[16:24] = payload[:4] + struct.pack("<I", 1)
        self.tables[plane][key] = bytes(record)

    def commit(self, indices, changes):
        pops, _, _, _, words = struct.unpack_from("<5I", changes, 64)
        start = 84 + 12*pops
        if start + words*4 != len(changes):
            raise ValueError("invalid returned mutation length")
        reader = Reader(changes[start:])
        while reader.at < len(reader.raw):
            tag, = struct.unpack("<I", reader.take(4))
            action, index = tag & 3, tag >> 2
            plane = (0, 0, 3, 1)[action]
            key = indices[plane][index]
            self.update(action, key, reader.take((0, 8, 4, 12)[action]))


def study():
    with (ZipFile(ROOT / "m4-backward-global-queue.zip") as original,
          ZipFile(ROOT / "m4-backward-mutations.zip") as result):
        pins = json.loads(original.read("archive-sha256.json"))
        mpins = json.loads(result.read("archive-sha256.json"))
        for r in csv.DictReader(pinned(original, pins, "prefixes.csv").decode().splitlines()):
            part = int(r["dispatch"])
            if part == 1:
                sender, receiver = RegionStore(), RegionStore()
                expected = 1
            if part != expected:
                raise ValueError("spatial refill out of order")
            expected += 1
            stem = f"{r['build']}-part-{part}.bin"
            size = int(r["input_bytes"])
            dense = pinned(original, pins, "global-" + stem)[:size]
            wire, counts, source = sender.encode(dense)
            decoded, dest = receiver.decode(wire)
            if decoded != dense:
                raise ValueError("reconstructed refill differs from original")
            changes = pinned(result, mpins, "changes-" + stem)
            if changes[:32] != sha256(decoded).digest():
                raise ValueError("separate live entry differs")
            sender.commit(source, changes)
            receiver.commit(dest, changes)
            yield dict(window=r["window"], dispatch=part, settled=r["pops"], dense_bytes=size,
                       wire_bytes=len(wire), **counts, sha256=sha256(wire).hexdigest())


if __name__ == "__main__":
    rows = iter(study())
    first = next(rows)
    writer = csv.DictWriter(sys.stdout, first.keys(), lineterminator="\n")
    writer.writeheader()
    writer.writerow(first)
    writer.writerows(rows)
