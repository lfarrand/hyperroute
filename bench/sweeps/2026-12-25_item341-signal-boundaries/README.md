# Item 341. Fast signals near edges and foreign region crossings on the 29 boards

Date: 25 December 2026
Toolchain: GCC 13.3.0 (`-O3`, `-DKR_WERROR=ON`), KiCad 10.0.9 (`kicad-cli` 10.0.9 and `pcbnew` 10.0.9 on Ubuntu 24.04 WSL2)
Limits: `3.0 H` for reference plane edge (`--plane-edge-h 3`) and `3.0 H` for board edge (`--board-edge-h 3`), where `H` is the stackup dielectric height above the reference plane.
Sources cited on each finding:
- Plane edge and board edge: Texas Instruments, *High Speed Layout Guidelines* (SCAA082A, 2017) and *PCB Design Guidelines for Reduced EMI* (SZZA009, 1999); Sierra Circuits, *High-Speed PCB Design Guide* (2020) also advises 3 track widths of reference plane on each side.
- Foreign region crossing: Analog Devices, *Basic Linear Design*, ch. 12 (2007); Texas Instruments, *PCB Design Guidelines for Reduced EMI* (SZZA009, 1999).

Every foreign region crossing in this list is a review point and not an error. No finding changes the board verdict, the exit code, or default routing.

## Method

1. **Designer copper.** Run `hyperroute --pcb-in <board.kicad_pcb> --audit-json <out.json>` directly on each of the 8 KiCad 10.0.9 demo boards and 21 `bench/corpus/krt` boards without routing or modifying the board.
2. **Routed copper.** Route the 8 KiCad demos with `tools/bench.py --demos --keep-pours -- --threads 4` and the 21 KRT boards with `tools/bench.py --boards bench/corpus/krt -- --threads 4`. Refill zones on each routed board with KiCad 10.0.9 (`pcbnew.ZONE_FILLER`), save the refilled `.kicad_pcb`, and run `hyperroute --pcb-in <routed.kicad_pcb> --audit-json <out.json>`.

When a board has no stackup dielectric height `H`, no fast nets with routed copper, or no filled reference copper on an adjacent layer, the edge check reports `not_run` or `partial` and does not guess a height.

## Kill criterion review for inferred regions

Item 341 states: *if the reviewer of ten findings finds that more than half come from a wrong region, keep the edge check and stop the region check until item 301 is done.*

With Tier-4 `netlist_cluster` regions included, the audit of designer copper across the 29 boards produced 453 foreign region findings: 443 from `netlist_cluster` and 10 from explicit schematic `sheet` regions. Review of the top 10 findings by crossing length showed that **9 of 10 (90%)** came from wrong `netlist_cluster` regions:
- `kit-dev-coldfire-xilinx_5213`: `analog_rf_RST_SW101` (`netlist_cluster`) misclassified a reset switch cluster as `analog_rf`, producing 13 false crossings (including `/QSPI_CLK`, `/QSPI_DIN`, `/IRQ-2`, `/IRQ-3`, `/DSPI_DOUT`) and mislabelling `Net-(D102-K)` as `analog_rf` (2 more crossings).
- `StickHub`: `power_C2` (`netlist_cluster`) grouped 19 USB bulk capacitors scattered around all six ports into one convex hull covering the board (37 of 50 findings).
- `fb_t2q_human`: `power_C1` (`netlist_cluster`) grouped 7 decoupling parts scattered across the board (29 of 29 findings).
- `orangecrab_ext_pll`: `power_U2`, `power_U7`, `power_U8`, `power_C30` and `power_U1` (`netlist_cluster`) grouped decoupling capacitors around the FPGA and memory (319 of 337 findings).

This triggered the kill criterion for Tier-4 `netlist_cluster` regions. The default audit therefore checks **explicit designer regions only** (`floorplan`, `kicad_group`, and schematic `sheet`) and leaves `include_inferred_regions = false` until item 301 raises inferred region agreement with designer groups to 90%. With explicit designer regions only, **9 of 9 (100%)** designer-copper findings and **11 of 11 (100%)** routed-copper findings are real schematic-sheet crossings.

## Summary across the 29 boards

