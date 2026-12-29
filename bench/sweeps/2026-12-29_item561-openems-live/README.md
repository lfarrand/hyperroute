# Item 561. Local openEMS qualification, 29 December 2026

The adapter ran each fixture twice on ub-2 with openEMS 0.37.0 and
CSXCAD 0.7.0. Each run used two grids and drove each port in turn.
The openEMS executable read XML files.
Separate Python processes wrote the XML and read the probes. No solver code
enters the router. The results apply to these two synthetic fixtures only.
The host was shared. Run times in the record are for the item 559 audit only.

## Fixtures and limits

The line has 12 mm between port centers. The 1 mm trace and the ground
plane are 35 micrometers thick. The 0.5 mm dielectric has Dk 4.1 and Df
0.012. The pad adds a 2 mm square with 0.3 mm corner radii at the center.
Both ports have 50 ohm references. The cutout is 16 mm by 6 mm with 2 mm
of air on each side. Copper is a perfect conductor. The dielectric uses a
constant conductivity calculated at 5 GHz.

The maximum pitches are 0.8 mm and 0.4 mm. The mesh also resolves the
launch pads, metal edges and dielectric interfaces. Each face has four
absorbing cells. The same grid, pulse and thread count apply to both
energy measurements for each drive. The Gaussian cutoff is 25 GHz.
The 64 positive frequency bins run from 156.25 MHz to 10 GHz.

The item 559 metric is the peak magnitude of the input impedance at
port 1 with port 2 matched. Its limit is 5 percent for the absolute
coarse to fine difference divided by the fine value. On both grids the
largest singular value of S must be at most 1.01. The maximum absolute
difference between S21 and S12 must be at most 0.01. The first frequency
must give nonnegative driving-point resistances. The energy ratio after
the pulse must be at most 0.00001 for each drive.

## Results

All four runs passed item 559. On both grids the model, script, excitation,
Touchstone, TDR and R/L files matched byte for byte between runs. The
manifests agreed after removal of run times. A separate NumPy calculation
checked each S matrix, Z matrix, equivalent inductance, return loss and
TDR profile. It reproduced the peak singular values within 1e-12.

| Fixture | Grid | Field sites | Peak input (ohm) | First TDR (ohm) | Lowest TDR (ohm) | First return loss (dB) | Lowest return loss (dB) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Line | Coarse | 55,242 | 49.155 | 47.164 | 46.988 | 37.26 | 21.29 |
| Line | Fine | 75,924 | 49.239 | 47.193 | 46.986 | 37.27 | 21.07 |
| Pad | Coarse | 62,370 | 79.129 | 50.974 | 38.019 | 35.51 | 12.51 |
| Pad | Fine | 84,240 | 76.653 | 50.646 | 38.282 | 35.64 | 12.83 |

The refinement differences were 0.171 percent for the line and 3.231 percent
for the pad. All four grids used a time step of 8.9034e-14 s and one solver
thread. The pulse ended at step 1288. The first measurement was at step
1792. The last was at step 10080 for the line and 10976 for the pad.

| Fixture | Grid | Maximum singular value | Maximum reciprocity error | Lowest first-bin resistance (ohm) | End-energy ratio |
| --- | --- | ---: | ---: | ---: | ---: |
| Line | Coarse | 0.999958 | 6.29e-8 | 190.45 | 5.62e-6 |
| Line | Fine | 0.999958 | 7.20e-8 | 190.72 | 5.89e-6 |
| Pad | Coarse | 0.999972 | 5.84e-8 | 173.02 | 2.50e-6 |
| Pad | Fine | 0.999971 | 7.22e-8 | 174.21 | 2.80e-6 |

The resistance column uses the diagonal of the open-circuit Z matrix.
The peak input column uses a matched load. The TDR columns refer to port 1.

The first TDR sample on each grid must be within 5 ohms of the analytical
line impedance. The same limit applies to the peak input magnitude of the
line. The first return loss must exceed 15 dB. The pad trace must dip below
49 ohms. These are the bounds in the fixture tests. The TDR trace uses
the real part of the first frequency bin at DC. Its time interval is
49.61 ps. It cannot resolve the two edges of the pad separately.

## Analytical comparison

For width to height ratio `u = 2`, the lossless thin-strip approximation gives
`epsilon_eff = (Dk + 1 + (Dk - 1)/sqrt(1 + 12/u))/2` and
`Z0 = 120*pi/(sqrt(epsilon_eff)*(u + 1.393 + 0.667*ln(u + 1.444)))`.
This gives 50.474 ohms and a delay of 70.88 ps. For the pad, estimate the
extra capacitance as `epsilon_0 * Dk * extra_area / height`. Subtract the
overlapping trace and the four rounded corners. The result is 0.140 pF.

