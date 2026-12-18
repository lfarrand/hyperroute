# Item 105. Copperhead microboards

## Source

The [test corpus](../../corpus/copperhead/) contains 18 synthetic boards from
[Copperhead](https://github.com/copperheadhq/copperhead/tree/313cc2a6a6d76b498f5a2d6fcef3828b75375aca/test/fixtures/microboards).
Chouhan Industries supplies the files under the [Apache 2.0 license](../../corpus/copperhead/LICENSE).
See the [copyright notice](../../corpus/copperhead/NOTICE).
The footprints retain the [KiCad library exception](https://www.kicad.org/libraries/license/) to CC BY-SA 4.0.

The [manifest](../../corpus/copperhead/PROVENANCE.json) gives the commit and the SHA-256 digest of each of the 83 source files.
All 83 Git objects match the source commit.
The 18 project settings files (`.kicad_prl`) are part of that commit.

These boards have no effect on the eight demo results or the 21 KRT results.
The tests use a separate temporary directory for each board.
They copy only the board and its project into this directory.

## Repeat the checks

Build `hyperroute` and `kr_tests`.
Use Python with the KiCad 10.0.9 module.
Put the directory for `kicad-cli` 10.0.9 on `PATH`.
Run this command from the repository root.

```sh
KR_REQUIRE_LIVE=1 KR_TESTS="$PWD/build/tests/kr_tests" KR_ROUTER="$PWD/build/hyperroute" \
  python3 tests/python/test_copperhead.py -v
```

CTest runs `python_copperhead`. The `kicad-roundtrip` job requires the live checks.
The [Python test](../../../tests/python/test_copperhead.py) reads the upstream expectations.
The [C++ test](../../../tests/test_copperhead.cpp) has no access to the expected results.
It supplies the original copper to `verify_routes`.
It checks the pad groups from `extract_connectivity_partition` against `copper_connected`.

## Results on 17 December 2026

The PC was in use. These checks give no speed result.
The PC ran Windows 11 on an AMD Ryzen 9 9950X3D2.
The Release build used MinGW GCC 16.2 and ordinary pages.
The tests held the shared route lock until the last child process stopped.
Both `kicad-cli` and `pcbnew` reported 10.0.9.

The [input reports](input-checks.tsv) and the three sessions come from commit `3085c38d` on base `2b7a1377`.
Each `net` row gives the net name, missing pad connections, track segments and vias.
The `board` rows give the copper layers, track segments and vias.
The test compares the names and number of faults on each board.
The [input controls](input-controls.txt) show that the test rejected 114 incorrect reports at `ca60f180`.

| Board | HyperRoute result |
|---|---|
| `short` | The VCC track touches the GND pad. The clearance is 0 µm. |
| `open` | The SIG1 track stops before R1. The GND net has no track. |
| `clearance` | The SIG1 and SIG2 tracks have a gap of 50 µm. The 200 µm project limit and 1 µm margin give 201 µm. |
| `outside-board` | The placement check found R1 outside the board. |
| `overlap` | The placement check found one courtyard overlap between U1 and C1. |
| `via-span` | The two XI vias pass the native check. The through-via-only profile rejects both. |

The two XI vias connect In1.Cu to In2.Cu. They cannot connect the two front pads.
The native audit counts 14 missing pad connections. The upstream DRC count includes a separate copper island and gives 15.
Through vias on a test copy connect the front pads and pass the profile check.

The repair tests change one endpoint or one part on each of five other copies.
They remove the short, clearance fault, open, overlap or outline fault.
The SIG1 repair leaves GND without a track.

### KiCad round trips

HyperRoute used the project rules and the default router options.
KiCad imported each session. The DRC reports include errors only, as in the regression gate.

| Board | Connections | New errors | Session | KiCad DRC before and after |
|---|---:|---:|---|---|
| `completion` | 14/14 | 0 | [SES](completion/board.ses) | [Before](completion/board.unrouted.drc.json) and [after](completion/board.routed.drc.json) |
| `four-layer` | 14/14 | 0 | [SES](four-layer/board.ses) | [Before](four-layer/board.unrouted.drc.json) and [after](four-layer/board.routed.drc.json) |
| `six-layer` | 21/21 | 0 | [SES](six-layer/board.ses) | [Before](six-layer/board.unrouted.drc.json) and [after](six-layer/board.routed.drc.json) |

The first replay used the placement adapter. Its `KiCadPad::copper_shape_world` replaces each rounded rectangle with its outer rectangle.
This gave four extra clearance faults on [four-layer](four-layer/native-replay.tsv) and two on [six-layer](six-layer/native-replay.tsv).
The [two-layer replay](completion/native-replay.tsv) gave none.

The router uses the pad shapes from the DSN. The test now uses the same shapes for the session check.
The placement adapter still uses the outer rectangles.

The [independent calculations](corners.txt) cover 3,052 comparisons with rounded pads.
The smallest DSN gap of the six reports was 211.1772 µm between S10 and C1 pad 2.
The outer rectangle gave 122.3872 µm. The rounded corner gave 215.5853 µm. The limit was 210 µm.

The test checks all 101 copper pads against the DSN by reference, number, position, net and copper layer.
The four paste apertures on U2 have no copper.
The same verifier checks all tracks and vias from the imported board against the DSN pads.

| Replay | Tracks | Vias | Nets with all pads connected | Clearance faults |
|---|---:|---:|---:|---:|
| [completion](completion/dsn-replay.tsv) | 52 | 1 | 6/6 | 0 |
| [four-layer](four-layer/dsn-replay.tsv) | 44 | 1 | 6/6 | 0 |
| [six-layer](six-layer/dsn-replay.tsv) | 117 | 14 | 19/19 | 0 |

### Fixture rules

The Python test reads specific fields from the eight frozen `intent.yaml` files.
It supplies one constraint at a time to the HyperRoute checks.
The [native reports](rules.tsv) start with the board name and the constraint.
The constraint uses millimeters. The results use micrometers.
The [independent measurements](intent-distances.txt) use the saved boards and the rules in
[Copperhead](https://github.com/copperheadhq/copperhead/blob/313cc2a6a6d76b498f5a2d6fcef3828b75375aca/src/pcb/verify/checkers/intent.ts).

- On `power-width`, the rule against neckdowns found both 0.25 mm VIN tracks.
  Both passed at the 0.8 mm minimum.

- On `keepout`, a 128-sided polygon represents the H1 ring.
  Its radius is 1.6 mm for the drill plus 3.5 mm.
  Only R2 enters the ring at 4.951495 mm. R2 passed after a move.

- On `fixed-connector`, a hard fence includes the J1 courtyard width and the default west gap of 3 mm.
  J1 failed at 14.23 mm and passed at 3 mm. This checks only the given orientation.

- On `separation`, all four pairs across the two groups failed the 10 mm limit.
  All passed after a 10 mm move of the digital group.

- On `decoupling-far`, the VCC audit found C1 at 24.9782 mm from U1 pin 8.
  The limit is 2 mm. The copy with C1 at 1.95 mm passed.

- On `decoupling-qfn`, C1 failed at 16.8772 mm on VDD.
  C2 passed at 2.1799 mm on VDDA. The limits are 1.5 mm and 2.5 mm.

- On `ldo-caps`, both U1 pads with number 2 failed the 3 mm limit for C2 on VOUT.
  The distances were 15.3005 mm and 21.2401 mm. C1 also failed on VIN.

### Differences that keep item 105 open

- The hard separation check uses courtyard boxes. Copperhead reports only the nearest pair.
  U1 and U2 are 1.1 mm apart. The text in `expected.json` says 3 mm.

- The capacitor audit uses supply pad centers. Copperhead uses the smallest copper gap across both capacitor pads.
  On the LDO board, C1 pad 1 and U1 pad 3 are 3.725 mm apart at their centers.
  C1 ground pad 2 has a gap of 0.725 mm to U1 pad 3. This explains the extra VIN result.

- The [crystal test](crystal.txt) measures each component from U1 with `compute_domain_separation`.
  The test applies the 8 mm limit from `intent.yaml`. The text in `expected.json` says 4 mm.
  Only C2 exceeds 8 mm at 12.53 mm. The two controls put C2 at 8 mm and 8.001 mm.
  HyperRoute has no group spread diagnostic.

- The [congestion comparison](capacity.txt) uses two boards with the same placement and 847.185 mm of half-perimeter wire length.
  The HyperRoute proxy gives 1.437 for both boards.
  A separate calculation uses the [Copperhead metric](https://github.com/copperheadhq/copperhead/blob/313cc2a6a6d76b498f5a2d6fcef3828b75375aca/src/pcb/verify/metrics.ts).

  With 2 mm cells and 0.45 mm pitch, the capacity is 8 on two layers and 24 on six layers.
  Peak demand is 18. The two boards have 110 and 0 cells above capacity.
  HyperRoute has no equivalent congestion diagnostic for J2.

### Qualification

Commit `e26aa77b` passed the first five tests with the DSN pad shapes.
Commit `ca60f180` passed 11 tests and supplied the nine rule reports and the three DSN replays.
The [final check](recheck.txt) at `e570087a` ran all 12 tests with no skips.
The reports matched the earlier run. All source hashes stayed the same.

Four additional copies changed the position, number, layer or net of Y1 pad 1.
The test rejected each copy at the applicable check.
