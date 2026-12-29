# Item 333. Package spacing on 29 boards

The audit found **57 gaps below the recommendation** among 1,495 pairs within 2 mm.
Of these, 44 involved a QFN and a chip. Fifteen involved a capacitor assigned to the
other part by item 328. The audit retains that assignment and reports both limits.

The inputs were the eight installed KiCad 10.0.9 demos and the 21 KRT files in the benchmark,
including the four related `fb_t2q` boards. The sweep used their existing placements on
2026-12-29, starting from revision `2aabd609fec1310cdcc5c96ef9829025c93110ea` with item 333.
It makes no timing or assembly yield claim.

## What the numbers mean

The [JLCPCB SMD spacing table](https://jlcpcb.com/help/article/minimum-spacing-for-smd-components)
is dated 9 September 2026 and was read on 29 December 2026. The `jlcpcb-smd` profile
(version `2026-12-29.1`) uses the metric value for each of the 55 unordered pairs in both directions.
The [drawing](https://rs.jlcpcb.com/static/image/help/pcb-assembly/smd-component-spacing-measurement-method.png)
appears to dimension the outer land tips across the leads and body edges perpendicular to them.
We used the oriented rectangle around the fabrication drawing and copper lands in footprint coordinates.
**Human confirmation of that interpretation is pending.** The profile has `confirmed=false` and is advisory.

Each fitted same-side pair with a listed limit and usable boundaries counts once.
The shortest distance between those rectangles is rounded to the nearest nanometre.
A tie with the limit passes. Overlaps have zero gap. A near pair has a gap at most 2,000,000 nm,
including all failures of this profile. The fixed-part assignment in item 328 uses the nearest
supply pin on the matching net. A conflict is a spacing finding on that capacitor and IC.
It flags competing placement requirements without claiming that every alternative pose would fail.

The audit left 844 parts unassessed. Of those, 836 lacked a supported package identification
and eight lacked a valid fabrication boundary. Another 34 were known types outside the table.
The [results](results.json) include input hashes, counts for all 55 pairs, each board's
nonzero assessment counts (omitted rows are zero), conflict records and the complete labeled sample.

## Labeled classifier check

We selected the lexicographically first reference for each [listed footprint name](labels.json)
on each board, including unfitted parts for classification only. Labels are keyed by the footprint
name after the library prefix. They use explicit package and dimensional designations, including
the imperial code before a metric suffix. Controls include arrays, mounting holes, headers and
packages outside the supported families. The board description identifies `SOT96-1` as SOIC-8.
The 160 names produce 232 samples across all 29 boards. This is a regression sample selected
from the corpus, with repeated designs and 91 negative controls. It is not an independent estimate
of performance on arbitrary libraries.

The first pass missed 11 of 232, all abstentions. Inspection showed separate paste apertures
on 0201 parts and vendor prefixes on explicit package codes. We corrected the handling of those
cases and reran the unchanged labels. The final classifier matched **230/232 (99.137931%)**.
Counting every abstention on a known type as an error gives **2/232 (0.862069%)**, below 5%.
Even on the 141 positive examples alone it missed 2/141 (1.418440%). Neither error
assigned the wrong package. Both were `not_assessed` on `ulx3s`. U1 has 381 round lands and
eight additional oval pads. U7 has a supplier-specific outline code. The kill criterion did
not trigger. A name and compatible pad evidence are still required.

## Reproduce

Run from the repository root with KiCad 10.0.9 demos installed. The probe runs the same
assembly placement audit used by the CLI and writes the classifier results for sampling.
Two runs produced identical JSON.

```sh
s=bench/sweeps/2026-12-29_item333-package-gap-29boards
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON
cmake --build build -j 3 --target kr_core
c++ -std=c++20 -O3 -ffp-contract=off -Iinclude -Ibuild/generated "$s/probe.cpp" build/libkr_core.a -pthread -o build/probe
python3 "$s/sweep.py" build/probe > build/replay.json
cmp "$s/results.json" build/replay.json
```

## Counts by pair

| Package pair | Assessed | Near | Below limit | Conflicts |
|---|---:|---:|---:|---:|
| 0201 / 0201 | 2474 | 209 | 2 | 0 |
| 0201 / 0402 | 1004 | 39 | 0 | 0 |
| 0201 / 0603 | 105 | 5 | 0 | 0 |
| 0201 / 0805 | 143 | 15 | 0 | 0 |
| 0201 / 1206 | 0 | 0 | 0 | 0 |
| 0201 / qfn | 160 | 32 | 22 | 9 |
| 0201 / qfp | 0 | 0 | 0 | 0 |
| 0201 / soic | 0 | 0 | 0 | 0 |
| 0201 / sot | 38 | 2 | 0 | 0 |
| 0201 / bga | 35 | 3 | 1 | 0 |
| 0402 / 0402 | 7132 | 466 | 2 | 0 |
| 0402 / 0603 | 2629 | 91 | 0 | 0 |
| 0402 / 0805 | 46 | 7 | 0 | 0 |
| 0402 / 1206 | 0 | 0 | 0 | 0 |
| 0402 / qfn | 195 | 41 | 21 | 6 |
| 0402 / qfp | 4 | 1 | 0 | 0 |
| 0402 / soic | 0 | 0 | 0 | 0 |
| 0402 / sot | 2207 | 83 | 0 | 0 |
| 0402 / bga | 133 | 25 | 3 | 0 |
| 0603 / 0603 | 5427 | 131 | 0 | 0 |
| 0603 / 0805 | 3253 | 70 | 0 | 0 |
| 0603 / 1206 | 0 | 0 | 0 | 0 |
| 0603 / qfn | 149 | 4 | 0 | 0 |
| 0603 / qfp | 0 | 0 | 0 | 0 |
| 0603 / soic | 290 | 18 | 0 | 0 |
| 0603 / sot | 1053 | 23 | 0 | 0 |
| 0603 / bga | 24 | 2 | 2 | 0 |
| 0805 / 0805 | 3661 | 68 | 0 | 0 |
| 0805 / 1206 | 943 | 14 | 0 | 0 |
| 0805 / qfn | 49 | 1 | 1 | 0 |
| 0805 / qfp | 156 | 9 | 0 | 0 |
| 0805 / soic | 411 | 23 | 0 | 0 |
| 0805 / sot | 390 | 11 | 0 | 0 |
| 0805 / bga | 3 | 0 | 0 | 0 |
| 1206 / 1206 | 4153 | 47 | 0 | 0 |
| 1206 / qfn | 0 | 0 | 0 | 0 |
| 1206 / qfp | 119 | 1 | 0 | 0 |
| 1206 / soic | 387 | 3 | 0 | 0 |
| 1206 / sot | 36 | 1 | 0 | 0 |
| 1206 / bga | 0 | 0 | 0 | 0 |
| qfn / qfn | 1 | 0 | 0 | 0 |
| qfn / qfp | 0 | 0 | 0 | 0 |
| qfn / soic | 0 | 0 | 0 | 0 |
| qfn / sot | 43 | 2 | 1 | 0 |
| qfn / bga | 4 | 0 | 0 | 0 |
| qfp / qfp | 11 | 0 | 0 | 0 |
| qfp / soic | 25 | 0 | 0 | 0 |
| qfp / sot | 6 | 0 | 0 | 0 |
| qfp / bga | 0 | 0 | 0 | 0 |
| soic / soic | 74 | 1 | 0 | 0 |
| soic / sot | 15 | 0 | 0 | 0 |
| soic / bga | 0 | 0 | 0 | 0 |
| sot / sot | 359 | 46 | 2 | 0 |
| sot / bga | 26 | 1 | 0 | 0 |
| bga / bga | 1 | 0 | 0 | 0 |
| **Total** | 37374 | 1495 | 57 | 15 |

## Counts by board

| Board | Assessed | Near | Below limit | Conflicts | Unknown | Invalid body | Unlisted |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 0 | 0 | 0 | 0 | 15 | 0 | 0 |
| `interf_u` | 0 | 0 | 0 | 0 | 20 | 0 | 5 |
| `pic_programmer` | 0 | 0 | 0 | 0 | 57 | 0 | 6 |
| `StickHub` | 101 | 21 | 0 | 0 | 75 | 0 | 0 |
| `multichannel_mixer-unrouted` | 10 | 0 | 0 | 0 | 109 | 0 | 0 |
| `complex_hierarchy` | 0 | 0 | 0 | 0 | 65 | 0 | 3 |
| `kit-dev-coldfire-xilinx_5213` | 5041 | 89 | 0 | 0 | 45 | 1 | 0 |
| `video` | 4537 | 52 | 0 | 0 | 56 | 3 | 11 |
| `cap_chain` | 1 | 0 | 0 | 0 | 2 | 0 | 0 |
| `esp_prog` | 28 | 4 | 0 | 0 | 10 | 3 | 0 |
| `fb_t2q_fresh` | 87 | 32 | 0 | 0 | 1 | 0 | 0 |
| `fb_t2q_human` | 87 | 32 | 0 | 0 | 1 | 0 | 0 |
| `fb_t2q_pairs` | 87 | 32 | 0 | 0 | 1 | 0 | 0 |
| `fb_t2q_pairs2` | 87 | 32 | 0 | 0 | 1 | 0 | 0 |
| `flat_hierarchy` | 0 | 0 | 0 | 0 | 57 | 0 | 7 |
| `glasgow_revC` | 9481 | 401 | 6 | 0 | 80 | 0 | 0 |
| `haasoscope_pro_max_test` | 21 | 2 | 0 | 0 | 1 | 0 | 0 |
| `lvds_converter_dualclk` | 55 | 4 | 0 | 0 | 2 | 0 | 0 |
| `orangecrab_ext_pll` | 3364 | 258 | 16 | 2 | 49 | 1 | 0 |
| `qfn_csi_underpad_diff` | 0 | 0 | 0 | 0 | 1 | 0 | 0 |
| `qfn_diffpair_escape` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `qfn_interior_pads` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 903 | 82 | 18 | 9 | 13 | 0 | 0 |
| `sonde_u` | 0 | 0 | 0 | 0 | 23 | 0 | 2 |
| `splitflap_driver` | 741 | 18 | 0 | 0 | 26 | 0 | 0 |
| `tigard` | 1891 | 113 | 11 | 2 | 30 | 0 | 0 |
| `ulx3s` | 9312 | 221 | 0 | 0 | 66 | 0 | 0 |
| `watchy` | 1540 | 102 | 6 | 2 | 30 | 0 | 0 |
