# Item 212 on the M5 Max, 29 December 2026

**Mac in use — correctness & Class-A parity only, no speed claim**

[Results](results.json) cover synthetic fixtures on Apple M5 Max, macOS 27.3
(26C62), arm64, Apple Clang 21.0.0. The source revision is
`f67a151f7c90e38b3f88d68f7fad920a4002582f` on top of `2aabd609`.

## What matched

Each fixture ran four times against the same CPU result. Every final cell
matched on every pass. The 642,392 Metal outputs include intermediate rings.
The final arrays contained 622,440 values across the four passes.

| Fixture | Metal outputs across four passes | Final values compared | Differences |
|---|---:|---:|---:|
| Static copper and strict clearance | 243,540 | 243,540 | 0 |
| Large offsets and wide cross products | 6,256 | 6,256 | 0 |
| Zone masks | 34,916 | 14,964 | 0 |
| Island IDs | 85,224 | 85,224 | 0 |
| Squared Euclidean distances | 272,456 | 272,456 | 0 |

The zone test uses three final grids per pass. Two have an outer ring and
two voids each, one has an inclusive rectangle. Seven ring or rectangle
dispatches therefore produce three masks. The strict stamp tests include
capsules, pads, a rounded rectangle represented by its inset and disk radius,
arc chords, a sliver, grid-line tangencies and copper at an edge. The host
compares the exact integer predicates with the router's geometry functions.
Metal compares squared products by their high and low words.

Island unions on the GPU always link a larger root to a smaller one. A host
scan in row order assigns compact IDs. The reference is the existing
`flood_fill_zone_raster`. IDs, component sizes, surviving count and first
largest island all matched on empty, solid, checkerboard, concave, irregular
and spiral masks. The distance reference checks every seed. The GPU scans
rows in both directions and minimizes over rows in each column. The empty
table retains infinity and the long row reaches 65,537 squared.

## Routed fixture

A separate two-layer fixture has two nets, a plane, two board cutouts and a
wire keepout. It exercises the original centred grid and a second concave
zone outline. Metal produced 52,989 strict distance tests (including cutouts),
21,736 outline cells and 21,736 island IDs. Another 2,116 cells used the CPU.
These counts are separate from the four-pass table. The route with the audit
enabled had the same session bytes as the default, passed the CPU verifier
and connected the signal. The separate golden tests kept their stored hashes.

`RouterOptions::raster_audit` defaults to null. The opt-in path checks
against the CPU before accepting a cell. Board-edge clipping, gap and wide
bands, thermal carving and ownership stay on the CPU. The squared distance
table is a separate experiment. The kernel uses exact power-of-two scaling
up to 65,536 and local coordinates of magnitude below 2^30. Unsupported
geometry (including nonrepresentable margins) uses the original CPU geometry.
Each shared table owns whole 16 KiB pages borrowed by Metal until completion.

## Reproduce

Run on an Apple GPU with KiCad CLI 10.0.9 on PATH. Use separate Release
builds. The environment checks require the intended backend for every direct
fixture. The combined filter includes the seven new cases only once.

```sh
kicad-cli version
filter='[exact_raster],[golden],[grid],[paged_grid],[zone],[zone_cutouts],[zone_fill_check],[zone_polygon_editor],[zone_refill_preview],[zone_signature],[power_planes]'
for mode in ON OFF; do
  b="../item212-$mode"
  cmake -S . -B "$b" -DCMAKE_BUILD_TYPE=Release -DKR_ENABLE_METAL="$mode" \
    -DKR_WERROR=ON -DCMAKE_COMPILE_WARNING_AS_ERROR=ON
  cmake --build "$b" -j 7
  if [ "$mode" = ON ]; then
    KR_TEST_ZONE_REFILL=1 KR_REQUIRE_METAL_RASTER=1 "$b/tests/kr_tests" "$filter"
  else
    KR_TEST_ZONE_REFILL=1 KR_REQUIRE_CPU_RASTER=1 "$b/tests/kr_tests" "$filter"
  fi
done
```

Both builds passed 105 cases, including the live KiCad refill and DRC check.
GCC 16.2 on macOS accepted the changed C++ units with warnings as errors.
Clang source coverage at -O1 on the seven cases covered 205/205 changed
executable C++ lines in the Metal build. The portable run also hit all three
CPU-only stubs. Objective-C++ covered 60/63 lines. The unexecuted lines
report shader compilation failure. These figures exclude shader text.

This is a synthetic correctness check. Corpus-wide parity, native Linux and
Windows builds, other device backends and the plan's phase-time gate remain
open. The machine was shared throughout.
