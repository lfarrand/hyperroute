# Item 390. Distance from tracks and vias to a KiCad rule area

KiCad 10.0.9 reports copper that overlaps a rule area for that object. It allows
tangency. HyperRoute keeps the 10 µm static safety margin from the copper edge
and uses the actual via diameter. A separate DSN keepout still requires the net
clearance as well. A full DSN keepout keeps its drill clearance too.

## Synthetic boards

The track is 0.15 mm wide. The through via has a 0.60 mm diameter and a
0.30 mm drill. Each row below was checked with tracks forbidden, vias forbidden
and both forbidden. The live test in `tests/python/test_pair_pour_refill.py`
checks the severity, type and coordinates of each KiCad violation. The 26
isolated objects give 13 dangling track and 13 dangling via warnings, with 25
opens per board. The first fixture omitted the project and got 13 extra
`track_width` errors on each board. Setting the same 0.15 mm minimum width
as the reproduction removed those errors.

| Copper edge gap (µm) | KiCad for a prohibited object | KiCad for an allowed object |
| --- | --- | --- |
| −50, −10, −6, −5, −4, −1 | items_not_allowed at all six positions | No errors |
| 0, 1, 5, 9, 10, 11, 149 | No errors | No errors |

The C++ tests in `tests/test_routing_plan.cpp` check 1 µm below and exactly
at the configured margin (10 and 25 µm), including the span-aware verifier,
an ordinary route through a narrow channel and a via in a slot. They also
check unmatched and duplicate DSN polygons, windows and an independent DSN wall.

On a 30 × 12 mm board a pair of 0.15 mm tracks with a 0.15 mm gap passes
between two rule areas. The entries show whether the pair stage kept the pair.
Each half-width is measured from the channel centre to the nearest wall.

| Half-width (mm) | Joint before | Lead and follow before | Joint after | Lead and follow after |
| ---: | --- | --- | --- | --- |
| 0.30 | No | No | Yes | Yes |
| 0.34 | No | No | Yes | Yes |
| 0.38 | No | No | Yes | Yes |
| 0.40 | No | No | Yes | Yes |
| 0.45 | Yes | No | Yes | Yes |

The original reproduction uses the HyperRoute no-SWIG export and a pair-only
plan. KiCad reports zero errors in all 20 outputs. The four unrequested nets
L1 to L4 stay open (exit 2). Rejected pairs add two more opens. The live
regression exports the two-net version with KiCad. All ten candidate routes
finish with zero errors and zero open connections.

## Default sessions

[results.json](results.json) records each input, project rule flags, session
SHA-256, connection counts, via counts, expansions, KiCad errors and opens.
The host was in use. These are functional comparisons only.

The base is `0b88c95d` and the candidate is `7e416a59`. Both use Clang 18.1.3
in Release mode on Ubuntu 24.04 under WSL. KiCad CLI and pcbnew are 10.0.9.
For the eight demos and 21 KRT boards, use `tools/kicad_roundtrip.py` to
prepare each stripped board and DSN with pcbnew. Run each router with the
same DSN basename, `--output x.ses --report x.json --threads 4`, ordinary
pages and the board's `project_rules()` flags. Run one router at a time.

Twenty base sessions came from `c1cbf41b`, with identical routing sources,
build settings and rules. The prepared DSN bytes matched after the first
line containing the export path. The other nine base sessions were regenerated.
Compare entire sessions byte for byte, including their headers. Import each
session into the same stripped board with its project rules. Run
`kicad-cli pcb drc --format json --severity-all` on the stripped board and
both imports. Compare violation types and item identities with multiplicity
by severity, and count unconnected items separately. Count new errors against
the stripped board.

All 29 session files matched byte for byte. Routed counts, via counts,
expansions and open counts matched. There were zero new KiCad errors on
every board. Existing errors and open connections are in the per-board data.

On `video`, two `track_not_centered_on_via` warnings referenced different
UUIDs after import. To check the physical items, compare every imported
segment, arc and via as an unordered collection with multiplicity, omitting
only its UUID. Compare the rest of the board text exactly. Replace each
reported copper UUID with its full item geometry, layer and net, retaining
other UUIDs. All 29 boards matched for both the copper and the complete set
of errors and warnings by this check. KiCad chose different endpoints for
six opens on `orangecrab_ext_pll`, one on `ulx3s` and three on `video`.
The affected nets and their counts matched in all three cases.
