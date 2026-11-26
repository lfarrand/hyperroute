# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check every modified device node against independent frozen CPU queue offers."""
import argparse
import hashlib
import json
from pathlib import Path
import struct


def offered_bits(operations, cells):
    bits = bytearray((cells + 7) // 8)
    for key, in struct.iter_unpack("<Q", operations):
        node = key & 0xffffffff
        if node >= cells:
            raise ValueError("queue node outside window")
        if key < (1 << 63):  # Capture format uses a set high bit for pops.
            bits[node // 8] |= 1 << (node % 8)
    return bits


def verify(folder, queue, oracle, log, trace):
    data = memoryview(queue.read_bytes())
    if data[:4] != b"HRQ1" or hashlib.sha256(data).hexdigest() != oracle["trace"]:
        raise ValueError("source queue changed")
    if hashlib.sha256(trace.read_bytes()).hexdigest() != oracle["device_trace_sha256"]:
        raise ValueError("accepted device key stream changed")
    lines = log.read_text().splitlines()
    expected = oracle["windows"]
    if lines[-1:] != [f"{len(expected)} complete windows on Apple M4 Pro"] or len(lines) != 2 * len(expected) + 1:
        raise ValueError("incomplete Metal audit")
    offset = 4
    rows = []
    for i, ref in enumerate(expected):
        if lines[i].split()[:3] != ["band", str(i), str(ref["accepted"])]:
            raise ValueError("unordered or missing expansion count")
        payload = (folder / ref["file"]).read_bytes()
        if hashlib.sha256(payload).hexdigest() != ref["capture"]:
            raise ValueError("window input changed")
        width, height, layers = struct.unpack_from("<3I", payload, 4)
        cells = width * height * layers
        n, = struct.unpack_from("<I", data, offset)
        offset += 4
        end = offset + 8 * n
        if end > len(data):
            raise ValueError("truncated queue events")
        bits = offered_bits(data[offset:end], cells)
        tag, index, observed = lines[len(expected) + i].split()
        if tag != "touched" or int(index) != i or bytes.fromhex(observed) != bits:
            raise ValueError(f"changed node set differs for {ref['file']}")
        # One 64-bit word holds 64 row-chunk positions for one lane.
        words_per_lane = (((width + 31) // 32) * height * layers + 63) // 64
        rows.append(dict(file=ref["file"], cells=cells, initialized=sum(v.bit_count() for v in bits),
                         bitmap_bytes=32 * 8 * words_per_lane, accepted=ref["accepted"]))
        offset = end
    if offset != len(data):
        raise ValueError("trailing queue events")
    return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("folder", "queue", "oracle", "log", "trace", "output"):
        parser.add_argument(name, type=Path)
    a = parser.parse_args()
    rows = verify(a.folder, a.queue, json.loads(a.oracle.read_bytes()), a.log, a.trace)
    a.output.write_text(json.dumps(rows, indent=2) + "\n")
