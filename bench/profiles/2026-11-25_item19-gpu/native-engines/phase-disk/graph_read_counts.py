# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check distinct Metal graph reads against the original graph, keys and path evidence."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from entry_evidence import verify_graph


def counts(masks, popped, seeds):
    if not masks or any(m & ~31 for m in masks):
        raise ValueError("invalid graph-field mask")
    if {n for n, m in enumerate(masks) if m & 1} != popped:
        raise ValueError("source flags differ from accepted nodes")
    if any(n >= len(masks) or not masks[n] & 2 for n in seeds):
        raise ValueError("missing seed heuristic")
    if any(m & 16 and not m & 8 for m in masks):
        raise ValueError("via cost without a destination flag test")
    hist = Counter(masks)
    def using(bits):
        return sum(count for mask, count in hist.items() if mask & bits)
    # Source and destination flag tests use bits of the same stored uint32.
    words = sum(using(bits) for bits in (1 | 8, 2, 4, 16))
    return dict(cells=len(masks), any_field=using(31), source_flags=using(1),
                destination_flags=using(8), flag_words=using(1 | 8), heuristic=using(2),
                track_cost=using(4), via_cost=using(16), distinct_words=words,
                mask_histogram=dict(sorted(hist.items())))


def poison_unread(graph, first_cell, masks):
    """Poison unread floating fields and flip unused flag bits in the frozen input."""
    result = bytearray(graph)
    for i, mask in enumerate(masks):
        offset = first_cell + 16 * i
        flags, = struct.unpack_from("<I", graph, offset)
        if not mask & 1:
            # A destination-only read tests just the passability bit.
            keep = 512 if mask & 8 else 0
            struct.pack_into("<I", result, offset, flags ^ (0xffffffff ^ keep))
        for field, bit in enumerate((2, 4, 16), 1):
            if not mask & bit:
                struct.pack_into("<I", result, offset + field * 4, 0x7fc00000)
    return result


def check(original, output, poison_dir=None):
    result = []
    with ZipFile(original) as archive:
        for spec in json.loads(archive.read("checked.json")):
            ordinal = spec["ordinal"]
            stem = f"w-{ordinal}"
            graph = archive.read(stem + ".bin")
            trace = (output / f"{ordinal}.trace").read_bytes()
            if trace != archive.read(stem + ".trace"):
                raise ValueError("ordered device stream changed")
            if (output / f"{ordinal}.log").read_bytes() != archive.read(stem + ".metal.log"):
                raise ValueError("device, touched nodes, packed selections or path checks changed")
            lines = trace.decode().splitlines()
            verified = verify_graph(ordinal, graph, lines)
            if verified != spec:
                raise ValueError("graph, ordered board keys or path metadata differs")
            offset = 4 * (9 + 72 + 8 * 4 + 1)
            seeds = {n for n, _ in struct.iter_unpack("<II", graph[offset:offset + 8 * spec["seeds"]])}
            popped = {int(line.split()[1]) & 0xffffffff for line in lines[1:-1]}
            raw = (output / f"{ordinal}.trace.reads").read_bytes()
            masks = struct.unpack(f'<{spec["cells"]}I', raw)
            if poison_dir is not None:
                altered = poison_unread(graph, offset + 8 * spec["seeds"], masks)
                with (poison_dir / (stem + ".bin")).open("xb") as f:
                    f.write(altered)
            result.append(dict(ordinal=ordinal, graph_sha256=hashlib.sha256(graph).hexdigest(),
                               mask_sha256=hashlib.sha256(raw).hexdigest(), **counts(masks, popped, seeds)))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("original", type=Path)
    parser.add_argument("output_directory", type=Path)
    parser.add_argument("--poison-dir", type=Path, help="write new perturbed graphs for a separate replay")
    args = parser.parse_args()
    print(json.dumps(check(args.original, args.output_directory, args.poison_dir), indent=2))
