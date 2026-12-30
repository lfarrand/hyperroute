# Round 2 circuit, PCB, SPICE and design-review training sources

**29 December 2026.** This independent Round 2 research sprint extends the
[Round 1 circuit-source audit](../ai-training-circuits-2026-12-29/NOTES.md) from base commit
`9f5214c32466672582064fc78fe53c24151950f3` (`origin/merge-train-27`). None of Round 1's 83 manifest
entries are repeated here. Every entry in [new_sources_manifest.json](new_sources_manifest.json)
carries `training_approved: false`; release approval remains a separate gate under item 625.

## Research record

Three Parallel CLI runs used processor `ultra` and `--text` output. Only line endings were
converted to LF. These run IDs and SHA-256 digests identify the verbatim reports:

- [Prompt 1](PROMPT-01.txt) and [report 1](REPORT-01.md) cover power electronics, motor control,
  BMS, precision analog, instrumentation, RF, high-speed multi-layer and aerospace KiCad hardware.
  Run `trun_a9856c037042402881ca8cb1e01c78d6`.
  SHA-256 `4a7f31912e441244c236e38149e03464246e56dfc596e7798104cc709dff50fe`.

- [Prompt 2](PROMPT-02.txt) and [report 2](REPORT-02.md) cover commercial-weight-safe SPICE suites,
  open-silicon PDK analog blocks, and 2024 to 2026 PCB routing, placement, DRC and schematic ML
  datasets.
  Run `trun_a9856c037042402887f992fb44c207af`.
  SHA-256 `911a81eb0712e30823bf31250c95250177f4ea696e311c18e0e16e61ccd6ee3c`.

- [Prompt 3](PROMPT-03.txt) and [report 3](REPORT-03.md) cover documented revision errata,
  hardware-as-code parametric circuit libraries, ERC/DRC contrast fixtures and permissive design
  review checklists.
  Run `trun_a9856c0370424028b39670c1f62643a5`.
  SHA-256 `00df1f2399d732f6f9ef70d776998443b8e3c2d90516e7c9c5fa202a8751dc4d`.

On 29 December 2026 we verified every candidate directly against GitHub, Hugging Face and Zenodo
APIs: reading root and subdirectory `LICENSE` / `NOTICE` files, counting actual design artifacts
(`.kicad_pcb`, `.kicad_sch`, `.sp`, `.cir`, `.spice`, `.ato`, `.tsx`), checking copper-layer counts
and KiCad file versions, and scanning `.kicad_pcb` sources for embedded proprietary footprint
notices. We did not download model weights, run third-party scripts or fabricate hardware.

## Primary-source findings that tightened the raw reports

Direct tree and file inspection caught five issues that raw report screening missed:

1. **Empty PCB stub caught:** `ARYA-mgc/3phase-bldc-driver-pcb` (`rane.kicad_pcb`) is a 78-byte
   empty KiCad 9 header with zero copper layers. Held (`redistributable_weights: null`, priority 0).
2. **Embedded Accelerated Designs footprint notice caught:** `PionixPublic/reference-hardware` has
   a `CERN-OHL-P-2.0` root license, but `Yeti/yeti.kicad_pcb` (8 layers, 8.4 MB) embeds
   `"Copyright 2016 Accelerated Designs. All rights reserved."` footprint text. We split the repo:
   `Yak/everestCM4.kicad_pcb` (4 layers, 4.37 MB, zero proprietary hits) is approved as a
   candidate, while `Yeti/` is held pending footprint clearance.
3. **SnapEDA and SamacSys footprint boundaries verified:** `AlbertaSat/BIRDS-X_PCB` bundles
   `BIRDS-X-PCB/lib/License_ECS-2520SMV-080-FN-TR.txt` (SnapEDA), `SpaceTeam/STS1_COBC_HW` bundles
   `SpaceteamLib/license.txt` (SamacSys) plus SnapEDA links, and `sedlak477/owl-hardware`,
   `id8-engineering/seven-hardware` and `variegated-coffee/open-lcc-board` reference SnapEDA parts.
   Both vendor agreements permit conveying completed PCB designs built with those models while
   prohibiting redistribution of standalone library models. The board design files are therefore
   scoped candidates only when standalone `lib/` / `SpaceteamLib/` folders are excluded and
   extracted footprints are never redistributed as libraries.
