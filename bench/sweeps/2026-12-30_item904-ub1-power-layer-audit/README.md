# Item 904 automatic power-layer audit

On ub-1, base `2829a362f608ff4308aba81e9cd347aa33ee9af8` routed DATA
on In1.Cu in **8 of 24 runs**. All eight were the through-hole obstacle
case. Each produced one straight signal segment on a layer declared
`power`. The base verifier reported no violations. KiCad DRC also accepted
the unguarded four-layer wide-batch export. A clearance pass alone does
not establish that the designer's layer choice was respected.

## Reproduction

Use the native board reader, `model.options()`, `route_board`,
`verify_routes` and `write_routed_kicad_pcb` with the Y-axis conversion
enabled. The Catch2 fixture in `tests/test_phase_cx_p0_power_guard.cpp`
contains the obstacle geometry. To repeat the baseline omit `filtered`.
For the open control omit the rule areas. The on-disk probes used the
header of `tests/fixtures/native-layers.kicad_pcb`, named nets, separate
J1 and J2 footprints and canonical layer names. The unit test also
exercises an In1.Cu display alias and shuffled layer records.

- Board bounds were (0, 0) to (30, 20) mm. Both stacks had signal F.Cu
  and B.Cu, power In1.Cu and In2.Cu. The six-layer board added signal
  In3.Cu and In4.Cu. There were no planned planes or layer grants.
- DATA joined (5, 10) to (25, 10) mm. Through-hole pads were 1.5 mm
  circles with 0.8 mm drills. The via control used 1.5 mm square pads
  on opposite faces.
- Each obstacle blocked tracks and vias from (14, 0) to (16, 16) mm
  on every signal layer. A legal detour remained above y = 16 mm.
- Each geometry ran on both stacks with two threads. Cross wide-batch
  off/on with the group of escape planner, parallel endgame and conflict
  repair all off/on. Run the same matrix again with guard-filtered
  options, no rail assignments and no grants.

| Input | Runs per revision | Base export per run | Guarded export per run |
| --- | ---: | --- | --- |
| Through-hole, obstacle | 8 | 1 In1.Cu segment | 3 F.Cu segments |
| Through-hole, open | 8 | 1 F.Cu segment | byte-identical |
| Opposite faces, obstacle | 8 | 2 F.Cu and 1 B.Cu segments, 1 through-via | byte-identical |

Both matrices completed 24/24 connections with zero verifier findings.
The protected matrix had zero signal segments on either power layer.
Each run finished in one negotiation pass. This establishes a defect
with both sequential and wide-batch negotiation selected. The flags
alone do not establish an independent escape, endgame or repair emission.
The unit tests inject forbidden wires and arcs under each of the five
stage labels to check the common publication guard.

## Source inspection on the pinned base

- `src/kicad_pcb.cpp` parses the third layer field and assigns physical
  copper order. `src/native_board_model.cpp` copies the power flag and
  later substitutes display aliases. The declaration survives import.
- `src/obstacles.cpp` initializes each net's layer mask to all copper,
  then intersects design rules and explicit restrictions.
  `src/router_grid.cpp` checks that policy for terminals. Its optional
  planned-plane keepouts depend on a plane plan.
- `src/router_negotiate.cpp` filters the bus guide layer list. Sequential
  and wide-batch searches still use the common policy. The exact track
  check in `src/router_search.cpp` consults the active layer mask.
- `src/router_endgame.cpp` skips power layers in the fragment join
  alternative. `src/router_repair.cpp` reuses ordinary net searches and
  checks local no-track and policy masks. `src/router_escape.cpp`
  forwards the plane flag to layer assignment. These local checks leave
  the shared initial mask unrestricted.

## Independent checks and integration

For each stack and geometry the four protected exports were byte-identical.
Ran `kicad-cli pcb drc --refill-zones --exit-code-violations` on the six
distinct exports with KiCad 10.0.9. All six had zero violations and zero
unconnected pads. Two further copies of the via exports received a GND
pad at (8, 4) mm and solid GND zones on both power layers from (1, 1)
to (29, 19) mm with 0.3 mm clearance. Refilled and saved those copies
with the same DRC command plus `--save-board`. Both passed with two filled
polygons each. The guard found no antipad errors at the routed via.
Shifting its center 2 mm in X against the unchanged fills produced two
findings per stack.

The guard is standalone. Supply trusted supply and ground identities
and exact net-to-layer grants. Intersect the resolved policy before
worker snapshots and refresh its active flags. For existing callers,
`filtered` adds routing restrictions when names are representable by
the glob interface. Prefer indexed masks for ambiguous names. Audit each
candidate before publication, use fresh fills for via clearance, and
reject the whole candidate on findings. Keep connectivity checks,
the exact verifier and independent DRC enabled. No existing router
entry point was changed by this audit.