| Suite | Board | Designer fast nets | Designer plane edge | Designer board edge | Designer foreign region | Routed fast nets | Routed plane edge | Routed board edge | Routed foreign region |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| demo | `ecc83-pp` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) |
| demo | `interf_u` | 1 | 0 (`not_run`) | 0 (`complete`) | 0 (`not_run`) | 1 | 0 (`not_run`) | 0 (`complete`) | 0 (`not_run`) |
| demo | `pic_programmer` | 2 | 1 (`partial`) | 1 (`complete`) | 0 (`not_run`) | 2 | 2 (`partial`) | 0 (`complete`) | 0 (`not_run`) |
| demo | `StickHub` | 16 | 27 (`complete`) | 26 (`complete`) | 0 (`not_run`) | 16 | 24 (`complete`) | 21 (`complete`) | 0 (`not_run`) |
| demo | `multichannel_mixer-unrouted` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`complete`) | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`complete`) |
| demo | `complex_hierarchy` | 0 | 0 (`not_run`) | 0 (`not_run`) | 4 (`complete`) | 0 | 0 (`not_run`) | 0 (`not_run`) | 4 (`complete`) |
| demo | `kit-dev-coldfire-xilinx_5213` | 13 | 29 (`complete`) | 0 (`complete`) | 3 (`complete`) | 13 | 30 (`complete`) | 0 (`complete`) | 3 (`complete`) |
| demo | `video` | 9 | 15 (`complete`) | 0 (`complete`) | 1 (`complete`) | 9 | 18 (`complete`) | 0 (`complete`) | 1 (`complete`) |
| KRT | `cap_chain` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 4 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) |
| KRT | `esp_prog` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 2 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) |
| KRT | `fb_t2q_fresh` | 6 | 0 (`not_run`) | 0 (`complete`) | 0 (`not_run`) | 5 | 0 (`not_run`) | 0 (`complete`) | 0 (`not_run`) |
| KRT | `fb_t2q_human` | 6 | 0 (`not_run`) | 0 (`complete`) | 0 (`not_run`) | 6 | 0 (`not_run`) | 1 (`complete`) | 0 (`not_run`) |
| KRT | `fb_t2q_pairs` | 6 | 0 (`not_run`) | 0 (`complete`) | 0 (`not_run`) | 5 | 0 (`not_run`) | 0 (`complete`) | 0 (`not_run`) |
| KRT | `fb_t2q_pairs2` | 6 | 0 (`not_run`) | 0 (`complete`) | 0 (`not_run`) | 4 | 0 (`not_run`) | 1 (`complete`) | 0 (`not_run`) |
| KRT | `flat_hierarchy` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`complete`) | 2 | 0 (`not_run`) | 0 (`complete`) | 0 (`complete`) |
| KRT | `glasgow_revC` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`complete`) | 26 | 0 (`not_run`) | 0 (`complete`) | 1 (`complete`) |
| KRT | `haasoscope_pro_max_test` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`complete`) | 36 | 0 (`not_run`) | 0 (`complete`) | 1 (`complete`) |
| KRT | `lvds_converter_dualclk` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 6 | 0 (`not_run`) | 3 (`complete`) | 0 (`not_run`) |
| KRT | `orangecrab_ext_pll` | 16 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 8 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) |
| KRT | `qfn_csi_underpad_diff` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 4 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) |
| KRT | `qfn_diffpair_escape` | 2 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) |
| KRT | `qfn_interior_pads` | 2 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) |
| KRT | `qfn_underpad_coupling` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) |
| KRT | `rp2350_fpga_eensy_prePlane` | 12 | 0 (`not_run`) | 0 (`complete`) | 1 (`complete`) | 7 | 0 (`not_run`) | 0 (`complete`) | 1 (`complete`) |
| KRT | `sonde_u` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 2 | 0 (`not_run`) | 2 (`complete`) | 0 (`not_run`) |
| KRT | `splitflap_driver` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 2 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) |
| KRT | `tigard` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 3 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) |
| KRT | `ulx3s` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 42 | 0 (`not_run`) | 0 (`complete`) | 0 (`not_run`) |
| KRT | `watchy` | 0 | 0 (`not_run`) | 0 (`not_run`) | 0 (`not_run`) | 7 | 0 (`not_run`) | 0 (`complete`) | 0 (`not_run`) |
| **Total** | **29 boards** | **97** | **72** | **27** | **9** | **212** | **74** | **28** | **11** |

## Longest edge findings (designer copper)

