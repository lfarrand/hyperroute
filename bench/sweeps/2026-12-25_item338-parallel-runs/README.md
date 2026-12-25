# Parallel runs and backward coupling on the 29 boards (item 338)

25 December 2026. HyperRoute audited all 29 benchmark boards (8 KiCad 10.0.9 demos and 21 KRT corpus boards) for parallel runs on both the designer copper and the HyperRoute-routed copper (`kicad-cli 10.0.9`).
No user limits were set, so `parallel_runs.status` was `list_only` with zero findings and no verdict change.

## 1. Twenty-nine board parallel-run list

Default scan window: same-layer edge-to-edge gap up to 1.5 mm, adjacent signal layers with XY copper overlap and no filled reference plane between them, minimum pair length 0.1 mm.
Routed snapshots come from `tools/kicad_roundtrip.py run` (`--threads 4`, `--keep-pours` on demos and boards with `keep_pours: true`), which does not save refilled zone polygons into `.routed.kicad_pcb`; therefore `Max Kb` is `-` on those snapshots because the audit refuses to estimate `Kb` without filled reference copper.

| Board | Suite | Designer pairs | Designer max same-layer (mm) | Designer max adj. unshielded (mm) | Designer max `Kb` | Routed pairs | Routed max same-layer (mm) | Routed max adj. unshielded (mm) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | demo | 2 | 2.29 | 0.00 | - | 0 | 0.00 | 0.00 |
| `interf_u` | demo | 189 | 58.42 | 7.62 | 0.1884 | 193 | 78.70 | 31.75 |
| `pic_programmer` | demo | 16 | 56.56 | 1.35 | 0.1571 | 10 | 47.95 | 25.88 |
| `StickHub` | demo | 158 | 18.16 | 3.08 | 0.2773 | 77 | 12.48 | 2.82 |
| `multichannel_mixer-unrouted` | demo | 16 | 34.40 | 1.36 | - | 35 | 11.10 | 6.30 |
| `complex_hierarchy` | demo | 19 | 19.15 | 5.97 | 0.2009 | 9 | 11.43 | 0.00 |
| `kit-dev-coldfire-xilinx_5213` | demo | 560 | 129.72 | 10.72 | 0.2630 | 516 | 53.86 | 29.34 |
| `video` | demo | 1636 | 373.90 | 228.18 | 0.1810 | 1439 | 134.23 | 163.25 |
| `cap_chain` | krt | 0 | 0.00 | 0.00 | - | 0 | 0.00 | 0.00 |
| `esp_prog` | krt | 0 | 0.00 | 0.00 | - | 28 | 10.60 | 6.20 |
| `fb_t2q_fresh` | krt | 197 | 7.96 | 0.99 | - | 271 | 31.87 | 13.95 |
| `fb_t2q_human` | krt | 457 | 35.03 | 11.38 | - | 242 | 33.19 | 20.01 |
| `fb_t2q_pairs` | krt | 197 | 7.96 | 0.99 | - | 271 | 31.87 | 13.95 |
| `fb_t2q_pairs2` | krt | 178 | 7.96 | 0.99 | - | 229 | 27.80 | 11.50 |
| `flat_hierarchy` | krt | 0 | 0.00 | 0.00 | - | 11 | 10.98 | 2.10 |
| `glasgow_revC` | krt | 0 | 0.00 | 0.00 | - | 443 | 31.72 | 10.25 |
| `haasoscope_pro_max_test` | krt | 0 | 0.00 | 0.00 | - | 65 | 28.81 | 13.60 |
| `lvds_converter_dualclk` | krt | 0 | 0.00 | 0.00 | - | 25 | 11.35 | 1.34 |
| `orangecrab_ext_pll` | krt | 342 | 2.87 | 2.10 | - | 141 | 13.82 | 6.00 |
| `qfn_csi_underpad_diff` | krt | 0 | 0.00 | 0.00 | - | 3 | 0.30 | 10.30 |
| `qfn_diffpair_escape` | krt | 1 | 2.11 | 0.00 | - | 0 | 0.00 | 0.00 |
| `qfn_interior_pads` | krt | 1 | 2.11 | 0.00 | - | 0 | 0.00 | 0.00 |
| `qfn_underpad_coupling` | krt | 0 | 0.00 | 0.00 | - | 0 | 0.00 | 0.00 |
| `rp2350_fpga_eensy_prePlane` | krt | 193 | 16.79 | 3.85 | - | 101 | 7.29 | 5.00 |
| `sonde_u` | krt | 0 | 0.00 | 0.00 | - | 6 | 3.59 | 5.67 |
| `splitflap_driver` | krt | 0 | 0.00 | 0.00 | - | 139 | 98.56 | 32.29 |
| `tigard` | krt | 0 | 0.00 | 0.00 | - | 220 | 19.88 | 9.00 |
| `ulx3s` | krt | 0 | 0.00 | 0.00 | - | 356 | 36.96 | 18.20 |
| `watchy` | krt | 0 | 0.00 | 0.00 | - | 83 | 12.24 | 3.75 |

## 2. Three canonical cross sections against a 2D Laplace field solver

An independent 2D boundary-conforming finite-volume Laplace solver computed the capacitance matrix `C` (with dielectric) and `C0` (in vacuum), giving `L = mu0 * eps0 * C0^-1` and `Kb = 0.25 * (kC + kL)`.
HyperRoute's 2D quasi-TEM Method of Moments model agrees with the finite-volume solver within 5.1% on all three cross sections.

