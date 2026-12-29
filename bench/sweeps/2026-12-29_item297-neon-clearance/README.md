# Item 297. Exact clearance on the Mac mini

On 29 December 2026, the Apple M4 Pro ran both builds of
`56802752be8ebfa1fd0594ee8c94f21bc06e2fe0`. The base was
`2aabd609fec1310cdcc5c96ef9829025c93110ea` from Merge Train 26.

**All 174 measured sessions matched.** Each board gave the same bytes, including
the headers, across both builds and all three rounds. The router counts and
expansions also matched. One pass through the 29 boards took 5,007,410,822
expansions. KiCad counted 2,805 of 2,835 connections on the demos and 3,924 of
4,688 on the KRT boards. There were zero new DRC violations.

NEON was faster on 13 boards. It was slower on `cap_chain` by 0.2 ms.
The ranges overlapped on 15 boards, including the two largest KRT searches.
The sum of the 29 board medians fell from 314.5132 s to 312.2506 s (0.72%).
These sums describe this board set. Process start time matters on the shortest boards.
Keep NEON opt-in. These measurements apply to the M4 Pro. The M5 Max check remains open.

## Method

- The Mac mini (Mac16,11) had 24 GiB of memory, eight Performance cores and
  four Efficiency cores. It ran macOS 27.3.1 (26C91). Apple Clang 21 built
  Release with `-O3 -DNDEBUG -arch arm64 -ffp-contract=off` and `KR_WERROR=ON`.
  Both builds used eight build jobs. Only `KR_EXACT_SIMD_NEON` changed from
  `OFF` to `ON`. The two `--doctor` reports identified `scalar` and `neon`.
- The KiCad CLI and the bundled Python module reported 10.0.9. We used
  `KR_NO_SWIG=0` and the bundled Python for export and scoring. The harness
  stripped pours, exported each board once and checked the host version in all
  29 DSNs. Both builds used the same DSN and project rules. We imported one
  copy of each byte-identical session and compared KiCad DRC with the stripped
  board, with the same project files. KiCad printed a wxApp diagnostic at
  startup. The import, DRC and connectivity checks completed on all 29 boards.
- The launcher requested and verified `QOS_CLASS_USER_INTERACTIVE`. The command
  used ordinary pages and eight threads. macOS selected the cores. The launcher
  ran under `caffeinate -dims` on AC power in automatic mode. It ran
  `tools/bench.py --check-env` before and after each board. Every retained
  block reported an exclusive slot and nominal thermal state. The largest
  absolute block clock drift was 0.004405 s.
- For each board, `tools/ab_bench.py` discarded one run per build and then
  ran scalar/NEON, NEON/scalar and scalar/NEON. It checked competing processes
  before and after each run. The largest spread above 5 s was 1.85%.
  [Excluded runs](excluded.json) include two ColdFire blocks above 3% and
  three boards that ran while a VM was active. We stopped a further warm-up
  when another build started. We repeated the affected blocks on an idle Mac.
- [Results](results.json) include the binary and input hashes, flags, host checks,
  run order, times, workers, counts and DRC results. Each run gives the full
  session SHA-256. The harness summary also gives its hash without the two
  file name lines. The full hashes and routed counts match the PC records
  `pc/0038` and `krt-boards/0032`. Three expansion counts differ from those
  older records, on `glasgow_revC`, `haasoscope_pro_max_test` and
  `orangecrab_ext_pll`. All 29 expansion counts, routed counts and full
  hashes match the [28 December reference](../2026-12-28_item553-conflict-replay/results.json)
  with capture off. A separate check of `glasgow_revC` with the base scalar
  object linked into the same CLI also gave 233,218,779 expansions and the
  same session. We did not compare PC times.

Run this command once per board with KiCad's Python. Supply the paths to both
binaries, the DSN and the project rule map keyed by board name. Use a separate
output directory per board.

```sh
caffeinate -dims "$KP" tools/ab_bench.py \
  --variant "scalar=$SCALAR" --variant "neon=$NEON" \
  --idle --warmup 1 --rounds 3 --require-identical --timeout 3600 \
  --rules-json "$RULES" --out "$OUT" "$DSN" -- --threads 8
```

