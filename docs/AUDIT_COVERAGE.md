# Item 142. Electrical and manufacturing checks

The first table follows the [eleven recommendations in REPORT-04](research/parallel-deep-research-2026-12-16/REPORT-04-si-pi-emc-constraints.md#synthesis).
The source lines refer to [main at 3d9e25e4](https://github.com/lfarrand/hyperroute/tree/3d9e25e4a27f0f474f31b414ab2ac23fc8fdc1dc) on 21 December 2026.

Source files are in `src/`. Test files are in `tests/`. The last column gives proposals for Lee.
The synthetic examples show what each check can detect. They do not certify a board.

| Rank and check | Source | Evidence | Limit or proposal |
|---|---|---|---|
| 1. Constraint profiles | `routing_plan.cpp:2653` | `test_routing_plan.cpp:415` rejects bad versions. The tier fixture accepts a preset and rejects a revision object. | Give each limit a source, units, scope and role in a new profile item. |
| 2. Reference planes | `board_audit.cpp:1243` | `test_reference_transition.cpp:52,261` checks both reference islands and capacitor connections. Item 140 records [29 boards](RETURN_VIA_AUDIT.md). | Unknown fill or stack data can prevent a result. Measure the local return detour around obstacles separately. |
| 3. Pin order and delay | `pin_audit.cpp:215` | `test_pin_constraints.cpp:137,183,230` checks fly-by taps, tees, stars and barrels. Item 141 checks final copper. | The DSN estimate assumes FR4. Add package delays before a timing decision. |
| 4. Residual stub | `via_spans.cpp:293` | `test_via_spans.cpp:906` checks backdrill. Two unused steps exceed 350 µm at 200 µm per step and pass at 175 µm. | Without thickness the physical limit gives no warning. Use actual layer heights and drill tolerance in a new item. |
| 5. Fabricator limits | `fab_profile_audit.cpp:1450`, `board_audit.cpp:4161` | `test_fab_profile_audit.cpp:151,390` checks dated profiles, annular rings, drills and pads. The drill fixture accepts both ring widths. | Items 115 and 190 cover layer selection and dated capabilities. Confirm the service revision, finish and finished hole convention with the supplier. |
| 6. Insulation | `region_infer.cpp:3092` | `test_region_infer.cpp:599` checks a placement margin. The surface gap fixture changes 0.3 mm to 3 mm without an insulation warning. | Add separate air and surface paths across slots. Require an approved standard, voltage, material and pollution class. |
| 7. Parallel runs | `diff_pair_inspector.cpp:800` | `test_diff_pair_inspector.cpp:836` separates pair coupling from impedance. The single-ended fixture changes overlap from 20 mm to 2 mm. | Add exposure limits by layer, gap, victim and aggressor for single-ended nets. |
| 8. Near-end and far-end crosstalk | `diff_pair_inspector.cpp:1645` | `test_diff_pair_inspector.cpp:415,1352` checks the deferred state and JSON. | Compare a numerical model with measured coupons at known edge rates and terminations before a voltage limit. |
| 9. Power loops | `teardrops.cpp:2777`, `board_audit.cpp:5480` | `test_commutation_loop.cpp:322` compares three layouts. The decoupling fixture keeps a 6 mm supply path with 8 mm and 28 mm returns. | Measure the capacitor return path separately. Partial inductance alone cannot establish network impedance. |
| 10. Corners and balance | `board_audit.cpp:3147,5396,5486` | `test_audit_report.cpp:225` checks corner radii. Half the bottom fill changes the zone signature without a balance warning. | Add window and layer copper fractions and compare thermal contacts at opposite pads. Treat missing fills as unknown. |
| 11. Board edge and via fence | `router_grid.cpp:999` | `test_power_planes.cpp:884` checks plane connections. A fence interval of 7 mm instead of 4 mm gives no hygiene fault. | Add a frequency-specific edge and fence check on a named reference. Compare field scans before a pitch limit. |

Run `kr_tests "[item142]"` for the gap fixtures and the additional controls.
The [board audit cases](../tests/test_board_audit.cpp) use test dimensions. Do not use these values as design limits.

## Evidence by check

Run `python3 tests/python/test_checks.py` from the repository root.
The test compares this list with the source and all 147 codes in the [guide](USER_GUIDE.md).
Some codes identify an object, a refusal or an input error. The list includes these codes to detect changes in scope.
It also covers public audit functions, board report fields (`@`) and checks without a guide code.

A reference such as `board_audit:whole-board SI` gives the file `tests/test_board_audit.cpp` and a unique part of the case name.
A Python reference starts with `py/` and uses `tests/python/test_*.py`.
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
| Thermal refinement and return current | `workflow_parity:return-current density` | `board_audit:Return current below` | JSON `workflow_parity:second runtime solve` | Only the refinement result has a report assertion here. |
| Copper weight | `workflow_parity:2 oz copper advisory` | Same | API Fault | Advisory copper weight does not override the rule floor. |
| Foreign pour penetration `audit_foreign_pour_via_piercing` | `workflow_parity:foreign-pour via` | Same | API Fault | The cost applies to foreign copper only. |
| Narrow power runs | `workflow_parity:joined power-net` | `board_audit:IMU spacing` | API Fault | A narrow run can have an alternate path. |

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
| Outline and footprint `no_board_outline` `outside_board_outline` `footprint_keepout_collision` `courtyard_overlap` | `placement_io:placement legality` | Same | API `placement_io:no-outline refusal` | Only the applicable side and keepouts count. |
| Placement legality `out_of_bounds` `cutout_collision` `keepout_collision` `hard_fence_violation` `locked_part_moved` `clearance_violation` | `placer:Hard-constraint legality` | `placer:Reference-free coordinate` | JSON Clean | The placement report uses the declared hard constraints. |
| Fence feasibility `contradictory_hard_fences` `fence_outside_outline` `fixed_part_fence_conflict` `member_too_large_for_fence` `overfull_hard_fence` | `placer:Pre-placement floorplan` | `placer:Reference-free coordinate` | JSON Fault | Area alone cannot prove a legal placement. |
| Member resolution `unresolved_glob` `unresolved_group` `unresolved_ref` `unresolved_sheet` | `placer:Pre-placement floorplan` | `placer:Reference-free coordinate` | JSON Fault | An unresolved group has no reliable membership. |

### Manufacture and conversion

| Check and identifiers | Fault | Clean control | Report | Limit |
|---|---|---|---|---|
| Fabricator selection `dru.fab_profile_layer_mismatch` `dru.fab_profile_unknown` `dru.fab_profile_unsupported_layers` | `copperhead_parity:fab profile layer gate` | Same | API `fab_profile_audit:CLI --fab-profile` | The catalog has a finite set of layer counts. |
| Drill range `audit_fab_drills` `fab-rules.min-drill` `min_drill` `pth_pad` `npth_pad` `via` | `audit_report:Unified reports separate` | Same | JSON/HTML Fault | A drill limit alone gives no ring width. |
| Maximum hole `fab-rules.max-drill` `max_drill` | `audit_report:read-only unified` | `audit_report:Unified reports separate` | JSON/HTML Fault | The diameter limit applies to holes on the input board. |
| Depth and inside radius `audit_inside_corners` `@inside_corners` `fab-rules.max-drill-aspect` `fab-rules.min-inside-radius` | `audit_report:Fabrication advice` | `audit_report:Inside corners` | JSON/HTML Fault | A missing depth or an open contour limits the result. |
| Hard limits `audit_board_fab_profile` `@fab_profile` `below_min_pth_annular_ring` `below_min_via_drill` `below_min_via_pad` | `audit_report:Unified reports separate` | Same | JSON/HTML Fault | Use the actual service limits before release. |
| Via separation `via_to_via` | `board_audit:A module over` | Same | JSON/HTML Fault | Only overlapping drill spans count. |
| Hole walls `pth_to_hole` `pth_to_copper_outer` `pth_to_copper_inner` `npth_to_copper` `via_to_copper` | `fab_profile_audit:native KiCad hole` | Same | JSON/HTML `audit_report:Unified reports separate` | The outer and inner layers have different limits. |
| Process cost `small_via_surcharge` `filled_capped_via_required` | `fab_profile_audit:small_via_surcharge` | `fab_profile_audit:native KiCad hole` | JSON/HTML `audit_report:Rail and process` | A surcharge does not give a price. |
| Gerber clearance and erosion `audit_gerber_fab_profile` `copper_spacing_violation` `fragile_sliver_connection` | `fab_profile_audit:native hard drill` | `fab_profile_audit:sliver bridge fails` | JSON `py/fab_sliver_190:five_mutation` | A width erosion check cannot predict etch yield. |
| Gerber shorts and opens | `py/fab_output_check:fault_1_deliberate` | `py/fab_output_check:clean_two_net` | JSON Fault | The IPC-D-356 reference must correspond to this job. |
| Missing plated drill | `py/fab_output_check:fault_2_missing` | `py/fab_output_check:clean_two_net` | API Fault | The open depends on the plated layer span. |
| Drill registration and annulus | `py/fab_output_check:fault_4_shifted` | `py/fab_output_check:clean_two_net` | API `py/fab_output_check:fault_3_severed` | A missing plated hit can also cause an open. |
| Gerber attributes | `py/fab_output_check:fault_5_mislabelled` | `py/fab_output_check:clean_two_net` | JSON Fault | Net labels cannot repair copper. |
| Schematic parity | `py/schematic_parity:mocked_kicad_cli` | Same | JSON Fault | The offline case uses a simulated CLI. Unsupported headers cause a refusal. |
| Stitch clearance | `workflow_parity:stitching clearances` | Same | API `copperhead_parity:auto ground stitching` | The chosen pitch does not ensure a continuous fence. |
| Zone diagnostic location | `workflow_parity:zone violations localize` | Same | API Fault | The nearest pad gives an approximate location. |
| Zone inventory and shape `audit_zone_conversion_parity` `@zone_signature` `zone_extra` `zone_missing` `layers_changed` `layers_dropped` `outline_changed` | `zone_signature:drift detection` | `zone_signature:multilayer round-trip` | JSON Fault | A signature records conversion differences only. |
| Zone settings and fill `connect_pads_changed` `priority_changed` `settings_changed` `filled_area_drift` `pad_contact_drift` | `zone_signature:drift detection` | `zone_signature:multilayer round-trip` | JSON Fault | Fill parity needs actual polygons. |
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
