# Item 336. Place parts near the pins that they serve

Only ColdFire gave a different final board. Its placement passed all hard checks.
All five options stay off by default. Three other boards with pin rules failed placement checks in both runs.

## Method

The control used `b99eefc9`. The test used that commit with the item 336 changes.
We used GCC 13.3.0 with `-O3` on native Linux storage in WSL on the PC.
The PC was in use. These results give no speed data.

We used the eight KiCad 10.0.9 demos in the item 301 list and `RoyalBlue54L-Feather`.
We ran `--place all --place-only` with inferred weights, one thread and seed 1.
With all five options off, the board files were byte-identical to the controls. The JSON reports were equal.
With all five options on, the placer found no rule on `complex_hierarchy`, `ecc83-pp`, `interf_u`,
`multichannel_mixer-unrouted` or `pic_programmer`. These five board files did not change.
We also used seeds 2 and 3 on the four boards with rules.
For seed 1, ColdFire and RoyalBlue gave the same board files and reports with one and four threads.

To repeat a test, set `BOARD` to the input board and `SEED` to 1, 2 or 3.
For the control, use the base program and omit the five options on the last two lines.

```sh
hyperroute --pcb-in "$BOARD" --place all --place-only --threads 1 --place-seed "$SEED" \
  --pcb-out placed.kicad_pcb --place-report placed.json \
  --place-crystals on --place-protection on --place-series on \
  --place-parallel on --place-feedback on
```

See [the distances in mm](pins.csv) for each pair of signal pads.
We used `critical_pin_distances_mm` in `tools/placement_eval.py` on both files with the same
`decoupling.critical_parts` list. We used the nearest pair of pad centers for a pad with more than one shape.
The median counts each pair once. The ground columns give the distance from each load capacitor
to an IC ground pad with the options on. The 5 mm signal limit is an assumption.

We used `route_candidate_identical_rules` in `tools/demo_placement_score.py` on each different placement.
We matched each final board file to its routed input byte for byte. We used the same router for both placements.
We used four threads, the project rules, the DSN exporter without SWIG and KiCad 10.0.9 DRC. KiCad filled the zones where present.
See [the counts before and after routing](routes.csv). Each new DRC count compares
the routed board with its own placement before routing. A zero does not certify the placement.

## Results

| Board | Seed | Base mm | On mm | Base routed | Base new DRC | On routed | On new DRC |
|---|---:|---:|---:|---:|---:|---:|---:|
| kit-dev-coldfire-xilinx_5213 | 1 | 10.49 | 7.42 | 510/534 | 0 | 514/534 | 0 |
| kit-dev-coldfire-xilinx_5213 | 2 | 31.57 | 4.18 | 516/534 | 0 | 520/534 | 0 |
| kit-dev-coldfire-xilinx_5213 | 3 | 51.92 | 4.16 | 505/534 | 0 | 521/534 | 0 |
| RoyalBlue54L-Feather | 1 | 13.68 | 13.68 | 198/224 | 0 | 198/224 | 0 |
| RoyalBlue54L-Feather | 2 | 3.48 | 3.48 | 211/224 | 0 | 211/224 | 0 |
| RoyalBlue54L-Feather | 3 | 12.70 | 12.70 | 201/224 | 0 | 201/224 | 0 |
| StickHub | 1 | 7.44 | 7.44 | 166/220 | 0 | 166/220 | 0 |
| StickHub | 2 | 11.78 | 11.78 | 162/224 | 0 | 162/224 | 0 |
| StickHub | 3 | 11.78 | 11.78 | 162/224 | 0 | 162/224 | 0 |
| video | 1 | 18.42 | 18.42 | 1123/1456 | 0 | 1123/1456 | 0 |
| video | 2 | 30.32 | 30.32 | 1184/1458 | 0 | 1184/1458 | 0 |
| video | 3 | 17.71 | 17.71 | 1121/1453 | 0 | 1121/1453 | 0 |

