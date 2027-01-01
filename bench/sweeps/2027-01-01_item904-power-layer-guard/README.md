# Item 904. Automatic tracks on power layers

1 January 2027. The base is `13ccc4dfb756507ea5ead2422ae0d3c07f9b932f` on
`merge-train-31`. The Mac mini M4 Pro was in use. This is a functional
comparison. It makes no timing claim.

## Decision

Keep the power guard on. Hold the default benchmark gate for
`complex_hierarchy`. Its front layer, `top_copper`, has type `power` in
both the KiCad board and its DSN. The base wrote 77 paths on that layer for
43 nets. The stripped DSN assigns none of those nets to the plane.

The guard writes no tracks there. It routes 109 of 112 connections. KiCad
also counts 109. The open nets are `+12V`, `/ampli_ht_horizontal/S_OUT+`
and `Net-(D203-K)`. The old floor is 112 with 1,029,658 expansions.
The protected run uses 41,282,333 expansions. The old floor and expansion
limit remain in effect. The test does not change the board or grant
permission in the default run.

## Method

- Build the Release CLI with Apple Clang 21.0.0, `-O3`, `-Werror` and
  `-ffp-contract=off`. Use ordinary pages. Run one benchmark router at a time.
- Use KiCad 10.0.9 and its bundled Python with `KR_NO_SWIG=0`. Check the
  CLI version, the `pcbnew` version and the host version in each DSN.
  Use the eight installed demos and the 21 files in the KRT manifest.
  Use `kicad_roundtrip.prepare` and the project rules for each input.
- Run the base with four threads. Run the guard with one and four threads
  on the same DSN. Keep the session file name the same in each directory.
  Compare the full bytes, SHA-256, router counts and expansion counts.
  [results.json](results.json) gives the input digests, rule flags and all
  three results per board. The DSN runs use the routing change in
  `faa9b2d7`. The later teardrop fix applies to native PCB zones only.
- Import the base and four-thread sessions separately. Refill the boards
  and run KiCad DRC with errors and warnings. Compare the two routed
  reports with `kicad_roundtrip.drc_comparison`. Use `pcbnew` connectivity
  through `kicad_roundtrip.scored` for the counts. The router and KiCad
  can count different sets of pads.
- The table gives the change from the routed base. The right column
  includes new physical errors and warnings. The two thread counts use
  the same session bytes, so the KiCad result applies to both.

## Default results

All 29 sessions match between one and four threads. The 28 signal-only
boards have the same router counts, KiCad counts, expansion counts and
session bytes as the base. KiCad counts 2,802 of 2,835 demo connections
and 3,924 of 4,688 KRT connections. The total changes from 6,729 to 6,726
of 7,523. There are no new physical findings against the routed base.

| Suite | Board | Router base | Router guard | KiCad base | KiCad guard | Expansions base | Expansions guard | Session vs base | 1t = 4t | New DRC vs base |
|---|---|---:|---:|---:|---:|---:|---:|---|---|---:|
| demo | `ecc83-pp` | 20 | 20/20 | 20 | 20/20 | 51,955 | 51,955 | same | yes | 0 |
| demo | `interf_u` | 198 | 198/200 | 198 | 198/200 | 32,889,047 | 32,889,047 | same | yes | 0 |
| demo | `pic_programmer` | 125 | 125/125 | 125 | 125/125 | 3,247,439 | 3,247,439 | same | yes | 0 |
| demo | `StickHub` | 222 | 222/226 | 222 | 222/226 | 8,840,897 | 8,840,897 | same | yes | 0 |
| demo | `multichannel_mixer-unrouted` | 160 | 160/160 | 160 | 160/160 | 4,342,918 | 4,342,918 | same | yes | 0 |
| demo | `complex_hierarchy` | 112 | 109/112 | 112 | 109/112 | 1,029,658 | 41,282,333 | changed | yes | 0 |
| demo | `kit-dev-coldfire-xilinx_5213` | 534 | 534/534 | 534 | 534/534 | 251,654,514 | 251,654,514 | same | yes | 0 |
| demo | `video` | 1434 | 1434/1458 | 1434 | 1434/1458 | 1,003,230,893 | 1,003,230,893 | same | yes | 0 |
| krt | `cap_chain` | 4 | 4/4 | 4 | 4/4 | 3,252 | 3,252 | same | yes | 0 |
| krt | `esp_prog` | 45 | 45/46 | 45 | 45/46 | 882,569 | 882,569 | same | yes | 0 |
| krt | `fb_t2q_fresh` | 115 | 115/139 | 115 | 115/139 | 155,665,937 | 155,665,937 | same | yes | 0 |
| krt | `fb_t2q_human` | 118 | 118/139 | 118 | 118/139 | 127,439,869 | 127,439,869 | same | yes | 0 |
| krt | `fb_t2q_pairs` | 115 | 115/139 | 115 | 115/139 | 155,665,937 | 155,665,937 | same | yes | 0 |
| krt | `fb_t2q_pairs2` | 118 | 118/139 | 118 | 118/139 | 117,590,150 | 117,590,150 | same | yes | 0 |
| krt | `flat_hierarchy` | 127 | 127/127 | 127 | 127/127 | 5,283,367 | 5,283,367 | same | yes | 0 |
| krt | `glasgow_revC` | 807 | 807/879 | 739 | 739/811 | 233,218,779 | 233,218,779 | same | yes | 0 |
| krt | `haasoscope_pro_max_test` | 336 | 336/544 | 336 | 336/544 | 2,046,280,318 | 2,046,280,318 | same | yes | 0 |
| krt | `lvds_converter_dualclk` | 54 | 54/54 | 54 | 54/54 | 1,547,820 | 1,547,820 | same | yes | 0 |
| krt | `orangecrab_ext_pll` | 547 | 547/740 | 542 | 542/735 | 220,780,953 | 220,780,953 | same | yes | 0 |
| krt | `qfn_csi_underpad_diff` | 4 | 4/4 | 4 | 4/4 | 1,511,886 | 1,511,886 | same | yes | 0 |
| krt | `qfn_diffpair_escape` | 1 | 1/1 | 1 | 1/1 | 4 | 4 | same | yes | 0 |
| krt | `qfn_interior_pads` | 3 | 3/3 | 3 | 3/3 | 38 | 38 | same | yes | 0 |
| krt | `qfn_underpad_coupling` | 0 | 0/0 | 0 | 0/0 | 0 | 0 | same | yes | 0 |
| krt | `rp2350_fpga_eensy_prePlane` | 193 | 193/241 | 179 | 179/227 | 98,788,999 | 98,788,999 | same | yes | 0 |
| krt | `sonde_u` | 66 | 66/66 | 66 | 66/66 | 1,221,785 | 1,221,785 | same | yes | 0 |
| krt | `splitflap_driver` | 201 | 201/201 | 201 | 201/201 | 9,764,432 | 9,764,432 | same | yes | 0 |
| krt | `tigard` | 311 | 311/311 | 290 | 290/290 | 16,395,620 | 16,395,620 | same | yes | 0 |
| krt | `ulx3s` | 693 | 693/831 | 689 | 689/827 | 502,891,487 | 502,891,487 | same | yes | 0 |
| krt | `watchy` | 178 | 178/192 | 178 | 178/192 | 7,190,299 | 7,190,299 | same | yes | 0 |

