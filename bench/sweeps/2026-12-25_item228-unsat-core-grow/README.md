# Item 228: UNSAT core window growth across 29 benchmark boards

**Date:** 2026-12-25
**Plan item:** 228
**Base commit:** `dcdda265`
**Environment:** WSL2 Ubuntu 24.04 x86_64 on AMD Ryzen 9 9950X3D2, `g++-13` Release (`-O3 -Werror`), KiCad `10.0.9`, ordinary pages (no `--large-pages`), slot `PC in use` (functional, connection count, solver-conflict, A* expansion, and KiCad `10.0.9` DRC verification only; zero wall-clock speed claims).

## Result and kill-criterion verdict

- **Default vs `--core-grow` (all 29 boards, live KiCad `10.0.9`):**
  - Default routing: `6,729 / 7,523` routed (`2,805 / 2,835` on 8 demos, `3,924 / 4,688` on 21 KRT boards), `0` new KiCad DRC violations.
  - `--core-grow`: `6,767 / 7,523` routed (`2,806 / 2,835` on 8 demos, `3,961 / 4,688` on 21 KRT boards), **`+38` clean recoveries** (`+1` demos, `+37` KRT), **`0` boards with a loss**, and **`0` new KiCad `10.0.9` DRC violations**.
- **Per-entry window outcomes (`754` entries from `757` open connections checked):**
  - Bounded-window minimal UNSAT cores (`initial_core == true`): `323`.
    - Became satisfiable after doubling (`sat`): `12` (`11` committed cleanly after `verify_routes()` and physical copper connectivity checks; `1` rolled back cleanly).
    - Reached the window or solver limit (`limit`): `311`.
  - Step-0 bounded-window satisfiable (`initial_core == false, outcome == sat`): `123` (`26` committed cleanly; `97` rolled back cleanly with zero regressions).
  - Step-0 window or immovable-blocker limit (`initial_core == false, outcome == limit`): `47`.
  - Obstacle-only bare-board proofs (`bare_board_no_path`): `261` (`0` demos, `261` KRT).
- **Total work in deterministic units:** `1,173` CDCL solver conflicts, `3,897` solver decisions, and `468,201,175` A* expansions across all 29 boards.
- **Determinism:** `1t == 4t` exact `.ses` body and `core_grow` JSON equality passed on both the synthetic `2 mm` to `4 mm` fixture and `fb_t2q_human` (`2` commits, `2` gained, `21` initial cores, `89` solver conflicts, `7,303,617` pass expansions).
- **Kill-criterion verdict:** **Pass** (`+38` clean recoveries `>= 10`, `0` losses, `0` new DRC violations; `11` clean recoveries come from doubled initial UNSAT cores alone). `--core-grow` stays opt-in (off by default so default routes stay byte-identical); full exclusive-PC benchmark records wait for an exclusive PC slot.

## Smallest satisfiable window sizes

| Smallest satisfiable window (`um`) | All `sat` entries | Doubled initial UNSAT cores (`sat`) | Committed doubled initial UNSAT cores |
| --- | ---: | ---: | ---: |
| `2000` (`2 mm`) | 2 | 0 | 0 |
| `4000` (`4 mm`) | 85 | 3 | 3 |
| `8000` (`8 mm`) | 34 | 6 | 6 |
| `16000` (`16 mm`) | 10 | 1 | 1 |
| `32000` (`32 mm`) | 4 | 2 | 1 |
| Total | 135 | 12 | 11 |

## Doubled initial UNSAT cores that became satisfiable

| Board | Net | Pad | Initial window (`um`) | Satisfiable window (`um`) | Doublings | Committed | Moved nets | Solver conflicts | A* expansions |
| --- | --- | --- | ---: | ---: | ---: | --- | --- | ---: | ---: |
| `video` | `/TVR1` | `U10-64` | 4000 | 8000 | 1 | yes | `GND, /TVR6, /TVR1` | 32 | 100351 |
| `fb_t2q_fresh` | `GND` | `DU1-J2` | 2000 | 4000 | 1 | yes | `GND, VCC-DRAM, /DDR3 16x1/SCKN` | 15 | 54261 |
| `fb_t2q_human` | `GND` | `DU1-D1` | 2000 | 4000 | 1 | yes | `GND, /DDR3 16x1/SCKP` | 44 | 47989 |
| `fb_t2q_human` | `/DDR3 16x1/SDQ15` | `U1-M19` | 4000 | 8000 | 1 | yes | `/DDR3 16x1/SDQ15, /DDR3 16x1/SDQS1N` | 3 | 382162 |
| `fb_t2q_pairs` | `GND` | `DU1-J2` | 2000 | 4000 | 1 | yes | `GND, VCC-DRAM, /DDR3 16x1/SCKN` | 15 | 54261 |
| `haasoscope_pro_max_test` | `/fpga_ddr/VDD1` | `U1-U1` | 16000 | 32000 | 1 | no | `/fpga_ddr/VDD1, /fpga_adc/lvds_rx3_6_N, /fpga_adc/lvds_rx3_3_P, /fpga_adc/lvds_rx3_12_P` | 0 | 5853820 |
| `haasoscope_pro_max_test` | `/fpga_adc/lvds_rx3_9_P` | `U3-N4` | 4000 | 32000 | 3 | yes | `/fpga_adc/lvds_rx4_9_N, /fpga_adc/lvds_rx3_9_P, /fpga_adc/lvds_rx4_3_P` | 0 | 394018 |
| `orangecrab_ext_pll` | `/sheetIO/A5` | `U9-3` | 4000 | 8000 | 1 | yes | `/sheetIO/AREF, /sheetIO/A5` | 3 | 41806 |
| `ulx3s` | `FPDI_D0-` | `C43-1` | 4000 | 8000 | 1 | yes | `FPDI_D0-, GN23, USB_FPGA_D+` | 3 | 101207 |
| `ulx3s` | `WIFI_GPIO26` | `U9-11` | 4000 | 16000 | 2 | yes | `GND, WIFI_GPIO26, FTDI_RXD` | 47 | 376617 |
| `ulx3s` | `SDRAM_A1` | `U2-24` | 4000 | 8000 | 1 | yes | `SDRAM_D1, SDRAM_A1` | 0 | 139202 |
| `ulx3s` | `BTN_D` | `U1-V1` | 4000 | 8000 | 1 | yes | `FTDI_nDTR, OLED_DC, BTN_F2, BTN_L, /flash/FLASH_SCK, BTN_D` | 49 | 67680 |

