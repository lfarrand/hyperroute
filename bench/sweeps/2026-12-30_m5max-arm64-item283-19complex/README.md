# M5 Max verification of Item 283 and the 19 complex boards

Measured on Apple M5 Max (`macos-arm64`) — cross-architecture determinism, Item 283 repeatability, routed counts, expansion counts, and KiCad 10.0.9 DRC verification only (no speed comparison against PC).

Tested `ea3fdcd7a5bbe9025348bd0de59318fc67143e77` from `origin/merge-train-29` in a fresh worktree.
The [environment and tests](env.json) record macOS 27.3, Apple Clang 21.0.0
(`clang-2100.5.3.3`), Release `-O3 -ffp-contract=off`, ordinary pages and a machine in use.
KiCad's bundled Python loaded `pcbnew` with `KR_NO_SWIG=0`. Both it and `kicad-cli` reported
10.0.9. Every measured DSN contained `(host_version "10.0.9")`.

## Item 283

**Strict replay failed on all 29 DSN hashes.** All 42 source hashes matched.
Both commands exited 1. Once a DSN differs, the repeat tool skips the session and net checks.
The null session fields in the strict reports reflect that skip. The independent checks below
used the saved session files, route reports, imported boards and both KiCad DRC reports.

- All 29 full session hashes, KiCad and router counts, via counts and 2,419 per-net outcomes
  matched [pc/0038](../../../bench/history/pc/0038_2026-12-26_item-296-repeatable-pc-results-for-kicad-demos_7684f17.json) and [krt-boards/0032](../../../bench/history/krt-boards/0032_2026-12-26_item-296-repeatable-pc-results-for-krt-boards_7684f17.json) at `7684f177a282f2f922fde1975689eb695a9dfd5d`.
  KiCad counted 2,805/2,835 demo connections and 3,924/4,688 KRT connections.
- Every 1-, 4- and 12-thread session matched the corresponding 16-thread repeat byte for byte.
  Expansion counts and per-net results were identical across those runs. All 116 runs had
  zero new DRC errors. The 977 existing errors per pass remained.
- Expansions matched the PC history on 26 boards. Only the endgame phase differed on the other
  three. The [later Linux sweep](../2026-12-29_item532-memory-parity/parity.csv)
  matches the full session hash and expansion count on all 29. These records span different
  commits, so the three changes cannot be attributed to the CPU architecture.

| Board | PC endgame | Mac endgame | Extra expansions |
| --- | ---: | ---: | ---: |
| `glasgow_revC` | 4,002,981 | 8,204,137 | +4,201,156 |
| `haasoscope_pro_max_test` | 1,636,872 | 3,938,867 | +2,301,995 |
| `orangecrab_ext_pll` | 679,130 | 1,291,887 | +612,757 |

### Reading the tables

The canonical DSN hash removes only the header directory. In a separate in-memory check,
substituting the [Ubuntu build string](../2026-12-26_item296-train18/README.md)
`10.0.9-10.0.9~ubuntu24.04.1` reproduced 24 reference hashes (U). Five more required
omitting the indicated number of new `HR_OUTLINE_V1` custom-pad records (U + N).
No diagnostic edits went into a route or a strict result.

SES shows the first 12 hex digits of the matching SHA-256. The Nets column counts identical net records.
Threads checks the 1, 4, 12 and 16 thread requests, including full bytes and expansions.
Workers can be fewer than requested. DRC gives errors before import, after import and new.
The two JSON files include all hashes, individual runs and differences. Per-net hashes use
UTF-8 JSON with sorted keys, no ASCII escaping and no whitespace between fields.

### Eight demos

[Replay and thread checks](item283_demos_repeat.json)

