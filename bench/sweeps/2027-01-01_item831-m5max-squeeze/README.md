# Item 831 on the M5 Max, 1 January 2027

## Decision

Keep the worker and NEON changes in the opt-in build.
The trial preserved all 29 sessions and all expansion counts.
The timing ranges overlapped on several boards.
The two vDSP tests took more time than the portable loops.
The M4 Pro check remains open.
These results do not qualify a new release default.

The candidate at `6c98339c` enabled both options by default on Arm64.
The final branch keeps both options off in a new standard build.
To reproduce the candidate, set `KR_APPLE_CPU_TRIAL=ON` in a new Arm64 build.
CMake then selects `KR_EXACT_SIMD_NEON=ON` unless you specify another value.
For a scalar comparison, set `KR_EXACT_SIMD_NEON=OFF`.

## Method

I used the MacBook Pro Mac17,6 with an Apple M5 Max and 128 GiB of memory.
The Mac ran macOS 27.3 (26C62).
The processor has six Super cores and twelve Performance cores.
I used Apple Clang 21.0.0.21000503 and C++20.
Both Release builds used `-O3 -DNDEBUG -Wall -Wextra -Wpedantic -Werror -ffp-contract=off`.
Both used ordinary pages.

The base was `cc7cdce8fad4ddb34684054ab7da03299c839f65`.
The routing source was the same in `061712da` and the timed build at `6c98339c`.
I built the functional candidate before the first commit.
Its version string identifies the modified base.
The timed candidate identifies the committed source.
See [inputs.json](inputs.json) for the executable and DSN hashes.

I exported the eight KiCad demos and the 21 KRT boards with KiCad Python.
Both `kicad-cli` and `pcbnew` reported 10.0.9.
I checked the host version in each DSN.
I used [the same project rules](rules.json) for all three runs.
The functional checks ran while the Mac was in use.
I compared the base at six threads with the trial at one and six threads.
I compared the full files, including the two session headers.
I imported each distinct board result once with KiCad Python.
I compared the new DRC findings with those on the stripped board.
All three runs gave 6,841 of 7,635 router connections, 3,145 vias and 5,007,410,822 expansions.
See [routes.json](routes.json) for each run and each DRC count.

## Timing conditions

I used one block per board.
I ran `tools/bench.py --check-env` with KiCad Python before and after each block.
I used AC power, automatic power mode, interactive QoS and `caffeinate -dims`.
I used `tools/ab_bench.py --idle --warmup 1 --rounds 3 --require-identical`.
The arms ran in AB, BA, AB order after the warm-up.
I discarded blocks with other builds, tests or heavy loads.
I also discarded a warm-up that overlapped a HyperDRC test.
I kept completed blocks when I restarted a run.
See [environment.json](environment.json) for host checks and [timing.json](timing.json) for individual runs.
The harness omits session headers in `session_sha256`.
The additional `full_sha256` covers every byte.

Both arms used `--threads 6`.
This tests the layout, worker QoS and NEON together.
It does not isolate their effects or measure the automatic cap against 18 threads.
No timing result establishes hard core affinity or a specific AMX or SME instruction path.

Each timing cell gives the median in seconds, [minimum..maximum] and the spread.
The spread is the range divided by the median.
Lower and higher refer to the trial time.
Overlapping ranges give no resolved difference.
For boards over five seconds, I withheld a verdict if either spread reached 3%.

The harness accepted 28 of 29 blocks.
All 168 measured sessions matched the base bytes and expansion counts.

`video` needs a new exclusive slot. A build or KiCad run interrupted each attempt.
The board passed the separate session and DRC checks.

See [rejected checks](interrupted.json). I excluded their times.
The timing table is a screen. It gives no result for the complete suite.

## Router blocks