### DRC limits

The comparison of the two routed boards is complete on all 29 boards.
For `glasgow_revC` and `ulx3s`, the first reports reached the limit of
199 library warnings. The repeat used the installed KiCad footprint
library table on both sides. Neither report reached a warning limit.

The separate comparison with stripped input has a limit. KiCad stopped
the open list at 499 on the stripped copies of `coldfire`, `video`,
`glasgow_revC`, `haasoscope_pro_max_test`, `orangecrab_ext_pll` and
`ulx3s`. The combined check for those six inputs is unknown. The physical
lists show no added errors. Both revisions add the same five track
centering warnings and one dangling via warning on `coldfire`, and the
same two track centering warnings on `video`. These are existing issues.

## Explicit plane assignments for the demo

The [example plan](complex_hierarchy.plan.json) permits only `GND`,
`+12V` and `-VAA` on `top_copper`. This separate test at `a1101b3a`
routes 112 of 112 connections with 3,514,123 expansions. KiCad reports
112 of 112, no new findings and no open connections. The 29 paths on
the power layer belong to GND (22), +12V (4) and -VAA (3). The one-
and four-thread session SHA-256 is
`ee3407e8de885d7baabd0da04d42d3ff5bfe348d11e6786be567e7f8da8ac9a5`.
The router does not load this file by default. Check the intended nets
before you use it. This result does not change the default gate.

Run this command in a directory with the exported DSN and the example
plan. Repeat with four threads and the same output file name.

```sh
hyperroute --input complex_hierarchy.dsn --output complex_hierarchy.ses \
  --edge-clearance-um 10 --min-clearance-um 200 --hole-clearance-um 0 \
  --hole-to-hole-um 250 --threads 1 --plan complex_hierarchy.plan.json \
  --report complex_hierarchy.route.json
```

## Path checks

| Test | Evidence on four and six layers |
|---|---|
| Negotiation | Through-hole signal pads take the detour. Opposite faces use a legal through via. |
| Endgame | The crowded fixture records search expansions after the first negotiation pass. |
| Repair | The same fixture records repair expansions. The verifier drops no nets. |
| Escape | The QFP planner gives all four fine-pitch pins escapes. All four nets connect. |
| Wide batch | The crowded pass records batches. GND and DATA use their assigned planes. All other nets avoid both. |
| Incremental | A request to reroute DATA replaces its old track on the protected layer. |

The live KiCad fixture has three connections. GND owns In1.Cu. +3V3 owns
In2.Cu. DATA must go around the signal-layer keepouts unless the plan
permits it on In2.Cu. Each case has zero KiCad errors, warnings and open
connections. The board bytes, skipped-layer notes and expansions match
between one and four threads.

| Copper layers | DATA grant | DATA layer | Expansions | Connected |
|---:|---|---|---:|---:|
| 4 | None | F.Cu | 29,668 | 3/3 |
| 4 | In2.Cu | In2.Cu | 1,791 | 3/3 |
| 6 | None | F.Cu | 58,128 | 3/3 |
| 6 | In2.Cu | In2.Cu | 1,791 | 3/3 |
