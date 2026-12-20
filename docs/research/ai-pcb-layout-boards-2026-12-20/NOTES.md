# Source Review: `mgwalkerjr95/ai-pcb-layout-boards` (`afedc4a3`)

## Repository and Licence

- **Repository:** `https://github.com/mgwalkerjr95/ai-pcb-layout-boards`
- **Commit read:** `afedc4a3609ed79e24eb3a4a68dcc72a877f2152` (pushed `2026-12-18T23:13:57Z`)
- **Licence:** None stated (`license: null`, no `LICENSE` or `COPYING` file in the repository).
- **Rule for HyperRoute:** Do not copy any `.kicad_pcb`, `.kicad_pro`, `design.json`, Gerber, or script file from `ai-pcb-layout-boards` into this repository. Run external evaluations from a local clone outside the checkout.

## Scope of the Repository

The repository benchmarks AI agents, EDA workspaces, and autorouters on four circuit-board suites:

1. **`buck/`** (`45 × 33 mm`, 4 copper layers, 25 parts, TI LM5146 24 V to 5 V / 5 A synchronous buck converter at 400 kHz, JLCPCB `JLC04161H-7628` stackup):
   - Unplaced starting kit in `buck/start/` (`buck.kicad_pcb`, `buck.kicad_pro`, `buck.kicad_sch`, `buck.pretty/`, `design.json`, `judge/referee.py`, `judge/same_rules_drc.py`).
   - Connectors `J1` and `J2` are placed and locked; the other 23 parts sit outside the outline.
   - Eleven finished runs in `buck/RESULTS.md` (`7.7` to `65.8 min`, all `0` DRC violations and `0` unconnected items): `Cathode`, `Sprocket`, `Backplane`, `TraceMaker`, `gpuroute`, `Freerouting`, `KiCad MCP server (mixelpixx)`, and plain KiCad Python scripts across four models.
2. **`iox32/`** (`65 × 45 mm`, 2 copper layers, 32-channel I2C I/O expander):
   - Unplaced KiCad and tscircuit starting kits in `iox32/start/` (`judge/referee.py`, `judge/same_rules_drc.py`, `judge/score.py`).
   - Ten finished runs in `iox32/RESULTS.md` (`11.7` to `313.0 min`, `524.3` to `954.4 mm` total track length, `32` to `76` vias, all `0 + 0` DRC).
3. **`nvme/`** (`110 × 28 mm`, 4 copper layers, USB-C 10 Gb/s to M.2 2280 PCIe Gen3 x2 NVMe SSD adapter with JMS583 bridge and TPS563201 3.3 V / 3 A buck):
   - Unplaced starting kit in `nvme/start/` (`nvme_bridge.kicad_pcb`, `nvme_bridge.kicad_pro`, `design.json`, `judge/`).
   - Six single-pass runs in `nvme/RESULTS.md`; two two-pass audit-and-repair studies in `nvme/two-pass/RESULTS.md`; three prompt-to-Gerber runs in `nvme/prompt-start/RESULTS.md` checked by an independent Gerber and drill verifier (`nvme/prompt-start/checks/judge_gerber/`).
4. **`pd-hub/`** (USB-C PD and USB 3.x hub with two Microchip USB5744 controllers, `pd-hub/RESULTS.md` and `pd-hub/efforts/RESULTS.md`):
   - Compares layout runs with an external nine-point datasheet audit (`pd-hub/checks/REVIEW_BRIEF.md`) and a finite-volume DC voltage-drop solver on the 1.2 V core rail (`pd-hub/efforts/checks/voltage_1v2/solve_one.py`).

## Verified Findings Relevant to HyperRoute

### 1. External End-to-End Layout Benchmark (`place + planes + route + referee`)

Item 133 covers fixed-placement autorouter suites (`autorouter-bench`, `pcb-corpus`, `PCBWorld-Bench`). The three starting kits in `ai-pcb-layout-boards` (`buck/start/`, `iox32/start/`, `nvme/start/`) test the full headless pipeline (`--place`, `--auto-planes`, routing, and post-route checks) from unplaced parts under a strict circuit-preservation referee (`referee.py --finished`), a common DRC floor (`same_rules_drc.py`), and a copper length/via/zone scorer (`score.py`). An external read-only benchmark tool (`tools/ai_layout_bench.py`) can score HyperRoute against all published runs without copying unlicensed files.

