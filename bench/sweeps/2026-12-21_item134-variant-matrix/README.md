# Item 134. Six routing options on 29 development boards

The oracle gave **6,795 of 7,523** KiCad-clean connections.
The default gave **6,745**. The gain of **50** exceeds the threshold of 15.
**Item 135 can proceed.** The best single option, `--portfolio 8`, gave 6,791 connections.
The oracle added 4 connections to that result. The default stays the same.

## Results

KiCad 10.0.9 found no new DRC violations in the 174 complete attempts.
All 29 boards had six valid results. The matrix has 0 dirty, 0 skipped, 0 failed
and 0 unverified attempts. The counts include parallel A* on all 21 KRT boards.

| Option | Demos | KRT | Total | Change | Boards with gains | Boards with losses | Ties | Vias | Expansions |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `default` | 2,805 | 3,940 | 6,745 | +0 | 0 | 0 | 29 | 3,189 | 5,109,117,001 |
| `--portfolio 8` | 2,809 | 3,982 | 6,791 | +46 | 10 | 0 | 19 | 3,156 | 5,049,504,779 |
| `--pass-rollback` | 2,805 | 3,946 | 6,751 | +6 | 1 | 0 | 28 | 3,211 | 5,115,827,124 |
| `--prune-unroutable` | 2,805 | 3,946 | 6,751 | +6 | 2 | 1 | 26 | 3,221 | 5,518,249,090 |
| `--parallel-astar` | 2,805 | 3,940 | 6,745 | +0 | 0 | 0 | 29 | 3,189 | 5,101,529,915 |
| `--global-route` | 2,770 | 3,903 | 6,673 | -72 | 1 | 7 | 21 | 3,139 | 2,274,618,758 |

The portfolio expansion count covers the selected routes. The eight internal
attempts per board used 38,837,614,869 expansions in total.
Only the selected session on each board entered the KiCad check for this option.

Two boards account for the four connections above the portfolio.
Global routing gained three more on `fb_t2q_pairs2`. `--prune-unroutable` gained one more on `haasoscope_pro_max_test`.
Global routing lost 72 connections overall. `--prune-unroutable` lost nine on `orangecrab_ext_pll`.

Parallel A* matched every default connection count. The session hashes matched on all 21 KRT boards
and six demos. They differed on `kit-dev-coldfire-xilinx_5213` and `video`.
Expansion counts differed on 13 boards.

## Change from the default by board

The default column gives the KiCad count after session import and the connection total.
The next five columns give the change in connections. The oracle takes the highest
count on each board. The first option in the table above wins a tie.

