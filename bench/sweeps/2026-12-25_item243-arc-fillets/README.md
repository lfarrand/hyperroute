# Item 243. Checked arc fillets across all 29 benchmark boards

PC in use (functional and count checks only; zero wall-clock speed claims).

With `--arc-fillets`, HyperRoute replaces eligible corners by tangent circular arcs after exact verification.
On all 29 public benchmark boards (8 KiCad 10.0.9 demos and 21 `bench/corpus/krt` boards), live **KiCad 10.0.9** DRC finds **0 new DRC violations on every board** for both:
- Specctra `.ses` chorded output (`11,919` arcs converted to `131,635` chords with maximum sagitta error `<= 0.500 um`, matching item 315's bound), and
- Native KiCad `.kicad_pcb` output (`--pcb-in` + `--pcb-out`, `10,841` native `(arc ...)` tracks).

KiCad 10.0.9 counts the same `6,841` of `7,635` routed connections before and after across all 29 boards (`0` lost connections).
Protected nets (`124` nets across the 29 boards: differential pairs, length-matched nets and protected copper) stay unchanged.
The option passes the Kill criterion (`0` new DRC violations on all 29 boards) and stays off by default.

## Summary

| Measure | Control (default) | `--arc-fillets` (`.ses`) | `--arc-fillets` (native `--pcb-out`) |
|---|---:|---:|---:|
| Public benchmark boards | 29 | 29 | 29 |
| Routed connections (KiCad 10.0.9) | 6,841 / 7,635 | 6,841 / 7,635 | 6,841 / 7,635 |
| New KiCad 10.0.9 DRC violations | 0 | 0 | 0 |
| Boards with any new DRC violation | 0 / 29 | 0 / 29 | 0 / 29 |
| Arcs created | 0 | 11,919 | 10,841 |
| SES chords emitted | — | 131,635 | — |
| Max chord error (um) | — | 0.500 | — |
| Protected nets skipped | — | 124 | — |
| Total track length, exact (mm) | 77,169.00 | 76,772.43 (-0.51%) | — |

On `--pcb-in` native runs, `apply_native_pad_clearances()` (item 235) adds native `.kicad_pcb` footprint/pad clearance overrides and unplated holes to the obstacle map, so arc counts differ slightly from plain DSN runs on some boards while both paths stay at `0` new KiCad 10.0.9 DRC violations.

## Per-board results (all 29 boards)

| Suite | Board | Routed (ctrl -> fillet) | Control new DRC | `.ses` arcs | `.ses` chords | Max chord error (um) | Length before (mm) | Length after (mm) | Protected nets skipped | `.ses` new DRC | Native `(arc ...)` tracks | Native new DRC |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| demo | ecc83-pp | 20 -> 20 / 20 | 0 | 15 | 263 | 0.476 | 206.04 | 204.80 | 0 | 0 | 15 | 0 |
| demo | interf_u | 198 -> 198 / 200 | 0 | 649 | 9,744 | 0.500 | 4,697.71 | 4,654.57 | 0 | 0 | 567 | 0 |
| demo | pic_programmer | 125 -> 125 / 125 | 0 | 158 | 2,639 | 0.491 | 1,781.50 | 1,769.56 | 0 | 0 | 157 | 0 |
| demo | StickHub | 222 -> 222 / 226 | 0 | 183 | 1,461 | 0.491 | 520.45 | 517.33 | 16 | 0 | 130 | 0 |
| demo | multichannel_mixer-unrouted | 160 -> 160 / 160 | 0 | 211 | 2,395 | 0.489 | 1,644.39 | 1,637.71 | 0 | 0 | 211 | 0 |
| demo | complex_hierarchy | 112 -> 112 / 112 | 0 | 147 | 2,280 | 0.493 | 1,172.68 | 1,162.88 | 0 | 0 | 132 | 0 |
| demo | kit-dev-coldfire-xilinx_5213 | 534 -> 534 / 534 | 0 | 1,324 | 15,554 | 0.499 | 8,701.45 | 8,654.72 | 0 | 0 | 1,156 | 0 |
| demo | video | 1,434 -> 1,434 / 1,458 | 0 | 3,975 | 44,614 | 0.499 | 33,486.38 | 33,356.29 | 0 | 0 | 3,353 | 0 |
| KRT | cap_chain | 4 -> 4 / 4 | 0 | 0 | 0 | 0.000 | 26.91 | 26.91 | 4 | 0 | 0 | 0 |
| KRT | esp_prog | 45 -> 45 / 46 | 0 | 63 | 685 | 0.497 | 274.50 | 272.39 | 2 | 0 | 56 | 0 |
| KRT | fb_t2q_fresh | 115 -> 115 / 139 | 0 | 429 | 3,458 | 0.493 | 1,038.25 | 1,031.03 | 0 | 0 | 429 | 0 |
| KRT | fb_t2q_human | 118 -> 118 / 139 | 0 | 418 | 3,505 | 0.499 | 1,033.09 | 1,024.24 | 0 | 0 | 418 | 0 |
| KRT | fb_t2q_pairs | 115 -> 115 / 139 | 0 | 429 | 3,458 | 0.493 | 1,038.25 | 1,031.03 | 0 | 0 | 429 | 0 |
| KRT | fb_t2q_pairs2 | 118 -> 118 / 139 | 0 | 313 | 2,688 | 0.493 | 981.29 | 975.09 | 0 | 0 | 313 | 0 |
| KRT | flat_hierarchy | 127 -> 127 / 127 | 0 | 168 | 2,158 | 0.480 | 1,813.62 | 1,806.16 | 0 | 0 | 146 | 0 |
| KRT | glasgow_revC | 807 -> 807 / 879 | 0 | 891 | 9,356 | 0.500 | 3,471.49 | 3,445.78 | 22 | 0 | 876 | 0 |
| KRT | haasoscope_pro_max_test | 336 -> 336 / 544 | 0 | 173 | 1,825 | 0.499 | 2,984.89 | 2,980.04 | 36 | 0 | 173 | 0 |
| KRT | lvds_converter_dualclk | 54 -> 54 / 54 | 0 | 47 | 525 | 0.471 | 431.75 | 430.06 | 4 | 0 | 47 | 0 |
| KRT | orangecrab_ext_pll | 547 -> 547 / 740 | 0 | 387 | 3,979 | 0.497 | 1,443.28 | 1,432.02 | 7 | 0 | 356 | 0 |
| KRT | qfn_csi_underpad_diff | 4 -> 4 / 4 | 0 | 0 | 0 | 0.000 | 74.17 | 74.17 | 4 | 0 | 0 | 0 |
| KRT | qfn_diffpair_escape | 1 -> 1 / 1 | 0 | 0 | 0 | 0.000 | 0.30 | 0.30 | 0 | 0 | 0 | 0 |
| KRT | qfn_interior_pads | 3 -> 3 / 3 | 0 | 0 | 0 | 0.000 | 1.43 | 1.43 | 0 | 0 | 0 | 0 |
| KRT | qfn_underpad_coupling | 0 -> 0 / 0 | 0 | 0 | 0 | 0.000 | 0.00 | 0.00 | 0 | 0 | 0 | 0 |
| KRT | rp2350_fpga_eensy_prePlane | 193 -> 193 / 241 | 0 | 244 | 2,586 | 0.496 | 756.82 | 748.54 | 1 | 0 | 215 | 0 |
| KRT | sonde_u | 66 -> 66 / 66 | 0 | 69 | 805 | 0.472 | 527.66 | 525.39 | 0 | 0 | 68 | 0 |
| KRT | splitflap_driver | 201 -> 201 / 201 | 0 | 305 | 3,464 | 0.482 | 2,530.36 | 2,519.47 | 0 | 0 | 305 | 0 |
| KRT | tigard | 311 -> 311 / 311 | 0 | 350 | 3,585 | 0.489 | 1,614.64 | 1,605.06 | 0 | 0 | 320 | 0 |
| KRT | ulx3s | 693 -> 693 / 831 | 0 | 799 | 8,846 | 0.498 | 4,227.61 | 4,202.43 | 23 | 0 | 877 | 0 |
| KRT | watchy | 178 -> 178 / 192 | 0 | 172 | 1,762 | 0.499 | 688.06 | 683.02 | 5 | 0 | 92 | 0 |
| **Total** | **29 boards** | **6,841 -> 6,841 / 7,635** | **0** | **11,919** | **131,635** | **0.500** | **77,169.00** | **76,772.43** | **124** | **0** | **10,841** | **0** |

## Determinism and default-off check

- With `--arc-fillets` off (default), routing does not change and `[golden]` hashes are identical.
- `1` thread vs `4` threads with `--arc-fillets` produce byte-identical `.ses` files on:
  - `pic_programmer`: `8c77816b95c1af82bc2498363503c1783886ac8aef4f40696feab172fc7bab7d` (`1t == 4t`)
  - `splitflap_driver`: `198d82b953f7bfb540ce9a84a6be4f8fd1ce69035f93bffe5ebb577327a4cbdf` (`1t == 4t`)
- The live KiCad 10.0.9 round-trip fixture (`tests/python/test_arc_fillets.py`) verifies default-off identity, `1t == 4t` byte-identical `.ses` and `.kicad_pcb` output, `0` new DRC violations, `0` open connections, and exact per-net and total track lengths matching KiCad 10.0.9 `pcbnew` on both native `(arc ...)` and chorded `.ses` paths.

## Method

- Base commit: `dcdda265`.
- Machine: AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), Windows 11 Pro / WSL2 Ubuntu, PC in use.
- Compiler and flags: `g++-13` (`-O3 -DKR_WERROR=ON -ffp-contract=off`).
- Tools: KiCad `10.0.9` (`pcbnew` DSN export and `.ses` import, `kicad-cli pcb drc`).
- Command: `tools/kicad_roundtrip.py run` with default settings vs `--arc-fillets` (`.ses` path), plus direct `hyperroute --input ... --pcb-in ... --output ... --pcb-out ... --arc-fillets` checked with `kicad-cli pcb drc` against the stripped baseline (native `(arc ...)` path).

## What was not measured

- Wall-clock run time (PC in use).
- The six large boards outside the 29-board suite.
