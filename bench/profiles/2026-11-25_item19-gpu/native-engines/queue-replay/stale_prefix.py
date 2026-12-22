# SPDX-License-Identifier: AGPL-3.0-or-later
"""Measure exact queue pop groups ending at the first live entry in a saved HRQ1 trace."""
import argparse
from collections import Counter
import hashlib
import heapq
import json
from pathlib import Path
import struct


def inspect(operations, expected, fingerprint):
    heap = []
    expanded = set()
    spans = Counter()
    stale = pending = pops = accepted = 0
    observed = 2166136261
    high = 1 << 63
    for key, in struct.iter_unpack("<Q", operations):
        node = key & 0xffffffff
        if not key & high:
            if pending:
                raise ValueError("push interrupts stale prefix in frozen search replay")
            heapq.heappush(heap, key | high)
            expanded.discard(node)  # A successful improvement reopens its destination.
            continue
        if not heap or heapq.heappop(heap) != key:
            raise ValueError("recorded pop is not the smallest remaining key")
        pops += 1
        pending += 1
        if node in expanded:
            stale += 1
            continue
        expanded.add(node)
        accepted += 1
        spans[pending] += 1
        pending = 0
        observed = (((observed ^ node) * 16777619 ^ ((key ^ high) >> 32)) * 16777619) & 0xffffffff
    if accepted != expected or observed != fingerprint:
        raise ValueError("live pop sequence differs from the captured CPU fingerprint")
    # A terminal stale-only suffix can drain the open list on an exhausted window.
    return dict(pops=pops, stale=stale, accepted=accepted, fingerprint=observed,
                group_sizes=dict(sorted(spans.items())), trailing_stale=pending)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", choices=("first_pass", "congested"))
    parser.add_argument("trace", type=Path)
    parser.add_argument("captures", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    header = json.loads((here / f"rx9070xt-{args.suite}.jsonl").read_text().splitlines()[0])
    inputs = json.loads((here.parent / "pc-refill-replay.json").read_text())["inputs"][args.suite]
    data = args.trace.read_bytes()
    if data[:4] != b"HRQ1" or hashlib.sha256(data).hexdigest() != header["trace"]:
        raise ValueError("unrecognized queue trace")
    rows = []
    start = 4
    for name in sorted(inputs):
        payload = (args.captures / name).read_bytes()
        if hashlib.sha256(payload).hexdigest() != inputs[name]:
            raise ValueError(f"{name}: unrecognized capture")
        magic, width, height, layers = struct.unpack_from("<4I", payload)
        words = {0x46574431: 2, 0x46574432: 4}[magic]
        seed_count_at = 81 + 8 * layers
        seeds, = struct.unpack_from("<I", payload, seed_count_at * 4)
        end = seed_count_at + 1 + seeds * (words // 2) + width * height * layers * words
        expected, fingerprint = struct.unpack_from("<2I", payload, end * 4)
        count, = struct.unpack_from("<I", data, start)
        start += 4
        length = count * 8
        rows.append(dict(file=name, **inspect(memoryview(data)[start:start+length], expected, fingerprint)))
        start += length
    if (start != len(data) or len(rows) != header["windows"]
            or sum(r["pops"] for r in rows) != header["pops"]):
        raise ValueError("queue trace totals differ from hardware reference")
    with args.output.open("x") as out:
        json.dump(dict(trace=header["trace"], windows=rows), out, separators=(",", ":"))
        out.write("\n")


if __name__ == "__main__":
    main()
