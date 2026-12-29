# Item 560. Live Palace qualification on 29 December 2026

Both driven fixtures and both static checks passed twice on ub-5. Each run used
a new Linux network namespace with only the loopback interface for local MPI.
The host was shared. Runtime is audit data only.

[results.json](results.json) contains the first manifest for each case, both
manifest hashes, the second runtimes, both levels of Touchstone and RLGC data,
the field slices, and the hashes of the files that matched byte for byte.
Only the two runtime values changed in each manifest.

## Setup

Use base commit `2aabd609fec1310cdcc5c96ef9829025c93110ea` with the item 560
changes. The host ran Ubuntu 26.04.1 x86-64. Install the tools before you
disconnect the network. The runs used Python 3.13.15, Gmsh 4.14.0-git
(Ubuntu package 4.14.0+ds1-1build4) and Palace v0.20.0, schema 6-0-0.
The Linux wheel includes MPICH 4.3.2, MUMPS 5.9.1 and GSLIB 1.0.9.
Gmsh and Palace run as separate processes. They exchange local files only.

```sh
sudo apt-get install gmsh
uv venv --python 3.13 .venv
uv pip install --python .venv/bin/python palace-solver==0.20.0.post2
```

The synthetic item 558 fixtures come from `fixture()` in
`tests/python/test_em3d_palace.py`. They use a 4 mm square ground plane,
35 µm copper, a 0.5 mm core with Dk 4 and Df 0.015, and 1 mm air padding.
Each strip is 3 mm long and 1 mm wide. The ports are 2 mm apart along x.
The coupled fixture puts port 2 on the second open strip across a 1 mm gap.
Each port sheet spans 0.5 mm² from its signal pad to ground.

## Results

Each solve used one rank and one thread. The maximum bulk mesh size fell
from 1.6 to 0.8 mm. Both meshes used a 0.24 mm target near board edges,
including the copper and port edges. The size increases from one plating
thickness to the bulk size at 1.4 mm. Palace used second-order elements.
The element counts below exclude copper and boundary faces.

| Fixture and target | Coarse elements | Fine elements | Coarse | Fine | Relative delta |
|---|---:|---:|---:|---:|---:|
| Microstrip S21 magnitude at 1 GHz | 5792 | 8553 | 0.998727 | 0.998774 | 0.00475% |
| Coupled S21 magnitude at 1 GHz | 6407 | 9569 | 0.009631 | 0.009337 | 3.14969% |
| Coupled C11 (pF) | 6407 | 9569 | 0.440230 | 0.432632 | 1.75630% |
| Microstrip loop L11 (nH) | 5792 | 8553 | 0.683095 | 0.686112 | 0.43966% |

Item 559 divides the absolute change by the fine magnitude. The limit was
5%. The scattering tolerance was 0.001. The following maxima cover both
meshes and all frequencies. Each mesh had zero invalid tetrahedra.

| Solve | Maximum spectral norm bound | Maximum reciprocity error |
|---|---:|---:|
| Microstrip driven | 0.999999984 | 8.983e-8 |
| Coupled driven | 0.999996812 | 1.967e-7 |
| Coupled electrostatic | 1 | 8.471e-22 |
| Microstrip magnetostatic | 1 | 0 |

The driven runs used 50 ohm ports at 1, 500.5 and 1000 MHz. Each source
had a separate solve. The fine 1 GHz results give the following checks.

* The microstrip has S11 magnitude 0.02052 and S21 phase −6.421°.
  For width divided by height equal to 2, use effective permittivity
  `e = 2.5 + 1.5/sqrt(7)`. The zero-thickness estimate
  `120*pi/(sqrt(e)*(2 + 1.393 + 0.667*ln(2 + 1.444)))` gives 51.04 ohms.
  The phase estimate over the full 3 mm copper length is −6.309°.
  This is a scale check. The pads extend 0.5 mm past each port center.
  The test requires S11 magnitude below 0.05, S21 magnitude above 0.98
  and phase error below 0.015 rad.
* The coupled pair has S11 magnitude 0.99610 and S21 phase 75.185°.
  The test requires S11 magnitude above 0.9 and S21 magnitude between
  0.001 and 0.05. A separate third-order Palace solve on the same coarse
  mesh with the AMS preconditioner gave S21 magnitude 0.008943 and
  phase 75.517°. The fine magnitude differs by 4.41% from that value.
  This single-column calculation is a numerical cross-check only.

