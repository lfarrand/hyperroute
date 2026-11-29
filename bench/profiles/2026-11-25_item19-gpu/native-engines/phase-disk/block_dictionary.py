# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay immutable, per-window dictionaries on the original bytes offered to the GPU."""
import csv
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parent
HEADER = struct.Struct("<4I")  # Original size, block width, old block count, new block count.


def encode(data, width, known):
    """Only publish new dictionary entries if the indexed packet beats a literal."""
    base = len(known)
    added = {}
    ids = []
    for offset in range(0, len(data), width):
        block = data[offset:offset + width].ljust(width, b"\0")
        index = known.get(block)
        if index is None:
            index = added.setdefault(block, base + len(added))
        ids.append(index)
    fmt = "H" if base + len(added) <= 65536 else "I"
    refs = struct.pack(f"<{len(ids)}{fmt}", *ids)
    refs += bytes(-len(refs) % 4)
    if len(added) * width + len(refs) >= len(data):
        return HEADER.pack(len(data), 0, base, 0) + data
    known.update(added)
    return HEADER.pack(len(data), width, base, len(added)) + b"".join(added) + refs


def decode(packet, blocks, width):
    size, step, base, count = HEADER.unpack_from(packet)
    if base != len(blocks):
        raise ValueError("dictionary epoch differs")
    body = packet[HEADER.size:]
    if step == 0:
        if len(body) != size or count:
            raise ValueError("invalid literal")
        return body
    if step != width:
        raise ValueError("unexpected block width")
    end = count * step
    fmt = "<H" if base + count <= 65536 else "<I"
    indices = (size + step - 1) // step * struct.calcsize(fmt)
    if len(body) != end + indices + (-indices % 4) or any(body[end + indices:]):
        raise ValueError("invalid dictionary payload")
    blocks.extend(body[i:i + step] for i in range(0, end, step))
    return b"".join(blocks[i] for i, in struct.iter_unpack(fmt, body[end:end + indices]))[:size]


def nested_encode(data, width, groupsize, leaves, groups):
    """Pack fixed groups of 32-bit leaf references into a second immutable dictionary."""
    new_leaves = {}
    indices = []
    for offset in range(0, len(data), width):
        block = data[offset:offset + width].ljust(width, b"\0")
        index = leaves.get(block)
        if index is None:
            index = new_leaves.setdefault(block, len(leaves) + len(new_leaves))
        indices.append(index)
    indices.extend([0] * (-len(indices) % groupsize))
    refs = struct.pack(f"<{len(indices)}I", *indices)
    new_groups = {}
    ids = []
    stride = 4 * groupsize
    for offset in range(0, len(refs), stride):
        group = refs[offset:offset + stride]
        index = groups.get(group)
        if index is None:
            index = new_groups.setdefault(group, len(groups) + len(new_groups))
        ids.append(index)
    fmt = "H" if len(groups) + len(new_groups) <= 65536 else "I"
    top = struct.pack(f"<{len(ids)}{fmt}", *ids)
    body = b"".join(new_leaves) + b"".join(new_groups) + top + bytes(-len(top) % 4)
    head = (len(data), len(leaves), len(groups))
    if len(body) >= len(data):
        return struct.pack("<6I", *head, 0, 0, 0) + data
    leaves.update(new_leaves)
    groups.update(new_groups)
    return struct.pack("<6I", *head, width, len(new_leaves), len(new_groups)) + body


def nested_decode(packet, width, groupsize, leaves, groups):
    size, old_leaves, old_groups, step, added_leaves, added_groups = struct.unpack_from("<6I", packet)
    if (old_leaves, old_groups) != (len(leaves), len(groups)):
        raise ValueError("nested dictionary epoch differs")
    if not step:
        if added_leaves or added_groups or len(packet) != 24 + size:
            raise ValueError("invalid nested literal")
        return packet[24:]
    if step != width:
        raise ValueError("unexpected nested width")
    middle = 24 + step * added_leaves
    top = middle + 4 * groupsize * added_groups
    leaves.extend(packet[i:i + width] for i in range(24, middle, width))
    groups.extend(struct.iter_unpack(f"<{groupsize}I", packet[middle:top]))
    fmt = "<H" if len(groups) <= 65536 else "<I"
    count = (size + width * groupsize - 1) // (width * groupsize)
    end = top + count * struct.calcsize(fmt)
    if len(packet) != end + (-end % 4) or any(packet[end:]):
        raise ValueError("invalid nested index stream")
    return b"".join(leaves[j] for i, in struct.iter_unpack(fmt, packet[top:end])
                    for j in groups[i])[:size]


def pinned(archive, pins, name):
    data = archive.read(name)
    if sha256(data).hexdigest() != pins[name]:
        raise ValueError(f"capture differs: {name}")
    return data


def captures():
    with ZipFile(ROOT / "m4-backward-global-queue.zip") as raw:
        pins = json.loads(raw.read("archive-sha256.json"))
        for r in csv.DictReader(pinned(raw, pins, "prefixes.csv").decode().splitlines()):
            name = f"global-{r['build']}-part-{r['dispatch']}.bin"
            data = pinned(raw, pins, name)
            size = int(r["input_bytes"])
            if len(data) != size + int(r["output_bytes"]):
                raise ValueError("invalid recorded packet boundary")
            yield "backward", "second chance", int(r["window"]), int(r["dispatch"]), True, data[:size]
    with ZipFile(ROOT / "m4-current-labels.zip") as raw:
        pins = json.loads(raw.read("archive-sha256.json"))
        for r in json.loads(pinned(raw, pins, "summary.json"))["samples"]:
            window, part = r["ordinal"], r["part"]
            data = pinned(raw, pins, f"packet-{window}-{part}.bin")
            if len(data) != r["packet_bytes"] or sha256(data).hexdigest() != r["packet_sha256"]:
                raise ValueError("forward packet differs")
            yield "forward", r["phase"], window, part, r["holdout"], data


def study():
    previous = None
    configs = [(width, 0) for width in (16, 32, 64, 128)]
    configs += [(width, size) for width in (8, 16) for size in (8, 16)]
    for direction, phase, window, part, holdout, data in captures():
        if (direction, window) != previous:
            states = {config: ({}, {}, [], []) for config in configs}
            expected = 0 if direction == "forward" else 1
            previous = direction, window
        if part != expected:
            raise ValueError("unexpected capture order")
        expected += 1
        for width, group in configs:
            known, groups, leaves_read, groups_read = states[width, group]
            before = len(known) * width + len(groups) * group * 4
            if group:
                packet = nested_encode(data, width, group, known, groups)
                output = nested_decode(packet, width, group, leaves_read, groups_read)
                literal = struct.unpack_from("<I", packet, 12)[0] == 0
            else:
                packet = encode(data, width, known)
                output = decode(packet, leaves_read, width)
                literal = HEADER.unpack_from(packet)[1] == 0
            if output != data:
                raise ValueError("decoded input differs")
            after = len(known) * width + len(groups) * group * 4
            yield dict(direction=direction, phase=phase, window=window, part=part,
                       holdout=int(holdout), width=width, group=group, input_bytes=len(data),
                       literal=int(literal), new_block_bytes=after - before,
                       dictionary_bytes=after, wire_bytes=len(packet),
                       wire_sha256=sha256(packet).hexdigest())


if __name__ == "__main__":
    rows = iter(study())
    first = next(rows)
    writer = csv.DictWriter(sys.stdout, fieldnames=list(first), lineterminator="\n")
    writer.writeheader()
    writer.writerow(first)
    writer.writerows(rows)