| Board | Base | Trial | Elapsed time |
|---|---|---|---|
| `StickHub` | 1.06800 [1.06260..1.07340] 1.01% | 1.05940 [1.05850..1.06430] 0.55% | Not resolved |
| `cap_chain` | 0.00930 [0.00930..0.00950] 2.15% | 0.00930 [0.00920..0.00940] 2.15% | Not resolved |
| `complex_hierarchy` | 0.17330 [0.17320..0.17460] 0.81% | 0.17250 [0.17220..0.17330] 0.64% | Not resolved |
| `ecc83-pp` | 0.01500 [0.01500..0.01530] 2.00% | 0.01510 [0.01480..0.01550] 4.64% | Not resolved |
| `esp_prog` | 0.10700 [0.10660..0.10960] 2.80% | 0.10600 [0.10590..0.10690] 0.94% | Not resolved |
| `fb_t2q_fresh` | 13.38630 [13.34990..13.38990] 0.30% | 13.39360 [13.33010..13.81350] 3.61% | Spread limit |
| `fb_t2q_human` | 10.32570 [10.26110..10.63360] 3.61% | 10.17940 [10.17820..10.24160] 0.62% | Spread limit |
| `fb_t2q_pairs` | 13.21550 [12.96000..13.27810] 2.41% | 12.96900 [12.92350..13.29120] 2.84% | Not resolved |
| `fb_t2q_pairs2` | 9.35630 [9.31530..9.38870] 0.78% | 9.28280 [9.23550..9.33230] 1.04% | Not resolved |
| `flat_hierarchy` | 0.98870 [0.98260..1.00240] 2.00% | 0.97800 [0.97670..0.98240] 0.58% | Lower |
| `glasgow_revC` | 18.07000 [17.99820..18.09160] 0.52% | 18.05060 [17.93370..18.44460] 2.83% | Not resolved |
| `haasoscope_pro_max_test` | 111.28650 [102.54680..145.67200] 38.75% | 102.53030 [102.37740..102.74670] 0.36% | Spread limit |
| `interf_u` | 2.45800 [2.43530..2.46130] 1.06% | 2.44850 [2.42990..2.45210] 0.91% | Not resolved |
| `kit-dev-coldfire-xilinx_5213` | 20.75840 [20.29460..21.20160] 4.37% | 20.38040 [20.33470..20.69840] 1.78% | Spread limit |
| `lvds_converter_dualclk` | 0.16920 [0.16820..0.17690] 5.14% | 0.16720 [0.16680..0.17060] 2.27% | Not resolved |
| `multichannel_mixer-unrouted` | 0.39620 [0.39580..0.39850] 0.68% | 0.39390 [0.39270..0.39430] 0.41% | Lower |
| `orangecrab_ext_pll` | 12.62480 [12.57690..12.79200] 1.70% | 12.76440 [12.52120..12.92310] 3.15% | Spread limit |
| `pic_programmer` | 0.44940 [0.44840..0.45340] 1.11% | 0.44540 [0.44310..0.45270] 2.16% | Not resolved |
| `qfn_csi_underpad_diff` | 0.14010 [0.13950..0.14490] 3.85% | 0.14020 [0.13910..0.14160] 1.78% | Not resolved |
| `qfn_diffpair_escape` | 0.00900 [0.00900..0.00900] 0.00% | 0.00870 [0.00860..0.00950] 10.34% | Not resolved |
| `qfn_interior_pads` | 0.00910 [0.00900..0.00920] 2.20% | 0.00940 [0.00920..0.00940] 2.13% | Not resolved |
| `qfn_underpad_coupling` | 0.00970 [0.00860..0.00990] 13.40% | 0.00900 [0.00840..0.00900] 6.67% | Not resolved |
| `rp2350_fpga_eensy_prePlane` | 5.09000 [5.03090..5.09810] 1.32% | 5.06950 [5.05500..5.10790] 1.04% | Not resolved |
| `sonde_u` | 0.14530 [0.14490..0.14670] 1.24% | 0.14470 [0.14460..0.14600] 0.97% | Not resolved |
| `splitflap_driver` | 0.82940 [0.82770..0.83160] 0.47% | 0.82090 [0.81710..0.82170] 0.56% | Lower |
| `tigard` | 0.99310 [0.99230..0.99730] 0.50% | 0.98750 [0.98730..1.02250] 3.56% | Not resolved |
| `ulx3s` | 21.63600 [21.51270..22.07690] 2.61% | 21.57300 [21.51730..21.61340] 0.45% | Not resolved |
| `watchy` | 0.54080 [0.53970..0.54100] 0.24% | 0.53820 [0.53670..0.53920] 0.46% | Lower |

## Repeat a block

Use KiCad Python to run [measure.py](measure.py) from the repository root.
Give the script a work directory with these inputs.

