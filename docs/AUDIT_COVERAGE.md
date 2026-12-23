# Item 142. Electrical and manufacturing checks

The first table follows the [eleven recommendations in REPORT-04](research/parallel-deep-research-2026-12-16/REPORT-04-si-pi-emc-constraints.md#synthesis).
The source lines refer to [`main` at 30abf17c](https://github.com/lfarrand/hyperroute/tree/30abf17cefd422dc8cc4ca3f67ad7bfb1c18639c) on 23 December 2026.

Source files are in `src/`. Test files are in `tests/`. The last column gives proposals for Lee.
The synthetic examples show what each check can detect. They do not certify a board.

| Rank and check | Source | Evidence | Limit or proposal |
|---|---|---|---|
| 1. Constraint profiles | `routing_plan.cpp:3499` | `test_routing_plan.cpp:520` rejects bad versions. The tier fixture accepts a preset and rejects a revision object. | Give each limit a source, units, scope and role in a new profile item. Item 263 does this for the process profiles only. |
| 2. Reference planes | `board_audit.cpp:1247` | `test_reference_transition.cpp:52,261` checks both reference islands and capacitor connections. Item 140 records [29 boards](RETURN_VIA_AUDIT.md). | Unknown fill or stack data can prevent a result. Measure the local return detour around obstacles separately. Item 308 adds exact arcs and capacitor values. |
| 3. Pin order and delay | `pin_audit.cpp:215` | `test_pin_constraints.cpp:137,183,230` checks fly-by taps, tees, stars and barrels. Item 141 checks final copper. | The DSN estimate assumes FR4. Item 312 adds the physical stackup. Add package delays before a timing decision. |
| 4. Residual stub | `via_spans.cpp:293` | `test_via_spans.cpp:906` checks backdrill. Two unused steps exceed 350 µm at 200 µm per step and pass at 175 µm. | Without thickness the physical limit gives no warning. Use actual layer heights and drill tolerance in a new item. |
| 5. Fabricator limits | `fab_profile_audit.cpp:1473`, `board_audit.cpp:4512` | `test_fab_profile_audit.cpp:153,460` checks dated profiles, annular rings, drills and pads. The drill fixture accepts both ring widths. The pad fixture changes a rotated surface pad from 0.4 mm to 0.2 mm without a fault. | Items 115 and 190 cover layer selection and dated capabilities. Confirm the service revision, finish and finished hole convention with the supplier. Add a minimum surface pad width to item 263 with a dated process limit. No dated limit is available now. |
| 6. Insulation | `insulation.cpp:566`, `region_infer.cpp:3092` | `test_region_infer.cpp:599` checks a placement margin. `test_insulation.cpp:124` checks the limits of a user record. The surface gap fixture changes 0.3 mm to 3 mm. Without a user record it gives no insulation warning. | Item 246 reads the standard, voltage, material and pollution class from the user. Item 247 adds separate air and surface paths across slots. |
| 7. Parallel runs | `diff_pair_inspector.cpp:817` | `test_diff_pair_inspector.cpp:839` separates pair coupling from impedance. The single-ended fixture changes overlap from 20 mm to 2 mm. | Add exposure limits by layer, gap, victim and aggressor for single-ended nets. |
| 8. Near-end and far-end crosstalk | `diff_pair_inspector.cpp:1663` | `test_diff_pair_inspector.cpp:415,1368` checks the deferred state and JSON. | Compare a numerical model with measured coupons at known edge rates and terminations before a voltage limit. |
| 9. Power loops | `teardrops.cpp:2777`, `board_audit.cpp:5842` | `test_commutation_loop.cpp:322` compares three layouts. The decoupling fixture keeps a 6 mm supply path with 8 mm and 28 mm returns. | Measure the capacitor return path separately. Partial inductance alone cannot establish network impedance. |
| 10. Corners and balance | `board_audit.cpp:3505,5757,5859` | `test_audit_report.cpp:227` checks corner radii. Half the bottom fill changes the zone signature without a balance warning. | Item 269 adds window and layer copper fractions. Compare thermal contacts at opposite pads separately. Treat missing fills as unknown. |
| 11. Board edge and via fence | `router_grid.cpp:999` | `test_power_planes.cpp:884` checks plane connections. A fence interval of 7 mm instead of 4 mm gives no hygiene fault. | Add a frequency-specific edge and fence check on a named reference. Compare field scans before a pitch limit. |

Run `kr_tests "[item142]"` for the gap fixtures and the additional controls.
The [board audit cases](../tests/test_board_audit.cpp) use test dimensions. Do not use these values as design limits.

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
| Stitch location and copper layers | `copperhead_parity:auto ground stitching` | Same | API Fault | The generator avoids foreign pours. It does not measure radiated emissions. |
| Return via `@return_via_findings` `si.return-via-proximity` | `board_audit:whole-board SI` | Same | JSON/HTML Fault | A nearby via must contact the reference copper. |
| Layer change `@reference_transitions` | `reference_transition:local islands` | Same | JSON/HTML `reference_transition:A stitching capacitor` | The advisory limit can differ from the return via limit. |
| Two-layer return `audit_two_layer_return_path` `@two_layer_return_path` | `copperhead_parity:2-layer return-path` | Same | JSON Fault | Connector counts and bottom trace length do not measure loop impedance. |
| Pair skew, coupling, impedance and delay | `diff_pair_inspector:Pair passing` | `diff_pair_inspector:Unequal launches` | JSON `diff_pair_inspector:CLI --inspect` | A calibrated delay needs stack and package data. |
| Pair skew and uncoupled length `length_skew_exceeded` `delay_skew_exceeded` `uncoupled_run_exceeded` | `diff_pair_inspector:Unequal launches` | `diff_pair_inspector:Two opposite bends` | JSON Fault | Each check needs its own limit. Without calibration the delay is an estimate. |
| Pair impedance `impedance_out_of_band` | `diff_pair_inspector:Pair passing` | `diff_pair_inspector:Two opposite bends` | JSON Fault | The analytical model needs a target, a tolerance and a stackup. |
| Pair return path `reference_copper_gap` `split_reference_plane` `missing_return_via` `unpermitted_via_transition` | `diff_pair_inspector:Reference-copper gap` | Same | JSON Fault | Without a fill the result is a gap. An empty list of permitted transitions permits each via. |
| Pair connection and crossing `open_leg` `polarity_crossing` | `diff_pair_inspector:Edge cases` | `diff_pair_inspector:Two opposite bends` | JSON Fault | The check needs a declared or inferred pair with two endpoints on each leg. |
| Pin order, stub and delay | `pin_constraints:A shared trunk` | `pin_constraints:Four load fly-by` | JSON Clean | The plan report uses the selected pins only. |
| Plane slot `audit_antipad_slots_and_etch_slivers` `audit_merged_plane_antipad_slots` `@antipad_sliver` `merged_plane_antipad_slot` | `antipad_sliver_audit:detects 4-via` | Same | JSON/HTML `antipad_sliver_audit:Unified audit` | The geometry estimates overlap at the specified pitch. |
| Etch gap `audit_same_net_etch_slivers` `same_net_etch_sliver` | `antipad_sliver_audit:detects 25 um` | Same | JSON/HTML `antipad_sliver_audit:Unified audit` | A same-net gap can pass electrical clearance. |
| Trace and via topology `audit_board_hygiene` `@hygiene` `orphan_stub` `redundant_loop` `dangling_via` | `board_audit:hygiene audit detects` | `board_audit:A matched trace` | JSON/HTML Fault | Contact tolerance affects the topology. |
| Joints and pad entry `acute_acid_trap` `soft_sliver_joint` `long_off_grid_segment` `awkward_pad_entry` | `board_audit:hygiene audit detects` | `board_audit:A matched trace` | JSON/HTML Fault | Angle, gap and grid limits are configurable. |
| Mask opening and rules | `py/fab_rules:board_minimum_mask` | `py/fab_rules:legal_relaxation` | API `py/fab_rules:merge_keeps` | A rescore needs the matching board and rule file. |
| Mask, holes and silk `mounting_hole_clearance` `solder_mask_hazard` `silkscreen_hazard` | `board_audit:hygiene audit detects` | `board_audit:A matched trace` | JSON/HTML Fault | Generated openings depend on pad and via settings. |
| Text height and text under a part | `workflow_parity:SilkscreenHazard` | `board_audit:Silk text` | JSON/HTML Clean | The two text checks share the silk code. |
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

### Power and electrical intent

| Check and identifiers | Fault | Clean control | Report | Limit |
|---|---|---|---|---|
| Contract limits `electrical-intent.power-stage-bridge` `electrical-intent.gate-return-loop` `electrical-intent.kelvin-sense-tap` `electrical-intent.commutation-loop` `electrical-intent.thermal-dc-signoff` | `audit_report:Electrical contracts` | Same | JSON/HTML Fault | The gate check measures gate length. The inductance and thermal checks need external values. |
| Loop inductance and overshoot `audit_commutation_loops` `@commutation_loops` | `commutation_loop:Controlled buck` | Same | JSON/HTML `commutation_loop:Strict JSON parser` | A package contribution and an edge rate need separate evidence. |
| Supply path `audit_decoupling_proximity` `net_uncoupled` `decoupling_too_far` `decoupling-review.net-uncoupled` `decoupling-review.decoupling-too-far` | `audit_report:read-only unified` | `teardrops:proximity PI audit` | JSON/HTML Fault | A missing capacitor and a distant capacitor give different faults. |
| Area, length and path width `audit_net_bounds` `@net_bounds` `max_area_mm2` `max_length_mm` `min_width_mm` | `audit_report:Unified reports retain` | Same | JSON/HTML Fault | Unknown geometry prevents a measurement. |
| Zone presence, priority and fill `audit_power_stage_pours` `@power_stage_pours` `power_stage.missing_zone` `power_stage.unfilled_zone` `power_stage.priority_order` | `power_stage_pours:post-refill neck` | `board_audit:A filled bridge` | JSON `audit_report:The board JSON preserves` | Use the board JSON after refill. The unified HTML has no zone family table. |
| Zone terminals and neck `power_stage.terminal_unconnected` `power_stage.terminal_disconnected` `power_stage.neck_too_narrow` | `power_stage_pours:post-refill neck` | `board_audit:A filled bridge` | JSON `audit_report:The board JSON preserves` | The polygon check needs declared terminals. |
| Load and transfer vias `power_stage.load_via_exceeded` `power_stage.transfer_via_shortfall` | `power_stage_pours:post-refill neck` | `board_audit:A filled bridge` | JSON `audit_report:The board JSON preserves` | A via count cannot establish current balance. |
| Pin voltage and track current `@vmin_signoff` `power` `vmin.pin_undervoltage` `vmin.power_track_ampacity` | `audit_report:Loaded rail faults` | Same | JSON/HTML Fault | The result depends on load, return drop, grid and copper thickness. |
| Series neck `series_track_neck` `split_pour_bridge` `pour_constriction` `vmin.series_pour_neck` | `vmin_signoff:dual-load` | `vmin_signoff:5 A buck` | JSON/HTML Fault | A narrow track between pours can limit both pours. |
| Sense branch and via cluster `sense` `vmin.kelvin_sense_resistance` `vmin.via_cluster_ampacity` | `vmin_signoff:5 A buck` | Same | JSON/HTML `audit_report:Rail and process` | The sense resistance limit and via current limit are independent. |
| DC and heat | `thermal_dc:final coupled field` | `thermal_dc:uniform strip` | JSON `thermal_dc:Test 7 determinism` | Boundary conditions and loads control the result. |
| Operating power | `placement_io:Operating power validates` | `placement_io:Operating power selects` | JSON `cli:report operating watts` | An unfitted part supplies no heat load. |
| Inferred branch and pin loads `audit_current_inference` | `current_infer:underestimate audit` | `current_infer:Fixture 1 USB-C` | JSON Fault | The comparison needs known load data. |
| Track, via and spoke current | `current_sizing:out-of-range` | `current_sizing:via-barrel ampacity` | API `current_sizing:thermal spokes` | IPC-2152 estimates need a temperature rise and a copper weight. |
| Via barrel current `dc.via_barrel_current` | `via_current:One via between two planes` | Same | JSON/HTML `via_current:The DC report and the audit report` | IPC-2152 gives an estimate for the drill, plating, length and rise. No coupon measurement supports it (item 254). A via without a limit is unassessed. The HTML assertion covers the status, not the code. |
| Thermal refinement and return current | `workflow_parity:return-current density` | `board_audit:Return current below` | JSON `workflow_parity:second runtime solve` | Only the refinement result has a report assertion here. |
| Copper weight | `workflow_parity:2 oz copper advisory` | Same | API Fault | Advisory copper weight does not override the rule floor. |
| Foreign pour penetration `audit_foreign_pour_via_piercing` | `workflow_parity:foreign-pour via` | Same | API Fault | The cost applies to foreign copper only. |
| Narrow power runs | `workflow_parity:joined power-net` | `board_audit:IMU spacing` | API Fault | A narrow run can have an alternate path. |
| Gate drive loop `audit_gate_loops` `@check_gate_loops` `@gate_loops` `@gate_loop_hazards` `GateLoopHazard` | `gate_loop:GateLoopHazard audits exact` | Same | JSON/HTML Fault | The plan must declare each loop. An area limit of zero disables the area check. The geometry gives no inductance or voltage. |
| Sense tap position `audit_sense_taps_kicad` `SenseTapViolation` | `sense_tap:Fixed-netlist regulated` | Same | JSON/HTML `sense_tap:BoardAudit and UnifiedAudit` | The plan must declare the tap pad. The HTML assertion covers the section and the contract name, not the code. |
| Quiet zone near a switch node `@sense_tap_audit` `QuietZoneViolation` | `sense_tap:QuietZoneViolation catches` | Same | JSON/HTML `sense_tap:BoardAudit and UnifiedAudit` | A soft rule is advisory. The HTML assertion covers the section and the contract name, not the code. |
| Sense taps on routed copper `audit_sense_taps_board` `audit_sense_taps_written` `audit_sense_taps_board_into_violations` | `sense_tap:Kelvin terminals stay` | Same | API Fault | The case calls the board audit directly. It uses the other two functions through the route verifier. |
| Path around a protection switch `audit_protection_checks` `@protection_checks` `protection_bypass_path` | `protection_audit:a bypass jumper fails` | `protection_audit:a series switch isolates` | JSON/HTML `protection_audit:JSON and HTML reports` | The plan must declare the states, switch pin maps and part paths. The HTML assertion covers the path, not the code. No real board is in the tests. The verdict counts do not change the exit code. |
| Air distance between two voltage domains `audit_insulation` `@insulation` `insulation.clearance-low` | `insulation:a complete record` | Same | JSON/HTML `insulation:the reports print` | The user supplies each value in the file of `--insulation-domains`. The check does not certify the board. |
| Insulation input `insulation.input-missing` | `insulation:each missing input` | `insulation:a complete record` | JSON/HTML `insulation:the reports print` | Each pair of domains needs a record with ten fields. A pair without a record gives no pass. |
| Insulation records that disagree `insulation.record-conflict` | `insulation:two records that disagree` | Same | JSON/HTML `insulation:the reports print` | The check selects no value from the two records. A net in two domains gives the same code. |
| Insulation path without a measurement `insulation.not-measured` | `insulation:copper without a measured shape` | Same | JSON/HTML `insulation:the reports print` | The check does not measure the path along the surface. Item 247 adds it. A short creepage path thus gives an unknown result, not a failure. |
| Open path through a protection switch `protection_open_normal_path` | `protection_audit:an open normal path` | `protection_audit:a series switch isolates` | JSON/HTML `protection_audit:JSON and HTML reports` | The check needs a required connection in each state. |
| Protection path without sufficient data `protection_unassessed` | `protection_audit:an incomplete switch map` | `protection_audit:a series switch isolates` | JSON `protection_audit:JSON and HTML reports` | An unfilled zone or an unknown shape on a possible path also gives this result. |
| Copper reserved for a bypass capacitor | `bypass_reserve:Bypass reservation recovers` | `bypass_reserve:Bypass reservation leaves` | JSON Fault | The plan must set `reserve_before_routing`. The loop length does not give the impedance of the supply. |
| Input pin voltage `pin_voltage.definite_excess` `pin_voltage.possible_excess` | `pin_voltage_limits:the lower limit decides` | Same | JSON/HTML `pin_voltage_limits:DC cases report` | The check compares declared bounds at 1 µV. It does not simulate a transient. |
| Pin voltage without a result `pin_voltage.unassessed` | `pin_voltage_limits:the unified audit shows` | Same | JSON/HTML Fault | An unassessed check is not a pass. |
| Missing pin voltage data `pin_voltage.drive_path_incomplete` `pin_voltage.drive_state_unknown` `pin_voltage.input_bounds_missing` `pin_voltage.limit_missing` `pin_voltage.limit_source_missing` `pin_voltage.part_not_fitted` `pin_voltage.pull_up_load_unknown` `pin_voltage.reference_missing` `pin_voltage.supply_bounds_missing` `pin_voltage.supply_pin_missing` | `pin_voltage_limits:missing data is never` | `pin_voltage_limits:the lower limit decides` | JSON/HTML `pin_voltage_limits:the case reader` | The report case asserts only the pull-up load reason in JSON and the unassessed code in HTML. |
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
| Capacitor orientation `audit_decoupling_cap_orientation` | `workflow_parity:orientation check` | Same | API Fault | The check uses the nearest ground target. |
| Spoke capacity | `workflow_parity:per-pad solid-connect` | Same | API Fault | The upgrade needs a declared pad current. |
| Sensor separation `audit_imu_spacing` | `workflow_parity:IMU distance` | `board_audit:IMU spacing` | API Fault | The limits apply to identified inductors and high-current nets. |
| Opposite face `audit_opposite_side_pth_overlaps` | `workflow_parity:opposite-side PTH` | Same | API Fault | The explicit allow list can suppress a collision. |
| Datasheet constraints | `copperhead_parity:datasheet layout` | Same | API Fault | The source document and page number must accompany the rule. |
| Part rules and utilization `placement.part_rule_violation` `placement.utilization_refuse` `placement.utilization_warn` | `copperhead_parity:utilization gate` | Same | API Fault | The floorplan needs part constraints and a usable board area. |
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
| Part without a legal position | `placer:The placer report gives` | `placer:A round board takes` | JSON Fault | The report gives a reason in text and no code. The part keeps its input position. |
| Connector on a stated edge | `placer:An automatic connector can` | Same | JSON Fault | An automatic connector can use a different edge. A connector with a stated edge cannot. |
| Channel array definition `invalid_channel_array` | `channel_arrays:Hard slots respect` | Same | API Fault | One code covers each reason. The text gives the part and the reason. |
| BOM and variant `audit_assembly_variant` `@assembly_variant` `assembly.alternate` `assembly.duplicate` `assembly.extra` `assembly.fit` `assembly.missing` `assembly.quantity` | `assembly_variant:BOM comparison` | `assembly_variant:Assembly decisions` | JSON/HTML `assembly_variant:The assembly CLI` | The check compares text fields. It cannot prove that an alternate part is equivalent. |
| BOM without sufficient data `assembly.unassessed` | `assembly_variant:Incomplete and ambiguous` | `assembly_variant:Assembly decisions` | JSON Fault | An unassessed part is not a verified part. |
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
| Fabricator selection `dru.fab_profile_layer_mismatch` `dru.fab_profile_unknown` `dru.fab_profile_unsupported_layers` | `copperhead_parity:fab profile layer gate` | Same | API `fab_profile_audit:CLI --fab-profile` | The catalog has a finite set of layer counts. The audit uses `2026-standard-multilayer` for a count other than 2, 4 or 6, and the report gives that name. A board with 1 layer or no layer list counts as 2 layers. |
| Drill range `audit_fab_drills` `fab-rules.min-drill` `min_drill` `pth_pad` `npth_pad` `via` | `audit_report:Unified reports separate` | Same | JSON/HTML Fault | A drill limit alone gives no ring width. |
| Maximum hole `fab-rules.max-drill` `max_drill` | `audit_report:read-only unified` | `audit_report:Unified reports separate` | JSON/HTML Fault | The diameter limit applies to holes on the input board. |
| Depth and inside radius `audit_inside_corners` `@inside_corners` `fab-rules.max-drill-aspect` `fab-rules.min-inside-radius` | `audit_report:Fabrication advice` | `audit_report:Inside corners` | JSON/HTML Fault | A missing depth, an open contour or a Bezier curve limits the result. |
| Hard limits `audit_board_fab_profile` `@fab_profile` `@hard_limit_findings` `below_min_pth_annular_ring` `below_min_via_drill` `below_min_via_pad` | `audit_report:Unified reports separate` | Same | JSON/HTML Fault | Use the actual service limits before release. |
| Ring of an oval hole, a rotated pad and an offset hole | `fab_board_limits:the ring of a component hole` | Same | JSON `audit_report:Unified reports separate` | The check does not measure a custom pad with more than one shape if no single shape gives the ring. The report lists the pad. |
| Board copper limits `below_min_track_width` `below_min_via_annular_ring` `copper_to_board_edge` `@track_widths_checked` `@spacing_objects_checked` `@board_edges_checked` | `fab_board_limits:a board below four profile limits` | `fab_board_limits:each limit has a pass side` | JSON/HTML Fault | The checks use nominal shapes. They do not measure the copper width in zones, teardrops and pad necks. A board with 1 copper layer has no ring limit, and the report says so. Two pads with the same number and different nets give no fault if the gap is above the limit. The edge check does not compare copper with a Bezier curve, and the report lists each one. |
| Board copper spacing | `fab_board_limits:spacing uses the exact copper` | Same | JSON `fab_board_limits:a board below four profile limits` | The check includes tracks, arcs, vias, pads and filled zones. It does not include copper graphics and text, zones without a saved fill or pads and vias with a padstack. |
| Limits without a check `@limits_not_checked` | `fab_board_limits:copper that the audit does not check` | `fab_board_limits:a limit without a value` | JSON/HTML Fault | The board file does not identify V-cut edges, so the audit never compares copper with the V-cut limit. |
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
| Wide track in the erosion check | `fab_profile_audit:sliver bridge fails` | `fab_profile_audit:erosion does not cut` | API Fault | The clean control has a track of 432 µm and a limit of 90 µm. |
| Gerber shorts and opens | `py/fab_output_check:fault_1_deliberate` | `py/fab_output_check:clean_two_net` | JSON Fault | The IPC-D-356 reference must correspond to this job. |
| Missing plated drill | `py/fab_output_check:fault_2_missing` | `py/fab_output_check:clean_two_net` | API Fault | The open depends on the plated layer span. |
| Drill registration and annulus | `py/fab_output_check:fault_4_shifted` | `py/fab_output_check:clean_two_net` | API `py/fab_output_check:fault_3_severed` | A missing plated hit can also cause an open. |
| Gerber attributes | `py/fab_output_check:fault_5_mislabelled` | `py/fab_output_check:clean_two_net` | JSON Fault | Net labels cannot repair copper. |
| Release package against its manifest | `py/release_manifest:removed_file` | `py/release_manifest:correct_package` | JSON `py/release_manifest:write_then_check` | The codes are `release.manifest_missing`, `release.manifest_invalid`, `release.file_missing`, `release.file_changed`, `release.file_unlisted` and `release.file_unreadable`. A hash shows a change. It does not show that the design is correct. |
| Release drill files against the netlist | `py/release_manifest:moved_drill_hit` | `py/release_manifest:correct_package` | JSON `py/release_manifest:write_then_check` | The codes are `release.drill_hit_mismatch` and `release.drill_tool_mismatch`. The report case covers the tool of a changed file only. |
| Release revision, layers and outline | `py/release_manifest:files_from_another_revision` | `py/release_manifest:correct_package` | JSON `py/release_manifest:write_then_check` | The codes are `release.revision_mismatch`, `release.layer_count_mismatch`, `release.file_purpose_mismatch` and `release.outline_mismatch`. The report case covers the outline only. |
| Board feature that no release file carries | `py/release_manifest:default_formats_lose` | `py/release_manifest:via_protection_files_carry` | API `py/release_manifest:lost_intent_stops` | The code is `release.lost_intent`. The user can accept a loss. No KiCad file carries each type of backdrill, microvia or countersink. |
| Files of a review record | `py/review_record:file_that_changed` | `py/review_record:record_fits_its_schema` | JSON Clean | The tool stops if a file of the run changed. The record does not approve the board. |
| Net result in a review record | `py/review_record:net_that_only_the_router` | `py/review_record:each_net_has` | API Fault | A net is open if the router or KiCad finds it open. A list that KiCad cut gives `not checked`. |
| Schematic parity | `py/schematic_parity:mocked_kicad_cli` | Same | JSON Fault | The offline case uses a simulated CLI. Unsupported headers cause a refusal. |
| Stitch clearance | `workflow_parity:stitching clearances` | Same | API `copperhead_parity:auto ground stitching` | The chosen pitch does not ensure a continuous fence. |
| Zone diagnostic location | `workflow_parity:zone violations localize` | Same | API Fault | The nearest pad gives an approximate location. |
| Zone inventory and shape `audit_zone_conversion_parity` `@zone_signature` `zone_extra` `zone_missing` `layers_changed` `layers_dropped` `outline_changed` | `zone_signature:drift detection` | `zone_signature:multilayer round-trip` | JSON Fault | A signature records conversion differences only. |
| Zone settings and fill `connect_pads_changed` `priority_changed` `settings_changed` `filled_area_drift` `pad_contact_drift` | `zone_signature:drift detection` | `zone_signature:multilayer round-trip` | JSON Fault | Fill parity needs actual polygons. |
| Session file refused for inspection data `ses.inspection_only` | `cross_format:headless CLI routes` | Same | JSON Fault | Raw Gerber files need a supplement. |
| Session file refused or not readable `ses.stale_supplement` `ses.unsupported_constraint` `ses.unsupported_via` `ses.invalid_identifier` `ses.lossy_mapping` `ses.parse_error` | `cross_format:negative fault injection` | `cross_format:headless CLI routes` | API Fault | The parse case supplies a defective text. The command line does not make this fault. |
| Thermal relief and copper floor | `workflow_parity:min_resolved_spokes` | `workflow_parity:copper-weight-derived` | API `workflow_parity:thru_hole_only routing` | A pad rule can override the zone default. |
| Drill pairs and spans `invalid_rule` `invalid_span` `invalid_padstack` `forbidden_layer_jump` `forbidden_drill_pair` `via_diameter_too_small` `via_drill_too_small` | `via_spans:backdrill, max stub` | `via_spans:DrillPairRule micro` | API Fault | The validator returns issues before a route. |
| Microvias `microvia_stack_depth` `microvia_stack_forbidden` `microvia_stagger` | `via_spans:stacked vs staggered` | Same | API Fault | Stack depth and stagger use the selected process. |
| Via in pad `via_in_pad` | `via_spans:policy enforces global` | Same | API Fault | The result depends on the via cap policy. |
| Backdrill `backdrill_cuts_copper` `backdrill_forbidden` `invalid_backdrill` `stub_length` `stub_span` | `via_spans:backdrill, max stub` | `board_audit:limits of the electrical` | API Fault | The validator uses a mean dielectric thickness. |
| Teardrop clearance `clearance_board_edge` `clearance_foreign_pad` `clearance_foreign_track` `clearance_foreign_via` `clearance_foreign_zone` `clearance_graphic_copper` `clearance_hole` `clearance_keepout` | `teardrops:exact-clearance guard` | `teardrops:deterministic pad` | JSON `teardrops:Deterministic schema` | A refusal skips the candidate only. |
| Teardrop eligibility `pad` `disabled` `existing_teardrop` `filter_ratio` `invalid_geometry` `too_short` `unsupported_custom_rule` | `teardrops:locked footprints` | `teardrops:deterministic pad` | JSON `teardrops:Deterministic schema` | Unsupported rules prevent a safe edit. |

### Input, preflight and provenance

| Check and identifiers | Fault | Clean control | Report | Limit |
|---|---|---|---|---|
| Board data `input.fills` `input.geometry` `input.locks` `input.materials` `input.nets` `input.spans` `input.units` | `board_input:native positions` | `board_input:native records` | JSON `cli:preserve DSN eligibility` | A missing fact disables the operations that need it. |
| Read and verify `input.invalid` `input.read` `verify.input` | `cli:input errors identify` | `cli:a clean preflight` | JSON Fault | The reader can fail before an audit. |
| Write and operation `operation.failed` `output.write` | `cli:report only the files` | `cli:routes a board, writes` | JSON Fault | A partial write report lists completed outputs only. |
| Geometry and rules `preflight.annular` `preflight.courtyard` `preflight.outline` `preflight.rules` `preflight.stack` | `cli:each input fault` | `cli:a clean preflight` | JSON `cli:preflight reports all` | These checks precede routing. |
| Connectivity and utilization `preflight.pad-count` `preflight.parity` `preflight.unconnected-pin` `preflight.utilisation` | `cli:each input fault` | `cli:a clean preflight` | JSON Fault | These checks need input nets and pins. |
| Editor lock `preflight.editor-lock` | `workflow_parity:preflight.editor-lock` | Same | JSON `py/workflow_parity_126:cli_editor_lock` | A lock file prevents a native write. |
| Board identity `verdict.board_digest_mismatch` | `copperhead_parity:2-layer return-path` | Same | JSON Fault | A digest identifies the board bytes only. |
| Parts against the input board `referee.component_missing` `referee.component_extra` `referee.duplicate_reference` `referee.copper_layer_count` | `input_referee:component set` | `input_referee:clean placed` | API Fault | The check compares two board files. It does not find a fault that is in both files. |
| Pads against the input board `referee.pad_missing` `referee.pad_extra` `referee.pad_pose_mismatch` `referee.pad_shape` `referee.pad_size` `referee.pad_corner_radius` `referee.pad_drill` `referee.pad_plating` `referee.pad_layers` `referee.footprint_mirrored` `referee.assembly_side_violation` | `input_referee:pad deletion` | `input_referee:clean placed` | API `input_referee:standalone downgrade` | The report case asserts `referee.pad_drill` on the console only. |
| Courtyards against the input board `referee.courtyard_deleted` `referee.courtyard_shrunk` `referee.courtyard_overlap` | `input_referee:courtyard deletion` | `input_referee:clean placed` | API Fault | Courtyards that touch are permitted. |
| Fixed parts and board edge `referee.locked_part_moved` `referee.outline_changed` `referee.cutout_changed` | `input_referee:locked component poses` | `input_referee:clean placed` | API Fault | A move of 10 µm or 0.05° is permitted. |
| Nets against the input board `referee.net_partition_changed` `referee.eco_invalid` | `input_referee:netlist partition` | Same | API Fault | An ECO file can permit a swap. The check does not prove that the swap is correct for the circuit. |
| Zones against the input board `referee.zone_semantic_drift` | `zone_signature:drift detection` | `zone_signature:multilayer round-trip` | JSON Fault | The JSON assertion covers the type of drift. The code is asserted in memory and on the console. |
| Moves outside a swap contract `swap.outside_contract` `swap.crosses_groups` `swap.channel_split` `swap.pair_split` `swap.role_changed` `swap.polarity_reversed` | `swap_contract:each illegal move` | `swap_contract:only the legal swap` | JSON `swap_contract:--swap-contract checks` | The report case asserts `swap.crosses_groups` only. The user declares the contract, and the check does not compare it with a data sheet. |
| Swap that loses or copies a net `swap.not_permutation` | `swap_contract:moves that lose` | `swap_contract:only the legal swap` | API Fault | The check compares pads. It does not examine the copper. |
| Contract pad not on the board `swap.pad_missing` `swap.pad_ambiguous` | `swap_contract:each contract pad` | Same | API Fault | Two pads with one number and one net are permitted. |
| Inverse of a swap `swap.inverse_failed` | `swap_contract:the JSON record escapes` | `swap_contract:the record and its inverse` | JSON Fault | **Test gap.** No input can cause this refusal, because the earlier checks accept complete permutations only. The fault case writes a record made by hand. It does not test the comparison. |
| Net class pattern without a net `preflight.unmatched-netclass-pattern` | `rule_coverage:NVMe slash mismatch` | `rule_coverage:clean project yields` | JSON/HTML `rule_coverage:HTML escapes names` | The check compares names. A match does not prove that the rule is correct. |
| Custom rule selector without a net `preflight.unmatched-dru-selector` `net_name` `net_class` `diff_pair` | `rule_coverage:dead .kicad_dru` | `rule_coverage:clean project yields` | JSON Fault | The last three identifiers give the type of selector. |
| Hidden pattern and unused class `@rule_coverage` `rule_coverage.shadowed-netclass-pattern` `rule_coverage.unused-net-class` | `rule_coverage:warnings alone preserve` | `rule_coverage:clean project yields` | JSON Fault | These warnings do not change the preflight result. |
