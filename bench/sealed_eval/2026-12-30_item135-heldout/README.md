# Item 135 sealed evaluation of `--variant-portfolio`

**PASS_KEEP_OPT_IN**. Across 17 valid pairs, the candidate completed 1,074 of 1,082 clean
connections against 1,073 for the control. The net gain was positive (+1). The candidate
closed the last open connection on `swd_uart`, tied on the other 16 boards and lost no
connections. All eight remaining opens were on `synth_2l_high_bga` in both runs.
All 51 imports had zero new KiCad DRC errors. The router defaults remain unchanged.

**`bench/corpus/heldout` is now OPENED & RETIRED.** Keep these results out of development and tuning.
No StudyPC wall-clock speed claim is made. This run on shared `ub-1` Linux covers functionality,
connectivity, expansions and DRC only.

## Frozen proposal

- `item135-variant-portfolio-heldout1-2026-12-30` by Lee Farrand (authorized 2026-12-30, executed on ub-1 Linux)
- Started `2026-12-30T22:21:03.411230Z` and finished `2026-12-30T22:48:06.870537Z`
- Frozen source `781b00cf1f837f46d9635caf2e2ea65081c12a5d`
- Proposal committed before board access in `1e75336e7096cfcaf3c3c874430a290b3815f863`
- Release binary SHA-256 `1803be1e3233bd6dc4647894433ed81fd656e5a2197e89d95a7ffd26e35da6dc`
- Corpus manifest SHA-256 `025ef38f91a0cb061b03cca40afbcc6ba24ce66876dfc671ab8482f3d5931571`
- GCC 15.2.0 on x86-64, `-O3 -DNDEBUG -ffp-contract=off`, `-DKR_BUILD_GUI=OFF`, `-DKR_BUILD_TESTS=OFF`
- KiCad CLI 10.0.9, pcbnew `10.0.9-10.0.9~ubuntu26.04.1`, `KR_NO_SWIG=0`, ordinary pages