ColdFire passed the placement checks. The median for all four pairs decreased for each seed.
For seed 1 the median for the two crystal pads alone increased from 5.16 to 11.66 mm.
Other movable parts occupied the space near the oscillator pins. The median for the two load capacitors
decreased from 24.14 to 5.26 mm. On seeds 2 and 3 the crystal medians decreased from 36.67 and 51.94 mm
to 5.33 mm in both tests.

### Placements that failed a hard constraint

The first trial showed why a soft rule must stop when the placement fails.
[Trial data](trials.csv) includes placements before the retry. On RoyalBlue the trial lost 12 connections
on seed 2. On StickHub it changed the parts that overlapped the three connectors without a legal position.
The StickHub trial lost 7, 6 and 2 connections. The video trial lost 15, 82 and 17 connections.
The total number of connections that the scorer counted also changed on these two boards.

If the placement fails a hard constraint, the placer now starts again from the input without the new pin rules.
It uses this second result if it places at least as many parts.
The report sets `decoupling.released` to `true` and gives the distances on the board that the placer returned.
The placement errors remain in the report.

On these three boards the final output files were byte-identical to the controls for all three seeds.
We used the route counts of the identical files in both columns.

- On RoyalBlue, the courtyards of H1 to H4 and pad 1 of J1 extended outside the outline.
  The courtyards of H1 and J5 overlapped. The courtyards of H4 and J1 also overlapped.
- On StickHub, the placer could not place J6, J7 and J8. Six of the 18 pad pairs use these connectors.
- On video, pad A1 of BUS1 was outside the outline.

These three boards give no evidence of a legal improvement.

## Check of the part assignments

The item 301 labels identify electrical regions. They do not identify pin pairs.
We checked the inferred assignments against the pin functions, values, footprints and nets on the input boards.
We also used `--place missing --place-only` on the 21 KRT boards to check the inferred pins.
Only the three KRT boards in this table gave rules. We did not route those boards for this check.

| Board | Crystal and oscillator pins | Load capacitors | Protection parts and contacts |
|---|---|---|---|
| kit-dev-coldfire-xilinx_5213 | Y101 to U102.72 and U102.73 | C106, C107 | None |
| StickHub | Y1 to U1.22 and U1.23 | None | D1 to D14 on J2 to J8, D22 and D23 on J1 |
| video | X2 to U10.108 and U10.109 | C65, C66 | None |
| glasgow_revC | Y1 to U1.4 and U1.5 | C11, C12 | D11 on J4.2 (SYNC) |
| rp2350_fpga_eensy_prePlane | Y1 to U6.21 and U6.22 | C14, C15 | U3 on J1 (D+ and D-) |
| watchy | Y1 to U4.21 and U4.22 | C17, C18 | U5 on J2 (DN and DP) |
| RoyalBlue54L-Feather (extra demo) | Y1 to U1.C9 and U1.D8, Y2 to U5.28 and U5.29 | C18, C20 | U3 on J3 (D+, D- and USB.VBUS) |

On the 29 boards in the label set, we found no incorrect assignment among six crystals, ten load capacitors
and 19 protection parts. This check is small. It does not give an independent error rate for the 5% criterion.
On RoyalBlue we assumed that U3.5 protects USB.VBUS.
No real board in this check gave a series, parallel or feedback rule.
The tests for those three classes used synthetic circuits. The placer omitted R114 and R209 on ColdFire
because the signal direction was unclear.

## Region agreement

The control gave 61 of 66 correct verification labels. A placement area had set the electrical domain
of IC2 to IC5 on `multichannel_mixer-unrouted`. The area now specifies only the location.
With the same labels and scoring program, `tools/region_agreement.py` gave 65 of 66 correct parts (98.5%),
28 of 35 regions and 49 of 54 nets. The calibration result stayed at 54 of 58 parts.
