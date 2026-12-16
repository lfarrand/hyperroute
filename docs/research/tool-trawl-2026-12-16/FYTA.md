# FYTA: what a PCB thermal analyser has that HyperRoute could copy

Read on 2026-12-16 against `main` = `d59a3ce9`. Lee asked for it: "research these two tools for any
functionality that we can copy for Hyper Route".

- **Source:** `anarthrous-eda/FYTA` at commit `dc904df95730e23e87b1bced56c91302d30a10e5`, 524 files,
  Python. It calls itself "FYTA - FEM Ψ-parameter Thermal Analyser" and reads Altium, KiCad and
  Gerber designs.
- **Licence:** `AGPL-3.0-or-later` (`pyproject.toml:19`; `NOTICE:4`: "Licensed under the GNU Affero
  General Public License, version 3 or later"). That is this project's own licence. No `.py` file
  carries an SPDX header. The items in the plan still take ideas and published formulas only and
  write their own code and fixtures: the plan has done so for every tool it has read.
- **How it was read:** a read-only session read the clone as text. Nothing in it was run, built,
  imported or installed. Paths below that start with `F/` are in the clone; all others are in this
  repository.
- **Every accuracy or speed figure below is FYTA's own statement.** None was reproduced.
- **Checked by hand afterwards, in this repository:** the fixed film coefficient
  (`include/kr/thermal_dc.hpp:79-81`); no radiation, emissivity or air-speed term in the thermal
  sources; the Jacobi-PCG solver (`include/kr/thermal_dc.hpp:17,230-233`); `theta_jc_c_per_w` and
  `theta_jb_c_per_w` stored (`include/kr/part_data.hpp:198-199`) and read nowhere in
  `src/thermal_dc.cpp`, `src/thermal_placement.cpp` or `src/place_route_loop.cpp`; one coupling step
  per dielectric (`src/thermal_dc.cpp:1507-1514`); one plating value for every barrel; no
  command-line entry to the solver other than `--place`. **In the clone:** the licence lines, the
  hidden-sheet table, the grid cross-check table, the vertical-plate case, the package table and the
  measured-board README quoted below.

[docs/PLAN.md](../../PLAN.md), section 1 ("2026-12-16 (night)") says what became items 150 to 157 and
what did not.

## Feature by feature

| # | FYTA feature | Where in FYTA | What HyperRoute has | Verdict |
|---|---|---|---|---|
| 1 | Steady-state layered model: one sheet per copper layer, laminate half-shares in plane, coupling through the plies, barrels | `F/fyta/thermal/fem.py:1-21`; no transient: `F/docs/roadmap-air-and-cooling.md:89-91` | The same model on a regular grid: `src/thermal_dc.cpp:1451-1547` | Already built |
| 2 | Joule heating and an electro-thermal loop | Absent: `F/fyta/thermal/fem.py:2299`, `F/docs/roadmap-air-and-cooling.md:92-94` | `include/kr/thermal_dc.hpp:472-476` | Already built (FYTA has none) |
| 3 | Triangle mesh on every copper edge; a fine zone 3 mm round hot parts; Draft, Standard and Fine; a copper-share mesh above 40,000 edge vertices | `F/fyta/thermal/mesh.py:3-41,75,92`; `F/fyta/thermal/build.py:1235` | A uniform grid, copper share in sixteenths of a cell, coarsening of the whole board: `src/thermal_dc.cpp:239-251,561-562,1474` | Gap on item 96 |
| 4 | Hidden sheets that cut laminate thicker than 0.4 mm (at most 3) | `F/fyta/thermal/build.py:580-606`; `F/docs/validation.md:137-157` | One step per dielectric: `src/thermal_dc.cpp:1507-1514` | New: item 151 |
| 5 | Barrels: plating by via kind, bore fill from the IPC-4761 flags, solder in fitted holes | `F/fyta/thermal/barrels.py:4-37,115-125`; `F/fyta/settings.py:58-61`; `F/fyta/importers/kicad/extract.py:432-462` | The wall only, one plating value: `src/thermal_dc.cpp:1523-1547` | Gap on item 126 |
| 6 | Surface loss from correlations at the face temperature plus linearised radiation, iterated to 1 mK; orientation; board edges | `F/fyta/thermal/convection.py:121-219`; `F/fyta/thermal/fem.py:23-28,2925`; `F/fyta/settings.py:81-86,207,240` | A fixed coefficient per face: `include/kr/thermal_dc.hpp:79-81`, `src/thermal_dc.cpp:1557-1560` | New: item 153 |
| 7 | Forced air: average or local flat-plate coefficient, flow angle, air warming downstream, wakes, altitude | `F/fyta/thermal/convection.py:181-210`; `F/fyta/thermal/fem.py:240-319`; `F/fyta/settings.py:87-122,202` | Still air only: `include/kr/place_route_loop.hpp:224` | New: item 154 |
| 8 | Two-resistor junction model (θJC, θJB; an exposed pad through θJC bottom), heat entering through the pads by area; the share of the junction budget used, with a warning at 85% | `F/fyta/thermal/fem.py:438-472`; `F/fyta/thermal/build.py:108,1007-1015`; `F/fyta/analysis.py:9-13,45,354-365` | Uniform flux over the footprint box: `src/thermal_dc.cpp:1587-1618`; θJA added afterwards: `src/thermal_placement.cpp:1148-1149`; θJC and θJB stored and not used | New: item 152 |
| 9 | Heatsinks (a rated θSA or fin correlations), chassis contact resistance, a one-node enclosure | `F/fyta/heatsinks.py:17-48`; `F/fyta/contacts.py:8-12`; `F/fyta/enclosure.py:1-9` | Fixed-temperature regions only: `include/kr/thermal_dc.hpp:198-203` | Kept for later |
| 10 | Solved air: a 3D SIMPLEC finite-volume flow solver on a Cartesian grid, on an NVIDIA GPU | `F/fyta/cfd/fv3d.py:1-24`; `F/fyta/cfd/linsolve.py:13-24`; `F/fyta/cfd/coupling.py:5-18` | Nothing | Out of scope |
| 11 | Solver: one PARDISO or SuperLU factorisation, then conjugate gradients preconditioned by it; Anderson mixing; conjugate gradients on a GPU with aggregation multigrid | `F/docs/developer-guide.md:310-342`; `F/fyta/thermal/gpu_board.py:1-13`; `F/fyta/thermal/_aggregation.py:1-10` | Jacobi-PCG: `include/kr/thermal_dc.hpp:17,230-233` | Gap on item 96 |
| 12 | KiCad reader: stackup plies with mask, filled zones, footprint properties (`FYTA_POWER`, θ, the junction limit), courtyard body and 3D model | `F/fyta/importers/kicad/extract.py:16-35,912-918,940-999,1333-1373`; `F/fyta/parts.py:48-53` | A native reader and power overrides exist (`include/kr/current_infer.hpp:208-224`); whether power is read from footprint fields was not determined | Already built (fields not determined) |
| 13 | Auto Setup: classify parts, read data sheets from a local folder | `F/fyta/autosetup/classify.py:5-32`; `F/fyta/autosetup/datasheets.py:8-27,42-43`; `F/fyta/viewer/autosetup_dialog.py:100-107` | Items 43 and 44: `src/current_infer.cpp:1936-1946,2471-2498`; two online sources: `tools/part_data_fetch.py:12` | Already built; the local folder is new: item 157 |
| 14 | Outputs: maps per layer, junction and board temperature per part, an HTML and PDF report with SHA-256 fingerprints, `--json`, exit codes | `F/fyta/analysis.py:66-126`; `F/fyta/report/files.py:113-125`; `F/fyta/cli.py:640-651` | The solver is reached only through `--place`; no thermal content in `src/audit_report.cpp` or `tools/visual_report.py` | Gap on item 117 |
| 15 | Where each part's heat goes: case, heatsink, vias, laminate, board face, sideways | `F/fyta/thermal/fem.py:3928-3945`; `F/fyta/analysis.py:55` | Board totals only: `include/kr/thermal_dc.hpp:324-329` | New: item 156 |
| 16 | Scenarios: a via array under a part, a layer made solid copper, copper weight, compared part by part | `F/fyta/scenarios.py:5-28,122-133`; `F/fyta/thermal/build.py:131-141` | Item 121 is a routing what-if only | New: item 156 |
| 17 | A checklist of assumed inputs; a second solve one level tighter (`--check-air`) | `F/fyta/checklist.py:93-223`; `F/README.md:358-371` | An assumptions struct: `include/kr/thermal_dc.hpp:253-270`; refinement only in a test: `tests/test_thermal_dc.cpp:500` | Gap on item 126 |
| 18 | Spread power for parts not entered one by one | `F/fyta/settings.py:265-269`; `F/fyta/thermal/build.py:1276-1303` | Nothing found | Kept for later |
| 19 | A validation set: closed forms, JEDEC θJA, published measured boards | `F/fyta/thermal/closed_form.py:47-127`; `F/tests/test_jedec.py:18-38`; `F/docs/validation-report.md:20-26` | Seven test cases: closed forms, a fixed point, a refinement study, a min-cut check and determinism (`tests/test_thermal_dc.cpp`); none against another program's answer, and no JEDEC or measured case in `tests`, `docs` or `bench` | New: items 150 and 155 |
| 20 | Altium, Allegro and Gerber readers; a Qt viewer; a STEP chassis | `F/fyta/importers/`, `F/fyta/viewer/`, `F/fyta/chassis/` (not read) | Not applicable | Out of scope |

## The figures the new items quote

- **Thick laminate (item 151).** 1 W into a source of 1 mm radius on a 1.6 mm disc of
  `k = 1 W/(m·K)`, `h = 10` below: the exact mean rise of the source is 427.2 K. FYTA's own error
  runs from −15.0% with one step to −3.3% with three hidden sheets (`F/docs/validation.md:137-145`).
  On a 2-layer FR-4 board it reports −18.6% to −29.5% at a pad's centre with one step
  (`F/docs/validation.md:147-157`).
- **Independent grid solver (item 150).** A 60 mm square, two 35 µm copper layers on 1.5 mm FR-4
  (`k_xy` 0.81, `k_z` 0.29), `h = 10 W/(m²·K)` on each face, 1 W into a 5 mm patch in the middle of
  the top layer: top peak 34.14 K, top mean 14.2390 K, bottom peak 18.20 K. FYTA's mesh and a second
  program's square grid (FYPA) agree to 0.04% at cells of 0.5 mm or less
  (`F/docs/validation.md:360-376`).
- **Surface loss (item 153).** A 100 mm vertical plate losing 2 W by the Churchill–Chu correlation
  and exact radiation rises 10.0715 K (`F/docs/validation.md:62,75-79`). The radiative coefficient
  for emissivity 0.9 at 60 °C into 25 °C is 6.44 W/(m²·K) (`F/docs/validation.md:353-354`).
- **Junction node (item 152).** An HTSSOP-16 PowerPAD on the JESD51-7 board: the data sheet's θJA is
  40.5 °C/W, FYTA's 39.0 (`F/docs/validation.md:206`).
- **Forced air (item 154).** `Nu = 0.664 Re^½ Pr^⅓` (`F/fyta/thermal/convection.py:181-190`); the
  air leaving carries the convected heat to 0.1% (`F/docs/validation.md:496`).
- **Measured boards (item 155).** A 3 W PQFP-160 on the SEMI G42-88 board, standing vertical:
  junction 80.6 °C in still air at 17 °C, and 67.3, 58.8 and 48.2 °C at 1, 2 and 4 m/s. FYTA cites
  Lohan and Davies, published in V. Eveloy's PhD thesis (Dublin City University, 2003, Table 3.13)
  (`F/ExampleDesigns/Validation_SEMI_PQFP/README.md:1-14`). Fifteen PQFPs on one board from the same
  thesis; a vented eight-board module from Beckermann et al., 1994
  (`F/docs/validation-report.md:23-25`).

## Claims in FYTA that its own files do not back

- `F/README.md:246-247` gives θJA ranges that disagree with `F/docs/validation.md:221,229`. The
  tests assert only ±25% on five packages and ±10% on one. The data-sheet figures are themselves
  simulations (`F/docs/validation.md:241-243`).
- `F/docs/validation.md:14,571` says that no comparison with a measured board has been made;
  `F/docs/validation-report.md:23-25` says validated to about ±15% of the rise. The measured runs
  are stored in `F/studies/*/results.json` and are not asserted by tests. The one measured value a
  test asserts (`F/tests/test_validation_examples.py:46`) is the point the part's θJB was fitted to
  (`F/ExampleDesigns/Validation_SEMI_PQFP/README.md:20-21`), so it validates nothing.
- The speed figures are labelled interim (`F/docs/solve-performance.md:61-63`). Stated size:
  302,516 unknowns in about 4 s (`F/docs/validation.md:405-408`).

## Fixtures and their terms

- Seven `.kicad_pcb` files: five under `ExampleDesigns/`, one under `InternalTestDesigns/KiCad/`,
  and `tests/data/chassis/carrier_board.kicad_pcb`. None has a licence of its own, so the
  repository's applies.
- The validation boards are generated by `F/tools/make_validation_examples.py:1-10`. The measured
  numbers come from Eveloy's thesis and Beckermann's paper; the terms of those are not stated in the
  repository.

## Not read, or not determined

- `fyta/viewer` (87 files), `fyta/chassis`, and the Altium, Allegro and Gerber readers.
- The flow solver beyond three docstrings; `heatsinks.py` after line 60.
- About 8,900 lines of performance documents; 132 of the 136 test files; the numbers inside
  `studies/*.json`.
- Whether HyperRoute reads a part's power from footprint fields.
- Whether item 45's comparison with an independent solver is recorded outside `tests`, `docs` and
  `bench`.
- The primary sources of the measured boards were not read: only FYTA's account of them.