| Board | Code | Net | Signal layer | Ref layer | Length below limit | Min distance | Limit |
| --- | --- | --- | --- | --- | ---: | ---: | ---: |
| `video` | `si.plane-edge-proximity` | `/X_CLK` | `B.Cu` | `In2.Cu` | 145.58 mm (303.2 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `pic_programmer` | `si.plane-edge-proximity` | `/CLOCK-RB6` | `F.Cu` | `B.Cu` | 42.30 mm (28.0 H) | 0.000 mm (0.00 H) | 4.530 mm (3.0 H) |
| `video` | `si.plane-edge-proximity` | `/CLKCDA` | `B.Cu` | `In2.Cu` | 35.33 mm (73.6 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/XTAL` | `F.Cu` | `In1.Cu` | 35.01 mm (72.9 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/QSPI_CS1` | `B.Cu` | `In2.Cu` | 31.67 mm (66.0 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/QSPI_CS1` | `In1.Cu` | `In2.Cu` | 31.55 mm (65.7 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/DSI` | `B.Cu` | `In2.Cu` | 30.64 mm (63.8 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/QSPI_DIN` | `In1.Cu` | `In2.Cu` | 26.96 mm (56.2 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `video` | `si.plane-edge-proximity` | `/CLKCAD` | `F.Cu` | `In1.Cu` | 24.19 mm (50.4 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `video` | `si.plane-edge-proximity` | `/CLKCDA` | `F.Cu` | `In1.Cu` | 23.59 mm (49.1 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |

## Longest edge findings (routed copper)

| Board | Code | Net | Signal layer | Ref layer | Length below limit | Min distance | Limit |
| --- | --- | --- | --- | --- | ---: | ---: | ---: |
| `pic_programmer` | `si.plane-edge-proximity` | `/CLOCK-RB6` | `F.Cu` | `B.Cu` | 97.84 mm (64.8 H) | 0.000 mm (0.00 H) | 4.530 mm (3.0 H) |
| `video` | `si.plane-edge-proximity` | `/X_CLK` | `F.Cu` | `In1.Cu` | 57.71 mm (120.2 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `video` | `si.plane-edge-proximity` | `/CLKCAD` | `In2.Cu` | `In1.Cu` | 34.31 mm (71.5 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/XTAL` | `In1.Cu` | `In2.Cu` | 24.83 mm (51.7 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/xilinx/TCK` | `F.Cu` | `In1.Cu` | 23.95 mm (49.9 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/QSPI_CS2` | `F.Cu` | `In1.Cu` | 20.82 mm (43.4 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/QSPI_CS1` | `In1.Cu` | `In2.Cu` | 19.03 mm (39.6 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/QSPI_CLK` | `B.Cu` | `In2.Cu` | 17.95 mm (37.4 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/QSPI_CS2` | `In2.Cu` | `B.Cu` | 17.72 mm (36.9 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |
| `kit-dev-coldfire-xilinx_5213` | `si.plane-edge-proximity` | `/QSPI_CS0` | `B.Cu` | `In2.Cu` | 15.87 mm (33.1 H) | 0.000 mm (0.00 H) | 1.440 mm (3.0 H) |

## All foreign region crossings (review points, not errors)

### Designer copper (9 crossings)

| Board | Net | Net kind | Foreign region | Region kind (source) | Length inside (mm) |
| --- | --- | --- | --- | --- | ---: |
| `complex_hierarchy` | `/12Vext` | digital | `/ampli_ht_horizontal/` | `analog_rf` (`sheet`) | 4.19 |
| `complex_hierarchy` | `Net-(U102-CAP+)` | digital | `/ampli_ht_horizontal/` | `analog_rf` (`sheet`) | 17.45 |
| `complex_hierarchy` | `Net-(U102-CAP-)` | digital | `/ampli_ht_horizontal/` | `analog_rf` (`sheet`) | 5.87 |
| `complex_hierarchy` | `VCC` | power | `/ampli_ht_horizontal/` | `analog_rf` (`sheet`) | 30.80 |
| `kit-dev-coldfire-xilinx_5213` | `/VCCA` | power | `/xilinx/` | `digital` (`sheet`) | 3.37 |
| `kit-dev-coldfire-xilinx_5213` | `/VDDPLL` | power | `/inout_user/` | `digital` (`sheet`) | 14.21 |
| `kit-dev-coldfire-xilinx_5213` | `/VDDPLL` | power | `/xilinx/` | `digital` (`sheet`) | 14.21 |
| `video` | `+5F` | power | `/ESVIDEO-RVB/` | `digital` (`sheet`) | 29.70 |
| `rp2350_fpga_eensy_prePlane` | `/RP2354A/1V1` | power | `/T8F49I2X/` | `digital` (`sheet`) | 1.14 |

### Routed copper (11 crossings)

| Board | Net | Net kind | Foreign region | Region kind (source) | Length inside (mm) |
| --- | --- | --- | --- | --- | ---: |
| `complex_hierarchy` | `/12Vext` | digital | `/ampli_ht_horizontal/` | `analog_rf` (`sheet`) | 3.39 |
| `complex_hierarchy` | `Net-(U102-CAP+)` | digital | `/ampli_ht_horizontal/` | `analog_rf` (`sheet`) | 8.11 |
| `complex_hierarchy` | `Net-(U102-CAP-)` | digital | `/ampli_ht_horizontal/` | `analog_rf` (`sheet`) | 3.48 |
| `complex_hierarchy` | `VCC` | power | `/ampli_ht_horizontal/` | `analog_rf` (`sheet`) | 26.64 |
| `kit-dev-coldfire-xilinx_5213` | `/VCCA` | power | `/xilinx/` | `digital` (`sheet`) | 2.12 |
| `kit-dev-coldfire-xilinx_5213` | `/VDDPLL` | power | `/inout_user/` | `digital` (`sheet`) | 7.62 |
| `kit-dev-coldfire-xilinx_5213` | `/VDDPLL` | power | `/xilinx/` | `digital` (`sheet`) | 7.62 |
| `video` | `+5F` | power | `/ESVIDEO-RVB/` | `digital` (`sheet`) | 36.06 |
| `glasgow_revC` | `+5V` | power | `IO_Banks` | `digital` (`sheet`) | 11.55 |
| `haasoscope_pro_max_test` | `/fpga_ddr/VDD2` | power | `/fpga_adc/` | `digital` (`sheet`) | 68.78 |
| `rp2350_fpga_eensy_prePlane` | `/RP2354A/1V1` | power | `/T8F49I2X/` | `digital` (`sheet`) | 1.06 |