4. **False-positive GPL string cleared:** `antmicro/polarfire-som` (`polarfire-som.kicad_pcb`, 14
   copper layers) matched `gpl` only in Lattice FPGA pin names (`VCCGPLL`, `GPLLT2_0`, `GPLLC2_0`).
   Confirmed clean Apache-2.0.
5. **Round 1 deduplication enforced:** `antmicro/jetson-agx-thor-baseboard` from Report 1 was
   dropped because Round 1 already included it via KiCad demos (`thor`). In
   `tscircuit/dataset-srj24`, samples `001`, `014` and `020` overlap Round 1 Antmicro boards while
   17 boards and all Simple Route JSON / Circuit JSON conversions are new; samples `021` to `026`
   (TI Altium) are strictly excluded.

## Inventory summary

[new_sources_manifest.json](new_sources_manifest.json) records **103 brand-new audited entries**
with zero overlap against Round 1's 83 entries:

- **78 verified permissive entries** (`redistributable_weights: true`: 73 Tier A, 5 Tier B),
  spanning **51 distinct independent families** when multi-repo publisher suites (14 Antmicro
  boards, 8 Protocentral AFEs, 4 tscircuit routing/IR datasets, 2 Pollen Robotics motor boards,
  2 atopile repos, 2 OpenFASOC repos, 2 SkyWater SKY130 PDK repos) are grouped for leak-free
  train/eval splitting.
- **7 holds** (`redistributable_weights: null`, priority 0) where a PCB is empty, footprints carry
  unresolved all-rights-reserved notices, formats are Altium-only, or a Hugging Face dataset lacks
  a standalone `LICENSE` file.
- **18 explicit exclusions** (`redistributable_weights: false`, priority 0) covering copyleft,
  share-alike, weak/strong reciprocal CERN-OHL, noncommercial, no-training canary and scraped
  uncleared corpora.

## Ranked shortlist of top new permissive sources by domain

### 1. Power electronics, motor control, BMS and energy storage

