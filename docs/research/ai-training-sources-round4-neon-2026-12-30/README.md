# Round 4 independent deep research: unconventional AI training sources

**30 December 2026.** This Round 4 independent discovery and primary-source verification sprint
extends the [Round 1](../ai-training-circuits-2026-12-29/NOTES.md), Round 2
([Codex](../ai-training-sources-round2-codex-2026-12-29/NOTES.md),
[Neon](../ai-training-sources-round2-neon-2026-12-29/NOTES.md)), and Round 3
([Codex](../ai-training-sources-round3-codex-2026-12-29/NOTES.md),
[Neon](../ai-training-sources-round3-neon-2026-12-29/NOTES.md)) audits from local base commit
`c48ec6193a9cc2c116dc74c0a6e6481444ce88c7`.

**Item 625 gate:** No source in this folder is approved for training or weight release. Every
single entry in [manifest.json](manifest.json) sets `"training_approved": false` pending explicit
owner approval under Item 625. No bulk datasets, PDFs, or binary archives were downloaded or
committed, and no third-party scripts or SPICE decks were executed.

## Parallel CLI discovery and verification record

All Parallel CLI sweeps, extraction batches, and deduplication statistics are recorded in
[raw_queries.json](raw_queries.json):

- **28 `parallel-cli search --mode advanced --max-results 15` queries** across five unconventional
  whitespace domains: scientific/aerospace/academic open hardware (HardwareX, Journal of Open
  Hardware, CERN/CubeSat, Zenodo, OSF, Harvard Dataverse, Codeberg, GitLab, SourceHut),
  public-domain U.S. government engineering standards and `CC-BY-4.0` EE courses, permissive SPICE
  `.meas` and open-PDK testbench suites, multi-revision `Rev A -> Rev B` hardware errata corpora,
  and declarative code-to-PCB (`atopile`, `tscircuit`, `SKiDL`, `KiKit`, YAML-to-KiCad) plus
  visual/AOI/hyperspectral/X-ray-CT/3D PCB datasets.
- **2 `parallel-cli research run --processor pro-fast --text` deep-research runs:**
  - `trun_a9856c0370424028a2510a1e0603e6ac`: HardwareX/Zenodo/OSF/Dataverse permissive instruments,
    declarative code-to-PCB repositories, visual/X-ray/CT inspection corpora, and runnable SPICE
    `.meas` suites.
  - `trun_a9856c03704240288afbd4b49c3c0246`: NASA NTRS/LLIS/NEETS and NIST EMC/RF technical notes,
    documented hardware errata histories, non-GitHub CubeSat/space designs, and strictly `CC-BY-4.0`
    EE courseware.
- **2 `parallel-cli extract` primary-page license verification batches:**
  - `extract_afa227197227f6bb759b6a7c5d7e4ff8` (12 web/archive/NIST/Mendeley/Dataverse/OSF pages).
  - `extract_d5e4a0649dca0d307283bbdc77976c93` (Figshare `DsPCBSD+`, Figshare `ECF-Dataset`, OpenWA
    Pressbooks license chapter, and `TechnikWeber/OpenShortWave` README).
- **Direct API & primary-file verification** across GitHub, Codeberg, GitLab, Zenodo, Figshare,
  Hugging Face, and NASA NTRS APIs: pinning 40-character commit SHAs or DOIs, reading actual
  `LICENSE*` headers and README license sections, scanning for `CERN-OHL-S`/`W`/`1.2`, `GPL`/`AGPL`,
  `CC-BY-NC`/`ND`/`SA`, and SnapEDA/Ultra Librarian notices, and verifying NTRS copyright
  determination flags (`distribution`, `determinationType`, `containsThirdPartyMaterial`,
  `belongsToContractor`).

## Deduplication guarantee

Before primary verification, an automated index captured all **414** prior manifest entries,
**2,303** URLs, **341** normalized owners, **496** repository identifiers across all seven prior
research folders (`ai-training-circuits-2026-12-29`, Round 2 Codex/Neon, Round 3 Codex/Neon, and
`ai-pcb-layout-boards-2026-12-20`/`22`), plus **171** board names from `bench/corpus/`.

