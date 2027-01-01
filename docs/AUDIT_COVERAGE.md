# Item 142. Electrical and manufacturing checks

The first table follows the [eleven recommendations in REPORT-04](research/parallel-deep-research-2026-12-16/REPORT-04-si-pi-emc-constraints.md#synthesis).
The source lines refer to [`main` at 30abf17c](https://github.com/lfarrand/hyperroute/tree/30abf17cefd422dc8cc4ca3f67ad7bfb1c18639c) on 23 December 2026, except for the later parallel-run audit in item 338.

Source files are in `src/`. Test files are in `tests/`. The last column gives proposals for Lee.
The synthetic examples show what each check can detect. They do not certify a board.

| Rank and check | Source | Evidence | Limit or proposal |
|---|---|---|---|
| 1. Constraint profiles | `routing_plan.cpp:3499` | `test_routing_plan.cpp:520` rejects bad versions. The tier fixture accepts a preset and rejects a revision object. | Give each limit a source, units, scope and role in a new profile item. Item 263 does this for the process profiles only. |
| 2. Reference planes | `board_audit.cpp:1247` | `test_reference_transition.cpp:52,261` checks both reference islands, exact arc contacts and stitching capacitor reactance. Item 140 and item 308 record 29 boards ([RETURN_VIA_AUDIT.md](RETURN_VIA_AUDIT.md)). | Unknown fill, stack data or capacitor value prevents a pass. Measure the local return detour around obstacles and parasitic inductance separately. |
| 3. Pin order and delay | `pin_audit.cpp:215` | `test_pin_constraints.cpp:137,183,230` checks fly-by taps, tees, stars and barrels. Item 141 checks final copper. | The DSN estimate assumes FR4. Item 312 adds the physical stackup. Add package delays before a timing decision. |
| 4. Residual stub | `via_stubs.cpp` | Item 340 repeats the 350 µm test with measured layer heights. It checks both ends, a blind via and the drill tolerance. | The native audit needs copper and dielectric thickness. The separate DSN validator still uses the specified uniform step. |
| 5. Fabricator limits | `fab_profile_audit.cpp:1473`, `board_audit.cpp:4512` | `test_fab_profile_audit.cpp:153,460` checks dated profiles, annular rings, drills and pads. The drill fixture accepts both ring widths. The pad fixture changes a rotated surface pad from 0.4 mm to 0.2 mm without a fault when the profile has no width limit. | Items 115 and 190 cover layer selection and dated capabilities. Confirm the service revision, finish and finished hole convention with the supplier. Item 263 records each source and scope. Item 531 checks straight and rotated pads when the profile supplies a dated width limit. See the [Gerber inspection results](../bench/sweeps/2026-12-28_item531-gerber/README.md). |
| 6. Insulation | `insulation.cpp:566`, `region_infer.cpp:3092` | `test_region_infer.cpp:599` checks a placement margin. `test_insulation.cpp:124` checks the limits of a user record. The surface gap fixture changes 0.3 mm to 3 mm. Without a user record it gives no insulation warning. | Item 246 reads the standard, voltage, material and pollution class from the user. Item 247 adds separate air and surface paths across slots. |
| 7. Parallel runs | [`parallel_runs.cpp:1164`](https://github.com/lfarrand/hyperroute/blob/e0c07f13509583e2eb663296b4f7fa6ec1e35d04/src/parallel_runs.cpp#L1164), `diff_pair_inspector.cpp:817` | `test_parallel_runs.cpp` checks the 20 mm against 2 mm fixture, four-tier class limits, adjacent layers with and without a plane, diagonals, arcs, subdivision invariance and differential-pair exemptions. | Item 338 reports lengths, gaps, heights and 2D electrostatic backward coupling `Kb` with user limits in `--max-parallel` and `parallel_runs` plans. Item 339 adds a routing cost for named aggressors. |
| 8. Near-end and far-end crosstalk | `diff_pair_inspector.cpp:1663` | `test_diff_pair_inspector.cpp:431,1378` checks the deferred state and JSON. | Compare a numerical model with measured coupons at known edge rates and terminations before a voltage limit. |
| 9. Power loops | `teardrops.cpp:2777`, `board_audit.cpp:5842` | `test_commutation_loop.cpp:322` compares three layouts. The decoupling fixture keeps a 6 mm supply path with 8 mm and 28 mm returns. | Measure the capacitor return path separately. Partial inductance alone cannot establish network impedance. |
| 10. Corners and balance | `board_audit.cpp:3505,5757,5859` | `test_audit_report.cpp:227` checks corner radii. Half the bottom fill changes the zone signature without a balance warning. | Item 269 adds window and layer copper fractions. Compare thermal contacts at opposite pads separately. Treat missing fills as unknown. |
| 11. Board edge and via fence | `router_grid.cpp:999` | `test_power_planes.cpp:884` checks plane connections. A fence interval of 7 mm instead of 4 mm gives no hygiene fault. | Add a frequency-specific edge and fence check on a named reference. Compare field scans before a pitch limit. |

Run `kr_tests "[item142]"` for the gap fixtures and the additional controls.
The [board audit cases](../tests/test_board_audit.cpp) use test dimensions. Do not use these values as design limits.

## Guarded input coupon

Item 1037 uses the [ADA4530-1 input coupon](../tests/fixtures/ada4530-guard.kicad_pcb).
The [tests](../tests/test_guard_tia_seebeck_audit.cpp) read its pads and through vias.
The coupon has two empty inner layers.
KiCad 10.0.9 found no DRC violations or open connections.
This fixture tests the input region only.

Supply the full summing node and the feedback input land.
Supply four continuous guard bars per face.
Give each bar its actual uninterrupted mask opening.
Include all legend ink that can touch a bar.
Supply a verified void for each inner layer.
Use a qualified buffer or input reference.
The audit rejects a TIA output connection.
It requires a common through stitch on each side.

The fixture uses assumed circuit values.
The film has a sheet resistance of 10 teraohms at 85% relative humidity.
The guard offset is 100 microvolts.
The bulk path carries 0.05 fA at 5 V through 100 petaohms.
The input face has all exposed signal lands.
The reverse guard gets no extra leakage credit.
At a mesh pitch of 150 micrometres, the model gives 1063.65 fA without the guard.
The guard reduces this to 0.133 fA.

Use a local extraction for the product of guard capacitance and gap.
The screening model divides this product by the minimum gap.
Do not extrapolate it beyond the qualified geometry.
The SPICE deck includes the driver resistance and shunt load.
The load check adds the full coupling capacitance to the shunt load.
The 8 pF shunt load gives total loads of 10 pF and 18 pF.
The fixture uses a 20 pF limit.
The single-pole amplifier has a 1 gigaohm feedback resistor.
The uncompensated fixture retains 0.03 pF of feedback capacitance.
At gaps of 1 mm and 0.2 mm, ngspice 47 gave 50.72 and 40.95 degrees.
At 0.2 mm, 0.15 pF of total feedback capacitance gave 86.00 degrees.
Set `KR_TEST_NGSPICE=1` to repeat the live comparison.

Supply local temperatures from a thermal profile for both legs.
Use a common scale for all measured coefficients.
The coupon uses [copper at 300 K](https://pmc.ncbi.nlm.nih.gov/articles/PMC10623571/) at +1.94 microvolts per kelvin.
[Figure 3](https://arxiv.org/html/2410.09545v2#S3.F3) gives about -32 microvolts per kelvin for Fe-Ni at 300 K.
The sample has 40 atomic percent nickel.
This gives 41.2 percent nickel by mass, near the [nominal Alloy 42 composition](https://www.efineametals.com/controlled-expansion-alloys/glass-to-metal-sealing-alloy/).
Use measured data for the actual leadframe lot before release.
The coupon assumes a radial temperature rise of 15 K mm divided by distance.
The 1.5 W regulator sits 5 mm from the centre of the pair.
The radial pair gives -42.425 microvolts.
Rotation puts both junctions on one isotherm.
The model then gives zero differential offset.

## Land pattern audit

Use a native KiCad board. Keep the drawing files and the manufacturer list under local review.
Do not use a PDF extraction as an approval.

```sh
hyperroute --pcb-in board.kicad_pcb --audit-land-patterns drawings --trusted-brands brands.json \
  --report pads.json --report-html pads.html
```

Put the approved manufacturer names in `brands.json`.

```json
{"schema_version":1,"trusted_brands":["Example"]}
```

Put one or more JSON files in `drawings`. The reader checks each top-level `.json` file.
It rejects redirected paths and malformed files. Keep reports outside this directory.
This example uses a dummy digest. It has no approval.

```json
{"schema_version":1,"records":[{
  "order_code":"EX-02-R","package":"P2","drawing_revision":"A","datum":"center",
  "side":"Front","units":"nm","brand":"Example","reviewed":false,
  "source_sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
  "center_tol_nm":5000,"size_tol_nm":10000,"drill_tol_nm":2000,"slot_tol_nm":3000,
  "pads":[
    {"pad_number":"1","pad_type":"smd","x_nm":-1000000,"y_nm":0,"size_x":600000,"size_y":800000},
    {"pad_number":"2","pad_type":"smd","x_nm":1000000,"y_nm":0,"size_x":600000,"size_y":800000}
  ]
}]}
```

Check the source SHA-256 against the manufacturer drawing during review.
Check the order code, package, revision, datum, side, dimensions and tolerances.
Set `reviewed` to `true` only after approval.
The program checks the 64 hexadecimal digits. It does not open or authenticate the source PDF.

- The order code must match the KiCad MPN exactly. Keep the suffix.
  The optional KiCad fields `Manufacturer`, `Package`, `Drawing Revision`, `Land Pattern Datum`,
  `Land Pattern Side`, `Land Pattern Units` and `Land Pattern SHA256` narrow the selection.
  Conflicting fields or multiple matches give `unknown`. An unlisted brand gives `untrusted`.
- Use integer nanometres. Set X to the right and Y down. Use `Front` or `Back` for the drawing face.
  Use the axes of the unrotated footprint. A change of face reverses Y before rotation.
  The check supports quarter turns. It uses the median offset of matching pad numbers on each axis.
  A common translation changes only the origin. The check cannot verify absolute body position.
- Give each pad a unique number. Use `smd`, `thru_hole` or `np_thru_hole`.
  For a round hole, add `"drill":300000`. For a slot, add `"slot_length":500000`,
  `"slot_width":200000` and `"slot_angle_deg":0`. Use 90 for a vertical slot.
  Use concentric holes. The check compares width and height. It does not compare contour details.
  A difference equal to the tolerance passes. A difference of one more nanometre fails.
  One pad or overlapping pin matches cannot establish a unique registration.
- Read `land_pattern_audit.footprints` in the JSON report. Each finding gives the field,
  expected value, observed value and a `highlight` in board coordinates.
  The HTML map shows these locations. Select a marker to find the row.
- Omit `--pcb-out` for a read-only check. Add `--pcb-out routed.kicad_pcb` for native routing.
  Add `--strict-land-patterns` to require `ok` for every footprint.
  A missing reference, ambiguous match, untrusted drawing or mismatch stops the run with code 3.
  The check leaves the input and any existing route files intact. Without strict mode, findings are advisory.

## Factory audit

Item 891 adds the offline C++ function `kr::dfsc::audit_factory`.
See `include/kr/ipc4761_dfsc_audit.hpp` and `src/ipc4761_dfsc_audit.cpp`.
Run `kr_tests "[891]"` for the examples in `tests/test_ipc4761_dfsc_audit.cpp`.
The function does not change the board. It has no command-line control.

### Profile and process

Select one complete row from `kr::dfsc::profiles()`.
The source is `src/ipc4761_dfsc_altfit.cpp` at commit `cc7cdce8fad4ddb34684054ab7da03299c839f65`.
These are HyperRoute engineering limits. They do not certify compliance with an IPC standard.
The first digit identifies the IPC class. The letter identifies the producibility level.
Each value is a minimum in micrometres. Equality passes.

| Profile ID | Ring | Trace | Space | Hole to copper | Toe | Heel | Side |
|---|---:|---:|---:|---:|---:|---:|---:|
| DFSC-1A-r1 | 150 | 200 | 200 | 250 | 350 | 250 | 75 |
| DFSC-1B-r1 | 125 | 150 | 150 | 200 | 300 | 200 | 50 |
| DFSC-1C-r1 | 100 | 100 | 100 | 150 | 250 | 150 | 25 |
| DFSC-2A-r1 | 175 | 225 | 225 | 275 | 375 | 275 | 100 |
| DFSC-2B-r1 | 150 | 175 | 175 | 225 | 325 | 225 | 75 |
| DFSC-2C-r1 | 125 | 125 | 125 | 175 | 275 | 175 | 50 |
| DFSC-3A-r1 | 200 | 250 | 250 | 300 | 400 | 300 | 125 |
| DFSC-3B-r1 | 175 | 200 | 200 | 250 | 350 | 250 | 100 |
| DFSC-3C-r1 | 150 | 150 | 150 | 200 | 300 | 200 | 75 |

Give the process revision and the measured values for each site.
Use KiCad board coordinates in micrometres. Positive Y points down.
The caller supplies the inspected sites. The audit cannot find omitted sites.

- Resolve the board defaults for each via. Supply the worst measurements on the protected faces.
  Type I has a tent. Type II has a tent and a cover.
  Type III has a plug. Type IV has a plug and a cover.
  Type V has a fill. Type VI has a fill and a cover. Type VII has a fill and a cap.
  The audit checks mask encroachment for all types. It checks overlap for I, II, IV and VI.
  It checks surface deviation for III through VII.
  A via in a pad requires Type VII. Only a planar Type VII via in a pad permits paste over the bore.
- Supply one solid for each separate clearance on a negative plane.
  Use circles, capsules or simple polygons without holes. Give each solid a unique ID on its layer.
  The audit compares pairs on the same layer. It reports both edges of each narrow web.
  Gaps at or below the geometry tolerance of 0.000001 micrometre count as contact.
  Merged clearances have no web. The audit does not reconstruct plane polarity or merge artwork.

### Approved parts

Supply the native KiCad footprint and the full set of approved alternate MPNs for each assembly.
The audit adds the primary MPN. It checks each distinct code once.
Keep the supplier drawings separate from the approved list.
Give each drawing its source revision and exact order code.
Register the terminal centres to the placed body datum. Include placement tolerances.
Use one terminal per numbered pad. The audit does not read supplier files or infer dimensions from an MPN.

- Use rectangular surface lands at quarter turns. Specify the toe direction in board coordinates.
  Give the minimum process width for the foot. The narrowest foot must meet this limit.
  The widest and longest foot must leave the specified side, toe and heel margins at both position limits.
- Use concentric round finished holes with copper on both faces. Use round, oval or rectangular lands.
  Supply the maximum circumscribed diameter for a flat lead.
  The audit checks both lead-to-hole ratios. It requires positive clearance at the largest centre error.
  Insertion depth equals lead length minus standoff. Protrusion equals depth minus board thickness.
  Supply both wave depth limits and both protrusion limits. The audit checks independent tolerance extremes.

Read `AuditReport::json` for the profile, limits, witnesses and status of each MPN.
The SHA-256 digest covers those exact bytes in input order. It does not authenticate the supplier drawing.
A missing drawing, invalid dimension or unsupported land gives `unassessed`.
A known fault on another terminal remains in the report. A known fault fails the job.
An empty job gives `unassessed`. Invalid profiles, duplicate pad numbers and invalid process limits stop the audit.

## Evidence by check

Run `python3 tests/python/test_checks.py` from the repository root.
The test compares this list with the source and all codes in the [guide](USER_GUIDE.md).
To add a row, read the case that makes the fault and the case that passes. Put each new identifier in the first column in backticks.
Then run the test. It names each missing or unknown identifier and each reference that does not match exactly one case.

Some codes identify an object, a refusal or an input error. The list includes these codes to detect changes in scope.
It also covers public audit functions, the fields (`@`) of the board and fabrication reports and checks without a guide code.
From the fabrication profile, the list has only the fields for via protection. The other profile fields are limits.

The test reads the codes from the guide. `tools/check_findings.py` finds the codes in `src/` and `include/`,
and its test compares them with the guide. Thus this list and the tool use the same codes.
The tool does not read `tools/`. The rows for the release package and the review record thus have no identifiers, and the last column gives the `release` codes.
Nine names in this list are not codes. The guide does not list them, and the tool does not report them.
The placement intent audit uses `chain_detour`, `chain_order`, `crystal_edge`, `foreign_block_intrusion`, `hot_loop_area`
and `radio_edge` as measurement names. The net bounds check uses `max_area_mm2`, `max_length_mm` and `min_width_mm` as limit names.
A result has one of these names also when it passes.

A reference such as `board_audit:whole-board SI` gives the file `tests/test_board_audit.cpp` and a unique part of the case name.
A Python reference starts with `py/` and uses `tests/python/test_*.py`.
The `py/fab_output_check` cases need a built router. Set `HYPERROUTE_BIN` to its path. Without the router the cases are skipped, and `ctest` does not run this file.
“Same” uses the fault case for both inputs. “Fault” and “Clean” in the report column refer to those cases.

JSON and HTML indicate the formats that the case checks. API indicates a result in memory without a separate report assertion.

A clean control applies only to the check in its row. Skipped, unknown and unassessed results do not count as a pass.

### Signal integrity and board condition

| Check and identifiers | Fault | Clean control | Report | Limit |
|---|---|---|---|---|
| Stack and target impedance `audit_board_signal_integrity` `@stackup_impedances` `@si` `@impedance_deviations` `si.impedance-deviation` | `board_audit:whole-board SI` | `board_audit:A matched trace` | JSON/HTML Fault | The analytical model needs dielectric and copper data. See also the analytical impedance solver case. |
| Local reference `@reference_splits` `plane_void` `plane_net_split` `no_reference_copper` | `board_audit:whole-board SI` | `board_audit:A matched trace` | JSON/HTML Fault | The result depends on the available fill and reference nets. |
| Stitch location and copper layers | `layout_checks:auto ground stitching` | Same | API Fault | The generator avoids foreign pours. It does not measure radiated emissions. |
| Return via `@return_via_findings` `si.return-via-proximity` | `board_audit:whole-board SI` | Same | JSON/HTML Fault | A nearby via must contact the reference copper. |
| Layer change `@reference_transitions` | `reference_transition:local islands` | Same | JSON/HTML `reference_transition:A stitching capacitor` | The advisory limit can differ from the return via limit. |
| Fast signals near plane or board edge `audit_signal_boundaries` `@signal_boundaries` `si.plane-edge-proximity` `si.board-edge-proximity` | `signal_boundary_audit:Fast track at each side` | Same | JSON/HTML `signal_boundary_audit:Signal boundary findings appear` | Without stackup dielectric height H the check reports not_run and does not guess. |
| Signals crossing a foreign region `si.foreign-region-crossing` | `signal_boundary_audit:Digital net crossing` | Same | JSON/HTML `signal_boundary_audit:Signal boundary findings appear` | Region hulls come from inferred functional regions. A crossing is a review point and not an error. |
| Two-layer return `audit_two_layer_return_path` `@two_layer_return_path` | `layout_checks:2-layer return-path` | Same | JSON Fault | Connector counts and bottom trace length do not measure loop impedance. |
| Pair skew, coupling, impedance and delay | `diff_pair_inspector:Pair passing` | `diff_pair_inspector:Unequal launches` | JSON `diff_pair_inspector:CLI --inspect` | A calibrated delay needs stack and package data. |
| Pair skew and uncoupled length `length_skew_exceeded` `delay_skew_exceeded` `uncoupled_run_exceeded` | `diff_pair_inspector:Unequal launches` | `diff_pair_inspector:Two opposite bends` | JSON Fault | Each check needs its own limit. Without calibration the delay is an estimate. |
| Pair total uncoupled length `uncoupled_total_exceeded` | `diff_pair_inspector:Two separate ends` | `diff_pair_inspector:KiCad credits the negative arc` | JSON Fault | The KiCad rule limits the total. An unknown scope gives no result. |
| Pair trunk width, breakout and narrow legs `trunk_width_violation` `breakout_length_exceeded` `narrow_leg_layer_forbidden` `narrow_leg_share_exceeded` | `diff_pair_inspector:Trunk width, breakout` | Same | JSON Fault | Distances follow the copper path from the nearest pad or via on the leg. Without trunk limits the check is unavailable. |
| Pair impedance `impedance_out_of_band` | `diff_pair_inspector:Pair passing` | `diff_pair_inspector:Two opposite bends` | JSON Fault | The analytical model needs a target, a tolerance and a stackup. |
| Pair return path `reference_copper_gap` `split_reference_plane` `missing_return_via` `unpermitted_via_transition` | `diff_pair_inspector:Reference-copper gap` | Same | JSON Fault | Without a fill the result is a gap. An empty list of permitted transitions permits each via. |
| Pair connection and crossing `open_leg` `polarity_crossing` | `diff_pair_inspector:Edge cases` | `diff_pair_inspector:Two opposite bends` | JSON Fault | The check needs a declared or inferred pair with two endpoints on each leg. |
| Pin order, stub and delay | `pin_constraints:A shared trunk` | `pin_constraints:Four load fly-by` | JSON Clean | The plan report uses the selected pins only. |
| Plane slot `audit_antipad_slots_and_etch_slivers` `audit_merged_plane_antipad_slots` `@antipad_sliver` `merged_plane_antipad_slot` | `antipad_sliver_audit:detects 4-via` | Same | JSON/HTML `antipad_sliver_audit:Unified audit` | The geometry estimates overlap at the specified pitch. |
| Etch gap `audit_same_net_etch_slivers` `same_net_etch_sliver` | `antipad_sliver_audit:detects 25 um` | Same | JSON/HTML `antipad_sliver_audit:Unified audit` | A same-net gap can pass electrical clearance. |
| Trace and via topology `audit_board_hygiene` `@hygiene` `orphan_stub` `redundant_loop` `dangling_via` | `board_audit:hygiene audit detects` | `board_audit:A matched trace` | JSON/HTML Fault | Contact tolerance affects the topology. |
| Joints and pad entry `acute_acid_trap` `soft_sliver_joint` `long_off_grid_segment` `awkward_pad_entry` | `board_audit:hygiene audit detects` | `board_audit:A matched trace` | JSON/HTML Fault | Angle, gap and grid limits are configurable. |
| Mask opening and rules | `py/fab_rules:board_minimum_mask` | `py/fab_rules:legal_relaxation` | API `py/fab_rules:merge_keeps` | A rescore needs the matching board and rule file. |
| Mask and paste plots | `py/aperture_check:kicad_same_center` | `py/aperture_check:kicad_both_faces` | JSON Clean | Use KiCad 10.0.9 X2 plots with the board origin. |
| Mask, holes and silk `mounting_hole_clearance` `solder_mask_hazard` `silkscreen_hazard` | `board_audit:hygiene audit detects` | `board_audit:A matched trace` | JSON/HTML Fault | Generated openings depend on pad and via settings. |
| Text height, line width, reading directions and text under a part | `designator_placement:silkscreen line width` | `board_audit:Silk text` | JSON/HTML Clean | These silkscreen checks share the `silkscreen_hazard` code. Board name and revision readability is reported as one summary line in `hygiene.board_id` and HTML. |
| Witness position `@finding_witnesses` `board-probe.location` | `finding_locations:off-board probes` | `finding_locations:coincident objects` | JSON/HTML `finding_locations:off-centre board` | Stale geometry cannot identify an object safely. |
| Eligibility and rollback `audit_board` `@verdict` `@gate_history` | `audit_report:gated hygiene` | Same | JSON/HTML `audit_report:JSON escaping` | The verdict can omit advisory failures. Check the list of omitted checks. |
| Pair delay, polarity and stubs along a channel `audit_diff_channels` `@diff_channels` | `diff_channel_audit:RoutingPlan channels schema` | Same | JSON/HTML Fault | The plan must declare each channel. An unknown package delay stays unmodeled. |
| Channel length skew `channel_length_skew_exceeded` | `diff_channel_audit:Multi-span USB-C` | Same | JSON Fault | Opposite skews on two legs can cancel. The check uses the sum only. |
| Channel barrel skew, via count and package data `channel_barrel_skew_exceeded` `channel_via_asymmetry` `unmodeled_package_delay` | `diff_channel_audit:Plug-A vs Plug-B` | Same | JSON Fault | The package code gives information and is not a failure. |
| Channel delay skew and open leg `channel_delay_skew_exceeded` `channel_open_leg` | `diff_channel_audit:Channel audit edge cases` | `diff_channel_audit:Multi-span USB-C` | JSON Fault | Without a stackup the delay check is unavailable. |
| Channel polarity `channel_polarity_inversion` | `diff_channel_audit:Injected P/N` | Same | JSON Fault | Two inversions restore the end polarity, but the check fails. An option permits inversions. |
| Channel ESD stub `channel_esd_stub_exceeded` | `diff_channel_audit:ESD T-stub` | Same | JSON Fault | The length limit does not include the capacitance of the part. |
| Channel ESD pad without a connection `channel_esd_pad_disconnected` | `diff_channel_audit:ESD pad contacts` | Same | API Fault | The check includes each pad on the net. |
| Channel launch and reference plane `uncompensated_uncoupled_launch` `channel_reference_plane_gap` `channel_split_reference_plane` | `diff_channel_audit:Uncoupled fine-pitch` | Same | JSON Fault | Without a stackup the launch check compares the width and length only. |
| Copper of another net in a pour `audit_pour_intrusions` `pour_intrusion` | `board_audit:a track crosses the pour` | `board_audit:arc rim marker` | JSON/HTML `board_audit:compare min-cut` | An overlap at the track edge gives zero length. The cross-section comparison is a simulation and needs a declared current. |
| Parallel runs and length limits `audit_parallel_runs` `@parallel_runs` `parallel-run.length-exceeded` | `parallel_runs:item 142 fixture` | Same | JSON/HTML `parallel_runs:routing plan JSON` | Without limits the report lists pairs with no verdict. Differential pairs and length groups are exempt by default. |
| Parallel backward coupling `parallel-run.coupling-exceeded` `parallel-run.unassessed` | `parallel_runs:backward coupling agrees` | Same | JSON/HTML `parallel_runs:routing plan JSON` | The 2D quasi-TEM model gives saturated near-end coupling `Kb` for matched lossless lines. Without a stackup the limit stays unassessed and never passes. |
| Unified EMC screening and harmonics `audit_emc` `@emc` `emc.harmonic-band-exposure` | `emc_audit:EMC regulatory profiles` | `emc_audit:EMC audit aggregates` | JSON/HTML `emc_audit:EMC config parser` | Pre-compliance geometry screening only (`chamber_compliance_claim: false`, +/- 10 to 15 dB equivalent field uncertainty). Never alters `BoardVerdict` or replaces chamber testing. |
| EMC clock plane splits and slot antennas `emc.clock-plane-split` `emc.slot-antenna-resonance` | `emc_audit:clock crossing ground plane split` | Same | JSON/HTML `emc_audit:EMC config parser` | Half-wave slot resonance uses stackup permittivity when present or reports the er = 1.0 to 4.8 uncertainty band when absent. |
| EMC switching loops `emc.switching-loop-area` | `emc_audit:high-area switching loop` | Same | JSON/HTML `emc_audit:EMC config parser` | Uses planar copper loop area geometry only (item 307 removed inductance figures). |
| EMC perimeter edge radiation `emc.edge-radiation-perimeter` | `emc_audit:unshielded perimeter clock track` | Same | JSON/HTML `emc_audit:EMC config parser` | Checks perimeter ground stitching via spacing against `lambda / 20` at `f_knee = 0.5 / t_r`. |
| EMC external I/O ESD and filter proximity `emc.io-esd-distance` | `emc_audit:distant external I/O ESD TVS` | Same | JSON/HTML `emc_audit:EMC config parser` | Measures copper path or straight distance to TVS, common-mode choke or ferrite bead and checks local ground return. Does not verify ESD clamping voltage. |
| EMC aggregated return, crosstalk, stubs and ground joins `emc.return-path-discontinuity` `emc.crosstalk-coupling` `emc.via-stub-resonance` `emc.ground-join-risk` | `emc_audit:EMC audit aggregates` | Same | JSON/HTML `emc_audit:EMC config parser` | Aggregates items 140, 191, 193, 196, 338, 340, 341 and 344 into one severity-ranked screening list. |
| EMC unassessed timing inputs `emc.unassessed` | `emc_audit:EMC kill criterion` | Same | JSON/HTML `emc_audit:EMC config parser` | Missing `frequency_mhz` or `rise_time_ns` stays `unassessed` and never invents a default pass. |
| Named xSignals topology, 3D Z-stack delay and skew `audit_xsignals` `@xsignals` `xsignal.open_path` `xsignal.polarity_swap` `xsignal.ambiguous_branch` `xsignal.length_out_of_range` `xsignal.delay_out_of_range` `xsignal.group_skew_exceeded` `xsignal.intra_pair_skew_exceeded` `xsignal.missing_component_delay` `xsignal.unassessed` | `xsignal:Four-layer fixture discovery` | `xsignal:Four-layer fixture multi-side tuning` | JSON/HTML `xsignal:RoutingPlan and unified audit` | The model uses the equations of item 312 for tracks and via barrels. It adds the specified part and package delays. Without stackup data, it uses FR4 estimates and gives a warning. |
| Pad reference-plane cutout screening `audit_pad_cutouts` `@pad_cutouts` `pad.ground_cut_missing` `pad.ground_cut_asymmetric` `pad.ground_cut_oversized` | `em3d_pad_cutout:USB-C pad advisories` | Same | JSON Fault | Advisory geometric screening only; ESD diodes and connector shells are unmodeled. Missing stackup height, stale fills or missing reference copper stay unassessed and never pass. |
| Routed SI impedance, reflection, aggressor and return screen `@routed` `impedance` `impedance_step` `termination` `parallel_run` `return_split` `unassessed` | `routed_si_checks:A clear trace` | Same | JSON/HTML `routed_si_checks:The unified audit` | Advisory electrical screen only; board grades and clearance limits stay independent, and missing stack, reference, load or edge inputs stay `unassessed`. |
| Routed SI via stub and pair coupling screen `via_stub` `uncoupled` `skew` | `phase_cf_si_screens_regional_stacks:Through barrel screening` | `phase_cf_si_screens_regional_stacks:Coupled coupon bounds` | API Fault | Compares open-end quarter-wave resonance against the edge knee and checks pair uncoupled length and flight-time skew. |

### Power and electrical intent

| Check and identifiers | Fault | Clean control | Report | Limit |
|---|---|---|---|---|
| Contract limits `electrical-intent.power-stage-bridge` `electrical-intent.gate-return-loop` `electrical-intent.kelvin-sense-tap` `electrical-intent.commutation-loop` `electrical-intent.thermal-dc-signoff` | `audit_report:Electrical contracts` | Same | JSON/HTML Fault | The gate check measures gate length. The inductance and thermal checks need external values. |
| Loop geometry and area `audit_commutation_loops` `@commutation_loops` | `commutation_loop:Controlled buck` | Same | JSON/HTML `commutation_loop:Strict JSON parser` | The audit reports loop copper geometry and area only. Item 307 removed the partial inductance figure after calibration against PyPEEC 5.8.0 (MPL-2.0) exceeded 30% error (`commutation_loop:Item 307 field-solver`). |
| Input capacitor of a converter `converter-review.input-capacitor-too-far` `converter-review.no-ceramic-input-capacitor` | `converter_input_cap:the external diode` | `converter_input_cap:a near and a far` | JSON/HTML `converter_input_cap:the report shows` | The default distance is not from a datasheet. A chip footprint alone does not show the kind. Without evidence of a step-down stage, the result is `not_known`. |
| Supply path `audit_decoupling_proximity` `net_uncoupled` `decoupling_too_far` `decoupling-review.net-uncoupled` `decoupling-review.decoupling-too-far` | `audit_report:read-only unified` | `teardrops:proximity PI audit` | JSON/HTML Fault | A missing capacitor and a distant capacitor give different faults. |
| Area, length and path width `audit_net_bounds` `@net_bounds` `max_area_mm2` `max_length_mm` `min_width_mm` | `audit_report:Unified reports retain` | Same | JSON/HTML Fault | Unknown geometry prevents a measurement. |
| Zone presence, priority and fill `audit_power_stage_pours` `@power_stage_pours` `power_stage.missing_zone` `power_stage.unfilled_zone` `power_stage.priority_order` | `power_stage_pours:post-refill neck` | `board_audit:A filled bridge` | JSON `audit_report:The board JSON preserves` | Use the board JSON after refill. The unified HTML has no zone family table. |
| Zone terminals and neck `power_stage.terminal_unconnected` `power_stage.terminal_disconnected` `power_stage.neck_too_narrow` | `power_stage_pours:post-refill neck` | `board_audit:A filled bridge` | JSON `audit_report:The board JSON preserves` | The polygon check needs declared terminals. |
| Load and transfer vias `power_stage.load_via_exceeded` `power_stage.transfer_via_shortfall` | `power_stage_pours:post-refill neck` | `board_audit:A filled bridge` | JSON `audit_report:The board JSON preserves` | A via count cannot establish current balance. |
| Pin voltage and track current `@vmin_signoff` `power` `vmin.pin_undervoltage` `vmin.power_track_ampacity` | `audit_report:Loaded rail faults` | Same | JSON/HTML Fault | The result depends on load, return drop, grid and copper thickness. |
| Series neck `series_track_neck` `split_pour_bridge` `pour_constriction` `vmin.series_pour_neck` | `vmin_signoff:dual-load` | `vmin_signoff:5 A buck` | JSON/HTML Fault | A narrow track between pours can limit both pours. |
| Sense branch and via cluster `sense` `vmin.kelvin_sense_resistance` `vmin.via_cluster_ampacity` | `vmin_signoff:5 A buck` | Same | JSON/HTML `audit_report:Rail and process` | The sense resistance limit and via current limit are independent. |
| DC and heat | `thermal_dc:final coupled field` | `thermal_dc:uniform strip` | JSON `thermal_dc:Test 7 determinism` | Boundary conditions and loads control the result. |
| Forced-air thermal cooling | `thermal_forced_air:4 m/s and 233 mm boards` | `thermal_forced_air:within-15-percent control` | JSON `thermal_forced_air:coupled forced-air JSON` | Forced-air results are not validated across 1, 2 and 4 m/s. The laminar flat-plate model exceeds 15% of the temperature rise at 4 m/s on all PQFP-160 boards and at 2 m/s on the 233 mm board and array, and has no wake or transition model (item 304). |
| Operating power | `placement_io:Operating power validates` | `placement_io:Operating power selects` | JSON `cli:report operating watts` | An unfitted part supplies no heat load. |
| Inferred branch and pin loads `audit_current_inference` | `current_infer:underestimate audit` | `current_infer:Fixture 1 USB-C` | JSON `current_infer:independent loads on a shared feed` | Item 177 needs independent loads and operating conditions for three boards. The synthetic case checks both passes and the currents for item 17. |
| Track, via and spoke current | `current_sizing:out-of-range` | `current_sizing:via-barrel ampacity` | API `current_sizing:thermal spokes` | IPC-2152 estimates need a temperature rise and a copper weight. |
| Via barrel current `dc.via_barrel_current` | `via_current:One via between two planes` | Same | JSON/HTML `via_current:The DC report and the audit report` | IPC-2152 gives an estimate for the drill, plating, length and rise. Via and neck-down heating are not validated (item 254): published coupon data cover 4.75 A to 8.55 A, omit barrel wall and pad geometry, and show this limit is 2.4x to 5.9x conservative. A via without a limit is unassessed. The HTML assertion covers the status, not the code. |
| Thermal refinement and return current | `board_workflow_checks:return-current density` | `board_audit:Return current below` | JSON `board_workflow_checks:second runtime solve` | Only the refinement result has a report assertion here. |
| Copper weight | `board_workflow_checks:2 oz copper advisory` | Same | API Fault | Advisory copper weight does not override the rule floor. |
| Foreign pour penetration `audit_foreign_pour_via_piercing` | `board_workflow_checks:foreign-pour via` | Same | API Fault | The cost applies to foreign copper only. |
| Narrow power runs | `board_workflow_checks:joined power-net` | `board_audit:IMU spacing` | API Fault | A narrow run can have an alternate path. |
| Gate drive loop `audit_gate_loops` `@check_gate_loops` `@gate_loops` `@gate_loop_hazards` `GateLoopHazard` | `gate_loop:GateLoopHazard audits exact` | Same | JSON/HTML Fault | The plan must declare each loop. An area limit of zero disables the area check. The geometry gives no inductance or voltage. |
| Sense tap position `audit_sense_taps_kicad` `SenseTapViolation` | `sense_tap:Fixed-netlist regulated` | Same | JSON/HTML `sense_tap:BoardAudit and UnifiedAudit` | The plan must declare the tap pad. The HTML assertion covers the section and the contract name, not the code. |
| Quiet zone near a switch node `@sense_tap_audit` `QuietZoneViolation` | `sense_tap:QuietZoneViolation catches` | Same | JSON/HTML `sense_tap:BoardAudit and UnifiedAudit` | A soft rule is advisory. The HTML assertion covers the section and the contract name, not the code. |
| Sense taps on routed copper `audit_sense_taps_board` `audit_sense_taps_written` `audit_sense_taps_board_into_violations` | `sense_tap:Kelvin terminals stay` | Same | API Fault | The case calls the board audit directly. It uses the other two functions through the route verifier. |
| Path around a protection switch `audit_protection_checks` `@protection_checks` `protection_bypass_path` | `protection_audit:a bypass jumper fails` | `protection_audit:a series switch isolates` | JSON/HTML `protection_audit:JSON and HTML reports` | The plan must declare the states, switch pin maps and part paths. The HTML assertion covers the path, not the code. No real board is in the tests. The verdict counts do not change the exit code. |
| Air distance between two voltage domains `audit_insulation` `@insulation` `insulation.clearance-low` | `insulation:a complete record` | Same | JSON/HTML `insulation:the reports print` | The user supplies each value in the file of `--insulation-domains`. The check does not certify the board. |
| Copper drawings and shaped pads | `insulation:Insulation measures board and footprint drawings` | `insulation:Insulation measures the cut corner` | API Fault | Lines, rectangles, polygons, arcs, chamfered pads and trapezoids contribute to both distances. Copper text and edge plating still prevent a pass. |
| Surface distance between two voltage domains `insulation.creepage-low` | `insulation:analytical fixtures` | Same | JSON/HTML `insulation:failure draws path` | Uses `min_slot_width_mm` from the user record and bridges narrower openings. Draws the failing path on the item 170 board picture. |
| Inner-layer distance between two voltage domains `insulation.inner-clearance-low` | `insulation_construction:inner-layer distances are reported` | Same | JSON/HTML Fault | The user supplies `min_inner_clearance_mm`. Outer coating credit never reduces inner-layer spacing. |
| Unqualified coating credit refusal `insulation.unqualified-coating` | `insulation_construction:ordinary solder mask gets zero credit` | Same | JSON/HTML `insulation_construction:pair conflicts and CLI` | Ordinary solder mask and an unqualified coating receive zero credit. Every reduced distance names its qualifying document. |
| Ambiguous shared-reference floorplan rule `ambiguous_ref` | `floorplan_check:Floorplan check lists conflicting UUIDs` | Same | JSON Fault | Reports conflicting footprint UUIDs without applying the ambiguous rule (item 352). |
| Ceramic capacitor flex stress near break line, screw or connector `capacitor-stress` | `assembly_placement_audit:capacitor-stress checks parallel` | Same | JSON/HTML `assembly_placement_audit:capacitor-stress measures screw holes` | Stress risk, not a failure rate; default checks perpendicular two-pad chip capacitors (`>= 45 deg`, item 334). |
| Plated slot drill width and length-to-width ratio `@plated_slots`, `below_min_plated_slot_width`, `below_min_plated_slot_length_ratio` | `fab_profile_audit:fab_profile_audit: plated slot width` | Same | JSON Fault | Straight `G85` and routed `M15..M16/M17` plated drill slots; compound or unknown-plating slots stay unassessed (item 399). |
| Specctra session import compatibility `ses.import_parse_error`, `ses.import_dropped_section`, `ses.import_unsupported_wire`, `ses.import_unsupported_via`, `ses.import_unsupported_resolution`, `ses.import_invalid_identifier` | `ses_import_compat:ses_import_compat: detects syntax errors` | `ses_import_compat:ses_import_compat: clean Altium and Allegro` | JSON `ses_import_compat:ses_import_compat: CLI --check-ses-target` | Checks documented Altium Designer and Cadence Allegro Specctra `.ses` import limits (`live_vendor_verified: false`, item 313). |
| Insulation input `insulation.input-missing` | `insulation:each missing input` | `insulation:a complete record` | JSON/HTML `insulation:the reports print` | Each pair of domains needs a record with ten fields, plus `min_slot_width_mm` when an opening affects creepage. A pair without a record gives no pass. Each mounting hole and each conductive body needs an envelope and a potential. The washer fixture checks both distances at the tolerance limit. |
| Insulation records that disagree `insulation.record-conflict` | `insulation:two records that disagree` | Same | JSON/HTML `insulation:the reports print` | The check selects no value from the two records. A net in two domains gives the same code. |
| Insulation path without a measurement `insulation.not-measured` | `insulation:copper without a measured shape` | Same | JSON/HTML `insulation:the reports print` | Unmeasured copper, inner-layer or intermediate copper, or uncovered surface geometry (missing outline, open `Edge.Cuts`, missing board thickness, overlapping openings, mixed-width cutout, or narrow outer notch) gives an unknown result, never a pass. |
| Copper overlap capacitance `audit_copper_overlap` `@copper_overlap` `copper-overlap.capacitance-exceeded` | `copper_overlap:adding ground copper below a switching gate` | Same | JSON/HTML `copper_overlap:routing plan round-trip and unified JSON/HTML/CLI` | Parallel-plate estimate only. Excludes fringing fields, same-layer edge coupling and via-barrel capacitance. |
| Overlap stackup missing `copper-overlap.stackup-missing` | `copper_overlap:missing stackup thickness or epsilon_r` | Same | JSON/HTML `copper_overlap:routing plan round-trip and unified JSON/HTML/CLI` | Missing dielectric thickness or `epsilon_r` between overlapping layers prevents a pass and never guesses FR-4 defaults. |
| Overlap copper not measured `copper-overlap.not-measured` | `copper_overlap:unfilled zone or absent net` | `copper_overlap:non-overlapping layers` | JSON/HTML `copper_overlap:routing plan round-trip and unified JSON/HTML/CLI` | Unfilled zones or absent nets give unknown unless already-measured copper alone exceeds the limit. |
| Open path through a protection switch `protection_open_normal_path` | `protection_audit:an open normal path` | `protection_audit:a series switch isolates` | JSON/HTML `protection_audit:JSON and HTML reports` | The check needs a required connection in each state. |
| Protection path without sufficient data `protection_unassessed` | `protection_audit:an incomplete switch map` | `protection_audit:a series switch isolates` | JSON `protection_audit:JSON and HTML reports` | An unfilled zone or an unknown shape on a possible path also gives this result. |
| Missing join between separate ground nets `audit_ground_joins` `@ground_joins` `ground_join.missing` | `ground_join_audit:no join reports missing join` | `ground_join_audit:one join passes for 0-ohm` | JSON/HTML `ground_join_audit:CLI JSON and HTML reports` | Without a plan entry the check lists detected joins with no pass or fail verdict. |
| Extra or unpermitted join between separate ground nets `ground_join.extra` | `ground_join_audit:no join reports missing join` | `ground_join_audit:one join passes for 0-ohm` | JSON/HTML `ground_join_audit:CLI JSON and HTML reports` | Counts fitted low-impedance parts, net ties, shield mounting holes and direct copper shorts across each assembly variant. |
| Ground join without sufficient data `ground_join.unassessed` | `ground_join_audit:unassessed when declared ground net` | `ground_join_audit:one join passes for 0-ohm` | JSON `ground_join_audit:CLI JSON and HTML reports` | A missing ground net, duplicate reference or uncertain copper shape gives an unassessed result. |
| Copper reserved for a bypass capacitor | `bypass_reserve:Bypass reservation recovers` | `bypass_reserve:Bypass reservation leaves` | JSON Fault | The plan must set `reserve_before_routing`. The loop length does not give the impedance of the supply. |
| Memory in the supply order model `supply.unsupported_memory` | `pin_voltage_limits:Supply order CLI reports` | `pin_voltage_limits:The latch retains the drive` | JSON Fault | The model supports Boolean latches only. It rejects hysteresis. |
| Wrong boot state `boot.wrong_level` | `pin_voltage_limits:Boot strap internal pull` | `pin_voltage_limits:Boot strap high uses` | JSON Fault | The full voltage interval selects the opposite level. |
| Uncertain boot state `boot.indeterminate` | `pin_voltage_limits:Boot strap variants` | `pin_voltage_limits:Boot strap driver change` | JSON Fault | The driver must stay in one state through both sample boundaries. |
| Input pin voltage `pin_voltage.definite_excess` `pin_voltage.possible_excess` | `pin_voltage_limits:the lower limit decides` | Same | JSON/HTML `pin_voltage_limits:DC cases report` | The check compares declared bounds at 1 µV. It does not simulate a transient. |
| Pin voltage without a result `pin_voltage.unassessed` | `pin_voltage_limits:the unified audit shows` | Same | JSON/HTML Fault | An unassessed check is not a pass. |
| Missing pin voltage data `pin_voltage.drive_path_incomplete` `pin_voltage.drive_state_unknown` `pin_voltage.input_bounds_missing` `pin_voltage.limit_missing` `pin_voltage.limit_source_missing` `pin_voltage.part_not_fitted` `pin_voltage.pull_up_load_unknown` `pin_voltage.reference_missing` `pin_voltage.supply_bounds_missing` `pin_voltage.supply_pin_missing` | `pin_voltage_limits:missing data is never` | `pin_voltage_limits:the lower limit decides` | JSON/HTML `pin_voltage_limits:the case reader` | The report case asserts only the pull-up load reason in JSON and the unassessed code in HTML. |
| Passive capacitor voltage ratio `audit_passive_ratings` `@passive_ratings` `passive_rating.voltage_exceeded` `passive_rating.voltage_margin` | `passive_ratings:capacitor on each side` | Same | JSON/HTML `passive_ratings:unified audit JSON` | The default factor of 2.0 is an assumption with no published source. DC bias capacitance is never extrapolated outside its measured curve. |
| Passive resistor power and inductor current ratios `passive_rating.power_exceeded` `passive_rating.power_margin` `passive_rating.current_exceeded` `passive_rating.current_margin` | `passive_ratings:resistors with known current` | Same | JSON/HTML `passive_ratings:unified audit JSON` | Power and current checks need a known current, operating power, or rail voltage across a resistor, and qualified cached ratings. |
| Passive part with unknown rating or operating point `passive_rating.unknown` | `passive_ratings:unfitted part, missing rating` | `passive_ratings:part between two rails` | JSON/HTML `passive_ratings:unified audit JSON` | A missing or unqualified rating, or an unknown rail voltage or current, gives `unknown` and never `pass`. |
| Plane modes and load step `audit_pdn_cavity` `@pdn_cavity` | `pdn_cavity:A load without a copper path` | `pdn_cavity:Cavity modes, port transfer` | JSON/HTML Clean | The plane mesh can miss features smaller than a cell. The pulse model uses the extracted supply network and an ideal return. |
| Supply rail PDN impedance `audit_pdn_impedance` `@pdn_impedance` | `pdn_impedance:longer mounting track` | `pdn_impedance:single capacitor matches` | JSON/HTML `pdn_impedance:4-layer plane pair` | Relative comparison only with no pass or fail verdict under the item 343 kill criterion. Excludes IC package, on-die capacitance and inductance, and distributed plane modes above the quarter-wave limit. |
| Heatsink contact not confirmed `thermal_contact.unconfirmed` | `thermal_contacts:unconfirmed, gapped` | `thermal_contacts:series resistance chain` | JSON `thermal_contacts:labels, code names` | The contact gives no cooling until the user confirms it. |
| Heatsink contact area and gap `thermal_contact.gap_blocked` `thermal_contact.zero_overlap` `thermal_contact.uncertain_geometry` | `thermal_contacts:unconfirmed, gapped` | `thermal_contacts:series resistance chain` | API Fault | The gap is a declared value. The check does not measure a mechanical model. |
| Partial contact and chassis model `thermal_contact.partial_overlap` `thermal_contact.lumped_chassis_limit` | `thermal_contacts:partial coverage masks` | `thermal_contacts:series resistance chain` | API Fault | One chassis node has no temperature gradient. |
| Heatsink curve range `thermal_contact.curve_extrapolated` | `thermal_contacts:rated curve endpoints` | Same | API Fault | Outside the rated range, the model keeps the resistance of the nearest endpoint. |
| Heatsink number out of range `thermal_contact.invalid_parameter` | `thermal_contacts:wrong units, invalid` | `thermal_contacts:series resistance chain` | JSON `thermal_contacts:labels, code names` | The solver refuses the input and gives no temperature. |
| Heatsink units, airflow and target `thermal_contact.invalid_units` `thermal_contact.airflow_deferred` `thermal_contact.missing_target` | `thermal_contacts:wrong units, invalid` | `thermal_contacts:series resistance chain` | API Fault | The model covers natural convection only. |

### Placement and assembly

| Check and identifiers | Fault | Clean control | Report | Limit |
|---|---|---|---|---|
| Loop area `audit_placement_intent` `@placement_intent` `hot_loop_area` | `placement_intent:Loop area uses` | Same | JSON/HTML `audit_report:Unified reports retain` | Only simple polygons through the specified pads qualify. |
| Order and detour `chain_order` `chain_detour` | `placement_intent:Backtracking` | Same | JSON/HTML `audit_report:Unified reports retain` | A reversal and a lateral detour are independent. |
| Edge distances `crystal_edge` `radio_edge` | `placement_intent:Crystal and radio` | Same | JSON/HTML `audit_report:Unified reports retain` | A crystal has a minimum. A radio has a maximum. |
| Block intrusion `foreign_block_intrusion` | `placement_intent:Hull depth` | Same | JSON/HTML `audit_report:Unified reports retain` | A degenerate hull gives a skipped result. |
| Heat and access `audit_assembly_placement` `@assembly_placement` `solder-heat-near` | `assembly_placement_audit:solder-heat-near reports` | Same | JSON/HTML `assembly_placement_audit:Assembly audit CLI` | The heavy pad area is a proxy for solder heat. |
| Screw access `hole-covered` | `assembly_placement_audit:hole-covered emits` | `board_audit:A module over` | JSON/HTML Clean | An overhang changes the assembly sequence only. |
| Head clearance `hole-head-clear` | `assembly_placement_audit:hole-head-clear checks` | `board_audit:A module over` | JSON/HTML Clean | The drill diameter selects the head allowance. |
| Capacitor orientation `audit_decoupling_cap_orientation` | `board_workflow_checks:orientation check` | Same | API Fault | The check uses the nearest ground target. |
| Spoke capacity | `board_workflow_checks:per-pad solid-connect` | Same | API Fault | The upgrade needs a declared pad current. |
| Sensor separation `audit_imu_spacing` | `board_workflow_checks:IMU distance` | `board_audit:IMU spacing` | API Fault | The limits apply to identified inductors and high-current nets. |
| Opposite face `audit_opposite_side_pth_overlaps` | `board_workflow_checks:opposite-side PTH` | Same | API Fault | The explicit allow list can suppress a collision. |
| Datasheet constraints | `layout_checks:datasheet layout` | Same | API Fault | The source document and page number must accompany the rule. |
| Part rules and utilization `placement.part_rule_violation` `placement.utilization_refuse` `placement.utilization_warn` | `layout_checks:utilization gate` | Same | API Fault | The floorplan needs part constraints and a usable board area. |
| Requirements of the placement and route loop `placement_legality` `unrouted_connection` `drc_violation` | `place_route_loop:a bad placement` | Same | JSON Fault | The internal verifier gives the rule faults. Run KiCad DRC on the final board. |
| Copper and part temperature in the loop `copper_current` `part_thermal` | `place_route_loop:uncorrectable board` | `place_route_loop:self-correcting thermal` | API Fault | The clean control has a limit for the part temperature only. |
| Solver and floorplan in the loop `thermal_dc_solver` | `place_route_loop:thermal runaway` | `place_route_loop:a bad placement` | API Fault | A solver failure gives no temperature. |
| Rules of a floorplan file on a placed board | `floorplan_check:Each rule type has` | Same | JSON `floorplan_check:cli: an impossible part rule` | A rule for an unknown or shared reference has no result. The check does not include inferred blocks. |
| Floorplan input of the loop `floorplan` | `place_route_loop:modes, FloorplanSpec` | `place_route_loop:cutouts, keepouts` | API Fault | The loop stops before the first round. |
| Outline and footprint `no_board_outline` `outside_board_outline` `footprint_keepout_collision` `courtyard_overlap` | `placement_io:placement legality` | Same | API `placement_io:no-outline refusal` | Only the applicable side and keepouts count. |
| Gap rules `audit_placement_rules` `@placement_rules` `courtyard_gap` `edge_gap` `rule_not_evaluated` | `placement_rules:a pair on each side` | Same | JSON/HTML `placement_rules:fixed parts that break` | Only `courtyard_clearance` and `physical_clearance` between courtyards and to `Edge.Cuts`. |
| Placement legality `out_of_bounds` `cutout_collision` `keepout_collision` `hard_fence_violation` `locked_part_moved` `clearance_violation` | `placer:Hard-constraint legality` | `placer:Reference-free coordinate` | JSON Clean | The placement report uses the declared hard constraints. |
| Fence feasibility `contradictory_hard_fences` `fence_outside_outline` `fixed_part_fence_conflict` `member_too_large_for_fence` `overfull_hard_fence` | `placer:Pre-placement floorplan` | `placer:Reference-free coordinate` | JSON Fault | Area alone cannot prove a legal placement. |
| Member resolution `unresolved_glob` `unresolved_group` `unresolved_ref` `unresolved_sheet` | `placer:Pre-placement floorplan` | `placer:Reference-free coordinate` | JSON Fault | An unresolved group has no reliable membership. |
| Edge connector without pads `missing_copper` | `placer:An edge connector to place` | Same | JSON Fault | The check ignores locked connectors, the edge `none`, and in `Missing` mode the parts that are on the board. |
| Connector mating access `audit_connector_mating_access` `@connector_mating` `connector.mating_face_blocked` | `connector_edges:Fixture 3: Narrow slot` | `connector_edges:Fixture 2: Wide notch` | JSON/HTML Fault | Vertical headers, switches, unfitted parts, symmetric bodies, and internal connectors away from the board edge are not checked. |
| Part without a legal position | `placer:The placer report gives` | `placer:A round board takes` | JSON Fault | The report gives a reason in text and no code. The part keeps its input position. |
| Connector on a stated edge | `placer:An automatic connector can` | Same | JSON Fault | An automatic connector can use a different edge. A connector with a stated edge cannot. |
| Decoupling capacitor at its supply pin | `decoupling_placement:gives the reason for a missed limit` | `decoupling_placement:meets each limit on the 3.3 V net` | JSON `cli:--place-decoupling places a capacitor` | The report has the field `decoupling` only with `--place-decoupling on`. It gives reasons in text and no code. A missed limit is not a legality fault. The distance is straight and does not include the return path. |
| Reference designator placement | `designator_placement:dense group without space` | `designator_placement:free part moves designator` | JSON `designator_placement:run without --place` | Runs after `--place` when `--place-designators` is `on` (default). Leaves locked, hidden and unplaceable designators unchanged without shrinking text, and reports dense groups in text with no code. |
| Channel array definition `invalid_channel_array` | `channel_arrays:Hard slots respect` | Same | API Fault | One code covers each reason. The text gives the part and the reason. |
| BOM and variant `audit_assembly_variant` `@assembly_variant` `assembly.alternate` `assembly.duplicate` `assembly.extra` `assembly.fit` `assembly.missing` `assembly.quantity` | `assembly_variant:BOM comparison` | `assembly_variant:Assembly decisions` | JSON/HTML `assembly_variant:The assembly CLI` | The check compares text fields. It cannot prove that an alternate part is equivalent. |
| BOM without sufficient data `assembly.unassessed` | `assembly_variant:Incomplete and ambiguous` | `assembly_variant:Assembly decisions` | JSON Fault | An unassessed part is not a verified part. |
| Regulator feedback `audit_regulator_feedback` `@regulator_feedback` `feedback.fail` `feedback.unknown` | `regulator_feedback:Only the fitted divider` | `regulator_feedback:Divider checks both` | JSON/HTML `regulator_feedback:Assembly reports` | The check uses pad nets and supplied limits. It cannot prove copper continuity. |
| Position file values `audit_pick_and_place` `@pick_and_place` `position.package` `position.side` `position.x` `position.y` `position.rotation` `position.duplicate` | `pick_and_place_audit:Position files use` | Same | JSON/HTML `pick_and_place_audit:Position witnesses` | The tolerance is half of the last printed digit. The check uses the footprint anchor, not the pad center. |
| Position file rows `position.missing` `position.extra` `position.excluded` | `pick_and_place_audit:Each position row` | Same | JSON/HTML `pick_and_place_audit:Position witnesses` | The report case asserts `position.x` only. The export decision comes from the footprint attributes. |
| Unknown position format `position.unassessed` | `pick_and_place_audit:Unknown position` | `pick_and_place_audit:Position files use` | JSON/HTML `pick_and_place_audit:Position witnesses` | The check needs the KiCad header and all seven fields. The report case asserts `position.x` only. |
| Assembly order for a tool `audit_tool_access` `@tool_access` `tool.before` | `tool_access_audit:Vertical access` | Same | JSON/HTML `tool_access_audit:Tool reports` | The code gives an order constraint. It is not a fault. |
| Impossible assembly order `tool.cycle` | `tool_access_audit:Vertical access` | Same | JSON/HTML `tool_access_audit:Tool access gives no` | The check examines vertical access only. |
| Fixed body in the tool path `tool.fixed` | `tool_access_audit:Fixed bodies` | Same | JSON Fault | Each part needs a declared outline and height. |
| Tool access without sufficient data `tool.unassessed` | `tool_access_audit:Tool access requires` | `tool_access_audit:Vertical access` | JSON/HTML `tool_access_audit:Tool access gives no` | The check needs the tool radius, gap, tip and pickup point. |
| Pin 1 marker `audit_semantic_silkscreen` `@semantic_silkscreen` `HiddenPin1Marker` `MissingPin1Marker` `MisplacedPin1Marker` | `semantic_silkscreen:QFN/IC pin-1` | Same | JSON/HTML `semantic_silkscreen:JSON, HTML, board_audit` | The report case asserts the hidden marker only. |
| Polarity label `PolarityLabelMismatch` | `semantic_silkscreen:front-side power connector` | Same | JSON/HTML `semantic_silkscreen:JSON, HTML, board_audit` | A label at almost equal distances from two pads stays unassessed. |

### Manufacture and conversion

| Check and identifiers | Fault | Clean control | Report | Limit |
|---|---|---|---|---|
| Fabricator selection `dru.fab_profile_layer_mismatch` `dru.fab_profile_unknown` `dru.fab_profile_unsupported_layers` | `layout_checks:fab profile layer gate` | Same | API `fab_profile_audit:CLI --fab-profile` | The catalog has a finite set of layer counts. The audit uses `2026-standard-multilayer` for a count other than 2, 4 or 6, and the report gives that name. A board with 1 layer or no layer list counts as 2 layers. |
| Drill range `audit_fab_drills` `fab-rules.min-drill` `min_drill` `pth_pad` `npth_pad` `via` | `audit_report:Unified reports separate` | Same | JSON/HTML Fault | A drill limit alone gives no ring width. |
| Maximum hole `fab-rules.max-drill` `max_drill` | `audit_report:read-only unified` | `audit_report:Unified reports separate` | JSON/HTML Fault | The diameter limit applies to holes on the input board. |
| Depth and inside radius `audit_inside_corners` `@inside_corners` `fab-rules.max-drill-aspect` `fab-rules.min-inside-radius` | `audit_report:Fabrication advice` | `audit_report:Inside corners` | JSON/HTML Fault | A missing depth, an open contour or a Bezier curve limits the result. |
| Pins without a connection `audit_open_pins` `@open_pins` `pin.open_input` | `open_pin_audit:An open amplifier input` | Same | JSON/HTML `open_pin_audit:Open pin reports keep` | The check needs the pin types in the board file. It does not read the copper, and it cannot know if the data sheet lets an input stay open. |
| Open pin that can drive `pin.open_output` `pin.missing_number` | `open_pin_audit:Only an open input` | `open_pin_audit:A no-connect mark` | JSON/HTML `open_pin_audit:Open pin reports keep` | This is a note. A passive pin gives no message. `pin.missing_number` flags each typed copper pad without a pin number (`open_pin_audit:Each typed copper pad without a number`). |
| Hard limits `audit_board_fab_profile` `@fab_profile` `@hard_limit_findings` `below_min_pth_annular_ring` `below_min_surface_pad_width` `below_min_via_drill` `below_min_via_pad` | `audit_report:Unified reports separate` | Same | JSON/HTML Fault | Use the actual service limits before release. Dated surface-pad limits check both axes after rotation (`fab_profile_audit:Dated surface-pad limits`). |
| Weighted copper and mask rules `audit_weighted_fab_profile` `@fab_weight_mask` `below_recommended_pth_annular_ring` `below_recommended_pth_to_copper_outer` `below_recommended_via_annular_ring` `below_recommended_track_width` `below_recommended_copper_spacing` `below_recommended_mask_bridge` | `fab_weight_mask_rules:150 um width` | `fab_weight_mask_rules:only a minimum breach` | JSON `fab_weight_mask_rules:CLI no-stackup override` | Selects exact starting foil and solder mask limits. Mixed stackup limits remain incomplete. |
| Fabrication price-class limits `audit_fab_price_tier` | `fab_price_tier:One small drill identifies` | `fab_price_tier:Tier limits include equality` | JSON Fault | Lists each feature that forces a higher fabrication tier and its change count, without prices. |
| Touching copper `copper_touching` | `fab_board_limits:a net tie joins only` | Same | API Fault | Distinct nets with zero gap fail as touching copper unless joined by a net tie. |
| Plated through-hole barrel current `dc.pth_barrel_current` | `via_current:A component barrel carries` | Same | JSON `via_current:The strict check includes` | Checks component PTH barrel current between adjacent layers using IPC-2152 limits. |
| Block floorplan hard fence overlaps `cutout_overlap` `keepout_overlap` | `block_floorplan:locked connector never moves` | Same | API Fault | Rejects block fences that intersect board cutouts or placement keepouts. |
| Assembler package-pair gaps `audit_assembler_gaps` | `assembler_gap_audit:Assembler package limits distinguish` | Same | JSON `assembler_gap_audit:Assembler audit leaves` | Opt-in package-pair side and end clearances using fabrication outlines. |
| Rigid-flex bend, stiffener and coverlay rules `audit_rigid_flex` `audit_rigid_flex_file` | `rigid_flex_audit:Bend angle, corners` | `rigid_flex_audit:Rigid-flex sidecar keeps` | API Fault | Checks rigid islands, flex tails, bend zones and coverlay alignment from a sidecar specification. |
| Mechanical enclosure and 3D clearance `audit_mech` | `library_mech_audit:Assembly clearance gives` | Same | API Fault | Measures exact face-to-face Euclidean clearances and signed penetrations. |
| Plug insertion transit and cable bend radius `audit_plug_cable` | `plug_cable_transit:A clear seat cannot hide` | `plug_cable_transit:A clear assembly gives` | API Fault | Sweeps rigid plug translation and circular-arc cable bend radii. |
| Physical test-probe access `audit_test_access` `@test_access` | `test_access_audit:Fixture pitch applies` | `test_access_audit:A do_not_probe name` | API Fault | Reports physical probe access only against fixture pitch, body height and mask openings. |
| Inspection before bond burial `audit_bond_burial` | `bond_burial_gate:Bond burial separates a benign void` | Same | JSON `bond_burial_gate:Bond burial yields identical JSON` | The gate checks a fixed schedule. The eight witness coupons use synthetic section data. Physical validation remains open. |
| Combined BSDL, ICT, flying-probe and assembly DFT coverage `audit_dft_coverage` `@dft_coverage` | `dft_coverage:BSDL refuses incomplete` | `dft_coverage:DFT counts recorded detections` | API Clean | Binds scan cells, conical probe access and assembly faults to the fitted reference and board revision. |
| Physical nozzle pickup points `audit_nozzle_pickup` | `nozzle_pickup_audit:Nozzle contact includes` | Same | API Fault | Checks physical vacuum-nozzle contact against package body voids, tall features and tolerances. |
| Solder-mask registration, stencil transfer and thermal asymmetry `audit_solder` | `dfa_solder_audit:Solder mask keeps the limiting` | Same | API Fault | Checks mask webs, stencil wall ratios, wave-solder shadows and passive pad thermal balance without default limits. |
| Ordered rigid-flex fold sequences `audit_rigid_flex_folds` | `rigid_flex_folds:Negative half turn checks` | `rigid_flex_folds:Fold order changes` | API Fault | Checks static and swept 3D clearances in fold order and distinguishes missing geometry from budget limits. |
| Multi-board connector mates and stack clearances `audit_multiboard` `invalid_manifest` `missing_data` | `multiboard:Reversed keys and swapped` | `multiboard:Mezzanine reports the same` | API Clean | Checks connector pin maps, keying, spacer engagement and rigid-loop closure; missing geometry stays unassessed. |
| Copper void limits `audit_zone_voids` | `zone_void_audit:Swapping unequal voids` | `zone_void_audit:Void exceptions cannot relax` | API Fault | Checks saved zone fill voids against per-layer and object limits; unverified or obsolete fills stay unassessed. |
| Offline project resource transfer `audit_project_resources` | `project_resources:A missing asset cannot borrow` | `project_resources:An approved project reopens` | API Clean | Checks that every required project resource is local, byte-identical and independent of external paths. |
| Keyed programming and recovery access `audit_prog_recovery_access` | `prog_recovery_access:Every contact must fit` | `prog_recovery_access:A keyed bottom fixture` | API Fault | Checks straight-line fixture, connector and control access per assembly variant. |
| Antenna keepout and RF feed reference `audit_antenna_feed` | `antenna_feed_audit:locate ground and edge` | `antenna_feed_audit:symmetric bare 50 ohm` | API Fault | Checks keepout intrusions, reference breaks and 2D electrostatic feed impedance. |
| Text and drawing collisions `audit_text_collisions` `audit_sheet` | `text_collision_audit:a vertical value crosses` | `text_collision_audit:exact pen gap` | API Fault | Checks rendered stroke boxes for schematic sheets and fabrication text on the same face. |
| Ring of an oval hole, a rotated pad and an offset hole | `fab_board_limits:the ring of a component hole` | Same | JSON `audit_report:Unified reports separate` | The check does not measure a custom pad with more than one shape if no single shape gives the ring. The report lists the pad. |
| Board copper limits `below_min_track_width` `below_min_via_annular_ring` `copper_to_board_edge` `@track_widths_checked` `@spacing_objects_checked` `@board_edges_checked` | `fab_board_limits:a board below four profile limits` | `fab_board_limits:each limit has a pass side` | JSON/HTML Fault | The checks use nominal shapes. They do not measure the copper width in zones, teardrops and pad necks. A board with 1 copper layer has no ring limit, and the report says so. Two pads with the same number and different nets give no fault if the gap is above the limit. The edge check does not compare copper with a Bezier curve, and the report lists each one. |
| Board copper spacing | `fab_board_limits:spacing uses the exact copper` | Same | JSON `fab_board_limits:a board below four profile limits` | The check includes tracks, arcs, vias, pads and filled zones. It does not include copper graphics and text, zones without a saved fill or pads and vias with a padstack. |
| Process conditions `@layer_mismatch` `@copper_mismatch` `@drill_mismatch` `@copper_assumed` | `fab_board_limits:a selected profile refuses` | `fab_board_limits:two-layer copper weight boundaries` | JSON/HTML Fault | A known copper mismatch skips the affected limits. Missing thickness leaves the weight assumed. |
| Unconfirmed board limits `@unverified_board_limits` | `fab_board_limits:selected unverified geometry` | Same | JSON/HTML Fault | An explicit board audit needs confirmed HDI width and gap limits and the four-layer OSH Park via clearance to inner copper where applicable. |
| Limits without a check `@limits_not_checked` | `fab_board_limits:copper that the audit does not check` | `fab_board_limits:a limit without a value` | JSON/HTML Fault | The board file does not identify V-cut edges, so the audit never compares copper with the V-cut limit. |
| User-supplied fabrication limit files and explicit unchecked limits | `fab_profile_audit:CLI --fab-limits-file audits boards` | `fab_profile_audit:unchecked_limits is explicit` | JSON/HTML Fault | Strict JSON with explicit mm or um units; reports label source as user-supplied and list every omitted or unconfirmed limit in unchecked_limits (item 414). |
| Via separation `via_to_via` | `board_audit:A module over` | Same | JSON/HTML Fault | Only overlapping drill spans count. |
| Hole walls `pth_to_hole` `pth_to_copper_outer` `pth_to_copper_inner` `npth_to_copper` `via_to_copper` | `fab_profile_audit:native KiCad hole` | Same | JSON/HTML `audit_report:Unified reports separate` | The outer and inner layers have different limits. |
| Copper arc against a hole, a via or copper | `arc_chord_error:Audits fail an arc` | Same | API Fault | The clearance tests use the exact arc or a chord that includes the chord error. The case covers the board grade and the fabrication, hygiene and sliver checks. |
| Process cost `@surcharge_findings` `small_via_surcharge` `filled_capped_via_required` | `fab_profile_audit:small_via_surcharge` | `fab_profile_audit:native KiCad hole` | JSON/HTML `audit_report:Rail and process` | A surcharge does not give a price. |
| Via type that the profile does not offer `@via_protection_checked` `@via_protection_findings` `@via_protection_types` `via_protection_not_offered` | `via_protection:The profile audit names` | Same | JSON/HTML Fault | Gerber and drill files carry no via type, so their audit does not make this check. |
| Via type without a dated source `@via_protection_confirmed` `@via_protection_source` `via_protection_not_confirmed` | `via_protection:A profile without a dated` | Same | JSON/HTML Fault | One finding covers all vias of one type. Ask the supplier before release. |
| Via in a soldered pad `via_in_pad_not_permitted` | `via_protection:The profile audit names` | Same | JSON/HTML Fault | Only type VII is permitted. The profile must also offer it. |
| Via type that the output board loses `via_protection_dropped` | `via_protection:A lost via protection` | Same | JSON `via_protection:The CLI keeps` | The check compares each input via with the output via at the same net, place and layers. |
| Via type that a session file cannot carry `via_protection_not_carried` | `via_protection:A lost via protection` | Same | JSON `via_protection:The CLI keeps` | A via with the board default loses nothing. Write the board with `--pcb-out` to keep the type. |
| New via in a pad | `via_protection:A fabrication profile keeps` | Same | API Fault | The router and its verifier apply this rule only with `--fab-profile`. |
| Gerber clearance and erosion `audit_gerber_fab_profile` `@eroded_connectivity` `copper_spacing_violation` `fragile_sliver_connection` | `fab_profile_audit:native hard drill` | `fab_profile_audit:sliver bridge fails` | JSON `py/fab_sliver_190:five_mutation` | A width erosion check cannot predict etch yield. |
| Gerber layer storage and drill contact `audit_gerber_with_connectivity` | `gerber_reader:A dense back layer` | `fab_profile_audit:Plated drills and slots` | JSON Clean | Temporary edges must fit the remaining primitive budget. The reader keeps stack order and rejects a zero drill diameter even if the export rounded it to zero. |
| Wide track in the erosion check | `fab_profile_audit:sliver bridge fails` | `fab_profile_audit:erosion does not cut` | API Fault | The clean control has a track of 432 µm and a limit of 90 µm. |
| Gerber shorts and opens | `py/fab_output_check:fault_1_deliberate` | `py/fab_output_check:clean_two_net` | JSON Fault | The IPC-D-356 reference must correspond to this job. |
| Missing plated drill | `py/fab_output_check:fault_2_missing` | `py/fab_output_check:clean_two_net` | API Fault | The open depends on the plated layer span. |
| Drill registration and annulus | `py/fab_output_check:fault_4_shifted` | `py/fab_output_check:clean_two_net` | API `py/fab_output_check:fault_3_severed` | A missing plated hit can also cause an open. |
| Gerber attributes | `py/fab_output_check:fault_5_mislabelled` | `py/fab_output_check:clean_two_net` | JSON Fault | Net labels cannot repair copper. |
| Bridge between unassigned pins | `py/fab_output_check:item318_two_nc_pads_bridged` | `py/fab_output_check:item318_named_net_control` | JSON Fault | The short kind is `unassigned_pin_short`. Vias, unplated holes, duplicate observations and repeated pad numbers on one non-truncated annotated part do not count as extra pins. |
| Unassigned pins without a clear identity | `py/fab_output_check:item318_ambiguous_unassigned_pins` | `py/fab_output_check:item318_named_net_control` | JSON Fault | The code is `unassigned_pin_ambiguous`. Missing references, missing pin numbers on a shared reference, placeholder references or field-width collisions withhold a pass instead of passing or fabricating a short. |
| Release package against its manifest | `py/release_manifest:removed_file` | `py/release_manifest:correct_package` | JSON `py/release_manifest:write_then_check` | The codes are `release.manifest_missing`, `release.manifest_invalid`, `release.file_missing`, `release.file_changed`, `release.file_unlisted` and `release.file_unreadable`. A hash shows a change. It does not show that the design is correct. |
| Release drill files against the netlist | `py/release_manifest:moved_drill_hit` | `py/release_manifest:correct_package` | JSON `py/release_manifest:write_then_check` | The codes are `release.drill_hit_mismatch` and `release.drill_tool_mismatch`. The report case covers the tool of a changed file only. |
| Release revision, layers and outline | `py/release_manifest:files_from_another_revision` | `py/release_manifest:correct_package` | JSON `py/release_manifest:write_then_check` | The codes are `release.revision_mismatch`, `release.layer_count_mismatch`, `release.file_purpose_mismatch` and `release.outline_mismatch`. The report case covers the outline only. |
| Board feature that no release file carries | `py/release_manifest:default_formats_lose` | `py/release_manifest:via_protection_files_carry` | API `py/release_manifest:lost_intent_stops` | The code is `release.lost_intent`. The user can accept a loss. No KiCad file carries each type of backdrill, microvia or countersink. |
| Files of a review record | `py/review_record:file_that_changed` | `py/review_record:record_fits_its_schema` | JSON Clean | The tool stops if a file of the run changed. The record does not approve the board. |
| Net result in a review record | `py/review_record:net_that_only_the_router` | `py/review_record:each_net_has` | API Fault | A net is open if the router or KiCad finds it open. A list that KiCad cut gives `not checked`. |
| Schematic parity | `py/schematic_parity:mocked_kicad_cli` | Same | JSON Fault | The offline case uses a simulated CLI. Unsupported headers cause a refusal. |
| Stitch clearance | `board_workflow_checks:stitching clearances` | Same | API `layout_checks:auto ground stitching` | The chosen pitch does not ensure a continuous fence. |
| Zone diagnostic location | `board_workflow_checks:zone violations localize` | Same | API Fault | The nearest pad gives an approximate location. |
| Zone inventory and shape `audit_zone_conversion_parity` `@zone_signature` `zone_extra` `zone_missing` `layers_changed` `layers_dropped` `outline_changed` | `zone_signature:drift detection` | `zone_signature:multilayer round-trip` | JSON Fault | A signature records conversion differences only. |
| Saved zone fill consistency `@zone_fill_check` | `zone_fill_check:Old zone fill touching` | `zone_fill_check:Same-net copper, keepout` | JSON `zone_fill_check:audit_board, diff_pair_inspector` | Checks saved zone fill polygons against tracks, arcs, vias, pads, and other-net fills using exact integer geometry. Missing fills warn and do not substitute for a KiCad refill. |
| Zone settings and fill `connect_pads_changed` `priority_changed` `settings_changed` `filled_area_drift` `pad_contact_drift` | `zone_signature:drift detection` | `zone_signature:multilayer round-trip` | JSON Fault | Fill parity needs actual polygons. |
| Session file refused for inspection data `ses.inspection_only` | `cross_format:headless CLI routes` | Same | JSON Fault | Raw Gerber files need a supplement. |
| Session file refused or not readable `ses.stale_supplement` `ses.unsupported_constraint` `ses.unsupported_via` `ses.invalid_identifier` `ses.lossy_mapping` `ses.parse_error` | `cross_format:negative fault injection` | `cross_format:headless CLI routes` | API Fault | The parse case supplies a defective text. The command line does not make this fault. |
| Session clearance broken by rounding or arc chords `ses.clearance_broken` | `free_angle_formats:SES writer refuses rounding` | `free_angle_formats:10-angle and 3-arc fixture survives` | API Fault | Checks only pairs that are legal before session serialization. |
| Thermal relief and copper floor | `board_workflow_checks:min_resolved_spokes` | `board_workflow_checks:copper-weight-derived` | API `board_workflow_checks:thru_hole_only routing` | A pad rule can override the zone default. |
| Drill pairs and spans `invalid_rule` `invalid_span` `invalid_padstack` `forbidden_layer_jump` `forbidden_drill_pair` `via_diameter_too_small` `via_drill_too_small` | `via_spans:backdrill, max stub` | `via_spans:DrillPairRule micro` | API Fault | The validator returns issues before a route. |
| Microvias `microvia_stack_depth` `microvia_stack_forbidden` `microvia_stagger` | `via_spans:stacked vs staggered` | Same | API Fault | Stack depth and stagger use the selected process. |
| Via in pad `via_in_pad` | `via_spans:policy enforces global` | Same | API Fault | The result depends on the via cap policy. |
| Native via stubs `audit_via_stubs` `@via_stubs` | `via_stubs:Via ends use` | `via_stubs:Via contacts include` | JSON/HTML Fault | The quarter-wave estimate needs the dielectric constant of each ply in the stub. |
| Panel features and copper conflicts `audit_panel` `@panel` | `panel:Panel reports keep all three J3 conflicts` | `panel:A panel audit is optional` | JSON/HTML Fault | Checks only when a panel specification is given. Unsupported copper geometry is named in `unchecked`. |
| Copper density and opposite layers `audit_copper_density` `@copper_density` | `copper_density:Density flags unequal cells` | `copper_density:Density is advisory` | JSON/HTML Clean | Advisory review aid without a user density profile. Requires saved zone fill and a closed board outline. |
| Track entry at both pads of small passive parts `audit_passive_entries` `@passive_entry` | `passive_entry_audit:The process profile sets a strict width ratio` | `passive_entry_audit:Passive entry uses the body` | JSON/HTML Fault | Checks two-pad passive parts up to the body limit. Unsupported pad shapes are counted in `unsupported_pads`. |
| Backdrill `backdrill_cuts_copper` `backdrill_forbidden` `invalid_backdrill` `stub_length` `stub_span` | `via_spans:backdrill, max stub` | `board_audit:limits of the electrical` | API Fault | The validator uses a mean dielectric thickness. |
| Teardrop clearance `clearance_board_edge` `clearance_foreign_pad` `clearance_foreign_track` `clearance_foreign_via` `clearance_foreign_zone` `clearance_graphic_copper` `clearance_hole` `clearance_keepout` | `teardrops:exact-clearance guard` | `teardrops:deterministic pad` | JSON `teardrops:Deterministic schema` | A refusal skips the candidate only. |
| Teardrop eligibility `pad` `tee` `width_change` `disabled` `existing_teardrop` `filter_ratio` `invalid_geometry` `too_short` `unsupported_custom_rule` | `teardrops:locked footprints` | `teardrops:deterministic pad` | JSON `teardrops:Deterministic schema` | Unsupported rules prevent a safe edit. |

### Input, preflight and provenance

| Check and identifiers | Fault | Clean control | Report | Limit |
|---|---|---|---|---|
| Board data `input.fills` `input.geometry` `input.locks` `input.materials` `input.nets` `input.spans` `input.units` | `board_input:native positions` | `board_input:native records` | JSON `cli:preserve DSN eligibility` | A missing fact disables the operations that need it. |
| Read and verify `input.invalid` `input.read` `verify.input` | `cli:input errors identify` | `cli:a clean preflight` | JSON Fault | The reader can fail before an audit. |
| Write and operation `operation.failed` `output.write` | `cli:report only the files` | `cli:routes a board, writes` | JSON Fault | A partial write report lists completed outputs only. |
| Output clearance broken by format rounding `output.clearance_broken` | `free_angle_formats:KiCad PCB writer refuses` | `free_angle_formats:10-angle and 3-arc fixture survives` | API Fault | Applies when `enforce_min_clearance_um` is set on `KiCadEditSet` or during Gerber read-back checks. |
| Geometry and rules `preflight.annular` `preflight.courtyard` `preflight.outline` `preflight.rules` `preflight.stack` | `cli:each input fault` | `cli:a clean preflight` | JSON `cli:preflight reports all` | These checks precede routing. |
| Connectivity and utilization `preflight.pad-count` `preflight.parity` `preflight.unconnected-pin` `preflight.utilisation` | `cli:each input fault` | `cli:a clean preflight` | JSON Fault | These checks need input nets and pins. |
| Editor lock `preflight.editor-lock` | `board_workflow_checks:preflight.editor-lock` | Same | JSON `py/board_workflow_checks_126:cli_editor_lock` | A lock file prevents a native write. |
| Board identity `verdict.board_digest_mismatch` | `layout_checks:2-layer return-path` | Same | JSON Fault | A digest identifies the board bytes only. |
| Parts against the input board `referee.component_missing` `referee.component_extra` `referee.duplicate_reference` `referee.copper_layer_count` | `input_referee:component set` | `input_referee:clean placed` | API Fault | The check compares two board files. It does not find a fault that is in both files. |
| Pads against the input board `referee.pad_missing` `referee.pad_extra` `referee.pad_pose_mismatch` `referee.pad_shape` `referee.pad_size` `referee.pad_corner_radius` `referee.pad_drill` `referee.pad_plating` `referee.pad_layers` `referee.footprint_mirrored` `referee.assembly_side_violation` | `input_referee:pad deletion` | `input_referee:clean placed` | API `input_referee:standalone downgrade` | The report case asserts `referee.pad_drill` on the console only. |
| Courtyards against the input board `referee.courtyard_deleted` `referee.courtyard_shrunk` `referee.courtyard_overlap` | `input_referee:courtyard deletion` | `input_referee:clean placed` | API Fault | Courtyards that touch are permitted. |
| Fixed parts and board edge `referee.locked_part_moved` `referee.outline_changed` `referee.cutout_changed` | `input_referee:locked component poses` | `input_referee:clean placed` | API Fault | A move of 10 µm or 0.05° is permitted. |
| Nets against the input board `referee.net_partition_changed` `referee.eco_invalid` | `input_referee:netlist partition` | Same | API Fault | An ECO file can permit a swap. The check does not prove that the swap is correct for the circuit. |
| Zones against the input board `referee.zone_semantic_drift` | `zone_signature:drift detection` | `zone_signature:multilayer round-trip` | JSON Fault | The JSON assertion covers the type of drift. The code is asserted in memory and on the console. |
| Moves outside a swap contract `swap.outside_contract` `swap.crosses_groups` `swap.channel_split` `swap.pair_split` `swap.role_changed` `swap.polarity_reversed` | `swap_contract:each illegal move` | `swap_contract:only the legal swap` | JSON `swap_contract:--swap-contract checks` | The report case asserts `swap.crosses_groups` only. The user declares the contract, and the check does not compare it with a data sheet. |
| Shared-pin and unequal-channel moves `swap.shared_pin_moved` `swap.channel_unequal` | `channel_swap:refuses half-channel` | `channel_swap:legal complete-channel swap` | JSON `channel_swap:--swap-channels verifies` | The user declares `shared_pins`, `equal` and `class` in the contract; the check does not verify them against a data sheet. |
| Swap that loses or copies a net `swap.not_permutation` | `swap_contract:moves that lose` | `swap_contract:only the legal swap` | API Fault | The check compares pads. It does not examine the copper. |
| Contract pad not on the board `swap.pad_missing` `swap.pad_ambiguous` | `swap_contract:each contract pad` | Same | API Fault | Two pads with one number and one net are permitted. |
| Inverse of a swap `swap.inverse_failed` | `swap_contract:the JSON record escapes` | `swap_contract:the record and its inverse` | JSON Fault | **Test gap.** No input can cause this refusal, because the earlier checks accept complete permutations only. The fault case writes a record made by hand. It does not test the comparison. |
| Net class pattern without a net `preflight.unmatched-netclass-pattern` | `rule_coverage:NVMe slash mismatch` | `rule_coverage:clean project yields` | JSON/HTML `rule_coverage:HTML escapes names` | The check compares names. A match does not prove that the rule is correct. |
| Differential pair recognition | `py/check_diff_pairs:all_conventions_and_explicit_intent` | Same | JSON Fault | KiCad 10.0.9 checks the exact names on private tracks. The scope result applies only to the test tracks on F.Cu. |
| Custom rule selector without a net `preflight.unmatched-dru-selector` `net_name` `net_class` `diff_pair` | `rule_coverage:dead .kicad_dru` | `rule_coverage:clean project yields` | JSON Fault | The last three identifiers give the type of selector. |
| Custom rules that a job does not apply (member kicad_rules) | `kicad_rule_support:the reports name a rule that no stage applies` | `kicad_rule_support:a board without a rule file` | JSON/HTML `kicad_rule_support:the reports name a rule that no stage applies` | The report compares rule types, arguments and object types with a table. It does not check the board against an ignored rule. |
| Hidden pattern and unused class `@rule_coverage` `rule_coverage.shadowed-netclass-pattern` `rule_coverage.unused-net-class` | `rule_coverage:warnings alone preserve` | `rule_coverage:clean project yields` | JSON Fault | These warnings do not change the preflight result. |
| Footprint and pad clearance overrides lost on a standard DSN `preflight.dsn-clearance-override` | `rule_coverage:Item 235: preflight reports` | Same | JSON Fault | These warnings do not change the preflight result. Pass `--pcb-in` or export `HR_PAD_V1` records to enforce each override. |
| HDI buildup, microvia geometry and Class 3 lamination evidence `audit_pcb_hdi` `asymmetric_stackup` `impossible_drill_span` `incomplete_profile` `incomplete_stackup` `interface_net_mismatch` `invalid_buildup` `invalid_via_geometry` `no_microvias` `overlapping_drills` `stagger_pitch` `unknown_via_override` `vippo_cap` | `hdi_lamination:Profile and process measurements` | `hdi_lamination:Class 3 signoff binds` | JSON `hdi_lamination:Coupon JSON preserves` | Requires complete ply data and dated coupon signoff for stacked or buried interfaces; never assumes automatic Class 3 qualification. |
| Board cavities, embedded passives, copper coins and IMS withstand `floor_depth_mm` `power_w_per_mm2` `breakdown_v` `missing_boundary` | `board_cavities_inlays:Recess checks each milled layer` | `board_cavities_inlays:A 12 W device has an explicit` | JSON `board_cavities_inlays:Construction report is strict` | Checks milled cavity depths, embedded resistor power density, IMS dielectric breakdown and thermal boundary presence; missing boundary data fails closed. |
| Fabrication padstack library, lands, openings and edge plating `pad.identity` `pad.layer` `pad.layers` `pad.shape` `pad.thermal` `pad.opening` `edge` `library` | `fab_padstack:Invalid fabrication inputs never` | `fab_padstack:Fabrication padstack schedule retains` | API Fault | Refuses partial CAM artefacts when padstack identities, layer indices, openings, edge-plating spans or library heights are invalid. |
| Dual-limit thermal relief spoke starvation `audit_thermal_spoke_starvation` | `dual_limit_drc:Cached thermal contacts cover` | `dual_limit_drc:Track exits count once` | API Fault | Evaluates cached zone copper contacts and distinct track exits per pad; uncached fills remain unassessed instead of passing. |
| Reliability preflight: crystal margin, power/signal network, hot-plug and silicon errata `audit_crystal` `audit_network` `audit_hotplug` `audit_errata` | `reliability_preflight_audit:Crystal startup, load and drive` | `reliability_preflight_audit:Local errata bind exact silicon` | JSON `reliability_preflight_audit:Single offline report preserves` | Missing crystal, network, hot-plug or silicon revision data fails closed without default assumptions; live hot-plug simulation requires local `ngspice`. |
| Schematic electrical intent advisor `audit_schematic` | `ai_schematic_copilot:Open drain limits use rise time` | `ai_schematic_copilot:Divider audit checks the actual` | API Fault | Audits open-drain pull-ups, bypass placement, divider ratios and drive paths against live schematic contacts; unknown limits produce advice only. |
| Offline BOM datasheet pin-count and rating audit `pin_count_mismatch` | `native_pdf_datasheet:Offline BOM audit retains` | Same | API Fault | Compares observed component pin counts and connected rails against locally extracted PDF datasheet tables; scanned or missing sheets fail closed. |
| Local datasheet PDF RAG ingestion diagnostics `encrypted_pdf` `invalid_pdf` `pdf_limit_exceeded` `truncated_pdf` `unsupported_pdf` | `ai_datasheet_rag_bboxes:No fabricated pins for invisible` | `ai_datasheet_rag_bboxes:Compressed pages, text matrices` | API Fault | Refuses encrypted, truncated, oversized or malformed local PDF datasheets without fabricating pin or rating rows. |
| Multi-domain back-powering and clamp leakage `backpower.abs_max_exceeded` `backpower.bus_held_low` `backpower.discharge_leak` `backpower.drive_low_short` `backpower.reset_hold_prevented` `backpower.unassessed` | `phase_cn_power_protection:792 shared discharge` | `phase_cn_power_protection:792 fixed ratings` | API Fault | Checks cross-domain clamp paths, discharge leakage and POR hold margins; missing pin ratings stay unassessed. |
| Hardware-firmware pin binding, back-power clamp and boot straps `backpower.clamp` `binding.unassessed` `boot.strap` | `phase_cp_hw_fw_bringup:CP distinguishes supply-relative clamps` | `phase_cp_hw_fw_bringup:CP reads six local pin formats` | API Fault | Audits MCU pinout bindings, supply-relative clamp paths and reset boot-strap polarity; unindexed targets fail closed. |
| Connector ESD shell grounding and discharge corridor `audit_shell` `emc.esd_return_crosses_sensitive_ic` `emc.shell_floating` `emc.shell_rc_cap_overvoltage` `emc.shell_single_tab` | `phase_cn_emc_pdn_magnetics:795 delivered contact charge` | `phase_cn_emc_pdn_magnetics:795 distributed sheet` | API Fault | Models contact ESD charge distribution, shell tab inductance and RC termination capacitor voltage stress. |
| Inductor stray near-field and ferrite bead bias `audit_bead` `audit_spiral` | `phase_cn_emc_pdn_magnetics:798 signed loop` | `phase_cn_emc_pdn_magnetics:798 only qualified impedance` | API Fault | Evaluates spiral/inductor near-field coupling and DC-bias-qualified ferrite bead impedance without extrapolating unqualified curves. |
| Feedthrough capacitor ESL and return vias `audit_feedthrough` | `phase_cn_emc_pdn_magnetics:800 native cut trace` | `phase_cn_emc_pdn_magnetics:800 uncut copper` | API Fault | Measures feedthrough cut-trace geometry, shared return vias and nodal transfer impedance. |
| High-speed USB4 channel reach, ESD/CMC and MIPI C-PHY trios `audit_reach` `si.cmc_mode_conversion` `si.cmc_third_harmonic` `si.esd_capacitance` `si.snapback_latch` `si.trio_impedance` `si.trio_return` `si.trio_skew` `si.trio_spacing` `si.usb4_redriver_last_before_port` `si.usb4_retimer_limit` | `phase_cn_hs_rf_thermal:801 USB4 budget` | `phase_cn_hs_rf_thermal:806 six states` | API Fault | Enforces USB4 retimer/redriver topology, ESD Cj/snapback, choke third-harmonic/mode-conversion and C-PHY trio rules. |
| RF feed network and power-over-coax bias tee `audit_feed` `audit_poc` | `phase_cn_hs_rf_thermal:803 tee power split` | `phase_cn_hs_rf_thermal:804 two-ended through` | API Fault | Evaluates RF feed tees, quarter-wave stubs and PoC choke isolation against measured bias data. |
| Specialty solderability and solid-pad thermal relief `audit_tag` `assembly.solid_pad_unsolderable` | `phase_cn_hs_rf_thermal:805 liquidus crossing` | `phase_cn_hs_rf_thermal:805 high barrel conductance` | API Fault | Checks plated barrel thermal conductance and solid-pad solderability during rework and wave soldering. |
| Open-drain bus, optocoupler saturation and zero-ohm jumper rating `audit_bus` `audit_opto` `audit_jumper` | `phase_cn_sensing_leakage:Open-drain rise` | `phase_cn_sensing_leakage:Optical saturation` | API Fault | Verifies open-drain rise/sink margins, optocoupler CTR saturation and rated zero-ohm jumper dissipation. |
| I2C pull-ups and I3C drive states `audit_two_wire_bus` | `support_circuit_audit:I3C detects a drive conflict` | `support_circuit_audit:I2C checks both limits` | API Fault | Check the pull-up against both resistance limits. Reject drive conflicts and clock pulses that the legacy filter can pass. |
| Optocoupler aging `audit_optocoupler` | `support_circuit_audit:An aged optocoupler` | Same | API Fault | At 50% LED loss, the 1 kΩ load prevents saturation. The 10 kΩ load permits saturation if the rise time meets the limit. |
| Versioned fabrication process profile provenance `audit_process_profile` | `item263_process_profile_provenance:A micron either side` | `item263_process_profile_provenance:All service and reference profiles` | JSON `item263_process_profile_provenance:JSON and text contain` | Requires dated supplier URLs and confirmed applicability conditions before clearing a fabrication limit. |
| Regional rigid-flex stackup and live SI transitions `audit_regional_stack` | `phase_cf_si_screens_regional_stacks:Regional map rejects` | `phase_cf_si_screens_regional_stacks:Regional copper follows` | API Fault | Validates per-region rigid island and flex tail foil continuity, bend lands and stiffener transitions. |
| Factory process and alternate fit `audit_factory` | `ipc4761_dfsc_audit:891 actual pads` | `ipc4761_dfsc_audit:891 wave depth` | JSON `ipc4761_dfsc_audit:891 offline JSON` | Supply the complete approved list and registered drawings. See [Factory audit](#factory-audit). |
| Land pattern registration `audit_land_pattern` `audit_land_patterns` | `phase_cs_land_pattern_crules:850 strict preflight` | `phase_cs_land_pattern_crules:850 rigid registration` | JSON/HTML Fault | Check named pads against one reviewed drawing. See [Land pattern audit](#land-pattern-audit). |
| Component protection rules `input.fuse` `input.tvs` | `phase_cs_land_pattern_crules:857 advisory safety` | Same | API Fault | Check input fuse and TVS placement order. |
| Topological cut capacity and routability legalization `audit_cuts` `audit_json` | `cut_capacity:The cut report uses the final copper` | `phase_cs_legalize_cuts:PIC programmer routed demo` | JSON `cut_capacity:The CLI adds the audit` | Bounds crossing demand against physical cut capacity and via room without modifying fixed copper; board crossing samples stay advisory. |
| NPU ONNX Runtime operator placement qualification `audit_npu_nodes` | `item641_npu_ort_qual:641 strict placement requires` | `item641_npu_ort_qual:641 parity bounds apply` | API Fault | Verifies strict NPU execution-provider assignment and precision parity without silently falling back to CPU. |
| Offline specialist SI/EMC review rules `si.crosstalk_mv` `si.esd_return_um` `si.impedance_error_mohm` `si.return_gap_um` `si.skew_ps` | `phase_cr_intent_review_room:Four specialist passes use typed limits` | `phase_cr_intent_review_room:Triage rechecks copies` | API Fault | Evaluates typed SI/EMC specialist review limits against grounded local telemetry and invalidates stale waivers on board edits. |
| Shutdown back-powering and open-FET rail isolation `audit_shutdown` | `backpower_audit:Shutdown verifies the open FET` | `backpower_audit:Shutdown modes share the rail` | API Fault | Checks cross-domain clamp paths, discharge leakage, open-FET isolation and MCU shutdown snapshots; missing limits stay unassessed. |
| Sleep current and diode stability `audit_sleep_leakage` `sleep.budget_exceeded` `sleep.thermal_runaway` `sleep.unassessed` | `sleep_leakage:Hot Schottky` | `sleep_leakage:Sleep pulls` | API Fault | Checks declared live rails at fixed voltage. Missing drive states or curves prevent a total. The check excludes capacitor charging. |
| Shunt copper spreading and PWM sample window `audit_shunt_spreading` `audit_shunt_spreading_kicad` | `shunt_spreading_audit:A clipped window or excess ADC impedance` | `shunt_spreading_audit:Each sense pair uses its own copper drop` | API Fault | Solves 2D intra-pad shunt spreading resistance and gates trip limits on the straight sum of error terms; incomplete data return no trip decision. |
| Exposed-pad surface flux and humidity leakage `audit_surface_leakage` | `phase_cn_sensing_leakage:KiCad pads, a test point and milled slots` | `phase_cn_sensing_leakage:A driven ring intercepts current` | API Fault | Solves 2D sheet conductance across exposed KiCad pads, test points, guard rings and milled slots; never infers humidity curves. |
| Buffered guard, TIA and thermal EMF `audit_guard_tia_seebeck` | `guard_tia_seebeck_audit:ADA4530-1 rejects wrong guards` | `guard_tia_seebeck_audit:ADA4530-1 guard intercepts` | API Clean | Check all three budgets. Use the rectangular coupon model only within its calibration range. |
| Bootstrap gate-drive UVLO and nonlinear ZVS boundaries `audit_bootstrap_gate_loop` `audit_switching_boundaries` | `phase_cn_power_protection:797 requires charge balance and ZVS` | `phase_cn_power_protection:797 gives the startup and refill times` | API Fault | Checks floating bootstrap refill charge balance at UVLO and nonlinear Coss/Eoss ZVS limits across operating points without constant-Coss extrapolation. |
| Planar spiral copper plane overlap `audit_spiral_plane` `rf_power.spiral_plane_inductance_collapse` | `inductor_stray_field_audit:Only a complete plane under a spiral` | Same | API Fault | Flags an intact ground or supply plane covering the spiral footprint; partial plane overlap gives no estimate. |
| Three-terminal feedthrough copper bypass, DC limits and ground vias `pdn.three_term_dc_current_exceeded` `pdn.three_term_ir_drop_exceeded` `pdn.three_term_non_through_plane` `pdn.three_term_via_starved` | `pdn_impedance:PDN detects a bypass through two vias` | `pdn_impedance:PDN keeps both line pads` | API Fault | Checks three-terminal feedthrough cut-trace isolation, ground-via pairing, DC current and IR drop; rejects incomplete data without shunt fallback. |
| Unswitched RF antenna tees and open-stub notches `audit_antenna_tees` `rf.unswitched_antenna_tee` `rf.open_stub_band_notch` | `antenna_tee_audit:Note 32 measures the branch` | `antenna_tee_audit:Only a selector at this junction` | API Fault | Detects degree-3+ RF junctions without an explicit selector, computes dual-loaded power split and open-stub notch frequencies, and keeps topology findings when electrical inputs are missing. |
| Coaxial switch connector polarity `audit_coax_switch` `rf.switch_connector_reversed` | `antenna_tee_audit:The MHF-SW23 spring must stay` | Same | API Fault | Compares common and normally closed connector pad nets against the declared radio and antenna nets. |
| Stackup-aware RF feedline vs U.FL coax crossover `audit_rf_feedline` `rf.feedline_exceeds_coax_breakeven` `rf.unqualified_cable_model` `rf.near_ddr` `rf.near_usb3` `rf.near_inductor` | `antenna_tee_audit:Feed loss uses each track width` | Same | API Fault | Computes trace-vs-coax break-even lengths only for positive loss differences inside declared cable frequency bounds and reports DDR, USB3 and inductor proximity areas. |
| High-speed xSignal reach, repeaters, ESD clamps and choke conversion `audit_hs_reach` | `hs_reach_repeater_audit:USB4 checks the last active device` | `hs_reach_repeater_audit:Each receiver checks its own clock` | API Fault | Measures one xSignal path through traces, vias, repeaters, shunts and chokes, checking USB4 topology, ESD Cj(V), snapback hold and choke conversion without inferring missing data. |
| SAC305 soldering liquidus envelope and via thermal-relief penalty `audit_sac305` `thermal.unnecessary_via_relief` | `solder_thermal_jumper_audit:SAC305 contact limits` | `solder_thermal_jumper_audit:Only the unsoldered via with relief` | API Fault | Evaluates plated-joint transient liquidus across 4, nominal and 12 K/W contact bounds and flags unnecessary via thermal reliefs without altering copper or clearances. |
| Day-1 and Year-N aged rail ripple, droop and PDN impedance `audit_capacitor_aging` | `capacitor_aging_audit:The CLI reports aging breaches` | `capacitor_aging_audit:A rail needs a complete model` | JSON `capacitor_aging_audit:The CLI reports aging breaches` | Simulates nominal, Day-1 DC-biased and Year-N aged capacitor corners against explicit rail limits and rejects incomplete controller or capacitor inputs. |
| Broadband two-ended PoC choke-ladder isolation and DC bias `audit_poc_choke_ladder` | `poc_choke_ladder_audit:PoC finds the inter-stage minimum` | `poc_choke_ladder_audit:PoC checks both bands` | API Fault | Verifies forward and reverse PoC choke-ladder coverage, anti-resonance dips, S11 passivity and frequency density, choke order and winding DC saturation without passing incomplete data. |
| Sensor assembly traveller wash, ultrasound, coating and vent seals `audit_sensor_process_steps` | `sensor_process_step_audit:An SHTxx coating cover permits` | `sensor_process_step_audit:T5838 needs proved protection` | API Fault | Replays ordered assembly steps against exact four-field fitted package qualifications and proved port seals without letting a coating cover lift a wash ban or an MSL bake request override a bake ban. |
| Inter-layer 3D copper clearance `insulation.interlayer-clearance-low` | `insulation_3d_z:Z clearance and field use` | `insulation_3d_z:Z clearance uses the nearest` | JSON `insulation_3d_z:Z clearance and field use` | Compares exact 3D Euclidean distance across stackup plies against user `min_interlayer_clearance_mm`; missing stackup or invalid via drills stay unknown (item 864). |
| Inter-layer dielectric field `insulation.dielectric-field-high` | `insulation_3d_z:Z clearance and field use` | `insulation_3d_z:The field check uses each` | JSON `insulation_3d_z:Z clearance and field use` | Compares peak voltage over the exact Z gap against user `max_dielectric_field_kv_per_mm` without predicting dielectric breakdown (item 864). |
| Connector mating orientation and protocol polarity `audit_mating` `pincheck.wrong_mate` `pincheck.unassessed` | `connector_pin_function_audit:A mirrored header connects` | `connector_pin_function_audit:A key or a shroud stops` | API Fault | Enumerates reachable wrong sockets, rotations and pitch offsets for declared connector faces; missing geometry or unknown roles stay unassessed (item 985). |
| Hot-plug ground-first contact order `audit_order` `pincheck.order` | `connector_pin_function_audit:One tilt applies to both` | `connector_pin_function_audit:Nominal lengths cannot establish` | API Fault | Evaluates make and release margins under one common tilt tangent and datum for keyed linear rows (item 985). |
| Switch staple and discrete device pin functions `audit_switch` `audit_device` `pincheck.wiring` | `connector_pin_function_audit:Only the fixed pair bypasses` | `connector_pin_function_audit:The physical source sets` | API Fault | Checks four-pin switch fixed pairs, transistor and diode pin maps and off-state body-diode conduction (item 985). |
| DC-bias capacitance and crystal load `audit_bias` `pincheck.capacitance` (plus pin_audit::audit_crystal) | `connector_pin_function_audit:Bias derating uses the cited` | `connector_pin_function_audit:The crystal load uses the exact` | API Fault | Interpolates cited DC-bias curves within range and checks exact rational crystal series load plus stray capacitance (item 985). |
| Fuse clearing versus copper damage `audit_fuse_path` `preflight.fuse-copper-damage` `preflight.unassessed` | `fuse_copper_footprint_audit:The full path uses the lowest` | `fuse_copper_footprint_audit:The audit withholds the order` | JSON/HTML `fuse_copper_footprint_audit:Electrical and assembly defects` | Compares maximum fuse clearing I²t against minimum trace, via barrel, and neck damage limits across declared current and temperature ranges without extrapolating (item 987). |
| Exposed-pad function, paste, via wicking, and mask dam `audit_package_pad` `preflight.pad-conflict` `preflight.footprint-process-limit` | `fuse_copper_footprint_audit:Electrical and assembly defects` | `fuse_copper_footprint_audit:The mask rule uses the exact` | JSON/HTML `fuse_copper_footprint_audit:Electrical and assembly defects` | Separates electrical pad net conflicts from paste, via-in-pad, escape-gap, and color-specific solder-mask dam defects (item 987). |
| Isolated fixture pulse capture and sampling dead time `audit_capture` | `probe_instrument_audit:Pulse windows include the falling` | `probe_instrument_audit:Compare phase windows with each` | API Fault | Bounds missed pulse phases across sample periods, thresholds, and dead time on declared isolated low-voltage fixtures (item 992). |
| Single-mesh 3D EM Optimetrics run audit `audit_em3d_run` | `phase_db_optimetrics:The item 559 adapter audits` | Same | API Fault | Audits solver version, port names, passivity, and invalid-element counts on each single mesh before Optimetrics scoring; full two-mesh convergence stays in `verify_em3d` (item 933). |
| Bring-up pogo-pin fixture access and candidate test-pad placement `audit_fixture` | `ai_bringup_fixture:828 checks the exact candidate` | `ai_bringup_fixture:828 checks the courtyard and rule areas` | API Fault | Checks existing probe targets, keepouts, courtyards, and candidate test pads on a board copy against KiCad 10.0.9 DRC without altering the input board (item 828). |
