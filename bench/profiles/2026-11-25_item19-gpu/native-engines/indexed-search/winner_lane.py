# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check an online winning-lane prediction against the exact roots after all offers."""
import argparse
import hashlib
import heapq
import json
from pathlib import Path
import struct

from root_traffic import HIGH, LOW


def analyze(operations, shape, trace):
    width, height, layers = shape
    heaps = [[] for _ in range(32)]
    pending = {}
    previous = stride = None
    streak = accepted = decreases = 0
    # Index k counts proposals after at least k consecutive identical observed lane strides.
    attempts = [0] * 5
    correct = [0] * 5
    for word, in struct.iter_unpack("<Q", operations):
        node = word & LOW
        if node >= width * height * layers:
            raise ValueError("invalid node")
        row, x = divmod(node, width)
        layer, y = divmod(row, height)
        lane = (x + 5 * y + 8 * layer) % 32
        key = word | HIGH
        if not word & HIGH:
            old = pending.get(node)
            if old is None or key < old:
                decreases += old is not None
                pending[node] = key
                heapq.heappush(heaps[lane], key)
            continue
        if node not in pending:
            continue
        roots = []
        for heap in heaps:
            while heap and pending.get(heap[0] & LOW) != heap[0]:
                heapq.heappop(heap)
            roots.append(heap[0] if heap else 1 << 64)
        if min(roots) != key or pending[node] != key or next(trace, None) != f"pop {key}":
            raise ValueError("replayed roots differ from the exact accepted key")
        if previous is not None:
            # Threshold zero predicts a repeat of the preceding lane.
            attempts[0] += 1
            correct[0] += roots[previous] == key
            if stride is not None:
                guess = (previous + stride) % 32
                # A device would broadcast this root and vote on whether another root is smaller.
                certified = all(root >= roots[guess] for root in roots)
                if certified != (guess == lane):
                    raise ValueError("lane certificate differs from exact winner")
                for k in range(1, min(streak, 4) + 1):
                    attempts[k] += 1
                    correct[k] += certified
            observed = (lane - previous) % 32
            streak = streak + 1 if stride == observed else 1
            stride = observed
        previous = lane
        accepted += 1
        del pending[node]
    if next(trace, None) != "end":
        raise ValueError("incomplete device key stream")
    return dict(accepted=accepted, decreases=decreases, attempts=attempts, certified=correct)


def run(queue, device, oracle, captures):
    raw = queue.read_bytes()
    if raw[:4] != b"HRQ1" or hashlib.sha256(raw).hexdigest() != oracle["trace"]:
        raise ValueError("queue capture differs")
    trace = device.read_bytes()
    if hashlib.sha256(trace).hexdigest() != oracle["device_trace_sha256"]:
        raise ValueError("device trace differs")
    keys = iter(trace.decode("ascii").splitlines())
    offset = 4
    windows = []
    for ref in oracle["windows"]:
        shape_bytes = (captures / ref["file"]).read_bytes()
        if hashlib.sha256(shape_bytes).hexdigest() != ref["capture"] or next(keys, None) != "window":
            raise ValueError("window input or order differs")
        size, = struct.unpack_from("<I", raw, offset)
        end = offset + 4 + 8 * size
        if end > len(raw):
            raise ValueError("truncated queue capture")
        r = analyze(memoryview(raw)[offset + 4:end], struct.unpack_from("<3I", shape_bytes, 4), keys)
        if r["accepted"] != ref["accepted"] or r["decreases"] != ref["decreased"]:
            raise ValueError("wrong accepted pop or decrease count")
        windows.append(dict(file=ref["file"], capture=ref["capture"], **r))
        offset = end
    if offset != len(raw) or next(keys, None) is not None:
        raise ValueError("trailing operations or keys")
    return dict(queue=oracle["trace"], device=oracle["device_trace_sha256"], windows=windows)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("queue", "device", "oracle", "captures", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    result = run(args.queue, args.device, json.loads(args.oracle.read_bytes()), args.captures)
    args.output.write_text(json.dumps(result, separators=(",", ":")) + "\n")