- Put the two router binaries in `base/hyperroute` and `arm/hyperroute`.
- Put the two kernel executables in `kernel-base` and `kernel-arm`.
- Export the 29 DSNs to `inputs/` with KiCad Python and `kicad_roundtrip.prepare`.
- Copy [rules.json](rules.json) and [base6.jsonl](base6.jsonl) to the work directory.

The driver checks the input hashes before it resumes.
It skips blocks that have a completion marker.
Use a new directory if a binary or DSN changes.

## Kernel blocks

| Kernel | Portable | Accelerate | Elapsed time |
|---|---|---|---|
| schur | 0.17402 [0.17395..0.17403] 0.05% | 0.00157 [0.00149..0.00158] 5.96% | Lower |
| prolongate | 0.05962 [0.05952..0.05971] 0.32% | 0.09446 [0.09443..0.09509] 0.70% | Higher |
| star | 0.02377 [0.02374..0.02382] 0.34% | 0.04801 [0.04788..0.04807] 0.38% | Higher |

The portable Schur loop took 110.75 times the Accelerate time.
Accelerate took 1.58 times the portable time for prolongation.
It took 2.02 times the portable time for the star product.

## Kernel method

I built [kernels.cpp](kernels.cpp) twice with Apple Clang.
Both builds used `-O3 -ffp-contract=off` and the same inputs.
The second build defined `KR_APPLE_CPU_TRIAL=1`.
I discarded the first pair and ran three pairs in AB, BA, AB order.
I checked the squared output norms with a relative tolerance of 1e-12.
See [kernels.json](kernels.json) for all samples.

- Schur measures 64 dense updates with 128 ports and 256 internal rows.
  It excludes the sparse solves. It compares Accelerate DGEMM with the portable triple loop.
- Prolongation measures 1,024 corrections on 262,144 fine rows.
  The vDSP path gathers parent values before it adds each tile.
- Star measures 65,536 applications to 4,096 pin coordinates.
  The vDSP path uses three passes. The portable loop uses one pass.

The dense update result applies only to that kernel.
The SPICE comparison does not change a waveform.
Test the full solver before you use the update in a production simulation.
Test a single-pass correction and star update before another default trial.

## Verification

The Release trial, NEON-off trial, ASan with UBSan, and TSan passed 62 Catch2 cases each.
The standard build passed 61 cases. It excludes the Apple worker trial.
The golden hashes did not change.
The maximum absolute Schur error was 8.88e-16 in the random matrix test.
The smoother, prolongation and placement comparisons matched their references.
The sanitizer builds used `-O1 -DNDEBUG -gline-tables-only -fno-sanitize-recover=all`.
The library and tests used the same sanitizer flags in each build.

LLVM covered 127 of 128 changed executable production lines (99.2%).
The uncovered line selects a local worker count for the fine backward heuristic.
LLVM covered all 121 changed executable test lines.
See [checks.txt](checks.txt) and [coverage.json](coverage.json).
The small-board regression and determinism checks passed on all eight inputs.
The five repository checks passed.

## Session checks

