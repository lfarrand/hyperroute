# Item 112. Designer comparison on 21 December 2026

PC in use (functional/count verification only, zero wall-clock speed claims).

KiCad 10.0.9 found no new DRC violations on the 29 boards.
It counted 2,805 of 2,835 connections on the eight demos and 3,940 of 4,688 on the 21 KRT boards.
The counts exclude 40 connections to pads outside the multichannel board.

All 29 benchmark rows contain the five measures.
On 16 boards, 1,093 named nets had track on both copies.
HyperRoute used a lower median width on 471 of these nets.
The other 13 boards had no comparable nets.
An absent measurement or a zero denominator gives `null`. A measured zero stays zero.

See the [clearance and designer tables](../../../docs/BENCHMARK_HISTORY.md#live-comparison-on-21-december-2026)
and the [full survey and session hashes](results.json).
The clearance comparison found no disagreements or unresolved groups.
The two copies can connect different pads.

## Verification

The run used commit `3c36f6e2` on an AMD Ryzen 9 9950X3D2 with Windows 11 Pro and WSL 2 Ubuntu 24.04.3.
Ninja built HyperRoute on ext4 with Clang 18.1.3, Release and `KR_WERROR=ON`.
The router used ordinary pages and a limit of 16 threads.

Before routing, the benchmark removes tracks, vias, teardrops, board shapes on copper nets and pour fills.
It exports the board, runs HyperRoute and imports the session.
KiCad did a DRC on each stripped board and on the result.
The table gives the count of new violations relative to the stripped board.
Use the KiCad column for completion. HyperRoute counts connections before import, so the two counts can differ.

The KiCad counts, router counts and expansions matched [pc/0034](../../history/pc/0034_2026-12-19_pr-278-default-routing-on-windows_80b3995.json) and [krt-boards/0027](../../history/krt-boards/0027_2026-12-19_pr-278-default-routing-on-krt-boards_80b3995.json).
The session hashes and survey measures matched the two offline supplements.
The narrow column gives the count of nets with a lower median width and the count of comparable nets.
A dash indicates that the board had no comparable nets.

| Suite | Board | KiCad connections | Router count | Expansions | New DRC | Narrow / common |
|---|---|---:|---:|---:|---:|---:|
| demos | `ecc83-pp` | 20/20 | 20 | 51,955 | 0 | 0 / 8 |
| demos | `interf_u` | 198/200 | 198 | 32,889,047 | 0 | 108 / 109 |
| demos | `pic_programmer` | 125/125 | 125 | 3,247,439 | 0 | 0 / 33 |
| demos | `StickHub` | 222/226 | 222 | 8,840,897 | 0 | 8 / 45 |
| demos | `multichannel_mixer-unrouted` | 160/160 (40 off-board) | 160 | 4,342,918 | 0 | 21 / 21 |
| demos | `complex_hierarchy` | 112/112 | 112 | 1,029,658 | 0 | 36 / 49 |
| demos | `kit-dev-coldfire-xilinx_5213` | 534/534 | 534 | 251,654,514 | 0 | 194 / 209 |
| demos | `video` | 1434/1458 | 1434 | 1,003,230,893 | 0 | 0 / 365 |
| krt | `cap_chain` | 4/4 | 4 | 3,252 | 0 | - / 0 |
| krt | `esp_prog` | 45/46 | 45 | 880,948 | 0 | - / 0 |
| krt | `fb_t2q_fresh` | 115/139 | 115 | 155,665,937 | 0 | 35 / 36 |
| krt | `fb_t2q_human` | 118/139 | 118 | 127,439,869 | 0 | 1 / 40 |
| krt | `fb_t2q_pairs` | 115/139 | 115 | 155,665,937 | 0 | 35 / 36 |
| krt | `fb_t2q_pairs2` | 118/139 | 118 | 117,590,150 | 0 | 33 / 34 |
| krt | `flat_hierarchy` | 127/127 | 127 | 5,283,358 | 0 | - / 0 |
| krt | `glasgow_revC` | 745/811 | 813 | 221,876,514 | 0 | - / 0 |
| krt | `haasoscope_pro_max_test` | 336/544 | 336 | 2,043,978,323 | 0 | - / 0 |
| krt | `lvds_converter_dualclk` | 54/54 | 54 | 1,547,820 | 0 | - / 0 |
| krt | `orangecrab_ext_pll` | 548/735 | 553 | 249,558,079 | 0 | 0 / 61 |
| krt | `qfn_csi_underpad_diff` | 4/4 | 4 | 1,511,886 | 0 | - / 0 |
| krt | `qfn_diffpair_escape` | 1/1 | 1 | 4 | 0 | 0 / 1 |
| krt | `qfn_interior_pads` | 3/3 | 3 | 38 | 0 | 0 / 1 |
| krt | `qfn_underpad_coupling` | 0/0 | 0 | 0 | 0 | - / 0 |
| krt | `rp2350_fpga_eensy_prePlane` | 181/227 | 195 | 109,520,446 | 0 | 0 / 45 |
| krt | `sonde_u` | 66/66 | 66 | 1,221,785 | 0 | - / 0 |
| krt | `splitflap_driver` | 201/201 | 201 | 9,764,432 | 0 | - / 0 |
| krt | `tigard` | 290/290 | 311 | 16,381,098 | 0 | - / 0 |
| krt | `ulx3s` | 691/827 | 695 | 578,770,111 | 0 | - / 0 |
| krt | `watchy` | 178/192 | 178 | 7,169,693 | 0 | - / 0 |

## Repeat the check

Use KiCad 10.0.9 for the demos, Python module and command line.
Run one suite at a time.

```sh
python3 tools/bench.py --router build/hyperroute --demos --out demos-out --json demos.json --route-timeout 1800 -- --threads 16
python3 tools/bench.py --router build/hyperroute --boards bench/corpus/krt --out krt-out --json krt.json --route-timeout 1800 -- --threads 16
python3 tools/ci_regression.py --baselines full demos.json
```

The full demo check passed.
The default regression check used the five small demos and the three synthetic rule variants from the CI workflow.
The synthetic boards are separate from the 29 survey boards.
For each of these eight inputs, `tools/determinism.py --project-rules --threads 16` compared two runs with 16 threads and one with one thread.
All session hashes, expansion counts and search counts matched.
