# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the autonomous indexed search against every live pop in the pinned radix trace."""
import argparse
from collections import Counter
import hashlib
import heapq
import json
from pathlib import Path
import struct
import subprocess
import tempfile


def reference(operations, width, height, layers):
    heap, expanded, accepted, writes = [], set(), [], []
    stats = Counter()
    peak = 0
    pop_bit = 1 << 63
    for key, in struct.iter_unpack("<Q", operations):
        node = key & 0xffffffff
        if node >= width * height * layers:
            raise ValueError("node outside capture")
        if not key & pop_bit:
            heapq.heappush(heap, key | pop_bit)
            peak = max(peak, len(heap))
            expanded.discard(node)
            writes.append(node)
            stats["offers"] += 1
            continue
        if not heap or heapq.heappop(heap) != key:
            raise ValueError("radix trace diverged from the reference minimum")
        # The first group of offers seeds the window. Subsequent groups are
        # successful offers made by the single preceding accepted expansion.
        if accepted and writes:
            stats["groups_with_writes"] += 1
            stats["neighbour_offers"] += len(writes)
            stats["max_group"] = max(stats["max_group"], len(writes))
            if len(set(writes)) != len(writes):
                raise ValueError("one expansion writes the same node twice")
            for layout, layer_step in (("linear", 0), ("stride11", 11), ("geometric", 8)):
                lanes = Counter((n if layout == "linear" else
                                 n % width + 5 * ((n // width) % height) + layer_step * (n // (width * height))) % 32
                                for n in writes)
                stats[layout + "_conflicts"] += int(max(lanes.values()) > 1)
                stats[layout + "_steps"] += max(lanes.values())
        writes.clear()
        if node in expanded:
            stats["stale"] += 1
        else:
            accepted.append(key)
            expanded.add(node)
    if writes:
        raise ValueError("unfinished offer group")
    return accepted, dict(stats, radix_peak=peak)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", choices=("first_pass", "congested"))
    for name in ("router", "captures", "queue_trace", "output"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--device-trace", type=Path, help="also verify the native GPU's complete pop stream")
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    inputs = json.loads((here.parent / "pc-refill-replay.json").read_text())["inputs"][args.suite]
    oracle = json.loads((here / f"stale-{args.suite}.json").read_text())
    data = args.queue_trace.read_bytes()
    if data[:4] != b"HRQ1" or hashlib.sha256(data).hexdigest() != oracle["trace"]:
        raise ValueError("queue trace does not match the hardware replay")
    gold = {r["file"]: r for r in oracle["windows"]}
    files = sorted(inputs)
    if set(files) != gold.keys():
        raise ValueError("missing archived queue window")
    shapes = []
    for name in files:
        payload = (args.captures / name).read_bytes()
        if hashlib.sha256(payload).hexdigest() != inputs[name]:
            raise ValueError(f"capture changed: {name}")
        shapes.append(struct.unpack_from("<3I", payload, 4))
    device = iter(args.device_trace.read_text().splitlines()) if args.device_trace else None
    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        trace = Path(tmp) / "indexed.txt"
        subprocess.run([args.router.resolve(), trace, *(args.captures / f for f in files)],
                       input="run\n", text=True, stdout=subprocess.DEVNULL, check=True)
        with trace.open() as actual:
            start = 4
            for name, shape in zip(files, shapes):
                count, = struct.unpack_from("<I", data, start)
                end = start + 4 + 8 * count
                expected, stat = reference(memoryview(data)[start + 4:end], *shape)
                start = end
                if actual.readline() != "window\n":
                    raise ValueError(f"{name}: missing indexed window")
                if device is not None and next(device, None) != "window":
                    raise ValueError(f"{name}: missing GPU window")
                for i, key in enumerate(expected):
                    if actual.readline() != f"pop {key}\n":
                        raise ValueError(f"{name}: indexed pop {i} differs from the accepted radix key")
                    if device is not None and next(device, None) != f"pop {key}":
                        raise ValueError(f"{name}: GPU pop {i} differs from the accepted radix key")
                if device is not None and next(device, None) != "end":
                    raise ValueError(f"{name}: GPU stopped at a different pop")
                tag, *fields = actual.readline().split()
                if tag != "end" or len(fields) != 5:
                    raise ValueError(f"{name}: indexed search did not stop at the same pop")
                offers, decreases, retained, peak, per_lane = map(int, fields)
                if (offers != stat["offers"] or len(expected) != gold[name]["accepted"]
                        or stat.get("stale", 0) != gold[name]["stale"]):
                    raise ValueError(f"{name}: queue counts differ")
                rows.append(dict(file=name, capture=inputs[name], accepted=len(expected), **stat,
                                 decreased=decreases, retained=retained, indexed_peak=peak, lane_peak=per_lane))
            if start != len(data) or actual.read(1) or (device is not None and next(device, None) is not None):
                raise ValueError("surplus queue window")
    with args.output.open("x") as dst:
        record = dict(trace=oracle["trace"], windows=rows)
        if args.device_trace:
            record["device_trace_sha256"] = hashlib.sha256(args.device_trace.read_bytes()).hexdigest()
        json.dump(record, dst, separators=(",", ":"))
        dst.write("\n")


if __name__ == "__main__":
    main()
