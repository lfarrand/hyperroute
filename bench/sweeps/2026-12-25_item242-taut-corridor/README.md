# Item 242. Taut path shortening in a rule-aware corridor on complete boards

PC in use (functional and count checks only; zero wall-clock speed claims).

With `--taut-corridor`, total track length on the 15 complete benchmark boards decreases by **3.44%** (`20,526.900 mm` to `19,821.709 mm`, `-705.191 mm`).
KiCad 10.0.9 counts the same `1,701` of `1,701` connections before and after, with **0 new DRC violations** on every board.
The Kill criterion requires at least a 2% decrease in total track length. The pass meets the criterion and stays as an opt-in option (`--taut-corridor`, off by default).

## Summary

| Measure | Before (default) | After (`--taut-corridor`) | Change |
|---|---:|---:|---:|
| Complete boards | 15 | 15 | 0 |
| Routed connections (KiCad 10.0.9) | 1,701 / 1,701 | 1,701 / 1,701 | 0 |
| New KiCad 10.0.9 DRC violations | 0 | 0 | 0 |
| Exact verifier rejections | — | 0 | 0 |
| Connectivity rejections | — | 0 | 0 |
| Total track length, exact (mm) | 20,526.900 | 19,821.709 | -705.191 (-3.44%) |
| Total track length, KiCad import (mm) | 20,526.9 | 19,821.9 | -705.0 (-3.43%) |
| Segments | 5,842 | 4,541 | -1,301 (-22.27%) |
| Corners (bends) | 3,360 | 1,976 | -1,384 (-41.19%) |
| Vias | 631 | 631 | 0 |

## Per-board results

All 15 boards that default HyperRoute routes completely (5 KiCad 10.0.9 demos and 10 KRT corpus boards):

| Suite | Board | Routed | Length before (mm) | Length after (mm) | Change (%) | Segments | Bends | Vias | Protected nets skipped | New DRC |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| demo | ecc83-pp | 20/20 | 206.036 | 198.863 | -3.48% | 36 -> 26 | 16 -> 6 | 0 -> 0 | 0 | 0 |
| demo | pic_programmer | 125/125 | 1,781.501 | 1,711.056 | -3.95% | 334 -> 263 | 188 -> 117 | 4 -> 4 | 0 | 0 |
| demo | multichannel_mixer-unrouted | 160/160 | 1,644.392 | 1,596.891 | -2.89% | 424 -> 347 | 225 -> 126 | 38 -> 38 | 0 | 0 |
| demo | complex_hierarchy | 112/112 | 1,172.677 | 1,123.756 | -4.17% | 289 -> 200 | 163 -> 76 | 1 -> 1 | 0 | 0 |
| demo | kit-dev-coldfire-xilinx_5213 | 534/534 | 8,701.447 | 8,386.356 | -3.62% | 2,550 -> 1,930 | 1,572 -> 898 | 359 -> 359 | 0 | 0 |
| KRT | cap_chain | 4/4 | 26.911 | 26.911 | 0.00% | 8 -> 8 | 4 -> 4 | 0 -> 0 | 4 | 0 |
| KRT | flat_hierarchy | 127/127 | 1,813.623 | 1,751.039 | -3.45% | 330 -> 258 | 182 -> 107 | 2 -> 2 | 0 | 0 |
| KRT | lvds_converter_dualclk | 54/54 | 431.750 | 417.277 | -3.35% | 158 -> 139 | 77 -> 59 | 17 -> 17 | 4 | 0 |
| KRT | qfn_csi_underpad_diff | 4/4 | 74.174 | 74.174 | 0.00% | 16 -> 16 | 9 -> 9 | 3 -> 3 | 4 | 0 |
| KRT | qfn_diffpair_escape | 1/1 | 0.300 | 0.300 | 0.00% | 1 -> 1 | 0 -> 0 | 0 -> 0 | 0 | 0 |
| KRT | qfn_interior_pads | 3/3 | 1.431 | 1.431 | 0.00% | 3 -> 3 | 0 -> 0 | 0 -> 0 | 0 | 0 |
| KRT | qfn_underpad_coupling | 0/0 | 0.000 | 0.000 | 0.00% | 0 -> 0 | 0 -> 0 | 0 -> 0 | 0 | 0 |
| KRT | sonde_u | 66/66 | 527.658 | 507.199 | -3.88% | 156 -> 113 | 78 -> 39 | 3 -> 3 | 0 | 0 |
| KRT | splitflap_driver | 201/201 | 2,530.359 | 2,461.083 | -2.74% | 649 -> 517 | 357 -> 223 | 96 -> 96 | 0 | 0 |
| KRT | tigard | 290/290 | 1,614.641 | 1,565.373 | -3.05% | 888 -> 720 | 489 -> 312 | 108 -> 108 | 0 | 0 |
| **Total** | **15 boards** | **1,701/1,701** | **20,526.900** | **19,821.709** | **-3.44%** | **5,842 -> 4,541** | **3,360 -> 1,976** | **631 -> 631** | **12** | **0** |

[results.json](results.json) holds the full per-board metrics, session hashes and `taut_corridor` report blocks.

## Protected nets and determinism

- Differential pair nets on `cap_chain` (4 nets), `lvds_converter_dualclk` (4 nets) and `qfn_csi_underpad_diff` (4 nets) stayed unchanged.
- `1` thread and `4` threads with `--taut-corridor` gave the same `.ses` bytes on `pic_programmer` (`acef248e...`) and `splitflap_driver` (`e1697a69...`).
- With `--taut-corridor` off (default), routing does not change.

## Method

- Base commit: `8df7a18c`.
- Machine: AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), Windows 11 Pro, PC in use.
- Tools: KiCad 10.0.9 (`pcbnew` DSN export and `kicad-cli pcb drc`), `hyperroute` built in Release mode with MSVC 19.52.37032.0 (GCC 13.3.0 `-O3 -DKR_WERROR=ON` built and passed `[smooth],[verify],[golden],[item220]` before WSL ext4 entered `emergency_ro` due to host drive `D:` reaching 0.03 GB free).
- Command: `tools/kicad_roundtrip.py run` with `--threads 4` for the default arm and `--threads 4 --taut-corridor` for the taut-corridor arm.

## What was not measured

- Wall-clock time (PC in use).
- Incomplete boards of the 29-board suite and the six large boards (the item gates on complete boards).
- Cross-format round-trip error of free-angle coordinates across Gerber and native write-back (tracked by item 244).