The driven RLGC files give the series terms of Zii and parallel terms of
Yii. They can have negative reactive terms. They do not give line constants
per unit length. The low-frequency resistance check uses 1 MHz.
For the static checks, the coupled strips provide separate capacitance
terminals. The microstrip uses a PEC sheet at P2 to close the current
loop. Only P1 is active. Static passivity and reciprocity apply to the
lossless equivalents at 1 MHz. Their DC resistance is zero by construction.

## Repeat the checks

Run from the repository root with a fresh output directory. On Linux the
following command sets up loopback for MPI and drops back to the caller
before starting Python. Set `VIRTUAL_ENV` to the solver environment.

```sh
export VIRTUAL_ENV="$PWD/.venv"
export RUN=$(mktemp -d)
sudo unshare -n sh -c 'ip link set lo up && exec sudo -u "$1" env PATH="$2/bin:/usr/bin:/bin" RUN="$3" PYTHONPATH=tests/python python3 -' sh "$(id -un)" "$VIRTUAL_ENV" "$RUN" <<'PY'
import json, os, subprocess, sys
from pathlib import Path
from test_em3d_palace import em, fixture

root = Path(os.environ["RUN"])
for i in (0, 1):
    em.write_json(root/f"{i}.json", fixture(bool(i)))
for repeat in (1, 2):
    for i, mode, extra in ((0, "Driven", ["--slice-grid", "8"]),
                           (1, "Driven", ["--slice-grid", "8"]),
                           (1, "Electrostatic", []),
                           (0, "Magnetostatic", ["--short-last-port"])):
        dest = root/f"round{repeat}"/f"{i}-{mode}"
        subprocess.run([sys.executable, "tools/em3d_palace.py", root/f"{i}.json", dest,
                        "--mode", mode, "--points", "3", "--mesh-mm", "1.6",
                        "--edge-mesh-mm", ".24", "1.4", "--order", "2",
                        "--max-elements", "50000", "--memory-mib", "2048", *extra], check=True)
        if repeat == 2:
            first = root/"round1"/dest.name
            a, b = [json.loads((p/"manifest.json").read_bytes()) for p in (first, dest)]
            for level in ("coarse", "fine"):
                for manifest in (a, b):
                    del manifest["verification"][level]["runtime_s"]
                for f in ("model.geo", "mesh.msh", "palace.json", "rlgc.json",
                          "network.s2p", "palace-2.json", "out1/E.field.json"):
                    if (first/level/f).exists():
                        assert (first/level/f).read_bytes() == (dest/level/f).read_bytes()
            assert a == b
PY
```

For the third-order cross-check, copy the coupled coarse `mesh.msh` into
a new directory. Write `coupled_reference.config` from the results file
to `palace.json` there. Run `OMP_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1 palace -np 1 palace.json`
in that directory. Read the final row in `out1/port-S.csv`.

The 8 by 8 scalar slice uses the magnitude of the complex electric field
at the last frequency for source 1. The sample depth is 0.285 mm. The y
index changes fastest. The manifest also lists the native 3D VTK files.
The test reads the exports. It does not exercise an interactive viewer.

## Refusal checks

* The first uniform first-order coupled trial at 0.8 and 0.4 mm changed
  by 27.96%. The adapter returned `unresolved`. The tolerance stayed at 5%.
* An open current path made Palace report that the linear solve did not
  converge with exit code zero. The adapter now rejects this output.
* With Gmsh, Palace or both absent from PATH, the adapter wrote
  `unavailable` and returned 2. The three cases ran with restricted PATHs.
* With the microstrip mesh settings above, a cap of one element stopped
  the run before meshing. A cap of 1000 stopped it after Gmsh reported
  10838 raw elements. A 16 MiB Linux process cap prevented Gmsh from
  loading. All three runs returned 1 and `unresolved` before Palace solved.
  The address space cap applies to each child. The Python mesh reader
  also checks the file size and estimates storage for the face table.
* The separate live via test adds a plated return via and a bridged zone
  hole. It checks both barrel radii, the cut wall and both port areas in
  the exported meshes. Gmsh produced 8804 and 11718 retained tetrahedra.
