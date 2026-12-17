# Glasgow +3V3 on KiCad 10.0.9

[PR #263](https://github.com/lfarrand/hyperroute/pull/263) lists 5 open edges on this net.
The router lists 4 open pads.
KiCad counts a separate piece of copper as a group, even if that group contains no pads.

## Source and session

The original board and the stripped board each have 99 isolated pads on this net.
The DSN lists the same 99 pads and no wires or vias.
The [session from #263](before.json) has 308 track segments and 38 through vias.
Each via connects F.Cu through B.Cu.
KiCad imports all 346 items with the same endpoints, track widths, layers and via spans.
The groups stay the same after a save and reload.

One group contains 95 pads.
U30-C10, U30-D6, U30-F8 and U30-H6 each form a separate group on F.Cu.

The sixth group contains only the 0.1 mm In2.Cu track.
It goes from (86.2, 98.8) to (86.1, 98.8) mm in KiCad coordinates.
Its first endpoint has the same coordinates as the B.Cu bend.
No via connects these layers there.

## First difference

The [route tree](tree.txt) shows the paths near the bend before the layer-change pass.
It also shows all paths and pad contacts on this net after the pass.

Each node gives the layer index and X and Y in micrometers.
Layer 0 is F.Cu, layer 2 is In2.Cu and layer 3 is B.Cu.
The router measures positive Y upwards. KiCad measures positive Y downwards.
Path and cut indices start at zero.

The [two changes](moves.txt) came from the same wave of parallel via reduction.
Each proposed the same B.Cu path from (91.7, 98.7) to (90.1, 98.7) mm.

1. The cut at nodes 6 to 58 of path 0 left two nodes on In2.Cu as path 97.
   The via on path 47 still connected that track to the bend.
2. The cut at nodes 33 and 34 of path 47 removed that via.
   Both endpoints of the replacement now touched the same side of the cut.
   The router accepted the change because all 95 pads stayed together.
   Path 97 lost its last contact.

The router counted 94 of 98 pad connections before and after the pass.
Before the router straightened the tracks, KiCad already found 69 open edges on the board.
The 497 copper items on this net included the same 38 through vias.
The trace and KiCad agree on all six groups. One group has no pads.

## Control

I removed only that track from a copy of the session.
I imported the copy into the stripped board with the original project rules.
[KiCad](control.json) found the same pad groups and the same 38 vias.
The board had 68 open edges instead of 69, with no new DRC violations.

The ledger kept the 4 open pads on +3V3.
It counted 49 boxed-in, 17 fine-pitch and 2 no-blocker edges on the board.
The control does not give credit for a new pad connection.

## Regression tests

The small four-layer board has two paths that meet on In2.Cu.
One path extends one cell past the junction.
In the second case a third path starts on B.Cu at the bend, as on Glasgow.
Its two vias can go without a change to the In2.Cu branch.

The test adds a temporary contact to each output wire on a copy of the board.
This lets `copper_connected()` check tracks that have no pads.
Both cases failed that check on `8f44be78` with 1 and 4 threads.
Both passed on `b9e758e0` with the same test code.

I ran `[glasgow],[parallel_via_reduce]` with LLVM coverage on `src/router_cleanup.cpp`.
All 9 tests passed. They executed each new line that had a counter.
Of 6 checks, 2 found no valid split and 2 found endpoints on the same side.
The other 2 accepted an independent change.

The other fixture checks three sessions with the same B.Cu bend and In2.Cu endpoint.
Only the through via connects the two pads.
The missing via and the blind via from F.Cu to In2.Cu each leave one open edge.
KiCad and `copper_connected()` agreed on all three cases.

## Reproduction

I used Lee's PC, Windows, Clang 24.0.0, Release, ordinary pages and KiCad 10.0.9.
I checked `kicad-cli version` and `pcbnew.GetBuildVersion()`. Both reported 10.0.9.
The PC was in use. These checks give no speed result.

1. Use a separate copy of `8f44be78` for the diagnostic build.
2. Apply [probe.diff](probe.diff) with `git apply --unidiff-zero`.
3. Build the router.
4. Run the command below in an empty directory with the DSN from the Glasgow benchmark.
5. Compare the session hash with [before.json](before.json).

```text
hyperroute --input glasgow_revC.dsn --output glasgow_revC.ses --report glasgow_revC.route.json --edge-clearance-um 500.0 --min-clearance-um 0.0 --hole-clearance-um 250.0 --hole-to-hole-um 250.0 --explain-unrouted
```

The diagnostic build wrote the same session as #263 and reported 240,400,536 expansions.
The probe also writes the session before track adjustment to `tree.ses`.
Only the diagnostic build uses this patch.

Use KiCad 10.0.9 Python for the next command.
Use the benchmark directory with the stripped board, DSN, SES and routed board.
Include the route report, gap report and both DRC reports.
The optional second argument checks the pad groups against the tree after via reduction.

```text
python trace.py BENCHMARK_DIRECTORY tree.txt
```
