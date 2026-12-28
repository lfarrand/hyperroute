# SPDX-License-Identifier: AGPL-3.0-or-later
"""Independent cross-check for the two ladders, with no SPICE time integrator."""
from pathlib import Path
import numpy as np
from scipy.linalg import eigvals, expm

for path in [Path("../../../tests/fixtures/pdn_cavity/near.cir"), Path("default.inc")]:
    parts = {k: (a, b, float(v)) for k, a, b, v in
             (x.split() for x in path.read_text().splitlines() if x[0] in "RLC")}
    # State variables are capacitor voltage changes, inductor currents,
    # load current and its slope. The regulator voltage is constant.
    caps = {a: v for k, (a, _, v) in parts.items() if k.startswith("C")}
    nodes = list(caps)
    coils = [k for k in parts if k.startswith("L")]
    n = len(caps)+len(coils)
    m = np.zeros((n+2, n+2))
    for j, k in enumerate(coils, len(caps)):
        a, b, inductance = parts[k]
        u, w, resistance = parts["R"+k[1:]]
        assert w == a
        m[j, j] = -resistance/inductance
        for node, sign in [(u, 1), (b, -1)]:
            if node != "lsrc":
                i = nodes.index(node)
                m[i, j] = -sign/caps[node]
                m[j, i] = sign/inductance
    load = nodes.index("p1")
    m[load, -2] = -1/caps["p1"]
    m[-2, -1] = 1
    print(path.name, "highest mode GHz", max(abs(eigvals(m).imag))/2/np.pi*1e-9)
    for per_ns in (1000, 2000, 4000):
        step = expm(m*(1e-9/per_ns))
        x = np.zeros(n+2)
        low = high = 0
        for duration, slope in [(10, 2e8), (50, 0), (10, -2e8), (300, 0), (80, 0), (220, 0)]:
            x[-1] = slope
            v = np.empty(duration*per_ns)
            for i in range(len(v)):
                x = step @ x
                v[i] = x[load]
            low, high = min(low, v.min()), max(high, v.max())
            if duration >= 80:
                print(per_ns, "samples/ns, segment ns", duration, "droop", -low, "overshoot", high,
                      "outside", np.count_nonzero(abs(v) > .165))