## Board results

Times are median wall seconds and [minimum..maximum]. Spread is the range
divided by the median. The verdict compares NEON with scalar. Both builds gave
the same expansions and KiCad score in each row.

| Board | Scalar (s) | Spread | NEON (s) | Spread | NEON | Expansions | KiCad |
|---|---:|---:|---:|---:|---|---:|---:|
| ecc83-pp | 0.0147 [0.0144..0.0148] | 2.72% | 0.0147 [0.0147..0.0148] | 0.68% | not resolved | 51,955 | 20/20 |
| interf_u | 2.6685 [2.6653..2.6723] | 0.26% | 2.6383 [2.6381..2.6417] | 0.14% | faster | 32,889,047 | 198/200 |
| pic_programmer | 0.5178 [0.5175..0.5198] | 0.44% | 0.5153 [0.5142..0.5161] | 0.37% | faster | 3,247,439 | 125/125 |
| StickHub | 1.2129 [1.2090..1.2231] | 1.16% | 1.2035 [1.2030..1.2054] | 0.20% | faster | 8,840,897 | 222/226 |
| multichannel_mixer-unrouted | 0.4540 [0.4522..0.4556] | 0.75% | 0.4507 [0.4504..0.4517] | 0.29% | faster | 4,342,918 | 160/160 |
| complex_hierarchy | 0.2009 [0.2007..0.2010] | 0.15% | 0.2000 [0.2000..0.2002] | 0.10% | faster | 1,029,658 | 112/112 |
| kit-dev-coldfire-xilinx_5213 | 22.3499 [22.0713..22.4186] | 1.55% | 22.0697 [21.9509..22.2142] | 1.19% | not resolved | 251,654,514 | 534/534 |
| video | 69.1029 [68.9296..69.4215] | 0.71% | 68.6007 [68.3035..68.8924] | 0.86% | faster | 1,003,230,893 | 1434/1458 |
| cap_chain | 0.0086 [0.0086..0.0086] | 0.00% | 0.0088 [0.0088..0.0088] | 0.00% | slower | 3,252 | 4/4 |
| esp_prog | 0.1229 [0.1221..0.1230] | 0.73% | 0.1221 [0.1220..0.1224] | 0.33% | not resolved | 882,569 | 45/46 |
| fb_t2q_fresh | 15.3717 [15.3650..15.4459] | 0.53% | 15.3454 [15.3086..15.3648] | 0.37% | faster | 155,665,937 | 115/139 |
| fb_t2q_human | 11.5191 [11.5082..11.6246] | 1.01% | 11.5246 [11.4006..11.5666] | 1.44% | not resolved | 127,439,869 | 118/139 |
| fb_t2q_pairs | 15.4432 [15.3521..15.4447] | 0.60% | 15.3099 [15.2955..15.3604] | 0.42% | not resolved | 155,665,937 | 115/139 |
| fb_t2q_pairs2 | 9.5757 [9.5081..9.6245] | 1.22% | 9.4745 [9.3887..9.4782] | 0.94% | faster | 117,590,150 | 118/139 |
| flat_hierarchy | 1.1517 [1.1503..1.1625] | 1.06% | 1.1588 [1.1535..1.1600] | 0.56% | not resolved | 5,283,367 | 127/127 |
| glasgow_revC | 19.5553 [19.5384..19.5895] | 0.26% | 19.5175 [19.3882..19.5614] | 0.89% | not resolved | 233,218,779 | 739/811 |
| haasoscope_pro_max_test | 101.9451 [101.3512..103.2369] | 1.85% | 100.9361 [100.6448..101.6797] | 1.03% | not resolved | 2,046,280,318 | 336/544 |
| lvds_converter_dualclk | 0.1933 [0.1927..0.1941] | 0.72% | 0.1934 [0.1927..0.1958] | 1.60% | not resolved | 1,547,820 | 54/54 |
| orangecrab_ext_pll | 13.6540 [13.6087..13.6593] | 0.37% | 13.5555 [13.5417..13.6102] | 0.51% | not resolved | 220,780,953 | 542/735 |
| qfn_csi_underpad_diff | 0.1600 [0.1599..0.1607] | 0.50% | 0.1596 [0.1596..0.1600] | 0.25% | not resolved | 1,511,886 | 4/4 |
| qfn_diffpair_escape | 0.0078 [0.0078..0.0079] | 1.28% | 0.0077 [0.0076..0.0077] | 1.30% | faster | 4 | 1/1 |
| qfn_interior_pads | 0.0082 [0.0080..0.0083] | 3.66% | 0.0083 [0.0081..0.0084] | 3.61% | not resolved | 38 | 3/3 |
| qfn_underpad_coupling | 0.0070 [0.0070..0.0071] | 1.43% | 0.0071 [0.0070..0.0075] | 7.04% | not resolved | 0 | 0/0 |
| rp2350_fpga_eensy_prePlane | 5.1197 [5.1177..5.1251] | 0.14% | 5.0988 [5.0911..5.1108] | 0.39% | faster | 98,788,999 | 179/227 |
| sonde_u | 0.1670 [0.1664..0.1671] | 0.42% | 0.1666 [0.1666..0.1670] | 0.24% | not resolved | 1,221,785 | 66/66 |
| splitflap_driver | 0.9079 [0.9071..0.9095] | 0.26% | 0.9003 [0.8977..0.9007] | 0.33% | faster | 9,764,432 | 201/201 |
| tigard | 1.0884 [1.0878..1.0965] | 0.80% | 1.0844 [1.0839..1.0849] | 0.09% | faster | 16,395,620 | 290/290 |
| ulx3s | 21.3693 [21.2541..21.5139] | 1.22% | 21.3683 [21.2521..21.4755] | 1.05% | not resolved | 502,891,487 | 689/827 |
| watchy | 0.6157 [0.6146..0.6184] | 0.62% | 0.6100 [0.6079..0.6119] | 0.66% | faster | 7,190,299 | 178/192 |