| Board | DSN | Routed | Vias | Mac expansions | PC expansions | SES | Nets | Threads equal | DRC |
| --- | --- | ---: | ---: | ---: | ---: | --- | ---: | --- | --- |
| `ecc83-pp` | U | 20/20 | 0 | 51,955 | 51,955 | `5ac6e1e20abe` | 9 | yes | 0/0/0 |
| `interf_u` | U | 198/200 | 86 | 32,889,047 | 32,889,047 | `4eac34039491` | 110 | yes | 0/0/0 |
| `pic_programmer` | U + 1 | 125/125 | 4 | 3,247,439 | 3,247,439 | `b322b8dbcba0` | 34 | yes | 0/0/0 |
| `StickHub` | U + 2 | 222/226 | 50 | 8,840,897 | 8,840,897 | `49109c462cde` | 45 | yes | 0/0/0 |
| `multichannel_mixer-unrouted` | U | 160/160 | 38 | 4,342,918 | 4,342,918 | `624e8084bcdd` | 63 | yes | 0/0/0 |
| `complex_hierarchy` | U | 112/112 | 1 | 1,029,658 | 1,029,658 | `14f6a629341c` | 50 | yes | 1/1/0 |
| `kit-dev-coldfire-xilinx_5213` | U | 534/534 | 359 | 251,654,514 | 251,654,514 | `17f4e0bcff0e` | 209 | yes | 0/0/0 |
| `video` | U | 1,434/1,458 | 927 | 1,003,230,893 | 1,003,230,893 | `355cc5450a1d` | 371 | yes | 0/0/0 |

### 21 KRT boards

[Replay and thread checks](item283_krt_repeat.json)

| Board | DSN | Routed | Vias | Mac expansions | PC expansions | SES | Nets | Threads equal | DRC |
| --- | --- | ---: | ---: | ---: | ---: | --- | ---: | --- | --- |
| `cap_chain` | U | 4/4 | 0 | 3,252 | 3,252 | `024ff4874f00` | 4 | yes | 0/0/0 |
| `esp_prog` | U | 45/46 | 14 | 882,569 | 882,569 | `2af46792f43e` | 17 | yes | 1/1/0 |
| `fb_t2q_fresh` | U | 115/139 | 124 | 155,665,937 | 155,665,937 | `5e640224a63f` | 59 | yes | 0/0/0 |
| `fb_t2q_human` | U | 118/139 | 115 | 127,439,869 | 127,439,869 | `f0aa97184428` | 59 | yes | 0/0/0 |
| `fb_t2q_pairs` | U | 115/139 | 124 | 155,665,937 | 155,665,937 | `89500748628d` | 59 | yes | 0/0/0 |
| `fb_t2q_pairs2` | U | 118/139 | 103 | 117,590,150 | 117,590,150 | `5c2582332049` | 59 | yes | 0/0/0 |
| `flat_hierarchy` | U | 127/127 | 2 | 5,283,367 | 5,283,367 | `c98734013d5d` | 34 | yes | 2/2/0 |
| `glasgow_revC` | U | 739/811 | 266 | 233,218,779 | 229,017,623 | `43b00beb142b` | 226 | yes | 74/74/0 |
| `haasoscope_pro_max_test` | U | 336/544 | 173 | 2,046,280,318 | 2,043,978,323 | `ff710888e50c` | 228 | yes | 0/0/0 |
| `lvds_converter_dualclk` | U | 54/54 | 17 | 1,547,820 | 1,547,820 | `8f4493e16973` | 14 | yes | 0/0/0 |
| `orangecrab_ext_pll` | U + 24 | 542/735 | 124 | 220,780,953 | 220,168,196 | `8a41b844722e` | 154 | yes | 205/205/0 |
| `qfn_csi_underpad_diff` | U | 4/4 | 3 | 1,511,886 | 1,511,886 | `83f91e23ce33` | 4 | yes | 0/0/0 |
| `qfn_diffpair_escape` | U | 1/1 | 0 | 4 | 4 | `fc071c4d42d2` | 1 | yes | 0/0/0 |
| `qfn_interior_pads` | U | 3/3 | 0 | 38 | 38 | `8dc7bf63837f` | 2 | yes | 0/0/0 |
| `qfn_underpad_coupling` | U | 0/0 | 0 | 0 | 0 | `36097d1896f2` | 0 | yes | 0/0/0 |
| `rp2350_fpga_eensy_prePlane` | U + 4 | 179/227 | 79 | 98,788,999 | 98,788,999 | `edec6f97ff12` | 74 | yes | 104/104/0 |
| `sonde_u` | U | 66/66 | 3 | 1,221,785 | 1,221,785 | `314c0e8d05f1` | 26 | yes | 35/35/0 |
| `splitflap_driver` | U | 201/201 | 96 | 9,764,432 | 9,764,432 | `b2b6f69af4c7` | 83 | yes | 5/5/0 |
| `tigard` | U + 4 | 290/290 | 108 | 16,395,620 | 16,395,620 | `44731192382d` | 85 | yes | 48/48/0 |
| `ulx3s` | U | 689/827 | 256 | 502,891,487 | 502,891,487 | `151d6b499988` | 287 | yes | 283/283/0 |
| `watchy` | U | 178/192 | 73 | 7,190,299 | 7,190,299 | `178cec1a3b3d` | 53 | yes | 219/219/0 |

