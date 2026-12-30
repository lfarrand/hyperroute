# Round 5 independent deep research: unseen permissive sealed-evaluation owners (`v8` Prep Track 1A)

**30 December 2026.** This Round 5 Parallel CLI discovery and primary-source verification audit
extends Rounds 1–4 ([Round 1](../ai-training-circuits-2026-12-29/NOTES.md),
[Round 2 Codex](../ai-training-sources-round2-codex-2026-12-29/NOTES.md),
[Round 2 Neon](../ai-training-sources-round2-neon-2026-12-29/NOTES.md),
[Round 3 Codex](../ai-training-sources-round3-codex-2026-12-29/NOTES.md),
[Round 3 Neon](../ai-training-sources-round3-neon-2026-12-29/NOTES.md),
[Round 4 Codex](../ai-training-sources-round4-codex-2026-12-30/README.md),
[Round 4 Neon](../ai-training-sources-round4-neon-2026-12-30/README.md)) from base commit
`5e8b444d46e00b65d0ba8b0e43c88f3407a4b1b7`.

`M5 Max v7` consumed all 177 prior approved owners (`154` train + `7` validation + `16` retired
sealed). Under Item 634, retired sealed owners can never be reused. This Round 5 audit supplies
**61 brand-new, primary-source-verified, strictly permissive unique owners** (far above the
25–35 target) so Lee can approve a fresh Item 625 batch and draw a clean **16–20 owner unseen
sealed evaluation panel** for `v8` Option B (`Lite`, `Fast 4B`, `Pro 8B`, `30B-A3B MoE`, `GNN`).

**Item 625 gate:** No source in this folder is approved for training, evaluation ingestion, or
weight release. Every single entry in [manifest.json](manifest.json) sets
`"training_approved": false` pending explicit owner sign-off under Item 625. Zero datasets,
weights, or binary artifacts were downloaded or committed, and no third-party scripts or SPICE
decks were executed.

## Parallel CLI discovery and primary-source verification record

All Parallel CLI sweeps, deep-research runs, extraction batches, and deduplication counts are
logged in [raw_queries.json](raw_queries.json):

- **26 `parallel-cli search --mode advanced --max-results 15` queries** (`q01`–`q26`) targeting
  three `v8` sealed-evaluation niches across GitHub, Codeberg, GitLab, and Zenodo: (1) multi-sheet
  KiCad 7/8/9/10 boards with power trees, buck/boost converters, MCU/FPGA decoupling, USB-C PD,
  CAN/Ethernet/PoE/RS-485/SPI/I2C interfaces; (2) permissive SPICE / ngspice testbenches with
  `.meas` directives, CSV measurements, filters, amplifiers, SMPS decks, and KiCad+ngspice suites;
  and (3) multi-revision / ECO / bring-up errata hardware repositories.
- **2 `parallel-cli research run --processor pro-fast --text` deep-research runs:**
  - `trun_a9856c03704240288ba1b5aa974969aa`: Multi-sheet KiCad 7/8/9/10 hardware and multi-revision
    ECO/errata repositories under strictly permissive licenses.
  - `trun_a9856c0370424028a6a2dfb8043843fa`: Permissive runnable SPICE/ngspice `.meas`/CSV
    testbenches, SMPS/amplifier/filter decks, and integrated KiCad+ngspice boards.
- **1 `parallel-cli extract` primary-page license audit batch:**
  - `extract_1a3035bea9fa3df3a82f9d56f87a4435`: Codeberg (`TristanCacqueray/open-hardware-opdo`,
    `jonnyh/jorebo`), Zenodo (`24024949`), Tropic Square (`LICENSES/LICENSE_GUIDE.md`), and
    `CERN-OHL-S-2.0` primary README verification (`ubopod/ubo-pcb`, `performance-tuned/sd-net-2.5`).
- **Full-tree primary forge API & license-file audit:** Every candidate was verified live against
  GitHub, Codeberg, GitLab, and Zenodo APIs to pin exact 40-character commit SHAs or DOIs, measure
  real `.kicad_pcb`/`.kicad_sch`/SPICE byte sizes (filtering out empty stubs), sniff KiCad file
  format versions (`KiCad 7`–`10`), verify the exact first line of every `CERN-OHL` license file,
  and scan **every** `LICENSE*`, `COPYING*`, `NOTICE*`, and vendor-library path across the entire
  repository tree for hidden `CERN-OHL-S`/`W`/`1.2`, `GPL`/`AGPL`/`LGPL`, `CC-BY-SA`/`NC`/`ND`,
  proprietary RTOS SDKs, and SnapEDA/Ultra Librarian/SamacSys traps.

## Zero-overlap deduplication guarantee

