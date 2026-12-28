# Item 296. M5 Max checks after Merge Train 18

On 26 December 2026, the M5 Max ran router `7684f177` with the tools from `2bfca5b9`.
The [first sweep](../2026-12-25_item296-mac-m5max/README.md) used router `3d8fec02`.
Keep the results for the two builds separate.

- KiCad scored 2,805 of 2,835 demo connections and 3,924 of 4,688 KRT connections on each pass.
  Each board had zero new DRC violations. All passes gave the same results for each net.
- Both demos over 5 s passed the spread check. The first KRT block failed on all eight boards over 5 s.
  All eight KRT boards over 5 s passed the 3% limit on the repeat. The largest spread on these boards was 2.94%.
- All 324 measured Mac sessions matched the PC session for the same board, including the headers.
  All expansion counts and router connection counts matched.
- Metal was faster on `video` and slower on 18 boards. The ranges overlapped on ten boards.
  These results apply to the item 210 cell price calculation on this Mac.

## Conditions

The MacBook Pro (`Mac17,6`) had an M5 Max, 128 GiB of memory and macOS 27.3 (`26C62`).
Apple clang 21.0.0 built both Release binaries with `-O3 -DNDEBUG -std=c++20 -arch arm64 -ffp-contract=off`.
The CPU calibration used the default build. The comparison used `-DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=metal`.
The six native test batches passed with `hr_gpu_check metal metal-shared`.

The launcher requested and checked `QOS_CLASS_USER_INTERACTIVE`. The chip had six Super cores,
12 Performance cores and no Efficiency cores. Each run requested 18 threads and ordinary pages.
macOS selected the cores. KiCad's Python with `pcbnew` and the CLI reported 10.0.9.
All DSNs had host version 10.0.9. The tests used the project rules, stripped pours and a 3,600 s process limit.

The launcher used `caffeinate -dims` and checked the host before and after each pass or comparison block.
The Mac stayed on AC power in automatic mode. No check found a thermal limit or a competing build or router.
The [host data](environment.json) give the power and thermal checks, clock drift and binary hashes.

## PC comparison

StudyPC ran the same router source at `7684f177` on an AMD Ryzen 9 9950X3D2 under WSL2 Ubuntu 24.04.
GCC 13.3.0 built the Release binary. The PC used 16 threads and ordinary pages.
The PC was in use. No comparison uses PC times.

The first PC export used the SWIG-free reader because the source copy lacked the KiCad plugin adapter.
We excluded that run. The complete source copy used `KR_NO_SWIG=0`. The benchmark loaded
`pcbnew` 10.0.9. We checked the exporter in all 29 DSN headers and the commands in both records.

The [demo record](../../history/pc/0038_2026-12-26_item-296-repeatable-pc-results-for-kicad-demos_7684f17.json)
and [KRT record](../../history/krt-boards/0032_2026-12-26_item-296-repeatable-pc-results-for-krt-boards_7684f17.json)
contain 71 input hashes, 29 full session hashes and the results for each net.
All 87 initial CPU sessions, 63 KRT repeat sessions and 174 interleaved sessions matched the PC files byte for byte.
The expansion and router connection counts matched for each session. All 87 Mac history rows also
matched the PC net results, KiCad counts, tracks and vias. KiCad found zero new DRC violations.

The source files matched. The DSN hashes retain each platform's `host_version`.
Ubuntu wrote `10.0.9-10.0.9~ubuntu24.04.1` and macOS wrote `10.0.9`.
For diagnosis, we removed the directory prefix and used the same version string on both sides.
All 29 DSN hashes then matched. The records retain the original hashes for replay.
The session comparison used each complete file without any changes.

## Comparison with the earlier build

The counts and expansions match `pc/0037` and `krt-boards/0031`. These records lack full session hashes.
The [item 229 PC results](../2026-12-25_item229-bare-board-obstacles/results.json) supply the earlier hashes.
Ten sessions still match. The other 19 differ from those files and from the earlier Mac files.

