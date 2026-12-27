# Near Field Notes Note 91 ("Do you need a circuit sim or a field sim?") primary-source review, 27 December 2026

We reviewed [Note 91 (`circuit-vs-field-sim`)](https://nearfieldnotes.com/notes/circuit-vs-field-sim/) by Michael Walker (Rev 1, 26 December 2026), its companion Near Field Notes articles, the cited late-2026 papers, and the open-source 3D electromagnetic solver ecosystem against HyperRoute `59002284` and plan items `1` to `505`.
[Phase BJ](../../PLAN.md#phase-bj-2026-12-27-3d-em-cutouts-field-to-spice-coupling-and-uncertainty-aware-verification-items-506-to-516) adds eleven open items (`506` to `516`) in wave `51`.

## Scope and clean-room method

1. Parallel CLI `1.1.0` ran [PROMPT.txt](PROMPT.txt) with the `ultra` processor as task [`trun_a9856c0370424028b6d36a109605ad82`](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028b6d36a109605ad82) (`parallel-cli research run -f /tmp/nfn_prompt.txt -p ultra --text -o /tmp/nfn_report --force`).
   [REPORT.md](REPORT.md) keeps the returned `34,220`-byte report verbatim as received.
   The prompt names neither HyperRoute nor its author.
2. On 27 December 2026, we directly fetched and verified the primary sources referenced by Note 91 and `REPORT.md`:
   - Near Field Notes Markdown twins: `circuit-vs-field-sim/index.html.md` (Note 91, 26 Dec 2026), `gate-ringing/index.html.md` (Note 4, 2 Nov 2026), `ground-cut/index.html.md` (Note 1, 2 Nov 2026), `eye-diagram/index.html.md` (Note 8), and `fet-choice/index.html.md` (Note 20).
   - Cited arXiv abstracts and project pages:
     - **PCBUnit** (`arXiv:2612.27211`, Ruirong Huang et al., Johns Hopkins University & Abaka AI, submitted 16 Dec 2026) and [project page](https://hopwinslab.com/project/2027-MobiSys-PCBUnit).
     - **Arena Physica Heaviside** (`arXiv:2612.31575`, "A Foundation Model for Time-Harmonic Electromagnetic Behavior", Christopher M. Bryant et al., submitted 18 Dec 2026) and [Heaviside-2 announcement](https://www.arenaphysica.com/publications/heaviside-2).
     - **Analog Design Bench** (`arXiv:2609.33356` v2, revised 17 Dec 2026; 50 transistor-level tasks, 27 setups, 4,050 two-hour attempts).
     - **AnalogLayoutWorld** (`arXiv:2611.16991`, NovaSilicon Team, submitted 12 Nov 2026; 40 fixed-netlist analog IC layout tasks).
     - **Mach42** ([The Discovery Platform](https://mach42.ai/the-discovery-platform.html)).
   - Upstream solver, bridge, and fixture repositories (GitHub metadata and READMEs checked 27 Dec 2026):
     - `awslabs/palace` (`Apache-2.0`, active `2026-12-27`) and Palace [Circuit Synthesis documentation](https://awslabs.github.io/palace/stable/features/circuit_extraction/).
     - `thliebig/openEMS` (`GPL-3.0`, active `2026-12-27`).
     - `otvam/pypeec` (`MPL-2.0`, active `2025-12-01`; already used by HyperRoute in item 307).
     - `mjbots/moteus` (`Apache-2.0`, active `2026-12-23`, `hw/c1/r1.2`).
     - `Xyce/Xyce` (`GPL-3.0`), `NanoComp/meep` (`GPL-2.0`), `ra3xdh/qucs_s` (`GPL-2.0`), `ElmerCSC/elmerfem` (mixed GPL/LGPL).
     - `antmicro/signal-integrity-test-board`, `antmicro/gerber2ems`, and `gerhardmalberg/pcb-em-lab` (KiCad 10 + Gmsh + Palace workflow).
3. We ran no external solver, copied no code or third-party board files, and kept every item in Phase BJ as a clean-room specification for a deterministic, zero-network local toolkit (item 286) invoking optional external solvers strictly across versioned file boundaries.

## Verified primary-source facts and caveats

- **Coupled switching-loop warning (`circuit-vs-field-sim`, Note 91; `gate-ringing`, Note 4):**
  - One phase of `mjbots/moteus` `moteus-c1 r1.2` (`Apache-2.0`) with Toshiba `TPN19008QM` (`80 V` rating) and TI `DRV8323S` at `48 V`, `10 A`, `1 A` gate drive gives `48.98 V` in schematic-only `ngspice` (~5 s) versus `81.15 V` when copper inductance from `openEMS` (`5,976,048` cells, `1,009 s` on `25` threads, `1.83 nH` main loop at `150 MHz`, plus three 7–18 min runs for gate traces and dual-capacitor branches, `62%`/`38%` current split) is coupled back into `ngspice`.
  - **Uncertainties stated explicitly by the author:** Nothing on the page is measured on hardware yet. The transistor model is hand-fitted and avalanches/clamps near `81 V`; capacitor-branch damping (`0.3 Ω`) is an assumption, and changing it to `3 Ω` drops the predicted peak from `81 V` to `60 V` (Note 4 reports `81 V` up to `0.3 Ω`, `78 V` at `1 Ω`, `58 V` at `3 Ω`). Removing inner planes raises loop inductance from `1.83 nH` to `4.03 nH` and drops ringing frequency from `235 MHz` to `161 MHz`.
  - Sweeping gate current (`10 mA` to `1 A`) in coupled SPICE runs in seconds and exposes the Pareto front between overshoot (`48 V` up to `190 mA` -> `81 V` at `1 A`) and switching loss (`3.3 W` at `30 mA` -> `0.57 W` at `190 mA` -> `0.23 W` at `1 A` at `100 kHz`, plus dead-time extension from `58 ns` to `261 ns`).
- **Local cutout scaling vs whole-board EM:**
  - Single switching loop: `5.98M` cells, `17 min` (`openEMS`). Connector launch: `40.3M` cells, `77 min` (`openEMS`). Whole 8-layer memory module: `7 h` (`262 GB`, Ansys HFSS cloud, 2021). Driving every non-ground net on 15 boards (`PCBUnit`): estimated `>= 25,900` CPU core-hours (never executed).
  - Multi-parameter sweeps multiply cost directly (`1,000` runs = `83 min` in SPICE vs `11.7 days` for one field-solver cutout).
- **High-speed pad ground cutouts (`ground-cut`, Note 1):**
  - Across `327` `openEMS` runs on JLCPCB 4-layer stackups (`0.10 mm` and `0.21 mm` dielectric heights) with a `40 ps` edge, USB-C SuperSpeed pads (`0.30 x 1.00 mm`) over solid L2 ground dip `-5.6%` (`86.5 Ω`), a pad-sized L2 hole brings error to `-0.5%` (`91.7 Ω`), and an oversized hole `+0.2 mm` past the pads overshoots `+5.8%` (`97.0 Ω`). Finer mesh moved results by `<= 0.2%`. Off-center holes leak common-mode energy between layers 2 and 3.
- **PCBUnit (`arXiv:2612.27211` and project page, 16 Dec 2026):**
  - Evaluated on `15` open-source boards (`1,440` parts, `5,760` part × physics cells across steady state, transients, signals, and heat). Code is marked "coming soon" as of 27 Dec 2026.
  - Core architectural mechanisms independent of LLMs: (1) complete part × physics coverage matrix so small passives are not skipped (100% vs 36% for a bare agent), (2) datasheet limit quotes verified against cited pages, (3) isolated harness rerunning simulations at tolerance/refinement corners to produce an error band and `satisfied` / `violated` / `unresolved` verdict (so no script or agent grades its own test), and (4) risk-prioritized, phase-ordered safe bench measurement plans (`unpowered` -> `power-up` -> `DC` -> `dynamic` -> `RF` -> `thermal` -> `stress`) for every unresolved cell.
- **Neural EM / SPICE surrogates (`Heaviside` `arXiv:2612.31575`, `Mach42`):**
  - `Heaviside-1` (`340M` params, ~`250k` `Palace` runs on ~`8 mm` structures) reports `0.13 s` vs `275 s` median in Palace on one NVIDIA A10G (`~2,100x`), while the marketing site cites `> 10,000x`. `Heaviside-2` (`1B` params) reports `0.55 dB` mean S-parameter error and `22.8%` near-field relative error on `EMVal v2`.
  - `EMVal` (`500` structures on Hugging Face) contains simulated Palace labels (not VNA hardware measurements) under `CC BY-NC 4.0` (non-commercial). Neither Heaviside weights nor Mach42 models/benchmarks are open source. Both are excluded as runtime dependencies or training goals.
- **Analog IC benchmarks (`arXiv:2609.33356`, `arXiv:2611.16991`):**
  - SKY130 transistor-level circuit (`98.7%` best config) and layout (`70.8%` best config, `23.0%` aggregate across 13 setups) benchmarks. Not PCB field-solver tests; non-commercial task data must not be bundled. The transferable lesson is isolated post-layout verification and explicit acceptance contracts.

## Deduplication against HyperRoute items 1 to 505

We checked every candidate from Note 91, its companion notes, and `REPORT.md` against `docs/PLAN.md` (`1` to `505`) and the codebase (`src/pex_extract.cpp`, `src/spice_sim.cpp`, `src/commutation_loop.cpp`, `src/board_audit.cpp`, `src/pdn_impedance.cpp`, `src/emc_audit.cpp`):

| Candidate | Existing HyperRoute coverage | Disposition |
|---|---|---|
| Solver-neutral 3D EM cutout, stackup and port contract | Item 403 (`src/pex_extract.cpp`) extracts 2D quasi-TEM trace MoM and axisymmetric via models only; no local 3D copper/zone/via/airbox ROI cutout schema or port-return contract | **New item 506** (Phase BJ) |
| Mesh-quality, reciprocity, passivity and refinement convergence gate | No two-level mesh refinement or passivity/reciprocity verification harness for 3D EM runs | **New item 507** (Phase BJ) |
| Local 3D FEM field-solver backend (AWS Palace Apache-2.0 + Gmsh) | Zero 3D FEM backend in HyperRoute | **New item 508** (Phase BJ) |
| Local 3D FDTD field-solver backend (openEMS GPL-3.0) | Zero 3D FDTD backend in HyperRoute | **New item 509** (Phase BJ) |
| 3D quasi-magnetostatic R/L and AC current-density extraction (PyPEEC MPL-2.0) | Item 307 removed item 196's closed-form partial inductance after `-42%` to `+58%` error vs `PyPEEC 5.8.0`, leaving loop area only; `thermal_dc` is DC-only | **New item 510** (Phase BJ) |
| Passive, causal multiport field-to-SPICE macromodel bridge (`.sNp`/`Z(f)` -> `.subckt`) | Item 403 emits lumped 2D PEX `.subckt`; item 404 runs SPICE; item 479 adds `.sp` AC network analysis; none synthesizes guaranteed-passive transient SPICE macromodels from 3D EM multiport data | **New item 511** (Phase BJ) |
| Coupled switching-stress sweeps with assumption sensitivity bands | Item 193 routes/audits gate loops; item 478 saves generic schematic sweeps; none couples 3D loop parasitics into `ngspice` gate-drive/snubber Pareto sweeps with explicit damping/ESR/package sensitivity bands and FET avalanche/rating guards | **New item 512** (Phase BJ) |
| Deterministic simulation-regime triage and sweep compute-budget estimator | Item 123 estimates routing time/memory; nothing classifies circuit vs quasi-static vs full-wave cutout vs coupled regime or bounds multi-parameter sweep compute cost | **New item 513** (Phase BJ) |
| Part-by-physics verification matrix, error-band grading and safe bench plans (PCBUnit protocol) | Item 481 verifies individual datasheet page quotes; item 277 writes board review records; none enforces a complete part × physics matrix, isolated tolerance/refinement error-band grading, or phase-ordered non-destructive bench plans | **New item 514** (Phase BJ) |
| Reference-plane ground cutout audit and sizing sweep under high-speed pads (Note 1) | Item 191 checks accidental via-antipad plane slots; item 341 checks signals near plane edges; nothing audits or sizes intentional L2 reference cutouts under wider high-speed connector/choke/capacitor pads | **New item 515** (Phase BJ) |
| Open-hardware EM and switching-loop validation fixtures (Antmicro SI board + moteus-c1) | No versioned 3D EM VNA coupon or switching-loop co-simulation regression ladder | **New item 516** (Phase BJ) |
| 2D/3D plane-cavity AC PDN resonance & step-load droop | Already planned in item 407 | **Excluded** (already planned) |
| Generic schematic sweeps, SPICE `.sp`/`.pz`/`.disto`, local IBIS, receiver crosstalk waveform | Already planned in items 476, 478, 479, 480 | **Excluded** (already planned) |
| Neural EM/SPICE surrogates (`Heaviside`, `Mach42`), `EMVal` (`CC BY-NC 4.0`), IC benchmarks (`Analog Design Bench`, `AnalogLayoutWorld`) | Proprietary weights, non-commercial data licenses, unvalidated near-field error (`22.8%`), or IC-only scope | **Excluded on purpose** (recorded in `docs/PLAN.md` Section 5) |
| Secondary general-purpose solvers (`Elmer FEM`, `Meep`) and unaudited `FastHenry2` branches | Mixed/GPLv2 or unclear redistribution terms; no turnkey PCB workflow advantage over Palace + openEMS + PyPEEC | **Deferred / excluded** (recorded in `docs/PLAN.md` Section 5) |