| Cross section | Dimensions (`w`, `s` or `h_sep`, `t`, `h`, `er`) | 2D Laplace FVM `Kb` | HyperRoute MoM `Kb` | Relative error |
|---|---|---:|---:|---:|
| Microstrip | `w=200 um, s=200 um, t=35 um, h=200 um, er=4.5` | 0.0874 | 0.0842 | -3.67% |
| Symmetric stripline | `w=150 um, s=150 um, t=17.5 um, h1=h2=200 um, er=4.5` | 0.0743 | 0.0706 | -5.07% |
| Broadside dual-stripline | `w=150 um, h_sep=200 um, t=17.5 um, h1=h2=200 um, er=4.5` | 0.1487 | 0.1512 | +1.67% |

## 3. Kill criterion: 20 listed pairs against the 2D Laplace field solver

Twenty distinct stackup-backed pairs sampled across the full `Kb` range of the listed pairs on `StickHub`, `interf_u`, `kit-dev-coldfire-xilinx_5213`, and `video` were solved with the independent 2D Laplace FVM solver.

- Spearman rank correlation: `1.00000`
- Kendall tau: `1.00000` (`190` concordant pairs, `0` discordant pairs)
- Maximum absolute relative error: `3.75%`

The ranking order matches the field solver on all 20 pairs, so the backward-coupling estimate stays enabled.

| # | Board | Net A | Net B | Layer | Topology | Gap (um) | Height `h` (um) | HyperRoute `Kb` | 2D FVM `Kb` | Error |
|---:|---|---|---|---|---|---:|---:|---:|---:|---:|
| 1 | `StickHub` | `Net-(D16-1)` | `Net-(D17-1)` | `B.Cu` | microstrip | 150.0 | 1510.0 | 0.27721 | 0.28074 | -1.26% |
| 2 | `StickHub` | `+5V` | `/U2D-` | `F.Cu` | microstrip | 325.0 | 1510.0 | 0.21177 | 0.21385 | -0.97% |
| 3 | `StickHub` | `+1V8` | `/U2D-` | `B.Cu` | microstrip | 526.5 | 1510.0 | 0.17388 | 0.17475 | -0.50% |
| 4 | `StickHub` | `/U5D-` | `GND` | `F.Cu` | microstrip | 660.0 | 1510.0 | 0.15296 | 0.15287 | +0.06% |
| 5 | `kit-dev-coldfire-xilinx_5213` | `/DSPI_DOUT` | `/QSPI_DIN` | `F.Cu` | microstrip | 242.0 | 480.0 | 0.14470 | 0.14771 | -2.04% |
| 6 | `interf_u` | `/MA16` | `/MD5` | `F.Cu` | microstrip | 838.2 | 1510.0 | 0.13371 | 0.13492 | -0.89% |
| 7 | `kit-dev-coldfire-xilinx_5213` | `/GPT3` | `/PWM5` | `B.Cu` | microstrip | 635.0 | 995.0 | 0.12286 | 0.12351 | -0.53% |
| 8 | `StickHub` | `/U1D+` | `/U2D-` | `B.Cu` | microstrip | 1113.1 | 1510.0 | 0.10141 | 0.10098 | +0.42% |
| 9 | `kit-dev-coldfire-xilinx_5213` | `/AN4` | `GND` | `F.Cu` | microstrip | 435.0 | 480.0 | 0.08958 | 0.09083 | -1.37% |
| 10 | `video` | `/TVRAM23` | `/X_PROG-` | `F.Cu` | microstrip | 507.2 | 480.1 | 0.08077 | 0.08101 | -0.29% |
| 11 | `kit-dev-coldfire-xilinx_5213` | `/IRQ-3` | `/RSTI-` | `F.Cu` | microstrip | 571.5 | 480.0 | 0.06850 | 0.06915 | -0.94% |
| 12 | `video` | `+3.3V` | `/buspci.sch/P_AD13` | `B.Cu` | microstrip | 683.0 | 480.1 | 0.05709 | 0.05688 | +0.38% |
| 13 | `video` | `/graphic/IA0` | `/graphic/IA1` | `F.Cu` | microstrip | 733.9 | 480.1 | 0.05211 | 0.05195 | +0.31% |
| 14 | `kit-dev-coldfire-xilinx_5213` | `Net-(U202-C2+)` | `Net-(U202-C2-)` | `F.Cu` | microstrip | 774.7 | 480.0 | 0.04644 | 0.04724 | -1.70% |
| 15 | `video` | `/BLANK-` | `/PCA0` | `In1.Cu` | microstrip | 943.0 | 480.1 | 0.03659 | 0.03632 | +0.76% |
| 16 | `video` | `GND` | `Net-(U10-SYNC_DET)` | `F.Cu` | microstrip | 1041.2 | 480.1 | 0.03145 | 0.03106 | +1.26% |
| 17 | `video` | `/CAS2-` | `GND` | `F.Cu` | microstrip | 1156.0 | 480.1 | 0.02664 | 0.02634 | +1.12% |
| 18 | `kit-dev-coldfire-xilinx_5213` | `/DDAT2` | `/DSO` | `F.Cu` | microstrip | 1250.6 | 480.0 | 0.02371 | 0.02352 | +0.81% |
| 19 | `video` | `/DQ5` | `/graphic/RESERV1` | `In2.Cu` | microstrip | 1349.4 | 480.1 | 0.02063 | 0.02029 | +1.67% |
| 20 | `kit-dev-coldfire-xilinx_5213` | `/AN1` | `/AN5` | `In2.Cu` | stripline | 1397.0 | 480.0 | 0.00283 | 0.00294 | -3.75% |
