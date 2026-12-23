# Item 148. Phase memory and connection attempts on Windows

These results use an old base (`main` at `f2ce6a21`) and were not repeated.
The [sweep of 23 December](../2026-12-23_item148-memory-retries/README.md) has the results on the new base.

On 21 December 2026, all 29 default sessions matched the [reference hashes](../2026-12-19_item94-escape-lanes/results.json).
The routed counts, via counts and expansions matched `pc/0034` and `krt-boards/0027`.
KiCad 10.0.9 counted 2,805 of 2,835 connections on the demos and 3,940 of 4,688 on KRT.
All 31 default routes had zero new DRC violations and zero class width errors.

**PC in use.** These measurements support no speed claim.
Item 148 still needs an exclusive M2 test for the 0.1% overhead limit.
The [phase records](results.json) keep the two synthetic boards separate from the 29 benchmark boards.

## Item 149

The `endgame` phase made 1,394 attempts on the 29 boards, 1,218 on 4× and 4,646 on 16×.
No connection had a second attempt in that phase. Exact repeats used zero endgame expansions.
These results fall below the 20% threshold for the queue in item 149.

Repair gave a different result. Exact repeats used 24.81% of repair expansions on the 29 boards.
Failed exact repeats used 5.60%. A new attempt on a pad can have a different target or different copper.

| Default runs | Phase | Repeat attempts / attempts | Share | Exact repeat expansions / expansions | Share |
|---|---|---:|---:|---:|---:|
| 29 boards | endgame | 0 / 1,394 | 0.0000% | 0 / 99,856,611 | 0.0000% |
| 29 boards | second chance | 2,408 / 4,415 | 54.5413% | 43,255 / 510,703,138 | 0.0085% |
| 29 boards | repair | 27,557 / 29,700 | 92.7845% | 110,879,578 / 446,957,950 | 24.8076% |
| 29 boards | cleanup second chance | 15 / 620 | 2.4194% | 0 / 21,979,143 | 0.0000% |
| 29 boards | post-via recovery | 0 / 376 | 0.0000% | 0 / 7,956,551 | 0.0000% |
| 29 boards | All five phases | 29,980 / 36,505 | 82.1257% | 110,922,833 / 1,087,453,393 | 10.2002% |
| Synthetic 4× | endgame | 0 / 1,218 | 0.0000% | 0 / 620,384,825 | 0.0000% |
| Synthetic 4× | second chance | 261 / 1,405 | 18.5765% | 49,461 / 647,392,964 | 0.0076% |
| Synthetic 4× | repair | 0 / 0 | — | 0 / 0 | — |
| Synthetic 4× | cleanup second chance | 7 / 216 | 3.2407% | 0 / 80,701,435 | 0.0000% |
| Synthetic 4× | post-via recovery | 0 / 0 | — | 0 / 0 | — |
| Synthetic 4× | All five phases | 268 / 2,839 | 9.4399% | 49,461 / 1,348,479,224 | 0.0037% |
| Synthetic 16× | endgame | 0 / 4,646 | 0.0000% | 0 / 1,633,322,021 | 0.0000% |
| Synthetic 16× | second chance | 1,484 / 5,983 | 24.8036% | 19,946 / 2,435,726,565 | 0.0008% |
| Synthetic 16× | repair | 0 / 0 | — | 0 / 0 | — |
| Synthetic 16× | cleanup second chance | 26 / 661 | 3.9334% | 0 / 136,117,219 | 0.0000% |
| Synthetic 16× | post-via recovery | 0 / 0 | — | 0 / 0 | — |
| Synthetic 16× | All five phases | 1,510 / 11,290 | 13.3747% | 19,946 / 4,205,165,805 | 0.0005% |

A histogram entry `k: n` means that each of `n` net and source pad pairs had `k` attempts in one phase.
Sum `(k - 1) × n` for repeat attempts and `k × n` for all attempts.
A dash or JSON `null` indicates a zero denominator.

One attempt can include several searches. For exact repeats, add `repeat_failed_expansions` and `repeat_found_expansions`.
Divide by all expansions in the phase. This total includes coarse work. The JSON also gives the share of fine expansions alone.

Totals use sums of counts. The JSON gives content matches separately.

The [exact key](../../../docs/ARCHITECTURE.md) includes a change counter for the search area.
The router can find an earlier key from another phase. The search table has a capacity limit.
An eviction can hide a repeat. The JSON gives the number of evictions for each run.

## Memory at phase boundaries

The table gives the largest sample of each field in MiB at default settings.
Each column can reach its maximum in a different phase.
The last two rows use synthetic copies of `video`. They give no evidence about the difficulty of a real large board.

