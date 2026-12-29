# Item 290. Custom clearance per search edge

**In use, screen only. Exclusive StudyPC M2 A/B timing is still required for the < 5% kill criterion!**

On 29 December 2026 the native reader refused all three highest-count boards before search.
No native route time or native search-edge count exists for those three boards.
Keep the table off by default. If rule evaluation takes less than 5% of route time on all
three in an exclusive run, remove the experiment. No speed conclusion follows from this screen.

## What the three boards contain

The census covers all 21 tracked `.kicad_dru` files at `0f631677a`, including hard regions,
examples, fixtures and the two boards under `rules/`. The parser counted 363 rules. The
21 KRT boards have no tracked companion rule files. Count each file separately.

| Board | Rules | Clearance declarations | Area or courtyard declarations among them | Static minima | Dynamic minima | Native stop |
|---|---:|---:|---:|---:|---:|---|
| ducktop2-center | 161 | 10 | 0 | 0 | 10 | Negative courtyard clearance of -1 mm |
| bmc-reference-osm | 34 | 2 | 2 | 0 | 2 | Unsupported pad U21.1 |
| data-center-rdimm-ddr4-tester | 27 | 27 | 25 | 0 | 4 | Unknown copper layer |

The existing pair resolver uses only clearance constraints with a minimum. The DDR4
board has 23 optimum-only clearance declarations. Ducktop2 uses references, item
types and pad properties. The compiler reports two errors on Ducktop2, two on
OSM and 25 on DDR4. In particular, it does not support `insideCourtyard`.
These predicates do not become static. A zero count of compiled area evaluations
does not mean that the source has no courtyard conditions. An engine with errors
is useful here only for comparing the two paths on the subset it compiled.

## Direct tests of recorded tracks

In file order, pair each named track segment with the preceding named segment on its
layer. Skip missing layers and pairs with equal net names. Use both actual segments,
net indices and layer. Call the resolver directly with the table off and on. Compare
every scalar bound, effective clearance, source, priority and conflict field.
The pairs need not be adjacent in space. These are diagnostic queries, not A* calls.

| Board | Queries per arm | Static tests off / on | Dynamic tests off / on | Compiled area tests | Off query ns | On query ns |
|---|---:|---:|---:|---:|---:|---:|
| ducktop2-center | 1,444 | 0 / 0 | 14,440 / 14,440 | 0 | 5,053,600 | 10,855,700 |
| bmc-reference-osm | 900 | 0 / 0 | 1,800 / 1,800 | 0 | 281,900 | 270,700 |
| data-center-rdimm-ddr4-tester | 1,160 | 0 / 0 | 4,640 / 4,640 | 0 | 523,700 | 507,400 |

Across the corpus, 12,840 pairs agreed. There were 855 table lookups. The Haasoscope
board accounted for 769 lookups and 12,584 static tests in the off arm. Two boards
provided no eligible recorded pairs. See [results.json](results.json) for each board.

## Routing checks

For each completed case, compare all six runs to the first run byte for byte before
hashing. Request 1, 4 and 16 threads with the table off, then repeat with it on.
The router can use fewer workers. The session name and base design name stay fixed.
The following full native runs finished. Counts refer to one thread.

| Board | Routed | Expansions in each run | Pair checks | Resolver queries | Table lookups when on |
|---|---:|---:|---:|---:|---:|
| two_layer_bus | 10/10 | 1,640,716 | 15,552,087 | 11,903,609 | 0 |
| complex_hierarchy-rules | 112/112 | 348,967 | 25,921,231 | 75,017 | 75,017 |
| pic_programmer-rules | 125/125 | 254,711 | 44,908,983 | 5,645,744 | 5,645,744 |
| hr_crossfmt_4l | 5/5 | 52,733 | 614,371 | 611,847 | 611,847 |

The other 17 native attempts include both full hard regions and limited two-net
reroutes of large and complex boards. Eleven failed preflight or session checks.
Six hit the harness time limit. The limit stopped the process and never selected a
route. The JSON gives each mode, diagnostic or time limit. There is no parity
claim for those native attempts.

A separate two-connection DSN fixture used each of the 21 boards' compiled engines.
All 126 fixture runs routed both connections. Within each deck, bytes and expansions
matched. On Ducktop2 the fixture made 883 resolver queries and 8,030 dynamic tests
at one thread with the table off. On OSM and DDR4 the existing net filter bypassed
all 275 pair checks on each board. These fixture calls cannot measure native cost.

The Catch2 synthetic routes also matched across all six settings. The static case
used 559 expansions. The position-dependent area case and mixed case each used
670. Tests checked clearance, connectivity, rule priority, swapped items, reference
and pad overrides, layer masks, net names and overlapping class memberships.

## Reproduction and limits

Build [screen.cpp](screen.cpp) as C++20 with the same flags and system libraries
as `kr_core`. Include `include`, `src`, `tests` and the generated headers. Link
`kr_core`. Pass the board path and one mode. Use the same-stem project and rule files.

- `native` routes the full board. `slice` reroutes only the first two named two-pad nets.
- `probe` uses the two-connection fixture. Its net indices appear in the JSON.
- `replay` compares the recorded track pairs above.
- `pair_checks` counts mapped policy calls before the net mask. `queries` counts
  calls that reach the pair resolver. This includes policy checks in routing and
  verification within `route_board`. It does not isolate A* expansions or count
  width, hole, via-size or disallow checks. `static_tests` and `dynamic_tests`
  count calls to the rule matcher, each of which can test both orientations.
  `area_tests` is a subset of dynamic tests. Precomputation has a separate count.
- `query_ns` sums instrumented elapsed intervals across workers. `route_ns` is
  elapsed time for one route call. Overlapping intervals, atomic counters and
  shared machine load preclude a percentage or an A/B speed claim.

StudyPC ran the screen on Windows with MSVC Release, ordinary pages and KiCad
10.0.9 installed. The default 8-demo and 21-KRT benchmark, session comparison and
KiCad DRC gate were not run. Both records and an exclusive timing block remain
necessary before enabling the table. Resolve the three native input failures and
unsupported predicates first. Leave the protected corpus files unchanged.

## Verification

MSVC Release and Clang 21 each passed 58 selected Catch2 cases with 104,914
assertions. GCC 15 compiled the changed translation units at `-O3 -Werror`.
Clang-tidy 18 passed with warnings as errors and GCC 14 standard library headers.
Clang 21 line coverage included 126 of 126 changed executable source lines and
165 of 165 changed test lines. The separate Windows coverage build of the screen
hit 131 of 136 lines. That auxiliary link reported LNK4098 for the runtime libraries.
The normal MSVC build and the Linux coverage build did not need that link.