| Board | Routed | Expansions | New DRC | Full session SHA-256 |
|---|---|---|---|---|
| `StickHub` | 222/226 | 8,840,897 | 0 | `49109c462cdea6b306a6fde37a4fd788804256530d4a1bc13c5497bfe17396b8` |
| `cap_chain` | 4/4 | 3,252 | 0 | `024ff4874f0030f0f054890a6edb29e4a9ba723dc0d5c72886469972311215a2` |
| `complex_hierarchy` | 112/112 | 1,029,658 | 0 | `14f6a629341c598c650bf44321674a20bbf0477847afe02422dd66e49c9abf12` |
| `ecc83-pp` | 20/20 | 51,955 | 0 | `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056` |
| `esp_prog` | 45/46 | 882,569 | 0 | `2af46792f43e7e1b599478d67b0254982ccab429274085b86cda5558aa73375c` |
| `fb_t2q_fresh` | 115/139 | 155,665,937 | 0 | `5e640224a63fd10a7ebbf4a651b32a50f17447823ca31a939ed2f6b078093d81` |
| `fb_t2q_human` | 118/139 | 127,439,869 | 0 | `f0aa971844284160bd9cf02d60dc3e23b6186e1d0bde45e0b66769ebab79a8f8` |
| `fb_t2q_pairs` | 115/139 | 155,665,937 | 0 | `89500748628d62e1b1bd109f2e3d4e151216dff6877850d75f01972c5803ff29` |
| `fb_t2q_pairs2` | 118/139 | 117,590,150 | 0 | `5c25823320491e6b679474251f72ec136157529ac364dfe3aedbfcd08596b3cd` |
| `flat_hierarchy` | 127/127 | 5,283,367 | 0 | `c98734013d5dfea28ef4faf7f3471f1c71438538b37153248cae20c7bec38729` |
| `glasgow_revC` | 807/879 | 233,218,779 | 0 | `43b00beb142b84aec5b15c74154e1460c69a4c1fdd0a9c7f58a9b14d6f4c7ad0` |
| `haasoscope_pro_max_test` | 336/544 | 2,046,280,318 | 0 | `ff710888e50cec55509869ceb05a91d4ac98cd5885fbc266e94577022d29b35f` |
| `interf_u` | 198/200 | 32,889,047 | 0 | `4eac340394912ca1fc47462b57f376296cb0957b4af1f48e257ad20cc7c6f6ff` |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 251,654,514 | 0 | `17f4e0bcff0ebc8f937d745b8807561e220ea5644ef366f02c1aaf47ff121390` |
| `lvds_converter_dualclk` | 54/54 | 1,547,820 | 0 | `8f4493e169730e9d9627551d21bb52fb9d9a0e260dc21c524ce62c7498c8a15a` |
| `multichannel_mixer-unrouted` | 160/160 | 4,342,918 | 0 | `624e8084bcdd8b091622f73e219ab0f8a8d9d0f4e342071849d03ab1663ed485` |
| `orangecrab_ext_pll` | 547/740 | 220,780,953 | 0 | `8a41b844722e01f4c08e53fc6dbdfa3778823b4db996770377979dbafac74422` |
| `pic_programmer` | 125/125 | 3,247,439 | 0 | `b322b8dbcba09e189d7fa123f7670eb469cb0aea5f526942b3150e0c61993107` |
| `qfn_csi_underpad_diff` | 4/4 | 1,511,886 | 0 | `83f91e23ce3360f2491a458134218423978f507b4e5ad52cccdea36f43354edc` |
| `qfn_diffpair_escape` | 1/1 | 4 | 0 | `fc071c4d42d217e474475a4ed256bc1246602557e92465888d8aed587e6a9489` |
| `qfn_interior_pads` | 3/3 | 38 | 0 | `8dc7bf63837fe4a92a35c8a8beb6b98e4aa031ab8f50d8e3d7cb527765e9d4b9` |
| `qfn_underpad_coupling` | 0/0 | 0 | 0 | `36097d1896f2e6a71f23eb783390a9502bae3cda5d6c2d2fecb8ae4bf4db1770` |
| `rp2350_fpga_eensy_prePlane` | 193/241 | 98,788,999 | 0 | `edec6f97ff12070bef98831f73b9ee48655aa22f377a7e38fd5c460e2ab41410` |
| `sonde_u` | 66/66 | 1,221,785 | 0 | `314c0e8d05f116f32c562cfd750d039b8a2e46aa558ea1aedb876acf60fa2a1c` |
| `splitflap_driver` | 201/201 | 9,764,432 | 0 | `b2b6f69af4c7db18c74f09c47514a8746a9b785edde4765ea2dcbe35e41ca438` |
| `tigard` | 311/311 | 16,395,620 | 0 | `44731192382d98601652b55e49cd2f7bfec791805bd91e08b2e3643e5f5f979c` |
| `ulx3s` | 693/831 | 502,891,487 | 0 | `151d6b499988643bae34ba44378c1beb72552dec11bc9376f2813cf5ecbaa479` |
| `video` | 1434/1458 | 1,003,230,893 | 0 | `355cc5450a1dc9926e320e912fff4fad2b31cf2dfa72fc722e4034d4146679cd` |
| `watchy` | 178/192 | 7,190,299 | 0 | `178cec1a3b3d28434b67c1b082b2ced017f5a45ab5017620cef128b036f79a49` |