- Six demos changed. They are `StickHub`, `interf_u`, `kit-dev-coldfire-xilinx_5213`, `multichannel_mixer-unrouted`, `pic_programmer`, `video`.
- Thirteen KRT boards changed. They are `fb_t2q_fresh`, `fb_t2q_human`, `fb_t2q_pairs`, `fb_t2q_pairs2`, `glasgow_revC`, `haasoscope_pro_max_test`, `lvds_converter_dualclk`, `orangecrab_ext_pll`, `rp2350_fpga_eensy_prePlane`, `sonde_u`, `tigard`, `ulx3s`, `watchy`.

Only wire lines changed between the two Mac builds. For example, `StickHub` has different wire coordinates near a via.
Commit `182fe4b2` changed how the router moves tracks near vias on the same net.
Only `pic_programmer` had a different DSN after exclusion of the file name line.
Its DSN has two new `HR_PAD_V1` entries.

The field `pc_session_sha256` gives the full PC hash for `7684f177`.
The field `item229_session_sha256` gives the earlier hash.

## CPU calibration

Each suite had a warm-up pass and three timed passes. The table uses the router's unrounded
`seconds` field. Spread is (maximum − minimum) / median. The limit is below 3% if the median exceeds 5 s.
See the [first block](calibration.json) and [Mac records](../../history/mac/README.md) 0007 to 0012.

| Board | Median and range (s) | Spread | 3% limit |
|---|---:|---:|---|
| `StickHub` | 1.0451 [1.0445..1.0452] | 0.06% | Exempt |
| `complex_hierarchy` | 0.16772 [0.16686..0.16814] | 0.76% | Exempt |
| `ecc83-pp` | 0.0081777 [0.0081393..0.0083197] | 2.21% | Exempt |
| `interf_u` | 2.2811 [2.2782..2.2966] | 0.80% | Exempt |
| `kit-dev-coldfire-xilinx_5213` | 19.611 [19.577..19.624] | 0.24% | Pass |
| `multichannel_mixer-unrouted` | 0.39114 [0.39111..0.39158] | 0.12% | Exempt |
| `pic_programmer` | 0.44326 [0.43982..0.45104] | 2.53% | Exempt |
| `video` | 56.379 [56.275..56.401] | 0.22% | Pass |
| `cap_chain` | 0.0031117 [0.0030572..0.0031486] | 2.94% | Exempt |
| `esp_prog` | 0.10493 [0.10306..0.10966] | 6.29% | Exempt |
| `fb_t2q_fresh` | 13.61 [12.775..13.722] | 6.96% | Fail |
| `fb_t2q_human` | 10.841 [10.103..10.974] | 8.03% | Fail |
| `fb_t2q_pairs` | 13.741 [12.962..13.993] | 7.50% | Fail |
| `fb_t2q_pairs2` | 8.4258 [8.0098..8.4415] | 5.12% | Fail |
| `flat_hierarchy` | 1.0245 [1.0182..1.0362] | 1.76% | Exempt |
| `glasgow_revC` | 17.776 [17.388..18.509] | 6.31% | Fail |
| `haasoscope_pro_max_test` | 77.547 [75.584..84.209] | 11.12% | Fail |
| `lvds_converter_dualclk` | 0.16443 [0.16395..0.16947] | 3.36% | Exempt |
| `orangecrab_ext_pll` | 11.75 [11.658..12.733] | 9.14% | Fail |
| `qfn_csi_underpad_diff` | 0.13795 [0.13713..0.1392] | 1.50% | Exempt |
| `qfn_diffpair_escape` | 0.0026096 [0.0025868..0.0027088] | 4.68% | Exempt |
| `qfn_interior_pads` | 0.0028792 [0.0028656..0.0029464] | 2.81% | Exempt |
| `qfn_underpad_coupling` | 0.0020207 [0.0020002..0.0021455] | 7.19% | Exempt |
| `rp2350_fpga_eensy_prePlane` | 4.679 [4.6112..4.8447] | 4.99% | Exempt |
| `sonde_u` | 0.14618 [0.14209..0.14871] | 4.53% | Exempt |
| `splitflap_driver` | 0.79514 [0.78323..0.80969] | 3.33% | Exempt |
| `tigard` | 0.92821 [0.92504..1.1022] | 19.09% | Exempt |
| `ulx3s` | 15.45 [15.238..16.389] | 7.45% | Fail |
| `watchy` | 0.52387 [0.52323..0.53583] | 2.41% | Exempt |

