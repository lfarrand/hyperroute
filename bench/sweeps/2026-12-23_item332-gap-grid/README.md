# Item 332: gap between the parts and placement grid

The PC was in use. This record makes no speed claims.
The base is `a7cb71ab`. The tools are those of [item 178](../2026-12-20_item178-demo-placement/README.md) with KiCad 10.0.9 and the eight KiCad demos.
Each column gives the gap and the grid in µm. The defaults are 250/250.

## Result

The defaults stay at 250 µm and 250 µm. Each of the other eight settings loses connections on `interf_u`, and on other boards.
On `interf_u` the defaults route 428 connections in three runs. The other settings route 370 to 422.
Some values improve one board. `pic_programmer` gets 375 connections with 250/50 and with 0/50, against 371.

## Placements

The series has 459 placements: nine settings, seeds 1 to 3, inferred weights, and the trials `all`, `synthetic_missing` and `native_missing`.
All parts have a legal position in 405 placements. The other 54 are all placements of `StickHub`, at each setting.
In these, `J8` (all parts movable, 93 of 94 parts) or `J7` (withheld parts, 9 of 10 parts) has no position. Item 299 records the same parts for the defaults.
Thus no value makes a board legal or not legal.

## Routes

The trial `all` was routed for each setting, with one thread for each route. The tables give the sum of the routed connections and of the new KiCad violations in three runs, and the mean track length.
`(1)` and `(2)` give the number of runs, if it is not three.

### Routed connections

| Board | 250/250 | 250/100 | 250/50 | 100/250 | 100/100 | 100/50 | 0/250 | 0/100 | 0/50 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| complex_hierarchy | 335 | 334 | 334 | 336 | 336 | 335 | 333 | 335 | 335 |
| ecc83-pp | 60 | 60 | 60 | 60 | 60 | 60 | 60 | 60 | 60 |
| interf_u | 428 | 394 | 385 | 413 | 385 | 370 | 422 | 378 | 396 |
| kit-dev-coldfire-xilinx_5213 | 1540 | 1519 | 1522 | 1498 | 1501 | 1507 | 1527 | 1503 | 1510 |
| multichannel_mixer-unrouted | 600 | 600 | 600 | 600 | 599 | 600 | 600 | 600 | 600 |
| pic_programmer | 371 | 372 | 375 | 372 | 373 | 373 | 369 | 371 | 375 |
| StickHub | 544 | 543 | 537 | 530 | 527 | 528 | 529 | 522 | 515 |
| video | 3255 | 2190 (2) | 1136 (1) | 1080 (1) | 1047 (1) | 1033 (1) | 978 (1) | 1070 (1) | 1069 (1) |

A set of three runs has 336 connections on `complex_hierarchy`, 60 on `ecc83-pp`, 600 on `interf_u` and `multichannel_mixer-unrouted`, 1,602 on `kit-dev-coldfire-xilinx_5213`, 375 on `pic_programmer` and 678 on `StickHub`.
One run of `video` has 1,449 to 1,458 connections.

### Mean track length in mm

| Board | 250/250 | 250/100 | 250/50 | 100/250 | 100/100 | 100/50 | 0/250 | 0/100 | 0/50 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| complex_hierarchy | 1469 | 1430 | 1452 | 1256 | 1306 | 1343 | 1371 | 1334 | 1313 |
| ecc83-pp | 248 | 262 | 276 | 250 | 256 | 252 | 253 | 256 | 264 |
| interf_u | 4369 | 3949 | 3594 | 3744 | 3433 | 3463 | 4249 | 3322 | 3433 |
| kit-dev-coldfire-xilinx_5213 | 9250 | 10199 | 10766 | 9678 | 9880 | 10550 | 9285 | 9520 | 10519 |
| multichannel_mixer-unrouted | 3216 | 3336 | 3403 | 3328 | 3175 | 3011 | 2928 | 3091 | 3184 |
| pic_programmer | 2732 | 2689 | 2924 | 2824 | 2630 | 2824 | 2706 | 2812 | 2631 |
| StickHub | 680 | 661 | 645 | 608 | 598 | 604 | 567 | 570 | 520 |
| video | 32521 | 32775 | 33796 | 32677 | 30619 | 33826 | 27172 | 30352 | 32062 |

### New KiCad violations

| Board | 250/250 | 250/100 | 250/50 | 100/250 | 100/100 | 100/50 | 0/250 | 0/100 | 0/50 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| complex_hierarchy | 3 | 1 | 3 | 1 | 0 | 1 | 1 | 2 | 3 |
| ecc83-pp | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| interf_u | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| kit-dev-coldfire-xilinx_5213 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| multichannel_mixer-unrouted | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| pic_programmer | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| StickHub | 2 | 0 | 4 | 4 | 3 | 3 | 12 | 2 | 2 |
| video | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

The violations are in the copper of the router (`solder_mask_bridge`, `clearance` and one `shorting_items`). None is a courtyard violation.

### Not done

- `video` has one run (seed 1) for seven settings and two runs for 250/100. One route takes many minutes, and `interf_u` had already excluded each of these settings.
- The trials with withheld parts were placed but not routed, for the same reason.

## Rules on the eight demos

`rules.py` places all parts with a rule of 1 mm between courtyards, and with a rule of 0.5 mm to the board edge.

| Board | KiCad errors with the 1 mm rule | Parts without a position | Courtyards that KiCad finds near the edge | Parts that the report names for the edge |
|---|---:|---|---|---|
| complex_hierarchy | 0 | none | none | none |
| ecc83-pp | 0 | none | none | none |
| interf_u | 0 | none | P1, BUS1 | P1, BUS1 |
| kit-dev-coldfire-xilinx_5213 | 0 | none | none | none |
| multichannel_mixer-unrouted | 0 | none | none | none |
| pic_programmer | 0 | none | none | none |
| StickHub | 0 (the project ignores the check) | J5, J6, J7, J8 | J6 | J6 |
| video | 3 | none | J4, P1, P2, P3, P8 | J4, P1, P2, P3, P8 |

- On `video`, the report names the three pairs of KiCad: `P1` and `P2`, `P1` and `P3`, `P3` and `P8`.
- The project of `StickHub` ignores courtyard errors. With the check on, KiCad finds nine gaps, and 24 overlaps of the parts that have no position. The report names the same 33.
- Before the change, the 1 mm rule had no effect. KiCad found 79 errors on `pic_programmer` and 119 on `multichannel_mixer`. Now it finds none on the two boards.
- Without a rule, all eight boards have the same bytes as with the base, at one thread and at four threads.

**Note after the review.** The rule check now compares each rule separately. All 40 rule runs were done again with `main` at `55e43188` as the base.
The boards, the placed parts and the KiCad errors are equal to those above. Only the list of findings for `StickHub` changed, from 9 to 33, because the report now names the rule for an overlap also.

## Distance of the decoupling capacitors

Item 328 changes the distance terms for these capacitors at the same time. This table gives the mean distance to the supply pin in mm with all parts movable.

| Board | Capacitors | 250/250 | 100/250 | 0/250 |
|---|---:|---:|---:|---:|
| StickHub | 35 | 9.20 | 8.53 | 7.67 |
| kit-dev-coldfire-xilinx_5213 | 30 | 31.44 | 25.62 | 23.73 |
| video | 26 | 28.66 | 28.11 | 32.00 |

A smaller gap can decrease the distance, but it does not do so on each board. Measure the two items together after both are on `main`.

`results.json` gives each run with its SHA-256 digest. `series.py` runs the placements and the routes.