The analytical rows in [results.json](results.json) use two lossless
half-lines with this shunt capacitance between them (zero for the plain
line). For each half-line, use `theta = pi*f*delay` and the ABCD matrix
`[[cos(theta), j*Z0*sin(theta)], [j*sin(theta)/Z0, cos(theta)]]`.
Insert `[[1, 0], [j*2*pi*f*C, 1]]` between the matrices and convert to
S with a 50 ohm reference.

At 10 GHz the thin-strip model gives 40.81 dB return loss for the line.
The fine grid gives 21.07 dB. For the pad the estimates are 12.95 dB
and 13.78 dB. The simple model omits the lumped launches, finite ground
plane, metal thickness, dielectric loss and fringing fields at the pad.
The comparison supports the impedance and return-loss bounds above.
It does not establish an accurate phase or reflection model for a board.

## Solver checks

The initial Mur boundary left residual field energy on the line. The
original adapter also forced a time step above the one that openEMS
calculated. The adapter now uses the solver step and a perfectly
matched layer four cells deep on each face. The default coarse pitch
changed from 0.4 mm to 0.8 mm. This permits a small test run with a
0.4 mm fine grid. Extra lines inside and outside the launch pads keep
the pad response stable when the maximum pitch changes.
The short reference run and the final run use the same pulse. They
measure the energy at fixed simulation steps. The ratio uses the two
post-pulse readings. The adapter adds 0.01 dB to cover rounding before
it tests the limit. With `--steps 1000`, the line stopped before the pulse
ended. The adapter returned `unresolved` with no valid energy endpoint.

An empty `PATH` gives `unavailable`. A cell cap of 75923 or an estimate
limit of 18 MiB rejects the fine line grid before any solve. The memory
budget covers 256 bytes per field site, including boundary sites. It does
not bound the total memory of Python or the solver process.

## Reproduce

Use the source tree for this change. The base commit is
`2aabd609fec1310cdcc5c96ef9829025c93110ea`. The host ran Ubuntu 26.04.1
on x86-64 with GCC 15.2 and CMake 4.2.3. Install the development packages
for Boost thread, serialization and program options, CGAL, FFTW3, HDF5,
TinyXML and VTK 9. Use a separate environment outside the checkout.

```sh
work=$(mktemp -d)
uv venv --python 3.12.14 "$work/env"
. "$work/env/bin/activate"
export OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1
uv pip install setuptools cython wheel numpy==2.6.0 scipy matplotlib h5py
git clone --branch v0.37.0 --depth 1 --recurse-submodules --shallow-submodules \
  https://github.com/thliebig/openEMS-Project.git "$work/project"
cmake -S "$work/project" -B "$work/build" -DBUILD_APPCSXCAD=OFF \
  -DCMAKE_INSTALL_PREFIX="$VIRTUAL_ENV"
cmake --build "$work/build" -j 5
export LD_LIBRARY_PATH="$VIRTUAL_ENV/lib"
export CSXCAD_NOSCM=1 OPENEMS_NOSCM=1
uv pip install --no-build-isolation "$work/project/CSXCAD/python"
uv pip install --no-build-isolation "$work/project/openEMS/python"
```

Run the following commands from the repository root in that environment.
The input byte order matters for the cutout digest.

```sh
export work
PYTHONPATH=tests/python python3 - <<'PY'
import json
import os
from pathlib import Path
from test_em3d_openems import fixture
for name in ("line", "pad"):
    target = Path(os.environ["work"]) / (name + ".json")
    target.write_bytes(json.dumps(fixture(name == "pad")).encode())
PY
for name in line pad; do
  for run in 1 2; do
    python3 tools/em3d_openems.py "$work/$name.json" "$work/$name-run$run" \
      --em-solver openems --tdr --threads 1
  done
done
```

The record contains all S samples in Touchstone order on both grids for each
fixture, both return losses and both TDR profiles. It stores the common
manifest once, with the executable basename and separate run times.
Each drive has two readings in dB below peak energy.
The file hashes include the saved excitation and the complete resistance,
reactance and equivalent inductance matrices in `rl.json`.

```sh
python3 - <<'PY'
import hashlib
import json
import os
from pathlib import Path
record = Path("bench/sweeps/2026-12-29_item561-openems-live/results.json")
for name, case in json.loads(record.read_bytes())["fixtures"].items():
    for run in (1, 2):
        folder = Path(os.environ["work"]) / f"{name}-run{run}"
        report = json.loads((folder / "run.json").read_bytes())
        report["executable"] = Path(report["executable"]).name
        for level in ("coarse", "fine"):
            del report[level]["runtime_s"]
        assert report == case["manifest"]
        for file, digest in case["identical_file_sha256"].items():
            assert hashlib.sha256((folder / file).read_bytes()).hexdigest() == digest, file
PY
```

Use the same build for the byte checks. Other builds can report different
revision strings or round floating-point values differently.
