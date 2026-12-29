# Item 370. Route from the board file

28 December 2026. **PC in use.** Functional checks on `ub-1` with KiCad CLI
10.0.9 and pcbnew 10.0.9-10.0.9~ubuntu26.04.1. No speed claim.

**All 29 boards met the count and DRC requirements.** Native routing
matched DSN on 19 boards and gained connections on ten. No board lost
a connection against DSN. KiCad found zero new DRC violations in each
of the three outputs on each board. The native verifier found no issues.

| Suite | DSN | Native | Change |
|---|---:|---:|---:|
| 8 KiCad demos | 2,805 / 2,835 | 2,808 / 2,835 | +3 |
| 21 KRT boards | 3,924 / 4,688 | 3,958 / 4,688 | +34 |
| Both suites | 6,729 / 7,523 | 6,766 / 7,523 | +37 |

The router counted 6,878 of 7,635 on native input and 6,841 of 7,635
on DSN input. The direct board and imported native session gave the same
KiCad count on every board.

**Trade-off against the previous native model.** The previous run gave
6,815 of 7,523. The new model lost 57 on `haasoscope_pro_max_test`
(394 to 337), nine on `ulx3s` (703 to 694), three on
`rp2350_fpga_eensy_prePlane` (189 to 186) and one on `StickHub`
(224 to 223). Each still beat DSN. The new land geometry changes
the terminal choices and can change the routes of other nets. The
comparison does not isolate each lost connection.

[comparison.csv](comparison.csv) gives the two counts for every board.
The first pair uses KiCad connectivity after import. The second pair
(`*_router_*`) counts the router's own connections. KiCad already sees some
terminals joined by the copper in the footprints. The two counts can differ
even on the same board. The DRC columns count new violation signatures
relative to the corresponding stripped board. An open connection is in the
connection count, separate from the DRC count.

## What ran

The base was Merge Train 25 at `0762b4f8baace06386a788b1ba954ac56566fe19`.
The DSN job used GCC 13.4.0. The native job used GCC 15.2.0 with the
reader in this commit. Both builds used `-O3 -Werror -ffp-contract=off`.
Each job used 12 threads and ordinary pages. The jobs ran in series on
a shared machine.

* The benchmark stripped tracks and pours. It added temporary polygons for
  graphics. Both jobs used the same prepared boards and companion files.
* The native driver called `load_native_board_for_routing` with only the
  PCB path. It passed `model.options()` to `route_board` and `verify_routes`.
  It wrote a session and a native board. It opened no DSN. Only a separate
  process read both models for comparison. This tests the library path.
  The command-line dispatch belongs to merge assembly.
* KiCad checked the imported DSN session, the native board and the imported
  native session against the stripped board. The round-trip tool removed
  temporary zones before the checks. The `ses_*` columns give the results
  for the imported native session.

## What changed on the five boards

| Board | DSN | Previous native | New native |
|---|---:|---:|---:|
| `video` | 1,434 / 1,458 | 1,428 / 1,458 | 1,436 / 1,458 |
| `glasgow_revC` | 739 / 811 | 736 / 811 | 742 / 811 |
| `kit-dev-coldfire-xilinx_5213` | 534 / 534 | 533 / 534 | 534 / 534 |
| `fb_t2q_human` | 118 / 139 | 117 / 139 | 118 / 139 |
| `tigard` | 290 / 290 | 289 / 290 | 290 / 290 |

**Rounded pads.** The previous model used two bars and four disks for
one land. The grid requires a single shape for some surface-mount pad
terminals and escape sites. The new model uses a single outside contour
per land. At the maximum corner ratio it uses a circle or a capsule.
The contour uses KiCad's full-circle segment count with a nominal
1 µm error. The first and last chords meet the straight sides. The pad
retains its specified width, height, offset and rotation.

**Tigard.** An isolated check on Windows replaced only the rounded pads
of the resistor networks with the DSN shapes. The count rose from 310 to
311 of 311 in the router. Replacing only the Y coordinates of the resistor pad
side endpoints also recovered that connection. For example, on a 500 × 300 µm
land of RN2, KiCad exported one horizontal side from (−182.384, 149.999)
to (182.385, 150) µm relative to the pad centre. The native model keeps
the full 150 µm half-height at both ends. With finer corner chords it
closed the last connection without copying the 1 nm slope.

**Glasgow.** U1 has eight mask lines, 25 rings and four filled polygons.
The temporary zones do not store the exposed net. All 37 openings expose
GND alone. A diagnostic that changed only the temporary zones to the DSN
mask obstacles raised the router count from 802 to 807 of 879. The new
reader gets each owner and gap from the native rule engine. It matches
the layer and outline and uses each opening once. The match accounts
for reversed polygons and the bridge across a ring. The original zone
polygon stays in the model. A zone stays closed if there is no sole
owner, if the outline does not match or if vias on the face are untented.
The two actual rule areas are separate.

