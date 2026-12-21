# Item 124: 29-board assembly placement audit scan

**Date:** 2026-12-20
**KiCad corpus version:** `10.0.9` (8 demos + 21 `bench/corpus/krt` boards)
**Default thresholds:** `solder_heat_near_mm = 2.7`, `hole_covered_margin_mm = 0.0`, `hole_head_clear_mm = auto` (`M2 = 2.4`, `M2.5 = 2.85`, `M3 = 3.3`, `M4 = 4.2` mm)

This read-only scan runs `hyperroute --pcb-in <board> --audit-json <out>` across all 29 benchmark boards.
Every input `.kicad_pcb` file kept the same `SHA-256` digest before and after the scan (`29/29` unchanged).
Every `hole-covered` finding is an assembly-sequence note (`severity = note`, `refusal = false`).

## Totals

- Boards scanned: **29** (8 KiCad demos, 21 KRT corpus boards)
- `solder-heat-near`: **149**
- `hole-covered` (assembly-sequence notes): **2**
- `hole-head-clear`: **32**
- Total findings: **183**

## Per-board count table

| Suite | Board | `solder-heat-near` | Min solder gap (mm) | `hole-covered` (note) | Max overhang (mm) | `hole-head-clear` | Min head edge (mm) | `SHA-256` unchanged |
|---|---|---:|---:|---:|---:|---:|---:|---|
| kicad-demo | `ecc83-pp` | 0 | - | 0 | - | 0 | - | yes |
| kicad-demo | `interf_u` | 0 | - | 0 | - | 0 | - | yes |
| kicad-demo | `pic_programmer` | 0 | - | 0 | - | 0 | - | yes |
| kicad-demo | `StickHub` | 0 | - | 1 | 2.750 | 20 | 0.951 | yes |
| kicad-demo | `multichannel_mixer-unrouted` | 0 | - | 0 | - | 0 | - | yes |
| kicad-demo | `complex_hierarchy` | 0 | - | 0 | - | 0 | - | yes |
| kicad-demo | `kit-dev-coldfire-xilinx_5213` | 3 | 1.697 | 0 | - | 0 | - | yes |
| kicad-demo | `video` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `cap_chain` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `esp_prog` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `fb_t2q_fresh` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `fb_t2q_human` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `fb_t2q_pairs` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `fb_t2q_pairs2` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `flat_hierarchy` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `glasgow_revC` | 86 | 0.506 | 0 | - | 0 | - | yes |
| krt-corpus | `haasoscope_pro_max_test` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `lvds_converter_dualclk` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `orangecrab_ext_pll` | 11 | 0.403 | 0 | - | 10 | 1.805 | yes |
| krt-corpus | `qfn_csi_underpad_diff` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `qfn_diffpair_escape` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `qfn_interior_pads` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `qfn_underpad_coupling` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `rp2350_fpga_eensy_prePlane` | 9 | 2.502 | 0 | - | 0 | - | yes |
| krt-corpus | `sonde_u` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `splitflap_driver` | 0 | - | 0 | - | 0 | - | yes |
| krt-corpus | `tigard` | 0 | - | 0 | - | 1 | 3.084 | yes |
| krt-corpus | `ulx3s` | 6 | 0.366 | 1 | 0.180 | 1 | 3.281 | yes |
| krt-corpus | `watchy` | 34 | 0.683 | 0 | - | 0 | - | yes |

Raw per-board digests, counts, and threshold records are in [results.json](results.json).
