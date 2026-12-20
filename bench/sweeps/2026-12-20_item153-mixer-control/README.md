# Item 153. Mixer control with a synthetic heat input

**The item 49 comparison is still open.** No matching public board and load record
was found for `multichannel_mixer` after placement in `missing` mode.
[PR 250](https://github.com/lfarrand/hyperroute/pull/250) deferred the mixer run.
[PR 251](https://github.com/lfarrand/hyperroute/pull/251) reports a three-part CLI test.

All 51 saved mixer board files checked in the local plan and analysis folders kept
the original 114 footprint positions, sides and angles. These include repeated copies.
Of 18 routed boards with sessions, 14 had the item 98 session hash. Their segments
and vias matched that session, including the nets. For the selected board,
`classify_placement_parts` in `Missing` mode still finds the same 19 movable parts
off the board as in the original demo. They are C15 to C21, IC3 and R15 to R25.
The [item 98 results](../2026-12-18_item98-pour-layer-cost/results.json) exclude
40 off-board connections from the 160 routed connections.

To run the gate, retain the final placed board, its routed copper and stackup,
and the effective part powers and signed pad currents from the same item 49 round.
Keep the source and uncertainty of each load. No saved record tied these inputs
together. The power board also needs independently known currents.

## Offline control only

All temperatures are simulated. This control tests the loss equations on saved
copper. The 1 W input is artificial. It gives no estimate of mixer dissipation.
No current was assigned. Zero calculated Joule heat means that no DC load was
applied. There was no placement, routing, DRC, timing or physical validation.

Use the [item 98 input hashes](../2026-12-17_item98-pour-layer-cost/inputs.json)
and the [recorded inputs and results](results.json) to identify the control.
The board file hash identifies the local saved import. A new import can change
UUIDs. Compare the 424 straight segments by net, layer, width and unordered
endpoints, and the 38 through vias by net, centre, diameter and drill. Convert
the session coordinates to the board frame. There are no zones or routed arcs.

1. At `16c2123a`, read the saved board with `ThermalDcBoard::from_kicad_pcb`.
   Set the domain to `extract_placement_board(pcb).outline_bbox()` so that
   the off-board pads do not enlarge the board. Use the same board for all four solves.
2. Use one uniform 1 W heat source over that box on layer 0. Use 25 °C ambient,
   2 mm nominal cells and a limit of 10,000 cells per layer. The grid was 55 by 56
   on each layer. Limit the linear solver to 3,000 iterations.
3. Call `solve_coupled_thermal_dc` with the fixed default, then with each orientation
   at emissivity 0.9 and initial rise 0 K. Sum cell area times temperature rise
   times the final film coefficient across both faces. Compare this sum with input
   power and with the reported convection and radiation.

| Model | Peak rise (K) | Change from fixed (K) | Top / bottom film (W/m²K) |
| --- | ---: | ---: | ---: |
| Fixed | 4.2220 | 0 | 10 / 10 |
| Vertical | 4.7197 | +0.4977 | 8.9357 / 8.8983 |
| Top up | 4.5343 | +0.3123 | 10.4835 / 7.9841 |
| Top down | 4.5958 | +0.3738 | 8.0167 / 10.4391 |

All three variable cases converged in 20 of 64 rounds at a tolerance of 0.000001 K.
Each heat sum agreed with 1 W within 0.000000001 W. The largest reported relative
balance error was below 6.63 × 10⁻¹⁴. This checks conservation on one grid only.

The board has no explicit stackup. Both outer layers used the 35 µm fallback.
The solver used 1,600 µm for the dielectric gap from the nominal board thickness.
The loop JSON formatter identified both layers as `default_fallback` when given
the resolved weights. The solver JSON gives thicknesses without their source.
The formatter was checked separately from the placement loop.

A one-iteration linear solve failed and kept the requested top-up model in the
report. Emissivity 1.1 failed before the surface calculation. Its error report
still lists the default 10 W/(m²·K). Check `ok` and `converged` before using
any coefficients. Neither failure produced a successful fixed-film result.
Keep the fixed default until the gate boards have been compared.