Before screening, an automated baseline indexed **15 prior JSON manifests** (including all
177 owners and exclusions across `bench/sweeps/2026-12-30_ai-train-m5max-mlx-v7/corpus_manifest.json`,
`v5`/`v6` sweeps, Round 1, Round 2 Codex/Neon, Round 3 Codex/Neon, and Round 4 Codex/Neon),
**27 prior research Markdown audits**, and **227 `bench/corpus/` board names**:
**490** normalized prior owners, **614** normalized repos, **1,761** normalized URLs, **53** DOIs,
and **37** Zenodo record IDs.

During screening, **209** prior-owner overlaps (including 1 GitHub repo-transfer redirect
`rjwalters/kicad-tools -> 2AMLogic/kicad-tools`), **4** prior Zenodo records, and **4** derived
copies or upstream overlaps (`DDSC-Retr0/RobotTEST-autonomous-` copying `DEV-G2-NANO`,
`Matele0/open-lcc-board` copying `variegated-coffee/open-lcc-board`,
`Computing-Intelligent-Decision-Team/AnalogGym-Opt` wrapping `CODA-Team/AnalogGym`, and
`Vedant-629/custom-STM32F405-flight-controller` derived from `Ozonised/FeroFlyF405`) were dropped.
Programmatic verification confirms **zero overlap** across owners, repositories, canonical URLs,
DOIs, Zenodo IDs, and `bench/corpus/` boards.

## Primary-source license traps caught

1. **CERN-OHL preamble false-permissive trap (`ubopod/ubo-pcb`, `performance-tuned/sd-net-2.5`,
   `olliver/MHI-AC-Ctrl_PCB`):** The official `CERN-OHL-S-2.0` preamble mentions `CERN-OHL-P` when
   explaining the three license variants. First-line verification caught all three as **Strongly
   Reciprocal `CERN-OHL-S-2.0`** -> **`hold_copyleft_or_unclear`**.
2. **Full-tree embedded vendor-symbol trap (`WilliamDATaylor/UTDRoboSubCompute`, `inoa-io/satellite`):**
   Both carry permissive root licenses (`MIT` / `CERN-OHL-P-2.0`), yet full-tree inspection caught
   bundled `SamacSys_Parts.kicad_sym` symbols and SnapEDA/PartCommunity library credits ->
   **`hold_copyleft_or_unclear`**.
3. **Split-license monorepo & ShareAlike docs trap (`smkent/pcb`, `GeorgeZeng997/stm32-bldc-vacuum`):**
   Hardware files are `CERN-OHL-P-2.0`, but co-located documentation is `CC-BY-SA-4.0` (and scripts
   in `smkent/pcb` are `GPL-3.0`). Held conservatively so the Round 5 permissive set stays 100% free
   of copyleft prose.
4. **Surgical third-party firmware/3D subtree exclusions (`tropicsquare/devboards`,
   `YassineBakkali/Avalon_HW`, `IPrometheusI/buck-boost`):** Primary `LICENSES/LICENSE_GUIDE.md`
   and full-tree scans confirmed clean permissive hardware (`CERN-OHL-P-2.0` / `MIT`) while
   pinpointing exact subtrees to exclude during ingestion (`TROPIC01_USB_Devkit/firmwares/`
   Microsoft Azure RTOS USBX & ST `SLA0044`; `SamacSys_Parts.3dshapes/` / `Samacsys.3dshapes/`).
5. **Academic non-commercial & missing-license traps (`janelia-kicad/cluster-pcb`,
   `polykit/polykit-x-mainboard`, `emorchy/hardware-business-card`, `Zektopic/ESP32S3-mini-DATALOGGER`,
   `fl4p/Fugu2`, `AAWO/CPArti-FPGA-Development-Board`):** Non-commercial research clauses,
   `CC-BY-NC(-SA)`, SamacSys-only subdirs, or missing root `LICENSE` files -> **`exclude`**.
6. **Context-cleared false positives (`soccentric-pinnacle`, `rhaffle87/M4use-Project`,
   `huipei313/flyback-60w-low-voltage`, `rohinthram/opamp_tapeout_mpw4`):** Direct inspection proved
   explicit dual-license `CERN-OHL-P-2.0` election or explicit statements that proprietary/GPL
   upstream material is *not* included -> **`candidate_permissive`**.

## Inventory summary

[manifest.json](manifest.json) catalogs **82 audited net-new sources across 82 unique net-new
owners** (`"training_approved": false` on every entry):

| Niche / Classification | `candidate_permissive` | `hold_copyleft_or_unclear` | `exclude` | Total |
|---|---:|---:|---:|---:|
| Multi-sheet KiCad 7/8/9/10 boards (GitHub, Codeberg, Zenodo) | 34 | 0 | 0 | 34 |
| Multi-revision / ECO / bring-up errata hardware repos | 9 | 0 | 0 | 9 |
| Permissive SPICE / ngspice testbenches, `.meas` CSVs & KiCad+SPICE | 18 | 0 | 0 | 18 |
| Primary-source license traps (copyleft, split-SA, vendor libs, NC, unlicensed) | 0 | 14 | 7 | 21 |
| **Total (unique net-new owners)** | **61** | **14** | **7** | **82** |

