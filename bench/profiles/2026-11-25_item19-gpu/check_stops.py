# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare GPU lookup bits, every settled key and the first unexpanded key to the CPU."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

import numpy as np
from wgpu.utils import get_default_device
from wgpu.utils.compute import compute_with_buffers


def main(reference):
    adapter = get_default_device().adapter.info
    if adapter["adapter_type"] not in ("IntegratedGPU", "DiscreteGPU"):
        raise RuntimeError(f"Hardware GPU required: {adapter}")
    shader = Path(__file__).with_name("stopped.wgsl").read_text()
    stream = subprocess.check_output([reference, "--stops"], text=True)
    lines = iter(stream.splitlines())
    cases = [("production", 250000, 1, 5), ("three_expansions", 3, 0, 6)]
    stats = {name: dict(lookups=0, settlements=0, stopped=0, exhausted=0, inactive=0)
             for name, *_ in cases}
    windows = 0
    for header in lines:
        nx, ny, layers, via_only = map(int, header.split())
        count = nx * ny * layers
        if not 1 <= count <= 256:
            raise ValueError(f"Window exceeds shader capacity: {header}")
        rows = np.array([next(lines).split() for _ in range(count)], dtype=np.uint32)
        sites = rows[:, :4].copy()
        sites[:, 3] |= rows[:, 7] << 1
        sources = np.flatnonzero(rows[:, 7])
        xs, ys = sources % nx, (sources // nx) % ny
        for name, budget, cap_on_source, column in cases:
            expected = np.array(next(lines).split(), dtype=np.uint32)
            expanded, active, exhausted, stop_node, stop_f = map(int, expected)
            keys = np.array([next(lines).split() for _ in range(expanded)], dtype=np.uint32)
            params = np.array([nx, ny, layers, via_only, xs.min(), ys.min(), xs.max(), ys.max(),
                               budget, cap_on_source], dtype=np.uint32)
            # Allocate the diagnostic stream independently of the CPU's stopping point.
            output = compute_with_buffers({0: params, 1: sites}, {2: (count, "I"), 3: (5 + 2*4096, "I")},
                                          shader, n=1)
            trace = np.frombuffer(output[3], dtype=np.uint32)
            label = f"window {windows}, {name}"
            np.testing.assert_array_equal(trace[:5], expected, err_msg=label + " stop")
            np.testing.assert_array_equal(trace[5:5 + 2*expanded], keys.ravel(), err_msg=label + " settlements")
            np.testing.assert_array_equal(output[2], rows[:, column], err_msg=label + " lookups")
            if windows == 40 and name == "production":
                # With source == goal, f == 16 at x == 8. The CPU stops on equality.
                assert stop_node == 8 and stop_f == 0x41800000
            stat = stats[name]
            stat["lookups"] += count
            stat["settlements"] += expanded
            stat["stopped"] += 1 - exhausted
            stat["exhausted"] += exhausted
            stat["inactive"] += 1 - active
        windows += 1
    if windows != 44 or not all(s["stopped"] and s["exhausted"] for s in stats.values()):
        raise ValueError("Missing window or termination control")
    print(json.dumps(dict(device=adapter["device"], backend=adapter["backend_type"], windows=windows,
                          reference_sha256=hashlib.sha256(stream.encode()).hexdigest(), policies=stats), indent=2))


if __name__ == "__main__":
    main(sys.argv[1])
