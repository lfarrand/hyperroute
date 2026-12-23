# Item 207. Search contract on 29 boards

PC in use (functional/count verification only, zero wall-clock speed claims).

The search contract routes fewer connections than `main` with each of its two tie rules.
KiCad 10.0.9 counted 6,745 of 7,523 connections with `main`, 6,711 with `index` and 6,734 with `straight`.
Item 207 has a stop rule for fewer connections on the 29 boards, so the item is closed.
The default search does not change.

## Result

| Variant | Connections | Change | Boards with more | Boards with fewer | Vias | Track (mm) | New DRC violations |
|---|---:|---:|---:|---:|---:|---:|---:|
| `main` (`5dc17ae`) | 6,745 | | | | 3,189 | 77,647 | 0 |
| `--search-contract index` | 6,711 | -34 | 2 | 9 | 3,372 | 75,701 | 0 |
| `--search-contract straight` | 6,734 | -11 | 7 | 5 | 3,460 | 75,822 | 0 |

- `straight` is the better tie rule. It still loses 9 connections on `video` and 7 on `kit-dev-coldfire-xilinx_5213`.
- The contract itself operates correctly. Each rule gave the same session at 1, 4 and 16 threads on all 29 boards.
- With the option off, all 29 sessions are byte-identical to `main`.
- The verifier of the router found no violation in any run.

The cause of the loss was not examined. The contract changes the order of equal paths, the limits and the budgets
at the same time. This comparison does not separate them.

Later result, 23 December 2026: [the record of the lost connections](../2026-12-23_item207-straight-loss/README.md)
separates them. The budgets cause the true part of the loss.

## Cost of the default search

With the option off, the head of this pull request executes 0.07% to 0.25% more instructions than `main`.
The limit for this check is 1%. The two programs gave the same session and the same number of expansions on each board.

| Board | Suite | Instructions, `main` | Instructions, head | Change |
|---|---|---:|---:|---:|
| pic_programmer | demo | 15,126,559,462 | 15,137,731,449 | +0.07% |
| interf_u | demo | 101,709,756,285 | 101,887,260,284 | +0.17% |
| splitflap_driver | KRT | 42,410,222,340 | 42,474,043,802 | +0.15% |
| tigard | KRT | 47,217,282,713 | 47,336,079,026 | +0.25% |
| kit-dev-coldfire-xilinx_5213 | demo | 824,872,785,652 | 826,204,524,133 | +0.16% |

The count is for user-mode instructions, with 1 thread and `--max-iterations 12`. Each program ran two times on each board.
The two counts agree to 0.0001% or better. `perf` and `valgrind` are not installed on this computer.
A small program read the instruction counter of the kernel (`perf_event_open`), which `perf stat -e instructions:u` reads too.
The count does not show the effect of the memory caches, so it is not a measurement of time.

## What follows

- Items 214 and 215 and part 2 of item 211 are closed, because they need the contract. Part 1 of item 211 stays open.
- `--search-contract` stays in the router as an option for tests. Its default is `off`.
- Open the item again if a changed contract routes 6,745 connections or more on these boards.

## Boards

The first eight rows are the KiCad demos. The other rows are the KRT boards.
The connection counts exclude pads off the board. No board has a new DRC violation.

| Board | Connections | `main` | `index` | `straight` | Vias, `main` | Vias, `index` | Vias, `straight` |
|---|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 20 | 20 | 20 | 20 | 0 | 0 | 0 |
| interf_u | 200 | 198 | 194 | 198 | 86 | 107 | 108 |
| pic_programmer | 125 | 125 | 125 | 125 | 4 | 5 | 5 |
| StickHub | 226 | 222 | 219 | 223 | 50 | 48 | 54 |
| multichannel_mixer-unrouted | 160 | 160 | 160 | 160 | 38 | 33 | 33 |
| complex_hierarchy | 112 | 112 | 112 | 112 | 1 | 3 | 3 |
| kit-dev-coldfire-xilinx_5213 | 534 | 534 | 524 | 527 | 359 | 359 | 369 |
| video | 1458 | 1434 | 1421 | 1425 | 927 | 1013 | 1053 |
| cap_chain | 4 | 4 | 4 | 4 | 0 | 0 | 0 |
| esp_prog | 46 | 45 | 45 | 45 | 14 | 16 | 16 |
| fb_t2q_fresh | 139 | 115 | 114 | 117 | 124 | 100 | 112 |
| fb_t2q_human | 139 | 118 | 121 | 117 | 115 | 115 | 104 |
| fb_t2q_pairs | 139 | 115 | 114 | 117 | 124 | 100 | 112 |
| fb_t2q_pairs2 | 139 | 118 | 117 | 120 | 103 | 126 | 106 |
| flat_hierarchy | 127 | 127 | 127 | 127 | 2 | 7 | 7 |
| glasgow_revC | 811 | 745 | 741 | 739 | 279 | 327 | 311 |
| haasoscope_pro_max_test | 544 | 336 | 343 | 344 | 173 | 196 | 208 |
| lvds_converter_dualclk | 54 | 54 | 54 | 54 | 17 | 22 | 22 |
| orangecrab_ext_pll | 735 | 548 | 541 | 540 | 146 | 141 | 138 |
| qfn_csi_underpad_diff | 4 | 4 | 4 | 4 | 3 | 2 | 2 |
| qfn_diffpair_escape | 1 | 1 | 1 | 1 | 0 | 0 | 0 |
| qfn_interior_pads | 3 | 3 | 3 | 3 | 0 | 0 | 0 |
| qfn_underpad_coupling | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| rp2350_fpga_eensy_prePlane | 227 | 181 | 181 | 182 | 78 | 77 | 76 |
| sonde_u | 66 | 66 | 66 | 66 | 3 | 3 | 2 |
| splitflap_driver | 201 | 201 | 201 | 201 | 96 | 109 | 112 |
| tigard | 290 | 290 | 290 | 290 | 110 | 115 | 119 |
| ulx3s | 827 | 691 | 691 | 695 | 264 | 261 | 301 |
| watchy | 192 | 178 | 178 | 178 | 73 | 87 | 87 |
| **Total** | **7523** | **6745** | **6711** | **6734** | **3189** | **3372** | **3460** |

[Results](results.json) gives the hash of each session, the project rules and the hashes of the two programs.

## Method

- Use KiCad 10.0.9 on the Ryzen 9 9950X3D2 PC under WSL Ubuntu on ext4. Build both programs with Clang 18, Release.
- Run `tools/kicad_roundtrip.py run` with `--threads 4` for `main` and for each rule. It removes the tracks, vias and pours,
  routes the board with its project rules, imports the session, counts the connections and compares the DRC reports.
- Route the same DSN with the same project rules at 1 and 16 threads for each rule, and at 4 threads with the option off.
  Compare the sessions without the first line, which has the file name.

## What was not measured

- Time. Other work used the PC. The stop rule for connections closed the item first.
  The instruction counts are for the default search only, not for the contract.
- The large boards. New baselines are not necessary, because the default does not change.
- The 29 boards on Windows and macOS.
