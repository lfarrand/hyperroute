# The designer's copper for each open connection (item 227, 2026-12-22)

The default router leaves 778 connections open on 14 of the 29 benchmark boards. This record takes
the designer's path for each connection. It shows which properties of that path the router cannot make.

PC in use (functional/count verification only, zero wall-clock speed claims).

## Result

- 564 connections have a designer path. 214 do not. The plan said that the designer connected all of them.
- 452 of the 564 paths have a narrower track, a smaller via or a smaller clearance than the rules that
  the router received. This is the largest difference between the designer and the router.
- 529 paths have copper that is off the routing grid. For 117 paths, this is the only class.
- Few paths have other geometry: 21 have a free angle and 2 have an arc.
- 11 paths go through a pour. 10 have a blind or buried via. No path has a via in a through-hole pad of
  its net, and no path uses a layer that the router cannot use.
- 7 paths have the class `none`. 3 of them have no violation: 2 on `glasgow_revC` and 1 on `interf_u`.

A class shows what the designer used. It does not show that the connection needs it. A different path
without that property can be possible.

## Counts by board

A path can have more than one class, so a row can have a sum larger than its number of paths.

| Board | Open | Path | Off grid | Free angle | Arc | Narrow track | Small via | Blind or buried via | Pour | None | Off grid only |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `interf_u` | 2 | 2 | 0 | 0 | 0 | 0 | 1 | 0 | 0 | 1 | 0 |
| `StickHub` | 4 | 4 | 4 | 0 | 2 | 0 | 0 | 0 | 0 | 0 | 2 |
| `video` | 24 | 24 | 24 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 23 |
| `esp_prog` | 1 | 1 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 1 |
| `fb_t2q_fresh` | 24 | 18 | 18 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 18 |
| `fb_t2q_human` | 21 | 18 | 18 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 18 |
| `fb_t2q_pairs` | 24 | 18 | 18 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 18 |
| `fb_t2q_pairs2` | 21 | 21 | 21 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 21 |
| `glasgow_revC` | 66 | 66 | 49 | 0 | 0 | 37 | 37 | 0 | 1 | 3 | 9 |
| `haasoscope_pro_max_test` | 208 | 16 | 10 | 4 | 0 | 16 | 14 | 10 | 0 | 0 | 0 |
| `orangecrab_ext_pll` | 187 | 187 | 181 | 3 | 0 | 148 | 157 | 0 | 9 | 3 | 5 |
| `rp2350_fpga_eensy_prePlane` | 46 | 39 | 37 | 11 | 0 | 39 | 32 | 0 | 0 | 0 | 0 |
| `ulx3s` | 136 | 136 | 134 | 2 | 0 | 135 | 103 | 0 | 0 | 0 | 1 |
| `watchy` | 14 | 14 | 14 | 0 | 0 | 12 | 5 | 0 | 1 | 0 | 1 |
| All | 778 | 564 | 529 | 21 | 2 | 387 | 349 | 10 | 11 | 7 | 117 |

The classes `via-in-pad` and `unusable-layer` have a count of 0 on each board.

## Connections without a designer path

These 214 connections have a `result` in the ledger and no class.

| Result | Connections | Boards |
|---|---:|---|
| Not joined on the designer board | 170 | Haasoscope 150, RP2350 7, `fb_t2q_fresh` 5, `fb_t2q_pairs` 5, `fb_t2q_human` 3 |
| Pads on different designer nets | 42 | Haasoscope 42 |
| Pads not on the designer board | 2 | `fb_t2q_fresh` 1, `fb_t2q_pairs` 1 |

- The only public layout of Haasoscope Pro Max is not complete. Its nets are also different from the
  nets of the corpus board. The 16 paths on this board are thus a small sample.
- No finished layout of the RP2350 board was found. The corpus board has only a part of its copper.
- The four `fb_t2q` boards use the copper of `fb_t2q_human`. It is a partial layout, and five
  parts (R1 and C6 to C9) are at different positions on the other three.

## The rules of the router and of the designer

The corpus has no project file for OrangeCrab, ULX3S, RP2350, Haasoscope and Watchy, so these boards
get default rules. Glasgow has a project file with the same values: a 200 um track, a 200 um clearance and a
600 um via with a 300 um drill. The designers used smaller copper. The table gives the paths of this ledger.

| Board | Narrowest track (um) | Smallest via (um) | Paths with a clearance violation | Median gap of these violations (um) |
|---|---:|---:|---:|---:|
| `glasgow_revC` | 150 | 400 | 50 of 66 | 191 |
| `haasoscope_pro_max_test` | 90 | 300 | 15 of 16 | 150 |
| `orangecrab_ext_pll` | 88.9 | 280 | 155 of 187 | 139 |
| `rp2350_fpga_eensy_prePlane` | 76.2 | 250 | 34 of 39 | 158 |
| `ulx3s` | 127 | 419 | 122 of 136 | 156 |
| `watchy` | 150 | 450 | 5 of 14 | 155 |