## Complex boards

After `git lfs pull`, all 19 KiCad board payloads (465,335,627 bytes) matched their LFS
object IDs, sizes and the [source manifest](../../corpus/complex/sources.json).
[Board details](complex19_arm64_determinism.json) give each size, full SHA-256, project options,
rule notes, exact refusal text and results for each completed run.

The project-rule check accepted 15 boards and refused four before routing.
No session or DRC result is claimed for those four. The short reasons below refer to
the project constraints that the DSN path cannot enforce.

| Refused board | Unsupported constraints |
| --- | --- |
| `ducktop2-center` | Conditional clearance and hole clearance, track width and pair gap maxima, track prohibitions |
| `switch-engine` | Multiple conditions on hole clearance in `ViaToPlaneClearance` |
| `bmc-reference-osm` | Microvia and buried via prohibitions |
| `sdi-mipi-video-converter` | Maximum track widths and differential pair gaps |

The router also rejected `satnogs-comms` after project-rule acceptance. All four attempts
exited 1 with `input.invalid` and `line 30: ambiguous custom pad J104-1`. The RF shield
has both a custom and a circular GND pad numbered 1 at (170.307, 101.283) mm.
Both have front copper and match the same outline location. The [reader](../../../src/dsn_reader.cpp)
rejects a second match. KiCad found 11 errors before routing. No session exists for an
after check. The historical session does not establish determinism for this input today.

### Default settings

14 boards produced sessions in all four runs. All 14 matched on both default
determinism checks. KiCad counted 20,707/20,984 connections at defaults and reported zero
new errors in all 42 default runs and all 14 historical-settings runs.
Repeat compares two single-thread runs. Threads compares the first run with four threads.
Both require identical session bytes and expansion counts. DRC shows the first run's
before/after/new counts. A plus marks a lower bound where KiCad capped a category.
For `EDA-03613-V3-1` the capped category is `malformed_courtyard` in both reports.

