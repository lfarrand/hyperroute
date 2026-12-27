# Complex public KiCad boards

19 complex public KiCad boards gathered on 27 December 2026 to stress-test HyperRoute across
high-speed networking (25G SFP28 / 10GBASE-T), video/PCIe/GPU carriers, DDR3/DDR5/LPDDR5 memory,
high-layer FPGA instrumentation, CERN/LBNL/ESA aerospace hardware, and laptop/SBC mainboards.
Keep this corpus out of the sealed evaluation (`bench/corpus/heldout`). The eight demos,
21 KRT boards, and six Antmicro boards in `bench/corpus/large` stay in their own suites.

**These are third-party designs and are not under HyperRoute's AGPL-3.0-or-later licence.**
Each board retains its upstream licence (15 permissive: Apache-2.0, MIT, BSD-3-Clause,
CERN-OHL-P-2.0; 4 reciprocal/copyleft: CERN-OHL-1.2, CERN-OHL-W-2.0, GPL-3.0). Verbatim upstream
`LICENSE` files are included in every board folder whose upstream repository ships one (17 of 19).

## Git LFS storage

All 19 `.kicad_pcb` files (~444 MB) are tracked in Git LFS via `.gitattributes`
(`bench/corpus/complex/**/*.kicad_pcb filter=lfs diff=lfs merge=lfs -text`). Project files
(`.kicad_pro`, `.kicad_dru`), licences, manifests, and provenance stay in regular git.
Run `git lfs pull --include="bench/corpus/complex/**"` to materialise the boards locally;
`tests/python/test_corpus_complex.py` verifies exact SHA-256 and byte sizes against either
materialised boards or Git LFS pointers.

## KiCad 10.0.9 conversion, drill fixes, and provenance

All 17 pre-KiCad-10 boards (3 KiCad 5, 2 KiCad 6, 1 KiCad 8, 11 KiCad 9) were opened and
re-saved in KiCad 10.0.9 (`pcbnew.LoadBoard` / `pcbnew.SaveBoard`) so every `.kicad_pcb` in this
folder uses KiCad 10 file format (`20260206`) with a matching `.kicad_pro`. The two native
KiCad 10 boards (`ducktop2-center`, `satnogs-comms`) were kept byte-for-byte unmodified.
Legacy KiCad 5 `.pro` files were dropped during conversion because KiCad 10.0.9 `pcbnew.LoadBoard`
crashes (`0xC0000005`) when loading those three KiCad 5 boards with a `.pro` file beside them;
KiCad 10's save step converted each board's `(setup ...)` and `(net_class ...)` rules into a
`.kicad_pro` and canonicalised custom KiCad 5 copper layer names (`Top`/`L2_GND`/..., `TOP_GND`/`SIGNAL1`/...)
into standard `*.Cu` declarations with user labels.

Two Antmicro projects exported through-via drills below their own `min_through_hole_diameter`
project limit (`100 µm` class `via_drill` vs. `200 µm` on `sdi-mipi-video-converter` and `150 µm`
on `thunderbolt-10gbe-adapter`). Both `.kicad_pro` files were updated so every net class's
`via_drill` matches its board minimum (`Via[0-7]_450:200_um` and `Via[0-7]_450:150_um`),
verified with a live KiCad 10.0.9 DRC control (0 `drill_out_of_range` errors).

Every modified design (all 17 converted boards) carries prominent dated modification notices
(`2026-12-27`, maintainer `Lee Farrand <lee@leefarrand.com>`) in three places so notices travel
with each design and each modified file (satisfying Apache 2.0 §4(b), CERN OHL 1.2 §3.4(b),
CERN OHL-P/W 2.0 §3.3(b), and GPLv3 §5(a)-(b)): a per-board `MODIFICATIONS.md`, a native KiCad
`title_block` comment in each modified `.kicad_pcb`, and `text_variables.MODIFICATION_NOTICE` in
each modified `.kicad_pro`. All upstream copyright, attribution, title-block, and licence notices
are retained verbatim. Both `upstream_sha256` (original bytes) and `sha256` (on-disk bytes) are
recorded in [sources.json](sources.json).

