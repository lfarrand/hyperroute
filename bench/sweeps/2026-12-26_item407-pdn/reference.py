# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Independent 2D FDTD reference for the perforated parallel-plate cavity."""
import meep as mp

# Hz at a PEC wall has the same Neumann boundary condition as Ez at
# a magnetic wall. One Meep length unit is 15 mm. The center aperture
# and the perimeter are both perfect reflectors.
print(mp.__version__)
mp.verbosity(0)
for resolution in (12, 24):
    point = mp.Vector3(-3.23, -1.72)
    band = (0.05, 0.072)
    sim = mp.Simulation(
        cell_size=mp.Vector3(8, 5),
        resolution=resolution,
        default_material=mp.Medium(epsilon=4),
        geometry=[mp.Block(size=mp.Vector3(2, 2, mp.inf), center=mp.Vector3(), material=mp.metal)],
        sources=[mp.Source(mp.GaussianSource(band[0], fwidth=band[1]), component=mp.Hz, center=point)])
    probe = mp.Harminv(mp.Hz, point, *band)
    sim.run(mp.after_sources(probe), until_after_sources=800)
    print("resolution", resolution)
    for m in probe.modes:
        print(m.freq, m.freq*299792458/0.015, m.Q, m.err, abs(m.amp))
    sim.reset_meep()