The plan has no class for clearance. The columns `margin`, `rule` and `copper` of the ledger have the
number of violations, and `violations.csv.gz` has each one.

| Check | What it uses | Paths with a violation |
|---|---|---:|
| `margin` | Pads, holes, keepouts and the board edge. Rules of the DSN and the 10 um router margin | 401 |
| `rule` | The same objects. Rules of the DSN only | 392 |
| `copper` | The other tracks and vias of the designer. Rules of the DSN only. Pours are not included | 401 |

123 paths have no `rule` or `copper` violation. 101 of them are only off the grid.

## What this means for the plan

- **Item 229.** Compare the classes for the same connection. On the six boards above, also try the
  designer's rules before you add a model feature. With the present rules, the designer's own copper is not legal.
- **Item 230.** Only 11 paths need a pour: 9 on OrangeCrab, 1 on Glasgow and 1 on Watchy. One of the nine is `GND`.
  Haasoscope gives no evidence, because its public layout is not complete.
- **Items 238 to 245.** Only 23 of 564 paths have a free angle or an arc. These counts alone do not support a free-angle
  router. Off-grid copper is common: 98 of the 117 paths that are only off the grid are on `video` and the `fb_t2q` boards.
  Item 240 must thus separate "off the grid at 45 degrees" from "free angle". Its kill criterion does not change.

## How a path gets its classes

1. KiCad's report of the routed board gives the two items of each open connection. The contacts of the routed
   copper give the two pad groups.
2. A pad of the designer's board matches if it is less than 5 um away and on the same side. The net name can be different.
3. The tool finds the shortest path of tracks and vias between the two groups. A path through a pour is used only if there is
   no other path. The length in a pour is a straight line.
4. `kr_verify_fixture BOARD.dsn replay` checks the path with the exact verifier.

| Class | Meaning |
|---|---|
| `off-grid` | The line of a track, or the centre of a via, is more than 1 um from the routing grid |
| `free-angle` | A straight track is not at a multiple of 45 degrees |
| `arc` | A curved track |
| `narrow-track` | A track is narrower than the net width, and the neck-down rule does not permit it there |
| `small-via` | The pad or the drill is more than 1 um smaller than the via of the net |
| `via-in-pad` | A via touches a through-hole pad of its net |
| `partial-via` | A blind, buried or micro via |
| `pour` | The path must go through a filled zone |
| `unusable-layer` | The DSN does not have the layer, or has it as a power layer |
| `none` | No other class applies |

Limits:

- The classes describe the search of the router. After the search, the smoothing stage can move a track off the grid.
- The router puts vias in surface pads, so this is not a class. 49 paths have such a via. The column `surface_pad_vias` has the number.
- The router makes short stubs of any angle from a pad to a near grid point. Such a stub gives no class.
- The `small-via` path on `interf_u` has a 1,397 um via. The rule is 1,400 um. This is a difference of units, not of design.
- If two designer paths have the same length, a fixed order of the copper selects one. The other path can have other classes.
  Two full replays, each with a new upgrade of the OrangeCrab board, gave the same bytes in all three result files.
- 19 `rule` rows have a gap of 0. On `esp_prog` and `watchy`, the track touches copper graphics without a net. The export
  makes a keepout of them. On three `fb_t2q` boards, the track goes through a part that is not at its position on `fb_t2q_human`.

## Files

- `ledger.csv` has one row for each of the 778 connections. `edge` is the number in KiCad's report, and `cause` is from the
  [item 127 ledger](../2026-12-19_item127-pad-access/ledger.csv).
- `counts.csv` has the counts by board.
- `violations.csv.gz` has 15,703 violations with their positions.
- `references.csv` has the source, commit and SHA-256 of each designer board. The boards are not copied here.

## Run it again

The runs are the saved default runs (the `--out` folder of `tools/bench.py`). No new router run is necessary.
The script checks that each session has the SHA-256 of the [item 94 record](../2026-12-19_item94-escape-lanes/results.json). It also checks each connection against the item 127 ledger.

```bash
cmake --build build --target kr_verify_fixture
python3 bench/sweeps/2026-12-22_item227-designer-copper/replay.py RUNS REFERENCES build/tests/kr_verify_fixture
```

`RUNS` is the folder of the saved runs. `REFERENCES` is a folder for the boards that the script downloads.
KiCad 10.0.9 must supply `kicad-cli` and the demo boards. For one board, use `tools/designer_replay.py`.