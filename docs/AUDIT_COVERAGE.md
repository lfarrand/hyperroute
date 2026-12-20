# Item 142. Electrical and manufacturing checks

This table follows the [eleven recommendations](research/parallel-deep-research-2026-12-16/REPORT-04-si-pi-emc-constraints.md#synthesis) in rank order.
The table uses the files and line numbers on [main at 60414292](https://github.com/lfarrand/hyperroute/tree/60414292c0eccc7497615df42aed19c1f0c3d149). Line numbers in `test_board_audit.cpp` include the three header lines added for item 142.
The code column uses `src/`. The test column uses `tests/`.
A test shows only the behaviour in that row. No result here certifies a board. The last column contains proposals for Lee to review.
Items 140 and 141 remain open. The table excludes changes from other branches.

| Rank and check | Code on main | Test on main | Limit and proposed work for Lee |
|---|---|---|---|
| 1. Constraint profiles | `routing_plan.cpp:2298,3058` checks the plan version and accepts preset tiers. `board_audit.cpp:2543-2548` distinguishes a missing result from a pass. | `test_routing_plan.cpp:414` rejects unknown keys and bad versions. `test_board_audit.cpp:2221` checks an unresolved reference. | **Partial.** Add a versioned profile to item 115. Give each limit a source, units, scope and role (mandatory rule, cost or audit). Report missing inputs separately. |
| 2. Reference planes and transitions | `board_audit.cpp:2178,2446,2495` checks plane splits, resolves reference copper on both sides of a transition and checks the return via distance. | `test_board_audit.cpp:1077,1497,1976,2382,2386` covers contact, a split, a common plane, a void and stacked return vias. | **Partial.** Item 140 can reuse these checks. For different reference nets, `board_audit.cpp:2452` reports a mismatch. It does not measure the distance to a stitching capacitor. Check fill validity and obtain an independent review of the examples. |
| 3. Pin order and delay | `diff_pair_router.cpp:1027` extracts fly-by hops for a pair. `diff_pair_inspector.cpp:970` adds package, track and via delays. | `test_diff_pair_router.cpp:283` checks intermediate pair connections. `test_diff_pair_inspector.cpp:589` checks package delay. | **Partial.** Item 141 covers the remaining need for a chain, tee or star on a named net, with branch limits and a delay window for each pin pair. |
| 4. Via stubs and backdrill | `via_spans.cpp:283-318` uses the connected layers and the barrel after backdrill. It multiplies the longer unused span by the mean dielectric thickness. | `test_via_spans.cpp:906` checks an eight-layer stub and a one-layer stub after backdrill. | **Partial.** Add actual layer elevations and drill tolerance to item 126. Report an unknown length when the dimensions are missing. Compare three stacks with drawings. |
| 5. Fabricator capabilities | `dru_rules.cpp:4012` sets a minimum ring width. `board_audit.cpp:3680` builds mask openings. `teardrops.cpp:2511` checks drill size. | `test_dru_rules.cpp:856-862,1124` checks a tier and a ring width. `test_board_audit.cpp:2246` checks mask bridges. `test_teardrops.cpp:368` checks drill limits. | **Partial.** Extend item 115 beyond tier and layer selection. Record the service revision, copper, finish and drill convention. Check the finished ring against the selected limits. Ask the supplier to review two coupons. |
| 6. Insulation | `region_infer.cpp:2310` assigns a placement margin for high voltage. | `test_region_infer.cpp:647-664` checks the margin. | **Partial.** Add a routed insulation check to item 126. Use approved inputs for voltage, material, pollution and the applicable standard. Check clearance through air and creepage along surfaces separately. Include a slot. |
| 7. Parallel runs | `diff_pair_inspector.cpp:520,752` uses spacing between the two legs of a pair. | `test_diff_pair_inspector.cpp:836` distinguishes uncoupled length from impedance. | **Gap for single-ended nets.** Add to item 126 a limit on total parallel length by layer, gap, victim and aggressor. Report geometry separately from noise voltage. |
| 8. Near-end and far-end crosstalk | `diff_pair_inspector.cpp:1644` always sets the check to deferred. | `test_diff_pair_inspector.cpp:431,1378` checks this state in memory and in JSON. | **Deferred.** Propose a separate calibration item. Compare coupled lines with a numerical reference and measured coupons for specified edge rates and terminations before setting a threshold. |
| 9. Power distribution loop | `teardrops.cpp:2706,2840,2878` identifies supply capacitors and checks the routed supply path. | `test_teardrops.cpp:434,849` checks proximity and path selection. | **Partial.** Add the return path and loop area to item 126. Compare two capacitor layouts. Geometry alone cannot show that the network meets an impedance target. |
| 10. Corners and copper balance | `board_audit.cpp:3101,3234` detects acute junctions and corners. | `test_board_audit.cpp:672,753` checks the number of acute traps. | **Partial.** Add the copper fraction per layer and per window to item 126. Compare opposite layers and the thermal connections of both pads of a part. Include filled zones and treat missing fills as unknown. |
| 11. Board edge and via fence | `router_grid.cpp:971` uses a specified spacing for plane stitching. | `test_power_planes.cpp:955-967` checks the vias and connectivity. | **Gap for electromagnetic compatibility.** Add an optional check to item 126 for edge distance and gaps in a fence on the specified reference net. Use the selected frequency range. Compare field scans before recommending a limit. Do not insert guards automatically. |

## Offline examples for the gaps

All nineteen offline unit test cases across the eleven rows (including the fly-by router
and plane stitching tests in rows 3 and 11) and `[item142]` ran locally without live
multi-board routing. All checks passed.

Run `kr_tests "[item142]"` in the test build. The six sections in
[`test_board_audit.cpp`](../tests/test_board_audit.cpp) use synthetic inputs.
They exercise the code at the revision above. The dimensions are test values.
Do not use them as design limits.

- **1 and 5.** A plan accepts `advanced` in `fab_tier`. If the same field contains a
  name and a revision, the parser rejects that field. A separate drill test accepts
  a 0.30 mm hole with either a 0.05 or a 0.15 mm ring. Both fail a 0.35 mm drill
  minimum. This result applies only to the drill check.
- **4.** A through via connects the first two of four layers. With a 350 µm limit,
  the two unused steps cause a finding at 200 µm per step and none at 175 µm.
  Without a step thickness, the same check reports no issue. The length is unknown.
- **6 and 7.** Two tracks run on the same flat surface over a ground plane.
  Change the copper gap from 0.3 to 3 mm or the parallel length from 20 to 2 mm.
  Both nets receive a reference check. The board audit JSON stays the same.
  The name `HV` supplies no insulation class. This example has no slot or safety rating.
- **9.** Change only the ground path from 8 to 28 mm. The reported supply path
  stays at 6 mm. Both cases fail a 5 mm limit and pass a 7 mm limit.
- **10 and 11.** The top fill is 20 by 10 mm. Halve the bottom fill width or
  move the middle ground via to increase the largest interval from 4 to 7 mm.
  All three vias still touch both fills. The board audit JSON stays the same.

The equal reports show the present limits of these checks. When a check gains
the missing measurement, change its test to require the new result.
