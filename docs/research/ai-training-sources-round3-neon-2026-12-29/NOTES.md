# Round 3 multi-domain AI training sources (non-GitHub forges, physics datasets, public-domain handbooks and ECO corpora)

**29 December 2026.** This Round 3 deep-research sprint extends the
[Round 1](../ai-training-circuits-2026-12-29/NOTES.md) and Round 2
([Codex](../ai-training-sources-round2-codex-2026-12-29/NOTES.md),
[Neon](../ai-training-sources-round2-neon-2026-12-29/NOTES.md)) training-source audits from base
commit `035be480f85707aac9e57741910a5406f0a83a66` (`origin/merge-train-28`). Every entry in
[new_sources_manifest.json](new_sources_manifest.json) was checked programmatically against all
180 previously cataloged owners, 557 repository identifiers, prior DOIs, and 140 benchmark boards
in `bench/corpus/` with **zero overlap**. Every row carries `"training_approved": false` pending
Item 625 owner review.

## Research record

Four Parallel CLI runs used `parallel-cli research run --processor ultra --text`. The archived
reports keep CLI Markdown verbatim with only CRLF normalized to LF. These run IDs and SHA-256
digests identify the archived inputs and outputs:

- [Prompt 1](PROMPT-01.txt) (`7942e47fa3a9e8d978aa7a655bc3630d7a46855e77ae2a93eb9cf3eb1eb7b09b`)
  and [report 1](REPORT-01.md) (`e43db7986b35309578b4ec14ca67ce791b58c7f233d82ed49c37227db9c580f1`):
  Track 1 scientific labs, national-lab/CERN OHWR forges, non-GitHub forges (GitLab, Codeberg,
  OSHWA), consortia, space/rocketry and industrial hardware.
  Run `trun_a9856c0370424028a4cac06744cc0435`.
- [Prompt 2](PROMPT-02.txt) (`c940affabeaad2c8551aec5f7b43d66e8b1ae590ec7f60d19be23fd7b3f806fd`)
  and [report 2](REPORT-02.md) (`833050f23d45e1b78f7843bd5df48efb59f77a899fb074284df6828da12b7bfc`):
  Track 2 Zenodo, Figshare, Harvard Dataverse, Mendeley, Hugging Face and GitHub multi-domain
  physics datasets (Touchstone S-parameter VNA, PCB thermal, EMC chamber/near-field, planar
  magnetics and academic circuit/PCB benchmarks).
  Run `trun_a9856c03704240288a0eed3b48f94a00`.
- [Prompt 3](PROMPT-03.txt) (`a8ff463fc839c223280cbf21a0400177c182f978c2fdfd916b04107056f94644`)
  and [report 3](REPORT-03.md) (`f00116b932a2f8fff561213f6b6a7b41f7325843f0abdc51640cd3f46c41214d`):
  Track 3A U.S. Government public-domain engineering standards/handbooks (NASA NTRS, DoD ASSIST,
  NIST, FCC KDB) and genuinely `CC-BY-4.0` EE textbooks and worked lab manuals.
  Run `trun_a9856c0370424028b74857064c6453af`.
- [Prompt 4](PROMPT-04.txt) (`5178b46627d7896a67c57dda670350f73c95167c3f03aa0ade8db3d1454604f4`)
  and [report 4](REPORT-04.md) (`e9fab7b6c41801ceb3c59a75a611294c99d9d83fa2b476a766b090c589b83333`):
  Track 3B real-world multi-revision hardware ECO / Rev-A-to-Rev-B bring-up errata and structured
  schematic/PCB review rulebases.
  Run `trun_a9856c03704240289f33be8326461fd6`.

We complemented the four Parallel CLI runs with direct API scouting and primary-source verification
on 29 December 2026 across GitHub, `gitlab.awi.de`, `gitlab.com`, `gitlab.cern.ch`, Zenodo,
Hugging Face, NASA NTRS, NIST, Mendeley, OSHWA and open-textbook publishers: pinning exact commit
SHAs or DOIs, reading full `LICENSE` headers, inspecting KiCad board copper-layer counts, file
versions and embedded proprietary-footprint notices, and checking NTRS copyright determination
flags. We did not download bulk archives, execute third-party scripts, simulate circuits or train
models.