During screening, **3** exact prior repo/URL duplicates, **1** prior OER URL (`engineering-textbooks/4`),
and **14** repositories whose GitHub organization already appeared in Rounds 1–3 (`atopile/*`,
`tscircuit/*`, `greatscottgadgets/*`, `2AMLogic/*`, `iic-jku/*`, `google/*`,
`SJTU-YONGFU-RESEARCH-GRP/*`) were dropped so that [manifest.json](manifest.json) achieves **zero
URL, repository, DOI, owner, and `bench/corpus/` overlap** with all prior rounds.

## Primary-source license traps caught

1. **Badge vs. legal text contradiction on OpenWA Pressbooks (`openwa.pressbooks.pub/nehakardam18`):**
   The cover page displays a `CC-BY-4.0` badge, but `front-matter/licenses-and-permissions/`
   explicitly restricts both Derivatives (`ND`) and Commercial use (`NC`). Classified **`exclude`**.
2. **HF YAML card vs. README conflict (`nvidia/cdf-pcb-usd-dataset`):** Hugging Face metadata tags
   `license:cc-by-4.0`, yet `README.md` embeds a `CC-BY-NC` restriction and lacks a standalone
   `LICENSE` file. Classified **`exclude`**.
3. **GitHub SPDX vs. README hardware license (`ohmic-net/puca_dsp`):** Root `LICENSE` is `MIT`,
   causing GitHub's API to report `MIT`, but `README.md` explicitly places hardware design files
   under reciprocal `CERN-OHL-1.2`. Classified **`hold_copyleft_or_unclear`**.
4. **Zenodo Rights vs. HardwareX paper table (`PassStat`, Zenodo `5719382`):** Zenodo metadata lists
   `cc-by-4.0`, whereas the published HardwareX Specifications Table assigns `CERN-OHL-S-2.0` to
   hardware and `GPL-3.0` to software. Classified **`hold_copyleft_or_unclear`**.
5. **NASA NTRS API third-party screening:** Direct NTRS API checks confirmed
   `NTRS 19980218875` (`NASA-HDBK-4001`) and `NTRS 20180005658` (GSFC PCB failure analysis) as
   clean `GOV_PUBLIC_USE_PERMITTED` with `containsThirdPartyMaterial=false` and
   `belongsToContractor=false`, while catching `NTRS 20220012625` and `NTRS 20220012424` as
   `MAY_INCLUDE_COPYRIGHT_MATERIAL` (`containsThirdPartyMaterial=true` — placed in **`hold`**).
6. **Badge vs. prose ShareAlike conflict (`IAS-Uni-Siegen/PE_course`):** `LICENSE.text` is
   `CC-BY-4.0` while README prose claims Attribution-ShareAlike (`CC-BY-SA`). Classified **`hold`**.
7. **False-positive conflict cleared by context (`TechnikWeber/OpenShortWave`):** Automated conflict
   scanning flagged `CC-BY-ND` in `README.md`, which primary extraction proved was only the author's
   explanation of why prior art `(tr)uSDX` was *not* copied. `hardware/LICENSE` is verified
   `CERN-OHL-P-2.0`, root `LICENSE` is `MIT`, and `docs/LICENSE` is `CC-BY-4.0` (excluding
   `hardware/datasheets/`). Classified **`candidate_permissive`**.

## Inventory summary

[manifest.json](manifest.json) catalogs **86 audited net-new sources** (`training_approved: false`
on every entry):

| Source archetype | `candidate_permissive` | `hold_copyleft_or_unclear` | `exclude` | Total |
|---|---:|---:|---:|---:|
| Scientific, aerospace, physics & academic OSH | 9 | 4 | 4 | 17 |
| Public-domain standards, failures & CC-BY courses | 9 | 4 | 3 | 16 |
| SPICE / analog / mixed-signal / PDK measurement | 4 | 2 | 0 | 6 |
| Hardware revision-diff & bring-up errata (`Rev A -> B`) | 5 | 0 | 0 | 5 |
| Code-to-PCB declarative hardware (`atopile` / YAML / `KiKit`) | 8 | 0 | 0 | 8 |
| Non-GitHub forges & global high-speed/power/RF OSH | 12 | 5 | 0 | 17 |
| Visual / AOI / hyperspectral / X-ray CT / 3D PCB datasets | 11 | 3 | 3 | 17 |
| **Total** | **58** | **18** | **10** | **86** |

## Standout unconventional net-new discoveries (Top 25)

