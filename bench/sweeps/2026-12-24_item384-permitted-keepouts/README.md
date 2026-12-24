# Item 384: keepouts at small holes and solder mask openings

The PC was in use. This record makes no speed claim.
The base is `8014f378`. KiCad 10.0.9 made each DSN file and each check. The routes use 4 threads.

## Fault

The DSN export closed paths that KiCad permits in two cases:

- KiCad writes a circle around each round hole that has no copper ring. The circle contains the full hole clearance. A router adds the clearance of the net class to it, thus the hole clearance and the class clearance counted together.
- A project can give solder mask bridges the severity `ignore`. The export still wrote a keepout for each mask opening.

## Limits of KiCad

A test board with a track or a via at different distances gave these limits (class clearance 0.15 mm, hole clearance 0.25 mm, mask expansion 0.2 mm):

| Object | Track, or via that is tented | Via that is not tented |
| --- | --- | --- |
| Pad with a mask opening | Mask bridge below 0.2 mm | Mask bridge below 0.4 mm (the sum of the two expansions) |
| Round hole without copper | Hole clearance error below 0.25 mm, and no mask bridge | Also a mask bridge below 0.4 mm |
| The same with the severity `ignore` | No mask bridge | No mask bridge |

With the severity `warning`, KiCad reports the bridge, so the keepouts stay.

## Change

| Keepout | Before | After |
| --- | --- | --- |
| Circle at a hole without copper | Drill and the hole clearance on each side | Drill and the part of the hole clearance that the smallest net class does not give. An `HR_PAD_V1` record gives HyperRoute the exact hole clearance |
| Mask opening, severity `ignore` | Written | Not written |
| Hole without copper, vias not tented | None | A via limit of the sum of the two mask expansions, if it is larger than the hole clearance |

The export with SWIG and the export without SWIG have the same rules.

## Benchmark boards

20 of the 29 DSN files are byte-identical, and all demos are in this group. The path of the board in line 1 is not compared.
The other nine files change for one reason: the circles at the holes are 0.4 mm smaller (class clearance 0.2 mm on each side), and the holes have a record. No file changes because of the severity.

| Board | Circle in µm, before | After | Connections | With SWIG, before | After | Without SWIG, before | After |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| `esp_prog` | 1100 | 700 | 46 | 45 | 45 | 45 | 45 |
| `flat_hierarchy` | 4800 | 4400 | 127 | 127 | 127 | 127 | 127 |
| `glasgow_revC` | 1150, 1260 | 750, 860 | 879 | 813 | 807 | 807 | 807 |
| `orangecrab_ext_pll` | 3040 | 2640 | 740 | 553 | 547 | 544 | 546 |
| `rp2350_fpga_eensy_prePlane` | 1150, 1490.6 | 750, 1090.6 | 241 | 195 | 193 | 199 | 200 |
| `splitflap_driver` | 1652 | 1252 | 201 | 201 | 201 | 201 | 201 |
| `tigard` | 1150, 3700 | 750, 3300 | 311 | 311 | 311 | 311 | 311 |
| `ulx3s` | 2200 | 1800 | 831 | 695 | 693 | 687 | 705 |
| `watchy` | 1250 | 850 | 192 | 178 | 178 | 178 | 178 |

KiCad counts the same open connections as the router. No board has a new hole error, clearance error or mask bridge from this change:

- With SWIG, there is no new violation before or after the change.
- Without SWIG, only `ulx3s` has new violations: 7 mask bridges before and 8 after. Each one is at a line on `B.Mask` in a footprint, and none is at a hole or at a pad opening. This fault was there before. The export without SWIG gives such a line no mask expansion. It is not a part of this item. The number of these messages changes by one or two when KiCad checks the same file again.

The sum of the nine boards decreases by 16 with SWIG and increases by 21 without SWIG. The smaller circles thus give no reliable gain or loss on these boards.
No new obstacle is larger than the old circle and the class clearance, so the change closes no path. But a small change of an obstacle can change the order of the search and the result.
The next table shows the routes with SWIG when each circle of the new file is larger by a fixed value. The last column has the old size.

| Board | 0 µm | 50 | 100 | 200 | 300 | 400 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `glasgow_revC` | 807 | 807 | 807 | 807 | 807 | 813 |
| `orangecrab_ext_pll` | 547 | 556 | 543 | 552 | 552 | 553 |
| `rp2350_fpga_eensy_prePlane` | 193 | 193 | 192 | 196 | 195 | 195 |
| `ulx3s` | 693 | 693 | 693 | 693 | 693 | 695 |

## Boards that showed the fault

These two public boards are not in the repository.

| Board | Export | Before | After | New KiCad errors after |
| --- | --- | ---: | ---: | --- |
| D3 board 0077 (severity `ignore`) | With and without SWIG | 22 of 23 | 23 of 23 | None |
| `beekeeb__piantor__keyboard_pcb` | With SWIG | 127 of 139 | 131 of 139 | None |
| `beekeeb__piantor__keyboard_pcb` | Without SWIG | 127 of 139 | 139 of 139 | 45 clearance errors (32 before), all in the net class `PWR` |

The 45 errors have a different cause: the export without SWIG ignores the member list of a KiCad 6 net class. This is a separate fault of item 384.
With SWIG, 8 connections stay open. The result is the same without all circles, so the circles are not the cause.

## Native board path

`--pcb-in` with `--place missing` routes a track through a gap of 0.8 mm between two holes, and KiCad finds no error. It stops at a gap of 0.6 mm, where KiCad reports a hole error. So this path does not have the fault of the holes.
It uses no mask openings as obstacles. On the test board with the severity `error`, its track makes two mask bridges. This is a different fault, and this change does not correct it.

## Replay

```bash
python3 tools/bench.py --boards bench/corpus/krt --router ../build/hyperroute --out ../krt --json ../krt.json --route-timeout 3600 -- --threads 4
KR_ROUTER=../build/hyperroute KR_REQUIRE_LIVE=1 python3 -m unittest tests.python.test_permitted_keepouts
```

[results.json](results.json) has the counts.