## Primary-source verification catches that corrected raw leads

1. **CERN-OHL-P vs CERN-OHL-S preamble trap caught live:** The CERN-OHL-S-2.0 preamble mentions
   `"CERN-OHL-P (permissive)"` before stating `"this licence, CERN-OHL-S (strongly reciprocal)"`.
   Reading line 1 of every CERN-OHL file caught **`oresat/oresat-c3-hardware`** as
   `CERN-OHL-S-2.0` (excluded) and confirmed **`Allegra42/ZEReader-KiCad`** and
   **`thorstenmaly/OpenPCBLGR`** as `CERN-OHL-S-2.0` (excluded), while verifying 11 genuinely
   permissive `CERN-OHL-P-2.0` hardware repositories.
2. **Hidden cross-round duplicates caught:** Hugging Face **`gcSniper2/analog-circuits-sky130`**
   carries the exact `LICENSES/LICENSE-AnalogGym`, `LICENSE-AnalogToBi`, `LICENSE-OCB` and `NOTICE`
   files of Round 1's `pphilip/analog-circuits-sky130` (excluded as duplicate). Inside
   **`Open-Power-Electronics/OpenPE`**, `examples/battery-balancer/battery-balancer.kicad_pcb`
   matches Round 2's `bms-cmu-bq79616-hardware` (8 layers, 198 footprints, 1,320 segments) and is
   strictly excluded from `OpenPE`'s scope while keeping `docs/DESIGN-RULES.md` and non-duplicate
   power converters (`llc-converter` 4L/1,129 vias, `active-clamp-forward` 4L, `bldc-inverter` 4L,
   `emc-flyback` 2L).
3. **Misleading Hugging Face slug caught:** **`electron-rare/kicad9plus-permissive`** declares
   `license:cc-by-sa-4.0` in its dataset card despite `"permissive"` in the repository name
   (excluded).
4. **Live upgrades where reports lacked full tree counts:** Direct inspection verified
   **`chipsalliance/rocket-pcb`** `fpga_candelabra` as a **12-layer KiCad 10** board (plus 4
   companion boards and 43 sheets, 0 proprietary hits), **`CameraNexus/sitina1`** as **7 KiCad 8
   PCBs** (including two 6-layer sensorboards) and 45 sheets under `CERN-OHL-P-2.0` hardware / `MIT`
   software, **`rmskkn/better_erc`** as **53 KiCad 9/10 PCBs and 814 `.kicad_sch` rule fixtures**,
   **`gitlab.awi.de/osbk/hardware-modules/{i1,i2}`** as **4-layer KiCad 9** boards with 6 sheets
   each under `CERN-OHL-P-2.0`, and **`scikit-rf/scikit-rf`** as containing **304 Touchstone `.sNp`
   files** under `BSD-3-Clause`.
5. **Standalone-license discipline enforced on Hugging Face and U.S. Gov records:** Following Round
   2, HF datasets lacking a standalone `LICENSE` file (`Jerry1030/RFBench`,
   `vikilee9/pcb-near-field-emi`) are placed in **Hold** (`redistributable_weights: null`), whereas
   `clanoman/hotspot-chiplet-floorplan-thermal` carries a verified standalone `LICENSE-DATA` file
   (`CC-BY-4.0`). On NASA NTRS, we verified `distribution=PUBLIC`,
   `determinationType=GOV_PUBLIC_USE_PERMITTED`, `containsThirdPartyMaterial=false` and
   `belongsToContractor=false` directly via the NTRS API; records acknowledging uncited external
   material (`NTRS 20220006584`) and DoD/NIST/FCC collections pending per-author/third-party
   screening remain in **Hold**.
6. **AI-assisted and known-defect provenance preserved:** `teklabsdigital/hw-obd2-dongle` notes
   human-directed Claude Code generation (exclude from sealed human holdouts), `Polaris` reports 24
   unconnected items in its published check, `MSzalawiga/Payload-Control-Board` documents swapped
   I2C lines and overheating stepper drivers, and `OpenServoCore` marks `osc-dev-v006` Rev 3A
   unvalidated.

## Inventory summary

