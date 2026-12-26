# Item 296. Apple M5 Max timing results for 26 December 2026

The first attempt on 25 December stopped because other jobs used the Mac.
The runs on 26 December used the same Release builds. The CPU and Metal results cover
all eight KiCad demos and all 21 KRT boards. See [item 296](../../../docs/PLAN.md#296-write-a-timing-protocol-for-apple-hardware-and-start-a-mac-record-series)
and the [Apple timing protocol](../../../docs/BENCHMARKS.md#apple-hardware-timing-protocol).

## Results

- The CPU routed 2,805 of 2,835 demo connections and 3,924 of 4,688 KRT connections on each pass.
  KiCad found zero new DRC violations on each board.
- The first calibration passed on six of the ten boards with a median above 5 s.
  Four KRT boards exceeded the limit. The repeat met the limit.
- Metal took longer on 18 boards. The ranges overlapped on 11 boards.
  No board had a lower Metal range. This comparison applies to the item 210 `metal-shared`
  cell price calculation on this Mac. Other workloads and larger boards need their own measurements.
- All 87 CPU sessions, 63 repeat sessions and 174 comparison sessions matched the PC files byte for byte.
  The expansion counts and router connection counts also matched on each run.

## Method

The router source was `3d8fec02`. The timing tools were from `fb2e040c`. The machine was a
MacBook Pro (`Mac17,6`) with an M5 Max, 128 GiB of memory and macOS 27.3 (`26C62`).
Apple clang 21.0.0 built the Release binaries with `-O3 -DNDEBUG -std=c++20 -arch arm64 -ffp-contract=off`.
The CPU build used the default backend. The Metal build used `-DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=metal`.
All six native test batches passed `hr_gpu_check metal metal-shared`.

The launcher requested `QOS_CLASS_USER_INTERACTIVE` and checked the result.
The M5 Max had six Super cores, 12 Performance cores and no Efficiency cores.
Each run requested 18 threads and ordinary pages. Small boards used fewer workers.
macOS controls core selection. A QoS request cannot pin a worker to a core.

KiCad's Python and `kicad-cli` both reported 10.0.9. Each DSN had the 10.0.9 host version.
The runs used the project rules, stripped pours and a 3,600 s process limit.
The launcher used `caffeinate -dims` and checked the host before and after each pass.
The Mac stayed on AC power in automatic mode. No check found a thermal limit or a competing build or router.
The thermal state varied between nominal and fair. The macOS PDF service was active during
parts of the comparison. The protocol cannot stop system services.
[Host checks](environment.json) include the binary hashes, worker capacity, power and thermal readings.

The PC records [pc/0037](../../history/pc/0037_2026-12-23_pr-327-phase-memory-and-attempts-on-demos_92830d5.json)
and [krt-boards/0031](../../history/krt-boards/0031_2026-12-24_item-384-permitted-keepouts-on-krt-boards_ec92aa9.json)
supply the counts. These records lack session hashes.
The [item 229 PC run](../2026-12-25_item229-bare-board-obstacles/results.json) checks the same baselines
and supplies all 29 full SHA-256 hashes. The comparison includes both header lines.
The item 148 hashes omit the first line and predate the item 384 input changes.
No comparison uses PC times.

## CPU calibration

Each suite had one warm-up pass and three timed passes with `tools/bench.py`.
The [six history records](../../history/mac/README.md) contain the demo block and the full KRT repeat.
The recording tool used the saved DSNs, board copies and sessions to add the input hashes,
commands and net results after timing. These fields use the item 283 tools from `b99eefc9`
with the Mac demo path. The recorded commit identifies the router build.
The table uses the router's unrounded `seconds` field. The range gives the minimum and maximum.
Spread is (maximum − minimum) / median. A board passes if its spread is below 3%.
The limit applies only if the median exceeds 5 s. See the [run data](calibration.json).

| Board | Median and range (s) | Spread | 3% limit |
|---|---:|---:|---|
| `StickHub` | 1.0687 [1.0622..1.0831] | 1.95% | Exempt |
| `complex_hierarchy` | 0.16993 [0.16933..0.17248] | 1.85% | Exempt |
| `ecc83-pp` | 0.0081978 [0.0080025..0.0082468] | 2.98% | Exempt |
| `interf_u` | 2.3019 [2.2971..2.3039] | 0.30% | Exempt |
| `kit-dev-coldfire-xilinx_5213` | 19.766 [19.76..19.849] | 0.45% | Pass |
| `multichannel_mixer-unrouted` | 0.40231 [0.39481..0.41061] | 3.93% | Exempt |
| `pic_programmer` | 0.44958 [0.44729..0.45284] | 1.23% | Exempt |
| `video` | 57.708 [57.682..57.88] | 0.34% | Pass |
| `cap_chain` | 0.0031572 [0.0031527..0.0031606] | 0.25% | Exempt |
| `esp_prog` | 0.10321 [0.10318..0.10345] | 0.26% | Exempt |
| `fb_t2q_fresh` | 13.404 [13.264..13.486] | 1.66% | Pass |
| `fb_t2q_human` | 10.746 [10.535..11.017] | 4.48% | Fail |
| `fb_t2q_pairs` | 13.513 [13.511..13.686] | 1.30% | Pass |
| `fb_t2q_pairs2` | 8.1992 [8.185..8.487] | 3.68% | Fail |
| `flat_hierarchy` | 1.0369 [1.036..1.0387] | 0.26% | Exempt |
| `glasgow_revC` | 18.034 [17.729..18.197] | 2.60% | Pass |
| `haasoscope_pro_max_test` | 79.138 [78.396..83.176] | 6.04% | Fail |
| `lvds_converter_dualclk` | 0.16623 [0.16565..0.16647] | 0.49% | Exempt |
| `orangecrab_ext_pll` | 12.192 [12.085..12.607] | 4.28% | Fail |
| `qfn_csi_underpad_diff` | 0.13786 [0.1378..0.13796] | 0.12% | Exempt |
| `qfn_diffpair_escape` | 0.0025428 [0.0025342..0.0026206] | 3.40% | Exempt |
| `qfn_interior_pads` | 0.0029403 [0.0029018..0.0029566] | 1.86% | Exempt |
| `qfn_underpad_coupling` | 0.0020656 [0.0019698..0.0020726] | 4.98% | Exempt |
| `rp2350_fpga_eensy_prePlane` | 4.8268 [4.6997..4.947] | 5.12% | Exempt |
| `sonde_u` | 0.14343 [0.14295..0.14436] | 0.98% | Exempt |
| `splitflap_driver` | 0.79232 [0.79158..0.79301] | 0.18% | Exempt |
| `tigard` | 0.93456 [0.92692..0.93774] | 1.16% | Exempt |
| `ulx3s` | 15.51 [15.487..15.876] | 2.51% | Pass |
| `watchy` | 0.52533 [0.52441..0.53486] | 1.99% | Exempt |

## KRT repeat

The first block exceeded the limit on `fb_t2q_human` (4.48%), `fb_t2q_pairs2` (3.68%), `haasoscope_pro_max_test` (6.04%), `orangecrab_ext_pll` (4.28%).
After the Metal comparison, the same CPU build ran the entire KRT suite again.
It used a new warm-up pass and three timed passes. The first block remains in [calibration.json](calibration.json).
The [repeat data](krt-repeat.json) include every run. All eight boards over 5 s passed the repeat.

| Board | Median and range (s) | Spread | 3% limit |
|---|---:|---:|---|
| `cap_chain` | 0.0030702 [0.0030478..0.0031151] | 2.19% | Exempt |
| `esp_prog` | 0.10298 [0.10279..0.10483] | 1.98% | Exempt |
| `fb_t2q_fresh` | 13.043 [13.024..13.238] | 1.64% | Pass |
| `fb_t2q_human` | 10.475 [10.415..10.645] | 2.19% | Pass |
| `fb_t2q_pairs` | 13.307 [13.28..13.598] | 2.39% | Pass |
| `fb_t2q_pairs2` | 8.1741 [8.1645..8.2179] | 0.65% | Pass |
| `flat_hierarchy` | 1.0368 [1.0333..1.0413] | 0.78% | Exempt |
| `glasgow_revC` | 17.718 [17.685..18.035] | 1.98% | Pass |
| `haasoscope_pro_max_test` | 78.491 [78.106..79.005] | 1.15% | Pass |
| `lvds_converter_dualclk` | 0.16853 [0.16517..0.17163] | 3.83% | Exempt |
| `orangecrab_ext_pll` | 12.216 [12.057..12.239] | 1.48% | Pass |
| `qfn_csi_underpad_diff` | 0.13755 [0.13744..0.13936] | 1.40% | Exempt |
| `qfn_diffpair_escape` | 0.0025426 [0.0025227..0.0025695] | 1.84% | Exempt |
| `qfn_interior_pads` | 0.0028624 [0.002841..0.0029891] | 5.18% | Exempt |
| `qfn_underpad_coupling` | 0.0020997 [0.0020779..0.0021314] | 2.55% | Exempt |
| `rp2350_fpga_eensy_prePlane` | 4.7181 [4.7002..4.7377] | 0.80% | Exempt |
| `sonde_u` | 0.1418 [0.14121..0.14344] | 1.57% | Exempt |
| `splitflap_driver` | 0.80224 [0.79332..0.80896] | 1.95% | Exempt |
| `tigard` | 0.93836 [0.92437..0.93962] | 1.62% | Exempt |
| `ulx3s` | 15.489 [15.438..15.527] | 0.57% | Pass |
| `watchy` | 0.5258 [0.52317..0.52897] | 1.10% | Exempt |

## Decision 48

Both paths used the same Metal build and the same DSNs from the first timed CPU pass.
The CPU path used `HR_GPU_ENGINE=cpu`. The Metal path used `HR_GPU_ENGINE=metal` and
`HR_GPU_VARIANT=metal-shared`. The GPU report confirmed the selected variant on every timed Metal run.
The runs used `tools/ab_bench.py --idle --warmup 1 --rounds 3 --require-identical`.
Each path had one warm-up pass. The order was CPU first, Metal first, then CPU first.

The table gives process wall times. Each range includes all three runs.
If the ranges overlap, the result is "not resolved".
The [comparison data](ab-metal.json) include the timing checks and all 174 measurements.
The field `session_sha256` excludes file name headers. The extra field `full_session_sha256`
covers the entire file. The Metal rows also give batch counts and the number of prices used.

| Board | CPU median [min..max] (s) | Spread | Metal median [min..max] (s) | Spread | Metal result |
|---|---:|---:|---:|---:|---|
| `StickHub` | 1.0578 [1.0568..1.0604] | 0.34% | 1.1026 [1.0999..1.1066] | 0.61% | slower |
| `cap_chain` | 0.0108 [0.0107..0.011] | 2.78% | 0.0515 [0.0514..0.0556] | 8.16% | slower |
| `complex_hierarchy` | 0.1814 [0.1811..0.1869] | 3.20% | 0.2249 [0.2246..0.2257] | 0.49% | slower |
| `ecc83-pp` | 0.0166 [0.0161..0.0167] | 3.61% | 0.0588 [0.0569..0.0593] | 4.08% | slower |
| `esp_prog` | 0.1099 [0.1086..0.1105] | 1.73% | 0.1511 [0.1507..0.1567] | 3.97% | slower |
| `fb_t2q_fresh` | 13.147 [12.99..13.293] | 2.30% | 13.251 [13.161..13.277] | 0.88% | not resolved |
| `fb_t2q_human` | 10.474 [10.419..10.526] | 1.02% | 10.588 [10.386..10.605] | 2.08% | not resolved |
| `fb_t2q_pairs` | 13.206 [12.99..13.452] | 3.50% | 13.353 [13.133..13.459] | 2.44% | not resolved |
| `fb_t2q_pairs2` | 8.1192 [7.9023..8.2488] | 4.27% | 8.1434 [7.9529..8.1926] | 2.94% | not resolved |
| `flat_hierarchy` | 1.0514 [1.043..1.0536] | 1.01% | 1.1054 [1.0968..1.11] | 1.19% | slower |
| `glasgow_revC` | 17.526 [17.495..17.651] | 0.89% | 17.6 [17.521..17.625] | 0.59% | not resolved |
| `haasoscope_pro_max_test` | 77.082 [76.534..77.343] | 1.05% | 77.177 [77.065..77.629] | 0.73% | not resolved |
| `interf_u` | 2.2842 [2.2836..2.3066] | 1.01% | 2.3493 [2.3368..2.3529] | 0.69% | slower |
| `kit-dev-coldfire-xilinx_5213` | 19.846 [19.752..20.245] | 2.48% | 20.061 [19.919..20.445] | 2.62% | not resolved |
| `lvds_converter_dualclk` | 0.1689 [0.1684..0.1739] | 3.26% | 0.2137 [0.2119..0.2167] | 2.25% | slower |
| `multichannel_mixer-unrouted` | 0.4188 [0.4184..0.4231] | 1.12% | 0.4621 [0.4615..0.4676] | 1.32% | slower |
| `orangecrab_ext_pll` | 11.976 [11.966..12.446] | 4.01% | 12.354 [12.225..12.521] | 2.40% | not resolved |
| `pic_programmer` | 0.4626 [0.4593..0.4693] | 2.16% | 0.5082 [0.5029..0.5139] | 2.16% | slower |
| `qfn_csi_underpad_diff` | 0.1385 [0.1378..0.1395] | 1.23% | 0.1785 [0.1776..0.179] | 0.78% | slower |
| `qfn_diffpair_escape` | 0.0104 [0.0103..0.0105] | 1.92% | 0.0512 [0.05..0.0529] | 5.66% | slower |
| `qfn_interior_pads` | 0.0108 [0.0106..0.0108] | 1.85% | 0.0507 [0.0498..0.053] | 6.31% | slower |
| `qfn_underpad_coupling` | 0.0097 [0.0096..0.0099] | 3.09% | 0.0527 [0.0498..0.0528] | 5.69% | slower |
| `rp2350_fpga_eensy_prePlane` | 4.7467 [4.6668..4.7601] | 1.97% | 4.7953 [4.7233..4.8575] | 2.80% | not resolved |
| `sonde_u` | 0.1525 [0.1522..0.1618] | 6.30% | 0.1949 [0.1933..0.1983] | 2.57% | slower |
| `splitflap_driver` | 0.8121 [0.8028..0.8193] | 2.03% | 0.8567 [0.8544..0.8578] | 0.40% | slower |
| `tigard` | 0.9511 [0.9455..0.9677] | 2.33% | 0.9942 [0.9844..1.0156] | 3.14% | slower |
| `ulx3s` | 15.729 [15.684..15.96] | 1.75% | 15.985 [15.618..15.991] | 2.33% | not resolved |
| `video` | 58.614 [57.601..60.142] | 4.34% | 57.906 [57.632..58.867] | 2.13% | not resolved |
| `watchy` | 0.53 [0.5274..0.5349] | 1.42% | 0.576 [0.5667..0.5771] | 1.81% | slower |
