# KiCad EM FDTD and HyperRoute, 27 December 2026

**Start with the antenna feed and the mesh.** Both checks can find errors before a long field
calculation. A solver can repeat a wrong answer if a grid line closes a gap. For a change to an
antenna, compare both layouts on the same set of meshes. Withhold the ranking if the mesh
uncertainty can reverse it.

## Scope and evidence

I checked [main](https://github.com/zrecore/kicad-em-fdtd/tree/main) with
`git ls-remote https://github.com/zrecore/kicad-em-fdtd.git` and a separate shallow clone.
HEAD, refs/heads/main and the local checkout agreed at
[816bc17520fc51a3d7d121d260cff816f0a971a9](https://github.com/zrecore/kicad-em-fdtd/tree/816bc17520fc51a3d7d121d260cff816f0a971a9).
The tip is the README correction by Alex Albino on 27 December. The remote advertised zero tags.
The public [releases page](https://github.com/zrecore/kicad-em-fdtd/releases) showed no releases.
The anonymous releases API returned HTTP 403 (rate limit). [`VERSION`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/VERSION) contains 0.1.0.
The tag workflow in [`.github/workflows/release.yml`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/.github/workflows/release.yml) describes how to build a package.

I compared the tree with HyperRoute [59002284c6cc924c28c54bcbd0c85ea4669add48](https://github.com/lfarrand/hyperroute/tree/59002284c6cc924c28c54bcbd0c85ea4669add48),
its [architecture](../../ARCHITECTURE.md), source, tests and [plan](../../PLAN.md).
These are source checks. I did not build the other project, run its tests, measure a device or
connect an instrument. Test descriptions below give the assertions in the files. Reported
measurements belong to the upstream authors.

[Prompt](PROMPT.txt) and [report](REPORT.md) record Parallel CLI 1.1.0, processor `ultra`,
run `trun_a9856c0370424028aa69b5c74b4acaa7`. The report has a metadata comment before the
unchanged Markdown response with LF line endings. Its opening identity warning is a misunderstanding.
Lee supplied a separate simulator to study. The comparison with HyperRoute below comes from the
local tree. The report's effort estimates, design advice and accuracy budgets are proposals.
No report citation alone establishes platform support or measured accuracy.

## Build, licence and boundary

- [`LICENSE`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/LICENSE) gives the MIT licence, copyright 2026 Alejandro Albino. MIT permits inclusion in
  an AGPL-3.0-or-later work if the required copyright and permission notice accompanies copies
  or substantial portions. HyperRoute keeps its AGPL terms. Implement the published methods
  independently. Use our native reader and new fixtures. Copy no plugin, solver, shader,
  board, artwork or profile data. Check each dependency and data licence separately.
- [`CMakeLists.txt`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/CMakeLists.txt) requires CMake 3.24, C++20 and Vulkan with glslc. Even the normal build
  that contains the CPU path requires the Vulkan tools. The project uses GLSL compute shaders,
  nlohmann/json 3.12.0, GLFW 3.4 and Dear ImGui 1.91.9. AccessKit C 0.23.2 is optional and
  enabled by default on macOS. Tests use Catch2 and Python tests use pytest and pytest-bdd.
  [`plugin/requirements.txt`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/plugin/requirements.txt) requires kicad-python >= 0.8.0. See [`CREDITS.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/CREDITS.md) for notices,
  including separate terms on the colour maps and the sources of radio and fabrication data.
- [`README.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/README.md) describes an Apple silicon Mac with KiCad 10 and a source install. The Vulkan
  route on a Mac uses KosmicKrisp or MoltenVK. A Windows solver run does not qualify the
  plugin on Windows. The review did not establish compatibility with KiCad 10.0.9. Verify
  that version in the editor, CLI and any Python bindings used for HyperRoute fixtures.
- The optional [`docs/tinygpu.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/tinygpu.md) path uses tinygrad 0.14.0 and an NVIDIA eGPU on a Mac.
  The user supplies a driver with no licence stated in the credits, firmware and compiler
  image. Exclude these from any distribution. Keep the optional network farm, remote workers
  and downloads outside HyperRoute. Retain local memory checks, a queue of one and safe resume.

## From the board to the grid

1. [`plugin/README.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/plugin/README.md) describes one selected pad over copper on the next layer or two pads
   across a gap. The plugin reads the open board over KiCad IPC. The solver consumes a
   version 1 JSON snapshot in metres. A standalone .kicad_pcb parser cannot be inferred
   from this flow. See [`plugin/src/emfdtd_plugin/kicad_reader.py`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/plugin/src/emfdtd_plugin/kicad_reader.py) and [`src/board/snapshot.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/board/snapshot.cpp).
2. The reader converts nanometres to metres. It walks the stack from top to bottom and keeps
   dielectric sublayers, thickness, relative permittivity and loss tangent. An invalid permittivity
   can select profile defaults with a note. Unspecified copper thickness can remain zero.
   The outline code joins segments, curves and rings, retains cutouts and can identify the board
   within a panel. An open contour can fall back to a rectangle. The old rectangle description
   in [`docs/snapshot.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/snapshot.md) is incomplete. Check [`plugin/tests/features/outline.feature`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/plugin/tests/features/outline.feature).
3. Tracks become polygons. Arcs are segmented. The reader requests layer-specific pad shapes
   and filled zone polygons with holes. It records missing fills. A via carries its centre,
   diameter, drill and layer span. [`plugin/tests/features/vias.feature`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/plugin/tests/features/vias.feature) checks spans.
   The model in [`src/board/voxelize.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/board/voxelize.cpp) uses vertical perfect conductor edges inside the
   outer diameter, with a nearest-node provision. It does not resolve a hollow plated barrel.
   Do not assume that reading a drill preserves its physics.
4. [`src/board/netwalk.hpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/board/netwalk.hpp) follows selected nets through modelled two-terminal parts and
   keeps planes as references. It stops at unknown or multi-terminal devices. A component body
   can be omitted or assigned a dielectric or metal volume. A footprint outline alone cannot
   represent an antenna inside a package. [`docs/sanity-checks.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/sanity-checks.md) separates layout breaks,
   mesh breaks, bridges, nearby floating copper, missing models and checks that could not run.
   [`src/board/continuity.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/board/continuity.cpp) compares conductors. A same-net island can also matter.
5. [`src/app/prepare.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/app/prepare.cpp) and [`src/board/mesh.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/board/mesh.cpp) refine port gaps and open ends, grade
   rectilinear axes and keep selected lines fixed. The voxelizer grades air away from the
   board, aligns dielectric interfaces and marks conductor edges. The default sheet has zero
   thickness. A slab can use finished copper thickness. Both are ideal conductors. Neither
   predicts skin or roughness loss. Refinement of an axis can add cells far from the feature.
   Bounds on shape searches reduce setup work. [`tests/cpu/voxelize_bounds_test.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/tests/cpu/voxelize_bounds_test.cpp) checks
   the result. Inspect the contact graph, gap resolution and exclusions before accepting it.

## Solver and extraction

- [`src/fdtd/grid.hpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/fdtd/grid.hpp) stores six staggered Yee components in node-sized arrays, x fastest.
  [`src/fdtd/grid.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/fdtd/grid.cpp) computes the vacuum stability limit as
  `1 / (c sqrt(1/dx_min² + 1/dy_min² + 1/dz_min²))`. The Courant factor reduces it.
  [`src/fdtd/solver.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/fdtd/solver.cpp) updates H, magnetic CPML, E, electric CPML and excitation terms.
  The convolutional perfectly matched layer grades conductivity and the frequency shift.
  A closed conducting box is a separate control. I found no selection of Mur absorbers.
- The ordinary dielectric uses constant conductivity derived from loss tangent at the
  centre frequency. For fixed permittivity the apparent loss tangent varies as 1/f.
  [`src/board/dielectric.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/board/dielectric.cpp) fits Debye poles for a wide band. The engine check in
  [`src/sim/simulation.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/sim/simulation.cpp) refuses that model on the GPU. Its modulated Gaussian drives
  port zero. Other ports are passive. In-plane or vertical gaps can use several edges in
  series and parallel. A blocked strip can bias a fitted part. See [`tests/cpu/part_strips_test.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/tests/cpu/part_strips_test.cpp).
- The driven voltage history controls decay after the pulse. [`src/sim/ring_down.hpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/sim/ring_down.hpp) uses
  three periods of the slowest signal with a minimum sample window. A step ceiling can
  truncate a run. A mode weak at the source can still ring elsewhere. Check every monitored
  port and residual energy. Reject a zero or weak incident spectrum before division.
- [`src/fdtd/sparam.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/fdtd/sparam.cpp) transforms voltage at step n+1 and the source at n+1/2.
  For this resistive source S11 = 2V/Vs − 1. The reader accepts Hz, S, real/imaginary and
  a stated resistance. [`src/app/results.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/app/results.cpp) writes s11.s1p, settings and board data.
  Impedance follows from Z0(1+S11)/(1−S11) where the denominator is resolved. A reflection
  minimum alone cannot distinguish useful radiation from loss.
- [`docs/PLAN.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/PLAN.md) calls multiport work planned. [`docs/methods/multiport-sparameters.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/methods/multiport-sparameters.md)
  derives separate drives, matched loads and reference-plane shifts. The production loop
  keeps only the driven history. I found no general multiport matrix, time domain
  reflectometer, receiver eye, PDN transfer solver or regulatory emissions verdict.
  Multiport, TDR and the plane comparison in item 542 are HyperRoute proposals.
- [`src/board/antenna.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/board/antenna.cpp) checks the ground extent, edge location, keepout and feed changes.
  [`src/board/feed_solve.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/board/feed_solve.cpp) and [`src/fdtd/line2d.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/fdtd/line2d.cpp) solve a section with dielectric
  and air. The energy gives C and C0, effective permittivity C/C0 and impedance
  1/(c sqrt(C C0)). Compare extrapolated values with a closed form. Two open lines of
  different lengths can cancel a common end shift. A bend control can separate excess
  length from shunt capacitance. Check phase unwrapping and the ground geometry first.
  See [`docs/methods/line-extraction-and-bends.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/methods/line-extraction-and-bends.md).
- [`src/app/part_sensitivity.hpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/app/part_sensitivity.hpp) uses reciprocity to estimate a first-order change in
  input impedance from the complex square of each edge voltage divided by drive current
  squared, weighted by the negative admittance change. Compare against paired perturbations.
  [`docs/methods/bode-fano.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/methods/bode-fano.md) gives a useful independent ceiling for a parallel RC load
  with passive lossless matching. The integral of ln(1/|Γ|) over positive angular frequency
  cannot exceed π/(RC). A finite sweep gives only part of that integral.

## Fields, controls and saved results

[`src/app/probes.hpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/app/probes.hpp) records electric spectra at selected board coordinates.
[`src/app/field_recorder.hpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/app/field_recorder.hpp) shares the capture layout for slices, volumes, surface
current, power flow and far fields. [`src/viz/vtk_export.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/viz/vtk_export.cpp) writes scalar data on a
structured display grid. Keep the underlying numerical samples separate from the display.
[`apps/emfdtd/ui.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/apps/emfdtd/ui.cpp) and [`src/viz/access.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/viz/access.cpp) give leads for the Smith chart, accessible
control names, progress and keyboard use. The README says the automatic name check alone
does not establish that a screen reader works in use.

[`src/fdtd/ntff.hpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/fdtd/ntff.hpp) and [`src/fdtd/ntff.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/fdtd/ntff.cpp) integrate equivalent electric and magnetic
currents over a closed box in free space. Compare integrated power with flux and power
accepted at the port. Distinguish directivity, efficiency and realised gain. Check power
normalisation when strips have different voltages. [`src/app/settings.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/app/settings.cpp) allows frequencies
from channels, a list, a grid, a second pass at reflection minima or a bounded recording.
A harmonic field display is not an absolute radiated emissions measurement. Excitation,
cables, enclosure, receiver bandwidth and test geometry matter.

[`docs/checkpoint.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/checkpoint.md) describes saved field arrays, absorber memory, port state, step and
decay history. The upstream checkpoint excludes field view accumulators. It cannot
continue a field capture. A saved run for later viewing serves a different purpose.
Item 545 must save all active accumulators or explicitly refuse that combination.

## Cost and evidence limits

- The CPU solver supports float and double. The application builds a float solver.
  Independent z planes share a worker pool. The source leaves contiguous loops for compiler
  vectorisation. I found no explicit AVX or NEON solver path. [`tests/cpu/parallel_test.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/tests/cpu/parallel_test.cpp)
  checks thread agreement. Inspect generated instructions before attributing a speed increase to SIMD.
- [`src/fdtd_vk/gpu_solver.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/fdtd_vk/gpu_solver.cpp) uses float fields, a compact material palette, device buffers
  and batches of steps. A small waveform goes in and port history comes out. The folded shader
  includes the absorber in the H and E passes. Compare it with separate passes on the same
  inputs. [`tests/gpu/gpu_solver_test.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/tests/gpu/gpu_solver_test.cpp) checks field differences, accumulated phasors,
  loads, low dispatch limits and staged memory. One 200-step test uses 0.0001 of peak field.
- [`src/fdtd_tg/kernels/fdtd_step.cu`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/fdtd_tg/kernels/fdtd_step.cu) and [`src/fdtd_tg/py/tinygpu_helper/kernels.py`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/src/fdtd_tg/py/tinygpu_helper/kernels.py) implement
  a distinct CUDA path through tinygrad with contraction off. A Vulkan driver over Metal
  does not establish a native Metal solver. I found no dedicated HIP or Intel solver here.
- [`tests/cpu/solver_test.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/tests/cpu/solver_test.cpp) exercises stability and a cavity. [`tests/cpu/boundary_test.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/tests/cpu/boundary_test.cpp)
  compares residual energy after 600 steps with a conducting box. The limit is one millionth
  on the specified uniform and graded cases. That is not a universal reflection coefficient.
  [`tests/cpu/ntff_test.cpp`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/tests/cpu/ntff_test.cpp) includes short and half-wave dipoles and a flux check.
- [`docs/trust.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/trust.md) reports a cavity frequency 0.12 to 0.17% below 2.8826 GHz with 0.25 mm cells.
  The reported shift with permittivity was +3.48 to +3.56% against +3.51% analytically.
  On a coarse patch the authors report complex S11 agreement within 3 × 10⁻⁸ across an
  Apple M1 Pro, RTX 4060 Ti and Radeon Pro 555X. These are separate tests. On the TI antenna
  they report 0.73% mesh placement scatter (one standard deviation), occasional 2 to 3%
  shifts and an unconverged mean. The measurement cable acted as part of the antenna.
  The authors rejected the bench comparison. See [`docs/vna-measurement.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/vna-measurement.md) for the cable test.
- [`docs/tinygpu.md`](https://github.com/zrecore/kicad-em-fdtd/blob/816bc17520fc51a3d7d121d260cff816f0a971a9/docs/tinygpu.md) reports 34.35 million cells and 418,272 steps on an RTX 4060 Ti.
  TinyGPU reached 3,075 million cell updates per second and Windows Vulkan 2,887 in one run
  each. Near the dip the relative difference reached 1.6 × 10⁻⁶ against a 10⁻⁶ limit.
  The later absolute limit of 10⁻⁶ accepted 4.3 × 10⁻⁷. Retain the original failure.
  These runs give no speed result for HyperRoute.

## What changes in the plan

| Existing HyperRoute work at the base commit | Remaining question and decision |
|---|---|
| 56, 65, 66, 326, 445 and 448 cover the stack, via spans, holes, pad rings and refills. | 538 checks actual connected conductors after conversion, including same-net islands, nearby floating copper, bodies and omitted terminals. Use the existing native input. |
| 71, 312, 338 and 403 cover impedance, delay, coupling and parasitics. The board audit uses closed forms. PEX has a two-dimensional method of moments and an axisymmetric via solve. 475 plans rule previews. | 537 checks a specific antenna reference layout and measures the feed along its length. Use the independent section solve to test asymmetric clearance. Keep existing width rules. |
| 59 reads four-port Touchstone files and checks passivity, mixed modes and convergence. 196 and 307 address partial inductance. | 539 and 540 generate time-dependent fields and a driven board response. 541 checks numerical spread and measured coupons. Existing reference data alone cannot generate a new board solve. |
| 193, 338 to 341, 344 and 406 cover loops, parallel runs, stubs, edges, ground joins and EMC risk. 339 adds routing costs. | 543 checks the power and angular distribution for a declared excitation. No automatic route cost, compliance decision or change to item 406. |
| 343 estimates lumped rail impedance. 407 already plans plane modes, transfer impedance and load steps. | 542 can supply an independent distributed check over the common resolved band. Keep DC, regulators, decoupling and droop in the existing models. |
| 403 and 404 provide PEX and circuit simulation. 408, 476 and 478 to 480 plan signal paths, receiver noise, sweeps, circuit S parameters and IBIS. | 542 extracts coupling and reflection locations from board fields. 544 estimates sensitivity to matching parts from one field run. Reuse the port and sweep conventions. Avoid a second SPICE engine. |
| 378, 415, 417 and 421 cover local scenes, design state, rendering and cross-probing. | 545 adds field units, phase, spatial probes, bounded replay and restart. Keep text access, offline plots and optional local VTK export. |
| 19, 83, 84, 202, 206 to 217 and 372 cover GPU experiments, routing, capability selection, placement and thermal kernels. 405 targets sparse SPICE. | 546 tests a different workload. Measure stencil traffic, absorber updates and spectral sums. Reuse device selection from 210. Do not duplicate routing or sparse factorisation work. |

### Operating limits for the proposed work

Start with a 50 mm line at 0.1 to 3 GHz and a 2.4 GHz antenna. Try a 300 mm multilayer board
with a fine-pitch launch up to 6 GHz. These are test choices. Size the air and absorber for the
band and check against a larger domain. Resolve the shortest wavelength in the material and
the smallest gap separately. For scale, a uniform 300 × 200 × 20 mm box at 0.05 mm would have
9.6 billion cells. Six float arrays alone need at least 230.4 GB before coefficients,
auxiliary state and margins. Estimate the graded grid first. Offer a terminated region for
local coupling only. A cropped board cannot establish whole-board radiation. Use the existing
PDN tools when a long low-frequency transient makes this time step impractical.

Keep every solve optional, local and independent of routing. Use fixed work limits, ordered sums
and `-ffp-contract=off`. The exact CPU verifier remains authoritative. Compare unchanged board
and session bytes across platforms. Report numerical tolerances for diagnostic fields separately.
Decision 45 permits AMD Vulkan and HIP, Apple Metal, NVIDIA CUDA and Intel-specific variants.
Use the PC protocol for interleaved timing on the 8 demos and 21 KRT boards, plus field fixtures.
Record exclusions and count partial runs as screens. Under decision 48 compare Metal with the
CPU on the same M5 Max. Never compare its seconds with the PC.

Phase BM, wave 54, covers items 537 to 546. Share the mesh, solver and port model with
item 515. Keep the discontinuity checks and acceptance limits of that item.
