# Asynchronous batching on the other 28 boards

All 252 whole-board sessions matched the first CPU session on their respective boards byte for byte. Connection counts, searches and expansions also matched. Asynchronous batching had a lower median than CPU on five boards and a lower median than synchronous GPU on 20. The median board took 15.9% longer with asynchronous batching than with CPU. All five CPU wins had overlapping timing ranges across three rounds.

The sums of per-board medians were 443.62 s for CPU, 434.15 s for synchronous GPU and 430.77 s for asynchronous GPU. The 20.48 s saving on ulx3s exceeded the 12.85 s net saving over CPU across the suite.

## Per-board median whole-process time

Negative percentages mean asynchronous batching was faster than the named comparison mode.

| Board | CPU (s) | Synchronous GPU (s) | Asynchronous GPU (s) | Async change vs CPU | Async change vs sync |
|---|---:|---:|---:|---:|---:|
| `StickHub` | 2.097 | 2.623 | 2.674 | 27.5% | 1.9% |
| `cap_chain` | 0.264 | 0.526 | 0.446 | 68.9% | -15.2% |
| `complex_hierarchy` | 0.630 | 0.939 | 0.909 | 44.3% | -3.1% |
| `ecc83-pp` | 0.329 | 0.492 | 0.529 | 61.0% | 7.6% |
| `esp_prog` | 0.531 | 0.753 | 0.754 | 42.1% | 0.2% |
| `fb_t2q_fresh` | 27.918 | 27.575 | 27.109 | -2.9% | -1.7% |
| `fb_t2q_human` | 26.051 | 26.006 | 27.404 | 5.2% | 5.4% |
| `fb_t2q_pairs` | 26.172 | 31.252 | 30.677 | 17.2% | -1.8% |
| `fb_t2q_pairs2` | 30.029 | 31.596 | 31.075 | 3.5% | -1.6% |
| `flat_hierarchy` | 2.417 | 3.117 | 2.734 | 13.1% | -12.3% |
| `glasgow_revC` | 59.068 | 59.153 | 53.557 | -9.3% | -9.5% |
| `haasoscope_pro_max_test` | 44.351 | 44.154 | 43.301 | -2.4% | -1.9% |
| `interf_u` | 12.319 | 14.498 | 12.579 | 2.1% | -13.2% |
| `kit-dev-coldfire-xilinx_5213` | 54.741 | 48.605 | 56.634 | 3.5% | 16.5% |
| `lvds_converter_dualclk` | 0.596 | 1.056 | 1.000 | 68.0% | -5.2% |
| `multichannel_mixer-unrouted` | 1.262 | 1.776 | 1.445 | 14.5% | -18.6% |
| `orangecrab_ext_pll` | 31.888 | 31.854 | 31.557 | -1.0% | -0.9% |
| `pic_programmer` | 1.304 | 1.678 | 1.673 | 28.3% | -0.3% |
| `qfn_csi_underpad_diff` | 0.382 | 0.666 | 0.659 | 72.6% | -1.0% |
| `qfn_diffpair_escape` | 0.257 | 0.617 | 0.622 | 141.8% | 0.9% |
| `qfn_interior_pads` | 0.300 | 0.590 | 0.601 | 100.5% | 1.8% |
| `qfn_underpad_coupling` | 0.256 | 0.612 | 0.624 | 144.1% | 2.0% |
| `rp2350_fpga_eensy_prePlane` | 14.254 | 14.842 | 14.665 | 2.9% | -1.2% |
| `sonde_u` | 0.478 | 0.824 | 0.767 | 60.6% | -6.8% |
| `splitflap_driver` | 2.904 | 3.289 | 3.151 | 8.5% | -4.2% |
| `tigard` | 6.737 | 7.409 | 7.382 | 9.6% | -0.4% |
| `ulx3s` | 94.407 | 75.328 | 73.928 | -21.7% | -1.9% |
| `watchy` | 1.680 | 2.320 | 2.311 | 37.6% | -0.4% |

## Method

The suite covered seven KiCad demos and 21 corpus boards, excluding video. Each mode occupied each run position once per board. The driver alternated the rotation direction between boards. Each timed process used the same Release executable, 32 requested threads, large pages and the saved rules for its DSN. Timings include startup and shutdown. Each board has its own CPU reference.

The monitor recorded 29,864 process snapshots across accepted runs and detected zero competing routers. It retried one attempt after a sampling gap. The launcher resumed from 138 verified measurements after an interruption. Both GPU modes issued no batches on qfn_underpad_coupling. All other boards exercised the GPU.

[Individual timings, process audits and session hashes](async_other_boards_results.json)
