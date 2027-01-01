# HyperRoute architecture (v0.1, CPU backend)

The C++ namespace `kr`, the `include/kr/` headers, the `kr_core` library and the `KR_*` build
options and test variables keep their original short prefix; the program, the plugin and the
releases are named `hyperroute`.

```
DSN text ──► sexpr ──► dsn_reader ──► Board ──► router ──► RouteResult ──► ses_writer ──► .ses
                                         │          │
                                         └─► obstacles (static items + spatial index)
                                                    └─► verify (exact re-check)
```

| Module | Role |
|---|---|
| `sexpr` | S-expression reader with Specctra quirks: `(string_quote ")`, atoms containing `[ ] : -`, no escapes, and a pin reference with a quoted id (`"TA-101"-1`, `P1-"A-1"`) read as one atom that records which hyphen separates the part from the pin (`SNode::pin_dash`). Errors carry line numbers. |
| `board_input.cpp`, `board_input.hpp`, `input_facts.hpp` | Item 164. The source, units, scope and state of each fact that a board reader supplies. |
| `hr_format` | `include/kr/hr_format.hpp` and `src/hr_format.cpp` read, inspect and atomically write [binary PCB documents](HR_FORMAT.md). `src/native_records.hpp` shares the token reader and entity decoder with the text format. `tests/test_hr_format.cpp` checks round trips, limits, CLI routing and desktop saves. `fuzz/fuzz_hr_format.cpp` exercises the bounded decoder with seeds in `fuzz/hr_corpus/`. |
| `native_board_model.cpp`, `native_board_model.hpp` | Item 370. The native reader supplies the board, project rules and retained copper for routing. The model keeps the original records for board output. See `tests/test_native_board_model.cpp`. |
| `cross_format.cpp`, `cross_format.hpp` | Items 168, 244 and 536. Validates native copper on read-back and publishes verified copies. Headless cross-format board loader, canonical fact comparator, supplement SHA-256 verifier, lossless Specctra `.ses` eligibility and round-trip checker, and free-angle 10-angle plus 3-arc format accuracy checks across `.ses`, `.kicad_pcb`, and RS-274X Gerber. |
| `native_copper_writer.hpp`, `native_copper_writer_internal.hpp`, `altium_writer.cpp`, `allegro_writer.cpp` | Item 536. Opt-in copper output. Check CFB sector ownership and ALGR object sizes before adding tracks, circular arcs and vias. Keep the original streams or object payloads. See [the format limits](CROSS_FORMAT.md#write-native-copper-to-a-copy-item-536) and `tests/test_native_copper_writer.cpp`. |
| `allegro_reader.cpp`, `allegro_reader.hpp` | Item 166. Clean-room native Cadence Allegro binary `.brd` reader and optional Extracta supplement reader. |
| `eagle_reader.cpp`, `eagle_reader.hpp` | Item 492. EAGLE XML board input and source objects for the common checks. |
| `altium_reader.cpp`, `altium_reader.hpp` | Item 165. Clean-room reader for native Altium Designer binary `.PcbDoc` files and `.PrjPcb` project variants. |
| `gerber_drill.hpp` | Item 595. Check file and tool plating and layer spans in both drill readers. |
| `gerber_x3.hpp`, `gerber_x3.cpp` | Item 679. Write fitted top and bottom X3 component layers and a SHA-256 sidecar. Read back flashes and linear outlines independently and compare both layers with the selected assembly and CPL. Pass the transformed board for a panel. Both faces use drill-relative X right and Y up. The bottom X3 angle differs from the native board angle by 180 degrees. Body, courtyard and pad envelopes retain distinct aperture functions. `tests/test_gerber_x3.cpp` also reads the output with the artwork reader. |
| `gerber_netlist_cert.cpp`, `gerber_netlist_cert.hpp` | Items 506 and 595. Read metric plots and drill files in integer nm. Compare the two copper bounds with the schematic pins. Give contact points and separating planes for an independent check. |
| `ipc_d356a.cpp`, `ipc_d356a.hpp` | Item 675. Write metric IPC-D-356A bare-board sites and read metric or inch records. Compare a panel test netlist with transformed golden boards, including net identity, drill spans and mask access. This check covers the supplied sites only. It does not derive connectivity from artwork. |
| `easyeda_pro_reader.cpp`, `easyeda_pro_reader.hpp` | Item 618. Offline V2 archive and V3 log inspection, revision selection, footprint placement and per-record loss audit through `BoardInput`. |
| `easyeda_reader.cpp`, `easyeda_reader.hpp` | Item 493. Clean-room offline reader for EasyEDA Standard PCB JSON documents (`docType` `"3"`). Identifies the document type before conversion, rejects EasyEDA Pro archives/JSON and schematic documents, resolves local embedded `LIB` packages, 10-mil coordinate scale, layers, slotted pads, tracks, arcs, vias, pours and plane cutouts without network access, reports unknown shapes, unresolved remote library parts and missing rules, and enforces inspection-only mode until the common Item 164 contract confirms routing eligibility. |
| `gerber_reader.cpp`, `gerber_reader.hpp` | Item 167. Clean-room RS-274X (with X2/X3 attributes), `.gbrjob` / versioned manifest, and XNC / Excellon drill reader with exact dark-minus-clear surviving copper, cross-layer plated connectivity, preserved drill cut boundaries (`G85` and `M15`..`M16`/`M17`, item 399), attribute conflict detection, and Item 164 eligibility checks. |
| `fab_price_tier.cpp`, `fab_price_tier.hpp` | Item 271. `--fab-price-class` reads a native board and reports sourced class limits, features and change counts. It uses gap locations from `fab_board_limits.cpp` to exclude copper joins. It runs separately from the routing and DRC checks. |
| `workbench_palette_drawer.cpp`, `workbench_palette_drawer.hpp` | Item 440. Command search, drawer state, grouped parts, check revisions and reversible KiCad fabrication rule edits. |
| `dual_limit_drc.cpp`, `dual_limit_drc.hpp` | Item 703. The read-only comparison keeps the production fabrication audit intact and attributes measured gaps and widths against explicit project minima in integer nanometres. Only project errors enter the tolerance band. The cached-fill audit counts continuous copper contacts around straight and circular pad edges and distinct same-net track exits on each layer. Solid, disabled, missing-fill and unsupported pads have no spoke verdict. `format_dual_limit_drc_json` reports both audits without a refill or a KiCad subprocess. |
| `factory_process_dfm.cpp`, `factory_process_dfm.hpp` | Item 674. Library calls check selective-wave travel, paste metal volume, press tooling, coating and wick paths, specialty finishes and depaneling strain in panel coordinates. Missing profiles give unknown. For a reviewed list of sensitive nets and regions, the generator uses the item 269 density grid to add isolated copper graphics up to a per-cell target on one layer. It reserves whole zone outlines and projects protected copper through the stack. The reported change is geometric area, without a warp prediction. The caller supplies project clearance floors and checks the edited board in KiCad. |
| `command_predictor.cpp`, `command_predictor.hpp` | Item 700. [Local command suggestions](#local-command-suggestions-item-700) rank enabled palette actions using the editor state and opt-in history. |
| `fab_profile_audit.cpp`, `fab_profile_audit.hpp` | Items 190, 373, 392, 399, 414. Dated fabrication capability profiles, strict user-supplied fabrication limit files (`--fab-limits-file`, explicit `mm`/`um` units, `source: "user-supplied"`, item 414), explicit sorted `unchecked_limits` reporting across built-in and custom profiles, hole-class clearance rules (`pth_to_copper_outer`, `pth_to_copper_inner`, `npth_to_copper`, `pth_to_hole`, `via_to_via`, `via_to_copper`), straight plated slot width and length-to-width ratio checks in drill files (`below_min_plated_slot_width`, `below_min_plated_slot_length_ratio`, item 399), process-option surcharge classification (`small_via_surcharge`, `filled_capped_via_required`), via protection types that a profile offers (`via_protection_not_offered`, `via_protection_not_confirmed`, `via_in_pad_not_permitted`), kept separate from hard capability failures, and width-eroded physical Gerber connectivity with exact continuous erosion, tangent-circle width measurement for islands and bridges, and narrow dead-end branch detection (`fragile_sliver_connection`, `below_min_track_width`, without net-label repair). |
| `outline_shapes.cpp`, `board_shapes.hpp` | Item 377. The one reader of the `Edge.Cuts` shapes (line, arc, circle, rectangle with radius, polygon with arcs, Bezier curve) for the audits, the placer, the teardrops, the length tuner, the pair tools and the finding locations. `outline_shape()` in `tools/kicad_noswig.py` is the same reader for the Python tools. |
| `fab_margin_route.cpp` | Item 331. With `--fab-recommended`, the first pass uses the preferred via ring and component hole clearance on the outer layers. The second pass keeps the first copper fixed. It tries only open connections at the minimum and checks the combined route. |
| `fab_weight_mask_rules.cpp`, `fab_weight_mask_rules.hpp` | Item 331. The optional board audit selects exact supplier limits for copper foil and mask color. It reports recommended margins separately from hard limits. |
| `fab_profile_conditions.cpp` | Item 263. Attach dated supplier evidence to the limits in `kFabLimits`. Check layer count and nominal copper before measuring the board. A mismatch skips the affected limits and makes a selected check incomplete unless an applicable rule fails. The native copper and hole checks identify applicable unconfirmed HDI limits and the OSH Park via clearance to inner copper before the distance filters. The explicit board audit reports each as `fab_unverified_limit`. |
| `fab_board_limits.cpp`, `board_shapes.hpp` | Item 329. Track width, copper spacing, via ring and edge distance of a board file against the fabrication profile (`below_min_track_width`, `copper_spacing_violation`, `below_min_via_annular_ring`, `copper_to_board_edge`), with the exact pad shapes of the board verifier and a list of the limits that the audit did not check. |
| `dsn_reader` | Clean-room DSN → `Board`: layers (index 0 = top), outline, rules, net classes, padstacks, images, placement, network, wiring. A pin a net names that no placed part has is counted (`Board::pins_not_found`, `connections_not_attempted`), never only warned of. |
| `board` | `Board` helpers, and rule floors (`apply_rule_floors`): widths and clearances the DSN can't carry, raised on the matched nets before routing, so the grid, the static obstacles and the verifier all see them. |
| `pour_cost` | `src/pour_cost.cpp` and `src/pour_cost.hpp` measure the union of the pour outlines on each copper layer for `--pour-layer-cost` and run post-export off-grid narrow-gap recovery (`recover_narrow_gaps`) for open signal connections when poured inner-layer costs are active or the operator selects `--c10-pad-recovery`. |
| `via_stubs` | Read-only native via audit (`include/kr/via_stubs.hpp`, `src/via_stubs.cpp`, item 340). It uses the copper centres and each dielectric ply in `KiCadStackup`. It reads contacts on the original span to detect a back drill that cuts a contact. The board and unified reports use the same result. |
| `via_transition_synth` | `ViaTransitionSynthesizer` (`include/kr/via_transition_synth.hpp`, `src/via_transition_synth.cpp`, item 661) screens differential launches and exports a six-layer verification fixture. See [Differential via transitions](#differential-via-transitions). |
| `backdrill`, `backdrill_main` | The separate `kr_backdrill` command controls unused inner rings and prepares and checks drill files (item 609). See [Inner rings and controlled-depth drills](#inner-rings-and-controlled-depth-drills). |
| `via_span_congestion` | Item 549. `include/kr/via_span_congestion.hpp` and `src/via_span_congestion.cpp` compare destination history, mean barrel history and an extra occupancy cost over the copper span. Only the standalone experiment uses these prices. |
| `hdi_lamination.cpp`, `hdi_lamination.hpp` | Item 662. `audit_pcb_hdi` checks a native board against a sequential press, drill and fill graph. The fabricator supplies the ply and plating data and the limits for the selected IPC-2226A or IPC-6012E/F revision and class. A geometry pass alone never qualifies a build. See [HDI coupon evidence](#hdi-coupon-evidence). |
| `via_spans` | Blind, buried and micro-via span data model (`include/kr/via_spans.hpp`, `src/via_spans.cpp`; plan item 66): `ViaKind`, `LayerSpan`, `DrillPairRule`, `ViaInPadPolicy`, `ViaSpanRules`, deterministic `parse_via_span_spec()`, `validate_via_span_rules()`, backdrill/stub-span checks, and `spans_overlap()` / `via_touches_layer()` helpers. |
| `via_protection` | Item 267. IPC-4761 via protection (`include/kr/via_protection.hpp`, `src/via_protection.cpp`): the three states of each KiCad 10 field, the board default and the type (none, I to VII, or other). `KiCadPcb::write_with_edits()` carries the stored fields to a new via at the same net, place and layers. `lost_via_protection()` and `uncarried_via_protection()` name each loss. `Board::forbid_via_in_pad` makes the router and the verifier refuse a new via on any pad. |
| `geometry` | Circles, capsules (tracks, ovals, paths) and polygons, with exact point/segment/shape distances. Micrometres, y up. |
| `exact_geometry` | Item 239 (`include/kr/exact_geometry.hpp`, `src/exact_geometry.cpp`). Exact side, crossing and tangent tests for free-angle paths on 64-bit integer coordinates, and one order for candidate paths by length, net name and points. No tolerance and no 128-bit compiler type. `taut_corridor_shorten()` in `src/smooth.cpp` (item 242) uses it for corridor homotopy, self-crossing checks and candidate order. |
| `ai_autofix_studio_bridge.cpp`, `ai_autofix_studio_bridge.hpp` | Item 736. Checks scoped repair previews across active disciplines before human approval, records rollback and undo, and validates power, pins and placement for multi-block board plans. Both paths export deterministic offline JSON. |
| `ai_house_style_learner` | CG-6. `include/kr/ai_house_style_learner.hpp` and `src/ai_house_style_learner.cpp` keep opt-in workspace preferences and bounded feedback counts in `.hyperroute-house-style.json`. Project, fab and safety rules take precedence. Only verified fixes can earn a ranking boost. Team exports and prompt context omit notes and feedback. The host controls consent and can erase the profile with `reset_all()`. |
| `ai_prompt_refiner` | CG-4. `include/kr/ai_prompt_refiner.hpp` and `src/ai_prompt_refiner.cpp` apply atomic offline edits to a branching board history. Each turn checks rail loading, voltage domains, footprint area and RF clearances. JSON and HTML show cost, part count, area, headroom and revision-bound ERC, DRC and SPICE results. Only a fresh verifier callback can supply proof. |
| `ai_spatial_tools` | Item 757. `include/kr/ai_spatial_tools.hpp` and `src/ai_spatial_tools.cpp` measure switching loops, reference gaps, pin escapes and routing bottlenecks, and export bounded local SPICE slices and versioned JSON offline. |
| `ai_repair_ranker` | Item 631. `include/kr/ai_repair_ranker.hpp` and `src/ai_repair_ranker.cpp` replay a fixed queue of conflict solver choices and refill repairs on copies. Only earlier complete passes supply cell and via counts. Imitation ranks by verified success rate. Offline reinforcement learning ranks by mean faults cleared per expansion for terminal actions. Missing evidence for any action keeps the fixed order. The conflict solver checks the session geometry. The CPU checks clearance and pad connections. A separate checker must confirm the refill, locks, rules and fault locations. The default router does not call the ranker. |
| `ai_engineering_workflows` | Item 758. `include/kr/ai_engineering_workflows.hpp` and `src/ai_engineering_workflows.cpp` bind eight pre-fab checks to the board digest, rank verified open-net repairs with no new DRC faults and stage approved schematic and PCB patches as one undoable edit. Local suggestions cannot supply evidence. Missing checks stay unassessed. Each workflow exports JSON and standalone HTML. |
| `exact_raster` | Item 212. `src/exact_raster.hpp` and `src/exact_raster.cpp` define the integer stamp, zone mask, four-connected island IDs and squared distance table. With `KR_ENABLE_METAL=ON` on Apple, `experiments/native_gpu/raster_metal.mm` borrows page-aligned tables. Set `RouterOptions::raster_audit` to compare the strict masks in `src/router_grid.cpp` and the zone masks and labels in `src/power_planes.cpp` with the original CPU cells before use. The default is null. Unsupported geometry stays on the CPU. `tests/test_exact_raster.cpp` checks every cell and the routed session. |
| `drc_refill_repair` | Item 548. The optional tool `tools/drc_refill_repair.py` compares two private boards after a refill. The files `include/kr/drc_refill_repair.hpp` and `src/drc_refill_repair.cpp` select new tracks and vias and try two local windows. The program `src/drc_refill_repair_main.cpp` checks each trial with `verify_routes()`. KiCad must confirm the result before the tool can replace the target. |
| `free_angle_window` | Item 240 (`include/kr/free_angle_window.hpp`, `src/free_angle_window.cpp`). Read-only bounded-window path search comparing on-grid 45-degree, off-grid 45-degree and free-angle paths against the bare board and against routed copper, with `kr::exact` checks, exact `verify_routes()` certification and counted operations. [Item 319](../bench/sweeps/2026-12-26_item319-grid-shifts/README.md) uses only the grid stage. Each origin has its own terminals, edges and via sites. The router does not use it. |
| `conflict_path_preview.cpp`, `conflict_path_preview.hpp` | Item 279. A display-only search finds the fewest conflicts on a specified grid. It marks each obstacle and checks the added findings per net pair with `verify_routes()`. Only `--preview-conflicts NET` adds the selected connection to the JSON report. The IPC plugin displays that payload in a separate read-only dialog before session conversion. |
| `complete_draft_preview.cpp`, `complete_draft_preview.hpp` | Item 502. On request, the preview checks all proposed paths together and shows conflicts and missing paths separately from the legal result. |
| `FabRuleCheck` | For a tier request, `src/verify.cpp` checks the same copper against the original and selected inputs. The CLI, plan and audit share the result. Only the round trip can supply native evidence. `tools/kicad_roundtrip.py` compares the original rule files and identifies the nets and dimensions for each new KiCad error. |
| `obstacles` | The router and verifier share a `SpatialIndex` of static copper and keepouts. Its offset table has a limit of 16 buckets per item, with a floor of 64 and a ceiling of 4 million. When a larger pitch is necessary, queries return hits in the original bucket order, then in item order. Pull-tight, taut paths and fillets use `DynamicBuckets`. They keep the original pitch and allocate lists in groups of 256 buckets on the first insertion. |
| `estimate` | Item 123 (`include/kr/estimate.hpp`, `src/estimate.cpp`). Plan nets and calculate grid dimensions without allocating cell arrays. Apply the StudyPC time and working-set fits from `tools/fit_estimate.py` and format text or JSON. |
| `copper_legalize` | With `--relax-rescue`, `src/router_repair.cpp` tries to connect open pads at 60% and 80% clearance. Each trial uses a copy of the route. `src/copper_legalize.cpp` projects contacts in sequence. A bounded quadratic solve then moves adjacent tracks together. The router checks the original rules and pad connections before it accepts a change. It retries rejected branches at full clearance. |
| `router` | Grid router: negotiated congestion with A*. One class, `GridRouter`, defined in `src/router_internal.hpp` with its threading rules; its stages are split over `router.cpp` (the run, its phases, export, diagnostics), `router_grid` (grid choice, static stamping, via classes, terminals), `router_search` (A*, corridors, connection routing, with the post-negotiation backward heuristics in `src/heuristic.hpp` and opt-in negotiation corridor-parallelism profiling in `src/corridor_profile.hpp`), `router_negotiate`, `src/router_bounds.cpp` (item 208, opt-in frozen occupancy and static distance tables), `router_endgame` (settling conflicts, second chance), `router_repair` (rip-up repair, witnessed repair, bounded shove, local blocker repair, joint conflict repair, and opt-in `--core-grow` UNSAT-core window doubling, plan item 228), `router_speculate` (units of the second chance and of repair run ahead on replicas, plan item 13), `router_escape`, `router_cleanup`, `router_incremental` (existing copper as part of the tree) and `router_portfolio` (opt-in deterministic multi-strategy parallel portfolio, plan item 78). |
| `portfolio_pareto` | Item 280 (`include/kr/portfolio_pareto.hpp`, `src/portfolio_pareto.cpp`). The router and its tests share the pad connectivity check in `src/copper_connected.hpp`. After the portfolio workers join, the optional `on_portfolio_choice` callback receives verified sessions in order of open connections, via count and length in nanometres. The CLI embeds these sessions in the report for selection in the IPC preview. The automatic ranking stays separate. |
| `via_price_hull` | Item 498 (`include/kr/via_price_hull.hpp`, `src/via_price_hull.cpp`). The lower convex hull gives exact via price ranges and ties for verified variants with identical pad connectivity. |
| `variant_portfolio` | Item 135 (`include/kr/variant_portfolio.hpp`, `src/variant_portfolio.cpp`). The CLI runs the normal route first. With `--variant-portfolio`, a fixed table uses the layer count, pad pitch and density to order five variants. The selector checks clearance, pad groups and connection counts before it compares the routes. |
| `ai_tool_reasoning_loop` | Item 735. `include/kr/ai_tool_reasoning_loop.hpp` and `src/ai_tool_reasoning_loop.cpp` bound local model turns and tool calls. The host supplies approved board and BOM facts, required inputs and a step-limited SPICE callback. Calculators use supplied or cited values. Only verified claims may be displayed. Schema 1 JSON records the calls, refusals and multi-hop qualification results. |
| `ai_route_trace` | Item 626. `include/kr/ai_route_trace.hpp` and `src/ai_route_trace.cpp` save the negotiation choices for a profiled conflict replay. See "Route decisions". |
| `ai_route_proposals` | Item 629. `include/kr/ai_route_proposals.hpp` and `src/ai_route_proposals.cpp` run separate CPU trials for net order and via price. Only the offline caller can request them. |
| `tools/ai_moe_kv_bench.py` | Item 770. Interleaves local sparse expert and KV cache trials through a telemetry driver or offline fixture. Checks peak and idle GPU memory and item 634 parity against FP16. Only exclusive runs rank qualifying arms by decode throughput per peak GPU MB. |
| `ai_portfolio_selector` | Item 630 (`include/kr/ai_portfolio_selector.hpp`, `src/ai_portfolio_selector.cpp`). The [offline selector](#offline-portfolio-trials-item-630) compares measured arms on separate design families. |
| `conflict_replay` | Item 553. `include/kr/conflict_replay.hpp` and `src/conflict_replay.cpp` record conflicts for offline review. See "Conflict locations". |
| `wave_replay` | One recorded wave of wide-batch negotiation (`include/kr/wave_replay.hpp`, `src/wave_replay.cpp`, `src/router_wave.cpp`; plan item 209): the versioned file format, the comparison of results, and the replay of the searches on the CPU or on a kernel. See "A recorded wave". |
| `clear_path_recovery` | `src/clear_path_recovery.hpp` and `src/clear_path_recovery.cpp` supply two optional passes after pull-tight. Each pass checks clearance and pad connections before it changes the route. |
| `escape_site_density` | Item 551. `include/kr/escape_site_density.hpp` and `src/escape_site_density.cpp` estimate the space for pad escapes. The trial uses a copy of the board. It does not reserve copper or change the placer or router defaults. |
| `escape_lanes` | Opt-in directional escape lanes and ordered bus fan-out planner (`include/kr/escape_lanes.hpp`, `src/escape_lanes.cpp`; plan item 55, `--escape-lanes`): classifies regular 2D BGA pin arrays and multi-row connector/bus headers while skipping irregular pad clusters, ranks signal layers by H/V direction and return-plane adjacency within permitted via spans, performs topology-first monotonic layer decomposition and ordered boundary exit allocation with exact `StaticChecker` and inter-lane clearance verification, and hands off clearance-verified escape stubs/lanes into `GridRouter`. |
| `job_spec` | `include/kr/job_spec.hpp` and `src/job_spec.cpp` define the 1 MiB UTF-8 request and terminal result formats. `src/cli.cpp` sends both forms of the command to the same parser. `tests/test_job_spec.cpp` compares session bytes and expansion counts. |
| `ai_kv_offload_manager` | Item 768. `include/kr/ai_kv_offload_manager.hpp` and `src/ai_kv_offload_manager.cpp` share one board prefix in worker slot 0. Panel leases defer idle offload. The worker reports remaining GPU bytes after release. Only the current model, board, rules, datasheet bundle and quantization can restore the SHA-256 checked snapshot from RAM or a private local directory. |
| Shared worker I/O | `include/kr/worker_frame.hpp` and `src/worker_frame.cpp` read and write bounded frames. `include/kr/input_sha256.hpp` and `src/input_sha256.cpp` supply the same SHA-256 function to the workers, board readers and part cache. |
| Native assets | `include/kr/hr_asset_format.hpp` and `src/hr_asset_format.cpp` implement the [native sheet, symbol, footprint, library and project formats](HR_ASSET_FORMATS.md). `tools/hr_asset_cli.cpp` builds `hyperroute-asset`. `tests/test_hr_asset_format.cpp` checks the wire format and CLI. `fuzz/fuzz_hr_assets.cpp` exercises the readers with seeds in `fuzz/hr_asset_corpus/`. |
| `ai_copilot_controller` | `src/ai_copilot_controller.cpp` packs the board and selection for a local inference worker, resolves streamed citations against the active inventory and exposes the HUD state as version 1 JSON. The host verifies patch cards and commits immutable board revisions for single-step undo and redo (item 734). |
| `worker_protocol` | `include/kr/worker_protocol.hpp` and `src/worker_protocol.cpp` frame and check the private protocol. `src/worker_server.cpp` handles one request at a time and monitors a separate control pipe. It retains four document handles in FIFO order. Equal SHA-256 fingerprints require a full DSN, companion and rule comparison before reuse. Each route checks the files again and uses the daemon's grid scope. A single pending progress sample keeps pipe writes off the routing thread. `src/cli.cpp` shares the typed job executor with the file interface. |
| `worker_client` | `include/kr/worker_client.hpp` and `src/worker_client.cpp` supervise one child in a Windows Job Object or a POSIX process group. `tests/test_worker_protocol.cpp` checks the wire format, route parity, cancellation, owner loss and restart. |
| `editor_extension_api` | Item 696. `include/kr/editor_extension_api.hpp` and `src/editor_extension_api.cpp` preview a pinned local action on the open document. `tests/test_editor_extension_api.cpp` checks grants, subprocess failure and exact undo. See [Local editor actions](#local-editor-actions). |
| Worker activity | The optional protocol 1 capability `activity` adds up to 32 wire bounds to a document progress event. The server takes the bounds from route checkpoints and reverses the DSN Y axis. The client checks the request ID, revision and sequence before it updates the three-slot activity channel. A slow display can miss intermediate frames. The terminal result travels separately. |
| Local AI Copilot | The hidden `open-copilot` action runs `kicad_plugin/hyperroute_ipc/open_copilot.py`. `kicad_plugin/hyperroute_ipc/ai_copilot.py` shows selection facts and Watch without the router or a model. A host can supply a qualified pack. Chat also requires a sandboxed text runtime, trusted framing, a successful load and both model probes. A file path and digest alone cannot qualify a pack. |
| Python worker | `kicad_plugin/hyperroute_ipc/worker_client.py` owns the request, event and control pipes. It drains both diagnostic streams separately. With `HYPERROUTE_WORKER=1`, `kicad_plugin/hyperroute_ipc/hr_core.py` uses typed jobs to keep all CLI options and the full report. `tests/python/test_worker_client.py` compares warm document routes with fresh CLI runs and checks process cleanup. |
| `router_session_daemon` | Editor session protocol and cache (`include/kr/router_session_daemon.hpp`, `src/router_session_daemon.cpp`). Each request starts a new router. Only the parsed DSN and compatible static obstacle maps survive. |
| `global_router` | Standalone, deterministic PathFinder-style negotiated global router (`src/global_router.hpp`, `src/global_router.cpp`; plan item 11, opt-in via `--global-route`) over a 3D coarse capacity graph (`GlobalGraph`, composable via `GlobalGraph::coarsen()` for plan item 31). |
| `rnd_tree` | Fixed-tree Region-Based Net Decomposition (RND) with exact-clearance portals (`include/kr/rnd_tree.hpp`, `src/rnd_tree.cpp`; plan item 81 / Step MC9): thread-count-independent recursive binary spatial partition tree (`RndRegionTree`, depth `1..4`, `2..16` leaf regions), canonical leaf-local vs seam-crossing classification, `StaticChecker`- and pairwise-clearance-verified monotonic portal allocation with layer-direction alternation and blocked-seam `DirectCrossRegion` fallback, leaf sub-problem fragment builder, and deterministic portal stitcher (`stitch_rnd_fragments`). Opt-in: `--rnd-decompose` (`RouterOptions::rnd_decompose`) turns the tree and its portals on, and `--parallel-endgame` (`RouterOptions::parallel_endgame`) the endgame and second-chance waves of `src/router_endgame.cpp` without the tree; both default off, and the report's `rnd_endgame` says what each did. |
| `existing` | Incremental routing's view of existing copper: which pads it joins, and what `--reroute-nets` and `--drop-dangling` remove. Pure functions of the board. |
| `verify` | Independent exact clearance checker, with a zero-overhead through-via fast path, span-aware copper, drill-span, stacked/staggered micro-via, via-in-pad, and stub-span verification when partial-span vias or `ViaSpanRules` are active, and exact circular arc verification (`verify_routed_arcs`) when routed arcs exist (plan item 243). |
| `interactive_gloss` | Selection-scoped Gloss and Retrace (item 656, `include/kr/interactive_gloss.hpp`, `src/interactive_gloss.cpp`, `tests/test_interactive_gloss.cpp`). The engine owns a board and route revision. Select nets, whole wire polylines or vias by index. Gloss simplifies corners, aligns pad entries and centers axial runs. Retrace uses net widths and via padstacks, plus resolved pair rules for two parallel runs. Both check protected intent, exact clearance and physical connectivity before a single Undo/Redo step. |
| `widen_kept` | Checked in-place width repair of kept and routed copper without rerouting (`include/kr/widen_kept.hpp`, `src/widen_kept.cpp`; plan item 118, `--widen-kept NET=UM`). Computes the largest legal width up to the target for each thin segment against foreign copper, pads, holes, keepouts, board edges and DRU rules without moving endpoints, gates the pass behind `ImprovementGate`, and reports before/after widths and remaining thin runs with their layer, coordinates and blocker. |
| `ses_reader` | Clean-room Specctra `.ses` reader (`include/kr/ses_reader.hpp`, `src/ses_reader.cpp`; plan item 86): parses session resolution, `library_out` via padstacks, and `network_out` wires/vias back into micrometres and injects them into `Board::fixed_wires` / `Board::fixed_vias` for `--initial-session` resume. |
| `ses_writer` | Session output: via padstacks in `library_out`, wires and vias in `network_out`, existing wiring re-emitted, Item 243/315 bounded-error arc chording (`<= 0.5 um` sagitta via `arc_chord_count`), and Item 244 exact clearance-preservation checks (`check_ses_clearance_preservation`, `write_ses_with_arcs`) that refuse with `ses.clearance_broken` if coordinate rounding or arc chording breaks a legal clearance. |
| `ses_import_compat` | Item 313 (`include/kr/ses_import_compat.hpp`, `src/ses_import_compat.cpp`, `tests/test_ses_import_compat.cpp`). Checks a Specctra `.ses` file against the documented import feature list of Altium Designer or Cadence Allegro (`--check-ses-target altium\|allegro`). Reports each feature that the target import drops, alters, or rejects with its finding code, line, and object. |
| `checkpoint` | Best-so-far atomic checkpoint writer, async-signal-safe graceful stop (`SIGINT`/`SIGTERM`/`SIGBREAK`/console control via `ScopedSignalStop`), and long-pass progress watchdog (`include/kr/checkpoint.hpp`, `src/checkpoint.cpp`; plan item 86). |
| `native_checkpoint` | Stage-boundary atomic checkpoints and verified resume for native routing plans (`src/native_checkpoint.hpp`, `src/native_checkpoint.cpp`; plan item 369). Writes the updated `.kicad_pcb` board and version 1 `<pcb-out>.checkpoint.json` state after each completed stage, records SHA-256 digests of all inputs and canonical options, refuses any changed input, changed option or corrupt file on `--resume`, and restores exact cross-stage runner state so resumed runs produce byte-identical output. |
| `native_pdf_datasheet` | Items 756 and 771. `include/kr/native_pdf_datasheet.hpp` and `src/native_pdf_datasheet.cpp` read classic tables and PDF 1.5–1.7 cross-reference streams offline, following at most 64 revisions. Free entries mask earlier objects. Plain and Flate streams share byte budgets, including PNG prediction, compressed objects and font-specific ToUnicode maps. Positioned text supplies cited pin, rating, thermal and application data. Only image pages without native text can invoke the optional offline OCR callback. Schema 1 JSON records the source and unresolved OCR per page. All text passes through the same untrusted-data checks. |
| `land_pattern_audit` | Item 850. `include/kr/land_pattern_audit.hpp` and `src/land_pattern_audit.cpp` check native KiCad pads against local drawings. The reader uses the local path checks from item 817. It requires an exact order code and one reviewed drawing. The placement sets the axes. Named pads set the translation. The check cannot rotate a symmetric body to accept a pin swap. `src/cli.cpp` runs the check before native routing. It checks the board digest again at route load. `src/gui_options.cpp` exposes the same controls. The JSON and the offline SVG map use the same findings. See [Land pattern audit](AUDIT_COVERAGE.md#land-pattern-audit) for limits and file formats. |
| `ipc4761_dfsc_audit` | Item 891. `include/kr/ipc4761_dfsc_audit.hpp` defines the offline job and report. `src/ipc4761_dfsc_audit.cpp` uses the rules in `ipc4761_dfsc_altfit.cpp`. It checks each approved order code against the same native footprint. It records the profile, measurements, locations and SHA-256 digest. See [Factory audit](AUDIT_COVERAGE.md#factory-audit) for the limits. |
| `ai_bom_datasheet_indexer` | Item 771. `include/kr/ai_bom_datasheet_indexer.hpp` and `src/ai_bom_datasheet_indexer.cpp` scan regular PDFs below the project's `datasheets/` directory, skipping redirected paths. Exact normalized MPNs outrank packaging suffixes. Ties remain unbound. The indexer reads each selected file once, compares unique pin numbers and named connected rails against cited limits, and returns schema 1 JSON and in-memory `ai_memory::DatasheetSpec` records. The caller controls persistence. `tests/test_native_pdf_datasheet.cpp` builds the PDF fixtures in memory. |
| `ai_datasheet_rag_bboxes` | Item 817. `include/kr/ai_datasheet_rag_bboxes.hpp` and `src/ai_datasheet_rag_bboxes.cpp` index local PDF rows. The worker scans the dropped folder and the project's `datasheets/` folder every five seconds. A refresh reads the files and compares SHA-256 digests. An unchanged file uses the previous result. The next index excludes removed files. The private `local-ai/datasheet-cache/` directory stores results by digest. The worker keeps an in-memory cache if it cannot use that directory. The panel shows file and page errors. It never follows PDF links or symbol URLs. |
| Datasheet evidence | The reader groups text cells on the same baseline. It records pins, absolute limits, junction-to-ambient and junction-to-case resistance, land patterns and layout instructions. Each citation includes the file digest, the exact text and `[page, x0, y0, x1, y1]`. Page numbers start at one. The rectangle encloses glyph advance cells in unrotated PDF points. The origin is at the bottom left of PDF user space. The reader omits rows with missing font metrics, hidden text or incomplete character maps. It cannot read dimensions from drawings or scanned images. The default limits are 128 MiB per file and 2,000 pages. |
| Datasheet viewer | `gui_local_ai_panel.cpp` searches the local index with BM25. Select a board part or schematic symbol to filter by part number. `gui_schematic_editor.cpp` uses the symbol value if the MPN is empty. The desktop BOM audit requires row coordinates. Copilot keeps a separate link for each retrieved row. Each click checks the current index and the file digest. The viewer centres the highlighted rectangle. Apple Clang builds use Core Graphics to draw the verified PDF bytes. Other builds show the positioned PDF text layer without graphics. The folder search does not copy PDFs into the project. An explicit attachment or BOM import can save a local copy. |
| `board_facts` | The read-only `--board-facts` command uses the native reader in `src/kicad_pcb.cpp`. It prints the outline, copper layers, footprints with sorted pad-number and net-name pairs, nets and zones. It groups tracks, arcs and vias by net name and sorts the records before it calculates each digest. It keeps polygon vertices in path order. The command exits before routing or file output. |
| `circuit_json_io` | `include/kr/circuit_json_io.hpp` and `src/circuit_json_io.cpp` convert tscircuit board arrays and KiCad 10 boards offline. See [Circuit JSON](#circuit-json). |
| `kicad_pcb` | Clean-room native KiCad `.kicad_pcb`, `.kicad_pro` and `.kicad_dru` I/O (`include/kr/kicad_pcb.hpp`, `src/kicad_pcb.cpp`; plan item 56): lossless byte-span reader/writer (including KiCad 10 `(zone ...)` formatting with deterministic UUIDv5 via `format_kicad_zone` and `KiCadEditSet::add_zones`), physical stackup extraction, differential-pair intent and rule-floor resolution, read-only routed-pair inspection with reference-copper gap detection and electrical-model readiness checks, and Item 244 `1 nm` clearance-preservation guards (`check_kicad_edit_clearance_preservation`, `enforce_min_clearance_um`, refusing with `output.clearance_broken`). The reader orders inner copper by layer ID and refuses versions after `20260206`. Only placement edits can preserve unknown top-level records. |
| `zone_refill_preview` | `include/kr/zone_refill_preview.hpp` and `src/zone_refill_preview.cpp` mark all copper zones stale after an edit. Only a checked fill can supply electrical connections. The controller runs KiCad 10.0.9 on private copies with `src/gui_runner.cpp`. It compares the saved and new polygons, islands, thermal pad contacts, opens and DRC findings. It checks the final bytes again. A new job or edit cancels the previous job. Apply and Undo each change the full fill state in one step. |
| `zone_polygon_editor` | `include/kr/zone_polygon_editor.hpp` and `src/zone_polygon_editor.cpp` use integer nm for the zone preview. Each click uses the current Shift state. The editor checks the closing edge and cutouts, removes the old fill and reads the saved zone before it returns one undo command. It accepts only straight edges. |
| `kicad11_schema_preserve` | Item 916. `include/kr/kicad11_schema_preserve.hpp` and `src/kicad11_schema_preserve.cpp` check preview data. Use `UnknownBoardToken::Preview` with `read_kicad_pcb` or `visit_kicad_pcb` for versions 20261031 and 20270101. Both readers reject unknown board records in this mode. Decision 42 keeps the default reader and all gates on KiCad 10.0.9. |
| Preview audit | Read `KiCadPcb::preview` for the board audit. Read `KiCadDisplayRecord::preview` for one record in preview mode. The audit gives counts, line numbers, byte ranges, fields, targets and edit limits. It covers board and footprint ellipses, stroke caps, copper thieving, pin maps, footprint scale and geometric constraints. A 3D model scale and a normal KiCad 10 lock do not activate the guard. The stream reader uses a temporary tree for one preview record. The memory counts exclude this tree and the audit. |
| Preview edit limits | `write_with_edits` checks the proposed bytes before file output. It keeps each complete record that contains preview data. It also protects the version, layers, setup, locked objects, scaled footprints and their nets. A malformed field or a lock without a known target blocks edits. An unchanged save retains the original bytes. A route on an independent net can pass. The guard checks references and bytes. It does not solve geometry or check physical clearance. Use KiCad for these checks. Full editing waits for item 162. The tests are in `tests/test_kicad11_compat.cpp` and `tests/test_phase_cx_git_kicad11.cpp`. |
| `kicad_pcb_stream` | The display reader (`include/kr/kicad_pcb_stream.hpp`, `src/kicad_pcb_stream.cpp`) uses one flat array for each direct child of the board. The first pass checks syntax and collects net and layer data. The second pass checks all geometry. If a visitor is present, a final pass gives it each record in file order. Each record owns its data. Pads, tracks, arcs, vias and zones include display geometry. Other records give the type, line and byte range. The reader reports the input size, peak node capacity in nodes and bytes, and the total size of the geometry separately. These counts exclude the reference tables and allocator overhead. The full reader remains the input to the writer. |
| `sync_sch_pcb_workflow` | The desktop workflow (`include/kr/sync_sch_pcb_workflow.hpp`, `src/sync_sch_pcb_workflow.cpp`, item 422) previews item 400 on copies, links pins to pads, checks ERC, PCB rules and both parity reports, and restores all changed files in one Undo. |
| `multi_layout_project` | Item 482. `include/kr/multi_layout_project.hpp` and `src/multi_layout_project.cpp` bind layouts to one explicit root sheet. Each layout has its own board, rules, undo history, outputs and parity result. Tools use private copies. |
| `schematic_arrange` | `include/kr/schematic_arrange.hpp` and `src/schematic_arrange.cpp` preview selected symbol moves and shorter wires, check contacts and instance pin groups, and undo the edit as a unit (item 484). |
| `schematic_editor` | The editor (`include/kr/schematic_editor.hpp`, `src/schematic_editor.cpp`, item 420) uses the sheet writer for each command. One gesture is one Undo step. Only `AddJunction` puts a dot at a crossing. Confirm the list of shared sheet instances before an edit. The editor uses the process runner in the core library to run KiCad ERC on a temporary copy. It selects the main item of each error by sheet UUID path and position. An edit, Undo or Redo clears the results. |
| `select_similar` | The batch editor (`include/kr/select_similar.hpp`, `src/select_similar.cpp`, item 435) filters board objects or sheet symbols, lists exclusions and mixed values and checks the reviewed bytes before one document command. |
| `library_mech_audit` | The headless editor and assembly checks (`include/kr/library_mech_audit.hpp`, `src/library_mech_audit.cpp`, item 443) preview pin and pad edits and save only on request. The checker uses closed convex solids in millimetres, including hidden parts. Unsupported STEP geometry gives an unknown result. |
| `part_library_workflow` | `include/kr/part_library_workflow.hpp` and `src/part_library_workflow.cpp` track requests, checklist evidence, review decisions and the released catalog (item 698). `tests/test_part_library_workflow.cpp` checks revision binding and audit replay. |
| `idx_exchange` | Offline mechanical review (`include/kr/idx_exchange.hpp`, `src/idx_exchange.cpp`, `src/idx_review.cpp`, item 613). The [IDX profile](IDX.md) defines the XML and JSON records. The reviewer checks each proposal against a common revision and the current board. Only explicit decisions can produce a new copy. |
| `package_codesign` | Item 669. `include/kr/package_codesign.hpp` and `src/package_codesign.cpp` compare a placed die, interposer and board pin table with independent ordered paths. The offline screen checks swept bond loops, bumps, RDL and bundle lengths. It joins analytical ABCD sections and coupled Touchstone blocks and samples the die supply impedance. Fixtures are in `tests/test_package_codesign.cpp`. |
| `adaptive_rdl_lithography` | Item 1035. `include/kr/adaptive_rdl_lithography.hpp` and `src/adaptive_rdl_lithography.cpp` use panel fiducials and post-mold die marks to correct one redistribution layer. The compiler compares nominal, panel and die alignment. It checks capture, clearance and continuity after raster import for all permitted pad positions. Only escape windows can change. External lands stay fixed. The result gives replacement rows or one reason for refusal. The compiler cannot enable exposure. `tests/test_adaptive_rdl_lithography.cpp` uses synthetic measurements and continuity coupons. |
| `mcad_interactive_bridge` | Item 693. [Live assembly review](#live-assembly-review-item-693) over private pipes, with IDX fallback. See `include/kr/mcad_interactive_bridge.hpp`, `src/mcad_interactive_bridge.cpp` and `tests/test_mcad_interactive_bridge.cpp`. |
| `multiboard` | The [stack check](MULTIBOARD.md) (item 614, `include/kr/multiboard.hpp`, `src/multiboard.cpp`, `src/multiboard_main.cpp`) propagates rigid connector frames, checks each mate and measures signed clearances with the enclosure checker. `tools/multiboard_check.py` resolves the fitted solids and pad nets for each board revision. It sends the resulting connections to the cable check for power and signal limits. |
| `multiboard_system_matcher` | Item 900. [Logical multi-board systems](#logical-multi-board-systems-item-900) use `include/kr/multiboard_system_matcher.hpp` and `src/multiboard_system_matcher.cpp`. See `tests/test_multiboard_system_matcher.cpp` and `tests/test_phase_cw_p1_pdn_swizzle_multiboard.cpp`. |
| `multiboard_eco_prop` | Item 689 (`include/kr/multiboard_eco_prop.hpp`, `src/multiboard_eco_prop.cpp`, `tests/test_multiboard_eco_prop.cpp`) traces reviewed pin edits through board-local nets and mated contact rows. It checks keying, continuity, drivers, limits and adjacent differential pairs across the whole assembly before exposing reversible per-instance patches. Apply and undo compare the entire live system with the expected revision and swap in the staged system only after the last cancellation check. The result SHA-256 identifies the projected in-memory revision from its parent digest and ordered edits. Saving child design files and hashing their bytes belongs to the caller. |
| `assembly_view_3d` | Item 728. `include/kr/assembly_view_3d.hpp` and `src/assembly_view_3d.cpp` provide the headless `AssemblyView3dController`. It takes resolved rigid mate frames and closed convex pieces per instance (one piece per wall around a port). The mechanical checker computes signed interference witnesses in the assembled frame at construction. Spread translates motion groups for display and picking. The section plane clips selected groups in display space. Picking uses the same triangles and caps as the depth-writing and transparent passes. Draw witness markers last with depth testing and clipping disabled. Named JSON views bind the revision and full instance paths. OBJ and SVG are display snapshots. See `tests/test_assembly_view_3d.cpp`. |
| `plug_cable_transit` | The assembly audit (`include/kr/plug_cable_transit.hpp`, `src/plug_cable_transit.cpp`, item 456) checks hole and boss axes, plug travel, cable clearance and bend radii. It gives a section at first contact or at the tightest bend. |
| `schematic_writer` | Deterministic KiCad 10 `.kicad_sch` writer, lossless byte-span editor, hierarchical netlist extractor, and forward/backward `.kicad_pcb` synchronizer (`include/kr/schematic_writer.hpp`, `src/schematic_writer.cpp`; plan item 400): creates root and child sheets with built-in or custom library symbols, wires, junctions, buses, bus entries, no-connect flags, power symbols, net/global/hierarchical labels, and sheet pins using deterministic RFC-4122 UUIDv5 values; applies repeatable byte-span edits that keep untouched UUIDs, coordinates and formatting unchanged; and synchronizes netlists, footprint references, values, metadata, pad nets and renamed-net copper without moving existing placement or copper. Item 1044 uses the same catalog and writer for the editor and `HyperRoute.kicad_sym`. The CLI and GUI generate this file offline. They publish the sheets, project table and any new project file together. |
| `schematic_harnesses` | Item 657. [Sheet interface contracts](#sheet-interface-contracts-item-657) in `include/kr/schematic_harnesses.hpp` and `src/schematic_harnesses.cpp` expand named bundles, check edits and project the assembly report onto a sheet. See `tests/test_schematic_harnesses.cpp`. |
| `external_schematic_import.hpp`, `external_schematic_import.cpp` | Item 659. Offline, in-memory import of flat XML, JSON Lines, pipe records and EDIF 2.0.0. See [External schematic import](#external-schematic-import) for the supported records and the connectivity check. |
| `rule_query` | Read-only constraint queries and local constraint set inheritance (`src/rule_query.cpp`). The compiled engine supplies the decision and the candidate trace. The audit and the review record retain the original verdict for both active and stale waivers. The two local files use the strict reader in `src/rule_json.hpp` (item 598). |
| `mcu_cosim_bridge` | Offline firmware budgets, fitted pin and mode traces and virtual-time latch checks (`src/mcu_cosim_bridge.cpp`, `include/kr/mcu_cosim_bridge.hpp`, item 732). Imports never run firmware. An explicit callback or a trusted local adapter exchanges register snapshots. Windows uses a capability-free AppContainer. Linux and macOS use a separate process group, a minimal environment and bounded pipes. The POSIX adapter retains the caller’s privileges and must exit cleanly after the last step. Missing models remain unassessed. |
| `dru_rules` | Unified pre-compiled KiCad `.kicad_dru` custom rule precedence, rule-area/keepout spatial resolver, separate same-net and different-net `hole_to_hole` floors, native `hole_clearance`/netless-pad/mounting-hole clearance, exact-shape solder-mask opening clearance, per-layer routing costs, per-net allowed-layer restrictions, symmetric pairwise `--keep-away`, `--no-neckdown-classes`, `sense:REF.PAD` Kelvin star-point policy, and disclosed fab-tier escalation ladder (`include/kr/dru_rules.hpp`, `src/dru_rules.cpp`; plan item 67). Item 290 adds an opt-in pair clearance table for [the rule cost screen](../bench/sweeps/2026-12-28_item290-dru-edge-cost/README.md). Each cell names the first static rule for two complete class memberships and one layer. Earlier dynamic rules still run. Single-net queries and explicit layer masks use the original scan. |
| `hole_spacing_scope` | Search and final verification use the same drill span, net relation and copper outlines to select the hole distance. A board rule sets a minimum for all positions. An area rule applies only where the copper overlaps the area. Edge contact alone does not count. See `include/kr/hole_spacing_scope.hpp` and `src/hole_spacing_scope.cpp` (item 391). |
| `rule_area_editor` | Draw and edit local rule areas (`include/kr/rule_area_editor.hpp`, `src/rule_area_editor.cpp`, item 426). The inspector uses the compiled rules for the proposed board. Each limit has a separate rule. The largest minimum wins. Priority and name break ties. The boundary is part of the area. A placement area selects a footprint group and has no copper limits. The editor checks the board and rule file together before it publishes them with the file transaction in `gui_document`. |
| `operating_power` | `include/kr/operating_power.hpp` and `src/operating_power.cpp` read all footprint loss fields before placement builds its map. They select one operating load per reference. A specified zero stops the search. DNP removes device heat and keeps the copper. The current report keeps estimates separate from the selected load. The placement loop supplies the same watts to region inference, placement and the final solve. |
| `placement_io` | Clean-room placement board I/O, part classification and lossless `.kicad_pcb` pose/side write-back (`include/kr/placement_io.hpp`, `src/placement_io.cpp`; plan item 42, decision 35; item 348): extracts `Edge.Cuts` outlines and interior cut-outs, footprint pads, front/back courtyards (`F.CrtYd`/`B.CrtYd`), text fields, sheet hierarchy, `(group ...)` memberships, component classes, granular rule-area keepouts, active KiCad 10 placement rule areas (`sheet` with child sheets, `component_class`, `group`, separate from footprint-forbid keepouts), and per-layer copper thickness; classifies parts (`on_board`, `off_board`, `locked_on_board`, `locked_off_board`) with no-outline refusal under `missing`/`all`; validates outline containment, footprint-forbid keepouts and same-side courtyard overlaps; and applies atomic byte-span pose/rotation/side edits preserving all unrelated bytes verbatim. |
| `power_planes` | Deterministic automatic and explicit power-plane planner and post-route island verifier (`include/kr/power_planes.hpp`, `src/power_planes.cpp`; plan items 17, 65, 68): canonical GND/power rail detection, whole-board planes, clearance-separated multi-net rectilinear Voronoi split planes with hole-slit opening, local pours, guarded 2-layer `B.Cu` `GND` auto-pours, soft inner split-plane transit, thermal-spoke reservation and starved-thermal solid-connect upgrades, post-route pour-island flood-fill and clearance-verified bridge stitching, hierarchical 3-level leader/follower `--plane-share` via sharing, per-layer stackup copper-weight reporting, and native KiCad `(zone ...)` conversion. |
| `bga_power_reserve` | With `RouterOptions::bga_power_reserve`, the router reserves a legal via and stub for each eligible fine-pitch BGA pad before signal escapes. It keeps only the copper that a route uses (item 230). |
| `zone_refiller` | `include/kr/zone_refiller.hpp` and `src/zone_refiller.cpp` supply the optional trial refill (item 848). The sweep uses integer nanometres. It clips copper to the board and removes narrow necks. It then checks thermal spokes and removes islands. Use `bridge_islands` for route trials. Use `repair_tracks` with fixed copper in the base board. Use `placement_trial` with the current pad positions. Use `--protect-thermal-spokes` to reserve lanes before routing. The trial uses polygons for curves and a convex hull for custom pads. It rounds spoke angles to the nearest 45 degrees. It does not evaluate custom rule files. Run KiCad DRC with a refill for final acceptance. Set `KR_ZONE_KICAD_DEMOS` to the KiCad 10.0.9 demo directory for the Catch2 `[zone_refiller_live]` test. |
| `drc_defect_check` | `include/kr/drc_defect_check.hpp` and `src/drc_defect_check.cpp` supply the native physical DRC check for seeded defect parity (item 849). Run `kr_local_board_check --physical-drc` on one board copy. The check refills zones with `kr::zone::refill_zones` and runs `kr::complete_clearance`. It checks refilled-zone clearances with `DruRuleEngine`. It runs `kr::verify_routes` when the board has no arcs and has a closed outline. It then checks physical copper connectivity and runs `kr::audit_board_hygiene` with board solder-mask rules. `tools/drc_defect_parity.py` injects one physical defect or paired legal control per disposable copy. It verifies readback and seed replay against `kicad-cli pcb drc --refill-zones` (`10.0.9`). Operating limits: the check covers clearances, shorts, crossing tracks, opens, padless islands, dangling tracks, dangling vias, and solder-mask bridges. Run live KiCad DRC for custom `.kicad_dru` zone-fill clearances and non-copper fabrication rules. `.github/workflows/kicad-drift.yml` runs weekly as an advisory job and calls `tools/drc_defect_parity.py --drift` against `kicad/kicad:nightly`. |
| `pour_island_bridge` | `include/kr/pour_island_bridge.hpp` and `src/pour_island_bridge.cpp` map pads to refilled copper islands on selected nets. The opt-in planner checks track width, via capacity, clearance and pad connectivity after each trial refill (item 237). |
| `return_via_repair` | `include/kr/return_via_repair.hpp` and `src/return_via_repair.cpp` supply optional search costs and a repair pass for one signal net (item 367). Set `ReturnViaOptions::enabled` and select the adjacent reference layer and net for each signal layer. The pass checks plane outlines and windows, tries the nearest via sites first and tests offsets on both sides of a gap. It keeps fixed tracks. Each remaining finding gives the position, layers and cause. Run the native audit after the zone fill to check the actual copper. The default router does not call this pass. |
| `dc_drop_bottleneck` | `include/kr/dc_drop_bottleneck.hpp` and `src/dc_drop_bottleneck.cpp` solve a supply network for both board views, rank load losses, locate series bottlenecks and preview a width change with one step to undo it (item 477). |
| `object_electrical_class` | `include/kr/object_electrical_class.hpp` and `src/object_electrical_class.cpp` save local pin and trace tags, check their identity and safety limits, size power branches and dispatch signal rules by object (item 429). |
| `layer_impedance_preview` | `include/kr/layer_impedance_preview.hpp` and `src/layer_impedance_preview.cpp` check the impedance of rounded trace widths and existing copper against the stackup, reference fill and safety limits. One edit applies or restores the selected net and layer rules (item 475). |
| `power_stage_pours` | Terminal-aware power-stage polygon bridges, priority-nested multilayer zone families, and post-refill neck verification (`include/kr/power_stage_pours.hpp`, `src/power_stage_pours.cpp`; plan item 192): infers or reads declarative `zone_families` (`SW` priority 4, `VIN` and `VOUT` priority 3, multilayer `GND` priority 0), binds each bridge to required terminal pads with `connect_pads` mode (`yes`, `thermal`, or `thru_hole_only`) and load-via limits (`max_load_vias`), places IPC-2152 multi-via parallel output transfer clusters at the inductor pad and multilayer `GND` tie vias, measures exact surviving copper neck width between terminals after refill, and rolls back to the pre-pour board on failure. |
| `pin_audit` | `src/pin_audit.hpp` and `src/pin_audit.cpp` resolve plan constraints to net-local pad indices. In `src/router_search.cpp`, each chain load targets the preceding pad. A star targets its hub. A tee targets the inside of the trunk. After rollback, the runner checks the final track and via graph. It measures each unique path using track widths, adjacent dielectric plies and copper-centre via spans. The runner takes the native stackup or the original router options. It uses the microstrip formula in `src/length_match.cpp` and the TEM stripline estimate, or reports one warning and uses the old FR4 rates and equal spacing. Both plan formats share the constraint reader and writer. A loop or missing path prevents a clean verdict. |
| `antenna_intent` | `include/kr/antenna_intent.hpp` and `src/antenna_intent.cpp` define installed radiator requirements and an append-only evidence ledger (item 706). See [Installed antennas](#installed-antennas). |
| `antenna_feed_audit` | `include/kr/antenna_feed_audit.hpp` and `src/antenna_feed_audit.cpp` check the layout and feed of an antenna (item 537). Call `audit_antenna_feed` with a local rule, a board edge, named ground nets and the pads in feed order. The rule uses the antenna pad as its origin. On the back, reflect X and reverse the layer order before rotation. Compare filled ground, forbidden copper and the mounting offset. Check straight outer traces above a continuous return with the board impedance model and an independent two-dimensional electrostatic calculation. The report gives both mesh results and their difference in ohms. It does not give antenna gain. |
| `antenna_tee_audit` | `include/kr/antenna_tee_audit.hpp` and `src/antenna_tee_audit.cpp` check one declared RF net at a time (item 803). The audit splits track centre lines at intersections and vias. It follows the branch from the external pad to the first junction. It adds the pad correction to the branch length for the open stub. Supply the two load impedances at the junction. The switch check uses the pin numbers from the connector drawing. The jumper check uses the loss for each track width and the specified stackup. It rejects cable data outside the specified band. |
| `antenna_placement` | `include/kr/antenna_placement.hpp` and `src/antenna_placement.cpp` check part-specific antenna sites, copper and mechanical clearances at 1 nm resolution (item 707). `AntennaPlacementChecker` enumerates supplied origins on both faces at quarter turns. Its report lists violations and KiCad rule areas. `reserve` inserts the areas on a copy and checks the fills, DRC and opens before returning it. See [Antenna placement](#antenna-placement). |
| `discrete_antenna_assembly` | `include/kr/discrete_antenna_assembly.hpp` and `src/discrete_antenna_assembly.cpp` resolve installed chip, stamped, adhesive flex, molded, whip and helical antennas (item 708). `DiscreteAntennaAssembler` checks the drawing and returns named 3D envelopes, a board cutout and host-specific evidence in version 1 JSON. |
| `stackup_dispersion` | Item 650. Edit the regional stack and laminate library in `include/kr/stackup_dispersion.hpp`. The solver and manifest readers in `src/stackup_dispersion.cpp` return impedance, delay, conductor and dielectric loss, and process corners. See [Broadband stackup estimates](#broadband-stackup-estimates) and `tests/test_stackup_dispersion.cpp`. |
| `stackup_profile_binder` | Item 741. `include/kr/stackup_profile_binder.hpp` defines the route and delay records. `src/stackup_profile_binder.cpp` checks [profile limits](#routing-with-a-stackup-profile-item-741) and measures the copper after reload. `tests/test_phase_cf_chains_delay_stackup.cpp` covers both signal geometries. |
| `pex_extract` | Deterministic post-layout parasitic extractor (`include/kr/pex_extract.hpp`, `src/pex_extract.cpp`; plan item 403). Reads routed tracks, arcs, vias, pads, filled pours and stackup materials from `.kicad_pcb`, partitions long conductors into frequency-bounded elements (`<= lambda / 20` at `f_max`), solves multi-conductor microstrip and stripline `C` and `L` with a 2D quasi-TEM electrostatic Method of Moments solver, solves plated via antipad `C` with a direct 2D axisymmetric `(r, z)` Laplace finite-volume solver and finite-length Grover barrel `L`, applies DC and skin-effect resistance, supports optional passive RC reduction (item 638), and emits deterministic SPICE `.subckt` files (`RefDes.Pin` ports) and `schema_version = 1` JSON manifests. |
| `spice_gpu` | Experimental Class D PEX transient analysis (item 405). `include/kr/spice_gpu.hpp` and `src/spice_gpu.cpp` prepare the sparse matrix and check each probe against CPU replay. `src/spice_gpu_internal.hpp` defines the solver interface. The optional backends in `experiments/native_gpu/` use `spice.cmake`, `spice_vulkan.cpp`, `spice.comp` and `spice_cudss.cpp`. |
| `receiver_noise_inspect` | `include/kr/receiver_noise_inspect.hpp` and `src/receiver_noise_inspect.cpp` account for the copper on two traces, check the reference plane and use PEX and SPICE to calculate the noise at the quiet input (item 476). |
| `schematic_sweeps` | Schematic probe and parameter sweeps (`include/kr/schematic_sweeps.hpp`, `src/schematic_sweeps.cpp`, item 478). The JSON sidecar stores the tabs, pin or net selectors, cursors and SI trial values. SHA-256 covers the root name, all sheet names and bytes, and the SPICE model bytes. Each trial changes one component in a private copy. The runner measures full samples and uses the SPICE peak filter for the SVG overlay. A failed trial has no traces. If the inputs change, the runner and the exporters reject the old data. |
| `external_spice_adapter` | Optional serial Xyce reference (item 637, `include/kr/external_spice_adapter.hpp`, `src/external_spice_adapter.cpp`). The compiler shares numeric device cards with the ngspice writer. The adapter adds one analysis and a fixed print list. It runs each external process in a private directory without network access. It checks the table against the requested probes, sweep and solution summary before measurement. The report compares full samples with native and, when available, ngspice. Transients use item 635 before plot reduction. |
| `spice_sim` | SPICE simulation (`include/kr/spice_sim.hpp`, `src/spice_sim.cpp`, items 404 and 479). The solver joins schematic pins to PEX ports. It uses modified nodal analysis, backward Euler and an adjoint solve for noise. The engines supply linear probe metrics and offline reports. For S parameters, poles and zeros or distortion, the adapter first checks the requested analysis with a separate ngspice deck. It generates node and model names, checks plot names and sample counts, and keeps complex roots and harmonics. |
| `support_circuit_audit` | `include/kr/support_circuit_audit.hpp` and `src/support_circuit_audit.cpp` check I2C pull-ups, I3C drive conflicts and legacy clock filters. They also check the optocoupler current margin after LED aging and the 10% to 90% rise time. |
| `mixed_signal_cosim` | [Mixed-signal transients](#mixed-signal-transients-item-665) couple four-state logic to the analog solver (`include/kr/mixed_signal_cosim.hpp`, `src/mixed_signal_cosim.cpp`, `tests/test_mixed_signal_cosim.cpp`). |
| `spice_regime_bench` | [Offline solver verification](#offline-solver-verification) (item 640). The standalone tool in `src/spice_regime_main.cpp` links the `kr_spice_regimes` library (`include/kr/spice_regime_bench.hpp`, `src/spice_regime_bench.cpp`, `src/spice_regime_checks.hpp`). The synthetic circuits live in `tests/spice_regime_fixtures.hpp`. |
| `sparse_lu` | Portable CPU solver for linear SPICE circuits (item 572, `src/sparse_lu.hpp`, `src/sparse_lu.cpp`). Above 1,024 unknowns, the native solver uses compressed sparse columns and real or complex FP64 factors. Each circuit keeps its column order until the pattern changes and its factors until a coefficient changes. The solver checks each solution against the original equations and uses the ordinary transpose for noise. The limits are 250,000 rows with ground, 4 million distinct stamp positions and 4 million additional factor entries. The reports give peak nonzero and fill counts and totals for analyses, factorizations, solves and retries. |
| `sparse_sweep_diag` | Offline sparse circuit diagnostics (item 590, `include/kr/sparse_sweep_diag.hpp`, `src/sparse_sweep_diag.cpp`, `tests/test_sparse_sweep_diag.cpp`). See [Sparse circuit sweeps](#sparse-circuit-sweeps). |
| `sparse_solver_dispatch` | Offline sparse LU selection (item 636, `src/sparse_solver_dispatch.hpp`, `src/sparse_solver_dispatch.cpp`). The [complete job comparison](#sparse-job-comparison) checks the dimension, requested reuse and estimated fill before a trial. |
| `sparse_lu_accelerate` | Optional comparison for item 573 (`src/sparse_lu_accelerate.hpp`, `src/sparse_lu_accelerate.cpp`). `KR_SPICE_ACCELERATE` defaults to `OFF`. The trial requires the macOS 15.5 SDK and runtime for LU with threshold partial pivots. It accepts the library order, AMD or METIS. MT-METIS and both Hungarian options require 26.0. The combined Hungarian option repeats symbolic analysis for each change of coefficients. The report gives phase times and peak minimum factor and workspace sizes in bytes. The fill count is unavailable. The comparison checks each column against the original equations and discards all trial data on failure. It always returns the portable solution. The normal simulator uses only the portable solver for sparse circuits. The [Apple comparison tests](../bench/sweeps/2026-12-29_item573-apple-accelerate/README.md) run the same sample loop with independent transient histories and check the probe assertions. No timing enters a simulator report or selects a solver. |
| `ibis` | Local IBIS models (`src/ibis.hpp`, `src/ibis.cpp`, item 480). The reader checks each pin and corner. The native transient solver adds the package and die capacitance at each selected PEX port. It solves the piecewise linear I/V equations at each step and checks the residual with the actual currents. |
| `hs_reach_repeater_audit` | Item 801. The functions in `include/kr/hs_reach_repeater_audit.hpp` and `src/hs_reach_repeater_audit.cpp` measure one xSignal from the source to the port. See `tests/test_hs_reach_repeater_audit.cpp`. |
| `serdes_com` | [Offline SerDes channel simulation](#offline-serdes-channel-simulation-item-651) (`include/kr/serdes_com.hpp`, `src/serdes_com.cpp`, `tests/test_serdes_com.cpp`). Touchstone channel qualification, AMI reference equalizers, statistical and PRBS eyes, and Annex 93A channel operating margin. |
| `routing_plan` | Declarative versioned JSON routing plan schema and headless multi-stage pipeline orchestrator (`include/kr/routing_plan.hpp`, `src/routing_plan.cpp`; plan item 72): strict RFC 8259 JSON parser with unknown-key rejection, canonical deterministic serializer, step-level improvement gate with automatic pre-stage `RouteResult` rollback, single consolidated verdict/JSON report, and built-in/injectable stage adapters. |
| `bus_guidance` | Deterministic endpoint-clustered bus corridors, user-layer guide polylines, and allow-listed Hungarian pin/target swapping (`include/kr/bus_guidance.hpp`, `src/bus_guidance.cpp`; plan item 70 PR 1): co-located signal-bus clustering with middle-out routing order, parallel offset corridor lanes, neighbour-attraction cost scoring, pre-route stub layer-swap crossing elimination, KiCad `User.*` (`gr_line`/`gr_poly`/`gr_arc`/`gr_text`) guide parsing with soft/hard corridor scoring, exact integer Kuhn–Munkres pin/channel/diff-pair-polarity swapping with strict allow-list enforcement, deterministic `schema_version: 1` ECO JSON reporting, and lossless `.kicad_pcb` pad-net byte-span rewriting. Plan item 131 adds `BusLaneOrder` and `compute_bus_lane_order()` for opt-in `--bus-lane-orders` candidate evaluation in `router.cpp` and `router_negotiate.cpp`. |
| `bus_router` | High-level bus corridor, `User.*` guide polyline, BGA/QFN escape parity, and allow-listed pre-route pin-swap + ECO routing orchestrator (`include/kr/bus_router.hpp`, `src/bus_router.cpp`; plan item 70 PR 2): wires endpoint-clustered bus corridors, middle-out pass-1 scheduling, neighbour attraction, and Soft/Hard `User.*` guide waypoints into `GlobalRouter` and `GridRouter::negotiate()`, adds opt-in QFN under-pad/paired-channel escapes (`plan_qfn_underpad_escapes`) and BGA multi-ring ordering (`compute_bga_multi_ring_order`), atomically syncs allow-listed pin swaps onto both `Board` and `.kicad_pcb`, exports lossless routed `.kicad_pcb` copper, and reports guide adherence, bus crossing, and baseline via-savings telemetry. |
| `pin_assignment` | `include/kr/pin_assignment.hpp` and `src/pin_assignment.cpp` share a verified route trial with the exhaustive study in `tools/pin_permutation.hpp`. The opt-in `--swap-bus-pins` search (item 258) starts from an integer Hungarian matching and tries two-pin exchanges in contract order. The copper check in `cross_format.cpp` labels pad components so a gain cannot hide a lost connection on a partial net. |
| `fpga_pin_exchange` | `include/kr/fpga_pin_exchange.hpp` and `src/fpga_pin_exchange.cpp` check bank rules, match programmable I/O pins and exchange reversible assignments between constraints, schematic and PCB maps (item 684). `tests/test_fpga_pin_exchange.cpp` covers the exchange and refusal cases. |
| `swap_contract` | `include/kr/swap_contract.hpp` and `src/swap_contract.cpp` read the contract of permitted pin, channel and pair swaps and verify a permutation (items 256 and 259). The verifier checks that each pad gives and receives one net, that each move stays in one group, that shared pins (`shared_pins`) stay fixed (`swap.shared_pin_moved`), and that each channel or pair moves as one equal unit (`swap.channel_split`, `swap.channel_unequal`) and keeps its roles. `optimize_channel_swaps()` selects minimum-length swaps among equal unrouted channels, and `apply_verified_swap_to_pcb()` writes lossless `.kicad_pcb` pad-net edits checked by `verify_board_against_input()`. The record contains the moves, the inverse and the net changes in the form that `parse_eco_swap_json()` reads. `--swap-channels` runs this flow on a native board without changing default routing. `tools/pin_permutation.cpp` (item 257) measures whether permitted pin permutations close open connections under a fixed expansion cap without changing default routes. |
| `swap_change_record` | `include/kr/swap_change_record.hpp` and `src/swap_change_record.cpp` write each accepted swap as a KiCad 10.0.9 forward and inverse change record, format and parse Specctra `(was_is (pins ...))` blocks, apply or revert pad net changes losslessly on `.kicad_pcb` files, and compare a KiCad schematic netlist (`.net`) against a board to report each pin or net difference (item 260). |
| `swap_schematic_apply` | `include/kr/swap_schematic_apply.hpp` and `src/swap_schematic_apply.cpp` verify item 260 records against the contract and source files, edit individual schematic labels, check parity and the exact inverse, and publish the checked project in one directory rename (item 501). |
| `multi_unit_reannotate` | Item 649. `include/kr/multi_unit_reannotate.hpp` and `src/multi_unit_reannotate.cpp` bind physical footprint UUIDs to ordered sheet-instance paths. The editor previews pin-to-pad moves and geographical reference maps, verifies the staged PCB, sheets and variant BOMs, then applies or undoes the whole in-memory revision. `tests/test_multi_unit_reannotate.cpp` exercises multi-sheet packages and checks live electrical and board parity. |
| `diff_pair_router` | Native KiCad coupled differential-pair and paired-via router (`include/kr/diff_pair_router.hpp`, `src/diff_pair_router.cpp`; plan items 57, 368): deterministic `Joint` coupled-ribbon state-space A* (45° mitred bends and symmetric paired vias) and `LeadAndFollow` pitch-band routing, hard rule-floor and impossible-gap refusal, opt-in trunk width, breakout distance, narrow-leg layer and narrow-share enforcement, atomic pair rip-up and rollback, and final-copper coupling, skew and width-layer metrics. If the coarse grid of a large board gives no path, `search_board_then_windows` searches in three windows around the pads, each with the cell limit of the board (item 386). |
| `diff_pair_concentric` | `round_diff_pair_bends()` in `include/kr/diff_pair_concentric.hpp` and `src/diff_pair_concentric.cpp` (item 570) is an optional final step on the edits from `route_diff_pairs()`. It fits one centerline arc and offsets the radii by half the pitch. It checks the native 1 nm coordinates, tangents, gap, KiCad radius limit, contacts, clearance, signed skew and both uncoupled length limits. It keeps both original legs if a check fails. The general fillet pass stays separate. |
| Pair recognition (item 447) | `--list-diff-pairs` uses the native property reader and the name matcher independently. `tools/check_diff_pairs.py` compares their results with KiCad 10.0.9 on temporary boards. The tool checks the scope of each custom gap rule separately. |
| `diff_pair_inspector` | Read-only differential-pair delay, signed-skew, impedance, reference-copper, return-via and trunk/breakout inspector (`include/kr/diff_pair_inspector.hpp`, `src/diff_pair_inspector.cpp`; plan items 58, 368): monotone wavefront skew tracking with opposing-bend cancellation, analytical Hammerstad-Jensen microstrip and Cohn stripline models, estimated vs calibrated delay distinction, per-width and per-layer length reporting, trunk/breakout/narrow-leg checks, independent per-check verdicts, and versioned JSON output (`--inspect-diff-pair`). |
| `diff_channel_audit` | `include/kr/diff_channel_audit.hpp` and `src/diff_channel_audit.cpp` check each differential channel (item 189). The audit follows the P and N pins through series components and each mux state. It checks skew, via balance, polarity, ESD stubs, launch width and reference planes. Both `--inspect-channel` and the board audit use this code. |
| `fiber_weave` | Item 660. `include/kr/fiber_weave.hpp` and `src/fiber_weave.cpp` estimate pair delay over a periodic ply and preview clearance-checked zig-zags. See [the model limits](#fiber-weave-estimates) and `tests/test_fiber_weave.cpp`. |
| `reliability_preflight_audit` | `include/kr/reliability_preflight_audit.hpp` and `src/reliability_preflight_audit.cpp` (item 730) check crystal startup and drive, solve supply and return currents through mated contacts, sweep hot-plug transients with local ngspice and match local silicon errata to declared facts. Schema 1 JSON and standalone HTML retain the measurements and reasons for unassessed checks. |
| `surface_flux_leakage_2d` | `include/kr/surface_flux_leakage_2d.hpp` and `src/surface_flux_leakage_2d.cpp` check one face of a local board region (item 796). The caller supplies the net order, DC circuit, guard voltages and film sheet resistance. Humidity only identifies the scenario. The solver uses the exposed pad shapes and the board outline with its slots. No current crosses the region boundary. The solver halves the mesh pitch and rejects a change above 2% for each conductance above the noise floor. Preflight flags nodes at or above 250 kOhm and watch crystal nets. The report gives DC leakage and voltage error. Use the separate crystal audit to check startup. |
| `guard_tia_seebeck_audit` | Item 1037. `include/kr/guard_tia_seebeck_audit.hpp` and `src/guard_tia_seebeck_audit.cpp` check a rectangular guard on each face. The caller supplies the final artwork, net assignments, inner copper voids and drive qualification. The audit compares item 796 film currents on the input face. It adds the same absolute bulk current to each budget. It checks the loaded TIA loop with native SPICE and an independent transfer function. It subtracts the signed thermal EMF of the negative leg from the positive leg. Missing evidence prevents approval. See the [coupon and model limits](AUDIT_COVERAGE.md#guarded-input-coupon). |
| `protection_audit` | `include/kr/protection_audit.hpp`, `src/protection_audit.cpp` and `src/copper_graph.hpp` check for paths around a series protection switch (item 203). The module builds one contact graph from the pads, tracks, arcs, vias, zone fills and copper graphics of a native board. It adds the part paths from the `protection_checks` plan array. Each contact is certain or possible, so missing data gives `unassessed`. The board audit writes the results to the JSON and HTML reports. |
| `rigid_flex_audit` | `include/kr/rigid_flex_audit.hpp` and `src/rigid_flex_audit.cpp` read versions 1 and 2 of the rigid-flex sidecar and check stackup layers, bend copper, transition anchors, stiffener margins and coverlay openings (item 514). |
| `rigid_flex_folds` | `include/kr/rigid_flex_folds.hpp` and `src/rigid_flex_folds.cpp` check ordered folds (item 612). They share the closed convex solid checks in `src/mech_geometry.hpp` and `src/library_mech_audit.cpp` with the static STEP audit. |
| `rigid_flex_fold` | `include/kr/rigid_flex_fold.hpp` and `src/rigid_flex_fold.cpp` implement the headless bend editor, folded mesh preview and design checks (item 673). `tests/test_rigid_flex_fold.cpp` compares poses with the ordered audit. |
| `ground_join_audit` | `include/kr/ground_join_audit.hpp` and `src/ground_join_audit.cpp` check where separate ground nets join (item 344). The module reuses the physical copper contact graph and path search in `src/copper_graph.hpp` from item 203. It detects net ties, fitted low-impedance parts below the stated limit, mounting holes that connect a shield, and direct copper shorts across the base assembly and each board variant. With a `ground_joins` plan entry, it reports missing joins (`ground_join.missing`), extra or unpermitted joins (`ground_join.extra`) and unassessed cases (`ground_join.unassessed`). Without a plan entry, it lists the joins and gives no verdict. For each signal between two ground nets, it reports the distance to the nearest join. |
| `diff_pair_tuner` | Deterministic local differential-pair skew tuner (`include/kr/diff_pair_tuner.hpp`, `src/diff_pair_tuner.cpp`; plan item 60): leaves in-budget pairs untouched, evaluates local sparse excursions, broad trombones, and dense/remote controls against exact copper clearance, area, impedance, uncertainty, and Step D4-calibrated EM-effective skew and mode-conversion heuristics outside A*, and preserves tuned spans through native cleanup via `(locked yes)` and board metadata. |
| `current_sizing` | Per-layer copper-weight and IPC-2152 steady-state ampacity estimator (`include/kr/current_sizing.hpp`, `src/current_sizing.cpp`; plan item 17 / Step W2): resolves layer copper thickness from `KiCadStackup` with explicit fallback flagging, evaluates the conservative IPC-2152 Universal Chart model and the item 17 empirical fit with resistive loss (`I²ρ/(w·t)`) and SES tick-ceiling width floors, and estimates via-barrel, thermal-spoke, pour-neck ampacity and plane-vs-trace preference. |
| `dc_cases` | `src/dc_cases.hpp` and `src/dc_cases.cpp` read named loads with the strict JSON parser. Each case uses a copy of the input board. The solver checks the terminal components and retains the lateral current and copper area per cell. The report uses these cells for threshold totals and the outer-layer SVG maps. Item 188 extends the schema with source voltages, optional return nets, configurable via walls, per-pin `v_min` checks, and sense-branch inputs. Item 204 adds `pin_voltage_states` for input pin voltage checks. Item 324 accepts multi-pad terminals that share a reference, pin number and net, and reports `pad_count`, per-pad currents and the ideal-link assumption in JSON and HTML. | Item 462 selects the largest load in each exclusive group before the solve. The optional `current_limits` check adds the sink currents and uses the `part_data` qualification for a guaranteed minimum. It checks the temperature and duration, then subtracts demand from each applicable limit in integer nanoamperes. It has no input from route sizing.
| `dc_cases` | `src/dc_cases.hpp` and `src/dc_cases.cpp` read named loads with the strict JSON parser. Each case uses a copy of the input board. Before the solver starts, `zone_fill_check` verifies the saved zone fills of the case net and any return net, refuses old fills, and records missing-fill warnings in the report and in "no copper path" failures (plan item 325). The solver checks the terminal components and retains the lateral current and copper area per cell. The report uses these cells for threshold totals and the outer-layer SVG maps. Item 188 extends the schema with source voltages, optional return nets, configurable via walls, per-pin `v_min` checks, and sense-branch inputs. Item 204 adds `pin_voltage_states` for input pin voltage checks. |
| `via_current` | `include/kr/via_current.hpp` and `src/via_current.cpp` compare the solved current in each via barrel with an IPC-2152 limit (plan item 306). The limit uses the drill size, the plating thickness, the barrel length and the permitted temperature rise. `vmin_signoff` uses the same barrel length and limit for its via clusters. `dc_cases` writes the rows and marks the vias on the current maps. `audit_report` writes them for each `V_min` case, including the return net. A via without a known limit is `unassessed`, and the net does not pass. |
| `vmin_signoff` | Per-pin loaded power-rail `V_min` sign-off and sense-branch separation (`include/kr/vmin_signoff.hpp`, `src/vmin_signoff.cpp`; plan item 188): computes worst-case supplied voltage `V_pin = V_source_min - dV_supply - dV_return` across filled pours, routed tracks, and plated via barrels, detects thin series necks bridging split pours, separates zero- or microamp-load sense branches from power tracks and parallel stitching-via clusters, checks Kelvin-sense leg resistance against `max_sense_mohm`, resolves fallback `v_min` from cached part data, supports multi-pad reference, load, sense and return terminals (item 324), and serializes Decision 39 simulation assumptions in JSON and HTML. |
| `--supply-order` | `src/dc_cases.hpp` and `src/dc_cases.cpp` use a breadth-first search for item 459. The state key contains each source and latch bit. Each event tests the old state and changes all its bits in one step. The first predecessor gives a shortest path. Each profile uses the results from `check_pin_voltages` and the selected state from each `audit_protection_checks` result. The checks depend only on the board and profile. The search counts distinct successors beyond the limit and marks the report incomplete if any remain. |
| `pin_voltage_limits` | Input pin voltage limits in each power state (`include/kr/pin_voltage_limits.hpp`, `src/pin_voltage_limits.cpp`; plan item 204): binds the input, supply, reference and drive pads to nets of the board, then compares the declared bounds in integer microvolts with the lower of a fixed maximum and an offset above the local supply. Missing data gives `unassessed`. A contradiction with the board is an error. `vmin_signoff` holds the checks of a case, so `dc_cases` and the unified audit write the same JSON and HTML. |
| `backpower_audit` | Item 792 uses `include/kr/backpower_audit.hpp` and `src/backpower_audit.cpp`. Call `audit_shutdown` for each independent switched rail. It matches each pin to the shutdown nets and the two limits from `pin_voltage_limits`. Each mode supplies one MCU snapshot and the retained pull-up settings. A gated line needs a normal path and proof of isolation from `protection_audit` for each pin. The DC solver in `src/power_domain_backpower.cpp` solves all lines on the rail together. It reports the bus voltage, discharge current, reset margin and ranked repairs. Missing data gives `backpower.unassessed`. `tests/test_backpower_audit.cpp` checks the reference circuit and the switch paths. |
| `sleep_leakage` | Item 1031 uses `include/kr/sleep_leakage.hpp` and `src/sleep_leakage.cpp`. Call `audit_sleep_leakage` with one complete snapshot per fitted variant, sleep state and live rail. Supply the branch list and the budget in microamperes. The check cannot detect omitted branches. It assumes ideal logic drivers and equivalent retained pulls. It interpolates the fitted buffer curve at the pin voltage. Each LDO curve gives pass and ground currents at one load across dropout. Supply only DC leakage for capacitors. The solver interpolates reverse current at fixed bias. It follows the first thermal equilibrium from ambient. It checks both slopes at a curve corner. It reports runaway if the loop gain reaches one or heating continues to the junction limit. A short curve leaves the check incomplete. It never extrapolates. `tests/test_sleep_leakage.cpp` checks separate budget and stability results with one and four workers. |
| `boot_strap` | Item 460 adds the optional checks in `src/boot_strap.hpp` to each supply profile. `dc_cases` reads the limits and selects the assembly. `pin_voltage_limits` checks the fitted pads and selects the driver state for the full sample interval. At each trial voltage, the sign of each branch current selects the worst resistance. The solver rounds the current bounds out to whole femtoamperes. A binary search for zero net current gives the outer voltage bounds in microvolts. |
| `passive_ratings` | Passive part voltage, power and current rating audit (`include/kr/passive_ratings.hpp`, `src/passive_ratings.cpp`; plan item 342): compares capacitor working voltage ratios, resistor power ratios and inductor current ratios against cached qualified ratings from `part_data` (`rated_voltage_v`, `max_power_w`, `max_current_a`, `rms_current_a`, `saturation_current_a`) and per-class margin factors (default assumption 2.0). Evaluates qualified `dc_bias_capacitance` curves at the working DC voltage without extrapolation, takes rail voltages from `--plan` (`rail_voltages`) or `current_infer` with explicit notes for net-name voltages, excludes unfitted DNP parts (including `--assembly-variant`), and marks missing ratings or unknown operating points as `unknown`. |
| `mlcc_charge` | Item 554 (`include/kr/mlcc_charge.hpp`, `src/mlcc_charge.cpp`). The caller supplies a part record and evidence for a reversible differential curve. The model integrates the curve for charge and energy. The local slope gives the AC capacitance. For one selected dielectric in the item 407 deck, two native backward Euler runs give the open circuit voltage and the response to a current pulse. A bounded Newton solve uses the charge change at each step. The network retains the series resistance, inductance and other capacitors. A failure stops the calculation at the last accepted sample. The direct sum of past currents takes quadratic time. In the 5 V test in `tests/test_mlcc_charge.cpp`, the independent Runge-Kutta reference gives a minimum of 4.593005458 V. At 25, 12.5 and 6.25 ns, the errors as a percentage of the reference drop are 0.2833%, 0.1449% and 0.0724%. |
| `mlcc_impedance` | Optional AC sweep for one capacitor (item 555, `include/kr/mlcc_impedance.hpp`, `src/mlcc_impedance.cpp`). Use `sweep_mlcc_pin` for item 343 or `sweep_mlcc_cavity` for item 407. The latter uses the same plane modes and ports as the cavity audit. The default audit and the step solver keep the original model. See [Measured capacitor impedance](#measured-capacitor-impedance). |
| `mlcc_ripple_loss` | Calculate the ripple loss and body temperature of each fitted capacitor (item 556, `include/kr/mlcc_ripple_loss.hpp`, `src/mlcc_ripple_loss.cpp`). See [Capacitor ripple loss](#capacitor-ripple-loss). |
| `pdn_cavity` | Optional plane and pulse audit (item 407, `include/kr/pdn_cavity.hpp`, `src/pdn_cavity.cpp`). The contact search in `src/pdn_ports.hpp` and `src/pdn_impedance.cpp` follows tracks and vias to the plane. The solver uses cosine modes for rectangles and a sheet network for other fills. It solves for the uniform voltage and the branch currents at each frequency. The step calculation uses the item 403 rail network. The AC upper limit does not select the pulse mesh. The pulse solver in item 404 composes trapezoidal substeps for each linear part of the pulse. It checks successive grids and reserves a final interval to confirm the return to limits. The normal SPICE command still uses backward Euler. |
| `pdn_impedance` | Lumped-element supply rail PDN impedance audit (`include/kr/pdn_impedance.hpp`, `src/pdn_impedance.cpp`; plan item 343): builds a complex RLC network per supply rail at each supply pin combining the regulator/VRM (`R_vrm`, `L_vrm`), power/ground plane pair capacitance and spreading inductance, each fitted decoupling capacitor (`C_eff` from Item 342 DC-bias curves when cached, `ESR`, `ESL` from `part_data` or the KYOCERA AVX package table), and track/via mounting inductance (Sierra Circuits via-pair loop equation and microstrip/strip inductance). Sweeps `\|Z(f)\|` from `1 kHz` to the plane quarter-wave lumped limit, attributes each series resonance and parallel anti-resonance peak from branch susceptance, exports SPICE AC netlists, and compares against `Z_target = voltage * ripple / step` only when all three user inputs are supplied. Closed at the item 343 kill criterion as a relative comparison with no pass or fail verdict. |
| `decap_optimizer` | Item 663. `include/kr/decap_optimizer.hpp` and `src/decap_optimizer.cpp` search approved populations and check the coupled rail at fixed sites. See [Decoupling capacitor populations](#decoupling-capacitor-populations) and `tests/test_decap_optimizer.cpp`. |
| `sense_tap` | Physical Kelvin sense-tap branch verification, switching quiet-zone envelope checking, and role-aware local decoupling-loop copper-path auditing (`include/kr/sense_tap.hpp`, `src/sense_tap.cpp`; plan item 194): builds a deterministic copper graph over tracks, routed arc chords, vias, pads, and refilled `filled_polygon` pours, verifies that the first physical junction between a sense branch and main load copper sits within `tap_radius_um` of `allowed_tap_pads`, flags `SenseTapViolation` and same-layer or vertical-projection `QuietZoneViolation` findings, enforces router target restriction and keep-away envelopes when active, and measures routed copper plus via-barrel decoupling loop lengths against Euclidean detours. |
| `shunt_spreading_audit` | Item 793 checks declared two-terminal and four-terminal shunts up to 10 mΩ. See `include/kr/shunt_spreading_audit.hpp`, `src/shunt_spreading_audit.cpp`, `src/sense_tap.cpp` and `tests/test_shunt_spreading_audit.cpp`. The KiCad entry point clips each declared sense trace centre line to the union of its rectangular pad and the declared power copper. Supply axis-aligned SMD pads and one straight entry on each side. For other contacts, supply the exact 3D tap coordinates. Use rectangles for the foil and solid blocks for solder, terminals and via walls. The finite-volume solver in `src/shunt_spreading_sense.cpp` halves the mesh spacing at both temperatures. It rejects a change above 0.5% in effective resistance. Missing foil weight or power copper gives an unassessed result. The audit reports copper pickup above 1% and misplaced Kelvin contacts. It keeps copper drift after calibration. Each trip check uses the sum of the error limits at each temperature. The ADC must settle inside its impedance limit. The low-side window must include blanking and settling on both sides of the acquisition. |
| `bypass_reserve` | Optional trial that reserves both paths of a bypass capacitor before the other nets (`include/kr/bypass_reserve.hpp`, `src/bypass_reserve.cpp`; plan item 205). The ordinary route is the control. For each `decoupling_loops` entry with `reserve_before_routing` that misses its limit, the module routes the two supply pads and the two return pads on a board that has only these two pairs (one thread, 2,000,000 expansions at most). It holds this copper as fixed copper and routes the board again. It keeps the trial only if the loop meets its limit, each compliant loop stays compliant, no connection is lost, the verifier finds no new violation and the locked copper is the same. `routing_plan` and `place_route_loop` supply the function that routes the board. `tools/bypass_refill.py` repeats the checks after KiCad refills the zones. |
| `current_infer` | Clean-room deterministic circuit-inferred per-connection design current and per-part power dissipation model (`include/kr/current_infer.hpp`, `src/current_infer.cpp`; plan item 44 / Step T3, PR 1 of 2): read-only `KiCadPcb` adapter, prioritized rail-voltage inference (user override, regulator feedback divider with tolerance propagation, fixed regulator nominal, and strict rail-name convention rejecting signal nets), multi-stage upstream limiter propagation (fuses, connectors, regulator limits, inductor saturation, current-sense thresholds), per-branch Prim MST / explicit-tree subtree accumulation with symmetric ground-return conservation, per-part power dissipation, Item 17 `NetCurrentSpec` export (empty when data is absent), and independent ground-truth underestimate audit. |
| Distributor stock | `tools/distributor_stock.py` keeps stock separate from part ratings. Use one local SQLite file per account. Each contract specifies the approved destination, minimum wait and maximum storage time in seconds. For Mouser the account must apply to that destination. For RS Online the approved HTTPS endpoint must accept the five part fields and return an `offers` list with those fields, `sku`, `available` and optional `expected`. The other connectors use the distributor API or Nexar. `Feed.lookup` reads memory only for a valid record. `Feed.refresh` and Nexar discovery use the optional service control. The time is the response time in Unix seconds, adjusted for HTTP age. Use `by_seller` to select one report per seller and part. |
| `engine_activity.cpp`, `engine_activity.hpp` | Item 441. Give each job a three-slot channel. The engine coordinator replaces unread regions without a wait. The display shows the latest regions and phase chips until the job stops. The inspector checks the Item 409 manifest and the selected net or footprint. It shows one count locally. The optional assistant starts off. The host must send the displayed fields through the Item 430 service for approval. Only the editor can approve a change. Both views use the same revision and cell bounds from the Item 269 audit. |
| Optional services | `tools/part_data_fetch.py` loads the disk cache into memory before a search. Each service starts in the off state. `tools/service_isolation.py` shows the address and fields for each request. After approval it reads the key for that origin from the system store and starts one child process. A private pipe carries the request. Only this child connects to the service. It checks the address and the TLS certificate and refuses redirects. A stop command or a change of endpoint cancels the request. `tools/layout_template.py` uses the same control for a separate PDF request without a key. The router and the plugin use local files. |
| `parts_db_binding` | The offline catalog and refresh engine (item 697, `include/kr/parts_db_binding.hpp`, `src/parts_db_binding.cpp`, `tests/test_parts_db_binding.cpp`) compares each mapped instance with its pinned and target records by exact part key. Local JSON snapshots and two-column CSV or SQLite rows (`part_key`, `fields_json`) share typed values, including decimal strings with units. A changed rating, value, tolerance, package or pinout holds the whole instance for review. Explicit nulls can keep, clear or reject a field. A partial refresh keeps the old pin while updates remain pending. Advancing the pin records the new snapshot digest. JSON and CSV previews identify the selected fields and design hashes. Commit and rollback each verify the live design before swapping it with the saved copy. |
| `part_data` | Clean-room part datasheet attribute model, provenance tracking, deterministic canonical-JSON local cache, KiCad board part-query extraction and passive-value parser, pluggable provider orchestration (`OfflineOnlyProvider`, `CompositeCacheProvider`), and independent reference audit gate (`include/kr/part_data.hpp`, `src/part_data.cpp`, paired with the fetcher and auditor in `tools/part_data_fetch.py`). The local PDF source (item 157) disables online clients and stores each citation in the rating's `conditions` and the part's source list (schema 1). Item 176 qualifies automated local PDF extraction across part types in the [50-field datasheet audit](../bench/part-data/2026-12-20_datasheet-audit/README.md) and records the [29-board public census](../bench/part-data/2026-12-19/README.md) using `placement_part_thermal_specs` without routing. |
| `board_cavities_inlays` | Item 668. `BoardCavityInlayEngine` (`include/kr/board_cavities_inlays.hpp`, `src/board_cavities_inlays.cpp`) audits stepped pockets, embedded parts, hatched returns and thermal inlays on a `ThermalDcBoard`. It returns per-feature JSON, layer callouts and equivalent thermal contacts. See [Construction audit](#construction-audit). |
| `export_redaction` | Item 893. `src/ip_export_redactor.cpp` filters named groups and protected areas. `src/disclosure_internal.hpp` connects the renderer to `src/export_redaction.cpp`. The verifier checks each byte and binds the recipient files to a SHA-256 certificate. See [recipient packages](RELEASE_JOBSET.md#release-a-recipient-package-item-893). |
| `ecxml_thermal_cfd` | Item 670. `include/kr/ecxml_thermal_cfd.hpp` and `src/ecxml_thermal_cfd.cpp` exchange ECXML thermal models, screen enclosure airflow and solve packages with board-bound CFD films. See [enclosure thermal exchange](#enclosure-thermal-exchange-item-670). |
| `thermal_airflow` | Laminar flat-plate forced-air surface convection, streamwise air warming, and asymmetric forced-air placement scoring (`include/kr/thermal_airflow.hpp`, `src/thermal_airflow.cpp`; plan item 154). Computes exact cell-averaged laminar forced-convection coefficients (`Nu_x = 0.332 Re_x^(1/2) Pr^(1/3)`), marches air temperature along lateral strips with exact cell NTU heat balance, and scores upstream-to-downstream air warming during placement. Zero air speed skips forced air completely. |
| `thermal_contacts` | Opt-in rated heatsinks and explicit chassis contacts (`include/kr/thermal_contacts.hpp`, `src/thermal_contacts.cpp`; plan item 169): attaches confirmed case-top (`θJC`) and outer-face board-region contacts to shared heatsink or lumped chassis nodes with constant or piecewise-linear natural-convection `R_sa(Q)` curves, explicit ambient or enclosure temperatures, single-counted covered-area masking for convection and radiation, unit and parameter validation refusals, explicit zero-credit rules for unconfirmed or gapped contacts, and simulated temperature comparisons with and without the sink. |
| `solder_thermal_jumper_audit` | Item 805. `include/kr/solder_thermal_jumper_audit.hpp` and `src/solder_thermal_jumper_audit.cpp` check the SAC305 liquidus and compare AlN jumper positions. `tests/test_solder_thermal_jumper_audit.cpp` checks the transient response, heat balance and electrical isolation. |
| `interval_verify` | Item 507. `include/kr/interval_verify.hpp` and `src/interval_verify.cpp` check independent input ranges. Two 64-bit words hold exact products. Division rounds the lower limit down and the upper limit up. The slot check uses integer direction vectors. The rail check uses one signed current per copper edge. It verifies the capacity of each edge, the current balance at each node and the equality of the maximum flow and the cut capacity. This check uses a separate input file and does not call the router. |
| `thermal_dc` | Coupled steady-state DC IR-drop and multi-layer thermal copper solver plus exact max-flow / min-cut copper cross-section bottleneck analyzer (`include/kr/thermal_dc.hpp`, `src/thermal_dc.cpp`; plan item 45, PR 1 of 2): primary-source cited copper/FR-4/convection constants (`ThermalDcMaterials`), regular-grid deterministic fixed-order Jacobi-PCG electrical and 3D multi-layer thermal solves with temperature-dependent resistivity coupling (`sigma(T)`), Dinic fixed-point min-cut bottleneck locator across tracks, pours, thermal spokes, pad exits and plated via barrels, and locale-independent JSON reporting with mandatory non-validation disclosure. Item 96 adds a normal projection for isolated 45° tracks. Direct heat loads and heat paths use the area of each footprint on active cells. Package loads use the junction model. Jacobi remains the default. Select at most one V-cycle in `ThermalDcOptions`. `geometric_multigrid` groups cells in 2 × 2 squares. `aggregation_multigrid` pairs rows by conductance. The lower column index breaks ties. Both methods use symmetric sweeps. PCG checks the true residual before success. The coupled solver checks the temperature limit and the final change after the last DC solve. Item 156 uses the same matrix for each isolated heat source. Each edit gets a fresh board, matrix and load. A failed trial gets one cold retry unless the user cancels it. Item 324 resolves fitted multi-pad terminals in canonical geometric order, contracts their active cells into one ideal-linked node, and extracts per-pad current shares. |
| `board_reliability_mech` | `include/kr/board_reliability_mech.hpp` and `src/board_reliability_mech.cpp` screen laminate warpage, board vibration and solder fatigue for rectangular fixtures (item 671). |
| `thermal_validation` | `include/kr/thermal_validation.hpp` and `src/thermal_validation.cpp` check the fixture sources, compare thermal results with reference values and supply the report for item 155. |
| `movable_fills` | The zone fills that KiCad can fill again (`include/kr/movable_fills.hpp`, `src/movable_fills.cpp`; plan item 386). `diff_pair_tuner` and `length_match` do not use such a fill as an obstacle. They refuse a shape that cuts a fill into two parts, and the report names each zone that needs a new fill. The fill of a locked zone and the fills of `zone_fill_is_fixed()` stay obstacles. |
| `xsignal` | Item 408 defines named paths in `include/kr/xsignal.hpp` and `src/xsignal.cpp`. The module finds paths through two-pin parts and four-pin common-mode chokes. It reads and writes board properties and routes differential pairs one section at a time. The router, tuner and audit use the same `StackupDelayModel` for tracks and via barrels. |
| Native net chains | Item 739 uses `src/native_plan.cpp` to exchange named paths with the KiCad 11 formats in the [test fixtures](../tests/fixtures/net-chains/README.md). The schematic gives the direction. The board gives the member nets and optional terminal pad IDs. The project gives the chain class. The adapter checks each pin against the board. It keeps unsupported project constraints in the source files. It lists the fields that need the xSignal JSON sidecar. A downgrade writes only the sidecar. The production board reader keeps its version limit. The cases in `tests/test_native_chains.cpp` check both saved directions and compare delay on a KiCad 10 copy. |
| `length_match` | Deterministic single-ended length matching and multi-net bus/group delay matcher (`include/kr/length_match.hpp`, `src/length_match.cpp`; plan items 69 and 366): explicit/JSON groups, KiCad 10 `.kicad_pro` tuning profiles, and automatic DDR2–DDR5 / LPDDR4/5 byte-lane, clock, and command/address classification; driver-to-receiver copper-graph path measurement across two-pad series parts with branch-exclusive tuning that leaves shared trunks and other branches unchanged and uses the physical stackup delay model of item 312 for time limits; microstrip vs stripline `--time-matching` propagation delay, stackup via-barrel delay, pad `die_length`/`die_delay`, cross-series-component chain tracing, pair-to-group matching, exact-clearance-verified multi-run spillover 45° trombone meanders with area-bounded shortfall reporting, and `(locked yes)` + lossless board-property protection through cleanup. Item 408 adds `tune_xsignals`. It can add meanders on both sides of a series part. |
| `protocol_compliance` | Item 652 adds offline DDR timing and serial channel screens in `include/kr/protocol_compliance.hpp` and `src/protocol_compliance.cpp`. See `tests/test_protocol_compliance.cpp` for synthetic measurements and expected margins. |
| `strobe_offset_match` | Item 571 adds an optional native API for one byte lane (`include/kr/strobe_offset_match.hpp`, `src/strobe_offset_match.cpp`). The matcher measures a reference net or the mean of a pair. It checks pair skew and the total uncoupled length separately. The signed error in mm or ps is data minus reference minus offset. The reference stays fixed unless the caller permits an increase. The longest data path sets the minimum increase. The matcher sets both targets once, adds copper only where necessary, then reads the native board again. If a check fails, the caller gets the original board and the reason. |
| `trapezoid_serpentine` | Item 497. The optional C++ interface in `include/kr/trapezoid_serpentine.hpp` and `src/trapezoid_serpentine.cpp` fits one straight connection or a pair along the first edge of a convex window. It tries up to 32 turns at the start, middle and end. It checks the 1 nm copper for clearance, continuity, turn gap, pair limits and target tolerance. Delay uses the physical stackup. On a miss, the report gives the longest legal trial and each leg's shortfall. The original routes stay intact. |
| `placement_reuse` | The optional revision command matches parts in six tiers and fits one rigid transform. It uses the board adapter from `place_route_loop` and the public placer functions. It checks the output board again before it returns the board and delta. Items 46 and 61 take no reference input. |
| `placement_rules` | Read the `courtyard_clearance` and `physical_clearance` rules and give the gap for each pair of parts and for the board edge (`include/kr/placement_rules.hpp`, `src/placement_rules.cpp`; item 332). The search uses a table with the largest gap for each pair. The final check and the board audit compare each rule separately (`PlacementRuleChecker`), and name each rule without a result that can change the result of KiCad. `src/dru_condition.hpp` contains the tokenizer that `dru_rules` also uses. |
| `connector_edges` | `include/kr/connector_edges.hpp` and `src/connector_edges.cpp` calculate the outward normal on curved `Edge.Cuts` outlines, check whether a recessed edge opening is wider than the connector body plus plug clearance, and run the read-only board audit for blocked connector mating faces (`connector.mating_face_blocked`, item 305). |
| `channel_arrays` | `include/kr/channel_arrays.hpp` and `src/channel_arrays.cpp` find repeated channels, check array positions and compare placement modes (item 195). |
| `multichannel_rooms` | Item 865. `include/kr/multichannel_rooms.hpp` and `src/multichannel_rooms.cpp` compile repeated schematic components and bind each channel to a polygon. The rule engine and the workbook use the same room name. A board command checks the pin map, copies the native records, runs the KiCad refill and DRC checks, and compares the filled polygons in nanometres. The local snippet file stores the sheet, board, room and pin map under one SHA-256 digest. |
| `layout_template` | `include/kr/layout_template.hpp` and `src/layout_template.cpp` read the layout templates of IC datasheets (item 388), and hold the layout plan and its report. The reader is strict: an unknown key, a value out of range or a fact without a citation is an error. `fit_layout_frame` finds the quarter turn between the template and the footprint. `tools/layout_template.py` makes the templates from PDF files. It reads each PDF in a child process with limits for the memory and the time. |
| `layout_match` | `include/kr/layout_match.hpp` and `src/layout_match.cpp` find the example circuit on the board by the part number, the pins and the nets, and make the targets of the supporting parts in the frame of the IC. Ground alone cannot identify a rail. The placer reads the result from `FloorplanSpec::layout`. |
| `layout_copper` | `include/kr/layout_copper.hpp` and `src/layout_copper.cpp` make the paths, thermal vias, pours and keepouts of a template. The ordinary route is the control, and a trial must pass the same checks as in `bypass_reserve`. The report counts retained vias and identifies omitted template positions. |
| Net weight trials | Item 300. `run_place_only` applies `NetWeightTrial` after the region rules and adjacency costs are complete. Only the weights for the placer change. `tools/net_weight_sweep.py` checks repeat placement and compares routed results under the [fixed protocol](../bench/sweeps/2026-12-26_item300-net-weights/README.md). |
| Critical parts | Item 336. `add_critical_pin_rules()` in `src/region_infer.cpp` reads the pin functions, part values, footprints, and nets. It does not change the regions. `src/place_route_loop.cpp` adds the rules to the item 328 plan. `src/placer.cpp` adds the costs of all pins of each part. The floorplan can replace or remove the rules for one part. `src/floorplan_check.cpp` checks explicit distances. `tools/placement_eval.py` measures the same pad pairs on other placements. |
| `decoupling_placement` | `include/kr/decoupling_placement.hpp` and `src/decoupling_placement.cpp` give each decoupling capacitor one supply pin of one IC (item 328). The name and copper pad tests in `include/kr/decoupling_names.hpp` are implemented in `src/region_infer.cpp` and shared with the proximity audit (item 376). A missing layer list retains the default assumption of copper. An explicit list must include copper. A reference or bias pin can need a capacitor without making its net a global rail. The input is the pin and capacitor facts of `region_infer`, the part rules of the floorplan and the bypass loops. The placer reads the result from `FloorplanSpec::decoupling`. At the end of refinement, `src/placer.cpp` checks for a legal position inside a missed limit that also reduces the decoupling cost. |
| `designator_placement` | `include/kr/designator_placement.hpp` and `src/designator_placement.cpp` place the silkscreen reference designator of each moved part after placement (item 337). For each moved part, the module checks a fixed list of candidates in one or two reading directions and avoids pads, solder mask openings, component bodies, courtyards, holes, board edges and other silkscreen items. It keeps the text size, skips locked or hidden designators, leaves unplaceable designators in place and reports dense groups in the placement report. |
| `silk_refdes_placer` | Item 705. The opt-in pass in `include/kr/silk_refdes_placer.hpp` and `src/silk_refdes_placer.cpp` reserves visible locked and pinned references on each face before placing automatic labels. It reports manual violations without moving the label. It measures the stroke font with item 450, widens compact glyphs and checks the ink bounds against mask openings, holes, edges, courtyards and existing silk. When no readable candidate fits it moves that reference to the courtyard centre on the matching fabrication layer and records why. Item 337 remains the default. See `tests/test_silk_refdes_placer.cpp`. |
| `ai_placement_proposer` | Item 628. The optional [placement trials](#local-placement-proposals) in `include/kr/ai_placement_proposer.hpp` and `src/ai_placement_proposer.cpp` compare a local example and a local cost model with the CPU placement and the input. |
| `gui_visual_lasso` | Item 814. `src/gui_visual_lasso.hpp` and `src/gui_visual_lasso.cpp` bind the viewport to the current board or sheet. A background task draws a private RGBA tile, checks the objects and returns local explanations. `src/gui_ai_worker.cpp` opens a separate sandbox session for a qualified pack. |
| `ai_vlm_board_critique` | CG-5. `src/ai_vlm_board_critique.cpp` crops a rendered board in world coordinates and passes RGBA pixels and local geometry to an offline callback. Only matching rule or solver evidence verifies a claim. Rejected findings stay out of the overlay. |
| `gpu_placer` | Item 217. `--placer-gpu` calls `place_board_gpu` in `include/kr/gpu_placer.hpp`. `src/gpu_placer_internal.hpp` defines the records and step order. Select Metal with `KR_METAL_PLACER=ON` on Apple (`experiments/native_gpu/placer_metal.mm`) or Vulkan with `KR_GPU_PLACER=ON` (`experiments/native_gpu/placer_density.comp`, Vulkan C++ headers and `glslc`). One group per start sums the density of each side on a 16 by 16 grid and the smooth pin wirelength gradient in fixed order. `src/gpu_placer.cpp` uses the CPU grid method if the device is unavailable. The CPU legalizes each start and checks the hard rules and courtyards. `src/place_route_loop.cpp` runs one routing and thermal verification round per legal start. It keeps the copper with the winning score and the first start on a tie. The verifier cannot check thermal reliefs after a refill, so the command refuses pours. The report gives the device, driver (macOS build for Metal), variant, fallback reason and routed score. Keep the input, options, scorer, device and driver fixed to repeat a result. The default CPU placer does not call this code. |
| `two_sided_groups` | Item 509. `include/kr/two_sided_groups.hpp` and `src/two_sided_groups.cpp` solve side constraints for a set of fixed positions and angles. See [Side groups](#side-groups). |
| `mirrored_groups` | Item 550. `include/kr/mirrored_groups.hpp` and `src/mirrored_groups.cpp` check and move [mirrored groups of two-pad parts](#mirrored-groups-of-two-pad-parts). |
| `placer` | Standalone deterministic analytical global placer, hard-constraint legalizer, swap/rotation refiner, and declarative functional-block floorplan schema (`include/kr/placer.hpp`, `src/placer.cpp`; plan item 46, PR 1 of 2): reference-free `withhold_movable_coordinates()`, strict RFC 8259 `parse_floorplan_json()` with pre-placement feasibility checks, LogSumExp weighted-HPWL global placement with soft block cohesion/target/adjacency/`keep_away` and courtyard density spreading, minimum-displacement legalizer with bounded movable-blocker relocation, local quarter-turn/nudge/swap refinement, multi-seed routing-score hook (`place_board_with_scorer`), and locale-independent JSON reporting. Item 96 uses a spatial grid for density and legalization. The index includes remote pads and local keepouts. The exact checks use canonical order. The final verifier checks all pairs. Item 103 selects a connector edge from the floorplan or block region. The legalizer and verifier check the mating face, pad clearance and applicable part rules. The placement report records each decision. Item 299 adds two legalizer passes that run only when a part has no slot. The exact pass solves each row for the free intervals between the courtyards and the outline polygon, and puts an edge connector against the real edge. The repack pass puts the movable parts down again in a fixed order. The report names each part that has no legal position and gives the reason. |
| `legalize_runs` | Item 510. `include/kr/legalize_runs.hpp` and `src/legalize_runs.cpp` supply the deterministic covered-run interval pruner (`CoveredRunSet`), the outward contact-site generator (`build_contact_site_grid`, `generate_outward_contact_sites`), the pruned placement legalizer (`find_best_legal_pose_pruned`, `legalize_board_pruned`), and the per-start zero-undo multi-part trial-move staging engine (`PlacementSharedState`, `TrialMoveStaging`). Each blocked run skips covered coordinates on a row in O(log k) or O(1) time without a change to the selected pose. A rejected trial move discards its local staging buffer and writes zero changes to shared pose, spatial-grid, or net state. |
| `placement_crossing_cost` | The refiner can add a cost for each bus crossing and each degree of pin-group error (`include/kr/placement_crossing_cost.hpp`, `src/placement_crossing_cost.cpp`, item 350). It keeps the initial bus members and checks the segments in integer nanometers. Both weights default to zero. |
| `schematic_lint` | Item 512 (`include/kr/schematic_lint.hpp`, `src/schematic_lint.cpp`, `tests/test_schematic_lint.cpp`) resolves each block in grid steps. The writer makes one sheet in memory. The viewer resolves symbol units, pins and graphics. The text audit supplies glyph bounds. The linter checks the sheet limits, wire segments and pin groups. It compares the pin groups with the expected nets before it permits a write. |
| `fab_padstack` | Item 658. `include/kr/fab_padstack.hpp` and `src/fab_padstack.cpp` audit a footprint in micrometres before emitting KiCad 10 geometry, drawing notes, a secondary-drill CSV and a JSON manifest in millimetres. The manifest records per-layer copper, thermal and NFP intent, tolerances, aperture polygons and CAM losses. Supply it alongside the IPC-2581 and Gerber X2 attribute fragments. See `tests/test_fab_padstack.cpp`. |
| `fab_drawings` | Item 607. The [drawing exporter](FAB_DRAWINGS.md) (`include/kr/fab_drawings.hpp`, `src/fab_drawings.cpp`, `tools/fab_drawings.cpp`) binds dimensions, tables and notes to the saved board and variant. The SVG and PDF writers use the glyph strokes from the text collision audit. |
| `text_collision_audit` | Item 450 (`include/kr/text_collision_audit.hpp`, `src/text_collision_audit.cpp`, `tests/test_text_collision_audit.cpp`) uses the resolved schematic scene or the native board tree. It compares KiCad glyph strokes in millimetres and draws the two objects in each SVG. It keeps sheet instances and fabrication faces separate. |
| `semantic_silkscreen` | Item 197 (`include/kr/semantic_silkscreen.hpp`, `src/semantic_silkscreen.cpp`) checks marks on `F.SilkS` and `B.SilkS` after rotation and text reflection. It checks pin-1 marks separately from polarity marks. The audit uses pad names and schematic pin functions for polarity. It also checks connector nets. Both reports include the evidence and the reason for each decision. |
| `package_3d` | Item 402 (`include/kr/package_3d.hpp`, `src/package_3d.cpp`) uses the dimensions and pads from `generate_footprint()`. Each solid has a set of planar faces. The STEP writer gives each pair of adjacent faces one common edge. The GLB writer makes triangles with a separate normal for each face. It converts millimeters to meters and maps (X, Y, Z) to (X, Z, −Y). The viewer uses the mesh bounds for a package without a board. |
| `parametric_enclosure` | Item 694 (`include/kr/parametric_enclosure.hpp`, `src/parametric_enclosure.cpp`, `tests/test_parametric_enclosure.cpp`). [Split enclosure shells](#split-enclosure-shells) builds a base and lid from the board outline and checks both meshes and the space for plugs. |
| `footprint_gen` | Item 401 (`include/kr/footprint_gen.hpp`, `src/footprint_gen.cpp`) generates deterministic KiCad 10 `.kicad_mod` footprints from package dimensions or built-in presets. It implements IPC-7351B/C density levels (`least`, `nominal`, `most`) with exact 1 nm integer internal geometry across chip two-terminal (`0201`–`2512`), SOT, SOIC, TSSOP, QFP, QFN/DFN with segmented thermal-pad paste windows (`50%`–`75%`), BGA, radial/axial THT, and pin headers. It clips silkscreen outlines clear of copper and solder-mask openings, sets exact IPC courtyard bounds, and places external pin-1 and polarity marks aligned with Item 197. |
| `teardrops` | Native KiCad 8/9/10 teardrop generator and Copperhead manufacturing/PI audits (`include/kr/teardrops.hpp`, `src/teardrops.cpp`; plan item 71, PR 2): deterministic pad/via `(teardrops ...)` parameter emission and exact-clearance-guarded teardrop copper zones with RFC-4122 UUIDv5 and lossless `.kicad_pcb` write-back, `fab-rules.max-drill` / `min-drill` audit across PTH/NPTH/via drills, advisory depth-to-diameter check by copper span, `decoupling-review.net-uncoupled` and proximity (Euclidean + routed copper path) IC decoupling audit, and deterministic `schema_version = 1` JSON reporting. |
| `antipad_sliver_audit` | Read-only post-refill plane-slot and same-net etching-sliver audit (`include/kr/antipad_sliver_audit.hpp`, `src/antipad_sliver_audit.cpp`; plan item 191). It checks refilled reference-plane polygons (or exact via, PTH and NPTH antipad unions where fills are absent) for merged multi-hole antipad slots and flags adjacent-layer traces that cross them (`merged_plane_antipad_slot`). It also finds sub-minimum non-overlapping same-net copper gaps (`same_net_etch_sliver`) while excluding connected joints, bridging copper and filled pours, and formats deterministic JSON and HTML sections. |
| `parallel_runs` | Read-only parallel-run and backward-coupling audit (`include/kr/parallel_runs.hpp`, `src/parallel_runs.cpp`; plan item 338). It measures total parallel length per net pair by layer, gap and height above the reference plane for same-layer tracks, arcs, diagonals and adjacent-layer overlaps, noting when a reference plane sits between adjacent layers. It estimates saturated backward coupling (`Kb = 0.25 * (kC + kL)`) with a 2D quasi-TEM electrostatic Method of Moments model when a stackup and reference plane exist, evaluates up to four `(gap, length)` limits per net class (`--max-parallel`) and plan rules (`parallel_runs`), and exempts differential pairs and length groups by default. |
| `regulator_feedback` | Item 461 adds a separate check in `include/kr/regulator_feedback.hpp` and `src/regulator_feedback.cpp`. The check joins the selected assembly to the board by footprint index. It traces the fitted pins and uses the resistance parser from `current_infer`. The check uses explicit data sheet limits. The nominal rail estimate and the router do not participate. |
| `cold_board_bringup_audit` | Item 991 adds `include/kr/cold_board_bringup_audit.hpp` and `src/cold_board_bringup_audit.cpp`. The function `kr::bringup::audit` returns a bench sheet for isolated low-voltage prototypes only. It keeps a copy of all inputs. It never authorizes power. See [Cold-board bench sheet](#cold-board-bench-sheet). |
| `eco_reqif_governance` | Item 687. `include/kr/eco_reqif_governance.hpp` and `src/eco_reqif_governance.cpp` check signed change approvals and ReqIF coverage for each assembly. `tests/test_eco_reqif_governance.cpp` exercises both offline. |
| `assembly_variant` | The read-only check in `include/kr/assembly_variant.hpp` and `src/assembly_variant.cpp` makes one list for each selected assembly (item 199). The key is the footprint UUID and instance path. The list keeps fit, BOM and position decisions separate. Items 200 and 201 use `AssemblyVariantReport::parts`. The board audit adds the list and the item 170 witnesses only on request. |
| `variant_i2c_startup_audit` | Item 986. `include/kr/variant_i2c_startup_audit.hpp` and `src/variant_i2c_startup_audit.cpp` compare fitted circuits and check single-master I²C and SMBus startup. See [Variant circuits and bus startup](#variant-circuits-and-bus-startup). |
| `compliance_audit` | Item 685. `include/kr/compliance_audit.hpp` and `src/compliance_audit.cpp` screen dated declarations for fitted parts and compare alternate ratings. See `tests/test_compliance_audit.cpp` for XML and JSON examples. |
| `plm_bom_reconcile` | Item 688. `include/kr/plm_bom_reconcile.hpp` and `src/plm_bom_reconcile.cpp` compare the approved BOM, released export and engineering candidate offline. A persistent line ID survives part renames. The JSON change order records all three input hashes, production conflicts and reviewer decisions. The CSV lists only changes against the released BOM and unresolved holds. Neither output writes to a product system. |
| `variant_cost` | `include/kr/variant_cost.hpp` and `src/variant_cost.cpp` calculate the cost of fitted parts from local offers (item 463). The caller selects one channel (JLCPCB assembly, LCSC component supply or another source), one currency and an inclusive range of stock dates. The calculation groups fitted parts by exact `Manufacturer`, MPN (order code) and footprint, independent of the export flags. It applies the minimum order and pack size to the quantity for all boards before it selects the price break. Each subtotal identifies one public offer and gives the amount in millionths of a currency unit. If a part has no valid quote, the report gives the reason and omits the total. |
| `assembly_stock` | `include/kr/assembly_stock.hpp` and `src/assembly_stock.cpp` allocate local stock for one order (item 615). See [Assembly stock](#assembly-stock). |
| `where_used_eol` | `include/kr/where_used_eol.hpp` and `src/where_used_eol.cpp` trace lifecycle notices to frozen assemblies and stage reversible replacement proposals (item 686). See [Portfolio part impact](#portfolio-part-impact). |
| `assembly_checklist` | `tools/assembly_checklist.py` checks the board hash against the assembly audit (item 489). It joins fitted parts to the geometry from `tools/visual_report.py` by UUID and instance path. The exporter embeds both sides in `tools/assembly_checklist.html`. Each browser record and JSON backup identifies the design, variant and physical copy. Each mark identifies the part, its position, side, angle and pads. |
| `pick_and_place_audit` | Item 200 uses `include/kr/pick_and_place_audit.hpp` and `src/pick_and_place_audit.cpp` to compare the KiCad CSV with the selected assembly. Both assembly checks use `src/assembly_csv.hpp`. The position check reads the original decimal tokens at the footprint anchor. Integer arithmetic keeps the half-digit limit exact in both units. Each mismatch links to the item 170 witness for the footprint when the reference is unique. |
| `nozzle_pickup_audit` | Item 596 uses `include/kr/nozzle_pickup_audit.hpp` and `src/nozzle_pickup_audit.cpp`. The position reader shares the displacement from the anchor through `src/position_samples.hpp`. The separate contact report checks the entire nozzle disk against the local package profile. |
| `supplier_placement` | Item 616. `include/kr/supplier_placement.hpp` and `src/supplier_placement.cpp` compare two local position files with the fitted variant. The comparison uses the declared frames and the package data for each assembly object. It checks the direction of pin 1 or the cathode separately from the pickup offset. Only an explicit half-turn symmetry permits a reversal. Each offset approval identifies the part, both file digests and the review context. See `tests/test_supplier_placement.cpp`. |
| `supplier_dfm_loop` | Item 677. `include/kr/supplier_dfm_loop.hpp` and `src/supplier_dfm_loop.cpp` read local JSON and CSV queries. A supplied panel frame maps each copy to board nanometres. The supplier, process, rule, instance and source feature identify recurrences. A local rule check or supplier re-audit must clear that anchor on the candidate package. Missing rows grant no clearance. Changing the package invalidates decisions. Each resubmission saves the round, and the JSON and CSV sheets retain the decision and its evidence. See `tests/test_supplier_dfm_loop.cpp`. |
| `open_pin_audit` | Item 379 uses `include/kr/open_pin_audit.hpp` and `src/open_pin_audit.cpp` to find each pin of a fitted part that has no other pin on its net. It groups the pads of one footprint by number and reads the pin type that KiCad saves in the board. It lists typed pads without numbers separately. With an assembly list, it uses only the fitted parts for the check and the connections. An open input is a finding, an open pin that can drive is a note, and a board without pin types gives `not_run`. The result does not change the verdict. |
| `panel` | Item 268. `include/kr/panel.hpp` and `src/panel.cpp` use one panel profile for the placer, the router and the board audit. The profile gives a separate area for parts and copper at each score line, tab or cutting disc line (item 334). The two engines use Y up. The audit uses the KiCad board frame with Y down. |
| `panel_packing_opt` | Item 678. `include/kr/panel_packing_opt.hpp` and `src/panel_packing_opt.cpp` search working sheets for complete kits and recheck the transforms and separation plan. See [Working sheet selection](#working-sheet-selection-item-678) and `tests/test_panel_packing_opt.cpp`. |
| `tools/panel_build.py` | Items 487 and 619. The panel tool uses the parser in `kicad_noswig.py`. It checks the cut envelope in nanometres and places each circuit in the KiCad frame. It replaces the source outlines with one panel outline. It reverses each placement and identity change on the panel text. It compares all circuit fields and checks temporary copies with KiCad before export. See [Production panel and assembly files](#production-panel-and-assembly-files-item-619). |
| `tool_access_audit` | Item 201 uses `include/kr/tool_access_audit.hpp` and `src/tool_access_audit.cpp`. The board audit passes the fitted parts from item 199 and the specified dimensions to this check. It compares squared radial distances and outward heights. Kahn’s algorithm selects the smallest available object ID. A walk through the remaining predecessors gives a cycle. The check replays each step against the installed bodies before it returns an order. |
| `passive_entry_audit` | Item 266 uses `include/kr/passive_entry_audit.hpp` and `src/passive_entry_audit.cpp`. The audit reads the local fabrication outline, tracks and saved zone fills. It compares the two pad entries of each small passive part. `BoardAuditOptions::passive_entry` sets the two limits. The findings are advisory. |
| `part_heights` | `include/kr/part_heights.hpp` and `src/part_heights.cpp` read the height plan and select a height for each part in board order. The fixture reader uses `src/height_plan.hpp` to read the same height plan and calls `resolve_part_heights()` (item 264). With `KR_STEP_HEIGHTS`, `src/step_height.cpp` reads the upper Z of a STEP box. The audit and the placer use the same area test in `src/placement_rules.cpp` (item 345). |
| `bond_burial_gate` | Item 1039. `include/kr/bond_burial_gate.hpp` defines the stack and the inspection schedule. `src/bond_burial_gate.cpp` checks each bond before burial. It reports structural and electrical coverage separately. See [Bond burial](#bond-burial) and `tests/test_bond_burial_gate.cpp`. |
| `dft_coverage` | `include/kr/dft_coverage.hpp` and `src/dft_coverage.cpp` read the local assembly test plan and match evidence to fitted references, nets, faults and the assembly revision (item 610). `src/bsdl.cpp` reads the IEEE 1149.1 subset for control and observation at distinct pins. `src/test_fixture.hpp` shares the fixture reader with `test_access_audit`. Each fixture checks the probe cone, grid and no-probe areas before pitch selection. `--dft-coverage` adds the results to the JSON and HTML reports in `src/audit_report.cpp`. The audit has no effect on routing or the board verdict. |
| `fmeda_safety` | `include/kr/fmeda_safety.hpp` and `src/fmeda_safety.cpp` link the safety BOM to in-service diagnostic evidence. See [Functional safety screening](#functional-safety-screening-item-672) and the divider trials in `tests/test_fmeda_safety.cpp`. |
| `probe_instrument_audit` | Item 992. `include/kr/probe_instrument_audit.hpp` and `src/probe_instrument_audit.cpp` check declared isolated low-voltage fixtures. Keep all protective earth bonds intact. The audit lists minimal shorting sets in order of lead count. It compares the unloaded voltage, loaded tip voltage and probe reading in one CSV file. It checks pulse phases against periodic acquisition frames. It checks round probe lands and an optional unpopulated header on a single copper layer. See `tests/test_probe_instrument_audit.cpp`. |
| `test_access_audit` | `include/kr/test_access_audit.hpp` and `src/test_access_audit.cpp` report physical probe access per net for a named fixture. The audit checks mask openings, part heights, body clearance, probe side and pitch (item 264). `--test-access` selects an optional fixture. The standalone and unified reports use the same JSON writer in `src/audit_report.cpp`. Access does not affect the board verdict. |
| `test_program_gen` | Item 682. `include/kr/test_program_gen.hpp` and `src/test_program_gen.cpp` turn native pad, via and assembly geometry into a review-only ICT or flying-probe sequence. Each step reserves distinct channels for its two terminals and up to two guards. JSON and CSV list unscheduled pairs. Nodal coverage counts named nets with access. Component coverage counts individually scheduled tests among fitted R, C, L and D references, with parallel groups listed separately. Neither percentage represents measured fault coverage. `tests/test_test_program_gen.cpp` exercises contact selection, passive guards, rail interlocks and offline open and bridge replay. |
| `test_point_inserter` | `include/kr/test_point_inserter.hpp` and `src/test_point_inserter.cpp` add optional test pads and short tracks within a fixed budget. Each trial must preserve probe access, copper clearance and paths for open connections (item 265). |
| `assembler_gap_audit` | Read-only package clearance audit (item 333, `include/kr/assembler_gap_audit.hpp`, `src/assembler_gap_audit.cpp`). The optional `--assembler-profile jlcpcb-smd` uses oriented fabrication and land bounds. The assembly placement audit reports same-side gaps in integer nanometres, unknown packages and conflicts with the fixed-part supply pin assignments of item 328. Custom profiles may set different side and end limits. |
| `prog_recovery_access` | `include/kr/prog_recovery_access.hpp` and `src/prog_recovery_access.cpp` check physical access for first load, update and recovery on each assembly variant (item 397). The audit checks a keyed fixture or fitted connector and all required controls in one straight approach. |
| `smt_feeder_planner` | Item 681. Assign tape and tray stations, schedule height-ordered multi-head pickups and replay a neutral placement program. |
| `assembly_placement_audit` | Read-only assembly heat, screw-access, and ceramic capacitor flex-stress placement audit (`include/kr/assembly_placement_audit.hpp`, `src/assembly_placement_audit.cpp`; plan items 124 and 334): checks `solder-heat-near`, `hole-covered` (strictly as an assembly-sequence note, never a refusal), `hole-head-clear`, and `capacitor-stress` (two-pad chip capacitors near panel break lines or board edges, screw holes, and connectors, with slot visibility and cutting-disc handling, reporting a stress risk and not a failure rate) with configurable limits, exact millimetre distances, deterministic sorting, and zero file mutation. |
| `axi_xray_dose_audit` | Item 1030. `include/kr/axi_xray_dose_audit.hpp` and `src/axi_xray_dose_audit.cpp` check the dose for each installed memory on one serialized unit. The audit matches the inspection log to calibrated die doses in mGy(Si). It checks service dates and retention evidence for each family. It reports the dose and remaining budget before and after the proposed scan. See `tests/test_axi_xray_dose_audit.cpp`. |
| `sensor_process_step_audit` | Item 1029. `include/kr/sensor_process_step_audit.hpp` and `src/sensor_process_step_audit.cpp` check the [sensor assembly traveller](#sensor-assembly-traveller-item-1029) for each board and variant. |
| `msl_lot_xray_planner` | Item 1005. Schedule physical reels and select calibrated X-ray views. Replay each result independently. |
| `msl_reflow_audit` | Item 676. `include/kr/msl_reflow_audit.hpp` and `src/msl_reflow_audit.cpp` match fitted references and exact ordering codes to lot evidence. Each oven pass checks cumulative floor time, supplier ratings and the J-STD-020F package classification independently. Local wave or selective cycles count only for declared exposures. The JSON report and traveler list J-STD-033D user bake options and glue dots. The inverted-side screen uses declared wettable area, warns within 10% of 0.0465 g/mm² and requires process validation. `tests/test_msl_reflow_audit.cpp` covers the tables and multi-pass fixtures. |
| `copper_density.cpp`, `copper_density.hpp`, `copper_density_report.cpp` | Item 269. Use closed board contours and saved zone fills to estimate the copper fraction in each 5 mm cell. Scan each horizontal strip once for the union of the copper shapes. Compare opposite copper layers and dielectric gaps. Show the user limits and the layer maps in the audit. |
| `src/copper_rings.cpp`, `src/copper_rings.hpp` | Item 445. The density audit uses the saved fill check and the KiCad layer flags. It checks track and arc contacts at the barrel and zone contacts at the land. Separate lists hold the drills, the rings that remain and the rings that KiCad removes. The audit compares both copper areas with the same drills. |
| `inductive_sensor_synth` | Item 731. `include/kr/inductive_sensor_synth.hpp` and `src/inductive_sensor_synth.cpp` generate planar rotary or linear stators and targets, KiCad boards and rules. The version 1 multi-pose manifest uses item 558 coordinates. Thin-loop estimates and symmetry reductions cannot verify full-wave coupling. Independent local sweeps report wrapped electrical errors, mechanical counts and pickup margins by sampling delay. |
| `commutation_loop` | Read-only switching commutation-loop geometry audit (`include/kr/commutation_loop.hpp`, `src/commutation_loop.cpp`; plan items 196 and 307). It traces the minimum-impedance closed AC copper path for declared or topology-inferred buck, boost, and half-bridge loops across routed tracks, refilled pours, vias, and the nearest continuous return plane. It reports planar loop area, vertical flux area, copper lengths, pulsed-path vias, and return-plane slot crossings linked to item 191. Item 307 calibrated the item 196 closed-form partial-inductance estimate against PyPEEC 5.8.0 (MPL-2.0) on six loop fixtures, found errors above the 30% kill limit, and removed the inductance and overshoot figures from the audit report. `check_input_capacitor` (plan item 380) looks for a ceramic capacitor near the input pin of each step-down converter, with `classify_capacitor_kind` for the kind. `region_infer` finds the external diode and the input pin. A finding is a warning witness. |
| `rf_regulatory_ota` | `include/kr/rf_regulatory_ota.hpp` and `src/rf_regulatory_ota.cpp` screen one intentional transmitter state and its installed antenna (item 721). The library produces advisory JSON and offline HTML with named evidence gaps and lab cases. |
| `emc_audit` | Read-only unified EMC pre-compliance screening engine (`include/kr/emc_audit.hpp`, `src/emc_audit.cpp`; plan item 406). It aggregates findings from items 140, 191, 193, 196, 338, 340, 341 and 344 into one severity-ranked EMC risk model, maps clock and switching-regulator odd harmonics up to `f_knee = 0.5 / t_r` against FCC Part 15 Class A/B, CISPR 32 Class A/B and CISPR 25 frequency bands, checks board-edge stitching vias (`<= lambda / 20`), plane-slot antenna resonance and external I/O connector ESD/filter proximity, and writes deterministic JSON and offline HTML reports with explicit analytical uncertainty bounds and an ordered pre-compliance lab test plan. Advisory only; missing clock frequency or rise time reports `emc.unassessed`, and findings never alter `BoardVerdict` or exit codes. |
| `shell_esd_audit` | Item 795 adds an optional `shell_esd` object to the EMC configuration. `src/shell_esd_audit.hpp` and `src/shell_esd_audit.cpp` read the board and call `audit_shell` and `esd_partition`. The EMC report includes both contact voltages and the peak current at each exit and IC. |
| `emc_system_receiver` | Item 667. [System fixture and receiver](#system-fixture-and-receiver-item-667) for calibrated switching harmonics at a pair of LISN terminals or a broadside field probe. |
| `board_audit` | Stackup impedance solver, whole-board signal-integrity and manufacturing/hygiene audit, safe deterministic hygiene repairs, step-level improvement gate, and single designer verdict engine (`include/kr/board_audit.hpp`, `src/board_audit.cpp`; plan item 71): Hammerstad-Jensen / Kirschning-Jansen microstrip, Wadell/Cohn symmetric and asymmetric stripline, and CPWG elliptic-integral solvers with explicit equation IDs, validity bounds and missing-stackup refusals; whole-board impedance, reference-plane split, return-via, and 10-class hygiene audits, [inside radii of outlines and slots](FABRICATION_AUDIT.md), connectivity-preserving stub/via pruning, lexicographic rollback gate and versioned JSON reporting. The advisory reference transition check uses local plane islands, exact circular arc and circle contacts, and connected return vias or capacitors checked for reactance at frequency (items 140 and 308). It does not affect the score. |
| `signal_boundary_audit` | Fast-signal plane-edge and board-edge proximity audit, and foreign-region crossing audit (`include/kr/signal_boundary_audit.hpp`, `src/signal_boundary_audit.cpp`; plan item 341): measures exact track-edge distances to reference-plane boundaries (filtering KiCad keyhole bridges and own-net via antipads) and `Edge.Cuts` outlines in units of stackup dielectric height `H`, and clips signal tracks against inferred functional-region hulls (`region_infer`) while excluding nets with a pin in the target region. Advisory only; does not alter routing or verdict exit codes. |
| `PourIntrusion` | [Item 116](USER_GUIDE.md#check-foreign-copper-in-a-power-pour) adds an eleventh hygiene check to the ten from item 71. It clips tracks and arcs to each zone layer and checks via spans. The DC solver compares the same copper with and without the foreign copper masks. |
| `finding_witness` | Deterministic object-linked finding witnesses, canonical layer-scoped object IDs, stale and missing geometry highlight guards, off-board probe refusals, tie retention, and electrical-intent contract obligations (`include/kr/finding_witness.hpp`, `src/finding_witness.cpp`; plan item 170): links `--audit-json` and `--report-html` rows to identical board geometry objects, keeps hidden UI state visual-only, and marks power-stage bridge, gate-return loop, Kelvin sense-tap, commutation-loop, and thermal-DC obligations as `verified`, `violated`, or `unassessed` with named missing assumptions. |
| `finding_order` | The order of the findings by their effect on the circuit, and one SVG page about one finding (`include/kr/finding_order.hpp`, `src/finding_order.cpp`, `src/finding_groups.cpp`, `src/finding_page.cpp`; plan item 382). `finding_groups.cpp` has the group of each finding code, and `tools/check_findings.py` compares it with the source and the user guide. `finding_order.cpp` collects the findings of all checks, joins those with one code and one object, and writes `finding_order` in `--audit-json` and the first section of `--report-html`. `finding_page.cpp` writes the page for `--finding-page`. The order does not change a severity, the verdict or the exit code. Each row in `finding_groups.cpp` also names a troubleshooting page (item 288). `tools/check_findings.py` checks each link in the code table against that name and checks the seven pages. CMake puts the page text in `kr/troubleshooting.inc` for the offline HTML report. The CLI writes web links to standard error. The SVG gives the path in the repository. |
| `layout_checks` | Deterministic layout, floorplan, plane, audit, plan and fabrication checks (`include/kr/layout_checks.hpp`, `src/layout_checks.cpp`; plan item 115): converts cited datasheet layout rules into floorplan constraints, evaluates the per-side courtyard utilization gate (`62%` warn, `95%` refuse), checks per-part floorplan keys (`fixed_point`, `board_edge`, `attach_to_pin` + `max_distance_mm`), ranks placement candidates in tolerance bands (`10%` loop area, `5%` length) with per-candidate reasons, competes `intent`, `sheet`, `nearest_anchor`, and `louvain` partitions by purity, computes PCBWorld routability and compactness scores, selects fabrication profiles by copper layer count with critical vs advisory DRC splits, computes automatic `2`–`5 mm` ground stitching pitch while avoiding foreign pours, measures 2-layer return-path metrics, records input and output board SHA-256 digests and four provenance labels in verdict reports, and retries incomplete wide power nets at netclass width (`--power-width-fallback`). |
| `verification_scorecard` | `include/kr/verification_scorecard.hpp` and `src/verification_scorecard.cpp` aggregate verified local reports for seven disciplines and optional firmware (item 724). The host supplies one schema v1 JSON record per domain and recomputes on each edit, undo or report delivery. A signed gate needs a nonempty check group and matching board, variant, full SHA-256 and job. The denominator comes from the required set. Manufacturing approval must name the active board revision, with all required gates signed and no manual holds. JSON, text and keyboard-accessible HTML share the same verdict. Switching to baseline evidence leaves the live banner and first blocker visible. `tests/test_verification_scorecard.cpp` covers the report contract, revision changes and release holds. |
| `audit_report` | Unified post-route audit pipeline, gated teardrops/hygiene orchestration, and JSON/HTML report engine (`include/kr/audit_report.hpp`, `src/audit_report.cpp`; plan item 71): combines stackup impedance, SI, hygiene, fab-drill, decoupling proximity, native copper/DRU verification, and teardrop telemetry into a single read-only-by-default pipeline with automatic `ImprovementGate` rollback on regression and CLI flags (`--audit-board`, `--audit-json`, `--report-html`, `--add-teardrops`, `--repair-hygiene`, `--max-drill-mm`, `--max-drill-aspect`, `--min-inside-radius-mm`). |
| `live_view` | Embedded local live browser routing viewer (`include/kr/live_view.hpp`, `src/live_view.cpp`, `src/live_view_3d.cpp`, `src/live_scene.cpp`, `src/scene_export.hpp`, `src/scene_export.cpp`; plan items 85, 378, and 413, `--live`, `--live-port`, `--live-board`, `--live-hold`): zero-dependency single-thread loopback (`127.0.0.1`) HTTP/1.1 server serving a self-contained HTML5 Canvas 2D and WebGL2 GLSL 3D ray-traced PCB UI (`/`), a read-only Board Details card (outline dimensions, copper layer count, thickness, footprint count), a grouped BOM (`ICs`, `Passives`, `Connectors`, `Other`; `Ref`, `Qty`, `Value`, `Footprint`, `MPN`, `DNP`) with bidirectional 2D and 3D cross-probing, an optional studio PBR KiCad GLB scene with inner copper layers and a token check (`/api/scene`), smooth 3D-to-2D and 2D-to-3D camera transitions, all 14 graphical projections (Multiview Plan/Elevation/First-angle/Third-angle, Axonometric Isometric/Dimetric/Trimetric, Oblique Cabinet/Cavalier/Military, Perspective 1-point/2-point/3-point/Curvilinear), bottom-up layer and component-drop fly-through playback, offline PNG and browser `MediaRecorder` turntable/fly-through video export, JSON board/details/parts/cutout/drill-hole/exact-pad-shape/copper/via-span/airline/pass-history snapshots (`/api/state`), and an interactive stop endpoint (`POST /api/stop`) polled only at deterministic pass boundaries so non-stopped runs stay byte-identical. |
| `kr_joint_pin_escape` | The opt-in study in `tools/joint_pin_escape.cpp` and `tools/joint_pin_escape.hpp` compares fixed Hungarian pin matching with joint pin and path selection on a synthetic 4×4 array (item 262). Both use the same item 82 window and limits. Paths sharing a pin conflict at its centre. The study verifies the permutation and certifies copper on the reassigned board. Only the study and `tests/test_joint_pin_escape.cpp` call this code. |
| `conflict_sat` | Bounded deterministic minimal UNSAT-core (`SATRoute` pattern) and local conflict-zone multi-net solver (`include/kr/conflict_sat.hpp`, `src/conflict_sat.cpp`; plan item 82 / Step MC10, Track B, and plan item 228): builds exact continuous-geometry pairwise incompatibility graphs matching `verify_routes()`, solves coupled 1–32 net zones via zero-dependency CDCL (2-watched literals, 1-UIP learning, conflict-directed backjumping, deterministic Luby restarts) and connected-component weighted branch-and-bound (full exact optimization and MaxSAT partial fallback), extracts deletion-minimized minimal UNSAT cores, and commits solutions (including partial-target `--core-grow` commits via `certify_and_apply_core_grow_solution`) only after exact `verify_routes()` and physical copper connectivity certification with clean rollback on violations. |
| `floorplan_check` | Read-only check of each rule of a floorplan file on a placed board (`include/kr/floorplan_check.hpp`, `src/floorplan_check.cpp`; plan item 346). It gives each rule the state `met`, `not_met` or `not_checked`. It uses `evaluate_part_floorplan_rules()`, `resolve_channel_arrays()` and `audit_placement_intent()` and adds no force to the placer. `verify_placement_legality()` stays separate, because the searches call it. `--check-floorplan`, `--place` and `--reuse-layout` report the result. |
| `approved_floorplan` | The draft generator and review gate (`include/kr/approved_floorplan.hpp`, `src/approved_floorplan.cpp`, item 511) use the native board. Each part joins the nearest anchor. A search on a 64 by 64 grid connects anchors that share two or more signal nets. It avoids large parts and estimates one via per net at each end. Plane strips use whole cells inside the outline, clear of cutouts and keepouts. They exclude nets that end in `_SENSE` or `_EN`. If no layer has type power, the draft uses the first inner layer or the bottom layer. All coordinates are in micrometres with positive Y down. The reader rebuilds the items and checks their IDs, geometry, board SHA-256, obstacle fingerprint and optional DSN SHA-256. The CLI requires the export for a route. The review file records decisions. It does not authenticate the reviewer. |
| `block_floorplan` | Interactive functional-block floorplan editor, advisory area estimator, reference-circuit matcher, and private-copy placement and route preview engine (`include/kr/block_floorplan.hpp`, `src/block_floorplan.cpp`; plan item 428). Loads `--floorplan-out` JSON, splits and joins groups, estimates block area and shape separately from hard constraints (`estimate_only = true`), guards drag and resize edits against locked parts, outlines, cutouts, keepouts and placement rule areas, reports exact Item 388 template sources and every pin or net deviation without accepting a wrong pin map, runs placement and route previews on private copies, and saves or reloads selected groups deterministically. |
| `floorplan_signals` | `include/kr/floorplan_signals.hpp` and `src/floorplan_signals.cpp` group shared signal nets by pair of input part indices (item 349). The bus clusters of each pair give separate buses. Other shared signals form one more bus per pair. Only electrical copper pads enter package extents, group positions, pin lists and power pin checks. Region roles, rail names and power pin types exclude supply nets. The report and SVG use the same groups. These groups add no placement cost. |
| `ai_ambient_coach` | CG-3. `src/ai_ambient_coach.cpp` ranks local conflict predictions and verified findings for the active view, attaches Project Memory notes and respects board and geometry dismissals. On selection it explains the rule with local citations and offers a board-bound fix preview. |
| `ai_routability` | Item 627. [Local pre-route estimates](#local-pre-route-estimates) from `include/kr/ai_routability.hpp` and `src/ai_routability.cpp`. Only an explicit caller trains or queries the models. |
| `ai_routing_guidance` | Item 774. [Routing guidance and ghost moves](#routing-guidance-and-ghost-moves) in `include/kr/ai_routing_guidance.hpp` and `src/ai_routing_guidance.cpp` rank nets, weight cells and preview legal changes to a placed board. |
| `floorplan_svg` | Read-only preview of the input board (`src/floorplan_svg.cpp`). The placement loop and the preview use the same current, part power and region calculations. The renderer joins parts by input index and converts Y-up fences to Y-down board coordinates. |
| `unrouted_explain` | `include/kr/unrouted_explain.hpp` and `src/unrouted_explain.cpp` build scoped unroutability explanations from bounded window models (plan item 130) and bare-board obstacle attributions (plan item 229). For each open connection, the report gives the minimal UNSAT core nets, the contended cells, tracks, and vias with layer and micrometre coordinates, the window bounds, and the candidate counts per net. When no window core exists, the report gives an explicit reason. Bounded cores state `no solution among K candidates in this window`. The report states `no path` only after an obstacle-only bare-board proof. For each bare-board proof, `explain_bare_board_obstacles()` in `src/router_repair.cpp` finds an inclusion-minimal set of static objects or rules whose removal opens a bare-board path and classifies each object as `same_part_pad`, `other_part_pad`, `keepout`, `hole`, `board_edge`, `via_rule` or `layer_limit`. |
| `unrouted_explain_pool` | `src/unrouted_explain_pool.cpp` runs pad searches with private worker marks and merges the results in net order. `include/kr/unrouted_explain_pool.hpp` describes batches of equal search windows. |
| `region_infer` | Deterministic functional-region & net classification, hierarchical/hypergraph clustering, and placement weight/constraint synthesis (`include/kr/region_infer.hpp`, `src/region_infer.cpp`; plan item 47, PR 1 of 2): self-contained netlist/hierarchy model plus read-only `KiCadPcb` adapter, rail-aligned net-role classification (`power_rail`, `ground_rail`, `switching_node`, `clock_or_high_speed`, `analog_or_rf`, `control_or_enable`, `digital_signal`), 4-tier cascade (floorplan hints → KiCad `(group ...)` → multi-sheet hierarchy → deterministic Louvain modularity clustering with decoupling-cap and pull-resistor attachment), smooth evidence-based `RegionKind` inference (`power`, `digital`, `analog_rf`, `mixed`, `other` with Decision 36 `other_parts` accounting), `PlacementRuleSet` synthesis (`keep_away`, signal-flow `adjacency`, cohesion/thermal/escape/switching-loop weights), and locale-independent JSON reporting. Item 335 keeps the type of each pair when a floorplan distance takes priority. After placement, `place_route_loop` records the four settings and the minimum gap between courtyard boxes in `PlacerSpacingReport`. |
| `ai_provenance_ledger` | Item 738. `src/ai_provenance_ledger.cpp` checks each claim against local solver records and board-bound datasheet pages, reports network isolation and exports the chained review history. Retain the entry count and head digest separately to detect tail removal. |
| `ai_npu` | Item 641. `include/kr/ai_npu.hpp` and `src/ai_npu.cpp` inventory Linux accelerator nodes and Windows ComputeAccelerator devices. The selector checks each approved provider separately. |
| `ai_moe_offload_planner` | Item 769. `include/kr/ai_moe_offload_planner.hpp` and `src/ai_moe_offload_planner.cpp` select an offline model tier, reserve renderer and OS memory, and compute the minimum whole-layer expert spill. The two launch argument lists are alternatives. The token rate is a weight-bandwidth bound, never a measurement. |
| `ai_device_select` | Item 622. `include/kr/ai_device_select.hpp` and `src/ai_device_select.cpp` check local AI devices against the CPU before use. See the startup procedure below. |
| `ai_flm_npu_provider` | Item 791. `include/kr/ai_flm_npu_provider.hpp` and `src/ai_flm_npu_provider.cpp` provide an optional AMD-signed FastFlowLM (`flm`) loopback-only (`127.0.0.1`) XDNA2 NPU local LLM provider with WinVerifyTrust publisher checks, strict grammar/citation validation, and a roofline backend selector across discrete GPU, Apple Metal, XDNA2 NPU, integrated Vulkan, and CPU. |
| `local_ai_model_manager` | Item 733. `src/local_ai_model_manager.cpp` recommends a tier from local hardware, checks signed Model Packs and file digests, and runs three offline probes before atomically switching the active pack. |
| `gui_local_ai_panel` | Item 754. `src/gui_local_ai_panel.cpp` and `include/kr/gui_local_ai_panel.hpp` connect the desktop setup sheet and copilot to local pack checks, board queries, evidence, project PDFs, canvas hints and visual review. The panel indexes a live revision and shows selected pad, net, layer, peers and rule sources before inference. Stop or Esc cancels the current turn. Board replacement or close discards its evidence. A DFM-only hygiene preview cannot approve a repair while DRC, ERC or SI checks are missing. Items 777b and 781a add project datasheet indexing, cited page previews and regeneration. The pack sheet separates the four-tier memory budget and a 4096-token GQA estimate from worker capabilities. Only a trusted host can supply parity evidence, apply a runtime plan or report slot residency. |
| `order_file_gate` | Item 789. `include/kr/order_file_gate.hpp` and `src/order_file_gate.cpp` bind per-file fabrication and assembly order approvals to exact reviewed SHA-256 bytes, diff against prior signed/unsigned manifests without inheriting approvals, detect live on-disk hash drift, and export verified approved directories or stored ZIP packages with a canonical `order-approval-manifest.json`. |
| `gui_order_check_panel` | Item 789. `include/kr/gui_order_check_panel.hpp` and `src/gui_order_check_panel.cpp` render the interactive ImGui Order File Check and Approval Gate panel (file inventory, category/change badges, 1024-byte header preview, release diff, per-file checkboxes, live drift refresh, and gated package export), hosted from `src/gui_app.cpp`. |
| `gui_multiboard_systems_page` | Item 788. `include/kr/gui_multiboard_systems_page.hpp` and `src/gui_multiboard_systems_page.cpp` provide the Multi-Board Systems workspace (board manifest SHA-256 revision status, connector mate alignment and clearance audits, interactive 3D exploded/ghost/cutaway assembly frame, cross-board continuity matrix, and revision-bound ECO preview/apply/undo), hosted from `src/gui_app.cpp`. |
| `gui_onboarding_wizard` | Item 790. `include/kr/gui_onboarding_wizard.hpp` and `src/gui_onboarding_wizard.cpp` provide the offline 3-step First-Run Onboarding Wizard (local toolchain/AI hardware probes, project open/import/starter selection, KiCad 10 IPC registration, and compact offline stdio MCP config snippet generation), re-openable anytime from `src/gui_app.cpp`. |
| `enclosure_code_mode` | Item 784. `include/kr/enclosure_code_mode.hpp` and `src/enclosure_code_mode.cpp` provide the deterministic sandboxed Code-Mode parametric 3D solid CAD enclosure DSL (live PCB outline/mounting-hole/connector bindings, boolean operations, closed-manifold and wall-thickness verification, and STEP/STL/3MF solid export). |
| `live_pcb_canvas` | Item 867. `include/kr/live_pcb_canvas.hpp` and `src/live_pcb_canvas.cpp` share one camera and selection across both projections. Enclosure Studio uses `include/kr/canvas_3d_collision.hpp` and `src/canvas_3d_collision.cpp` for local models, drag checks, folds and IDX review. See [Live PCB and MCAD](#live-pcb-and-mcad). |
| `gui_enclosure_studio` | Item 784. `include/kr/gui_enclosure_studio.hpp` and `src/gui_enclosure_studio.cpp` render the embedded ImGui 3D Enclosure CAD Studio (script editor, presets, shaded/wireframe orbit preview, live board-revision rebuild, and manifold-gated export), hosted from `src/gui_app.cpp`. |
| `gui_fast_placement_panel` | Item 786. `include/kr/gui_fast_placement_panel.hpp` and `src/gui_fast_placement_panel.cpp` implement the deterministic Pin Key Parts & Auto-Place Rest controller and ImGui panel (suggested pins, InteractiveFast/Balanced/HighQuality presets, before/after courtyard/HPWL/target/silkscreen metrics, preview/apply/undo/revert), hosted from `src/gui_app.cpp`. |
| `easyeda_project_converter` | Item 783. `include/kr/easyeda_project_converter.hpp`, `src/easyeda_project_converter.cpp`, and `tools/easyeda_to_kicad.py` perform offline EasyEDA Standard and EasyEDA Pro (`.epro`) full-project conversion to KiCad 10 (multi-sheet `.kicad_sch`, `.kicad_pcb`, `.kicad_pro`, local `.kicad_sym`/`.pretty/` libraries, pin-net isomorphism verification, and post-import `kicad-cli` ERC/DRC cleanup checklist). |
| `studio_gpu_path_tracer` | Item 782. `include/kr/studio_gpu_path_tracer.hpp`, `src/studio_gpu_path_tracer.cpp`, and `src/studio_gpu_path_tracer_metal.mm` implement the shared-material Studio GPU/Metal compute and deterministic CPU reference path-tracing backend with STEP/VRML mesh instancing and extruded fallbacks, paired with the opt-in authenticated localhost/LAN thin-client hub in `tools/studio_render_hub.py`. |
| `gui_schematic_subsheet_nav` | Item 787. `include/kr/gui_schematic_subsheet_nav.hpp` and `src/gui_schematic_subsheet_nav.cpp` provide instance-aware hierarchical sub-sheet block hit-testing, double-click drill-down, clickable breadcrumb and back/forward/parent navigation, and reversible sub-sheet creation, resize, and pin-sync transactions, integrated into `src/gui_schematic_view.cpp`. |
| `gui_ai_worker` | Item 761. `src/gui_ai_worker.cpp` and `src/gui_ai_worker.hpp` own one sandboxed native worker session. The desktop probes the worker beside the GUI before displaying its locality badge. `KR_AI_WORKER_PATH` overrides that location. Use `KR_AI_TRUSTED_KEY` at configure time or select a trusted Ed25519 PEM public key named `key_id.pub` in Setup for this session. OpenSSL Crypto verifies the signature before the registry checks payloads and the release and evaluation gates. Catalog manifests and their payloads live under `local-ai/catalog` beside the GUI preferences. Experimental packs require explicit opt-in. Chat requires a qualified text pack and two successful generations on the loaded model. A fixture or score-only pack cannot enable chat. The host refreshes slot zero when the board digest or prefix bytes change and streams the selected context and question separately. |
| `gui_ai_engineering` | Item 761. `src/gui_ai_engineering.cpp` and `src/gui_ai_engineering.hpp` bind the five spatial tools to the active revision. Select the component or signal on the board. Set the remaining circuit inputs and reference plane under Circuit and reference layers. A missing selection, ambiguous endpoints or an unknown signal layer blocks the corresponding measurement. Layer indices start at zero. The model may request one named, read-only observation per turn. A red-team check without evidence remains unassessed. Unblock trials use the local KiCad CLI to refill and check private copies. The current candidate is a straight back-layer bridge between two aligned pads. A paired insertion uses user-entered part data and remains staged in memory for review. It does not write schematic or PCB files. Watch checks board snapshots after a debounce and discards stale passes. Placement cards stage a single revision-bound footprint edit. They leave tracks fixed. Review export verifies the dossier before writing a new folder. |
| `ai_project_memory` | Item 737. `include/kr/ai_project_memory.hpp` and `src/ai_project_memory.cpp` bind page-cited facts to fitted parts by exact MPN and verify the local PDF digest before retrieval. The project’s `.hyperroute-memory.json` stores those facts, approved decisions, ECO history and constraints. Queries rank exact anchors first, flag changed references and nets, and report missing sheets. |
| `ai_native_runtime` | CG-1. `include/kr/ai_native_runtime.hpp` and `src/ai_native_runtime.cpp` gate local GGUF and ONNX worker startup on supervisor attestation, derive token masks and GBNF from the same schema, and keep revision-bound KV snapshots and greedy draft verification statistics per worker. |
| `ai_hrpack_bundle` | CG-2. `include/kr/ai_hrpack_bundle.hpp` and `src/ai_hrpack_bundle.cpp` package local files in signed HRPK0001 archives. The importer checks the trusted Ed25519 callback and SHA-256 digests before publishing a staged directory. Offline transfers resume from a chunk bitmap. The Local AI comparator pairs board probes by family and applies the item 634 regression gate before recommending a pack. |
| `ai_first_run_qa` | Item 760. `include/kr/ai_first_run_qa.hpp` and `src/ai_first_run_qa.cpp` run offline first-use probes for discrete GPU, Apple silicon and CPU profiles. The JSON and HTML scorecards require setup, cache timing, grounded answers, reversible fixes, abstention and sandbox evidence on all three. |
| `ai_kv_quant_planner` | Item 767. `include/kr/ai_kv_quant_planner.hpp` and `src/ai_kv_quant_planner.cpp` budget the local KV cache after weights, runtime and viewport reserves. The caller supplies paired offline probes for the item 634 precision check and must verify Q4 before use. |
| `gpu_capability` | The workloads that a GPU can do, the result class of each (A to D), the variants, and the rule that selects one (`include/kr/gpu_capability.hpp`, `src/gpu_capability.cpp`; plan item 210). `include/kr/gpu_device.hpp` has the capability flags that cross the module boundary. This code needs no GPU SDK. The route report writes its `gpu` object in each build. |
| `gpu_mis` | Item 83. `include/kr/gpu_mis.hpp` and `src/gpu_mis.cpp` define the conflict graph, fixed-point scores, and maximal independent set (MIS). With `--gpu-mis`, `src/router_negotiate.cpp` compares new and previous routes in wide batches. The optional HIP backend (`src/gpu_mis_hip.hpp`, `src/gpu_mis_hip.hip`) selects a discrete `gfx1201` adapter by capability. It checks the time after each dispatch. The CPU rejects incorrect scores and proposals that change its priority order. The exact clearance check still applies to the final routes. |
| `gpu_bga_escape` | The CPU generates synthetic carriers, escape candidates (`CERT`) and layer assignments (`GAP-LA`) in `include/kr/gpu_bga_escape.hpp` and `src/gpu_bga_escape.cpp` (item 84). The optional `KR_GPU2_SCREEN` target uses `experiments/gpu_bga/screen.cpp`, `scores.hpp` and `scores.hip` on the RX 9070 XT. The CPU checks each fixed-point score before it applies live costs, resolves ties and checks copper. `connections.hpp` groups the balls by exit side and signal layer on the large synthetic carrier. It connects adjacent arrays and routes the outside tracks. `check.py` checks the paired boards and the connected carrier with KiCad 10.0.9. With `--gpu-escape-macros`, `src/router_escape.cpp` uses the certified exits and assigned layers as preferences for the first search pass. The macros cannot add copper. `include/kr/bga_cost.hpp` supplies saturated integer arithmetic for both processors. `KR_GPU_ESCAPE_MACROS` enables HIP. The router selects a discrete `gfx1201` device by compute units, memory and PCI address. It uses CPU scores if the device or a dispatch fails. Each dispatch has at most 65,536 rows. The host checks the two-second limit after synchronization. |
| `thermal_placement` | Thermal-aware placement term (`include/kr/thermal_placement.hpp`, `src/thermal_placement.cpp`; plan item 48 / Step T7): unit-heat impulse-response thermal kernel (`ThermalPlacementKernel`) built from `thermal_dc`'s `solve_thermal_steady()` under the ranking-only pessimistic still-air film coefficient (`5.0 W/(m²·K)`) with existing pours or stated per-layer copper fill fractions, deterministic `1t == Nt` 2D superposition (`evaluate_thermal_superposition()`), periodic full-3D solver residual correction (`FullSolveCorrection`), hard-constraint-preserving thermal refinement (`place_board_with_thermals()`) with exact zero-power delegation to `place_board()`, thermal-weight trade-off sweep, and 20-candidate Spearman rank correlation benchmark. With `empirical_green`, the full solver excludes cells outside the outline and in cutouts. The kernel samples one source per occupied tile on each outer layer of a 4 × 4 partition. It interpolates the difference from the free field and adds the zero-load field once. |
| `place_route_loop` | Closed-loop place-route-solve-verify orchestrator over real routed copper and stackup-weight current sizing (`include/kr/place_route_loop.hpp`, `src/place_route_loop.cpp`; plan item 49, PR 1 of 2; standalone `run_place_only` for `--place-only` in item 178; editable floorplan export `export_floorplan` for `--floorplan-out` in item 347; KiCad placement rule areas as block regions in item 348 via `--rule-areas off|soft|hard` with floorplan priority, polygon/side constraints, duplicate/empty/undersized notes, and `outside_parts` matching KiCad 10 `insideArea`): deterministic KiCad/placement/router/thermal-DC bridge, lossless combined pose and copper `.kicad_pcb` write-back, per-layer copper-weight width sizing and post-route real-copper segment/via/min-cut ampacity and IR-drop verification (`check_routed_copper_currents`), bounded closed loop (`run_place_route_verify_loop`) with surgical widen-and-reroute-first then real-copper-feedback thermal re-placement correction, baseline comparisons (designer and non-thermal placement), and locale-independent JSON reporting with mandatory simulated-temperature disclosure. Item 352 keys part state, thermal maps and write-back moves by footprint UUID or deterministic fallback key, reports fallback keys in `identity_notes`, and ignores ambiguous shared-reference floorplan, heat and current rules with their conflicting UUIDs in `ambiguous_rules`. |
| Thermal placement checks | Item 179. The ranking sampler in `src/thermal_placement.cpp` restores the last legal pose after each rejected move. The placement loop in `src/place_route_loop.cpp` routes ordinary fully rounded rectangular pads as ovals so a track cannot land in an empty corner. Other routing callers retain the original pad envelopes. Each failed copper check reports its own shortfall in amperes, degrees, millivolts or counts. The [validation study](../bench/sweeps/2026-12-29_item179-thermal-placement/README.md) uses `study.cpp` for both solvers and the loop, then `run.py` for the independent rank calculation, KiCad refill and capacity checks. |
| `preflight` | `src/preflight.cpp` and `src/preflight.hpp` check a native board, its placement data and companion rules, and detect KiCad editor lock files (`preflight.editor-lock`). Each fault has a stable code and an object. |
| `field_mesh` | `include/kr/field_mesh.hpp` and `src/field_mesh.cpp` (item 538) check the board contacts and the port terminals before a field calculation. See the field mesh preview below. |
| `fdtd_checkpoint` | `include/kr/fdtd_checkpoint.hpp` and `src/fdtd_checkpoint.cpp` (item 545) inspect field samples in board coordinates and save and resume local CPU runs. |
| `fdtd_port` | `include/kr/fdtd_port.hpp` and `src/fdtd_port.cpp` (item 540) measure reflection at a vertical gap. |
| `fdtd_discontinuity_extract` | `include/kr/fdtd_discontinuity_extract.hpp` and `src/fdtd_discontinuity_extract.cpp` compare native board launches with a straight line. They use `include/kr/fdtd_multiport_tdr.hpp` and `src/fdtd_multiport_tdr.cpp` for the port matrix, passivity checks and Touchstone output. |
| `fdtd_accel` | `include/kr/fdtd_accel.hpp`, `src/fdtd_kernel.hpp` and `src/fdtd_accel.cpp` (item 546) compare AVX2, SSE2 and Arm64 NEON planes with the scalar solver. Optional GPU kernels use HIP, Vulkan (`experiments/native_gpu/fdtd_yee.comp`) or Metal (`src/fdtd_metal.mm` and `experiments/native_gpu/fdtd_yee.metal`). See the [CPU and AMD tests](../bench/sweeps/2026-12-28_item546-fdtd-kernels/README.md) and [M5 Max tests](../bench/sweeps/2026-12-29_item546-m5max-neon-metal/README.md). |
| `fdtd_uncertainty` | `include/kr/fdtd_uncertainty.hpp` and `src/fdtd_uncertainty.cpp` (item 541) compare paired RF coupons and keep mesh spread separate from VNA error. |
| `fdtd_multiport_tdr` | `include/kr/fdtd_multiport_tdr.hpp` and `src/fdtd_multiport_tdr.cpp` (item 542) extract terminated port matrices, check coupling, export Touchstone and locate reflections. |
| `fdtd_radiation` | `include/kr/fdtd_radiation.hpp` and `src/fdtd_radiation.cpp` (item 543) compare the far field with the power through a closed surface in air. |
| `mimo_coexistence` | Item 718. `include/kr/mimo_coexistence.hpp` and `src/mimo_coexistence.cpp` analyse two to four ports in one solved hardware state per frequency. `MimoAnalyzer` uses the multiport S matrix for directional isolation and sampled TARC. ECC and MEG require coherent embedded complex fields on a common spherical grid and an explicit angular and polarisation model. Scalar intensity alone leaves them unresolved. Spacing, polarisation axes, keepouts and return paths are layout screens. `CoexistenceAuditor` checks simultaneous carriers, wideband noise, harmonics and two-tone IM3 at the receiver input. Both write JSON and offline HTML. The budgets need separate receiver tests to confirm desensitisation. See `tests/test_mimo_coexistence.cpp`. |
| `fdtd_matching` | `include/kr/fdtd_matching.hpp` and `src/fdtd_matching.cpp` (item 544) rank matching parts with paired solves and check the parallel RC reflection bound. |
| `specialty_power_rf` | Item 809. `include/kr/specialty_power_rf.hpp` and `src/specialty_power_rf.cpp` calculate cell limits, SIMO rail droop, thermoelectric heat flow and UHF RFID range. See [specialty inputs](#specialty-inputs). |
| `rf_matching_synth` | `include/kr/rf_matching_synth.hpp` and `src/rf_matching_synth.cpp` transfer VNA measurements to the antenna plane and select a lumped network (item 712). `tests/test_rf_matching_synth.cpp` checks the recovered loads, power balance, stocked parts, tolerances and patch. |
| `antenna_coopt` | `include/kr/antenna_coopt.hpp` and `src/antenna_coopt.cpp` search radiator dimensions and matching populations on one fixed host. See [multi-band and pulse screening](#multi-band-and-pulse-screening-item-715) and `tests/test_antenna_coopt.cpp`. |
| `fdtd_cpu` | `include/kr/fdtd_cpu.hpp` and `src/fdtd_cpu.cpp` (item 539) advance the electric and magnetic fields on the CPU. |
| `zone_fill_check` | `include/kr/zone_fill_check.hpp` and `src/zone_fill_check.cpp` (plan item 325) check saved KiCad zone fills before fill-dependent calculations (`--dc-cases`, `--audit-board` including `V_min` sign-off, `--inspect-diff-pair`, and `--inspect-channel`). The module uses exact 64-bit integer geometry (`kr::exact`) in half-nanometre units with Y-strip ray-casting and 2D edge-bucket indexing to detect saved fills that touch or overlap copper of another net (tracks, arcs, vias, exact pad shapes, and other fills) while respecting same-net copper, keepouts, net ties, and unused-layer pad removal, reports unfilled zone layers as warnings, and records the check result and its limitations in JSON. |
| `zone_void_audit` | `include/kr/zone_void_audit.hpp` and `src/zone_void_audit.cpp` (item 601) measure missing and excess void area for each signal object on a verified reference layer. |
| `zone_signature` | `include/kr/zone_signature.hpp` and `src/zone_signature.cpp` (plan item 198) compute a canonical multilayer zone-family semantic signature per net and compare boards for dropped copper layers, priority changes, pad-connect mode changes, fill-setting changes, outline changes, and post-refill filled-copper or pad-contact drift. |
| `input_referee` | `include/kr/input_referee.hpp`, `include/kr/referee_codes.hpp` (the refusal codes) and `src/input_referee.cpp` (plan item 186, extended in item 198) parse a reference `.kicad_pcb` and a candidate `.kicad_pcb` independently. The module checks component references, copper layers, 2D rigid pad poses, pad shapes, corner radii, drills, plating, copper layer masks, courtyards, locked poses, top-only assembly rules, outlines, cutouts, net partitions with optional ECO swap files, and multilayer zone-family semantic signatures. |
| `board_workflow_checks` | `include/kr/board_workflow_checks.hpp` and `src/board_workflow_checks.cpp` implement plan item 126 board workflow checks and thermal/DC via-plating additions: soldered-lead PTH conductance, via-kind and bore-fill barrel conduction, return-current density beneath sensitive parts, `2 oz` copper advisories, spoke-ampacity solid pad upgrades, configurable stitching clearances, foreign-pour via-piercing counts and costs, decoupling capacitor orientation, IMU spacing to buck inductors and high-current copper, opposite-side PTH pad overlap checks with allow-lists, KiCad DRC zone-to-nearest-pad localization, and joined power-net thin-run listing with sole-path flags. |
| `name_hint` | `src/name_hint.hpp` suggests one unique name for an unknown CLI option, routing plan key, floorplan key or DC case field. |
| `gate_loop` | `include/kr/gate_loop.hpp` and `src/gate_loop.cpp` identify gate drives, including those with a series resistor. They build a guide from the return copper and check each loop on the refilled board. The audit uses the connected path between the source and the driver return. |
| `constraint_workbook` | Item 654. `include/kr/constraint_workbook.hpp` and `src/constraint_workbook.cpp` stage [class and clearance edits](#constraint-workbook-item-654) against a board snapshot. `tests/test_constraint_workbook.cpp` checks the transaction and its copper impact. |
| `rule_formula` | Item 599. `include/kr/rule_formula.hpp` and `src/rule_formula.cpp` evaluate a [local table of design limits](#design-limits-from-formulas-item-599). The caller supplies native floors separately. |
| `rule_coverage` | `include/kr/rule_coverage.hpp` and `src/rule_coverage.cpp` check `.kicad_pro` net-class rules, `.kicad_dru` net, net-class, and differential-pair selectors (plan item 187), and footprint or pad local `(clearance ...)` overrides that a standard Specctra DSN cannot carry (`preflight.dsn-clearance-override`, plan item 235). The analyzer counts matched board nets, finds shadowed patterns and unused net classes, and reports exact sorted slash near-match candidates without modifying project rules. |
| `kicad_rule_support` | `include/kr/kicad_rule_support.hpp` and `src/kicad_rule_support.cpp` hold the one table of KiCad 10 custom rule types and the stages that apply them: placement, routing and audit (plan item 351). `analyze_kicad_rules` gives the state of each rule of a `.kicad_dru` file for a job. The placement, routing and audit reports use it. `placement_rule_uses` (`src/placement_rules.cpp`) gives the result for the two gap types of item 332. A change that makes a stage apply a type must change the cell of that type and stage. The placement loop recompiles the rule engine after each placement. The KiCad cross-format path compiles from the same board and rule text that it loaded. The search radius includes both drill distances before the exact checks (item 374). |
| `board_measure` | Item 427 (`include/kr/board_measure.hpp`, `src/board_measure.cpp`). Both views use the same board coordinates. The tool snaps to points, pad and track edges, outline segments, board faces and model triangles. It gives the signed offsets, point distance and minimum gap. It uses Item 247 for air clearance on a common face and for the surface path. It keeps the path in micrometres and shows distances and limits in mm, mil or um. A missing model or an unsupported surface cannot give a pass. |
| `insulation` | `include/kr/insulation.hpp`, `src/insulation.cpp`, `src/insulation_surface.hpp` and `src/insulation_surface.cpp` read the insulation records that the user supplies for each pair of voltage domains (plan items 246 and 247). The audit checks straight air distance on each outer face separately from the shortest surface creepage path around qualifying `Edge.Cuts` slots, cutouts, unplated holes (`>= min_slot_width_mm`) and board edges (using board thickness for opposite faces). Slots narrower than `min_slot_width_mm` give no credit and are bridged straight across. Every failure returns path waypoints and draws the path on the item 170 SVG board picture (`src/finding_witness.cpp`). Uncovered board geometries and unmeasured or intermediate copper refuse a pass (`unknown`). |
| Inter-layer insulation | Item 864. `include/kr/insulation_3d_z.hpp` defines the copper features and the XYZ measurements. `src/insulation_3d_z.cpp` checks the stack and measures the gap between facing copper surfaces. It uses lines and circular arcs for the distance and the overlap area. The board audit and the live insulation check use the same function. See `tests/test_insulation_3d_z.cpp`. |
| Surface distance during routing | For item 249, `src/router_search.cpp` exports the candidate and the live routes from the current repair overlay or route before a path joins the tree. `src/router_surface.hpp` and `src/router_surface.cpp` assign tracks and through vias to their actual copper layers and voltage domains. `src/insulation.cpp` adds these shapes to the pad groups before it checks every pair, including indirect paths. The CLI checks the result, the rounded session and the native copper before the first write. |
| Conductive hardware | `src/insulation.cpp` uses the assembly function `is_mounting_hole_placement_pad` and the footprint property `ConductiveHardware` (item 251). It adds the position tolerance to each envelope. Both distance checks use the result. Each unknown potential has a separate conductor group for the path calculation. |
| `insulation_construction` | `include/kr/insulation_construction.hpp` and `src/insulation_construction.cpp` record the board and pair construction (`outer_surface`, `inner_layer`, `coating_type` and `qualifying_document`) and evaluate coating credit (plan item 250). Ordinary solder mask and an unqualified coating receive zero credit. A reduced distance applies only when a qualified construction names its qualifying document and the user supplies the reduced value. |
| `isolation_slots` | `include/kr/isolation_slots.hpp` and `src/isolation_slots.cpp` check each slot on a copy of the surface model (item 253). The audit uses the copper on all layers and the air and surface solvers of item 247. Each alternative applies to one pair. The original board and verdict stay the same. |
| `copper_overlap` | `include/kr/copper_overlap.hpp` and `src/copper_overlap.cpp` estimate the parallel-plate capacitance between overlapping copper (tracks, arcs, pads, vias and filled zones) of named net pairs on different layers (plan item 252). The user marks nets as `switching`, `quiet` or `driven_shield` and sets pair limits in pF via `--copper-overlap` or the `copper_overlap` routing plan object. Intermediate-layer copper intercepts vertical parallel-plate field lines, missing stackup thickness or `epsilon_r` gives `unknown`, and marked switching or paired nets are exempt from reference-plane coverage demands so added ground copper never improves the audit score. |
| `cli` | Argument parsing, safe output, JSON report. `main.cpp` calls `run_cli` after Windows path conversion. |
| `doctor` | `src/doctor.cpp` and `src/doctor.hpp` check the allocator, CPU topology, build, SIMD, GPU, KiCad and IPC environment. The CLI selects this command before it processes paths. Text and JSON use the same checks in the same order. |
| `tools/hrpack_registry.py` | Item 759. The publisher signs HRPK0001 manifests and a sequence-numbered catalog with Ed25519. An operator supplies trusted public keys separately. The CLI verifies USB or LAN mirrors, resumes explicit HTTP(S) installs by SHA-256 chunk and switches the active archive in a private store only after full verification. It runs no model code. |
| Local AI hardware QA | Item 766. `tools/ai_e2e_hardware_qa.py` runs six offline gates against the native worker and a signed model pack, then writes JSON and HTML sign-off reports. Its release check verifies worker placement and permissions, excludes weights and optionally checks a pinned publisher key and runs a sandboxed smoke test. |
| IPC plugin API | `tools/check_kipy.py` checks the calls in `kicad_plugin/hyperroute_ipc/hr_kicad.py` on request. The plugin interpreter checks signatures, properties, message descriptors and enum values without a connection to KiCad. The parent process reports only known member names, result codes and the package version. `tools/ipc_headless_check.py` checks the live editor separately. |
| `gui_options` | Headless desktop GUI option model (`include/kr/gui_options.hpp`, `src/gui_options.cpp`). Catalogs all CLI options parsed by `src/cli.cpp` with typed metadata, 10 workspace categories, 6 quick presets, fuzzy search, validation rules, exact CLI argument generation and parsing, and strict versioned JSON preset persistence. Always compiled in `kr_core` and verified against `src/cli.cpp` by `tests/test_gui_model.cpp` and `tests/python/test_gui_options.py`. |
| `complete_route.cpp`, `complete_route.hpp`, `file_set.hpp` | Item 491. The CLI records pad groups before routing. It reloads the session and checks native pad partitions and violation identities. The shared file writer in `gui_document.cpp` checks the old bytes and keeps backups until all replacements pass. |
| `project_view_only` | Item 907. `include/kr/project_view_only.hpp` and `src/project_view_only.cpp` check the project directory before a change. The board and schematic editors check the source and the destination. The CLI checks arguments before dispatch and checks job requests after the directory change. Only inspection commands can run with the lock. |
| `viewport_rotation` | Item 907. `src/viewport_rotation.cpp` maps board points to pixels about the camera centre. It uses the inverse angle for selection and pan. `src/gui_viewport.hpp` supplies the angle field, grid, ruler and reset key for Local Board and Quick Start. The grid uses the bounds of all four corners. |
| `gui_pcb` | `include/kr/gui_pcb.hpp` and `src/gui_pcb.cpp` convert a document revision to board shapes for the 2D canvas. The canvas and the inspector use one coordinate transform and one list of visible objects. The inspector checks the part layer before preview and acceptance. It changes only the Value atom through `GuiDocument`. The tests in `tests/test_gui_document.cpp` use the model without a display. |
| `gui_board_search` | `src/gui_board_search.hpp` and `src/gui_board_search.cpp` build and query the index on one worker from the accepted, immutable document snapshot. Each keystroke cancels the last query. The Local board pane in `src/gui_app.cpp` shows only the current page. It checks the page and document revision again before focusing the object by identity in the canvas and inspector. Use filters such as `cat:pin layer:F.Cu net:GND x:0mm..25mm y:0mil..500mil`. Rules without geometry appear in the inspector. `tests/test_gui_board_search.cpp` checks this flow. The 100 ms p95 target still needs an exclusive StudyPC run on all 29 boards under M2. |
| `board_search` | `include/kr/board_search.hpp` and `src/board_search.cpp` build one immutable local search index per board revision in memory (plan item 418). The index stores parts, references, values, manufacturer part numbers, footprints, nets, pins, rules, coordinates, and audit results without file reads. Queries combine category, layer, net, and coordinate filters in millimetres or mils, break ties by object identity, cancel earlier queries through an atomic generation counter, and reject stale-revision selections. `tests/test_board_search.cpp` checks exact parity against a full linear scan across all categories. |
| `scene_2d` | `include/kr/scene_2d.hpp` and `src/scene_2d.cpp` define the [HR2D format](SCENE_2D.md), the writer and the desktop reader. The live page includes the browser reader from `src/scene_2d_js.cpp`. Both readers check the packet before display. Each view applies opacity once per layer. Only the native model supplies data for edits and clearance checks. |
| `scene_worker` | Item 417 (`include/kr/scene_worker.hpp`, `src/scene_worker.cpp`). Builds 3D board geometry and executes offscreen draws on a dedicated worker thread with a separate graphics context. Uses a bounded superseding queue, explicit GPU completion fences, and tracked texture slot states (`Free`, `Rendering`, `ReadyForUi`, `InUseByUi`, `Retiring`). Discards stale frames and picks by board revision, emits unified 2D/3D inspector selection identities, and stops the worker before device release. |
| `studio_render` | Item 442 (`include/kr/studio_render.hpp`, `src/studio_render.cpp`). Give the studio thread the geometry from a frame lease. Release the lease so the interactive view can use the texture again. A new request cancels the old job. The CPU path tracer uses the copper heights and shapes from the scene worker. It uses the part bounds for bodies and treats references that start with SH or RF as metal shields. All eight cameras use the same board coordinates as the 1 mm grid. Read immutable frames and the sample count with `progress()`. If the GPU stops, the CPU starts at zero samples. If OIDN is unavailable, the local filter preserves edges. Call `write_studio_still` off the interface thread to save the final image with the shared PNG writer (`src/gui_png.cpp`) and a JSON record. |
| `project_resources` | Item 603. `include/kr/project_resources.hpp` and `src/project_resources.cpp` check the files and embedded data that a project needs after an offline transfer. See "Offline project transfer". |
| `scene_asset_cache` | Item 453 (`include/kr/scene_asset_cache.hpp`, `src/scene_asset_cache.cpp`). A worker supplies the component or sheet instance ID, all relative file paths, the transform, the board datum and thickness, and the exporter version. The cache checks each path in the approved directory. It uses SHA-256 for each file and a separate value for a failed read. It keeps the geometry and object links together. Copper stays outside the cache. Workers share one export per key and revision. A new revision cancels pending work. A file change removes all dependent entries when the worker checks the file or calls `refresh()`. The cache removes complete entries in first-request order to keep the keys and data within the byte limit. The limit excludes temporary input files in memory, active jobs and copies that callers keep. |
| `coedit_coordinator` | `include/kr/coedit_coordinator.hpp` and `src/coedit_coordinator.cpp` coordinate UUID and region leases, keep undo groups per actor and recover pending and confirmed batches from a checkout-local journal. |
| `collab_oplog` | Item 695. `include/kr/collab_oplog.hpp` and `src/collab_oplog.cpp` exchange causal layout edits between peers, quarantine conflicts and replay the board after a partition. |
| `step_mesh_solder` | Item 517 (`include/kr/step_mesh_solder.hpp`, `src/step_mesh_solder.cpp`). Builds instanced display meshes with face-local normals and camera focus refinement. Keeps optional illustrative solder for matched two-pad SMD resistors and capacitors separate from source geometry. |
| `native_shell` | Item 518. `include/kr/native_shell.hpp` and `src/native_shell.cpp` specify the native frame and top toolbar for AppKit and SwiftUI, WinUI 3 and Win32, and Qt 6. The shell reads the document, options and theme from the GUI models. It keeps at least 480 pt for the canvas when space permits. Each side pane uses 180 to 480 pt and a 1 pt divider. The host stores the version 1 JSON record in user preferences. The shell fits the window to the monitor work area. `tests/test_native_shell.cpp` checks the model without a display. The native hosts still have to connect the controls and the GPU canvas. |
| `native_menus` | Item 519. `include/kr/native_menus.hpp` and `src/native_menus.cpp` build the global AppKit menu or a menu for each Win32 or Qt window. The host supplies the shell, window width, document and workspace state. Use the same menu for key lookup, the command palette and Help search. Search keeps disabled commands in the list. Key lookup skips them and leaves system keys to the OS. `tests/test_native_menus.cpp` checks the model without a display. The native hosts must still install the menus and connect the commands. |
| `native_dialogs` | Item 520. `include/kr/native_dialogs.hpp` and `src/native_dialogs.cpp` select the native picker API and set the button roles and keys. Ask the document guard before a reset, reload, switch or close. Use one named history per open document. Send its action names to the Edit menu and reveal the target after Undo or Redo. An atomic autosave file keeps the accepted board, project and rules with the source path and revision. Read this file before you offer recovery. The host must still show the dialogs and connect these actions. `tests/test_native_dialogs.cpp` checks the model without a display. |
| `os_accessibility` | Item 521. `include/kr/os_accessibility.hpp` and `src/os_accessibility.cpp` convert host settings into UI colors, motion and status cues. Keep the copper palette separate. Send the initial OS values and each change to the monitor on the UI thread. Pass the DPI from WM_DPICHANGED to `windows_dpi_changed`. Use the larger of the OS and app text sizes. Measure complete labels with tabular digits and scroll the full area. Keep errors and warnings until dismissal or resolution. `tests/test_os_accessibility.cpp` checks the policy without a display. The host must still read OS settings, connect events, draw controls and use the queue. |
| `a11y_tree_nav` | Item 522. `include/kr/a11y_tree_nav.hpp` and `src/a11y_tree_nav.cpp` project shell and canvas nodes for NSAccessibility, UIA and AT-SPI2. Send keyboard and assistive actions to the same controller. The host must publish the tree, apply requests, supply updated screen bounds and state, draw the focus ring and return focus on exit. `tests/test_a11y_tree_nav.cpp` checks the core without a display. |
| `gui_daily_ergonomics` | Item 908. `include/kr/gui_daily_ergonomics.hpp` and `src/gui_daily_ergonomics.cpp` use the edit functions in `include/kr/daily_edit_ergonomics.hpp` and `src/daily_edit_ergonomics.cpp`. See [Daily edits](#daily-edits) and `tests/test_gui_daily_ergonomics.cpp`. |
| `gui_history` | Item 910. `src/gui_history.cpp` compares the two board revisions at acceptance. It stores the action and the union of the old and new canvas bounds in micrometres. The native menu can supply the action name. A schematic repair uses matching board references when available. It uses pad copper, part origins, track widths, via diameters, arc chords, zone outlines and board edges. A board setting uses the full board extent. An empty board has no camera target. `include/kr/undo_toast_lib_repair.hpp` and `src/undo_toast_lib_repair.cpp` calculate an aspect-preserving view. `Show` changes only the camera. |
| `library_repair` | Item 910. `include/kr/library_repair.hpp` and `src/library_repair.cpp` scan the open KiCad board and its same-name root sheet. The resource audit follows local child sheets. It reads the project library tables and model files. The scan reports unresolved local references. It cannot verify global or remote libraries. The repair changes bindings only. It retains cached drawings. It requires the same count and sorted list of pin or pad identifiers for each instance. It rejects missing identifiers and inherited symbol targets. It checks model availability only. |
| `gui_history_panel` | Item 910. `src/gui_history_panel.hpp` and `src/gui_history_panel.cpp` show Undo, Redo and the five-second notice. Save the board and schematic first. Select **Scan libraries**. Enter a local target for each selected group. Select **Preview repair**. Check the groups and files. Select **Repair all selected**. The file transaction checks the source bytes and rolls back failed writes. **Restore** reverses the latest repair in one step. Undo and Redo also write the repair files. Keep the same document and path open. The snapshot exists only in memory. The transaction cannot protect against a power loss. `tests/test_gui_history.cpp` checks history, camera movement, repair and byte recovery. |
| `gui_document` | `include/kr/gui_document.hpp` and `src/gui_document.cpp` keep the board, project and rules in one history. Each worker receives a read-only copy with the source revision for its command. The document checks the source bytes before preview, acceptance and save. Save uses hard links for backups and new files where possible. On volumes without hard links, Save copies the originals for rollback and creates each new file with exclusive access. `tests/test_gui_document.cpp` exercises the model in `kr_core` without a display. |
| `gui_schematic_editor` | `include/kr/gui_schematic_editor.hpp` and `src/gui_schematic_editor.cpp` turn pointer positions in sheet millimetres into snapped placement, selection, movement and routing gestures. Each edit uses the schematic editor's history and shared-sheet confirmation. The AI Coach audits root-sheet contacts, checks answers against the current netlist and revalidates a proposed patch before applying one undoable gesture. The viewer and netlist read unsaved sheet text. The split view reopens the saved files. `tests/test_gui_schematic_editor.cpp` checks editing, save and reload, connectivity and live ERC. |
| `schematic_lod` | Item 704. `include/kr/schematic_lod.hpp` and `src/schematic_lod.cpp` lay out a read-only overlay from measured pixel widths and instance-qualified IDs. Below 3 effective px/mm it keeps references and net labels. Values return at 3, pin text at 6 and part numbers and footprints at 12. A known count below 40 symbols enables all kinds. Focus extends from a selected component to its nets and their pins. A spatial grid reserves padded boxes in priority order. Leaders connect moved text to unchanged anchors. Focus can extend the overlay below the local slots. JSON lists placements, omissions and metrics. The optional SVG compares both views. No change to picking or static plots. `tests/test_schematic_lod.cpp` checks the thresholds, ordering and dense overlays. |
| `gui_schematic` | `include/kr/gui_schematic.hpp` and `src/gui_schematic.cpp` read the embedded library and resolve the reference and unit for each full sheet path. Each instance has its own camera. The model transforms the library pins into sheet coordinates once for display and selection. `src/gui_schematic_view.hpp` and `src/gui_schematic_view.cpp` draw the editable sheet, the hierarchy tree and the split cross-probe view. `tests/test_gui_schematic.cpp` checks the model without a display. |
| `SaveReviewMarkers` | Item 437. `include/kr/save_review_markers.hpp` and `src/save_review_markers.cpp` keep the revision, input digest and state of each check. Call `saved` after a save and `changed` on a file event. Both calls mark old results as stale. After a group of events, give the worker one `take_job` ticket. Check only the files and scopes in that ticket. Return the ticket and the results to `finish` on the owner thread. Use `request` for an expensive check. Use `ReviewSources::link` for the item 411 inputs. `select` returns the file, view, sheet path and object key or an explanation. `tests/test_save_review_markers.cpp` checks the model without a display. |
| `CanvasFocus`, `CanvasNotes` | Item 439. `include/kr/canvas_focus_notes.hpp` and `src/canvas_focus_notes.cpp` supply the controls for a 2D view. Esc restores the view that was active before Focus Mode. Each panel has its own selection filter. A filter cannot remove an edit lock. The controller uses the document, UUID, revision hashes and local data from the anchor model in item 412. The separate `hyperroute-canvas-notes` JSON file (version 1) also supports straight trace segments. The list order gives the note numbers. A leader connects the label to the pad center or segment midpoint in board coordinates (µm). A moved pad keeps its leader and gives a warning. A change of target data, an unknown target or a duplicate UUID prevents a connection. The file keeps the original review decision. Check the anchor state before you use that decision. `tests/test_canvas_focus_notes.cpp` checks the controller without a display. |
| `DenseHitPicker` | Item 452. `include/kr/dense_hit_picker.hpp` and `src/dense_hit_picker.cpp` select visible PCB shapes by document key. A bounded grid replaces the full scan after the first frame. Both paths use the same shape, layer and filter checks. `tests/test_dense_hit_picker.cpp` checks the order and cycling of overlapping objects. |
| `SchematicGuidedPlace` | Item 467. `include/kr/schematic_guided_place.hpp` and `src/schematic_guided_place.cpp` use the cross-probe links to put each footprint in the queue once. The first selection sets its position in the queue. The preview shows the reference, courtyards, pads and connection lines. Each drop checks one document revision, the placement rules and pad contacts. A refusal keeps the active symbol. Undo restores the board and the queue. Cancel clears the queue and keeps the accepted changes. See `tests/test_schematic_guided_place.cpp`. |
| `PadAlignSnap` | Item 468. `include/kr/pad_align_snap.hpp` and `src/pad_align_snap.cpp` use one preview for placement and moves. Give the raw cursor pose on each call. The smallest correction sets one axis. Pad IDs and then the axis resolve ties. The preview gives the two pad centers, the guide line, the net lines and the original pose for a move. It shows the nearest copper and courtyard edges separately. All distances are in micrometers. The courtyard limit includes the KiCad tolerance. Only a valid preview gives board text for the drop. Use that text only for the same board revision. See `tests/test_pad_align_snap.cpp`. |
| `CopperFaultOverlay` | Item 470. `include/kr/copper_fault_overlay.hpp` and `src/copper_fault_overlay.cpp` keep the trace preview separate from each saved check. Use `trace_clearance` for a measured preview obstacle. Supply the exact copper pieces on the reported layer and the rule for that pair. Use one board coordinate system in micrometres. Call `changed` when the board revision changes. Pass each saved result and its board markers to `check`. Use `lists` to filter by layer or position. Use the row ID with `select` to get the view, labels and copper marks or a reason. The model does not change the board. See `tests/test_copper_fault_overlay.cpp`. |
| `LocalClearance` | Item 597. `include/kr/local_clearance.hpp` and `src/local_clearance.cpp` check copper spacing on an immutable `GuiSnapshot`. Give one worker the revisions of one document in order, including undo and redo. Discard a report when its revision differs from the document revision. The worker removes all findings for a changed or removed track, arc or via. It searches the new copper bounds plus the largest rule distance, including pad and zone limits. A change to rules, layers, footprints, zone fills or other dependencies requires a full check. The report gives the cause, candidate pair count and all rows before filtering. Use `by_object` and `by_rule` to find each row in the complete list. Use `ClearanceMode::compare_with_full` to compare with `complete_clearance` and replace a differing report. A report with problems is incomplete. Keep the route verifier and KiCad DRC as final checks. See `tests/test_local_clearance.cpp`. |
| `MultiTraceGesture` | Item 473. `include/kr/multi_trace_gesture.hpp` and `src/multi_trace_gesture.cpp` offset the selected nets along a common path, stagger vias on straight runs and check the complete preview with `verify_routes`. Commit the group to the working board or undo it in one step. See `tests/test_multi_trace_gesture.cpp`. |
| `GuiCrossProbe` | Item 421. `include/kr/gui_schematic_view.hpp` and `src/gui_document.cpp` link each sheet instance and symbol to the PCB path and physical pads. The saved schematic’s split view opens the `.kicad_pcb` file with the same base name. For a component with several units, export the KiCad S-expression netlist to a `.net` file with this name. The model checks the unit IDs and the net of each pin. Without the file, only direct path matches are available. A missing or ambiguous link clears the highlight. Ctrl + click adds a net. Click a net name to select its next pad. Clear restores the sheet cameras and PCB layers. `tests/test_cross_probe.cpp` and `tests/test_cross_probe_view.cpp` check the links and the display. |
| `gui_hud_presets` | Item 723. `include/kr/gui_hud_presets.hpp` and `src/gui_hud_presets.cpp` share the inspector state, pixel bounds, accessible chrome and offline HTML snapshot. Bind the board pill and View menu to the same toggle. Forward unmodified canvas keys with the current input focus. One overlay at a time owns the fixed parameter slot. Choosing a preset clears the overlay and retains parameter values. Only the view state goes into JSON. The host supplies current OS preferences and requests opaque chrome over circuit geometry. See `tests/test_gui_hud_presets.cpp`. |
| `gui_theme` | Headless desktop GUI theme token system, UI zoom helpers (`gui_clamp_zoom`, `gui_step_zoom`, `gui_zoom_percent`, `gui_parse_zoom`), and local user preference storage (`include/kr/gui_theme.hpp`, `src/gui_theme.cpp`). Supplies WCAG AA contrast-verified Dark and Light theme palettes, OS system theme detection, and atomic user-config JSON persistence outside the repository. Always compiled in `kr_core`. |
| `gui_theme_custom` | Headless custom theme engine, WCAG 2.1 AA contrast verifier, and board copper palettes (`include/kr/gui_theme_custom.hpp`, `src/gui_theme_custom.cpp`). Provides eight built-in presets, system appearance selection, bounded adjustment sliders, font fallback, three independent board copper palettes, preview sessions with save-as-new and undo, and versioned JSON import and export. Always compiled in `kr_core` and verified by `tests/test_gui_theme_custom.cpp`. |
| `gui_thermal_overlay` | The headless `ThermalIrOverlayEngine` (`include/kr/gui_thermal_overlay.hpp`, `src/gui_thermal_overlay.cpp`, `tests/test_gui_thermal_overlay.cpp`, item 725) takes named layer grids or a coupled `ThermalDcReport`. It keeps all layers tied at each maximum in stack order. A board-space pin survives case, ambient, unit and solo changes. Only the canvas mirrors on a bottom view. The engine emits RGBA, an SVG preview and JSON for scenario pills, the inspector and revision deltas. |
| `gui_telemetry_tokens` | Headless desktop and browser telemetry in `kr_core` (`include/kr/gui_telemetry_tokens.hpp`, `src/gui_telemetry_tokens.cpp`). Resolves appearance preferences into contrast-checked HUD tokens, lays out metrics and KPI pairs, calibrates simulation legends, and exports Prompt Studio verification state as static HTML, separate CSS and versioned JSON. |
| `gui_xray_view` | The Quick Start X-Ray model (`include/kr/gui_xray_view.hpp`, `src/gui_xray_view.cpp`, `tests/test_gui_xray_view.cpp`) builds copper shapes and triangular fills, picks nets and orders the two views. The ImGui canvas (`src/gui_xray_canvas.hpp`, `src/gui_xray_canvas.cpp`) shares the camera and net selection across both boards. |
| `gui_runner` | `src/gui_runner.cpp` starts each command in a Windows Job Object or a POSIX process group. The worker drains output and stops the group on cancellation or exit. For a job, it checks the result against the request and process exit code before it removes its private directory. The log holds up to 4,000 lines, 16 KiB per line and 1 MiB in total, including the unfinished line. `tests/test_gui_runner.cpp` runs the built CLI and checks Quick Route, cancellation and log limits. |
| `gui_quick_view` | Headless Quick Start board scene loader, 2D pan/zoom camera, and 3D orbit/pan/zoom painter-ordered projection engine (`include/kr/gui_quick_view.hpp`, `src/gui_quick_view.cpp`, `tests/test_gui_quick_view.cpp`). Parses native `.kicad_pcb` outlines, stackup thickness, copper layers, tracks, arcs, pads, vias, and component bounds for immediate 2D and 3D inspection without a browser. Always compiled in `kr_core`. |
| `gui_layer_grid` | Headless multi-layer copper preview grid model (`include/kr/gui_layer_grid.hpp`, `src/gui_layer_grid.cpp`, `tests/test_gui_layer_grid.cpp`). Extracts exact front-to-back copper stackup layers, pre-triangulates concave and keyhole-bridged `filled_polygon` pours with deterministic Z-order ear-clipping, classifies ground/power/voltage roles strictly from `.kicad_pcb` data, maps high-contrast per-layer copper colors, and drives synchronized multi-tile pan/zoom camera and grid layout math. Always compiled in `kr_core`. |
| `hyperroute-gui` | Optional cross-platform C++20 desktop application (`-DKR_BUILD_GUI=ON`, off by default) built on vendored MIT Dear ImGui (`third_party/imgui/`): `src/gui_main.cpp` (Win32 + DirectX 11 with WARP fallback on Windows, GLFW + OpenGL3 on Linux and macOS, custom window icon wiring, `--screenshot-layers` capture, and dynamic DPI/UI zoom font atlas rebuilds), `src/gui_app.hpp` and `src/gui_app.cpp` (default Quick Start landing mode, All Options workspace cards, sidebar navigation, search, validation banner, and live execution dock with zoom-aware dynamic sizing), `src/gui_schematic_view.hpp` and `src/gui_schematic_view.cpp` (interactive schematic editor and split cross-probe view), `src/gui_quick_canvas.hpp` and `src/gui_quick_canvas.cpp` (Quick Start welcome card, `2D + 3D` / `2D Only` / `3D Only` / `X-Ray` / `Layers` switcher, and interactive in-window 2D and 3D board canvases), `src/gui_layer_grid_canvas.hpp` and `src/gui_layer_grid_canvas.cpp` (scrollable multi-layer copper preview grid with synchronized pan/zoom, solo layer focus, column layout toggle, and PNG export), `src/gui_icon.hpp`, `src/gui_icon.cpp`, `src/gui_icon.rc`, and `src/gui_icon.ico` (cross-platform RGBA and multi-resolution Windows application icon generated by `tools/gui_icon.py`), `src/gui_runner.hpp` and `src/gui_runner.cpp` (asynchronous child-process runner for `hyperroute`), `src/gui_dialogs.hpp` and `src/gui_dialogs.cpp` (native OS file and folder pickers), and `src/gui_png.hpp` and `src/gui_png.cpp` (dependency-free RGBA PNG screenshot capture). |

**CAM comparison and joint inspection (item 896).**

`include/kr/cam_compare_aoi_audit.hpp` and `src/cam_compare_aoi_audit.cpp`
provide two read-only checks in `kr::factory`. Use micrometres in one board
coordinate system. Treat an input exception as an incomplete assessment.

- `compare_cam_files` reads the complete contents of positive X2 copper files
  and plated XNC drill files. Supply one file per numbered copper layer.
  Give each design object a net name. The reader matches straight round strokes
  by their endpoints and circular or axis-aligned rectangular flashes by their
  centres. The return can omit net names. Each plated round drill needs a span
  and a unique circular land on each end layer. The reader rejects ambiguous
  matches, unresolved inner contacts, slots, arcs, regions and clear operations.
  For resolved solid polygons or persistent feature IDs, use `compare_cam`.
- Set all five process limits. The etch and drill limits apply to absolute
  changes in full width or diameter. The residual limits variation from the
  median for tracks, flashes and drills separately. Set a maximum width change
  for each controlled net. The tighter feature or net limit applies.
  The checker compares connected groups and plated barrels. It checks returned
  shorts, clearance and remaining rings independently of permitted offsets.
  `cam_json` includes the original and returned objects for each delta.
- `inspect` casts the centre ray and each declared rim ray from each joint
  towards cameras on the same face. Supply a fillet sample for each SMD and
  through-hole joint. Supply each body as a rotated box or vertical cylinder
  with a base and a top. Z increases away from the board on each face.
  `inspection_json` lists clear and blocked rays, entry points, heights and
  clearance angles. An X-ray overlap flags possible attenuation. Only opaque
  bodies block the beam. Visibility measures the fraction of clear sample
  rays. It does not measure image quality or X-ray dose.

**Passive RC reduction (item 638).** The default PEX model retains all branches.
Set `PexOptions::extract_inductance` to false for an RC model. Keep the same
setting for the reference and the candidate. Ports remain fixed. List internal
probe and source nodes in `reduce_protected_nodes` by their PEX names.
The extractor also retains both ends of each coupling capacitor and each
magnetically coupled branch.

- A short requires both `reduce_r_ohm` and `reduce_r_path_max_ohm` above zero.
  Only resistors below the first threshold qualify. The second limits the sum
  of shorted resistances in each merged node and across the network. A unit
  current between two ports sends at most one ampere through each short.
  Thus `dc_loss_bound_ohm` bounds the loss for any port pair. Multiply by
  the load current to bound the voltage error. The manifest gives upper bounds
  for connected port pairs before and after reduction. These use the sum of
  branch resistances. A short cannot increase the effective resistance.
- TICER visits internal nodes in order of degree, time constant and node ID.
  Set `reduce_max_degree` from 1 to 4. The local time constant must be below
  `reduce_tau_ps` and below `1 / (2 pi f_max)` in consistent units.
  Each pair of neighbours gets conductance `g_a g_b / sum(g)`. Each neighbour
  gets a share `g_a / sum(g)` of the shunt capacitance. A four-arm star adds
  at most six resistors. Two series R-L branches retain their total inductance.
  The extractor rejects a relative change in total capacitance above 1e-12.
- DC agreement does not establish transient accuracy. Supply a fixed
  `.tran` deck with `.probe` in `reduce_transient_deck` and set
  `reduce_full_scale_v` for the test. Item 635 checks all accepted samples
  from both models with the same deck. The peak and RMS limits are the larger
  of 10 microvolts and 0.05 percent of full scale. A failed check rejects the
  candidate. Without a deck, `transient_checked` is false.

The optional `net_bounds` audit reads the final native copper for each specified net.
The verification adapter for native boards reads the corner radius of each rounded pad.
It uses one polygon with sides tangent to the corner arcs. This keeps all the copper
inside the outline and gives one clearance check per pad and layer.
The adapter uses file order because two pads can have the same number.
The routing adapter keeps the rectangular envelope.
The part data cache, the net bounds audit and the insulation audit use the same private JSON reader in
`src/strict_json.hpp`. The reader rejects duplicate keys, invalid numbers and text after the document.

### Visual lasso operating limits (item 814)

- The native PCB and sheet cameras use mm. The PCB reader supplies micrometres.
  The camera applies the framebuffer scale once. The crop rounds pixel edges outwards.
  The exact drag bounds control object inclusion. The 3D camera projects all heights onto
  the board plane during inspection. This operation preserves the orbit camera.
- The tile limit is 16 Mi pixels. The worker accepts up to 4096 pixels per axis,
  16 MiB each for RGBA and PNG, and a 1 MiB protocol line. The model must have
  space for the image, geometry and reply. Use a smaller selection if a limit
  prevents vision. Local C++ checks still run within the tile limit.
- Use a native snapshot with up to 64 copper layers. The selection includes complete
  objects and supported stroke shapes. The clearance check uses pad and footprint
  overrides, net classes and the board minimum. Its default is 0.2 mm without a
  class value. The sheet check detects two output pins on the same net.
  The return check needs a straight trace or arc chord with both ends over saved
  GND fill on a visible adjacent layer. It checks for a gap between fill edges.
  Refill zones before inspection. The check does not determine the RF return current.
- The thermal solver reads operating power from the board. It can increase cell size
  to stay within 4096 cells per layer. The overlay shows the maximum temperature
  across visible layers. The hot cell threshold is 85 C. A missing or failed solve
  gives a status message. It supplies no thermal evidence.
- The signed pack must contain one model GGUF and one `mmproj.gguf` or
  `mmproj-*.gguf`. A separate worker loads both by digest. Allow memory for
  a second model context. The GUI polls the job without waiting. The worker
  stream checks for cancellation every 20 ms. A model can select only triples
  that match measured evidence. The host supplies all text and polygon vertices.
  A different revision, view or layer mask hides the result. The canvas shows
  overlapping targets on different pages.
- To test the live PNG path, set `KR_LASSO_TEST_PACK` to the directory that contains
  `SmolVLM-256M-Instruct-Q8_0.gguf` and `mmproj-SmolVLM-256M-Instruct-f16.gguf` from
  `ggml-org/SmolVLM-256M-Instruct-GGUF` at `b9e4379657e1450d04d02eec8e345667265b0a00`.
  Run `kr_gui_tests "[.live-lasso]"`. The test checks the two digests through
  the worker. This test does not approve a model pack for release.

## Specialty inputs

Use `parse_specialty` to read one JSON object.
Use `specialty_json` to write the same input.
Both functions return an empty optional for missing or invalid fields.
The calculators report `unassessed` if they cannot use the data.
The header gives the field names and units.
The `kind` field selects the calculation.

- `battery` uses one OCV curve and one set of charge and voltage limits per cell.
  Give each OCV point as `[soc, volts]`. Start at zero SOC. End at full SOC.
  The first event starts with relaxed cells. Positive current discharges the pack.
  Each event adds one balance current per cell. Use positive values for a bleed or a donor.
  Use negative values for a receiver. The first cell limit stops the pack.
- `simo` repeats the packets in `cycle` in the given order. Rail numbers start at zero.
  Each packet supplies charge at a constant rate until the rail recovers.
  A rail can fail its droop limit even when total utilization is below one.
- `tec` uses the mean current for heat transfer and the RMS current for resistive heat.
  Adjacent stages share a temperature and a heat flow. The model assumes ideal thermal contact.
  `matched_teg` connects one generator to a load equal to its internal resistance.
  Negative electrical input gives the power that goes to the load.
- `rfid` uses the two complex reflection coefficients at the specified frequency.
  Give each coefficient as `[real, imaginary]`. Supply both states for each frequency.
  The free-space model applies polarization and installed detuning losses on each path.
  The smaller of the wake range and the echo range gives the read range.

Run `ngspice -n -b tests/fixtures/specialty_power_rf.cir` to check the circuit references
in `tests/test_specialty_power_rf.cpp`.

## Connector and pin function checks (item 985)

The library API in `include/kr/connector_pin_function_audit.hpp` takes data from the
part drawing and circuit. The caller supplies the plug, candidate sockets and intended
orientations. Use the same interface ID for mechanically compatible parts. Give both faces
the same axes and origin in the straight pose. Specify all dimensions in micrometres.
The coordinate limit is ±10 m. Include clearance in the rectangular projections of the
body, walls, tabs and slots over the insertion stroke. Declare a mirror only if the
assembly permits that flip. The family name alone cannot establish that a pose fits.

`src/connector_pin_function_audit.cpp` aligns pairs of centres at whole pitch offsets.
It checks each shared orientation. A tab must fit a slot. A wall must clear the opposite
body, walls and tabs. Only a pin outside the other body can miss a contact. The result
lists the physical pairs for each reachable pose. TX must meet RX. The other protocol
contacts must keep their polarity. Missing geometry or an unknown role gives
`pincheck.unassessed`. Use this model only for straight insertion with a fixed cross section.

For a keyed row, supply the effective make and release reaches of each contact pair.
Give the local tolerance and the limits of the common tilt tangent. The reach at position
`x` includes `(x - datum) * tan(angle)`. Subtraction cancels the shared datum.
The sign of `x_ground - x_other` selects one tilt limit for both contacts. Each ground
must close first and open last. A tie fails. This check covers sequence only.

The switch check uses the two fixed pairs from the drawing. The device check compares
physical terminals with the wired functions. The diode check uses the declared off-state
voltages and forward threshold. The bias check interpolates within a cited part curve.
The crystal check compares the exact fraction `C1 * C2 / (C1 + C2) + Cstray` with the
target range. It accepts values up to 10^9 fF. The tests use synthetic declarations.

## Daily edits

These controllers run without a display. The host supplies the selection, key events and project rule check.

- `parse_quick_place` reads a value, a package and optional ratings. It returns a local
  `Device:R`, `Device:C` or `Device:L` symbol with a KiCad footprint ID. Set its reference
  and position on placement. Use `10k 0603`, `4k7 0805 1% 125mW`, `0R 0603`,
  `100nF 0402 50V` or `4.7uH 4020`. Keep the original value text and the SI magnitude.
  A bare `0402` or `0603` is imperial. Add `Metric` to select the metric size.
  For inductors, `4020` selects `Inductor_SMD:L_Coilcraft_XAL4020-XXX`. Check this
  footprint against the selected part. Other 4020 inductors can have different pads.
- `ValueTabs` sorts the selected references in natural order. Read `current()` and
  `current_value()` to fill the field. On Tab, call `tab` with the new value. Call
  `commit` once after the last field. Undo restores all the original bytes.
- Open `GuiRotationCard` for Ctrl+R. Call `rotate` with the angle from the initial pose.
  Each arrow moves one axis to the next grid line. The preview moves straight track
  ends with the pads. It checks local copper, calls the host rule check and checks
  the connections between pads on the edited board. The host must check the board
  edge, keepouts, curves, pours and project rules. A failed check clears the preview.
  Cancel discards the move. Commit adds one command to the document history.
- `edit_measurement` requires a number and a unit of the specified dimension. It
  ignores outer whitespace. It rejects extra text, missing units and values outside
  the numeric range. Length is in micrometres, angle in degrees and time in picoseconds.
  Electrical measurements use SI units. Tolerance is in percent.

## Live attempts and terminal jobs (item 858)

Capture starts only with `--live-record`. The CLI accepts a single untimed DSN route.
It excludes portfolios, parallel A*, plans and conflict replay.
Automatic capture stays off. The 1% cost limit needs a measurement on the PC.

An attempt is one net in a negotiation pass. Each worker counts fine A* expansions
in a private grid. After the workers join, `src/router_negotiate.cpp` adds the grids
in pass order. The history channel counts conflict cells that get a history update.
Both channels use at most 128 by 128 bins. The pass snapshot gives the grid corners.
The event stream covers negotiation. It excludes cleanup and repair.

The router emits each net in the pass order. It saves the first path in conflict
and the first conflict site. For a failed search, it saves the path to the last
expanded cell if one exists. This cell marks the search frontier.
The local probe checks all 12 edges of a three by three window on one layer.
It measures each edge against fixed obstacles and against other routed copper.
Two widest path searches use these widths. The second search takes the smaller
width on each edge. The units are nanometres. A clipped window, a layer change,
a custom width rule, a wide clearance peer, partial vias or the 32 mm probe limit
gives an unknown result. The probe cannot certify a route.

The observer uses `include/kr/live_stall_replay.hpp` and `src/live_stall_replay.cpp`.
A single producer sends numbered events to a queue with 4096 slots.
It never waits for a reader. A full queue or a path above 65536 sites gives an
`OverflowResync` marker. The marker gives the last missing number.
The consumer in `src/live_view.cpp` writes an independent frame for each event.
Only a normal finish writes `End`. The CLI checks sequence numbers and the end
marker as it reads. It rejects decoded frames above 4 MiB.
The viewer keeps up to 4096 events and 16 MiB of JSONL.
Each tab has its own cursor. A gap clears the previous path and heat.
The inspector freezes after consecutive failed verdicts. More routed connections
or fewer conflicts at the same count clear the failure count.
A budget stop also clears it. The board continues to show current copper.

The terminal model in `include/kr/cli_tui.hpp` and `src/cli_tui.cpp` uses the option
catalog in `src/gui_options.cpp`. The host checks the last 64 KiB of each specified
progress file every 250 ms. It ignores incomplete lines. The user supplies the
process IDs. The host does not start jobs or change terminal input modes.
`tests/test_live_view.cpp` checks the CLI and the observer.
`tests/live_replay.mjs` checks the tab controls without a display.

## Simple Route JSON and Python (item 859)

`include/kr/srj_io.hpp` defines the supported Simple Route JSON (SRJ) subset.
`src/srj_io.cpp` reads the source once. It keeps the original JSON and inserts new
`pcb_trace` records into `traces`. The converter keeps the origin and the direction of
each axis. It multiplies millimetres by 1000 for the router. It divides by 1000 on export.
A wire centre line or a via centre must reach each terminal within 1 micrometre on its layer.
All terminals of a net must share continuous copper.

- Supply rectangular `bounds` with `minX`, `minY`, `maxX` and `maxY`.
  An optional `outline` must follow the four corners. It can repeat the first corner at the end.
  Use a string for the optional `id` or `problemId`. Both values must agree if present.
  The converter keeps `name` and `metadata`.
- Set `layerCount` from 1 to 32. Use `top` for the first layer.
  Number inner layers from `inner1`. Use `bottom` for the last layer on a multilayer board.
- Supply positive `minTraceWidth`, `minViaHoleDiameter`, `minViaDiameter` (or `minViaPadDiameter`)
  and `defaultObstacleMargin` (or `clearance`). The hole must be smaller than the via pad.
  The margin applies to copper, holes and edges. Only `minBoardEdgeClearance` can change the edge rule.
  If present, `minTraceToPadEdgeClearance` must equal the margin.
  The optional `nominalTraceWidth` defaults to the minimum width.
- Supply at least one entry in `connections`. Give each connection a unique `name`.
  An optional `id` must identify the same connection without ambiguity.
  A connection can set its own `clearance` and `nominalTraceWidth`.
  Give each entry in `pointsToConnect` an `x`, a `y` and one `layer`.
  Each connection needs at least two distinct points. Each optional `pointId` must be unique.
  A point has no area. The reader adds no pad or plating.
- Supply an `obstacles` array. Each `rect` needs a `center`, positive `width` and `height`,
  and a nonempty `layers` list. An empty `connectedTo` blocks all nets.
  One connection name or ID permits that net only. The reader rejects rotations,
  unknown owners and multiple owners. An obstacle does not connect terminals.
- Existing traces are locked. Each `pcb_trace` needs a `connection_name` and a `route`.
  The optional `connection_id` must match. Each `wire` run needs at least two points,
  one layer and a constant explicit width. A `via` spans the board and uses the declared
  via dimensions. Adjacent wires must meet the via centre. The writer emits separate
  wire and via records with unique `pcb_trace_id` values.

`src/cli.cpp` accepts the SRJ file pair and optional `--threads`. `src/gui_options.cpp`
applies the same limits. A syntax or global rule error excludes the problem once.
For a valid header, the reader reports each rejected connection, obstacle and trace by index.
It rejects the entire problem on any exclusion. A partial route leaves the output file unchanged.

Use `python3 tools/external_bench.py srj --srj-dir CASES --scratch NEW_DIR --router build/hyperroute --cap 120`
for a local licensed set. The adapter scans all `.srj` and `.json` files below the input directory.
It checks IDs, dimensions, clearances and connectivity in Python. It records exclusions and
failed routes separately in `run.json`. Only a full pass returns zero. The adapter cannot
supply missing rules for an external data set.

`bindings/hyperroute_module.cpp` builds only with `KR_BUILD_PYTHON=ON`.
`src/cli_route.hpp` supplies the input and result types for the CLI job executor.
The module releases the GIL during reading, routing, verification and export.
`read_board` accepts DSN, SRJ, KiCad and HR files. Native jobs read the board and its
companion rules from disk again. Keep those files in place. A changed board stops the job.
`route(board, threads=0)` uses the default CLI options. Zero selects the automatic worker count.
The job checks clearance while the rule engine is valid. `verify(board, result)` checks this
verdict and the copper connections. `result.session()` returns session bytes.
Use the same session file name for a byte comparison. `import_srj` and `export_srj` use JSON text.

`tests/test_phase_cs_replay_tui_srj.cpp` and `tests/test_gui_model.cpp` check the converter and GUI.
`tests/python/test_srj.py` compares CLI and Python results. The live test projects the routed
wires, vias and terminal contacts of two outer-pad fixtures to KiCad for DRC.
The independent SRJ check also covers an inner-layer point contact.
KiCad requires an outer layer for a surface pad.

## Installed antennas

`AntennaIntent` schema 1 describes a printed radiator or a discrete assembly and its board
launch. Band edges are inclusive integer Hz. The document revision supplies the ground and
keepout policy and model limits. Give the allowed volume in µm relative to the feed.
`compile_antenna_prompt` selects a unique reviewed record by ID and refuses to waive RF
review. Manual input and that selection go through the same `AntennaPreview`. It checks
the footprint and the schematic and layout nets. Supported feed pin functions are `RF`,
`FEED` and `ANT`. Returns use `GND`, `RETURN` or `SHIELD`. Apply needs explicit review.
Apply and undo compare the current record with the preview to avoid overwriting another edit.

Save the canonical JSON and ledger together in the hidden `HyperRoute.Antenna` property
on the feed symbol or footprint. Reload checks the reference and footprint identity.
Use `antenna_board_sha256` on saved board bytes. It includes
fills and skips the antenna properties. The caller supplies current SHA-256 digests of
the stackup, populated feed, installed scene and any cable. Refresh those inputs after
an edit or refill before checking evidence. Each result binds one band and one host to
all shared inputs. A changed band or host affects only that band or host. A changed
shared input invalidates all results. Reload retains old records and derives staleness
again. The hash chain and saved head check record integrity. The caller verifies
artifact provenance and the reported bounds.

Supply conservative whole-band observations including uncertainty. `certified` requires
current measurements meeting every specified limit and polarization for every band and
host. Conflicting measurements fail. Network measurements cover match only. Radiation
needs chamber data. Analytical and full-wave results remain predictions. This check
covers declared RF requirements only and confers no regulatory approval.
`tests/test_antenna_intent.cpp` includes a KiCad refill test enabled by `KR_TEST_ZONE_REFILL`.

## Bond burial

Call `kr::burial::audit_bond_burial` with a fixed process order.
Each stage gives the access before the indicated bond.
End the schedule with a bond.
Use unique stage and target IDs in printable ASCII.
Give each interface one target for each fault and possible onset.
Use a new target if a later operation can introduce the same fault again.

Stage numbers start at zero.
Both ends of the fault interval count.
The gate checks each active interval at every bond.
It checks an interval that ends between bonds at the next bond.
A blocked bond stops the process.
The report retains later decisions for planning only.

Supply the measured access for each interface at each stage.
An empty layer list means an exposed surface.
An absent list means unknown thickness.
For each instrument, supply the calibration ID, method and fault.
For imaging, give the depth, aperture and feature limits in micrometres.
Give the reference signal-to-noise ratio and the minimum ratio in millidecibels.
For each material, give the upper loss bound through each thickness bin.
Include the full signal path in each bound.
The gate adds the losses of all layers.
It refuses thicknesses above the last bin.
A continuity test needs the specified pad in the current set of reachable pads.

List the available tests for each target.
Mark each scheduled test.
`last_access` gives the last qualified opportunity.
`last_observation` gives the last scheduled test that qualified.
A null observation identifies an uncovered interval from `onset_stage` through `through_stage`.
The attempts give the reason at each stage.
The gate checks schedule coverage only.
It cannot verify the supplied calibrations or certify a part.

## Bare-board test sites (item 675)

`export_ipc_d356a` writes 80-column IPC-D-356A records on a 1 µm grid, with Y up
from the auxiliary origin. It reads pad openings from the source layer lists and
resolves each via's protection against the board defaults. An isolated site has
an empty net in memory. The writer reserves `N/C` for these sites and uses
`NNAME` for longer names, names with spaces and names that would collide with
reserved codes. It rejects names that do not fit a single parameter record.

`parse_ipc_d356a` reads this subset and inch records in 0.0001 inch units.
It stores integer nm. A 307 record gives the drill and inclusive layer range.
Blind vias also need a matching 027 surface record. A comment gives the copper
layer count, which defaults to two if absent. A 367 slot must match the
unplated opening. Offset drills and plated slots are outside the writer's subset.

`verify_panel_cam_equivalence` takes a panel netlist and one golden netlist per
instance. Each panel net must identify a separate connected island named
`instance/local-net`. References and pins keep their local names. A reflection
negates X and exchanges faces before a counterclockwise quarter-turn and
translation. The audit reverses these operations and consumes one exact golden
site per observation, including repeated pads. No tolerance applies. A pass
depends on the input connectivity. It cannot detect copper absent from the
input or certify outlines, rails or artwork polarity.

For the independent demo check, place the pic_programmer and StickHub boards
and their KiCad 10.0.9 IPC exports in one directory, using lowercase stems and
the extensions `.kicad_pcb` and `.net`. Run `kr_tests "[ipc_d356a_live]"` there.

## Fiber weave estimates

Item 660 is a read-only estimate for one ply. The caller supplies both yarn widths,
the resin and glass Dk, and the fabric origin and warp angle. `nominal_weave` converts
[example warp and fill counts](https://zbcarbon.com/news/7628-2116-1080-106-fiberglass-cloth-for-pcb/)
for 106, 1080, 2116 and 7628 and [a 61 by 62 example for 3313](https://www.isola-group.com/wp-content/uploads/Understanding-Laminate-Prepreg-Manufacturing.pdf)
from threads per inch to pitch. Replace these with the actual construction when known.
The spread flag alone changes no dimensions. Without yarn geometry the report gives
only lengths and a delay bound from the material extremes and their stated tolerance.

Each rectangular yarn contributes half the ply thickness. The centreline integral
splits at every yarn edge and sums length times the square root of local Dk divided
by the speed of light. With a stack, the three local mixtures use effective Dk and
differential impedance from the 2D PEX solver. These are uniform cross-sections.
The model omits transverse field averaging, loss in the delay calculation, bend
discontinuities and 3D field effects. SCD21 is the ideal matched-line magnitude
from delay alone. None of these estimates is a measurement.

P and N share the same registration. The signed range, absolute maximum and 95th
percentile cover the centres of an equal grid over one pitch cell. For legs parallel
to a yarn, the extrema also probe each distinct transverse registration interval,
including resin windows narrower than a grid step. Increase the phase count to
check convergence for oblique runs. A full transverse
pitch gives identical registration, while half a pitch can put one leg over yarn
and the other over resin. Panel angles rotate the board relative to the fabric.

For aligned straight runs the preview fits whole triangular cycles between fixed
ends. It checks every segment against supplied shapes and the opposite leg, and
retries at smaller amplitudes down to the declared minimum. It checks the impedance
envelope at the original and closest spacing when a band is supplied. Acceptance
requires matched lengths and a strict decrease in sampled worst absolute skew.
No route is applied. A qualified stack, complete board rules and final board DRC
remain necessary before using a preview.

## Fabrication-aware padstacks (item 658)

`FabPadstackLibrary` uses front-to-back copper depths and local coordinates
with Y increasing downwards. A mirrored export reflects X and swaps the faces
and layer order, including the backdrill stop. Names use ASCII letters, digits,
dots, underscores and hyphens. Each plated hole supplies a land on every copper
layer. Recesses use mechanical holes without copper lands. The auditor checks
both cuts against the same remaining wall and checks the copper exclusion on
all layers against the supplied lands and wrap strips. It cannot see other
board objects. The footprint keepouts block tracks, vias and pours. Check
external pads separately because the mechanical hole must be allowed inside
its own keepout.

Supply a simple outline for half-holes and plated spans. Each span follows one
straight outline segment. Wrap strips describe continuous copper intervals on
each face. For intentional edge contact, append the exported
`edge_clearance_rule` to the board rules after review. It allows one nanometre
of overlap between `KR_EdgePlating` group members and `Edge.Cuts`. Ordinary
board clearance still applies elsewhere.

`FabPadstackEmitter::emit` rejects audit errors. Save `manifest_json` as
`<name>.json` and deliver `secondary_drills_csv` with the fabrication job.
Review `cam_losses` before release. The footprint uses the finished diameter.
The manifest preserves the tool diameter, barrel and tolerance contract,
selective internal land removal, thermal counts and angles, and machining
details that the board editor or CAM attributes may omit.

## Shared returns and interface trials (item 898)

Use the offline C++ API in `include/kr/multidomain_pdn_gen7.hpp`.
`src/multidomain_pdn_gen7.cpp` implements the four checks.
`include/kr/shared_return_pdn_pcie7.hpp` keeps the old include path.
See `tests/test_multidomain_pdn_gen7.cpp` for the circuit and route examples.

### Return voltage and pin groups

Use node 0 for the ideal incremental reference.
Give each shared neck, path around a slot, plane strip and via its own branch.
Connect the branches at the physical junctions.
Each branch has series R, L and C in ohms, henries and farads.
Zero omits the component.
Use at most 1,024 non-reference nodes and 1,024 transient or AC ports.

- `shared_return` opens capacitors and shorts inductors at DC.
  Give each remaining branch positive resistance.
  Connect each node to the reference through a DC path.
  The solver factors the nodal conductance matrix once.
  It applies one rail current at a time.
  Each tap reports the total and each rail contribution in mV.
  Use zero current for a quiet observation tap.
- `extracted_return` uses the original node indices of a `dc_drop::Network`.
  Select the reference index explicitly.
  The DC extractor checks the fill and calculates copper resistance at ambient temperature.
  Use `thermal_return` for a balanced `DcNetSolveResult` with one return tap per supply.
  For distributed loads, supply the individual tap currents with unique names.
- `port_impedance` drives each supply and ground pair with one differential ampere.
  Read the complex transfer impedance in ohms by observer row and driver column.
  Select a positive frequency in Hz.
  The AC solver rejects singular networks and zero branch impedance.
- `transient` starts at zero incremental voltage and current.
  Each load ramps to its final current and holds it.
  The solver uses trapezoidal integration with two backward Euler half steps after slope changes.
  Align ramp corners with the time grid.
  Use at most ten million steps.
  Halve the step to check convergence.
  The observer receives signed droop (ground minus supply) and ground voltage in mV at each step.
  The peak includes the unloaded state.

Use linear lumped models below the first distributed resonance.
The solver excludes mutual inductance, regulator control loops and thermal feedback.
On POSIX, set `KR_TEST_NGSPICE=1` to run the live ngspice waveform test with `[item898]`.

### Layout comparison

Call `inspect_routed_diff_pair` to extract the route.
Give `compare_layout` one complete, unbranched leg.
Bind each planned section to one routed UUID in planned order.
Supply the measured trace coefficients per mm and the via values per transition at one frequency.
The comparison joins split spans and arc chords before it applies the local budgets.
It reports order changes, layer and via span changes, and the measured sections.
Each overrun gives the UUID, metric, actual value, limit and excess.
An empty UUID identifies an end-to-end overrun.
The comparison sums signed skew before it checks the absolute limit.
It rejects missing or extra bindings.
It does not infer electrical coefficients from geometry.

### HyperRoute PDN7 revision 1

The references identify the interface and rate.
The limits below are HyperRoute engineering allocations.
A pass covers only these checks.
It gives no certificate of compliance.

| Interface and reference | Rate | GHz | Maximum combined insertion loss (dB) | Minimum return loss per model (dB) | Maximum skew (ps) | Target and tolerance (ohms) |
|---|---|---|---|---|---|---|
| [PCI-SIG PCI Express 7.0 v1.0](https://pcisig.com/specifications/pcie-70-specification-version-03-now-available-members) | 128 GT/s PAM4 | 16, 32 | 18, 36 | 10, 6 | 1 | 85 ± 8.5 |
| [OIF-FD-CEI-224G-01.0](https://www.oiforum.com/wp-content/uploads/OIF-FD-CEI-224G-01.0.pdf) | 224 Gb/s PAM4 | 28, 56 | 14, 28 | 10, 6 | 0.8 | 100 ± 10 |
| [JEDEC PC5-6400 CUDIMM raw card C0](https://www.jedec.org/content/pc5-6400-cudimm-0) | 6,400 MT/s NRZ DQ | 1.6, 3.2 | 3, 6 | 12, 8 | 10 | 40 ± 4 |

Give `assess_report` separate package and channel model IDs.
Include both packages in the package model.
Supply positive loss magnitudes from Sdd21 and Sdd11 for PAM4.
Use S21 and S11 for single-ended DQ.
Zero loss is valid.
Use strictly increasing frequencies with a sample at each listed frequency.
Supply route impedance and signed skew separately.
Missing or invalid evidence gives `unassessed` before any limit check.
Use the item 652 JSON or HTML exporter for the margins.
The screen adds insertion losses in dB.
It omits reflection interactions, equalization, receiver training and clock driver timing.

## Reusable padstacks (item 886)

`include/kr/hrpad_library.hpp` and `src/hrpad_library.cpp` define the library
and the KiCad update procedure. Each `.hrpad` file contains one schema 1 JSON
record. Use a unique ID and a positive revision. Use integer nanometres for
lengths. The SHA-256 digest covers the canonical JSON bytes and the final LF.
`src/padstack_library_editor.cpp` reads and writes these records. It also checks
local pin bindings for the controller in `include/kr/padstack_library_editor.hpp`.

Use an even number of copper layers from 2 to 32. List them from front to back.
Each layer has a circular or chamfered land, an antipad gap and optional
thermal spokes.
The route and via rings share an inner radius. A zero outer radius disables
that ring. The mask value gives the radial expansion. The paste value gives
the aperture diameter as a fraction of the land diameter in parts per million.
Each face can override the common values. The drill field gives the tool
diameter. Subtract twice the plating thickness to get the finished diameter.
The backdrill stops before the specified layer. The first layer has index 0.

Open **All Options**. Select **Padstack Editor**. Enter the dimensions.
Select **Update section**. The view uses one horizontal scale for all layers.
The vertical spacing is schematic. **Undo edit** and **Redo edit** change
the draft. Use **Export snapshot** to save a standalone definition in a new
folder. The controller and the section model are in `src/gui_padstack_editor.hpp`
and `src/gui_padstack_editor.cpp`. The native window is in `src/gui_padstack_panel.cpp`.

To bind a pad, select **Copy KiCad binding and geometry**. Put the first line
in the footprint. This hidden property has the name `HRPAD.<pin>` and the value
`<id>@<sha256>`. Use the pad shape from the copy message. Put the second line
in the through-hole pad as its geometry fields. Keep the original pin, position and net. Only unlocked
front-side footprints with unique references and unique bound pins qualify.
The board must have the same layer order. The checker rejects ambiguous or
stale bindings. It rejects geometry that differs from the supplied definition.

Enter the source definition first in **Inputs**. Add each other definition
and each project board on a separate line. Set the fabrication limits.
Select **Load inputs and limits**. Only the loaded boards participate.
Select **Verify current boards** to check the original placement.
Increase the revision. Select **Preview all changes**. Review each pad and
each layer. **Approve this diff** repeats the checks against the source
board hashes and the complete diff. One operation changes all in-memory
boards and the definition. **Roll back update** restores the previous bytes.
Export writes a new folder with the definitions and numbered board copies.
It leaves input files and previous exports unchanged.

`HrPadLibrary::verify` checks bound pads against other pads, track segments,
enclosing arc chords and via spans. Keepouts also apply to the same net.
The update stops on a clearance or annular ring failure. Custom via stacks
and unbound custom pads also stop the update. The KiCad writer requires
plating, a common mask expansion and one ratio for all active paste faces.
KiCad stores the primary thermal angle. Keep the definition with the board
for other angles, spoke counts, plating and keepout data.
The check excludes zones, board edges and project-specific rule files.
Run KiCad DRC before release. See `tests/test_hrpad_library.cpp`,
`tests/test_gui_padstack_panel.cpp` and `tests/test_phase_cv_p1_hdi_wca_padstack.cpp`.

## Verification records and Central Library Governance (item 903)

Use the offline functions in `include/kr/mbe_reqif_library_gov.hpp` and
`src/mbe_reqif_library_gov.cpp`. No operation starts a solver or changes a
project file. See `tests/test_mbe_governance.cpp` and
`tests/test_phase_cw_final_rom_msri_reqif.cpp`.

### ReqIF verification records

1. Read the project ReqIF 1.2 file with `ReqIfTraceabilityEngine::parse`.
   Use a requirement SPEC-OBJECT identifier and links to named Check objects.
   Use `DRC`, `DFM`, `SI`, `Thermal`, `Solver` or `SPICE`. An empty Variants
   field selects all builds. Give each requirement at least one check.
2. Call `kr::mbe::instantiate` for each revision. Supply the variant IDs, the
   SHA-256 digests of the board and each variant definition, and the UTC
   recording time. Keep this input independent of the reports.
3. Give `populate` the original report bytes and the result of each check.
   Each report must identify the requirement, its digest, the check, the
   variant and both build digests. A duplicate, stale, empty or unbound
   report stops the operation. The default mode also rejects missing reports.
   Use `Missing::Unassessed` to record an absent report with an empty digest.
   Only a full set of `pass` results can pass the suite.
4. Save `Records::xml` and keep `head_sha256` in a separate trusted store.
   Use `import_records` with the current suite and the trusted head. Use
   `verify` with the original reports to check their contents again.

The order is requirement ID, variant ID, then check name. Each SPEC-OBJECT
contains the status, digests, previous hash and record hash. The initial
hash covers the recording time. Each subsequent hash covers the ordered
length and value of each field except the record hash itself. The reader
in `src/eco_reqif_governance.cpp` resolves the scalar attributes. Import
requires the exact canonical XML bytes, including order and hierarchy.
The OMG schema fixes REQ-IF-VERSION at 1.0 for this exchange. Use printable
ASCII identifiers of up to 1024 bytes, lowercase SHA-256 hex, at most
1200 records and at most 4 MiB of XML. The chain cannot authenticate the
report producer. Keep the trusted head and the run inputs under change control.

### Symbols and local libraries

Use `synthesize` for unit geometry in micrometres. Use `symbol` to get
a `SchematicLibSymbol` for the schematic writer. Supply the complete set of
package pin numbers, including no-connect pins. The electrical check rejects
missing, extra and duplicate pins. Assign supply pins to Power or Ground.
Give each Bank or Interface group a partition name. The sort keys are
group, partition and pin number as text. The default limit is 64 pins per
unit. The IEEE 315 profile uses a 2.54 mm pitch and inversion bubbles.
The IEC 60617 profile uses a 2.5 mm pitch and polarity indicators.
The profiles cover rectangular units and clock and polarity marks.
Run circuit ERC after connection to check the actual nets.

Open **All Options**, **Padstack Editor**, then **Central Library Governance**.
Enter a trusted release folder and one project folder per line. Each project
must contain the same library set. To allow a model to move, enter its
lowercase UUID, one space and the release path relative to the release folder.
Select **Text**, **JSON** or **HTML**, then **Check project libraries**.
Use **Copy report** to save a copy. The scan reads the current release folder
each time. Keep that folder read-only during review.

The API function `baseline` records SHA-256 over exact file bytes. Keep the
returned bindings to compare future projects against a fixed release.
Supply known previous digests in `Binding::superseded` to identify stale
files. Without that history, a changed digest gives a modified file or a
model mismatch. Use `scan` for full comparison. The older `audit` function
checks only the listed paths. The scan includes subfolders and recognizes
`.kicad_sym`, `.kicad_mod`, `.hrpad`, `.step`, `.stp` and `.wrl`.
It compares files, including all symbols in a library file. It does not
read embedded board or schematic copies. A symbolic link, a read failure
or a file above 256 MiB stops the scan. Use static local directories.

Use `resolve` with the released UUID and SHA-256 and the local path index.
If the indexed path exists, a different digest stops resolution. If the
path is absent, only one free model with the same digest can replace it.
A renamed file with new bytes gives a missing model and an orphan file
during a scan. The code cannot infer the identity of the changed file.
A content match does not check the mechanical fit of the model.

### Chamfered through-hole lands

For a circle, leave height and bevel at zero. For a plated rectangle, use
`diameter_nm` for width. Set `height_nm` and `chamfer_nm` on each applicable
layer. The bevel is the distance along each edge from each corner. It must
be positive and less than half the shorter side. The four cuts are at
45 degrees. The KiCad pad uses `roundrect`, zero corner radius and a bevel
ratio with ten significant digits. The section shows the horizontal cut.
A circular definition retains its original schema 1 bytes.

For half dimensions X and Y and bevel C, the inner radius is the least
of X, Y and (X + Y - C) / sqrt(2). Subtract half the tool diameter on
that layer, including any backdrill. Compare the result to the minimum
ring. The pad and board checks use the eight vertices from
`src/fab_padstack.cpp` for copper distances. The fabrication API accepts
2 to 256 layers. The KiCad library uses the item 886 limits above.
See `tests/test_hrpad_library.cpp` and `tests/test_gui_padstack_panel.cpp`.

## Protocol compliance kits (item 652)

Each kit checks one interface type offline. The result is an engineering screen.
A pass covers the declared inputs and limits only. It cannot establish laboratory
certification. The standard revision identifies the interface. Each limit group
also names the revision and table that supplied its values. Keep those citations
with a mask or receiver model when replacing the board allocations with limits
from a qualified channel or device specification.

Use `protocol_compliance_kits()` to enumerate templates. Save a populated kit
with `format_protocol_kit_json` and read it with `parse_protocol_kit_json`.
The schema uses the public field names and explicit units. Version 1 rejects
unknown keys, duplicate keys and invalid numbers. A missing measurement can
be omitted or written as `null`. Call `check_protocol_kit` and use
`format_protocol_report_json` or `format_protocol_report_html` for the result.
A known failure takes precedence over an unassessed sibling window or channel
check. Examine individual results for gaps in the evidence.

For DDR4, DDR5 and LPDDR5, supply extracted crossings for both directions and
command/address at every declared rank, corner and ODT/VrefDQ state. Read
timing comes from the controller receiver and write timing from the memory
receiver. The caller supplies the speed bin and receiver tables. Use a unique
path name for each bit. The flight time includes PCB copper and series delay,
both package pins and the traversed via barrels. Keep these contributions separate
when importing xSignal results. `protocol_path` requires explicit pin delays and
a resolved xSignal. `protocol_channel` imports signed pair skew and the impedance
extreme furthest from the target. Each capture describes one sampled eye in a
common launch time frame. For LPDDR5 supply the effective data strobe and
clock alignment for the selected WCK mode.

The sample is the reference crossing plus its flight time and the candidate
tap. The opening and closing crossings include the data path flight time.
Setup consumes the time from opening to sample and hold consumes the time
from sample to closing. The slower of the data and reference slew rates
selects the receiver derating row. Both sides lose the SSN timing penalty
and the absolute threshold shift divided by data slew. Voltage headroom
is the smaller distance to the two rails after the SSN voltage penalty.
Supply a separate measured eye for each termination. The checker does not
infer waveform changes from a resistance alone.

Within a state and direction, intersect the bit windows over every rank and
corner. Write taps also move DQS relative to the local CK crossing. CA uses
its own tIS and tIH against CK and a fixed zero offset. The legal tap with
the greatest minimum timing margin wins, with ties going to the earlier tap.
A failing result still shows the best attempted tap. The passing tap list
describes timing only. Voltage has a separate limiting check. Missing timing,
thresholds or training evidence withholds the window. The worst-check
indices refer to the window's zero-based check array. They identify the overall
timing constraint, the worst bit timing and the worst voltage margin separately.

### Table PC1. Board screen v1

These are project design allocations for example channels. The USB4 receiver
mask has a separate normative source below. F is the upper test frequency in GHz per
lane. At F/2 the insertion loss ceiling is 65% of the value at F and the return
loss floor is 2 dB higher. Losses are positive magnitudes. Between knots the
mask is linear in dB. Measure every knot and retain interior samples to check
resonances. The screen makes no claim about unsampled frequencies. COM requires an external
result for the two listed backplane profiles.

| Profile | F | Max IL dB | Min RL dB | Max skew ps | Differential Ω | Max stub mm | Max coupling dB | Min COM dB |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| PCIe Gen3 | 4 | 20 | 10 | 5 | 85 ± 8.5 | 0.5 | -30 | — |
| PCIe Gen4 | 8 | 28 | 10 | 3 | 85 ± 8.5 | 0.3 | -32 | — |
| PCIe Gen5 | 16 | 36 | 10 | 2 | 85 ± 8.5 | 0.2 | -35 | — |
| PCIe Gen6 | 16 | 32 | 12 | 1 | 85 ± 8.5 | 0.15 | -38 | — |
| 10GBASE-KR | 5.15625 | 24 | 10 | 5 | 100 ± 10 | 0.5 | -30 | — |
| 25GBASE-KR | 12.890625 | 30 | 10 | 2 | 100 ± 10 | 0.25 | -35 | 3 |
| 100GBASE-KR4 | 12.890625 | 30 | 10 | 2 | 100 ± 10 | 0.25 | -35 | 3 |
| USB4 Gen3 | 10 | 7.5 | Table 3-9 | 3 | 85 ± 8.5 | 0.3 | -32 | — |
| DisplayPort UHBR20 | 10 | 18 | 10 | 3 | 100 ± 10 | 0.3 | -32 | — |
| MIPI D-PHY | 2.25 | 6 | 12 | 5 | 100 ± 10 | 0.5 | -30 | — |
| MIPI C-PHY | 2.25 | 6 | 12 | 2 | 100 ± 10 | 0.5 | -30 | — |

For MIPI C-PHY, supply a `trio` in each channel (item 806). Use the same
A, B, C order for `wires` and both axes of the symmetric positive definite
matrices `l_ph_mm` (pH/mm) and `c_pf_mm` (pF/mm). Supply the wire name,
length in mm and package delay in ps. Use a field model that includes the
common return. Set `continuous_return` from the return path audit. Give
the minimum edge gaps in trace widths. Use at least 2.5 W within a trio
and 5 W between trios.

`extract_trio` solves Z C Z = L. It computes AB, BC and CA from the full Z
matrix. It uses the first moment of the differential response to estimate
crossing times for all six orders of the three drive levels. The largest
spread in one state sets the skew. The pair farthest from 100 Ω sets the
impedance. The kit ignores scalar skew and impedance for C-PHY. A missing
wire, an isolated pair or an unknown return prevents a pass. Three isolated
lines give calibration values only.

For a combo connector, give `validate_combo` the device map and the board
map in physical pin order. Use three trios A0/B0/C0 through A2/B2/C2.
Use CK+/CK- and consecutive data pairs from D0+/D0-. Use GND or NC for
other positions. The device map sets the order for nine or ten pins.

For USB4 Gen3 use the [USB4 2.0 specification, November 2025](https://www.usb.org/document-library/usb4r-specification-v20).
Section 3.1.1.1 recommends 7.5 dB at 10 GHz for the router assembly including
the receptacle, trace, package and die load. The half-frequency allocation
is local. For return loss use receiver SDD11 at TP3' with a 42.5 Ω single-ended
reference and set `return_plane` to `TP3'`. Table 3-9 and section 3.1.4.1.1
supply the equation in place of linear interpolation. The checker applies it
to all supplied points above 0.05 GHz through 12 GHz.

## Construction audit

Pass the filled board and a `BoardCavityInlayEngine::Design` to `audit`. Supply measured or specified
copper and dielectric thicknesses. Each cut starts on the stated face. Its depth must reach the
near face of the named floor layer. The tool sweeps a rounded rectangle through the actual
depth interval, including tracks, pads, vias and filled planes. The floor check measures the
dielectric between the exposed copper and the next layer. Inner-layer operations must precede
the declared sealing cycle. Embedded pocket and cover measurements come from the fabrication
drawing. Resin volume assumes rectangular bodies and no process losses.

The analytical unit-cell estimate uses two perpendicular strips per square of pitch p.
The copper fraction is 1 − (1 − width/p)². A 128 by 32 midpoint grid follows the trace
over one projected pitch. At each point the nearest return has lateral offset d.
The model uses RMS distance √(h² + mean(d²)) as the effective microstrip height and
attenuates phase dependence by exp(−2πh/p). It calls the same `solve_impedance` on both
heights. The inductance change follows from impedance times delay per length.
This screens for aperture sensitivity. For a separate EM run, `hatch_cutout` exports a
finite, lossless two-port coupon using the item 558 contract. The signal crosses two projected
pitches on an eight-by-eight array of cells. The launch phase, angle and stack match the
estimate. The export accepts trace widths up to twice the pitch. The audit does not solve the
periodic Maxwell problem.

For a centred heat source the coin and IMS estimates integrate dz/(k A) along a 45-degree
spreading cone capped at each section's equal-area radius. The reference via array conducts
only through its plated barrels over the same span. Both paths use the same declared interface,
junction, ambient and sink conditions. Include the covers of a buried coin in its interface.
The temperatures assume all power takes that path. For board heat sharing, assign the report's
`contacts` to `ThermalDcOptions::thermal_contacts`. Each valid inlay adds a lumped top-face
contact over its bounding box. Model package resistance in the heat source. Results are
simulations without measurement validation. `tests/test_board_cavities_inlays.cpp` checks
the closed-form resistances and the solver heat balance.

## Legacy ASCII board import (item 683)

`LegacyAsciiPcbImporter::parse` takes bytes and a profile. The API is in
`include/kr/legacy_ascii_pcb_import.hpp`, the two readers and native writer in
`src/legacy_ascii_pcb_import.cpp`, and independent four-layer examples in
`tests/test_legacy_ascii_pcb_import.cpp`. A successful result owns a native board.
`board->serialize()` gives the board file and `report_json()` gives a line-numbered
conversion report, including on failure.

Both profiles use printable ASCII, whitespace-separated fields and double quotes
around names containing spaces. Coordinates have Y up. The writer negates Y and
keeps rotations in degrees. Decimal digits are scaled as integers, with one rounding
to the nearest nm (ties away from zero). Units are MIL or MILS, DECIMIL (0.1 mil),
METRIC or MM, INCH or INCHES, UM, and BASIC (1/1,500,000 mm). Layers 1 through N
run from front to back. The default is two layers. A declared stack has 2 to 32
layers and an even count.

- **LegacySectionAsciiPcb** (`.asc`). Start with `*PCB*` and `*UNITS* unit`, or
  give the units in a leading versioned database banner. Numeric `UNITS` in that
  case selects display units. `MAXIMUMLAYER` sets N. A `*PARTDECAL*` header gives
  name, M/I, zero origin, counts of drawings, terminals and stacks, then zero text
  and label counts. Coordinates use the file units. Level 27 line drawings precede
  `T x y labelX labelY pin` and `PAD pin count` records. Pin 0 selects the default
  stack. R and S are round and square. RF and OF give angle, length and zero offset,
  with an optional RF corner radius. Drilled stacks have identical -2, -1 and 0
  copper and a plated round drill. `*VIA*` gives name, drill and three round rows.
  `*PARTTYPE*` maps types to decals without implicit pins. `*PART*` rows give
  reference, type or decal, X, Y, angle, glue and mirror. Glue locks the placement.
  Mirroring negates local X before rotation.
- Under `*CONNECTION*` (or separate `*NET*` and `*ROUTE*` sections), `*SIGNAL* name`
  introduces reference.pin lists and polylines. Vertices give X, Y, outgoing layer,
  width, flags and optional through via. The supported flags are 0, 1536, 768 and
  256 with a via. Layer 65 with flag 768 ends a polyline. `*LINES*` accepts single
  CLOSED board outlines and full keepouts. `*POUR*` accepts one straight-sided
  POUROUT POLY per named area with its net and minimum width. These are editable
  solid zones with 0.2 mm clearance. Refill before DRC. `*MISC*` accepts title,
  date and author. `*END*` is mandatory.
- **GenCad14Ascii** (`.cad`). Paired dollar sections start with HEADER and
  `GENCAD 1.4`. BOARD accepts LINE and counterclockwise ARC (start, end, centre)
  for half turns and axis-aligned quarter turns. PADS supports centred CIRCLE,
  RECTANGLE, OVAL and ROUNDRECT. PADSTACKS accepts a top land or the same drilled
  land on every layer. Complete stacks can supply sparse INNER-n identifiers in
  numeric order when the header omits LAYERS. SHAPES defines PINs and line art.
  COMPONENTS places them using PLACE, LAYER, ROTATION and SHAPE. MIRRORX FLIP
  reflects local Y. DEVICES carries part and package metadata. SIGNALS lists NODEs.
  TRACKS names widths. ROUTES selects a signal, width and layer for LINEs and
  through VIAs. Width and layer persist across route changes. ENDROUTES is required.

The report distinguishes exact records, approximations with bounds, omitted
non-electrical data and blocking electrical loss. Unsupported copper, ambiguous
stacks, unknown records, conflicting assignments and incomplete records return
no board. The reader reopens the serialized board and compares the complete
(reference, pin) to net mapping, including unassigned pins, the net set and counts
of segments, vias and zones. This proves assignment preservation. Physical opens,
clearance and polygon validity still need board DRC.

Limits are 4 MiB, 50,000 lines, 4,096 bytes per line, 256 fields per line, 256
bytes per field, 400,000 tokens, 25,000 signal nodes, 10,000 points per polygon,
25,000 expanded objects and 12 MiB of native output. Input coordinates are limited
to ±1,000 mm. A nonzero dimension that rounds to zero blocks conversion.

## Local command suggestions (item 700)

`kr::LocalCommandPredictor` is a headless ranker. The host maps the stable IDs
from `command_ids()` to its commands and supplies only the IDs currently
enabled, the undo and redo flags, the mode, selection, tool and last two
commands. Start each session with empty predecessors. The ranker checks
availability and applicability before scoring. Only the host handles an
explicit choice and rechecks it before dispatch.

The default profile uses workflow priorities. After opt-in, call `record`
with the pre-action context for each successful user command. Within each
editor state the model smooths recent frequency toward the workflow prior,
then bigrams toward that estimate and trigrams toward the bigrams. Each
level adds two observations from the previous distribution. Recent weights
decay by 31/32 per edit, including for the separate session-start estimate.
The integer score combines the resulting 0–10,000 points with prefix,
initials or subsequence matches. Ties use ascending command ID. Empty
queries return at most five actions with reason tags.

The engine performs no I/O. Its version 1 JSON stores up to 256 transitions
in least-recently-used order within 32 KiB. Each row holds mode, selection,
tool, two previous IDs, next ID, count and recent weight. Only catalogue IDs
can enter history. Queries and project data never enter the snapshot.
`clear_history()` and opting out clear the in-memory profile. The host
must delete any saved copies and clear its previous-command state as well.

`tests/test_command_predictor.cpp` replays two synthetic projects with a
frozen model and the same shortcut map. It compares top-one and top-three
hits against training frequencies for the same mode, selection and tool.
Each project must improve top-three recall by at least five percentage points.

## Offline peer layout sessions (item 695)

A host opts in by constructing a `CollabSessionEngine` for a stable peer ID and
common genesis bytes. The engine opens no sockets, starts no discovery and reads
no clock. Peers share one immutable base board and ruleset. Genesis identifies
those bytes. Seed the editable layout once with ordinary operations and share
that prefix before branching. The engine projects the editable fields, without
parsing the base file or checking copper outside that projection.

**Causality and recovery.** Each local edit names the sorted hashes of the
current heads. The SHA-256 digest binds the protocol version, genesis digest,
Lamport tick, peer ID, sequence, parents and typed edit. Integers occupy eight
big-endian bytes. Strings have a byte length and the version one change tag
is the index in `collab::Change`. Each log entry carries the componentwise
maximum of its parents' vectors with its author's sequence advanced by one.
The tick is one plus the maximum parent tick. A receiver verifies both before
publishing an edit. Up to 512 out-of-order operations wait for parents.
A full queue signals the sender to retry. Missing parents can still enter.
Stale or invalid buffered claims are counted in `rejected_pending()`.

Exchange a `sync_offer` and `sync_delta` in each direction until both pages
are empty. The offer carries the frontier, version vector and cursor.
Known heads identify shared history. The vector also identifies the shared
prefix beneath unfamiliar heads after a partition. Each page contains at most
64 missing operations in causal order. Length and SHA-256 protect each frame
of at most 1 MiB. The receiver stages a page before publishing it. A caller
can append accepted pages to a binary stream with `checkpoint` and its last
returned offset, then `recover` into a fresh session. The caller owns durable
storage and flushing to disk. A torn frame fails recovery without publishing
a partial board. A valid but truncated prefix needs an external checkpoint
or another peer to detect the missing suffix.

**Convergence argument.** Assume one writer per peer ID, a common genesis,
at most 128 peers, collision-free digests and eventual delivery or retry of
every valid operation after editing stops. SHA-256 detects changed bytes.
Peer authentication and protection against a writer forking its own history
belong to the host transport. For any finite log, ticks strictly increase on
every parent edge. By induction on ticks, all replicas accept the same roots,
then each child once its identical parents arrive. Duplicate delivery adds
nothing. Each nonempty sync page advances a missing prefix, so repeated
exchanges on a connected network supply that same set after a partition.

Replay first retracts the named edits of their own authors. It visits remaining
operations in descending `(lamport_tick, peer_id, seq)` order. A later vector
observes an earlier edit exactly when its component for that author covers
the earlier sequence. This distinguishes causal field replacement from
concurrent writes to the same entity. Independent net property keys compose.
Tracks, through vias and rectangular zones use integer nanometres and exact
segment predicates. Unlike nets sharing a layer must clear both radii plus
the larger clearance. A losing concurrent edit is retained with the winner
in a `CONCURRENT_CONFLICT_RECORD`. Ordered clearance violations also produce
a review record. Tombstones suppress prior tracks without occupying copper.

At each replay step the previously selected fields and the candidate are
identical on every replica, so the predicate and resulting selection agree
by induction. Sorting the surviving encoded fields and hashing them with
the genesis digest therefore yields identical bytes and SHA-256 on every
peer. Arrival order, presence, leases and journal offsets never enter this
calculation. The tests in `tests/test_collab_oplog.cpp` exercise all 24 orders
of a small history and 128 seeded three-peer partition and recovery runs.

**Advisory state.** A host supplies monotone ticks to track silence since a
peer's last offer and expire leases. `RegionLeaseManager` reports other owners
of intersecting closed boxes in millimetres or matching functional groups on
compatible layers. Overlap warns without blocking offline work. Entity locks
are replicated layout fields. The host enforces editor policy and runs full
board checks before accepting the reconciled layout.

## Split enclosure shells

`ParametricEnclosureAuthor::build` keeps board XY in millimetres. Z starts at the
outside of the base and increases towards F.Cu. The shared Edge.Cuts reader closes
the contours and samples arcs and curves with a 0.5 µm chord tolerance. The outer
contour drives the walls. Interior board cutouts do not cut the housing. The
author refuses open or crossing edges, separate boards and offsets that close a
notch. A miter joins adjacent parallel offsets. The fillet option rounds convex
corners. The split height is absolute. Set the lip height to zero for a flat seat.

Use the reference-keyed `bodies` and `ports` in `EnclosureOptions` or these footprint
properties. The maps take precedence. Dimensions are in millimetres.

- `EnclosureBody` holds width, depth and height, for example `8 4 3`. Each fitted
  part needs its rectangular envelope. The footprint rotation and face locate it.
  A `Height` in mm and the bounds of the fabrication drawing also supply this envelope.
  The base can grow to clear the tallest back part. Board thickness defaults to
  1.6 mm if the file omits it. Body clashes give a reference, surface and
  interference in millimetres.
- `EnclosurePort` holds family, width, height, centre height from the populated
  face, plug travel inwards from the board edge and overhang. For example,
  `USB-C 9 4 1.5 6 1.8` projects the footprint origin onto the nearest straight
  edge. Families are `USB-C`, `RJ45`, `SMA`, `RP-SMA`, `HDMI`, `TerminalBlock`,
  `LightPipe` and `Vent`. Supply the actual rectangular mating envelope even for
  round connectors. Use `PortEnvelope` for repeated vent slots. Fit is added
  on each side. Short overhangs get a wider outside recess limited by the
  remaining wall. A blocked plug or thin ligament stops the build.
- The placement reader identifies mounting holes on footprints without body or port
  annotations. Set `EnclosureMount` to `yes` to mark a mounting footprint explicitly.
  Small stitching drills are skipped. Each screw drill locates one boss
  with a blind insert pilot. Check the selected pilot and outside diameters
  against the insert drawing. Regenerating reads the current drill positions.

The wall is divided at the feature planes. Only exposed faces become triangles.
The base floor shares its boundary with each boss. The verifier checks paired
edge directions, one fan per vertex, connectivity, Euler characteristic, bounds
and signed volume. The volume and nominal material density give the mass. Export
each half as STL or OBJ, or both meshes and their feature records in JSON. The
binary STL writer checks the topology again at single precision.

## Describe Your Board (item 646)

Run `python3 tools/prompt_studio_ui.py --browser` or choose **Describe Your Board** in the
KiCad IPC plugin's Routing Settings dialog. The standalone server listens on `127.0.0.1:8765`.
The dialog in `kicad_plugin/hyperroute_ipc/hr_ui.py` uses `--port 0` to ask the OS for a free
loopback port. For a plugin installed outside a checkout, set `HYPERROUTE_SOURCE` to the
absolute path of a local checkout containing the studio and generator. **Stop studio** ends
the session and leaves the generated files under `~/HyperRoute/Boards` or the chosen
`--output` directory.

The page contains its own styles and script. It checks progress by polling a job ID.
One worker runs generation at a time. A POST requires the session token, an exact Host
and a matching Origin when present. The preview route accepts only an opaque job ID and
the literal name `board.svg`. It serves an in-memory rendering of the generated KiCad board
using `tools/visual_report.py`. The viewer shows all copper layers together with silk drawings
and text. It never embeds a generator-supplied SVG or accepts a filesystem path from the page.

`PromptStudioController` in `kicad_plugin/hyperroute_ipc/prompt_studio.py` calls
`tools.prompt_to_pcb.run_prompt_to_pcb` with a fresh output directory, the preceding directory
as `edit_from` for refinements, and a progress callback. A missing generator produces an
explicit error. Undo restores the prior report, preview and paths without rerunning the
pipeline. Only an explicit open action invokes the desktop file association. The controller
never takes an editor handle. A verified badge requires a verified report, matching evidence,
verified parts, a passing SPICE result, complete routing, zero DRC violations and zero opens.
Warnings stay visible. `tests/python/test_prompt_studio_ui.py` exercises the controller and
HTTP API with a local runner and a stand-in for the desktop opener.

## Watch pills and incremental co-design (item 816)

`QuietCanvas::start_watch` in `src/gui_ai_quiet_canvas.cpp` starts one controller per
project. Supply a nonempty session ID. Replace the complete overlay with the result
of `watch_pills` on each draw. The marker list stays empty while Watch is active.
A worker cannot open a window, change the input focus or send a key. The canvas
accepts a click only for a visible key with the same geometry. Save `pill_memory()`
with the project. Dismiss applies across sessions. Snooze applies to the current
session. A material geometry change or an explicit reset clears the entry.

`src/ai_ambient_coach.cpp` submits verified findings to the same pass as board
checks. The default quiet interval is 250 ms after the last edit or drag. The
view can reduce the limit from three to zero. A score below 0.9 cannot produce a
pill. Confidence, severity and improvement ratio determine priority. Rule, net,
reference and layer identify one hazard. Use a local geometry ID independent of
the revision. The fallback grid is 50 micrometres. The full review retains all
evidence. See `tests/test_ai_quiet_watch_incremental_codesign.cpp`.

Build `kr_studio_patch` and `hyperroute` in the same directory. Set `KR_ROUTER`
to the router path. Set `KR_STUDIO_PATCH` if the helper is elsewhere.
`src/studio_patch.cpp` reads one JSON request of at most 32 MiB from standard
input. It has no command options. It calls the parser in `src/ai_prompt_refiner.cpp`
or the Code Mode compiler in `src/enclosure_code_mode.cpp`. It returns a diff, a
starter script or the SHA-256 of the verified STL. The studio allows 90 seconds
per helper call. The Code Mode limits include 65536 script bytes, 256 operations
and 100000 triangles. The solid must pass the mesh, wall and collision checks.
Fit depends on the component dimensions in the board and the compiler defaults.

Start with a verified Prompt-to-PCB project. Enter one instruction per turn.
Use a reference such as `Move connector J1 to the left edge`, then
`Tighten enclosure height to 12 mm`, then `Swap regulator U1 to AMS1117-2.5`.
The first patch supplies `enclosure.hr` if absent. Height sets the single numeric
`let head` binding above the PCB in millimetres. The connector must have an edge
placement. Only its nets can change copper. A regulator swap requires one
catalog AMS1117, a separate BOM row, one VOUT rail and sufficient input voltage.
Check load ratings before manufacture. The SPICE test uses an ideal regulator.
The C++ host API also accepts a buck with a host-supplied model and proof.

The studio stages the current files in a new folder. It compares the edited
objects with the last published revision and retains manual protections between
turns. It replaces only selected JSON tokens, KiCad fields and script parameters.
A conflict shows the operation paths and old and proposed values. The studio
cannot override a conflict. A host can confirm an exact manual diff in C++.
Only the editor can remove a lock. A full rebuild stops if files changed or if
a patch exists. The studio checks the source inventory again after verification.
KiCad 10 must report zero ERC errors, DRC violations and open connections. The
local circuit probes use ngspice when installed and the existing analytical check
otherwise. The live test in `tests/python/test_prompt_studio_ui.py` requires both
environment variables, KiCad 10 and ngspice.

## Fitted assembly compliance and alternate parts (item 685)

Construct `ComplianceAuditor` with the review date and jurisdiction. Call `ingest`
once per local document, then `audit` on each `AssemblyVariantReport`. The join
uses manufacturer, MPN, package, assembly revision and jurisdiction exactly.
DNP removes a part from the screen. BOM and position export exclusions do not.
Reports retain the variant, reference, object ID, review date and matched
evidence. A failed check takes precedence over unknown evidence in the rollup.
An empty fitted list stays unassessed.

The input is a normalized subset. Supply a JSON object or an XML `Declaration`
with the same scalar attributes and one empty `Substance` child per JSON
`substances` row. Use `standard`, `kind`, `manufacturer`, `mpn`, `package`,
`revision`, `jurisdiction`, `issuer`, `signed`, `issued`, `retrieved` and `expires`.
Dates use inclusive YYYY-MM-DD calendar days. The caller verifies the signature
before setting `signed`. The auditor records SHA-256 over the exact input bytes.
Malformed documents throw before insertion. Missing, unsigned, future, expired
and ambiguous evidence stays unassessed. Repeated identical bytes count once.

* `IPC-1752A` and `IPC-1754` each carry one `rohs` or `reach` declaration.
  Both need an explicit `complete` attestation and rows with `scope`, `cas`
  and mass `ppm` (at most 15 mantissa digits). For RoHS 2011/65/EU and (EU) 2015/863, report all ten
  totals per homogeneous material, including zeros. Use group keys 18540-29-9
  for Cr(VI), 59536-65-1 for PBB and 32534-81-9 for PBDE. Cadmium has a
  100 ppm limit and the other nine have 1000 ppm limits. A lead row may give
  `exemption`, `application`, `valid_from` and `valid_until`. Use `6(c)` for
  `copper_alloy` up to 4% lead, `7(a)` for `high_melting_solder` from 85% lead
  and `7(c)-I` for eligible `glass_or_ceramic`. The supplier provides the
  applicable exemption period and application classification.
* For REACH, give SVHC concentrations per article. Above 1000 ppm (0.1% w/w)
  triggers disclosure review. An explicitly complete empty list declares no
  SVHCs. The caller supplies the applicable candidate list classification.
* `IPC-1755` with kind `3tg` gives `tin`, `tantalum`, `tungsten` and `gold`
  separately. Only `conflict_free` and `not_present` pass. An `adverse`
  response fails the screen.
* `snapshot` with kind `lifecycle` gives `lifecycle` and boolean `single_source`.
  Risk rises from active and multi-source to single source, NRND, LTB and EOL.
  Only `Active` with multiple sources passes.

`AlternateEquivalenceChecker::check` looks up the candidate's own evidence.
It checks package, footprint, nominal value and the complete pin map, minimum
guaranteed voltage, current and power after derating, both temperature bounds
and maximum tolerance. Supply ESR and dielectric for capacitors. ESR may
decrease and dielectric must match exactly. For parts where neither applies,
leave both requirements empty and set `omit_capacitor_checks` on the requirements.
Each parameter and evidence category has a separate result.
The output supports engineering review and makes no legal certification or
change to the assembly.

## Change approval and requirement coverage (item 687)

`EcoApprovalLedger` holds one change and its successive revisions. Supply trusted signer names,
Ed25519 public keys and roles separately from the audit file. Sign the bytes from `payload`
with the matching seed or an offline signer. Each required role gets one vote. Distinct signers
are counted by public key so an alias cannot vote twice. Pass fresh file and design hashes to
`edit` after every change. It retains the old proposal and signatures as `STALE_EDITED`, even
on a revert. Reordering change items alone leaves approvals current. `audit_json` numbers
revisions from one. The caller protects the trust list, private keys and stored history.

`ReqIfTraceabilityEngine::create` writes a scalar OMG ReqIF 1.2 exchange. The schema uses the
20110401 namespace and fixes `REQ-IF-VERSION` to `1.0`. Supply the creation time as `YYYY-MM-DDThh:mm:ssZ`.
`parse` retains the identifiers, hierarchy and relation direction for re-export through `xml()`.
It accepts UTF-8, the default namespace and scalar string, integer, real, date and boolean values.
It limits input to 4 MiB, 50,000 elements, 48 levels and 64 attributes per element. DTDs,
custom entities, rich text and enumeration values are outside this profile.

Use the attribute definition names `Text`, `Revision`, `Limit`, `Unit` and `Variants`.
An empty variant list applies everywhere. Otherwise list assembly IDs separated by commas.
Link a requirement in either direction to objects of type `Design` and `Check`. Their long names
are the exact build keys, for example `Net:VCC`, `RefDes:U1`, `Layer:F.Cu`, `Variant:A`,
`Rule:clearance`, `SPICE` or `IPC-D-356A`. `linked_requirements` looks up either key.

For each applicable check supply one evidence record from the verifier. The caller computes
the board, schematic and available report SHA-256 values from the current files. Coverage checks
these against the record, the requirement revision and its digest at verification time. Regenerating an exchange at a
later date or excluding another variant leaves the current variant's evidence intact.
Neither XML nor an absent report can establish a pass. A waiver needs a compliance officer's
signature over `waiver_payload()`, a rationale and a future expiry. Times are UTC Unix seconds.
`coverage` returns individual reasons and `json()` counts each status per variant. A current
failure takes precedence over stale evidence, then unresolved checks, signed waivers and passes.

## Assembly stock

Call `allocate_assembly_stock` with an `AssemblyOrder`. Supply one batch for each
board and variant. Give the board count and the assembly report for that batch.
For each fitted reference, give the pin numbers and signal names in
`by_reference`. List only the alternate parts that you approve for that reference.
The base assembly has an empty variant name. The allocator ignores parts marked
DNP. It includes fitted parts even if the export profile omits them.

Supply local public offers with a stock date in the inclusive date range.
A channel and offer ID identify one stock pool. Repeated IDs in the same channel
make the input invalid. The manufacturer, order code and package must identify
the fitted part or an approved alternate. The package and the full pin map must
match the fitted part. The allocator does not use prices or contact a supplier.

The search processes board, variant and reference names in that order. It tries
the fitted part first, then alternates in part key order. It checks offers in
channel and ID order. A shortest path can move earlier assignments to other
approved offers to fit more units. Each candidate offer check and each edge
inspection in the search uses one step of `search_limit`. If the limit stops
the search, the result is `unknown` and has no assignments.

`format_assembly_stock_json` gives the required quantity and shortage for each
reference. Each assignment gives the number of fitted units and a zero-based
index into `purchases`. Each purchase gives the stock date as [year, month, day].
The allocator applies the minimum order and rounds up to full packs once for all
units assigned to an offer. The purchase cannot exceed the stock. A shortage
report retains the maximum number of units that the order can fit.

## Variant circuits and bus startup

Call `compare_variant_circuits` with the baseline assembly first. Use one
`AssemblyVariantReport` for each build of the same board. Supply one link per
part in the circuit model. Split copper at pads and junctions. Give each segment
its length in whole micrometres. Use the same node name only for the same point.

Each row retains all copper. Only fitted parts add electrical links. BOM and
position file filters have no effect on fit. Each cell gives the function,
its condition and the fit decisions for its members. The `changed` flag compares
the condition with the first row. Each decision gives the part ID, the source
of its DNP flag and the stubs at its pads. A stub starts at a free pad. It ends
at the first branch, fitted pad or declared terminal. The length is the sum of
the intervening segments. A through pad or a loose track with two free ends
does not give a stub.

Declare the member references and the ordered terminals of each required path.
A feedback divider needs the output, sense and return terminals. Each leg must
have a path through fitted members without a detour through another terminal.
A copper short fails this check. A jumper group permits at most one fitted link.
For a pass FET, give the minimum gate voltage, maximum source voltage and maximum
threshold in millivolts. The minimum gate-to-source voltage must exceed the
threshold. Give the gate path if its bias depends on fitted parts. A missing
bias path leaves the bias unknown. This check does not predict on-resistance.

Call `solve_i2c_startup` with one to eight targets and an expansion budget.
Use unshifted addresses from `0x08` through `0x77`. Each strap map gives one
permitted assembly choice. The default map leaves all reset addresses unchanged.
For each reset case, list the active enables and asserted resets. A common GPIO
name controls all targets on that line. A missing pin name means that the
target has no such control. A disable, reset or brownout clears a volatile
address. Use `prior_addresses` and `brownout` to describe a partial power loss.

The model permits one mux. Channel zero on a target means the main bus.
Channel zero on the mux disconnects the branches. Declare the mux channel for
each reset case. An unknown channel gives an inconclusive result. A command
must have exactly one listener on the selected bus. This includes the mux.
The final state must let the master reach each target at its required address
on its own channel. Different branches can reuse an address.

The breadth-first search counts one expansion for one strap and its full set
of reset cases. It uses the input order for targets and straps. It tries mux
channels in numeric order. A brownout is an external event, never a command
that the solver can use to reach the goal. `replay_i2c_startup` checks each
candidate sequence from every reset case. Only a successful replay gives
`feasible`. A rejected replay does not prove that all sequences fail. Only an
empty search queue gives `infeasible`. If the budget stops the search, the
result is `inconclusive` with `budget_exhausted`.

## Offline BOM change orders (item 688)

Pass three `PlmBomSnapshot` values to `PlmBomReconciler` in order of approved
baseline, released export and candidate. The baseline's `bom_revision` is the
expected export revision. A part's `revision` can change within that export.
The candidate can carry a new BOM revision. Each snapshot covers one assembly.
Match by a stable `line_id` across all three, even when the IPN changes.

The JSON object contains `bom_revision` and a `lines` array. Use the fields below
for each line. CSV uses the same columns in this order with `bom_revision` first.
The two lists are JSON arrays inside CSV cells. An empty BOM has one CSV row
with only the revision filled in.

```json
{"line_id":"42","ipn":"P12","revision":"B","value":"1k","manufacturer":"M","mpn":"R10",
 "aml":["M/R11"],"refdes":["R1","R2"],"quantity":2,"variant":"standard","dnp":false,
 "unit_cost_micros":125000,"lead_time_days":7,"lifecycle":"active"}
```

An explicit empty `aml` means only the primary MPN is approved. Quantity counts
all listed references, including DNP placements. Each reference occurs once per
variant. Cost uses millionths of one common currency. The order reports the
change in total fitted cost and longest fitted lead time against the released
export. Both deltas are null while the order is on hold.

Call `handoff()` for the manifest and CSV. If production changed a line and
the candidate differs from that change, pass its `line_id` and `conflict_sha256`
to `acknowledge()` with a reviewer ID, a positive sequence number and a choice
of `KEEP_PLM` or `USE_ENGINEERING`. Repeat an identical decision safely. Use a
higher sequence to change it or to `REVOKE` it. Pass a partial JSON
`conflict_acknowledgements` array to `import_acknowledgements()` to apply a
batch. An invalid entry rejects the entire batch. Each digest covers the three
input hashes and the line ID. A new review must use the latest decisions for
those inputs. Only the manifest's `ready_for_plm_import` releases the whole
order, including the final check for duplicate references across chosen lines.

## Portfolio part impact

Supply one `ProjectSnapshot` per board revision with a unique project ID,
owner, release stage and affected certifications. Populate its lines directly
or call `add_variant` for each consistent `AssemblyVariantReport`. The import
binds the board, project and BOM digests, takes the footprint from the assembly
and retains DNP references. Supply the component revision, IPN, package, approved
alternates and design limits locally. Quantities are component counts for the
year and the build. Each variant and reference pair must be unique.

`WhereUsedIndex` lists primary and alternate uses, including DNP. Lookup folds
ASCII case and trims outer spaces while preserving suffixes, punctuation and
internal spaces. Part revisions match exactly. The SHA-256 baseline covers all
snapshot fields in canonical order. Both the analyzer and the planner compare
the entire current portfolio against the index before processing any notices.

Pass local CSV text and an explicit ISO calendar date to
`ObsolescenceImpactAnalyzer::analyze`. For example, this correction narrows
the affected build dates to January.

```csv
id,version,issued,manufacturer,mpn,revision,from,through,status,last_time_buy_date,evidence
N7,1,2026-02-01,Maker,IC-47,B,,,EOL,,bulletin-7
N7,2,2026-02-10,Maker,IC-47,B,2026-01-01,2026-01-31,EOL,,bulletin-7b
```

Use globally unique notice IDs. The highest positive version issued by the
analysis date replaces all earlier versions of that ID. Identical repeats
coalesce. Conflicting copies fail the import. Blank revision means all revisions.
Build dates use inclusive bounds, with either end optional. Unknown status,
missing evidence, ambiguous manufacturer or uncertain applicability produces
an unassessed review. Only confirmed affected projects and populated lines
contribute to totals. Count each line once even if several sources are affected.

An unopposed `ACTIVE` notice for another approved source mitigates exposure.
Without one, `EOL`, `OBSOLETE` and expired or urgent `LTB` are critical.
An LTB date today or up to 30 days away is urgent, 31–90 days is soon, and
later dates are monitored. A `PDN` without a buying deadline is critical and
a dated one uses the same urgency tiers as `LTB`. Other LTBs, `NRND`, `PCN_DIE_SHRINK` and
`PCN_PACKAGE_CHANGE` are high risk without coverage. The report lists notice
evidence, owners and certifications in JSON and summarizes the affected builds
in Markdown and HTML, ordered by severity, project, variant and reference.

`ReplacementPropagationPlanner::stage` checks each affected position against
the proposed part's pin map, package, footprint, courtyard, ratings, assembly
limits and required RoHS, REACH and AEC-Q declarations. A candidate needs
active lifecycle evidence. A failed check blocks the whole project proposal.
Promoting an existing alternate removes its redundant approval. `ProjectEco`
records both part identities and both snapshot digests. `preview` returns a
copy, verifies the input and output digests in either direction and never writes
a release. The caller retains approval authority. See `tests/test_where_used_eol.cpp`.

## Logical multi-board systems (item 900)

Use `kr::system_match::synthesize` before layout.
Give each board an area limit.
Give each block an area and a list of permitted boards.
An empty list permits all boards.
Declare one source block and one destination block for each net.
Declare a direct mate, a flex bridge, or a cable for each link.

The search accepts up to 512 blocks.
It tries 10,000 block placements by default.
It selects the best complete allocation that it found.
The cost is the total number of bridge crossings.
The search uses the link order to resolve equal path lengths.
Check `placement.truncated` before you use the result.
The function throws if it finds no complete allocation.

Each used link gets two board headers, `/A` and `/B`.
Each cable or flex bridge also gets two plugs or sockets, `/L` and `/R`.
Use separate IDs for boards and harnesses.
Each header accepts up to 65,535 contacts.
The net IDs set the initial pin order.
One header can have both terminal pins and through pins.
Local nets need no contacts.

Use `assign_csv` for a complete pin list.
Use the header `connector,pin,signal`.
Use one row per contact.
Quote fields that contain commas.
The import keeps the previous list if any check fails.
Use the same mating view for both pin-1 marks.
The keys must have opposite polarity.
The signal names must agree exactly, including the polarity suffix.
Use `System::conductors` for the approved cable and flex pairs.
Put the smaller connector ID first.
Supply all pairs if you supply a schedule.
Without a schedule, only equal pin numbers can connect.
Keep this schedule separate from the measured wires.

Use `match` to locate a fault.
Use `Proposal` to exchange two signals on the same connector.
Both signals must use the same set of headers.
Review the full diff before approval.
Approval and Undo check the full system snapshot.
Call `manifest` after a change.
It returns sorted records with byte counts and a SHA-256 digest.
The records include the allocation, logical paths, contacts, and wiring.
This in-memory model does not write board files or the item 788 assembly manifest.

Use `assemble_extracted` for a passive point-to-point lane.
Supply a nonempty section list for each contact pair on the path.
Supply separate launch and receive sections.
Give each section a unique ID.
Use one Nyquist frequency in GHz for all losses.
The assembler keeps each section and its contact pair in traversal order.
An empty contact identifies the driver or load.
Check `trial.overruns` for delay, loss, skew, and impedance errors.
For item 801, give `check_reach` the last section ID at the port.
Supply launch jitter and each section's jitter in ps.
The reach check adds all downstream losses and jitter once.
Only a `pass` meets both eye budgets.
The check does not model active repeaters or extract geometry.

## Live assembly review (item 693)

`McadInteractiveBridge` works on an open, caller-owned `McadHostSession`.
Supply a trusted [IDX baseline](IDX.md), one unique reference and centred
courtyard per component, and the trace and copper-zone exclusion rectangles.
The board owner supplies the clearance in nm. The adapter accepts one rectangular
outline, centred mounting holes, rectangular keepout polygons in corner order
(low, top right, high, bottom left), and rectangular height limits. Components
rotate in quarter turns. A hole uses the square enclosing its drill, rounded
outwards to whole nm. Witnesses are exact for these envelopes. Either side
can select by persistent ID or reference, or resolve an exact assembly focus box
to a single instance. An ambiguous box fails.

Serialize host edits and bridge calls on the host event loop. Call `rpc` in
process or `serve_once` with inherited local pipes. The host assigns the side
of each endpoint. Each frame has a four-byte little-endian byte count and one
JSON-RPC 2.0 request or response, up to 1 MiB. Use a string request ID and an
object for `params`. A baseline must fit in 522240 bytes so one commit event
can carry both IDX records. The bridge opens no sockets or files.

1. Send `handshake` with `host` (`ipc`, `localhost`, `127.0.0.1` or `::1`),
   `baseline_sha256`, `origin_mm` (XYZ in mm to 1 nm), `unit` (`mm`), `Z_up_handedness`
   (`right`) and `quarter_turns` (0 through 3). The camera transform reverses
   board Y, turns counterclockwise around Z, then adds the assembly origin.
   Change geometry stays in the IDX board frame.
2. Send `propose` with a unique `proposal_id`, `author_side` (`ECAD` or `MCAD`),
   `baseline_sha256`, `rationale`, `target`, `kind` and `delta`. Strings in the
   review record use printable ASCII. Link a replacement to the other side's
   proposal with `counter_to`. A locked edit requires `override_lock_ack` and
   a trusted ECAD verifier that checks the signature over the request, including
   its resolved ID and exact delta. The verifier runs again at commit.
3. Read `before`, `proposed` and any interference. A suggested
   `counter_offset_nm` is added to the proposed position. The other side
   sends `accept` or `reject` with `proposal_id`. Only acceptance authorizes
   the suggested position. Use `poll` with a zero-based event `cursor` on
   either endpoint to receive decisions and selections. Advance after each
   record. A null result means there are no more events.
4. ECAD sends `commit` with `baseline_sha256` and selected proposal `ids`.
   The bridge checks the selected set together and reads back the new IDX
   snapshot before publishing it. `sync` takes `baseline_sha256` and returns
   the new baseline, or null when current. ECAD can send `rollback` with
   the current `baseline_sha256` to restore the preceding snapshot once.
   An external change to the assembly, its datum or its identity map
   invalidates outstanding proposals. Start a fresh session to rebase.

| Change kind | Wire delta |
|---|---|
| `MoveComponent`, `EditMountingHole` | Relative `[dx,dy]` in nm |
| `RotateComponent` | Signed change in millidegrees |
| `EditBoardOutline`, `EditKeepoutRegion` | Replacement `[[xmin,ymin],[xmax,ymax]]` in nm |
| `SetMaxHeightZone` | New positive height in nm |
| `HighlightSelection` | Null for an ID or reference, or two XYZ corners in assembly nm with an empty target |

`transcript_json()` preserves the ordered reviews, approval digest and undo
history. Its `baseline`, `commit` and `rollback` values are standalone
`idx-1` documents. A commit carries `SendChanges` relative to the previous
baseline. The content hash covers the IDX geometry, sources, project context,
courtyards, copper envelopes and clearance independent of transaction order.
It identifies the live assembly revision. Saving a native board and running
its refill and electrical checks remain the board owner's [IDX workflow](IDX.md).

## Ordered rigid-flex folds (item 612)

Call `audit_rigid_flex_folds()` with the flat `MechAssembly` and the sidecar text.
Set `schema_version` to 2. Keep the four arrays from version 1 and add this object.

```json
"fold_sequence": {
  "root_region": 0,
  "steps": [
    {"bend": 0, "parent": 0, "child": 2, "radius_nm": 1000000, "neutral_z_nm": 0}
  ],
  "bodies": {"base": 0, "tail": 2, "U1": 2, "post": null}
}
```

Count indices from zero. Select a rigid root in `stackup_zones`. Each other rigid
region must have one parent. A planar flex tail can also be a child. Use each
`bend_zones` index once. Steps run in array order.
A step moves the child, all its descendants and their mounted solids. It also moves
the axes of later steps on those regions.

In flat board coordinates, `axis_nm` at `neutral_z_nm` is the tangent line at the
start of the bend. Point the axis so that its cross product with board +Z points
toward the child. Use the right-hand rule for `angle_deg` (nonzero, up to 180 degrees
in either direction). The centre is one radius below the line for a positive angle
and above it for a negative angle. The neutral surface uses an arc length equal to
the radius times the absolute angle in radians. Supply a radius at least as large
as `min_radius_nm` and allow this length of flexible material before the child.

List every solid by its unique assembly name. Use a fold tree region index for a PCB
section or a mounted solid. Use null for a fixed enclosure solid. Supply at least
one PCB solid per region in the tree. Use `load_mech_step()` for local STEP solids.
The check includes hidden solids. It excludes pairs fixed to the same region,
contacts within the enclosure and the deforming bend material itself. It does
not estimate fatigue life. Missing or unsupported geometry gives `Unknown`.

The report records the flat pose and each end pose. A gap at or below the limit
within the STEP closure tolerance counts as contact. For each interval, the check
bounds travel from the midpoint by the largest vertex speed times the half angle.
It subdivides uncertain intervals in travel order. The first failure gives the
step, the signed angle interval and a witness in assembly millimetres at its last
angle. If the subdivision budget runs out before the check can certify clearance
or locate the first contact to the requested resolution, it reports `Unresolved`.

## Working sheet selection (item 678)

Call `kr::PanelPackingOptimizer::optimize` with a `PackingOrder`. Choose from
18 × 24, 16 × 18 and 21 × 24 inch stock and 400 × 500 mm stock with `catalog()`,
or supply custom sheet dimensions. Replace the example sheet prices with
supplier quotes. Coordinates use mm from the upper left, with Y increasing
downward. Give every design its stack and setup identifier, simple outline,
component envelopes and quantity per kit. The placement origin is the upper
left of the turned outline bounds. Rotation is counterclockwise. Grain lock
allows a half turn, placement lock fixes the orientation and the optional
10 degree weave offset applies to all designs.

The search compares a uniform unturned grid with repeated strips, half-turned
pairs fitted into notches and a depth-first search on the requested lattice.
The lattice starts at the usable corner of the sheet and locates the entire
component envelope. The trial budget applies separately to each sheet and cut
method. The lattice stops at 32 copies, pair matching at 32 vertices and arrays
at 4096 copies. `search_limited` flags a truncated search. A completed lattice
search covers that lattice only. An empty frontier means no candidate passed.

Each proposal goes back through the geometry checker. `legal` also compares
the supplied cuts and bridge centres with the rebuilt plan. All four rails
must meet the shop minimum. Use keepout boxes that include the clearance
around tooling and marks. The centroid check assumes uniform laminate density.
V-scores require rectangular outlines without overhangs. Every edge extends
across the sheet and must miss other board interiors and tooling. Pure routing
reserves a cutter pass on each side of the waste web. Bridge centres follow
the edge pitch limit, including the distance around corners. These are planning
estimates. The production exporter below checks actual circuits and supports
a narrower set of rectangular layouts.

The frontier minimizes order sheet count and cost per ordered kit and maximizes
outline area divided by total stock area. It keeps one layout per equal result
and ranks by those objectives in that order. Each X-out costs one kit per sheet.
Apply the yield in thousandths to the remaining kits across the order and
round usable kits down. Scrap is unused laminate area per sheet including
rails. Setup is paid once. Cutting cost uses full score lengths or perimeter
less the retained bridges. `json` records the baseline and frontier with
zero-based sheet and design indices. `svg` draws a checked layout.

## Regional routing (item 744)

Build a `RegionalStackMap` from the three JSON documents in `RegionalSidecar`.
Keep the map alive during the call to `route_board()`.
Set `RouterOptions::regional_stacks` to its address.
The default null pointer keeps the usual search and cleanup.

Use KiCad copper layer names and native coordinates for the zones.
List the zone bindings in the same order as the rigid-flex polygons.
Each binding names a zone ID and a material stack ID.
Give a continuous foil the same physical ID on both sides of a boundary.
Keep all three documents with the board.
Read the export warning in `RouteResult::notes` (`RegionalSidecar::native_loss`).
KiCad 10.0.9 cannot store the regional constraints.

The grid router checks each track step and each via against the map.
It skips cleanup because pull-tight can move a track across a boundary.
The router checks the retained copper and the new copper before it returns.
A violation stops the call with `std::invalid_argument`.
An open path can still give an incomplete route.

Call `audit_regional_stack(board, route, map, frequency_hz)` for the local
references, impedance and flight time of each track or arc interval.
Check `unassessed` before you use a result.
After a native edit, check the complete `KiCadPcb` with the same map.

## Interactive rigid-flex bends (item 673)

Give `RigidFlexFoldEngine` a flat `FoldBoard` and an ordered array of `FoldBend`
records. All dimensions, including the planar points and copper shapes, are in
millimetres. Use unique identifiers made of ASCII letters, digits, dots, hyphens
or underscores. Supply one strictly convex outline per rigid island and flex
bridge. The outlines must have disjoint interiors. A bridge shares an edge with
each of its two islands. The named root and directed links form one tree.
Supply each component box in flat coordinates with its mounting island, and
each stiffener with its bridge, island, material and Z range.

Copy `bends()`, move the line origin, edit its radius, direction, signed angle
or fraction, or reorder the array. Pass the result to `edit()` once per gesture.
Undo and redo restore the ordered records together. `save()` writes versioned
hinge records at round-trip precision. `reload()` validates them against the
same flat board and topology before committing an edit. Fabrication geometry
is never rewritten.

The axis and positive rotation follow item 612. Supply the neutral height
relative to the stackup midplane, including asymmetric copper and coverlay.
At each fraction the arc consumes radius times absolute current angle in
radians. `map()` bends each point up to that length, then applies the exit
tangent and the rigid transforms of its ancestors. `preview()` and `sequence()`
share this calculation. The latter starts flat and applies the edited fractions
in order. Meshes split at tangent lines and at most every five degrees on the
arc. OBJ uses one-based faces, vertex RGB and copper lines. JSON uses local
zero-based triangles and ordered vertices for copper paths.

Rigid islands, mounted boxes and planar stiffeners on different islands use
bounding boxes followed by the same signed solid clearance test as item 612,
with triangular faces. Enclosure planes also check the extrema of
the curved skins between mesh vertices.
The result includes the closest pair and every contact at or below the selected
gap. Flexible skins are excluded from solid pairs. Use item 612 for swept
intervals between poses. Invalid geometry or membership, an arc that cannot
fit, a deforming stiffener or an unresolved solid raises `std::invalid_argument`.
Withhold the preview on these errors.

`audit()` checks the full designed arc even when the slider is flat. The
IPC-2223E bend profile uses 10 times flex thickness for one or two static
layers, 20 for more static layers and 100 for dynamic flex. It checks vias,
surface pads, component footprints, sharp trace turns, a 15 degree tolerance
from perpendicular, overlapping parallel runs on opposite layers and 0.5 mm
of stiffener overlap past the transition. Review findings before fabrication.
These checks cover the supplied design features and do not predict fatigue life.

## Production panel and assembly files (item 619)

For a production panel, give `tools/panel_build.py` the limits file and the
source boards in index order. Use the existing `--limits` and `--output` options.
The row modes (`score` and `tabs`) keep their original inputs and output.
The following example uses two 20 mm wide boards. The first is 20 mm high.
The second is 27 mm high. All positions start at the upper left and Y increases
down the board. Dimensions in the limits file are integer micrometres.

```json
{
  "method": "production",
  "rail_um": 8000, "fiducial_um": 1000, "tool_hole_um": 2000,
  "copper_gap_um": 500, "part_gap_um": 2500, "score_width_um": 400,
  "cutter_um": 2000, "tab_um": 4000, "drill_um": 500, "pitch_um": 800,
  "layout": {
    "width_um": 85000, "height_um": 40000, "slots_um": [28000],
    "instances": [
      {"source": 0, "revision": "A", "x_um": 8000, "y_um": 0, "rotation": 0,
       "flip": false, "rows": 2, "columns": 2, "marks_um": [[3000, 3000]]},
      {"source": 1, "revision": "B", "x_um": 50000, "y_um": 0, "rotation": 90,
       "flip": true, "rows": 2}
    ]
  }
}
```

Each instance gives the upper left corner of the transformed outline. A flip
reflects local Y and exchanges the two faces before a counterclockwise quarter
turn (0, 90, 180 or 270 degrees). Use a two-layer board with equal face treatments,
a symmetric layer stack and no 3D models for a flip. All sources must use the same
stack, layer list and setup. Supply standalone boards with rectangular outlines.
The tool rejects shapes it cannot check. It uses the anchor, pad and fabrication
or courtyard bounds for the part check. Supply the actual body outline.

The grid repeats in row order. Each slot starts at the specified X position,
uses the cutter width and has two perforated tabs per row. Other internal
edges and rail joins use full V-scores. Fill the space between the two rails.
A gap, overlap, cut through a board or insufficient clearance stops export.
Give local fiducial centres relative to the original board outline in
`marks_um`. The two rails carry the global marks and tooling holes.

Put `kr_cpl_orientations.json` beside the limits file. Use the exact footprint
identifier (including any library prefix), MPN and polarity pad number. This
example is test data. Approve each entry against the package drawing before use.

```json
{
  "schema_version": 1, "assembler": "Line 2", "bottom": "negate",
  "entries": [
    {"family": "QFN", "mpn": "QFN-1", "pin": "1", "ipc_zero_deg": 0, "offset_deg": 90},
    {"family": "Diode", "mpn": "Diode-1", "pin": "1", "ipc_zero_deg": 0, "offset_deg": 90}
  ]
}
```

The CPL uses mm, Y up, with the panel origin at the upper left. Subtract the
IPC-7351B zero angle from the board angle. For a bottom part with `negate`,
negate X and subtract this angle from 180 degrees. With `normal`, keep X and
the angle. Add the assembler offset and reduce the result modulo 360 degrees.
Use 0, 90, 180 or 270 for either table angle. Component angles can be fractional.
The C++ position audit accepts the same table in `orientations_json`. Select
the matching profile, for example `mm,all,board,negate,all,include,exclude`.

Check `.assembly.json` for the board hashes, revisions, instance transforms,
table hash, rule and polarity pad position. Compare the top view in `.pins.svg`
with the polarity marks. An absent rule or missing unique pad gives
`orientation_unverified` and a blank rotation. Do not send those rows to a
placement machine. The tool checks the combined `.cpl.csv` and the separate
`.top.csv` and `.bottom.csv` against each source. It groups the `.bom.csv`
by manufacturer, MPN, package, value and face. DNP and applicable export
exclusions apply before output. KiCad 10.0.9 must report no violations or
unconnected items on each source and on the panel.

For an offline estimate, pass an `AssemblyCatalog` to `calculate_assembly_cost`.
Give the snapshot date, channel, currency, part offers and all fees in
millionths of the currency unit. Add the fixed cut-tape or reel loss once per
distinct fitted part before the minimum order and pack rounding. The subtotal
includes one feeder fee for an extended part, even if both sides use it.
Add setup once per fitted side. Each selected quote must have the catalog date.
A stale or unknown snapshot or incomplete calculation gives no total.

## Local pre-route estimates

Call `kr::routability::predict` on the current DSN board after rule floors. Supply the expansion
budget, the local model bytes and their separately approved SHA-256 digest. Omit the last two
arguments for the fixed estimate. The caller must check project consent and the approved
runtime, rules and checker manifest before use. The library reads no files and starts no workers.
No placement, routing or verification path calls it. A prediction cannot certify a route.

Each copper layer has 64 tiles. The first tile is at the lower left of the outline box.
Count pins per square millimetre. Spread each net's half-perimeter wire length times its
width plus twice its clearance over the tiles in its bounding box and the copper layers.
Use whole tiles for a straight net. Approximate obstacles with clipped boxes and cap the
blocked fraction at one. Include existing via spans, wires and keepouts. A package with four
or more pads supplies an escape estimate from nearest pad pitch. These are coarse features.
Overlapping boxes can count the same area twice. The estimate cannot resolve a narrow slot.

The CPU reference uses ordered binary64 operations. A tile has seven channels, a four-neighbour
mean on its layer and a mean over nets that connect its pads. The board pools peaks.
The two controls use peak pin density and peak fixed demand. The boosted trees fit residuals
with 12 stumps. The raster network learns centre and surround weights. The graph network also
learns weights for messages through the nets. Two further fits remove the net messages or
the spatial neighbourhood. Each network uses six shared filters and 64 full passes in digest
order, with fixed initial weights. Separate fits predict a board failure and tile conflicts.

Use `compare` with disjoint training and evaluation families. Supply one permission per use,
a digest of each input with its rules and settings, and the matching outcome from the authorized
export. Freeze the feature digest before routing. The comparison and the SVG reject stale features.
Supply only measured outcomes at the same expansion budget.
Leave missing counts and incomplete conflict cells absent. A known failure has at least one
open connection, residual overflow or new DRC error. All three counts must be known.
Use complete negotiation passes for hotspot labels. A conflict that the endgame clears
does not count as final overflow. Keep the demand map if the training tiles lack either class.
The comparison returns weights for separate review. It cannot approve or install a model.

The primary score is the mean of family Brier scores for failure, including the demand
fallback on abstentions. Lower is better. Compare each candidate with the better of the two
controls on the same boards. Require predictions in at least two independent families.
Report every board with a higher loss by input digest. The other metrics use measured targets.
Board calibration excludes abstentions and gives the Brier score, ten-bin expected calibration
error, rank correlation with ties and abstention rate. Tile precision and recall use the displayed
map at a threshold of 0.5. Report each family and each size group below or above 100 pads,
with 100 in the larger group. Leave undefined metrics empty.

A missing or invalid model, a different budget, fewer than two connected nets, a feature peak
or net count outside the training bounds, or a risk within 0.05 of 0.5 leaves the clean
probability unknown. Keep the demand map and risk in that case. `floorplan_svg` shows the
selected layer, pads, map source and probability or unknown. The model format binds the
feature schema by SHA-256. Never use a digest from the model itself as approval.

### Synthetic checks for item 627

Run `kr_tests "[ai-routability]"` to repeat the trials in `tests/test_ai_routability.cpp`.
These are routing experiments on synthetic inputs. No private item 626 examples were available.
Use one routing thread, a 100 micrometre grid, two negotiation passes and a limit of 500,000
expansions. Check final connections, track overlaps and clearance. All boards have fewer
than 100 pads and one routing layer. The table gives the primary Brier score on 29 December 2026.

| Fit and held-out layouts | Pins | Demand | GBDT | CNN | GNN | No edges | No raster |
|---|---:|---:|---:|---:|---:|---:|---:|
| Mixed fit, five branch, elbow and crossing boards | .2400 | .0696 | .2640 | .1507 | .1150 | .1507 | .1094 |
| Parallel pairs, four chain and fan boards | .3400 | .0457 | .0261 | .0654 | .0776 | .0654 | .0766 |
| Added slanted pairs, same four boards | .3400 | .0457 | .0012 | .0820 | .1065 | .0820 | .1021 |
| Same enlarged fit, four unseen tapped rail and staggered connector boards | .3400 | .0402 | .0012 | .0819 | .1059 | .0819 | .1021 |

On the mixed set, the trees lost to demand on all five boards. The CNN and the fit without
edges lost on both branch and both elbow boards. Both abstained on the crossing.
The GNN and the fit without raster neighbours lost on the two blocked boards and abstained
on the other three. Pins lost on the two blocked boards. No method found a true hotspot
at the 0.5 threshold. The crossing had conflicts in negotiation but finished clean.

The parallel fit abstained on both fan boards. One covered family was insufficient.
All neural fits lost on both chain boards. After adding slanted pairs, the repeated test
only checks coverage. On both sets with the enlarged fit, all neural fits lost on every board.
Pins lost on both blocked layouts and the open-channel fan in the chain and fan set, and on
the two blocked layouts in the last set. The trees had no losses on the channel sets.
On the unseen layouts, the trees gave a calibration error of .0344, rank correlation of 1
and zero abstentions. These cases test a full-height wall. They do not establish accuracy on
other barriers or private boards. Keep the control pending an independent authorized comparison.

## Routing guidance and ghost moves

`AiRoutingGuidance` defines the offline `--ai-guide` contract (CK-4, item 774).
The CLI leaves it off by default. With `--ai-guide` the blend defaults to 0.35.
`--ai-guide-alpha` alone has no effect. A zero blend bypasses the override
and adds nothing to the report. The CLI ranks multi-pad nets by increasing
half-perimeter of their pad box, breaking ties by board index. Without model
predictions it counts extra pads beyond two as a demand estimate. A changed
order feeds the existing pass-one priority list. The router still filters
unroutable nets and applies the same legality checks. The `ai_guidance` report
records alpha, the fallback flag, changed positions and proposed board indices.
Native checkpoints and conflict traces include the active blend in the
options digest. Library callers can supply Tier 2 predictions directly.
Clamp each finite prediction to [0, 1]. For a missing or non-finite prediction use
`n / (n + 1)`, where n counts prior conflicts for a net or competing paths through
a cell. Each result records whether it used this fallback.

Clamp finite alpha to [0, 1]. Zero or non-finite alpha preserves the input order and
unit costs without consulting predictions. For N unique nets, blend the baseline score
`(N - i) / N` at zero-based position i with conflict risk using weights `1 - alpha`
and `alpha`. Sort high scores first and break exact ties by increasing net ID.
`reordered_nets` counts changed positions. Cell multipliers are
`1 + 3 * alpha * risk` and affect search cost only. Report the actual maximum
and up to k cells above unit cost in descending order, breaking ties by cell index.
No multiplier can open a forbidden cell.

For placement, pass the board, ratsnest edges and any capacitor-to-IC supply and
return pad pairs by part and pin index. The advisor tries allowed quarter turns,
position swaps within a package on one side, and four capacitor sites against the
IC courtyard. It aligns the pad midpoints along each face and leaves the required gap.
The placer checks the candidate against the original board, including locked parts,
courtyards, outline, cutouts and keepouts. Each preview starts from the same snapshot.

Measure unweighted half-perimeter wire length (HPWL) once per named net over all pads.
Count proper interior crossings between different nets using exact nanometre segments.
Estimate loop length as the sum of the two Manhattan pad distances and use 0.8 nH/mm
for comparison only. This estimate omits stackup, vias and return planes. Reject a
longer HPWL, more crossings, any longer loop or an unchanged score. A pull must
shorten its target loop. Rank reductions by crossings, then estimated inductance,
then HPWL. Equal scores retain candidate order.

Schema version 1 records before and after poses in micrometres and degrees, board
metrics, and deltas (after minus before). One undo group covers both sides of a swap.
Group IDs are local to the preview. Recompute after applying a card. Run
`kr_tests "[ai-guidance]"` for the synthetic examples in `tests/test_ai_routing_guidance.cpp`.

## Sparse circuit sweeps

`SparseSweepDiagnostics<T>::observe` takes the original compressed columns, right side and optional solution from one real or complex FP64 circuit.
The caller identifies each new factorization, variable order, ideal source row and resistance.
The diagnostic compares each sample with the previous sample and with the last factorization before it saves new factors' inputs.
It keeps those two snapshots within the limits of `SpiceCsc`.
`distribution()` gives separate histograms for time steps, frequencies and component changes.
Each comparison checks the last eight nonempty sets of changed rows and columns on that axis.
A change of order or transpose clears these sets.

The residual uses the original FP64 equations and the largest absolute real or imaginary component.
The FP32 check counts components that round to zero and nonzero row sums that disappear after conversion.
For up to 64 unknowns, a maximum transversal and strongly connected components give the structural rank and upper triangular blocks.
For real matrices of this size, separate dense LU trials record their own pivots and fill.
The FP64 trial estimates the unscaled infinity-norm condition number from inverse column solves.
The FP32 trial uses the same factors for at most four corrections with FP64 residuals and sums.
The production solver never reads these records.

On 2026-12-28, an offline replay of the item 572 tests at `a21bdc074` gave the same records with one and four workers.
Both frequency changes on the 4,096-section ladder changed 4,096 of 4,099 rows.
One complex FP64 response per changed row requires 268,632,064 bytes.
The extracted circuit changed 802 of 1,205 rows on the first step and zero rows on the next 1,999 steps.
These counts give little reason to try a low-rank update on these two sweeps.
The row count only bounds the rank. A single resistor change affected two rows in the reference circuit and merits a separate trial.

### Offline solver verification

Build the `spice_regime_bench` target and run it without arguments for six
analyses of four generated circuits. The library function of the same name
returns verification JSON and a separate diagnostics string. The CLI writes
the verification JSON to stdout and exits nonzero on any failed check.
`--diagnostics` includes both objects. The diagnostics give elapsed seconds
for parsing, setup, assembly (including RHS and sample collection), symbolic
analysis, numeric factorization, substitution, verification and reporting.
Peak working set is cumulative for the harness process, excludes child
solvers and is null if the OS cannot report it. No clock or memory
observation enters the functional report or a pass decision.

The portable sparse reference checks the original equations at every solve.
The structural trial uses 128 rows, 3.5 times fill and one planned reuse.
Only the AC trial disables the reuse threshold. An eligible trial runs the
checked Accelerate comparison when built and available. Elsewhere it must
report `unavailable`. The normal prepared native run has dispatch off.
`--threads N` controls its stamp workers. The tests compare the complete
functional output at 1, 4 and 8 workers.

* A schematic RC filter must stop at the dimension gate.
* A coupled 3D RC mesh must reach at least ten times estimated fill in
  transient and AC. `--ticer` also reduces the extracted two-section
  feed and checks the loaded transient at both mesh probes.
* The irregular supply mesh stops at the reuse gate for one operating
  point and the fill gate for the load pulse. Three resistance changes
  reuse one plan and match fresh reports byte for byte.
* A chain of shunted transconductance stages has both directions of every
  adjacent link. The exact nonzero count checks that no link vanished.
  Its non-ground system has one irreducible block and must fail the fill gate.

`--full N` selects the larger fixtures with 10,000 to 250,000 PDN rows,
including ground. Add `--ngspice` or `--xyce` for installed, isolated
references. A requested engine must run. Operating points and complex AC
samples must agree within 1 nV plus one part per million. All transient
comparisons use complete records, 1 mV RMS and 5 mV peak. Built-in pulses
also check threshold events, dwell, final level and gaps. See the
[local run](../bench/sweeps/2026-12-29_item640-spice-regimes/README.md).

`--manifest FILE` adds local linear transient decks. Each line contains
a license (`BSD-3-Clause` or `Apache-2.0`), lowercase SHA-256 and sibling
filename separated by whitespace. Use ASCII letters, digits, dot, dash or
underscore and start with a non-dot character. The loader rejects symlinks,
paths, malformed lines and mismatched bytes. It reads at most 64 KiB of
manifest and 32 MiB per deck. The simulator parses the pinned bytes locally
and regenerates external element cards. No downloads or model imports occur.

### Sparse job comparison

`detail::compare_sparse_job` in `src/sparse_sweep_diag.cpp` compares a complete
linear circuit job with the portable sparse solver. It uses the same parse,
grid, assembly, measurement and report code in `src/spice_sim.cpp` for each
solver. Each trial starts with its own history. Both solvers check the
original equations. A transient trial must also pass
`transient_equivalence_check` on all samples, including any requested
threshold windows. The caller always receives the portable result.

The four policies are portable, fixed candidate, dimension only and structure
with reuse. The last policy starts with 128 rows, a fill ratio of 2 and one
additional right side. These are experimental settings. Set each threshold
to zero to disable that check. Use the requested grid to count repeated
right sides in a DC sweep or full steps after the first transient step.
Exclude the initial operating point and a short final step. If a required
fact is missing, record `unknown` and use the portable result.

Check the dimension before symbolic analysis. For each new pattern, the
symbolic estimate counts the diagonal once and both sides of the filled
symmetric pattern. It visits columns in index order, defers columns with
more than 32 entries and visits ground last. A walk up the elimination tree
counts each earlier neighbor once per row. Stop at four million additional
entries. Divide the estimate by the original nonzero count before numeric
factorization. The estimate excludes numerical pivot changes. The trial also
checks the local minimum factor and workspace sizes against the byte budget
(256 MiB by default). Combined scaling and ordering cannot supply this
checkpoint and is unavailable to a gated trial.

The [offline experiment](../bench/sweeps/2026-12-29_item636-supernodal-gate/README.md)
records input bytes, parts, assemblies, right sides, symbolic probes,
analyses, factorizations, solves, checks and output samples. It stores
estimated value bytes separately from actual portable fill. Native storage
sizes and phase times go in a separate local record. Neither elapsed time
nor an observed factor reuse count selects a backend.

## Private worker protocol

The parent starts `hyperroute worker --protocol 1 --req-fd N --evt-fd N --ctl-fd N`.
Each number identifies an inherited anonymous pipe endpoint. Windows uses decimal handle values.
POSIX uses descriptors above 2. Standard output and standard error have separate diagnostic pipes.
There is no listener. The editor command `hyperroute session` retains its line protocol.

Each frame starts with a four-byte unsigned little-endian length. It counts only the UTF-8 JSON bytes that follow.
The receiver rejects lengths outside 1 to 1,048,576 before it allocates the payload.
Every object has `v: 1` and a `type`. A malformed frame ends the connection.

1. The parent sends `hello` on the request pipe. The child sends `ready` on the event pipe.
   Both messages specify `engine_version`, `max_frame_bytes` and the capabilities `ping`, `run_job`, `cancel`, `shutdown` in that order.
2. Each `request` has an integer `id`, starting at 1 and increasing by 1, and a `method`.
   Methods are `ping`, `run_job` and `shutdown`. Only `run_job` includes a `job` object of type `kr.job.v1`.
3. The worker sends a `progress` event at job start and a `heartbeat` each second until the job ends.
   Each `event` has the request `id`, an `event` name and a `sequence` that starts at 1 for each job.
   Each accepted request ends with one `result` message with the same `id` and a nested `kr.job-result.v1` object named `result`.
4. The parent can send `cancel` with the request `id` on the control pipe.
   A separate reader sets the atomic stop flag. Control EOF also stops the request reader, even during a partial frame.
   Linux also requests SIGTERM on parent death.

## Mirrored groups of two-pad parts

Item 550 adds a separate C++ interface. The default placer does not call it.
Use micrometres and the Y-up coordinates of `PlacerBoard`. Each part must have
a unique reference. Set `MirrorAxes::x_um` for the line x = X and `y_um` for
the line y = Y. Supply one line for a pair or both lines for four parts.

- To specify a group, set `MirroredGroup::approval` to `Declared`. List the
  first part, its X image, its Y image and its image in both axes. Omit the
  images for an absent axis.
- To find groups, call `propose_mirrored_groups` with the axes and the tolerance.
  The function checks the matches in both directions. It lists references with
  multiple matches in `ambiguous` and excludes their groups. Review each proposal
  and set only that group's state to `Approved` to permit a move.
- Use `check_mirrored_group` before a move and after a board reload. Each pair
  must have the same footprint and side. Pad names identify the roles. A pad can
  change its position in the array. Its local position and its role must agree
  with the other part. Each common net must use the same pad role.
  The direction from the part origin to each pad must
  reflect correctly even at a large position tolerance. The report gives the
  largest distance between a reflected origin or pad centre and its match.
- Give `legalize_mirrored_group` a list of candidate moves in order of preference.
  The axes stay fixed. A move translates the first part and turns it about its
  origin in steps of 90 degrees. Reflect the displacement for each other part.
  A single reflection reverses the turn. Two reflections preserve it. Each trial
  starts at the original poses. The first legal trial changes all poses together.
  If all trials fail, the report gives the first blocker and the largest error.

Use `MirrorRules` for the side constraints of item 509, the placement options
and the maximum distance between two named pins. A height zone needs a height
for each member that overlaps it on that side. A height equal to the limit is
legal. The placement verifier checks the full board, including the outline,
courtyard gaps, pad clearances and keepouts. The module does not change sides,
pad names or nets. The caller supplies the search positions and keeps the group
declaration for the next board load.

## Side groups

Use `parse_two_sided_groups` to read a separate JSON object. All fields are optional.
Each rule must have a unique string `id`. The prefix `@` is for internal rules.
Use `front` or `back` for a side. Use micrometres for lengths.

- Each entry in `relations` has an `id`, a `ref`, a `target` and a `kind`. Use `same_side_as`,
  `opposite_side_of` or `under_ic`. The last rule also requires a positive area of
  overlap between the two courtyards on opposite sides.
- Each entry in `fixed` has an `id`, a `ref` and a `side`. A locked part or a part that
  cannot change sides must stay on its initial side.
- Each entry in `keepouts` or `height_zones` has an `id`, a `side` and a `rect_um` array
  with the minimum x and y, then the maximum x and y. A height zone also has a
  `max_height_um`. Supply a value in `heights_um` for each reference that can overlap
  a height zone. A height equal to the limit is legal. An edge contact has zero area.
- `second_pass_cost_um` adds a cost to the weighted half-perimeter wirelength if
  parts use both sides. The default is zero. The solver checks both single-side
  assignments and then tries each group flip once. A tie favours one side.
  This local search gives no guarantee of minimum wirelength.

`solve_two_sided_groups` changes only part sides. It checks each pair of courtyards
on the same side. It does not move parts or apply board outline, margin or other
floorplan checks. Run those checks separately. The default placer does not call
this module. An empty object leaves the board unchanged.

Each forbidden pair of side choices gives two implications. The solver follows
these implications before it accepts a choice. The first reference in each
connected group starts on the front in the base assignment. A flip changes all
sides in that group or changes none.

A conflict certificate applies only to the specified positions and angles.
Its edges give a path from a side to its opposite and back. Each edge names the
rule and both endpoints. `@fixed/REF` identifies a fixed part. `@pair/I/J` identifies
a courtyard pair by zero-based reference order. Each relaxation removes one
rule from the proof. Other conflicts can remain on the board.
`verify_side_certificate` checks each implication, the closed path, the exact
JSON fields and a legal assignment for each single removal from the proof.

## Broadband stackup estimates

`StackupModel` stores each named region from front to back. For every copper foil except
the last, list the core and prepreg plies below it. Each count multiplies the pressed
thickness and tolerance of one ply. The optional board thickness includes the finished
copper and excludes the two surface coatings. The sum must agree within 1 nm.
The starting foil weight is informational. Plating can change the finished thickness.

Use `to_json` and `from_json` for the version 1 local `kr_stackup.json` manifest.
`to_kicad_pcb` writes a new board containing one region. The native fields hold the
foil and gap thicknesses and scalar dielectric values. The new board has no outline.
Title block comments 8 and 9 retain the selected region and complete manifest,
including other regions and coverlay details, across a native save. Import rejects
a disagreement between the physical stack and those comments.
On a plain board, mark the return planes and confirm Dk, Df, their reference frequency
and the valid band before solving. Glass style and resin content identify a layup.
They cannot establish its electrical properties.

`ImpedanceSynthesizer` takes a validated snapshot. Choose a region, signal foil and
frequency from 1 MHz to 100 GHz within every sampled material's declared range.
The Djordjevic-Sarkar model integrates positive Debye relaxation strengths between
two pole frequencies and fits the complex permittivity at the declared reference.
The series capacitance of the pressed plies sets the complex permittivity of each gap.
The board audit equations give the lossless modal impedance for microstrip, stripline
and grounded coplanar lines. Their validity limits still apply. A separate finite
substrate mapping handles single-ended and differential unbacked CPW. For those planar equations the
mean of the two etched widths preserves copper area. The existing conformal mask
correction estimates coating loading. A mirrored pair of trapezoids in a homogeneous,
symmetric stack uses a 48-panel electrostatic solution between parallel planes.
Broadside differential impedance is twice the odd impedance. The single-ended
diagonal is the mean of the even and odd impedances.

The loss estimate combines DC and skin resistance on the two wide trace faces.
Hammerstad-Bekkadal or Cannonball-Huray factors scale each face. The surface
reactance estimate gives a first-order phase delay correction. Plane resistance,
radiation and weave orientation are outside this model. The returned `LayerDelayModel`
is an estimate in ps/mm. The optional `PexLineCrossSection` represents the bare
equivalent microstrip or stripline rectangle. Callers can pass it to
`solve_pex_line_2d_mom`. To run extraction or length matching at a chosen frequency,
assign `sample_stackup` to a board copy's stackup. It checks copper order and
samples each ply and coating. These adapters leave the default routing path unchanged.

Supply a legal bracket in micrometres to solve for one dimension at a time.
Broadside spacing overrides the middle gap for a design trial. Apply the chosen
gap to the plies before exporting the new stack. Sensitivity samples all 16 sign
combinations of width, copper thickness, Dk and correlated pressed thickness.
These are sampled engineering estimates. Fabrication still requires supplier
confirmation and coupon measurements.

## Measured capacitor impedance

Use `MlccTable::read` with a local stream and a measurement record. Identify the part, data source,
DC bias in volts, temperature in degrees Celsius and RMS AC voltage. Give the maximum frequency ratio
between adjacent samples and the absolute uncertainty in ohms. Set this ratio from the resolution of
the test near resonance. Use only the part terminals as reference planes. Record a direct measurement
or remove the fixture and its mount before import. The reader cannot remove a fixture from the data.

Supply one row per frequency in ascending order. Use space-separated Hz, resistance and reactance
in ohms. For calibrated Touchstone 1 data use one complete record per line and an explicit option line.
Use Hz, kHz, MHz or GHz and RI, MA or DB with angles in degrees. The real reference impedance must
agree with the record. Identify the fixture topology before conversion. For one port use order `11`
and `Z = Z0 (1 + S11) / (1 - S11)`. For two equal matched ports use order `11 21 12 22`.
Use `Z = Z0 S21 / (2 (1 - S21))` for a shunt and `Z = 2 Z0 (1 - S21) / S21` for a series part.
The reader rejects a denominator at or below 1e-10 in magnitude before the scale factor.

Select one reference and the same part and test conditions. Use only the measured band.
The AC sweep interpolates R and X separately against log frequency. It adds the board mount once.
The pin model also adds the copper path. The cavity model solves for the plane voltage and currents.
Each point retains the original RLC result. The largest capacitor current identifies the main
contributor. The sweep includes the table frequencies and refines local extrema before it finds crossings.

Supply independent terminal samples in frequency order. Exclude these frequencies from the table.
Compare the maximum of `abs(Zmodel - Zreference) / abs(Zreference)` for both models on those samples.
The table must have a smaller maximum error to show an improvement. This comparison cannot qualify
a different part or condition. Add the largest absolute residual to the specified uncertainty to get
the terminal error radius `u`. For a reciprocal network with a 1 A input, branch current `I` and branch
diagonal `D` of the inverse circuit matrix, the rail error bound is `u abs(I)^2 / (1 - u abs(D))`.
If the denominator is zero or negative, the bound is infinite. This bound covers one branch only.
A target on or inside the interval is uncertain. A crossing reports frequency and impedance uncertainty.
The sweep gives no compliance verdict. Never use a frequency table for a load step.

## Capacitor ripple loss

Use `calculate_mlcc_ripple` for a periodic current at one pin. Specify the fundamental frequency
and the last harmonic. Supply all RMS current phasors in amperes for each order from 1 to that harmonic.
Use an explicit zero for a known zero current. An empty entry gives an unknown result.

The pin supplies parallel capacitor branches through a common board resistance. Each branch has
its own item 555 terminal table, mount and copper path. Omit other loads from this circuit.
The calculation skips parts that are not fitted. At each frequency it adds the source phasors
and divides the current in proportion to the complex branch admittances. The heat in each part
is the sum of `abs(I)^2 * Re(Z_terminal)` in watts. The board loss includes the common resistance,
mounts and paths. The two losses must agree in total with the real input power within 1% at each frequency.

Supply the DC bias of the test and the age in hours since the last heat treatment.
Use limits for the specified part, mounting and cooling conditions. They must give the range of
temperature and age over which the table applies. Give the maximum RMS terminal voltage at each
frequency and for the complete waveform. These limits must cover the test signal and the load.
The calculation uses the same table throughout this range. It does not extrapolate a temperature law.

Specify the ambient temperature in degrees Celsius and the thermal resistance to ambient in K/W.
The estimated body temperature is the ambient temperature plus the loss times the thermal resistance.
The smallest margin to the body temperature limit identifies the limiting part. Its largest loss
at one frequency identifies the limiting harmonic. For equal values, use the first part in the request
and the lowest frequency. Missing or inapplicable data give an unknown result and a reason.
The DC voltage check in item 342 stays separate.

For the board model in item 45, prepare one heat source with zero power for each fitted reference.
Call `apply_mlcc_heat` once. It sets only the capacitor power. Supply copper heat separately.
Do not add the independent rise estimate to the temperature from the board model.

## Decoupling capacitor populations

`DecapPopulationOptimizer::optimize` takes one `DecapProblem` with absolute impedance
limits, bias voltages, load ports, a current ramp and coherent RMS phasors at each
distinct ripple frequency. The caller qualifies the rail model and target over the
requested band. Leave `qualified` false for relative comparisons such as item 343.
Invalid inputs, missing bias coverage and temperatures outside the dielectric rating
raise `std::invalid_argument`. The optimizer makes no board edits.

The model divides plane capacitance among distinct VRM, load and site positions.
Pairwise spreading resistance and inductance scale with distance. This lumped mesh
requires calibrated coefficients and a valid frequency band. It does not extract
cavity geometry. A fitted branch adds the item 343 via pair and pad entry inductance,
body inductance, series resistance and an optional parallel RL loss section. The same
passive circuit drives the AC and time calculations. For each bias the sweep checks
nominal capacitance and every combination of minimum and maximum values. In a corner
label the integer after the slash is a bit mask, starting at the least significant
bit in sorted fitted reference order. A set bit selects the maximum.

The log sweep includes every target knot. It bounds the change in each transfer
impedance between samples using the state matrix resolvent, bisects uncertain
intervals and refines local extrema. A separate nodal solve checks the complex
port matrix and harmonic branch currents. The step test drives each port in turn,
checks every port through the supplied stop time and repeats at finer resolution.
The droop limit applies to the peak including its interpolation allowance.
Unresolved intervals, exhausted corner or step budgets and inconsistent rechecks
exclude that population. `evaluate` runs these checks for a specified assignment.

The search combines greedy changes, exchanges and branch and bound. Empty MPNs
denote DNP. With stock enforcement enabled, unknown stock counts as zero.
The JSON report orders feasible alternatives by per-board cost in millionths of
a currency unit, distinct MPN count and then reference assignment. The first entry
supplies the patch. An incomplete search retains a lower cost bound for the optimum
and labels any incumbent feasible. Only a complete search can claim optimality or
infeasibility. Margins and peaks are model predictions within the supplied band.

## Solver verification (item 941)

Run the offline examples from the repository root.

```sh
python3 tools/multiphysics_eval.py --suite --jsonl first.jsonl --markdown first.md
python3 tools/multiphysics_eval.py --suite --check-tier-slip first.jsonl --jsonl next.jsonl --markdown next.md
```

- Class A checks six analytic volume averages. It also checks a singular wedge peak and a shifted RLC pole.
  The NAFEMS LE1 example replays a quadratic stress export from `cc7cdce8`.
  The `[nafems]` test runs the C++ solver.
- Class B replays two published SO-8 junction temperature rises from item 155.
  Both predictions miss the 10% tolerance. The predictions predate registration.
  These examples test the ledger. They cannot establish blind accuracy or a safe part temperature.
- Class C compares a sine expansion with a finite difference solution for a heated slab.

For a new blind run, prepare one JSON object per line. Use the fields in
`include/kr/physics_eval_harness.hpp`. The tool accepts older rows without a `domain`.
Give each reference a source, a physical probe, an excitation and a frequency window.
Use a positive relative tolerance in linear units. Register the references before you run the solver.

```sh
python3 tools/multiphysics_eval.py specs.jsonl --register --jsonl locks.jsonl
python3 tools/multiphysics_eval.py runs.jsonl --locks locks.jsonl --expect-sha256 "$LOCK_SHA" --jsonl first.jsonl
python3 tools/multiphysics_eval.py runs.jsonl --check-tier-slip first.jsonl --expect-sha256 "$FIRST_SHA" --jsonl next.jsonl
```

Keep each approved `ledger_sha256` outside the files under test. Use the registration digest for
`LOCK_SHA` and the first scorecard digest for `FIRST_SHA`. Each digest covers the sorted rows
without their digest fields. This lets a surviving row detect a deletion. A separate trusted digest
also detects a replacement of all rows and their hashes. Older files lack this protection.
Use the last approved scorecard for each subsequent comparison. It carries each distinct Class B
miss forward with the original inputs, even after a later pass.

`src/physics_eval_harness.cpp` and the Python tool grade the original complex sample in linear units.
The pole shift is a separate result. A singular point or nodal maximum cannot establish convergence.
The band limits are 0.1%, 1% and 10%, inclusive. Band 4 contains larger errors.
A recorded miss can stay in the baseline. A worse band, a lost pass, a deleted case or an invalid
registration gives exit code 2. Keep the failed report separate from the approved baseline.

## Part verification and bench checks (item 566)

`tools/physics_verify_matrix.py` reads the default assembly from a KiCad board.
Each fitted part gets four cells for steady state, transients, signal integrity and temperature.
Only an explicit DNP flag removes a part. The ledger lists those references separately.
A missing check gives an unassessed cell. Each exclusion needs a reason.

Run `python tools/physics_verify_matrix.py BOARD FINDINGS CHECKS OUTPUT`.
Use the trusted local JSON report from item 481 for `FINDINGS`.
Use `--help` for the check format.
Keep the three inputs separate from the output files.
Use `--verify` with the original inputs to repeat the calculations and compare both JSON files and both HTML files.

The tool requires a verified page and a circuit check for the same part, pin and net.
It accepts a single statement such as `Maximum voltage 5 V.` or `Minimum temperature -20 C.`.
The fault condition must use the same number with `>` for a maximum or `<` for a minimum.
The source is the net or the part. The fact is `voltage_V` or `temperature_C`.

The tool trusts the report. It does not authenticate the author or read the original PDF again.

Only the internal models supply results. The DC model uses a voltage divider.
The transient and signal models add a capacitor across the load.
They use backward Euler at two time resolutions to calculate the step response from zero.
The thermal model adds power times thermal resistance to the ambient temperature.

The interval covers all combinations of the specified endpoints and time resolutions.
It does not bound errors in the physical model.

The bench plan puts each gap in the unpowered phase.
It puts each unresolved measurement in its phase, with the highest risk first.
A violation or a confirmed circuit fault prevents power-up.
`next_card(board, report, checks, passed)` rebuilds the plan from the original inputs.
Each operator record in `passed` must give the current `ledger_sha256`, the next consecutive `step` from 1 and `passed: true`.
The tool cannot verify physical actions or control instruments.

## Antenna placement

Supply an `AntennaConstraint` or use `parse_antenna_constraint` with schema version 1. The JSON keys
match the C++ members, with `schema_version` set to 1, enum names as strings, points as `[x,y]`
and rectangles as `[x0,y0,x1,y1]`. Dimensions are integer nm. For example, a part with an
all-layer clearance at a corner can specify

```json
{"schema_version":1,"reference":"ANT1","part":"Ceramic","policy":"AllLayerCopperVoid",
 "mount":"Corner","element":[0,0,4000000,2000000],"turns_mask":15,"allow_back":true,
 "max_overhang":0,"max_setback":100000,"lateral_tolerance":0,
 "height":1000000,"side_gap":1000000,"vertical_gap":2000000}
```

The drawing uses local −Y for the radiation direction. Back placement reflects X and reverses
the copper stack before rotation. The caller supplies a rectangular board, thickness and named
world-space boxes for components and mechanical obstacles. The part family supplies no implicit
clearances. Additional rectangular tiles can reserve stepped regions on individual layers.
Only an explicit UUID, net and layer can exempt a feed, short or radiator. KiCad rule areas
always exclude pours. Where a contact needs an exception, the checker enforces that category
on the routed copy because the zone cannot exempt a single UUID.

A patch needs its full rectangle plus margin on the given reference layer. A slot clears only
the reference layer and requires a connected frame of ground of width `margin` on every side.
A single-layer clearance follows the mounting face. A counterpoise
uses its own rectangle, with length along local Y. Each required rectangle must lie in a single
non-island fill on the named ground net that also contains the return point. This deliberately
refuses a return assembled from separate fills. The checker measures intrusion and missing
ground by the smallest whole-nm inset that clears the offending region. Contact at a limit
passes. If the enclosing chords of an arc cannot prove it clear or a pad shape is unsupported,
the checker reports that object as unassessed and refuses the site. The JSON report is a geometric screen. It makes no prediction of radiation performance.

Call `legal_sites` for the supplied candidate origins, `check` after moving parts or routing,
and `reserve` for a checked board copy. For copper zones the latter runs two KiCad refills and
requires stable geometry. Use `KR_TEST_ZONE_REFILL=1` for the live test in
`tests/test_antenna_placement.cpp`. The library has no automatic CLI or placer hook.

## Intentional transmitters and over-the-air measurements (item 721)

Call `RfRegulatoryOtaScreener::screen` once per market, equipment class and operating state.
Supply a dated record identifying the rule revision, load, modulation, detector, measurement
bandwidth, calibration and installed pattern. The caller selects the applicable profile and
verifies the record. A margin applies only to that row. An unassessed row needs evidence.
Both report formats mark the screen as advisory and require accredited lab testing.

- [47 CFR 15.247](https://www.law.cornell.edu/cfr/text/47/15.247) covers ordinary digital
  and hopping links at 902–928 and 2400–2483.5 MHz. Fixed point-to-point exceptions are
  excluded. [15.249](https://www.law.cornell.edu/cfr/text/47/15.249) uses its own field limits.
  Supply average bins for harmonics and band edges above 1 GHz. Overlap with a
  [15.205](https://www.law.cornell.edu/cfr/text/47/15.205) restricted band invokes the
  15.209 limit of 500 µV/m at 3 m. Check peak and relative attenuation separately in the lab.
- [15.517](https://www.law.cornell.edu/cfr/text/47/15.517) indoor and
  [15.519](https://www.law.cornell.edu/cfr/text/47/15.519) handheld UWB use separate
  mean, peak and GPS measurements. The [EN 302 065-1 V2.1.1](https://www.etsi.org/deliver/etsi_en/302000_302099/30206501/02.01.01_60/en_30206501v020101p.pdf)
  generic mask assumes no mitigation credit.
- [EN 300 328 V2.2.2](https://www.etsi.org/deliver/etsi_en/300300_300399/300328/02.02.02_60/en_300328v020202p.pdf)
  applies the PSD check to non-hopping equipment.
  [EN 300 220-2 V3.3.1](https://www.etsi.org/deliver/etsi_en/300200_300299/30022002/03.03.01_60/en_30022002v030301p.pdf)
  uses the duty-cycle route for non-specific devices at 862–870 MHz. ERP is EIRP less 2.15 dB.
- [RSS-247 issue 4](https://ised-isde.canada.ca/site/spectrum-management-telecommunications/en/devices-and-equipment/radio-equipment-standards/radio-standards-specifications-rss/rss-247-digital-transmission-systems-dtss-frequency-hopping-systems-fhss-and-licence-exempt-local)
  separates DTS from indoor 5 GHz access points and clients. Supply occupied bandwidth in MHz.
  Split measurements across sub-bands. Vehicle installations and outdoor masks are outside this profile.

For FCC modular integration, compare one approved antenna record at a time. KDB 996369
review uses the grant drawing identifiers for dimensions, stackup, keepout, feed and ground.
A type, gain or drawing departure goes to the grantee for Class II review. Separation or
co-location departures escalate to review for new authorization. Only the issuing authority
can decide the filing route. The screen gives no authorization or exposure verdict.

At each frequency subtract front-end loss once from conducted power before adding installed
realized gain. The gain includes mismatch. Supply full-sphere polar and azimuth cells in
linear units. Integrate the sum of both polarizations with solid-angle weights. Chamber TRP
and active reciprocal-threshold TIS already include installation losses. The separate TIS
estimate uses active conducted sensitivity and desense. A directional downlink uses peer
EIRP and receive gain along the path, with free-space loss at 1 m and a specified path exponent.
The lab cases accompany the part verification bench plan. They do not advance its operator ledger.

## Functional safety screening (item 672)

`FmedaSafetyAnalyzer::analyze` takes the fitted safety BOM by reference, the current
variant and SHA-256 digests of the netlist and BOM, and the revision used to prepare
the evidence. The caller supplies both snapshots. The analyzer compares them and
checks the bytes of any supplied transient deck against the netlist digest.
It returns a worksheet, summaries by safety goal and matching JSON and CSV.
Both exports carry `screening_and_engineering_analysis_only`.

Supply an explicit FIT rate (failures per billion hours), a source and a citation
for each part. IEC TR 62380, SN 29500 and supplier rates are inputs. The analyzer
has no reliability tables. For a temperature profile it weights
`exp(Ea/k × (1/Tref − 1/T))` by time fraction with temperatures in kelvin.
Mission fractions and mode fractions must each sum to one within 0.000001.
A missing rate, distribution, goal effect, required coverage or revision leaves
the affected goal `UNASSESSED`. The report retains individual findings and omits
that goal's totals.

For an injected resistor fault, `PreparedSpice` runs the nominal transient and
independent trials from that same deck. An open uses 1 TΩ, a short uses 1 µΩ and
drift uses the supplied resistance. A window monitor records the first sample
outside its band. An alarm on the healthy trace or a run shorter than the
diagnostic interval invalidates the observation. Other mechanisms can supply
measured latency. A late or missed alarm earns zero coverage. Assembly tests
supply no in-service credit.

For each goal, safe, single-point, perceived and unmonitored latent modes retain
their declared rates. A residual path splits into residual and detected rates
using `DC_spf`. A monitored multiple-point path splits into latent and detected
rates using `DC_mpf`. SPFM excludes single-point and residual rates from the
safety-related total. LFM removes the latent share of what remains.

Declare disjoint pairs of redundant references for the goal. The layout check
requires explicit rail, package, connector and placement data. A shared resource
or distance at or below the proximity radius requires a positive beta factor.
A latent fault without a partner rate prevents aggregation. For each pair the
common rate is beta times the smaller multiple-point rate. Subtract that rate
from both channels, retaining each channel's latent fraction. With independent
multiple-point rates A and B and their latent portions La and Lb, the dual
contribution in FIT is `(La × B + Lb × A) × lifetime_h / (2 × 10^9)`.
This first-order constant-rate model averages both fault orders over the mission.
PMHF adds each pair's common and dual contributions to single-point and residual FIT.

ASIL B, C and D require SPFM of at least 90%, 97% and 99%, LFM of at least 60%,
80% and 90%, and PMHF strictly below 100, 100 and 10 FIT respectively.
The IEC 61508 screen uses safe plus automatically detected rates for SFF and
Route 1H limits by subsystem type and hardware fault tolerance. It conservatively
checks undetected plus common FIT against the high-demand upper limits of
10,000, 1,000, 100 and 10 FIT for SIL 1 through 4. A system PFH calculation,
independence review and certification remain separate engineering work.

## System fixture and receiver (item 667)

`kr::EmcSystemReceiverModel` in `include/kr/emc_system_receiver.hpp` and
`src/emc_system_receiver.cpp` screens a caller-supplied fixture. It runs independently
of the geometry audit. Call `measure` for one switching harmonic or `spectrum` for a list
of orders. Every result carries `prescreen_model_only: true`. Accredited EMC chamber
verification is required. The model issues no verdict and never changes the board.

Supply signed open-circuit steps on the line and return, a reference conductor,
cable geometry, modal impedances and separate source and detector calibrations.
Each calibration gives a frequency interval and an additive correction in dB.
Both must cover the whole dither interval. A missing input, overlapping ramps,
unresolved harmonic, exact spectral null, singular network or unsupported observation
leaves the reading empty with a reason. The detector correction applies to indications
only. The complex phasors describe the physical network before detector weighting.

* The Fourier coefficients use linear rise and fall ramps centred on the duty edges.
  The cable is a lossless transmission line with independent common and differential modes.
  Enter filter components in their modal equivalents. Either shunt can be omitted for
  an LC or choke stage. The series branch includes winding resistance and parallel
  capacitance. Each shunt includes ESR and ESL. The input ferrite loads only common mode.
* Conducted measurements terminate each conductor in an ideal 50 ohm receiver in parallel
  with 50 µH for mains (150 kHz to 30 MHz) or 5 µH for automotive (150 kHz to 108 MHz).
  The supply is an RF ground. Reconstruct the two terminal voltages as
  `Vcm ± Vdm/2` and report the larger magnitude in dBuV.
* For radiation at 30 MHz to 1 GHz, the specified far-end resistances set the standing waves.
  Integrate both cable currents and add the two transverse fields coherently, including the
  reflected path from the image pair. The probe looks broadside at the horizontal pair at
  cable height. Use 3 or 10 m for an open site or semi-anechoic chamber, 1 m for automotive,
  and a reflection coefficient of zero for free space. The estimate in dBuV/m assumes
  separation at most a tenth wavelength and distance at least `2 length² / wavelength`.
  It omits antenna scans, enclosure coupling, cable bends and mode conversion.
* Uniform dense dither distributes power over twice the fractional deviation times the
  harmonic frequency. The network and limits are sampled at the centre. This assumes a
  locally flat response. Resolve sharp resonances separately. A continuous tone reads
  equally on all detectors. For repetitive impulses the average assumes an effective
  pulse width of one inverse RBW. Quasi-peak interpolates the CISPR 16-1-1
  [relative response points](https://rfmw.cmi.gov.cz/documents/meetings/pulse/02_Meas_Receivers_QP_Det.pdf)
  in log repetition rate using the [reference offsets](https://www.schwarzbeck.com/Datenblatt/EMIRcvrCISPR16.pdf).
  Below 1 Hz it holds the 1 Hz weight. Above the last reference it approaches peak
  at the nominal bandwidth. The 200 Hz, 9 kHz, 120 kHz and 1 MHz settings are available
  for exploration. Only the standard bandwidth for the observation yields margins.
* Margins subtract the indication from the applicable CISPR 32 or FCC Part 15 Class A/B
  limit. The FCC field lines use 47 CFR 15.109 and inverse-distance extrapolation.
  CISPR 25 Classes 3 and 5 use the [voltage](https://emccalc.com/limits/cispr25-cev)
  and [1 m field](https://emccalc.com/limits/cispr25-re) service bands. For each detector
  the strictest overlapping line applies. Absent limits leave the margin empty.

`tests/test_emc_system_receiver.cpp` compares the complex terminal waves with a matched
generator and a load reflection over both LISN bands (1 dB target). It checks a short
matched radiator against the free-space dipole at 30, 100, 300 and 1000 MHz at both
site distances (3 dB target). These are analytical checks. They do not establish the
accuracy of a particular harness or chamber.

## Via grids, RF fences and planar copper (item 611)

`include/kr/rf_copper.hpp` gives the board editor three optional operations.
The default router calls none of them.
Supply the saved board, project and custom rules in `ZoneRefillInput`.
Use filled planes with a physical path to a pad of the specified net.
The functions return a copy. A refusal leaves the input intact.

`src/rf_copper.cpp` and `src/rf_copper.hpp` check the outline, holes, keepouts and copper.
`stitch_grid` starts at the minimum X and Y of the polygon plus the inset and pad radius.
Alternate rows of a staggered grid start half a pitch farther along X.
`fence_tracks` uses the selected endpoint and the ordered UUIDs of the signal tracks and arcs.
It measures pitch along each offset path, including the outer radius of a bend.
The left side of a track in the positive X direction has smaller Y coordinates.
The report gives each uncovered interval by side and distance from the start.
Pitch alone gives no isolation rating.

The KiCad 10.0.9 preview checks the refill and the saved copy.
It rejects DRC violations and open connections. It keeps the original signal records.
Each new via must contact two filled layers of the net within its drill span.
The contact graph excludes the new vias from the proof of a path to a pad.

`src/rf_primitive.cpp` builds an RF footprint with one custom surface pad per conductor.
The hidden `kr_rf_primitive` property keeps the parameters on a KiCad save.
Use `read_rf_primitive` to get the parameters. Call `preview_rf` with the same reference to replace the part.
The input axis points into the part. The branch points along its positive normal in KiCad coordinates.
For a junction or open stub, the branch length starts at the trunk centre.
The miter uses the Douville and James diagonal cut.
The Klopfenstein profile uses 64 intervals and the two specified end impedances from the strip widths.
Quarter-wave lengths use the effective permittivity of the specified strip above the adjacent reference layer.
The coupled pair uses the single-strip length as an estimate.
For the Wilkinson divider, fit the specified isolation resistor across the output ports.
The generator supplies copper and a resistor value. It makes no claim about electrical performance.

The preview checks the pad polygons, branch contacts, port faces and return plane after reload.
Copy each `RfPort::em` into `Em3dCutout::ports` for item 558.
The two terminals use the same X and Y coordinates on separate copper layers.
Set `KR_TEST_ZONE_REFILL=1` to run the live tests in `tests/test_rf_copper.cpp`.

## Coaxial launches (item 710)

Use `CoaxLaunchSynthesizer` in `include/kr/coax_launch_synth.hpp` and `src/coax_launch_synth.cpp`
for SMA and RP-SMA edge launches, vertical SMA, SMP, U.FL, MHF4 and MMCX.
Supply the actual drawing ID, centre and shell lands, permitted board thickness and
mated access envelope including the wrench. The family selects mounting constraints.
The synthetic dimensions in `tests/test_coax_launch_synth.cpp` are for tests only.
Use micrometres relative to the centre pin, with the feed along positive X.
An edge launch faces negative X. Supply the rectangular board and obstructions in that frame.

`synthesize` searches coplanar slots and uses the board audit inverse and forward solvers
for a 50 ohm bare grounded coplanar line on the nanometre grid. The dielectric has one
relative permittivity. Give the depth to each subsequent copper layer, measured from the
underside of the top foil. Each must carry ground locally. A cubic taper changes both
width and slot with zero end slopes. The relief estimate counts only the nearest plane
under each strip of the pad. It stops opening deeper planes when the projected capacitance
reaches that of an equal length of line. A through pin needs clearance on every plane.
The estimate excludes fringing and barrel capacitance. A quarter-wave check rejects a
residual stub resonance inside the band. Specify any planned backdrill separately to the fabricator.

The KiCad 10 library footprint uses pin 1 for signal and pins 2 and 3 for the two shell rails.
Assign both shell pins to ground. Mask and paste apertures follow the surface lands.
The rule areas exclude pours from the coplanar slots and the selected reference apertures.
Plated pads stitch each rail along the feed and around the rear where there is board.
The spacing along each run is at most one tenth of the guided wavelength at the upper band edge.
The two rows stop independently at a mating edge.

Refill and run DRC with the project rules. Call `audit_returns` on the saved unrotated part.
It checks the stack, relief centres, rail contacts and plated bonds. It requires a common non-island fill on each
reference layer under the uniform line and all bonds. Pass its translated `Em3dCutout`
to `export_em3d_cutout`. The two surface ports locate the pin and line against the adjacent rail.
The `kr.coax_launch.v1` JSON records the dimensions, estimates and local port coordinates.
These point terminals and custom polygons need a compatible solver adapter. The footprint
does not model the mating coax, shield current or cable. Verify the installed transition
and any claimed bandwidth with the full 3D geometry or measured coupons.
Set `KR_TEST_ZONE_REFILL=1` for the live KiCad 10.0.9 coupon tests.

## Printed antenna seeds (item 709)

`include/kr/pcb_antenna_synth.hpp` and `src/pcb_antenna_synth.cpp` provide
`PcbAntennaSynthesizer::synthesize`. Supply a homogeneous two- or four-layer stack, the
finished thickness including copper but excluding mask, the foil thickness, laminate Dk
and loss tangent, and ordered band edges in Hz. The coupon divides the dielectric
equally between foils. Dimensions are integer nanometers. The feed is at the origin,
the return is to its left and the radiator extends towards negative Y.

The initial lengths use the delay model for bare microstrip, including copper
thickness. The single-ended input tapers from an estimated 50 Ω width to the matching
lands. A coating of thickness t covers an estimated t/(t + w/2) of the
air-side fringe for trace width w. Opening the mask removes this contribution.
A quarter wave at each band centre seeds the arms. The UWB disc, bowtie and exponential
slot use the low edge. The PIFA uses a printed plate over back copper. An elevated
plate, contacts, the enclosure and a balun are outside this model. The optional trim
extends the open end. Keep the stock and trimmed parameters separately.

For the requested box including the counterpoise, or the coupon if omitted, use half
the diagonal for radius a and the free-space wavenumber for k. Compare each band's
fractional bandwidth with 1/Q for Q = 1/(ka)^3 + 1/(ka) when ka < 1. This single-mode
Chu-Harrington screen warns separately from a failure to fit. It cannot certify a
match, efficiency or radiation performance. Every footprint carries
`initial_analytical_geometry_requires_full_wave_verification`.

The library footprint has a hidden `kr_antenna_primitive` property. Use `parameters`
to read it, edit the returned spec and regenerate. Use `verify` on the unplaced
footprint or standalone coupon to compare pad shapes, terminals, ties and keepouts
after reload. The coupon assigns nets and provides finite back copper for single-ended
feeds. Only pads 1 and 2 can form an intentional short. The six paste lands take
a Pi or T network. The return rail on a balanced design is the negative terminal.
The network is unpopulated. Choose components separately. Every radiator reserves
tracks, vias and pours. Its own front pads must be allowed, so check for foreign pads
when placing it on a host board.

Call `export_em3d_cutout(result.coupon, result.cutout)` for the feed port and geometry.
The coupon assumes 20 µm barrel plating. Version 1 of the cutout describes dielectric
plies between copper layers. Supply the external mask and matching components to the
solver separately. Set `KR_TEST_ZONE_REFILL=1` for the KiCad 10.0.9 refill, DRC and
reload tests in `tests/test_pcb_antenna_synth.cpp`.

## Discrete antenna installations (item 708)

Call `DiscreteAntennaAssembler::assemble` with the exact variant, revisioned host drawing, board SHA-256,
orientation and installed lands. Supply dimensions in integer nanometers, within 4 m of the origin on
each axis. X and Y follow the board. Z increases above it. Compare land centers with the transformed
drawing on each axis. Declare one feed and one return on distinct nets. A stamped plate uses a short
as its return. Extra grounds and tuning pads have nets. Mechanical anchors float.

Specify the chip reference ground along the installed axes. A smaller host raises a detuning warning.
Spring contacts on stamped and plated carriers need gold or ENIG lands and enough working travel for
both extremes of the gap tolerance. Supply the entire carrier shell and the inside wall bounds.
For cable feeds, supply the two mating identifiers, measured minimum bend radius along the installed
path and a reserved corridor from feed to radiator. Flex also records surface, adhesive, substrate and
peel distance along the surface. The checks use supplied dimensions and axis-aligned bounds. Touching
a foreign volume is allowed. Overlap is an error. The checks do not infer cable curvature or copper
continuity from a drawing.

An invalid installation has no scene. In the JSON scene, `signal_land` and `return_land` are zero-based
indices into `installation.lands`. The cutout uses the XY extent of the body, keepout or corridor
and the lands. Pass it to `export_em3d_cutout` with the same board bytes for the pad and layer checks.
Supply barrel plating if required. The separate 3D boxes constrain placement. Only an explicit solid
model can describe the interior. Bind independent one-port and pattern sources to the returned
`installation_sha256`. Changing any installation field invalidates both. A measured port supports
matching on its host and gives no gain. Missing data sheet or port evidence leaves the assessment
`unassessed`. The assessment checks references and geometry only. It does not authenticate the
measurements or predict performance. Read `kr.discrete_antenna` with `from_json` and assemble again
to recompute the assessment. `tests/test_discrete_antenna_assembly.cpp` exercises the handoff.

## RF front ends and rectangular shields (item 713)

`include/kr/rf_frontend_audit.hpp` and `src/rf_frontend_audit.cpp` expose two
read-only checks on a `KiCadPcb`. Both reports have a `json()` method. A warning
or an unassessed check prevents a pass. Malformed limits and duplicate state
or stage names raise `std::invalid_argument`.

Give `RfFrontendAuditor::audit` one directed edge per characterised transfer
and a source and sink for each active state. Use pad UUIDs, including both
pins of a balanced terminal. List the states that use each switch throw or
filter band. An empty list shares that edge across states. Trace in signal
order, from the antenna for receive and towards it for transmit. An open,
ambiguous or cyclic path has no budget. The caller supplies the pin functions,
the complete state list and the RF data at each state's frequency.

For a feed, supply straight segment UUIDs in traversal order between pad
centres. Each segment may run either way. One non-island ground fill must
cover the strip on the named reference layer. CPWG fence spacing follows
the centreline on both sides. Ground vias must span the surface and reference.
The shunt stub estimate is the shortest distance from pad centre to feed.
Series alignment, filter bypass distance, via proximity and pair skew are
layout screens. They do not prove electrical contact or predict coupling.

Supply matched power gain, noise figure, input intercept and port impedances
for each stage. Include shunts in the feed data. Supply differential ohms
for a pair and worst-case isolation for each switch or multiplexer transfer.
Adjacent port impedances are compared across the joint. In linear units,
add `(F - 1) / G_before` to an initial noise factor of one and
`G_before / IIP3_mW` to the reciprocal input intercept. This assumes
uncorrelated noise and coherent third-order products. TX loss sums passive
losses only. For a receive blocker, supply its incident power and frequency.
Apply only the gains at that frequency before the first LNA to estimate
the blocker power at its input. Missing inputs leave affected results null with an unassessed
finding. These scalar estimates exclude mismatch and compression.

Give `ShieldCanAuditor::audit` the frame centreline rectangle, lid height,
mask opening evidence and each centred wall crossing in micrometres.
Use the highest operating band edge for the guided wavelength divided by
10 (20 for high isolation) and the free-space wavelength divided by 20
for unshielded openings. Via pitch includes the closing interval. Check
side and ceiling clearance even for a shielded feed-through.

For the ideal closed, uniformly loaded cavity, multiply
`sqrt((m/X)^2 + (n/Y)^2 + (p/height)^2)` by `c / (2 sqrt(cavity_er))`.
The longitudinal axis is X. TE requires positive m and at least one of n
and p positive. TM requires positive n and p. Keep both polarizations when
degenerate. Search through the highest requested harmonic (third by default).
More than four million candidate index, band and harmonic combinations
leave the mode search unassessed. This screen gives no shielding rating.
`tests/test_rf_frontend_audit.cpp` contains the offline fixtures.

## Power-over-Coax choke ladders (item 804)

Use `audit_poc_choke_ladder` in `include/kr/poc_choke_ladder_audit.hpp` and
`src/poc_choke_ladder_audit.cpp` for link acceptance. Read `PocLadderReport::passed()`.
The lower-level `audit_poc` solver accepts equivalent circuits. It does not check
the measurement records.

Specify one forward band and one reverse band in MHz. Include both band edges
in the cable loss range and the common S11 frequency range. Use increasing
frequencies. In each band, keep each S11 frequency step at or below 5 percent
of the previous frequency. Supply the complex 50 ohm S11 of each bare choke
at every frequency in the list. Supply a separate trace for each bias row.
Start at zero current. Give at least two rows in order of increasing current.
The rows must cover the winding current. The audit rejects missing samples,
non-passive data and an absolute complex S11 error above 0.02 against the RLC
model. These limits are screening assumptions. The caller must verify the
source of the measurements.

List the stages from the coax to the supply. Put the smallest inductance
first at zero current and at the operating current.
Use the winding ESR for the DC resistance. A parallel resistor takes
part of the line current. The audit interpolates inductance at the remaining
winding current. It compares that current with the saturation rating.
It subtracts the cable and winding voltage drops from the supply voltage.
Each signal port needs a DC blocking capacitor.

Both supply nodes are AC grounds. The cable impedance equals the source
termination. The two-port calculation uses the actual termination at each
end. It includes the cable delay and interpolates attenuation in dB. The
sweep includes 4096 logarithmic intervals, the measured frequencies, cable
loss points and choke resonances. It adds samples for the cable phase.
It refines local impedance minima at each end. The coverage estimate weights
each interval by its logarithmic width. A dip below 1 kOhm at either end
prevents a pass. The insertion loss and both return losses must also meet
the specified limits. A sweep cannot prove performance between all samples.

`tests/test_poc_choke_ladder_audit.cpp` includes a separate two-ended ngspice
deck. Set `KR_TEST_NGSPICE=1` on Linux to run it. The test compares insertion
loss and both return losses at seven frequencies from 1 MHz to 3 GHz.

## GNSS patches and millimetre-wave arrays (item 716)

`kr::PatchArraySynthesizer` in `include/kr/patch_array_synth.hpp` and
`src/patch_array_synth.cpp` generates analytical starting geometries on a 1 nm grid.
Call `synthesize` with a `PatchArraySpec`. Use the finished dielectric height, copper
thickness, Dk, loss tangent and RMS roughness at the design frequency.
The output includes a KiCad 10 library footprint, a two-layer test board and an
`Em3dCutout`. Pass the board bytes and the request to `export_em3d_cutout`.
The rear pad is continuous ground. The default margin extends a quarter free-space
wavelength beyond all front copper. Smaller margins and a reported break in the installed
ground produce warnings. The synthesizer cannot inspect the installed board.

For L1, L2 and L5 the cavity model iterates the square side with both fringing extensions.
The single feed uses opposite corner cuts with total removed area fraction `1/(2Q)`.
The quadrature feed uses a branch-line hybrid with 35.36 and 50 ohm arms.
Terminate its isolation port in 50 ohms. The estimated 3 dB axial-ratio bandwidth
uses the split-mode approximation for the cuts and the ideal hybrid response limited by
the estimated VSWR 2 band for the dual feed. Verify handedness, impedance and axial
ratio at zenith and low elevation in the installed assembly.

For 24, 60 and 77–81 GHz the inset solves `R_edge cos²(π y/L) = 50 ohms`.
Supply the edge resistance. The series column runs along Y with half-wave links and
uniform or Dolph–Chebyshev voltage weights mapped linearly to widths. Use a 90 degree
azimuth for its principal cut. The 2×2 and 4×4 corporate trees use equal T splits,
70.71 ohm quarter-wave transformers and a half-wave delay at reversed patch feeds.
The pitch must be strictly below `lambda_min / (1 + sin(max_scan))`.
Set `upper_hz` for the shortest wavelength. The normalized array factor assumes ideal
phase control. The passive artwork has no phase shifters. The beam cut samples every
0.05 degrees and withholds unresolved widths and sidelobes.

`geometry(spec, index)` exports each fabrication corner in `corners`. The first is
nominal. The next four change finished patch length and trace width by −25, −15,
+15 and +25 µm. Optional Dk corners keep the copper fixed. The cavity drift estimate
uses the untapered width and omits feed loading. On 0.127 mm dielectric with Dk 3
these are the estimated shifts in MHz, relative to the rounded nominal length.

| GHz | −25 µm | −15 µm | +15 µm | +25 µm |
| ---: | ---: | ---: | ---: | ---: |
| 24 | +164 | +98 | −97 | −161 |
| 60 | +1009 | +601 | −590 | −976 |
| 77 | +1656 | +985 | −961 | −1588 |
| 81 | +1832 | +1089 | −1061 | −1753 |

The Hammerstad roughness multiplier screens conductor loss. The cutout carries
single-frequency Dk and loss tangent. Supply dispersion and roughness to the solver
separately. All estimates require full-wave EM verification, including mutual coupling,
scan mismatch, beam squint, realized gain and process corners.
`tests/test_patch_array_synth.cpp` checks dimensions, feed geometry, the scan and
process bounds, footprint copper and the cutout contract.

## Periodic cells and independent patch ports (item 931)

Use `prepare_floquet` in `include/kr/em3d_floquet_array.hpp` for each frequency and
scan angle. Supply the two side meshes in matching node order. The translations
are (pitch X, 0, 0) and (offset X, pitch Y, 0) in metres. For an equilateral
triangular lattice, set the offset to half the pitch X and the pitch Y to
sqrt(3) times the offset. The solver checks the translated nodes and the triangles
before it calls the supplied solver. The first order must be (0, 0).

Save the single line in `FloquetRequest::palace_json` as the request. Run
`python3 tools/em3d_palace_floquet.py request.json cell.msh domains.json --waves waves.txt`.
Use a Gmsh 2.2 ASCII mesh in metres with linear tetrahedra or hexahedra and
physical surface tags. Supply the Palace `Domains` object and use `--pec` for
optional conductor tags. Both port faces must adjoin air. The adapter checks the
actual mesh again. It matches node positions and face edges in either winding.
It runs Palace in a new directory. Gmsh remains a separate process.
Exit code 2 means Palace is unavailable. Read the wave file only after exit code 0.

Pass the stream to `read_floquet_waves` in the `sweep_floquet` callback.
Palace uses RHC and LHC for RHCP and LHCP. Select open orders in the basis of
the incident wave. The adapter checks both polarizations through the largest
requested absolute index on either axis (maximum 64). It reverses the order
indices to convert the Palace transverse wave vector G - k to k + G.
Closed orders carry no real power. The result reports the power of the selected
open orders, the reflection and transmission in the incident polarization,
and the principal phase delay relative to air. A zero transmission has no phase.
The grating check uses the full lattice. The blindness check requires both
a grounded substrate TM match in a requested harmonic and a reflection magnitude
of at least 0.95. The patch test uses a reduced aperture model.

For a finite array, call `PatchArraySynthesizer::finite_array` with a patch
design or a rectangular `PatchGrid`. The latter supports a separable
Dolph-Chebyshev voltage taper. Supply the complete row-major S matrix and
complex embedded fields for unit incident waves with all other ports matched.
Use one common field phase origin. Set a taper entry to zero for a matched
outage. Set `phase_bits` for a quantized phase shifter and mark the sidelobe
samples in `sidelobe_region`. Call `synthesize_active_array` for each steering
direction. It computes b = S a, active S = b / a at each driven port and the
weighted sum of the embedded fields. Use `vswr_at(row, column)` for the map.
A port with no drive has no active ratio. These fields do not specify absolute
gain. The ideal array factor remains a separate estimate.

Call `finite_array_bytes` before allocation. The default 256 MiB payload budget
covers the port data, field samples and result vectors. It excludes allocator
overhead and the external field solve. Each axis permits 2 to 8 ports.
Use a periodic cell for larger arrays or if the data exceed the budget.

## NFC loop and matching tank (item 714)

Call `kr::NfcCoilSynthesizer::synthesize` in `include/kr/nfc_coil_synth.hpp`.
`src/nfc_coil_synth.cpp` returns a KiCad 10 footprint, a native AC deck and
a `kr.nfc_coil.v1` JSON report. The library changes no board and runs no external solver.
An external measurement of series L and AC resistance with parallel capacitance replaces
the bare winding and omits the footprint. All electrical values use SI units.

The two paths run from their feeds to one plated crossover. The front winds inward.
The back returns directly or uses a mirrored winding so the fields add in series.
The net tie joins the return feed away from the hole. Mask openings expose only the feeds.
A keepout excludes tracks, vias and pours on all copper layers. Check other pads, the
stackup, project clearances and the enclosure on the installed board. Dimensions and
centre lines use integer nanometres. Fixed chord samples approximate circular corners.
Pitch reserves 4% over trace plus gap for the slope of the transitions.

The Greenhouse sum uses signed finite segments, including the leads and return.
It uses a rectangular trace geometric mean distance of 0.2235 times width plus thickness.
The barrel has a separate self term. Modified Wheeler uses the average of the two mean
spans and interpolates the square and circle estimates for rounded corners. A single
circular layer also reports the mean-radius spiral estimate. The stacked
estimate reuses the segment sum's interlayer mutual term. The reported absolute
difference is relative to Greenhouse, which drives the tank. The two estimates share
assumptions. A supplied item 562 extraction at 13.56 MHz must agree with Greenhouse
within 5% of the extracted inductance. Compare resistance separately.

The isolated references in `tests/test_nfc_coil_synth.cpp` use PyPEEC 5.8.0 through
`tools/em3d_pypeec.py`. Use the path segments, round terminal pads and a single
0.7 mm via with 0.3 mm drill and 25 µm plating. Use 35 µm copper, 140 µm core,
Dk 4.2, resistivity 1.724e-8 Ω m, a ±22.95 mm square clip and 300 × 300 × 35 µm cells.
Each three-turn trace is 0.9 mm wide at 1.5 mm pitch. The solid one-cell via and single
copper ply limit accuracy, especially for resistance. These are single meshes.

| Winding | Greenhouse (nH) | Extracted (nH) |
| --- | ---: | ---: |
| 38.1 mm square | 688.14 | 682.79 |
| 38.1 × 30.3 mm rectangle | 579.56 | 574.49 |
| 38.1 mm circle | 569.75 | 578.03 |

The 5% check can fail. With 0.6 mm traces, 1.2 mm pitch and a ±19.95 mm clip at
the same resolution, the 31.8 mm square and 31.8 × 25.8 mm rectangle gave 601.97
and 516.21 nH against 571.80 and 489.08 nH. Refine the mesh before relying on a value.

The AC loss estimate uses skin depth on both faces and a fill-dependent proximity term.
Capacitance weights adjacent edge fields and substrate overlap by squared voltage fraction.
Reject a generated path longer than a tenth of the effective wavelength or any bare,
installed or peer self-resonance below three times the carrier. The external solver
has its own stricter length gate. Metal reflects the impedance of a shorted turn.
Inside the declared keepout a characterized sheet must meet thickness and complex
permeability limits. Supply its energy participation for that stack. The default
5 mm keepout and 0.2 mm sheet minimum are screening assumptions. Measure installed
L, R and SRF and retune with the battery, ferrite and enclosure in place.

The reader sees series L and shunt C per leg, series matching C per leg, then a
parallel matching capacitor and resistive receiver divider across the pair.
Each leg adds series damping before the coil. The differential equivalent doubles L,
halves each per-leg capacitance and doubles the damping resistance. The solver inverts
the EMC section for a real target at 13.56 MHz and varies damping to reach the loaded
coil-current half-power bandwidth. The current peak may shift with source resistance.
The report gives that peak separately. The test replays the equivalent circuit through
`simulate_spice` and checks the input, divider, bandwidth and capacitor stress.
The stress screen samples the carrier, peak and both sidebands at the declared RMS drive.

The starting Q values for A, B, vicinity and F modes are 18, 16, 30 and 15.
The sideband offsets start at carrier/16 for A and B and carrier/32 for the other two.
Override these design inputs for the actual data rate, IC and allowed loss.
The sweep projects signed coaxial coupling by tilt and axial distance, reflects a
series-tuned loaded peer and measures the strongest transfer lobe. At zero coupling
it reports the reader current bandwidth and zero transfer. Verify the link and
modulation waveforms on the bench. The estimates give no read range or compliance verdict.
Set `KR_TEST_ZONE_REFILL=1` with KiCad 10.0.9 to save and check all six layer and
shape combinations under the `[nfc_coil]` filter.

## Installed antenna sweeps (item 719)

`include/kr/antenna_detuning.hpp` and `src/antenna_detuning.cpp` define
`AntennaDetuningSweep`. Give it a board, one cutout port, a frequency grid in MHz
and one operating band with both edges sampled and a maximum allowed step.
Use a separate sweep for each resonance of interest.

`cutout()` returns the unchanged version 1 package described below. Save
`manifest(scene)` beside it. This version 1 `kr.em3d.host` JSON records the cutout
SHA-256, reference impedance, frequency grid and named boxes sorted by ID.
Use ASCII letters, digits, dots, underscores and hyphens for IDs. Coordinates are
integer nanometers in the board frame with z increasing out of the top face from zero.
Model a cable path, bezel or frame with several boxes. Metals and bonds are perfect
conductors and seams are air. Supply the actual plastic, glass, board and table
permittivity, loss tangent and their absolute tolerances. The caller must resolve
intersections and ensure enough air around the entire assembly in the solver.
The board-only adapters do not consume the sidecar automatically.

For hand, head and pocket poses supply positive tissue loss at every frequency.
`phantom()` offers the homogeneous simulator in
[IEC/IEEE 62209-1528:2020](https://ieeexplore.ieee.org/document/9231298), Table 2,
with linear interpolation inside 4 MHz to 10 GHz. Selecting it explicitly models
a phantom. It gives no evidence of anatomical properties, exposure or compliance.

Pass one free-space capture and the installed captures to `analyze`. Record the
manifest SHA-256 at acquisition time and use a distinct run ID for each pose.
Supply Touchstone 1.x one-port bytes with an explicit RI, MA or DB header, or
one-port `Em3dSample` values with their reference impedance. Missing or stale
captures are `unassessed`. The deepest unique interior sample gives the resonance.
The worst in-band reflection in dB sets mismatch loss. Shifts compare these
extrema with free space. The bandwidth uses linear interpolation in dB at the
two threshold crossings around that dip. Clipped crossings stay unknown.
The proposed free-space target centers the intersection of the shifts that
would move every measured passband over the operating band. It assumes rigid
translation and needs a fresh sweep after any tuning change.

Match alone gives `match_only`. Supply separately registered `FdtdRadiation`
records for every in-band bin, with the run ID as source and consistent powers.
Compare radiated power with incident power for total efficiency and with accepted
power for radiation efficiency. Each drop is the worst paired difference in dB.
Compare linear directivity only on identical angular grids. Keep mesh, calibration,
repositioning and material bounds separately. Rank by minimum in-band total
efficiency only if every source has a bound and the intervals formed by summing
the absolute efficiency bounds are disjoint. `tests/test_antenna_detuning.cpp`
uses synthetic captures. Physical validation still needs repeated calibrated
one-port and chamber measurements on the same registered assembly.

## Multi-band and pulse screening (item 715)

Call `MultiBandUwbCoOptimizer::optimize` with a `CooptRequest`. Each band has its own
upper limit on 20 log10 of the reflection magnitude, realized efficiency floor,
optional directional gain floor and optional transmit and receive pair. Repeat a
window to constrain another angle. Each grid includes both edges and at least
128 intervals, each at most 1 MHz wide. The record lists the failing frequencies
and the worst sampled margins. Gaps between windows and between bins remain untested.

The search tries the permitted series and shunt populations at the start and at
deterministic Latin hypercube points. Bounded Powell passes refine six dimensions
and revisit the population choice. One solve covers all bands for one geometry,
population and process point. Compare nominal and every combination of active
etch, permittivity and individual part limits. Rank complete, feasible designs
first, then maximize the least slack across all masks and corners. Use 10 dB,
100 ps and unit fractions as scales. Ties prefer fewer parts, then the four RF
objectives and finally earlier trials. The Pareto indices include complete
infeasible tradeoffs. Inspect each candidate's pass flag. Its `limiting_corners`
entries point to the solve with the least slack in each band. The solve records
give the individual margins in dB, ps and fractions.

The budget includes failed solves. Reserve enough to replay the frozen selection
at half the frequency interval and cell pitch for all corners and a separate
holdout state. Only the overall report includes these vetoes. The built-in
`analytical_surrogate` snaps current paths to the cell pitch, couples two
quarter-wave resonators to a feed and adds a broad slot mode. A finite-Q
matching model accounts for skin loss and self-resonance. Radiation loss,
angular response and a matched receive probe are estimates. Its holdout uses an
interior etch and dielectric offset. It cannot simulate a changed enclosure.

A caller can supply populated, calibrated FDTD or Touchstone sweeps through
`CooptSolve`. The caller owns calibration, host identity, the independent
assembly and the radiation evidence. Return the matching trial, calibration ID,
and exact ordered bins. Only complete records receive `full_wave_calibrated`.
A one-port file alone lacks radiated power and pair transfer. Missing, invalid
or unconverged bins fail the mask. A transfer null suppresses phase and pulse
metrics for that window. Neither tier establishes full-wave signoff.

Remove reference propagation from complex S21 before summing adjacent phase
increments. Excess delay must be less than half the reciprocal frequency step
in magnitude. Report the mean excess delay and peak absolute deviation from
that mean. Band-limit the Gaussian derivative to the window with its spectral
peak at midband. The inverse transform of its power spectrum times S21 gives
the real pulse cross-correlation after restoring the carrier. Fidelity is the
peak absolute value over sampled lags divided by both pulse norms.

## Local 3D EM cutouts (item 558)

`include/kr/em3d_contract.hpp` and `src/em3d_contract.cpp` define version 1 of `kr.em3d.cutout`.
`export_em3d_cutout` reads the original KiCad board bytes and returns one JSON document.
The library does not start a solver or change the router.
The CLI accepts a request with `--em-cutout` and can write an offline viewer with `--report-html`.

The request selects a box or the pads of a loop, connector or group.
An empty pad number selects all pads of a component.
The API uses micrometers on a grid of one nanometer. The JSON uses integer nanometers in the KiCad frame.
X increases to the right. Y increases down.

`clip_nm` gives the limits `[xmin, ymin, xmax, ymax]` after the margin.
The air boundary extends past all six faces by `boundary_padding_nm`.
The arrays `included` and `excluded` contain zero-based indices into `geometry`.
For each included index, the cutout contains the intersection of the shape and the closed box.
For each excluded index, the overlay uses the part outside the box.
A shape across the boundary has an index in both arrays.

Each record keeps its net and UUID. The list `excluded_nets` gives the names of all nets with copper outside the box.
Three points define each arc. The zone fills give the copper on each layer.
The outline and the cutouts keep the original ring order and arc points.
The exporter does not replace a missing fill with the zone outline.

Version 1 accepts circular, oval, rectangular and rounded rectangular pads.
It also accepts custom surface pads with a circular anchor and solid polygons with zero stroke width.
The `polygons` array gives their vertices in board coordinates.
It rejects other custom pads, chamfers, pad stacks with different shapes on different layers, and vias with backdrills or removed annular rings.
It also rejects copper zones in footprints and arcs in fill polygons.
The exporter ignores zones and graphics on non-copper layers.
It rejects board and footprint graphics on copper layers with `em.graphic_unsupported`.
These checks apply to the entire board because the overlay needs the excluded copper.

The stackup gives the copper layers and dielectric plies in order from top to bottom.
Each ply includes its height, relative permittivity (`dk`) and loss tangent (`df`).
The request supplies the barrel wall thickness for vias and plated holes.
Each port identifies a signal and a return by layer and net.
Use a pad reference and number for a pad terminal.
The C++ API also accepts an exact point (`at` in the JSON) on a surface pad or a filled plane.
The exporter rejects incomplete stackups with `em.stackup_missing` and missing returns with `em.port_return_missing`.

`board_sha256` covers all original board bytes.
`request_sha256` covers the exact JSON bytes of the `request` object, from its first brace through its last brace.
The tests in `tests/test_em3d_contract.cpp` compare two exports of each synthetic board.

### Layered ECAD mesh and component assembly (item 927)

Set `Em3dCutout::layered_mesh` to `Em3dLayered{}` in the C++ API to mesh the board.
Add local `layered::Instance` records to `components` to include packages or connectors.
An absent option preserves the original v1 export and the CLI path.
The mesh uses integer nanometers. Z increases from the top copper surface into the board.
Give the air box positive padding. Keep each child envelope inside its parent.
Rotate the child about its local Z axis by 0 to 3 quarter turns. Then apply its translation.
The parent transform applies to both. The net offsets add at each level.
Net 1 selects the first entry in `names`. The exporter appends the remaining board nets in geometry order.
Net 0 selects an insulator. Material 1 is air.
Board dielectric IDs start at 2. Component dielectrics follow in `materials` order.
The next ID identifies board copper. Palace treats each positive net as a perfect conductor.

`include/kr/em3d_layered_mesher.hpp` and `src/em3d_layered_mesher.cpp` define the mesh and its checks.
The board uses priority 0 for dielectric plies, 1 for copper and plated walls, and 2 for bores.
Higher values take precedence. Different materials or nets at the same priority cause an error.
This check also applies below a higher priority solid.
A zone uses its filled rings. Each doubled bridge separates a hole from the outer ring.
The exporter also subtracts each explicit polygon cutout from that zone.
An antipad must keep its insulating material in each cell except at a drill or plated wall.
Each slab must retain some clearance.

Straight tracks use octagonal ends. Pads and drills use flat or octagonal corners.
The board path accepts quarter turns and axis-aligned ports between surface pads.
It rejects arcs, custom pads, fractional grid cuts and unsupported port geometry.
`ball` uses octagonal sections. `package_wire` converts an item 669 wire profile from millimeters.
It reverses the Z direction and samples the segments with overlapping boxes.
These approximations apply before the integer subdivision.

Each assembly caches local prisms and all their material priorities by SHA-256.
The key covers the local box, solids, cutouts and labels. Each child has its own key.
Placement and net binding occur after lookup.
A common planar subdivision and common Z stations match the cells at each interface.
The final subdivision can extend fine cuts across the board. The limit is two million prisms.
Each prism gives three tetrahedra. The audit checks positive volume, total volume, face orientation,
face count, the exterior and net connectivity. A point contact between different nets is a short.
A net must connect through shared faces.

The request includes the component tree, binding table and SHA-256 of the compact `kr.em3d.mesh` record.
The cutout includes this record and the cache hit count.
`tools/em3d_palace.py` checks the digest, volume, face pairs, boundary, interfaces and nets.
It writes the coarse and fine MSH2 files without Gmsh or Boolean fragments.
The fine mesh divides each tetrahedron into eight parts with shared edge midpoints.
The worker checks the port area and both contacts after it removes conductor volumes.
This path uses the supplied mesh size. It rejects edge targets and field probes.
Gmsh and Palace run only as separate processes.

`tests/test_em3d_layered_mesher.cpp` checks narrow cuts, nested placements, wire contacts and refusals.
`tests/test_phase_db_mesh_waveport_flex.cpp` checks the eight-layer fanout and two SMA connectors.
The SMA test solves the transverse electrostatic problem on each mesh.
It compares complex S11 and S21 at 10 GHz with the monolithic TEM solution. The tolerance is 0.01.
With local Palace and Gmsh, `tests/python/test_em3d_palace.py` also solves a two-port line on independent meshes.
It checks all four complex terms at 1 MHz, 500.5 MHz and 1 GHz with the same tolerance.

### Differential via transitions

`ViaTransitionSynthesizer::evaluate` checks a signal pair, shared stadium opening and
two, four or six ground vias. `optimize` searches the supplied opening and return radii
and all three symmetric rings. It excludes illegal holes, rings, pad clearances and cuts.
The drill point depth is measured from the bottom surface. A proposed depth preserves the
exit contact at the thinnest stack and clears the fifth harmonic at the thickest, allowing
for tool point height and depth error. The caller must explicitly request the cut.

The analytical model uses an odd-mode two-wire line with a ground image correction,
pad capacitance and an open shunt stub. It samples Nyquist, the third and fifth harmonics
and any in-band fundamental stub resonance. The JSON reports linear mixed-mode amplitudes,
the local impedance step and the worst values over nominal and corner samples. The score
adds the largest absolute step reflection, maximum SCD21 and a quarter of the sum of
maximum SDD11 and one minus minimum SDD21. Lower wins. Equal scores at twelve decimal
places prefer fewer returns, then smaller opening and return radii.

The stack has six copper layers, uniform material and a common scale factor for all five
dielectrics. The sweep varies this factor, registration along the pair axis and drill depth.
Changing a single ply, material, copper thickness, plating or exit layer requires a new
evaluation. The four ports are input P/N then output P/N. The fixture supplies the board
bytes and request to `export_em3d_cutout`. Version 1 carries intact barrels. For backdrilled
designs the fixture supplies the bottom cut separately for both signal barrels.
The analytical screen leaves compliance indeterminate. Full-wave extraction of the actual
geometry, passivity and causality checks, and board DRC are separate steps.

## Whole-board radiation and polarized fields (item 711)

`include/kr/em3d_radiation.hpp` and `src/em3d_radiation.cpp` provide
`export_em3d_radiation(pcb, scene)`. The outer `kr.em3d.cutout` version 2
contains a complete v1 `board` with its original hashes. The exporter takes the
bounds of all closed straight Edge.Cuts contours and rejects excluded copper.
The contour rings give the actual substrate and voids. Curved board edges are
unsupported. The board frame is right-handed with Y and depth increasing down.
All dimensions in the package are integer nanometers. The C++ scene takes
micrometers, hertz, ohms, henries, farads and conductivity in S/m.

Give each port a unique name and two explicit copper points. A custom surface
pad and a point on a non-island fill can form a pair. Facing copper surfaces
define a vertical gap. Coplanar points must be on facing edges. The signed
normal points into the device and the width spans the remaining axis.
Passive parallel RLC loads have separate terminals. Both solvers retain the
other drives as terminated ports. The material values apply throughout the
declared sweep. Masks are uniform plies. Objects are explicit finite boxes
with a dielectric or a conducting net. Supply the actual conductor contact
geometry, including the bond to the sheet for a conducting post. The air box
surrounds the whole assembly by at least a quarter free-space wavelength at
the lowest frequency. The coarse pitch and its half define the two meshes.

Run `tools/em3d_radiation.py` offline in a new output directory.

```sh
python tools/em3d_radiation.py scene.json run --solver openems --theta-intervals 36 --phi-count 72
python tools/em3d_radiation.py abc.json fem-run --solver palace --adaptive-tol 0.001
```

* The openEMS 0.37 Python bindings and binary run outside the router.
  The adapter uses finite sheets, a center-frequency dielectric conductivity
  fit, a modulated Gaussian, and PML_8 on all sides. It checks for at least
  70 dB energy decay after the pulse. The six NF2FF faces enclose the geometry
  inside the absorbing layers. This path accepts Cartesian lumped and balanced
  gaps meeting the sheets. It refuses multiple rings and modal launches.
* Palace v0.20.0 uses finite-conductivity surfaces, 1 W time-averaged incident
  power, and order 1 or 2 Absorbing boundaries. PML is unavailable. The Gmsh
  path fragments the substrate, voids, copper and lumped sheets, checks
  tetrahedra and contact areas, and refines each launch. For microstrip or
  coaxial WavePort drives, supply `--modal-meshes DIR` with `coarse/mesh.msh`
  and `fine/mesh.msh`. These are externally prepared ASCII MSH 2.2 meshes
  in mm with depth zero at the top of the assembly. Domain 1 is air, followed
  by the dielectric plies. Surface 1 encloses the air box. Subsequent surface
  attributes follow sorted conductor nets, then ports in scene order.
  Modal meshes require one-sided planar faces and a closed conducting rim
  contacting signal and return. Mixed internal and modal ports are unsupported.
  The optional adaptive sweep is checked against a direct sweep.
  The reader rotates the Cartesian vectors from `farfield-rE.csv` and uses
  the single Cartesian pole vector for every basis at that pole. It checks
  accepted power against S11 using delivered current for a lumped port or
  inward power flux for a wave port.

Each drive writes a `kr.em3d.far_field` v1 `fields.json` file on each mesh.
`read_em3d_far_field` reads peak complex rE in volts under exp(+jwt), with
the outgoing propagation phase removed. Each sample holds theta and phi
components as real and imaginary pairs. Theta runs from +Z to -Z, including
both poles. Phi runs from +X towards +Y without repeating the seam. Phi
varies fastest. The origin is in meters. `PolarizedHuygens` accepts the same
consecutive Yee frames as `FdtdHuygens`, uses its enclosure checks, and
retains the two tangential field pairs at a chosen frequency. Supply the
same phase origin in meters on each drive. Its transform includes the
-jk/(4 pi) amplitude and phase factor and the peak DFT normalization.
`solve_polarized_fdtd` streams every requested frequency during one native
port solve. It divides the phasors by the complex incident power wave and
rejects a truncated, weak or inconsistent port.

`far_field_metrics` integrates piecewise constant intensity with exact
solid-angle cell weights. The XZ and YZ cuts assume X co-polarization.
Ludwig-3 uses that same reference. RHCP uses (E_theta + j E_phi)/sqrt(2).
Nulls have no handedness or axial ratio. A linear field has infinite axial
ratio. Directivity uses radiated power, IEEE gain uses radiation efficiency,
and realized gain includes mismatch. All gains are linear. `impedance_bands`
interpolates reflection magnitude and keeps each contiguous interval.
`uwb_response` takes a complex transfer function and incident spectrum on a
uniform frequency grid. It returns the baseband impulse, adjacent-bin group
delays, their range and the maximum normalized correlation over discrete
circular lags. Choose a frequency step with less than pi radians of phase
advance per bin to avoid delay aliasing.

The mesh checks allow 1% resonance movement, 0.02 complex reflection change,
0.5 dB peak realized-gain change and 5% flux and port-power residuals.
A single frequency checks that point only. Exit 0 means the mesh checks
passed. Exit 1 means unresolved and 2 means unavailable. The mesh report
records each comparison. Imported bins start uncalibrated. Set the loss
budget including other loads, power resolution, independent calibration
status and the result of `radiation_converged` before claiming efficiency or
gain. Missing evidence, non-passivity, excess radiation or failed balance
withhold gain. The analytic checks in `tests/test_em3d_radiation.cpp` and
adapter tests in `tests/python/test_em3d_radiation.py` establish numerical
controls. They do not provide a chamber calibration.

## PEC surface currents and characteristic modes (item 930)

Use `include/kr/em3d_cma.hpp` for a metal sheet or shell in vacuum.
Supply vertices in metres and triangles with consistent winding.
Set `finite_dielectric_stack` for any finite dielectric layer.
Both native solve paths refuse this input.

`src/em3d_cma.cpp` assigns one RWG function to each interior edge.
It extracts the static singularity for coincident and close triangles.
This includes separate faces across a narrow gap.
It integrates the transverse radiation kernel to form the real matrix R.
Both solve paths reject a negative eigenvalue below the roundoff limit
of `-64 n epsilon max_eigenvalue` for n interior edges.
The driven solve logs any correction for roundoff.
The modal solve records the minimum eigenvalue and the diagonal load.
Set the relative floor to zero to refuse a singular matrix.
Each mode reports the residual for the original matrix pair.
Its scale is the maximum absolute current times the maximum row sum
of `abs(X) + abs(lambda) abs(R)`.

`sweep_cma` orders the initial modes by decreasing significance.
It makes the first current of maximum magnitude positive.
At each subsequent frequency it matches currents across the full spectrum
by maximum total absolute correlation in the loaded radiation matrix.
It aligns each sign with the preceding current.
A repeated eigenvalue, a correlation below 0.7 or a competing match
within 0.05 sets `ambiguous` for that track through the end of the sweep.
Refine the frequency steps if this occurs. Check the full subspace at degeneracy.
The output includes significance, angle in degrees, current at each triangle
centre and the complex coefficient for a unit gap voltage at each edge.
Use `feed_rank` to read the edge indices in order of decreasing coefficient
magnitude. Equal magnitudes retain the edge order.

For a driven solve, run `tools/em3d_bem.py` in a separate Python process.
Send one JSON object on standard input. Use schema `kr.em3d.bem`, version 1.
Supply `vertices_m`, `triangles`, `frequency_hz`, `direction` and `polarization`.
Use orthogonal unit vectors for the last two fields.
Set `routing` to `auto` to receive status `native` through 3000 interior edges.
The caller then uses the native solver. Larger jobs use Bempp-cl.
The default `worker` route also accepts small jobs.
An `ok` response includes complex coefficient pairs and signed edge maps.
Check for `unavailable` if the package is absent and `unresolved` if GMRES fails.
Invalid data and finite dielectric stacks return `refused` with exit code 2.

## Installed antennas and radomes (item 936)

`include/kr/em3d_sbr.hpp` and `src/em3d_sbr.cpp` contain the CPU solver.
Supply a triangle mesh in meters and unit observation vectors. Put the
boresight first.

Use a consistent face order for each dielectric stack.
The first layer faces the positive normal. An empty stack specifies a
conductor. Zero conductivity selects a perfect electric conductor (PEC).

Use one of two sources.

- `solve_em3d_sbr(scene)` takes rectangular tiles with complex electric
  and magnetic currents. Each tile launches parallel rays. The solver
  integrates the currents on the exit aperture.

- `solve_em3d_sbr(scene, bin)` takes an item 711 `RadiationBin` and an
  empty tile list. The bin supplies the frequency, incident power and
  phase center.

  The solver interpolates the complex Cartesian field on
  the sphere. Each radial tube carries the field times distance and a
  solid angle. The solver adds the direct field once. At each hit,
  it integrates the physical optics currents from the differences in
  tangential fields across the face. The source power checks still apply.

The BVH selects the first hit. Geometrical
optics gives the reflected and transmitted waves for both polarizations.
Each dielectric stack uses a local plane approximation. The physical
theory of diffraction correction covers exposed straight PEC edges
with direct illumination. It excludes multiple edge diffraction.

The scene diagonal and the optional receiver distance must each stay
within 1 m and 250 free-space wavelengths. Each connected object must
span at least one wavelength on one coordinate axis. The BVH must also
show a gap of at least one wavelength between the source and each face.

This conservative check can reject a diagonal gap. Use a full-wave
model for smaller objects or gaps. Use the spherical source and the
matched receiver only in their far zones. The wavelength limit alone
does not establish the far zone.

The solver compares the nominal ray count with twice that count. A
boresight change above 0.5 dB or a path beyond the reflection limit
gives `unresolved`. A sphere that misses the entire mesh at either
density also gives `unresolved`. Fixed sums preserve the order across
thread counts. Use the finer result for the gain pattern, boresight
loss, peak angle, shadow ripple and optional matched `|S21|`. Use
these values only for diagnosis unless the status is `valid`.

## Paired EM field slices (item 727)

`include/kr/em3d_field_slices.hpp` and `src/em3d_field_slices.cpp` implement the offline
`kr.em3d.field_slices` v1 bundle and `EmFieldSliceViewerEngine`. The caller supplies the solver
name, board SHA-256, solve frequency, datum, expected poses, plot samples and planes.
`encode_em_field_slices` returns a JSON manifest and a binary payload. Labels use printable ASCII.
Planes sort by elevation and ID, samples by sweep parameter and grids by pose key.
Each grid is a contiguous row-major array of little-endian IEEE binary32 magnitudes.
The reader checks the payload SHA-256, byte offsets, lengths, dimensions, units and finite values.
It rejects duplicate keys, ambiguous cursor positions and mixed solve frequencies.

All coordinates are in millimetres. Subtract the KiCad assembly datum and negate the resulting
Y coordinate to obtain right-handed world coordinates with +Z out of the board.
Grid columns and rows increase along local +X and +Y from the first cell centre.
A moving plane rotates counterclockwise around the local origin, then translates in world XY.
The shared camera and numeric probes undo that transform before choosing a cell.
Each side can select a plane by ID. The defaults prefer stationary |Bz| and moving |J|.
Only matching pose ID, run ID and frequency can supply a frame. Missing grids and unsampled
parameters produce explicit gaps with transparent pixels. Each quantity keeps its own maximum
over the whole bundle. Log display clamps at one millionth of that maximum.

The scrubber and sparkline share a cursor. Angle and phase wrap at 360 degrees. A frequency
plot may span other frequencies, but only the exact solve frequency can show fields.
The host drives playback one tick at a time. Reduced motion leaves manual stepping available.
The engine emits RGBA frames, an SVG preview and JSON telemetry without a GUI or a solver.
`tests/test_em3d_field_slices.cpp` checks registration, pairing, playback and corrupt inputs.

## Offline 3D field calculator (item 938)

`include/kr/em3d_field_calc.hpp` and `src/em3d_field_calc.cpp` use peak complex E, H and J
in SI units. The 3D record is separate from the slice magnitudes. Those magnitudes have no
phase. To use a saved solve, call `field_dump` in `tools/em3d_field_dump.py` and save the
returned bytes. The converter needs NumPy. For VTU and VTK it also needs meshio.

- For a Palace mesh, supply linear tetrahedra and a map of field names. For example, use
  `vtk_fields={"E": ("Er", "Ei"), "H": ("Hr", "Hi")}` if the export uses those names.
  Give the real and imaginary parts at all nodes or at all cells. Set `metres_per_unit`
  to the length of one mesh unit in metres.
- For FDTD, put the increasing node coordinates `x_m`, `y_m`, `z_m` and complex arrays
  `E`, `H` and optional `J` in an NPZ file. Index each field by Z, Y, X, component.
  Use collocated node values or cell values. Align staggered samples before export.
  The calculator refuses a J expression if there is no J array.
- Give one material row per cell in source order (X first for FDTD). The columns are
  permittivity in F/m, permeability in H/m, conductivity in S/m, sheet resistance in ohms
  and loss tangent. Supply the `calibrated` and `absorbing` masks as cell data or as flat
  arguments. In an NPZ file, index the masks by Z, Y, X. Mark every absorbing cell,
  including the perfectly matched layer (PML). A separate `pml` mask also excludes cells.
  Extra masks can only restrict use. A point or integral that touches a marked or
  uncalibrated cell fails in full.
- Supply `pose_id`, `run_id`, `frequency_hz`, `board_sha256` and `domains`. Each domain
  is a list of pieces such as `{"cell":0,"vertices":[[0,0,0],[1,0,0]]}`. Split paths and
  faces at cell boundaries. Use two local points for a directed line, three for a triangle
  in right-hand order and none for a full cell. Use fractions along the box axes or the
  last three barycentric coordinates of the tetrahedron. Keep the same domain indices
  when you reuse a recipe on another mesh.

`decode_em_field_dump` checks the SHA-256 of the JSON header and little-endian binary64
cells. Add recipes to `EmFieldBundle::recipes` before you call `encode_em_field_slices`.
An empty recipe list leaves the v1 files unchanged. After you load the bundle, call
`EmFieldSliceViewerEngine::evaluate_recipe(index, dump)` at the matching cursor.
The board, pose, run and frequency must agree. For a point query, also give the cell
index and local coordinates. Use `evaluate_em` for a record without the viewer.

`em_recipe_json` and `read_em_recipe` use canonical JSON. For example,
`{"expression":"IntegrateSurface(0,Poynting)","si":[1,2,-3,0]}` gives watts.
The parser checks scalar and vector operations and integer exponents of kg, m, s and A
before it reads a field. It accepts arithmetic, `dot`, `cross`, `conj`, `real` (`re`),
`imag` (`im`), `mag` and scalar `phase` in radians. The parser limits a recipe to 4096
bytes, 256 nodes and 48 levels. The evaluator stops after 16 million node visits.
It cannot call code or open files. Integrals cannot nest.

| Expression | Result |
| --- | --- |
| `IntegrateLine(0,E)/IntegrateLine(1,H)` | Coax impedance in ohms for a radial path and a closed current loop |
| `IntegrateSurface(0,Poynting)` | Signed flux of `0.5*real(cross(E,conj(H)))` in W |
| `IntegrateSurface(1,SurfaceLoss)` | Sheet loss in W from the tangential H field and sheet resistance |
| `IntegrateVolume(2,We+Wm)` | Mean stored energy in J from the peak fields |
| `omega*IntegrateVolume(2,We+Wm)/(IntegrateVolume(2,DielectricLoss)+IntegrateSurface(1,SurfaceLoss))` | Unloaded Q when these are all internal losses |

`DielectricLoss` includes conductivity and loss tangent. Do not count the same loss twice.
The calculator uses fixed quadrature. Refine the mesh to check convergence.
`tests/test_em3d_field_calc.cpp` checks the analytical examples. The slice tests and
`tests/python/test_em3d_field_dump.py` check the same two saved files by digest.

## Cross-physics field datasets (item 949)

Use `include/kr/field_dataset_pipeline.hpp` to make a `kr::field::Dataset`.
Each sample has a position in metres, a domain ID and a positive integration weight.
Keep a separate sample for each side of a material boundary.
Use the same normal to compare the two fields.

| Input | Conversion and limits |
| --- | --- |
| Saved Palace or Cartesian fields | `EmFieldSliceViewerEngine::dataset` in `src/em3d_field_slices.cpp` checks the board, solve and cursor. `from_em` in `src/em3d_field_calc.cpp` reads E, H and optional J. Select the real or imaginary part. The calculator rejects absorbing and uncalibrated cells. |
| EM volume or interface | Supply one material ID per cell. The default rule uses one centroid per cell. For a face, supply a local probe and weight in each adjacent cell. The calculator interpolates each side separately. Check `has_j` before use of J. |
| Thermal solution | `from_thermal` in `src/thermal_transient_nl.cpp` uses a balanced solution. It calculates the temperature in K and the heat flux in each element from its conductivity and temperature gradient. |
| Yee grid | `from_fdtd` in `src/field_dataset_sources.cpp` uses the edges and faces of each cell. Supply cell IDs with X first and fastest. E and H retain their half-step time offset. Use saved phasors for frequency analysis. |
| Other solvers | The same file converts RF heat, mechanical displacement, moisture concentration and magnetic flux density. Supply RF cell volumes in cubic metres. Set the physical extent before you copy RF cells. The mechanics adapter skips inactive cells. Moisture uses the input mass unit per cubic metre. Planar models use a centred extrusion. |

Set the source of a `solution` node to the dataset.
Pass the graph and the output index to `evaluate` in `src/field_dataset_pipeline.cpp`.
The engine rejects cycles in the full graph.
It evaluates only the nodes that feed the output.
For cell data, supply bounds that include the cell faces.
Without bounds, the engine uses the sample envelope.
The overlap check uses axis-aligned boxes. It can reject disjoint parts with intersecting boxes.
Adjacent boxes can touch. Copies cannot repeat a sample at the same position in the same domain.

- Choose the normal axis and plane position for `mirror`. For parity p, the polar normal factor is -p.
  The two polar tangent factors are p. E, J, u and q are polar vectors.
  H and B are axial vectors. Their factors have the opposite signs.
- Use `revolve` for a meridian at (r, 0, z) with r greater than zero.
  Supply area weights. The engine multiplies each weight by 2 pi r divided by the copy count.
  It rotates both vector types about +Z. Use +1 for an axisymmetric field.
  Use -1 for alternating vector signs in an even number of sectors. Scalars keep their sign.
- Set the translation in `origin` for `periodic_array`. The copy count includes the original.
- Use `difference_join` on matching extents and field layouts. Use the same units and components.
  The join requires a unique position and domain pair with equal weights in both inputs.
- End a chain with `cutplane`, `cutline` or `cutpoint`. Cuts select existing samples within the coordinate tolerance.
  They retain the input weights. Supply a separate integration rule for a surface or line integral.

Use a fixed sample count for a `Sweep`. Set `max_field_mb` in MiB.
The limit applies to retained sample arrays. It excludes solver memory, graph work space, events and scalar traces.
The store reserves whole steps for pins first, then endpoints, then stride positions.
Lower indices have priority in each group. A zero budget keeps only traces and events.
Check `wants_fields()` before field extraction. Call `append` for every step to keep all scalars and S-parameters.
Call `residual` for each iteration. Read `events(cursor)` before the next write.
Advance the cursor by the number of events read. Each step event identifies its trace row and retention state.

Use `track_eigenmodes` for complex E slices on the same ordered probe grid.
Use `track_modes` for other equal-length complex vectors.
The assignment maximises the sum of the modal assurance criteria.
Reorder each new set with the returned indices before the next comparison.
Ties use index order. A degenerate subspace can have more than one valid basis.

`tests/test_field_dataset_pipeline.cpp` checks solver conversion, symmetry, interfaces, storage and replay.
It follows the TM020 and TE011 branches of a cylindrical cavity through a frequency crossing.
`tests/test_phase_dc_dataset_spec_play.cpp` checks graph and sweep contracts.
`tests/test_em3d_field_slices.cpp` checks the saved field inputs.

## Simulation triage and sweep budget (item 565)

`include/kr/em3d_regime.hpp` and `src/em3d_regime.cpp` select a method for one net, loop or connector.
The command reads one JSON request. It never starts a solver.
Use `hyperroute --sim-triage board.kicad_pcb [text|json|html] < request.json` for standard input.
The GUI uses `hyperroute --pcb-in board.kicad_pcb --sim-triage request.json`.
Both forms accept a final output format. The default is text.
This synthetic example specifies a 1,000-point sweep of a buck converter.

```json
{
  "kind": "loop", "nets": ["SW", "RET"], "frequency_hz": 500000,
  "rise_ns": 2, "effective_er": 4, "di_dt_a_ns": 2,
  "loop_area_mm2": 3, "reference_continuous": true,
  "geometry_steps": [10, 20, 5], "max_seconds": 86400, "max_mib": 4096,
  "runs": [{"regime": "quasi_static", "elements": 50000, "peak_mib": 256, "seconds": 120}]
}
```

Use `net`, `loop` or `connector` for `kind`. Supply the magnitude of the current slew and the 10% to 90% rise time.
Specify the continuity of the return path. Only a loop requires the enclosed area.
The advisor adds all track and arc lengths on each net. Each via adds one board thickness as an upper bound.
It adds the lengths for a loop and uses the longest leg for parallel signals.
The largest pad dimension divided by the narrowest trace width on the same net bounds the width ratio.
These bounds include branches. They do not prove connectivity.
Missing required inputs or geometry give `unknown` and a list of the missing data.

The bandwidth is the larger of the signal frequency and `0.35 / rise_time_s`.
The electrical length is `length_m * bandwidth_hz * sqrt(effective_er) / c`.
The thresholds below are conservative screening assumptions. They do not specify solver accuracy.
A distributed path has at least 0.05 wavelength. A fast signal has a rise time of at most 1 ns or bandwidth of at least 100 MHz.

1. Use `full_wave` for a fast or distributed signal at a connector, a reference gap or a pad ratio of 2 or more outside a loop.
   Also use it for a distributed loop, a distributed path at 0.1 A/ns or more, or a distributed path with loop area at least 25 mm².
2. Use `quasi_static` for other loops, reference gaps, slew of at least 0.1 A/ns or area of at least 25 mm².
3. Use `pex` for other fast signals, distributed paths or connectors.
4. Use `lumped` for the remaining short, slow nets.

Supply comparable local `runs` for the same solver, hardware, mesh policy and geometry range.
Each complete record for the selected regime supplies a cell or element count, peak MiB and seconds for one solve.
The report gives the minimum and maximum of each quantity. Only wall time scales with the product of `geometry_steps` (default one point).
The upper bounds trigger warnings above either optional limit. Without matching records, costs stay unknown (JSON `null`).
`tests/test_em3d_regime.cpp` checks the rules, estimates and all three output formats.

## Plane cutouts under differential pads (item 567)

`include/kr/em3d_pad_cutout.hpp` and `src/em3d_pad_cutout.cpp` add a read-only check to the signal integrity audit.
The audit supplies the differential nets, reference nets, straight tracks and arc chords.
The check compares the transverse pad width with the widest trace at each connector, choke or series capacitor pad.
It skips pads that match the trace width or are narrower.

The check sums the dielectric plies to the next copper layer from either face.
It uses the saved reference fill for a solid plane and the explicit zone rings for intentional openings.
For a shared opening, the target includes both pads. For separate openings, each target includes one pad.
The offset is the difference between the centers of the two bounding boxes.
The overhang is half the larger difference in their X and Y dimensions.
The advisory limit of 0.20 mm comes from the overshoot example in Note 1.
Missing height, ambiguous geometry or missing plane evidence gives an `unassessed` result.
The `signal_integrity.pad_cutouts` report excludes ESD diodes and connector shells. It gives no TDR impedance.

`export_pad_cutout_sweep` accepts two to nine increasing margins from 0 to 500 micrometers.
The caller supplies a function that returns a board with fresh fills for each rectangular opening.
The exporter checks the opening and the fill before it calls item 558 with the same region and ports.
Only a 3D solver can evaluate the TDR response. The router does not use the advisories or change the board.
`tests/test_em3d_pad_cutout.cpp` checks the five four-layer examples and their sweep packages.

## Verification of 3D EM results (item 559)

`include/kr/em3d_verify.hpp` and `src/em3d_verify.cpp` define `verify_em3d`.
The caller specifies one scalar metric, its units and location, and the tolerances before the first run.
The verifier checks the limits and calls `export_em3d_cutout` before it calls the solver adapter.

The adapter receives the same cutout bytes and limits for the coarse and fine meshes.
The verifier checks the port names and order against the cutout.
Each port must have the same positive real reference impedance on both meshes.
Both runs must use the same solver version, thread count and frequency grid.
Each mesh must have zero invalid elements. The fine mesh must have more elements.

At each frequency, the verifier checks the largest singular value of the complex S matrix
against one plus `scattering_tolerance`. It uses complex Jacobi rotations and includes the
residual row sums in the bound. The same tolerance limits `|Sij - Sji|` and the imaginary terms at DC.
Each run must supply a finite, nonnegative minimum port resistance at DC or low frequency.
For a time-domain run, the caller specifies `max_end_energy_fraction`. The energy after excitation must
start above zero, never increase and end at or below this fraction of the initial energy.

The relative delta is `abs(coarse - fine) / abs(fine)`. Two zeros give zero.
A zero fine result with a nonzero coarse result gives an undefined delta.
Only a finite delta at or below the limit and a complete set of successful checks give `pass`.
All other results give `unresolved` with diagnostics.

The JSON report (`kr.em3d.verify`, version 1) and HTML report include the cutout hash,
limits, run data, runtime in seconds and audit results.
`tests/test_em3d_verify.cpp` uses synthetic responses and checks both reports for byte equality.

## 3D EM parameter studies (item 933)

Use `include/kr/em3d_optimetrics.hpp` and `src/em3d_optimetrics.cpp` for offline studies.
Start with a version 1 cutout from item 558.
Bind each axis to one numeric path under `/geometry` or `/stackup`.
For example, use `/geometry/0/end/0` for the first track end coordinate.
Use `/stackup/1/dk` and `/stackup/1/df` for the first dielectric.
Set `integral` for nanometers. The engine rounds these values before the clearance check.

The cutout keeps its original board and request hashes.
The engine changes only the selected numbers. It does not rebuild clip lists, fills or ports.
Reject a change that invalidates any of these data in the clearance callback.
Supply the KiCad clearance check for the complete candidate.
The engine never writes the candidate to the board.

Use `bind_solver` with a native FDTD, Palace, openEMS or PyPEEC adapter.
The caller supplies the adapter and the objective function.
The engine does not start external programs.
The adapter must support the requested material, geometry and measurements.
Return a failure for an unsupported case.
`audit_em3d_run` in `include/kr/em3d_verify.hpp` and `src/em3d_verify.cpp` checks each mesh before scoring.
It applies the single-run checks from item 559.
Use `verify_em3d` for the full two-mesh comparison on an exported board.

`sweep` checks the trial count against the budget before the first solve.
The last grid axis changes first. An explicit list keeps its input order.
Sobol sampling supports up to eight axes. Latin hypercube sampling uses stratum centers.
Set a positive sigma for a normal distribution about the nominal value.
Zero selects a uniform distribution over the bounds.
The yield denominator includes all draws, including failures, timeouts and clearance rejections.

Use deterministic callbacks. Use reentrant callbacks with multiple workers.
Workers can finish out of order. The report keeps the original order.
`manifest_json` records the axes, seed, backend, draws, candidate hashes, outcomes and objectives.
`manifest_sha256` covers the complete JSON bytes, including the final line feed.
Worker counts and elapsed times do not enter the manifest.

`optimize` minimizes a positive weighted sum with pattern search, Powell direction search or Nelder-Mead.
It gives priority to candidates that pass all requirements.
Each rejection consumes one attempt. The engine reserves the last attempt for a fine mesh.
It repeats the clearance check before that solve. Both meshes must pass.
The adapter must increase the element count on the fine mesh.
The search gives no guarantee of a global minimum.

`adjoint` uses one nominal multiport field solution for all material regions at one frequency.
Supply reciprocal, nondispersive media, real port references and normalized RMS fields.
The electric field product uses no complex conjugation.
Supply the participation of each region in the same simple mode for frequency slopes.
These derivatives do not cover moving boundaries or degenerate modes.
`verify_radius` checks four independent holdouts for one material after differentiation.
It checks both signs of each axis against the specified S and frequency errors.
The endpoint checks do not prove an error bound at every interior point.
Read the absolute limits with `limits()`.
`tune` rejects a different response or derivative set.
It also rejects a change if the sum of the two absolute changes divided by their respective limits exceeds one.

`tests/test_phase_db_optimetrics.cpp` checks the stub filter, yield, replay and independent material perturbations.
It uses analytical responses and synthetic solver records.

## Passive field models for SPICE (item 563)

`include/kr/em3d_macromodel.hpp` and `src/em3d_macromodel.cpp` define `make_em3d_macromodel`.
The converter calls `export_em3d_cutout` to check the board pads, layers and nets. Supply
the field solver's port map separately. Its names, order, signal and return pins must match
the cutout. Each port must use the specified real reference impedance. Identify the field
and device model sources and state whether each includes package inductance. Two claims
for the same package or a missing declaration stop the conversion.

Use one to eight reciprocal ports and at most 4096 frequencies in increasing order.
Supply S, Z or Y matrices in receive-row, drive-column order, or Touchstone 1.x S data
in RI, MA or DB format. For Touchstone, supply the port map from the solver sidecar.
The reader checks any `! Port[1] = name` labels and the reference impedance in the file.
It converts S to Z and rejects a singular `I-S`.

- For an electrically short loop, set `pin_hz` to a positive sample frequency.
  The converter uses the real part of Z for R and divides the imaginary part by angular
  frequency for L. Both matrices must be positive definite. The absolute value of each
  coupling factor must be less than one. Controlled voltages reproduce mutual resistance.
  The model holds R constant down to DC.
- For broadband data, supply at least four frequencies. Vector fitting uses a common
  monic denominator and real numerators in normalized frequency. Four pole relocations
  use QR elimination. The converter tries proper models from order zero through six.
  The maximum relative Frobenius error across the Z or Y samples must be at most 0.1%.
  The Routh test rejects unstable poles. The converter checks the least eigenvalue of
  the real part at each sample, at five new points per interval, at DC and at infinity.
  A separate check subdivides a Bernstein polynomial in squared frequency. This checks
  passivity between grid points and outside the band. If the check cannot certify the
  model, the verdict is `unresolved` and the converter supplies no circuit.

Use `subckt` in ngspice. Connect the unique `RefDes.Pin` terminals in header order.
Use `body` in a flat `simulate_spice` deck. The broadband network uses capacitors and
controlled sources for the states. The JSON and standalone HTML reports give the band,
DC policy, RMS and maximum errors, minimum sampled passivity margin, port map and provenance.
`tests/test_em3d_macromodel.cpp` compares a two-port step with the direct RLC circuit,
checks a three-port transmission and rejects active, unstable and incorrectly mapped models.
Set `KR_TEST_NGSPICE=1` to repeat the transient test with ngspice.

## High-speed channel reach (item 801)

Call `audit_hs_reach` with the board, the xSignal and the channel limits.
Use `redriver`, `retimer` or `common_mode_choke` for the applicable series part.
Give the input and output pins for each part. Supply the layer loss at Nyquist
in dB per inch. To use a stackup estimate, add the conductor and dielectric
losses in dB per metre. Multiply the sum by 0.0254.

The audit puts each trace and via before the receiver on its net.
The reach calculator checks each repeater input. A redriver keeps the
incoming jitter and adds its own jitter. A retimer starts a new clock
segment after the input check. A failed input stays in the report.
The port and the far end of the cable have separate limits. Give the cable
loss and jitter explicitly, even if both values are zero. The locations
give the clock source and receiver for each eye. USB4 permits at most
two retimers. The last active part cannot be a redriver.

Supply a capacitance curve for each extra fitted data pin. The audit treats
each such pin as a shunt load. It cannot infer the load from a part name.
Supply the minimum hold voltage and maximum rail voltage for each power
clamp. The rail list comes from the caller. The audit checks the differential
choke loss at three times the Nyquist frequency. It checks both S_cd21 and
S_cd21/S_dd21 from Nyquist through the third harmonic. Missing data gives
`unassessed`. Only `pass` meets the limits. This is a loss and jitter budget.
Use the SerDes simulation for a waveform analysis.

## Offline SerDes channel simulation (item 651)

`SerdesChannel::read` takes full single-ended Touchstone 1.x S data. Give each
lane's TX and RX pairs in polarity order, victim first, using every port once.
Use `add_aggressor` for separate NEXT and FEXT measurements on the same grid.
The reader checks the power of every incident wave combination at each frequency.
The negative-time energy check uses the second half of the inverse transform.
A sweep must resolve the propagation delay within the first half. This finite-band
check cannot certify causality outside the sweep. ILD uses a least-squares fit
in 1, √f, f and f². ICR uses the summed NEXT and FEXT power at the victim RX.

`IbisAmiEngine` accepts a data-only AMI 7.2 Init subset. Model-specific inputs
are `TX_FFE` and `RX_DFE` groups with consecutive `Tap_0`, `Tap_1`, … floating
inputs, and `CTLE_Zero_Hz` and `CTLE_Pole_Hz`. No external library is loaded.
On Linux, `isolated_init` runs the built-in filter twice in restricted child
processes and checks all returned samples. Other hosts refuse that option.
The eye bounds include bounded distortion. The BER bathtub also includes
Gaussian noise and random jitter. PRBS7 and PRBS15 use all-ones seeds and
Gray-coded PAM4. Zero observed errors give a one-sided 95% upper bound
under an independent-trials assumption.

`ComAnalyzer::analyze` reports 20 log10 of the signal divided by the interference
quantile at the chosen detector error ratio. Supply the channel at the intended
reference planes, including any package networks, and specify the equalizer,
noise, jitter and threshold. `ComAnalyzer::optimize` compares the declared FFE and CTLE
settings, trains the DFE and clock for each, and records the trials. The JSON
and SVG are reference screening results.
For an offline comparison, unpack the six [IEEE 802.3bj channel files](https://www.ieee802.org/3/100GCU/public/ChannelData/kochuparambil_3bj_02_0913.zip)
and run `kr_tests "[serdes-reference]"` in that directory. The test uses a fixed
equalizer and a declared 10% negative-energy limit for the band-limited records.
It compares the decisions and margins with [cases D and E on slide 9](https://www.ieee802.org/3/bj/public/sep13/kochuparambil_3bj_01_0913.pdf).
The published draft package sweep differs from the file-port calculation.

## Prepare a native SPICE sweep (item 639)

Use `PreparedSpice` in `include/kr/spice_sim.hpp` for one fixed deck and one
analysis. The request owns a snapshot of the schematic, ports and models.
Make a new request if any of these inputs change. Call `run` in trial order.
Specify positive SI values for resistors, capacitors and uncoupled inductors
in the deck or schematic. Each trial starts with the original values. For a
fresh comparison, write each changed value with `std::to_chars` in general
format. This preserves the exact deck and experiment digests.

The loader in `src/spice_sim.cpp` keeps card ranges, tokens and source offsets
in flat arrays. It limits each deck and PEX input to 32 MiB and four million
tokens. A circuit can have one million devices and 250,000 rows with ground.
The stamp plan sorts matrix terms by column, row and insertion order. It
sorts right-side terms by row and insertion order. Each worker adds all
terms for its assigned destinations. A trial can use 1 to 64 workers.
The sparse solver checks the column offsets and row indices after zero
sums are removed. A change of right-side buffer keeps the same plan.

`src/schematic_sweeps.cpp` prepares one circuit per tab. It selects plot
rows from the full samples. Standard-value tuning also uses one native
plan. Each trial has its own factors, history and diagnostics. IBIS changes
the matrix during iteration, so it uses a fresh solve. The preparation
record gives the reason, the number of preparations, plans and attempted
solves, and the bytes for the main arena and stamp arrays. These counts
exclude solver factors, nested strings, input attachments and reports.
Pass a `TransientRecord` to `run` to check all samples before plot reduction.

## Parametric yield (item 664)

Use `MonteCarloYieldEngine` in `include/kr/monte_carlo_yield.hpp` and
`src/monte_carlo_yield.cpp`. Supply a seed, run count, ordered parameters and
inclusive metric limits. Keep the experiment and the returned ledger together.
`sample` records the actual double values and weights. `replay` takes those
rows directly, in order, so another evaluator can check the same population.
`run` does both. Each evaluation retains its status, metrics and diagnostic.

Each row represents one assembly. Parts with the same nonempty lot name
share one random quantile on that row. The next row draws fresh lots.
Independent device quantiles vary by reference. A group replaces its device
quantiles with correlated normal scores using a Cholesky factor. Specify a
symmetric positive definite correlation matrix with unit diagonal. These
are correlations before truncation or marginal conversion. Use a shared lot
and zero device variation for perfect tracking.

Specify absolute SI scales. Gaussian truncation is symmetric in units of the
untruncated sigma. Uniform and symmetric triangular scales are standard
deviations. Discrete bins give signed multiples of the scale and explicit
probabilities that sum to one. Add the two scaled offsets to nominal.
For log-normal values the scales are in natural log units. Multiply the
median by the exponential of the combined offset.

The native evaluator substitutes numeric values for `{reference}` in a fixed
SPICE deck and reads signed samples, magnitudes or half-power bandwidth
from named probes. Use a divider, RC or RLC network, or controlled sources
for a linear amplifier or feedback regulator. Put acceptance limits in the
experiment. The external option runs the isolated ngspice batch adapter.
Set `KR_TEST_NGSPICE=1` to include the live comparison in
`tests/test_monte_carlo_yield.cpp`. A custom evaluator can return a timeout
status. The evaluator owns its deadline. Exceptions, unsuccessful solves,
missing metrics and nonfinite outputs censor the entire row.

Point yield covers converged rows. Conservative yield divides the weight of
passing rows by the weight of **all** rows. Only independent trials get
two-sided Clopper-Pearson intervals at 95% and 99%, counting censored trials
as failures. Latin hypercube and digitally shifted Sobol draws are dependent.
Sobol accepts up to ten independent device and lot dimensions combined.
Importance sampling mixes equal shares of nominal draws and draws with one
random dimension in its outer deciles. Both yields use normalized likelihood
weights. Corner stress checks the 0.1 and 99.9 percentiles. Its pass fraction
does not estimate a production probability.

JSON and HTML show per-metric histograms and Spearman correlations on the
raw converged rows. Rank by the stronger absolute association of failure
with the input or its deviation from nominal, breaking ties by output
correlation. Constant ranks score zero. These associations do not prove
causality. Ppk uses sample standard deviation. Cpk estimates within-process
sigma from the average successive moving range divided by 1.12838 for
independent draws. Undefined indices are null, as are both indices for
importance and corner samples.

## Support circuits and bench captures (item 808)

Use `audit_two_wire_bus` for one wire. Supply the I2C speed class and the
worst simultaneous drive states for each I3C phase. A legacy target needs a
filter of at least 50 ns. Keep the I3C clock high time below 50 ns.
Use `audit_optocoupler` with the minimum current transfer ratio at the
operating temperature. Give the LED loss as a fraction from 0.30 to 0.50.
The check requires a positive saturation margin.

Declare each fitted zero-ohm part in `ThermalDcBoard::jumpers`. Supply its
two pin numbers, maximum resistance (20 to 50 mΩ) and current rating
(0.5 to 2 A). Use one analysis net for the two separate copper islands.
The DC solver connects the pad centre cells through the package resistance.
It puts half the heat at each contact. It rejects a copper path that bypasses
the part on the grid. The copper cross-section check covers copper only.
The voltage check includes the supply and return jumpers. An overload on
either path fails sign-off.

Pass one local FIFO snapshot to `MixedSignalCoSimulator::compare_capture`.
Use one `BenchCapture` per wire. Give the expected sample count separately.
A run holds 1 to 2^N − 1 samples for an N-bit counter. A wrap word with
count zero holds 2^N samples. Mark each known gap with an unknown word.
A loss marker or more than 8192 words invalidates the full snapshot.
The check subtracts the latency from the trigger marker index. It compares
sample values only after it verifies the counts and the time range.
An unknown input or an X or Z in the reference interval prevents a match.

## Cold-board bench sheet

Use this model only for an isolated low-voltage prototype. The caller must confirm that scope.
The sheet never authorizes power. It describes three separate tests on one rail.

- **Cold meter.** The meter drives the bulk capacitor and its parallel shunt through the
  source resistance. The open-circuit voltage equals the compliance voltage. Each probe direction
  starts with the same rail charge. An optional ideal diode limits the forward voltage.
  The sheet gives the probe voltage plus and minus the specified meter error at 0.1, 1, 5 and 10 s.
  A zero-ohm shunt holds the rail at zero.
- **Startup.** Supply the total current and duration of each stage. Include all inrush.
  The model requires the full peak demand without current limiting. It checks the reset voltage
  at this peak with and without the ammeter. The path includes both leads and all series parts.
  The upper bound uses the supply setting range and each part's peak, voltage drop and I²t limits.
  The model assumes a fault immediately after startup. It subtracts the startup I²t from each
  rating. Each fault pulse starts at the specified overshoot multiple of the setting.
  The current then stays at the setting or falls to the specified foldback fraction.
  For hiccup mode, specify the maximum number of pulses before cutoff. Each retry includes
  overshoot. The model gives no credit for cooling. Each path reports an empty intersection
  if the rail drops below reset or the lower bound exceeds the upper bound.
- **Rebound.** Supply both capacitor voltages at bleed removal. Disconnect all external loads.
  Charge flows only through the resistor between the two banks. The voltage difference decays
  with time constant `R C1 C2 / (C1 + C2)`. Total charge stays constant.

A missing interval means that the model could not assess the inputs. The sheet gives the reason.
The model requires ratings for both components and copper, known initial voltages and a finite
overshoot bound. An empty intersection means that no setting meets all the stated limits.
## Mixed-signal transients (item 665)

Call `MixedSignalCoSimulator::run` with a circuit, stop time and maximum
analog step. Times are integer femtoseconds. Specify a positive supply and
one initial voltage per analog node, starting with ground at index zero.
Use simple ASCII identifiers for digital nets. Stimuli with different driver
numbers can share a net. A batch of simultaneous changes resolves before
any gate reads its inputs. Zero-delay outputs arrive in the next delta
cycle. The simulator rejects ambiguous updates to one driver and stops on
a delta, event, sample or solver limit.

The input bridge holds the last binary value between thresholds, or drives
X there if hysteresis is disabled. A slow edge drives X on the first tick
past the configured time limit. The `slow_edge` fault warns of potential
metastability and input shoot-through. Output pins use a linear voltage ramp and
a state-dependent series resistance. X drives the midpoint of the rails
with the mean on-resistance. Z leaves the specified leakage resistance to
the low rail. A released open-drain net at the end of a run needs a path
through resistors or inductors to a positive bias or a high driver.

The sparse MNA solve uses variable-step BDF2 with backward Euler restarts.
The device models cover RLC branches, resistive supplies, Shockley diodes
and square-law MOS channels without body effects. The solver stops at
digital events, ramp ends and input deadlines. If a trial ends in another
threshold region, bisection locates the first changed tick using the same
accepted history. Choose a step short enough to resolve excursions that
could start and finish within one step.

VCD records every digital delta in order. JSON includes the settled node
voltages at each accepted time and the timing and electrical faults.
The optional ngspice deck replays pin voltage and conductance as PWL
sources and adds XSPICE threshold monitors. This independently checks the
analog response to the recorded switching sequence. The native loop owns
the feedback decisions. The library launches no external process.

## Compare physics and audit reports across revisions (item 729)

`PhysicsRevisionDiffEngine::compare` in `include/kr/physics_revision_diff.hpp` and
`src/physics_revision_diff.cpp` takes two JSON strings, the SHA-256 of the displayed
board and an optional pickup resolution floor in mV (default zero). The caller
computes the hashes from board bytes. The engine validates their format and
compares all 64 hex digits. It keeps the baseline and candidate results intact
when the display changes. A different displayed hash, failed candidate extraction
or failed candidate physics row sets `displayed_board_needs_extraction`.

Each input is a versioned snapshot. Use the same reviewed net, conductor, load
and finding identifiers on both sides. For example, a producer can supply

```json
{
  "schema_version": 1,
  "board_sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
  "settings": {
    "frequency_MHz": 100, "edge_time_ns": 1, "delay_ns": 0.2,
    "stimulus_V": 3.3, "ambient_C": 25, "model": "field", "extraction_scope": "board"
  },
  "pairs": [
    {"aggressor_net": "TX", "victim_net": "RX", "ref_conductor": "GND",
     "C_fF": 70, "L_nH": 2, "pickup_mV": 19.02}
  ],
  "load_cases": [
    {"name": "stress", "net": "VDD", "T_peak_C": 90, "joule_W": 2.5, "ir_mV": 150}
  ],
  "findings": [
    {"id": "clearance", "part": "U1", "net": "VDD", "severity": "warning"}
  ]
}
```

A row's `settings` override individual report settings. Pairs require frequency
(Hz, kHz, MHz or GHz), edge or rise time and delay (ns or ps), stimulus (V, mV
or uV) and extraction scope. Load cases require ambient temperature and scope.
The engine compares every supplied setting, including the model. A difference
on either side yields `INCOMPARABLE_SETTINGS` with the differing keys and no
deltas or ratio. Use `ok: false` on a failed report or row. A missing section
leaves its items unassessed. An empty array explicitly reports no items.
Duplicate identities, unknown fields, ambiguous units and malformed data raise
`std::invalid_argument`.

Match pairs by directed endpoints and reference. Use fF or pF for C, nH or uH
for L, uV, mV or V for pickup and IR drop, and mW or W for Joule loss. Supply
nonnegative magnitudes. Load and audit keys include any supplied net and part.
Finding severity increases from `pass` through `info`, `warning`, `error` and
`critical`. Use `unassessed` or `incomparable` for checks without a comparable
verdict. A removed finding alone cannot establish a pass.

The returned `PhysicsRevisionDiff` exports `json()`, `text()` and offline `html()`.
Deltas subtract baseline from candidate. Any increase in a measured magnitude,
peak temperature or severity puts that item first with the other regressions.
Partial measurements retain common deltas but cannot earn an improvement.
The pickup ratio divides baseline by candidate. A zero or sub-floor candidate
gives a null ratio and `below_resolution_floor`. The HTML links each net and
part to its index of affected rows. See `tests/test_physics_revision_diff.cpp`.

## Compare two transient runs (item 635)

Use `simulate_transient_record` in `include/kr/spice_sim.hpp` to keep all samples
before plot reduction. For imported records, supply the requested probe names,
analysis interval and accepted row count from the experiment and solver.
`transient_equivalence_check` rejects missing rows, probes and nonfinite data.
It checks the circuit, models, port map, stimulus, initial state, start procedure
and units. List each permitted change to the engine, version, solver or step.

Set the RMS and peak limits in volts. The check visits each breakpoint of both
traces and integrates the squared linear difference over the full interval.
For each switching check, specify the probe, window, threshold, dwell time,
time tolerance and maximum sample gap. Equality means high. Each new state must
last at least the dwell time within the window. The check compares the ordered
edges across probes and the states at both ends of each window. A sample pair
that spans part of a window must meet its gap limit. Otherwise the verdict is
`inconclusive`. Only `pass` confirms equivalence under the specified limits.

## Component stress and derating (item 666)

Use `ComponentStressDeratingAnalyzer::analyze` in `include/kr/component_derating.hpp`
and `src/component_derating.cpp` with one `ComponentMission` per fitted reference.
Unfitted entries are skipped. Supply terminal voltage and current on a common
time grid in seconds. Each sample holds until the next timestamp. The final
sample counts for instantaneous peaks and contributes no energy. Set
`current_leaves_positive_terminal` for an outward current probe. Energy uses
the signed product with passive current convention. RMS and AC ripple RMS
use interval durations, with the time-weighted mean removed for ripple.

Set `loss_w` for devices that store or deliver energy. Otherwise the thermal
screen uses the magnitude of terminal power. A scalar thermal resistance
applies the steady rise at each sample, relative to ambient for JA or an
explicit case temperature for JC. Foster stages start at ambient and update
each rise by the fraction `1 - exp(-dt / tau)` of its remaining step. A Cauer
ladder of up to 32 stages uses the same recurrence after diagonalizing the
thermal conductance matrix scaled by the node heat capacities. The report
keeps the trajectory and earliest sampled temperature peak. The life check
uses the declared temperature range. The electrolytic model also checks the seal limit.

Choose commercial/industrial, automotive or high-reliability policy defaults
with `derating_policy`. The fractions and temperature margins are adjustable
engineering assumptions. The profile names imply no AEC-Q qualification or
ECSS compliance. All classes require a maximum temperature and one thermal
model. Supply the following additional data in `StressRatings`.

- Resistors use working voltage and power. Above the ambient knee, allowed
  power falls linearly to zero at the maximum temperature.
- MLCCs use peak terminal voltage including ripple and AC RMS current.
  Polarized capacitors use working voltage, surge current and rated life.
  A declared surge voltage also requires a maximum excursion duration.
  Reverse bias requires a separate reverse voltage rating.
- MOSFETs, BJTs and diodes use peak voltage, current, power and a pulse SOA
  envelope. Each contiguous nonzero power pulse uses its peak over its full
  width. Limits interpolate in log power and log time. Width margin is the
  permitted duration minus the measured duration where the inverse exists.
- ICs and regulators use input voltage and a separate clamp current probe
  and limit. Inductors use peak saturation and RMS current limits.

Optional rolling energy limits apply to the integral of absolute terminal
power. Each window visits both sample edges and edges shifted by the window
width. Checks retain the worst interval and first policy and absolute
crossings. Missing inputs and unsupported curve ranges give `UNASSESSED`.
Known violations remain visible. `format_component_stress_json` orders parts
by reference and findings by severity, reference and metric. Analytic pulse,
thermal and fail-closed cases are in `tests/test_component_derating.cpp`.

## Capacitor life and rail limits (item 799)

`src/component_derating.cpp` and `src/capacitor_eol_aging.cpp` use the same
seal limit for wet electrolytics. Set `StressRatings::seal_years` to the part
limit (typically 13 to 15 years). The default is 15 years. A higher limit
requires a manufacturer qualification record in `manufacturer_qualification`.
The model always stops at the specified limit.

The thermal model gives the peak rise above ambient or case temperature.
The separate `seal_life` function calculates the rise from RMS ripple current,
ESR and thermal resistance. Use only one rise. The model sets the minimum
base temperature to 40 °C. Life doubles for each 10 °C decrease from the
rated temperature. Self-heating halves life per 10 °C for Panasonic
(the default) or per 5 °C for Chemi-Con (`RippleHeating::HalvePer5C`).
The component JSON shows the rise, the clamp and the seal limit flags.
`outside_life_validity` warns when the base temperature is outside 60 to 95 °C.

`src/capacitor_aging_audit.cpp` checks a peak-current buck converter with
one wet electrolytic and one Class 2 MLCC. Set one board property named
`hyperroute.aging.NET` for each rail to check. Replace `NET` with the exact
net name. Use a JSON object as the property value. This example uses
`hyperroute.aging.+5V`, C1 (220 µF) and C2 (10 µF).

```json
{
  "can": "C1", "mlcc": "C2", "input_v": 12, "hz": 500000,
  "inductor_h": 1.013e-5, "series_ohm": 0.075, "load_a": 1, "rise_s": 1e-6,
  "gain_per_ohm_s": 1.13e6, "zero_s": 3.82242e-5, "pole_s": 1.53660329588e-5,
  "slope_a_per_s": 35000, "step_phase": 0.04,
  "can_esr_ohm": 0.117, "can_esl_h": 1e-8,
  "mlcc_esr_ohm": 0.00212, "mlcc_esl_h": 4e-10,
  "bias_fraction": 0.624, "percent_per_decade": 5, "test_v_rms": 1,
  "ripple_limit_v": 0.025, "droop_limit_v": 0.15
}
```

Run `hyperroute --pcb-in buck.kicad_pcb --pdn-target +5V=5:0.01:1 --aging-years 10 --audit-json audit.json`.
The target supplies the output voltage, allowed ripple fraction and step current.
A plan can supply the same target in `pdn_rails`. The example uses the
[Note 68](https://nearfieldnotes.com/notes/capacitor-aging/) test circuit.
The test assumes 10.13 µH effective inductance, controller gain, slope and
step phase. The solver test also checks the published 10 µH value.

- Set `step_phase` as a fraction of the switching period. Use a value from
  zero up to but excluding one. The controller stays fixed for all three runs.
- Omit the ESR and ESL fields to use the PDN branch values. Check their
  sources in the PDN report. Omit `bias_fraction` only if the part cache
  supplies the DC bias curve. The optional `temperature_fraction` defaults to 1.
- The nominal run uses the labels. Day 1 uses the MLCC value at 48 hours
  after reflow. Year N multiplies this value by
  `1 - (percent_per_decade / 100) * log10(N * 8760 / 48)`.
  Check the small-signal value if the AC test level is 1 Vrms or more.
  The end-of-life run uses 80% of the can capacitance and twice its ESR.
  These are stress limits. They do not predict the date of seal failure.
- Read the console or `pdn_impedance.rails[].notes` in the audit JSON.
  The ripple limit defaults to output voltage times ripple fraction.
  The pair margin subtracts the larger impedance at the switching frequency
  and its second harmonic from the target. The PDN margin subtracts the peak
  across all pin sweeps from the target. Each sweep keeps the board paths.
  The screen reports breaches separately. It does not change the board verdict.

`screen_pulse_holdup` in `include/kr/capacitor_aging_audit.hpp` compares
MLCC, polymer, electrolytic, supercapacitor and lithium-ion capacitor (LIC)
models over a list of pulse durations. Supply the effective capacitance,
ESR, ESL, current rating and voltage range for each part. The screen checks
the end of the rising edge and the end of the pulse. It selects the lowest
drop that meets the current rating and voltage floor for each duration.

## Fuse clearing and footprint limits (item 987)

Use `include/kr/fuse_copper_footprint_audit.hpp` for these two library checks.
`src/fuse_copper_footprint_audit.cpp` uses the item 730 preflight report.
Use `to_json` or `to_html` to show the results. The checks do not change the board.

Give `audit_fuse_path` one complete series path. Supply a total clearing curve
for the fuse. Supply a damage curve for each trace, via barrel and pad escape
neck at its actual cross section. Use a separate curve source for each limit
that has different test conditions. The caller must establish the path and
the limits. The check does not calculate the current split in parallel paths.

Each curve has increasing current and temperature edges. Each cell gives
the lower and upper I²t limits in A²s, including tolerance, for the full cell.
The check takes the lowest and highest limits from all cells that touch
the specified current and temperature ranges. It does not extrapolate.
The fuse clears first only if its upper limit is below every damage band.
Copper fails first if a damage band is below the fuse band and all other
bands give a definite result. Contact, overlap or missing coverage at any
feature withholds the path order. The first row names the first unresolved
feature or the feature with the lowest damage limit. Path order breaks ties.

Call `audit_package_pad` for each QFN, DFN, BGA or other pad and each escape
gap. Specify the exposed pad function from the part data. An empty board net
means a known open pad. An absent net means an unknown connection.
Only `not_exposed` omits this check. The electrical result stays separate
from the assembly results.

Supply the total paste aperture area on the pad and the permitted percentage
range. List each via in the pad. Specify the fabrication process.
The check also needs an explicit order for fill and cap to give credit
for VIPPO. The escape gap must contain the trace and two clearances.
Select the exact mask color in the fabricator profile.
The minimum dam width equals the smallest gap between mask openings
minus twice the registration tolerance per edge. Each assembly check
uses the full tolerance band. The report marks the first assembly check
that fails or lacks data. The tests in `tests/test_fuse_copper_footprint_audit.cpp`
use synthetic limits.
## Switching stress (item 564)

`sweep_switching_stress` in `include/kr/switching_stress.hpp` and
`src/switching_stress.cpp` runs one half-bridge pulse at constant load current.
Supply the item 563 inputs in port order. Use separate terminal pairs for the
supply loop, high gate and optional low gate. Put the supply or driver first
in each pair. The sweep connects the generated `.subckt` in that order.
Add package inductance only if both models exclude it.

Supply two local models as text. Use an N-channel `.model name VDMOS(...)`
with numeric `key=value` pairs separated by spaces. Give positive `VTO`,
`KP` and `CGS`. Include `BV` if the model has a breakdown knee. Use a linear
driver `.subckt` with command, output and source pins in that order. Use
voltage-controlled voltage sources, resistors and capacitors with positive
values. The command changes between 0 and 1 V in 1 ns. The adapter rebuilds
the cards and rejects directives and file references. It runs local ngspice
in batch mode because the flat `simulate_spice` parser cannot read VDMOS.

For each pair of gate resistors and optional low-side RC snubber, the sweep
combines the endpoints of three ranges. These are the resistance in series
with each added output capacitor, the total package inductance and the bus
voltage. Equal endpoints give one value. The report uses the larger drain
to source peak of the two switches. Two successive peaks above 101% of the
bus give the ringing period. One peak gives no frequency. `SpiceWaveform`
interpolates both gate transitions at `VTO`. The smaller time gap is the
dead-time margin. A zero or negative gap indicates possible shoot-through.
The loss estimate integrates positive channel power on both switches above
`VTO` and 1% of the bus voltage and multiplies the energy by the switching
frequency. It excludes driver, snubber and body diode losses.

A peak at or above 99% of the model's `BV` flags possible avalanche. A clamp
or a band across the rating requires a bench measurement (`unresolved`).
Without a clamp, all corners above the rating give `fail`. All peaks
must be below the rating and all gate gaps positive for `pass`. Other cases
are `unresolved`. Invalid input or an incomplete transient stops the sweep.
The JSON and offline HTML show each corner and each setting's range. The
Pareto front compares the highest peak and highest loss per unclamped setting.
Set `KR_TEST_NGSPICE=1` for the live cases in `tests/test_switching_stress.cpp`.

## EM validation fixtures (item 568)

Run `python tools/em3d_validation.py` offline. Use `--format json` (the default),
`--format text` or `--format html`. Each report keeps the simulation range and the
laboratory uncertainty separate. A null value means that the source gives no estimate.
Exit code 1 indicates a failed numerical check. Code 2 indicates invalid input or
a failed program. A skipped check has no verdict.

Version 1 pins the manifest and each input by SHA-256.
The [fixture notes](../tests/fixtures/em3d_validation/README.md) give the sources,
licences and assumptions. `tests/python/test_em3d_validation.py` checks the three tiers.

1. Check a 50 ohm microstrip and a passive series RLC two-port against analytical values.
2. Compare the published Antmicro short-stub simulation with the measured S11 magnitude.
   The report gives the residuals without a pass limit. It lists the local field tools
   separately. This comparison uses the saved data even where no solver is installed.
3. Supply the HyperRoute executable with `--router` or `KR_ROUTER` to export and check
   the moteus-c1 r1.2 phase A copper. If ngspice is available, run the reconstructed
   half bridge at two time steps. The assumed loop inductance comes from Note 91.
   The damping check makes no claim about the measured voltage on a board.

## Offline Palace adapter (item 560)

`tools/em3d_palace.py` reads the version 1 cutout. The cutout does not specify a solver or a frequency range.
The adapter accepts these parameters separately. For example, use a new output directory for each run.

```sh
python tools/em3d_palace.py cutout.json run --em-solver palace --mode Driven --start-hz 1000000 --stop-hz 1000000000 --points 11
```

The adapter writes `model.geo` and `palace.json` for two meshes. The fine mesh has half the maximum edge size.
Each additional source has a separate Palace file.

The adapter starts local Gmsh (GPL-2.0-or-later) and Palace (Apache-2.0) as separate processes.
It uses one thread and one MPI rank. It does not download or link either tool.
The exit codes are 0 for `pass`, 1 for `unresolved` and 2 for `unavailable` if a tool is absent.

The geometry uses millimeters. Depth increases from the top copper layer.
Gmsh divides the air box at the dielectric, copper, drill and port surfaces.
The adapter checks the tetrahedra, removes perfect conductor volumes and assigns material and surface numbers in `mesh.msh`.

It uses zone fills with holes, straight tracks, pads and plated barrels. Circles use 32 chords.
Each port needs two surface pads with a common axis. The adapter rejects arcs, oblique ports and incomplete port contacts.

`Driven` uses a linear sweep and one real reference impedance for all ports.
The adapter reads a complete Touchstone file or one `port-S.csv` file per source.
It writes a Touchstone file in hertz with real and imaginary parts.

The RLGC summary gives the series terms of Zii and the parallel terms of Yii at each port.
These terms have no length normalization. An optional `rlgc.csv` or `rlgc.json` export supplies rows in frequency and port order.
The fields are `hz`, `port`, `R_ohm`, `L_H`, `G_S` and `C_F`.

`Electrostatic` needs one distinct signal net per terminal. All other conductors have ground potential.
`Magnetostatic` uses surface currents. The adapter reads `terminal-C.csv` in farads or `terminal-M.csv` in henries.

It checks symmetry and positive definiteness. It derives S at the first frequency from the lossless static equivalent with zero series resistance.
The static runs do not give a measured DC resistance.

`manifest.json` uses `kr.em3d.palace` version 1. It gives tool versions, port locations and a version 1 `kr.em3d.verify` report.
The Python checks follow item 559. The target is the magnitude of S from the first to the last port at the last frequency.
The static targets are C11 and L11.

Each mesh record gives element counts and relative paths to field files for the viewer.
The adapter lists PNG and VTK exports. For scalar slices, it reads `*.field.json` with `field`, `units`, `axes_mm` and flat `values`.
Each of the two or three axes gives the coordinates from low to high.

`tests/python/test_em3d_palace.py` checks the file interface with synthetic meshes and responses.
The live test needs both executables. Only that test can confirm the two line examples with Palace.

## Offline 3D cavity modes (item 928)

Use a new output directory for each solve. The shared Palace command sends
`--mode Eigenmode` to `tools/em3d_palace_eigenmode.py`. Gmsh and Palace run as
separate local processes. The core library links to neither program.

```sh
python tools/em3d_palace.py --mode Eigenmode --shape box --dk 1 --f-min-hz 2e9 --count 4 --slice-grid 4 --band radio 3e9 3.2e9 2 --output air
python tools/em3d_palace.py --mode Eigenmode --shape box --dk 4 --f-min-hz 2e9 --count 4 --slice-grid 4 --output loaded
python tools/em3d_palace.py --mode Eigenmode --shape shield --dk 4 --f-min-hz 6.5e9 --count 1 --solver-tol 1e-7 --slice-grid 4 --output shield
python tools/em3d_palace.py --mode Eigenmode --shape siw --dk 4 --f-min-hz 6.2e9 --count 1 --slice-grid 4 --output siw
```

The box measures 30 by 19 by 40 mm. The L-shaped shield has a partition
with a feed notch. The SIW has two rows of plated holes. The built-in
models use a wall conductivity of 58 MS/m. Use `--fixed-wall` only for a
narrow band. This option fixes the surface resistance at the target frequency.

For other closed cavities, use `--model model.json` with a trusted pair of
self-contained Gmsh files. Both files must describe the same cavity in mm.
Use the same volume and surface tags on both meshes. Increase the element
count on the fine mesh. Paths are relative to the JSON file.

```json
{
  "coarse_geo": "coarse.geo",
  "fine_geo": "fine.geo",
  "materials": [{"Attributes": [1], "Permittivity": 4, "LossTan": 0.0002}],
  "walls": {"2": 58000000},
  "probes_mm": [[8, 7, 0.8], [14, 7, 0.8]]
}
```

Use a nonmagnetic dielectric for each volume. Specify each wall by its
surface tag and conductivity in S/m. Put probes inside the mesh.
The optional `interfaces` array accepts Palace dielectric interface records
with `Index`, `Attributes`, `Thickness`, `Permittivity` and `LossTan`.

The adapter writes `eigenmode.json` with schema `kr.em3d.eigenmode`, version 1.
The positive lower limit `--f-min-hz` (alias `--target-hz`) sets the Palace
search target. Discard DC poles within 1 Hz of zero. Sort the remaining
poles above the limit by frequency and then by mode index. If rejected poles
leave too few modes, request extra poles once. Keep both solver outputs.
The real and imaginary parts of each pole are `frequency_hz` and `gamma_hz`.
For the positive time exponent, a decaying mode has positive gamma.
The unloaded Q is `frequency_hz / (2 * gamma_hz)`.

* Read the electric energy fractions from `domain-E.csv`. Multiply each by
  its loss tangent and the unloaded Q to get its share of the loss.
* In Palace 0.20, `surface-F.csv` gives the power through each wall group.
  Divide the remaining loss between groups in proportion to this power.
  Palace writes dielectric interface estimates to `surface-Q.csv`.
  Keep them separate from the losses in the eigenproblem.
  For a conductor table with partial Q values, use the ratio of unloaded Q
  to partial Q. Count each surface once. If the solver supplies no wall
  data, a closed cavity with only these two loss mechanisms can give an
  aggregate wall fraction. Check `conductor_source` for the method.
* Each sample gives a position in mm and three complex components for each
  of E and H. Each pair gives the real part first. Divide each field by its
  peak vector magnitude. Apply the same phase to both fields to make the
  largest E component real and positive. For a built-in shape, `--slice-grid N`
  samples two XY planes at one quarter and three quarters of the height.
  X changes first. The shield grid covers the feed compartment. The SIW
  grid lies between the via rows. The files in `fine/out-fields` give the
  normalized magnitudes. Without a grid, the built-in models use two probes.
* Repeat `--band NAME LOW_HZ HIGH_HZ HARMONICS` to check each closed band
  from the fundamental through the specified harmonic. The C++ function
  `kr::eigenmode::shield_bands` reads the same limits from a `ShieldCan`
  (item 713). A collision alert is independent of numerical convergence.

Match the selected mode indices on both meshes. The absolute changes in
frequency and Q divided by their fine values must be at most `--f-tol`
(0.002) and `--q-tol` (0.02). The backward error limit is 1e-6.
Missing modes, failed refinement and solver errors give `unresolved` (exit 1).
A missing executable gives `unavailable` (exit 2). Only a complete converged
solve gives `pass` (exit 0).

Set `KR_PALACE_LIVE=1` to run the cavity tests in
`tests/python/test_em3d_palace_eigenmode.py` and the shield and SIW tests in
`tests/python/test_em3d_palace_parallel.py`. Compare TE101, TE102 and TM110
with the rectangular solution. TE011 is the second pole in this box.

## Wave ports and reference planes (item 929)

Use `kr::waveport::clip` in `include/kr/em3d_waveport.hpp` to put a port on an
external face. Coordinates are in nm. Set both spans to zero for the largest
centred aperture. The width and height axes follow the normal axis in cyclic
order. The opening must be at least five trace widths wide and five substrate
heights high. The function rejects a smaller opening or a cut through the interior.
Add each `Face::patch` to the layered assembly before you call `assemble`.
Save `Mesh::msh()` as `mesh.msh`. Use separate boundary attributes for the
port, signal and ground. Both conductors must have an edge on the port.

For the Palace job, set `faces` to an array of the objects from `Face::palace_json`.
Set `hz` to an increasing array of positive frequencies. Supply the Palace
`Domains` and `Boundaries` objects for the materials and walls. The default
voltage path goes from the centre of the trace down one substrate height.
Set `voltage_path_nm` to the actual integration path for a different geometry.
For a guide, keep the path away from field nodes of all requested modes.
The power and voltage definition of impedance depends on this path.

```sh
python3 tools/em3d_palace_waveport.py job.json mesh.msh new-run > report.json
```

The adapter checks the area and the tetrahedron count at each port triangle.
It writes a BoundaryMode job for each face and frequency. Palace extracts
the 2D mesh from the marked triangles. Each driven job excites one mode.
Palace permits one active termination per face. Each face uses the driven
mode if available. Otherwise it uses the first mode. The other modes measure
the field projections. Check the sensitivity to that termination before
you use the results for a strongly coupled guide. Use a new directory for
each run. If Palace is absent, the adapter writes the jobs and reports
`unavailable`. A failed solve or a failed check gives `unresolved` without samples.

Use `read_palace` to read a successful Driven Modal report. The matrix order
is receive then drive. Each frequency has a complex impedance and a propagation
constant per channel. With the Palace phase convention, gamma equals j times
the complex wave number. Palace has applied the port offsets in mesh units
(mm). Do not remove the same length twice. To move the plane in C++ instead,
set those offsets to zero. For each frequency, pass the line length in metres,
gamma in inverse metres and the line impedance to `deembed`. The function
removes the line, then the series impedance, then the shunt admittance.
It checks the full matrix for passivity.

For `convert`, supply the modal to terminal voltage map and both sets of
references. The current map is the inverse adjoint. Use `write` with the
new basis and the matching channel list. Each modal channel has a positive
face and mode number. Each terminal has a positive terminal number and
mode zero. Version 2 of `kr.em3d.scattering` keeps the complex Kurokawa
references and the original matrix at each frequency. The Touchstone file
uses the requested common real reference. Both files identify the basis.

## Bent rigid-flex cutouts (item 937)

Use the overload of `export_em3d_cutout` in `include/kr/em3d_contract.hpp`.
Set the fields of `Em3dBentFlex` in `include/kr/em3d_bent_flex.hpp`.
Copy the parallel bends from `RigidFlexFoldEngine::bends()` in strip order.
Keep the fold coordinates in mm. Use nm for the strip origin and dimensions.
The hinge axis points across the strip width. The axis cross +Z points to the exit.
Measure the ply height from the bottom of the stack.

`src/em3d_bent_flex.cpp` writes `kr.em3d.cutout` version 3.
It uses the cylinder map in `src/em3d_flex_curved.cpp`.
Each bend starts at `bend_line`. The angle includes the fold fraction.
The neutral height ratio is 0.5 plus the neutral offset divided by the thickness.
The neutral arc length is the radius times the absolute angle in radians.
A positive angle turns the strip towards negative Z.
The package keeps the cylinders, flat coordinates, mapped 27-node cells and exit frame.
The flat board adapter accepts version 1 only.

Use rectangular boxes for trace sections, dielectric plies and hatch openings.
Use net 1 for the signal and net 2 for the return.
Use net 0 and a material number above 1 for each dielectric.
Air has material number 1. It fills openings and the space below the strip.
Keep the air inside the bend radius. The exporter checks the full envelope for contact.
It rejects overlapping solids, shorts and bends without certified clearance.
It reports severe compression if the inner board radius is less than 0.2 times the stack thickness.
The default threshold keeps all openings.
Set `remove_voids_up_to_nm` to remove only openings that fit the limit in all three dimensions.
Each removal record gives the location, maximum extent and limit in nm.

### Offline solve

Put the Gmsh and Palace executables on the search path.
Use `tools/em3d_bent_flex.py` for a flat strip or one bend of up to 180 degrees.
Keep a straight launch at each end. Centre the signal on the bottom face.
Put the reference plane above the signal. Use the aperture limits of item 929.
The side walls and outer air boundary are perfect electric conductors (PEC).
The solver uses one mode per face and one frequency per run.
The solver uses the voltage path from the signal to the reference plane.

```sh
python3 tools/em3d_bent_flex.py strip.json new-run --hz 5e9
```

The adapter checks the cylinder coordinates and the exit plane.
It splits each cell into six tetrahedra. It replaces copper volumes with PEC faces.
Gmsh creates shared quadratic edges. The adapter puts their middle nodes on the mapped geometry.
The resulting polynomial elements approximate the exact arcs between nodes.
The adapter rejects a nonpositive Bernstein bound on the Jacobian determinant.
It uses the wave port jobs from `tools/em3d_palace_waveport.py`.
Palace keeps the curvature and uses order 2.
The report gives the complex port impedances, S matrix and input impedance with port 2 terminated.
The input estimate uses Z1 times (1 + S11) divided by (1 - S11).
Use a mesh refinement study before you use a small impedance change for a design decision.

For a positive 180 degree fold, use `--window-nm 400000 1500000` to open the shield between the arms.
The two distances start at each port. Both straight arms must have matching cell divisions in this interval.
The window adds a common air volume across the full width.
Break the signal on the arc to measure coupling.
Omit the window for the shielded control.
Through transmission on a continuous trace includes the direct path.

`tests/test_em3d_bent_flex.cpp` checks the contract and repeatability.
`tests/fixtures/em3d_bent_flex.cpp` exports the microstrip and grounded coplanar waveguide coupons.
`tests/python/test_em3d_bent_flex.py` builds that fixture with a C++20 compiler.
Set `KR_PALACE_LIVE=1` to run the flat, bent and split-trace tests.

The 5 GHz test used Gmsh 4.14.0-git, Palace 0.20.0 and MFEM 4.10.0.
The strip was 5 mm long. The bend radius was 0.55 mm.
The substrate was 0.1 mm thick. Its relative permittivity was 3.5.
The loss tangent was 0.02. The 180 degree cases used the air window.

| Line | Flat input (ohm) | 90 degree input (ohm) | 180 degree input (ohm) |
| --- | ---: | ---: | ---: |
| Microstrip | 39.919 + j1.146 | 39.685 + j0.864 | 39.516 + j0.778 |
| Grounded coplanar waveguide | 42.433 + j0.952 | 42.277 + j0.634 | 42.122 + j0.464 |

The split microstrip gave -59.65 dB for S21 with the window and -121.59 dB with the shield.
The split coplanar line gave -63.79 dB and -123.25 dB.
These values apply only to this mesh and shield geometry.

## Offline external wire antennas (item 717)

`include/kr/wire_antenna_mom.hpp` and `src/wire_antenna_mom.cpp` define
`WireAntennaModel`, `generate_nec2_deck` and `parse_nec2_output`. The
`kr_wire_antenna` executable exposes the same translator to
`tools/wire_antenna_nec2.py`. Only the Python adapter starts a local
`nec2c` process. No solver code is linked into the router.

Build the helper and save this single-frequency manifest as `wire.json`.

```json
{
  "schema": "kr.em3d.wire_antenna", "schema_version": 1,
  "topology": "dipole", "ground": "free_space",
  "frequency_hz": 299792458, "radius_m": 0.00001, "segments": 21
}
```

```sh
cmake --build build --target kr_wire_antenna
python3 tools/wire_antenna_nec2.py wire.json run --helper build/kr_wire_antenna --em-solver wire-mom
```

Use a new or empty run folder. Give `--nec2c` the executable path if it is
outside `PATH`. Each process has a `--timeout` of 120 seconds by default.
`--prepare` writes both decks without running the solver. The verdicts
`prepared` and `pass` return zero. `unavailable` and `fail` return two.

All dimensions are metres. The feed is a 1 V peak delta gap on one segment,
with optional series resistance `load_ohm`. The reference is `reference_ohm`
(default 50). Use one of four geometries.

- `dipole` is vertical and centre fed. The default `length_m` is half a wavelength.
- `whip` starts at the feed and rises a quarter wavelength by default.
  A `perfect` ground requires contact at zero height. In `free_space` and over
  `sommerfeld_norton` soil four equal-length horizontal radials share the feed.
- `helix` joins straight chords around the z axis. Set `turns`, `coil_radius_m`
  and `pitch_m` for a centre-fed coil. Use at least eight segments per turn.
- `yagi` has parallel y elements. Set `length_m` for the driven element,
  `reflector_m` for the reflector behind it, `directors` and `director_m`
  for equal directors on the positive x side, and `spacing_m` for the boom pitch.

Set `height_m` to the lowest centreline above ground, zero in free space.
Elevated wires must clear their radius and the solver's junction tolerance.
Soil uses `ground_er` and `conductivity_s_m`. A PCB trace, stackup or substrate
with `substrate_er` other than one needs a full-wave dielectric model.
The adapter refuses those inputs. It cannot represent a finite dielectric host.

The coarse `segments` count applies per straight element or to the whole helix.
Centre feeds require an odd count. The fine deck doubles the count and adds
one for a centre feed. Each deck has a limit of 2048 segments. Segment length
must be 0.001 to 0.1 wavelength. Aim for at most 0.05, required at bends and
radial junctions. Use at least eight wire radii per segment, or two on straight
wires with `extended_kernel` enabled. Circumference cannot exceed 0.05 wavelength.

`run.json` records the input and solver hashes, limits, impedance, complex
reflection, S11 in dB (null at a perfect match), VSWR, efficiency in percent,
segment currents in amperes and total power gain in dBi. Complex pairs are
real then imaginary. The fields are the radius-scaled theta and phi peak
phasors in volts with the outgoing propagation factor removed. Theta runs
from +z in 10 degree steps to 180 degrees in free space or 90 over ground.
`phi_count` azimuths run from +x towards +y, 36 by default or one for a cut.
The accepted-power gain excludes mismatch. The efficiency is the solver's
power budget for the modelled losses.

Both grids must be passive and agree within 5% in complex input impedance,
feed current and complex field (maximum vector error divided by the fine
peak). Other limits are 0.02 absolute complex reflection, 0.5 dB peak gain
and two efficiency percentage points. Only a pass writes the fine result to
`antenna.s1p`. The decks and raw responses stay in `coarse` and `fine`.

`tests/test_wire_antenna_mom.cpp` checks the cards, guards and response tables.
`tests/python/test_wire_antenna_nec2.py` uses the helper from CTest or
`KR_WIRE_ANTENNA`. With `nec2c` on `PATH` it also checks the ideal dipole
and whip, real soil, a loaded wire, an array and two helix refinements.
With `pymininec` as well it compares the helix impedance, feed current and
76 gain directions against a second method.

## Local openEMS runs (item 561)

Run `python tools/em3d_openems.py cutout.json run --em-solver openems --tdr` with a new or
empty output folder. Use `--prepare` to write the models and scripts without a solver.
Put the openEMS 0.37 executable on `PATH`. Use `--python` to select an interpreter
with NumPy, CSXCAD and the openEMS bindings. The Python child writes the XML input
and reads the port probes. The adapter runs the GPL-3.0 executable in a separate
process. It does not download files. The router and the plugin do not start a solve.

The adapter keeps the cutout bytes, in nanometers with Y and depth increasing down.
It clips tracks, pads and zone fills to the box. It uses eight chords per quadrant for
round edges, perfect conductors, and dielectric conductivity at half the requested
bandwidth. It models circular holes and plated barrels. It refuses track arcs, slots,
offset pads and holes or vias that cross the box. Each 50 ohm lumped port needs two
solid, axis-aligned pads with centers on one Cartesian axis.

The coarse and fine folders each contain `model.json` and `solve.py`. The fine grid
halves the maximum pitch (800000 nm to 400000 nm by default). Grid lines follow
material interfaces and copper edges. Extra lines resolve the field inside and
outside each launch pad. The outer four cells on each face form a perfectly matched
layer (PML) in the air gap. Adjacent cell widths differ by at most a factor of two,
within rounding error. Both grids must fit `--max-cells` and `--max-mib` before
the first solve. The estimate uses 256 bytes per field site, including boundary
sites. It does not limit resident memory. The adapter checks the grid dimensions
against the solver log. It records the solver time step as `dt_s`. The vacuum
Courant estimate at 95 percent is for planning only.

Each drive uses a Gaussian pulse with a cutoff at 2.5 times the requested bandwidth.
The shorter pulse ends before the reference measurement on the test lines.
Each `drive-N` folder holds two XML files, logs and separate probe files.
The solver saves the excitation in `et` and `ht`. The adapter uses
`--exact-endcriteria` to check total field energy at fixed intervals.
It runs the same drive to two stopping points. It asks for 40 percent of peak
energy first and 0.06 times the end-energy limit second. Both measurements must
follow the pulse. The ratio of the two measured energies must meet `--end-energy`,
with 0.01 dB allowed for rounding in the conservative direction. Only the final
run supplies the column of S. This avoids dependence on progress messages that
the solver prints at intervals of four seconds.

The adapter applies the item 559 checks in Python. It tests passivity and
reciprocity at each frequency and checks the first positive frequency for negative
driving-point resistance. The refinement metric is the peak magnitude of input
impedance at the first port with matched loads. The version 1 `kr.em3d.openems`
report in `run.json` gives the limits and verdict. A missing executable or missing
bindings give `unavailable`. A failed check, missing energy data or a solver error
gives `unresolved`. Use results only if the verdict is `pass`.

Each mesh gives Touchstone 1.0 `ports.sNp` in Hz and real and imaginary pairs.
Version 1 `rl.json` gives the real and imaginary parts of the Z matrix, equivalent
L as Im(Z)/(2πf), and return loss in dB (null for zero reflection).
With `--tdr`, version 1 `tdr.json` gives time in seconds and impedance in ohms per port.
It integrates the inverse Fourier transform of the reflection coefficient and uses
the real part of the first bin at DC. The result has the requested bandwidth.
`tests/python/test_em3d_openems.py` checks a line and a pad discontinuity with test
bindings and runs the same fixtures with local bindings when available.

## Quasi-static conductor extraction (item 562)

`tools/em3d_pypeec.py` reads a version 1 cutout and a separate analysis file.
Only a local child process imports PyPEEC (MPL-2.0). The adapter makes no network requests.
Run `python tools/em3d_pypeec.py --em-solver pypeec cutout.json analysis.json`.
Use `--python` to select the solver interpreter. Use `--work-dir` with a dedicated directory
to keep the geometry, terminal pairs, tolerance, per-drive problem and response JSON files.
The adapter replaces these files on each run. The router and viewer do not start this tool.

This example requests two frequencies for a compact copper loop.

```json
{
  "frequencies_hz": [1000000, 100000000],
  "path_length_nm": 40000000, "xy_nm": 500000, "z_nm": 35000,
  "rho_ohm_m": 1.724e-8,
  "radiation": false, "capacitive": false, "displacement_dominates": false
}
```

Supply an upper bound on the longest current path, including its return.
The tool also checks the cutout diagonal and the total track and arc length on each net.
It uses the highest frequency and the largest stackup dielectric constant to calculate
`lambda / 20`. If any length exceeds this limit, the result is `escalate` to Palace or openEMS.
The same rule applies unless all three declarations are explicitly false. The caller must
assess dielectric displacement, capacitance and radiation before use. PyPEEC cannot determine
these limits from a conductor solve.

The shape mesh uses the cutout box, included fills, tracks, arcs, surface pads and vias.
Convert nanometers to millimeters first, then to meters as in the item 307 generator.
A difference in the last digit at a voxel center can change an entire row of copper.
PyPEEC uses a free-space Green function. The mesh needs no air padding.
The adapter rounds each ply to the nearest positive cell count and reports any rounding.
It rejects a ply that rounds to zero, drilled or offset pads and ambiguous terminals.
Use an XY pitch no larger than the plating thickness to resolve a barrel. At or above the
drill diameter the coarse model uses one solid cell and reports a warning. Intermediate
pitches fail. Optional `bridges` are copper polygons with a `layer` and `points` in cutout
nanometers. Supply them only for explicit component closures such as the U1 link in item 307.

Each drive grounds its own return. Other terminals have high impedance.
The `kr.em3d.pypeec` JSON report retains the cutout ports in order. Each frequency gives
`R_ohm`, `L_H` and signed `K` matrices indexed by receive port, then drive port.
The adapter divides each terminal voltage difference by the drive current to get Z.
It uses the real part for R, the imaginary part divided by angular frequency for L,
and `Lij / sqrt(Lii * Ljj)` for K.
Each drive overlay gives current density magnitude in A/m² for a 1 A drive, frequency,
linear scale and sorted pairs of voxel index and value. X varies fastest, Y increases down
and Z increases toward the top copper. The first cell center and pitch use meters.

An `extracted` report contains a single mesh result. It makes no item 559 convergence claim.
An absent interpreter or PyPEEC module gives `unavailable`. Invalid data and solver failures
give `unresolved`. Only `extracted` returns exit code zero.
`tests/python/test_em3d_pypeec.py` compares all six full-loop meshes with the item 307
generator and replays stored 100 MHz responses in a subprocess. For live checks, install
`pypeec==5.8.0` in a separate Python environment and set `KR_PYPEEC_PYTHON` to its
interpreter. Run `python tests/python/test_em3d_pypeec.py`. The six live solves must
match the stored inductances within 2%. A second test repeats a synthetic two-capacitor
loop at 1 MHz and 100 MHz and checks the matrices and current maps.

## Single-sided boards (item 503)

`tools/single_side.py` exports one copper layer with `kicad_noswig.py`.
It checks the board and footprint records before export and after session import.
Only pads and tracks can put copper on the selected layer. The CPU router and its defaults stay the same.
Each candidate starts from the original board and sheet. The tool splits one pin from each selected net.
It adds a two-pin symbol with `--sch-edit` and uses the symbol UUID for the board path.

KiCad checks schematic parity and exports the fitted parts list.
The tool joins the copper groups from `pad_components` only through those parts.
It counts the groups of each original net again with each jumper absent.

DRC permits a field, target or dimension on a copper layer. These items can add copper that the DSN omits.
The tool checks each unused layer in a fresh KiCad Gerber export of the selected board.
It accepts only the commands of an empty KiCad 10.0.9 plot.
The [user guide](USER_GUIDE.md#route-one-copper-side) gives the input limits and search order.

## Mechanical reliability fixtures (item 671)

`BoardMechReliabilityScreener::screen` takes a rectangular board and one mission.
All results carry `screening_model_only: true`. Missing supports or incomplete active
materials leave the fixture `UNASSESSED`. An incomplete package stays in the results
and prevents an overall pass. Inspect individual verdicts even when the aggregate
is unassessed. The [tests](../tests/test_board_reliability_mech.cpp) use synthetic
fixtures. Product predictions require measured coupon calibration, physical
IPC-9701B cycling and shake-table correlation.

- The free **bare board** uses plane stress and perfect bonding. Layers run from
  bottom to top. Each ply mixes rotated stiffness and thermal stress by copper
  area at common strain. Integrating through the thickness gives A, B and D in
  N/m, N and N m. The temperature is uniform at reflow or linear between each
  pair of measured or converged interface samples. The free solution gives
  mid-plane strain, curvature and the two faces' effective CTEs. IPC-TM-650
  2.4.22 geometry uses the larger edge sag divided by its span and fourth-corner
  lift divided by twice the diagonal. Both use the IPC-6012 screening limits of
  0.75% for SMT and 1.5% for through-hole only. The optional clearance check
  adds the supplied uncertainty to a bound on displacement from the centre
  tangent plane. This excludes assembly restraint and residual process stress.
- Modal estimates spread board and package mass uniformly. They use the relaxed
  bending matrix `D - B A⁻¹ B`, sine modes for four supported edges and a
  Rayleigh-Ritz estimate for corner clamps. Grid posts define identical independent
  corner-supported bays. The strip fixture uses the simply supported beam solution.
  These shapes neglect mode mixing from off-axis stiffness. A one-sided PSD at
  resonance or flat-band RMS drives the first mode through Miles' equation.
  Steinberg limits use inches, the shorter plate span, the longer package dimension
  and the local mode amplitude. At a node the deflection limit is unbounded even
  when bending strain is nonzero. Package factors are fixture assumptions.
- The thermal cycle uses the worst principal CTE mismatch at the mounting face,
  the outer joint radius and solder height. The Engelmaier dwell correction takes
  minutes and mean temperature in °C. Assumed Coffin-Manson ductility ranges
  are 0.48 for SAC305 and 0.65 for SnPb. The default Weibull shape is 3.
  The mission threshold applies to the 1% quantile. With zero mismatch the
  model gives zero strain and leaves both finite cycle counts absent.
- `mesh` supplies a local quadrilateral grid with support flags, layer data and
  point masses on grid lines. The analytical screens are independent of mesh
  spacing. Any downstream structural solve needs its own convergence check.

## Enclosure thermal exchange (item 670)

Construct `EcxmlThermalHandoff` with the exact board bytes (`KiCadPcb::raw_text`).
The caller supplies the rectangular PCB, ordered ply thicknesses and copper fill,
package positions and dissipations, material data and fluid boundaries. All lengths
are metres in the enclosure frame. The origin is the outside lower corner.
The board lies in XY and packages sit on its +Z face. The orientation flag changes
the direction of gravity relative to the board. Every package needs a unique
reference and a zone. Identifiers use up to 64 ASCII letters, digits or `_.+-`.

The bounded JEP181 ECXML profile writes `neutralXML` with a solution domain,
orthotropic PCB, uniform underside loss, two-resistor packages, TIM solids, heatsink parts, enclosure,
two grilles and an optional fan curve. The PCB uses the thickness-weighted
arithmetic and harmonic means of the ply conductivities. Each ply mixes copper
and FR4 by area. The two-resistor paths define package heat transfer. The
package material's nominal conductivity is 1 W/(m K).
XML processing instructions named `kr-*` carry the SHA-256 digest, stackup,
fluid data, loss mapping, thermal limits and additional compact branches.
Readers that skip these instructions see only the base geometry and two-resistor
paths. Keep them for a lossless round trip. The parser accepts only this ordered
profile, including its UTF-8 declaration. It rejects DTDs, entities, unknown
fields and inconsistent derived geometry. Limits are 2 MiB, 12 levels, 24,000
elements and instructions, 128 plies, 128 fan points and 32 packages. This is
a profile roundtrip test, without certification against the full JEDEC schema.

`prescreen` reports `reduced_order_enclosure_prescreen`. The fan drives +X
flow against the duct and the two free-area losses. A blocked vent gives zero
flow. Each streamwise station mixes its air before passing the net convected
heat downstream. Devices at the same X share one air temperature. In still
air a single air node exchanges heat with the prescribed inner wall. Local
films combine vertical or horizontal buoyancy with flat-plate forced convection.
The top surface includes isothermal fins. Each package spreads heat into its
own board tile, its footprint plus an equal share of unused area. The tile
rejects heat through its underside. Both surfaces radiate to the wall.
The screen omits lateral coupling between tiles, recirculation and flow
shadowing. Wall conductivity goes to the external solver. The screen takes
wall temperature as a boundary condition.

`solve_imported` reports `imported_cfd_boundary_conditions`. Supply an unquoted
CSV with header `board_sha256,target,h_conv_top,h_conv_bot,T_fluid_ref` or a
JSON array of objects with those exact keys. Use the lowercase digest on
every row, a package reference or `zone:NAME`, two positive films in W/(m² K)
and a fluid temperature in °C. Each device must match exactly once. Imported
films and temperatures replace the air model. The reported internal air
temperature is the mean of the device fluid references. Only forced flow
predicts an outlet temperature. The two surface fluxes include radiation and
are positive outwards in W/m². A negative junction margin exceeds the limit.
Both modes rebuild the nonlinear heat balances at the reported temperatures.
They return only below 1e-9 W maximum nodal residual and 1e-6 W absolute
system imbalance, with a limit of 120 iterations.

`tests/test_ecxml_thermal_cfd.cpp` checks a heated duct, shutoff, the compact
network, digest binding and an analytic imported-film solution. An independent
one-dimensional laminar duct mesh refines from 128 to 1,024 cells. At full
and quarter outlet area the 1.5 W fixture peaks differ from the refined mesh
by less than 3 K. The comparison applies only to this fixture.

## Board thermal and mechanical exchange (item 901)

`include/kr/thermal_bci_rom_fmu_idf.hpp` defines the exchange types.
`src/thermal_dc.cpp` extracts a network from the 3D solver.
`src/thermal_bci_rom_fmu_idf.cpp` reduces the network and writes the exchange files.
All operations use local data.

### Thermal network

Call `extract_board` with a rectangular board and the solver options.
Supply the DC cell losses in watts on the same grid.
Use zero for each cell that has no electrical loss.
The model uses the solver links, copper fill and direct component loads.
It divides the dielectric heat capacity between adjacent sheets.
The default volume heat capacities are 3.45 MJ/(m³ K) for copper and
1.8 MJ/(m³ K) for laminate. The model excludes extra barrel mass.
The adapter rejects board masks, fixed temperatures, package junctions,
thermal contacts and variable surface models.

Call `Rom::reduce` once. It groups nodes with equal heat capacity, exposed
area, power and conductance to each other group. An asymmetric board can
retain all nodes. The dense matrix limit is 2,048 groups. A manual partition
can introduce error. Check each manual partition against the full solver.

Use `steady` or `step` with one film coefficient for both faces.
The internal matrix excludes the film term. The solver adds the product
of the coefficient and the exposed area to each diagonal entry.
Use `expand` and `copper_nodes` to compare copper temperatures.
Use a uniform initial temperature for automatic reduction.
Repeat extraction after a change to the geometry, materials or load pattern.

### Spatial maps

Pass the physical grid to `rasterize`. Each ply contains native cell samples
or axis-aligned rectangles. The limit is one million cells for the stack.
Coordinates start at the grid origin. X changes first. The first native
ply is the top copper layer. Z increases into the stack.
JSON, ECXML and ASCII VTK contain the same cell fields.
The ECXML solids carry the total power. The `kr-cell` processing instruction
keeps the separate loss and material values. A reader that ignores this
instruction sees only the total power and thermal material.

The in-plane conductivity and modulus use parallel mixtures.
The through-plane conductivity uses a series mixture.
The expansion coefficient uses stiffness weights.
These estimates do not predict board deformation.
Native samples retain each power value. Rectangle maps conserve Joule
and component watts separately on each layer in cell order.
The exporter rejects clipped rectangles and a power imbalance.

### Source FMUs

`package` writes a ZIP archive for FMI 2.0 or 3.0 co-simulation.
Compile the C99 source with a math library. The archive contains no binary.
The fixed-step backward Euler model accepts up to 64 states.
The film, ambient temperature, step size and output node are fixed at export.
The initial temperature equals the ambient temperature.
The enabled load scale is the channel count times the square of the current
in amperes. The disabled load is zero. The output unit is degrees Celsius.
The FMU rejects variable steps. It does not support events or state storage.

### IDF exchange

`read_idf` and `write_idf` use IDF 3.0 board and library files in millimetres.
The first board loop is the perimeter. All subsequent loops are cutouts.
Loops can contain lines and circular arcs. A circle uses a centre and a rim point.
The profile preserves drilled holes, placement keepouts with height limits,
single-loop component shapes, component heights and placements.
It does not check physical clearances or loop intersections.
Invalid supported geometry stops the exchange. Check `losses` on import and export.
It lists unsupported sections with their rows, properties, changed header data,
section attributes and ownership changes. Comments and white space have no effect.
The files use a fixed header and ECAD ownership for outlines and keepouts.
Keep the loss report with the files.

### Verification

`tests/test_thermal_board_exchange.cpp` compares all copper cells with the 3D
solver at each integer film coefficient from 5 to 100 W/(m² K).
It uses ambient temperatures of -10, 25 and 70 °C. The limit is 1.5% of
each cell temperature rise on this fixture. A second test uses an asymmetric
load and a specified partition. It compares 64 groups with 128 nodes.
`tests/test_phase_cw_final_rom_msri_reqif.cpp` also checks a manual partition.
On Linux, run `python3 tests/verify_thermal_fmu.py build/tests/kr_tests`
with FMPy and a C compiler installed. This check validates the XML schemas.
It compiles both source formats. It compares heating and cooling with an
analytical response and the full thermal network.

## Thermal and IR overlays (item 725)

The caller supplies the live board digest, copper fill state and ordered layer names separately from each solve.
Call `update_board` after an edit. A stale fill or changed digest clears the display. Failed solves, missing
layers and ambiguous case names at the same ambient temperature make the selection unavailable.
The solver adapter applies the board mask to every layer and takes the largest active net drop in each cell,
relative to that net's maximum voltage. Inactive cells stay empty. A rail without a budget is unassessed.

The raster has one pixel per cell. Board picks use millimetres from the grid's lower bounds, inclusive at
the start and exclusive at the end. A pixel pick uses the cell centre. The first maximum in board row order
anchors the reticle. A fixed range clips colours only. Temperature and voltage have separate ranges.
Revision comparisons subtract baseline from candidate for the same named case and ambient, using the
full thermal stack and matching rails by name. Missing power or unmatched rails prevent comparison.

## Thermal model and reference cases (item 150)

The one-step model in the item 150 reference cases assigns half of the dielectric to each adjacent sheet.
It uses one thermal resistance between the sheets. Each sheet spreads heat along its surface.
This approximation spreads heat too far near a small source on a thick dielectric.

The [verification record](../bench/sweeps/2026-12-19_item150-thermal/README.md) gives the inputs and the reference solutions.
Each difference is 100 × (simulated rise − reference rise) / reference rise.

| Case | Cell size (mm) | Top peak | Bottom peak | Mean over the top source |
|---|---:|---:|---:|---:|
| Plate | 1.0 | −2.789% | −1.304% | — |
| Plate | 0.5 | −1.719% | −1.189% | — |
| Plate | 0.25 | −1.677% | −1.194% | — |
| Disc | 0.25 | — | — | −14.576% |
| Disc | 0.125 | — | — | −14.605% |
| Disc | 0.10 | — | — | −14.601% |

On each grid, the plate means agree with the energy balance within 0.000001 K.
The disc error exceeds 5% even at 0.10 mm. Only these two cases determine the need for item 151.

The separate trace comparison with FieldCraft 0.9.1 gives a maximum difference of 0.91715 K (1.4444%).
All temperatures are simulations. Item 155 covers hardware validation. Do not use these results to certify a part for its rated limit.

## Dielectric sub-layers (item 151)

The thermal solver divides a ply above 400 µm into equal intervals. The default permits three internal FR-4 sheets per ply.
Each copper face gets half an interval of laminate. Each internal sheet gets one interval.
The vertical resistances include half the copper thickness at each end. Their sum equals the original resistance.
Via barrels connect the copper sheets directly. Set `max_dielectric_sublayers = 0` for the one-step model.

The DC grid and the temperature output use copper layers. The solver maps layer `l` to thermal sheet `copper_sheet[l]`.
The first and last thermal sheets carry the surface films. Package and sink nodes follow all board cells.
Multigrid uses the thermal sheet count. The initial temperature vector includes all matrix rows.

The [reference cases](../bench/sweeps/2026-12-20_item151-sublayers/README.md) give the errors for zero to three internal sheets.
The solver includes these errors and the active sheet counts in its assumptions report.

## Thermal validation in still air (item 155)

The loader reads `tests/fixtures/thermal_validation/PROVENANCE.json` and the board files.
Each case specifies its source, assumptions and fitted parameters.
The solver uses the package nodes from item 152 and natural convection and radiation from item 153.
The tests check convergence, the surface residual and the energy balance.

Only four boards with published measurements contribute to the validation score.
The score excludes the SEMI G42-88 calibration board and runs that fail or oscillate.
Six JEDEC boards have a separate comparison with the data sheets.

The thermal and placement reports include `assumptions.validation_comparison`.
This field gives the recorded differences for the reference boards.
The [regression test](../tests/test_thermal_validation.cpp) compares each signed error with the [recorded value](../bench/sweeps/2026-12-20_item155-thermal-validation/results.json).
A change of more than 0.25 K at any probe fails the test.
[Item 303](../bench/sweeps/2026-12-27_item303-so8-pqfp-diagnosis/README.md) compares the model against Eveloy (2003) and JEDEC JESD51-3, JESD51-7, and JESD51-8.
It runs one-input ablations and adds two default still-air refusals in `check_still_air_model_scope()` (`src/thermal_dc.cpp`).
The refusal codes are `still_air.non_exposed_leaded_package` and `still_air.vertical_stacked_heat_sources`.
The regression test tracks all 18 measured probes with `allow_out_of_scope_still_air = true`.
It also checks that the default solver refuses excluded boards and accepts exposed-pad controls.

## Package heat flow

Item 152 adds optional `package` data to `PartHeatSource` and `ThermalPartSpec`.
The placement loop reads the resistances and the maximum junction temperature from the part cache.
Resistances must be positive finite values in °C/W. The model does not determine the power input.

Without θJB or a usable pad on the package side, the solver keeps the original footprint heat flux.
With θJB, the solver applies the power to the junction. The total conductance to the pads is 1/θJB.
Each pad gets a share in proportion to its area. The solver divides that share equally between
the grid cells of the pad. It counts a through pad only on the package side.

If the footprint identifies exposed pads on the package side, only those pads carry the heat.
The reader accepts EP, EPAD, Exposed Pad or Thermal Pad as a pad number or pin function.
It ignores case, spaces, hyphens and underscores.
A nonempty `exposed_pins` list takes priority over the footprint.
Without a list, each physical pad keeps its own `CopperPad::exposed` flag.
Two pads with the same number can have different flags.

With θJC, the solver connects the junction to the case.
The case loses heat through the outer film on the package side.
The model uses the footprint box for the case area. It keeps the board film below the part.
Without θJC the case path is closed.

Before routing, the placer uses the local pad shape, copper layers and drill diameter.
It uses a circle if the pin has no shape.
After routing, `pad_poses` records the part position, angle and side for the copper in `ThermalPlacementCopperModel`.
The solver moves each pad from that pose to the new pose.
A change of side reverses the layer order and mirrors the pad across the local Y axis.

The full correction uses the junction rise once. It omits the θJA estimate.
The board temperature grid does not include the extra nodes.
The report identifies `footprint_flux` or `junction_pads`. Rises are relative to board ambient.

The ratio `margin_used` is the junction rise divided by the maximum junction temperature minus ambient.
It is null without a positive available margin. The report gives heat flow in watts
through the pads and the case. These values are simulation results. No measurement validates them.

## Space for pad escape vias (item 551)

Use `EscapeSiteDensity` for a trial on an unrouted board. Supply the source layer, target layer,
reach and track demand in grid cells for each pad. Supply the hard pin distances for decoupling
and termination. The trial rejects an initial distance above its limit. It checks both ends of
each affected pair before it moves a part. Use translations of surface parts only. The caller
must check the courtyards and keep holes and separate pad clearance shapes fixed.

Each cell centre gives one sample for a track of the default width on each layer. The static
checker tests the edge, holes, rule areas and fixed copper. A separate index holds pad copper.
Each move updates only the tiles within clearance of the old or new pad bounds. The three
penalties use the same samples.

- For tracks, add the positive differences between demand and free cells on each layer.
- For the pad allowance, add one cell to the source demand for each pad that needs a via
  before the comparison.
- For distinct sites, add one to the track penalty for each pad without a site. Match pads to
  sites in the same tile. Check reach, drill pairs, each layer of the span and the target plane
  windows. A via in a pad needs explicit permission. A pad on its plane needs no via.

The estimate can miss a site between samples or in another tile. It can count a site behind
a track barrier. Two different sites can be too close for both vias. The estimate does not
test simultaneous routes. `evaluate()` routes each placement once with the same options for
all three scores. It follows straight track segments from the pad to a via in reach that
connects to the target layer. This measure excludes arcs and stacks of separate vias.
The report identifies pads where the prediction and the route disagree.

Run `kr_tests "[dense-escape-trial]"` for the two placements of 20, 200 and 1,000 small parts.
The first placement keeps the sites under the parts. The second moves each part by 800 µm.
The table shows all three penalties, access, blocked and unrouted groups, connections,
violations, vias, length, maximum pin distance and prediction errors. Keep the term off
unless a dense trial gains access or a clean connection. Reject a gain if another pad loses
access, a net loses a connection, a limit fails, a violation occurs, or via count or length
increases.

## Covered sites and trial moves (item 510)

Use `--placer-fast-legalize` to enable this option. It is off by default.
The CPU placer keeps the same rings, contact positions and scan rows. For each
side and angle, it groups sites on a horizontal or vertical line. It searches
out from the target and skips open intervals where a courtyard collision is
certain. The exact checks decide the boundary points and all remaining sites.
The placer compares the scores in the original order because ties use a tolerance.

Each start uses a private board for trial poses and net costs. Grid queries include
the trial parts at their proposed poses. Rejection clears the list of trial parts.
Only accepted moves change the grid bins. The placer copies the final poses back
to the input board.

## Part rules in the placer (item 302)

The placer resolves each part reference or UUID before the first iteration.
After each position update, it applies the distance limit, the edge margin and the fixed point in that order.
For a distance rule, either end can move. The placer uses the nearest pair of points at the current angle and side.

The legalizer compares the total excess in µm before it compares displacement and wire length.
The refiner checks both ends of each distance rule. The final check measures the rules again on the output board.

## Placement intent (item 102)

Set `BoardAuditOptions::placement_intent` in C++ to check the final board, or use the `intent`
object of a floorplan file (`include/kr/placement_intent.hpp`, plan item 346). Supply each
reference and design limit. The audit does not change the board or the verdict.
An empty request adds no fields. Each requested check gives a result in the board
and unified JSON reports and in the unified HTML report. A skipped check has a
reason and no measured value.

- Item 464 adds `intent.rows`. Each slot has a part or a named vacancy.
  `measure_placement_rows()` in `src/placement_rules.cpp` projects each fabrication outline onto the row axis and its normal.
  The check reads the original fabrication drawings with `read_outline_shape()`.
  It checks the arc extrema and the roots of each projected cubic derivative.
  The placer keeps the same polygons and chords.
  The board audit and the floorplan check use the same signed deviations.
  `src/floorplan_svg.cpp` draws the target slots. The placer uses no row forces.
- Specify the hot loop as a sequence of footprint references and net names.
  The audit uses the minimum area in mm² of a simple polygon through the pad
  centres in that order. It checks all pad combinations. It skips loops with
  fewer than 3 or more than 32 contacts, more than 4096 combinations, missing
  contacts or no simple polygon with positive area. This is a placement check.
  It does not calculate the return path in the copper.
- List chain references from source to load. Each step with a negative projection
  on that axis counts as one reversal. The limit is zero. The detour ratio is
  the total distance between successive footprint origins divided by the direct
  distance from source to load. Coincident end points give no result.
- Specify a minimum distance for each crystal and a maximum for each radio module.
  The audit measures from the footprint origin to the outer polygon from
  `extract_placement_board` in mm. Cutouts do not count as outer edges.
  A missing or open outline, multiple outer polygons or an origin outside the
  board prevents the measurement. Curved edges use the placement polygon.
- For each block, list the members and the foreign parts to check. The intrusion
  depth is the distance in mm from a foreign origin inside the convex hull of
  member origins to its boundary. The limit is zero. A point on or outside the
  hull has zero depth. A line or a point cannot define a block interior.

Region inference lists a bootstrap capacitor when its two pins connect the same
driver's bootstrap supply and switch node (or Kelvin `PHASE` return pin on a driver
with an active switching node), either directly or through a fitted two-hop series
resistor (`<= 100 ohm`) over a non-global intermediate net. The supply matches
exact, numbered, or channelized `BOOT`, `BST`, `VBST`, or `VBOOT` tokens (such as
`BOOT_23`, `CH_BOOT`, or `BST_A`) while rejecting MCU boot straps (`BOOT0`, `BOOT1`,
`BOOT_MODE`, `BOOT_BTN`) and `GPIO` pins (including multiplexed pins such as
`GPIO0/BOOT`). Unfitted (DNP) drivers, capacitors, series resistors, and inductors
supply no active bootstrap or switch-node topology evidence. Topological switch
inference also recognizes pin-number-suffixed switch functions (such as `Vsw_8`)
and unnamed buck converter ICs bridging a fitted two-pin power inductor to a power
rail or bulk output capacitor when no shunt capacitor to ground is present on the
switch node. IC-to-IC `PHASE` logic control inputs without power inductors, power
semiconductors, capacitors, load connectors, or switch pin functions classify as
`control_or_enable` rather than `switching_node`.

## Nozzle contact at the pickup point (item 596)

Call `audit_nozzle_pickup()` with the board, the selected assembly, the position CSV
and its seven-field profile from item 200, and a local JSON object. Use the full
package name from the variant as the key. This synthetic example describes a
connector with one flat area and a hole. Use integer micrometres for all dimensions.
The absolute value of each dimension must be at most 100 000 000 micrometres.

```json
{
  "Lib:Plug": {
    "flat_um": {"rect": [1000, -600, 2000, 600]},
    "excluded_um": [{"circle": [1850, 0, 100]}],
    "radius_um": 300,
    "tolerance_um": 100,
    "machine_offset_um": [1500, 0]
  }
}
```

Use `rect` for [left, top, right, bottom] or `circle` for [X, Y, radius].
Measure from the footprint anchor on the unflipped package with Y down.
Include all holes, voids, raised features and uneven surfaces in `excluded_um`.
Use an empty array if the surface has no exclusions. Set the offset to [0, 0]
if the machine applies no correction. Use a positive nozzle radius and a
nonnegative radial placement tolerance.

The offset uses the position file axes, even for inch exports. The check adds
the offset once. It converts the CSV displacement and offset to board axes
with the declared bottom X convention. It then reverses the footprint rotation
and the local Y flip on the back. A position mismatch in X or Y can therefore
give a valid contact. A missing row, duplicate, wrong side, wrong package,
rotation outside the export precision or incomplete profile gives `unassessed`.
The check skips DNP parts and parts outside the export selection.

Read `format_nozzle_pickup_json()` for the source row, local pickup point and
limiting boundary. Row 0 means there is no source row. Exclusions start at 1.
The signed margin is the least clearance to the flat area boundary and each
exclusion, less the nozzle radius and tolerance. Zero permits contact.
In the example, pickup at [1500, 0] gives 350 - 100 - 300 - 100 = -150 micrometres.
The pad center is the mean of the local pad positions. It has no effect on the result.
The check leaves the board and the position and vertical access reports unchanged.

## Moisture-sensitive lots and X-ray views (item 1005)

The two planners in `include/kr/msl_lot_xray_planner.hpp` have separate inputs.
Each `verify()` checks a proposed result without running the search.
Malformed input raises `std::invalid_argument`.

### Schedule a shift

`MslLotPlanner` uses one line and a bank of interchangeable single-reel slots.
Each demand row takes its full quantity from one physical reel. Supply separate
rows for a split lot. All reels for a lot must fit at the same time. Each new
load, including initial setup, adds one change and takes `reload_s` seconds.
An idle reel can stay in a spare slot. The queue follows setup. The process
ends at reflow. Each lot starts when the previous lot finishes.

Supply times in seconds from one origin. Supply floor life and prior exposure
in hours. Use qualified shop conditions and verified dry stock. The floor
limit cannot exceed the item 676 limit for MSL 2 through 5A. Supply a site
limit for level 1 and the label limit for level 6. A sealed reel opens at
the start of its first setup. An open reel keeps its clock during unloading,
waiting, reloading and reflow. The scheduler rounds the floor limit down
and prior exposure up to whole seconds. It checks the rounding error when
it converts hours to seconds. It rejects hour values above the whole-hour
limit of the exact binary64 second count (2^53 seconds).

Only a validated bake after opening and complete by shift start resets the
clock. Supply the qualified temperature range and minimum duration for the
device and carrier. A ban overrides validation. Level 6 requires a bake.
The scheduler never adds a bake to a lot. A missing `allowed_steps` permits
all ordinary steps. An empty set permits none. Include `reflow`, each
additional process step and, when needed, `open`, `reload` and `queue`.
The process duration includes the additional steps.

The exact search branches on lot order, reel assignment and which idle reels
to keep. It rejects shortages and impossible deadlines. It keeps the lowest
load count for each set of completed lots, stock balances, openings and
mounted reels. The search can grow exponentially. Use it for one small shift.
The baseline fixes the order by due date and lot ID. Both searches optimize
the reel choices. Equal costs keep the baseline. An absent schedule means
no feasible sequence. The run log gives the load set, queue time, reflow
time, exposure and balance for each draw.

### Select X-ray views

`XrayViewPlanner` uses one package and one calibration per tilt and azimuth.
Supply each requested pair in enum order. Use lower bounds for projected
feature separation in object-plane micrometres and contrast in detector
counts. Supply upper bounds for beam loss and the signal hidden by each
obstruction in parts per thousand of the original contrast. The planner
subtracts all three losses. The remaining contrast must exceed twice the
noise bound. Missing measurements give no evidence.

For focal spot width F, source-to-object distance S and object-to-detector
distance D, the object-plane blur is F times D divided by (S + D).
Supply the maximum change in the projected slope in parts per million
over the tilt error range. Multiply this bound by the lever arm to get
the tilt displacement. Round blur and displacement up to whole micrometres.
The gap must exceed the resolution plus blur and twice the sum of pose
and tilt displacement. Equality fails either test.

The full scan defines the set of pairs that have a witness. The planner
lists every other pair as unresolved. It branches on each possible witness
for the first uncovered pair. It caches the minimum cover for each remaining
set. Ties use ascending tilt and azimuth. If every view is essential, the
planner keeps the full scan. If no pair has a witness, it returns no views.
The result applies only to the declared bounds and reference measurements.

`tests/test_msl_lot_xray_planner.cpp` enumerates ten synthetic shift cards
and all subsets of two eight-view recipes. The median load count falls
from 7.5 to 5 (33 1/3%). The median of the ten percentage reductions
is 35 5/12%. Each package has separate reference and blind synthetic
coupons. The test checks each angle against the expected pairs. It then
checks the reference selection on the blind coupon.
The BGA recipe uses four of eight views (50% fewer) and resolves nine of ten pairs.
The QFN recipe uses three of eight views (62.5% fewer) and resolves eight of ten pairs.
Neither recipe separates head-in-pillow from open or non-wet joints.
The QFN recipe also cannot separate open or non-wet joints from insufficient
solder. These fixtures do not qualify a production line or an X-ray system.

## SMT feeder allocation and placement replay (item 681)

`SmtFeederSequencePlanner` in `include/kr/smt_feeder_planner.hpp` and
`src/smt_feeder_planner.cpp` takes one declared machine and the complete SMT
population of one board. Supply the fitted variant's references, DNP flags,
MPNs, packages, board positions in millimetres (X right, Y down), angles,
sides, heights, tape data and nozzle classes. A panel entry rotates a copy
counterclockwise by zero to three quarter turns about the origin, then applies
its offset. Both sides use the supplied board frame without implicit mirroring.
The caller supplies coordinates for at least two distinct global marks on
each fitted side. Three non-collinear marks are preferred. Package names
containing BGA or QFP require lead pitch and, at 0.5 mm or finer, two distinct
local marks. Marks are declared data, with no camera measurement.

`plan()` reserves fixed feeders and blocked slots first. Each distinct MPN,
package and tape width gets one feeder. Widths 8, 12, 16, 24 and 32 mm occupy
1, 1, 2, 2 and 3 slots. Zero selects an indexed tray port. The calibrated
reach rectangle covers every active slot and placement. A pickup uses the
first slot of its feeder. Head and slot pitches use whole nanometres.
The allocator favours compatible same-side demand at exact head spacing,
then shorter summed pickup-to-part distance. It enumerates every legal pair
for two free lines with up to 128 candidates each. Larger jobs use descending
demand and check remaining contiguous capacity after each assignment.

For each side, shorter parts within the clearance radius must precede taller
ones. Ready parts share a pickup only when the bank, head positions and
available tips allow it. The planner prefers the current nozzle class, then
more simultaneous picks, then a nearer pickup. Nearest-neighbour ordering
and a 2-opt pass refine each placement tour. These are heuristics.
`verify()` independently reconstructs occupied slots, checks each pickup,
compares every transformed pose and checks already placed neighbours. Failure
names the first infeasibility. A failed plan returns no partial program.

Travel uses carriage coordinates with head offsets, starting and ending at
the origin on each side. Timing adds constant-speed travel, one pickup per
cycle, one placement per part and a tool-change interval per class switch.
The comparison uses the same feeders with single picks in side, panel and
lexical reference order. Seconds per board divide panel time by copy count.
CPH counts all placements over that time. These estimates exclude acceleration,
vision and board handling. Collision checks cover the declared centre-distance
and height model. Hardware use requires a qualified postprocessor and machine
validation. Both `json()` and `csv()` replay before emitting neutral feeder,
placement, warning and audit records. Feeder IDs, heads, slots and panel indices
start at zero. Cycles start at one. See `tests/test_smt_feeder_planner.cpp`.

## Sensor assembly traveller (item 1029)

Give `audit_sensor_process_steps()` one `AssemblyVariantReport`. Supply the part
family and the package revision for each fitted reference. The audit takes the
part number and the package from the selected variant. All four fields must
match the local supplier rule exactly. Use an empty field for unknown data.
The board revision cannot supply the package revision. The audit lists DNP
references in `unfitted` and skips their process checks.

Give each step a unique ID. Put the steps in process order. Each port starts
open. Record factory vent tape, a coating cover or a manual seal before the
first step that needs it. Each seal has a rating and a local proof ID. Removal
affects only the specified seal on that reference. The audit rejects duplicate
applications and removal of an absent seal.

List all exposures in each process step. The audit checks aqueous wash, solvent
wash, no-clean rinse, compressed air and ultrasonic cleaning separately. List
the solvent carrier as well as the acrylic, silicone, urethane or parylene
coating. A moisture sensitivity level (MSL) bake request adds a presolder bake
check. It cannot cancel a bake ban.

Each check keeps the active seals and the matching document IDs and clauses.
A ban gives `Forbidden`. A conditional permission needs proof of the specified
seal class. A missing seal or a different class gives `Forbidden`. A coating
cover can protect against coating only. An unproved seal, missing evidence or
conflicting clauses give `Incomplete`. An `Advisory` requires engineering review.
The caller supplies the local evidence. The examples in
`tests/test_sensor_process_step_audit.cpp` use test data.

For the lot scheduler (item 1005), use `allowed_steps` with the board hash,
variant and board revision. The list keeps traveller order. A step enters the
list only if all its checks give `Allowed` or a satisfied `Conditional`.
`first_conflict` maps each affected reference to its first blocked entry in
`checks`. Hold the traveller if this map has entries. Check a revised sequence
again before release. A change in step order can expose a port.

## Assembly placement audit (item 124)

`audit_assembly_placement()` in `src/assembly_placement_audit.cpp` checks three
assembly hazards on the read-only placement model (`src/placement_io.cpp`) and
the parsed board (`KiCadPcb`). The audit does not modify any board file and does
not change the routing verdict.

- `solder-heat-near`: checks small SMT parts (`<= 4.0 mm` span by default) against
  heavy thermal-mass or solid-pour pads (`(zone_connect 2)`, solid-connected pour
  pads, or large copper pads) on the affected side. It reports the exact
  edge-to-edge distance in mm and both part and pad names. The default limit is
  `2.7 mm` (`--solder-heat-near-mm`).
- `hole-covered`: checks modules and daughterboards whose courtyard or body
  (`F.Fab` or `B.Fab`) overhangs a mechanical mounting hole on the mounting side.
  It emits strictly an assembly-sequence note (`severity = note`, `refusal = false`),
  never a hard refusal, with exact overhang and center distance in mm plus both
  part and hole names.
- `hole-head-clear`: checks outer-layer stitching vias, non-hole-net vias, and
  non-hole-net outer-layer copper pads inside the screw-head clearance radius
  around each mounting hole. By default the radius scales from recognized metric
  drills (`M2 = 2.4 mm`, `M2.5 = 2.85 mm`, `M3 = 3.3 mm`, `M4 = 4.2 mm`) or uses
  a manual override (`--hole-head-clear-mm`). Each finding reports exact edge and
  center distances in mm, via or pad coordinates, and mounting hole coordinates.

Both `--audit-json` and `--report-html` include the configured limits,
per-class counts, and sorted findings.

## Bus crossings in the C++ placer

`place_board()` reports `bus_airline_crossings` for each cluster from `cluster_buses()`.
Each row gives the cluster name, net names and counts before and after the bus pass.
The count uses straight lines between the two primary pads of each net. It excludes
shared endpoints and ignores layers. A crossing count cannot predict the routed via count.

Leave `PlacerOptions::bus_swap_pairs` unset to keep the standard wirelength refiner.
Set it to an empty vector to measure the legal placement without refinement.
For example, set `options.bus_swap_pairs = {{"J1", "J6"}, {"J2", "J5"}};` to permit
only those two exchanges in the refinement stage. To keep the initial placement,
call `refine_placement()` directly. The full pipeline still runs global placement and legalization.

Both parts must be movable endpoints of the same bus. Each must have the same nonempty
footprint ID, value, side, angle, local bounds, keepouts and ordered pad pattern.
The pass skips grouped parts. It tries pairs in reference order and keeps cluster
membership fixed. It accepts a legal exchange only if the total count decreases.
Pins and nets stay with their parts. The `bus_swap_eco` array in `PlacerReport::to_json()`
lists each exchange in order with both references, old and new positions in micrometres
(Y up), and total counts. The standalone refiner returns both arrays in `PlacerRefineStats`.

## Local placement proposals

The default placer and router do not call `propose_ai_placement`. The caller supplies
the initial board, rules, floorplan, project grant and local model. The grant must
name the board revision and the SHA-256 digest of the model for this family.
Use `placement_model_sha256` when the designer approves a model. Do not take
the approved digest from the model at trial time. A missing grant, a different
family, a changed model or an abstention leaves the CPU default in effect.

- `Positions` tests positions from an approved example. A selector must name one
  movable part. The coordinates are in micrometres with Y up. Reject an illegal
  example before legalization.
- `Cost` tests two starts. Move each part towards the other pins of its nets.
  For the second start, move half the distance and select a less busy adjacent
  region if two or more nets need the same region. The local linear model prices
  weighted wire length in millimetres and pairs of nets per shared region on a
  16 by 16 grid. The caller supplies the fitted coefficients and error bound.
- `Both` also scores the example with the model.

The CPU legalizes the starts. It checks the poses against the original parts and
the hard rules, writes a copy, reads it back and checks the native courtyards,
floorplan and group offsets. The trials use the distinct legal copies only.
The interface declines boards with existing tracks, arcs or vias.

Item 552 runs with the same pitch, pass count and expansion limit for each copy.
Each trial uses one thread. Independent trials can run together. Rank completed
trials first, then compare failed connections, contested cells, cost, wire length
and candidate ID. Overlapping cost intervals at the first rank cause abstention.
Route the first choice and both legal controls with the same full budget.
Check continuous clearance and pad connectivity separately. A proposal must
connect all pads and improve on each control in clean connections or, at equal
completion, in full route expansions. The report lists the short and full costs
separately. A lower full count does not imply less total work.

The host must supply the item 625 certification check for the exact input,
scratch copy, rules and route. This includes the project permissions, refill,
reload, DRC comparison and applicable physical checks. Absent or failed checks
give no proposal. The caller can discard the complete proposal. The interface
never writes to the project or changes a live search.

## Ordered repeated-channel placement macros

`FloorplanSpec::channel_arrays` is optional. Specify the roles and slices or set
`auto_discover` to find channels with the same connections. The placer uses the pin
order of the connector or expander. If there is no common part, it uses reference order.

Each array has a mode. `PlacerOptions::channel_array_mode_override` can set one mode for all arrays.

- `free` uses standard placement.
- `soft` adds a quadratic cost for displacement from the target slots.
- `hard` moves the row or grid as a unit. The pitch, rotations and offsets stay fixed.
  Each part must permit its rotation. A side change needs permission from the part and the placer.
  The same courtyard, pad clearance and keepout checks apply within the array and against other parts.

`compare_channel_array_modes()` and `tools/placement_eval.py channel-array` give the change
in HPWL, routed track length and via count from free placement.
The Python tool uses the bounds of courtyards and pads. It tries the target position first.
If necessary, it searches on a 0.5 mm grid. If a part has no position, the tool stops before routing.

## Heat loss from the two outer faces

The default thermal solve uses a fixed film on each face. To use natural convection and
radiation, set `ThermalDcOptions::surface_loss` to `NaturalSurfaceLoss{}`. The placement
loop passes this option through `thermal_dc_options` for the copper check. The placement
estimate still uses its fixed film.

- The default orientation is `BoardOrientation::Vertical`. Use the Y span as the height.
  The solver uses the Churchill and Chu correlation for an isothermal vertical plate.
- For `TopUp` and `TopDown`, the length is the area of the domain rectangle divided by
  its perimeter. The hot upper face uses the larger of 0.54 Ra^¼ and 0.15 Ra^⅓.
  The hot lower face uses 0.27 Ra^¼. These are the horizontal plate correlations in
  Incropera and DeWitt, *Fundamentals of Heat and Mass Transfer*. The solver joins the
  upper curves at their intersection and sets a minimum Nusselt number of 1 for the
  horizontal correlations. A cold face reverses the two roles.
- Use still air near 300 K. The assumed thermal conductivity is 0.02624 W/(m·K).
  The kinematic viscosity is 15.89 × 10⁻⁶ m²/s. The Prandtl number is 0.707.
  The expansion coefficient is the reciprocal of the absolute film temperature.
- Both faces see surroundings at ambient temperature. Emissivity is 0.9 by default.
  Set it to 0 to disable radiation. For absolute temperatures T and Ta, the radiation
  coefficient is εσ(T + Ta)(T² + Ta²). This expression also applies when T equals Ta.

Each round uses one coefficient per face. The solver compares the calculated mean rise
of each face with the rise used for that coefficient. It excludes holes, exterior cells
and cells held at a fixed temperature. It uses half the change for the next round.
Both differences must be at most 10⁻⁶ K. The solve fails after 64 unsuccessful rounds.
The report gives the final coefficients, temperatures and residual under `surface_loss`.
The top and bottom film values include radiation. The heat balance lists radiation
separately from convection and heat transfer to fixed temperatures. If the solver
rejects or cancels a run before the first valid film, the report keeps `surface_loss`
with `rounds: 0`, sets the face films, residual and coefficients to `null`, and omits
the fixed film constants.

This model estimates the loss from flat faces. It ignores edges, shielding, fans and
local variations of the film. The plate tests check the equations only.

### Forced air over flat faces

Set `NaturalSurfaceLoss::air_speed_m_s` above zero to enable forced air (`include/kr/thermal_airflow.hpp`,
`src/thermal_airflow.cpp`; plan item 154). Set `air_angle_deg` (`0 deg = +X`, `90 deg = +Y`) to set the
flow direction and `air_channel_height_m` to set the capture height on each face (default `0.010 m`).
Zero air speed skips forced air and reproduces the still-air surface model bit for bit.

- The solver projects active board cells onto the streamwise coordinate `s >= 0` from the windward leading
  edge and integrates `Nu_x = 0.332 Re_x^(1/2) Pr^(1/3)` analytically across each cell interval `[s_0, s_1]`.
  The plate average matches `Nu_L = 0.664 Re_L^(1/2) Pr^(1/3)`.
- `MixedWithNatural` (default) combines forced and natural convection as `(h_forced^3 + h_nat^3)^(1/3)`.
  `PureForced` uses `h_forced` alone. Radiation stays coupled to ambient temperature.
- Each outer round marches air temperature along lateral flow strips using an exact cell NTU balance so
  upstream convected heat warms downstream air and the total leaving-air enthalpy gain equals the total
  convected heat from both faces to solver tolerance.
- `thermal_placement` adds the asymmetric upstream-to-downstream warmed-air advection term and leading-edge
  convection factor when `ThermalPlacementOptions::air_speed_m_s > 0.0`, and uses the forced-air solver
  for periodic full-3D residual corrections. `place_route_loop` records `airflow = "forced_air_laminar_flat_plate"`.
- Every forced-air report carries the scope limits `"laminar flow over a flat board"`,
  `"no wake behind a tall part"`, and the simulated-temperature disclaimer.
- Plan item 304 compared the model against Eveloy (2003) wind-tunnel measurements at 1, 2, 4 and 5 m/s
  (`tests/fixtures/thermal_forced_air/`, `tests/test_thermal_forced_air.cpp`,
  [sweep record](../bench/sweeps/2026-12-25_item304-forced-air/README.md)).
  Predictions exceed 15% of the temperature rise at 4 m/s on all PQFP-160 boards and at 2 m/s on the 233 mm
  Stage 1, Stage 2 and Stage 3 boards. Forced-air results are not validated, and no wake model was added.

## Solder contact and isolated thermal jumpers

Item 805 adds two local checks. Both checks give simulation results.

- Give `audit_sac305` the dimensions of the plated joint and the iron settings.
  Use the finished hole diameter and the copper thickness of each equal plane.
  The iron heats the near side. The barrel conducts heat to the far side.
  `solder_audit` solves the transient response of both copper masses.
  It finds the first crossing of 217 °C during the dwell and the tip temperature
  necessary to reach 217 °C at the end of the dwell. It omits latent heat and wetting.
  The audit checks 4 K/W, the specified contact resistance (default 7 K/W) and 12 K/W.
  It gives a warning if the far side stays below 217 °C at 12 K/W.
  For a via that needs no solder, it reports the extra resistance of the spokes.
- Give `advise_aln_perimeter` a hot pad and four ground pads on the same outer layer.
  Check the fit of both packages at each site first. The advisor reads the board.
  It makes no change to nets, copper or clearance rules. It compares the bare pad,
  all 15 combinations of 0603 positions and each of the four single 0612 positions.
  A shared thermal resistance connects the hot pad to its perimeter.
  Each parallel path includes the AlN body, two solder joints and local spreading
  resistance. The advisor checks the voltage rating of each part and the optional
  limit on total capacitance. It ranks the permitted layouts by hot pad temperature.
  The bare path and all jumper paths must carry the full source power together.

## Rated heatsinks and explicit chassis contacts

Item 169 adds opt-in `ThermalContactsConfig` to `ThermalDcOptions` and `ThermalPlacementOptions`.
When `thermal_contacts` is empty or omitted, the solver runs the unchanged Item 152 and 153 model.

- Each contact attaches either a package case node (`CaseTop`, requiring `θJB` and `θJC`) or an
  outer copper layer region (`BoardRegion`) to a shared `ThermalSinkSpec` node.
- The interface path accepts a direct resistance in `K/W`, TIM parameters (`mm`, `W/(m*K)`, `mm2`),
  or both in series. Invalid units, non-positive values, or non-zero airflow cause a refusal.
- An unconfirmed (`confirmed == false`), blocked, unfilled-gap, or zero-overlap contact adds no
  conductance, masks no area, and earns zero cooling credit.
- Active contacts mask the covered case or outer board face fraction so natural convection and
  radiation are counted at most once.
- Each sink node uses a constant resistance or a strictly increasing natural-convection `R_sa(Q)`
  curve with endpoint clamping and explicit extrapolation warnings, plus an explicit ambient or
  enclosure temperature. Forced-airflow curves remain deferred to item 154.
- `ThermalContactsReport` records per-contact heat flow in watts, sink node temperature, energy
  residual, explicit assumptions, diagnostics, and simulated temperature rises with and without
  the sink. Every value is a simulation result.

## Cutouts of KiCad zones

A KiCad zone can have more than one `(polygon ...)`. The first one that has points is the outline.
Each later one is a cutout. KiCad 10.0.9 writes only one outline for a zone, and its DRC uses the
same rule (plan item 326). A cutout with fewer than three points has no effect.
`read_zone_rings()` in `src/kicad_pcb.cpp` is the C++ reader of these rings, and `_zone_rings()` in
`tools/kicad_noswig.py` is the Python reader. `KiCadZone::area()` and `KiCadZone::contains()` use the
outline minus the cutouts. `KiCadZone::outline_um` has the outline only: do not use it as the area.
The two DSN exporters write a cutout as a `(window ...)`.

## Copper void limits

Call `audit_zone_voids(preview, specification)` with a `ZoneRefillPreview` and local JSON text.
The audit reads only the verified board and the project and rule files for that revision.
An edit cancels the verification. Each requested object then gives `unknown` until a refill passes
and the caller accepts it. The audit does not change the pour.

```json
{
  "schema_version": 1,
  "regions": [{
    "layer": "In1.Cu",
    "zone_uuid": "00000000-0000-4000-8000-000000000001",
    "default": {"name": "signal", "min_um": 200},
    "objects": [
      {"uuid": "00000000-0000-4000-8000-000000000002"},
      {"uuid": "00000000-0000-4000-8000-000000000003",
       "exception": {"name": "clock", "min_um": 300, "max_um": 500}}
    ]
  }]
}
```

Use one entry per layer and zone. List each signal object once in that entry.
The audit projects a straight track or a routed arc onto the reference layer.
It measures the circular sweep and both end caps. If clearance depends on a rule area,
an arc gives `unknown`. A via must span the layer and have a uniform land.
A pad must have copper on it. The signal and zone must have different nets.
An absent or ambiguous object, unsupported geometry or unresolved native rule gives `unknown`.
Each result identifies the default and any exception. The exception replaces the complete default.
Measure distances in micrometres from the signal edge. The larger of the zone clearance and the
native rule engine clearance sets the minimum for both rules. A maximum below that minimum fails.

The audit splits the zone at vertices and edge crossings. It excludes zone cutouts and counts
overlapping fill polygons once. Copper inside the required envelope gives the missing void area.
Only an explicit `max_um` enables the excess check. It measures the part of each connected void
under the object that extends outside the maximum envelope. A shared void is checked against
each selected object separately. Do not sum these areas across objects.
Results use square micrometres rounded to the nearest square nanometre.

## Prompt board placement (item 644)

Run `python3 tools/prompt_board_build.py --spec spec.json --netlist netlist.json --out-dir out`.
The standard-library builder accepts a `kr_board_spec_v1` and the schematic generator's
`kr_netlist_v1`. Each net lists its `endpoints` by `ref` and `pin`. A logical pin can
have several lands, as on a regulator tab or a switch. When the netlist includes
pad coordinates the builder checks the whole numbered pattern against the catalog
after aligning the origins. Unsupported packages, conflicting connections and a
refused specification stop the build before it writes a board.

`place_components` reserves each hole's drill and a square enclosing its keepout.
It divides each requested edge among the connectors and turns their mating faces
outwards. A component's `edge_preference` can override its block's edge.
Power and signal neighbours guide capacitor and resistor placement. The search
tries the nearest legal position on a grid formed by courtyard sides, the board
limits and the block anchor, then retries from a corner if the first packing fails.
The final check measures all courtyard pairs and includes the rounded corners.
Coordinates are in millimetres from the upper left. KiCad angles are in degrees.
`PlacementError.details` identifies a fixed-hole conflict or gives tested larger
dimensions for a failed packing. These are recommendations for this search.
The search cannot prove that a smaller packing is impossible.

`build_kicad_pcb` writes the project and unrouted board under `project_name`,
preserving existing schematic settings. It embeds board-local footprints with
a centred origin, a pin-one marker and a reserved legend. Long values go on
F.Fab. The original library names remain in `placement_report.json`, with
bounds, rotations, edge assignments and courtyard utilization. The same geometry
drives both faces of `preview.svg`. UUIDs derive from the project and object keys.
A declared GND gets a refillable plane on B.Cu or In1.Cu unless `board.gnd_pour`
is false. The plane uses thermal relief except for a lone through contact whose
spokes would end on an isolated island. Check the stackup, mechanical fit and
electrical ratings against the intended parts before fabrication.

`tests/python/test_prompt_board_build.py` checks the geometry, refusal paths,
repeatability, full footprint catalog and both layer counts. In the live CI job
it runs KiCad DRC with refill and routes an indicator board through HyperRoute's
native board reader, then checks again for violations and opens.

## HDI coupon evidence

`HdiLaminationGraph` starts with a core press. Each sequential press adds a mirrored
pair of copper layers. A laser drill crosses one new gap, including all its plies.
An any-layer build also laser drills the two-layer centre. A mechanical drill must
span the faces exposed together at one step. A buried pair can appear as
`blind` in a native file. Controlled-depth mechanical blind drilling is outside
this model.

Use `HdiProfile` for the fabricator's revision-specific limits. The class presets
screen at 0.85 (Class 2) and 0.75 (Class 3) unless overridden. Depth is the
dielectric thickness. Select drilled or finished diameter for the aspect ratio.
Rings use the drilled diameter. Supply the endpoint lands for custom padstacks,
the glass and resin data for each ply and the process measurements in
`HdiProcess`. The limits are screening choices, not universal IPC requirements.
A direct stack beyond the selected depth or a laser via on a buried drill
needs coupon evidence. A coupon cannot waive a geometry or process failure.

Copy the audit binding into `HdiCouponLedger`. It identifies the stackup, via
geometry in file order, process data and fabricator profile by SHA-256. Sign
`signing_payload()` externally and store the signature with `json()`. Reload with
`from_json()` and supply an explicit UTC day and a trusted verifier. Signoff needs
a passing microsection, reflow and at least one IST, HATS or OM-D report meeting
the selected cycle counts. Any failure or expiry blocks the set. Missing evidence,
an unverified signature or a changed binding leaves the board unqualified.
This offline check does not certify IPC compliance.

## HyperLynx 2.10 subset for signal analysis (item 747)

Refill the zones in KiCad after each edit. Run the KiCad design rule check.
Then run `hyperroute --pcb-in routed.kicad_pcb --export-hyp routed.hyp`.
You can also supply a native `.hr` file. Review standard error before you
use the file. This exchange supports analysis only. It gives no approval
for production. A saved fill can have too little copper after a board edit.

`hyp_export.cpp` implements a clean-room subset of the detailed ASCII format.
The public [hyp2mat grammar](https://github.com/koendv/hyp2mat/blob/b15f749849610066e6c09da5b5e3f97e3317ba8a/lib/parse.yy)
defines the records. Its [scanner](https://github.com/koendv/hyp2mat/blob/b15f749849610066e6c09da5b5e3f97e3317ba8a/lib/scan.ll)
defines quoted fields. The public reader gives the
[units and perimeter direction](https://github.com/koendv/hyp2mat/blob/b15f749849610066e6c09da5b5e3f97e3317ba8a/lib/exec_board.cc),
[trace direction and via stops](https://github.com/koendv/hyp2mat/blob/b15f749849610066e6c09da5b5e3f97e3317ba8a/lib/exec_net.cc)
and [land codes](https://github.com/koendv/hyp2mat/blob/b15f749849610066e6c09da5b5e3f97e3317ba8a/lib/exec_padstack.cc).
The build and the export need no external reader.

| Record | Rule |
|---|---|
| Header | Use `BOARD_FILE`, version `2.10`, `DETAILED` and `METRIC LENGTH`. All lengths are in centimetres. Keep the origin. Reverse the Y axis. Use LF and double each quote inside a UTF-8 name. |
| `BOARD` | Keep closed contours from Edge.Cuts. Perimeter arcs go counterclockwise. Use chords for splines with a 0.5 µm error limit before rounding to 1 nm. |
| `STACKUP` | List each copper foil as `SIGNAL` from top to bottom. Give the thickness of each foil and dielectric ply. Include the construction, material, relative permittivity and loss tangent when available. |
| `DEVICES`, `PADSTACK` | Give the package, reference, value and side. Use absolute pin positions. Land codes 0, 1 and 2 specify a circle, rectangle and oblong. Give the drill diameter and one metal land per copper layer in the span. |
| `NET` | Sort by net name. Keep each pin on its own net across a series part. Use `SEG` and clockwise `ARC` records. Give each `VIA` both end layers and a padstack. |
| `POLYGON`, `POLYVOID` | Use explicit copper from saved fills. Remove paired bridge edges. Close each ring. Give each hole the ID of its parent pour. End the file with `{END}`. |

Native dimensions and positions must fit a 1 nm grid. Round arc centres
and radii to 0.00001 µm. Round other numeric properties to nine decimal
places. The reader checks each trace length to 0.0001 µm. It checks
record counts, foil order, pin connections, via spans and closed rings.
`verify_hyp_export` also checks the exact bytes. The native exchange check
rejects disconnected pin pairs, uncertain pad shapes and shorts.

Each loss gives an object ID and a reason. Use the reference and pin number
for a pad. Use the one-based index within each record type for traces,
vias, zones and dielectric plies. The report identifies missing material
data, masks, finish, via protection, keepouts, device population, pin
delays and unused nets. Supply missing material data before analysis.
The exporter refuses incomplete stacks, ambiguous nets, missing fills,
unsupported land shapes, copper drawings and unsupported machining such
as backdrills. It checks the board before it replaces the output file.

Run the Catch2 cases with `[item747]`. For an independent check, run
`hyp2mat -d -d -f csxcad -o routed.m routed.hyp`. Check the reader diagnostics
and the layer and pin records in the trace.

## Native board readback checks

`fuzz/fuzz_kicad_pcb.cpp` checks native boards in two modes.
For each board, it checks the bytes of an unchanged write. Then it edits a board
property and the first pad's zone connection three times. Each readback must
match the expected model, including the pad positions, nets and copper geometry.
The check excludes byte offsets and element indices because the edits can
change them. It compares all model fields for vias, stackup layers, zone
outlines, zone cutouts and filled polygons.

Use `--copies BOARD NEW_DIR` to save the three edited files. The directory
must be new. Exit code 3 identifies an input parse refusal. A parse error
after a write is a failure.

`tests/python/test_native_board_checks.py` runs the driver from CTest and the
`fuzz` job. It counts a board only if all four readbacks pass. The driver must
also refuse a schematic and name its root token. A missing board, an incomplete
report or a changed model fails the test.

The four geometry fixtures in `tests/fixtures/` are original examples.
Use each file for a different check.

| File | Features to check |
|---|---|
| `native-front.kicad_pcb` | U1 at +90 degrees on the front. Its two pads move with it. J1 and the front segment stay fixed. |
| `native-back.kicad_pcb` | U1 at -90 degrees on the back. Two pads have the same number and different positions. |
| `native-layers.kicad_pcb` | Four copper layers, four through-hole pads and two arcs. SENSE uses In1.Cu and RETURN uses B.Cu. In2.Cu has pads but no arc. |
| `native-stackup-vias-zones.kicad_pcb` | Four copper layers, explicit copper/dielectric/mask stackup, through/blind/buried vias, copper pour zone with filled polygon, and two-layer keepout zone. |

When built with `-DKR_FUZZ=ON`, `fuzz/fuzz_kicad_pcb.cpp` also compiles as `fuzz_kicad_pcb_libfuzzer`
with `KR_LIBFUZZER=1`. It provides an S-expression tree mutator (`LLVMFuzzerCustomMutator`), subtree
crossover (`LLVMFuzzerCustomCrossOver`), a 135-token KiCad dictionary (`fuzz/kicad_pcb.dict`), and
seed inputs in `fuzz/kicad_pcb_corpus/`. On each parsed board it asserts byte-identical unchanged
writes, model readback identity, pad immobility across property/pad/via/zone edits, and token-named
parse refusals. Regressions stay in `fuzz/regressions/*.kicad_pcb`, and the CI `fuzz` job replays
them before running 20,000 fixed-seed mutations (`-seed=1 -use_cmp=0 -timeout=30 -rss_limit_mb=2048`).

The project and `fuzz/CMakeLists.txt` build the two modes. The DSN target
uses `fuzz/fuzz_dsn.cpp` and `fuzz/corpus`. The native target uses these seeds.

| File | Check |
|---|---|
| `01_two_layer_numeric_nets.kicad_pcb` | Numeric net table and a thermal zone. |
| `02_four_layer_stackup_vias_zones.kicad_pcb` | Four-layer fixture with a keepout. |
| `03_six_layer_bga_backdrill.kicad_pcb` | Microvia, backdrill and two pads with the same number. |
| `04_refusal_schematic.kicad_pcb` | The diagnostic must name the schematic root. |
| `05_thermal_family.kicad_pcb` | U1.1 from the synthetic held-out board `synth_4l_low_fine`, with two nested zones and opposite via mask settings. |
| `06_refusal_version.kicad_pcb` | The diagnostic must name the version and its invalid value. |
| `07_cap_chain.kicad_pcb` | C1 from the KRT board `cap_chain`. See the [MIT license](../bench/corpus/krt/LICENSE.KiCadRoutingTools). |

The checks compare the two faces of each via in its `tenting` subtree.
After a pad edit, the driver checks both thermal values and the zone connection.
After a copper edit, it checks each new via span and each zone layer, priority and thermal rule.
The other pads, nets, vias and zones must stay the same.
`tests/test_kicad_pcb.cpp` checks the expected values and the six regression files
`nul-byte-root-token.kicad_pcb`, `empty-pad-zone-connect.kicad_pcb`,
`empty-pad-thermal.kicad_pcb`, `net-id-exhausted.kicad_pcb`, `incomplete-arc.kicad_pcb`
and `wildcard-copper-layer.kicad_pcb`.
`tests/test_zone_cutouts.cpp` checks `zone-polygons.kicad_pcb`, `zone-cutout-arc.kicad_pcb` and
`zone-cutout-arc-point.kicad_pcb`, which have malformed zone polygons.
`tests/python/test_zone_cutouts.py` checks the last two files with the reader of `tools/kicad_noswig.py`.

The feature counts for the movement checks come from the 29 public
entries in `fuzz/native-board-2026-12-19.txt`. KiCad found a part with pads
at a rotation of +90 or -90 degrees on 23 entries. It found a part with pads
on the back on 15 entries and a repeated nonempty pad number in one part
on 14 entries. The counts include both identical KRT files.

Use `--move BOARD NEW_DIR` on `native-front.kicad_pcb` or `native-back.kicad_pcb`.
The driver selects U1 in the parsed tree. It replaces only the X and Y
coordinates in the footprint's own `at` list. U1 moves from (10, 8) to
(14.25, 12.5) mm. Its rotation stays at +90 degrees on the front and
-90 degrees on the back. The driver checks the translated model and writes
`moved.kicad_pcb` to a new directory.

The native tests use `--geometry BOARD` to compare each part, pad and segment
with fixed values in micrometres and degrees. The two U1 pads with number 2
on the back have different positions. Both must remain on RETURN. The J1
through-hole pads and the SENSE segment must stay in place. The tests also
compare all bytes outside the two coordinates.

For a separate check with KiCad 10.0.9, run this command from the repository root.

```powershell
& 'C:\Program Files\KiCad\10.0\bin\python.exe' tests/python/native_board_geometry.py D:\build\fuzz_kicad_pcb.exe
```

For the two movements, KiCad loads copies of the input and the edit. It checks the board
outline as well as the parts, pads and segment. KiCad saves the edit to a
third file. Both readers check the saved file. A pad angle of 270 degrees
is equivalent to -90 degrees. The check verifies net assignments. It does
not test electrical continuity or run DRC.

The same command checks the four-layer board. The native driver replaces
`Revision` three times and sets the zone connection on J1.1 to 0, 1 and 2.
`Assembly` must stay unchanged. Both readers check the input, the three edits
and each file that KiCad saves. They compare the two properties, net names,
copper layer order, pad geometry and pad connections with fixed values.
For each arc they check the net, layer, width, start, midpoint and end.

Use `PCB_IO_KICAD_SEXPR.SaveBoard` for this board. With no project file,
`pcbnew.SaveBoard` in KiCad 10.0.9 cleared both board properties in the
Windows check. The board file writer kept both. The check covers only
the board file.

For the offline public replay, build the `fuzz_kicad_pcb` target. Use the
KiCad 10.0.9 Python interpreter from the repository root. Supply the executable
path and the installed demos directory. For example, on Windows use

```powershell
$kicad = 'C:\Program Files\KiCad\10.0'
& "$kicad\bin\python.exe" tests/python/native_board_corpus.py D:\build\fuzz_kicad_pcb.exe "$kicad\share\kicad\demos"
```

The script uses the eight demo paths and the 21 KRT manifest entries. It
checks the KRT hashes and works on temporary copies. KiCad reads the input
and the three edits. The script compares pad positions and nets, tracks,
arc midpoints, via spans, top diameters and drills. It also checks each
property and pad connection override. The counts must show 29 accepted
inputs, 116 native readbacks and 87 successful KiCad checks. Pass `--heldout`
to include the 17 held-out boards (46 inputs, 184 native readbacks, 138 KiCad
checks, plus zone and stackup verification; see `fuzz/native-board-2026-12-20.txt`).
Each group of three KiCad checks counts only after all three pass.

## Programmable I/O pin exchange

`FpgaPinExchange` takes one designer-supplied package, the expected package revision
and a table of logical signals. The CSV header is
`ball,bank,vcco_mv,standards,x_um,y_um,capabilities,mate,byte_lane,quad,revision`.
JSON uses an array of objects with the same fields. Voltage and coordinates are
integers. The other fields are identifiers, with a vertical bar between entries
in a list of standards or capabilities. Each pin repeats its bank rules and the
package revision. Conflicting rows stop the import. The caller supplies the
expected revision independently. There is no device database.

Each signal declares its original ball, I/O standard, destination in board
micrometres and any clock, DQS, byte lane or differential role. Only occupied
pads in the same explicit `swap_group` may exchange signals. An empty group
fixes a signal. VREF, configuration, power, transceiver and locked pads stay
fixed. A byte lane belongs to one bank. Both legs must allow polarity reversal.
The Hungarian solver matches single pins and intact pairs by Manhattan distance.
A deterministic pass tries exchanges of crossing connections. The score counts
proper crossings first and total Manhattan distance second. The original wins
a tie. This is a ratsnest estimate, with no claim of a global crossing minimum.

The input is a static assignment per line. XDC accepts `PACKAGE_PIN`,
`IOSTANDARD` and `DIFF_TERM`, QSF accepts pin locations and `IO_STANDARD`,
and PCF accepts `set_io`. A port can include one numeric bus index.
`emit` writes canonical assignments and refuses to drop electrical properties
that a format cannot represent. `rewrite` replaces only the ball tokens in
the original text. It preserves comments, line endings and unrelated settings.
The reader does not execute scripts or expand wildcard selectors.

`audit` compares the constraint locations with the schematic port-to-ball map
and the PCB ball-to-net map. The maps cover the same package and use the logical
port names as net names. Start with three agreeing views, then propose a
schematic map, an edited constraint file or a PCB map. The patch lists each
changed port and its old and new balls. SHA-256 binds both states to the package,
signal rules, original constraint bytes and both maps. `apply` verifies the
source, checks the permutation and verifies the result before returning a new
snapshot. The inverse restores all three views. The caller owns file publication.

## Native copper arcs and differential pairs

For `--swap-pairs` (item 261), `select_pair_swap()` in `src/swap_contract.cpp` checks the proposed permutation against one pair group.
The input referee checks the pad changes. Both trials use the same logical nets in contract order.
On each board, the source and load of each leg must cover both pads on that net.
`route_diff_pairs()` measures the trial copper. A missing result or a hard refusal stops the comparison.

The first criterion is the number of open connections. The second is the sum of absolute skew in nanometers.
The original assignment wins a tie. Item 260 records only the selected pad changes.

The native reader keeps the start, middle and end points of each copper arc in
`KiCadPcb::arcs`. The writer keeps the original bytes of each unchanged arc.
`KiCadEditSet::add_arcs` adds new arcs. A new arc needs all three points, a
positive width and a layer. Collinear points give a straight chord.

Length calculations use the radius times the absolute sweep through the middle
point. The pair inspector divides arcs at track endpoints, arc endpoints,
via centers and terminal pad centers on the same layer. It uses the same
1 µm centerline tolerance as the straight tracks. It divides the exact length
of each part among equal-angle chords for the local profiles.
The audits also use chords for contact checks and for some clearance checks.

`arc_chord_count` and `arc_chord_error` in `geometry.hpp` give the chord count and the
largest distance between an arc and its chords: `r (1 - cos(step / 2))`. The error is at
most 0.5 µm (`kArcChordErrorUm`). The limit is 4096 chords per arc, which keeps this error
for a full circle up to a radius of 1.7 m. A clearance test adds the actual error to the
copper radius (`KiCadArc::chords(true)`) or uses the exact distance to the arc. A contact
test uses chords without the added error, so that it does not find false contact.
`test_arc_chord_error.cpp` compares both results on one million pairs of arcs and shapes.
The pair router, the pair tuner and the length matcher keep the chords of the board edge in blocks
of 16 with one box each (`src/edge_blocks.hpp`). One box test skips a block that is far away.

The tuner can replace only complete, unlocked straight tracks. It first tries one track. If that
fails, it divides the remaining deficit among consecutive tracks on one layer.
It checks the complete result against the area, clearance and skew limits.
The hygiene repair graph still excludes arcs. The repair function refuses
boards with copper arcs.

`LeadAndFollow` uses the layer sequence of the lead leg. Each follower via
must use the same transition. The distance between via centers must equal
the minimum via pitch or exceed it by at most one grid step. A failed search
discards both legs.

To route a fly-by pair, specify the source and load pads.
Set `DiffPairRouteOptions::route_fly_by` to `true`.

Each footprint must have one P pad and one N pad. The router projects the pad pair centers onto
the source-to-load axis. It rejects ties and intermediate centers outside
the open interval. Both strategies reserve each hop until all hops succeed.

### Optional analytical estimates

The C++ API disables both corrections by default. Delay calibration takes
precedence for each layer or transition. These estimates do not establish
hardware accuracy.

#### Conformal mask

Set `DiffPairInspectOptions::model_solder_mask` to `true` for the conformal
mask correction.

Each outer layer uses its own mask thickness `t` and
relative permittivity `Em`. The reference plane depth is `h`. The board
audit and inspector use the same correction
`dE = (Em - 1) (1 - exp(-4.6 t / h)) / 4`.

The inspector adds `dE` to the
effective permittivity `E` and limits the result `E'` to the larger material
permittivity. Delay per unit length is `sqrt(E') / c`. Impedance scales by
`sqrt(E / E')`.

If either input is missing, the report identifies the layer
and uses bare copper. The microstrip estimates retain the 5% delay and
8% impedance uncertainty bands. A reference gap adds 3 percentage points
to the delay estimate uncertainty.

#### Via barrel

Set `via_return_diameter_um` to the effective return diameter `D` for the
coaxial barrel estimate. Set `via_reference_impedance_ohm` to the
single-ended reference impedance `R` (default 50 Ω).

The drill diameter
`d` approximates the barrel diameter. The model requires `D > d > 0` and
`R > 0`. For barrel length `l` and thickness-weighted dielectric
permittivity `Er`, the transit time is `T = l sqrt(Er) / c`.

The impedance is `Z = 376.730313668 ln(D/d) / (2 pi sqrt(Er))` Ω.
The barrel has series inductance `L = T Z` and shunt capacitance `C = T / Z`.
The group delay at zero frequency is `(L/R + R C) / 2`. It equals `T` at
match.

The model excludes stubs, pad capacitance and discrete return vias.
The report uses at least 20% uncertainty for an estimated delay with this
option. This allowance is an estimate. No hardware measurements support it.

### Staggered vias for a mirrored pair (item 851)

Use `--diff-staggered-crossover` with a joint `diff_pairs` stage in `--plan`.
Supply the DSN and session paths with `--input` and `--output`.
Supply the KiCad boards with `--pcb-in` and `--pcb-out`.
The option is off by default. The checkpoint includes the option when it is on.

The joint search first tries the usual straight and reverse exits.
It keeps a successful route. On failure, it can use the remaining grid
expansions for a mirrored pair. The P-to-N vectors at the source and load
must have a negative dot product. The heading must point towards the load.

The search tries P first and then N first. Both vias are on the same side
of the centerline. The first leg changes layers before the two diagonal
tracks cross. The other leg changes layers after the crossing. One search
step changes the layer and reverses the side index. It keeps the heading.
Each leg keeps its net and both of its pads.

The cost includes two via charges and both track lengths. Each length
includes one flare and one diagonal. The extra cost for each uncoupled
run starts at the first flare and stops at the last flare. The search
checks the full run across the layer boundary. It uses the trunk width.
It checks the permitted span and the clearance of both tracks and holes.

Each adjacent reference plane must have one continuous fill under the
transition. The search checks the fill edges along both tracks. Different
planes need a common reference net. One stitching via or plated pad must
connect both fills within reach of both signal vias. The default reach
is 2.5 mm. Fill the reference zones before routing. Check the board again
after KiCad fills the zones around the new vias.

The router checks both legs together before it adds copper. It reads the
proposed board again to check connectivity, local and final skew, return
paths and coupling limits. It also compares the distances to the two via
centers. Equal final lengths can hide a large local mismatch. The delay
check includes the track on each layer, both barrels and package delays.
A delay limit requires a delay model. If a check fails, neither leg remains.

The two `staggered-*.kicad_pcb` boards in `tests/fixtures` use different
pad pitches and via windows. The horizontal board uses a ground via.
The vertical board uses a plated ground pad. Run the Catch2 tests with
`[item851]` to check both boards. Set `KR_REQUIRE_LIVE=1` to require KiCad.

## Field mesh preview (item 538)

Call `make_field_mesh` with the native board text and a `FieldMeshRequest`.
Refill the board in KiCad 10.0.9 first. Supply the source of that check in
`refill_source`. The reader checks for missing fills and for saved copper that
touches another net. It cannot detect a retracted fill after an obstacle moves.
The caller must supply the board from the refill check.

Select one feed pad and give the required return nets. The first conductor in
input processing order on each return net supplies its terminal. The preview
records the nearest occupied cell to the centre of each terminal. Only specified
two-terminal parts can extend the feed net list. This list does not join copper.
The preview keeps all copper in the crop, including floating islands. It refuses
a cut through a conductor bound, even on a named net. A smaller crop in a refusal
is a suggestion for review. The code does not apply it.

Use KiCad x and y in micrometres. Measure z down from the top copper surface.
The mesh has copper sheets at the layer centres. It uses solid vias and extends
each plated pad ring through the board. The report identifies the substitutions.
The board outline, holes, dielectric layers and specified body boxes define the
material regions. The air cells increase in size away from the board.

The board graph uses the native geometry for each contact. The mesh graph uses
cell centres and shared sides on each sheet. Only a vertical conductor can join
two planes. The check compares direct contacts and connected components.
The first added contact gives the shared side or cell. For a split pour, the
check intersects the gap between the two components with the original polygon.
If the projections overlap on both axes, the report gives a cell on the separate
component. Use the mesh only if `pass` is true.

The preview uses the vacuum Courant limit and the smallest cell on each axis.
It counts six 8-byte field values per cell and twelve more per cell in the outer
shell, one cell deep. It counts two 8-byte output values per terminal per step.
These estimates exclude the preview data and file headers. No field solver runs.

## CPU field calculation (item 539)

Call `solve_fdtd_cpu` with a mesh that passed the contact checks. Set the
requested number of steps and a separate step limit. The solver uses 95% of
the vacuum Courant limit unless you specify a time step in seconds. It uses
the smallest interval on each axis to calculate the limit. It rejects a
larger time step.

The Yee grid stores E on edges and H on faces. Supply initial E at time zero
and H half a step earlier. Each step advances H first with the local cell
lengths. It then advances E with the distances between cell centres. Each
worker keeps its output range. A barrier separates the two updates. The
caller adds the energy terms in node order.

The solver samples material at the cell centre. It uses the outline and
cutouts for the board layers. A specified body replaces the material in its
box. Each adjacent cell supplies its share of the area around an edge for
the relative permittivity. Without port coupling the solver ignores dielectric loss. It holds E
at zero on copper edges, vertical links and tangential edges of conducting
walls.

Set `cpml` to the number of cells at each end of each axis for open space.
Allow space for these cells inside the mesh. Keep the board and probes out
of them. The convolutional perfectly matched layer uses a cubic conductivity
profile and a linear frequency shift. The outer wall is a perfect conductor.
For plane waves, an axis can have magnetic symmetry planes in place of these
walls. Do not put an absorber on that axis.

The preview estimate does not include the full solver storage. Allow nine
doubles per node for the fields and edge coefficients. Each absorber axis
needs up to four more doubles per node in its two end regions. Also allow
space for the axis tables, probe traces and energy samples.

The energy check uses E squared and the product of H at the two adjacent
half steps. It uses the lossless curl for this product and excludes absorber
memory. This quantity is constant in a closed lossless box. The solver checks
the fields and energy at the start, at the specified interval and at the last
step. A non-finite value, excess energy or an early step limit gives an
incomplete result. Only the specified decrease in energy sets `converged`.
A full time record alone sets only `complete`.

The tests use the first two modes of a 30 by 20 by 14 mm cavity with relative
permittivities of 1 and 4.4. The reflection test uses 1 mm cells and a pulse
at normal incidence or at 30 degrees at the centre frequency. It compares
the probe trace with a trace from a longer box. It divides the spectrum of
the difference by the incident spectrum at eleven frequencies from 0.045
to 0.055 times the vacuum speed divided by the cell length (13.49 to
16.49 GHz). The limit is 1% in amplitude for both 12 and 20 absorber cells.
This test does not establish the reflection level for a board.

## Offline tissue absorption and SAR screening (item 720)

`kr::SarPreScreener::screen` in [sar_prescreen.cpp](../src/sar_prescreen.cpp)
takes a simultaneous portable configuration in [sar_prescreen.hpp](../include/kr/sar_prescreen.hpp).
Every result carries `unvalidated_prescreen_only: true`,
`certification_status: "UNVALIDATED_PRESCREEN_NOT_FOR_REGULATORY_SUBMISSION"`.
Accredited lab SAR testing is mandatory for compliance. No safety determination
follows from an exclusion candidate or a positive margin.

Use the highest conducted on-state power at the antenna feed. The screen adds
the upper tune-up tolerance in dB before converting to mW and applying the
source duty cycle. Specify the minimum separation, including zero for contact.
The portable screen covers 300 to 6000 MHz and 0 to 200 mm. It rejects other
inputs. It supplies no high-frequency power-density estimate.

- [KDB 447498 D01 v06](https://manualzilla.com/doc/5739730/447498-d01-general-rf-exposure-guidance-v06)
  sections 4.3.1 and 4.3.2 use the 5 mm floor, rounded standalone comparison
  and a frequency-dependent increment beyond 50 mm. The sum of unrounded
  power fractions is diagnostic. Simultaneous exclusion uses the sum of
  standalone SAR fractions, then the worst pairwise SPLSR if necessary.
  Supply independent reported SAR for non-excluded radios. The analytical
  estimates for excluded radios never become field results. Supply peak
  coordinates in one frame, using the closest projected feed or centre
  locations for estimates. The screen cannot infer these from body spacing.
- D04 uses the 1 mW and portable Pth routes of
  [47 CFR 1.1307(b)(3)](https://www.law.cornell.edu/cfr/text/47/1.1307).
  Pth uses the larger of ERP and conducted power. The simultaneous Pth
  sum never mixes in 1 mW exclusions. Multiple 1 mW sources require a
  minimum 20 mm gap between radiating structures unless the sum is below
  1 mW. No D01 rounding or distance floor
  applies to D04.
- [RSS-102 issue 6](https://ised-isde.canada.ca/site/spectrum-management-telecommunications/en/devices-and-equipment/radio-equipment-standards/radio-standards-specifications-rss/rss-102-radio-frequency-rf-exposure-compliance-radiocommunication-apparatus-all-frequency-bands)
  section 6.3 uses the larger of conducted power and EIRP. The standalone
  screen interpolates Table 11 in frequency through 5800 MHz and takes the
  lower distance column between entries. Missing gain leaves comparisons
  that require radiated power unresolved. A JSON null means unavailable.
  These screens do not cover implants or controlled-use exceptions.

Each transmitter may borrow a Cartesian internal field grid from a linear
full-wave solution. The caller supplies identifiers for geometry and pose,
and for independent field validation including convergence. These identify
external evidence and do not verify its contents. Use the same feed plane,
frequency and liquid as the solve. The head and body profiles use the
[IEC/IEEE 62209-1528:2020 Table 2 medium](https://device.report/m/e8f1ecd176cd4fd3ce56972f042deab1fc655176688d0fb730b846d70087a310.pdf#page=16).
The separate [KDB 865664 D01 legacy body profile](https://manuals.plus/m/86d6be8259ee6735a34a2b8edb48d48eceb48d774d98dcff3ab6d4b0183e26ae.pdf#page=22)
ends at 5800 MHz. Linear interpolation against log frequency is a modelling
choice. The optional conductivity grid allows varying loss at fixed density
1000 kg/m³. Zero conductivity marks air.

For peak phasors the local SAR is σ times the sum of squared component
magnitudes divided by twice the density. RMS phasors omit the factor of two.
Scale by average to reference conducted power once. Integrate over tissue
mass for absorbed watts. Missing grids yield only `analytical_bound_only`.
An installed pattern cannot supply internal fields.

The numerical search integrates axis-aligned 10 mm and ∛10000 mm cubes over
piecewise constant voxels. Separable line sums include fractional end cells
on either side. Between successive face crossings the integral is multilinear,
so checking their combinations covers all translations, including shifts
towards the interior. A truncated cube never counts as a smaller mass.
Boundary flags record clipping at the hottest cell or rejected air overlaps.
Suppress a mass if it spans fewer than two cells on any axis, no full tissue
cube covers the hottest sample, or its exponential reference check fails.
The [fixtures](../tests/test_sar_prescreen.cpp) also exercise uniform fields
and a refined corner hotspot. They bound numerical integration error on
these examples only. They do not validate a laboratory scan, anatomical
model or regulatory peak search.

Margins subtract the peak in W/kg from the
[FCC 1 g reference](https://www.law.cornell.edu/cfr/text/47/1.1310) of 1.6,
the [ICNIRP 10 g head and torso reference](https://www.icnirp.org/cms/upload/publications/ICNIRPrfgdl2020.pdf)
of 2 or the 10 g extremity reference of 4. Individual grids describe individual
radios. The screen never combines their peaks into a composite field.

## Field kernel comparison (item 546)

Use `run_fdtd` or `run_fdtd_port` for these experiments. The default is the
scalar solver. Set `FdtdOptions::backend` to `FdtdBackend::planes` for CPU
vectors. Arm64 NEON updates two independent sites per pair. The scalar
loop handles a last unpaired site, a wall or a span with absorber history.

On a Mac with an Apple GPU, build with `-DKR_FDTD_METAL=ON` and select
`FdtdBackend::metal`. Metal has no native double type. The shader uses
64-bit integers for binary64 arithmetic. It rounds each operation to the
nearest value and breaks ties toward the even significand. Each group of
64 lanes updates one span. Both magnetic passes finish before the electric
passes start. The host applies the port circuit. The GPU keeps the absorber
history and the compensated voltage and current sums between steps.

Each solve clears the field, history and sum storage before it loads the
initial values. One shared buffer also holds the spans and coefficients.
Count the buffer once in each of the host and device budgets. The peaks
overlap. Transfer counts measure logical reads and writes on shared pages.
An unavailable kernel, device mismatch or memory refusal gives an empty
result and a reason in `FdtdProfile::refusals`. No route uses these kernels.

## Reflection at one port (item 540)

Use `solve_fdtd_port` on a mesh that passed the contact checks. Specify two
conductor indices and the z node for each terminal. The signal terminal
must be above the return. Select a direction along x or y into the board.
Set the reference plane at a node on this axis. List the strip nodes on
the other horizontal axis. Keep the port outside the absorbing layers.
The source measures all paths from this gap. The direction identifies the
board side of the plane. It does not remove a branch behind the plane.
There is no correction for a length of line between the gap and the load.

Each strip must touch both specified conductors. A missing contact, an
extra sheet or an inactive electric edge blocks the strip. If no strip
remains, the solver rejects the port. The edges in each strip carry the
same circuit current. The live strips share the source conductance and
the parallel load admittance in proportion to their dual areas. Use ohms,
henries and farads. Omit the resistance for an open circuit. Set it to
zero for a short circuit. The gap retains its field capacitance.

Set the valid band in Hz. Use only positive frequencies in increasing
order inside this band. The pulse has a Gaussian envelope and a carrier
at the arithmetic centre of the band. The default spectral standard
deviation is half the band width. The time record starts eight time
standard deviations before the peak. The drive stops eight after it.
The solver rejects a band or an upper pulse limit of eight spectral
standard deviations above the carrier that reaches the Nyquist frequency.

The two loss models use the layer data at the band centre. Let D be the
relative permittivity times the loss tangent. The constant conductivity
is the centre angular frequency times the vacuum permittivity times D.
Its effective loss tangent varies as 1/f. The single Debye pole has a
relaxation time equal to the reciprocal of the centre angular frequency.
Subtract D from the specified relative permittivity for the high frequency
limit and add a pole of strength 2D. The solver rejects a limit below one.
This fit matches one material data point. Compare both models over the
specified band before you use a wide sweep. Copper is a perfect conductor.
The calculation excludes skin effect, surface roughness and body loss.
A layer without a loss tangent has zero loss. Check the mesh omissions.

The solver uses the mean of the two electric voltages about the half step.
It solves for the circuit current at that half step. Both Fourier sums use
the same time and the same peak amplitude scale of 2 divided by the step
count. The strip power is half the real part of V times the conjugate of I.
Use the weighted mean voltage and the sum of the currents for the port.
S11 is (V − Z0 I) / (V + Z0 I).

The last three periods at the lower band limit must follow the pulse.
During this interval the strip signal must stay below 1e-8 of its peak
and the stored energy must stay at or below 1e-12 of its peak. The energy
includes the lumped elements and the Debye pole. It excludes absorber
memory. A short record or a failed decay check gives truncated bins.
The solver marks a bin weak if the incident voltage sum after scaling,
times the duration, is at most 1e-6 of the pulse time standard deviation.
It rejects more than 1% excess reflected power on a strip. The port power
balance, total reflected power excess and S11 magnitude excess have a
relative tolerance of 1e-6. No export is available if any bin fails.
Use `write_s1p` for Touchstone in Hz with real and imaginary parts.
Use `json` for the same data with the band, reference resistance and loss model.

The line test uses a 100 mm shorted parallel plate line from 1.6 to
2.4 GHz. It changes the reference to the complex line impedance to
measure attenuation from the round trip. It halves the mesh spacing
on all three axes. The test limit is 5% for attenuation. The small gap
test limits the complex reflection error to 0.01. These tests do not
establish the accuracy of a board model.

## RF matching and reference planes (item 712)

Pass local Touchstone 1.x bytes to `VnaDeembedder::read` with one physical
plane for an antenna or two ordered planes for a fixture or component.
Use an explicit S option line with a real positive reference, RI, MA or DB,
and one complete record per line. The two-port order is 11, 21, 12, 22.
Keep the original sweep with its calibration record. Derived sweeps clear
the raw bytes. The reader checks increasing frequencies and passivity for
arbitrary port excitations. A phase advance flags possible negative group
delay for review. Sparse samples and phase wrapping limit this check.
It cannot establish causality.

Use `extend` only to remove a known one-way delay on a matched lossless line.
For a characterized fixture, `embed` and `remove` use its full scattering
matrix. Reverse the ports explicitly if the physical orientation changes.
For a reciprocal 2× thru made of identical cascaded sections, `half_thru`
takes the ABCD matrix square root. Its overall sign cancels in reflection.
An ambiguous split near minus identity fails. Distinct launches need separate
characterization. For one-port calibration, `osl` solves the three-term error
model with ideal open, short and matched load standards. The transfers
require identical grids and reference resistances. Reject weak tracking
or an unstable inverse and compare a held-out repeat with `agrees` using
the measured uncertainty in complex reflection.

Give `RfMatchingSynthesizer` the de-embedded impedances or simulated loads
in ohms. Each frequency and host state uses the same parts, ordered from
antenna to source. Supply actual sites and the return net to constrain the
ladder. Without sites the search generates provisional references.
An explicit small stock list takes precedence and is searched exhaustively.
Otherwise both L orientations and Pi and T networks start from analytical
reactance solutions at up to nine sample positions. A bounded pattern search
refines the values against all samples. E24 and E96 try the nearest values
and both neighbors jointly before and after refinement. This search can
miss a global optimum. No feasible candidate yields an empty optional.

Specify Q and self-resonant frequency for each generated part family.
Infinite values enable ideal controls. A measured stock part uses its
complete two-port at exact sample frequencies in place of the RLC model.
For a shunt, port two terminates in the site's return inductance.
The pad capacitance belongs at the source-facing node and must be zero
when the model includes the lands. Operating frequency must stay below
70% of self-resonance. Tolerance trials perturb measured parts with a
series reactance delta. They hold measured loss and other parasitics fixed.
Equal named tolerance groups share a draw across all sites and frequencies.
The report separates uniform seeded trial yield from endpoint failures.
Worst reflection and loss include nominal, corners and trials.

Each `SmithChartTrace` gives the bare point and every subsequent impedance
and power-wave reflection relative to the source. The ladder propagates
voltage and current back from a unit load current. Dividing real load power
by available source power gives transducer gain. The loss in dB includes
mismatch. The score adds worst reflected power to worst undelivered power.
The worst gain must meet the requested floor and equal or exceed the bare
load's worst gain. These quantities say nothing about radiation efficiency.
`patch_json()` stages schematic values, board connections and fitted BOM
entries together by reference. The caller reviews and applies the patch.
The library writes no project files.

## Board input checks (item 164)

Use `read_dsn_input` or `read_kicad_input` with the source name and the original
bytes. `BoardInput` keeps the parsed records. Use `reference_pads()` to compare
physical pads in a repeatable order. Equal pad numbers and positions do not
identify a pad. Compare the layers, net, part and source ID too. Keep the
source frame when you compare positions. DSN uses Y up and KiCad uses Y down.

Version 1 stores the source SHA-256, units, precision and scope in `Board::input`.
Keep each supplement's source, hash and scope in `supplements` after you apply it.
A supplement entry alone cannot clear an issue. Keep the original record for
each rule, its scope and its order. The DSN reader applies the board rules and
then the class rules. An unsupported constraint blocks routing even if the
reader can apply another constraint in the same rule. A `default_smd` typed
clearance passes only when the untyped clearance is at least as large. A DSN
via whose encoded drill exceeds its pad diameter blocks connectivity and
routing with `input.spans`. The normal DSN defaults still apply when the file
omits units, width or clearance. A board without a through via can still use
one layer per connection.

Call `eligibility` for the requested operation. A missing map entry means
absent. Unknown and unsupported values have separate states. The result lists
the affected objects in a stable order. Use `refusal_code` for the code.

| Operation | Required input |
| --- | --- |
| Inspection | A supported model version. The source records can be incomplete. |
| Connectivity | Units, layers, geometry, net identity, spans and actual copper fills. |
| Thermal | The connectivity facts, the outline and material data. |
| Routing | Units, layers, geometry, net identity, spans, outline, locks and applicable rules. |

A DSN plane boundary and its windows do not establish the actual fill. A
standalone native PCB retains its stack, fields, fitted state, drill details,
locks and zones in `KiCadPcb` and its syntax tree. It does not supply a routing
projection or project rules. Use the existing native analysis consumers with
the typed PCB. Check eligibility before the requested operation. The check
does not certify clearance or physical connectivity. The verifier and the
connectivity tests still do that work.

The router checks imported boards before it starts. The session writer checks
again before it writes copper. The low-level DSN reader still reports missing
pin references separately. It never claims complete routing for a missing pin.
Synthetic boards have no input record.

### Altium Designer reader (item 165)

Use `read_altium_input`, `read_altium_project_input` or `read_altium_project_file`
to load binary `.PcbDoc` files directly without Altium or KiCad. The clean-room
Compound File Binary (CFB) decoder checks the header, FAT, DIFAT, MiniFAT,
directory graph and `FileHeader` version before it decodes board streams.

The reader applies Altium internal units (`10,000` units = `1 mil` = `25.4 um`),
board origin, pad rotation and bottom-layer mirroring once. All geometry uses
Y-up micrometres in the board frame and populates canonical `reference_pads()`.
`AltiumBoard` preserves per-layer pad geometry, custom shapes, plated and
unplated holes and slots, stack plies and thermal properties, outlines, cutouts,
tracks, arcs, vias, split planes, keepouts, locks, component fields and variant
fitted state. Polygon boundaries in `Polygons6` stay separate from actual poured
copper regions and voids in `Regions6`; an unpoured boundary blocks connectivity
with `input.fills`. Enabled rules sort by priority (`1` is highest), and an
unsupported rule scope or kind blocks routing with `preflight.rules` while
inspection stays available. Optional `.PrjPcb` loading refuses ambiguous
multi-board projects unless one board is named explicitly, confines relative and
symlink paths inside the selected project directory, and applies variant fitted,
not-fitted and alternate-part overrides.

Check each container member with `InputBudget` before allocation. Charge the
expanded size and compare it with the actual size. Check the reference graph
before expansion. The limits are 256 MiB of input, 65,536 members and four
million primitives. A reader must also bound the object copies it makes.
Reject invalid coordinates and truncated containers before returning a model.

## EAGLE XML board reader (item 492)

`detect_board_format` checks the XML root before it uses the file extension.
`read_eagle_input` requires one board in the `drawing` element. The parser limits XML depth, attributes and package expansion.
It has no external resource resolver. `EagleInput` keeps the source layer numbers, local package references, transforms, drills and rule parameters.

EAGLE rotates a part before reflection. The reader reverses the angle for the mirror-first `Transform`.

The reader joins straight Dimension wires into one closed outline. Edge keepouts enforce the source clearance even with a lower router option.
The reader supplies no new via template. A partial via needs drill pair rules before the router can reuse it.
The report lists each loss from `InputFacts` with its source object. See the [supported rules](CROSS_FORMAT.md#eagle-xml-boards).

## Native Cadence Allegro board reader (item 166)

Use `read_allegro_input` or `read_allegro_file` to read native Cadence Allegro
binary `.brd` files without Cadence or KiCad. `detect_brd_dialect` identifies
the format from the file bytes, not from the extension. It rejects EAGLE XML
(`.brd` starting with `<?xml` or `<eagle`), legacy EAGLE binary (`0x10` section
header), Extracta text passed as a primary `.brd` file, and unknown binaries
with Item 164 refusal diagnostics and zero copper output.

Supported Allegro database revisions are listed in `supported_allegro_revisions()`:
`0x00130000` (16.0), `0x00130400` (16.2), `0x00130C00` (16.3), `0x00131000` (16.5),
`0x00131500` (16.6), `0x00140400` (17.2), `0x00140E00` (17.4), `0x00141500` (22.1),
and `0x00141800` (23.1), in little-endian or big-endian byte order. Unsupported
revisions, corrupt object pointers, cyclic chains, and copper stacks above
`kMaxAllegroCopperLayers` (32) fail closed without partial copper, stack synthesis,
or layer truncation.

`AllegroInput` stores `Board` with `Board::input` facts beside the full native
`AllegroBoard` records (units, precision, origin, cross-section plies, padstacks
with regular/thermal/antipad layers, plated and unplated holes and routed slots,
through/blind/buried/micro via spans, shapes with voids, routed `CLINE` tracks and
arcs, `FIXED` flags, constraint sets, and component attributes). Missing outlines
or unresolved external `.dcfx` constraint references keep inspection readable and
block routing before any copper output.

Use `parse_allegro_extracta` and `apply_allegro_extracta_supplement` to reconcile
an optional Extracta ASCII/tabular report (`J!`/`A!`/`S!`) against a decoded
native `.brd` model. Supplements are recorded in `Board::input->supplements` only
after application, never replace native `.brd` decoding, and report every conflict
as an `InputIssue`.

## EasyEDA Standard reader (item 493)

`include/kr/easyeda_reader.hpp` and `src/easyeda_reader.cpp` read local EasyEDA Standard PCB JSON
files (`head.docType == "3"`) with zero network access.

- **Document check before conversion.** `identify_easyeda_document` parses the header strictly
  before any geometry conversion. It rejects EasyEDA Pro `.epro` ZIP archives, EasyEDA Pro JSON,
  EasyEDA schematic documents (`docType` `"1"`, `"2"`, `"5"`), footprint libraries (`docType` `"4"`,
  `"6"`), and malformed JSON with explicit `InputFacts` refusals and zero copper.
- **Local geometry and coordinates.** Coordinates use the exact EasyEDA Standard `10 mil`
  (`254.0 um`) scale with `canvas` origin subtraction and Y-down to Y-up board conversion. Active
  copper layers map `1 -> F.Cu`, configured `21..52 -> In1.Cu..In32.Cu` (preserving plane flags),
  `2 -> B.Cu`, `10 -> Edge.Cuts`, and `11 -> Multi-Layer`. Local embedded `LIB` packages resolve
  front and back components, pad shapes, plated and unplated slotted holes (`Board::pad_clearances`),
  `HOLE`, `TRACK`, `ARC` (chorded within `kArcChordErrorUm`), `VIA`, `COPPERAREA` pours, and
  `SOLIDREGION` plane cutouts (`Plane::windows`) and board cutouts (`Board::cutouts`).
- **Offline loss reporting and inspection-only safety.** The reader never fetches remote libraries.
  An unresolved remote library reference stays in `EasyEdaBoard::components` (`resolved = false`)
  and `EasyEdaBoard::unresolved_parts` and never vanishes silently. Unknown shape commands and
  missing or unsupported design rules (`DRCRULE`) are recorded explicitly and block routing and
  `.ses` export (`ses.inspection_only` / `ses.unsupported_constraint`) while permitting inspection
  until the common Item 164 contract confirms routing eligibility.

## EasyEDA Pro reader (item 618)

`read_easyeda_pro_input` reads bytes in memory. The public [V2 specification](https://github.com/easyeda/easyeda-file-format-v2)
and [V3 specification](https://github.com/easyeda/easyeda-file-format) define the two record layouts.
The tests use synthetic projects. No project reference opens a file or a network connection.

- A V2 `.epro` ZIP holds positional arrays in PCB and footprint documents with format version 1.6.
  A V3 `.epro2` ZIP contains document logs. A standalone log can also be read from an
  `.eprj2` or `.eprj3` file. The native SQLite database requires a log export.
  The reader requires one live PCB and rejects later timestamped headers because the
  coordinate scale and conflict rules differ.
- The ZIP reader checks paths, sizes and checksums before it returns bytes. Limits are 16 MiB
  per archive, 256 members, 8 MiB per member and 32 MiB after decompression. The project
  allows 100,000 rows of up to 256 KiB each. The caller can set a lower input budget.
- For each V3 document, record type and ID, the highest ticket wins. On a tie, the smaller
  client ID wins. Apply record and document deletions after revision selection.
- Coordinates use 254 micrometres per unit. The display unit does not change this scale.
  The reader places local footprint pads, mirrors back parts, maps pad nets, keeps slotted
  holes and converts arc tracks to chords. A pour boundary is separate from its fill.
- `EasyEdaProBoard::audit` identifies exact, approximated, preserved but uneditable and
  unsupported records. All current imports permit inspection only. Rule data is retained
  without assuming its scope, defaults or precedence. A missing rule never enables routing.

## Local Gerber view (item 411)

`src/gerber_view.cpp` reads a plot folder or a release package. It checks the file sizes and SHA-256 values in the release manifest.
`src/gerber_zip.hpp` reads stored and Deflate entries in memory. It checks both ZIP headers, the expansion limits and the CRC.
No archive entry becomes a disk path.

The inspector checks the commands before it calls the Gerber and Excellon readers.
It limits the work by command and geometry counts. The standard JSON audit keeps its original limits.
The page draws dark and clear shapes in sequence on a separate canvas for each layer.
The view transform and its inverse use plot coordinates in micrometers.
Only numeric geometry enters the script. The page shows input names and audit labels as text.
The browser makes no network requests.

## Solder process audit (item 608)

`include/kr/dfa_solder_audit.hpp` and `src/dfa_solder_audit.cpp` provide
`kr::dfa::audit_solder`. Give it the artwork for one face in micrometres and a local
process profile. Supply the actual land, mask opening and body polygons in board
coordinates. List all fitted two-terminal passives to check, their connected copper
and via centres, and each separate paste window. Use the final openings after plot
operations. Each process value needs a source and a calendar date. Omit unknown
values. An incomplete check gives a reason and retains any known warnings.

- The web check subtracts the registration tolerance at each opening edge. It gives
  the limiting pair and each failing pair. Exposure and encroachment use one
  relative shift between the mask and copper. The distance tests include cutouts.
- Each straight-wall window uses its own area, perimeter, minimum caliper width
  and local thickness. A step at the window makes its ratios unknown. Only the
  paste coverage check adds the areas of disjoint windows on a land.
- The check for 0201, 0402 and 0603 parts extends the track entry check in item 266.
  It measures the union of contact intervals on each land perimeter. It compares
  plane contact, thermal spokes, vias in the land and the permitted perimeter difference.
- On the wave side, each body casts a shadow downstream. Its length equals the body
  height divided by the tangent of the specified elevation angle.

`solder_json` and `solder_html` report the inputs, measurements and assembly risks.
The audit runs offline and does not run during routing.

## Routed signal integrity checks (item 743)

Set `BoardAuditOptions::si.routed` to the `SiRules` for the constrained paths.
Call `audit_board`. The electrical results do not change the board grade or
the clearance limits. The JSON report gives the electrical screen
in `signal_integrity.routed`. Check its status separately. A missing reference
fill, stack, load or edge time gives an `unassessed` result with a reason.

Use one `LocalClearance` worker per document. Pass the snapshot and the rules
for the same revision to `check(snapshot, mode, &rules)`. Advance the revision
for each edit, refill, stack change and undo. Discard a report if the document
revision changes.
The worker uses the same copper for local clearance and all
constrained paths. This includes both sets of neighbours after a move and
each return path after a refill. The live process check uses the same screen
for a draft in `LiveProcessBoard::routed`.

The screen follows each path from the driver to the load. It reports the
impedance on each side of a step and the signed reflection coefficient.
A parallel run gives an upper bound for near-end coupling on matched lines.
The bound uses the aggressor edge time when the path delay is available.
The geometry sweep skips the field solver. These estimates cannot certify
a design. See `tests/test_routed_si_checks.cpp`.

## Live process checks (item 655)

`include/kr/live_process_rules.hpp` and `src/live_process_rules.cpp` define
`kr::LiveProcessChecker`. Give one worker the unsaved snapshots of one document.
Call `begin` with an increasing revision for each edit, including undo. While
`current()` is null the view must show pending. Only `settle` for the requested
revision can publish findings. Invalid geometry or missing passive terminals
leave the check pending. Discard a `preview` to cancel a drag.

Give each pad, via, copper piece, ink stroke, paste window, body and courtyard
a stable ID per face. Use micrometres and the same local transform for all
parts of a footprint. Mirroring also changes face. Supply the actual mask
openings, with no opening for a tented via. The extra mask expansion applies
to all supplied openings. Registration consumes two tolerances between
openings and one against ink or copper. Strokes of one label share an owner.
The passive check uses item 608 to measure same-net copper contacts. Unequal
via counts or one-sided plane or spoke contact give a thermal warning.
A perimeter difference over the configured limit flags tombstoning risk.

The worker compares local geometry, poses and attributes and removes the
affected markers. During a drag it searches the settled index and a second
index of just the replacements, skipping superseded IDs. Body bounds include
the swept wave shadow and both passive terminals. Old and new bounds locate
parts affected by a moving heat sink. Changed rules, outline or an unknown
dependency (`begin(revision, false)`) require a full check. Reports include
sorted markers, additions and removals. Marker coordinates and deficits use
nanometres. `tests/test_live_process_rules.cpp` compares the complete marker
set and both differences with `complete_process_rules`, which visits every
pair without the index.

## Live routing checks for fabrication, assembly and test (item 880)

`include/kr/live_dfx_engine.hpp` and `src/live_dfx_engine.cpp` define
`kr::dfx::LiveEngine`. Use one engine for each open board and rule set.
Supply the full scene on the first call to `refresh`. Send each subsequent
canvas edit as one `Transaction`. Include all changed parts of a footprint
in the same transaction. Use `put` for additions and replacements. Use
`erase` for deletions. Send the inverse edit for undo. Do not reuse an ID
for another part. A failed check leaves the last report in place.

Use board coordinates in micrometres. Use one ID for each solid on each
physical layer. Give the legend, mask openings, lands and holes on one
face the same layer key. Split through features across their layers.
Supply the final mask openings after expansion. Supply ink strokes as
capsules. Supply the access envelope of each ICT or flying probe. Set
`probe_target` to the ID of its own land. The checker tests other lands,
holes, vias, probes and bodies above the height limit.

The checker tests acute same-net track junctions and inward copper corners.
It checks narrow strokes, copper necks, same-net etch gaps and mask webs.
Touching or overlapping mask openings also fail. Ink must clear lands,
vias and holes. A thermal needs the specified number of usable spokes.
Use one of these two inputs for each thermal connection.

- Supply a `Zone` polygon with its cutouts and resolved relief settings.
  Clip the zone to the board first. Supply convex pads and separate drills.
  Mark solid connections with `solid_pad`. The checker uses item 848 to
  count spokes on the current copper. It includes a count of zero for a
  thermal land in the zone. A zone edit checks all its lands. A local
  edit checks nearby lands. The search includes both sides of a possible
  spoke pair, the minimum copper width and the clearance.
- Supply a `Thermal` land with explicit bridge capsules for other patterns.
  Start each centreline in the land. End it in the plane. Foreign copper
  and holes reduce the available width of a bridge.

The live index uses 1 mm tiles. An edit searches the old and new bounds
with the largest applicable rule distance. A feature that spans more
than 4096 tiles uses a separate list. A query of this size scans the
scene. Large pours and large edits can take longer than a local drag.
The checker returns a sorted report after all workers finish.
`full_dfx` checks all pairs and complete pours without the index.

Each finding gives the witness in `x_mm()`, `y_mm()` and `layer`.
Use `citation()` for the rule label. Use `jump_mm()` for a 1 mm square
around the witness. Call `suppress` or `restore` with a current finding.
Filter `suppressed` findings in the view. The complete report retains
them for comparison. A change to the feature or its local thermal
obstacles cancels the suppression. A deleted finding loses its suppression.

Use simple polygons, circles and straight capsules. Only zones accept
polygon cutouts. Keep coordinates within 1500 mm of each axis. Use
dimensions that item 848 accepts after rounding to nanometres. The native
zone path uses four axial spokes. Supply explicit bridges for other
directions. The engine does not read saved fills or infer a probe plan.
It does not change the board. Run KiCad DRC before release.

`tests/test_live_dfx_engine.cpp` checks edit sequences, suppression,
witnesses, worker hashes and local refresh times.
`tests/test_live_dfx_kicad.cpp` compares the control and edited boards
with KiCad 10.0.9. Run the optional Catch2 case with `[live_dfx_kicad]`.
The test sets the probe envelope to the test pad size. It uses the same
clearance as the KiCad copper check. KiCad does not test probe access.

## Compensated paste tooling (item 680)

`include/kr/stencil_tooling.hpp` and `src/stencil_tooling.cpp` provide
`kr::StencilToolingGenerator::generate`. Give it a native board with its parsed pad
records and a reviewed process specification, including its revision and foil thickness.
All positions use the native board frame in micrometres. The generator selects pads by
paste layer, applies inherited margins, then looks up the library ID and pad number.
A face-specific exception keyed by footprint and pad indices takes precedence.
Unmatched pads keep their original openings. Use an explicit pin-in-paste exception to
add an opening on a drilled terminal without a paste layer. Specify a coverage ceiling
above one to permit overprinting.

The process selects passive inner-edge pullbacks, window panes, rounded leads, balls,
anchors or barrel fill. A pane that would print into a via drill is removed and the
remaining panes share its area within the web and pullback limits. Barrel fill uses a
round hole and pin, board thickness and the paste metal volume fraction. It excludes
fillet volume. A custom pad needs a single solid polygon containing its anchor.
Unsupported paste graphics and ambiguous geometry block output.

For straight walls the area ratio is open area divided by perimeter times foil thickness.
Aspect uses the minimum caliper width. The default area floor is 0.66, or 0.60 for a
nano-coated foil. The powder check allows five particles across, using 45, 38 and 25 µm
for types 3, 4 and 5. These process assumptions need review by the stencil supplier.
Step edges must clear lands, source openings and plotted openings by at least 3 mm.
Either neighbour can tighten the process web. The pane web applies within one pad.

The two X2 plots use circle flashes and closed regions on a 1 nm grid. Rounded paths
use chords with at most 0.02 µm sagitta before rounding. The Gerber reader checks each
opening in plot order. The generator checks release, coverage, webs and clearances on
the returned geometry. Either face failing withholds both plots. The JSON report maps
each face's zero-based plot indices to the source pads, compares volumes at the same
local thickness and gives a uniform foil ceiling from the release ratios.
`tests/test_stencil_tooling.cpp` exercises both faces, blocked panes, mirrored passives,
stepped foil, barrel fill and the refusal cases.

## Reuse of a stencil and a fixed test fixture (item 990)

`include/kr/tooling_fixture_replay.hpp` and `src/tooling_fixture_replay.cpp` provide two
independent checks. Both use the native board axes in micrometres. Each check rotates the
tool about the origin in steps of 90 degrees. It then adds one offset to the entire tool.
Give the permitted angles and the translation tolerance on each board axis. Give zero
explicitly for an axis with no error. Missing data blocks reuse.

Use `replay_foil` for one face. Supply the existing foil thickness, at least two distinct
fiducials, their alignment limits and all permitted machine offsets. Identify each opening
by its site and net. Give the minimum fraction of that opening that must print on its land.
List all revised lands, including unprinted and unfitted pads. Include all paste keepouts.
Use exact axis-aligned rectangles for this check. Do not substitute bounding boxes for
curved or cut-out openings or lands.

For each angle, the check tries the offsets in input order. Every fiducial and opening
must pass at the same setting. The overlap area is the product of two interval overlaps.
Each span has its minimum at one end of the error interval. Thus the four corners give
the minimum area. For each other pad and keepout, the check brings the two centres as
close as the tolerance permits on each axis. This gives the maximum area, even inside
the error box. Any positive deposit there blocks reuse.

Use `replay_fixture` with the original and revised ICT programs. Give the fixed plate
offset, gap and vertical tolerance. Supply each probe's free reach, stroke limits and
radii. The original pin sets the drill position. The revised contact sets the target.
Give the radius of a solid exposed copper disc at that contact. Exclude holes and mask.
The complete tip must stay on the disc at all four corners. Test both limits of the
plate gap. Supply a complete list of fitted parts with their heights and body bounds.
The check assumes a full plate on each probed face. It uses the full probe body radius
down to the board. These assumptions can reject a tool with a recess or a tapered probe.

Each original step must remain at its index with the same limits, sites, nets, references,
guards, pins and switched channels. Contact list order can change. The check does not
run the equipment. Each decision gives a valid setup or a reason for refusal. If all
setups fail, the first one that passed the most consecutive openings or pins supplies
the failure location and error. `tests/test_tooling_fixture_replay.cpp` covers incompatible
offsets, interior deposits, tolerance limits, rotated revisions and changes to the test program.

## Mask and paste openings (item 446)

`src/aperture_check.cpp` and `src/aperture_check.hpp` compare the native board with four X2 plots.
The check reads each pad and its source expression together.
KiCad stores the back pad in its final orientation. The check rotates the local offset once.
It reverses Y for the Gerber operations and again for the report.
Each margin and ratio has its own order of precedence. A pad value of zero overrides an inherited value.
Pads without copper keep their specified dimensions.
The via protection resolver supplies the tent state on each face.
Via covering alone does not close a mask opening.

The command check in `src/gerber_view.cpp` rejects unsupported plot commands.
For the aperture check and the HTML view, the reader checks each macro primitive after it calculates the parameters.
An invalid clear primitive makes the image incomplete, even if a valid dark primitive precedes it.
The planar arrangement in `src/gerber_reader.cpp` resolves the dark and clear operations in file order.
For a negative mask file, the dark image gives the openings.
The check subtracts each complete image from the other. It does not convert the images to copper or use connectivity labels.
The [user guide](USER_GUIDE.md#check-mask-and-paste-openings) gives the precision and the limits.

### Independent mask and stencil artwork (item 702)

`include/kr/non_pad_aperture_verify.hpp` and `src/non_pad_aperture_verify.cpp` provide
`verify_non_pad_apertures` as a read-only library check. The caller supplies a native board
and the four X2 file contents by layer name. Each file sets its own precision (five or six
decimal places in mm). The boundary allowance is two plot units plus 0.003 µm.
Callers can tighten it with `max_tolerance_um`. The command-line check above keeps its existing scope.

The outline reader supplies the points of board and footprint graphics. Back-side coordinates
already include the mirror. The check applies the footprint rotation and translation once,
then combines fills and round-ended strokes with pad and via openings on the same face.
Only pads with copper inherit margins. The planar arrangement resolves each union before
subtraction, so a surviving pad can hide part of a deleted drawing. Differences report missing
or extra area and bounds in board micrometres, Y down. A missing area names only sources
that cover it. Unsupported drawings, ambiguous transforms, custom, trapezoidal or
chamfered pads and unsupported plot commands leave their layer unknown.

Optional process limits check the gap between separate mask openings, clearance to copper
the caller identifies as protected, and the ratio of paste area to stencil wall area.
These findings are separate from plot agreement. The check creates no electrical objects.
`tests/test_non_pad_aperture_verify.cpp` compares live plots at both precisions.

## Inner rings and controlled-depth drills

Run these commands on a saved board with filled zones. Use a new name for each output.

```text
kr_backdrill --suppress-unused-pads BOARD OUTPUT [--keep-layer LAYER] [--anchor UUID]
kr_backdrill --plan BOARD DIRECTORY MAX_STUB OVERSIZE REGISTRATION DEPTH_TOL POINT_HEIGHT
kr_backdrill --verify BOARD DIRECTORY MAX_STUB OVERSIZE REGISTRATION DEPTH_TOL POINT_HEIGHT
```

Repeat the retention options for each required layer and each via, pad or footprint anchor.
The command sets the native conditional ring controls on through vias and plated pins.
It keeps both end rings, checks tracks and arcs, and records filled plane contacts in
`zone_layer_connections`. It keeps the full stack on locked items, test and mechanical
anchors, and where a required ring has no contact. A refill can clear a zone override
that has no contact. The command checks the pad connectivity partitions in both directions.
Run KiCad DRC with a zone refill on the result. The live test checks the rings before
and after KiCad saves the refill.

Supply all five process dimensions in whole micrometres. Oversize is the increase in
drill diameter. Registration is the maximum lateral error. Point height is the axial
distance from the full tool diameter to its tip. Depth starts at the outer copper surface
of the entry face. For each through via, the minimum tip depth is the distance to the
first contact centre minus the maximum stub, plus point height and depth tolerance.
The tip at maximum depth must stop strictly before the near surface of the first foil
with a contact or copper in the swept circle. That circle includes registration error.
The command refuses missing stack data, unknown copper, custom pad stacks and empty
depth intervals. It does not plan a second cut on a barrel with an existing backdrill.

The review table `schedule.csv` lists one row per hit. Each Excellon file contains one
face, one diameter and one common depth interval. Coordinates use the board origin,
positive Y up, with no mirror on the bottom. The face and selected point depth are
review comments. The operator must set them on the machine. To check a return, use
the same board and process and a directory with only the returned drill files and
the optional original table. The verifier regenerates the schedule. It accepts the
emitted absolute metric format, either line ending and any hit order. A different
face, depth, tool, mode, coordinate or hit count stops the check.

## Gerber and drill reader (item 167)

`include/kr/gerber_reader.hpp` and `src/gerber_reader.cpp` read RS-274X copper and
profile layers (with Gerber X2/X3 `%TF`, `%TA`, `%TO`, `%TD` attributes), Ucamco `.gbrjob`
or versioned explicit manifest files (`manifest_version: 1`), and XNC / Excellon drill
files without KiCad.

- **Units and primitives.** The reader resolves `%MOMM`/`%MOIN`, `%FSLA`/`%FSTA`,
  standard apertures (`C`, `R`, `O`, `P` with optional holes), aperture macros (`%AM`
  expressions and exposure `1`/`0` primitives), flashes (`D03`), linear and circular
  draws/arcs (`G01`/`G02`/`G03`, `G74`/`G75`), regions (`G36`..`G37`), step-and-repeat
  (`%SR`), and ordered aperture transforms (`%LS`, `%LM`, `%LR`, `%LP`). Excellon drills
  support `METRIC`/`INCH`, `LZ`/`TZ`, explicit decimal coordinates, `FILE_FORMAT`,
  `G85` and `M15`/`G01`/`M16` routed slots, PTH/NPTH plating, and blind/buried copper spans.
- **Surviving copper and connectivity.** For each copper layer, a 2D planar arrangement
  evaluates ordered dark-minus-clear operations to extract exact surviving copper islands
  (outer boundary and clear interior holes). Before joining copper across layers through
  plated drills or slots, the reader verifies file registration (`SameCoordinates`,
  declared origins, profile bounds, and copper contact on spanned layers). Unplated holes
  never join layers. Partial-span drills join only their spanned copper layers.
- **Safety and eligibility.** Plotted copper is always treated as fixed copper. The reader
  never infers a board outline from a copper bounding box, never resolves contradictory
  X2/X3 net labels by majority vote, and never accepts missing required drill files.
  Artwork-only packages stay readable for `InputOperation::Inspect` (reporting islands,
  holes, connected groups, and attribute conflicts), while `Connectivity` and `Route` are
  refused with Item 164 codes. A complete supplemented package (`GerberDesignSupplement`)
  with independent design nets, terminals, outline, keepouts, and routing rules reconciles
  under Item 164 and routes through `GridRouter` with plotted copper untouched.
- **Fabrication-output connectivity check (item 147).** `build_gerber_physical_connectivity`
  and `gerber_inspect_json` (invoked by `hyperroute --inspect-gerber PATH [--report out.json]`)
  export surviving dark-minus-clear copper islands, per-hole plated barrel contacts, physical
  connected groups, registration diagnostics and X2/X3 attribute conflicts as versioned JSON
  without loading any design netlist. `tools/fab_output_check.py` plots Gerber and Excellon
  drill outputs with `kicad-cli` (or reads a pre-plotted directory), reconstructs physical
  islands first, then loads Item 107's IPC-D-356 netlist to report opens, shorts, unmatched
  test points, missing plated drills, X2/X3 label mismatches and an optional second-opinion
  verdict from `klayout` or `pcb-rnd`.
- **[Offline release jobsets](RELEASE_JOBSET.md) (item 605).** `tools/release_jobset.py` checks the pinned project files,
  runs the declared jobs in dependency order and publishes a verified ZIP and its SHA-256 manifest in one directory rename.
  The verifier reads the release without running project commands.
- **[Output Job and Drawing Studio](RELEASE_JOBSET.md#output-job-and-drawing-studio) (item 868).**
  `src/gui_output_job_panel.hpp` and `src/gui_output_job_panel.cpp` add the editor to the order window.
  `include/kr/gui_output_job_studio.hpp` and `src/workbench_output_job_studio.cpp` store the pipeline,
  bind sheets to the PCB and draw the 3D views. `src/gui_png.hpp` and `src/gui_png.cpp` also supply
  the stored zlib blocks for the PDF attachment.
  `include/kr/output_job_controller.hpp` and `src/output_job_controller.cpp` keep the drawing history.
  They bind the same template for preview and release. `tools/hrjob.cpp` builds the local `kr_hrjob` renderer.
  `tools/hrjob_assembly_3d.py` maps the pipeline to release jobs and prepares the approval directory.
  The runner checks the saved PCB and schematic before it writes fitted files.
  The 3D views use package envelopes. Do not use them for clearance checks.
  `tests/test_output_job_controller.cpp` and `tests/python/test_hrjob.py` check the editor and the release.
- **Intelligent manufacturing packages (item 606).** Run
  `python tools/verify_mfg_package.py export BOARD OUTPUT`. Use a new path. Use
  `.xml` for IPC-2581 Revision C, `.zip` for an ODB++ archive, or a directory
  name for an ODB++ job. Replace `export` with `verify` to check a saved package.
  The tool runs offline. It does not change routing or issue a release certificate.
  `tools/mfg_board.py` uses the native S-expression reader. It keeps integer nm
  coordinates, changes the sign of Y and calculates arc centres with integer
  arithmetic. Use one closed outline, an explicit copper, dielectric and mask
  stack, circular or rectangular pads, round drills, orthogonal part rotations
  and filled polygon zones. Use the fitted board for the selected variant.
  The DNP flag sets the fitted quantity to zero. The board property
  `Impedance_USB_P_USB_N` with value `90 ohm` specifies the target for that pair.
  The tool does not infer a variant, a fill, a stack or a rule from a project file.
  It rejects unsupported features such as slots, custom pads and cutouts.
  `tools/mfg_ipc.py` writes the layer and material specifications, pad stacks,
  profile, BOM, parts, logical nets and physical features. The history uses a
  fixed epoch. The package outline is the land envelope. `tools/mfg_odb.py`
  links EDA subnets to layer features and component pins. The ODB++ job requires
  `user/stackup.json` for the laminate properties, finish and electrical intent.
  A reader that ignores this extension cannot verify the stack.
  `tools/verify_mfg_package.py` reads the records back, compares the net and
  feature counts and geometry with the board and checks plated wall contact
  with the integer predicate from item 506. This is a transfer check. It does
  not certify the design against a schematic. The closed profile also compares
  XML elements and attributes or ODB++ files with the canonical output.
  It refuses unknown records and XML declarations that can define entities.
  The size limit is 16 MB, including the expanded data in a ZIP file.
  Use `cross-check` for the common data in KiCad 10.0.9 exports (millimetres,
  precision 6, revision C or a ZIP file). This checks the layer order, copper,
  pads, drill spans, part positions, population and pin nets. It cannot
  approve release. External files can use different outlines, metadata and
  laminate records. Run `tests/python/test_mfg_package.py` for both live exports.
- **Release package (item 270).** `tools/release_manifest.py` reads the board file and the exported
  files without `pcbnew`. It has no table of what a format can carry. It looks for each special
  feature of the board (drill class, via protection, backdrill, stackup value, assembly variant) in
  the files, at its position, and gives a lost feature a code. `fab_output_check.py --write-package`
  exports to a temporary folder and copies the package only if you accepted each loss and the
  connectivity and agreement checks pass. `release-manifest.json` has sorted keys, SHA-256 digests
  and no time or path, so the same files give the same bytes. `--package` checks the files against
  the manifest and against each other: layer count, revision, purpose, outline and drill tools. The
  IPC-D-356 netlist gives an independent diameter for each hole.
- **Exported board outline (item 272).** The Gerber reader keeps each profile draw before it
  divides arcs into chords or joins nearby endpoints. In the inspection JSON, each row of
  `profile_draws_um` gives the start and end coordinates. An arc adds the centre coordinates
  and direction (+1 for counterclockwise, -1 for clockwise). `tools/fab_outline.py` checks
  endpoint connections, intersections and containment. It reads board and footprint edges
  with `kicad_noswig.py` and uses the drill origin and positive Y up. It compares the outer
  loops separately. Each plot cutout must match a different board cutout. If two cutouts
  can use the same match, the tool searches for a path that lets it reassign earlier matches.
  For each pair, it checks both directions. It divides each edge where it meets the boundary
  of a 1 um band around a reference edge. It checks the endpoints and one point in each
  interval. The package check
  uses the board draws in `board.outline_draws_um` of the version 2 release manifest.
- **Second netlist checker (item 310).** `tools/netlist_check.py` plots a board to Gerber and drill
  files, extracts the copper nets with KLayout's Python module (no display) and finds the extracted
  net at each pad, track, via and zone fill. It compares each open and each short with the KiCad DRC
  report by item, and gives a cause for each known difference. It uses `tools/kicad_noswig.py` for
  the netlist and `tools/fab_output_check.py` for the plots. It exits 1 on a difference without a
  cause and 2 when it could not check a board. `.github/workflows/netlist-gate.yml` runs it on the
  29 routed boards each week and is not a required check.

- **Private save check (item 449).** `tools/project_save_check.py` reads the project with `tools/kicad_noswig.py`.
  It compares the source with an optional candidate before KiCad saves each file in a temporary directory.
  After reload, it compares each object by file and UUID. The check includes instance paths, units, aliases and duplicate pad numbers.

  The library identity includes the relative file name and its SHA-256 digest. A change anywhere in that file stops the check.
  KiCad exports each named symbol and footprint from the private libraries to a separate directory.
  The check requires a successful command and a nonempty SVG file.

  `check_save` returns the report and the project bytes only on success. On refusal, it returns the report and `None`.

- **Project libraries (item 602).** `tools/library_identity.py` validates the UUID graph in
  `kr_library.json` and walks both revisions to report the affected devices and instances.
  `tools/library_snapshot.py` extends the private save reader. It checks graphic pins, gates,
  order codes, cached symbols and physical pads. It follows model includes and records SHA-256
  digests in a project-local revision. A new revision becomes active with one atomic change
  to `CURRENT` after verification and explicit approval. The previous revision stays available.
  `tools/pin_table.cpp` calls `import_pin_table` in `src/schematic_writer.cpp` to validate CSV
  rows against the footprint and datasheet count before the writer emits a symbol.

- **New-part requests (item 698).** A `PartLibraryWorkflow` owns pending and released parts.
  Submission checks the draft immediately. Requests with the same manufacturer and order
  code share a canonical ID. Matching ignores ASCII case and whitespace, plus hyphens and
  underscores in the code. Conflicting specifications stay in the audit log without changing
  the candidate. A one-character difference or an equal nonempty parameter set in the
  same package flags a released alternative for comparison.

  The caller supplies asset digests, pin and pad inventories, datasheet count, physical
  checks, model height and orientation, lifecycle and compliance evidence. The workflow
  checks these declarations and the one-to-one mapping, allowing only explicit thermal
  and mechanical anchors outside the map. It does not read CAD files or certify geometry.
  Only a passed checklist opens review. A reviewer must differ from the author by default.
  The review SHA-256 binds the request, revision, author and all evidence. Editing a release
  withdraws it from the catalog. Rework requires another check and decision. Supersession
  records a reason and a different released replacement.

  Schema 1 JSON stores events in submission order and current promotions by request ID.
  Each event includes the SHA-256 of its predecessor. The caller can retain the final digest
  separately to detect a rewritten or truncated history. Loading a saved library replays
  every command under the caller's review policy and checks
  the canonical bytes, including findings, decisions and promotions. The caller is responsible
  for authenticating people and protecting the stored history.

- **Linked design blocks (item 604).** `tools/block_manifest.py` derives schema 1 of
  `kr_block.json` from an item 602 snapshot. It maps UUIDs with UUIDv5 in the namespace
  of the master and full sheet path. It applies exact quarter turns to relative coordinates.
  `tools/design_block.py` gives each instance its own sheet, local net prefix, scoped
  rules and reference map. The three inputs to the preview are the accepted records
  in `kr_links.json`, the current project and the proposed revision. It checks the
  accepted records against the saved master before selecting objects by UUID.
  The board editor replaces only those spans. The input project stays intact.
  `tools/block_check.cpp` calls `check_design_block` in `include/kr/design_block.hpp`
  and `src/design_block.cpp`. It joins the schematic writer and native board model by
  path and pin. It checks pad placement, net membership and the same `copper_connected`
  function as the router tests in `include/kr/copper_connected.hpp`.
  KiCad checks the exported netlist, parity, opens and DRC after refill. A second
  comparison checks the nets of foreign tracks and vias and the filled polygons
  outside the block. One directory rename publishes the verified project and
  its inverse. `tests/test_design_block.cpp` and `tests/python/test_design_block.py`
  cover the native checks, repeated channels and the hierarchical demo.

## Offline project transfer (item 603)

Give `audit_project_resources` a local project directory, the board name and the inputs of
each selected output. Set `root_sheet` if the root sheet and board have different names.
The audit follows child sheets, project library tables, symbol aliases, footprints, models,
worksheet settings, fonts and simulation files. It includes the project settings and rule
deck when present. A path starts in its document's directory. The project variable
`${KIPRJMOD}` starts at the project root. A named font needs a binding for that document
in `fonts`. The audit does not search installed libraries, fonts or environment variables.

Each row identifies the owner, resource kind, original reference, source, SHA-256 digest
and permission to redistribute. The source of an embedded asset includes the document,
the member name and the object if it stores its own data. The digest covers the bytes
after Base64 decoding, before decompression. A footprint can refer to data stored in its
board. Its checksum declaration must agree with the board. No other document can supply
a missing member. The audit reads literal simulation include paths without running a model.
It refuses external paths, links, ambiguous names and cycles. It reads at most 4096 files,
128 MiB per file and 256 MiB in total.

Approve each source and its digest in `redistribution`, including embedded assets.
`transfer_project_resources` writes only the checked bytes to a new directory under a
trusted local parent. It writes nothing if a resource or permission is missing. Check
`may_redistribute()` on the result. To check an existing copy, give
`verify_project_transfer` the original request and audit. It reads the copy independently
and reports missing, external, unresolved and changed references separately. A new
reference also fails the comparison. Neither check needs the original files.

## Imported component models (item 455)

`tools/model_check.py` reads a local OBJ mesh and one footprint with the parser in `tools/kicad_noswig.py`.
It applies the model scale, negative X, Y and Z rotations, and offset in that order.
On the back, it turns the model 180° about X. The pad coordinates in the file already include this turn.
It then applies the footprint rotation and position. The pad angle in the file is absolute.

For each terminal and pin tip, the tool adds the area vectors of the triangles in board coordinates.
The length of the sum gives the physical area. Its signed Z component gives the orientation.
The tool projects the nominal area at the same tilt and clips the XY polygon to the pad.
For curved edges, it uses triangles and circular sectors to calculate the area inside each corner.
For a straight pin, it compares both end faces with the drill axis and hole diameter.
Only the selected body face supplies height data. The tool writes local reports and has no path to placement or routing.

- **Cable check (item 457).** `tools/cable_check.py` uses the assembly audit in
  `tools/interface_diff.py` on a temporary copy of each board and project.
  It matches the footprint UUID and sheet path to the copper pads from `tools/kicad_noswig.py`.
  The local net key contains the board instance and the net name. Only explicit wires connect instances.

  A breadth-first search visits adjacent terminals in name order. Each wire or local net counts as one step.
  The report gives one shortest path per conflict. The check uses the board netlist. It does not verify copper continuity.

- **Cable assembly (item 458).** `tools/cable_assembly.py` uses the terminal list from a successful cable check.
  It puts the parts on two sides of a rectangular grid. Each pin has a reserved horizontal exit with one point per wire.
  Only wires at the same terminal share an exit. The diagram adds a joint when the next wire at that terminal appears.

  A* uses the cell and arrival axis. A move costs 1. A bend adds 4. A perpendicular crossing adds 12.
  The search reserves corners and permits only straight travel through a crossing.
  Each retry puts the missing wires first. After at most three passes, the tool keeps the first diagram with the fewest missing wires.

  `tools/cable_assembly.html` draws the paths in assembly order. A gap separates the wires at each crossing.
  Each design revision has a local index. It gives each wire a storage key and a digest of both terminal names and their checked data.
  A change to the digest gives the wire a new key. A tab with an old key cannot restore a mark.
  Each check box writes only its own mark. Other tabs read the changes on a storage event.

- **Harness cut list (item 617).** `src/harness_cut_list_main.cpp` reads the cable report and the
  [dimensioned bundle](USER_GUIDE.md#calculate-a-harness-cut-list) offline.
  `include/kr/harness_cut_list.hpp` and `src/harness_cut_list.cpp` check the wire IDs, pins and local nets
  against a passing report from item 457. Each wire has its own path through the bundle.
  The calculation adds each branch length once per conductor and splits the cuts at splices.
  It checks integer sums before it writes the JSON and CSV lists. Both formats give the allowance sources,
  stock by type and part counts. Wire names and part numbers determine the row order within each group.

- **3D harness routing (item 691).** `include/kr/harness_3d_router.hpp` defines the enclosure,
  named junctions and physical branches. Declare a shared trunk once with every conductor in it.
  `src/harness_3d_router.cpp` computes its bare diameter as the square root of the sum of squared
  wire diameters divided by the supplied packing fraction for that count. Missing packing data
  fails the run. Connector normals point into the branch. Guide entry and exit points define
  straight bores in traversal order. Model the surrounding solids with the openings already cut.

  A* visits directed edges between connector rays, obstacle detours and supplied channel points.
  It ranks polylines by length and breaks ties by vertex and insertion order. Tangent circular
  fillets consume space on both adjoining lines. The minimum radius is five covered diameters,
  eight for shielded or RF conductors and ten for high voltage. Each chord of a bend carries
  its sagitta as extra clearance. The sweep checks walls, boxes and vertical cylinders, hot zones
  above the lowest insulation rating and previously routed incompatible classes. Branch IDs set
  routing order. A blocked graph or exhausted transition budget gives a diagnostic. Additional
  channel points can expose more paths. The search does not rearrange earlier branches.

  Abrasion and clamps select braid, sharp edges select conduit, flex zones select spiral wrap,
  heat selects fiberglass, connector relief selects shrink tubing and pass-throughs select
  grommets. Replace nominal wall thickness and grams per metre in the enclosure stock table
  with the chosen parts' values. Each segment lists its geometric cut length and mass before
  shop allowances. Splice leads specify breakout stations and copper mass per metre.
  Dynamic programming chooses positions in assembly order on the supplied pitch,
  honoring fixed stations and minimizing total lead length, then mass. Whole splice bodies
  must clear bends, supports, relief, flex zones and each other. The automatic grid is limited to one million intervals per run.

  The JSON report includes the audit, bend centers, radii, branch lengths, covering cuts and
  splice positions. A failed audit withholds all runs. `tests/test_harness_3d_router.cpp` checks
  a measured fork, tangent elbows, protected clearances, bore fit and splice exclusions.

- **Connector shell ESD (item 795).** Use this example in the EMC configuration.

  ```json
  {
    "shell_esd": {
      "shell_pads": {"J1": ["S1", "S2"]},
      "ground_net": "GND",
      "layer": "In1.Cu",
      "exit_pads": {"J2": "1", "J3": "4"},
      "sensitive_ic_a": {"U1": 5},
      "capacitor_ratings_v": {"C1": 50},
      "cell_mm": 1,
      "stitch_radius_mm": 2,
      "tab_nh": 0.8,
      "via_nh": 0.2,
      "spike_limit_v": 20
    }
  }
  ```

  The example shows the default plane, cell size, radius, inductances and spike limit.
  The limits are screening assumptions. Supply the voltage rating for each shell capacitor.
  The audit checks each external I/O connector and each connector in `shell_pads`.
  It uses the SHELL or SHIELD pin function if the list omits a connector.
  It counts each tab position once. It counts local ground vias that span the connector
  layer and the plane. The direct bond model puts the parallel tabs in series with
  the parallel vias. A single tab gives `emc.shell_single_tab`. A high spike on a
  bond with more tabs gives `emc.ground-join-risk`.

  The RC model requires one fitted resistor and one fitted capacitor in parallel to ground.
  The delivered charge is 0.585 and 1.17 µC at 4 and 8 kV. The audit reports an unknown
  rating as unassessed. The return check still uses the full 30 A peak at 8 kV.
  It projects the tab center or the ground pad of the capacitor onto the selected plane.
  Each exit identifies a ground pad on a power or earth connector. The solver samples
  filled copper at cell centers. It sums inward current at the bounding box of each
  specified IC courtyard. It rejects a grid above 512 cells on either axis, a missing
  return path or a current error above 1%. Check the fill and cell size before use.
  The grid can miss narrow gaps. This screen does not model wave propagation.

- **Cable shield audit (item 692).** `include/kr/cable_shield_audit.hpp` and `src/cable_shield_audit.cpp`
  take an independent physical schedule keyed by wire, shield and junction ID. `CableShieldAuditEngine`
  checks the covered intervals and membership of pair, coax and overall layers against the cable construction.
  It compares each specified bond, permitted shell or pin and intermediate connection with the inspection
  evidence. A passing wire check supplies no evidence of shield continuity.

  At 1 MHz and above, or for high-speed and motor-drive service, both ends need a chassis bond.
  One end may use a parallel RC network if the capacitor carries more current than the bleed resistor
  at the highest harmonic. Low-frequency precision shields need one DC bond,
  including any intermediate ground. A single open end beyond one twentieth of a wavelength is flagged
  separately. The wavelength uses the supplied velocity factor, defaulting to free space.
  The caller supplies the EMI class limits for optical braid coverage and pigtail length.
  The additional pigtail reactance at the highest harmonic uses 0.9 nH/mm and `2πfL`.
  This screening estimate excludes the shield's intrinsic transfer impedance, contact losses and RC parasitics.

  The JSON report and CSV termination schedule list groups in ID order with inspection steps and findings.
  Missing evidence yields `UNASSESSED`. Known violations take precedence and retain the incomplete findings.
  `tests/test_cable_shield_audit.cpp` checks the physical fixtures and both formats.

- **Full-scale harness drawing (item 690).** `include/kr/harness_nailboard.hpp` and
  `src/harness_nailboard.cpp` take a dimensioned tree of 3D polylines. Each wire ID identifies
  one cut. List it on every bundle between its two ends. Give the two sides of a splice separate
  wire IDs. A marked cut opens a loop at a duplicate fixture without changing the wire lengths.
  The bundle diameter is 1.15 times the root sum of squared wire diameters plus twice the cover wall.
  `HarnessNailboardGenerator::generate` tries eight directions per branch and optional semicircular
  returns. The bounded search checks bundle and circular holder clearances, allowing incident legs
  to meet at their common fixture. It throws if it cannot fit the job at 1:1. This does not rule
  out a different layout. Connector angles run clockwise from the right on the front of the sheet.
  SVG and JSON use millimetres from the top left. DXF measures Y from the bottom. The CIRCLES layer
  gives peg centres. The circle size marks a centre, not a drill diameter. LINES includes true arcs.
  Optional SVG tiles share registration crosses. Print at 100% and check the 100 mm bar before use.
  `tests/test_harness_nailboard.cpp` checks lengths, cuts, fixtures, scale and refusal cases.

## DSN interpretation (observed from KiCad 10 exports)

The KiCad export bridge uses standard DSN parser constants named `HR_PAD_V1_<pad UUID>` for
positive local pad clearances. Each quoted value holds the floor, the DSN net name in UTF-8 hex
(`-` for no net), and placed shapes in DSN units. Copper shapes use copper-stack indices. A
`path hole` is a circular or slotted drill on all layers. The reader adds these as static
obstacles owned by the pad's net. They add no terminals and do not depend on image or pin names.
KiCad's DSN has the land of a pad but not its hole. A pad without a local clearance thus gets a
record with only its `path hole` when its land does not keep other copper at the hole clearance
(plan item 231). The floor of that record is the project's hole clearance, custom rules included.
For a non-plated slot, both exporters and the native router also apply the board edge minimum
to the slot wall (item 594). If the land has a lower local floor, a separate `:land` record
keeps that floor on the copper. Round holes and plated slots keep their usual hole rules.
KiCad also writes a circle keepout around a round hole that has no copper ring. Its size includes the
full hole clearance, and a router adds the clearance of the net class to it. Both export paths thus give
the circle only the part of the hole clearance that the smallest net class does not give, and each such
hole gets a `path hole` record for the exact rule (plan item 384).

- Placement: `world = R(rot) · (mirror_x if back) · pin + (x, y)`. Mirroring is applied
  before rotation, rotation is counter-clockwise, and y points up. This was checked against
  `pcbnew` pad positions for every pad of four demo boards.
- Back-side parts reuse front padstacks; the layer index flips `i → N-1-i`.
- `REF-PIN` references are split at the first `-` that yields a known reference with that pin,
  because both parts may contain dashes. KiCad gives repeated pad numbers distinct image pin IDs
  such as `N`, `N@1` and `N@2`. An explicitly listed copy belongs to the net that names it. An unlisted copy
  inherits the base pin's net when the network lists the base.
- **KiCad quotes each half of a pin reference on its own** (seen in 10.0.8's exports, plan item
  37): a part reference or a pad number that holds a space, a parenthesis, or a hyphen after
  its first character is written in quotes, and the rest of the reference stays outside them.
  So the part TA-101 gives `"TA-101"-1`, the pad A-1 gives `P1-"A-1"`, and both give
  `"R 7"-"A-1"`; a reference that starts with a hyphen or holds a quote is written bare
  (`-X--2`, `Q"1-2`). The tokenizer reads each of the quoted forms as one atom (`TA-101-1`) and
  records the hyphen that separates the two ids, which the reader then uses without trying any
  other: `"A-B"-1` is part A-B, pin 1, and `A-"B-1"` is part A, pin B-1. It joins only that
  shape: a closing quote followed by a hyphen, and an opening quote that follows a hyphen and
  closes on the same line at the end of the token. Every other quote inside a bare token is an
  ordinary character. A bare reference, and one quoted as a whole (`"U1-2"`), say nothing of
  where the split is and are tried hyphen by hyphen as above. Before item 37 the atom ended at
  the closing quote, `"TA-101"-1` was read as the two pins `TA-101` and `-1`, and one net of
  coldfire lost a pad.
- **A pin that is not found is counted.** The net keeps the pads that were found, and
  `Board::pins_not_found` lists each (net, reference) with `connections_not_attempted`: one
  connection for each such pin of a net, one fewer for a net none of whose pins was found. The
  router's counts (`connections`, `connections_routed`) are of what it was given and leave
  these out, so the command line prints them after its summary on every run, writes
  `connections_not_attempted` and `pins_not_found` to the report, and exits 2: the session is
  written and legal, and the board is not routed in full. It is not an error, which would
  write nothing for the sake of one stray pin.
- A session names nets, layers and via padstacks, never a part or a pin, so none of the above
  reaches the writer. A name with a double quote in it cannot be written (Specctra strings have
  no escapes) and is an error there.
- A via's span is the min/max layer of its circle shapes. Only full-span (through) vias are
  used in v0.1. The drill is parsed from KiCad's name `Via[a-b]_<dia>:<drill>_um`.
- Typed clearances (`(clearance 50 (type smd_smd))`) apply between pads only and are ignored.
- Arcs (rounded-rectangle corners, ovals drawn as polygons) are exported as chords inside the
  true outline, so pads can be up to KiCad's 5 µm arc tolerance larger than the DSN says. A
  10 µm safety margin (`--clearance-margin-um`) is added to every clearance rule to cover this
  and coordinate rounding. Without it, one track on the `video` demo landed 0.8 µm short.

## Offline portfolio trials (item 630)

`select_ai_portfolio` makes a local trial plan. It has no CLI switch and runs no routes.
Supply only approved local records from the same build, rules and checkers.
Freeze the board category, family ID, static features, available arms and expansion limit before routing.
The category describes a group such as RF. Use one family ID for all revisions of one design.
The selector excludes the target family. It groups all `fb_t2q_*` boards together.

Slot zero keeps the full default attempt. A separate budget pays for extra attempts.
Each extra slot reserves its full expansion limit. Count all workers in the cost of an arm.
The selector never estimates a cost from earlier runs. It refuses records above the limit.
The fixed control uses the same slots, available arms and item 135 table row.

Log the inclusion probability in parts per million, the item 135 report and the independent
DRC result for each action. Leave the report empty only for an untried arm.
Use complete pairs when available. For partial records, every available arm needs positive
support. The probabilities must sum to the number of extra attempts.
Exclude incomplete verification, new violations and lost pad connections from training.

The offline contextual bandit estimates the fraction of open connections that each arm closes.
It uses the same category, static table row, action set and limit as the target.
Weight each observed gain by the inverse inclusion probability. Average within each family first.
For independent families, the Hoeffding intervals cover all five means together with at least
95% confidence. Keep the fixed order if a selected interval overlaps an omitted interval,
if support is missing or if the project has not enabled the selector.

`evaluate_ai_portfolio` removes all test families from training before it replays complete trials.
It passes each order to `evaluate_variant_candidates`. Item 135 retains the final choice and
all rejection rules. The proposal log gives probability one to selected arms and zero to the rest.
It omits all unselected results. A smaller gap to the best clean attempt counts as an improvement
only if no board loses connections against the fixed order.
Synthetic tests check this rule. They give no evidence of a gain on fresh boards.

## Router

**Offline routing trials** (item 629). `run_route_proposals` runs the control with the original options and full budget.
The caller must enable trials and supply the revision digest and independent checks.
The fixed rule puts nets with more pads first and sets the via multiplier to four.
An optional imitation model must match a separate approved digest and the same revision.
Bind that revision to the project, board, rules, options and declared groups.
The caller supplies each bus and pair in order. Keep each group together at its highest priority.
Reject overlapping groups and competing order controls. Break equal priorities by board net index.

For each source, try order alone, prices alone and both. Each run starts from the same board.
The pass limit counts expansions. The fine search multiplies the via cost at the destination layer by a factor from 1 to 4.
This preserves the lower bounds, span factors and exclusions. The standalone item 549 experiment stays separate.
The model cannot change a search in progress.

Check clearance and physical pad groups on the CPU. The item 625 checker must confirm the grants,
locks, intended change and applicable checks for the same revision and session.
Use KiCad 10.0.9 on a scratch copy. Refill, reload and compare violation identities and locations with the input.
A missing result excludes the trial. Reject any lost join or increase in vias.
Prefer more verified joins, then fewer vias. The earlier run wins a tie.
With training permission on both results, copy the winning actions into a new model for that revision.
The caller must approve its digest separately before replay.

**Bus lane orders** (items 131 and 293). With `--bus-lane-orders`, each alternative has one expansion limit across all active buses.
A bus needs at least two nets with two or more pads on the board.
The router adds the widths of the active buses to get the net count `W`.
It checks the limit after each negotiation pass with conflicts.

The upper bound is `max(2,000,000, default total expansions)`.
For fewer than eight copper layers or fewer than 162 active bus nets, the router uses that bound.
Otherwise, it uses `min(upper bound, max(N, 100,000 × W × copper layers))`.
`N` counts fine expansions in the negotiation passes of the default route that the router kept.
The [six-board sweep](../bench/sweeps/2026-12-26_item293-lane-order/README.md) gives the data for this rule.

**Optional parts** (item 121). The CLI and region inference use `read_footprint_power` (item 163)
to read DNP flags from the KiCad board.
The CLI routes the DSN, then calls `exclude_part_terminals` in `src/board.cpp` on the in-memory
board. This removes the selected pad indices from each net and sets the pad net to
`-1`. Pad geometry and net indices stay in place. The second route and the clearance
check treat these pads as obstacles for every net. Both runs use the same options.
The command returns a JSON comparison before the session and board writers run.

**Pads off the board** (plan item 36, `Board::pad_place` in `src/board.cpp`). A pad is on the
board only if every shape of its copper is wholly inside the outer outline and clear of every
cut-out; one that touches or crosses the outline, lies outside it, or touches or lies in a
cut-out is off the board (`PadPlace`: `Outside`, `AcrossEdge`, `InCutout`). The test is on the
pad's shapes, not its centre, and a board with no outline has no pad off it. The reader counts
a net's connections over its pads on the board (`max(0, n - k - 1)` for `n` pads of which `k`
are off it), the router gives an off-board pad no terminal, and the result carries
`connections_off_board` and `off_board_pads`. `tools/kicad_roundtrip.py` makes the same
judgement from the board file with KiCad's own polygons, takes those pads off their nets in the
copy it counts, and scores every router's row that way; the gate fails a run in which the two
name different pads.

**Grid.** Pitch `g` defaults to (narrowest track + smallest clearance)/4, capped so the
smallest pad contains cell centres. It is then snapped to a divisor of 1.27 mm or 1 mm, with
an origin offset that puts the most pad centres on grid points. That way the channel between
2.54 mm pins lands on a grid line. Nodes are `(layer, x, y)`; moves are 8 octilinear
neighbours plus a through via to any other layer.

**Pour cover (item 98).** The CLI measures the input pours before the router adds planes.
The sweep divides the board at polygon vertices and edge intersections.
The width of each interval changes linearly between cuts. Its midpoint width times its height gives its area.
The board outlines use the even-odd rule. Each pour has its own windows.
The sweep counts an area once per layer if one or more pours cover it.
For round cutouts, the sweep uses 256 chords per quarter circle.

The CLI marks only inner layers with a cover fraction of at least 0.8.
`PolicyContext::build` applies a multiplier of 3 before it applies the compiled and manual costs.
`GridRouter::build_dir_steps` and the A* heuristic use the same policy as `--layer-cost`.
The report compares the lengths of new track segments in the two route results before session conversion.
The reference route cannot write a session or change the live view.

**Clearance model.** Every rule is enforced with no reliance on DRC afterwards:

- *Static obstacles* (pads, keepouts, existing copper, board edge) are stamped per layer at
  the exact required radius. Cells are marked free, owned by one net (its own pads), or
  blocked. Cells within a √2·g/2 margin of an obstacle are flagged *near*; any grid edge
  touching a near cell is checked exactly against the obstacles (cached per edge). Pad
  terminals are cells whose centre lies inside the pad and clears foreign copper exactly;
  moves to or from a terminal are checked exactly.
- *Keepouts* follow their DSN kind: `keepout` blocks all copper, `wire_keepout` blocks tracks
  only (kept in a separate track-only map, so through vias may pass), and `via_keepout`
  blocks vias only. Each kind honours `(window ...)` cutouts (`Shape::holes`) on both
  structure-level and image-level keepouts: copper and vias are admitted inside a cutout while
  preserving full obstacle clearance against the exposed rim of overlapping windows. An outer
  and its windows apply only where their layer sets intersect. Within a windowed keepout,
  `signal` and `power` select layers by type and `pcb` selects every copper layer. A through
  via must clear the remaining keepout on every layer it spans.
  Graphic keepouts exported by `tools/kicad_roundtrip.py` carry a
  `kr_graphic|<copper|mask>|<scope>|<layer>` id: copper graphics (including `<no net>` footprint
  copper polygons touching pads) stay ordinary full-clearance `keepout` items with their real
  polygon geometry, while solder-mask openings (`F.Mask`/`B.Mask` mapped to `F.Cu`/`B.Cu`)
  become `Keepout::Kind::Mask` (`StaticItem::Kind::MaskKeepout`) items enforcing KiCad's
  mask-to-copper clearance plus the graphic's effective mask expansion and safety margin.
  An untented via also observes the minimum mask web and its own mask expansion on that face.
  Native shape contacts across the board determine a single-net aperture exemption. Exposed
  pads and vias also contribute the minimum mask web on that face. An aperture that exposes
  two nets stays closed to all. An aperture that exposes no net and has no fixed copper within
  the board's copper clearance on that face reserves its bounding box at copper clearance.
  A positive mask clearance also preserves the exact aperture as a closed mask obstacle. This
  keeps the routing space around isolated openings such as the StickHub logos. A netless
  opening close to fixed copper retains its exact outline and carries `|claim`. KiCad 10 lets
  the first net claim it and reports a bridge for each other net. That opening is available
  while routing, and `detail::check_mask_claims` in the verifier keeps one
  net per aperture: existing copper's net first, else the net with the most routed connections
  (ties: the lower index). The verifier's rollback then removes every other net that reaches it.
  When two nets reached one, `route_board` routes once more with each such aperture given to
  the net kept (`RouteResult::contested_mask_apertures`), closed to the others, and keeps the
  pass that routes more connections (ties: the first). The work of both passes is counted, and
  the phases of the pass not kept are named `mask claims, discarded: ...`.
  Pull-tight keeps such apertures closed, so straightening never makes a new claim. Visible footprint fields,
  including custom copper and mask text, use KiCad’s glyph polygons so the spaces between
  strokes remain available for routing.
  The mask opening of a pad gets the same type of keepout when it is larger than the copper
  clearance around the pad (plan item 231). Only the net of the pad can enter that opening.
  No mask opening is written when the project gives solder mask bridges the severity `ignore`,
  because KiCad then permits copper there (plan item 384). A bare hole shows no copper, so a track
  can be in its opening. A via that is not tented can not: its opening must not touch that of the hole.
  A footprint's
  explicit bridge permission exempts its mask openings. The board-wide permission applies only
  within each footprint. Copper graphics retain their explicitly assigned net where one exists.
  Via sites beside mask openings are checked with the selected via's diameter and
  the minimum mask web for that face. If a graphic and its clearance block every grid point on
  a single-layer polygon pad, the router tries a straight, full-width stub from
  inside the pad to a neighbouring grid point (`plan_graphic_access()`). For pads with zero legal
  grid terminals due to grid quantisation or fine-pitch neighbour clearance (and not obstructed by a
  named graphic keepout), `plan_no_terminal_pad_access()` searches for an exact-clearance off-grid
  stub — first from the highest-clearance interior point, and on track-width fine-pitch pads from a
  pad-end semicircular-cap overlap — sorted spatially along each footprint so adjacent pins alternate
  cleanly. Other nets see these stubs as fixed
  copper during search, and the session includes a stub only if the route uses it.
  When a named keepout or graphic still leaves the pad without a terminal, `GridRouter::build_terminals` leaves the connection in the
  denominator, leaves it unrouted, and reports the obstructing graphic's label.
- *Routed tracks and vias* are stamped into an occupancy count at the exact separation
  radius, deduplicated per net. Two segments are closest at an endpoint of one of them, so
  checking every net's vertices against every other net's stamps is complete. A second count
  with a grid margin (+m) gives a one-sided test; it is used when routing without sharing. A hit
  that only a padded disk sees is confirmed against the other net's exact copper (plan item 40,
  "Endgame" below).
- Nets in wider or higher-clearance classes check a disk of cells instead of a single cell. The
  disk is padded by 2m to stay safe between cell centres, which is too coarse in tight spots:
  a 0.5 mm power track couldn't pass between 0.1" PGA pins it really fits between. So near
  static obstacles (within the class excess plus 2m), their moves are checked exactly against
  the obstacles instead; further out the padded disk can't reject anything the exact check
  would accept. interf_u went from 167 to 191 of 200, and its PGA's inner GND and VCC pins are
  now reached.
- Those nets' three tests are remembered (plan item 10), so a move costs a few loads where it
  cost a walk of the disk or a query of the obstacles. The exact check of a grid edge and the
  disk test of a cell against the static obstacles depend on the board and the class alone:
  each answer is kept the first time it is asked, per exact class (a track width and a
  clearance) and edge, and per disk class and cell, as the default class's edge cache keeps
  its own (free, the one net whose copper is all that is in the way, or blocked; filled
  lazily, atomic, the same whichever thread fills it). The occupancy under the disk (the
  largest count in it) changes whenever a net is stamped, so it is kept per thread, per cell,
  until the next stamp. `RouterOptions::self_check` compares every kept answer with the test
  done afresh. The report's `class_edge_misses`, `class_disk_lookups`, `class_disk_misses`,
  `class_occupancy_lookups` and `class_occupancy_misses` count them; the tables are in the
  report's `large_pages` arrays. All widths share `class_slot`. Each group of 32 nodes
  has a mask of near nodes and the count of near nodes in earlier groups. Add the count
  of set bits before the node in its group to get its edge slot. The `class_edge` and
  `class_disk` directories each hold one pointer per 1024 possible answers. A worker
  allocates a block of `class_edge_values` or `class_disk_values` on first use. Workers
  share the first block published for that slot. The occupancy table is `class_occ`.
  A board with only the default class allocates none of these tables.
- Item 208 adds two optional CPU measurements in `src/router_bounds.cpp`. The routing
  thread builds frozen class tables before dispatch and replaces them after a stamp,
  including before a clipped net retries alone. Workers keep the normal correction for
  their own stamped copper. The independent distance experiment runs reverse Dijkstra
  on the static cell graph to the marked goals of each negotiation search. It tests
  legality at the forward destination, even when a terminal or a neck-down makes the
  edge asymmetric. It omits path-dependent and congestion costs. Each worker checks
  the distance at every node on the returned path against the cost of the suffix.
  See the [CPU screen](../bench/sweeps/2026-12-29_item208-wave-distance-bounds/README.md)
  for the memory and expansion counts.
- Two more of those nets' exact checks are not asked at all (plan item 10, at Lee's request):
  - *A zone per class.* The cells where the exact check replaces the disk are marked for the
    widest class on the board (`kStaticNearWide`): one high-voltage class of 1.5 mm puts
    most of a board there for every class. A table (`near_gap`, a float per node, sized only
    when the board has classes of more than one excess) holds how far each cell is from the
    nearest obstacle's rasterised edge, and a net asks for the exact check only within its own
    excess plus 2m of one. Beyond that every cell of its padded disk is clear of every
    obstacle, so the disk test passes exactly where the exact check would: the argument the
    board-wide zone already rests on, applied per class.
  - *Free disks at both ends.* `free_skip_` requires a minimum static radius of
    `5m/4 + 0.001 µm`. Here m is half the cell diagonal. The proof below applies to one
    grid step and to each obstacle point Q. The raster marks each center at distance less
    than r from Q.

    The excess e includes the extra half width and clearance of the segment.
    Thus the exact check needs at most r + e. At a neck, the segment uses the smaller width.
    Both disks include all centers within e + 2m of their respective endpoints.

    Suppose Q is closer than r + e to the segment. If endpoint A is closest, choose X
    on AQ at distance min(AQ, e + m) from A. Then QX < r − m. A nearest grid center
    is at most m from X. Thus this center is in the disk at A and less than r from Q.

    Otherwise, use rows of grid centers parallel to the segment on the side of Q.
    Include the row through the segment. For an axis step the rows have pitch √2 m.
    Each row up to distance e + 2m has a center opposite each endpoint.

    For a diagonal step the rows have pitch m. The centers alternate between the two
    endpoint projections and the midpoint projection. Use rows up to distance e + 1.5m.
    Even the midpoint center is in a disk because `(e + 1.5m)² + m² ≤ (e + 2m)²`.

    In both cases the last such row is at least e + m/2 from the segment.
    Select the row nearest Q from these rows. The distance along the row to the nearest
    center is at most m. Between rows the perpendicular distance is at most m/√2,
    less than r − m/2. Beyond the last row the distance is less than
    `(r + e) − (e + m/2) = r − m/2`.

    Thus the center is less than r from Q
    because `m² + (r − m/2)² < r²` for r > 5m/4.
    This marked center contradicts two free disks. An out-of-grid span also blocks a disk.
    `RouterOptions::self_check` compares each skip with the exact check.

    The old limit near m fails on a diagonal. In units of m, set r = 1.001 and e = 1.1.
    Put Q on the perpendicular bisector at distance 2.099 from the midpoint.
    The only marked center is √10 from each endpoint. Both disks stop at 3.1.

  The report's `class_zone_skips` and `class_free_skips` count the two.
- Vias also respect hole clearance, hole-to-hole spacing between the same net's vias, and a
  ban on drilling through multi-layer pads. Existing vias from the DSN keep their drill (parsed
  from the padstack name), so hole rules apply against them too.

**Neck-down.** If a wide net has no legal terminal on a pad at its own width, its terminals
there are computed at the narrowest class width, and within `--neckdown-um` of that pad the
net is routed at that width (keeping its own clearance). Narrow segments next to obstacles are
checked exactly. Each path node records whether it is narrow, so stamping, conflict checks and
the output (wires split where the width changes) use the right width.

**Search.** A* with an octile heuristic, a bend penalty (45° < 90° < 135°) and a via cost. Each
pad joins the net's growing tree in Prim order. The search runs pad→tree when the tree's box
is a useful heuristic, otherwise tree→pad from the nearby part of the tree, so big nets such
as GND don't degrade to Dijkstra. Searches start in a window around the endpoints and widen
to the whole board on failure. Before searching, the octile target bounding box is clipped to
legal goals inside the active window/corridor (excluding barred cells and hard-occupied goals).
A pad that fails while sharing is allowed is boxed in by static obstacles and is not retried every
pass.

**Obstacle- and congestion-aware heuristic** (plan item 9, `src/heuristic.hpp`). In post-negotiation
phases (endgame, second chance, repair, clean-up, `--explain-unrouted`), when `--astar-weight` is
at most 1.0 (above 1.0 the search keeps the plain octile heuristic) and a search reaches 8,192
expansions without reaching a goal, a goal-directed 3D backward A* (`CoarseHeuristic`) runs from
the target set toward the source box on a 4×4 coarse corner lattice (`B = 4`, per layer, with
clipped corner coordinates so partial boundary squares stay consistent). Each coarse square is
evaluated lazily at current static, occupancy and history costs (accelerated by static coarse
summaries built in `build_heuristic()` and 8×8 non-zero history block counts `blk_nz_h_`) and
stops once the frontier passes `cap_f = f_source + 16` (preserving a provably admissible lower
bound `stop_f - L_inf` for unsettled corners). If the search still expands heavily (131,072
expansions in penalised mode; 524,288 in hard mode), Stage 2 (`FineBackwardHeuristic`) runs a
direction-free fine-grid backward A* capped at 250,000 expansions; forward A* queries
`max(octile, coarse, fine)` with Pathmax (`max(f_pop, g + h)`) and `kFlagExpanded` pop filtering
so global coarse guidance is never lost on capped searches. Whenever either backward pass exhausts
the window without reaching any source, no fine path exists and the search returns failure
immediately (exact failure test; `RouterOptions::heuristic_fail_test`, tests only). Distance maps
are cached per net tree and window (reused immediately on subsequent searches while the tree and
grid stamp are unchanged, and an exhausted map answers reachability for any sibling pad of the
same net in O(|sources|)). Backward expansions are counted in `coarse_expansions`, the gated
total `expansions`, and `extra_budget_`. Only `ctx_[0]` allocates heuristic scratch (`forbid` 4 B +
coarse ~2 B + lazy fine 8 B = 14 B/node reserved once in `allocate()`).

**Search data** (plan item 8, item 33, and step S3, `src/astar_heap.hpp`). The open list pops the smallest f, ties
to the smaller node index: a total order, so any exact priority queue pops the same sequence
and the routes don't depend on it. Each entry is one 64-bit key: f's bits mapped to an
unsigned order above the node index. The queue is a base-16 (4-bit-per-chunk) monotone radix heap
with inline per-bucket minimum tracking: A* with a consistent heuristic pops keys in non-decreasing
order, so keys equal to the last pop are counted in `b0_count_` and keys above it are filed by the
highest 4-bit chunk `c` (`0..15`) in which they differ from `last_` and their digit `d` (`1..15`) in
that chunk. A 16-bit chunk mask and 16-bit per-chunk digit masks find the lowest non-empty bucket in
O(1) via two `std::countr_zero` calls without scanning empty buckets. Each non-empty bucket holds
its minimum key inline in `Bucket::min_key` and stores only additional keys in `Bucket::extra`, so
single-entry buckets never touch heap storage, multi-entry refills require zero minimum scan, and
chunk-0 duplicate buckets settle in O(1). A key pushed below the
last pop (float rounding, or `--astar-weight` above 1) goes to a small exact 4-ary heap that is
popped first. Stale entries stay, as before (a decrease-key heap would change which nodes are
expanded twice under the 1e-4 stale tolerance). A node's search state (cost, parent, `seen`
generation, direction, 1-bit `term`/`goal`/`neck`/`target`/`expanded` flags cleared from small
marked lists, and a 1-byte `since_via` lower bound that skips parent-chain walks in
`recent_via_near` whenever no via can lie within via spacing) is one 16-byte record per node
and thread (four per cache line), and a via site's memo and own-via mark one 8-byte record per
cell. In the A* loop, a lower-bound cost test (`node_cost(nb, 0)`) runs before track legality
checks (`static_ok`, `exact_ok`, `edge_blocker`) and before via checks (`via_check`,
`recent_via_near`), skipping ~73–77% of track legality tests with identical pops and sessions.
Default-class nets (`single && !has_neck && !count_dom`) run a specialized 8-neighbour track loop
and pre-filter destination via layers before `via_check`. When `--parallel-astar`
(`RouterOptions::parallel_astar`, opt-in, default off) is enabled — standalone or alongside
`--wide-batch` — solo default-class searches exceeding 100,000 expansions hand off to single-CCD
sharded-ownership deterministic Epoch-KBFS (plan item 77 / Step MC5, `src/parallel_astar.hpp`),
partitioning the open list and node ownership across `Q = 8` fixed 2D cache-line-aligned shards
(`(x >> 3, y)` hash) on up to 8 physical cores sharing one L3 cache with a two-barrier lock-free
epoch loop (`K = 32` pops/shard within `min_f + 1.5`, canonical `0..7` shard inbox merge,
admissible `global_min_key > best_goal_key` stopping bound, and thread-count-independent
`1t == 4t == 8t == 32t` determinism).

Item 853 adds three options to the CPU search in `src/router_search.cpp`. All three are off
by default. For a strict connection, `--crowded-source` samples a square of 9 by 9 points at
two-cell intervals around each terminal. A sample outside the grid counts as blocked.
The end with the higher mean count starts the search. A tie keeps the usual direction.
The router saves the count for the part of the tree that it has already checked.

With `--reachability-abort`, the 100,000th forward expansion of a strict search starts two
breadth-first searches in the same window. They start at the source and goal sets. They
share a mark array and fill one queue from opposite ends. The check permits all eight
directions and ignores bend and via history. For partial vias it permits a jump to any
layer at the same site. This graph includes all legal paths. If the fronts meet, A* continues.
If one front becomes empty first, the router can still try a wider window.

`--search-mem-mb` limits the active state for one A* window. Each layer cell already has
one best heading. The queue can contain older offers for the same cell. The router first
allows eight queue entries per cell, then four, then one. At capacity the queue keeps
the lowest key for each cell. If one entry per cell still costs too much, a binary search
finds the largest uniform margin around the terminals that fits in the original window.
If the terminals alone exceed the limit, the search stops before it allocates the queue.
The charge includes node and site records, partial via data, the contract tie queue and
the reachability check when applicable. A capped search uses the serial queue and the
geometric lower bound. It does not build extra distance tables.

The optional search contract (plan item 207, `src/search_contract.hpp`) selects one path for
each search. The [board results](../bench/sweeps/2026-12-28_item207-search-contract-work/README.md)
compare the work of `--search-contract straight` with the default search. The default stays
`off` pending the StudyPC timing run and Lee's decision.

A straight step has a base cost of 128 integer units. Each cell keeps one label with the
cost, the direction and the previous cell. The search selects the cheapest offer from a
previous cell with a final label. For equal costs, `index` takes the previous cell with the
smaller index. The `straight` rule first prefers a step without a bend, then uses the same
index rule. For equal target costs, both rules take the smallest target index. The cost of a
bend depends on the previous direction. The minimum applies to the model with one label per
cell. This model discards other directions of arrival at that cell.

The search expands cells in order of bound, then cost. Each step has a positive cost and the
bound is consistent. Thus each label is final when the search expands its cell. The search
reports an error if a later offer would change a final label. Both the fine search and the
coarse corridor search discard an offer when the cost plus its lower bound reaches `kNoCost`.
This value means unreachable. If two adjacent cells could keep that value, each could name
the other as its parent.

When backward guidance is available, the contract can reuse a compatible distance table.
Otherwise, after 8,192 forward expansions it can build a coarse bound with four triangles per
grid square (`CoarseTriangleHeuristic`, at most 4,096 coarse expansions). After 32,768 forward
expansions it can build the fine bound (`FineBackwardHeuristic::build_units`). Both stages use
integer units and the search cost limit. See `src/heuristic.hpp` and `src/router_search.cpp`.

A budget cannot count expanded cells, because that count depends on the order. A search that finds
a path of `L` cells has a charge of `L + L * L / 4` cells, and not more than the cells in its window.
The charge follows from the length and not from the cost, because one shared cell can cost as much as
1,000 cells. A search without a path has a constant charge of 4,096 cells, or its limit if that is
smaller. A limit on expansions becomes a limit on cost: the cost and the square of the detour, in
cells. The report gives the charge as `expansions` and the expanded cells as `work.contract_nodes`.

Exact segment-vs-shape queries use
`segment_closer_than` (squared-distance fast reject/accept with a `1e-12` boundary fallback and
early exit on polygon edges). Per-node static maps (owner, wire keepout, near, near-wide) are
packed into one 4-byte `uint32_t` (`static_cell_`) instead of four separate arrays. `via_check`
reads 2D collapsed occupancy maps (`site_occ_` = max over layers of `count_`, `site_m_nz_` = count
of layers with `count_m_ > 0`) fronted by 8×8 coarse non-zero block counts (`blk_nz_`, `blk_nz_m_`)
and horizontal disk spans (`ViaClass::spans`). `stamp_net` uses precomputed per-class linear offset
tables (`TrackStampClass`, `ViaStampClass`) and a 1-byte `stamp_mark_` array cleared from a touched
list, while also maintaining per-net cell bounding boxes (`net_box_`) for O(1) overlap rejection
and incremental conflict tracking (`net_conflicts_`) in the endgame, second chance and clean-up.
Those tables are second copies of what the occupancy maps and the nets' paths already say, so
`RouterOptions::self_check` (`--self-check`) checks them: wherever the
endgame, the second chance and clean-up rely on the kept conflict counts it counts every net
afresh; it answers "did this net introduce a conflict" over every net as well as over the nets
whose box overlaps; and after each phase that follows negotiation it rebuilds the occupancy maps
by distance, without the stamp tables, and the 2D via maps and every net's box from them
(`check_conflicts_before`, `check_maps` in `src/router_endgame.cpp`; `WorkProfile::self_check`).
A path step longer than one cell, which the search never makes, is stamped by that same distance
rule instead of from the nine-step tables.
Node indices are decoded to (layer, x, y) with a multiply instead of a division (Lemire's exact
method). Measured single-threaded against the search before item 8: interf_u 1.31x, video 1.25x
overall and 1.36x in negotiation, with identical sessions and expansions.

**Search identities** (plan item 23, `src/search_memo.hpp`). Every search is given an identity:
its net, sources, goals, window and heuristic box, its mode (hard or soft, the congestion
factor, layers closed to tracks), the per-thread marks it obeys (the net's own via sites, a
corridor, barred cells) and a stamp of the occupancy and history maps within reach of its
window. The stamp is kept per coarse cell of 16 x 16 grid cells in two Fenwick trees, updated
when a net is stamped or unstamped and when history is added: an event count, which only grows
(the same count means nothing changed, but a net unstamped and stamped back counts as a
change), and a sum of hashes of the cells' values (the same values give the same sum). The
identity is two 128-bit keys, one per stamp, from our own hash (`mix64`), never `std::hash`. A
bounded table (2^16 sets of 4, the oldest of a full set dropped) remembers each key and whether
the search found a path; the report's `repeats` counts, per phase, the failed searches, those
whose identity was seen before by either key, and the failures of each link of a connection's
search chain (corridor, window, fallback). The table is read by the workers of a batch and
written only by the routing thread: a search confined to its batch window (the only kind that
runs beside other workers) keeps what it sees, and the routing thread adds it after the batch in
net order, so the counts do not depend on the thread count. (A first pass routed at once keeps
less and decides later: "The first pass at once", below.) The table only counts; nothing is
skipped by it.

**Fallbacks known to fail** (plan item 23, `detail::known_failure`). A connection whose window
search fails runs a fallback search over a larger window. It is skipped, as exact, when it is the
same search again (the same window and sources) or when the window search failed without
expanding a node on its window's edge: then no node it expanded has a neighbour outside the
window, so the larger window makes the same pushes in the same order and fails the same way. In
the backward direction (from the tree to the pad) the sources are the same only when the whole
tree is near the pad. `RouterOptions::skip_known_failures` turns it off, for the test that shows
the sessions are the same either way. The report counts the skips per phase, and those in the
backward direction apart (`skipped_backward`).

**Prim's order.** Each pad's distance to the nearest point of the net's tree is kept as points
join, instead of recomputed over every tree point for every pad at every step (plan item 23).
The values and the tie-break are the same, so the order is.

**Corridors.** Grids over 250k cells per layer also get a coarse grid of about 1 mm cells. A
coarse cell is passable on a layer when at least a row's worth of its fine cells is
statically free. When a connection's search window exceeds 250k cells, a coarse A* first finds
a path from the pad to the net's tree. The fine search then runs only inside that path, widened
by 2 coarse cells, and the full window is searched only if that fails. A failed windowed search
also tries a corridor before the wide fallback. Big detours used to flood millions of nodes; on
video the first pass went from 43 s to 16 s, and every corridor search found a path. The coarse
path ignores congestion, so a lower threshold (40k) slowed pic_programmer and cost interf_u
completion. Equal-cost heap entries go to the lower node index, so the order is total and the
same with every standard library.

**Congestion-aware global routing** (plan item 11, opt-in via `--global-route`, `src/global_router.hpp`
and `src/global_router.cpp`). When `--global-route` is passed on a board large enough to have a
coarse grid (`>= 250k` cells per layer, or `RouterOptions::global_min_cells` in tests),
`build_global_graph()` builds a 3D coarse capacity graph (`GlobalGraph`) over the coarse cells:
each horizontal or vertical coarse boundary gets a track capacity from the contiguous statically
free runs along the boundary at the default pitch (`-1` for solid walls, `0` for tight pad
boundaries), and each 2D coarse cell gets a via capacity from statically free via sites.
`GlobalGraph` is parameterized by cell size, lower-level dimensions and boundary capacities, and
provides `GlobalGraph::coarsen()` and `GlobalRouter::lower_cells()` so the same stage can be
stacked onto its own output without referencing the fine grid (plan item 31). Before negotiation
pass 1, `GlobalRouter::route_all()` runs deterministic PathFinder-style negotiated routing over
the capacity graph (up to 10 passes, weighted 1.5x Manhattan A* with bounded windows and full-grid
fallback, ties broken by node index); once after detailed pass 3, `GlobalRouter::replan()`
re-plans nets still in conflict against exact coarse-boundary crossings of clean nets as fixed
base demand (up to 4 passes). Detailed negotiation searches then try `global_corridor_search()`
first whenever the connection spans multiple coarse cells and its corridor is smaller than the
normal search window: uncongested interior trunk cells use radius 0 (with inner 90° turn cells
added for 45° fine routing), while endpoints, vias and overflow/high-history hotspots widen by
radius 1, falling back automatically to the normal corridor and full window on failure. Coarse
node count, coarse expansions and coarse wall time are recorded in `WorkProfile` (`global_nodes`,
`global_expansions`, `global_seconds`), and coarse expansions are folded into `coarse_expansions`
and the gated total `expansions`.

**Parallelism.** Each pass groups nets, in order, into batches of up to 32 (`--batch-size`)
whose search windows (pads plus margin plus stamp reach) don't overlap. A batch is ripped up,
routed concurrently against the shared maps as they stand, then stamped back in order. In a
batch of several nets every search is clipped to its own net's window, less the stamp reach, so
nets in a batch really can't interact. A net that can't route inside its window is rerouted
alone, unclipped, once the rest of the batch is stamped. The workers are one pool for the whole
run (`src/scheduler.hpp`, plan item 27): worker 0 is the routing thread, the others are threads
started the first time a batch is big enough to need them and parked between batches, so no
thread is created or joined per batch. On multi-L3 / dual-CCD hosts (e.g. dual-96 MiB Ryzen 9
9950X3D2), `src/ccd_domains.hpp` and `src/ccd_domains.cpp` (plan item 80, Step MC8) discover
distinct L3 cache domains intersected with the process affinity mask (falling back cleanly to
one unified domain on single-L3 hosts, non-Windows OSes, or `< 2` workers), map workers
interleaved across domains pinned to each domain's full L3 mask when process affinity covers all
domains cleanly, and spatially partition parallel waves (`M >= 4` jobs in `--wide-batch`
negotiation, `second_chance`, `cleanup`, parallel `layer-change reroute`, and non-shuffled
disjoint batches) by median bisection along the board's longer axis with LPT ordering inside
each domain and local-first plus cross-domain work-stealing fallback. Every job writes only its
own slot and the master commits in canonical `0..M-1` order, keeping sessions and expansions
bit-identical across thread counts. A batch's nets are dealt to the queues of the first
min(threads, nets) workers; a worker takes its own newest and, when it has none, steals another's
oldest. Each worker has its own search state (`Ctx`), and a worker other than the routing thread
gets its full-grid arrays the first time it routes a net, on its own thread: a board whose
batches are small never pays for the contexts of threads it cannot use. Shared caches are either read-only during a batch or atomic and filled with
direction-independent values. Batch membership and clipping don't depend on the thread count,
so the output is identical for any `--threads` (tested), and so is the work: the report's
`expansions` and `searches` sum every worker's A* counts, which the CI gate holds as its speed
measure (`tools/ci_regression.py`), with `tools/determinism.py` checking byte-identical sessions
across runs and thread counts. A run cut short by the time limit or a cancel is flagged `stopped_early`, since it depends on
timing. With `--time-limit-s` (plan item 360), the clock starts at the start of the job
(`RouterOptions::time_limit_start`) and gives the remaining time to each phase (power planes,
setup, escape planning, static build, global route, negotiation with 70% of its remaining share,
endgame, second chance, repair, cleanup, via reduction, smoothing, narrow-gap recovery, route
tidy, widen kept, multi-pass retries, and routing-plan stages). `RouteResult::time_limit_phase`
(and `"time_limit_phase"` in `--report` and `--plan-report`) records the phase that reached the
limit (`null` when unset or not reached). The verifier always runs so the written result stays
DRC-clean, and runs without `--time-limit-s` do not poll the clock. The no-sharing endgame and clean-up stay
sequential; the second chance and repair run their attempts ahead on replicas (below). Negotiation is order-sensitive, so a batched run can finish differently from a
sequential one (`--batch-size 1`); on StickHub the sequential run currently routes more.

**Route identity** (item 144). `--stage-hashes` uses the live snapshots without a server.
At each boundary, the router hashes the connection counts, ordered segments and vias.
The first hash also includes the temporary escape paths. A second hash covers the airlines.
Both viewer paths sort these lines by net and endpoint coordinates before publication.
Each hash uses FNV-1a on 64-bit words, low byte first. Coordinates use binary64 with a
single zero representation. Times and memory addresses stay out of both hashes.
The [matrix](BENCHMARKS.md#route-identity) also compares the complete session by SHA-256.

**The first pass at once** (plan item 12, `--first-pass-at-once`, off by default;
`route_pass_at_once` in `src/router_negotiate.cpp`). A pass is free when no net of it can see
another's route: the cost of sharing is 0, which holds in the first pass only, the history is
written between passes, and none of its nets holds copper yet (`pass_is_free`; a run with
`--global-route` is left to the ordinary pass, the two not having been checked together). The batches of
such a pass depend on the pads alone, so they are all formed first; then every net of the pass
is one task of a single run of the pool, routed as its batch would have routed it (clipped to
its window when the batch holds several nets, unclipped when it is alone); then the routing
thread does batch by batch what the ordinary pass does there: the search tables, the counts,
the stamps, and a net that left its window routed again alone. The session, the expansions and
the report's counts are the ordinary pass's for any thread count (tested).

The search table needs care there. A search's identity carries the change stamp of the maps
inside its window, and in the ordinary pass that is the maps as the batches before the net's
left them: a search of a later batch reads the copper of an earlier one in its identity, though
not in its cost. Routed at once, the search runs before any of the pass is stamped. So a worker
of such a pass neither looks a search up nor adds it (`Ctx::keys_later`): it keeps the part of
the identity that does not read the maps, the window, and whether a path was found. The routing
thread finishes each identity when it reaches the net's batch, with the batches before it
stamped, and does then what the ordinary pass does: looks it up, counts it as seen before or
not, and adds it, in the same order. The table therefore holds the same identities in the same
order, and `repeats` and `search_table_drops` are the ordinary pass's. (Until the review of pull
request #75 the identities were made as the searches ran, with nothing stamped: a net of a
later batch that was routed again alone then lost the repeats the ordinary pass counts for it,
and `search_table_drops` differed by one on video.)

One kind of diagnostic may still differ. Nets whose windows overlap now search at the same
time, so two workers can both fill the same slot of a lazily filled cache (the value is the
same; both count a miss): `edge_cache_misses` and the `class_*_misses` can then differ by a few
between runs at more than one thread.

A run that is stopped (the time limit, a cancel) inside such a pass depends on timing, like
any stopped run. The pool drops the nets not yet started, and since its tasks are dealt across
the workers those are not the pass's last nets: a batch can be left partly routed. Only the
nets that were started are counted (`at_once_nets`, `batched_nets`), stamped and listed by
`--profile-nets`; a batch none of whose nets was started is left out.
The later passes cannot be done this way: there a net's cost reads the others' routes.

**How many workers a run has.** The threads asked for, capped by the batch size (not with
`--first-pass-at-once`: every net of a pass routed at once can be busy, so the batch size is no
limit there, and `--batch-size 1` routes that pass unclipped on all the workers), by the number
of nets to route and by a memory budget for the workers' search state (`--max-scratch-mb`, 2048
by default): each worker's state covers the whole grid (16 bytes a node and 8 a cell, more with
padded classes). On a large grid the budget is the limit: at the default, video has 4 workers
and coldfire 9 whatever `--threads` says (measured 2026-11-22). The report's `workers` says how
many a run had. No route depends on it.

**Conflict locations** (item 553). Use one `kr::grid_router::ConflictReplay` for one grid run.
Supply the SHA-256 values of the input board and the rule set as 64 lower-case hexadecimal digits each.
In the progress callback, call `observe(router, progress)` on the routing thread. Use the same
`GridRouter` that sent the progress data. See `tests/test_conflict_replay.cpp` for the connection.
Use a run without a time limit. After the run, call `write_json(out)` with a separate output stream.
The normal router does not install this callback. The record has no paths or padstacks.
The session writer cannot use it as copper.

The recorder checks the same path vertices as negotiation. A via starts at the vertex before
a change of layer. Each row gives the layer, X and Y grid indices, net index, type and number
of other nets that fail the exact clearance test. Indices start at zero. Passes start at one.
The recorder sorts the rows in this order and counts a repeated vertex of the same type once.
It reserves space for at most 65,536 entries across 4,096 passes. The entry limit applies before
the removal of duplicate rows in each pass. `storage_bytes()` gives the reserved storage in bytes.
An interrupted pass, an unknown owner, a conflict at a partial via or a difference in the net
count makes the pass incomplete. The record identifies a cut at either limit.

Run `python3 tools/conflict_replay.py conflicts.json --board-sha256 BOARD --rules-sha256 RULES --json changes.json --html review.html`.
Replace `BOARD` and `RULES` with the expected hashes. The tool rejects a different input.
Open the HTML file offline. Use the previous and next links to select a pass. The table gives
the counts before and after the pass. It also shows positions that overlap on the map.
The first pass starts with an empty set. A change of layer clears the old position and adds a
new one. A complete empty pass clears the previous conflicts. A missing or truncated pass
prevents comparison on both sides of the gap. The next complete snapshot is still available.
The tool marks an unknown comparison as `missing_data` and gives no change counts.

**Route decisions** (item 626). Add `--profile-nets` and `--report` to a conflict replay.
Use `--record-wave` for the fine searches of one wide dispatch. The command below uses the first one.
Get permission for capture before you run this command. Use a local folder that contains the input `board.dsn`.

```sh
hyperroute --input board.dsn --output board.ses --report report.json --profile-nets \
  --conflict-replay conflicts.json --record-wave wave.hrwave
```

The routing thread saves the net order before the pass and the actions before each dispatch.
The report adds `route_trace` only for this combination of conflict capture and net profiles.
It contains the grid, the cost settings, the expansion limits and the slot for each scheduled net.
The pass and dispatch numbers start at one. The net, order and slot indices start at zero.
Item 209 counts only wide dispatches across the run. The report gives that index and the dispatch
number within the pass. It copies the fine search windows and results from the selected wave.
The exporter does not need the binary wave file. It never reads or writes copper from a replay.

Run `python3 tools/ai_route_trace.py --ledger grants.json --output dataset run-a run-b`
from the source tree. Give one or more run folders. Use a new output directory.
The exporter needs a current, trusted local snapshot from the independent checker.
The item 626 input contract for that snapshot is `kr.route-ledger.v1`. It has three fields.

- `schema` gives the contract name. `grants` and `certificates` are arrays.
- Each grant has `project_sha256`, `family_sha256`, `capture`, `training` and `revoked`.
  Use one current grant per project. Both permissions must be true for this project and family.
- Each certificate has the same two identity hashes, `revoked`, `inputs`, `verified`, `connectivity`,
  `drc_after_refill` and `kicad`. The last field must be `"10.0.9"`. The three checks must be true.
  They certify the exact CPU check, a separate pad connectivity check and no new DRC violations
  after refill and reload. Both revocation flags must be false.
  The `inputs` object gives the SHA-256 of each original file in lower-case hexadecimal.
  Use the keys `board`, `session`, `report` and `conflicts` for the four files in the command above
  other than the binary wave. The exporter checks these bindings and the report's verifier list.
  It cannot issue a certificate or refresh an old grant. Recheck permission before training.

The manifest identifies the board, session, rules, options, grid, graph and each JSONL table.
The ledger keeps the raw report digest because timings and paths vary. The dataset excludes those fields.
The family digest as an integer modulo ten selects test for zero, validation for one and training otherwise.
Two projects in the same family stay together. A board cannot occur in two families.
The run key covers the board, rules, options and grid. Each decision adds the pass, dispatch and net.
The exporter rejects duplicate keys. Use only the following inputs for each task.

- `placement.jsonl` refers to the original input board by digest. Do not use the routing tables for placement inputs.
- `features.jsonl` contains the frozen actions. Group by run and pass for the order and by dispatch for the available nets.
  A gate on whole-net rip-up has its own flag. A zero expansion limit disables that limit.
- `labels.jsonl` gives net work and solo retries. A missing net window or search list is null.
  An empty search list means no recorded fine searches for that net in the selected wave.
  A failed search, an omitted record and an untried slot have separate states. Never divide a wave total among cells.
- `graph.jsonl` holds a sorted list of observed net-to-cell edges per pass. Each edge gives layer, X, Y,
  net, via flag and competitor count. The labels refer to zero-based edge indices in that pass.
  An incomplete pass keeps its observations and has a null conflict count. A complete empty pass has zero.
- `runs.jsonl` gives the final connection counts, length in mm, vias, checks, expansions and dispatch count.
  These labels apply to the whole session. They do not measure the effect of a single action.

**A recorded wave** (plan item 209, `src/router_wave.cpp`, `src/wave_replay.cpp`). All searches of
a wide-batch wave read the same frozen maps, so each search can run again alone. `route_pass`
copies the occupancy and history maps and the routes in place before the pool starts. `search()`
then records the arguments and marks of each search in the log of its net, with the path, cost and
expansions. The logs are joined in the order of the nets in the wave, so the record is the same for
each thread count. With no capture requested, the cost is one test of a null pointer for each search.

The record does not contain the static maps. `replay_wave` builds them again with `prepare()` from
the same board and options, and a fingerprint of the maps, the net plans and the cost options must
agree. The replay restores the routes, writes the maps of the record over the result, and runs each
search on any worker. A backward heuristic that the live search took over from an earlier search of
its net is built again first, from the recorded sources, because it decides the expansions.
The comparison includes the bits of the cost. A hash of the three maps from the live run finds a
changed cell that no search reads.

A `WaveKernel` takes the record and the static cells, and gives one result for each search. An empty
kernel is the reference on the CPU, without the experimental GPU prices. For a kernel of class B
(`filter`), the only error is a search with a path that the kernel says has none.

**Corridor profiles in wide-batch waves** (plan item 291, `src/router_negotiate.cpp`,
`src/corridor_profile.hpp`). When `--profile-corridors` is on, each worker in a wide-batch wave
records its search footprints in its own context (`Ctx::corr_recs`). Each net in wave `W` gets a
fixed order index `wave_order_base + k` from its position in `W`, independent of worker assignment
or thread count. After the wave ends, the routing thread merges the worker lists into
`pass_corr_recs_` in `(pass_order, attempt_phase, seq)` order (`merge_corridor_batch`). At the end
of the pass, `finish_corridor_pass` runs `analyse_corridor_pass` on the merged list. No corridor
counter enters a routing decision, so routes stay byte-identical with `--profile-corridors` on or
off and across thread counts.

**Units run ahead on replicas** (plan item 13, `src/router_speculate.cpp`). The second chance and
repair take the incomplete nets one at a time, and most attempts leave the board exactly as it
was: a pass that gains nothing puts the net back, and a repair chain that does not pay is undone
bit for bit. One such attempt is a *unit*: a pass of one net's second chance, or one net's
`try_rip_up`. While the routing thread is on a unit, the units that will follow it if nothing
changes (the rest of the net's passes, then those of the incomplete nets after it; twice as many
as there are replicas) are run by a crew of threads, each on a *replica*: a second `GridRouter`
built from the same board and options, so with the same grid, static maps and terminals, whose
nets, occupancy maps, conflict counts, repair records and budget are brought to the routing
thread's by comparing every net's state and re-stamping the nets that differ. A replica runs the
unit's own code and writes down what each `route_net_from` call returned: the net's state, the
counters the call added to, the unfinished identities of its searches and its costliest
searches. When the routing thread reaches that unit it waits for the log if need be and runs the
same code itself, taking each `route_net_from` answer from the log instead of searching: it does
every stamp, conflict check, barring of cells and budget test of a run without replicas, in the
same order, and the log's arguments (net, seed, mode, the net's unreachable flags) are compared
with the call's before an answer is taken. So the session, the expansions and searches counted,
the repeats of plan item 23 and the budget are those of a run that starts nothing ahead, for any
`--speculate` and any `--threads` (tested, and held on the demos by `tools/determinism.py`).

What makes a log good: nothing has changed the board since the replica copied it. A unit that
keeps a result (a pass that gains, a repair that pays) cancels every unit started ahead of it;
their searches stop within 1,024 expansions and their work is counted as wasted
(`spec_wasted_expansions`, not in `expansions`), in the phase that started them: a phase's last
unit waits for the cancelled ones to stop before the phase closes. A crew thread still building
its replica has taken no unit and is not waited for then. At the end of the run it is: the
report waits until every crew thread is idle, which a thread that is building is not, and the
crew is joined before the router goes, so a run that ends during a build waits for the build
and frees the replica unused (how long is not measured; the plan's item 13 has it as work
left). A repair unit tests the budget as it goes, so its
log is taken only if the replica never met the end of the budget and all it spent still fits
where the budget stands at its turn (spending only grows inside a unit, so then every test
answered as it would have); a pass of the second chance tests the budget only before it starts,
which the routing thread does itself. A unit that saw the time limit or a cancel is never taken,
and once the routing thread has seen either it searches for itself. The routing thread holds a
lock on its own state except while it waits, and a crew thread copies that state only under the
lock, so the copy is of a state that stands still. If a replica cannot be built (memory), its
thread gives up and the routing thread runs the units, as with one thread.

The width is `--speculate` (the unit under way plus replicas). **It is 1, off, unless asked for**
(Lee, 2026-11-23: the memory it takes is not worth a few per cent by default). With
`--speculate 0` it is the thread count, at
most 8, and no more replicas than fit in 8 GB by an estimate of 128 bytes a grid node; no crew is
started until the units have cost 2 million expansions, so a board whose later phases are short
never pays for a replica. A replica is a whole router: it takes about as much memory as a run
with one thread (measured on the cloud machine: interf_u 121 MB alone, 253 MB with one replica
and 362 MB with two; coldfire 730 MB alone and 1,638 MB with one; video 1,416 MB alone), and it fills its own copies of
the lazily filled static caches. Sharing the static maps between the router and its replicas
would remove most of that and is not built. A replica keeps the option `--global-route` (the coarse grid's size follows it) and skips building
the global graph, which these phases never consult. With `RouterOptions::self_check` a replica's
checks are reported too: the remembered-test comparisons of a unit taken come with its log, once,
and those of calls not taken are added by the crew. The report gives, per phase, the units handed to the
crew, those taken, and the expansions that came from them (`speculation`); which units are
started and taken does not depend on timing, how far a cancelled unit got does. The endgame
(whose order of nets depends on every earlier result) and clean-up (where four attempts in ten
change the board) are not units: batching them by disjoint boxes, as the plan's item describes,
is still to do.

**Memory for the grid's arrays** (plan item 34, `src/page_alloc.hpp`, `src/page_alloc.cpp`; plan
item 75 / Step MC3 & MC3b, `src/paged_grid.hpp`). The shared arrays the search reads at random,
one entry per node or per cell, are vectors over one allocator owned by the router (`PagePool`):
the static word per node (`static_cell`), the edge cache and its index (`edge_val`, `edge_slot`),
the occupancy counts (`count`, `count_m`) and their 2D maps (`site_occ`, `site_m_nz`), `no_via`,
`stamp_mark`, and the history cost (`hist`). Per-worker A* scratch — node records (`nodes`, 16
bytes a node), site records (`sites`, 8 bytes a cell), padded-disk occupancy memos (`class_occ`,
8 bytes a node), barred-cell marks (`forbid`, 4 bytes a node), and Stage-2 fine backward heuristic
cells (`FineBackwardHeuristic`, 8 bytes a node) — uses hybrid flat / two-level `32×32` spatial
tile containers (`PagedGrid3D`, `PagedGrid2D` in `src/paged_grid.hpp`) backed by the same
`PagePool`. When flat whole-board scratch fits all requested workers inside `max_scratch_mb`
(`flat_fit >= want`, which covers `--threads 1` on every board and all thread counts on small and
medium boards), the router selects flat mode (`scratch_mode: "flat"`) and runs the `<false>`
specialization of the inner A* and heuristic loops over contiguous `PageVec` storage with zero
page-table indirection or tile-boundary branches. When flat scratch would clamp worker concurrency
below `want` and paging unlocks more workers (e.g. `video` and `coldfire` at the default 2 GiB
budget, or larger future boards), the router activates `32×32` tile-paged mode
(`scratch_mode: "paged"`): untouched tiles stay null and allocate zero memory on read-only
lookups; interior cells (`(x & 31)` and `(y & 31)` in `1..30`, 87.9% of cells) share one tile
pointer with all 8 planar neighbors at 512-byte vertical stride; between independent nets when no
overlay or own-stamp is active, `recycle_warm()` clears active directory pointers in
`O(active_tiles)` after clearing live flag vectors, reuses warm slabs in place without `std::fill_n`
zero-fills (relying on generation stamps), and retains warm slabs up to each worker's fair-share
cap so overflow `::operator delete` / OS page-fault storms are avoided. The report's
`scratch_tiles` summarizes `scratch_mode`, ready contexts, peak tile counts, retained slab bytes,
recycle counts, slab frees, and warm tile reuses. Without `--large-pages` (the default) every
block comes from `operator new`, as before the allocator. With it, a block of one large page or
more is asked for in large pages: on Windows `VirtualAlloc` with `MEM_LARGE_PAGES` after
enabling `SeLockMemoryPrivilege` (the account must hold "Lock pages in memory"), which gives
the whole block or fails; on Linux an anonymous mapping aligned to the huge page size with
`madvise(MADV_HUGEPAGE)`, which is advice to the kernel and no more. A refused block falls back
to `operator new`. The report's `large_pages` says, per array, how many blocks and bytes it
holds, how many were mapped for large pages, how many bytes are in them (exact on Windows; on
Linux what the kernel reports in `/proc/self/smaps` at the end of the run, which can be none),
and how many requests were refused; `status` says why none could be had (`privilege not held`,
`thp never`, `unsupported`). The option changes no route (tested). The small tables (stamp
offsets, per-net boxes, the coarse grid) stay ordinary vectors.

**Profile.** The router splits its run into phases (setup, escape planning, static build, each
negotiation pass, endgame, second chance, repair, clean-up, the second chance after clean-up,
export, smoothing, finishing escapes, verify) and closes one at each boundary, on the routing
thread between batches. A phase's work is the difference of the summed worker counters at its
two boundaries, so the phases add up to the run's `expansions` and `searches` by construction
(tested). Each negotiation pass also counts its batches, the nets in them, the nets rerouted
alone after failing in their window, and the expansions spent in batches of two or more nets:
the share of the pass that can run in parallel, the same for any thread count. Beside them are
the pool's figures, which do depend on the thread count and on timing and are informative like
the seconds: the nets its workers routed in the phase (`pool_tasks`), how many of them a worker
took from another's queue (`pool_stolen`), and the seconds each worker spent routing
(`worker_busy_seconds`, the routing thread first), to set against the phase's wall time.

At phase close, `memory.peak_working_set_bytes` gives the process peak since startup.
Windows reports the peak working set. macOS reports the maximum resident memory of `getrusage`.
Linux reports `VmHWM` of `/proc/self/status`. The Linux `getrusage` keeps its maximum across `exec`,
so it can give the memory of the program that started the router. `VmHWM` can decrease a little between
two phases (by 1.6 MB of 13.1 GB on tiled `video` at 16x), because the page counts of the kernel are
approximate. The value is `null` if the query
fails, and never 0. Four counts give the capacity in bytes of selected
arrays in the main router at that boundary. These counts apply to ordinary and large pages.

- `grid_bytes` covers the static, clearance, occupancy, stamp and history arrays.
- `heuristic_bytes` covers the shared static tables and each worker's coarse and fine tables.
- `scratch_bytes` covers worker search grids, slab storage, directories and search vectors.
- `overlay_bytes` covers the top-level repair overlay vectors retained by the workers.

These counts exclude allocator overhead, search heaps, nested overlay data and replicas.
They do not measure resident bytes or the maximum capacity within the phase.

`connection_attempts` groups connections by the number of attempts in one phase.
The key for a connection is the net and the source pad index. A repair that joins a
component uses its first pad. One pad-to-tree call or fanout with a search goal counts
once, including all its search windows. The endgame, both second chances, repair,
post-via recovery, conflict repair, core growth and local blocker repair count attempts. An empty object means that such a
phase made no attempts. Each other phase gives `null`, because it does not count them. The routing thread
combines worker counts before it makes the histogram. It accepts speculative counts
with the corresponding work counters. The histogram does not identify changes to the tree
or nearby copper. `tools/bench_history.py` keeps these measurements and the worker and
conflict fields, including zeros. `tools/bench_repeat.py` (invoked by `tools/bench_history.py repeat`,
plan item 283) verifies the recorded KiCad version, input SHA-256 hashes, canonical `.dsn` hash,
byte-for-byte `.ses` session hash, and per-net results from a clean checkout. Route identity excludes memory, scheduling and time.

With `--profile-nets`, the C++ result also holds `PhaseProfile::waves` for negotiation (item 206),
and `src/cli.cpp` appends `wave_columns` and `waves` to each negotiation phase in the JSON report
(`tools/bench_history.py` preserves them when present).
Each row is one dispatch to the pool. The free first pass can dispatch several batches together.
Each worker writes its net's slot in the original wave order. The slot gives the board net index,
searches and expansions, including coarse corridor work. A slot that did not start has index -1.
A retry after the pool stops has separate counts in the same slot. Divide the largest expansion
count before retries by the wave total before retries to get the leading net's share when the
total is positive. These counts cannot measure worker time or time between waves.

`--profile-nets` adds every net of every pass (`nets`: its place in the pass's order, its
batch, its window, its expansions, and whether what it routed stayed inside its window), from
which `tools/ready_set.py` replays a pass under another rule of scheduling, and the nets the
pass left in conflict (`conflicts`: the net, how many of its vertices are in conflict, their
box, and a hash of the set of them), from which `tools/convergence.py` says how negotiation
converged (plan item 28). `--profile-endgame` adds one entry per selected conflicting net in
serial order. The entry records the elapsed nanoseconds and fine plus coarse expansions of
each executed seeded or whole-net route call, before the master stamps and checks it.
For a rejected seed followed by a whole-net route it also records the time between their launches,
including the stamp, validation and rollback. `tools/endgame_overlap.py` checks ordered selection
identities and each branch’s expansion count across trace rounds before pooling timings.
`--profile-residual` adds clean-up eligibility, proposal and rollback records, the master’s
final wait for the existing speculation crew, and each replica’s prepare/sync costs and
named page-pool high-water bytes (when large pages are requested). Measurements for
the existing crew and the modeled whole-board invalidations in clean-up are separate. Outside A*,
stamping and conflict counting are counted and timed (outermost call only), and exact edge
checks, cached edge lookups (with their misses, which may vary with the thread count) and via
checks are counted per worker. `--profile-searches N` keeps
each worker's N costliest searches in a small heap, ordered by a strict total order so the N
listed don't depend on which thread ran what. All of it lands in the `--report` JSON
(`phases`, `work`, `top_searches`); [PERFORMANCE.md](PERFORMANCE.md) has the baseline.

`--count-cost-first` (off by default) audits the cost-first rule in the A* loop: instead of
skipping track legality tests when the lower-bound cost test rejects a neighbour, it runs them
and counts each kind (the two loads of a default-class net, the disk loops of a wider class, an
exact segment check, a cached edge lookup) alongside how many the cost test rejects, using
`node_cost(nb, 0)` as the cell's least cost (a lower bound of the cost computed afterwards in
the same float operations). It changes no route, and `skippable_relaxed` counts any neighbour the
cost test would have rejected that the loop then accepted: zero, or the bound is wrong. The
counts are per worker, deterministic, and in `work.legality` of the report.

`--count-target-failures` (off by default; plan item 33, count 2) runs a read-only, cost-free
reverse BFS from `marked_goals` inside the same search window whenever a search fails (capped at
100,001 cells), bucketing how many failed searches and their expansions end within 1k, 10k and
100k cells (`work.target_failures` in `-v` and the report). It enforces static obstacles, hard
occupancy, corridors, `forbid`, own-via spacing and same-path BFS-tree via spacing (`!cur_via` and
parent-chain `via_spacing`); as a single-visit-per-node BFS it is a fast reachability estimate
(for non-default classes a cell's static disk is checked per cell rather than from predecessor
`sc_or`/`narrow_seg`, and cells pruned only by item 9's backward heuristic are not re-pruned). It
never writes to search caches or counters and changes no route. `--pin-order prim|farthest|dsn`
(default `prim`; plan item 33, count 3) changes the deterministic pad chaining order in
`route_net_from` for sensitivity measurement.

**Negotiation (PathFinder).** Pass 1 routes every net with sharing allowed. Later passes rip up
and reroute only the nets in conflict, with present-congestion cost growing ×1.7 per pass and
history cost accumulating where conflicts persist. Negotiation stops after 6 passes without
fewer nets in conflict (`--stall-iterations`), and the endgame settles the rest. Without that,
pic_programmer spent 40 passes on two nets that the endgame then settled at once. With it,
coldfire routed 520 instead of 516 in 137 s instead of 310 s, and StickHub 222 instead of 217;
interf_u lost 3, and video was unchanged because its time limit ends negotiation first.

With `--partial-negotiation`, a net in conflict instead keeps its clean connections and
reroutes only the pads its conflicting ones joined, like endgame step 1 below. That routed more
on StickHub (217 → 231 of 233), interf_u (167 → 174) and two random board sets. On video it
routed far less (965 against 1349 in 600 s). Both modes ended negotiation with about 215 nets
in conflict, but the endgame did much worse after partial passes: keeping clean connections
stops PathFinder from moving whole nets out of congested areas. Alternating the two modes kept
neither gain. Whole nets stay the default.

**Experiments on convergence (`--converge`, plan item 28; all off by default).** Each changes
how the passes after the first proceed, and none depends on the thread count:
`order` sorts a pass's nets by how many passes in a row each has been in conflict; `handoff=N`
ends negotiation when a pass leaves 1 to N nets in conflict, for the endgame to settle;
`tail-partial=N` makes a pass of at most N nets keep each net's clean connections, as
`--partial-negotiation` does in every pass, and `big-partial=N` does so for the nets of at least
N connections; `two-phase` slows the present cost's growth to the square root of ×1.7 and
doubles the history step once a pass leaves no fewer nets in conflict than the one before;
`spread` adds history over the footprint a track claims round each conflicting vertex after a
pass that did not beat the best; `decay` scales the history step by 8 / (pass × √vertices in
conflict); `soft-margin` prices sharing on the margin map, which the no-sharing phases read,
in place of the exact one (vias by the most nets on any cell of their disk). The step and the
via count are pure functions in `src/convergence.hpp`, tested alone in
`tests/test_convergence.cpp`. What each did on the 8 demos is in
[PERFORMANCE.md](PERFORMANCE.md), "Item 28"; none is a default.

**Endgame.** Any conflicts left are settled one net at a time, cheapest first (fewest
connections, then most conflicts). For each, in order, the first of these that introduces no
conflict is kept (a net's conflict count rising counts; conflicts other pairs already had don't):
1. Keep the net's clean connections and reroute only the pads its conflicting connections
   joined, with no sharing. A union-find over pads and clean connections finds the largest
   group of pads they still join. Big nets (GND) keep most of their routing.
2. Reroute the whole net with no sharing, keeping whatever connections fit.
3. Keep just the clean connections; the other pads stay unrouted.
4. Remove the net.

A clean connection can end on a connection that step 3 drops. `trim_free_ends()` in `router.cpp`
cuts such a free end when the copper is exported, back to the last node that a pad or another
connection holds (plan item 231). It does not change the router's state, so the search does not
change. It skips fan-out nets and nets that own a plane, because the pour can hold the end.
`--explain-unrouted` exports the path of an open pad without this cut, because the path can end on
a track that is not in the trial (plan item 387).

**Parallel endgame (item 81).** Either `--parallel-endgame` or `--rnd-decompose` enables the waves.
Each worker tries a net on a sparse overlay. The current copper areas limit the nets in a wave.
A search can go outside these areas. The router keeps up to 32 results across waves.
After each commit, it selects the next net by the serial rule. A net can lose priority or have no more conflicts.

The router checks the old and new stamp areas against each candidate's original copper and all its search windows.
A change in a window can open a path even if the candidate passes the clearance check.
The router discards that result and retries the net at its turn.
It also waits until that turn for a net with a soft keep-away rule, which can read distant copper.
The deferral count includes these discarded results.

The parallel second chance uses the same batch boundaries as the wide-batch router.
Each hard pass starts with all incomplete nets. Each penalised pass takes up to 16 nets at a time.
Soft keep-away partners use separate batches.
The router divides each batch into spatial waves. All waves in the batch use the same copper.

The router commits the results in the original batch order.
It checks the clearance of each candidate against the copper that it has already accepted.
Before `keep_clean_part` trims a path, `conflicts_in` checks for conflicts with earlier commits in the batch.
A partial gain in pass 2 waits for pass 3. In pass 3, only a conflict with an earlier commit can cause a retry after a partial gain.
For a rejected path, the router also compares the box after the trim with the boxes of earlier commits.
If only the reverse clearance check fails, the router records the cells to avoid.
It completes the batch and checks the budget before each retry round.
Each retry avoids the cells from all previous rounds.

**Portal joins (item 81).** The region tree does not change global corridors, user guides or bus waypoints.
After recovery, `repair_rnd_fragments` tries open connections in net order.
It skips boards with partial vias. It skips fan-out, Kelvin nets, bus members and nets with user guides.
It uses exact clearance and disables global corridors for the fragment searches.

A fragment can start on the copper of a connected pad group in its region.
The router checks the static obstacles and copper of other nets at each portal.
It tries the assigned layer first, then other permitted signal layers and offsets up to 16 cells along the boundary.
For a single portal, the router can try a second site on another layer or at least four cells away.

Workers search each region against the same copper. The router processes the paths in order from pad to pad.
It removes loops and checks the width, via spacing and connectivity of the complete path.
A join must connect the two pad groups and keep all previous connections.
If clearance fails in either direction, the router restores the original copper.

No-sharing reroutes check the new route's vertices against other nets' stamps; the clash
check looks the other way, at other nets' vertices near the new route. Where a vertex's
conflict disk is padded by 2m (m = half a cell diagonal): vias with a real disk, and tracks of
a wider or higher-clearance class. Until plan item 40 those stamps went into the no-sharing
margin map 2m wider too, so that the forward test was as strict as the padded clash check (on
dense random boards that cut clashes from 1040 to 0). That made both tests refuse legal copper
in the 2m rim: KiCad passed 8 of 35 such paths on video and coldfire, each a track 5.6 to 89.4
µm clear of another net's via that the padded disk still covered.

Since item 40 neither test stops at the padded disk. A hit in the rim, where the centre cell is
free and only the padded disk sees another net, is confirmed against that net's exact copper
(`vertex_exact_conflict`, `segment_exact_conflict`: track, via land and drill, at the board's
clearance, hole clearance and hole-to-hole rules), and the margin map holds only its own +m.
A diagonal step near another net is also checked exactly as a segment, because a lattice
vertex can be nearer its middle than either end. The two tests now ask the same exact question
from both ends, and `RouterOptions::self_check` counts any path or net accepted by the forward test that puts
another net into conflict (`forward_reverse`). To keep the exact check local without scanning every net, `stamp_net` maintains a board-wide
spatial index of 8 × 8-cell buckets (doubled on huge grids) fronted by 64-bit nonempty bitmaps:
per-layer default-class tracks (`exact_def_buckets_`), per-layer non-default tracks when a board
has wider or higher-clearance classes (`exact_wide_buckets_`), a 2D grid of through vias
(`exact_via_buckets_`), and per-layer lists of rare steps longer than one cell
(`exact_long_tracks_`).

Each bucket uses a 64-byte-aligned single-slab Struct-of-Arrays layout
(`src/exact_copper_simd.hpp`, plan item 78 / Step MC6(a)). The kernels use integer arithmetic.
`src/exact_copper_simd.cpp` contains the scalar reference and the dispatcher. On x86-64, CPUID and XGETBV
select AVX2 (`src/exact_copper_simd_avx2.cpp`) or AVX-512 (`src/exact_copper_simd_avx512.cpp`).
The AVX-512 kernels use eight or sixteen lanes.

On Arm64, `-DKR_EXACT_SIMD_NEON=ON` selects the experimental kernels in
`src/exact_copper_simd_neon.cpp` (item 297). The option is off by default. The
[M4 Pro profile](../bench/sweeps/2026-12-29_item297-neon-clearance/README.md)
showed that the four scans used 2.78% of active samples. NEON checks four vertices, segments,
wide tracks or vias at a time. It keeps the scalar callback order. Queries outside the 32-bit
limits use the scalar reference.

Item 831 adds an Apple arm64 trial. Set `KR_APPLE_CPU_TRIAL=ON` in a new build
directory. This selects NEON by default in that build. Set `KR_EXACT_SIMD_NEON=OFF`
to isolate the worker changes. The release default stays off until both Macs pass
the timing test. The NEON raster path checks four circle cells at a time. It uses
64-bit squares and keeps the strict and closed tests separate.

`src/apple_wave.hpp` sets the trial alignment to 128 bytes for each search context,
open list, worker counter block and parallel A* shard. The default worker limit
comes from `hw.perflevel0.physicalcpu`. An explicit thread count still applies.
Only pool threads request interactive QoS. The caller keeps its priority.

For thermal multigrid, Accelerate adds coarse corrections to grids with no fixed
rows. Both Gauss-Seidel sweeps keep their order. The separate SPICE trial solves
one sparse system per port. Accelerate selects the dense matrix kernel for
`D - C X` at run time. The router does not use the Schur result.

On Arm64 the active level reads `neon` when enabled. An explicit scalar override selects the
reference. The scalar scan rejects distant coordinates before squaring their differences.

Each query scans only occupied buckets within its clearance radius. Integer bounds on the squared
distance give the same result for unit steps on all backends. The router uses exact floating-point
geometry inside a `1e-9` boundary band or when the boxes of two unit segments overlap. The self-check
compares the index and its bitmaps with the nets' copper. Pull-tight works on the exported result
after the last indexed query.

Before step 3 existed, a big net that clashed was deleted outright; on StickHub that cost
about 100 connections when GND and +3.3V went. Incomplete nets then get a second chance: first
extend their existing tree, then route them afresh, keeping whichever routes more. If neither
no-sharing search gains anything, the same two are tried as *penalised* searches over the whole
board: sharing allowed but priced at 1000x present congestion, kept only if the result crosses
no other net; when such a search finds a crossing path inside its first corridor or window,
it also searches the whole board before giving up on a clean one (only where a clean result
is required: here and in the diagnostics; in repair the crossing is the point). The
no-sharing search uses the margin map and a bounded window, so it can miss
a long legal detour that exact conflict accounting accepts (interf_u's /MA4: an 84 mm,
2-via path through free space).

A penalised search only prices this net's own vertices, so it can return a path that is clean
for itself but sits inside a wider net's clearance: that net's padded conflict disk reaches
further than this one's, and the path would be rejected. When that happens, the path's cells
within reach of the wider net's newly conflicting vertices are barred (the net's own pad
terminals stay open) and the search runs again, up to 6 times per pass (`src/reverse_bar.hpp`).
A pad that a search fails to reach while cells are barred is not recorded as boxed in: the bar,
not the board, may have cut it off.
After clean-up, which may free room, incomplete nets get the penalised whole-board passes once
more. The two together route interf_u's /PROG- (193 to 194/200, 15% more expansions). A note counts the re-searches and any series that ran
out.

**Rip-up repair.** Then each incomplete net in turn (`--repair-rounds` passes, 3 by default):
1. Route its missing pads with the penalised search, so the path crosses as little other copper
   as possible. The nets it now conflicts with are its *blockers* (at most 4, none locked).
2. Move each blocker off it: from its clean part, then penalised from its clean part, then
   afresh without and with penalised sharing. Keep the first that restores all its connections
   cleanly, else the best clean partial result, else rip it up.
3. A blocker that lost connections may itself repair once more (depth 1), with the nets
   already in the chain locked so the chain can't undo itself. Its search does not know which
   nets are locked: a move whose new copper crosses one is undone, and the report's notes count
   those moves. `--repair-bar-locked` bars the cells where the locked nets' copper is in the way
   (the cells their stamps add to the counts, through the per-cell `forbid` marks) for that
   search; off by default, since on the 29 boards it routed 2 fewer connections
   (`bench/sweeps/2026-11-29_repair-bar-locked/`).
4. Moving nets can free room for other incomplete nets nearby, so each of those near the
   changed area gets one more clean placement attempt. A repair that costs a blocker one
   connection can still pay off when it lets two others in (interf_u's /DONE and /PROG- are
   both blocked by /CLKLCA at the same spot).
5. Keep the whole chain only if the board routes more connections in total and is still
   conflict-free; otherwise restore it exactly.

Every change goes through an undo log (state plus stamp), so a failed chain at any depth
restores the board bit for bit. Conflict checks after a change only look inside the box around
the old and new copper of the nets changed, widened by the farthest any stamp reaches: the
board was conflict-free before, so nothing outside can have changed. A net whose repair failed
is retried in a later round only if a successful repair since then changed the board inside
the area its attempt touched; on interf_u that cut the second round from 4 s to 0.9 s.

Depth 2 or 3 and up to 6 blockers per repair were tried on interf_u: no gain, only time.

**Recovery after pull-tight (item 94).** The router finishes the escapes and any narrow-gap recovery first.
The `--post-smooth-recovery` pass tries direct paths between disconnected groups of pads.
It can also search local gaps with A*. The limit is 250,000 expansions.

The `--gnd-conegotiate` pass tries a segment or a short wire on the bottom layer.
It restores the original GND copper to check that the signal needs the space.
Then it tries a new GND path. The limit is 300,000 expansions.

Each pass uses the fixed copper that the session keeps. The target net must join two groups of pads.
Both passes use `shapes_connect` from item 385. If two track edges only touch, the connection stays open.
`ImprovementGate` checks the exact verifier results and the previous pad connections on each changed net.

The report gives separate counts for `clear_path_recovery` and `gnd_conegotiate`. Both options are off by default.

**Local blockers (item 236).** The optional `--local-blocker-repair PAD=NET` pass runs after core growth and before the router smooths the copper.
The router tries each named blocker separately. Then it tries the group.
For each trial, it removes paths that enter a box around the pad. It also removes branches without two pad anchors.
The half-width of the box is the clearance reach plus 600 µm for the first trial and 1,500 µm for the second.

The box limits the removal of copper. A new path can go outside the box.
The router gives the target pad priority. Then it connects each displaced net around the new copper.
The limits are 80,000 expansions per net search, 240,000 per pad and 6 million per pass.
The joint repair verifier checks all trees and the board clearance at session precision.
If one check fails, the router restores the previous paths and maps.

**Joint repair (item 82, Track B).** The `--conflict-repair` option starts one serial pass
after cleanup and before the router smooths the copper. The default is off.
The pass tries up to 16 open nets, first by the number of open connections and then by net index.
It skips plane fan-out, Kelvin nets, nets with guide polylines and nets outside the selection.

The first candidate keeps the original trees and connects the open pads. It can cross other nets.
The conflict zone contains the target, the complete blockers and nearby complete nets with copper in the window.
The zone must contain 5 to 20 nets. The window can contain at most 1,500,000 layer cells.
The solver starts with the target candidate and the original routes of the other nets.

A minimal UNSAT core identifies a set of nets with no compatible combination of the available candidates.
It does not prove that the board has no solution.
For each net in the core, the router tries a local reconnection.
It first uses the latest candidates of the other nets as obstacles.
It can then temporarily remove other routes in the zone to find more alternatives.
Each trial restores the occupancy maps before the next search.

Each net can have four candidates. Each zone permits 24 solver calls with 4,096 decisions
and 2,048 conflict edges per call. The pass permits 2,000,000 fine A* expansions.
Each candidate can use up to 240,000 of these expansions. This limit includes retries.
The solver checks the full assignment at SES resolution.
It checks clearance on the whole board and physical connectivity on each net in the zone.
Only a complete assignment that closes the target can change the result.

Each route stage has its own repair budget.
The `conflict_repair` report adds the counters of all route stages that the plan keeps.
A stage contributes search work even if the solver finds no solution.
The count `gained` includes each accepted repair, even if a later stage repeats that work.
A stage rollback restores the previous counters.

**Work budget.** The penalised second chance and repair together may spend at most
max(65M, 10% of negotiation's) A* expansions (backward heuristic expansions included). Spending is
counted live, so a repair chain stops placing nets as soon as the budget is gone (and is then
undone if it didn't pay). A* is about 85% of the time (perf), and counting expansions rather than
seconds keeps the output the same on any machine and thread count. Unbounded, repair tripled
coldfire's time (159 → 515 s) for 7 connections; a share of negotiation alone starved interf_u,
whose repair needs about as much work as its whole negotiation (18M expansions), hence the floor.
Plan item 9 raised the floor from 40M to 65M when its clipped target box shrank negotiation by
18–30% on coldfire and video, keeping post-negotiation decoupled from negotiation speed-ups on
today's boards while retaining the 10% share for larger future boards. When it runs out, a note
says so.

**Margins.** Every clearance rule against pads, keepouts, pours, existing copper, the edge and
holes carries `--clearance-margin-um` (10 µm): KiCad exports arcs as chords inside the true
outline. Routed tracks and vias reach KiCad exactly (segments with round ends, circles), so
between routed copper of different nets only `--routed-margin-um` (1 µm, for coordinate
rounding) is added, or twice the DSN resolution unit if that is more: the session is written
in that unit, so KiCad's "um 10" rounds by 0.05 µm but "mil 10" by up to 1.27 µm per
coordinate. Inside the router, a net's clearance `p.c` is its routed clearance, and
every static check adds the difference back (`sx_`); the grid pitch and via cost are chosen
from the full clearance as before, so the grid doesn't move. Pull-tight and the exact verifier
apply the same split. The diagnostics found this: on interf_u, Freerouting's DRC-clean
200/200 has 142 gaps between 254 and 264 µm, channels between PGA pins that our 264 µm closed.

**Effect** (interf_u, 2 layers with a 120-pin PGA, and StickHub; eight runs over four
`--layer-direction-cost` settings, router's own count): main routed 1645 connections in 117 s,
this version 1691 in 178 s. Every run gained: interf_u 188-194 became 193-198, StickHub
218-222 became 225-231.

**Coordinate queries** (item 119). The CLI reads a DSN and applies the rule
floors before it starts a query. It assigns mask openings that fixed copper
already touches. The verifier's `StaticChecker` records the obstacle and the
two distances at each failed geometry check. A point uses a disk of the net
width. The via query in `src/router_grid.cpp` tests the net's through via at
each grid point in the search disk. All sites use the same static index. The
query returns before route preparation or file output.

**Failure diagnostics** (`--explain-unrouted`, after export and pull-tight, in its own `explain`
phase on the final board): each unjoined
pad's connection is searched again with the penalised search, against the net's clean tree,
with every net still stamped as it is. Blockers are attributed exactly: a candidate net near
the path is unstamped, and it blocks the vertices whose occupancy drops. The reverse direction is
checked too: the path alone is stamped, and each net gets the count of its own vertices it
would put in conflict (`reverse_cells`). Before plan item 40 a net could have only those: clear
of the path's copper, but with its padded conflict disk (a wider class, or a via) reaching the
path (KiCad passed 8 of 35 such paths and refused 27, all 27 for copper that pull-tight moved:
`bench/sweeps/2026-11-24_item40-check-agreement`). Both directions now confirm such rim hits exactly, so `reverse_cells` without
`conflict_cells` should not occur, and `self_check` counts it if it does. Before running the
diagnostic searches, nets whose wires pull-tight moved are re-stamped onto the grid and
exact-copper index from their smoothed octilinear geometry (preserving vias and narrow widths),
so every path and blocker list is checked against the copper the exported session ends with
(`bench/sweeps/2026-12-13_c2-item40-closeout`).

**Connection detours (item 120).** The report calls `connection_detours` in
`src/router.cpp` on the final copper. Prim's algorithm selects a tree of on-board
pad centres per net. Ties use the source and destination indices in the net.
Split track centrelines at pad, via and track contacts. Dijkstra's algorithm minimises
track length, then via count. Include retained fixed copper. Exclude zones and
plane fanout stubs. The tree describes pairs for measurement. Its open edges can
differ from the count of missing connections in a partially connected net.

`--detour-retry` runs in `src/router_cleanup.cpp` after verification and before the
final audit. On complete nets with measured paths it tries diagonal-first and
diagonal-last routes. It can replace a uniform-width two-pad via chain on the
first wire's layer. It also tries up to eight bent wires per net in export order.
Each trial keeps the layer and width. A replacement wire must keep the
centreline contacts at wire vertices and segment crossings on that layer.
If the original centreline touched a via or pad, the new one must touch the same
copper. If it passed through the centre, it must still do so. Contact at the
outer edges alone can leave an open circuit or a dangling via in KiCad.
A flagged pair must lose length or vias.
No pair can lose connectivity or increase either measure. The exact verifier
must accept the board. The first accepted path ends the trials for that net.
The pass skips protected, fixed, plane, guided and escape copper. It also skips
Kelvin, bus corridor, escape lane, QFN under-pad and power plane planning modes.
The normal route does not run these trials.

**Clean-up.** Each net with vias is then rerouted on the settled board, without sharing and with
vias priced three times higher. The result is kept only if it routes as many connections,
introduces no conflict, and has fewer vias, or as many vias and less track. The 3× reroute still runs before clean-up's second chance, which gives an incomplete net another
whole-board detour in the room that reroute opened. Two further passes then run as their own
profiled phases (`"via pair removal"` and `"layer-change reroute"`, each recording per-attempt
outcomes and expansion counts in `PhaseProfile::via_attempts`), on the same thread, in the same
fixed net order, and under a shared deterministic expansion budget (`max(40,000, 3.5%` of
pre-pass expansions`)`), so the detour cannot put a via back and post-cleanup search work stays
bounded. The first pass removes a via pair that returns to its entry layer: it searches between
the pair's neighbours on that layer only, with vias forbidden (`Ctx::forbid_vias`, part of the
heuristic and search memo keys), weighted A* (`1.5×`), an early capped B=4 coarse backward
heuristic (16,000 coarse cells), and a per-search cap of 4,000 expansions. The second pass
replaces individual via-bearing connections in place (Tier 1) by splitting the net's tree into
two components around that connection—skipping any connection that serves as a 3-way junction
for another component—and searching first with vias forbidden and then, if the connection has
two or more vias, with vias priced 40 times higher, under the same `1.5×` weighted B=4
heuristic-guided search and 4,000-expansion cap. Tier 2 retries small through-hole-only
multi-connection nets (2 to 6 connections) as a whole with early via-budget and join aborts.
Both passes check the pads joined to the net's tree before and after the change, including pads
joined by kept existing copper. Each pass restores the old route if any joined pad leaves the
tree, the routed count falls, the via count fails to drop, or a new conflict appears.

**Access after via removal (item 41).** If the shared budget is empty at the start of
`cleanup second chance`, the router can use the reserve from item 39.
Via removal can then open a channel to a pad.

The `post-via recovery` phase uses only the remaining reserve after at least one via
removal. It skips guided nets, plane fan-out and nets with more than one open connection.
The exact search must complete the net without a new conflict.
It does not move other nets. `--no-cleanup` disables cleanup, via reduction and this search.

**Off-grid pad access (item 41, C10).** With `--c10-pad-recovery`, the router tries the narrow-gap search after pull-tight and escape export.
For each layer and connection, the router tries up to 64 pairs of anchors on a common diagonal.
It checks the direct track first. It then tries up to 32 quarter-pitch offsets per side on each axis.
Each offset moves both ends of the diagonal. Two short tracks connect the ends to the anchors.

If these trials fail, the grid search adds local coordinates a quarter pitch on each side of the nearest terminals.
The pitch for this offset is the grid pitch with limits of 80 and 150 µm.
The board grid and the previous copper stay fixed.
This grid search uses one layer per path and adds no vias.

The two anchors must be at most 12 mm apart. The search adds a margin of 3 mm, then 6 mm.
It skips windows with more than 1,024 obstacles or 220 anchor coordinates per axis.
Each search stops at 40,000 expansions.

**Local via access (item 41).** If no path on one layer connects two pad groups, C10 searches all layers together.
The points of a square lattice are the candidates for corners and vias. The lattice has the grid pitch and a point at the center of a pad in the group.
The search covers the board. It uses the through via of the net class, and only on nets with that via.
Each step and each via must pass the exact checks against pads, fixed copper, routed copper and holes. A new via cannot touch a pad of its own net.
Costs are integers, and equal costs take the smaller point index. One thread does the search, so `--threads` cannot change the result.

A search of at most 100,000 points starts from each pad group. A group is closed if its search ends before this limit without a path.
The net then stays open, because each group must connect. `unrouted_details[].reasons` in `--report` names the pad,
the number of points and via sites in the closed region, and up to six nets with routed copper that refused a step.
If no group is closed and no path is found, the search tries again with a limit of 2,000,000 points from the smallest group and then from the largest group.
All searches for one net can use at most 8,000,000 points. The search does not start if the lattice for the board has more than 40,000,000 points.
A closed group is a result for this lattice, this via and the copper on the board. It does not prove that the board has no legal route.

The router adds the trial wires and vias to the obstacle index only after all pads on the net connect and the board passes exact verification.
If either check fails, the router discards all trial copper for that net and restores its count.
`--no-cleanup` disables C10. If you select C10 and `--pour-layer-cost` together, C10 applies its checks to the narrow-gap search.

The parallel pass can propose two changes to different paths on the same net in one wave.
Before the router accepts a second path without vias, it splits the current tree again at the proposed cut.
The two endpoints must touch opposite components, in either order.
If they do not, the router defers the change as a `wave_conflict`.
This check protects branches without pads when an earlier change removes a junction.
The [Glasgow trace](../bench/sweeps/2026-12-17_glasgow-transition/README.md) shows the two cuts.

**Pad contacts on vias.** A path records only the layers where it enters and leaves a via.
The router also checks the copper of each open pad against the via radius on each layer in the effective span.
Only vias on the connected tree can add a pad contact.

The serial and parallel cleanup checks keep these contacts when they remove vias.
The connection count, pad reasons and `--explain-unrouted` use these contacts.
The search and repair passes keep their original grid nodes.

**Physical layer costs (item 909).** `src/layer_direction_profile.cpp` parses the project
object and the `router_profile` field in `src/routing_plan.cpp` with the same strict schema.
`src/native_plan.cpp` also checks the native copper stack.
The profile accepts only canonical copper names. Each name must occur once in the input.
The grid binds names in physical order before it computes costs.
`src/router_grid.cpp` multiplies the resolved via cost and builds eight costs per layer.
Avoidance multiplies the planar cost after the split-plane and layer rules.
The optional global graph uses the horizontal and vertical entries.
Only the fine grid distinguishes the two diagonal axes.
These costs guide search. They do not constrain later cleanup or change the exact verifier.
Without a profile the grid uses the original arithmetic.
`src/native_checkpoint.cpp` includes the effective profile in the resume checks.

**Plane fan-out.** A net passed to `--skip-net` that has a DSN `plane` (a copper pour KiCad
exported) isn't routed as a tree. Each of its pads with no copper on one of its pour layers gets
an independent connection instead: a search from the pad to any legal via site within
`--plane-fanout-um`, inside the pour outline and outside its windows, at least the via radius
plus the net's clearance from their edges, so the refilled pour reaches the via. These stubs
take part in negotiation like any other connection.

**Clearance report.** For `--report`, `src/clearance_metrics.cpp` uses the final copper
after all stages and any checkpoint restore. It uses `board_as_written` and the static
obstacle model to include retained copper and the correct via spans. A spatial index
limits the search to pairs that can decrease the minimum ratio or meet the 1.10 limit.
The search includes the largest possible custom rule, even if that rule applies only
to a specific pair or area. The report uses the original rules without safety margins.

For saved plans with native stages, `src/native_plan.cpp` and `src/native_plan.hpp` use
the PCB, project rules and CLI floors. They map the DSN and PCB copper layers in order
and reverse the Y axis. The pair router and skew tuner run in one transaction. The next
route sees the accepted pair tracks and vias as fixed copper. Length matching protects
the accepted nets from pull-tight. Teardrops use the last accepted board after cleanup.
The runner checks connectivity and clearances before it keeps the candidate PCB text,
net protection, options and session. If a pair fails its check and releases copper, the
stage retries other refused pairs individually. Each accepted pair stays in place.

The router uses the estimated fill for route selection. For a skipped net with a pour,
`routing_plan.cpp` counts the connections again after the last copper change (item 396).
The first count uses pads, tracks and vias. The second count adds each filled polygon
as a separate conductor on its copper layer. KiCad supplies these polygons and the open
connections for each net. The final count cannot exceed the number that KiCad verifies.
Direct routes and plans use the same counts for the report, audit and exit code.
A DSN alone gives no verified fill. A saved fill can be stale after a rule change.

With a native board, `native_plan.cpp` asks KiCad to refill a temporary copy for this check.
The check does not change the routes. A plan can reuse the result of an explicit refill
until the next copper change. A rollback restores the check for the board that the plan keeps.
If the checkpoint writer selects an earlier session, the plan discards the last fill.
It checks the selected copper again before it sets the final metrics and verdict.
The second check cannot change the selected route.

A native `verify` stage with `refill_zones` runs
KiCad 10.0.9 on temporary copies of the input and the candidate with the project rules.
It compares DRC errors by type and position and counts open connections after refill.
For a divided pour, repair first raises the cost of its layer. The second attempt adds
wire keepouts. A failed repair restores the last successful refill, if there was one.

With `--pcb-in`, `match_rule_areas` identifies an unnamed DSN polygon that the KiCad
or HyperRoute exporter wrote for one native rule area. The copper layer, track and
via restrictions, outline and each window must match in nanometres. An ambiguous
copy keeps the DSN clearance. For a native rule area the pair router, grid and
verifier measure from the copper edge and keep the static margin. A via uses its
own copper diameter. The area adds no hole-to-copper rule. For a separate DSN
keepout the pair search includes the net clearance and the same hole rule as
the verifier.

For a route stage with `clearance_scale` above 1, `routing_plan.cpp` copies the board.
It multiplies each net clearance after the board minimum and caps the increase at 500 µm.
The router adds its usual safety margins. The stage keeps the original board and options
for the next stage and the verification checks.

**Minimum and nominal values (item 499).** A route stage can set `track_targets`.
The model is in `include/kr/track_targets.hpp`. The implementation is in `src/track_targets.cpp`.
Without these targets, the route stage uses its usual path.

Before the search, the stage checks each nominal value against the minima of all matching targets.
It checks both orders of a net pair and includes part minima at the applicable pads.
Width targets share a minimum only where the classes, layers and areas overlap.
The report gives each minimum before the safety margin. The verifier checks the margin.

The router first tries the nominal values together on a copy of the board.
A pair target adds a symmetric clearance rule to the negotiation for both net classes.
A part target adds clearance to the copper of each pad on the part.
An edge target increases the clearance to the outline and the cutouts.

For an incomplete route, the router also tries the width floor, the clearance floor and both floors together.
The first trial with the most connections wins. All trials share the time limit.

The width check uses the class, the copper layer and the rule areas that each interval intersects.
The router checks each increase against static obstacles and the other routes.
It uses the session resolution for width changes. It checks pad connectivity on each changed net.
The exact verifier checks the result against the minimum rules and the safety margins.

The report gives the length of each straight section below target.
For a gap, the router clips the centerline against the obstacle at the nominal distance plus half the track width.
The native checkpoint keeps the same sections.

**Pull-tight and copper audit.** After export, wires are straightened geometrically (`smooth.cpp`)
in four stages: (1) merging degree-2 same-layer, same-width wire-to-wire splices, (2) straightening
runs of grid steps between fixed vertices into one octilinear segment or a 45° dogleg when shorter
or fewer segments, (3) pulling tight across degree-3 T-junctions when sliding the branch attachment
along a straightened trunk strictly reduces total wire length, and (4) sliding interior parallel
segments away from close-running foreign tracks where open room exists on the opposite side. Fixed
vertices are wire ends, junctions with other wires or vias of the net, and points needed to keep
touching a pad, or the net's own fixed copper (existing tracks and vias, reserved escapes), the run
passed over. Every candidate segment is checked with exact geometry against pads, keepouts, the
edge, and other nets' wires and vias (including hole clearance), so it can't introduce a violation.
`--no-cleanup` turns it off too. After exact verification, `detail::audit_copper()` (`smooth.cpp`)
counts report-only quality metrics on the surviving routed copper (vias, segments, track length,
90° and acute corners, stubs, vias inside single-layer SMD pads, neck-down vs other width changes,
and parallel close-run length) for `--report` JSON and `tools/bench_history.py`.

When the CLI writes the route report, `route_quality.cpp` and `route_quality.hpp` read the
final session copper. They do not change the route or the score. The saved-board reader in
`tools/compare_routes.py` gives the copper graph to `tools/route_quality.py`.
See [route quality](BENCHMARKS.md#route-quality) for the definitions and limits.

**Move a part after routing (item 504).**
`include/kr/auto_part_move.hpp` and `src/auto_part_move.cpp` provide `auto_part_move()`.
The caller gives the KiCad board text, a list of references, a displacement limit and a region for each origin.
The operation tries each part once in list order. An empty list changes nothing.
The grid starts at the original position. Its default pitch is 10 µm. The maximum radius is 512 steps.
The search uses increasing squared distance. For a tie, it tries the larger X offset first, then the larger Y offset.

The operation changes only the footprint origin and the track ends on its pads.
Each bend, branch, via and far pad stays fixed.
The operation compares physical contacts on each layer and checks the area that each track crosses.
For a path with two legs, item 500 also compares the contacts and the order of passages.
Only the first pad position can change in that comparison. The span check excludes keepout records.
The placement check and the CPU clearance verifier use the complete board with the keepouts.

The operation keeps locked copper, tuned nets and differential pairs fixed.
It checks declared pair limits, courtyards, pad and hole clearances, board edges and connectivity.
It refuses geometry that it cannot check. This includes arcs, copper pours, blind vias,
custom or rounded rectangle pads, non-plated holes and ambiguous branches.
A custom clearance rule also prevents a move.
The selected position must remove the most violations without a new violation.
For equal results the shortest move wins. The report gives both positions, the distance
and each corrected violation or the reason for refusal. A refusal keeps the input bytes for that part.

**Native topology lock (item 500).**
`include/kr/topology_lock.hpp` and `src/topology_lock.cpp` provide a separate C++ operation for one bend.
Two segment UUIDs identify the span and its direction.
The operation checks native locks, protected length groups, tuned spans, differential pairs and the caller's protected nets.

It checks fixed and selected objects for duplicate geometry fields and lock declarations.
A bare `locked` token and a `(locked ...)` field count as two declarations.
The check compares UUIDs without regard to letter case. Net names remain case-sensitive.

The operation changes only the two coordinate pairs at the common point.
It reads the new bytes again before it compares the two paths.

The axis with the larger distance between endpoints sets the direction of the test.
The path crosses each line perpendicular to this axis once between the fixed ends.
The record gives the end contacts in path order, both layers, the via spans and the side of each obstacle in order.
The side test uses exact orientation in nanometers.

Each leg sweeps a triangle. The distance check includes the track radius and the complete obstacle shape.
At an end, a branch must point away from the leg or form a right angle with it.
The minimum gap to other nets and the board edge must increase and exceed the supplied floor by at least 10 µm.
The operation returns the original bytes if it cannot prove the move safe within these limits.

**Interactive Gloss and Retrace** (item 656).
`InteractiveGlossEngine` holds the original board and the current `RouteResult`.
The selection is the union of the named net indices and individual wire and via indices.
An empty selection changes nothing. Pass the native board at construction to protect
locked copper and the nets owning editable length patterns, including unlocked leads.
An invalid pattern fails the same ownership check as a pattern edit.

Gloss joins selected pieces of equal width at two-way junctions. Retrace uses the net
width, active rule bounds and same-span via padstack. For a pair, supply the output of
`resolve_diff_pair_rules` and select both parallel, horizontal or vertical runs with
matching extents. The two runs move together and the gap check includes their leads.
Arcs and partially kept wires stay in place. The preview lists skipped shapes and
protected items. A failed clearance, gap, session or connectivity check refuses the
entire gesture.

The preview and apply calls make the same trial on the current revision. Replacing
existing copper marks its original index removed and writes the replacement as routed
copper. Read the board and routes together, as for session export. Refresh indices
after a commit, Undo or Redo. A failed edit leaves both history stacks alone.

**Post-route pad entry** (`--route-tidy`, off by default).
`include/kr/route_tidy.hpp` and `src/route_tidy.cpp` select only `straight_pad_entry` for the CLI.
The [29-board check](../bench/sweeps/2026-12-21_item139-29boards/README.md) excluded jog removal and via-pair removal.
The report identifies both passes with `enabled: false`. Unit tests select each pass separately.
The guard protects declared tuned nets and meanders, coupled pairs, locked or kept copper, and teardrop junctions.
The native board data must reach the guard for it to read native annotations.
For each edit, the router checks exact clearance, pad connections, plane contacts and track ends at session resolution.

Each straight segment or arc is a track. A track end must overlap copper of the same net on the same layer.
The bounding boxes exclude distant pairs. For an arc, the check uses the distance to the curve and the width of the arc.
If another track overlaps both ends, it connects only the end nearest to one of its ends.
If the distances are equal, it connects the second end. A pad or via can connect both ends.

The router compares open ends by layer and position. It counts each open end at that position.
It rejects an edit that adds an open end, even if a different path keeps the pads connected.
`ImprovementGate` restores the previous route if the pass fails a check or does not improve the score.

**Post-route taut-path corridor shortening** (`--taut-corridor`, off by default).
`taut_corridor_shorten()` in `src/smooth.cpp` (declared in `include/kr/route_tidy.hpp`, item 242) runs after exact verification.
It uses `collect_protected_intent()` to leave length-matched nets, differential pairs, bus-guided nets, policy nets and locked or teardrop-annotated copper unchanged.
For each eligible wire, it runs free-angle visibility shortcutting, circumscribed outer-tangent obstacle wrapping, inward corner pulling and degree-3 T-junction relaxation inside the free corridor bounded by neighboring copper, pads, vias, keepouts and the board outline, reduced by the net's width and rule clearance.
Every vertex is quantized to session resolution before checking clearance, exact integer winding-number homotopy (`kr::exact::orientation`), self-crossings (`kr::exact::crossing`), candidate order (`kr::exact::order_candidates`), physical connectivity (`route_tidy_connectivity_preserved`) and exact verification (`verify_routes`).
If a candidate fails connectivity or exact verification, the pass restores the net's copper byte for byte.

**Post-route arc fillets** (`--arc-fillets`, off by default).
`apply_arc_fillets()` in `src/smooth.cpp` (declared in `include/kr/route_tidy.hpp`, item 243) runs after exact verification and before `detail::audit_copper()`.
It uses `collect_protected_intent()` to keep length-matched nets, differential pairs, bus-guided nets, policy nets and locked or teardrop-annotated copper unchanged.
For each eligible corner, it tests tangent circular arcs at `1 nm` grid coordinates against exact arc clearances (foreign copper, pads, holes, keepouts, board edges, DRU rules and routed neighbors), quantized `.ses` chord clearances (`arc_chord_count` / `arc_chord_error` with `<= 0.5 um` sagitta from item 315), corner-triangle homotopy, self-intersection, same-net pad/via contact preservation, physical connectivity (`route_tidy_connectivity_preserved`), whole-board `verify_routes()` (`verify_routed_arcs` in `src/verify.cpp`) and Item 244 `check_ses_clearance_preservation()`.
If any check fails, the pass restores the net's copper byte for byte.
The CLI writes native KiCad `(arc ...)` tracks to `--pcb-out` (checked by the spatial-bucketed `check_kicad_edit_clearance_preservation()` in `src/kicad_pcb.cpp`) and writes bounded chords to `.ses` via `write_ses()`.

**Tangents around round pads** (`--tangent-paths`, item 496, off by default).
The router runs the taut corridor pass and then the arc fillet pass.
For a complete net, `tangent_path()` in `src/smooth.cpp` joins the fixed endpoints of a wire on one layer.
The old path must advance along the axis between these points.
The projection of each round pad onto this axis gives its order.
The sign of the radius selects the side of the old path for the common tangent.
The radius includes the pad, half the track width, the clearance and an allowance for chords and coordinate precision.
An integer winding number check rejects a change of side at a foreign obstacle.
Both output lengths must decrease against the straight path and its fillets.
The arc fillet pass checks the exact arcs and the session chords and can restore the complete net.
The taut and fillet passes keep the pad safety margin inside polygon contacts because a DSN polygon can extend beyond a rounded pad corner.
For a polygon, a straight leg must still make contact. KiCad 10 can miss contact at the middle of a native arc.
The session connectivity check uses the rounded via positions, track widths and chord endpoints.

**Escape lanes** (`--escape-lanes`, off by default). The planner checks the proposed
lanes against the board and each other. On BGA arrays with a pitch of 500 µm or
less on both axes, the lanes are guides. A pair of exits can guide the search
even if fewer than half the pads have an exit. When one such BGA has guides,
all connector lanes on the board also become guides. A fixed connector exit
can block a route at the other end of a BGA net.

The planner checks for a common routable net between a connector with lanes and a BGA with proposed exits.
If no BGA covers half its routable pads, the planner discards the full stage plan for this combination.
The report gives `mixed_escape_rollback` for each discarded region and keeps earlier reasons for other regions.
The [net counts](../bench/sweeps/2026-12-19_item94-escape-lanes/README.md#losses-by-net-after-pr-278) show losses outside the common nets.

On a fine-pitch BGA, another lane can block a via exit that clears the board.
The planner keeps the first such exit per pad in `contested_guides` if the pad has no accepted exit.
The region must have at least two accepted exits. These extra guides do not increase the pad count.
They add no fixed copper. A rollback removes them.

After the tracks are made straight, `trim_lane_copper()` (`src/router_escape.cpp`) cuts each used lane
at the last copper that it joins. KiCad reports a track end that does not overlap other copper, so
the lane ends at the nearest point to that copper, not at the last point where the edges meet. A piece
that joins nothing is removed. Each other contact stays, and copper of the board does not change.

With `--allow-partial-vias`, the planner
also checks the permitted blind vias and microvias. Each guide includes only the
cells on its pad layer and its exit layer.

In the first negotiation pass, A* adds one step of cost to a track move next
to a guide of that net. A move on the guide has its usual cost. The guides
add no terminals or fixed copper. The search selects the actual via and checks
its span. Later passes use the usual costs.

The report marks each such region as `negotiable`.
The proposed lanes contribute to `pads_escaped` and `escape_vias`.
Only fixed lanes contribute to `pads_used` and `escape_vias_used`.

For sequential route stages, the report keeps one row per component.
The last accepted stage that proposed lanes for a component supplies its row.
A later inspection with no lanes cannot replace those proposals.
The totals and the set of layers come from the retained rows.
An empty selection or a stage that the runner rolls back leaves the report unchanged.

**Escape planner** (`--escape-planner`, on by default). Before routing, every severely
fine-pitch SMD pin of a 4-sided hollow perimeter package (eight pins or more, no pad copper inside
the central 50% core, at least three pins in the middle 70% of each of the four sides — targeting
QFPs while skipping BGAs, QFNs with a central exposed thermal pad, 2-row SOP/TSSOPs and 1-row
connectors — whose gap to its nearest neighbour pad cannot fit a track with clearance and cannot
fit even a bare default track width, `gap <= w_def_`) gets a candidate list of escapes: a stub from the pad centre to a via,
straight out from the row or as a 45° dog-leg of up to three cells, outward or inward (under the
body), at the nearest legal distance first. A stub is the net's width; a wide net may fall back to
the default width only when the whole stub stays inside its pad's neck-down zone (`--neckdown-um`,
the same zone the router allows a neck-down in). Candidates are checked with the verifier's own
static rules (`detail::StaticChecker`, including `edge_clearance_um`). Then the most constrained
pins choose first, each taking its first candidate clear of the escapes already placed (copper
clearance, hole-to-hole, hole to copper). Along each row the preferred side alternates, so
neighbouring vias don't sit side by side. A part where fewer than half the fine-pitch pins found an
escape keeps none, because a few escapes only fence its other pins in.

The router works on its own copy of the board, and the escapes sit in it as existing copper of
their nets: other nets keep clear of them, and their own net may cross them. The via (on every
layer) and the grid cells whose centres lie on the stub join the pad's terminals. Two escapes of
one net may touch but their vias may not overlap. Pull-tight smoothing runs while the escapes are
still fixed copper, and keeps a wire touching any same-net fixed copper it touched, as it does for
pads. Then `finish_escapes()` emits an escape's stub and via when another layer of its net touched
it, emits only a safely trimmed same-layer copper stub (omitting the dead-end via) when only the
pad's own layer touched it, and drops unused escapes, so an unused escape costs nothing.

**Manual traces** (`include/kr/manual_trace.hpp`, `src/manual_trace.cpp`). One
`ManualTrace` command keeps the start pad and its net. A cursor move checks the
draft path, including each via and each foreign pour. The preview gives the
width, clearance, rule names and CPU findings. A blocked cursor can move again.
A refused click discards the draft. The command compensates for the CPU
verifier's 1 nm file conversion tolerance. Before it changes the board, it
checks the pad groups on a copy with the new copper. Undo removes all segments
and vias together. A change to fixed copper prevents a stale command from
changing the board.

**Pair and part drag** (`include/kr/pair_part_drag.hpp`, `src/pair_part_drag.cpp`). `PairPartDrag` moves one footprint or two coupled spans on a preview board. Supply pad and part locks, pair limits and propagation data. The command checks clearance and connections before it accepts a position. One undo restores the pads and wires.

**Interactive shove** (`include/kr/pns_shove.hpp`, `src/pns_shove.cpp`).
`PnsShoveEngine` owns the board and a parallel list of true circular arcs.
Select a fixed wire, arc or via by kind and index. Each preview starts at
the last commit and rounds the requested displacement to nanometres.
Walkaround bends a run around an obstacle. Flipping posture changes the
pass side and exchanges the long and short approaches to pads. Push and
shove moves connected copper in the drag direction, resolving the tightest
clearance first and breaking ties by ID. Hug and push also searches for a
shorter displacement against a wall. The depth and placement limits bound
the search, so a refusal can occur even if another path exists.

Supply tuning and lock data in `PnsRules` and identify coupled runs by wire
index. Paired runs move together. The engine checks their gap through the
bends and total length skew, including the supplied fixed difference.
The preview reports clearance reserve or the blocking object and shortfall.
The independent route verifier checks replacements before publication.
A move must preserve existing contacts and pad connectivity. A refusal or
posture change drops the draft. Commit and undo exchange whole layouts.
The batch router does not use this command. The replay and live board
checks are in `tests/test_pns_shove.cpp`.

**Trace drag** (`include/kr/trace_drag.hpp`, `src/trace_drag.cpp`). Select a
fixed wire and the first point of one segment. `TraceDrag` keeps both ends
in place. It tries a parallel path through the cursor and shortens either
side to clear obstacles. Only `AllowShove` can move other nets. It tries
up to four permitted segments on different wires in steps of 250 µm, to
a limit of 2 mm. The preview and the result identify each original segment
and give its replacement path. A blocked path can fail even when a longer
path exists.

Supply the native board or the protection data for tuned paths and pairs
that the board model does not identify. Locks and protection apply to the
selected segment and to each shove. Pads and vias stay in place. The CPU
verifier checks the replacements together. The command checks connections
to pads, planes, vias and branches before it swaps the wire list. Cancel
discards the preview. One undo restores the original list if the copper
still agrees with the result. The default router does not use this command.

**Via insertion during a trace** (`include/kr/trace_via_insert.hpp`,
`src/trace_via_insert.cpp`). `TraceViaInsert` starts at the centre of a pad.
Use `preview` for a straight or diagonal segment. Use `press_v` to show the
via, the two layers and the width on each layer. A temporary `ManualTrace`
checks the target layer at the via. A click adds the segment and the optional
via to the draft. Use `preview_pad` to select the last pad. Only `accept`
can apply the complete path. It checks the draft again before the CPU checks
clearance and the pad connections. One Undo removes the complete path.

**Incremental routing** (`--incremental`, on when the DSN has wiring; `src/existing.cpp` and
`src/router_incremental.cpp`). Existing copper (the DSN's `wiring`) used to be only an obstacle,
so every connection was routed again around it. Now:
- *What it connects.* The wires are split into straight pieces, and pieces, vias and pads of each
  net are joined where their copper touches, by exact geometry (union-find; touching means a gap
  of at most 0.5 µm, the rounding of DSN coordinates). Copper of different nets never joins, even
  where it overlaps. Each connected group with two or more elements is a *group*.
- *As part of the tree.* A group's pads join a net's tree together, in one step and with no
  search, and those connections count as routed (`connections_existing`). The group's first pad
  holds the whole group's terminals: its pads' grid cells, and the cells whose centres lie on its
  copper where the net's track fits (the way an escape stub joins its pad). So a new connection
  may start from, or end on, an existing track part-way along it, and a group joins the tree
  from whichever of its terminals is cheapest. A net's routed count is its pads less the parts
  they form (`routed_count`), a group being one part, so a group the tree can't reach still
  counts its own connections. The same count is used where the endgame or repair takes a net's
  routing away: what existing copper joins stays joined, and it is each net's routed count
  before routing starts, so a run stopped early (time limit, cancel) still reports it.
- *Plane fan-out.* A skipped net with a pour gets no new via from a pad whose group already
  reaches a pour of the net (a track to a via into the plane); that pad counts as existing.
- *Selection.* `--only-nets` and `--only-parts` mark the other nets *not selected*: not routed,
  no plane fan-out, not counted in the totals. `--reroute-nets` nets are always routed.
- *Manual copper.* For `--preroute`, the strict JSON reader in `src/routing_plan.cpp`
  uses `verify_routes` on each segment and via. A private board holds earlier paths
  and vias as fixed copper. Only a complete file adds locked copper to the board.
  For `--reroute-box`, the CLI selects one exact net. The removal pass keeps
  locked items (including DSN types `protect` and `fix`), segments with either
  end on or outside the boundary, and vias with centres on or outside it.
- *Removal.* Before the grid is built, `--reroute-nets` removes those nets' copper, and
  `--drop-dangling` removes the selected nets' copper that no longer reaches a pad: a piece or
  via touching at most one other element (a pour of the net counts as one), or a piece with a
  free end whose every neighbour touches its other end (a stub off a junction) when those
  neighbours touch one another without it, repeatedly, so it walks back from each loose end to
  the first junction; then any island with no pad or pour. A piece whose middle joins two others
  is kept even if its ends overhang, and so is a stub whose end cap is the only bridge between
  its neighbours (two pads joined by a track's end). The working board
  loses that copper (a wire losing only some pieces is split into the runs left), and the result
  says what went (`fixed_wire_removed`, `fixed_via_removed`, the kept parts, `removed_copper`),
  so `write_ses` leaves it out. KiCad's session import replaces all tracks with the session's,
  so the session must repeat every piece that stays, and it does, number for number.
  Direct `--pcb-out` instead matches the removed pieces one to one against native copper
  and restores kept runs of a split wire. An unmatched or locked removal stops write-back.
- *Pour contacts.* A fully rerouted net can lose its only track into a pour. For a complete
  single-layer route of uniform width, `reconnect_pour` checks for a removed endpoint inside
  the pour and outside its windows. If no pad or new track touches the pour, it tries both
  shortest 45-degree paths from the nearest route vertex to that endpoint, bounded by the
  removed track length on the layer. The exact verifier must accept the result. A pour
  contact adds no pad connection to the totals. KiCad still has to refill the board.
- *Existing violations.* Existing copper is checked against the board's own rules, without the
  router's margin (`detail::StaticChecker`); a piece that breaks one is kept and reported
  (`existing_violations`). Fixed nets never move.

Cost: on coldfire with C105 moved, the old behaviour took 380 s and still left the board
incomplete. Incremental with `--only-parts C105 --drop-dangling` takes 0.9 s. Re-routing every
incomplete net instead (no `--only-parts`) takes 3.9 s, of which the static build is 1.2 s (and
clean-up 1.4 s), so building the grid over only the region that changes was not needed to meet
the plan's 10 s. Measured on four moves on coldfire (0.6 to 2.9 s)
and three on pic_programmer (0.1 to 0.3 s), every one with 0 new DRC violations and no more
unrouted connections than the full route. KiCad's DSN export writes coordinates to about six
significant digits, so existing copper more than 100 mm from the origin comes back from a round
trip moved by up to 0.5 µm; that is KiCad's rounding, in every DSN round trip of existing copper.
`tools/incremental_check.py` is the test (route, move a part, re-route, check with KiCad); the
`kicad-roundtrip` job runs it on pic_programmer and `incremental-gate.yml` weekly on coldfire.

**Safety net.** `verify_routes` re-checks the result with exact geometry (tracks, vias, holes,
pads, keepouts, edge). Touching or overlapping copper is always a violation, even when the
required clearance is zero. Any net it flags is removed and reported as unrouted. It has not fired
on the demo boards.

With `--report`, the CLI checks the final route again. The `verifier_violations` list gives the
measured gap, both positions and the layer for copper clearance errors. The round trip uses
this list for the [clearance comparison](BENCHMARKS.md#tracking-progress). It excludes
`existing_violations`, which describes the input copper.

The test program `kr_verify_fixture` reads straight tracks from a two-net `.kicad_pcb` board or
wires and pads from an exported `.dsn` file. It calls `verify_routes()` and uses the CLI report
writer. The Python test checks the same fixture with live KiCad DRC, including a round-rectangle
corner-arc pad exported to DSN and a copper arc track. Only the junction test requests all track
errors. A separate unit test supplies a synthetic verifier gap.

With the argument `replay`, the same program checks supplied paths on a DSN board. The tool
`tools/designer_replay.py` uses it (item 227). For each connection that a routed board leaves open,
the tool finds the designer's path between the two pad groups. It gives the path a class for each
property that the router cannot make. The program checks each path three times: with the rules and
the router margin, with the rules only, and against the other copper of the designer. The
[ledger](../bench/sweeps/2026-12-22_item227-designer-copper/README.md) has the results.

### Blind review of six pairs

`tools/review_time_study.py` (item 285) checks the six inputs and the default routes against
the [study record](../bench/sweeps/2026-12-28_item285-review-time/README.md).
It removes route identifiers and gives the reviewers the same two candidates per board.
The coordinator keeps the seed and the key outside the packet. Two independent forms and
their separate SHA-256 receipts are necessary for the report. The archive command gives
no scores if Lee cannot get a second reviewer.

### Manual TopoR Lite comparison

`tools/topor_lite_adapter.py` (item 505) gives both routers copies of one KiCad export and the
same project rules. It records the operator's choices and checks the input and session hashes.
`tools/kicad_roundtrip.py` imports both sessions twice with KiCad 10.0.9.
`tools/connectivity_score.py` checks the pad groups. Each new DRC error fails the result.
The [procedure](../bench/sweeps/2026-12-28_item505-topor-lite/README.md) excludes manual times.

### Review record

`tools/review_record.py` (plan item 277) joins the files of one round trip for a person who must approve
the board. `tools/kicad_roundtrip.py run` writes `NAME.run.json` as its last step: the options, KiCad's
connection counts, the hash of the router, and the hash of each file of the run. The tool stops
if a hash is different. It then runs `--audit-board` on the routed board, or reads an audit file whose
`input_board_sha256` is that of the routed board. It writes `NAME.review.json`
(`tools/review_record.schema.json`) and `NAME.review.html`.

- **Bytes.** The record has no date, duration or local path, and each list has a fixed order.
  `prepare` and `import_ses` seed KiCad's UUID generator from the hashes of their input files.
  `prepare` also gives a new UUID to each footprint that shares one, because KiCad then sorts by memory address.
  The two boards thus have the same bytes for the same inputs. Different inputs give different UUIDs,
  because `violation_signature()` uses them as the identity of a violation.
- **Counts.** KiCad cuts a DRC list at 199 rows for each type, and at 499 for clearance and open
  connections. The totals therefore come from KiCad's connectivity. The record names each cut list.
- **Open pins (item 379).** `run` copies the schematic of the source board into `NAME.schematic/`, and `NAME.run.json` has the
  hash of each sheet. The tool runs `kicad-cli sch erc` on the copy. KiCad gives exit code 0 when a sheet is absent
  or when it cannot load a sheet below the first one. So the tool examines the list of the sheets first, and runs the ERC on each sheet file.
  A sheet that KiCad refuses gives `not run`. The part and the pin number join an ERC error and a finding of `audit_open_pins()`.
- **New audits.** A section of the audit file that the tool does not know goes into the record whole.
  `tests/python/test_review_record.py` compares the known sections with `format_unified_audit_json`.
- **Zone refills (item 448).** `--compare-zone-fill-drc` saves the first refill on a private copy.
  The second pass starts with those bytes and the same project rules.
  `tools/kicad_roundtrip.py` uses the KiCad polygon operations to compare zone unions by layer and net.
  It checks the teardrop outlines and fills separately. A pad contact can change without a change in total area.
  The check compares pad contacts and connected groups by physical pad position, reference, pin, layer and net.
  It ignores UUIDs and the order of the records.
- **The reviewer.** The tool writes empty fields. It does not replace a record that a person completed.
- **Review anchors (item 412).** `tools/review_anchors.py` reads the routed board and the copies of the schematic sheets.
  It compares a note with the catalog of the specified revision before it looks for a target in the new catalog.
  A change to the rules or review coverage invalidates each prior decision. The original note stays in the record.
- **Design rule changes (item 398).** With `--baseline-project` (`.kicad_pro` or `.run.json`) or
  `--baseline-custom-rules`, `tools/review_record.py` compares hash-identified baseline and candidate
  board minima, net classes, assignments, patterns, ordered custom rules, DRC severities and exclusions.
  It uses KiCad 10 reverse evaluation order, `severity ignore` shadowing, Kleene three-valued condition
  evaluation, board UUID lookup for exclusions, and item 187/351/374 diagnostics to separate proven
  effective-limit changes from possible matches and unresolved scopes. Formatting-only edits give no
  rule change. Missing or unreadable snapshot files fail with an error, and malformed custom rules mark
  `rule_changes.status` as `incomplete` (`all_clear: false`). Optional `--rule-approvals` binds
  explicit human reasons and decisions to exact change and rule-file hashes; board approval alone leaves
  every rule change unapproved.

## Constraint workbook (item 654)

Construct `ConstraintWorkbook` with the board, project rules, optional custom rules and
protected cell minima. The workbook owns that snapshot. Create a new one when copper
changes. A preview compiles a copy, compares the effective limits on each copper layer
and reports only violations that appeared or disappeared. It keeps the winning rule
name and source kind. Use `engine().explain_rule` for the complete candidate list.
A commit accepts only a valid preview of the current state. Undo and redo restore
whole compiled states, including formula inputs. A new edit clears the redo history.

Use `class` as the first heading for class fields or `clearance` for a matrix. Label
each row by class. Columns can be any subset in any order. For example, paste
the following on one layer to set two symmetric pairs.

```csv
clearance,Bus,Supply
Bus,8 mil,0.4 mm
```

A blank skips a cell. A dash removes its local value. CSV and TSV support quoted
fields. Call `reference` for a cell's formula name. For example, `2 * class.Bus.width`
can set the via diameter. Lengths use um and skew uses ps after evaluation. The
JSON document stores the local edits in key order. Each row holds class, field,
other class, layer, region and expression. Load it against the same board and
trusted floors with `preview_json`.

A pair applies in either direction. A layer overrides the global pair and a named
region overrides both when both objects are inside it. A layer in that region
wins over its layer-independent entry. These four scopes use priorities −4
through −1 so ordinary project custom rules still take precedence. Width and
clearance checks use the resolver's effective values. The copper pass compares
track widths and sweeps nearby shapes on common layers, including retained
arcs, pad lands, vias and filled zone polygons. It does not refill zones.

## Routing with a stackup profile (item 741)

Use the C++ workbook API for a native KiCad board. The default router uses no profile.

1. Set the class, physical layer, region, frequency and targets in a version 1 `RoutingProfile`.
2. Mark the adjacent reference foil for microstrip or both adjacent foils for stripline.
3. Set the process pitch in micrometres. Use a whole number of nanometres.
4. Set equal limits to fix a dimension. Otherwise, give the solver a bracket for that dimension.
5. Call `preview_profile`. Check the affected nets and any rule conflict before `commit`.
6. Call `route_profile` with the net, layer and current stack. For a pair, supply its positive net and intent.
7. Set `LengthMatchOptions::xsignal_profiles` to the returned `profiles` for length or delay tuning.
8. Use `measure_profile_copper` on the saved board. Supply the current project rules when available.

The solver rounds the width before it solves for the pair gap. It checks both impedances
at the rounded dimensions against `tolerance_ohm`. A missing reference, a rule conflict or
a failed target prevents acceptance. The workbook checks protected minima across class
assignments. The pair check uses a conservative clearance bound across possible rule areas.

The router accepts two unrouted pads per net on one layer. It supports microstrip and
symmetric or asymmetric stripline. It refuses vias, arcs and uncoupled pair sections.
The width tolerance is 0.000001 µm. Each pair leg must maintain the edge gap within
0.002 µm along its full length. The delay record uses the copper length and the
solver rate in ps/mm. It reports the optional glass-weave range separately.
These estimates assume continuous reference planes. They do not verify plane coverage.

Keep the workbook alive while you use its rates. A change to the workbook, undo or redo
invalidates them. Use `bind_profile` again after each change. Rebuild the workbook after
a board or project edit. Load the saved definitions with `preview_json` and check them
before commit. The workbook checks the embedded stack manifest at the material reference
frequency. Without a manifest, the native stack must match the sampled stack at the
profile frequency. The profile supplies the stack if the board has none.

## Adaptive circuit blocks (item 895)

Use the C++ API in `include/kr/adaptive_block_reuse.hpp`.
The engine in `src/adaptive_block_reuse.cpp` checks each layout separately.

1. Describe the schematic once in a `kr::reuse::Block`.
2. Give each net one source pin and one sink pin.
3. Set the impedance targets, tolerance, frequency, clearance, edge distance and delay limit.
4. Set the skew limit for each pair.
5. Set the minimum width for each power link.
6. Supply a named `Layout` for each board.
7. Map each logical net to one physical net and its two lands in source order.
8. Supply the stack, region, signal layer, outline, cutouts, keepouts and process limits.
9. Call `kr::reuse::qualify(block, layouts, workers)`.
10. Read the tab-separated report from `kr::reuse::format_matrix`.
11. Save each passing row's `board_text` as a separate `.kicad_pcb` file.
12. Save its `project_text` in a new `.kicad_pro` file with the same base name.
13. Run `kicad-cli pcb drc --refill-zones --severity-all --exit-code-violations` on each board.

Keep the two files together. KiCad uses the project edge clearance when it fills the reference planes.
Do not replace an existing project with these minimum rules.

Use printable ASCII identifiers without spaces for nets, terminals and footprints.
Use micrometres in the KiCad board frame. Put vertices, round lands and project floors on the 1 nm grid.
Each physical terminal has a unique reference and pad number.
An optional return net connects two plated lands to the reference planes.
Without that net, the reference zones have no net assignment.

The engine applies the largest applicable floor.
Standalone KiCad 10.0.9 boards use at least 200 µm for track width and clearance.
They use 500 µm for edge clearance, 300 µm for drill diameter and 100 µm for the annular ring.
The engine uses the item 741 process grid and the dispersion solver.
It rounds the width before it solves for the gap.
Set `movable_mates` only for a layout that permits movement of both secondary lands.
The engine measures the final gap at the actual pitch.
It uses the pair delay rate only along the overlap.
It uses the single-ended rate along the rest of each leg.

Each report row gives the board result and the individual check result.
A negative margin gives the shortfall in the stated unit.
Geometry margins give the minimum over the tracks and lands of each named net.
Obstacle numbers start at zero. An invalid mapping or stack stops the affected layout.
A failed row has no board data. An invalid logical contract or duplicate layout name stops the batch.

The model covers one planar signal layer per layout.
Use microstrip or symmetric or asymmetric stripline.
Use plated terminals for inner layers.
Single traces can bend. Pair legs must be straight, parallel and overlap in the same direction.
The engine checks copper and round lands against polygons. It does not check package bodies.
It assumes continuous reference planes. It excludes package delay, via delay and plane discontinuities.
The estimates apply at the specified frequency. They do not certify current capacity or manufacturing variation.
Check the final assembly with its project rules.

Set `KR_REUSE_BOARDS` to an existing output directory.
Run `kr_tests "[reuse]"` to write the example boards and matrix.
The examples are in `tests/test_phase_cw_p1_reuse_cam_hazard.cpp`.

## Design limits from formulas (item 599)

Pass the text of a local table to `evaluate_rule_formulas`. Use one row for each
input or limit. Give its full name, output unit, an equals sign and an expression.

```text
path.REF.delay ps = 120 ps
class.bus.delay ps = path.REF.delay + 10 ps
region.edge.delay ps = class.bus.delay + 10 ps
```

The example gives 120, 130 and 140 ps in dependency order. Names start with
`class.`, `region.` or `path.`. Use ASCII letters, digits and underscores in each
part of the name. Separate parts with a dot. Names and units are case sensitive.
Each reference must name one row in this table. There is no implicit scope or
fallback. To use a board or path measurement, add it as an input row.

Use decimal numbers, an optional decimal exponent, parentheses, unary signs,
`+`, `-`, `*`, `/`, `min(a,b)`, `max(a,b)` and `clamp(value,low,high)`. A number
without a unit is a ratio. Use `ratio` for a dimensionless output. The other
units are `nm um mm cm mil in`, `fs ps ns us ms s`, `Hz kHz MHz GHz`, `mV V`,
`mA A`, `mOhm Ohm kOhm MOhm`, `mW W` and `oz`. Copper weight has no implicit
conversion to thickness. Products and quotients combine dimensions. For
example, `5 V / 10 mA` gives `500 Ohm`. A sum needs two like dimensions.

Pass the native minimum for each protected name as a separate map of literals.
For example, a floor of `135 ps` on `class.bus.delay` raises the effective class
limit to 135 ps and the region limit to 145 ps. The table cannot edit the map.
The trace gives each source expression, calculated value, applicable minimum
and effective value in the output unit. References use the effective value.
The evaluator visits names in lexical order and resolves dependencies first,
from left to right. Evaluate the complete table again after an edit. No values
persist between calls. The evaluator does not read or change routing state.

Check `ok()` before use. An error discards the entire trace. This includes a
duplicate name, missing reference or floor target, cycle, unit mismatch, zero
divisor or overflow. The evaluator uses exact fractions in um, ns, mV, mA and
oz. The magnitude of each product, numerator and denominator must fit within
10^18. `text()` gives an exact decimal or a reduced fraction. The table limit
is 1 MiB. Each line and floor has a limit of 4096 bytes. The expression stack
has 64 levels, including nested references. See `tests/test_rule_formula.cpp`.

## Repository path check (item 161)

In a Git checkout, CTest and CI run `tools/check_local_paths.py`. It reads the text files that
`git ls-files` lists, except for the third-party files in `bench/corpus/`. It reports the file
and line number for each Windows, macOS, Linux or WSL home path outside the exceptions.
Each entry in `tools/local_paths.allow` gives a file, the SHA-256 digest of the applicable
lines and a reason. A change to those lines or an unused entry fails the check.

## Generated parts of the plan (item 219)

`tools/plan_graph.py` reads three tables in [PLAN.md](PLAN.md): the items, the waves and the lanes.
It writes four blocks between marker comments: the order of work and the Mermaid graph in the plan,
and the counts and the same order of work in `STATUS.md`. It does not change text outside the blocks.
It stops with an error if an open item has no wave, if an item is in two waves or two lanes, or if a
merge conflict is outside the blocks. `--check` writes nothing. It names each stale block and exits with 1.
`tests/python/test_briefs.py` makes the same check, and checks the result with its own parsers.

Git reports a conflict when two branches change lines that touch. Thus each line that an item can
remove has an anchor before it that stays (`<!-- 218 -->` or `%% 218`). The anchors do not depend on
a status. Two branches that each complete one item merge without a conflict in the blocks. The merged
counts are then stale, and one more run corrects them. If more items merged first, the counts can
have a conflict. The tool then replaces the full block. `tests/python/test_plan_graph.py` checks these
merges with Git on a plan of five items, and on neighbouring items of the real plan.

## Known limitations (v0.1)

- Through vias only; no blind, buried or micro vias.
- Neck-down is all-or-nothing within a zone around a pad: the net is narrow throughout the
  zone (`--neckdown-um`), not tapered.
- No copper pours or planes: power nets are routed as tracks.
- Incremental routing never moves existing copper: a part moved into another net's track is
  reported (`existing_violations`), not cleared. Moving neighbours aside is plan item 14.
- No differential pairs, length matching or curved traces.
- About 1.8 to 2.8 M A* expansions/s per thread (plan item 8; 1.5 to 2.1 M before); large 4-layer boards
  still take minutes, so they are where multithreading and later the GPU matter most.

### Experimental native GPU cost calculation (item 19)

The opt-in build links the C++ router to the host interface in
[experiments/native_gpu](../experiments/native_gpu/README.md). Its versioned module interface
opens the appropriate native driver, exposes reusable staging memory, submits a batch and polls
its completion. The first worker offers a frozen search window to the device. A completed batch
can provide track destination prices for that window. CPU A* still tests legality, updates
parents, breaks ties and applies the expansion budget. Other workers and windows outside the
experimental size range use the scalar cost function. The runtime drops unused results at
window boundaries.

### GPU capability probe and variant selection (item 210)

A module exports two functions: a probe and an open function. The probe reads the device, the driver and the flags.
`select_variant()` then opens each variant that the flags permit, does the class test and measures the time.
It selects the fastest variant that passed. An unknown flag does not satisfy a need.
`HostProfile` keeps the result, and `GridRouter::finish_profile()` copies it to `RouteResult::gpu`.
The time measurement can select a different variant in a different run. The result stays the same,
because each permitted variant first gave the same bits as the CPU in the class test.
The class test uses samples, so it cannot prove each input. `HR_GPU_VERIFY=1` compares each price that the router uses.

### Local AI device selection (item 622)

Use one `kr::ai::DeviceSelector` per project and workload. Call `ai_device_select()` at startup,
before the router starts its budgets. Supply the approved CPU and the local runtime callbacks.
The host must check the project grant, the manifest and the public calibration input first.
Give each device and provider pair a stable ID. Use separate IDs for Metal and Core ML.
A GPU capability flag alone gives no permission to run a model.

The selector reads each approved profile. It checks the CPU output first. Each runtime must
complete all operations before it returns and identify the device for each operation.
The selector checks the shapes, finite values, score limits and named tensor limits on every call.
IDs, masks, verified claims, refusals and the order of actions must match the CPU exactly.
The CPU ranks the IDs by score. It uses the stable ID to break ties. This keeps the CPU order
when score intervals overlap. Use `Reply::ranked_ids` for the final order.

The first call loads the model and warms each device. The selector excludes that call from
the latency samples. It reverses the order on alternate rounds and runs at least three rounds.
The report gives the cold load, latency range and median, input units per second at the median,
median transfer time and peak memory. The fastest median within the memory limit wins.
If the CPU range overlaps that range, use the CPU. Break other ties by stable ID.

The in-memory cache holds one choice. A change to the workload, artifacts, device list,
driver, runtime or available memory starts a new comparison. A live reply still needs a CPU
check. Discard a failed reply and use the verified CPU result. If the CPU fails, show evidence
only. No calibration step calls the router or consumes an expansion.

### Local neural accelerators (item 641)

Run `hyperroute --ai-npus` to print the local inventory. Linux reads the PCI attributes in
`/sys/class/accel` and checks read and write access under `/dev/accel`. It uses the driver
module source version when the driver exposes no version number. Windows enumerates present
ComputeAccelerator instances through SetupAPI and checks whether the device started.
The command loads no provider and grants no model permission. A ready driver can therefore
appear alongside `runtime_unavailable`. Other platforms return an empty list.

For each approved local provider, return an `ai_device_profile` binding the current
`NpuDevice`, provider and version to the runtime and its digest. The host must disable
network access, synchronize execution and enforce cancellation at `Workload::npu_timeout_ns`.
The selector also rejects reported network access and late returns. A driver or firmware
change, a different provider or a different public input invalidates the in-memory verdict.
If the driver has no version identifier, repeat qualification on every request.

Set the class and format from the verified manifest. For ONNX embeddings, routability,
placement, repair and portfolio scores, prefer the fastest qualified NPU whose entire
measurement range beats the CPU. Otherwise compare discrete and shared-memory GPUs by
the same median and CPU overlap rule as item 622. Unclassified workloads and GGUF models
always skip NPUs. A local ONNX language model can enter the ordinary comparison only with
explicit opt-in, declared provider support and a known footprint within both memory limits.

Besides the CPU bounds above, an NPU must preserve the CPU ranking and reach cosine
similarity 0.999 for scores and each named tensor. A zero vector matches only another zero
vector. Every measured output must equal the warm-up output. The trial JSON records the
provider, qualification and rejection for that model and class. A failed private reply
invalidates the verdict and triggers CPU replay. `tests/test_ai_npu.cpp` exercises both
platform inventories, provider bindings, fallback and cache invalidation.

## Small cases for defect reports (item 281)

`tools/reduce_case.py` reduces a failing board to a small DSN that a user can share.
`Design` reads only the DSN fields that `src/dsn_reader.cpp` uses, and drops all other fields.
It writes generated names in the byte order of the original names, because the router sorts by name in some places.
A part on the back has its own copy of the image and pads, so that a removed layer does not move its copper.
`Reducer` tries to keep only the objects nearest to the failure. Then it removes groups, and halves the group size to one.
Trials run at the same time, but the first passing trial in the fixed order wins. Thus `--jobs` does not change the case.
The failure is the same if the same pad of the same net is open for the same cause, with or without blockers as before.
For a run without a result, the exit code and the `input.*` fault code must be the same.
Before it writes a file, the tool checks each word of the case against the keywords, numbers and generated names.
`tests/python/test_reduce_case.py` checks these rules and reduces a board of 500 nets with one walled pad.

## Optional mode qualification (item 182)

`tools/qualify_optional_modes.py` qualifies optional routing modes (partial vias, native rules, bus corridors, layer guides, QFN escape, permitted swaps, audit repairs, and saved plan replay) and audit verdicts across all 29 boards without SWIG (`pcbnew`). `tests/test_optional_modes_182.cpp` and `tests/python/test_qualify_optional_modes.py` verify negative checks, ECO membership, thread-count equality, disabled-mode byte identity, rollback, and Item 173 strict versus escalated separation.

## Structure-aware reader fuzzing (item 314)

Three libFuzzer targets in `fuzz/` test the Altium, Allegro and Gerber readers under AddressSanitizer and UndefinedBehaviorSanitizer:

- `fuzz/fuzz_altium_reader.cpp` with `fuzz/altium.dict` and `fuzz/altium_corpus/` unpacks and repacks MS-CFB v3 and v4 archives, mutates stream records and `.PrjPcb` text, and checks that every failure returns an `input.*` or `preflight.*` refusal code.
- `fuzz/fuzz_allegro_reader.cpp` with `fuzz/allegro.dict` and `fuzz/allegro_corpus/` unpacks and repacks little-endian and big-endian Allegro binary containers, mutates record lists and Extracta supplements, and verifies that `read_allegro_input()` returns refusal facts without uncaught exceptions.
- `fuzz/fuzz_gerber_reader.cpp` with `fuzz/gerber.dict` and `fuzz/gerber_corpus/` mutates RS-274X Gerber layers, aperture macros, Excellon drill files, JSON manifests, supplements and multi-file packages, and runs `build_gerber_physical_connectivity()` and `gerber_inspect_json()`.

`CMakeLists.txt` compiles all three harnesses as GCC object targets so `gcc-werror` checks them at `-O3 -Werror`. The `fuzz` job in `.github/workflows/ci.yml` replays `fuzz/regressions/` and runs fixed-seed mutations on all three corpora.

## Prompt to PCB (item 645)

`src/cli.cpp` runs `tools/prompt_to_pcb.py` through the argument-vector
launcher in `src/gui_runner.cpp`. Prompt mode accepts only the description and
two directory options. The normal native routing path stays separate.

`run_prompt_to_pcb` works in a fresh directory beside the destination. It
snapshots an edit source before applying the prompt to `spec.json`. The
optional `prompt_spec`, `prompt_schematic` and `prompt_board_build` modules own
the design, catalog checks and placement. Missing modules allow a small
standalone 5 V indicator. A broken import or unsupported design stops the
stage. A safety refusal stops before schematic generation.

The native router writes the copper and the results of `verify_routes` to
the board and `route.json`. The board reader measures track length and vias.
KiCad refills and saves zones, checks the board and exports the routed SVG.
The pipeline supplies missing standard footprint fields with stable UUIDs
before refill. The report hashes the saved KiCad files. A partial route,
verifier finding, failed check invocation, DRC violation or open connection
prevents completion. Missing DRC evidence or an unverified part requires
review. The progress callback receives the stage name, percentage and message.
`tests/python/test_prompt_to_pcb.py` checks the stage contracts, exact snapshots,
refusals and repeated live KiCad runs in CTest and the round-trip job.

## Local design query CLI (item 409)

`tools/design_query_mcp.py` provides six deterministic, read-only operations (`read_schematic`, `read_pcb`, `query_design`, `get_checks`, `verify_claims`, and `board_summary_md`) through the CLI. It opens no network sockets. It reuses `tools/kicad_noswig.py`, `tools/kicad_roundtrip.py`, and `tools/review_record.py` as read-only dependencies without modifying board or project files. Live schematic netlists run `kicad-cli sch export netlist` against a private temporary copy of the schematic sheets, project file, and local symbol tables so KiCad cannot write `.kicad_prl` or lock files into the user's project folder. Every response echoes exact SHA-256 digests for all active input files, escapes untrusted board text, enforces strict project-folder path boundaries, and marks truncated or unavailable responses explicitly. `tests/python/test_design_query_mcp.py` checks synthetic single-sheet and hierarchical projects, stale zone fill detection, multi-polygon outlines, pagination cursors, zero socket use, and live KiCad 10.0.9 runs on `pic_programmer` and `StickHub`.

## Offline model packs

`tools/ai_model_pack.py` builds separate Tier 2 ONNX and Tier 3 LoRA archives.
The caller reviews the public input directory and supplies independently trusted pack and
base digests. A checksum alone cannot authenticate a publisher or certify public data.
Use a separate private store per user, model and tier with one writer. Staging leaves
the active generation unchanged. An offline worker supplied by the operator reads JSON
inputs on stdin, loads the files in its working directory and returns JSON outputs.
Activation and rollback replay those vectors before replacing the active pointer.
A private delta stays outside the archive, keyed by both the base and the shared digest.
The host checks consent, compatibility and update approval before using either layer.

## Private circuit examples (item 586)

`tools/circuit_memory.py` provides a Python API. The caller supplies a private directory outside the project.
The library starts empty. Each instance needs separate lists of collection names for `allow_write` and
`allow_read`. Both lists default to empty. `exclude_projects` takes project directories and overrides both
lists. The tool reads only the specified files and the sources of permitted candidates. It does no project
discovery. The SQLite file contains local paths and circuit data in clear text. Keep it in a private directory.

The caller supplies a JSON file of facts and the design file for that revision. Both files must be in the
project. The JSON object contains these fields.

- `revision_sha256` is the lowercase SHA-256 digest of the design file. `variant` names the assembly.
  `checks` maps each electrical check to its result. Approval requires at least one check and all must say
  `pass`. The caller supplies these results. The tool does not run a simulator.
- `parts` maps each reference to a `role`, numeric `value`, `unit`, Boolean `fitted` and `pins`.
  Each pin number maps to a `role`, `polarity` and `net`. Include the parts across the selection boundary.
- `nets` maps each local name to a `role` and `polarity`. Each `supply` or `reference` net needs
  `limits` with numeric `min`, numeric `max` and `unit`. A match needs at least one set of limits.

For example, with `tools` on the Python path, inspect the complete record before the separate save call.

```python
from circuit_memory import CircuitMemory, canonical_json

a = CircuitMemory(library, project_a, allow_write=["lab"])
record = a.preview("lab", "facts.json", "design.sch", ["R1", "R2"],
                   correction="Use 20 kΩ above the tap", reason="Keep the ADC below 1.8 V",
                   evidence="5.1 V × 10/30 = 1.7 V")
print(canonical_json(record).decode())
key = a.save(record)
b = CircuitMemory(library, project_b, allow_read=["lab"])
report = b.query("facts.json", "design.sch", ["R99", "R10"], workers=2)
```

The preview includes every pin on a selected net and the source and revision digests. Save checks the
preview again. Use `decision="rejected"` to keep a record outside the approval index. For a correction,
give `preview` the old key as `supersedes=key`. Save replaces the index entry in one transaction.
`a.revoke("lab", key)` removes the entry from the index. `a.delete("lab", key)` removes the record.
Each query opens the database for read access only. There is no result cache.

The input limits are 1 MiB of JSON, 128 nodes (parts, pins and nets) and 160 edges (two per pin).
The tool tries at most 4,096 part orders within groups of equal labels. It numbers nets at first use
and keeps physical pin numbers. Local references and net names do not enter the structural key.
After lookup, the tool reads the source again and compares the full graph and electrical facts.
An exact match scores 100. A structural match with different electrical facts scores 50.
Invalid evidence scores 0. The example digest sorts equal scores. A tie for first place, an ambiguous
selection, stale evidence or missing limits gives `unknown`. A `match` identifies a prior example.
It does not establish electrical safety. See `tests/python/test_circuit_memory.py` for the divider fixture.

## Find approved examples by similarity (item 624)

`tools/ai_hybrid_retrieval.py` extends `CircuitMemory`. Give the source project both read and write
consent. After approval, add the example to the local search with its item 586 key. Use stable project
and family identifiers across machines and revisions. The host supplies these identifiers.

```python
from ai_hybrid_retrieval import HybridRetrieval

writer = HybridRetrieval(library, project_a, allow_read=["lab"], allow_write=["lab"])
writer.index("lab", key, project_id="input-stage", family="controller", kind="verified_fix")
reader = HybridRetrieval(library, project_b, allow_read=["lab"])
selection = ("facts.json", "design.sch", ["R99", "R10"])
report = reader.search(*selection, text="protect ADC input")
if report["status"] == "match" and reader.replay(report, *selection, text="protect ADC input"):
    print(report["candidates"][0]["source_id"])
```

The default kind is `subcircuit`. For `datasheet` and `application_note`, supply a project-relative
`document` and a one-based `page`. The approved evidence must equal a full line on that page.
The item 481 reader accepts a local PDF or UTF-8 text with form feeds between pages.
For `review`, give the item 412 review JSON file and use `page` for the one-based note number.
The note must have disposition `approved` and a current component, pad or net in the selection.
The citation retains the document digest, quotation and review anchor. Include the applicable
DRC, SPICE, SI, thermal and EMC results in the facts file's `checks`. The caller supplies these
results. Retrieval runs no solver and grants no permission to edit.

The SQLite table links each example to its family, project ID and citation. Revocation, deletion
and supersession remove the link in the same transaction. A query scans the permitted approvals
and checks source, revision and document digests before scoring. For a sealed evaluation, supply
`sealed_family` on each search and replay. This excludes that family, the current project and copies
of its revision. Vectors and file reads are shared only within one query.

Scores use integer thousandths. The graph score is 1000 for the same canonical graph. Otherwise
it is half the Dice similarity of net neighbourhoods with part, pin and net roles, pin numbers,
polarity and external connections. Text uses the Jaccard similarity of ASCII words. The 64 integer
coordinates sum fixed signs from the SHA-256 digests of the variant, part values, units, fit and
supply limits. The vector score is the positive part of cosine similarity. The hybrid score gives
90% to the weighted scores (graph 5, vector 3, text 2) and 10% to the mean reciprocal rank.
Equal scores share a rank. The final tie break hashes the record and metadata with the stable
project ID in place of the local path.

Search checks the first `k` results (default five) against the exact graph. It drops different
structures and weighted scores below 650. An empty result gives `no_match`. Unavailable evidence,
a tie for first place or electrical differences in the first result give `unknown`. Each candidate
has the source record, object map, differences, scores and ranks. `verified` means the stored
facts agree with the selection. Replay recomputes the report on the CPU with current grants.

The synthetic test in `tests/python/test_ai_hybrid_retrieval.py` uses eight renamed divider queries
and 56 examples. Hybrid search returned a verified match in the first five results for all eight
queries. Graph and vector search each did so for five queries. Text search found none. Restart
gave the same counts. After one revocation the counts were seven, five, four and zero respectively. These counts apply
only to the fixture.

Use `python3 tests/python/test_ai_hybrid_retrieval.py --check-fixture` for the untimed 1,000-example
check. On the exclusive PC, use `--benchmark` instead. It discards one warm-up, then measures
20 first queries in fresh interpreters and 100 repeat queries. It leaves OS file caches intact.
Each sample includes query embedding and evidence checks. The JSON gives all samples, the nearest-rank
95th percentile and the result against the 10 ms warm target.

## Offline Watch mode and hardware design review packs (item 775)

`include/kr/ai_watch_review_pack.hpp` and `src/ai_watch_review_pack.cpp`
provide the editor and worker API. The editor owns an `AiWatchController`.
Call `edit` with an increasing revision, a logical millisecond tick and the
bounding box of the old and new geometry. Use the full board for the first
snapshot or a global rule change. After `debounce_ms` of quiet, move the
result of `begin_pass` to a worker with the matching immutable board snapshot.
Each new edit cancels the old pass and retains its dirty area. The worker
can poll `cancelled()` while gathering candidates. Return the pass to the
editor for `publish`. Only the current pass can replace results in its area.
The previous badge remains marked stale until that happens.

Supply all checks whose dependency boxes intersect the merged region.
Coordinates are in micrometres and thresholds in millimetres. For a capacitor
and its supply pin, the estimated inductance ratio is current distance divided
by target distance. This assumes inductance proportional to loop length at
fixed stackup and return geometry. For a clock or other fast segment, clip
against the rectangular void in its reference plane and cite the first point
of entry. Touching an edge alone does not count. The host selects hot and
sensitive component pairs. Clearance warnings require a decreasing gap still
at or above the hard minimum.

Only trusted host checks can assign solver or datasheet provenance. The
confidence floor is inclusive and a datasheet claim requires a file and
positive page number. Repeated identical submissions count once. Disabled
rules, object dismissals and logical-time snoozes affect the badge and
visible list without rerunning the worker.

`export_design_review_pack` produces standalone HTML, review Markdown and
schema 1 JSON in memory. It sorts each section by complete row except the
ordered verification ledger. The first predecessor is 64 zeroes. Each event
digest covers the lowercase predecessor digest, LF and the event bytes.
The exporter checks the chain and rejects malformed UTF-8 or non-finite
measurements. The manifest records SHA-256 of each document before its
integrity footer (the JSON prefix ends after the sections object). The host
may sign the lowercase ASCII SHA-256 of that manifest with Ed25519.
`verify_design_review_pack` checks all three byte sequences and footers.
Supply a verifier bound to a trusted key to require authenticity. An
unsigned pack provides a consistency check only. The engine reads no files,
uses no wall clock and makes no network requests.

`tests/test_ai_watch_review_pack.cpp` covers cancellation, geometry, filters,
deterministic rendering and tampering. With OpenSSL available the tests also
exercise the callbacks with an Ed25519 key.

## Local answers about a selection (item 623)

`CircuitAdvisorBridge::answer` uses the item 441 inspector. The assistant is
off by default. See `include/kr/circuit_advisor_bridge.hpp`,
`include/kr/ai_answer_verifier.hpp` and `src/ai_answer_verifier.cpp`.
The host supplies a new turn ID for each local question. On each read, return
the current selection, item 409 manifest, PCB and rule digests, read grant
digest and up to 64 approved rows. Return no turn if permission ends. Include
changes to the approved sources in the turn. The decoder sees only the turn
ID and typed rows. Keep board notes, service profiles and file paths out of it.

Mask each candidate token with the supplied predicate before sampling. The
bridge checks the token again. A reply is compact JSON in field order, for
example `{"turn":"…","items":[{"requires":0},{"claim":1},{"check":2}]}` or
`{"turn":"…","refuse":true}`. Replace the ellipsis with the 64 lower-case hex
digits of the current ID. The indices refer to this turn only. The independent
parser in `src/ai_answer_decode.hpp` accepts up to 16 distinct rows and
1,024 bytes. There is no free text, schema extension or edit operation.

Run the supplied `tools/design_query_mcp.py verify_claims --strict` arguments
with local Python without a shell. Return at most 64 KiB of output from exit
0 or 2. Check the selection and each reference, value, pad, pin and full net
name against the same manifest and PCB. Use the SHA-256 of the project file
as the rule digest when present. The manifest also covers custom rules.
For a net class width or clearance, supply up to 1 MiB of current
`.kicad_pro` bytes. Check their SHA-256 against both sources. Use the project class priority order.
A missing dimension gives an unknown result. For a loss estimate,
`compute_resistive_loss` uses class width and the stated current, copper
thickness and temperatures.
Compare the result in microwatts per metre, rounded to the nearest integer.

`tools/ai_answer_evidence.py` reads current host records. Item 481 checks both
the page and the circuit condition. Item 434 checks a proposed pin class
against the local catalogue and permitted pin rows. Both bind the document
and the UTF-8 text of the cited page by SHA-256. Item 472 resolves the open
groups of one exact net. These checks cannot approve an edit or start a route.

Call `AnswerReview::display` with a fresh host reader each time. It separates
verified facts and prerequisites from proposed checks. A failure withholds
the whole answer and gives a reason. Call `reject` to discard it. The editor
retains all approval controls. No router or service calls this interface by
default. See `tests/test_ai_answer_verifier.cpp` and
`tests/python/test_ai_answer_evidence.py`.

## Review a multi-board repair (item 699)

`include/kr/ai_remediation_loop.hpp` and `src/ai_remediation_loop.cpp` provide
`AiRemediationLoop::run`. Give it a private projection of every linked board,
including the frozen design, rules, harness and variant bytes, stable numeric
object and net handles, and inherited locks. The host supplies up to 256 exact
edits. The model can select up to 16 indices per turn for at most 64 turns.
An edit has no rule, waiver, file or command field. A pin swap covers both
pins. A stitch via requires a host-defined site.

Put project text in the metadata list. `RemediationPromptSanitizer` replaces
each field with a tagged SHA-256 token. The model receives a JSON object with
`metadata`, the indexed `scope` and the `before` verifier evidence. A detected
directive stops the run before inference and records each match without
copying the text into the ledger.

Supply trusted deterministic ERC, DRC, DFM, SI, EMC and mating checks. Each
receives one board ID and the whole assembly, including untouched partners.
Use stable finding and connection IDs and return no evidence on an incomplete
check. `MultiBoardTransactionGuard` stages the entire proposal on one copy.
Reject new or escalated findings, lost connections and rule relaxation.
Critical count must fall, or stay equal while warnings fall. Only an explicit
host approval of that verified transition replaces the in-memory snapshot.
The host retains file ownership and must check revisions before publishing.

The JSON ledger binds the initial and final board digests, scope, alerts,
proposal indices, trial digests, before and after evidence, count deltas
and decisions.
`AiRemediationLoop::replay` takes the original boards, scope and checkers,
recomputes the ledger on a disposable copy and compares every byte. It
cannot approve an edit. See `tests/test_ai_remediation_loop.cpp`.

## Schematic coach and local BoardSpec translation (item 772)

`include/kr/ai_schematic_copilot.hpp` and `src/ai_schematic_copilot.cpp` expose
`audit_schematic` for a live editor snapshot. Supply the root file, exact extracted
net names and known electrical limits in `SchematicIntent`. Local labels have a leading
slash. Bind `contacts` to the host's sheet resolver, returning millimetre contact
positions by reference and pin number for the supplied root text, including hidden
pins. Resolve each trial independently. The coach extracts the project netlist
from the editor files and checks the connections itself. Use the host's pin ratings, feedback reference and
approved TVS value. The optional offline query callback selects complete reference,
pin and net tuples. A single unknown or mismatched tuple discards the answer.
The host renders the facts and audit reasons in schema-version-1 JSON.

The open-drain check compares parallel resistance with (Vbus − VOL) / IOL and
tr / (0.8473 Cbus), using rise times of 1000, 300 and 120 ns. The default sink
limit is 3 mA. Supply pins each need a distinct nominal 100 nF ceramic within
10 mm on the sheet by default. Check physical placement separately on the board.
The divider check uses the named rail and Vref × (1 + Rtop / Rbottom), permits
2% error and searches E24 or E96 values. It prefers retaining the lower leg.
Connector protection, series paths and driver limits are checked on actual nets.

A candidate is one `SchematicPatchProposal`. The coach applies a single gesture
to a private editor, extracts connectivity again and checks the old pins, new
terminals, values and sorted findings. A failed trial leaves the finding advisory.
`apply_schematic_patch` regenerates the proposal before committing one undo step.
Splitting a drive path, choosing an unrated clamp or designing a level translator
requires engineering review. These local checks do not replace a full electrical
rules check. See `tests/test_ai_schematic_copilot.cpp`.

`tools/prompt_ai_translator.py` accepts a brief and ordered edits. For example,

```sh
python3 tools/prompt_ai_translator.py --prompt "40x30 mm 5 V board with three status LEDs" --edit "make it four layers"
```

`translate` returns a review envelope. Pass only its `spec` member to BoardSpec
consumers after checking `verified`, `diagnostics` and the outstanding questions.
`components` records the requested nominal values. Since BoardSpec has no standalone
resistor block, explicit values also have a structured entry in `assumptions`.
The translator compares these with an in-memory expansion of the installed templates.
A mismatch, unsupported requirement or unresolved binding prevents verification.
Verification covers translation fidelity only. Refusals and invalid edits raise
`ValueError`. The CLI exits 2 for refusals or review and writes the envelope to
standard output or `--out` only when translation produced a spec.

The optional `--worker` or local `hyperroute-ai-worker` receives one UTF-8 JSON
request on stdin containing `prompt`, `edits`, `spec` and a per-brief GBNF
`grammar`. It returns one complete BoardSpec on stdout. An injected `transport`
can take the same request as a dictionary. The grammar fixes protected fields,
leaving the project slug, provisional scalar dimensions and provisional placements
open. Independent validation rechecks the reply and reconstructs the assumptions.
The provenance is `local_ai_gbnf` for an accepted reply and `deterministic_fallback`
otherwise. See `tests/python/test_prompt_ai_translator.py`.
## Compile a board brief (item 642)

`tools/prompt_spec.py` turns a short brief into a `kr_board_spec_v1` JSON document.
It uses the Python standard library offline. It creates no layout, starts no model and
makes no certification claim.

```sh
python3 tools/prompt_spec.py --list-templates
python3 tools/prompt_spec.py --prompt "40x30 mm USB-C on left, 5V to 3.3V 500mA LDO" --edit "add status LED" --edit "change to 4 layers" --out spec.json
```

Without `--out`, the CLI prints sorted JSON to standard output. Studio can read
`STARTER_TEMPLATES`, call `compile_prompt_to_spec(prompt)`, then pass the result and
one instruction at a time to `apply_prompt_edit(spec, edit_prompt)`. Each edit returns a
new document with the original prompt and ordered `edits_applied`. Invalid dimensions
or impossible mounting pads raise `ValueError` and leave the input intact.

`BOARD_SPEC_SCHEMA` describes the required fields and the parameters for each block kind.
`validate_board_spec(spec)` also checks the rounded outline, pad overlap, unique block
IDs and rail names, the ground reference and the safety assessment. It returns the
input or raises `ValueError`. The parser recognises one block per kind. It takes the first
voltage as VIN and subsequent voltages as outputs. A single current applies to the last
rail. Zero current means the rating is unknown. The `assumptions` list records provisional
choices, including the full pattern for inferred corner holes. Review these values and
`clarifying_questions` before using a spec.

The safety check reads the original prompt, all edits and the rail values. A refusal
keeps only GND and clears all blocks. A review flag requires engineering review.
The check recognises a bounded vocabulary and cannot establish that a circuit is safe.

An optional host-supplied offline `llm_adapter` can be a callable taking the prompt or an
object whose `predict` method takes a private copy of the spec. Return a JSON object or
its JSON text. A proposal can set `project_name`, supply provisional scalar `board`
fields, or give complete `blocks` entries for existing IDs to suggest missing parameters
and provisional placements. Explicit choices, rails, hole patterns and safety are
protected. The compiler validates the entire change before accepting it. A failed or
invalid reply leaves the deterministic result in place with a warning. A refusal skips
the adapter. See `tests/python/test_prompt_spec.py`.

## Offline advice for a circuit selection (item 587)

The optional item 441 adapter (`include/kr/circuit_advisor_bridge.hpp`,
`src/circuit_advisor_bridge.cpp`) takes an enabled `activity::Inspector` and a
`CircuitSelection`. The host binds the selected footprint to the exported references, the
absolute paths of the facts and revision files, the revision file SHA-256, and the item 586
read grants and exclusions. The revision digest and the item 409 manifest identify different
inputs. The host supplies a fresh snapshot before and after the call. A changed selection,
manifest, revision or grant discards the answer. Keep the deterministic inspector available
while the comparison runs.

The host supplies a trusted local Python interpreter and independent approvals for
`circuit_memory.py`, `local_circuit_llm.py`, the model and the tokenizer. The two Python
modules require version 1 and AGPL-3.0-or-later. A fixed bootstrap checks their bytes before
execution in an isolated interpreter. No project directory enters the import path. A private
pipe carries one JSON request (16 KiB maximum) and one reply (8 KiB maximum). The host stops
the process group or Windows job after at most 12 seconds. The adapter accepts only simple
pin, net and reference identifiers. It returns the two checked explanations, the current and
prior evidence IDs, the check, its prerequisites and its refutation condition, or an unknown
result with a reason. It has no write grant, edit command or service profile.

`tests/test_circuit_advisor_bridge.cpp` starts a separate writer from
`tests/python/test_local_circuit_llm.py`. After the writer exits, fresh inspector queries
for B must cite A's saved correction and leave both projects and the library unchanged.

`tools/local_circuit_llm.py` provides the optional Python comparison for a selection. The inspector
and the router do not start it automatically. The caller supplies the item 586 selection and grants.
The caller also supplies three independent approvals from outside the project. Each `ApprovedFile`
requires an absolute local path, the approved SHA-256 digest, version and license.

```python
from local_circuit_llm import ApprovedFile, CpuModel, explain_selection, preview_feedback

cpu = CpuModel(ApprovedFile(runtime_path, runtime_hash, 1, "AGPL-3.0-or-later"),
               ApprovedFile(model_path, model_hash, 1, model_license),
               ApprovedFile(tokenizer_path, tokenizer_hash, 1, tokenizer_license))
view = explain_selection(b, "facts.json", "design.sch", ["R99", "R10"], model=cpu)
```

The runtime is this Python module. The two JSON data files each contain `version` (1), `license`
and one data field. The permitted licenses are `AGPL-3.0-or-later`, `MIT`, `Apache-2.0` and `CC0-1.0`.

The tokenizer holds `words`, a list of up to 1,024 distinct words. The model holds `trigrams`,
up to 4,096 rows of three zero-based word indices and a positive occurrence count.
The CPU decoder uses the two previous words as context. It selects the most frequent next word.
The lower index wins a tie. A period ends the sentence.

The trigram model is a regression fixture. See `tests/python/test_local_circuit_llm.py`.
The repository supplies no weights. Set `KR_ADVISOR_GOLDEN` to the absolute path of the
`kr_tests` executable to check golden sessions before, during and after a helper interruption.

For item 621, pass `GgufModel(runtime, model)` to `explain_selection`.
Use an `ApprovedFile` for the complete llama.cpp directory and one for the GGUF file.
The GGUF digest includes the tokenizer. The directory digest uses
`local_circuit_runtime.package_digest` and includes the executable and its libraries.
Obtain both digests from a trusted source outside the project.
The CPU model receives only the two classification words for each arm.
The same proposal and evidence checks apply to both models.

The `CpuModel` trigram comparison uses the same approved files twice. Each run starts a fresh isolated Python process
with private pipes, no service, download, telemetry or tool interface, and a five-second timeout.
The limits are 128 KiB per file, 16 KiB per selection, 384 KiB per input packet and 16 words or
8 KiB per reply. Linux also limits the address space to 128 MiB. Only the selection type and the
presence of an example supply prompt words. Names and values stay in data fields.

The helper requires an exact permitted match. It recognizes corrections of the form
`Use 20 kΩ above the tap` (Ω or kΩ) and `Check R2 pin 1`. Other corrections give `unknown`.

The `selected_pin_map` check uses the fresh physical pin and net map from item 586.
The `ideal_divider` check also verifies the upper resistance in both projects and calculates the
ideal tap voltage as an exact fraction. It assumes zero return voltage and no load.
It gives no ADC limit or safety verdict.

Display `without_example` and `with_example` side by side. Keep the proposal separate from
the verified facts and their prerequisites. Treat all names and the original item 586 `evidence`
as untrusted data.

The adapter checks the revision and grants again before it returns the result.
If the model fails or is off, the deterministic evidence remains available. The separate
`variability` field holds file and reply digests. No model result enters a route or a canonical report.

For a rejection, call `preview_feedback(b, view, collection, reason=reason, evidence=evidence)`.
For a correction, also supply `correction=note`. Both operations require a contribution grant.
Inspect the preview before a separate `b.save(preview)`. The helper cannot edit a design.
An edit requires separate approval and the usual editor checks.

## One offline worker per project (item 620)

The host can start `hyperroute-ai` for the item 587 control. The inspector and the
CPU router start without it. The worker cannot edit the board, execute a command,
request a URL or select a file. It receives only the model, tokenizer, fixed task
IDs and digests. No selection text, file path, service key or editor handle goes to it.

Use `kr::ai::Client` in `include/kr/ai_worker_client.hpp` and `src/ai_worker_client.cpp`.
The Python client in `tools/ai_worker.py` uses the same supervisor through
`src/ai_worker_python.cpp` (the `kr_ai_python` module). Supply the module from a trusted
installation. Supply all SHA-256 approvals from outside the project. Use absolute
local paths. The model and tokenizer each have a limit of 128 KiB. The executable
has a limit of 64 MiB. The host checks the paths, rejects links into the project
and verifies the bytes before use. The worker has no model cache on disk.

Give the host a stable project ID and the current revision, each as 64 lowercase
hex digits. Consent defaults to false. Call `open` once after consent. The host
reserves one worker per project across owner processes. It holds a nonblocking
advisory lock on the project directory on POSIX and a named mutex for the project
ID on Windows. The worker inherits neither. Call `predict` off the editor thread. Each
call must supply the active project and one grant. A second call cannot queue.
Call `close` to cancel, withdraw consent or retire a revision. Opening another
project also stops and reaps the previous child before it checks the new approvals.
A timeout, a broken pipe or an invalid reply discards the session. Reopen explicitly.
No failure starts a service or retries a task.

For Python, give `ResidentModel` four `ai_worker.Artifact` values with the approved
paths and SHA-256 digests. Use a fresh `Project` on each change of revision.

```python
from ai_worker import Project
from local_circuit_llm import ResidentModel, explain_selection

scope = Project(reader.project, project_id, revision_digest, consent=True)
with ResidentModel(binding, scope, executable, model, tokenizer) as control:
    view = explain_selection(reader, "facts.json", "design.sch", refs, model=control)
```

The host still queries the evidence between the two calls and checks the final
selection. A failed comparison returns `unknown` with the local evidence.

**Wire format.** `include/kr/ai_worker_protocol.hpp` and `src/ai_worker_protocol.cpp`
use the item 295 four-byte little-endian length and 1 MiB transport limit.
Each payload starts with `HRA1`, one byte for request or reply (`Q` or `R`), one
grant byte, an eight-byte little-endian sequence, the project ID and the revision.
Sequence 1 grants one load (`L`). The body is a four-byte little-endian model
length, the model JSON and the tokenizer JSON. The reply is `ready`.
Each subsequent sequence increases by one. The grants are selection (`S`),
selection with example (`E`), divider (`D`) and divider with example (`X`).
They have no request body. Replies repeat the identity and grant and contain
only the permitted control sentence or `unknown`. The decoder runs at most 16 steps.

**Process limits.** `src/ai_worker_main.cpp` reads two inherited pipe ends until
EOF. The client enforces a five-second maximum per exchange, including pipe writes.
The memory limit is 256 MiB. Linux uses a sealed executable, a parent death signal
and a system call filter. macOS uses a private executable copy, a sandbox and pipe
EOF. Windows attaches a one-process Job Object at creation, terminates it on owner
exit and uses an AppContainer with no network capabilities. A host that cannot set
up the required isolation must leave the control unavailable.

`tests/test_ai_worker.cpp` and `tests/ai_worker_fixture.cpp` check partial replies,
timeouts, stale results and restart. `tests/python/test_ai_worker.py` checks the
selection comparison, project changes, raw frames and the Linux process tree.

## Local editor actions

The editor supplies an `ExtensionManifest`, a separately approved `ExtensionPolicy`,
the executable path and the current selection. Never discover helpers or approvals
in a project. Pin `ExtensionManifest::sha256()` at approval time. Schema 1 hashes
the lines `1`, extension ID, version, lowercase executable SHA-256 and requested
capability names in enum order, each ending in LF. Only capabilities present in
both the manifest and policy take effect. Replace the host when policy changes.

On Windows, `EditorExtensionHost::propose` verifies the executable under a read
lock. A one-process job limits memory to 256 MiB and kills the helper on timeout
or owner exit. A fresh AppContainer per invocation has no network grants. The installation
must give the container read and execute access to the binary. Only stdin and
stdout are inherited. No project directory or host environment is passed.

On Linux and macOS the host requires an absolute canonical executable owned by
the user or root, with one link, no set-ID bits and no group or world write access.
It copies the verified bytes into a fresh private directory and runs them there.
Only the three standard pipes, a fixed system search path, the C locale and the
private working directory reach the action. The host polls all pipes together.
Stdout and stderr share the response byte limit. Only stdout supplies the proposal.
On timeout or pipe failure the host kills the process group and reaps the child.

Linux requires Landlock ABI 3 or newer and a seccomp filter on x86-64 or Arm64.
macOS uses `sandbox-exec` with a deny-by-default profile. Both allow the helper,
the system shell and runtime libraries, and deny network access, new processes
and file writes. Both bound CPU time and disable core dumps. Linux limits address
space to 256 MiB. On Apple Silicon the shared cache prevents that limit, so macOS
caps the stack at 8 MiB without imposing a total memory cap. If isolation is
unavailable the action fails closed. `propose_for_test` runs trusted test code only.

One JSON object travels each way, terminated by EOF. The request always carries
`schema_version` and `baseline_sha256` of the uncommitted board bytes. The three
read grants add selected references, nets and pin triples, or the working bounds,
part poses, straight tracks and vias. Distances are integer micrometres.
A selection-based annotation can return the following object with the request's digest.

```json
{"schema_version":1,"baseline_sha256":"<digest>","operations":[
  {"op":"MoveRefdesText","ref":"R1","local_x_um":500,"local_y_um":0}
]}
```

Operation names and fields match the seven types in the header. Pose angles are
absolute degrees. Grid rounding uses the board origin and rounds ties away from
zero. Text offsets are footprint-local. Property edits replace an existing Value,
MPN, Description or Comment. Protocol strings use printable ASCII. The policy
limits each message, operation count and steps (one per operation plus one per
grid target). The helper has at most five seconds including pipe I/O.

The host checks locks and the editor's rectangular working bounds, then calls the
optional verifier on the original design and parsed candidate. Supply it for
board-outline, clearance and connectivity checks. Review the returned bytes and
pass their SHA-256 to `apply`. The host checks revision and bytes again and stages
one `GuiCommand`. Undo and redo use the same document history. The in-memory audit
records the manifest digest and board digests for each preview and history change.

## Native inference worker (items 755, 762, 773, 777a and 812)

`hyperroute-ai-worker` is a separate executable. The host uses
`kr::ai_worker_proto::NativeWorkerClient` in `include/kr/ai_native_worker_protocol.hpp`
and `src/ai_native_worker_protocol.cpp`. It starts a trusted local executable directly,
with private standard input and output and an allowlisted environment. The editor,
router and host library load no inference runtime. This interface is independent of
the per-project grants above. The caller owns consent, selects trusted model digests
and must check the active board before accepting an answer.

Each line is a UTF-8 JSON object of at most 1 MiB, with `protocol_version` 1, a
string `id` and an `op` (request) or `event` (reply). Requests also accept
`request_id`. If both are given they must agree. Replies use `id`. Use one reader.
A read timeout returns an empty optional and keeps partial bytes. Drain each
stream before the next job. Writes are synchronous. Destruction stops and reaps a leftover child.

| Request | Fields and reply |
| --- | --- |
| `probe_capabilities` | `capabilities` gives the compiled `llamacpp`, `mtmd` and `onnxruntime` flags, available `devices`, `fixture`, `sandbox_enforced`, `chat_user` and `locality`. |
| `load_model` | Give a single GGUF `pack_path`, its lowercase `sha256`, `backend` (auto, cpu, metal, vulkan, rocm or cuda), `context_size` per sequence and `kv_slots`. The `loaded` reply identifies the backend. Optional `draft_model_path` requires `draft_sha256`. The worker verifies both files and checks token IDs and rollback support before replacing the model. |
| `engineering` | Give a nonempty ID, `prompt`, a JSON string in `snapshot`, optional `max_steps` and optional `replay`. A single `done` returns the verified report and snapshot digest. |
| `prewarm_board` | Give a nonempty ID, `board_sha256`, `prefix_text` and optionally `slot_id` (only 0). A successful `done` reports `prewarmed`. |
| `infer_stream` | Send a nonempty `id`, `board_sha256`, `prompt`, optional GBNF `grammar`, `max_tokens` and `speculative_k` (default 4, range 0–16). Greedy decoding fixes temperature and seed at zero. Concatenate `token` text through `done`, which reports `generated_tokens`, `kv_cache_hit`, `reused_tokens` and `cancelled`. |
| `load_vision` | After loading the text model, give a local `mmproj_path` and the trusted lowercase `expected_sha256`. A failed replacement leaves vision unloaded. |
| `infer_vision` | Give an ID, `board_sha256`, `roi_bounds_mm` as [left, top, right, bottom] in increasing coordinates, `geometry_context`, `prompt`, `max_tokens` and one image as described below. Uses the same token stream and optional grammar. |
| `cancel` | Repeat the active stream ID. Its terminal `done` acknowledges cancellation. An unknown ID gives `not_active`. |
| `onnx_score` | Give `pack_path`, `sha256` and a flat `features` array. A single-threaded session takes one FP32 tensor of shape [1,N] and returns one finite FP32 `score`. The self-contained model is limited to 256 MiB. |
| `self_test` | The reply separates sandbox status, `runtime_ok` and `model_loaded`. A sandboxed model in chat mode must generate the known net and return JSON null for a missing pin without a grammar forcing the answers. `grounded_json` and `missing_input_refused` stay false for fixtures and unloaded workers. |
| `shutdown` | Stops inference, replies `shutdown` and exits with status zero. |

Use `--chat-user` for one text slot without a draft. The worker parses special
tokens only in its fixed user opening and assistant ending. It treats board data
and questions as literal text. It prefills in batches and microbatches of 512
and samples the final row directly. Cold scoring is the default. To reuse a
board prefix, call `prewarm_board` and set `prefix_reuse` to true on each
`infer_stream` for that digest. A cold request or board change invalidates
the prefix. A reuse request without a matching warm slot fails. Questions
and answers are never part of the reusable chat prefix.

`src/ai_native_worker_main.cpp` confines the worker before accepting requests.
The default `--sandbox` uses Seatbelt on macOS. Linux limits file descriptors,
sets no-new-privileges and filters network calls and io_uring with seccomp. On
Windows the launcher assigns a one-process, 16 GiB Job Object and an AppContainer
without capabilities. The executable and model files must be readable by the
container. A direct Windows launch outside this confinement, a failed sandbox
or diagnostic `--sandbox=off` reports false and prevents real model loads.
The sandbox restricts network access. It does not validate model provenance.

### Engineering questions (item 812)

Use `NativeWorkerClient::send_engineering` for a verified answer. The host
selects a board revision, checks consent and constructs the snapshot. Keep
the exact snapshot bytes until the reply arrives. Match the request ID and
`snapshot_sha256` to the current selection before you display a result or
open a target. Invalidate the selection when the board, rules, BOM or source
pages change.

`src/ai_engineering_rpc.cpp` reads the snapshot in the sandbox. It accepts
a JSON object with `grants` and optional `dsn` text, `links`, `cells`,
`requires_datasheet` and `requires_3d_em`. The host sets the two flags for
required evidence even when the question uses different words. A DSN must
parse without warnings or unresolved pins. The limit is 16384 pads. Use
zero-based indices from the parsed board. Each link is an approved
`{"from":2,"to":3}` cross-pin connection. The limit is 4096 links.

Each grant has a `tool` and the fields below. Set `required` to false only
for optional calls. Code assigns trace, mission, circuit and edit indices
in input order within each type. Dimensions are in micrometres.

| Tool | Inputs and operating limits |
| --- | --- |
| `query_net_topology` | Give `from` and `to` pad indices. The logical path can contain up to 128 pads. A shared package does not establish connectivity. |
| `measure_pad_distance` | Give `from` and `to`. An optional `return` pair requests the planar loop perimeter. Both legs must have continuous routed copper. |
| `compute_trace_impedance` | Give `topology` (`microstrip` or symmetric `stripline`), `height_um`, `er`, `thickness_um`, `width_um` and optional `gap_um`. The stackup solver checks its validity limits. |
| `check_clearance` | Give `a`, `b` and `minimum_um`. Each object has one index key, `pad`, `wire` or `keepout`. The tool measures copper edges on a common layer. |
| `run_ngspice_probe` | Give a probe `node`, `max_steps` (1 to 1000) and up to 128 `elements`. Each has `type` (R, V or I), numeric nodes `a` and `b`, and an SI `value`. The worker generates one DC operating point in a private directory. A missing solver or a process restriction, including the Windows single-process job, causes refusal. |
| `extract_datasheet_table` | Give `part`, `table` (`pin`, `abs_max` or `thermal`) and `row`. Supply up to 1024 indexed cells in `cells`. Each has that key, a PDF base name in `file`, a positive `page`, a `field` and a numeric `value` with `unit`, or a pin name. Only a unique matching cell can supply the answer. The host must verify the source page before it grants the cell. |
| `check_bom_derating` | Select a component by `pad`. Give `class` (`resistor` or `mosfet`), `ambient_c`, `theta_ja`, ratings (`voltage_v`, `power_w`, `max_temperature_c`, and `current_a` for a MOSFET), and up to 1000 `waveform` samples (`t_s`, `voltage_v`, `current_a`). Supply the MOSFET `soa` curve as up to 128 pairs of `width_s` and `power_w`. The commercial and industrial policy applies. |
| `run_drc_copy` | Give `from`, `to`, `layer` and `width_um` for a straight trace between pads on one net. The CPU route verifier checks the proposed segment against the snapshot. This check covers route clearances. It cannot certify a complete board for fabrication. |

`include/kr/ai_tool_orchestrator.hpp` and `src/ai_tool_orchestrator.cpp`
generate a new GBNF rule at each step. Only unused grants and a complete
citation list can enter that rule. The model sees the question, typed calls
and verified numbers. Board text, sheet text, paths and simulator commands
cannot enter the grammar. The limits are 64 grants, 16384 question bytes,
256 generated tokens per step and 1 to 12 steps including the final frame
(default 6). For replay, supply an array of exact JSON frame strings. Both
paths check the same alternatives. A repeat, partial answer, invented
number or incorrect citation discards all rows.

The `engineering_answer` string contains a JSON object. Each evidence row
binds all its numbers and fields to its ordered `citations` and `targets`.
`src/ai_answer_verifier.cpp` checks the labels. A pad target includes its
board index, reference, pin, net when connected, origin and available
copper bounds in DSN coordinates. Use the target index in the same snapshot
to navigate. A page target selects the indexed PDF page. On refusal, show
the explanation and the `buttons` with their supplied labels. Dispatch only
known action IDs after a click. The worker never opens a file from a label
or starts an EM solve. Reports larger than one third of the frame limit
fail before transmission.

### Live memory planning and idle context (item 777a)

The native worker compiles the item 767, 768 and 769 implementations privately.
It links the static core for the engineering solvers. The v1 `probe_capabilities`
operation (also `probe`) adds `recommended_tier`, `kv_quant_supported` and
`moe_offload_supported`. The tier uses the host's RAM and first recognized GPU.
The flags describe compiled features. A particular model or device can still
reject a cache layout.

For `load_model`, `kv_type` selects both planes. The default is `f16` with
runtime auto attention. Set `flash_attn` to a boolean to override it. Both
`q8_0` and `q4_0` enable flash attention and reject an explicit false. The host
must check parity before selecting Q4. The loaded reply and later probes give
`kv_type`, `flash_attn_mode` (auto, on or off), `n_cpu_moe`, `kv_bytes`,
`fp16_bytes` and `cpu_expert_bytes`. The cache figures estimate the target
payload for the requested tokens across all slots, excluding padding, scratch
and the draft. Zero means an unknown layout. Expert bytes count explicitly
placed tensor payloads. Omit `n_cpu_moe` or give zero for normal placement.
A positive count moves the first N routed blocks to CPU. With -1 the worker
reads the verified GGUF directory before loading, sizes shared tensors and
the largest routed block, and asks the planner how many blocks to move.
Dense models need no expert overrides. The draft keeps its own placement.

After `prewarm_board`, send `evict_kv` with a nonempty ID, the same
`board_sha256`, optional `slot_id` 0 and `storage` set to `ram` (default)
or `nvme` (`disk` also works). The worker keeps only the warmed part of
sequence 0, serializes both decoders when drafting, then frees their contexts.
That also drops ordinary question caches in other slots. Model weights stay
loaded. The `done` reply and probes expose `kv_residency` and `snapshot_bytes`.
Send `restore_kv` with the same board or just ask the next text question.
A different digest on explicit restore returns `stale_board` and purges the
snapshot. A different question board starts cold. Loading replacement weights
or prewarming a replacement prefix also discards the snapshot. Include changes
to rules and datasheets in the board identity or issue another prewarm.

The manager retains the SHA-256 digest in the worker and checks it before
restoring anything. Disk storage uses a private local directory and one
ephemeral key per eviction. The OS chooses the physical disk. Windows and
macOS use system AES-256 CBC with a random IV. Linux uses the system
libsodium secretbox library if available. If encryption or storage fails,
eviction fails and the worker keeps the live contexts.

### Windows NPU discovery and precision (item 777a)

The worker checks present Windows ComputeAccelerator devices for
`PCI\VEN_1022&DEV_17F0`. A display adapter or DirectML alone cannot qualify.
The probe includes `npu_detected`, `npu_vendor`, `npu_ep`, `npu_staged_path`,
`npu_precision_mode` and `npu_fallback_reason`. Detection describes hardware.
A nonempty `npu_ep` requires a registered VitisAI provider reporting an NPU
hardware device through ONNX Runtime 1.22 or later.

The worker looks under WindowsApps for the installed
`WindowsWorkload.EP.AMD.VitisAI.Framework.*` package. A trusted installation
can supply an absolute local `KR_VITISAI_EP_DIR` instead. It must be readable
in the AppContainer. The worker copies the provider and sibling DLLs and
executables into a no-space cache under HyperRoute in local app data or
ProgramData. The cache must be private to the worker. A SHA-256 manifest
selects the directory and every staged file is checked before registration.
This keeps spaces in the original installation path out of the compiler path.

The NPU policy is `INT8_QDQ`. On `onnx_score` set `int8_qdq` to true only
for a trusted, parity-tested QDQ model digest. Legacy FP32 graphs use CPU.
Set `strict_fp32` on a probe or score to bypass registration and report
`strict_fp32_avoids_bfp16_lowering`. FP32 or FP16 weights can otherwise
be lowered to BFP16 and drift from CPU results. Unavailable hardware,
staging or provider failures leave a CPU path and a fallback reason.

### Development runtimes and release archives (items 773 and 810)

The release workflow runs `tools/build_ai_runtime.py` in a new directory for each build.
The script fetches `https://github.com/lfarrand/llama.cpp` at
`17b3658aaf7df0821b551bedb5a940e4df0a51c5`. It checks the commit before the build.
It checks the SHA-256 of the Microsoft ONNX Runtime 1.23.2 archive before extraction.
The build disables the web UI download. It builds the CPU backend on each platform.
It builds Metal on macOS and Vulkan on Windows and Linux.

`KR_BUNDLE_AI_RUNTIME` defaults to the value of `KR_REPRODUCIBLE_BUILD`.
The release workflow sets both to `ON`. Set `KR_AI_RELEASE_SDK` to the new directory.
CMake checks the library, tool and notice hashes against the SDK build record.
The worker uses one SDK for llama, ggml, mtmd and ONNX Runtime.

The workflow runs `tools/package_ai_runtime.py package` with `--runtime-only`.
It verifies the ZIP in a new directory. The sandbox must stay active.
The worker must report all three backends. The self-test must pass without fixtures.
The CLI version must match the source commit. This check does not qualify a model.

Pass the verified ZIP with `--ai-runtime` to `tools/package_release.py`,
`tools/build_pcm_package.py` and `tools/package_gui_release.py`.
The worker stays beside the executable or in the IPC plugin's bin directory.
The file `ai_runtime_manifest.json` lists the source, libraries, tools, notices and hashes.
The release workflow sets `--require-ai-runtime` on `tools/build_release_attestation.py`.
It compares the CLI, plugin and PCM copies. It keeps them when the router signature changes.

The macOS app keeps the manifest, notices and setup files in `Contents/Resources`.
A relative link keeps the setup path in `Contents/MacOS` valid.
The packager signs the outer app after it adds the verified binaries.
It checks the signature again after ZIP extraction.

`cmake/HyperRouteAiRuntime.cmake` searches for no inference SDK by default.
An absent runtime returns `error` with `backend_unavailable`. Set
`KR_AI_RUNTIME_AUTO_DETECT=ON` to search installed prefixes, including
`CMAKE_PREFIX_PATH`. The two required-backend switches are `KR_ENABLE_LLAMACPP`
and `KR_ENABLE_ONNXRUNTIME`. All three switches default to off. An explicit
`KR_LLAMA_CPP_ROOT`, `KR_MTMD_ROOT` or `KR_ONNXRUNTIME_ROOT` also requests that
SDK and fails configuration if it is incomplete. Give installation prefixes
with headers under include and libraries under lib. A separate mtmd install
needs the matching llama.cpp prefix as well.

The worker stages shared libraries beside its executable. Use SDKs built with
relative install names. The worker uses `@loader_path` on macOS, `$ORIGIN` on
Linux and the executable directory on Windows. The build directory's
`ai_runtime_manifest.json` lists the platform, loader path, staged library names
and compiled flags. Device availability comes from a live probe.

Use a llama.cpp build with the extended batch and
sequence memory APIs and the desired device backends.
On POSIX the worker hashes a private temporary snapshot before loading each
GGUF, so allow temporary space for the weights. Windows holds a deny-write
handle through verification and load. The device holds one KV sequence per
slot. A board digest selects a slot, then the worker compares actual token IDs
and removes the old suffix. It replays at least the last prompt token for fresh
logits. Slots rotate when full and a successful load resets them.
The ONNX backend uses the C API.

### Offline board checks and local model setup

The GUI links `kr_autopilot`. The release ZIP contains the same executable.
`include/kr/ai_autopilot_setup.hpp` and `src/ai_autopilot_setup.cpp` supply
eight fixed-point weights and a 64-byte Ed25519 signature. The loader checks
the exact length, the SHA-256 of the weights and the signature over those eight
bytes. The embedded key is for this model only. The GUI requires OpenSSL
Crypto 1.1.1 or later. A build without the verifier refuses the model.
The graph has 64 tiles per copper layer. Two filters use the tile and up to
four adjacent tiles. The highest estimated pressure comes first. Equal scores
keep the layer and tile order. The weights use synthetic data. These estimates
cannot certify a route or replace a clearance check.

`src/gui_local_ai_panel.cpp` and `src/gui_onboarding_wizard.cpp` share one
setup view. The worker lists its devices. Use the available memory budget
after system and display reserves. A detected AMD accelerator alone cannot
authorize FastFlowLM. The host must confirm parity and the provider must
verify the publisher. The native chat worker supports CPU, Metal and Vulkan
in this setup. The default cache uses FP16. Q8_0 needs an explicit selection.
Production refuses Q4_0 even with parity data. The fixture can test its size.

Keep an approved archive in `local-ai/catalog` beside the preferences.
Use `Lite.hrpack`, `Fast.hrpack`, `Pro.hrpack` or `MoE.hrpack`. The signed
archive tier must agree. The last two share the Pro header type. The worker
checks the actual model layout. A local import needs no network.
To offer a download, append `.download` to the archive name. Use LF lines
in this order. Put the key ID on line 1 and the hexadecimal Ed25519 signature
of all remaining bytes on line 2. The signed lines contain `HRDOWNLOAD1`,
the archive name, the HTTPS URL, then the decimal file size and chunk size
in bytes on one line. Add one SHA-256 hex digest per chunk in order. The
list limit is 16 MiB. Use at most 200,000 chunks of at most 64 MiB each.
The host must permit downloads. The GUI uses libcurl if available. Each
range needs HTTP 206 within 60 seconds. Redirects are off. A private
checkpoint saves complete chunks. The transfer cannot authorize a model.
The installer checks the pack signature, approval, qualification and payload.
The worker must confirm isolation, load the model and pass all three probes.

The UI polls one setup task without waiting. A cancelled task cannot publish
a worker. A transfer can finish its current range. A load can take up to 120
seconds to return. During a reply the worker checks for cancellation every
20 ms while it waits for a token. The display uses elapsed time from the
start of the turn and the cumulative token count. Graphics memory is the
device total less the available bytes. It includes other applications. The
display marks missing readings as unavailable.

`tools/package_ai_runtime.py` takes trusted local build outputs. Give the
reviewed conflict GNN, its input width and the complete license and attribution
text for each component. Combine any third-party notices with that component's
MIT or Apache-2.0 text. The llama.cpp notice covers ggml and mtmd too. Omit it
for an ONNX-only build. For example, from a single-configuration build directory

```sh
python3 "$tool" package worker.zip --manifest ai_runtime_manifest.json \
  --worker ./hyperroute-ai-worker --model conflict.onnx --feature-count "$width" \
  --notice model=model.txt --notice onnxruntime=runtime.txt --notice llama_cpp=llama.txt
python3 "$tool" inspect worker.zip --signing-payload review.json
python3 "$tool" verify worker.zip --expected-sha256 "$trusted_archive_sha256"
```

On Windows supply the .exe and pass `--launcher` with the trusted build's
`kr_ai_package_probe.exe` to package and verify. The launcher uses
`NativeWorkerClient` to enforce the same AppContainer as the host.

The extracted `tier2_gnn_onnx.json` names a local, self-contained model, its
SHA-256 and its FP32 input shape. The model, descriptor and model notice
together must use less than 5,000,000 bytes. The caller owns the feature order and supplies one
row per conflict. Packaging requires ONNX Runtime, runs the staged worker's
capability probe and self-test with its network sandbox enforced and checks
that a zero row produces a finite score. This checks offline loading and shape.
Model quality and rights to redistribute need separate review. The source tree
contains no external ONNX weights or runtime downloads.

The default ZIP has `release_approved` false. Inspection checks canonical ZIP
bytes and payload hashes without executing files. To run a development archive,
obtain its SHA-256 independently. For release, review and sign the exact
`review.json` bytes offline with Ed25519. Repeat the same package command with
`--approve-release --signature review.sig --trusted-key public.pem`. This step
and inspection or verification of an approved ZIP require OpenSSL 3 or later,
a raw 64-byte signature and an independently trusted PEM public key. Pass
`--trusted-key public.pem` to verify the signed ZIP. A key supplied for
verification always requires a signed archive. Verification authenticates
the bytes before starting the staged worker. The archive carries no trust key.

`tests/test_ai_native_worker.cpp` starts the real executable. Only the explicit
`--fixture-mode` switch enables the in-memory test engine. It counts prompt bytes,
emits Unicode characters, and accepts a single quoted literal as the GBNF root.
It cannot load real weights. Fixture drafts `fixture`, `fixture-partial` and
`fixture-zero` exercise agreement, a mismatch at the second proposal and a
mismatch at every proposal. Fixture vision checks the digest and raw image
shape, then returns zero tokens. It makes no visual observations.

### Board context and generation (item 762)

The host assembles the board summary, rules and bound datasheet text into
`prefix_text`, including the separator before the question. Send the question
alone in `prompt`. The worker tokenizes these separately, adding special tokens
only to the prefix. It fills slot 0 on the inference thread in both models.
One question with a distinct ID for the same digest can wait behind a prewarm.
The reader still accepts cancellation. A successful first question reports
`prewarmed`, `kv_cache_hit` and the number of prefix tokens actually retained.
Only the question needs evaluation. Ordinary slots keep their matching-prefix
policy. A different board or replacement prewarm drops the prepared slot.
Cancelling prefill clears it before reporting `prewarm_cancelled` and cancels
any waiting question. A failed prefill cannot authorize a hit.

With draft weights and a positive `speculative_k`, each round proposes up to
that many tokens. The target evaluates the pending input and proposal prefix in
one logical batch. A one-token physical microbatch keeps the target on the
same arithmetic path as greedy decoding. Only the target sampler advances the
grammar. On disagreement the worker emits the target choice and removes the
unverified suffix from both KV sequences. Recurrent and hybrid models without
this rollback path cannot be used for speculation. Set `speculative_k` to 0
for target-only generation.

`done` reports `speculative_enabled`, `speculative_draft_tokens` (including
discarded proposals), `speculative_accepted_tokens` (emitted matches) and
`speculative_acceptance_rate` (matches divided by proposals, zero for none).
`tokens_per_sec` divides generated model tokens by worker time including
prompt processing and streaming. It is request telemetry, not a speed claim.

### Local images (item 762)

The optional projector path requires a matching llama.cpp and libmtmd build.
CMake defines `KR_HAS_LLAMACPP_MTMD` for the worker when it finds
`mtmd-helper.h`, `mtmd.h` and the mtmd library alongside llama.cpp or in
`KR_MTMD_ROOT`. Check the `mtmd` flag before loading a projector.
Without the runtime or a loaded projector, vision returns `vision_unavailable`.
Reloading the text model also drops its projector.

Use `image_path` for a PNG, or give `image_width` and `image_height` with
either a raw RGBA file in `image_path` or inline hexadecimal RGBA in `rgba_hex`.
Raw pixels are row-major, eight bits per channel. The encoder uses RGB.
Paths must name regular local files, with no parent traversal or final symlink.
The caller selects the files and grants access. The byte limit is 16 MiB,
each side is at most 4096 pixels and the area at most 4,194,304 pixels.
Inline input also fits the 1 MiB line limit. The worker checks PNG dimensions
and chunk checksums before decoding, passes the bitmap and question as separate parts and evaluates
the image embeddings in a fresh context. No image KV enters a board slot.

## Check a local circuit adapter (item 588)

`tools/local_circuit_eval.py` uses the item 586 library and the approved item 587 CPU files.
Use one private library for all cycles. Give each project family a stable name across revisions.
The development manifest maps saved example IDs to family names. Apply the item 625 grants below
to the development and evaluation projects. A collection read grant is also necessary.
Only IDs in `allow_train` can train the adapter. The evaluator checks each approved correction
against its source again. It excludes stale, rejected, unsupported and restricted examples.

```python
from local_circuit_eval import Budget, Case, Evaluator

evaluation = Evaluator(reader, cpu)
cases = [
    Case(old_board, "old", "validation", ("J1",), "selected_pin_map"),
    Case(first_board, "first", "sealed", ("R3", "R4"), "ideal_divider"),
    Case(second_board, "second", "sealed", ("R7", "R8"), "ideal_divider"),
]
report = evaluation.evaluate("cycle-1", {saved_id: "development board"}, cases,
                             allow_train=[saved_id], markers=[private_marker],
                             budget=Budget(examples=32, steps=160, adapter_bytes=2048), seed=7)
```

Each case uses `facts.json` and `design.sch` unless you specify `source` and `revision`.
Common family names, project paths, revision digests or connection counts group cases together.
The count compares distinct nets per part and distinct parts per net. It ignores names, repeated
pins and electrical values. This can group unrelated circuits. Use the same family name for
related designs when the connections change. A group cannot cross partitions. The private
SQLite ledger records a cycle and its sealed groups before scoring. An interruption consumes
the seal. Use new sealed families for the next cycle.

The base files stay read-only. Each fit starts from zero extra counts. It adds one count per
word triple in the verified task sentence. The limits are 128 development examples, 640 steps,
4 KiB of extra counts and 128 cases. The evaluator calls the bounded CPU decoder in process.
The base runs alone and with retrieval. The candidate gets the same retrieval prompt.
Retrieval selects a development example with the same divider prerequisite and the nearest
part count. Only its check type sets the prompt. No correction, answer or project text enters it.
The checker verifies the proposed task on the current selection without assuming an exact match.

`history()` gives counts per anonymous family and hashes of the inputs, code and weights.
A missed answer counts as an omission. The report also distinguishes abstentions from false
claims. Supply private markers to check the raw sentences before the grammar filter.
Require at least one validation case and two independent sealed families. Keep all earlier
validation questions. The candidate must beat retrieval on correct sealed answers, retain
correct validation answers and add no false claims. A marker in any arm blocks promotion.

After human review, call `evaluation.promote(report["version"], approved=True)`.
`advise(project, refs)` uses only the active version. `rollback()` restores the previous
version or disables the adapter. Both operations use a single transaction.
`revoke(saved_id)` permanently excludes that example and removes all dependent weights.
The evaluator also checks for deletion, supersession and revocation in item 586 before use.
To rebuild, run a fresh cycle with the remaining grants. No version resumes automatically.
See `tests/python/test_local_circuit_eval.py` for the offline checks.

## Certify a local example (item 625)

Use `tools/local_certification.py` with the private item 588 ledger. Keep that library outside
all projects. Only the local application that controls the library can grant rights.
Create a `Ledger(memory)` with a project writer. Call `grant(family, rights, ...)` with a stable
family name and the rights record ID. Each flag defaults to false. Set `capture`, `retrieval`,
`evaluation`, `training`, `use` and `synthetic_derivation` separately. Use `share_with` to name
each other project that can receive the data. A family name alone does not permit transfer.
A project has one current family. A replacement grant or `revoke_project()` ends the previous
grant. See `audit()` for the grant history and withdrawal records.

For item 588, supply the approved item 586 IDs in `facts`. The ID binds the decision, correction,
evidence, source, revision and selected pins. The evaluator checks the pin map or ideal divider
again. These are facts about one unchanged circuit. They cannot certify an edit. Permit capture,
retrieval and evaluation for the development facts. Include the evaluation host in the recipient
list. Grant evaluation on each test project. For advice, grant use on the source and destination
and include the destination in the source recipients. The ledger records grant generations for
each run. Withdrawal removes the affected candidate, active and previous weights.

For a board edit, review `snapshot(project, source, proposal)`. Keep the two boards and the
source project rules in the project. Supply the reviewed hashes to `certify` with a revision ID,
decision ID, intended change, review ID and preference. For a KiCad fault, use
`fault_id(category, finding)` on a KiCad JSON finding in mm. For a solver fault, use its solver name.
Declare applicability for SPICE, SI, thermal, EMC and FDTD. Supply a trusted local function for
each applicable solver. It receives the saved scratch board path. Its report must give the board
SHA-256, evidence ID, checker version, model scope, units, minimum, maximum, value, absolute
error and convergence. The complete error interval must meet the limits. An uncertain result
stops certification. The reviewer determines applicability and approves the exact proposed bytes.

Give the paths to KiCad CLI 10.0.9 and `kr_local_board_check` (`src/local_board_check.cpp`).
KiCad refills and saves each scratch copy. A second DRC run reloads it. Compare the finding
identities, positions and multiplicities. The native checker compares the input, setup and locks.
It submits all tracks and vias to `verify_routes` and checks pad connectivity separately with
`check_copper_connected`. It refuses routed arcs and import warnings. An open or a CPU violation
on the result blocks a positive example. A rejected proposal needs a verified failure and
`approve_negative=True` to enter the negative set. Missing evidence stops both paths.
See `tests/python/test_local_certification.py` for a complete example.

Call `export(family, purpose, recipient=...)` for canonical JSON bytes and their SHA-256.
Only evaluation and training exports can include labelled negatives. Supply parent IDs when
a proposal uses derived data. Each export checks the grant, parent chain and current input files.
Treat exports as snapshots. Check again before use. Withdrawal cannot erase copies outside
the managed library.

## Offline verifier-guided training evidence (item 968)

`tools/ai_rlvr_distill.py` prepares examples, preferences and inactive GGUF
builds. It never trains a model, signs an approval, runs a sealed evaluation
or edits an installed pack. Keep the work directory private. The library
owner must supply **independent** verifier results, grants, source owners
and a complete directory of owner locks, including retired ones. A model
may supply only the response. A hash binds bytes and cannot attest to the
truth or completeness of a verifier log.

All commands require `--input FILE --locks DIRECTORY --out DIRECTORY`.
Use a fresh destination except when checking a previous quantization.
The lock directory contains metadata only. Every nested
`sealed_panel_*_lock.json` must give a nonempty `owners` or `sealed_owners`
list of owner strings or objects with an `owner` string. The tool excludes
the union after trimming and case folding. A missing lock set, malformed
list or overlap, even in a losing rollout, stops the run. Keep panel cases
out of this directory and all training and dev inputs.

Use UTF-8 JSON Lines, one complete record per line. For `filter`,
`grpo-pairs` and `distill-pack` supply these fields.

- Each group shares `case_id`, `owner`, `split` (`train`), `prompt`,
  `source_sha256` and the booleans `parent_correct`, `missing_fact` and
  `anchor`. Only independently grounded real-board or safety examples
  count as anchors.
- Each rollout adds `teacher`, `teacher_sha256`, `response` and `verifier`.
  Digests are lowercase SHA-256. The verifier's `trace_sha256` hashes
  `circuit_memory.canonical_json` of the entire row without `verifier`.
- The other verifier fields are boolean `exact`, `citations`, `auto_fix`,
  `rollback`, `abstention`, `spice` and `delimiter_safe`, plus integer
  `new_drc` and `invented_citations`. The independent checker must resolve
  applicability and report every gate. Only all true and both counts zero
  pass. On missing facts, a guess fails `abstention`.

`filter` writes one verified winner per passing case to `winners.jsonl`,
breaking ties by smallest trace digest. `grpo-pairs` writes `rewards.jsonl`
for every rollout. A lost parent-correct case or missing-fact guess gets
`--penalty` (default −10), a verified gain gets +1 and a tie gets 0.
`dpo.jsonl` pairs the winner with distinct failing answers from its case.
Unsafe delimiters never enter either side. An empty selection supplies
no training examples.

`distill-pack --student Lite|Fast --grants FILE --owners FILE --license ID`
rechecks the winners. Supply the item 634 registry and a JSON map from
each source digest, including teacher ancestry, to its owner. The packet
requires MoE (30B-A3B) or Pro (8B) winners, at least 30% anchors and
approved training uses. It writes student-labelled `traces.jsonl` for Lite
(1.7B) or Fast (4B), a proposed `grants.json` with that file's digest as
a private model derivative, and `manifest.json` with the full item 634
lineage hash. Register actual trained weights separately. No permission
is granted by the packet.

For `quantize-gate` use training-only calibration rows containing just
`owner`, `split` (`train`) and `text`. Choose `Q8_0` or `Q6_K`. Run each
precision in a separate directory with trusted local llama.cpp binaries.

```sh
tool=tools/ai_rlvr_distill.py
python3 "$tool" quantize-gate --input train.jsonl --locks locks --out q8 \
  --bf16 parent.gguf --quant Q8_0 --bin-dir "$LLAMA_BIN"
# Run the independent development checker on both models before continuing.
python3 "$tool" quantize-gate --input train.jsonl --locks locks --out q8 \
  --bf16 parent.gguf --quant Q8_0 --dev dev.json
```

The build produces `calibration.txt`, `imatrix.dat`, the GGUF and
`build.json`. It is ineligible until the second call verifies all hashes
and an independent report with `parent_sha256`, `candidate_sha256` and
two lists, `parent` and `candidate`. Each score has `case_id`, `owner`,
`split` (`dev`) and boolean `correct`. Both lists must cover identical
cases and owners outside calibration and the locks. At least one parent
case must pass. Any loss disqualifies the export, even with gains elsewhere.
Only a successful check prints eligibility for separate item 634/813
evaluation. Release approval stays false. See the [M4 Pro development
screen](../bench/sweeps/2026-12-31_m4pro-ai-responsiveness-and-item968/README.md).

## Qualify a local model update (item 634)

`tools/ai_model_qualify.py` selects one approved generation per private directory.
Use one directory for all versions of the same task. Keep it outside project and pack directories.
The gate runs no model code. The library owner supplies the grants, case identities and
independent local checker. Never take them from a candidate. Example approvals stay separate.
The router and plugins do not load weights or change the default CPU path.

Keep the current grants in `grants.json`. Replace the file atomically when permissions change.
Use lowercase SHA-256 digests of exact bytes for files. The following Python example shows
the registry fields for an adapter. Each source key identifies the verified source record.

```python
from ai_model_qualify import Gate, circuit_identity

gate = Gate(private_directory)
identity = circuit_identity(project, family, refs)
registry = {
    "licenses": ["MIT"],
    "sources": {source_sha: dict(identity=identity, license="MIT", allow=["train"])},
    "artifacts": {adapter_sha: dict(kind="lora", license="MIT", route=False,
                                    uses={source_sha: ["train"]}, parents=[])},
}
```

List all approved prompt and retrieval sources, even unused ones. List all actual uses
(`train`, `retrieve`, `prompt`) and parent artifact digests. A pack also needs `share`
on every source in its ancestry. Each artifact and source needs an allowed license.
Kinds are `model`, `index`, `retrieval`, `weights`, `policy`, `lora`, `qlora`, `dpo` and `pack`.
Set `route` for any route advice. Weights, policies and derivatives of route advice require it.

Map each question digest to `dict(identity=identity, split="sealed", unknown=False)`.
Use `validation` for earlier tasks. Mark unknown cases with `unknown=True`.
Each identity gives the project, family, revision digest, shape digest and `ancestors` list.
For circuits, `circuit_identity` checks the design revision and groups copies by the item 588
connection counts. For boards, supply a canonical geometry or near-duplicate group digest
as `shape`. Use one family for revisions with different connections. Include the source
identity digests of all synthetic ancestors. No synthetic case can enter a sealed set.
The gate groups shared identities before counting families. It excludes the reserved boards
by manifest metadata. The 8 demos and 21 KRT boards stay in development.

```python
report = gate.evaluate(file, adapter_sha, cases, checker, base=base_sha,
                       retrieval=retrieval_sha, markers=private_markers)
# Review the report. Only an explicit approval of this generation can activate it.
if report["action"] == "qualified" and user_approved:
    gate.promote(report["generation"], approved=True)
active_bytes = gate.read()
```

The ledger commits the plan and retires the seal before `checker(plan, candidate_bytes,
current_bytes)` runs. With no approved version, `current_bytes` is `None`. Use the unchanged
control. The checker must verify the frozen base and retrieval inputs. Return the canonical
JSON SHA-256 of the plan in `plan`, per-question observations in `cases` and replay data in
`boards`. Use the exact arms in `plan["controls"]` and `candidate`. Check raw output for
private markers. Require zero unsupported claims, verifier failures and new DRC violations.
Require abstention on unknown cases. No case can lose a correct transfer, citation or
connection against any control. Keep every earlier validation task.

The primary measure is correct answers, or connections for route advice. Sum paired changes
within each sealed family. Exclude ties from the one-sided sign test. With no losses, five
independent wins against each control give a probability of 1/32 under the null hypothesis.
Require at most 1/20 and a positive net gain. The limits are 512 cases, 512 MiB per artifact
and 500 million steps per observation. Route advice also requires the fixed heuristic and CPU
controls and a KiCad 10.0.9 replay on all 29 development boards. Compare the original session
digests, proposals, expansion counts and verdicts at one and many threads. An interruption
must give the CPU result. See `tests/python/test_ai_model_qualify.py` for the observation
format and synthetic replay fixtures. These fixtures establish no real policy gain.

Use `gate.read()` before each use. It checks the live grants, lineage and managed copies.
Use `gate.fail(generation)` to report a safety failure. Use `gate.revoke(project)` to withdraw
a project permanently. A failed check removes invalid copies and restores the last valid
approved predecessor. A return value of `None` selects the original CPU flow. Rebuild from
permitted sources in a fresh cycle. The gate never changes the source library.

The append-only SQLite audit log holds linked digests and failure reasons. The writer flushes
a temporary file and replaces `active_model_pointer.json` atomically. A locked read repairs
an interrupted change from the committed log. Never load a file from the pointer alone.
Run `python3 tools/ai_model_qualify.py DIRECTORY rollback` to restore the previous version.
Append a generation number to select a specific valid approval. Use `history` to review decisions.

## Local AI release readiness dossier (item 776)

Run the offline verifier twice, keeping the trusted policy and Lee's key separate
from the publisher's inputs. The first run creates the candidate for review.

```sh
python3 tools/ai_release_dossier.py evidence --policy trusted.json --out review
python3 tools/ai_release_dossier.py evidence --policy trusted.json --signoff owner.json --out decision
```

The library entry point is `build_dossier(directory, policy, signoff=None)`.
Exit 0 means `GO_CANDIDATE`. Always check `release_approved` separately.
Exit 1 means `HOLD` for a simulated, incomplete or unprivileged run that needs repeating.
Exit 2 means `FAIL` or a write error. Discard the output on a write error.
The tool reads local files only. It never runs a worker, extracts an archive, promotes
a generation or distributes anything. Use a local filesystem with a stable snapshot.
The tests in `tests/python/test_ai_release_dossier.py` construct a complete synthetic
example with test-only keys. They establish no hardware or model result.

### Evidence contract

Use UTF-8 JSON objects with integer `schema_version` 1. The maximum JSON size is
16 MiB. Use lowercase hex for hashes, Ed25519 public keys and signatures.
The canonical encoding is Python's `json.dumps(obj, sort_keys=True, separators=(",", ":"),
allow_nan=False).encode()`. Sign the canonical object omitting only `signature`.
Include `key_id`, the SHA-256 of the raw public key. Hash artifacts over their exact bytes.

* The independent policy has `publisher_key`, `owner_key`, `revoked_ids`, `licenses`
  (an allowlist), `excluded_owners`, `ledger_sha256` and `targets`. Set the approved
  budgets before testing. Each backend has one target with `tier`, `max_vram_mib`,
  `max_ttft_ms` and `min_tokens_per_second`. Assign Lite, Fast, Pro and MoE once each.
  The Windows RX 9070 XT Vulkan cap is 16384 MiB and the Linux RX 7900 XTX ROCm cap
  is 24576 MiB. Supply the Apple Silicon Metal memory budget. CPU-only uses zero VRAM.
* The publisher signs `release.json` with `sha256`, `sources` and `components`.
  Its `sha256` map covers exactly the 22 files below, including all runtime archives.
  The source ledger maps source hashes to `owner`, `status` (approved),
  `training_approved` (true), `license` and `notice`. Use canonical lowercase owner IDs.
  For each tier and backend, `components` maps every shipped component ID (including
  the pack ID) to `license` and the full `notice`. Pin the canonical hash of
  `{"sources": ..., "components": ...}` after independently reviewing completeness.
  A publisher cannot remove an entry without changing the reviewed digest.
* For each of `Lite`, `Fast`, `Pro`, `MoE` and `GNN`, supply `TIER.hrpack` and
  `TIER.634.json`. The signed HRPK0001 manifest and chunk hashes cover one model,
  GGUF for language tiers or ONNX for Tier 2. Verify each chunk while hashing the
  entire pack and the model span separately. A pack approval flag grants no release approval.
* Export the item 634 journal's `paired` and `evidence` with `tier`, `pack_sha256`,
  `qualified`, `known_fact_regressions`, `displayed_unsupported_claims`,
  `missing_evidence`, `refusals`, `correct`, `cases`, `sealed_owners` and
  `development_owners`. Include all training, validation and previously exposed owners
  in development. Group sealed deltas by independent owner before export. Each control
  has `deltas`, `gain` and exact `p` as [1, 2 raised to the number of wins].
  Check base, retrieval and current, plus CPU and heuristic for routing GNN.
  Reject any loss, owner overlap or probability above 1/20. A journal event alone
  lacks the independent safety counts and partition record.
* For each of `vulkan`, `rocm`, `metal` and `cpu`, supply `BACKEND.archive` (the
  original runtime bytes), `BACKEND.766.json` (the native six-gate QA report) and
  `BACKEND.770.json`. Require the requested backend, native sandbox enforcement and
  a verified network namespace on Linux. Match the setup model hash to the signed
  payload. Check `pack_sha256` when present in QA. The benchmark binds the exact QA
  bytes to the pack, including for runners that report only the payload hash.
* The benchmark export has `backend`, `tier`, `verdict`, `synthetic`, `simulated`,
  `pack_sha256`, `runtime_sha256`, `qa_sha256`, the item 634 `evidence` hash and
  `measurements`. Each row has `kv`, `n_cpu_moe`, `cases`, `correct`, `regressions`,
  `peak_vram_mib`, `ttft_ms` and `tokens_per_second`. Include FP16, Q8_0 and Q4_0
  with zero offloaded layers. For MoE repeat all three with positive `--n-cpu-moe`.
  Require identical scores, no per-case regressions and compliance with the tier
  limits for every row. The QA latency limit applies to cached first tokens.

The inventory and exports are the dossier's interchange format. The publisher must
verify the collection process, sealed partitions and device identities before signing.
File authentication alone cannot establish that a physical measurement took place.

### Owner decision

Read `dossier.md` or the standalone `dossier.html` alongside `dossier.json`.
Recompute `dossier_sha256` over the canonical JSON excluding that field.
After checking the candidate and the review checklist, Lee signs a separate object
with `schema_version` 1, `owner` set to `Lee Farrand`, `release_approved` true,
the unsigned candidate's `dossier_sha256` and the owner's `key_id`. Add the
`signature` and supply the record with `--signoff`. The verifier repeats all checks,
requires the same candidate digest and verifies the independent owner signature.
The approved dossier includes the sign-off and has a new digest.

## Build local preference data (item 633)

`tools/ai_dpo_synthetic.py` has a Python API. Use one live item 625 ledger per project.
Give both changes the same decision ID, input board, rules, revision and target.
Store the exact reply in each certificate's change field. The accepted change must pass.
The other change must have a verified failure and approval for use as a negative example.
Supply the two certificate IDs, two review reasons and the input board claims.
Item 409 must confirm each claim. The checker does not interpret free text.
Review the complete reply and list all citations in the claims.

```python
from ai_dpo_synthetic import Question, Review, build

question = Question(project_id, board_sha256, "supply", "rail", {"pin": 2}, prompt)
pair = Review(question, approved_id, negative_id, reason_for, reason_against, claims)
# Show pair.grants() for separate approval of each side. Supply only approved IDs.
corpus = build([pair], ledgers={project_id: ledger}, grants=approved_grants,
               sealed=held_out_questions, markers=private_markers)
```

Use the same family and topology names across revisions. Use canonical numeric parameters
and units. For a generated circuit, the topology name is its name in `FAMILIES`.
Reserve all evaluation questions in `sealed`. Supply validation family names in `validation`.
A project, board digest, family, topology, parameter set or prompt cannot cross partitions.
Supply the revoked project IDs in `revoked`. The builder also checks the live training export
before and after the build. Discard private outputs on revocation. Rebuild before each use.
Use `difference_questions` on a reviewed row for local repair, comparison and refusal prompts.
A follow-up question grants no permission to train.

Request original cases with `synthetic=[("rc_low", 42, False), ("rc_low", 42, True)]`.
This request needs at least four reviewed pairs in the same partition.
Set `per_hundred` before the run. The maximum is 50 synthetic rows per 100 reviewed rows
in each partition. Pass all earlier manifest descendant IDs in `previous`.
The generator takes no parent answers. It changes a circuit parameter to test a fault.
It checks a second calculation and the limit verdict. The examples cover ideal models only.
Set `router` or `KR_ROUTER` to the local executable for the native SPICE check of the loaded
divider, six filters, two amplifiers, feedback divider, sense taps and clamp. The other five
cases use analytical checks. A failed native check stops the build.

Keep `corpus.reviewed` private. Only `corpus.synthetic` (UTF-8 JSONL) and `corpus.manifest`
are for redistribution under Apache-2.0. Each row has a SHA-256 over its canonical JSON
before the hash field is added. The manifest identifies the exact synthetic file bytes.

`compare` calls the approved local trainer four times with the same frozen base bytes.
It tests supervised adaptation and direct preference optimization (DPO) on reviewed data
alone and with generated cases. The trainer receives the objective and training JSONL.
It returns a function that takes one prompt. Only the scorer reads the expected answers.
Give it independent human evaluation cases for earlier skills, rare faults and transfer.
Pass earlier correct case hashes in `prior`. A missing prior task, private marker, lost skill
or failure to beat both supervised controls blocks the candidate. The tool cannot activate it.
`tests/python/test_ai_dpo_synthetic.py` checks the loss and the comparison with a small CPU
fixture. A gain on real adapters still needs the approved item 632 trainer and local examples.

## Train a local low-rank adapter (item 632)

`tools/ai_lora_trainer.py` fits the output layer of a small attention model.
The two outputs select the divider check or the physical pin check from item 588.
The trainer checks each approved correction against the current source and the independent task checker.

It reserves the development families in the item 588 ledger. A revoked source or a held-out family stops the job.
No adapter can become active here. Item 634 controls that decision.

Use two local `local_circuit_llm.ApprovedFile` records outside the project.
Supply the approved SHA-256 values separately. Each JSON file has `version` 1 and a `license`
of `MIT`, `Apache-2.0` or `CC0-1.0`.

The tokenizer has a `words` list with
`divider`, `selection` and `example` in the order of the rows in `embedding`.
The base has an `attention` object with three `embedding` rows and two `head` rows.
Use one even width from 2 to 256 for all rows.

The last token queries the two input embeddings. The query, key and value use the same frozen table.
Only matrices A and B in `W + (alpha / rank) BA` change.
The `qlora` method packs the frozen rows at four bits per value with one scale per row.
The worker receives the decoded output weights for each step. This test does not measure large model memory savings.

```python
from ai_lora_trainer import Example, Job, Limits, Slot, run, verify

example = Example(saved_id, family, allow_training=True)
job = Job("cycle-3", base, tokenizer, (example,), backend="reference",
          method="lora", seed=7, limits=Limits(steps=32))
grant_id = job.grant(reader)

def sample(pid):
    reading = owner.read_resources(pid)
    return Slot(owner.current_grant(), owner.editor_is_idle(),
                reading.ram_bytes, reading.vram_bytes, reading.watts)

result = run(reader, job, sample)
if result["status"] == "inactive":
    manifest, adapter = verify(reader, job, result["sha256"])
```

Obtain a separate grant for `grant_id` from the project owner before each job.
Use a new name for each job. Supply live totals for the supervisor and its worker.
The callback receives the worker PID during a request and `None` between requests.

The supervisor checks the readings at step boundaries and every 50 ms during a worker wait.
These checks need a trusted meter. They cannot prevent a transient peak between samples.
The disk limit covers the previous file and the staged file. The time limit includes earlier complete steps.

Editor activity stops the worker. Keep the digest in `result["checkpoint"]` outside the private library.
After a new consent check, call `run(reader, job, sample, resume=digest)`.
A null digest means that no step completed.

Each atomic file contains the manifest and both matrices.
The supervisor compares each update with the CPU calculation. A fresh CPU process must reproduce the final scores.

Use `probe(backend)` to check the local runtime. An available runtime still needs a successful update.
The standard library supplies `reference`. The `torch-cpu`, `cuda`, `hip` and `directml` paths use PyTorch and PEFT.
The last path also needs torch-directml.

The `mlx` path uses MLX and MLX LM on Metal.
The experimental `vulkan` path reports the missing backward and optimizer operations.
The worker has no model loader, network client or alternative backend.

Use `model_pack(reader, job, digest, license="MIT")` only with separate distribution rights for the adapter.
Each example also needs `redistributable=True` before the fit.
The function returns ZIP bytes and their SHA-256 value. Keep the digest separate.

Use `verify_pack(data, digest)` to check the archive. It contains only the inactive adapter and the manifest.
No base weights, tokenizer files or source examples enter the archive.

See `tests/python/test_ai_lora_trainer.py` for the synthetic divider and the interruption checks.
Set `KR_LORA_DEVICE` to a backend name for the optional device test with psutil.

### Local device checks, 29 December 2026

StudyPC was in use. Each job ran 12 steps on one synthetic divider with seed 17 and rank 1.
All six jobs passed the CPU replay. The table gives LoRA first and QLoRA second.

| Backend | Peak sampled RAM, bytes | Final file, bytes | Last loss |
|---|---:|---:|---:|
| Python 3.12 reference | 62,132,224 / 62,091,264 | 2,061 / 2,063 | 0.01920 / 0.02708 |
| CPU, PyTorch 2.16.0, PEFT 0.22.0 | 677,126,144 / 677,273,600 | 2,367 / 2,369 | 0.01920 / 0.02708 |
| RX 9070 XT, DirectML, PyTorch 2.4.1, PEFT 0.14.0 | 682,774,528 / 683,192,320 | 2,423 / 2,424 | 0.01920 / 0.02708 |

The RAM figures sum the resident sizes of the test process and its worker. They can count shared pages twice.
The test supplied simulated power and VRAM readings. It did not trace individual GPU operations.
These results establish no transfer gain on other circuits.

The installed builds had no CUDA or HIP device. This Windows host had no MLX runtime.
Metal on the M5 Max and HIP on the RX 7900 XTX still need device checks.
Vulkan has no trainer.

## Core ML comparison for local advice (item 589, in progress)

`tools/local_circuit_coreml.py` is an optional test tool. Item 587 works without it.
No driver, model or converter is downloaded. The router and plugins do not load this tool.

| Host | Local advice |
|---|---|
| Windows or Linux | Use the portable CPU model or compare Vulkan and CUDA. Core ML returns `unavailable`. |
| macOS before 15 | Use the portable CPU model. The comparison returns `unsupported_os`. |
| Intel Mac | The comparison requires Apple silicon. |
| Apple silicon, macOS 15 or 26 | Probe the local installation. Both native runs are pending. |
| Apple M1 Max, macOS 27.3.1 | [All eight configurations matched the CPU control](../bench/sweeps/2026-12-29_item589-coreml-m1max/README.md) on two synthetic projects. |

Use the approved `cpu` and selection from item 587. Supply a trusted function that reads all
current session hashes and all reference verdicts again at each call. For example,

```python
from local_circuit_coreml import availability, compare

def authoritative():
    return {"route_hashes": session_sha256_by_name(), "verdicts": reference_verdicts_by_name()}

host = availability()
report = compare(b, "facts.json", "design.sch", ["R99", "R10"],
                 model=cpu, authoritative=authoritative)
```

Both maps must contain entries. Use lowercase SHA-256 hex strings for the session hashes.
The tool checks the maps and the current evidence after the CPU control, each conversion and
each prediction process. A change stops the comparison. Only a complete match can return the
two verified CPU answers. On failure, use the fresh evidence view. No answer can change a verdict.

The optional worker requires a local installation of coremltools 8.3.0 with NumPy, the
macOS 15 target, `MLComputePlan` and compiled model support. The two approved data files
set the weights and tokenizer hashes. A one-hot row selects one observed word pair.
A linear layer returns one count per word. Both shapes are fixed at conversion.
The original weights use float32. The compressed weights use float16 with float32 input
and output. Large counts can round or exceed the float16 range. Record each refusal.
The worker reports conversion errors without trying a substitute model.

Each comparison has a private temporary folder. Each worker checks the compiled
`.mlmodelc` tree against the digest from compilation before use. A new process runs each
weight and unit combination. It decodes the two prompts in sequence with fresh word histories.
Only the model data and prompt words reach prediction. The process exits and the folder is
removed at the end of the comparison. No project shares a decoder or a cache.

The probe asks the native runtime for available devices. The Python wrappers can load even
when the native binding is missing. Each row records package bytes, peak resident bytes
and Python network attempts for the conversion and prediction processes, verified answers
and refusals. Rows for one precision share a conversion. Compare `CPU_ONLY`, `CPU_AND_GPU`,
`CPU_AND_NE` and `ALL` separately.
The compute plan lists expected devices per operation. Actual execution stays `unknown`
without a device trace. A request for the Neural Engine cannot prove its use.
Decision 48 gives no speed exception for Core ML.

Set `KR_REQUIRE_COREML=1` and run `tests/python/test_local_circuit_coreml.py` on each Mac
to require the native matrix. Run offline with an empty cache and trace network attempts
for the full process tree. The Python worker refuses socket activity. The portable tests
use a simulated runtime and cannot verify native network activity or device execution.

## Vulkan and CUDA circuit advice on Windows and Linux

`tools/local_circuit_gpu.py` compares one explicitly selected helper with the same item 587
CPU control. Both helpers use the approved model directly. Neither requires Core ML.
The default build, CPU path, route and release packages have no new dependencies.

| CMake option | Target | Local requirements |
|---|---|---|
| `KR_ADVICE_VULKAN` | `kr_advice_vulkan` | Vulkan headers, loader, `glslc` and a compute driver |
| `KR_ADVICE_CUDA` | `kr_advice_cuda` | CUDA Toolkit with `nvcc`, a compatible host compiler, NVIDIA GPU and driver |

To build only the Vulkan helper from the project root, use an external build directory.
For CUDA, change the option and target as shown in the table. Enable both to test both.

```sh
cmake -S . -B ../advice-build -DKR_BUILD_TESTS=OFF -DKR_ADVICE_VULKAN=ON
cmake --build ../advice-build --config Release --target kr_advice_vulkan
```

The executable is under `experiments/native_gpu/advice` in the build directory.
Visual Studio adds the configuration directory and the `.exe` suffix. Approve the absolute
local path and SHA-256 digest outside the project. Use the same `cpu`, `b` and
`authoritative` function as above.

```python
from local_circuit_gpu import GpuHelper, compare

helper = GpuHelper("vulkan", executable_path, approved_sha256)
report = compare(b, "facts.json", "design.sch", ["R99", "R10"],
                 model=cpu, authoritative=authoritative, helper=helper)
```

For CUDA, specify `"cuda"` and approve its own binary. The Python process copies the checked
bytes into a private directory for one run. The child receives numeric candidate indices and
counts only. No project data, prompt or word text enters the native process.

In `experiments/native_gpu/advice/`, `main.cpp` checks the bounded input and packs one list
per context. `vulkan.cpp` dispatches `advice.comp`. `cuda.cu` dispatches the CUDA kernel.
Both use `winner.inc` to select the largest unsigned 32-bit count in each list.
The smaller word index wins a tie. The CPU checks every winner and decodes both prompts.
`tools/local_circuit_compare.py` checks both answers, fresh evidence, session hashes and
reference verdicts for all three optional backends. Any failure withholds both answers.
No failed request selects another backend.

The report gives the driver version number, device name and device type. Vulkan prefers
discrete, integrated and virtual GPUs in that order. A Vulkan CPU device is labelled
`software`. CUDA uses the current visible device. These records make no speed claim.

CTest runs the live checks for each configured helper when tests are enabled.
For a direct run of `tests/python/test_local_circuit_gpu.py`, set `KR_ADVICE_VULKAN` or
`KR_ADVICE_CUDA` in the environment to the corresponding executable path.
Windows Vulkan has run on a Radeon RX 9070 XT. Linux Vulkan has run under WSL on
Mesa llvmpipe and on both AMD GPUs in `ub-5` (Ubuntu 26.04.1, Mesa RADV 26.2.4,
commit `4c7c50196`). The default run used the RX 7900 XTX. A second test set
`MESA_VK_DEVICE_SELECT=1002:15bf!` in the child environment to select the 780M.
Both passed the live comparison, including the 4,096-row model. On each device
`strace` recorded four successful `DRM_IOCTL_AMDGPU_CS` calls and no socket calls.
Native CUDA execution on Windows and Linux remains pending.

## Local model qualification (item 621)

`tools/local_circuit_runtime.py` runs one explicit target in a private temporary directory.
The host supplies an approved model and a `Target(backend, device, driver, index, strict, isa)`.
The device and driver fields identify the host probe. The index selects the device.
Use `baseline`, `AVX2` or `AVX512F` for the minimum CPU instruction set.
NumPy checks CPU support before the worker loads the model runtime.
The router has no dependency on these packages.

- Use `run(model, target, tensors)` for ONNX. Supply a dictionary of named input arrays as JSON lists.
  The isolated Python environment needs NumPy, ONNX and one ONNX Runtime build.
  The CPU reference uses `Target("cpu")`. The `ONNX` table lists the other providers.
  The profile gives each operation and its provider. Strict mode rejects partial CPU execution.
  Core ML permission alone cannot identify the device.
- Use `run(model, target, prompt, runtime=package)` for GGUF. The package must contain
  `llama-completion` and its libraries. The `GGUF` table lists the device selectors.
  The worker limits the prompt to 1024 bytes, the context to 256 tokens and the reply to 16 tokens.
  A layer count cannot prove kernel placement. Set `strict=False` for a GPU layer trial.
- Use `apple_manifest(source, conversion)` to check a separate MLX or Core ML package.
  The approval binds the CPU source digest, package digest, converter, format and precision.
  The manifest gives no permission to use an unverified result.

The worker checks the input and output limits of 4 MiB each. The process limit is 120 seconds.
Only a row with status `ran` supplies output. No error starts a second provider.
The caller must compare the output with the CPU reference before device selection (item 622).
The [StudyPC checks](../bench/sweeps/2026-12-29_item621-studypc-backends/README.md)
give the optional packages, trace limits and reproduction steps.

## Stage a cited datasheet part (item 653)

`tools/datasheet_extractor.py` reads local text PDFs with optional PyMuPDF
(tested with 1.26.7). It makes no network or model calls. The local worker has
no PDF grant. The reader accepts explicit tables and sends ambiguous documents
back for human review. Install the reader in a virtual environment, then run

```sh
python -m pip install "PyMuPDF>=1.26,<2"
python tools/datasheet_extractor.py device.pdf --package QFN-16 --router build/hyperroute --out-dir proposal
python tools/datasheet_extractor.py device.pdf --package QFN-16 --verify proposal/part.json
```

Use a new directory. The generator defaults to `KR_ROUTER` or `hyperroute` on PATH.
`--package` can be omitted for one variant. `--verify` reconstructs the complete
`kr_datasheet_part_v1` envelope from the PDF and rejects any changed or extra
field. It checks the evidence only. It does not approve library installation.

The supported input is a sequence of horizontal text rows. For example, the
beginning of a two-package table could read

```text
Manufacturer: Test Devices
Revision: B2
Package MPN Pads
SOIC-8 XA8 8
QFN-16 XA16 17
Name Type Swap SOIC-8 QFN-16
VIN power_in - 8 1
NC no_connect - 2 5
D0 input D 5 7
D1 input D 6 8
GND passive - - EP
```

Supply every pin. Each package occurs in one header. Tables can continue across
pages. A dash marks an absent terminal or swap group. The optional `Swap` column
groups interchangeable pins of one electrical type. The package suffix counts
ordinary terminals. `Pads` includes NC and the exposed pad. An explicit `EP` or
`ThermalPad` number or signal identifies the extra QFN pad. Supported geometries
are SOIC, SOT-23 with 3, 5 or 6 leads, equal-sided QFN and full rectangular BGA
with up to 20 JEDEC rows.

- Use `Package dimensions QFN-16` and `Dimension Min Typ Max Unit`. In multi-package
  sheets each dimension table needs its own package. All families require `body_x`,
  `body_y`, `body_height` and `pitch` in mm. Add `ball_diameter` for BGA, or
  `lead_length` and `lead_width` for leaded parts. SOIC and SOT also need
  `lead_span_x`. Exposed pads need `ep_width` and `ep_length`. Item 401 receives
  typical values and the larger deviation where it accepts a symmetric tolerance.
- Optional `Absolute maximum ratings` and `Thermal characteristics` use
  `Parameter Min Max Unit` or `Parameter Value Unit`, such as `VIN -0.3 6 V`
  and `RthJA 45 °C/W`. `Layout rules` uses `Rule Limit Value Unit`, for example
  `VIN_bypass_distance <= 2 mm`. Append the package to a section title to
  restrict its scope. The reader rejects unknown units and unsupported rows.

Each row and its header carry the PDF SHA-256, one-based page, the union of
the text boxes normalized to the page from the upper left, and the verbatim
text. Independently drawn cells retain their line breaks. The reader checks
the text in that rectangle before accepting it. Scans, rotated pages, free-form
prose and unsupported tables need manual review.

Staging runs item 401 on `footprint.json` in a temporary directory and reads the
numbered copper pads back from `Datasheet.pretty`. The centres in `catalog.json`
come from those pads. Item 643 supplies the symbol writer for `Datasheet.kicad_sym`.
Item 602 checks the graphic, signal and pad bindings in `kr_library.json`. Its
`/U1` entry is a review placeholder for the actual instance path. Review the
proposal before assigning it to a project. No project or built-in catalog is
changed. `tests/python/test_datasheet_extractor.py` generates multi-page PDFs
and checks the evidence and native outputs offline.

## Verify a subcircuit from a local PDF (item 823)

Use `synthesize_pdf(PdfJob)` in `include/kr/ai_subcircuit_synth.hpp`.
Set `ic` to a local PDF. Set `target` to the required rail or low-pass response,
load step, limits and service life. Use SI units except for the fields marked
mV, degrees, dB or years. Set `passives` if a second PDF contains the passive
component limits. Otherwise put those limits in the IC PDF. Set `destination`
to a new local directory or leave it empty for an in-memory result. The call
does not change the board. The Item 812 host can set `EngineeringHost::ngspice`
to `bind_pdf_probe(circuit_id, job)`. The probe accepts only that circuit ID.
It reserves four analyses per attempt for a rail and six for a filter.
It returns the measured values for both corners and cannot write a bundle.

`src/ai_subcircuit_pdf.cpp` reads only the selected files through
`scan_selected` in `src/ai_datasheet_rag_bboxes.cpp`. Each field keeps the
source text, file SHA-256, one-based page and rectangle in PDF points from
the lower left. The reader checks the files again before it releases the
result. A missing row has no citation. The diagnostic names the missing
field and the files that were checked.

Use a text PDF with one field per line. Use a space between the name, value
and unit. Names and units are case sensitive. The tests in
`tests/test_phase_cp_subcircuit_synth.cpp` give complete examples.
Scans, unresolved text, duplicate fields and ambiguous columns stop the check.
The reader accepts the following rows.

- Give `MPN`, `Footprint` and `Topology` one identifier each. Use
  `SynchronousBuck`, `Buck` (external diode), `LDO` or `SallenKeyLowPass`.
  Give each pin as `Pin 1 VIN` or use the native pin table. Supply VIN and
  GND, FB and SW for a buck, FB and OUT for an LDO, or IN+, IN- and OUT for a
  filter. Add COMP for external compensation. Other pin functions need review.
- Supply `V_IN_min`, `V_IN_max`, `V_IN_abs_max`, `V_OUT_abs_max` in V and
  `I_OUT_max`, `I_OUT_abs_max` in A. In an Absolute Maximum Ratings table,
  use VIN, VOUT, IOUT and TJ with an optional minimum before the maximum.
  In Recommended Operating Conditions or Electrical Characteristics, use
  VIN, IOUT, VFB and FSW with minimum, typical, maximum and unit columns.
  The reader uses typical VFB and FSW. A dash cannot supply a required number.
- For a rail give `V_FB` (V), `theta_JA` (C/W), `T_j_max` (C), `Error_gm`
  and `Power_gm` (S), `Current_pole` (Hz) and `Compensation` (internal or
  external). Internal compensation needs `Rc` (ohm), `Cc` and `Chf` (F).
  A buck needs `f_SW` (Hz) and `Buck_loss` (W). An LDO needs `Dropout` (V),
  `ESR_min` and `ESR_max` (ohm). A filter needs `GBW` (Hz) and `Slew` (V/s
  or V/us).
- Use the prefixes `R.`, `L.`, `ceramic.` and `Cout.` for the required
  families. Give each family a `footprint`, `voltage` (V), `minimum` and
  `maximum` (ohm, H or F). Give `R.power` (W), `L.Isat` and `L.Irms` (A).
  An external diode needs `D.part`, `D.footprint`, `D.reverse` (V),
  `D.forward` (A) and `D.drop` (V). SI prefixes p, n, u, m, k and M apply
  to simple electrical units.
- For each capacitor family give `kind` (Stable, ClassII or Aluminium),
  `ESR` (ohm), `ripple_rms` (A) and `temperature_loss` (%). ClassII also
  needs `bias_loss` (% at the operating voltage), `aging` (%/dec) and
  `test_rms` (V, below 1 V). Aluminium needs `end_loss` (%),
  `esr_multiplier` (x), `seal_life` (yr, at most 15), `rated_hours` (h),
  `rated_temperature` (C), `thermal` (K/W) and `heating_interval` (5 or 10 C).

`src/ai_subcircuit_synth.cpp` selects E96 resistors and E24 capacitors and
inductors. A family must cover the selected values at the specified stress.
Item 799 uses 48 hours for Day 1 and 8760 hours per year. The seal check
uses full rated ripple and aged ESR at 60 to 95 C ambient. The output bank
uses the full cited endurance loss at Year N. The solver uses a current-mode
averaged rail model with a switched inductor stimulus for a buck, or a
single-pole amplifier for a Sallen-Key filter. These models do not qualify
silicon, package parasitics, component tolerances or board layout.

The POSIX runner requires local ngspice. It tests up to 12 designs.
Both corners must pass the load or signal step, ripple, voltage, current,
gain and phase limits. The phase floor is 55 degrees. The AC sweep covers
0.01 Hz to 10 GHz. Without a phase crossing the reported gain margin is
a lower bound. A failed simulation stops the run. A test executor cannot
release output. A refusal returns reasons and no bundle.

On success use `subcircuit.kicad_sch`, `placement_cluster.csv` and `bom.html`.
Connect the global labels with the same `HR_<design>_` prefix in the parent.
Change the prefix for independent copies of the same design. The placement
offsets are in mm from U1. Check clearances for the actual footprints.
The BOM gives the effective bank capacitance (C2 for the filter), ESR,
ripple, droop and margins at each corner. The rail check also integrates
the squared bank current over the full step record. The BOM links use
PDF page and view rectangle parameters. A viewer that
ignores the rectangle can use the printed coordinates. Run the hidden
`[subcircuit]` tests with ngspice and `kicad-cli` available to check the
live simulations and ERC.

## Synthesize a KiCad schematic from a board spec (item 643)

Run `python3 tools/prompt_schematic.py --spec spec.json --out-dir out` with a dedicated
output directory. The standard-library API is `synthesize_schematic(spec, out_dir)` followed
by `verify_schematic(out_dir, run_erc=True, run_spice=True)`. For example, this subset of
`kr_board_spec_v1` supplies an indicator from a 3.3 V buck converter.

```json
{
  "schema_version": "kr_board_spec_v1",
  "project_name": "indicator",
  "safety": {"status": "ok"},
  "rails": [{"name": "GND", "voltage_v": 0}, {"name": "VIN", "voltage_v": 5},
            {"name": "VOUT", "voltage_v": 3.3}],
  "blocks": [
    {"id": "supply", "kind": "usb_c_power", "edge": "left", "params": {}},
    {"id": "converter", "kind": "buck_regulator", "edge": "interior", "params": {}},
    {"id": "light", "kind": "led_indicator", "edge": "interior", "params": {"current_ma": 5}}
  ]
}
```

The compiler owns prompt interpretation and safety review. Synthesis rejects a refused board
before creating files. Unknown blocks, unverified pin overrides, incompatible supplies and
ambiguous regulator stages fail closed. The power path is USB-C or a centre-positive barrel
jack, then optional buck and LDO stages. A single voltage immediately before an LDO
names its output. The compiler records the assumed 5 V input for review. On power boards
a screw terminal supplies a board without a jack or exposes the final rail with a jack.
On signal and driver boards it serves the filter, amplifier, motor or relay contacts.
The RC output feeds the non-inverting amplifier when both blocks are present.

The MCU uses its internal oscillator, SWD on PA13/PA14 and I2C on PB6/PB7. An explicit
GPIO header replaces the default full breakout. Unused pins are marked no-connect.
With a reset button and no MCU, the last signal pin exposes reset. Component choices
still need engineering review.

`VERIFIED_PART_CATALOG` records KiCad 10.0.9 symbol sources and local footprint pad
centres in mm. Compare pin numbers, types and package drawings to the named library parts
before updating the catalog digest in `tests/python/test_prompt_schematic.py`. The buck
divider follows TPS562200 data sheet SLVSCB0E equation 2. E24 rounding applies to filter
values, gain and LED resistors. A project-local symbol table and library accompany the
embedded symbols. KiCad uses the standard footprint libraries for footprint lookup.

The function returns the same data it writes to `netlist.json`. Each component has a
`ref`, `part_id`, `block_id`, `edge_preference`, footprint, logical pins, connections and
physical pads. Several pads can share a pin number. Nets carry `name`, `class` (Power or
Signal) and `endpoints` with string `ref` and `pin`. The BOM groups references by part and
value. UUIDv5 keys use the project and stable object identifiers. Verification rebuilds
these artifacts from the recorded design inputs and checks every byte before running tools.

`schematic_report.json` records SHA-256 digests, part provenance, ERC findings and ideal
SPICE pre-checks. KiCad runs in a temporary project copy. Its absence and the `--no-erc`
and `--no-spice` switches are explicit report states. With ngspice present the tool checks
RC cutoff from AC magnitude and measures DC gain, fixed-drop LED current, LDO headroom
and buck feedback voltage. Without ngspice it uses the analytical values. These checks
omit switching dynamics, tolerances and thermal limits. A pass never grants fabrication
approval. The live tests compare KiCad's exported pins, classes and footprints to the JSON.

## Live prompt qualification (item 647)

`tests/python/test_prompt_end_to_end.py` checks the compiler, catalog and placement
together. Set `KR_ROUTER` to the built executable and put KiCad 10 and ngspice on PATH
for the native CLI, saved copper, revision and Studio HTTP checks. The live CI job
sets `KR_REQUIRE_LIVE=1` to fail if a tool is missing. Studio uses the schematic
report's part digests only for the matching netlist. An unsupported MCU family,
explicitly unknown custom block or empty block list gives an `unverified_placeholder`
in the pipeline report and stops before synthesis.
The [ten cases](../bench/sweeps/2026-12-29_item647-prompt-to-pcb-10prompts/README.md)
include the limits of the electrical checks and the exact repeatability comparison.

## Sheet interface contracts (item 657)

`SignalHarnessResolver` takes the bytes of a version 1 `kr_harness.json` dictionary.
A leaf has a stable ID, a display name, a positive width, a direction and an electrical type.
A nested member refers to another named bundle. For example,

```json
{"schema_version":1,"bundles":{
  "Clock":[{"id":"clk","name":"SCK","width":1,"direction":"out","electrical_type":"clock","net_class":"${CLASS}"}],
  "Port":[{"id":"bus","name":"SPI","bundle":"Clock"}]
}}
```

Each port binds dotted IDs such as `bus.clk` to reference and pin numbers in ascending
bit order, starting at zero. The instance `CH1` gives this leaf the net `CH1.SPI.SCK`.
A wider leaf adds `[0]`, `[1]` and so on. A binding may rename individual lanes.
Sharing a clock requires the same explicit net name and driving pin on both channels.
The two contracts must agree on IDs, names, widths, electrical types and pair membership.
The `reverse` flag exchanges `in` and `out`. The directions `inout` and `passive` are symmetric.
Use `power` for a supply and reciprocal sibling `pair` IDs for `diff+` and `diff-`.
An invalid binding throws before the caller receives any nets.

Net names and directive values expand `${PARAM}` in instance, sheet, then project order.
A directive on a vector covers every bit. The resulting records carry the net class,
the negative net of a differential pair, clearance or maximum length in integer
micrometres, or impedance in integer ohms. Conflicting assignments fail.

`IncrementalLiveErc` indexes pins by sheet, reference and number. A delta replaces
or removes pins. It invalidates both the old and new net, including endpoints on
other sheets. Unattached pins are checked individually. Batch ERC rebuilds all groups.
`VariantSchematicRenderer` joins the sheet to `AssemblyVariantReport` by instance path,
using a unique reference when a path is unavailable. It returns a copy with the effective
fields and separate view, SVG and PDF overlays in sheet coordinates. Both plots use
the text audit's stroke font and reject unsupported glyphs.

## View Only and 2D inspection (item 907)

Open a board in Local Board. Select **View Only** to create an empty `.hr-view-only` directory beside the board.
Clear the box at the same level to remove the directory. The lock stays in effect after a restart.
It covers the directory and its subdirectories. The switch needs permission to change the directory.
Select the switch before you start a job. It cannot stop a separate process that already started a write.

The CLI and the local MCP server also accept `--view-only` for one process.
The flag does not change the project lock. The lock takes precedence over MCP `--allow-writes`.
The server checks the lock at dispatch and before publication.
The CLI permits console queries such as board facts, rule checks and board audits.
It refuses output files, job results and commands outside the inspection list.
Inspection can use temporary files outside the project. The lock does not control other programs or replace file permissions.

Enter a clockwise angle in **deg**. Put the pointer over the 2D canvas. Press **0** to reset the angle.
Hold **Shift** and drag the left mouse button to measure a distance.
Local Board uses micrometres. Quick Start uses millimetres. Both views show the distance in millimetres.
The angle changes only the camera. It does not change board coordinates, layer order, 3D views or files.

## Release packages (item 137)

The release workflow compares two independent sets of nine unsigned ZIP files and their records.
The `package` job uses the first set only after `verify` confirms that both sets are identical.
If a platform supplies a signature, the job rebuilds all three archives and their records with the signed router.
Otherwise, the job keeps the verified files unchanged.

`tools/check_release_zip.py` checks the CLI and manual plugin archives.
`tools/build_pcm_package.py` puts the IPC files directly under `plugins/`.
KiCad adds the package directory at installation. The tool checks both
metadata files offline with the KiCad v1 schema in `tools/pcm-v1.schema.json`.
The source is [KiCad PCM v1](https://go.kicad.org/pcm/schemas/v1).

The v1 license list has no AGPL entry. The package uses `open-source` and gives the exact
license in `license_spdx`, the description and the SBOM. The installed size counts the plugin files.
Only the separate `.metadata.json` file contains the final ZIP size, URL and SHA-256 digest.

Pull requests always use unsigned builds. Only a tag push or a manual run on `main` can use certificates.
Windows requires `WINDOWS_SIGN_CERT_PFX` and `WINDOWS_SIGN_CERT_PASSWORD`.
macOS requires `MACOS_SIGN_CERT_P12`,
`MACOS_SIGN_CERT_PASSWORD`, `MACOS_NOTARY_APPLE_ID`, `MACOS_NOTARY_TEAM_ID` and
`MACOS_NOTARY_PASSWORD`. Each certificate secret contains base64 data.

An incomplete set gives an unsigned build. A signature error or a notarization failure stops the job.
Only a tag push can start the `publish` job.

`tools/build_release_attestation.py` checks that all copies of the router match.
It writes a manifest per platform and a CycloneDX SBOM and an in-toto statement per ZIP.
The `records` job checks the records against the archives and the source commit.
The records describe the build. They have no independent signature.

## Reproducible release builds (item 316)

`CMakeLists.txt` sorts the `docs/troubleshooting/*.md` glob before generating `generated/kr/troubleshooting.inc`, and provides `-DKR_REPRODUCIBLE_BUILD=ON` to remove path, timestamp, and linker metadata differences:
- Linux (GCC and Clang): `-ffile-prefix-map` for the source and build directories, deterministic `ar qcD` / `ranlib -D` archives, and `-Wl,--build-id=none`.
- macOS (Apple Clang): `-ffile-prefix-map`, `ZERO_AR_DATE=1` for archive creation, `-Wl,-oso_prefix`, and Apple `ld`'s default content-hash `LC_UUID` (required by macOS arm64 `dyld`).
- Windows (MSVC): `/experimental:deterministic`, `/pathmap:` for the build and source directories, `/Brepro` on `kr_core` and release executables, `/NOCOFFGRPINFO`, and `/PDBALTPATH:`.

`tools/package_release.py` builds the CLI and KiCad plugin zip archives with sorted POSIX entry paths, fixed Unix modes, empty extra fields, fixed deflate compression level, and UTC timestamps from `SOURCE_DATE_EPOCH`. `tools/check_reproducible.py` compares two binaries or artifact folders bit for bit and reports the first differing ELF, PE, Mach-O, or ZIP location. `.github/workflows/release.yml` builds every platform twice on independent runners with different source and build paths and fails in `verify` before publishing if any archive differs.

## External schematic import

`ExternalSchematicImporter::import_memory` reads a byte string and keeps it verbatim with
the result. The optional file name selects library mode for record streams. No path is
opened. The four supported profiles are deliberately narrow.

- XML drawings use the library, device set, gate, symbol and device pad maps to resolve
  sheet pin references. An explicit net owns its segments. Sheets share net names.
  Multiple gates on one reference become one component. Standalone libraries export
  symbol definitions. DTDs and entity references are refused.
- JSON Lines starts with `["HEAD","SCH"]` or `["HEAD","SYMBOL"]`. Subsequent arrays are
  `COMPONENT,ref,value`, `PIN,ref,number,name,type,x,y`, `WIRE,x1,y1,x2,y2,...`,
  `NETLABEL,name,x,y`, `POWER,name,x,y`, `JUNCTION,x,y`, `ATTR,ref,key,value` or
  `BUS,x1,y1,x2,y2`. Only graphical bus spines are accepted. Member connections need
  explicit scalar nets.
- Pipe records use one line per record or a little-endian 32-bit byte count before
  each record, including an optional final NUL. Component owners use zero-based record
  indexes or explicit references. Sheet entries without a child graph are refused.
  A compound storage file must first be decoded into its record stream.
- EDIF uses one flat design with scalar ports. Port identifiers serve as pin numbers.
  Library and view references are resolved before joining instance ports. Arrays,
  multiple views, child designs and unresolved references stop the import.

The input limit is 4 MiB (1 MiB for EDIF), with at most 512 components and 2048 physical
pins. A placed symbol must fit in a column of 300 pins on one sheet. Geometry
uses integer source coordinates. Segment endpoints, pins, labels and junctions make
connections, while bare crossings stay separate. The writer redraws the design on a
2.54 mm grid with labelled wire stubs. The standalone library uses the embedded symbol
definitions. The JSON report records simplifications and the original bytes preserve
their source. Unsupported electrical records fail before returning a result.

`PinNetIsomorphismChecker` re-reads the emitted sheet through the schematic netlist
extractor. It checks the full set of reference and pin-number pairs, isolated pins,
and a bijection between source and output nets, allowing renames. Library-only
documents have no placed pins. The importer also checks the pin numbers in the standalone
library against the source definitions.

## Qualification charts

`tools/qualification_graphs.py` renders the four dated SVGs in [graphs](graphs/)
from the StudyPC and scaling extract and the Apple field records. The
[reproduction steps](BENCHMARKS.md#rebuild-the-charts) identify the inputs.

## Hazard Explorer (item 897)

Open a board in All Options. Select **Hazard Explorer** in the board controls.
Drag the dock divider up for more space. Select **Inspect board**.
The worker reads the accepted document, including unsaved edits.
The panel blocks review during a preview or after a revision change.
The panel repeats native checks after each accepted edit.

Use **Group and filter** to select the group fields.
Enter exact values for the filters. Select a row to see its witness.
Teal shows copper on the stated layer. Blue shows other layers.
The yellow arrow joins two witness points. A ring marks a single point.
The diagram uses a plan view. The value can include depth.
The panel shows no diagram when the checker gives no position.

Enter an author and a note. Select **Post comment**. Select **Reply** to answer a comment.
For a bulk waiver, use filters or flag rows and select **Flagged only**.
Check the match count. Enter the reason in the note field.
Select **Waive all matches**. Use **Undo review** or **Redo review** for one action.
Use **Copy audit JSON** to keep a record before you close the app.
The log uses Unix seconds. Reviews stay in memory for this session.
They do not change the board, the checker verdict or any release gate.

`src/gui_hazard_explorer_panel.hpp` and `src/gui_hazard_explorer_panel.cpp` control the dock.
`include/kr/hazard_explorer_cockpit.hpp` and `src/hazard_explorer_cockpit.cpp` collect
the reports and build the diagram. The model uses the review history in
`include/kr/gui_hazard_explorer.hpp` and `src/gui_hazard_explorer.cpp`.
The tests are in `tests/test_hazard_explorer_cockpit.cpp` and `tests/test_gui_hazard_explorer_panel.cpp`.

The board check reads the unified audit, the project track width floor and
live DFx results for copper features. It does not run KiCad DRC or infer
supplier limits, design intent, electrical loads or mechanical models.
Use `Reports::add` for native checker results. Supply only failed spans for
SI and PI heatmaps. Supply the applicable rules and all copper in `Revision`.
Use micrometres in the KiCad board frame. Give each violation a stable ID.
The model keeps every member of a joined finding. A change of identity gives
a fixed row and a new row. Each refresh starts a new undo history.

For other checker results, copy a complete JSON report. Select
**Inspect + clipboard report**. Supply a new report at each revision.
Use the SHA-256 of the exact board text. Use the complete applicable rule
definition. The first four witness values give the bounds of the full
sensitive area, including clearance. The last four give the two arrow ends.
Replace the example digest with the 64 hexadecimal digits.

```json
{"board_sha256":"BOARD_DIGEST","findings":[
  {"id":"U1-3-J2-1","domain":"Electrical","severity":"error","net":"CLK",
   "component":"U1","layer":"F.Cu","rule":"gap","definition":"gap >= 90 um",
   "witness_um":[0,0,300,300,100,100,160,100],"measured":60,"required":90,"unit":"um"}
]}
```

Use `DRC`, `LiveDFx`, `IPC4761`, `DFSC`, `Electrical`, `Clearance3D`, `SI`, `PI`,
`EMC`, `Insulation`, `DFM`, `DFA` or `DFT`. Use severity `critical`, `error`,
`warning` or `info`. The panel rejects stale board digests and duplicate IDs
within a domain. It cannot verify that the producer supplied all results.

The SHA-256 fingerprint includes the witness and all objects with bounds
that touch it. A missing position makes the entire board sensitive.
The document reader checks straight tracks locally. It checks other raw
board records and companion files across the board. This can cancel a
waiver after a distant change. A skipped revision also cancels waivers.
The diagram approximates arcs with chords. It cannot certify clearance.

## Integration at Merge Train 30

At `42e19c128` the desktop `GuiApp` initializes `GuiLocalAiPanel`, supplies
schematic and board context and calls it during rendering. The panel can
start the sibling worker, check a local pack and run the copilot. The KiCad
IPC plugin has a separate Python interface. The normal route needs neither
a model nor an accelerator.

The inventory below describes code built into the project. Build inclusion
does not guarantee a live GUI control. For example, spatial overlays, the
guided review board, privacy and persistence helpers and the Studio path
tracer have standalone tests. The [hardware measurements](PERFORMANCE.md#studypc-workloads-on-31-december-2026)
exercise probes. They do not measure those features inside the running
editor. See the [user guide](USER_GUIDE.md#what-works-in-the-desktop-app)
for the current desktop workflow.

## Local Board SI/PI overlays (item 885)

Select a routed xSignal in an item 802 TDR request.
Open **Local Board**. Open **TDR** in the inspector. Select **Load TDR**.
Select **SI/PI** beside **Fit**. Select a field and a palette.
Use **Model** to set the return net, trace current, voltage swing and trial pair gap.
Select **Apply**. Check these inputs before you use the estimates.

Click colored copper to move the waveform cursor.
Drag the waveform cursor to select copper.
The upper pane shows the local 3D copper. Drag in that pane to turn the view.
Clear **SI/PI** to restore board search.

- `src/tdr_inspector.cpp` keeps directed trace endpoints and two-way times in
  `include/kr/cascaded_tdr_correlator.hpp`. Via and component delays advance the cursor.
  The overlay follows the trace sections of one path. Arcs use the xSignal chords.
  The cursor can fall between samples. The inspector gives the nearest sample separately.
- `include/kr/si_pi_canvas_overlay.hpp` and `src/si_pi_canvas_overlay.cpp` map those
  intervals to the fields in `include/kr/si_canvas_heatmaps.hpp` and `src/si_canvas_heatmaps.cpp`.
  They cut the centerline at changes in adjacent reference copper and at explicit TDR slots.
  Each stripline needs both references. Only filled copper on the specified net counts.
  Islands, cutouts and missing fill give gaps. Refill the board after copper edits.
  The screen cannot detect all stale fills.
- These quasi-static estimates use the mean reference spacing and a thickness-weighted dielectric constant.
  For a gap, add half its length to the spacing as an estimate of the return detour.
  Severity equals one minus the original spacing divided by the increased spacing.
  An orange X marks a gap on every palette. Adjacent intervals have separate RGBA vertices.
  The five ticks show the field range on this route.
- The selected impedance target comes from the request.
  Other targets default to 50 ohm single-ended and 100 ohm differential.
  A single trace uses a trial pair gap of 150 um. A pair uses its routed gap.
  Coupling uses parallel straight traces on the same layer, the TDR rise time and a default 1000 mV swing.
  Each interval shows the peak from one aggressor. The dB floor is -240.
  Trace loss accumulates along the path at constant current (default 1 A).
  It excludes vias, loads and current division. The return net defaults to GND.
- `src/gui_tdr.hpp` checks the document revision and the request generation before it accepts worker results.
  `src/gui_si_pi.hpp` draws the fields and focuses an item 558 `Em3dCutout` on the nanometer grid.
  `src/gui_app.cpp` and `src/gui_app.hpp` connect the inspector to the canvas.
  `src/gui_quick_canvas.cpp` and `src/gui_quick_canvas.hpp` share the native 3D renderer.
  The preview shows nearby copper primitives that intersect the 2 mm square by their bounds.
  It uses the preview layer elevations. It runs no EM solver and exports no files.
## Whole-route TDR (item 802)

`src/xsignal.cpp` retains the ordered path only when the audit requests it.
Each step identifies the native copper, the pads, the direction and the layer.
Arc chords retain the arc UUID and the arc length.
`src/tdr_inspector.cpp` builds the model for the CLI and the panel in `src/gui_tdr.hpp`.
The panel clears the result after a board change or a failed reload.
`tests/tdr_fixture.hpp` supplies the same board and capture to both tests.

The inspector uses one physical stack region and explicit reference planes.
For a plain stack, the request supplies the material reference frequency.
The model uses the board values for Dk and Df.
A missing loss tangent means zero dielectric loss.

For each trace, `src/stackup_dispersion.cpp` supplies the impedance and loss at 0.35 divided by the 10–90% rise time in seconds.
The slope of phase at that frequency gives the group delay.
These values stay constant across the inversion band.
A differential path needs aligned parallel tracks of equal width and identical via and component steps.
The selected leg supplies the coordinates.
The inspector rejects asymmetric paths and ambiguous branches.

The model uses the delay of each via gap and the declared delay of each series part.
A pad or via has no additional parasitic impedance without a block.
A series part without a delay or fixture acts as an ideal connection.
The model excludes package transit time.

Use the entry pad UUID for a series fixture.
Supply only the extra delay outside the fixture.
A block applies once at the first occurrence of its UUID.
A trace offset must fit in that first step.
A slot uses the specified inductance at the center of the specified span.
The model does not infer a slot or its inductance from a polygon.

`src/cascaded_tdr_correlator.cpp` terminates each section in the downstream network.
The inverse transform includes multiple reflections.
Fixtures use full Touchstone 1.x matrices with the header `# GHz S RI R` and the port resistance.
The four ports are input +, input −, output + and output −.
The common mode has a matched load.
Use half the differential reference resistance per physical port.

Supply fixture and S11 data from DC through the filter band.
For a 10–90% rise time in ns, 4 divided by that time gives sufficient GHz for a Gaussian edge.
Use 10 divided by that time for a raised cosine edge.
The inspector rejects incomplete bandwidth and a time window above 65,536 samples.

The time axis uses round-trip delay from the launch pad.
The sample location follows the accumulated group delay.
A sample within half a cell of a landmark shows its coordinates and UUID.
The cell width equals the specified rise time divided by twice the local delay per millimeter.

The distance error equals the path distance times the specified velocity uncertainty fraction.
Use a fraction above zero and below one.
The map assumes a direct echo.
Multiple reflections and unmodeled fixture delay can move an apparent echo away from its cause.
The map cannot identify a unique fault.
## Merge Train 30 engines (items 95, 137, 202, 217, 263, 295, 641, and Phases CF, CN–DD)

- **Portable parsing, transport, and large-board scaling:** `portable_from_chars.cpp`
  provides bounded locale-independent decimal floating-point parsing for macOS 14 and
  cross-platform builds; `worker_shm_transport.cpp` adds optional shared-memory snapshots
  and SPSC worker channels (item 295); `large_board_scaling.cpp` profiles and guards
  large-board memory and throughput scaling (item 95); `process_profile_provenance.cpp`
  audits dated fabrication process profiles against board conditions (item 263).
- **Scoped GPU, Metal, Vulkan, and silicon CPU kernels:** `gpu_scoped_metal.cpp` and
  `gpu_scoped_metal_impl.mm` evaluate and verify scoped Metal MIS and BGA escape advice
  against CPU reference answers (item 202); `metal_scoped_kernels_cpu.cpp` and
  `metal_scoped_kernels.mm` provide opt-in conflict compaction, tile occupancy, and
  all-hit box traversal; `placer_vulkan.cpp` requires a uniquely addressable discrete
  Vulkan compute device for grid placement (item 217); `metal4_timeline_bvh_refit_cpu.cpp`
  and `metal4_timeline_bvh_refit.mm` implement Metal 4 timeline BVH refit with CPU
  fallback (item 830); `apple_silicon_cpu_squeeze.cpp` tunes Apple Silicon QoS,
  performance-core counts, and NEON clearance masks (item 831); `zen5_avx512_accel.cpp`
  and `wave_longtail_accel.cpp` add runtime-dispatched AVX-512 clearance and wave
  long-tail acceleration (items 833–836).
- **Local AI runtime, multimodal UX, and verification (Phases CO, CP, CR, DA, DD):**
  `ai_npu_ort_qual.cpp` gates offline ONNX NPU execution on strict placement and quantized
  parity (item 641); `ai_visual_lasso.cpp` captures HiDPI lasso tiles and verifies local
  VLM findings against spatial evidence (item 814); `ai_ghost_diff_preview.cpp` renders
  verified ghost diff previews (items 746, 815); `ai_datasheet_rag_bboxes.cpp` indexes
  datasheet bounding boxes for click-to-page RAG (item 817); `ai_gpu_arbiter.cpp`
  arbitrates shared GPU slot-0 and speculative drafting (item 819); `ai_hw_fw_copilot.cpp`
  and `ai_bringup_test_gen.cpp` generate grounded hardware/firmware bring-up checks
  (items 822, 828); `ai_pareto_explorer.cpp` and `ai_cost_cliff_optimizer.cpp` explore
  Pareto design choices and fabrication cost cliffs (items 824, 827);
  `ai_bench_multimodal_diag.cpp` benchmarks multimodal diagnostics (item 825);
  `ai_vlm_datasheet_digitizer.cpp` and `ai_adaptive_tier_router.cpp` digitize datasheet
  tables and route prompts across model tiers (items 839, 843);
  `gui_ai_quiet_canvas.cpp`, `gui_ai_ghost_carousel.cpp`, and
  `gui_ai_abstention_quickfill.cpp` implement quiet-canvas HUD states, ghost carousels,
  and abstention/quick-fill controls (items 922–924); `ai_fastpath_prefix_delta.cpp`,
  `ai_progressive_verify.cpp`, and `gui_ai_trust_persistence.cpp` provide fast-path
  board queries, progressive verification, and offline session trust persistence
  (items 952, 953, 958).
- **Hardware and firmware verification (Item 822).** Use `analyse_project` in
  `src/ai_hw_fw_project.cpp` with the types in `include/kr/ai_hw_fw_copilot.hpp`.
  Supply a local project directory, the KiCad root sheet, all child sheets, the
  Specctra DSN export and the active firmware files. The reader accepts regular
  local text files of up to 32 MiB each. It uses the in-memory sheet reader and
  the DSN reader. It does not follow includes or start a compiler or network client.
  Use a stable local snapshot. Each selected contact must have one fitted symbol
  pin and one PCB pad with the same net. Supply the exact MCU part, port names,
  signal roles, drivers, approved probe faces and rail limits. The reader gets
  pull values from fitted two-pin R parts and pad positions from the DSN in um.
  Confirm probe access and mask openings separately.
  - `src/ai_hw_fw_copilot.cpp` checks one target MCU per call. The local
    `Database` must identify the exact part, port, signal, AF, exclusive DMA
    channels, pin ratings and Zephyr peripheral labels. Use ports PA0 to PZ15
    and AF0 to AF15. A missing part or function gives `unassessed`. The checker
    does not infer a function from a net name or a related chip.
  - Supply one active assignment per signal. Use one record per line in
    `.dts`, `.dtsi` or `.overlay` (GPIO properties or a pinctrl-0 list),
    `.ioc` (port.Signal), `board.h` (SIGNAL_PIN), `pinmux.c` (PINMUX)
    or `sdkconfig` (CONFIG_SIGNAL_PIN). Extract active records from files
    with other directives. Keep blank lines for source locations. Unknown
    statements block verification. To update a pinctrl group in place, supply
    the exact indexed `signal_port` label in `Function::zephyr_label`.
    Review `Report::updates` as unified diffs
    against these exact files. `Report::patches` contains separate STM32
    overlay and header previews. No preview writes to the project.
  - Use the approved rail order. Set `requires_rail` for a supply dependency.
    Specify supply-relative clamps and isolation at power-off. Supply rated
    Item 792 networks in `off_states` with pin names in REF.PIN form for the
    DC calculation. Without those networks, only the static drive, clamp and
    sequence checks apply. These checks do not simulate transients.
  - The **First Power-On Anti-Smoke Bring-Up Checklist** uses `Report::steps`
    and the limits in `Report::checklist`. Each step has a rail index, a probe
    position in mm, a layer and an Item 812 citation such as `[TP1.pin1]`.
    Use the pad index only with the same DSN snapshot. Check all resistances
    with power off. Set each input current limit and voltage trip before the
    ramp. Check each rail before the next stage. Stop on any failure. The
    checker does not control instruments or certify safe operation.
- The read-only cut audit in `src/cut_capacity.cpp` (item 847) checks pad and via
  channels before SQP and on request from the CLI. It orders crossings by exact
  fractions and tests the via cell when a channel is too narrow. It uses disks
  inside solid non-round pads. A disk can leave more space than the pad.
  Net numbers start at 1 in board order. Layer bit 0 is the first copper layer.
  The board scan reports the smallest sampled slack in tracks. The samples
  never restrict the search. A null interval list means that the scan has no
  free interval or used a bounding box.
- **Routing, legalization, DRC, and CAD parity (Phases CS–CX):** `zone_refiller.cpp`
  (item 848), `drc_defect_check.cpp` (item 849), `copper_legalize.cpp` and `cut_capacity.cpp` (items 846–847),
  `diff_pair_stagger_crossover.cpp`, `open_repair_diagnosis.cpp`, and
  `search_efficiency_guards.cpp` (items 851–853), `live_stall_replay.cpp`,
  `cli_tui.cpp`, and `srj_io.cpp` (items 858–859), `gui_constraint_matrix.cpp`,
  `z_axis_clearance.cpp`, and `multichannel_rooms.cpp` (items 863–865),
  `cad_extension_platform.cpp` and `spice_execution_sandbox.cpp` (items 881, 906),
  `hdi_via_structures.cpp`, `spice_wca_optimizer.cpp`, and `padstack_library_editor.cpp`
  (items 882, 884, 886), `concurrent_project_reconciler.cpp` and
  `concurrent_lan_session.cpp` (items 887, 894), `ipc4761_dfsc_altfit.cpp`,
  `electrical_drc_pack.cpp`, and `ip_export_redactor.cpp` (items 891–893),
  `adaptive_block_reuse.cpp`, `cam_compare_aoi_audit.cpp`, and `gui_hazard_explorer.cpp`
  (items 895–897), `daily_edit_ergonomics.cpp`, `layer_direction_profile.cpp`,
  `undo_toast_lib_repair.cpp`, and `keymap_presets.cpp` (items 908–910, 915).
- **Keyboard shortcuts (item 915).** `keymap_presets.hpp` and `keymap_presets.cpp` build
  one prefix tree for the selected preset. Each command has one sequence of up to
  32 strokes. An empty array disables the command. The importer checks the complete
  replacement before it installs the tree. It rejects duplicate sequences and
  sequences that hide a longer sequence. The error identifies both commands and keys.
  `gui_keymap.cpp` reads ImGui key events in order. It draws hints on the foreground
  layer. It checks for active controls and popups before and after widget submission.
  Focus loss, text input, a popup, Escape or a timeout cancels the prefix.
  The GUI uses milliseconds. The router does not read this clock.
  The desktop maps routing, via, clearance, reroute, audit and fabrication commands
  to their option panels. Part and move open Fast Placement. Connections opens X-Ray.
  Grid controls the Quick Start 2D grid. Clear removes viewer error messages.
  Copy uses the selected search result. The board viewer cannot delete copper.
  These shortcuts do not place individual tracks or vias, run DRC or export Gerbers.
  Save and history use the local board. A pending preview blocks them.
- **Full-wave 3D EM, materials, and continuum multiphysics (Phases CZ, DB, DC):**
  `fdtd_materials.cpp` and `fdtd_materials_metal.mm` implement dispersive, magnetic, and
  SIBC FDTD material models on CPU/NEON/Metal (item 919); `em3d_cma.cpp`,
  `em3d_floquet_array.cpp`, `em3d_electrothermal.cpp`, and `em3d_optimetrics.cpp` add
  characteristic mode analysis, Floquet periodic arrays, coupled electro-thermal fields,
  and optimetrics sweeps (items 930–935); `multiphysics_materials.cpp`,
  `physics_eval_harness.cpp`, `tsv_rc_extract.cpp`, `package_micromech_fem.cpp`,
  `moisture_hygro_fem.cpp`, and `enclosure_gasket_mount_fem.cpp` provide viscoelastic
  materials, blind evaluation harnesses, TSV RC extraction, package micromechanics,
  moisture diffusion, and enclosure gasket/mount FEM screens (items 940–943, 947–948).
- **GPU vendor backends, HIP/CUDA/Vulkan compute kernels, and hardware calibration
  (Items 202, 211–217, 300, 405, 546, Phase CQ):** `gpu_vendor_scoped_kernels.cpp`,
  `gpu_vendor_scoped_kernels.cu`, `gpu_vendor_scoped_kernels_subgroup.comp`,
  `gpu_scoped_cuda_host.cpp`, `gpu_scoped_cuda_kernels.cu`, and
  `gpu_scoped_intel_vulkan.cpp` implement scoped vendor kernels across CUDA and Vulkan;
  `exact_raster_amd.cpp`, `hip_exact_raster.cpp`, `hip_exact_raster.hip`,
  `hip_explain_unrouted.cpp`, `hip_explain_unrouted.hip`, `unrouted_explain_gpu.cpp`,
  `hip_wave_tables.cpp`, `hip_wave_tables.hip`, `gpu_wave_tables_hip.cpp`,
  `gpu_wave_tables_hip_kernels.hip`, `bvh_batch_filter.cpp`,
  `amd_bvh_rayquery_vulkan.cpp`, `amd_bvh_hip.hip`, `hip_library.hpp`, `gpu_bvh_solver_amd.cpp`,
  `placer_hip.cpp`, `placer_hip_kernels.hip`, `item300_stickhub_placer_fix.cpp`,
  `amd_rdna_squeeze_vulkan.cpp`, `amd_rdna_squeeze.hip`,
  `gpu_intel_cuda_212_213_216.cpp`, `fdtd_spice_intel_cuda_qual.cpp`,
  `intel_gpu_npu_squeeze.cpp`, `nvidia_cuda_squeeze.cpp`,
  `nvidia_cuda_squeeze_kernels.cu`, and `hw_auto_calibrator.cpp` provide exact raster,
  unrouted explain, wave tables, BVH ray-query, GPU placement, RDNA/Intel/NVIDIA squeeze
  kernels, and hardware auto-calibration.
- **Electrical, RF, EMC, power-protection, and thermal signoff audits (Phases CF, CN):**
  `hyp_export.cpp`, `dense_shove_replay.cpp`, and `regional_stack_si.cpp` cover HyperLynx
  export, dense shove replay, and regional rigid-flex SI screens;
  `power_domain_backpower.cpp`, `mains_mov_fault_coord.cpp`, `connector_esd_corridor.cpp`,
  `shunt_spreading_sense.cpp`, `bootstrap_zvs_audit.cpp`, `inductor_stray_nearfield.cpp`,
  `capacitor_eol_aging.cpp`, `feedthrough_esl_audit.cpp`, `hs_channel_reach_cphy.cpp`,
  `cascaded_tdr_correlator.cpp`, `rf_feed_poc_audit.cpp`, `thermal_solder_specialty.cpp`,
  `ssc_cdr_replay.cpp`, `surface_flux_leakage_2d.cpp`, and `bus_opto_capture_audit.cpp`
  implement multi-domain back-powering, MOV/fuse coordination, ESD corridors, shunt
  spreading, bootstrap/ZVS, stray near-field, capacitor aging, feedthrough ESL, USB4/C-PHY
  reach, TDR correlation, RF/PoC feeds, specialty solderability, SSC/CDR, flux leakage,
  and open-drain/optocoupler/jumper audits.
- **Inductor and probe checks (item 798).** `include/kr/inductor_stray_field_audit.hpp` and
  `src/inductor_stray_field_audit.cpp` use the construction data in `inductor_stray_nearfield.cpp`.
  The pickup check accepts a signed entry from the PyPEEC cutout matrix.
  The bead check pairs impedance samples by frequency before it calculates the capacitor gain.
  The spiral check uses a ground or supply plane and its windows.
  A partial overlap gives no estimate. The scan reader uses the stationary Bz grid from
  `em3d_field_slices.cpp`. It averages the grid magnitudes inside the circular probe aperture.
  The result compares magnitudes only. The grid has no phase data.
- **Fault event trace (item 1004).** `include/kr/fault_event_trace_audit.hpp` and
  `src/fault_event_trace_audit.cpp` report three independent results. Supply a feature and an
  operating state for each record. Use closed time bounds in picoseconds. Keep timestamps and
  individual bounds within plus or minus 10^18 ps of a local origin. Use a separate origin for
  each exchange or capture if necessary. An empty interval means that a bound is missing.
  - **Site coverage.** Supply one test window per site and pulse class. Match the feature, state,
    slew rate, rise time, repetition rate, polarity, temperature and humidity exactly. A positive
    observation needs both inception and extinction voltages. Only one window can overlap its
    time bounds. That window must contain both bounds. The report counts each resolved test
    row once. Candidate indices start at zero. An unmeasured site or a different pulse class
    stays unassessed. This audit cannot certify insulation safety.
  - **One-way delay.** Supply a separate exchange for each Ethernet link and reset state.
    Each path needs copper, PHY egress and PHY ingress bounds. Supply signed TSU errors for
    each timestamp and both local clock offsets from one reference. The offset difference
    must satisfy both directions for the full exchange. The audit intersects each physical
    delay range with the corrected timestamp range. A round trip can reject a result.
    It cannot supply either one-way delay.
  - **Contact replay.** Group contacts on the same signal and clock in one capture. The signal
    fails while any contact is open. A sample at the opening counts. A sample at restoration
    or at the diagnostic deadline is too late. Measure the deadline from the start of the
    interruption. The receiver tolerates a pulse up to the larger of the glitch and holdover
    limits. If the time bounds permit both a gap and a continuous interruption, the audit
    rejects the capture. A detection window must span a full sample period to cover all phases.
    The report bounds the span of phases that miss each pulse. Supply the sample origin and
    both receiver limits. The shortest silent upset includes only failures that the recorded phase
    missed for all allowed edge times. The report gives the lower and upper bounds of that
    minimum. A null result means that no capture confirmed a silent upset.
- **Photoelectric faults in WLCSP and bare die (item 1034).**
  `include/kr/photoelectric_wlcsp_audit.hpp` and `src/photoelectric_wlcsp_audit.cpp`
  provide `kr::photoelectric::audit()`. Supply one pulse, one die region and one calibrated
  observable per call. Match the source, bands, pulse timing, package and silicon revisions,
  die region and operating state exactly. Use printable ASCII identifiers without spaces.
  Supply measured bounds for each integer wavelength in each band. A visible measurement
  cannot establish opacity at 700 to 1100 nm.
  - Supply a complete set of additive ray bundles. Use separate bundles for separate
    contributions to the same pulse. Include source position and angle tolerances.
    Use the same coordinate frame for the calibration and all unfolded paths. Specify
    the measured slope limits in nm per micrometre of travel along each axis. The
    calibration must cover the full angle range of every bundle. Bound the reflected
    fraction into the outgoing bundle at each specular or diffuse stop.
    Leave the path set unbounded if any stray path lacks evidence.
  - Give each plane in front-to-back order. For a board, include both masks and each
    copper layer with FR-4 between layers. Reverse travel starts at the back plane.
    Use closed rectangular openings in nm and an independent alignment tolerance for
    each plane. A solid plane has no openings. The upper bound requires one ray that
    crosses every plane. The lower bound requires the full bundle to fit inside one
    opening per plane at every offset. The tracer accepts up to 128 planes, 100000
    opening checks per path, 1 m depth and coordinates within 1 m of the origin.
    Missing evidence, arithmetic overflow or a limit violation gives `Incomplete`.
  - The audit rounds each interval outwards. It adds the spectral contributions and
    integrates over the pulse. It compares photocharge in aC with the calibrated trip
    point. `Possible` means only the upper bound reaches the trip point. `Predicted`
    means both bounds reach it. Neither result establishes a measured fault.
  - Supply matched blinded readings over equal observation times to test attribution.
    Record current, resets, packets, clock glitches and temperature with the light on,
    off and behind an opaque baffle. Specify the measurement noise and the temperature
    limit from the thermal control. A failed control or intervention gives `GeometryOnly`.
    The JSON retains the optical exposure and trial readings and omits electrical claims.
    `tests/test_photoelectric_wlcsp_audit.cpp` uses synthetic measurements.
- **Local AI assistants, streaming lifecycle, and review UX (Phases CO, CP, CR, DA, DD):**
  `ai_autopilot_setup.cpp`, `ai_tool_orchestrator.cpp`, `ai_dru_rule_author.cpp`,
  `ai_subcircuit_synth.cpp`, `ai_voice_lab_companion.cpp`, `ai_pack_lifecycle_guard.cpp`,
  `ai_stream_speculative.cpp`, `ai_trusted_framing_compact.cpp`,
  `ai_bench_bringup_copilot.cpp`, `ai_pdf_citation_thumbs.cpp`, `ai_house_rules_brief.cpp`,
  `gui_ai_design_review_board.cpp`, and `gui_ai_spatial_overlay.cpp` provide local AI
  autopilot, tool orchestration, DRU rule authoring, subcircuit synthesis, voice companion,
  speculative stream framing, pack lifecycle guards, bench bring-up diagnosis, PDF citation
  thumbnails, house-rules briefs, guided design review, and spatial overlays.
- **Offline ActiveBOM and collaborative review (item 869).** Press F8 in the native GUI.
  Enter a peer ID and the same base board ID on each computer. The window in
  `gui_activebom_collab_panel.cpp` reads a snapshot only when you select **Refresh local
  snapshot**. Enter its publication time in UTC. Use a later time for each changed snapshot.
  `gui_activebom_collab.cpp` checks the bound parts with the parts database engine.
  A change to the pinout, symbol, footprint, package or ratings puts the affected references
  on hold. The previous snapshot stays in use. To clear the hold, load a compatible snapshot.
  The order uses total demand for each part. Prices are in millionths of the selected currency
  at 1, 10, 100 and 1000 units. The panel checks the exact pinout SHA-256 again before a swap.
  To see both views, enter the local schematic path, symbol UUID and footprint UUID.
  **Cross-probe** opens the schematic and its companion PCB in the split viewer.
  It does not change the design files.

  `workbench_activebom_dblib_collab.cpp` reads CSV without an external library. CMake enables
  SQLite and local Git when it finds SQLite and libgit2 respectively. Use a dedicated local
  bare repository with a `.git` suffix. The `components` branch stores parts and template
  revisions. A new template revision is necessary to change a symbol or footprint digest.
  The `reviews` branch stores the operation log, layout digest, comments, decisions and leases.
  A blank commit field selects the branch tip. The panel does not fetch, push or poll.
  The log orders operations by Lamport tick, peer and sequence. The review keeps each
  conflicting pair of operation hashes until an explicit decision. A later edit can replace
  the visible geometry without closing the review. **Keep both** retains both proposals
  in the log and uses the legal replay result for the layout.
- **Routing, CAD studio, rendering, multiphysics, and EM3D (Phases CS–CX, DB–DC):**
  `land_pattern_audit.cpp`, `component_rules.cpp`, `layer_stack_advisor.cpp`,
  `session_replay_gpu_backoff.cpp`, `trace_style_neck_report.cpp`,
  `workbench_activebom_dblib_collab.cpp`, `workbench_output_job_studio.cpp`,
  `interactive_loop_router.cpp`, `canvas_3d_collision.cpp`, `studio_pcb_surface_baker.cpp`,
  `studio_rt_pathtracer.cpp`, `studio_rt_vulkan.comp`, `aidt_bus_tuner.cpp`,
  `cset_xnet_templates.cpp`, `dynamic_phase_hud.cpp`, `dynamic_copper_healer.cpp`,
  `live_dfx_engine.cpp`, `dfa_4way_matrix.cpp`, `si_canvas_heatmaps.cpp`,
  `cad_console_strokes.cpp`, `context_properties_dock.cpp`, `scribble_trunk_router.cpp`,
  `topological_sketch_router.cpp`, `multidomain_pdn_gen7.cpp`,
  `widebus_swizzle_opt.cpp`, `multiboard_system_matcher.cpp`,
  `thermal_bci_rom_fmu_idf.cpp`, `supply_chain_risk_msri.cpp`,
  `mbe_reqif_library_gov.cpp`, `project_git_sidebar.cpp`, `kicad11_schema_preserve.cpp`,
  `power_layer_route_guard.cpp`, `em3d_eigenmode.cpp`, `em3d_layered_mesher.cpp`,
  `em3d_waveport.cpp`, `em3d_flex_curved.cpp`, `em3d_bent_flex.cpp`, `field_dataset_pipeline.cpp`,
  `multiphysics_spec_oplog.cpp`, and `gui_physics_play.cpp` implement land-pattern and
  component rules, layer advisor, trace styling, ActiveBOM/Job Studio, loop routing, 3D
  collision, studio baking and path tracing, AIDT bus tuning, copper healing, live DFX,
  console/strokes, sketch routing, PCIe7 PDN, bus swizzle, multi-board matching, BCI-ROM
  FMU export, MSRI risk, ReqIF governance, Git sidebar, KiCad 11 schema preservation,
  power-layer routing guards, EM3D eigenmode/meshing/waveports/flex, field datasets,
  multiphysics specs, and interactive physics playback.
- **Project Files and local Git (Item 914).** The left sidebar in All Options contains
  the Project Files panel. `src/gui_project_files_panel.hpp` and
  `src/gui_project_files_panel.cpp` show the file tree below Local Board.
  The panel selects the new folder when you open a board in another folder.
  `src/project_files.hpp` and `src/project_files.cpp` scan the folder every two seconds
  while the panel is open. The scan sorts relative paths and skips links and Windows
  junctions. A category filter shows paths relative to the project.
  Use **Refresh** after an external Git change.
  `include/kr/project_git_sidebar.hpp` and `src/project_git_sidebar.cpp` accept only
  local actions. Select a repository root with a local `.git` directory.
  **Diff** shows separate file statistics for the index and the work tree.
  **Compare to HEAD** uses the Time Machine object index for the selected file on disk.
  It reports other differences if the bytes differ without an object change.
  This summary does not replace the full Item 321 visual report.
  A branch change requires a clean board, no board preview and no unsaved schematic edits.
  The host reloads the editors after a successful switch.
  Git cannot use a transport or a lazy fetch. Linux restricts sockets with seccomp.
  Windows requires a fixed drive and the native Git for Windows executable from the build configuration.
  Windows blocks child processes. The controller ignores global and system Git settings.
  It refuses configuration includes, shared object stores and linked work trees.
  Set the author name and email in the local repository.
  Other platforms refuse Git actions if process isolation is unavailable.
  **Install merge driver** registers `hyperroute-kicad` for boards and schematics in
  `.gitattributes` and `.git/config`. Supply the local `hyperroute-merge` executable on
  `PATH` before a merge. Git gives it the base file, our file and their file.
  The installer supplies no merge engine. **Remove merge driver** removes the managed entries.
  `tests/test_project_files.cpp` checks these controls with temporary repositories.
- **Apple Metal backends, escape/placement closure, Studio PBR, Time Machine, and
  continuum physics (Items 94, 211, 213, 216, 829, 838–844, 855–856, 862, 872–873,
  907, 911–913, 918, 936–939, 944–946):** `metal_explain_unrouted.mm`,
  `metal_explain_unrouted_cpu.cpp`, `metal_wave_tables.mm`, `metal_wave_tables_cpu.cpp`,
  `gpu_wave_tables_metal.cpp`, `gpu_wave_tables_metal_impl.mm`, and
  `gpu_bvh_solver_metal.mm` implement Apple Metal shared-memory unrouted explain, wave
  tables, and BVH/mixed-precision solvers with CPU fallbacks; `escape_recovery_engine.cpp`,
  `negotiable_escape_corridors.cpp`, `placement_lower_bound.cpp`, `placement_closure.cpp`,
  and `teardrops_parity.cpp` cover escape recovery, placement bounds/closure, and
  teardrops parity; `ai_hrvault_memory.cpp`, `ai_command_bar_actions.cpp`,
  `ai_glassbox_feedback.cpp`, `ai_design_intent_contract.cpp`, and
  `ai_design_review_room.cpp` add encrypted local project memory, command-bar previews,
  glass-box feedback, intent contracts, and specialist review rooms;
  `studio_component_pbr.cpp`, `studio_post_stage.cpp`, `studio_rt_metal.mm`,
  `enclosure_process_dfm.cpp`, `build_replay_callouts.cpp`,
  `milestone_tutorial_engine.cpp`, `design_time_machine.cpp`, and
  `viewport_inspect_lock.cpp` implement Studio PBR/Metal RT, enclosure DFM, build replay,
  milestone tutorials, Visual Design Time Machine, and view-only inspection lock;
  `em3d_sbr.cpp`, `em3d_field_calc.cpp`, `em3d_blackbox_comp.cpp`,
  `thermal_transient_nl.cpp`, `magnetics_mqs_fem.cpp`, and `vibro_acoustic_piezo.cpp`
  implement SBR, fields calculator, `.hremcomp` passive components, nonlinear transient
  thermal FEM, MQS magnetics, and coupled vibro-acoustic piezo screens.

### SPICE tolerance limits and preferred values (item 884)

Use `include/kr/spice_wca_opt.hpp` for a model sweep or a verified fit.
`src/spice_wca_opt.cpp` checks the model library and the bench cards. It calls
the isolated ngspice adapter for each model. Use one device name in the bench
and define it in each candidate. Put `{model}` on a separate line. The runner
adds the analysis and end cards. Give the output node and a metric for the
ranking. Equal readings keep model ID order. The table gives each reading and
its difference from the baseline. The traces keep complex AC samples. The
runner interpolates transient samples on one time grid before it measures
overshoot and settling time. Use a unit AC source for gain and a grounded
voltage source for DC supply power. A missing crossing or an invalid model
stops the sweep.

`include/kr/spice_wca_optimizer.hpp` and `src/spice_wca_optimizer.cpp` use
the measurement interface of `MonteCarloYieldEngine`. Give `analyze` up to
16 nominal values and fractional tolerances. Each sign comes from a symmetric
difference. Normalization is undefined at a zero reading. The analyzer runs
all vertices and checks the sign on every edge. It also checks each slope
just inside both selected corners. If `monotonic` is false, do not use the
two readings as limits. A sampled check cannot rule out all interior extrema.
For RSS, each independent tolerance is one standard deviation. Each variance
is the square of the partial derivative times the square of the absolute
tolerance. The sigma factor scales the square root of their sum.

Give `optimize_spice` a fixed deck with a `{reference}` for each variable.
Supply one probe per target. The search minimizes the sum of squared errors
divided by their respective squared scales. A feasible tuple takes precedence.
The search tests all combinations of each nearest E12, E24 or E96 value and
its two neighbours within the limits. The limit is 59049 combinations.
It then tries adjacent values one coordinate at a time. This is a local search.
The runner checks the continuous and snapped tuples again with ngspice.
Inspect `violations` for each result. The snapped tuple passes only if both
solvers meet every inclusive bound.

## Live PCB and MCAD

Open **Enclosure CAD Studio**. Select **Live PCB and MCAD**. Press **2** for
the plan or **3** for the assembly. Both views use the same board focus in
nm and scale in pixels per mm. Drag a part in the board plane. Use the XYZ
control to change its height. The wheel changes the scale. The right mouse
button turns the camera. Close the live view to discard this local session.
A new board revision also clears the session.

The top of the PCB is at Z = 0. The Y axis points down. The first view uses
courtyard or pad envelopes. Missing dimensions default to 1 mm. Check these
estimates before use. Enter a local file path and an instance name. Use a
footprint reference to replace its envelope. A new instance starts at the
camera focus. The reader accepts flat millimetre STEP solids with straight
edges and GLB 2.0 files with a single indexed triangle mesh in metres.
Supply closed convex pieces. Use separate pieces for enclosure walls and
heat sink fins. The reader does not resolve external assets.

The BVH stays fixed during a drag. The query skips the old instance and
checks its new pose. Red faces show the contact witnesses. The signed gap
is in mm. A negative gap gives the minimum translation out of interference.
The volume in cubic mm applies to each piece pair. The checker clips each
face to the other solid and sums signed tetrahedra. Do not add volumes
for overlapping pieces.

Load a version 2 rigid-flex sidecar after you fit the models. Name each
convex rigid PCB section `region-N`, where N is the stackup zone index.
Use the reference for an envelope and the imported body name for each
model piece. Assign fixed enclosure pieces to `null`. The slider gives
each step an equal part of the travel in sequence order. The full sweep
also checks for contact between slider positions.

The IDX dock uses the local bridge profile. Use a rectangular board outline,
rectangular keepouts and quarter-turn component poses. Copy the baseline
or a proposal from the editor for local exchange. Paste a trusted IDX
document into the editor to preview it. Review each proposal before
commit. The dock has no lock verifier. It rejects locked edits. A host
that supplies a verifier must also obtain explicit acceptance. Commit
and rollback apply to the local MCAD session. They do not write a PCB file.

## Circuit JSON

Use one of these commands. The Python bridge accepts the same arguments.

```sh
hyperroute --circuit-json-in board.json --pcb-out board.kicad_pcb --report import.json
hyperroute --pcb-in board.kicad_pcb --circuit-json-out copy.json --report export.json
```

The native converter uses the strict JSON parser and the KiCad syntax tree.
The board commands in `tools/tscircuit_bridge.py` call `tools/tscircuit_circuit_json.py` directly.
Neither path starts Node or uses the network. The separate `route` command still needs Node.

Use one board per array. Coordinates use millimetres. The converter reverses the Y axis.
It rotates pad offsets about the footprint origin. It keeps pad angles absolute.
It joins source nets, traces, ports and physical copper by ID and type.
It generates new IDs on export. It writes each straight segment as a separate trace.
It writes one drill for a via that also occurs in a route.

Use a single polygon or rectangle for the outline. The native reader also joins straight edge lines.
Use 2 to 32 copper layers in pairs. Use round plated holes and through vias.
Use circular, rectangular or oval surface pads. Use one polygon per copper pour.
The converter skips zones with cutouts. It does not copy cached fills.
It supports centred board text on both silkscreen layers.
The native reader reports unsupported curves. The Python reader can approximate curved edges with chords.

Read the JSON report before you use the board. Without `--report`, the command prints it on standard output.
The `skipped` and `approximated` counts refer to entries in `losses`.
Each entry gives the type, ID, reason and action. An array index or byte offset identifies an unnamed item.
The `lossless` flag means that the converter found no losses in the supported board data.
It does not promise identical IDs, file layout or trace grouping.
A partial conversion can omit copper or the outline. Check all entries.
Refill the zones. Run KiCad DRC before fabrication.