[new_sources_manifest.json](new_sources_manifest.json) records **91 audited net-new entries** with
zero overlap against Round 1, Round 2 (Codex and Neon), and `bench/corpus/`:

- **65 verified permissive candidates** (`redistributable_weights: true`: **43 Tier A**,
  **22 Tier B**) spanning non-GitHub institutional forges (`gitlab.awi.de`, `gitlab.com`), consortia
  (`CHIPS Alliance`), aerospace/industrial/medical/camera/motor boards, Touchstone VNA & EMC
  chamber datasets, Zenodo multi-physics benchmarks, U.S. Gov public-domain NASA technical records,
  `CC-BY-4.0` EE textbooks/lab manuals, multi-revision ECO boards and structured review rulebases.
- **11 holds** (`redistributable_weights: null`, `priority: 0`) pending standalone license files,
  per-author/figure federal copyright screening, or OSHWA/README license reconciliation.
- **15 explicit exclusions** (`redistributable_weights: false`, `priority: 0`) quarantined for
  `CERN-OHL-S-2.0`, `CERN-OHL-W-2.0`, `CERN-OHL-1.2`, `MPL-2.0`, `CC-BY-SA-4.0`, `CC-BY-NC-4.0`,
  `CC-BY-NC-SA-4.0`, Design Science License, non-commercial institutional terms, or prior-round
  duplication.

## Top 25 net-new high-impact training sources

Ranked by domain diversity, training utility across HyperRoute `v4`/`v5` tiers, and verified
license cleanliness (every entry has `training_approved: false` pending Item 625):