The [Item 134 protocol](../../../docs/BENCHMARKS.md#sealed-evaluation-log) governs the one-shot decision.
The [record](results.json) preserves the original proposal and each run's UTC timestamps, inputs,
project flags, results and full session hashes.

The decision requires 17 valid pairs, zero new DRC errors, no board losing a clean connection,
identical candidate session bytes and SHA-256 hashes at one and twelve threads, and attempt 0 parity.
A nonnegative net gain with all checks passing gives `PASS_KEEP_OPT_IN`. Any failure gives `FAIL_REJECT`.

## Paired results

Each pair lists the 12-thread control first and the 12-thread candidate second.
The change is candidate minus control. Wire length is in millimetres after import.
Expansions refer to the returned route. Index 0 is the incumbent.

| Board | Possible | Clean | Change | Opens | Vias | Wire (mm) | Expansions | New DRC | Index |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `tepmachcha` | 12 | 12 / 12 | 0 | 0 / 0 | 0 / 0 | 185.097947 / 185.097947 | 476,200 / 476,200 | 0 / 0 | 0 |
| `swd_uart` | 11 | 10 / 11 | +1 | 1 / 0 | 1 / 2 | 90.417994 / 110.198876 | 722,220 / 762,027 | 0 / 0 | 3 |
| `gamelights_leds` | 29 | 29 / 29 | 0 | 0 / 0 | 9 / 9 | 134.719300 / 134.477429 | 174,689 / 202,509 | 0 / 0 | 2 |
| `mavbridge` | 64 | 64 / 64 | 0 | 0 / 0 | 20 / 18 | 399.624143 / 365.754042 | 1,512,270 / 1,565,876 | 0 / 0 | 2 |
| `fan_controller` | 115 | 115 / 115 | 0 | 0 / 0 | 22 / 20 | 662.921986 / 686.189049 | 3,730,958 / 2,658,381 | 0 / 0 | 2 |
| `tinytracker_ub` | 159 | 159 / 159 | 0 | 0 / 0 | 30 / 30 | 406.815105 / 406.815105 | 3,809,866 / 3,809,866 | 0 / 0 | 0 |
| `a123_bcm` | 162 | 162 / 162 | 0 | 0 / 0 | 48 / 37 | 1,344.934339 / 1,340.352637 | 5,180,930 / 7,137,410 | 0 / 0 | 1 |
| `rxadc_14` | 124 | 124 / 124 | 0 | 0 / 0 | 14 / 11 | 495.128801 / 499.768159 | 2,523,226 / 2,705,454 | 0 / 0 | 1 |
| `synth_2l_low_tht` | 16 | 16 / 16 | 0 | 0 / 0 | 0 / 0 | 303.193589 / 289.743190 | 1,162,014 / 1,063,593 | 0 / 0 | 3 |
| `synth_2l_med_fine` | 48 | 48 / 48 | 0 | 0 / 0 | 85 / 70 | 1,025.582018 / 949.632048 | 40,903,982 / 24,314,677 | 0 / 0 | 2 |
| `synth_2l_high_bga` | 60 | 52 / 52 | 0 | 8 / 8 | 114 / 114 | 957.019012 / 957.019012 | 112,862,193 / 112,862,193 | 0 / 0 | 0 |
| `synth_4l_low_fine` | 16 | 16 / 16 | 0 | 0 / 0 | 14 / 14 | 321.232530 / 315.435308 | 3,456,471 / 2,021,607 | 0 / 0 | 1 |
| `synth_4l_med_bga` | 36 | 36 / 36 | 0 | 0 / 0 | 58 / 54 | 630.235087 / 635.605492 | 32,751,223 / 30,284,929 | 0 / 0 | 1 |
| `synth_4l_high_tht` | 84 | 84 / 84 | 0 | 0 / 0 | 0 / 0 | 1,006.605699 / 1,006.184379 | 2,980,587 / 3,204,083 | 0 / 0 | 1 |
| `synth_6l_low_bga` | 20 | 20 / 20 | 0 | 0 / 0 | 24 / 24 | 347.873237 / 344.279645 | 11,199,072 / 3,616,609 | 0 / 0 | 4 |
| `synth_6l_med_tht` | 30 | 30 / 30 | 0 | 0 / 0 | 0 / 0 | 452.882620 / 452.882620 | 2,646,073 / 2,646,073 | 0 / 0 | 0 |
| `synth_6l_high_fine` | 96 | 96 / 96 | 0 | 0 / 0 | 129 / 129 | 2,070.485204 / 2,070.485204 | 58,101,587 / 58,101,587 | 0 / 0 | 0 |
| **Total** | 1082 | 1,073 / 1,074 | +1 | 9 / 8 | 568 / 532 | 10,834.768611 / 10,749.920142 | 284,193,561 / 257,433,074 | 0 / 0 |  |

The selected routes used **36 fewer vias**, **84.848469 mm less wire** and
**26,760,487 fewer expansions**.
Summing the reported outer attempts gives 284,193,561 / 1,583,972,412 expansions
(change +1,299,778,851). The nested eight-way portfolio reports its winner to the
outer selector, so this sum excludes discarded inner searches.

## Results by stratum

Each axis partitions the same 17 boards. Totals across axes would count boards more than once.

| Axis and group | Pairs | Clean | Change | Opens | Vias | Wire (mm) | Expansions | New DRC |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| origin / real | 8 | 675 / 676 | +1 | 1 / 0 | 144 / 127 | 3,719.659615 / 3,728.653244 | 18,130,359 / 19,317,723 | 0 / 0 |
| origin / synthetic | 9 | 398 / 398 | 0 | 8 / 8 | 424 / 405 | 7,115.108996 / 7,021.266898 | 266,063,202 / 238,115,351 | 0 / 0 |
| layer count / 2L | 8 | 346 / 347 | +1 | 9 / 8 | 251 / 233 | 3,758.575989 / 3,678.111593 | 161,544,526 / 143,905,456 | 0 / 0 |
| layer count / 4L | 6 | 581 / 581 | 0 | 0 / 0 | 164 / 146 | 4,204.951561 / 4,204.161080 | 50,702,303 / 49,163,349 | 0 / 0 |
| layer count / 6L | 3 | 146 / 146 | 0 | 0 / 0 | 153 / 153 | 2,871.241061 / 2,867.647469 | 71,946,732 / 64,364,269 | 0 / 0 |
| density / high | 9 | 885 / 885 | 0 | 8 / 8 | 386 / 368 | 7,478.253589 / 7,467.045016 | 190,876,306 / 192,247,359 | 0 / 0 |
| density / low | 4 | 64 / 64 | 0 | 0 / 0 | 38 / 38 | 1,157.397303 / 1,134.556090 | 16,293,757 / 7,178,009 | 0 / 0 |
| density / medium | 4 | 124 / 125 | +1 | 1 / 0 | 144 / 126 | 2,199.117719 / 2,148.319036 | 77,023,498 / 58,007,706 | 0 / 0 |
| pad access / dense-bga-like | 4 | 232 / 232 | 0 | 8 / 8 | 210 / 203 | 2,430.256137 / 2,436.672308 | 159,335,714 / 149,469,185 | 0 / 0 |
| pad access / fine-pitch-smd | 6 | 596 / 596 | 0 | 0 / 0 | 328 / 300 | 5,831.971182 / 5,768.909351 | 115,183,794 / 98,043,528 | 0 / 0 |
| pad access / standard-tht | 7 | 245 / 246 | +1 | 1 / 0 | 30 / 29 | 2,572.541292 / 2,544.338483 | 9,674,053 / 9,920,361 | 0 / 0 |

## Execution and checks

1. Read the manifest with `heldout_corpus.py` and verify board and project hashes. Use
   `kicad_roundtrip.prepare` once per frozen placement with pours stripped. Keep the project rules,
   one DSN and one stripped DRC baseline for all three routes.
2. Use one binary. Run the default at 12 threads and `--variant-portfolio` at 12 threads once each.
   Run the candidate once at one thread only to check determinism. No tuning, retries or selection
   between thread counts. Exit 2 means a finished route with opens. An interrupted run cannot pass.
3. Import all 51 sessions with pcbnew and verify the project files match. Compare KiCad DRC errors
   with the stripped copy by type and item identity, preserving multiplicity. Count on-board opens
   with pcbnew before and after import. Cross-check with `connectivity_score.py` using independent
   physical pad groups. Both methods agreed on all 51 imports. Sum non-via track lengths
   and count vias on each imported board. Round each wire length to the nearest nanometre
   before summing across boards.
4. The two candidate sessions matched byte for byte and by SHA-256 on 17/17 boards.
   Attempt 0 matched the control on 17/17 boards by router connections, routed count,
   verifier status, vias, track length and expansions at both thread counts. The CLI emits only
   the winner. On the five boards that kept attempt 0, its session also matched
   the control byte for byte. On other boards the incumbent comparison uses report metrics only.