## Per-board summary (boards with open connections)

All 17 other benchmark boards routed 100% by default (`0` open connections, `0` new DRC violations, unchanged under `--core-grow`). Full per-board and per-core records are in `results.json`.

| Suite | Board | Default (KiCad) | `--core-grow` (KiCad) | Delta | New DRC | Checked | Initial cores | `sat` | `limit` | `bare_board_no_path` | Commits | Rollbacks | Solver conflicts | Pass A* expansions |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| demos | `interf_u` | 198/200 | 198/200 | +0 | 0 | 2 | 1 | 0 | 1 | 0 | 0 | 0 | 10 | 473752 |
| demos | `StickHub` | 222/226 | 222/226 | +0 | 0 | 4 | 4 | 0 | 4 | 0 | 0 | 0 | 141 | 699515 |
| demos | `video` | 1434/1458 | 1435/1458 | +1 | 0 | 24 | 16 | 1 | 22 | 0 | 1 | 0 | 79 | 99593915 |
| krt | `esp_prog` | 45/46 | 45/46 | +0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| krt | `fb_t2q_fresh` | 115/139 | 118/139 | +3 | 0 | 24 | 21 | 4 | 20 | 0 | 3 | 1 | 135 | 11081515 |
| krt | `fb_t2q_human` | 118/139 | 120/139 | +2 | 0 | 21 | 21 | 2 | 19 | 0 | 2 | 0 | 89 | 7303617 |
| krt | `fb_t2q_pairs` | 115/139 | 118/139 | +3 | 0 | 24 | 21 | 4 | 20 | 0 | 3 | 1 | 135 | 11081515 |
| krt | `fb_t2q_pairs2` | 118/139 | 118/139 | +0 | 0 | 21 | 21 | 0 | 21 | 0 | 0 | 0 | 36 | 10145187 |
| krt | `glasgow_revC` | 739/811 | 743/811 | +4 | 0 | 72 | 16 | 7 | 16 | 49 | 4 | 3 | 126 | 61590535 |
| krt | `haasoscope_pro_max_test` | 336/544 | 345/544 | +9 | 0 | 208 | 45 | 29 | 82 | 97 | 9 | 20 | 40 | 140201377 |
| krt | `orangecrab_ext_pll` | 542/735 | 545/735 | +3 | 0 | 193 | 30 | 61 | 30 | 102 | 3 | 58 | 62 | 45951340 |
| krt | `rp2350_fpga_eensy_prePlane` | 179/227 | 180/227 | +1 | 0 | 27 | 9 | 11 | 9 | 7 | 1 | 10 | 1 | 6370030 |
| krt | `ulx3s` | 689/827 | 701/827 | +12 | 0 | 137 | 118 | 16 | 114 | 6 | 11 | 5 | 319 | 73708877 |
| krt | `watchy` | 178/192 | 178/192 | +0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| All 29 | Total | 6729/7523 | 6767/7523 | +38 | 0 | 757 | 323 | 135 | 358 | 261 | 37 | 98 | 1173 | 468201175 |

## Reproduction

```bash
python3 tools/bench.py --router build/hyperroute --demos --route-timeout 3600 --out out/demos-def --json out/demos-def.json
python3 tools/bench.py --router build/hyperroute --boards bench/corpus/krt --route-timeout 3600 --out out/krt-def --json out/krt-def.json
python3 tools/bench.py --router build/hyperroute --demos --route-timeout 3600 --out out/demos-grow --json out/demos-grow.json -- --core-grow
python3 tools/bench.py --router build/hyperroute --boards bench/corpus/krt --route-timeout 3600 --out out/krt-grow --json out/krt-grow.json -- --core-grow
```