| Rank | Source (pinned revision / DOI) | Track | License | Primary training utility | Verified artifacts and key notes |
|---:|---|---|---|---|---|
| 1 | [chipsalliance/rocket-pcb](https://github.com/chipsalliance/rocket-pcb/tree/404b988b5e0037e9e4db64362708f61d7dc5e0d4) (`404b988b5e`) | Track 1 | Apache-2.0 | Tier 2 Routing/Placement; Tier 3 SI/PDN | 5 KiCad 8/10 PCBs (12L `fpga_candelabra` XCVU13P/DDR4/FMC/PCIe, 6L/4L/2L mezzanines), 43 sheets, 0 proprietary hits. |
| 2 | [gitlab.awi.de/osbk/hardware-modules/i1](https://gitlab.awi.de/osbk/hardware-modules/i1/-/tree/2111843b7b0d41166591535a85ba6c17e48f266a/electronics/kicad) (`2111843b7b`) | Track 1 | CERN-OHL-P-2.0 | Tier 2 Routing/Placement; Tier 3 Mixed-Signal | Alfred Wegener Institute non-GitHub GitLab; 4L KiCad 9, 6 sheets, OSHWA `DE000169`, 0 proprietary hits. |
| 3 | [gitlab.awi.de/osbk/hardware-modules/i2](https://gitlab.awi.de/osbk/hardware-modules/i2/-/tree/acbd8da0381d7169764606bcb9293086659a3bae/electronics/kicad) (`acbd8da038`) | Track 1 | CERN-OHL-P-2.0 | Tier 2 Routing/Placement | AWI non-GitHub GitLab; 4L KiCad 9 digital sensor module, 6 sheets, OSHWA `DE000170`; group with `i1`. |
| 4 | [CameraNexus/sitina1](https://github.com/CameraNexus/sitina1/tree/3bd8704d12f13b982a944fc6a0c6a64c56a0e6e7/hardware) (`3bd8704d12`) | Track 1 | CERN-OHL-P-2.0 (hw) / MIT (sw) | Tier 2 Routing/Placement; Tier 3 High-Speed/Analog | Full-frame CCD camera (Zynq-7010/DDR3/AD9990); 7 KiCad 8 PCBs (two 6L sensorboards, two 4L I/O), 45 sheets; exclude vendor 3D models. |
| 5 | [soccentric-polaris/Polaris-Hardware-Reference-Design](https://github.com/soccentric-polaris/Polaris-Hardware-Reference-Design/tree/66b83bb0573995cb9c074a4f9d50148b787f669b/Electrical%20Design/kicad) (`66b83bb057`) | Track 1 | CERN-OHL-P-2.0 | Tier 2 Routing/Placement; Tier 3 Industrial/Isolation | 6L KiCad 10 RZ/G2L SMARC carrier with isolated CAN-FD/RS-485/IO-Link, 13 sheets; retain 24-unconnected-item metadata flag. |
| 6 | [ziteh/moco](https://github.com/ziteh/moco/tree/e0caae57620b27849c37be440ef099a48228e296/hardware) (`e0caae5762`) | Track 1 | CERN-OHL-P-2.0 | Tier 2 Routing/Placement; Tier 3 Power/Motor | 7 original PMSM/BLDC motor boards (2L/4L KiCad 7/8, 28 sheets); strictly exclude `moco-rd501` (ODrive derivative). |
| 7 | [NCSU-High-Powered-Rocketry-Club/FIRM-KiCad](https://github.com/NCSU-High-Powered-Rocketry-Club/FIRM-KiCad/tree/748246e7b31868cf1fb45269923564c97797d31e) (`748246e7b3`) | Track 1 | MIT | Tier 2 Routing/Placement; Tier 3 Aerospace/Multi-Rev | 8L KiCad 10 flight IMU across multi-revision `FIRM v1.0` & `v2.0` (0 proprietary hits; exclude `v1.1` SnapEDA refs). |
| 8 | [teklabsdigital/hw-obd2-dongle](https://github.com/teklabsdigital/hw-obd2-dongle/tree/aba956370e5b546b3e1a9d414cf8d8102ef616fc/hardware) (`aba956370e`) | Track 1 | CERN-OHL-P-2.0 (hw) / CC-BY-4.0 (docs) | Tier 3 Circuit/SPICE/Tool-Calling; Datasheet/RF/EMC | 4L KiCad 10 BLE + CAN-FD dongle, 4 sheets, 3 SPICE files, OSHWA `AU000024`; mark AI-assisted, exclude from human holdouts. |
| 9 | [COSMIIC-Community/Externals-WL-Hardware](https://github.com/COSMIIC-Community/Externals-WL-Hardware/tree/7a79a92b425251225d76dc67f304f4d8751f6025/PCB/KiCAD) (`7a79a92b42`) | Track 1 | CERN-OHL-P-2.0 | Tier 2 Routing/Placement; Datasheet/RF/EMC | 4L KiCad 8 medical implantable-external wireless link PCB, 3 sheets, 0 proprietary hits. |
| 10 | [gitlab.com/RaithChr/lavarand-trng](https://gitlab.com/RaithChr/lavarand-trng/-/tree/e58b0cb031214e4439bfeb31e39d8242c44bb96e) (`e58b0cb031`) | Track 1 | MIT | Tier 2 Routing/Placement; Tier 3 Analog | Non-GitHub GitLab.com; KiCad 9 dual avalanche-noise hardware TRNG with RP2350; exclude firmware fonts. |
| 11 | [FrameworkComputer/ExpansionCards](https://github.com/FrameworkComputer/ExpansionCards/tree/2904a95d6033b4444a2a0b4bf2f171b235cf1a4d) (`2904a95d60`) | Track 1 | CC-BY-4.0 | Tier 2 Routing/Placement; DFM/Mechanical | 3 commercial laptop modular USB-C KiCad PCBs; preserve attribution, exclude trademarks. |
| 12 | [scikit-rf/scikit-rf](https://github.com/scikit-rf/scikit-rf/tree/280c1eed54090be16a2173bb20e3144a008256dc) (`280c1eed54`) | Track 2 | BSD-3-Clause | Datasheet/RF/EMC; Tier 3 Tool-Calling | **304 verified Touchstone `.sNp` files** plus VNA calibration, de-embedding and transmission-line scripts. |
| 13 | [TerayTech/microstrip_filters](https://github.com/TerayTech/microstrip_filters/tree/1ae960799e08d47459cc4992727e3059417d9a73) (`1ae960799e`) | Track 2 | MIT | Datasheet/RF/EMC; Tier 3 RF Grounding | Fabricated RO4350B microstrip LPF/BPF Gerbers paired with **measured VNA `.s2p`** Touchstone files. |
| 14 | [StanlayK/emc-shielding-data](https://github.com/StanlayK/emc-shielding-data/tree/1876716c2b03d14041fd46b80e657a334e733b56) (`1876716c2b`) | Track 2 | CC-BY-4.0 (`CITATION.cff`) / MIT | Datasheet/RF/EMC; Tier 3 EMC Grounding | Tomas Bata University VIRC & GTEM chamber EMC shielding campaigns across 6 two-layer PCB shield variants + S-parameters. |
| 15 | [OpenFLRC v1.0](https://zenodo.org/records/21159006) (`10.5281/zenodo.21159006`) | Track 2 | CC-BY-4.0 | Datasheet/RF/EMC; Tier 3 RF Grounding | 4.94 GB Zenodo archive pairing 2.4 GHz SX1280 transceiver PCB design with NanoVNA Touchstone & TinySA validation. |
| 16 | [47 mT MRI RF Receive-Path Tuning](https://zenodo.org/records/23736410) (`10.5281/zenodo.23736410`) | Track 2 | CC-BY-4.0 | Datasheet/RF/EMC; Tier 3 Circuit/SPICE/Tool-Calling | 13 Zenodo files pairing `PCB-TM-KiCad-Project.zip` + Gerbers with `SmithSimulationTopologyRange.py` and `SHA256SUMS.txt`. |
| 17 | [Multilayer Planar Windings](https://zenodo.org/records/21762502) (`10.5281/zenodo.21762502`) | Track 2 | CC-BY-4.0 | Tier 3 Physics/Power Magnetics | 10,110 core + 1,124 OOD simulated + 55 measured PCB planar inductor winding geometry-to-inductance records. |
| 18 | [PCB Thermal Modelling for Sealed Enclosures](https://zenodo.org/records/25738407) (`10.5281/zenodo.25738407`) | Track 2 | CC-BY-4.0 | Tier 3 Thermal Physics | Published 2026-12-29; verified numerical PCB junction-temperature and convection-correlation data + Python code. |
| 19 | [clanoman/hotspot-chiplet-floorplan-thermal](https://huggingface.co/datasets/clanoman/hotspot-chiplet-floorplan-thermal/tree/cee926f265df771535bb1099d7392e763473c22d) (`cee926f265`) | Track 2 | CC-BY-4.0 (`LICENSE-DATA`) | Tier 3 Thermal Surrogate (Adjacent) | 10,000 floorplan thermal maps (50 families × 200 workloads, 20 Parquet shards) with standalone `LICENSE-DATA`. |
| 20 | [AvestimehrResearchGroup/AICircuit](https://github.com/AvestimehrResearchGroup/AICircuit/tree/eaf803a6b1309f83eb7957023c6c79a8d3c9f5b5) (`eaf803a6b1`) | Track 2 | MIT | Tier 3 Circuit/SPICE/Tool-Calling | 33 SPICE files across 7 basic analog/RF blocks and 2 wireless transceiver systems; audit external PDK models separately. |
| 21 | [rmskkn/better_erc](https://github.com/rmskkn/better_erc/tree/b4b2780adb546be57206c08669412b86d60e026e) (`b4b2780adb`) | Track 3B | MIT OR Apache-2.0 | Tier 3 Design-Review/ECO DPO | **53 KiCad 9/10 PCBs, 814 `.kicad_sch` fixtures, 20 netlists, 45 rule docs** (I2C pull-ups, USB-C CC, Kelvin lines, pad paste). |
| 22 | [OpenServoCore/open-servo-core](https://github.com/OpenServoCore/open-servo-core/tree/97701782055d2cc6c0ad7821b608804a4284e904/hardware/boards) (`9770178205`) | Track 3B | CERN-OHL-P-2.0 (hw) | Tier 3 Design-Review/ECO DPO; Tier 2 | 7 KiCad 9/10 PCBs (up to 6L `osc-dev-m007`), 20 sheets + `osc-dev-v006/CHANGELOG.md` (Rev A→B reversed battery polarity & UART conflict). |
| 23 | [Hanqaqa/Easyduino](https://github.com/Hanqaqa/Easyduino/tree/53b14b66d6d090d737959560bc585852f834157a) (`53b14b66d6`) | Track 3B | CERN-OHL-P-2.0 | Tier 3 Design-Review/ECO DPO; Tier 2 | 6 four-layer KiCad 10 boards, 12 sheets + real bring-up errata (RP2040 v1.0 flash pinout boot failure; ESP32-S3 crossed TX/RX). |
| 24 | [NASA X-57 Maxwell Motor Controller EMI Report](https://ntrs.nasa.gov/citations/20240005040) (`NTRS-20240005040`) | Track 3A | US Gov Public Domain (`17 U.S.C. 105`) | Datasheet/RF/EMC; Tier 3 Design-Review/ECO DPO | Verified NTRS API: `GOV_PUBLIC_USE_PERMITTED`, `containsThirdPartyMaterial=false`, `belongsToContractor=false`; real avionics EMI root-cause report. |
| 25 | [TU Delft OPEN: Structured Electronics Design (3rd ed.)](https://books.open.tudelft.nl/home/catalog/book/162) | Track 3A | CC-BY-4.0 | Tier 3 Circuit/SPICE/Tool-Calling; Analytical Reasoning | Verified live `CC-BY-4.0` analog amplifier specification-to-circuit design textbook by Anton J. M. Montagne. |

## Additional verified permissive sources (ranks 26 to 65)

- **Track 1 hardware (ranks 39–47):** `MSzalawiga/Payload-Control-Board` (`MIT`, 4L Rev2/Rev3 +
  competition I2C/thermal failure notes), `protolux-electronics/soleil_hardware` (`CERN-OHL-P-2.0`,
  4L KiCad 9, 13 sheets), `machdyne/kolsch` (`CERN-OHL-P-2.0`, 4L KiCad 8 GateMate FPGA),
  `dcmini-org/dcmini-hw` (`CERN-OHL-P-2.0`, 3 KiCad 9 neural-instrumentation PCBs, 9 sheets),
  `jmears63/batgizmo-logger-kicad` (`CERN-OHL-P-2.0`, 4L ultrasonic AFE, excl. `lib/`),
  `NCSU-High-Powered-Rocketry-Club` suite (`Launch-Relay-KiCAD`, `airbrakes-pi-hat`,
  `Motor-Encoder-Decoder`, `MIT`), `Matthew-Garcia/NASA-Lunabotics-UHCL-Lunar-Hawks` (`MIT`, 4L
  draft rover board), `PTR-projects/PTR_micro_hardware` (`MIT`, 4L KiCad 10), and
  `Project-Emerge/rover-circuit` (`MIT`, 4L KiCad 10 ESP32-C6/UWB, excl. SnapEDA libs).
- **Track 2 multi-domain physics & academic datasets (ranks 48–60):** NPL on-wafer VNA 220 GHz
  (`zenodo.22658069`), interlab on-wafer S-parameters 1.1 THz (`zenodo.23042690`), subwavelength
  EMI/ESD imaging (`zenodo.15412144`, 4.48 GB), Mendeley 21,000 random microstrip dual-band filters
  (`10.17632/kxzgzxzw49.1`), multi-design KiCad PCB panelization benchmark (`zenodo.25514696`),
  PRISM synthetic PCB connectivity benchmark (`zenodo.21101131`), high-frequency microstrip
  dispersion/skew (`zenodo.23556924`), NetGen MLCAD 2026 analog netlist artifact (`zenodo.21779345`),
  CGHD handwritten circuit diagrams (`zenodo.17469897`, 3,269 images / 248,020 boxes), Fast IC
  Socket 54-package KiCad keepout library (`zenodo.25623467`, `MIT`), `CKnievel/aitee-dataset`
  (`Apache-2.0`, 831 images), `electgpl/PCB-Thermal-Simulator` (`MIT`), and
  `AsalMehradfar/FALCON` (`MIT`, NeurIPS 2025, audit PDK assets).
- **Track 3A public-domain NASA records & `CC-BY-4.0` textbooks (ranks 26–29, 61–65):**
  `NASA-STD-8739.6B` (`NTRS-20210010458`), NASA partial-discharge magnet-wire aging
  (`NTRS-20240000618`), NASA commercial-PCB thermal verification (`NTRS-19920002003`), NASA PCB
  solder-cracking analysis (`NTRS-19670027454`), TU Delft *Electronics and Instrumentation for
  Non-Electrical Engineers* (`CC-BY-4.0`), UMass *Applied Electrical Engineering Fundamentals*
  (`CC-BY-4.0`), GALILEO *Laboratory Manual for Engineering Electronics* (`CC-BY-4.0`), GALILEO
  *Circuits I Lab Manual* (`CC-BY-4.0`), and Gettysburg *Digital Circuit Projects* (`CC-BY-4.0`).
- **Track 3B ECO boards & structured review/DFM rulebases (ranks 30–38):**
  `TinyTapeout/tt123-demo-pcb` (`Apache-2.0` + `CHANGELOG.md` Caravel reset fix),
  `TinyTapeout/tt-demo-pcb` (`Apache-2.0`, 4L KiCad 10), `TraderGau/kicad-customdesignrules`
  (`MIT`, JLCPCB/PCBWay `.kicad_dru` + 4L test boards), `fxp/ee-skills` (`MIT`, 531 sourced atomic
  rules across RF/SI/EMC/power/thermal/DFM), `aklofas/kicad-happy` (`MIT`, EMC rule references),
  `Open-Power-Electronics/OpenPE` (`Apache-2.0`, `docs/DESIGN-RULES.md` + non-duplicate power
  examples excluding `battery-balancer/`), `ltwmori/designGuardDesktopApp` (`MIT`, 28 test
  schematics), `ramalamadingdong/gerber-check` (`MIT`, synthetic Gerber defect generator), and
  `sabas0ba/kicad_skills` (`Apache-2.0`, 11 KiCad 9 PCBs/sheets & review guides).

## Holds and exclusions (quarantine)

### Holds (`redistributable_weights: null`, `priority: 0`)

| Source | Verified hold reason |
|---|---|
| `Jerry1030/RFBench` (`49bb903572`) & `vikilee9/pcb-near-field-emi` (`2381acb5d0`) | HF YAML card declares `cc-by-4.0`, but zero standalone `LICENSE` file exists in the HF tree. High-priority follow-up for standalone license confirmation. |
| `SJTU-YONGFU-RESEARCH-GRP/ACLD-Asynchronous-Circuit-Logic-Dataset` (`aca70e37fd`) | 360 SPICE files and `CC-BY-4.0` README mention, but missing standalone `LICENSE` file and literature-sourced provenance requires audit. |
| `Lrrrence/PCB-temp-monitoring` (`dfcef7fb49`) & `gitlab.cern.ch/kit-ipe/.../zynqmp_mezzanine_fmcp` (`18cc4749c4`) | Valuable 3-board IR temperature logs and 14-layer CERN FMC+ KiCad PCB, respectively, but zero `LICENSE` files in either repository. |
| `MadsRudolph/vinyl-adc` (`a9bbc4526a`) | 7 KiCad PCBs, 8 SPICE files and rich bring-up logs, but no `LICENSE` file and README says `"MIT License — free for personal and educational use."` |
| `nasa-jpl/open-source-rover` (`725d5b7e10`) | Repo `LICENSE.txt` is `Apache-2.0` (Caltech), while OSHWA `US002551` lists hardware license as `"Other"`. Reconcile before import. |
| `NASA Passive Thermal Control Guidebook v5.1` (`NTRS-20220006584`) | Acknowledges material gathered from external/uncited published sources; needs component-level figure screening. |
| `NIST TN 2109`, `NISTIR 5015`, `NIST TN 1377` | Live PDFs verified 200 OK on `nvlpubs.nist.gov`; NIST open policy requires per-publication check of employee authorship and outside figures. |
| `US DoD MIL-HDBK-217F/338B/419A/241B/251` & `FCC KDB 996369/447498` | Distribution Statement A does not settle industry-assistance/contractor copyright (`MIL-HDBK-338B`); FCC KDB returned HTTP 403 and references copyrighted ANSI C63.10. |

### Explicit exclusions (`redistributable_weights: false`, `priority: 0`)

| Source | Verified exclusion reason |
|---|---|
| `oresat/oresat-c3-hardware` (`738a430a22`), `Allegra42/ZEReader-KiCad` (`08c0682c11`), `thorstenmaly/OpenPCBLGR` (`878ea51d43`), `stoatworks-labs/canary` (`3a5ef5cce0`) | Verified line-1 `LICENSE` text is `CERN-OHL-S-2.0` (strongly reciprocal; `canary` docs also `CC-BY-SA-4.0`). |
| `oxidecomputer/hw-spimux` (`29e59e9c99`) | Verified `LICENSE` is `MPL-2.0` (file-level copyleft outside allowlist). |
| `keeos-io/ogham` (`be7b169761`) | Verified `LICENSE-hardware.txt` is `CC-BY-SA-4.0` (MIT applies only to firmware). |
| `butterstick-fpga/butterstick-hardware` (`0694ddfa98`) & CERN OHWR `wr-switch-hw` / `WREN` | `CERN-OHL-1.2` (`butterstick`, `wr-switch-hw`) and `CERN-OHL-W-2.0` (`WREN`), outside permissive allowlist. |
| `ArenaPhysica/EMVal` (`07163bd776`) & `TUHH SI/PI & EMC/EMI Databases` | Non-commercial (`CC-BY-NC-4.0` / institutional NC license agreement). |
| `electron-rare/kicad9plus-permissive` (`2a5ee5ae7a`) | HF dataset card declares `CC-BY-SA-4.0` despite `"permissive"` in the name. |
| `gcSniper2/analog-circuits-sky130` (`faff4be8a3`) | Repackages Round 1 `pphilip/analog-circuits-sky130` (duplicate). |
| `MIT OpenCourseWare`, `OpenStax University Physics Vol. 2 (2026)`, `Fiore/Steer LibreTexts NC-SA`, `Kuphaldt All About Circuits` | `CC-BY-NC-SA-4.0`, 2026 preface LLM-training restriction (OpenStax), or Design Science License (copyleft). |

## Mapping Round 3 sources to HyperRoute `v4`/`v5` local AI tiers

- **Tier 2 ONNX placement, routing & DFM advisors:** Add non-Antmicro multi-layer diversity from
  12-layer `chipsalliance/rocket-pcb` (`fpga_candelabra`), 8-layer `NCSU FIRM-KiCad`, 6-layer
  `CameraNexus/sitina1`, `Polaris` (flagging 24 unconnected items) and `OpenServoCore/osc-dev-m007`,
  plus institutional 4-layer AWI GitLab modules (`i1`/`i2`), 7 `ziteh/moco` motor stages,
  `FrameworkComputer/ExpansionCards`, Zenodo panelization (`25514696`), PRISM (`21101131`) and Fast
  IC Socket keepouts (`25623467`). Keep publisher families grouped across train/eval splits.
- **Tier 3 multi-hop SI/RF/EMC/thermal physics & tool-calling:** Ground S-parameter, impedance,
  EMC and thermal tool calls on `scikit-rf`'s 304 Touchstone files, measured `TerayTech` RO4350B
  microstrip `.s2p` + Gerbers, `StanlayK` VIRC/GTEM chamber shielding campaigns, `OpenFLRC`
  (`21159006`), `47 mT MRI` KiCad + Smith-chart tuning (`23736410`), `Multilayer Planar Windings`
  (`21762502`), `PCB Thermal Modelling` (`25738407`), `hotspot-chiplet-floorplan-thermal`
  (adjacent surrogate), `electgpl/PCB-Thermal-Simulator`, `AICircuit`, `NASA X-57 EMI`
  (`NTRS-20240005040`) and the 6 `CC-BY-4.0` EE textbooks/lab manuals. Separate measured vs
  simulated domains during evaluation.
- **Tier 3 hardware design-review & ECO DPO:** Combine real bring-up errata (`OpenServoCore`,
  `Hanqaqa/Easyduino`, `TinyTapeout/tt123-demo-pcb`, `MSzalawiga/Payload-Control-Board`) with
  explicit rule/fixture corpora (`rmskkn/better_erc` 814 schematics / 53 PCBs, `TraderGau`
  `.kicad_dru`, `fxp/ee-skills` 531 rules, `aklofas/kicad-happy`, `OpenPE/docs/DESIGN-RULES.md`,
  `designGuardDesktopApp`, `gerber-check`) and `NASA-STD-8739.6B` workmanship requirements. Label
  synthetic fixtures separately from physical Rev-A→Rev-B ECOs and never ingest GitHub issue
  comments.