### 2. Newly Identified Competing Routers and KiCad `10.99` (`20261031`) Files

- **`gpuroute` (`https://github.com/mikehoyer/gpuroute`, MIT licence, `master` pushed `2026-12-14`, `v0.3.1` at `7dc89bb`):** Public MIT-licensed GPU and CPU PCB autorouter, placer (`gpuroute-placer`), fanout tool (`gpuroute-fanout`), physical router (`gpuroute-physroute`), and DC sheet-resistance sign-off tool (`gpuroute-signoff`) supporting CUDA, ROCm HIP, and CPU execution. `buck/boards/opus-5.5_gpuroute/TASK.md` and `REPORT.md` document three KiCad 10 compatibility details: `GetDoNotAllowZoneFills` method rename on rule areas during export, `--no-drc` on `gpuroute-import`, and `--no-fill` followed by external zone refill. Because `gpuroute` is MIT-licensed and runs on both CPU and ROCm HIP (Lee's PC has a Ryzen 9 9950X3D2 and an RX 9070 XT), it belongs in `docs/OTHER_ROUTERS.md` and `tools/other_routers.py`.
- **`Sprocket` (`https://github.com/spikonado/sprocket`, `FSL-1.1` converting to Apache-2.0, `v0.6.0`), `Backplane` (`https://github.com/BackplaneWorks/Backplane`, MIT workspace with `BackplaneWorks/Backplane_KiCad` GPL-3.0-or-later fork, `v0.16.5`), and `Cathode` (`https://cathode.ai`, commercial, `v0.1.1185`):** All three drive AI layout agents rather than standalone headless batch routers, and all three write patched or nightly **KiCad 10.99** board files (`(version 20261031)`) that require `kicad-cli pcb downgrade` before KiCad 10.0 (`(version 20260206)`) can open them. HyperRoute's native `.kicad_pcb` reader and pre-flight checker (items 104, 136, 164) should recognize `(version 20261031)` / KiCad `10.99` headers explicitly and emit a clear refusal naming `kicad-cli pcb downgrade`.

### 3. Post-Layout Circuit and Footprint Integrity Referee (`--verify-against-input`)

`buck/start/judge/referee.py` checks that a finished `.kicad_pcb` has not altered the input design:
- Fits a 2D rigid transform (`rotation + translation`, determinant `+1`, no mirror unless side flipped, residual within tolerance) from each component's input pad centers to its output pad centers, catching shifted pads, wrong footprints, and accidental mirroring (`det = -1`).
- Verifies that `F.CrtYd` / `B.CrtYd` courtyards were not deleted or shrunk to pass courtyard overlap checks.
- Verifies that locked or fixed components (`J1`, `J2`) did not move and that single-sided assembly rules (`top only`) hold.
- Verifies exact part sets, pad counts (ignoring paste-only non-copper apertures), copper layer count, board outline geometry, and netlist pad partitions.

HyperRoute has native round-trip tests (item 65) and an IPC-D-356 pad oracle (item 107), but no post-place/post-route referee that compares a finished board against the original unplaced/unrouted input board (with explicit allowance for recorded ECO pin or part swaps from items 70 and 125).

### 4. Dead `.kicad_pro` Net-Class Patterns and Hierarchical Leading-Slash Mismatches

In `nvme/RESULTS.md`, `nvme/start/nvme_bridge.kicad_pro` specified `netclass_patterns` without KiCad's leading hierarchical slash (`USB_D_P` instead of `/USB_D_P`, `LXO` instead of `/LXO`). KiCad silently matched zero nets, leaving `USB2`, `USB_SS`, and `PCIe` nets in the `Default` class on four of six runs. A pre-flight audit check that flags any `.kicad_pro` `netclass_patterns` entry (or `.kicad_dru` selector) matching zero board nets—and specifically identifies missing or extra leading `/` prefixes when a slash-adjusted pattern matches board nets—prevents silent high-speed and high-voltage rule loss.

### 5. Loaded Power-Rail Pin Supply Voltage (`V_pin >= V_min`) and Sense-Branch Separation

Two opposite DC power-signoff failures appear in the repository:
1. **Fatal brownout despite `0` DRC and `0` opens (`pd-hub/RESULTS.md`, `pd-hub/efforts/checks/voltage_1v2/solve_one.py`):** A `0.11 mm` wide, `13 mm` long `1V2` trace supplied two Microchip USB5744 hub controllers (`0.515–0.683 A` each, minimum operating supply `1.08 V`). The finite-volume copper + via-barrel (`20 µm` wall) solve measured `0.89 V` and `0.95 V` at the IC pins, and a second board connected split `3.3 V` pours through a narrow series trace.
2. **False-positive failures on sense traces and stitching vias (`buck/boards/opus-5.5_gpuroute/REPORT.md`):** `gpuroute-signoff` applied the full `5 A` rail current to high-impedance feedback/bias tracks (`VOUT` sense to `R3/R6`, `VIN` bias to `U1`) and evaluated each stitching via in a 40-via parallel array as a lone 5 A transition.

HyperRoute's DC solver and power audit (items 44, 45, 93, 117, 126) should check supplied voltage at each load pin against declared or inferred IC minimum operating voltage (`V_source - ΔV >= V_min`) over combined filled zones, tracks, and plated via barrels, while distinguishing high-current delivery paths and parallel via groups from high-impedance sense/bias branches.

### 6. Gerber/Drill Sliver-Erosion Connectivity, Hole-Class Rules, and Surcharge Flags

`nvme/prompt-start/checks/judge_gerber/` (`README.md`, `limits_jlcpcb.json`, `seed_faults.py`, `gerber_check.md`) adds four practical fabrication checks beyond items 147, 158, and 167:
1. **Sliver-erosion connectivity test:** Erode copper by half of `min_track_width` (`0.09 mm` on JLCPCB 4-layer standard) and re-check net connectivity so two pads joined only by an unmanufacturable copper sliver count as open.
2. **Hole-class clearance separation:** Distinguish component PTH holes, via holes, and NPTH locating/mounting holes (`pth_to_track` `0.28 mm` outer / `0.30 mm` inner vs `via_hole_to_track` `0.20 mm`; `pad_hole_to_hole` `0.45 mm` vs `via_hole_to_hole` `0.20 mm`; `npth_to_copper` `0.20 mm` on inner pour fills, which caught real violations missed by loose project DRC rules).
3. **Fabricator extra-cost process flags:** Separate hard capability violations from surcharge-triggering features: small via drill/annular classes (`drill < 0.20 mm`, or `0.20 <= drill < 0.25 mm` with `diameter < 0.45 mm`) and via-in-pad / untented vias overlapping `F.Paste`/`B.Paste` that require epoxy-filled and capped vias (such as the 89 vias in pads on `astra-6.3_kicad` and Glasgow `U30-C10` in item 172).
4. **Five-fault seeded self-test (`seed_faults.py`):** Deterministically seed a track cut, a two-net bridge, a `0.05 mm` pad-gap violation, a deleted plated via drill (`stacked_pads_without_plated_hole`), and an inner-plane island short, requiring `5/5` detection with zero false repairs.

### 7. High-Speed and Etching Defects That Survived `0` DRC in `nvme/two-pass`

In `nvme/two-pass/boards/fable-5.2_pass2/REPORT.md` and `astra-6.3_pass2/REPORT.md`, pass-2 inspection of pass-1 boards that already had `0` KiCad DRC violations and `0` opens found three recurring physical layout defects:
1. **Merged antipad slots in reference planes:** Tightly pitched via rows (`0.65–0.80 mm` pitch) merged their plane-clearance antipads into `3.3 mm` slots in `In1.Cu` (`GND`) beneath high-speed pairs and power loops; increasing via pitch to `>= 1.15 mm` preserved continuous ground webs between vias.
2. **Uncoupled differential-pair pad-launch impedance mismatch and ESD stubs:** Where fine-pitch connector or QFN pads (`0.5 mm` pitch) or inline AC-coupling capacitors force a `90 Ω` coupled pair (`0.19 mm` coupled trace width) apart, keeping `0.19 mm` width while uncoupled raises impedance well above target (requiring single-ended width compensation near `0.28 mm` on the uncoupled launch), and T-branched ESD diode stubs `> 1.5 mm` degrade 10 Gb/s return loss compared with flow-through pad routing.
3. **Same-net acute etching slivers and via/meander-to-pad tangency (`5–50 µm` gaps):** Same-net vias or length-tuning meander hooks placed `0.005–0.05 mm` from a same-net pad pass default KiCad DRC when same-net clearance is off, creating acid traps and risking etch bridges that short out delay-tuning meanders.
