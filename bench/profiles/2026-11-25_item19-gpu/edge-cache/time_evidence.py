# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join saved edge events to GPU certificates and check stratified CPU miss timings."""
import argparse
import csv
import gzip
import json
from pathlib import Path
import struct


def make_oracle(trace, certificates):
    magic, width, height, layers = struct.unpack_from("<4I", trace)
    if magic != 0x31444548:
        raise ValueError("unrecognized edge capture")
    start = 16 + (width * height * layers + 7) // 8
    rows = memoryview(trace)[start:]
    if not len(certificates) or len(rows) != len(certificates) * 3 or len(certificates) % 4:
        raise ValueError("incomplete certificate stream")
    out = bytearray(4 * len(certificates))
    for i, ((node, flags, owner), (value,)) in enumerate(zip(struct.iter_unpack("<IIi", rows), struct.iter_unpack("<i", certificates))):
        if node >= width * height * layers or flags >= 16 or value not in (owner, -(1 << 31)):
            raise ValueError("edge oracle mismatch")
        struct.pack_into("<IIii", out, i * 16, node, flags, owner, value)
    return out


def offset(block, seed, size):
    h = (block + seed * 0x9e3779b9) & 0xffffffff
    h = ((h ^ (h >> 16)) * 0x85ebca6b) & 0xffffffff
    h = ((h ^ (h >> 13)) * 0xc2b2ae35) & 0xffffffff
    return (h ^ (h >> 16)) % size


def summarize(oracle, path, seed):
    if not oracle or len(oracle) % 16:
        raise ValueError("invalid oracle")
    total = len(oracle) // 16
    categories = {name: dict(samples=0, query_ns=0, empty_ns=0) for name in ("certified", "ambiguous")}
    with path.open(newline="") as f:
        rows = csv.DictReader(f, delimiter="\t")
        for base in range(0, total, 32):
            size = min(32, total - base)
            ordinal = base + offset(base // 32, seed, size)
            row = next(rows, None)
            if row is None:
                raise ValueError("missing sample")
            index, weight, cert, query, empty = (int(row[k]) for k in ("ordinal", "block_size", "certified", "query_ns", "empty_ns"))
            value, = struct.unpack_from("<i", oracle, ordinal * 16 + 12)
            if (index, weight, cert) != (ordinal, size, int(value != -(1 << 31))) or min(query, empty) < 0:
                raise ValueError("invalid sample or oracle")
            cat = categories["certified" if cert else "ambiguous"]
            cat["samples"] += 1
            cat["query_ns"] += weight * query
            cat["empty_ns"] += weight * empty
        if next(rows, None) is not None:
            raise ValueError("extra samples")
    return dict(round=seed, misses=total, weighted=categories)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="action", required=True)
    a = sub.add_parser("join")
    for name in ("trace_gz", "certificates", "oracle"):
        a.add_argument(name, type=Path)
    a = sub.add_parser("check")
    for name in ("oracle", "samples", "output"):
        a.add_argument(name, type=Path)
    a.add_argument("round", type=int)
    args = p.parse_args()
    if args.action == "join":
        raw = gzip.decompress(args.trace_gz.read_bytes())
        args.oracle.write_bytes(make_oracle(raw, args.certificates.read_bytes()))
    else:
        result = summarize(args.oracle.read_bytes(), args.samples, args.round)
        args.output.write_text(json.dumps(result, indent=2) + "\n")