Every candidate below is verified permissive at primary source, 100% net-new against Rounds 1–3 and
`bench/corpus/`, and marked `training_approved: false` pending Item 625:

| Rank | ID / Source | Archetype | Verified License | Target AI Tiers | Key Artifacts & Unconventional Value |
|---:|---|---|---|---|---|
| 1 | [ds54e/zams](https://github.com/ds54e/zams/tree/feb8d0c8ff5df7b2369c471b1bf62b30f921749d) | SPICE / Measurement | `Apache-2.0` | Tier 3 SPICE/PMIC LLM | **454 SPICE netlists** + PMIC switching stability, loop-gain, AC/transient, and co-sim checks; directly targets v6 SPICE measurement lookup gap. |
| 2 | [osrf/ovc](https://github.com/osrf/ovc/tree/88c1077f226992cb98d1a0a2915292d178962e08) | Scientific / Robotics | `CERN-OHL-P-2.0` (hw) / `Apache-2.0` (sw) / `CC0-1.0` (docs) | Tier 2 GNN; Tier 3 SI/Red-Team | **18 KiCad PCBs, 150 schematics** across 5 stereo-vision FPGA/SoM hardware generations (exclude `udmabuf/orig/` GPL-2.0 driver). |
| 3 | [hjl6868/PCBCT-seg](https://github.com/hjl6868/PCBCT-seg/tree/2786b0576895a1e72172844b24e3333b6e33c181) | Visual / X-Ray CT | `CC-BY-4.0` | VLM `mmproj`; Tier 2 GNN | **48,436 files**: X-ray CT scans of 14 manufactured multilayer PCBs with 3,554 paired 512×512 wire/pad/via ground-truth masks. |
| 4 | [PabloSoage/kv260-ias2rf](https://github.com/PabloSoage/kv260-ias2rf/tree/0e27c533d293bc78b44757c5e36c9898261be358) | Rev-Diff / RF Audit | `Apache-2.0` | Tier 3 Red-Team/Diff-DPO; Tier 2 RF | Multiband SDR + X-band FMCW radar IF + Artix-7 carrier (2 PCBs, 14 sheets, `SIGNAL_INTEGRITY.md`, `AUDIT_Rev01`–`Rev08`). |
| 5 | [TechnikWeber/OpenShortWave](https://github.com/TechnikWeber/OpenShortWave/tree/b8713b7c6a8d3c168f310323a3998c934e119b59) | Global EU Open RF | `CERN-OHL-P-2.0` (hw) / `MIT` / `CC-BY-4.0` | Tier 2 RF GNN; Tier 3 RF/PA/EMI | KiCad 10 discrete polar SSB transceiver (2 PCBs: 5 W & 25 W GaN PA, 26 sheets, relay harmonic filters, self-calibrating TX/RX; excl. datasheets). |
| 6 | [bmurmann/EE628](https://github.com/bmurmann/EE628/tree/584e8c545005a8981f62e39a8414e55029e4a101) | University EE + SPICE | `MIT` | Tier 3 Analog/SPICE LLM | Graduate IC design course: **161 schematics, 105 SPICE decks, 1 KiCad PCB**, notebooks, and analytical derivations. |
| 7 | [bmurmann/Book-on-MOS-stages](https://github.com/bmurmann/Book-on-MOS-stages/tree/de27e86268c64867e51d257c338626f5080f1215) | Open EE Textbook | `CC-BY-4.0` (book) / `BSD-3-Clause` (code) | Tier 3 Analog Reasoning LLM | Complete gm/ID MOS amplifier textbook PDF + Jupyter/Python notebooks + SPICE decks + errata. |
| 8 | [eigenlucy/ESPHome-Panel](https://github.com/eigenlucy/ESPHome-Panel/tree/c842396cf214c9b2e43477092a3846dc56d67a1a) | Declarative `atopile` | `MIT` | Prompt-to-PCB GBNF; Tier 2 GNN | **87 `.ato`/`ato.yaml` declarative files paired with 30 `.kicad_pcb` and 18 `.kicad_sch` files** (ESP32-S3, buck-boost, Li-ion charger). |
| 9 | [eugenio/atostat](https://github.com/eugenio/atostat/tree/ba9c1094e8842aa4860be7610153a30e3b479480) | Declarative `atopile` | `MIT` | Prompt-to-PCB GBNF; Tier 3 Analog | **73 `.ato` files + KiCad PCB** for a modular 10 nA–1 A multichannel potentiostat/bipotentiostat. |
| 10 | [MPI-PCB Dataset (Zenodo 8213098)](https://zenodo.org/records/8213098) | Visual Inspection | `CC-BY-4.0` | VLM `mmproj` Diff/Rework | **16.06 GB**: 1,742 unmodified + 55 manually modified assembled-PCB images with registered before/after change masks. |
| 11 | [PCB-Vision (Zenodo 10617721)](https://zenodo.org/records/10617721) | Visual / Hyperspectral | `CC-BY-4.0` | VLM `mmproj` Component Critique | **10.86 GB**: RGB + 224-band hyperspectral imagery and pixel masks across 53 real assembled PCBs. |
| 12 | [Harvard Dataverse EE 3D Meshes](https://dataverse.harvard.edu/dataset.xhtml?persistentId=doi:10.7910/DVN/D3ODGT) | 3D Component Meshes | `CC0-1.0` | VLM 3D Critique; Tier 2 3D | **1.1 GB, 1,011 multi-rater semantically segmented 3D electronic component meshes** (STL/OFF/OBJ) in pure public domain. |
| 13 | [NTRS 20180005658 (NASA GSFC PCB Failure)](https://ntrs.nasa.gov/citations/20180005658) | US Gov Public Domain | `US-Gov-17-USC-105` | Tier 3 Red-Team/DFM; VLM | Verified federal work (`3p=false`, `contractor=false`): flight PCB microsectioning, delamination, barrel-crack, CAF, and solder failure taxonomy. |
| 14 | [NTRS 19980218875 (NASA-HDBK-4001)](https://ntrs.nasa.gov/citations/19980218875) | US Gov Public Domain | `US-Gov-17-USC-105` | Tier 3 EMC/Grounding LLM | Verified federal work (`3p=false`, `contractor=false`): spacecraft electrical grounding architecture, return isolation, and shield termination trade-offs. |
| 15 | [billmallard/Beech215PropController](https://github.com/billmallard/Beech215PropController/tree/da1868521a3562e59a6906a145bb49f41990f457) | Rev-Diff / Errata | `MIT` | Tier 3 Auto-Fix/Diff-DPO; Tier 2 | **6 KiCad PCBs, 6 schematics, 44 Gerbers** across consecutive Rev 3.2 -> 3.3 -> 3.4 with `REV3_*_CHANGES.md` logs. |
| 16 | [lightningspore/shieldsigner-dev](https://github.com/lightningspore/shieldsigner-dev/tree/3bd391b68b6c768f88318a62091c112573222937) | Rev-Diff / Bring-Up | `MIT` | Tier 3 Red-Team/DFM/Bring-Up | **7 KiCad PCBs, 30 schematics**, `BRINGUP-RESULTS.md`, `PCB-ORDER-READINESS.md`, and 7 phase bring-up logs. |
| 17 | [eggsampler/PCIeDMA](https://github.com/eggsampler/PCIeDMA/tree/df4827651171f241f310150c611160257e80f230) | High-Speed PCIe/FPGA | `MIT` | Tier 2 High-Speed GNN; Tier 3 SI | High-speed PCIe DMA capture card: 1 `.kicad_pcb`, **20 `.kicad_sch`**, 14 Gerbers, AC-coupled PCIe diff pairs + FPGA power sequencing. |
| 18 | [ik-786/spice-transient-solver](https://github.com/ik-786/spice-transient-solver/tree/fea74f99f44d01aa25d8a17d40292fc4f19729d8) | SPICE / Convergence | `MIT` | Tier 3 SPICE/Convergence LLM | **42 curated SPICE netlists** with ngspice waveform-oracle checks targeting PULSE defaults and nonlinear DC-OP convergence traps. |
| 19 | [edneymatheus/open-analog-diamond-testbench](https://github.com/edneymatheus/open-analog-diamond-testbench/tree/c7a2bc04cf7194b1e87954a668d210567f128019) | SPICE / Measurement | `MIT` | Tier 3 SPICE Tool-Calling | IHP SG13G2 SCH+PEX ngspice `.control` testbench suite producing structured DC/TRAN/AC PVT CSV pass/fail tables. |
| 20 | [mattpainter701/circuit-weaver](https://github.com/mattpainter701/circuit-weaver/tree/6ae2043fff9173e62619684434f24b7f1c2e75b5) | Declarative Spec-to-PCB | `MIT` | Prompt-to-PCB; Tier 3 Tool-Calling | Spec-to-KiCad pipeline with **16 `.kicad_pcb`, 14 `.kicad_sch`**, thermal-aware placement, and SPICE/BOM verification scripts. |
| 21 | [NREL/opet-hardware](https://github.com/NREL/opet-hardware/tree/7523b2b96a81c446c2e2c850d950e632f84a83bd) | US National Lab | `CERN-OHL-P-2.0` | Tier 3 Power/Creepage LLM | NREL solar I–V curve tracer & active load documenting IPC-2221 3,000 m altitude spacing and RS-485 bus biasing. |
| 22 | [OpenMCT (Zenodo 19986592 / HardwareX)](https://zenodo.org/records/19986592) | HardwareX / Zenodo | `CERN-OHL-P-2.0` | Tier 3 Control/Circuit LLM | Peer-reviewed HardwareX DC motor control kit where both paper (`CC-BY-4.0`) and Zenodo board files (`CERN-OHL-P-2.0`) are permissive. |
| 23 | [turmoni/bbc_micro_kicad](https://codeberg.org/turmoni/bbc_micro_kicad) | Codeberg Non-GitHub | `MIT` | Tier 2 Routing GNN; Tier 3 Bus | Codeberg-hosted full BBC Micro Issue 3 KiCad reimplementation: **24 hierarchical `.kicad_sch` sheets** + full motherboard `.kicad_pcb`. |
| 24 | [PhoenixTreeember/DeepPCB](https://github.com/PhoenixTreeember/DeepPCB/tree/08e98c4db5be2558732a572295b1309f89a0c7f5) | Visual Bare-PCB AOI | `MIT` | VLM `mmproj` Copper Critique | **3,021 images** (1,500 template-vs-test pairs) across 6 bare-copper defect classes (open, short, mousebite, spur, pinhole, spurious copper). |
| 25 | [Figshare ECF-Dataset (30998035)](https://figshare.com/articles/dataset/Electronic_component_surface_defect_dataset/30998035) | Visual Component AOI | `CC-BY-4.0` | VLM `mmproj` Assembly Critique | **3.26 GB** (published Jan 2026) high-resolution electronic component package/lead surface-defect dataset. |

## Additional verified permissive sources (entries 26–58)

- **Scientific / Aerospace / Medical OSH:** `mufpga/MicroFPGA-electronics` (EMBL HardwareX microscope FPGA, `MIT`), `PeterJBurke/Nanostat` (UC Irvine ESP32 potentiostat, `MIT`), `CalgaryToSpace/CTS-SAT-1-Solar-Panels` (flown CubeSat solar PCBs, `CERN-OHL-P-2.0`), `CameronBrooks11/PC104-Standard-KiCad` (CubeSat PC/104 templates pinned post-relicensing `CERN-OHL-P-2.0`), `gredzikk/kubisat` (4-board CubeSat stack, `MIT`), `Open-Vent-Bristol/OpenVent-Bristol_KiCad` (3-board emergency ventilator, `MIT`).
- **Public-Domain NIST Technical Notes & Courseware:** `NBS TN 1013` (TEM cell EMC), `NBS TN 1099` (EMC/EMI metrology), `NIST TN 1507` (OATS antenna uncertainty), `NIST TN 1885` (wireless coexistence & interference), `hegheyuxel/KiCad-PCB-Design-Workshop` (`MIT` / `CC-BY-4.0`).
- **SPICE / Analog:** `laiyao1/AnalogCoder` (AAAI 2025 Oral PySpice code-gen benchmark, `MIT`).
- **Rev-Diff / Tradeoff Errata:** `MuffinByteLabs/esp32s3-plant-monitor` (4L KiCad 10 fabricated Rev A bring-up log, `CERN-OHL-P-2.0`, excl. datasheets), `jaisor/SNAP_Power_Controller` (KiCad 10 solar MPPT with quantitative D1 reverse-leakage tradeoff + `CHANGELOG.md`, `CERN-OHL-P-2.0` / `MIT`).
- **Declarative Code-to-PCB:** `eigenlucy/uv-lamp` (54 `.ato` + 15 PCBs, `MIT`), `jaikr-dev/wled-board-atopile-workshop` (`Apache-2.0`), `edcs/kicad-yaml` (`MIT`), `kidmosey/SchGen` (KiCad 10 YAML generator, `Apache-2.0`), `yaqwsx/KiKit` (10 PCBs + panelization automation, `MIT`).
- **Global High-Speed / Power / Audio / Instruments:** `hackwinkel/scope_backend-hardware` (100 MS/s 16-bit oscilloscope + SPICE, `MIT`), `mxsparks/szg-c2c-txr4` (SYZYGY TXR4 high-speed diff-pair adapter, `CERN-OHL-P-2.0`), `nfs25/open-source-function-generator` (1 MHz bench generator, `CERN-OHL-P-2.0` / `MIT`, excl. 1 SnapEDA USB-C footprint), `petarivanov-msft/usb-c-eload` (KiCad 10 USB-C electronic load with MOSFET SOA thermal limits, `CERN-OHL-P-2.0` / `MIT`), `badgineer/MP2-ESC` (high-current 3-phase ESC, `BSD-3-Clause`), `techn0man1ac/SimpleBLDC` (650 W FOC controller, `MIT`), `newdigate/teensy-eurorack` (14-I/O Eurorack audio hardware, `MIT`), `BlackPancakes/RP2040-Logic-Analyzer` (`MIT`), `republicofmakers/HW-KICAD-MCU-STM32-External-ADC-DAC` (mixed-signal + SPICE, `MIT`).
- **Visual / AOI PCB Datasets:** `Zenodo 23307359` (`PCBSPDefect` DIP/FFC solder defects, `CC-BY-4.0`), `Figshare 24970329` (`DsPCBSD+`, `CC-BY-4.0`), `Mendeley vdj74sngvn/2` (`PCB-Defect` v2, `CC-BY-4.0`), `Mendeley t9d9zs3bmb/1` (`DefectDet`, `CC-BY-4.0`), `Mendeley fj4krvmrr5/4` (`Mixed PCB Defect` v4, `CC-BY-4.0`).

## Holds and exclusions summary

- **18 `hold_copyleft_or_unclear` entries:** NASA `NTRS 20220012625` & `20220012424` (NTRS `containsThirdPartyMaterial=true`), NASA LLIS failure cases (`#429`, `#561`, `#577`, `#768`, `#1398`, `#33502` — contractor/JPL screening needed), `IAS-Uni-Siegen/PE_course` (`CC-BY` vs `SA` conflict), `ohmic-net/puca_dsp` (`CERN-OHL-1.2` hw), `PassStat` (`Zenodo 5719382` `CC-BY` vs `CERN-OHL-S`), `ICDT-Inatel-Cubesat-Design-Team/TET-Module` (`CERN-OHL-W-2.0`), `buildacubesat-project/bac-hardware` (`CERN-OHL-S-2.0`), `power-progress-community/powerpc-laptop-mobo` (`CERN-OHL-1.2`), `NawfalMotii79/PLFM_RADAR` (`CERN-OHL-W-2.0`), `HarrySkySon/BitForge-SDR` (`CERN-OHL-S-2.0`), `arwidcool/BetterSPICE` (`AGPL-3.0`), `TU-Darmstadt-APQ/phase-frequency_detector` (`CERN-OHL-1.2`), `AmazonScience/RobustAD` & `kshitij1507/PCB-AOI` (HF cards lacking standalone `LICENSE` files), `FICS PCB X-ray` (unverified dataset portal terms), `Qucs/qucs-test` & `BOAB235/Design_of_1200W_LLC_DCDC` (missing root `LICENSE`).
- **10 `exclude` entries:** `nvidia/cdf-pcb-usd-dataset` (`CC-BY-NC` README conflict), `openwa.pressbooks.pub/nehakardam18` (`NC+ND` license page conflict), LUH Hannover heated PCB IR calibration (`CC-BY-NC-SA-4.0`), `dezoe/pcb-defect-multi-modal-dataset` (`CC-BY-NC-SA-4.0`), `yorkrobotlab/openkilo` (`CC-BY-NC-4.0`), HardwareX `BIMMS` / `K2 TIRF` (`CC-BY-NC-ND-4.0`) and `EIT` (`CC-BY-NC-SA-4.0`), US Navy NEETS Module 21 2013 (`copyrighted material` notice), and NC State RF textbook (`CC-BY-NC-4.0`).
