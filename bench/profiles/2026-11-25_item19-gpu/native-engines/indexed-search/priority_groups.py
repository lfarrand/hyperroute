# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count ready equal-priority nodes and the unchanged prefix consumed in live order."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct


def groups(operations, keys, cells):
    high = 1 << 63
    pending = {}
    buckets = defaultdict(set)
    eligible = set()
    widths = Counter()
    prefix = Counter()
    wide_prefix = Counter()
    taken = length = initial_width = 0
    for word, in struct.iter_unpack("<Q", operations):
        node = word & 0xffffffff
        if node >= cells:
            raise ValueError("node outside capture")
        key = word | high
        priority = key >> 32
        if not word & high:
            # A new offer can change the parent or g even if the packed key stays the same.
            eligible.discard(node)
            old = pending.get(node)
            if old is None or key < old:
                if old is not None:
                    buckets[old >> 32].remove(node)
                buckets[priority].add(node)
                pending[node] = key
            continue
        if node not in pending:
            continue  # stale radix entry
        if pending[node] != key or next(keys, None) != f"pop {key}":
            raise ValueError("accepted key changed")
        if node not in eligible:
            if length:
                prefix[length] += 1
                if initial_width >= 32:
                    wide_prefix[length] += 1
            eligible = buckets[priority].copy()
            initial_width = len(eligible)
            widths[initial_width] += 1
            length = 0
        eligible.remove(node)
        buckets[priority].remove(node)
        del pending[node]
        length += 1
        taken += 1
    if length:
        prefix[length] += 1
        if initial_width >= 32:
            wide_prefix[length] += 1
    if next(keys, None) != "end":
        raise ValueError("unconsumed device keys")
    return dict(accepted=taken, ready=dict(sorted(widths.items())), prefix=dict(sorted(prefix.items())),
                prefix_when_32_ready=dict(sorted(wide_prefix.items())))


def run(queue, device, oracle, captures):
    raw = memoryview(queue.read_bytes())
    if raw[:4] != b"HRQ1" or hashlib.sha256(raw).hexdigest() != oracle["trace"]:
        raise ValueError("queue pin differs")
    if hashlib.sha256(device.read_bytes()).hexdigest() != oracle["device_trace_sha256"]:
        raise ValueError("device trace pin differs")
    keys = iter(device.read_text().splitlines())
    start = 4
    out = []
    for row in oracle["windows"]:
        payload = (captures / row["file"]).read_bytes()
        if hashlib.sha256(payload).hexdigest() != row["capture"] or next(keys, None) != "window":
            raise ValueError("changed capture or window order")
        w, h, layers = struct.unpack_from("<3I", payload, 4)
        count, = struct.unpack_from("<I", raw, start)
        end = start + 4 + count * 8
        if end > len(raw):
            raise ValueError("incomplete queue")
        result = groups(raw[start + 4:end], keys, w * h * layers)
        if result["accepted"] != row["accepted"]:
            raise ValueError("accepted count differs")
        out.append(dict(file=row["file"], **result))
        start = end
    if start != len(raw) or next(keys, None) is not None:
        raise ValueError("extra events")
    return dict(queue_sha256=oracle["trace"], device_trace_sha256=oracle["device_trace_sha256"], windows=out)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("queue", "device", "oracle", "captures", "output"):
        parser.add_argument(name, type=Path)
    a = parser.parse_args()
    evidence = run(a.queue, a.device, json.loads(a.oracle.read_bytes()), a.captures)
    a.output.write_text(json.dumps(evidence, separators=(",", ":")) + "\n")
