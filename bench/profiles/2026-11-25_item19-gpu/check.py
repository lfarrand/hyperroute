# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check GPU fields against the lookups emitted by reference.cpp."""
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
        raise RuntimeError(f"Hardware GPU required for this capture: {adapter}")
    shader = Path(__file__).with_name("field.wgsl").read_text()
    lines = iter(subprocess.check_output([reference], text=True).splitlines())
    windows = cells = unreachable = cap_differences = cap_windows = 0
    short_budget_differences = 0
    for header in lines:
        dims = np.array(header.split(), dtype=np.uint32)
        nx, ny, layers, _ = map(int, dims)
        size = nx * ny * layers
        if not 1 <= size <= 256:
            raise ValueError(f"Window exceeds shader capacity: {header}")
        rows = np.array([next(lines).split() for _ in range(size)], dtype=np.uint32)
        sites = rows[:, :4].copy()
        raw = compute_with_buffers({0: dims, 1: sites}, {2: (size, "I")}, shader, n=1)[2]
        distances = np.frombuffer(raw, dtype=np.float32)
        # Apply the production lookup slack on the host in two binary32 operations.
        values = np.maximum(np.float32(0), distances * np.float32(1 - 1e-4) - np.float32(1e-2))
        observed = values.view(np.uint32)
        np.testing.assert_array_equal(observed, rows[:, 4], err_msg=f"window {windows}: {header}")
        differences = np.count_nonzero(observed != rows[:, 5])
        short_budget_differences += int(np.count_nonzero(observed != rows[:, 6]))
        cap_differences += int(differences)
        cap_windows += int(differences > 0)
        unreachable += int(np.count_nonzero(np.isinf(distances)))
        windows += 1
        cells += size
    if windows != 40 or not short_budget_differences or not 0 < unreachable < cells:
        raise ValueError("Incomplete corpus or missing unreachable/capped control")
    print(json.dumps(dict(device=adapter["device"], backend=adapter["backend_type"],
                          windows=windows, lookup_words=cells, unreachable=unreachable,
                          full_mismatches=0, capped_mismatches=cap_differences,
                          windows_with_capped_mismatches=cap_windows,
                          three_expansion_mismatches=short_budget_differences), indent=2))


if __name__ == "__main__":
    main(sys.argv[1])