| Board | Category | Source revision | Orig. KiCad | Attribution | Licence | Modifications |
|---|---|---|---|---|---|---|
| [acubesat-obc](https://gitlab.com/acubesat/obc/obc-pcb/-/tree/4bf4822e7011d3749c77bccfa8234e9658ec4999) | ESA Fly Your Satellite! OBC | `4bf4822e70` | `20211014` | SpaceDot / AcubeSAT team | [CERN-OHL-P-2.0](acubesat-obc/LICENSE) | [MODIFICATIONS.md](acubesat-obc/MODIFICATIONS.md) |
| [artix-dc-scm](https://github.com/antmicro/artix-dc-scm/tree/b9856f78179fce0739a4955dd4ed5f912619efe6) | Data-center FPGA BMC | `b9856f7817` | `20241229` | Copyright (c) 2020-2025 Antmicro | [Apache-2.0](artix-dc-scm/LICENSE) | [MODIFICATIONS.md](artix-dc-scm/MODIFICATIONS.md) |
| [berkeleylab-marble](https://github.com/BerkeleyLab/Marble/tree/a426777d92c0f22a546d4740b419a3937e0c1f90) | DOE accelerator dual-FMC FPGA carrier | `a426777d92` | `20211014` | Lawrence Berkeley National Laboratory (LBNL) | CERN-OHL-1.2 | [MODIFICATIONS.md](berkeleylab-marble/MODIFICATIONS.md) |
| [cern-fmc-nanofip](https://gitlab.cern.ch/be-cem-edl/diot/worldfip/fmc-nanofip/fmc-nanofip-pcb/-/tree/5c03a99ff220f327fa1ff1bde8f1d9907a37f63d) | CERN DIOT WorldFIP FMC (custom layer names) | `5c03a99ff2` | `20171130` | CERN (BE-CEM-EDL / OHWR) | CERN-OHL-W-2.0 | [MODIFICATIONS.md](cern-fmc-nanofip/MODIFICATIONS.md) |
| [ddr5-testbed](https://github.com/antmicro/ddr5-testbed/tree/5db9286b45b5ad9b44f2d82230609038476f95b9) | DDR5 memory testbed (xp0.dev/pcb) | `5db9286b45` | `20241229` | Copyright (c) 2022-2025 Antmicro | [Apache-2.0](ddr5-testbed/LICENSE) | [MODIFICATIONS.md](ddr5-testbed/MODIFICATIONS.md) |
| [ducktop2-center](https://github.com/EwoudVV/ducktop2/tree/fe064df8ce8e7a908d68a94ddd9343584e4a73c7) | 16-inch x86 laptop mainboard | `fe064df8ce` | `20260206` | Copyright (c) 2026 Ewoud Van Vooren | [MIT](ducktop2-center/LICENSE) | unmodified |
| [haasoscope-pro](https://github.com/drandyhaas/HaasoscopePro/tree/7932cb1acdad7f706d55f05e5d71010db31d6646) | High-speed ADC + FPGA oscilloscope | `7932cb1acd` | `20241229` | Copyright (c) 2024 Andy Haas | [MIT](haasoscope-pro/LICENSE) | [MODIFICATIONS.md](haasoscope-pro/MODIFICATIONS.md) |
| [latentred-linecard](https://github.com/azonenberg/latentred/tree/c1cb6a079957fdbc0d2a1e5df4a0028df8988178) | Network switch | `c1cb6a0799` | `20241229` | Copyright (c) 2024 Andrew Zonenberg | [BSD-3-Clause](latentred-linecard/LICENSE) | [MODIFICATIONS.md](latentred-linecard/MODIFICATIONS.md) |
| [latentred-switch-engine](https://github.com/azonenberg/latentred/tree/c1cb6a079957fdbc0d2a1e5df4a0028df8988178) | Network switch | `c1cb6a0799` | `20241229` | Copyright (c) 2024 Andrew Zonenberg | [BSD-3-Clause](latentred-switch-engine/LICENSE) | [MODIFICATIONS.md](latentred-switch-engine/MODIFICATIONS.md) |
| [lpddr5-testbed](https://github.com/antmicro/lpddr5-testbed/tree/cea331b8c5e3f1c47fce71aa02077f7295c96107) | LPDDR5 WFBGA testbed | `cea331b8c5` | `20241229` | Copyright (c) 2023-2025 Antmicro | [Apache-2.0](lpddr5-testbed/LICENSE) | [MODIFICATIONS.md](lpddr5-testbed/MODIFICATIONS.md) |
| [oculink-10gbe-adapter](https://github.com/antmicro/oculink-10gbe-adapter/tree/abfbcdadc1af2e11104028f391b94d634748a3f2) | Network card (10GbE NIC) | `abfbcdadc1` | `20241229` | Copyright (c) 2025-2026 Antmicro | [Apache-2.0](oculink-10gbe-adapter/LICENSE) | [MODIFICATIONS.md](oculink-10gbe-adapter/MODIFICATIONS.md) |
| [olimex-imx8mp-som-evb](https://github.com/OLIMEX/iMX8MP-SOM-EVB/tree/54724b6c9ba75aaab09046f3e3a27aca5d20024d) | i.MX 8M Plus baseboard (xp0.dev/pcb) | `54724b6c9b` | `20171130` | Copyright (c) OLIMEX Ltd | [GPL-3.0](olimex-imx8mp-som-evb/LICENSE) | [MODIFICATIONS.md](olimex-imx8mp-som-evb/MODIFICATIONS.md) |
| [osm-l-bmc-som](https://github.com/antmicro/osm-l-bmc-som/tree/241e7d299ee2facb4149a8df5f21f0102b09e6a9) | Data-center FPGA/BMC SoM | `241e7d299e` | `20241229` | Copyright (c) 2023-2025 Antmicro | [Apache-2.0](osm-l-bmc-som/LICENSE) | [MODIFICATIONS.md](osm-l-bmc-som/MODIFICATIONS.md) |
| [satnogs-comms](https://gitlab.com/librespacefoundation/satnogs-comms/satnogs-comms-hardware/-/tree/ec0102485de8f360bc64aeebd0847159a49d6a58) | ESA-supported CubeSat RF transceiver | `ec0102485d` | `20260206` | Libre Space Foundation | [CERN-OHL-1.2](satnogs-comms/LICENSE) | unmodified |
| [sdi-mipi-video-converter](https://github.com/antmicro/sdi-mipi-video-converter-hw/tree/5e181748d4a3a20ef88889025bc3085ef7652e36) | Video / FPGA converter | `5e181748d4` | `20241229` | Copyright (c) 2022-2025 Antmicro | [Apache-2.0](sdi-mipi-video-converter/LICENSE) | [MODIFICATIONS.md](sdi-mipi-video-converter/MODIFICATIONS.md) |
| [sodimm-ddr5-tester](https://github.com/antmicro/sodimm-ddr5-tester/tree/05b265a75b87d63862323082bfdcb62949d22647) | DDR5 memory tester | `05b265a75b` | `20241229` | Copyright (c) 2023-2025 Antmicro | [Apache-2.0](sodimm-ddr5-tester/LICENSE) | [MODIFICATIONS.md](sodimm-ddr5-tester/MODIFICATIONS.md) |
| [thunderbolt-10gbe-adapter](https://github.com/antmicro/thunderbolt-10gbe-adapter/tree/0097d4ea868c25498fb966b2110dd78354d77d2c) | Network card (10GbE NIC) | `0097d4ea86` | `20241229` | Copyright (c) 2026 Antmicro | [Apache-2.0](thunderbolt-10gbe-adapter/LICENSE) | [MODIFICATIONS.md](thunderbolt-10gbe-adapter/MODIFICATIONS.md) |
| [thunderbolt-gpu-adapter](https://github.com/antmicro/thunderbolt-gpu-adapter/tree/38c0fec2c90b4de71055595fcaaffbbabae7975a) | PCIe x16 GPU carrier | `38c0fec2c9` | `20240108` | Copyright (c) 2023-2024 Antmicro | [Apache-2.0](thunderbolt-gpu-adapter/LICENSE) | [MODIFICATIONS.md](thunderbolt-gpu-adapter/MODIFICATIONS.md) |
| [zynq-dft-board](https://github.com/juliancoy/zynqPCB/tree/5cb7c703f831d22c567289728a168692498f59f9) | Zynq-7000 + DDR3 (custom layer names) | `5cb7c703f8` | `20171130` | Copyright (c) 2021 Julian Loiacono | [MIT](zynq-dft-board/LICENSE) | [MODIFICATIONS.md](zynq-dft-board/MODIFICATIONS.md) |

## Deduplication

On 27 December 2026, all 19 boards passed geometry and file deduplication against every existing
HyperRoute corpus (`krt`, `heldout`, `copperhead`, `large`) with 0 exact SHA-256 duplicates,
0 geometry-hash duplicates, and 0 near-duplicates at the 0.85 Jaccard threshold:

```sh
python3 tools/heldout_corpus.py dedupe --candidates bench/corpus/complex --references krt=bench/corpus/krt heldout=bench/corpus/heldout copperhead=bench/corpus/copperhead large=bench/corpus/large
```

## Screening results (KiCad 10.0.9 + HyperRoute dry-run probe)

On 27 December 2026, all 19 boards were screened on Windows with KiCad 10.0.9 (`pcbnew` 10.0.9
and `kicad-cli` 10.0.9) and an offline C++ dry-run probe linked against `kr_core` at commit
`3fbd1cfd2`. For each board, a temporary copy was stripped of tracks, vias, and copper pours
(`kicad_roundtrip.prepare`, keeping rule areas) and exported to DSN. The probe read the DSN with
default options and `kicad_roundtrip.project_rules` floors, applied the safety margin, ran
`plan_nets`, `plan_existing`, `report_existing`, and `choose_grid`, and stopped before search.
All 19 boards loaded cleanly in KiCad 10.0.9 with 0 DSN net-class mismatches, 0 missing pins,
0 via-drill conflicts, and 0 probe errors.

| Board | Layers | Outline (mm) | KiCad conns | Probe conns | Off-board pads | Grid (cols × rows) | Pitch (µm) | Cells | Stripped DRC | Notes |
|---|---:|---|---:|---:|---:|---|---:|---:|---:|---|
| `acubesat-obc` | 8 | 90.17 × 95.9 | 938 | 938 | 0 | 1,088 × 1,156 | 83.3333 | 10,061,824 | 26 | clean |
| `artix-dc-scm` | 8 | 90 × 120.41 | 1,710 | 1,710 | 0 | 1,805 × 2,414 | 50 | 34,858,160 | 0 | clean |
| `berkeleylab-marble` | 12 | 180 × 150 | 3,766 | 3,780 | 2 | 2,426 × 2,023 | 74.35 | 58,893,576 | 23 | coarsened (<60M); probe +14 vs KiCad; 2 off-board |
| `cern-fmc-nanofip` | 8 | 76.5 × 69 | 622 | 626 | 1 | 771 × 695 | 100 | 4,286,760 | 201 | probe +4 vs KiCad; 1 off-board |
| `ddr5-testbed` | 6 | 69.6 × 30 | 255 | 255 | 0 | 1,258 × 545 | 55.5556 | 4,113,660 | 0 | clean |
| `ducktop2-center` | 8 | 227 × 185 | 2,313 | 2,396 | 0 | 3,005 × 2,450 | 75.6697 | 58,898,000 | 0 | coarsened (<60M); 160 opt/untranslated `.kicad_dru`; probe +83 vs KiCad |
| `haasoscope-pro` | 10 | 224.5 × 160 | 1,820 | 1,820 | 0 | 2,875 × 2,050 | 78.2494 | 58,937,500 | 0 | coarsened (<60M) |
| `latentred-linecard` | 6 | 185 × 93 | 2,643 | 2,643 | 0 | 3,335 × 1,679 | 55.5556 | 33,596,790 | 0 | clean |
| `latentred-switch-engine` | 10 | 151 × 111 | 1,581 | 1,581 | 0 | 2,828 × 2,080 | 53.4968 | 58,822,400 | 0 | coarsened (<60M); 1 opt/untranslated `.kicad_dru` |
| `lpddr5-testbed` | 6 | 69.62 × 40 | 863 | 866 | 0 | 1,119 × 645 | 62.5 | 4,330,530 | 1 | probe +3 vs KiCad |
| `oculink-10gbe-adapter` | 8 | 70 × 100 | 1,311 | 1,315 | 0 | 985 × 1,405 | 71.4286 | 11,071,400 | 6 | probe +4 vs KiCad |
| `olimex-imx8mp-som-evb` | 4 | 154.6 × 101.8 | 997 | 1,013 | 0 | 2,197 × 1,448 | 70.5556 | 12,725,024 | 4 | probe +16 vs KiCad |
| `osm-l-bmc-som` | 10 | 45 × 45 | 1,627 | 1,627 | 0 | 1,085 × 1,085 | 41.6667 | 11,772,250 | 0 | 41 opt/untranslated `.kicad_dru` |
| `satnogs-comms` | 6 | 90.17 × 95.89 | 1,631 | 1,818 | 13 | 3,037 × 3,229 | 29.7411 | 58,838,838 | 11 | coarsened (<60M); probe +187 vs KiCad; 13 off-board |
| `sdi-mipi-video-converter` | 8 | 100 × 70 | 1,079 | 1,083 | 0 | 1,605 × 1,125 | 62.5 | 14,445,000 | 5 | via_drill raised to project min; 14 opt/untranslated `.kicad_dru`; probe +4 vs KiCad |
| `sodimm-ddr5-tester` | 12 | 138 × 102.75 | 1,915 | 1,943 | 0 | 2,565 × 1,911 | 53.9217 | 58,820,580 | 5 | coarsened (<60M); 29 opt/untranslated `.kicad_dru`; probe +28 vs KiCad |
| `thunderbolt-10gbe-adapter` | 8 | 70 × 110 | 1,883 | 1,901 | 0 | 1,405 × 2,205 | 50 | 24,784,200 | 2 | via_drill raised to project min; 12 opt/untranslated `.kicad_dru`; probe +18 vs KiCad |
| `thunderbolt-gpu-adapter` | 6 | 163.61 × 32 | 1,074 | 1,084 | 0 | 3,278 × 645 | 50 | 12,685,860 | 70 | probe +10 vs KiCad |
| `zynq-dft-board` | 8 | 120 × 60 | 1,187 | 1,191 | 0 | 2,405 × 1,205 | 50 | 23,184,200 | 180 | probe +4 vs KiCad |

## Edge cases exposed by screening

1. **60M-cell grid cap and coarsening (6 boards):** `berkeleylab-marble` (53.5 → 74.35 µm),
   `ducktop2-center` (50 → 75.67 µm), `haasoscope-pro` (46.95 → 78.25 µm), `latentred-switch-engine`
   (52 → 53.50 µm), `satnogs-comms` (25 → 29.74 µm), and `sodimm-ddr5-tester` (52.5 → 53.92 µm)
   all hit the default 60M-cell ceiling.
2. **KiCad ratsnest vs. probe connection deltas (11 boards):** Same-net touching/overlapping pads
   (thermal pad arrays, split mechanical/shield pads, vias-in-pad) are merged by KiCad's ratsnest
   but counted separately before search in HyperRoute's DSN pad plan — largest deltas on
   `satnogs-comms` (+187), `ducktop2-center` (+83), `sodimm-ddr5-tester` (+28),
   `thunderbolt-10gbe-adapter` (+18), `olimex-imx8mp-som-evb` (+16), and `berkeleylab-marble` (+14).
3. **Off-board pads (3 boards):** `satnogs-comms` (13 off-board pads; KiCad on-board count 1,631
   exceeds all-pads 1,628 because excluding off-board pads splits a bridged pad group),
   `berkeleylab-marble` (2 off-board pads on `J10-6`), and `cern-fmc-nanofip` (1 off-board pad).
4. **Multi-via-class designs (3 boards):** `cern-fmc-nanofip`, `haasoscope-pro`, and `satnogs-comms`
   define multiple through-via padstacks across net classes (all meeting their project minima).
5. **Untranslated `.kicad_dru` custom rules (6 boards):** `ducktop2-center` has 160 untranslated
   constraints (in addition to 3 width floors), `osm-l-bmc-som` has 41, `sodimm-ddr5-tester` has 29,
   `sdi-mipi-video-converter` has 14, `thunderbolt-10gbe-adapter` has 12, and
   `latentred-switch-engine` has 1.
6. **Stripped-board baseline DRC errors (12 boards):** Always compare post-route DRC against the
   stripped baseline rather than raw error counts. Notable baselines: `cern-fmc-nanofip` (201:
   199 `malformed_courtyard`, 2 `copper_edge_clearance`), `zynq-dft-board` (180: 178
   `solder_mask_bridge`, 2 `shorting_items`), `thunderbolt-gpu-adapter` (70: 60 `padstack`,
   5 `courtyards_overlap`, 4 `annular_width`, 1 `hole_clearance`), `acubesat-obc` (26),
   `berkeleylab-marble` (23), and `satnogs-comms` (11).
7. **High copper-pour counts:** `olimex-imx8mp-som-evb` has 623 zones, `satnogs-comms` 124,
   `thunderbolt-10gbe-adapter` 113, `berkeleylab-marble` 110, and `oculink-10gbe-adapter` 110.

## Usage

```bash
git lfs pull --include="bench/corpus/complex/**"
python3 tools/corpus.py show bench/corpus/complex
python3 tests/python/test_corpus_complex.py -v
```