| Rank | Source and scope | License | Verified artifacts and engineering signal |
|---|---|---|---|
| A1 | [mjbots/moteus](https://github.com/mjbots/moteus/tree/5d9c6693123a68a71894b2b1acdaa12868313307/hw) (`hw/c1`, `hw/x1`) | Apache-2.0 | 6 KiCad 7/8 PCBs (4-layer `c1` across `r1.0`/`r1.1`/`r1.2`, 6-layer `x1`), 82 files; FOC BLDC servo drives with multi-revision history. Exclude firmware. |
| A2 | [gerhardmalberg/bms-cmu-bq79616-hardware](https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/tree/9aa976c289820253000bae025cf8e88dceaa9ef1/design) (`design/`) | CERN-OHL-P-2.0 | 8-layer KiCad 10 PCB, 7 sheets; 6S-16S TI BQ79616-Q1 BMS with electrical/thermal studies. Preserve `NOTICE.md`. |
| A3 | [manicpxy/dual-synchronous-buck-converter](https://github.com/manicpxy/dual-synchronous-buck-converter/tree/b080ee933433a347a70a187185cf5bac6cab7423/hardware) (`hardware/`) | MIT | 4-layer KiCad 10 PCB, 1 sheet; 500 W automotive dual synchronous buck (TI LM5143-Q1). |
| A4 | [ajkumar-1907/POWER-ELECTRONICS-LIB](https://github.com/ajkumar-1907/POWER-ELECTRONICS-LIB/tree/244045cae8e9f00db82695ba72c1f2bd14855f76) | MIT | 9 KiCad 10 PCBs, 14 sheets; includes 4-layer 400 V dual-active bridge (2.2 MB), buck, boost, DC motor controller and topology notes. Retain lethal-voltage warnings. |
| A22 | [pollen-robotics/elec_Poulpe_2d](https://github.com/pollen-robotics/elec_Poulpe_2d/tree/5e51c0f28ae9aa3106cba077602d2e8df75e9215) | Apache-2.0 | 4-layer KiCad 7 PCB, 7 sheets; dual-axis Reachy 2 motor controller. |
| A23 | [pollen-robotics/elec_Ventouse_3d](https://github.com/pollen-robotics/elec_Ventouse_3d/tree/8e709d76ccdcb375b9aca04505ab1c88053b39d6) | Apache-2.0 | 4-layer KiCad 9 PCB, 4 sheets; 24 V power distribution board for three BLDC drives. |
| A24 | [pmatecki97/linear-lab-psu-0-30v-3a](https://github.com/pmatecki97/linear-lab-psu-0-30v-3a/tree/3e73d85216523c99861ef4eda9b9acf1732c07b8/hardware) (`hardware/`) | CERN-OHL-P-2.0 | 2-layer KiCad 10 PCB, 1 sheet; 0-30 V / 3 A CV/CC linear bench supply with bench verification. Exclude vendor LTspice models. |
| A25 | [PionixPublic/reference-hardware](https://github.com/PionixPublic/reference-hardware/tree/0a9f9c9bd2c6b347671518fcea7e06e2410d8df6/Yak) (`Yak/` only) | CERN-OHL-P-2.0 | 4-layer KiCad 6 EV-charging CM4 carrier (`everestCM4.kicad_pcb`). `Yeti/` held separately. |
| A27 | [variegated-coffee/open-lcc-board](https://github.com/variegated-coffee/open-lcc-board/tree/dc47c11ebf2815d58ac2e4f2d886cb49d84bbee9) | CERN-OHL-P-2.0 | 4-layer KiCad 7 board plus R2B-to-R2C leakage (0.6 mA) and 18.7 k-ohm pulldown errata. Exclude standalone SnapEDA footprints; mark R2C unverified. |
| A28 | [sedlak477/owl-hardware](https://github.com/sedlak477/owl-hardware/tree/b7cf3bf0bf1c370481731e502b2fe8102914aab3/pcb/controller/src) (`pcb/controller/src/`) | CERN-OHL-P-2.0 | 4-layer KiCad 10 PCB, 6 sheets; RP2354 + BLDC + USB hub with documented v1.0.0 errata. Exclude standalone SnapEDA models. |

### 2. Precision analog, mixed-signal and test instrumentation

| Rank | Source and scope | License | Verified artifacts and engineering signal |
|---|---|---|---|
| A5 | [drandyhaas/HaasoscopePro](https://github.com/drandyhaas/HaasoscopePro/tree/7932cb1acdad7f706d55f05e5d71010db31d6646/adc%20board/Kicad) (`adc board/Kicad/`) | MIT | **10-layer** KiCad 9 PCB, 16 sheets; 3.2 GS/s 2 GHz oscilloscope ADC + FPGA front end. Exclude software/firmware. |
| A6 | [EEVengers/ThunderScope](https://github.com/EEVengers/ThunderScope/tree/cbcece0018b1c86109eba6a193d4ebe7c6f52e0a/Hardware) (`Hardware/`) | MIT | 5 KiCad 9 PCBs (6-layer 22.8 MB Rev5.3 oscilloscope mainboard + two 4-layer PCIe interposers + endcaps), 18 sheets. Exclude software/gateware. |
| A21 | [antmicro/ict-baseboard](https://github.com/antmicro/ict-baseboard/tree/181d6ed7d2d9dfb358dd2b64046e3debdf4ee9ac) | Apache-2.0 | 4-layer KiCad 9 PCB, 9 sheets; in-circuit test baseboard with ADC channels and fixture interface. |
| A26 | [fossasia/pslab-hardware](https://github.com/fossasia/pslab-hardware/tree/c9d668747cf6cb6dd6fb204b8ea2e61044dfdfcc/schematics) (`schematics/`, `pslab-v6`) | Apache-2.0 | 4-layer KiCad 7 PCB; portable multi-instrument (oscilloscope, waveform generator, programmable sources). Exclude `archives/`. |
| A30 | [i2cjak/Quad_Power_Profiler](https://github.com/i2cjak/Quad_Power_Profiler/tree/06921f647a34a17271e835d2c900a063be787716/boards/quad_power_profiler) | CERN-OHL-P-2.0 | 4-layer KiCad 10.99 PCB, 8 sheets; 4-channel 200 nA-1 A current profiler + ngspice. Mark **simulated/unbuilt**; exclude TI models and LLM review docs. |
| A34-A41 | Protocentral hardware-only AFE suite (8 repos: `pulse` 6-layer, `ads1262` 32-bit ADC, `ads1293` 24-bit ECG, `easyemg`, `easyecg`, `fdc2214` LC-tank, `st1vafe3bx`, `tmf8829`) | CERN-OHL-P-2.0 (hardware only) | 8 KiCad 9/10 boards with zero proprietary PCB notices. Strictly exclude `CC-BY-SA-4.0` documentation, MIT firmware and vendor PDFs on `ads1262` and `ads1293`. |

### 3. RF, high-speed multi-layer (4 to 14 layers) and aerospace hardware

| Rank | Source and scope | License | Verified artifacts and engineering signal |
|---|---|---|---|
| A7 | [antmicro/polarfire-som](https://github.com/antmicro/polarfire-som/tree/1c787f6b8bb91cfc65c87a11866b2d13cb3f11a0) | Apache-2.0 | **14-layer** KiCad 9 PCB, 18 sheets; PolarFire MPFS250T FPGA SoM with LPDDR4, PCIe, MIPI. |
| A8 | [antmicro/rdimm-ddr4-tester](https://github.com/antmicro/rdimm-ddr4-tester/tree/e7c85ebc9eb35645a6c467b0362270a5792d2726) | Apache-2.0 | **12-layer** KiCad 7 PCB, 12 sheets; Kintex-7 data-center DDR4 RDIMM test platform. |
| A9 | [sukrucankilic/vmum-v6x](https://github.com/sukrucankilic/vmum-v6x/tree/c994f27b51086e5d0f1101507162d55bdb2cc00b/hardware) (`hardware/`) | CERN-OHL-P-2.0 | **8-layer** KiCad 10 HDI flight controller with microvias and buried vias, 8 sheets (FMUv6X form factor; not flight-qualified). |
| A10 | [antmicro/signal-integrity-test-board](https://github.com/antmicro/signal-integrity-test-board/tree/de0b5922c372481bb146cbd1d0a9f3b7e97c124a) | Apache-2.0 | 4-layer KiCad 6 SI test board: stripline, differential pairs, stubs, layer transitions and meanders. |
| A11-A20 | 10 additional Antmicro high-speed boards (`kintex-410t` 10L, `osm-l-bmc-som` 10L/31 sheets, `dc-scm-osm-l-carrier` 10L/22 sheets, `kria-k26` 8L, `com-express-7` 8L 10GbE SFP+, `jetson-orin` 8L, `lpddr4-test-board` 8L, `sdi-mipi-video-converter` 8L, `thunderbolt-gpu-adapter` 6L, `cm4-baseboard` 6L) | Apache-2.0 | Dense multi-layer BGA escape, DDR3L/LPDDR4, PCIe, 10GbE SFP+, Thunderbolt 3, MIPI and PoE/USB-PD. Keep publisher grouped in family splits to prevent train/eval leakage. |
| A29, A31-A33 | [id8-engineering/seven-hardware](https://github.com/id8-engineering/seven-hardware/tree/01a557e1362c067f06497e4bf2df30712eb4dbf0/kicad) (4L, 20 sheets, nRF9151 cellular IoT), [mawson-rovers/hestia](https://github.com/mawson-rovers/hestia/tree/634fe1b7242a8bc727e9a34e46232a4b1fe3fc22/hestia-pcb) (4L CubeSat payload), [AlbertaSat/BIRDS-X_PCB](https://github.com/AlbertaSat/BIRDS-X_PCB/tree/35e910fb2dd42f2e07fa4339f5e6d5262d80466f/BIRDS-X-PCB) (4L CubeSat APRS/RF, excl. `lib/`), [SpaceTeam/STS1_COBC_HW](https://github.com/SpaceTeam/STS1_COBC_HW/tree/3bf003af2112fde71e3c6eb2dae54330a897630f) (4L CubeSat OBC/RF, excl. `SpaceteamLib/`) | CERN-OHL-P-2.0 / MIT / CC-BY-4.0 | Cellular RF, satellite power/latch-up protection and CubeSat telemetry layouts. |

### 4. Open-source SPICE, analog synthesis and open-silicon PDK corpora

| Rank | Source | License | Verified artifacts and role |
|---|---|---|---|
| A42 | [CODA-Team/AnalogGym](https://github.com/CODA-Team/AnalogGym/tree/0a9d1390ade361e2b4a2d33181e22367edbb8afc) | BSD-3-Clause | 30 analog topologies (16 `.cir`, 4 `.sp`, 12 `.spice`) across 5 classes with sizing testbenches. |
| A43 | [analog-ml/CircuitGenome](https://github.com/analog-ml/CircuitGenome/tree/984d26db35be728b2b969184aaf1da8a7778e3b8) | MIT | Modular analog SPICE + YAML block generator (19 `.spice` templates; 100,000+ programmatic topologies). |
| A44 | [ALIGN-analoglayout/ALIGN-public](https://github.com/ALIGN-analoglayout/ALIGN-public/tree/8d3cc2e9aa5511315203eb5cbfd00d2c88fdbd18) | BSD-3-Clause | 1,177 `.sp` analog netlists and symmetry/matching constraint decks. |
| A45 | [IHP-GmbH/IHP-Open-PDK](https://github.com/IHP-GmbH/IHP-Open-PDK/tree/e73adb4045731ddec21634146d536380057f6a26) | Apache-2.0 | 130 nm BiCMOS analog/RF PDK with 227 `.sp`, 4 `.spice` and 459 `.sch` files. Check Verilog-A model notices separately. |
| A46-A53 | [idea-fasoc/OpenFASOC](https://github.com/idea-fasoc/OpenFASOC/tree/426c17025c7c01d6e7d4d259fb7f9e7d741cc5c4) (56 SPICE files), `openfasoc-tapeouts`, SkyWater `sky130_fd_pr` (1,232 `.spice`) and `sky130_fd_sc_hd` (437 `.spice`), `iic-jku/analog-circuit-design` (50 `.sch`), `xschem_sky130`, `SKY130_OpAmp`, `bandgapReferenceCircuit` | Apache-2.0 | Verified open-silicon SPICE device models, LDO/temp-sensor/op-amp/bandgap blocks and simulation course notebooks. |

### 5. Commercial-weight-safe PCB routing and circuit-diagram ML datasets (Tier B)

| Rank | Source | License | Verified artifacts and boundaries |
|---|---|---|---|
| B1 | [tscircuit/dataset-srj24](https://github.com/tscircuit/dataset-srj24/tree/4adde71764520315816b37cd65780aaec898a71a/kicad_pcb) (`sample001`-`sample020` only) | Apache-2.0 (boards/data) + MIT (code) | 20 pinned Antmicro KiCad PCBs (17 new vs Round 1) paired with Circuit JSON and Simple Route JSON. **Strictly exclude TI samples `021`-`026`.** |
| B2 | [tscircuit/dataset-srj16-bga-breakouts](https://github.com/tscircuit/dataset-srj16-bga-breakouts/tree/e8b2e70e1f50a0dba3ad977e140766f53b9b75fb) | MIT | 200 synthetic centered-BGA-to-board-edge routing problems (204 `.tsx` + SRJ). |
| B3 | [tscircuit/dataset-srj19](https://github.com/tscircuit/dataset-srj19/tree/c1206f3901d7c2d626733f7937e00b753e15f5ed) | MIT | 200 synthetic BGA breakout problems with opposite-layer passive keepouts (204 `.tsx` + SRJ). |
| B4 | [WayneGuo0011/Knossos](https://huggingface.co/datasets/WayneGuo0011/Knossos/tree/2f4987603749972fbbc0620b7139e50d42be8192) (circuit subset) | CC-BY-4.0 (data) + MIT (code) | 3,000 train + 200 test procedurally rendered circuit diagrams and graph annotations (`LICENSE-DATA.txt` + `LICENSE-CODE.txt`). Keep test split sealed. |
| B5 | [tscircuit/dataset-zero-obstacle-high-density-z01](https://github.com/tscircuit/dataset-zero-obstacle-high-density-z01/tree/ee374d8dd29d7c44012d4a2b5ccac833563f488b) | MIT | Procedural high-density zero-obstacle PCB routing generator for synthetic Tier 2 pre-training. |

### 6. Hardware-as-code, design review and ERC/DRC verification fixtures

| Rank | Source | License | Verified artifacts and training signal |
|---|---|---|---|
| A54 | [atopile/packages](https://github.com/atopile/packages/tree/38e6b64baece2ec1dcaffbfa1715763b06d3e597/packages) (first-party MIT modules) | MIT | 1,795 `.ato`, 422 KiCad 9 `.kicad_pcb`, 392 `.kicad_pro`; parametric circuit modules with unit/tolerance assertions. Audit per-package footprints. |
| A55 | [BerkeleyHCI/PolymorphicBlocks](https://github.com/BerkeleyHCI/PolymorphicBlocks/tree/3a16864c0b2016176d13314ff3fee8c7eee3df3a) | BSD-3-Clause | 50 `.kicad_sch`, 48 `.kicad_pcb`, 32 `.kicad_pro` plus hierarchical Python subcircuit generators and component-sizing calculation tests. |
| A56 | [atopile/atopile](https://github.com/atopile/atopile/tree/619eda7f777558a3e500dbad9cc2941712881495) | MIT | Compiler, constraint language, 50 `.ato`, 10 `.kicad_pcb` and 2 `.kicad_sch` examples. |
| A57 | [Cimos/kicad-druid](https://github.com/Cimos/kicad-druid/tree/8af046d6a1839320a360a4b6790ac11eb27a78ae) | MIT | Custom fab rule generators and 4-layer JLCPCB test board with 36 labeled pass/fail DRC features; recompute outcomes under current KiCad rules. |
| A58 | [azonenberg/pcb-checklist](https://github.com/azonenberg/pcb-checklist/tree/70d8b77d07f7e559a887baf14a22113f4855f2f5) | BSD-3-Clause | Engineer-authored schematic and PCB layout sign-off checklists. |
| A59-A73 | `vul-os/sirboard` (107 small KiCad boards, MIT/Apache, unverified ERC/DRC), `devbisme/skidl` (MIT), `google/pcbdl` (Apache-2.0), `tscircuit/core` (2,316 `.tsx`, MIT), `tscircuit/circuit-json-to-kicad` (MIT excl. KiCad-derived fixtures), `circuit-synth/circuit-synth` (60 `.kicad_sch`/26 `.kicad_pcb`, MIT), `szymontex/codeyourpcb` (MIT/Apache), `attahiruj/kicad-evaltor` (MIT), `takzen/pcb-inspector` (MIT deterministic layer), `panyam/agni` (Apache-2.0 engine only), `2AMLogic/kicad-tools` (MIT authored tests only), `Y-Watanabe11/pcb-guardrails` (MIT synthetic Gerber/drill faults), `nicschn93/MLC4P` (`docs/`+`data/` CC-BY-4.0 only, excl. CERN-OHL-S hardware), `badboyrio/pcb-design-review-checklist` (42 checks, CC-BY-4.0 in README), Jakob Kastelic Agentic PCB Review Checklist (`embd.cc`, CC-BY-4.0) | MIT / Apache-2.0 / BSD-3-Clause / CC-BY-4.0 | Structured netlist IRs, programmatic review rules, fabrication-output fault injection, and permissive review checklists. |

## Licensing traps and exclusions avoided

| Source | Disposition | Verified reason |
|---|---|---|
| `LibreSolar/bms-c1` | Exclude (`false`) | Hardware is `CERN-OHL-W-2.0` (weakly reciprocal), embedded in PCB. |
| `LibreSolar/mppt-2420-lc`, `llange/openinverter-hw-mainboard-mini`, `pixhawk/hardware` | Exclude (`false`) | Share-alike (`CC-BY-SA-4.0` / `CC-BY-SA-3.0`); PX4 BSD software does not cover Pixhawk hardware. |
| `owntech-foundation/TWIST`, `mfiumara/pcb-routing-benchmark`, `nicschn93/MLC4P` (`hardware/`) | Exclude (`false`) | Strongly reciprocal `CERN-OHL-S-2.0`. |
| `jankae/LibreVNA` | Exclude (`false`) | `GPL-3.0` covering 6-layer KiCad VNA hardware. |
| `BerkeleyLab/Zest`, `eez-open/modular-psu`, `pulp-bio/MAGIE`, `thingsapart/pcbdc` | Exclude (`false`) | Outside permissive allowlist (`CERN-OHL-1.2`, `TAPR-OHL-1.0`, `SHL-0.51`, `MPL-2.0`). |
| `Arcadia-2026/analog-design-bench`, `LiixT/BeyondDRC` | Exclude (`false`) | Benchmark content is `CC-BY-NC-4.0` plus no-training request. |
| `anonymous-submission042/RFSchemBench` | Exclude (`false`) | Claimed permissive tier mixes `GPL-2.0`, `GPL-3.0` and `CERN-OHL-S`, plus 90 `CC-BY-NC-SA` rows. |
| `AbijahKaj/kicad-netlist-sft-dataset` | Exclude (`false`) | ~100k rows scraped from LTspice and GitHub without upstream rights clearance; no standalone `LICENSE`. |
| `esunalabs/realpcb`, `arx-lab/deeppcb`, `punkfab/pcb-corpus` | Exclude (`false`) | Explicit no-training canary (`realpcb`) or mixed copyleft/NC upstream board aggregates. |
| `ARYA-mgc/3phase-bldc-driver-pcb` | Hold (`null`) | MIT license, but `rane.kicad_pcb` is a 78-byte empty stub. |
| `PionixPublic/reference-hardware` (`Yeti/`) | Hold (`null`) | Embedded `"Copyright 2016 Accelerated Designs. All rights reserved."` footprints in `Yeti/yeti.kicad_pcb`. |
| `odriverobotics/ODriveHardware`, `sinara-hw/Kasli` | Hold (`null`) | Altium-only sources (zero KiCad files); Sinara also lacks permissive KiCad hardware grant. |
| `microsoft/SchGen_dataset`, `hardware-fab/theia`, `LOADBench (Zenodo 21759759)` | Hold (`null`) | Missing standalone data `LICENSE` files on HF (`SchGen` also cites share-alike references; `theia` template rights unclear) or unlicensed companion scripts (`LOADBench-Scripts`). |

## Mapping sources to HyperRoute's local AI tiers

- **Tier 1 retrieval (item 624):** Index verified multi-sheet schematics, stackups, BOM/part
  allocations and permissive design checklists (`bms-cmu-bq79616`, `moteus`, `POWER-ELECTRONICS-LIB`,
  `HaasoscopePro`, `ThunderScope`, `antmicro/*`, `azonenberg/pcb-checklist`, `42pt-checklist`,
  `MLC4P/docs`). Filter by `training_approved` and family ID before vector or graph search.
- **Tier 2 neural placement, routing and congestion guidance (items 626 to 631):** Pre-train on
  synthetic BGA/high-density routing (`srj16`, `srj19`, `z01`), then train/evaluate on real
  4-to-14-layer boards (`polarfire-som`, `rdimm-ddr4-tester`, `kintex-410t`, `HaasoscopePro`,
  `ThunderScope`, `moteus`, `bms-cmu-bq79616`, `vmum-v6x`, `signal-integrity-test-board`, and the
  20 Apache-2.0 boards in `srj24`). Split strictly by publisher/project family so Antmicro carriers
  or Protocentral AFEs never straddle train and sealed evaluation sets.
- **Tier 3 circuit-advisor LoRA and DPO (items 632 and 633):** Pair mechanism-backed revision diffs
  (`open-lcc-board` R2B-to-R2C, `moteus` `c1` r1.0-to-r1.2, `owl-hardware` v1.0.0 errata), explicit
  ERC/DRC contrast fixtures (`kicad-druid`, `kicad-evaltor`, `pcb-inspector`, `agni`, `kicad-tools`,
  `pcb-guardrails`), permissive review guides (`pcb-checklist`, `embd.cc`, `MLC4P/docs`), and
  SPICE-backed analog blocks (`AnalogGym`, `CircuitGenome`, `ALIGN-public`, `IHP-Open-PDK`,
  `OpenFASOC`, `iic-jku/analog-circuit-design`). Label constructed DPO pairs separately from
  authentic revision history, and keep GitHub issue/PR comments out of the corpus.
- **Phase BZ Prompt-to-PCB synthesis:** Supervise requirement-to-interface-to-netlist-to-layout
  pipelines using parametric hardware-as-code sources (`atopile/packages`, `PolymorphicBlocks`,
  `atopile/atopile`, `skidl`, `google/pcbdl`, `tscircuit/core`, `circuit-json-to-kicad` original
  tests, `circuit-synth`, `codeyourpcb`), `Knossos` circuit-graph visual comprehension, and real
  spec-to-board pairs (`dual-synchronous-buck-converter`, `linear-lab-psu-0-30v-3a`,
  `POWER-ELECTRONICS-LIB`, `bms-cmu-bq79616`). Always validate generated outputs independently with
  ERC, connectivity checks, KiCad DRC and SPICE rather than trusting repository claims.