## Scalar profile

A separate pass used macOS `sample` at a 2 ms interval on each scalar process.
All 29 sessions still matched the timed runs. [Profile counts](profile.json)
give the environment, the active thread samples and the samples in each scan.
We counted each stack once. We excluded thread waits, wakes, condition signals
and Mach message traps. A scan includes its callbacks. The self count includes
only samples with a scan at the top of the stack.

| Scalar scan | Samples | Share of active samples |
|---|---:|---:|
| Vertex | 9,667 | 1.69% |
| Segment | 3,018 | 0.53% |
| Wide track | 945 | 0.17% |
| Via | 2,273 | 0.40% |
| All four | 15,903 | 2.78% |

The four scans accounted for 15,903 of 571,788 active samples (2.71% for the
scans alone without callbacks). The wider set of stacks with an
`_exact_conflict` function or a scan accounted for 28,483 samples (4.98%).
This estimates CPU work across threads. It cannot show how much wall time
a change will save. The kernel share was below the 5% threshold in item 297.
No additional kernel or change of default is justified by this profile.

The sampler missed five short runs. These have a null profile in the data.
They are `ecc83-pp`, `cap_chain`, `qfn_diffpair_escape`, `qfn_interior_pads`
and `qfn_underpad_coupling`. All five have complete A/B timings and DRC results.

## Verification

The NEON Release build passed 1,830,526 assertions in 82 Catch2 cases.
The tests compared one million random shape pairs per kernel, checked exact
contact to one nanometre and verified the golden sessions without hash changes.
The new cases check the order of callbacks before a conflict and the distance
between point capsules near opposite signed coordinate limits.

The scalar and NEON builds also passed all 16 clearance, oracle and golden
cases with AddressSanitizer and UndefinedBehaviorSanitizer. An initial run
linked instrumented tests with the uninstrumented Release library and reported
a container overflow in the DSN reader. It did not recur with the library,
Catch2 and the tests all instrumented. No sanitizer check was disabled.