## KRT repeat

The [repeat](krt-repeat.json) used a new warm-up pass and three full passes on all 21 boards.
Records 0010 to 0012 use this complete block. No result from the first KRT block replaced a repeat result.

| Board | Median and range (s) | Spread | 3% limit |
|---|---:|---:|---|
| `cap_chain` | 0.0030872 [0.0030746..0.0031228] | 1.56% | Exempt |
| `esp_prog` | 0.10276 [0.10255..0.1032] | 0.63% | Exempt |
| `fb_t2q_fresh` | 12.903 [12.776..13.028] | 1.95% | Pass |
| `fb_t2q_human` | 10.27 [10.101..10.308] | 2.01% | Pass |
| `fb_t2q_pairs` | 13.1 [12.802..13.187] | 2.94% | Pass |
| `fb_t2q_pairs2` | 8.0436 [7.9803..8.0528] | 0.90% | Pass |
| `flat_hierarchy` | 1.0253 [1.0245..1.0296] | 0.50% | Exempt |
| `glasgow_revC` | 17.516 [17.433..17.615] | 1.04% | Pass |
| `haasoscope_pro_max_test` | 75.924 [75.43..76.426] | 1.31% | Pass |
| `lvds_converter_dualclk` | 0.16509 [0.16481..0.1651] | 0.17% | Exempt |
| `orangecrab_ext_pll` | 11.888 [11.796..11.904] | 0.91% | Pass |
| `qfn_csi_underpad_diff` | 0.1387 [0.1375..0.14017] | 1.93% | Exempt |
| `qfn_diffpair_escape` | 0.0026053 [0.0025652..0.0026174] | 2.00% | Exempt |
| `qfn_interior_pads` | 0.0029288 [0.0029013..0.0029783] | 2.63% | Exempt |
| `qfn_underpad_coupling` | 0.0020124 [0.0019907..0.0020836] | 4.61% | Exempt |
| `rp2350_fpga_eensy_prePlane` | 4.6473 [4.641..4.6571] | 0.35% | Exempt |
| `sonde_u` | 0.14204 [0.14184..0.14353] | 1.19% | Exempt |
| `splitflap_driver` | 0.79302 [0.78726..0.79959] | 1.55% | Exempt |
| `tigard` | 0.93689 [0.92588..0.94386] | 1.92% | Exempt |
| `ulx3s` | 15.118 [15.052..15.293] | 1.59% | Pass |
| `watchy` | 0.52807 [0.52032..0.52906] | 1.65% | Exempt |

## Decision 48

Both paths used the same Metal build and the same DSNs from the first timed CPU pass.
The CPU path used `HR_GPU_ENGINE=cpu`. The Metal path used `HR_GPU_ENGINE=metal` and
`HR_GPU_VARIANT=metal-shared`. All 87 timed Metal runs used this variant for a total of 7,251 batches.
The command used `tools/ab_bench.py --idle --warmup 1 --rounds 3 --require-identical`.
Each path had one warm-up pass. The order was CPU first, Metal first, then CPU first.

The [comparison data](ab-metal.json) give the 174 wall times. The field `session_sha256` omits
two header lines. The field `full_session_sha256` includes every byte.
The timing checks passed. Both `video` ranges had a spread of 1.13%, below the 5% limit.
If ranges overlap, the result is "not resolved".