| Board | Routed | Vias | Expansions | SES | Repeat | Threads | DRC |
| --- | ---: | ---: | ---: | --- | --- | --- | --- |
| `obc-adcs-board` | 927/938 | 431 | 483,129,595 | `bee53777019b` | yes | yes | 26/26/0 |
| `artix-dc-scm` | 1,692/1,710 | 832 | 1,552,697,827 | `db683e6c7ce5` | yes | yes | 0/0/0 |
| `Marble` | 3,766/3,766 | 2,273 | 2,876,776,362 | `e4633d59fcf9` | yes | yes | 23/23/0 |
| `EDA-03613-V3-1` | 622/622 | 343 | 99,940,163 | `5dc2d33e30fc` | yes | yes | 201+/201+/0 |
| `ddr5-testbed` | 253/255 | 127 | 41,854,056 | `1da8d79d0834` | yes | yes | 0/0/0 |
| `ducktop2-center` | refused | — | — | — | — | — | — |
| `haasoscope_pro_adc_fpga_board` | 1,817/1,820 | 716 | 1,029,035,979 | `01ab21f09dad` | yes | yes | 0/0/0 |
| `linecard` | 2,640/2,643 | 775 | 707,541,251 | `616b5d7d6a2d` | yes | yes | 0/0/0 |
| `switch-engine` | refused | — | — | — | — | — | — |
| `lpddr5-testbed` | 799/863 | 288 | 227,743,447 | `5eb7a4079f83` | yes | yes | 1/1/0 |
| `oculink-to-10gbe-adapter` | 1,310/1,311 | 370 | 152,356,885 | `28f2689006b2` | yes | yes | 6/6/0 |
| `iMX8MPLUS-SOM-EVB_Rev_B` | 984/997 | 625 | 485,294,387 | `46a6b0b775f3` | yes | yes | 4/4/0 |
| `bmc-reference-osm` | refused | — | — | — | — | — | — |
| `satnogs-comms` | input.invalid | — | — | — | — | — | — |
| `sdi-mipi-video-converter` | refused | — | — | — | — | — | — |
| `sodimm-ddr5-tester` | 1,898/1,915 | 852 | 1,355,178,989 | `2eece858a9af` | yes | yes | 5/5/0 |
| `thunderbolt-to-10gbe-adapter` | 1,858/1,883 | 536 | 784,164,159 | `b40d9551570d` | yes | yes | 2/2/0 |
| `thunderbolt-gpu-adapter` | 1,047/1,074 | 315 | 302,005,372 | `0149c3a00df9` | yes | yes | 70/70/0 |
| `DFTBoard` | 1,094/1,187 | 543 | 1,544,747,132 | `979064b02914` | yes | yes | 180/180/0 |

### Comparing the historical settings

The Windows x86-64 record [complex-boards/0001](../../../bench/history/complex-boards/0001_2026-12-28_item-585-complex-boards_930db4d.json) at `930db4da9ce4a39011fdd5e6e58258bc2a6ccea4`
used `--threads 8 --max-iterations 1 --repair-rounds 0`. We also attempted each board that passed
the rule check with those options. Pairs below show Mac / PC. The JSON also compares the default
runs directly to the old record, where both the settings and the code differ.

| Board | Routed | Vias | Expansions | SES equal | New DRC |
| --- | ---: | ---: | ---: | --- | ---: |
| `obc-adcs-board` | 837 / 837 | 325 / 325 | 159,395,494 / 159,395,494 | yes | 0 / 0 |
| `artix-dc-scm` | 1579 / 1579 | 710 / 710 | 424,520,815 / 424,520,815 | yes | 0 / 0 |
| `Marble` | 3,577 / 3,577 | 1,982 / 1,982 | 1,272,885,876 / 1,272,885,876 | yes | 0 / 0 |
| `EDA-03613-V3-1` | 596 / 596 | 308 / 308 | 66,408,914 / 66,408,914 | yes | 0 / 0 |
| `ddr5-testbed` | 228 / 228 | 82 / 82 | 83,954,072 / 83,954,072 | yes | 0 / 0 |
| `haasoscope_pro_adc_fpga_board` | 1709 / 1709 | 596 / 596 | 465,073,952 / 465,073,952 | yes | 0 / 0 |
| `linecard` | 2553 / 2553 | 766 / 766 | 451,507,808 / 451,507,808 | yes | 0 / 0 |
| `lpddr5-testbed` | 736 / 736 | 219 / 219 | 110,207,539 / 110,207,539 | yes | 0 / 0 |
| `oculink-to-10gbe-adapter` | 1272 / 1271 | 356 / 356 | 171,669,079 / 171,668,976 | no | 0 / 0 |
| `iMX8MPLUS-SOM-EVB_Rev_B` | 893 / 893 | 626 / 626 | 206,700,511 / 206,700,511 | yes | 0 / 0 |
| `sodimm-ddr5-tester` | 1814 / 1813 | 794 / 794 | 717,561,162 / 717,561,135 | no | 0 / 1 |
| `thunderbolt-to-10gbe-adapter` | 1819 / 1818 | 526 / 526 | 622,450,656 / 622,508,256 | no | 0 / 1 |
| `thunderbolt-gpu-adapter` | 1017 / 1016 | 307 / 307 | 168,678,066 / 168,669,256 | no | 0 / 0 |
| `DFTBoard` | 1008 / 1008 | 397 / 397 | 262,312,548 / 262,312,548 | yes | 0 / 0 |

