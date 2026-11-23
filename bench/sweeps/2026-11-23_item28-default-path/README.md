# Item 28 on Lee's PC: does the branch cost anything with no `--converge`? (2026-11-23, 08:13 to 08:31 UTC)

The convergence experiments are all off unless `--converge` names them, but the branch puts a
test in the search's inner loop (`margin_map()` where `hard_` was read) and collects each pass's
conflicts before adding history. This run asks only whether that costs time by default.

Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, Windows 11 Pro), Clang 23.1.6,
`--threads 32 --large-pages`, the 8 demos, three interleaved rounds, `tools/ab_bench.py
--require-identical` (`run28.cmd`; `pc-ab-default-path.json`, `.md`, `.rounds.txt`). `main` is
`94b14aa`; the branch is `00546dc` (that `main` merged in). No other router was running at the
start or when it was read; the first round was slow for both variants on every large board, so
the PC was not idle throughout.

**Sessions and expansions are the same on all 8 boards, every round.**

| board | `main` (s) | branch (s) | `main`'s time over the branch's |
|---|---|---|---|
| video | 117.44 [115.17..136.64] | 127.05 [120.14..128.47] | 0.92x (not resolved) |
| kit-dev-coldfire-xilinx_5213 | 39.91 [37.74..49.63] | 35.22 [35.20..49.00] | 1.13x (not resolved) |
| interf_u | 9.31 [9.01..10.93] | 9.62 [9.14..10.84] | 0.97x (not resolved) |
| StickHub | 1.54 [1.50..1.59] | 1.46 [1.43..1.71] | 1.06x (not resolved) |
| pic_programmer | 0.77 [0.75..1.09] | 0.78 [0.73..1.05] | 1.00x (not resolved) |
| multichannel_mixer-unrouted | 0.76 [0.71..0.99] | 0.71 [0.70..0.95] | 1.07x (not resolved) |
| complex_hierarchy | 0.24 [0.24..0.29] | 0.26 [0.23..0.29] | 0.94x (not resolved) |
| ecc83-pp | 0.03 [0.03..0.03] | 0.03 [0.03..0.03] | 0.95x (not resolved) |

Round by round on the two large boards (`main`'s time over the branch's): video 1.064x, 0.924x,
0.959x; coldfire 1.013x, 1.133x, 1.072x.

- **No cost is shown and none is ruled out below about 5%.** Nothing is resolved; video leans
  slower in two rounds of three and coldfire faster in all three, which is what noise of this
  size looks like. A quiet PC and five rounds would say whether video's lean is real.
- No experiment of `--converge` is timed here: this is the default path only.