On these five boards, the via diameters, drills and spans agreed. Pad
order within each net agreed. DSN groups pads by image, which can change
their order across the whole board. Some equal-axis ovals are circles
in one model and zero-length capsules in the other. The geometry is the
same. Only `fb_t2q_human` had different net indices among the five.
Glasgow had 16 small differences in pin coordinates. The four Tigard
custom pads kept their native primitives. Changing those pads alone
did not recover the lost connection.

## How to read the model differences

The comparison reads the actual reference DSN after each routing job.
It checks layer names and order, net count, via type count, default width
and clearance, and the counts of boundaries, cutouts, planes, retained
wires and retained vias. All stripped boards have one outer boundary, no
planes and no retained tracks or vias.

* `net_rule_diffs` counts nets with a different width, clearance, via
  diameter or drill. `net_pad_count_diffs` counts nets with different
  numbers of physical pads. Both columns are zero on all 29 boards.
* `net_index_diffs` counts nets at different indices. DSN export can
  keep the numeric net order of the original board. KiCad 10 can save
  just the names on the pads. The native reader then gets the names in
  file order. For example, the original Haasoscope file starts with
  net 1 on IC1E pad D1. The stripped file starts with GND. All 526
  indices differ. A net index can break a tie during routing.
* `offset_pins` and `rounded_pins` compare a DSN pin with the nearest
  native pad on its net. Each difference of at least 1 µm coincides with
  an offset drill. DSN uses the drill origin and the native model uses the
  copper centre. The smaller differences above 0.00001 µm come from
  coordinate rounding during export and placement.
* `roundrect` and `custom` count source pad records, including apertures.
  Native custom pads keep the anchor and primitives. DSN can add a polygon
  to the pad clearance records (`dsn_custom_outlines`). The native reader
  needs no such record to keep a concave outline.
* `npth` counts unplated holes. A round hole can produce one keepout
  per layer in DSN and one clearance record across the stack in the native
  model. The extra DSN pad on `StickHub` is the netless 4 × 1.5 mm slot
  on H1. Native routing keeps it as a slot with board-edge clearance.
  The outer arcs on this board also give different chord counts
  (`*_edge_points`). On `watchy`, DSN also keeps the two
  cutouts in the keepout list. On `rp2350_fpga_eensy_prePlane`, one
  via restriction is in the footprint. Native routing compiles it
  into the rule engine. DSN includes it in the image keepouts.
* `dsn_masks` and `native_masks` count obstacles with mask rules. The
  remaining temporary zones keep full copper clearance. This includes
  copper graphics such as the one on U2 of `esp_prog`. For a bare board,
  the reader uses a conservative box for plain KiCad stroke text on
  copper and emits a warning.

## DSN checks

The golden sessions and the full demo regression gate passed. The
GCC 13 CLI binaries before and after the change matched byte for byte
(SHA-256 `3c0f4cf2763b843fd7bf36e0a3cc9f7218426d157728f376e4cb2126cd787950`).
All 29 DSN sessions matched the previous pre-assembly run at `fe4ce790f`
byte for byte. The five small demos and three rule variants also passed
`ci_regression.py` and `determinism.py`.

The GCC 13 build passed all 43 tests selected by
`[native_board],[board_input],[golden]`. The focused GCC 15 and
Clang 21 builds passed all 42 tests in the three test files. Clang
covered 116 of 118 changed executable lines in the native reader
(98.3%). Clang-tidy 18.1.8 reported no project warnings. MSVC built
the core, the native test object and the comparison driver with
`/W4 /WX`.

## Repeat the check

Build the base CLI and the native library in separate build directories.
Set `BASE` to the base executable, `BUILD` to the native build directory
and `WORK` to a fresh output directory. Use Python with pcbnew. Run from
the repository root on Linux.

```sh
S=bench/sweeps/2026-12-28_item370-native-board-model
export KR_NO_SWIG=0 PYTHONPATH=tools
mkdir -p "$WORK"
python3 tools/bench.py --router "$BASE" --demos --out "$WORK/demos" \
  --json "$WORK/demos.json" --timeout 7200 -- --threads 12
python3 tools/bench.py --router "$BASE" --boards bench/corpus/krt --out "$WORK/krt" \
  --json "$WORK/krt.json" --timeout 7200 -- --threads 12
g++-15 -std=c++20 -O3 -Werror -ffp-contract=off -Iinclude "$S/compare.cpp" \
  "$BUILD/libkr_core.a" -lpthread -o "$WORK/compare"
python3 "$S/compare.py" "$WORK/compare" "$WORK"
```

The script writes the CSV before it checks the results. It fails on
any lost connection in either count, a changed total, a difference
between the native board and its imported session, a verifier issue
or a new DRC violation. A gain on another board cannot offset a loss.
