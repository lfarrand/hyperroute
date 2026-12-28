# Item 370. Route from the board file

28 December 2026. **PC in use.** Functional checks on `ub-1` with KiCad CLI
10.0.9 and pcbnew 10.0.9-10.0.9~ubuntu26.04.1. No speed claim.

**The count gate is open.** KiCad found zero new DRC violations on all
29 boards in both jobs. The native verifier found no violations.
Sixteen boards gave the same routed count. Eight gained connections
and five lost connections. A gain on one board cannot offset a loss
on another.

| Suite | DSN | Native | Change |
|---|---:|---:|---:|
| 8 KiCad demos | 2,805 / 2,835 | 2,800 / 2,835 | −5 |
| 21 KRT boards | 3,924 / 4,688 | 4,015 / 4,688 | +91 |
| Both suites | 6,729 / 7,523 | 6,815 / 7,523 | +86 |

The losses were on `video` (6), `glasgow_revC` (3),
`kit-dev-coldfire-xilinx_5213` (1), `fb_t2q_human` (1) and `tigard` (1).
The router itself counted 6,926 of 7,635 connections on native input and
6,841 of 7,635 on DSN input.

[comparison.csv](comparison.csv) gives the two counts for every board.
The first pair uses KiCad connectivity after import. The second pair
(`*_router_*`) counts the router's own connections. KiCad already sees some
terminals joined by the copper in the footprints. The two counts can differ
even on the same board. The DRC columns count new violation signatures
relative to the corresponding stripped board. An open connection is in the
connection count, separate from the DRC count.

## What ran

The DSN job used the pre-assembly build at `fe4ce790f` (GCC 15). Native
runs used GCC 13 and the same base. The model changed during the first
pass. The comparison of input models used the final code at `fb4a1758b`.
Both used 12 threads and ordinary pages. The jobs ran in series on a shared
machine. The times have no use for a speed comparison.

* The benchmark stripped tracks and pours and added temporary polygons for
  graphics. Both inputs came from the same KiCad 10.0.9 preparation process.
  The two sets of stripped files matched after removal of UUID
  differences and sorting of temporary graphic zones. The companion
  project and rule files matched byte for byte where present.
* A standalone driver called `load_native_board_for_routing` on the board
  and read the companion files when present. It passed `model.options()`
  to `route_board` and `verify_routes`. It wrote both a session and a native
  board. It did not open a DSN. The command-line dispatch for a job with only
  `--pcb-in` belongs to merge assembly and was outside this check.
* The native scores use the board from `write_routed_kicad_pcb`. The DSN
  scores use the imported session. Both use the same KiCad checks, with
  temporary zones removed. KiCad also imported the 29 native sessions.
  Their routed counts matched the native board counts and no import added
  a violation. The corrected `flat_hierarchy` session came from the same
  model built with MSVC on Windows. KiCad on `ub-1` checked that session
  and its board (127 of 127 on both). The CSV uses the Linux native board
  run for all 29 boards.
* The first pass found a clearance error on a copper graphic on U2 of
  `esp_prog`. Temporary graphic zones now require copper clearance.
  KiCad also skipped session tracks on layers with user names. The model
  now uses those names in sessions. The zero-clearance project on
  `pic_programmer` still needs obstacles for its seven round mounting holes.
  The affected boards ran again after the fixes. The final pass
  on `rp2350_fpga_eensy_prePlane` used the footprint rules and gave
  189 of 227. The table uses the last run of each board.
* A separate load check used all 29 original boards with the existing
  copper. That check established that the reader accepts them. It did not
  route them. The tests check retained tracks, arcs, vias, locks, cutouts,
  planes, custom pads and clearance at an unplated slot.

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
  The native model uses bars and circles for rounded rectangles. DSN uses
  chords. The router has some tests for a single copper shape on a pad.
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
* `dsn_masks` counts obstacles with mask rules. The DSN exporter can
  include the owner net, a mask gap and permission for one net to use
  an opening. The temporary polygons in a saved board do not carry
  these attributes. The native path treats them as closed obstacles.
  On a bare board, the reader uses a conservative box for plain KiCad
  stroke text on copper and emits a warning.

## Check of the rounded pads

A separate diagnostic on Windows (MSVC, PC in use) changed just the pad
copper of the native model. It copied a DSN pad's shapes when the reference,
pin and position matched and the native pad had the rounded rectangle's
bars and disks. It used no DSN data in the native counts above.

| Board | Native | With DSN pad shapes | Pads changed | DSN job |
|---|---:|---:|---:|---:|
| kit-dev-coldfire-xilinx_5213 | 533 / 534 | 534 / 534 | 535 | 534 / 534 |
| fb_t2q_fresh | 118 / 139 | 115 / 139 | 36 | 115 / 139 |

The internal verifier reported zero issues in all four diagnostic runs.
The two native sessions matched the Linux sessions byte for byte.
This isolates a cause on these two boards. It does not assign a cause to
each of the other eleven routed-count differences. The model keeps the
native copper. A follow-up needs to distinguish a pad on one layer from
a pad with one shape in the router, then check all boards again. Until
the counts agree, keep Item 370 open.

## DSN checks

The golden tests passed. `ci_regression.py` and `determinism.py` passed
on the five small demos and three rule variants. The five demo sessions
matched the pre-assembly sessions byte for byte. The reference job on
all eight demos also passed the full regression baselines. There was no
second DSN run of all 29 boards to compare session bytes.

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
g++-13 -std=c++20 -O3 -Werror -ffp-contract=off -Iinclude "$S/compare.cpp" \
  "$BUILD/libkr_core.a" -lpthread -o "$WORK/compare"
python3 "$S/compare.py" "$WORK/compare" "$WORK"
```

The repeat script writes the CSV before it exits with an error on a count
difference or a new violation. It uses the stripped board from each DSN
job, so only one preparation pass is necessary.