## Top 15 standout `v8` sealed-panel candidates

Every candidate below is 100% net-new against all 177 `v7` owners, Rounds 1–4, and `bench/corpus/`,
verified permissive at primary source, and marked `training_approved: false` pending Item 625:

| Rank | Owner / Repository | Niche | Verified License | Key Artifacts & `v8` Sealed-Eval Signal |
|---:|---|---|---|---|
| 1 | [mikesmitty/power-manifold](https://github.com/mikesmitty/power-manifold/tree/dd24000a9ce0cac567da674c473ded4cff34bdbc) | KiCad 10 Power / PD / ECO | `CERN-OHL-P-2.0 / MIT / CC-BY-4.0` | 7 KiCad 10 PCBs (9.16 MB), 7 sheets, 8 subsystem `CHANGELOG.md` files, 10 tags; 24 V-to-6x100 W USB-C PD 3.2 manifold. |
| 2 | [soccentric-pinnacle/Pinnacle-Hardware-Reference-Design](https://github.com/soccentric-pinnacle/Pinnacle-Hardware-Reference-Design/tree/813862524c2f2da73f34f399bf21bf38edd87a03) | KiCad 10 SoC / Power Tree | `CERN-OHL-P-2.0` | 14 hierarchical KiCad 10 sheets (3.34 MB), 13.41 MB PCB, `CHANGELOG.md`; NXP i.MX 93 EV-charge controller & energy gateway (clean dual-license `CERN-OHL-P-2.0` election). |
| 3 | [tropicsquare/devboards](https://github.com/tropicsquare/devboards/tree/5457ca1e0534df59e5587dba332f30014d7874dc) | Commercial Silicon Ref HW | `CERN-OHL-P-2.0` | 7 KiCad 9 PCBs (3.03 MB), 7 sheets, 13 CSVs, `CHANGELOG.md`; Tropic Square TROPIC01 secure-element devboards (excl. `firmwares/` Azure RTOS/SLA0044 subtree). |
| 4 | [Nexperia/NEVB-MTR1-C-1](https://github.com/Nexperia/NEVB-MTR1-C-1/tree/20e79ce4177b1a040583ea26882635acbf115630) | Semiconductor Vendor Power | `MIT` | Official Nexperia KiCad 9 8-sheet BLDC motor controller (`4.98 MB` PCB) + companion 7-sheet 3-phase inverter `NEVB-MTR1-I56-1` (`4.32 MB` PCB). |
| 5 | [curtisseizert/LowFreqLNA](https://github.com/curtisseizert/LowFreqLNA/tree/a6335d832a5dd94646d142ba3742ab658bddccff) | Multi-Rev ECO / Bench LNA | `MIT` | 5 KiCad 7 PCBs (8.61 MB), 8 sheets across `Rev13`/`Rev20`/`Rev21`; built & bench-verified (`3.2 nV RMS` noise, `2.5 MHz` BW) with root-cause bring-up debugging. |
| 6 | [Ozonised/FeroFlyF405](https://github.com/Ozonised/FeroFlyF405/tree/7e16d0dd821423ef91cf446713aabdb6329371d7) | KiCad 10 Flight Controller | `CERN-OHL-P-2.0` | 65-star 9-sheet KiCad 10 STM32F405 INAV flight controller (`3.63 MB` PCB) with switching BEC rails, SPI/I2C IMU buses, and tagged `V1.1`->`V2.1` releases. |
| 7 | [JohnAtMorlock/pico2-hall-camera](https://github.com/JohnAtMorlock/pico2-hall-camera/tree/2b1f19d812b58e4be04ae68e99b2c89273e6a130) | KiCad 10 + ngspice `.meas` | `MIT` | KiCad 10 RP2350 64-Hall-sensor PCB (`1.44 MB`) paired with 3 runnable ngspice `.meas` corner decks (`a_analog_chain`, `b_i2c_rise`, `c_vbus_inrush`) and 2 CSVs. |
| 8 | [xdylanm/spiceanalyst](https://github.com/xdylanm/spiceanalyst/tree/f4abd55a67fdca235b74a57b01f84986e11c1b94) | KiCad 9 + ngspice Co-Sim | `MIT` | 14 KiCad 9 PCBs (`845 KB`), 30 schematics (`1.17 MB`), and 13 paired ngspice `.cir` decks with JSON OP/TRAN/AC/sweep configs and `CHANGELOG.md`. |
| 9 | [jonahsaunders/gf180mcu_jonah_saunders_ip__bandgap](https://github.com/jonahsaunders/gf180mcu_jonah_saunders_ip__bandgap/tree/1ca83aab8f73ae0d661eb730c394a03c368d213c) | Multi-Corner ngspice Suite | `Apache-2.0` | 236 ngspice decks (`11.95 MB`) + 2 CSVs across 10 independent verification benches (PSRR, line reg, startup, tempco, stability, noise, Monte Carlo, trim). |
| 10 | [oniondas/SpiceMCP](https://github.com/oniondas/SpiceMCP/tree/72c503c45ad3bd962c684f9cf1e541494ba23943) | SMPS / LDO / Filter SPICE | `MIT` | 28 quantitative SPICE decks (`CHANGELOG.md`) covering closed-loop buck, boost, flyback, PMOS LDO phase margin, 3-op-amp in-amp, pi filter, RC ladder, and LC tank. |
| 11 | [arcticoder/lab](https://github.com/arcticoder/lab/tree/8925fe9802d04e893f422133085f1cd7d00984e6) | Bench Instrumentation SPICE | `CERN-OHL-P-2.0 / MIT` | 27 runnable ngspice `.spice` decks (`65 KB`, with `.meas`) for TIAs, charge amplifiers, capacitance bridges, frequency counters, and bootstrap PSUs. |
| 12 | [Bogdan8266/h616-board](https://github.com/Bogdan8266/h616-board/tree/f448ec428aae1175949296639916760357bd5d65) | 8-Layer DDR3 SoC SBC | `CERN-OHL-P-2.0` | 11 KiCad 9/10 PCBs (`32.10 MB`), 88 hierarchical sheets (`14.94 MB`); 8-layer Allwinner H616 DDR3, Wi-Fi/BT, and multi-rail battery PMIC SBC. |
| 13 | [wozniak-works/Internal-USB-Hub](https://github.com/wozniak-works/Internal-USB-Hub/tree/ead5998ba1eee4f899ca6b13a4029527c7cbccfa) | KiCad 9 USB / Power Tree | `CERN-OHL-P-2.0` | 10 hierarchical KiCad 9 sheets (`2.49 MB`), `3.95 MB` PCB, 10 CSVs; internal USB hub with overcurrent protection, ESD clamping, and diff-pair routing. |
| 14 | [cpldcpu/TouchSynth](https://github.com/cpldcpu/TouchSynth/tree/992261689cf4d881c64d0cc2684bfc19d8c6c514) | KiCad 10 4L Mixed-Signal | `MIT` | Fabricated 4-layer KiCad 10 analog monophonic synthesizer (`3.38 MB` PCB, 8 sheets, 106 CSVs) combining CH32V00x capacitive touch with analog voice circuits. |
| 15 | [codeberg:jonnyh/jorebo](https://codeberg.org/jonnyh/jorebo/src/commit/757fbc94930facce7b6234c2aa32d7e3bfeca1e9) | Codeberg Built RF/PSU HW | `CERN-OHL-P-2.0` | Non-GitHub Codeberg-hosted DVB-S2 USB receiver (5 units built), KiCad 9, 4 hierarchical sheets including dedicated `power_supply.kicad_sch` and 3 CSVs. |

## Additional verified permissive net-new owners (entries 16–61)

### Multi-sheet KiCad 7/8/9/10 hardware boards (additional 24 owners)

- [feigefabian562-collab/SlabBoard](https://github.com/feigefabian562-collab/SlabBoard/tree/e2ab8171f55b298512fd317afe0ff49945023685) (`Apache-2.0`, owner `feigefabian562-collab`): 26 KiCad 10 .kicad_pcb (50.36 MB), 13 .kicad_sch (2.89 MB), 23 .kicad_pro, 11 SPICE .cir decks (4 with .meas), 53 CSVs.
- [harukasan/harucom-board](https://github.com/harukasan/harucom-board/tree/950bfa6a9fbfdbac0e775e038b747594ed14a042) (`CERN-OHL-P-2.0`, owner `harukasan`): 1 KiCad 9 .kicad_pcb (1.94 MB), 8 hierarchical .kicad_sch (682 KB), 1 .kicad_pro, tag rev.3b (11 GitHub stars).
- [phancak/USBPD_Board](https://github.com/phancak/USBPD_Board/tree/f02a6296ae636a5da3b40657cdac3b10d9af0341) (`MIT`, owner `phancak`): 1 KiCad 10 4-layer .kicad_pcb (1.85 MB), 8 hierarchical .kicad_sch (904 KB), 1 .kicad_pro.
- [Sakib-Ansari/Linear_Programmable_Power_Supply](https://github.com/Sakib-Ansari/Linear_Programmable_Power_Supply/tree/53bbad0818137751c3db6ff7f00640fd6c993e47) (`MIT`, owner `Sakib-Ansari`): 4 KiCad 9 .kicad_pcb (3.54 MB), 7 .kicad_sch (997 KB), 4 .kicad_pro (Power Board, Control Board, Front Panel, Output/USB Socket Board).
- [Sarbf1/Gas-sens_Rs-485](https://github.com/Sarbf1/Gas-sens_Rs-485/tree/afe06be26d6752c3e1de0a03119c75afb0dfb786) (`Apache-2.0 / BSD-3-Clause`, owner `Sarbf1`): 2 KiCad 7 .kicad_pcb (2.14 MB), 10 .kicad_sch (827 KB), 2 .kicad_pro, tags v0.1 and v0.2 (production board + dev board).
- [YassineBakkali/Avalon_HW](https://github.com/YassineBakkali/Avalon_HW/tree/26af67df694c9f28add4078a7dfbe6cfc32767d6) (`MIT`, owner `YassineBakkali`): 1 KiCad 8 .kicad_pcb (3.38 MB), 6 hierarchical .kicad_sch (942 KB), 1 .kicad_pro, 2 CSVs.
- [fsanzeni/PCM3168APAP-breakout](https://github.com/fsanzeni/PCM3168APAP-breakout/tree/30601b256094880375041716bcb4eac9d9c56faf) (`MIT`, owner `fsanzeni`): 1 KiCad 9 .kicad_pcb (1.99 MB), 4 hierarchical .kicad_sch (645 KB), 1 .kicad_pro, assembled PCB photos.
- [GyrocopterLLC/flatmcu](https://github.com/GyrocopterLLC/flatmcu/tree/3aaa0e0ca081db3d43597d0f6659527470e3d8d0) (`MIT`, owner `GyrocopterLLC`): 1 KiCad 7 .kicad_pcb (949 KB), 3 .kicad_sch (374 KB), 2 .kicad_pro, 1 .net netlist, 1 CSV (40 GitHub stars).
- [PfannenHans/fan32-hardware](https://github.com/PfannenHans/fan32-hardware/tree/1f581d98025c8fa9cc4c7904b3022b8fd472411a) (`CERN-OHL-P-2.0`, owner `PfannenHans`): 1 KiCad 9 .kicad_pcb (1.83 MB), 2 .kicad_sch (1.05 MB), 1 .kicad_pro, V1.0 tag.
- [nimaakbari2006/fpv-drone-flight-controller](https://github.com/nimaakbari2006/fpv-drone-flight-controller/tree/725f61fbe1063879d4810b6f5c5c9bd58918c784) (`MIT`, owner `nimaakbari2006`): 2 KiCad 10 .kicad_pcb (1.31 MB), 2 .kicad_sch (547 KB), 2 .kicad_pro (PDB + 4-layer STM32F405/ICM-42688-P FC).
- [NgxLuis/30W-PD-Power-Bank](https://github.com/NgxLuis/30W-PD-Power-Bank/tree/a55601e19fff687b4632196aefc50fb1d8318e34) (`MIT`, owner `NgxLuis`): 1 KiCad 9 .kicad_pcb (970 KB), 3 .kicad_sch (422 KB), 1 .kicad_pro.
- [mohammedameenka1-crypto/BLDC-Motor-Controller-STM32-main](https://github.com/mohammedameenka1-crypto/BLDC-Motor-Controller-STM32-main/tree/80ea2af487bdf90ceec38f2831df1b90682f87e3) (`MIT`, owner `mohammedameenka1-crypto`): 1 KiCad 10 .kicad_pcb (904 KB), 4 .kicad_sch (595 KB), 1 .kicad_pro, 1 CSV.
- [emirezio/Industrial-ESP32-S3-IoT-Controller](https://github.com/emirezio/Industrial-ESP32-S3-IoT-Controller/tree/3cdda0d41413d8eaf7aed80cc2c97887f06fca47) (`MIT`, owner `emirezio`): 1 KiCad 10 4-layer .kicad_pcb (1.31 MB), 1 .kicad_sch (431 KB), 1 .kicad_pro, 2 CSVs, STEP DIN-rail enclosure.
- [jharvey/ESP32S3_Audio_Cam_POE](https://github.com/jharvey/ESP32S3_Audio_Cam_POE/tree/478ac621e12d1320bea762f3e50ed345998b716b) (`MIT`, owner `jharvey`): 1 KiCad 10 .kicad_pcb (5.64 MB), 1 .kicad_sch (1.91 MB), 1 .kicad_pro, Docs/bring-up.md, 8 CSVs.
- [SameSameIndustry/STM32_UDP2CAN_controller](https://github.com/SameSameIndustry/STM32_UDP2CAN_controller/tree/4af8ccf238547ad43614900aed322e917cff1390) (`MIT / BSD-3-Clause / Apache-2.0`, owner `SameSameIndustry`): 1 KiCad 9 .kicad_pcb (1.25 MB), 1 .kicad_sch (487 KB), 1 .kicad_pro, 3 CSVs.
- [RobieElliz/esp32InductanceMeterV2](https://github.com/RobieElliz/esp32InductanceMeterV2/tree/4d504cf7343efd493badedb19d6a7cc65766fab0) (`MIT`, owner `RobieElliz`): 1 KiCad 8 .kicad_pcb (929 KB), 1 .kicad_sch (308 KB), 1 .kicad_pro, 1 CSV, v2.0.0 tag (24 GitHub stars).
- [michpro/Arduino_LMeter_shield](https://github.com/michpro/Arduino_LMeter_shield/tree/7bd355ae176606982b7dbc7aefc47f557415bb33) (`CERN-OHL-P-2.0 / MIT`, owner `michpro`): 1 KiCad 9 .kicad_pcb (1.37 MB), 1 .kicad_sch (151 KB), 1 .kicad_pro, 2 CSVs, HW_SW_v1.0 tag.
- [tvlad1234/osillyscope](https://github.com/tvlad1234/osillyscope/tree/5ae18b98c4f67dcee8496ba370e7ab86f718614f) (`MIT`, owner `tvlad1234`): 2 KiCad 7 .kicad_pcb (702 KB), 2 .kicad_sch (215 KB), 2 .kicad_pro (2-layer and etchable variants; 31 GitHub stars).
- [halfstudents/TPA3116D2-Stereo-Amplifier](https://github.com/halfstudents/TPA3116D2-Stereo-Amplifier/tree/9c4827b0f8d5b1ee7d176079678277615819e624) (`CERN-OHL-P-2.0`, owner `halfstudents`): 2 KiCad 10 .kicad_pcb (659 KB), 2 .kicad_sch (113 KB), 1 .kicad_pro, 3 CSVs, Gerbers and assembly guide.
- [sycore35/GOK_SENSORLAB](https://github.com/sycore35/GOK_SENSORLAB/tree/80c54d92499b710e400bcdc9705b0910b108274a) (`MIT`, owner `sycore35`): 1 KiCad 10 .kicad_pcb (436 KB), 1 .kicad_sch (168 KB), 1 .kicad_pro, 2 CSVs.
- [aewallin/DSOXLAN](https://github.com/aewallin/DSOXLAN/tree/a58133b316b3bfef859ecf491f91e7306a87efad) (`CERN-OHL-P-2.0`, owner `aewallin`): 1 KiCad 9 .kicad_pcb (206 KB), 1 .kicad_sch (101 KB), 1 .kicad_pro (45 GitHub stars).
- [codeberg:TristanCacqueray/open-hardware-opdo](https://codeberg.org/TristanCacqueray/open-hardware-opdo/src/commit/16a08caa025ba64059acfdcf59d487fd6b2e4787) (`CERN-OHL-P-2.0`, owner `TristanCacqueray`): 1 KiCad 10 .kicad_pcb, 5 hierarchical .kicad_sch, 1 .kicad_pro.
- [FunDeckHermit/2026-NURDspace-PPS](https://github.com/FunDeckHermit/2026-NURDspace-PPS/tree/e18015204b91a7686584981e58fd6e7fdccae4cb) (`MIT`, owner `FunDeckHermit`): 1 KiCad 9 .kicad_pcb, 1 .kicad_sch, 1 .kicad_pro, 2 CSVs.
- [KyotoVLATech/Circuit_ILOHA](https://github.com/KyotoVLATech/Circuit_ILOHA/tree/fd1c3373578c4e85c8cf180af12e762d35afd37f) (`Apache-2.0`, owner `KyotoVLATech`): 1 KiCad 9 .kicad_pcb (161 KB), 1 .kicad_sch (45 KB), 1 .kicad_pro, LCSC BOM table, board photos.
- [zenodo.org/records/24024949](https://zenodo.org/records/24024949) (`CERN-OHL-P-2.0 / MIT / CC-BY-4.0`, owner `zhu-chengdong`): Zenodo DOI 10.5281/zenodo.24024949 (5.7 MB): V1_HardwareX_v0.1.1_Engineering_Only.zip, FILE_INDEX.md (122 audited files), SHA256SUMS (linked repo zhu-chengdong/rov-v1-hardwarex).

### Multi-revision / ECO / bring-up errata hardware repos (additional 8 owners)

- [EliMattingly22/Simple_Impedance_Analyzer](https://github.com/EliMattingly22/Simple_Impedance_Analyzer/tree/946f17ff7e562727374cb1672239272c9e64e8f3) (`MIT`, owner `EliMattingly22`): 4 KiCad .kicad_pcb (5.36 MB), 8 .kicad_sch (829 KB), 4 .kicad_pro across V1/V2/V3 revisions, 1 SPICE .net netlist, 4 CSVs (12 GitHub stars).
- [rhaffle87/M4use-Project](https://github.com/rhaffle87/M4use-Project/tree/0aaea1d1bba34ddb53797ac0262900aabc118958) (`CERN-OHL-P-2.0 / MIT`, owner `rhaffle87`): 5 KiCad 10 .kicad_pcb, 19 .kicad_sch, 5 .kicad_pro, 5 validation .net netlists, 8 CSVs across V1 and V2 hardware generations, tag v2.0.0-digital-fab.
- [aguscsc/Bidirectional-Buck-DC-DC-converter](https://github.com/aguscsc/Bidirectional-Buck-DC-DC-converter/tree/2a0d1c5423be18eeebded003bff8c1f2a0802d12) (`MIT`, owner `aguscsc`): 3 KiCad 9 .kicad_pcb (758 KB), 4 .kicad_sch (373 KB), 4 .kicad_pro (buck_bidireccional, esp32 controller, final_pcb), documented 91.8% bench efficiency tables.
- [IPrometheusI/buck-boost](https://github.com/IPrometheusI/buck-boost/tree/eff6cddb71bcd9a2f99f7a1ffbcfb2f83e958d6e) (`MIT`, owner `IPrometheusI`): 2 KiCad 10 .kicad_pcb (1.53 MB), 2 .kicad_sch (376 KB), 2 .kicad_pro across v1 and v2 revisions, 1 ngspice .cir deck, 14 CSVs.
- [njh/modbus-room-sensor](https://github.com/njh/modbus-room-sensor/tree/5e65952d9d55b9176767f402605a0c225a13c241) (`MIT`, owner `njh`): 2 KiCad 10 .kicad_pcb (652 KB), 2 .kicad_sch (278 KB), 2 .kicad_pro, 4 dated release tags (Rev 2 physical board photographed in enclosure).
- [romavis/lwdo-sdr-hw](https://github.com/romavis/lwdo-sdr-hw/tree/873f02964b13a00c6688cbbe7e5f22b0919db871) (`Apache-2.0`, owner `romavis`): 1 KiCad .kicad_pcb (3.31 MB), 10 hierarchical .kicad_sch (1.17 MB), 1 .kicad_pro, fab-rev1.0 tag (16 GitHub stars).
- [flabou/digital_load](https://github.com/flabou/digital_load/tree/31fc3a1a827384d16fea03dda40e901c0fca7b7d) (`Apache-2.0 OR MIT`, owner `flabou`): 2 KiCad .kicad_pcb (2.27 MB), 7 hierarchical .kicad_sch (378 KB), 2 .kicad_pro (two board geometry variants).
- [MaroMetelski/quadcopter-hw](https://github.com/MaroMetelski/quadcopter-hw/tree/49163153fd0ad18b7efa57541b14ad4747369fbe) (`CERN-OHL-P-2.0`, owner `MaroMetelski`): 1 KiCad .kicad_pcb (1.02 MB), 8 hierarchical .kicad_sch (402 KB), 1 .kicad_pro, tagged v1.0 release.

### Permissive SPICE / ngspice testbenches & CSV suites (additional 14 owners)

- [herrjacob48-ui/fuzz-pedal](https://github.com/herrjacob48-ui/fuzz-pedal/tree/f56e2c96df0407f2109287a02d251a02e05b0dde) (`MIT`, owner `herrjacob48-ui`): 1 KiCad 10 .kicad_pcb (277 KB), 2 .kicad_sch (148 KB, incl. dedicated simulation/fuzz_pedal_sim.kicad_sch), breadboard + oscilloscope tested.
- [moiz-lakkadkutta/circuit](https://github.com/moiz-lakkadkutta/circuit/tree/9d84dd7f335998add24a1d57c6fd26af46305aa4) (`MIT`, owner `moiz-lakkadkutta`): 40 ngspice .cir decks (dividers, RC LPFs, floating-node/convergence traps), 1 CSV, CHANGELOG.md, tags v0.1.0-v0.3.0.
- [Simplyanujoy/two-stage-miller-opamp](https://github.com/Simplyanujoy/two-stage-miller-opamp/tree/97c56cf54093a127de206b207a533f8426f4ad5e) (`MIT`, owner `Simplyanujoy`): 3 ngspice .cir decks (ac.cir, dc.cir, tran.cir; 2 with .meas), 1 measurement CSV, matching Python analytical DC/AC/transient solver.
- [Kevin1289/skidl-spec2circuit](https://github.com/Kevin1289/skidl-spec2circuit/tree/7973645dd526161c20f83ea5f855d7398df304f0) (`MIT / CC-BY-4.0`, owner `Kevin1289`): 12 ngspice .cir decks (4 with .meas) contrasting correct vs wrong_swapped RC low-pass/high-pass/divider candidates graded against quantitative specs.
- [michele-dei/SkyWater130-BSIM4](https://github.com/michele-dei/SkyWater130-BSIM4/tree/a504bc1069e202a2e20be9a9e931fcf39fe43eb2) (`Apache-2.0`, owner `michele-dei`): 10 ngspice .cir/.spice decks (1.03 MB, 3 with .meas), 10 characterization CSV datasets, Python analysis scripts.
- [d65134034-design/-Precision-Bandgap-Reference](https://github.com/d65134034-design/-Precision-Bandgap-Reference/tree/d9d2a3ca445e65120ddf368f00730004f108db2c) (`MIT`, owner `d65134034-design`): 3 ngspice .cir decks (14 KB, with .meas & .control): bandgap_reference.cir, instrumentation_amp.cir, monte_carlo.cir.
- [huipei313/flyback-60w-low-voltage](https://github.com/huipei313/flyback-60w-low-voltage/tree/f94b650e39645cb8ce197d8f0ed2e343f274d334) (`MIT`, owner `huipei313`): 2 SPICE .cir decks (17 KB, with .meas): Flyback_60W_Switching_Tran.cir and TL431_PC817_TypeII_AC.cir, plus analytical design & PCB checklists.
- [saeidrajabii/AnalogPortBench](https://github.com/saeidrajabii/AnalogPortBench/tree/5dc16f1c01858664f1912a84abfc06fd4c69f6de) (`MIT`, owner `saeidrajabii`): 2,823 SPICE .sp decks (3.03 MB) and 1 CSV spanning cascode bias, op-amps, and cross-node ported analog circuits.
- [proffatih/memristor-sweep-to-spice](https://github.com/proffatih/memristor-sweep-to-spice/tree/10780dfd77f199fef981908f523a1c2649751858) (`MIT / CC-BY-4.0`, owner `proffatih`): 973 ngspice .cir subcircuits (4.16 MB) paired with 30 measured device I-V sweep CSV files.
- [ndhananj/kicad_ngspice_generation](https://github.com/ndhananj/kicad_ngspice_generation/tree/8b641c9dff7bbfd49169ea7ecb2fc57c0da5fd4d) (`Apache-2.0`, owner `ndhananj`): 12 KiCad 8 .kicad_sch (129 KB), 1 .kicad_pro, 11 paired ngspice .cir decks (BJT common-emitter, CMOS inverter, diode clipper, filters), tag manual-examples-1.
- [amitops2103/Analog_IC](https://github.com/amitops2103/Analog_IC/tree/5db3cf38ce6d7bed3b40e2cfdc1ba4c0238ecc2f) (`MIT`, owner `amitops2103`): 10 ngspice .sp decks (2 with .meas directives) covering RC networks, amplifiers, and CMOS characterization.
- [rohinthram/opamp_tapeout_mpw4](https://github.com/rohinthram/opamp_tapeout_mpw4/tree/fe9dcc3da034fd4375ce44efcdf76b9aa728e240) (`Apache-2.0`, owner `rohinthram`): 12 SPICE .spice decks (458 KB) including extracted layout_opamp.spice and Caravel LVS netlists.
- [westonb/open-pmic](https://github.com/westonb/open-pmic/tree/2ec3130e71791a275147c50bef978a48a7c98e15) (`Apache-2.0`, owner `westonb`): Extracted SPICE netlist, 2 measurement/characterization CSVs, SKY130 current-mode buck converter architecture (39 GitHub stars).

## Audited holds and exclusions (21 unique owners)

- **14 `hold_copyleft_or_unclear` entries:** `ubopod/ubo-pcb` (`CERN-OHL-S-2.0`),
  `performance-tuned/sd-net-2.5` (`CERN-OHL-S-2.0` / `CC-BY-SA-4.0`), `intergalaktik/ulx4m`
  (`CERN-OHL-S-2.0` / `CC-BY-SA`), `linux-automation/candleLightFD` (`CERN-OHL-1.2`),
  `oskirby/logicbone` (`CERN-OHL-1.2`), `bwack/C64-250407-Replica-KiCad` (`CERN-OHL-1.2`),
  `smkent/pcb` (`CERN-OHL-P-2.0` hw + `CC-BY-SA-4.0` docs + `GPL-3.0` sw),
  `GeorgeZeng997/stm32-bldc-vacuum` (`CERN-OHL-P-2.0` hw + `CC-BY-SA-4.0` docs),
  `justinlindh/digits` (`AGPL-3.0`), `monyuonyu/kicad-plus` (`GPL-3.0`), GitLab
  `olliver/MHI-AC-Ctrl_PCB` (`CERN-OHL-S-2.0`), Codeberg `mole99/iceberg-fpga` (`CC-BY-SA-4.0`),
  `WilliamDATaylor/UTDRoboSubCompute` (`MIT` + embedded `SamacSys_Parts.kicad_sym`), and
  `inoa-io/satellite` (`CERN-OHL-P-2.0` + SnapEDA/PartCommunity library credits).
- **7 `exclude` entries:** `janelia-kicad/cluster-pcb` (non-commercial research/educational),
  `polykit/polykit-x-mainboard` (`CC-BY-NC-SA-4.0`), `emorchy/hardware-business-card`
  (`CC-BY-NC-4.0`), `Zektopic/ESP32S3-mini-DATALOGGER` (no root license + SamacSys subdir
  licenses), `fl4p/Fugu2` (no root license), `AAWO/CPArti-FPGA-Development-Board` (no root
  license), and `hennichodernich/patchloop` (`CC-BY-SA-3.0`).