| Board | Workers | Peak working set | Grid | Heuristics | Scratch | Overlays | KiCad routed | Endgame attempts | Endgame expansions |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 9 | 49.7 | 3.2 | 0.0 | 19.4 | 0.0 | 20/20 | 0 | 0 |
| `interf_u` | 32 | 1,172.8 | 41.8 | 100.6 | 849.8 | 46.0 | 198/200 | 36 | 2,062,119 |
| `pic_programmer` | 32 | 975.3 | 54.8 | 18.5 | 840.5 | 11.0 | 125/125 | 0 | 0 |
| `StickHub` | 32 | 296.8 | 8.4 | 19.3 | 179.6 | 30.3 | 222/226 | 4 | 37,238 |
| `multichannel_mixer-unrouted` | 32 | 1,770.8 | 58.6 | 100.6 | 1,530.6 | 14.7 | 160/160 | 0 | 0 |
| `complex_hierarchy` | 32 | 529.1 | 26.0 | 6.3 | 450.8 | 3.6 | 112/112 | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 20 | 2,660.6 | 333.8 | 438.5 | 969.5 | 146.0 | 534/534 | 33 | 9,495,025 |
| `video` | 17 | 4,593.1 | 561.8 | 762.0 | 1,049.4 | 220.4 | 1,434/1,458 | 289 | 58,847,548 |
| `cap_chain` | 4 | 35.9 | 2.7 | 0.0 | 8.3 | 0.0 | 4/4 | 0 | 0 |
| `esp_prog` | 17 | 73.1 | 3.3 | 2.4 | 32.7 | 3.0 | 45/46 | 0 | 0 |
| `fb_t2q_fresh` | 32 | 1,520.9 | 32.5 | 245.8 | 791.7 | 74.5 | 115/139 | 60 | 5,099,462 |
| `fb_t2q_human` | 32 | 1,476.5 | 31.1 | 245.8 | 779.2 | 67.6 | 118/139 | 73 | 1,453,633 |
| `fb_t2q_pairs` | 32 | 1,516.3 | 32.5 | 243.6 | 791.7 | 71.4 | 115/139 | 60 | 5,099,462 |
| `fb_t2q_pairs2` | 32 | 1,412.2 | 32.6 | 191.3 | 791.2 | 64.0 | 118/139 | 67 | 4,764,139 |
| `flat_hierarchy` | 22 | 476.6 | 162.1 | 65.5 | 179.0 | 7.6 | 127/127 | 0 | 0 |
| `glasgow_revC` | 32 | 2,319.6 | 43.8 | 463.2 | 996.0 | 219.3 | 745/811 | 128 | 3,768,671 |
| `haasoscope_pro_max_test` | 23 | 8,551.2 | 118.9 | 545.0 | 1,161.2 | 205.7 | 336/544 | 144 | 1,636,872 |
| `lvds_converter_dualclk` | 14 | 155.1 | 8.6 | 5.2 | 98.3 | 6.6 | 54/54 | 0 | 0 |
| `orangecrab_ext_pll` | 32 | 1,415.7 | 21.4 | 231.9 | 436.9 | 208.6 | 548/735 | 173 | 2,805,932 |
| `qfn_csi_underpad_diff` | 4 | 70.5 | 8.1 | 2.6 | 25.1 | 0.5 | 4/4 | 0 | 0 |
| `qfn_diffpair_escape` | 1 | 28.1 | 2.1 | 0.0 | 1.6 | 0.0 | 1/1 | 0 | 0 |
| `qfn_interior_pads` | 2 | 29.7 | 2.1 | 0.0 | 3.2 | 0.0 | 3/3 | 0 | 0 |
| `qfn_underpad_coupling` | 1 | 27.5 | 2.1 | 0.0 | 1.5 | 0.0 | 0/0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 32 | 598.3 | 12.7 | 88.8 | 236.7 | 61.7 | 181/227 | 50 | 226,280 |
| `sonde_u` | 26 | 441.7 | 19.5 | 8.9 | 372.6 | 1.1 | 66/66 | 0 | 0 |
| `splitflap_driver` | 32 | 1,293.2 | 38.1 | 115.5 | 952.9 | 76.7 | 201/201 | 0 | 0 |
| `tigard` | 32 | 720.9 | 22.7 | 67.1 | 490.6 | 38.5 | 290/290 | 0 | 0 |
| `ulx3s` | 32 | 2,915.5 | 52.6 | 623.2 | 1,172.7 | 194.6 | 691/827 | 277 | 4,560,230 |
| `watchy` | 32 | 536.0 | 17.6 | 49.4 | 363.9 | 34.7 | 178/192 | 0 | 0 |
| `video-4x` | 9 | 8,828.2 | 1,756.2 | 1,191.2 | 1,026.7 | 117.0 | 5,650/5,832 | 1,218 | 620,384,825 |
| `video-16x` | 7 | 9,774.9 | 2,085.2 | 1,045.9 | 1,697.9 | 25.8 | 22,502/23,328 | 4,646 | 1,633,322,021 |

Windows gives the peak since process startup in `PeakWorkingSetSize`.
The four capacities cover selected arrays at phase close. They exclude heaps, allocator overhead, nested overlay data and replicas.
Their sum does not measure resident memory.

## Method

The PC ran Windows 11 Pro on an AMD Ryzen 9 9950X3D2 with 16 cores and 32 hardware threads.
The x64 Release build used [a1142436](https://github.com/lfarrand/hyperroute/commit/a114243698782fbccddf3d6e73d205822b1c73e2)
with `main` at `f2ce6a21` and MSVC 19.52.37032. The PC used the High performance plan and ordinary pages.
One router ran at a time under `route.lock`.

KiCad CLI and pcbnew both reported 10.0.9. The installed `video` files matched both input hashes in `tools/tiled_video.py`.
The generator made the 4× and 16× boards. The default run used `tools/kicad_roundtrip.py run` with project rules and no pours.
KiCad checked the imported session against the stripped board.

The router then used the same DSN and rules with `--threads 1` and `--threads 4`.
All three runs on each board gave identical session bytes, expansion counts, router counts and phase histograms.
Only the default session needed a KiCad check.

The JSON includes each phase in order for all three runs. The memory fields use bytes.
Outside the five phases, the router does not count attempts. In those five phases, an empty histogram means zero attempts. Missing repeat counters mean zero.

The board and suite summaries use the default run. The JSON omits time and worker schedule data.
