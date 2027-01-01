# Item 904. Automatic tracks on power layers

1 January 2027. Option A. The base is `13ccc4dfb756507ea5ead2422ae0d3c07f9b932f`
on `merge-train-31`. The update starts at `af46b20d9b40411fc67facf74bfb71ce1284dc48`.

## Default results (29/29)

All 29 sessions match the base byte for byte (100%). The one-thread and
four-thread sessions also match on all 29 boards. Each run of the full set
uses 5,007,410,822 expansions. No board has a change in expansions or a new
KiCad DRC error or warning against the routed base.

KiCad counts 2,805 of 2,835 connections on the eight demos and 3,924 of
4,688 on the 21 KRT boards. The total stays at 6,729 of 7,523.

## Outer power layers

The router protects inner power layers by default. It reports outer power
layers and keeps them available for tracks. On `complex_hierarchy`, the
front layer has the name `top_copper` and the type `power`. The stripped
DSN has no plane owner for this layer. The default session has 77 paths
for 43 nets on this layer. The report gives the layer name and the option
`--protect-outer-power-layers`.

| Test on `complex_hierarchy` | Router and KiCad | Expansions | Open connections | New DRC findings |
|---|---:|---:|---:|---:|
| Default | 112/112 | 1,029,658 | 0 | 0 |
| Protect without grants | 109/112 | 41,282,333 | 3 | 0 |
| Protect with three grants | 112/112 | 3,514,123 | 0 | 0 |

With protection and no grants, the router puts no tracks on `top_copper`.
The open nets are `+12V`, `/ampli_ht_horizontal/S_OUT+` and `Net-(D203-K)`.
The [example plan](complex_hierarchy.plan.json) sets
`"protect_outer_power_layers": true`. It permits only `GND` (22 paths),
`+12V` (4 paths) and `-VAA` (3 paths) on that layer. The plan gives the
same session with or without the CLI flag. All three tests give identical
session bytes with one and four threads.

KiCad reports one existing silkscreen error between C102 and C302 and
four existing silkscreen warnings on the original demo. The stripped
board, the routed base and all three tests have the same findings.

Run this command with the exported DSN. For the default test, remove
`--protect-outer-power-layers`. For the three grants, add
`--plan complex_hierarchy.plan.json`. Repeat with four threads and the
same session file name.

```sh
hyperroute --input complex_hierarchy.dsn --output complex_hierarchy.ses \
  --edge-clearance-um 10 --min-clearance-um 200 --hole-clearance-um 0 \
  --hole-to-hole-um 250 --threads 1 --protect-outer-power-layers \
  --report complex_hierarchy.route.json
```

## Method

- Use GCC 14.3.0 on Linux with `-O3`, `-Werror` and `-ffp-contract=off`.
  The host ran concurrent jobs. These results measure routing output only.
- Repeat the four-thread runs with Clang 21.1.8. All 29 session files and
  expansion counts match GCC. The Clang build allowed five existing
  `-Wabsolute-value` warnings in `studio_component_pbr.cpp` and
  `studio_post_stage.cpp`. All other source files used `-Werror`.
- Use KiCad 10.0.9, `pcbnew` and `KR_NO_SWIG=0`. Prepare each board once
  with `kicad_roundtrip.prepare` and use its project rules. The DSN header
  includes the Linux build of KiCad. This changes the input hashes from
  the earlier Mac record.
- Run the base with four threads. Run Option A with one and four threads
  on the same DSN. Keep the session file name the same in each directory.
  Compare the full bytes, SHA-256, router counts and expansions. See
  [results.json](results.json) for each input hash, rule and result.
- Import the base and four-thread sessions separately. Refill zones and
  run KiCad DRC with errors and warnings. Compare the routed reports with
  `kicad_roundtrip.drc_comparison`. Use `kicad_roundtrip.scored` for KiCad
  connectivity. KiCad and the router can count different sets of pads.

## Board results

All counts in the table apply to the base and both default runs.