Of 14 comparable sessions, 10 matched the historical SHA-256 and expansion
count. The remaining 4 each connected one extra pair with unchanged via count.
The net changes below run from the PC record to the Mac replay. The former
`track_dangling` on `sodimm-ddr5-tester` and `copper_edge_clearance` on
`thunderbolt-to-10gbe-adapter` were absent. The [plan](../../../docs/PLAN.md)
describes the intervening custom-pad and slot fixes in items 593 and 594.

| Board | Net and routed count, PC → Mac | Expansion change |
| --- | --- | ---: |
| `oculink-to-10gbe-adapter` | `/Power/+12V_IN` 6 → 7 of 7 | +103 |
| `sodimm-ddr5-tester` | `/Supply/12V_aux_fused` 3 → 4 of 4 | +27 |
| `thunderbolt-to-10gbe-adapter` | `GND` 827 → 828 of 828 | -57,600 |
| `thunderbolt-gpu-adapter` | `GND` 499 → 500 of 500 | +8,810 |

The revisions and exports differ, so this comparison cannot isolate an architecture effect.
Converting line endings to CRLF in memory reproduced 6 of the 14 Windows DSN hashes.
For 8 others the cause of the hash difference remains unresolved. The JSON records both
hashes for each board. All comparisons use the original sessions.

## Follow-up before sign-off

Keep Item 283 open. Preserve the raw DSN checks and distinguish platform metadata
from changes to pad geometry. Recheck the three endgame deltas against a PC build
at the same revision. Add a regression case for the coincident pads on `satnogs-comms`
before changing the reader. This sweep changes no routing code or baselines.

## Repeating the checks

Use the tested commit, KiCad 10.0.9 with its demos, and an external Release build with
`hyperroute` and `kr_tests`. Set `K` to the Python executable bundled with KiCad, `B` to the build
directory and `OUT` to a fresh external output directory. Put KiCad's CLI on PATH.
Use one router process at a time. The round trips strip tracks, vias and pours, retain the
project rules and compare KiCad errors by type and item identity with multiplicity.

```sh
export KR_NO_SWIG=0 KR_ROUTER="$B/hyperroute" KR_REQUIRE_LIVE=1
"$B/tests/kr_tests" '[golden]'
"$K" -m unittest discover -s tests/python -p test_bench_repeat.py
for s in pc krt-boards
do
  "$K" tools/bench_history.py repeat --series "$s" --router "$KR_ROUTER" --route-timeout 3600 \
    --out "$OUT/repeat-$s" --json "$OUT/repeat-$s.json"
done
"$K" tools/bench.py --demos --router "$KR_ROUTER" --threads 1,4,12 \
  --route-timeout 21600 --out "$OUT/demos" --json "$OUT/demos.json"
"$K" tools/bench.py --boards bench/corpus/krt --router "$KR_ROUTER" --threads 1,4,12 \
  --route-timeout 21600 --out "$OUT/krt" --json "$OUT/krt.json"
```

Use the pinned record paths above if newer records have since landed.
For each complex path, call `kicad_roundtrip.project_rules` with its routing defaults.
Keep any `UnsupportedDsnRule` message. For accepted boards use a fresh output directory per run
with `"$K" tools/kicad_roundtrip.py run "$board" "$out" "$KR_ROUTER" --threads "$t"`
for 1, 1 and 4, then the historical options above. The complex runs had no time cap. Two interrupted
first attempts on `Marble` produced no session and were excluded.

All three cases in `tests/test_golden.cpp` passed (164 assertions, zero hash mismatches).
The full golden group passed 29 cases with 1,762 assertions. All 18 repeat tests passed,
including the two-demo live test and input, DSN, session and net mismatch detection.