| Board | CPU median [min..max] (s) | Spread | Metal median [min..max] (s) | Spread | Metal result |
|---|---:|---:|---:|---:|---|
| `StickHub` | 1.0536 [1.0516..1.0728] | 2.01% | 1.0957 [1.0939..1.1024] | 0.78% | slower |
| `cap_chain` | 0.0113 [0.0112..0.0118] | 5.31% | 0.0493 [0.0487..0.0493] | 1.22% | slower |
| `complex_hierarchy` | 0.1838 [0.1835..0.1855] | 1.09% | 0.2248 [0.223..0.2266] | 1.60% | slower |
| `ecc83-pp` | 0.017 [0.0168..0.0173] | 2.94% | 0.0556 [0.0502..0.0563] | 10.97% | slower |
| `esp_prog` | 0.1101 [0.109..0.1102] | 1.09% | 0.1493 [0.1489..0.1592] | 6.90% | slower |
| `fb_t2q_fresh` | 13.174 [13.019..13.193] | 1.32% | 13.34 [13.044..13.364] | 2.40% | not resolved |
| `fb_t2q_human` | 10.462 [10.327..10.589] | 2.51% | 10.725 [10.035..10.974] | 8.75% | not resolved |
| `fb_t2q_pairs` | 13.374 [12.949..13.384] | 3.25% | 13.387 [12.758..13.527] | 5.75% | not resolved |
| `fb_t2q_pairs2` | 8.1732 [7.7954..8.2119] | 5.10% | 8.2324 [7.8025..8.3024] | 6.07% | not resolved |
| `flat_hierarchy` | 1.0437 [1.0364..1.0447] | 0.80% | 1.0869 [1.0865..1.1097] | 2.13% | slower |
| `glasgow_revC` | 17.768 [17.118..17.773] | 3.69% | 17.564 [17.315..17.957] | 3.65% | not resolved |
| `haasoscope_pro_max_test` | 75.991 [74.522..76.56] | 2.68% | 75.082 [74.569..76.637] | 2.75% | not resolved |
| `interf_u` | 2.2885 [2.2811..2.2932] | 0.53% | 2.3311 [2.317..2.3358] | 0.81% | slower |
| `kit-dev-coldfire-xilinx_5213` | 20.12 [19.673..20.55] | 4.36% | 19.951 [19.674..20.883] | 6.06% | not resolved |
| `lvds_converter_dualclk` | 0.1709 [0.1692..0.1713] | 1.23% | 0.2091 [0.2072..0.2107] | 1.67% | slower |
| `multichannel_mixer-unrouted` | 0.4085 [0.4067..0.4106] | 0.95% | 0.4503 [0.4498..0.4536] | 0.84% | slower |
| `orangecrab_ext_pll` | 11.689 [11.681..12.723] | 8.91% | 12.344 [11.956..12.483] | 4.27% | not resolved |
| `pic_programmer` | 0.4654 [0.4561..0.5348] | 16.91% | 0.5021 [0.5014..0.5193] | 3.57% | not resolved |
| `qfn_csi_underpad_diff` | 0.1392 [0.1383..0.1407] | 1.72% | 0.1776 [0.1773..0.179] | 0.96% | slower |
| `qfn_diffpair_escape` | 0.0106 [0.0105..0.0107] | 1.89% | 0.0488 [0.0484..0.0491] | 1.43% | slower |
| `qfn_interior_pads` | 0.0111 [0.0107..0.0111] | 3.60% | 0.0499 [0.0485..0.051] | 5.01% | slower |
| `qfn_underpad_coupling` | 0.0101 [0.0096..0.0103] | 6.93% | 0.0486 [0.0486..0.0487] | 0.21% | slower |
| `rp2350_fpga_eensy_prePlane` | 4.768 [4.7311..4.7899] | 1.23% | 4.7754 [4.7719..4.791] | 0.40% | not resolved |
| `sonde_u` | 0.154 [0.1525..0.1544] | 1.23% | 0.193 [0.1919..0.1938] | 0.98% | slower |
| `splitflap_driver` | 0.8038 [0.8019..0.8362] | 4.27% | 0.8512 [0.8493..0.8534] | 0.48% | slower |
| `tigard` | 0.9396 [0.9392..0.9678] | 3.04% | 0.9717 [0.9708..0.9865] | 1.62% | slower |
| `ulx3s` | 15.635 [15.58..15.786] | 1.32% | 16.148 [15.955..17.21] | 7.77% | slower |
| `video` | 58.358 [57.966..58.624] | 1.13% | 57.564 [56.976..57.626] | 1.13% | faster |
| `watchy` | 0.5318 [0.5288..0.5389] | 1.90% | 0.5706 [0.5656..0.5776] | 2.10% | slower |