| Board | Default | Portfolio | Rollback | Prune | Parallel A* | Global | First best option | Oracle |
|---|---:|---:|---:|---:|---:|---:|---|---:|
| `ecc83-pp` | 20/20 | 0 | 0 | 0 | 0 | 0 | Default | 20 |
| `interf_u` | 198/200 | +1 | 0 | 0 | 0 | -3 | Portfolio | 199 |
| `pic_programmer` | 125/125 | 0 | 0 | 0 | 0 | 0 | Default | 125 |
| `StickHub` | 222/226 | +3 | 0 | 0 | 0 | 0 | Portfolio | 225 |
| `multichannel_mixer-unrouted` | 160/160 | 0 | 0 | 0 | 0 | 0 | Default | 160 |
| `complex_hierarchy` | 112/112 | 0 | 0 | 0 | 0 | 0 | Default | 112 |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 0 | 0 | 0 | 0 | -6 | Default | 534 |
| `video` | 1434/1458 | 0 | 0 | 0 | 0 | -26 | Default | 1434 |
| `cap_chain` | 4/4 | 0 | 0 | 0 | 0 | 0 | Default | 4 |
| `esp_prog` | 45/46 | 0 | 0 | 0 | 0 | 0 | Default | 45 |
| `fb_t2q_fresh` | 115/139 | +7 | 0 | 0 | 0 | 0 | Portfolio | 122 |
| `fb_t2q_human` | 118/139 | +1 | 0 | 0 | 0 | -1 | Portfolio | 119 |
| `fb_t2q_pairs` | 115/139 | +7 | 0 | 0 | 0 | 0 | Portfolio | 122 |
| `fb_t2q_pairs2` | 118/139 | +1 | 0 | 0 | 0 | +4 | Global | 122 |
| `flat_hierarchy` | 127/127 | 0 | 0 | 0 | 0 | 0 | Default | 127 |
| `glasgow_revC` | 745/811 | +4 | 0 | 0 | 0 | -23 | Portfolio | 749 |
| `haasoscope_pro_max_test` | 336/544 | +11 | +6 | +12 | 0 | -3 | Prune | 348 |
| `lvds_converter_dualclk` | 54/54 | 0 | 0 | 0 | 0 | 0 | Default | 54 |
| `orangecrab_ext_pll` | 548/735 | 0 | 0 | -9 | 0 | 0 | Default | 548 |
| `qfn_csi_underpad_diff` | 4/4 | 0 | 0 | 0 | 0 | 0 | Default | 4 |
| `qfn_diffpair_escape` | 1/1 | 0 | 0 | 0 | 0 | 0 | Default | 1 |
| `qfn_interior_pads` | 3/3 | 0 | 0 | 0 | 0 | 0 | Default | 3 |
| `qfn_underpad_coupling` | 0/0 | 0 | 0 | 0 | 0 | 0 | Default | 0 |
| `rp2350_fpga_eensy_prePlane` | 181/227 | +3 | 0 | +3 | 0 | 0 | Portfolio | 184 |
| `sonde_u` | 66/66 | 0 | 0 | 0 | 0 | 0 | Default | 66 |
| `splitflap_driver` | 201/201 | 0 | 0 | 0 | 0 | 0 | Default | 201 |
| `tigard` | 290/290 | 0 | 0 | 0 | 0 | 0 | Default | 290 |
| `ulx3s` | 691/827 | +8 | 0 | 0 | 0 | -14 | Portfolio | 699 |
| `watchy` | 178/192 | 0 | 0 | 0 | 0 | 0 | Default | 178 |

## Conditions and checks

- The run started on 21 December 2026 and ended on 22 December 2026 (UTC).

- Source commit `b1fe5176228ae633e66a88af016f5346b380aa23`. The [matrix](matrix.json) gives the SHA-256 hashes of the executable, inputs and sessions.
  Use this source commit for the router and the benchmark tools.

- Windows 11 Pro, AMD Ryzen 9 9950X3D2, 16 cores, 32 logical processors. Ninja Release, clang-cl 23.1.7, `/O2 /Ob2 /DNDEBUG /clang:-ffp-contract=off`.

- **PC in use.** High performance power plan, ordinary pages, 32 requested threads, one router at a time.
  The matrix gives the worker count and seconds for each attempt. These times do not support a speed comparison.

- The [matrix tool](../../../tools/variant_matrix.py) used the same project rules for each option.
  Both `kicad-cli` and `pcbnew` reported 10.0.9. Each result includes a comparison with the DRC report for the stripped board.

- An interruption stopped the first default round trip on `ulx3s` before the baseline DRC report and exit code were available.
  We kept the first 27 complete results. The second run gave the same session hash and expansion count.
  Only the complete round trip enters the matrix.

- The three synthetic [DRU cases](../../../tests/test_dru_router.cpp) passed 72 assertions.
  The #264 partner case gave identical sessions and 878 expansions at 1, 4 and 8 threads.
  At 1 and 4 threads, the two partners occupied separate waves during negotiation, second chance and cleanup.
  The hard and soft separation checks also passed.

- The 17 held-out boards stayed sealed. All four `fb_t2q_*` boards form one group under the
  [evaluation protocol](../../../docs/BENCHMARKS.md#item-134-variant-matrix-and-sealed-evaluation).
