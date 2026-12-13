# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count nonempty lane heaps at each verified accepted pop of the frozen search."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

HIGH = 1 << 63
LOW = (1 << 32) - 1


def analyze(operations, width, height, layers, pops):
    pending = {}
    lane_sizes = [0] * 32
    active = accepted = decreases = 0
    histogram = [0] * 33
    for word, in struct.iter_unpack("<Q", operations):
        node = word & LOW
        if node >= width * height * layers:
            raise ValueError("invalid node")
        lane = (node % width + 5 * ((node // width) % height) + 8 * (node // (width * height))) % 32
        if not word & HIGH:
            key = word | HIGH
            if node not in pending:
                active += lane_sizes[lane] == 0
                lane_sizes[lane] += 1
                pending[node] = key
            elif key < pending[node]:
                decreases += 1
                pending[node] = key
        elif node in pending:
            if pending.pop(node) != word or next(pops, None) != f"pop {word}":
                raise ValueError("indexed key differs from the accepted GPU pop")
            histogram[active] += 1
            accepted += 1
            lane_sizes[lane] -= 1
            active -= lane_sizes[lane] == 0
    if next(pops, None) != "end":
        raise ValueError("incomplete window")
    return dict(accepted=accepted, decreases=decreases, nonempty_lanes_at_pop=histogram,
                selection_root_reads=sum(i * n for i, n in enumerate(histogram)))


def run(captures, queue_file, device_trace, manifest, oracle):
    trace = queue_file.read_bytes()
    if trace[:4] != b"HRQ1" or hashlib.sha256(trace).hexdigest() != oracle["trace"]:
        raise ValueError("unexpected queue capture")
    if hashlib.sha256(device_trace.read_bytes()).hexdigest() != oracle["device_trace_sha256"]:
        raise ValueError("unexpected device trace")
    pops = iter(device_trace.read_text().splitlines())
    pos = 4
    rows = []
    if sorted(manifest) != [r["file"] for r in oracle["windows"]]:
        raise ValueError("capture manifest differs from oracle")
    for ref in oracle["windows"]:
        name = ref["file"]
        payload = (captures / name).read_bytes()
        if hashlib.sha256(payload).hexdigest() != manifest[name] or next(pops, None) != "window":
            raise ValueError(f"wrong capture or device window: {name}")
        shape = struct.unpack_from("<3I", payload, 4)
        count, = struct.unpack_from("<I", trace, pos)
        end = pos + 4 + count * 8
        if end > len(trace):
            raise ValueError("truncated queue")
        row = analyze(memoryview(trace)[pos + 4:end], *shape, pops)
        if row["accepted"] != ref["accepted"] or row["decreases"] != ref["decreased"]:
            raise ValueError(f"indexed queue counts differ for {name}")
        rows.append(dict(file=name, **row))
        pos = end
    if pos != len(trace) or next(pops, None) is not None:
        raise ValueError("unexpected trailing operations")
    return rows


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("suite", choices=("first_pass", "congested"))
    for name in ("captures", "queue", "device_trace", "manifest", "oracle", "out"):
        p.add_argument(name, type=Path)
    a = p.parse_args()
    rows = run(a.captures, a.queue, a.device_trace, json.loads(a.manifest.read_bytes())["inputs"][a.suite],
               json.loads(a.oracle.read_bytes()))
    a.out.write_text(json.dumps(rows, indent=2) + "\n")