| Suite | Board | Router | KiCad | Expansions | Session vs base | 1t = 4t | New DRC vs base |
|---|---|---:|---:|---:|---|---|---:|
| demo | `ecc83-pp` | 20/20 | 20/20 | 51,955 | same | yes | 0 |
| demo | `interf_u` | 198/200 | 198/200 | 32,889,047 | same | yes | 0 |
| demo | `pic_programmer` | 125/125 | 125/125 | 3,247,439 | same | yes | 0 |
| demo | `StickHub` | 222/226 | 222/226 | 8,840,897 | same | yes | 0 |
| demo | `multichannel_mixer-unrouted` | 160/160 | 160/160 | 4,342,918 | same | yes | 0 |
| demo | `complex_hierarchy` | 112/112 | 112/112 | 1,029,658 | same | yes | 0 |
| demo | `kit-dev-coldfire-xilinx_5213` | 534/534 | 534/534 | 251,654,514 | same | yes | 0 |
| demo | `video` | 1434/1458 | 1434/1458 | 1,003,230,893 | same | yes | 0 |
| krt | `cap_chain` | 4/4 | 4/4 | 3,252 | same | yes | 0 |
| krt | `esp_prog` | 45/46 | 45/46 | 882,569 | same | yes | 0 |
| krt | `fb_t2q_fresh` | 115/139 | 115/139 | 155,665,937 | same | yes | 0 |
| krt | `fb_t2q_human` | 118/139 | 118/139 | 127,439,869 | same | yes | 0 |
| krt | `fb_t2q_pairs` | 115/139 | 115/139 | 155,665,937 | same | yes | 0 |
| krt | `fb_t2q_pairs2` | 118/139 | 118/139 | 117,590,150 | same | yes | 0 |
| krt | `flat_hierarchy` | 127/127 | 127/127 | 5,283,367 | same | yes | 0 |
| krt | `glasgow_revC` | 807/879 | 739/811 | 233,218,779 | same | yes | 0 |
| krt | `haasoscope_pro_max_test` | 336/544 | 336/544 | 2,046,280,318 | same | yes | 0 |
| krt | `lvds_converter_dualclk` | 54/54 | 54/54 | 1,547,820 | same | yes | 0 |
| krt | `orangecrab_ext_pll` | 547/740 | 542/735 | 220,780,953 | same | yes | 0 |
| krt | `qfn_csi_underpad_diff` | 4/4 | 4/4 | 1,511,886 | same | yes | 0 |
| krt | `qfn_diffpair_escape` | 1/1 | 1/1 | 4 | same | yes | 0 |
| krt | `qfn_interior_pads` | 3/3 | 3/3 | 38 | same | yes | 0 |
| krt | `qfn_underpad_coupling` | 0/0 | 0/0 | 0 | same | yes | 0 |
| krt | `rp2350_fpga_eensy_prePlane` | 193/241 | 179/227 | 98,788,999 | same | yes | 0 |
| krt | `sonde_u` | 66/66 | 66/66 | 1,221,785 | same | yes | 0 |
| krt | `splitflap_driver` | 201/201 | 201/201 | 9,764,432 | same | yes | 0 |
| krt | `tigard` | 311/311 | 290/290 | 16,395,620 | same | yes | 0 |
| krt | `ulx3s` | 693/831 | 689/827 | 502,891,487 | same | yes | 0 |
| krt | `watchy` | 178/192 | 178/192 | 7,190,299 | same | yes | 0 |

## DRC limits

The comparison with the routed base is complete for all 29 boards.
The separate check against the stripped inputs has a limit. KiCad
stopped the list at 499 open connections on six stripped boards
(`kit-dev-coldfire-xilinx_5213`, `video`, `glasgow_revC`,
`haasoscope_pro_max_test`, `orangecrab_ext_pll` and `ulx3s`).
For these inputs, the physical findings are for diagnosis only.
Both revisions add the same five track centering warnings and one
dangling via warning on `kit-dev-coldfire-xilinx_5213` and two track
centering warnings on `video`.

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
connections. The board bytes, layer notes and expansions match between
one and four threads.

| Copper layers | DATA grant | DATA layer | Expansions | Connected |
|---:|---|---|---:|---:|
| 4 | None | F.Cu | 29,668 | 3/3 |
| 4 | In2.Cu | In2.Cu | 1,791 | 3/3 |
| 6 | None | F.Cu | 58,128 | 3/3 |
| 6 | In2.Cu | In2.Cu | 1,791 | 3/3 |

For the last three checks, change the type of F.Cu to `power` on the
four-layer fixture. Keep the two inner power layers. The command-line
flag moves DATA to B.Cu. The plan enables protection and permits DATA
on F.Cu. Both inner planes keep their original nets.

| F.Cu protection | DATA grant | DATA layer | Expansions | Connected |
|---|---|---|---:|---:|
| Off | None | F.Cu | 29,668 | 3/3 |
| On (CLI) | None | B.Cu | 14,618 | 3/3 |
| On (plan) | F.Cu | F.Cu | 28,848 | 3/3 |
