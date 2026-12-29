# Proposed Phase CF insertions

For the steward after items 723 to 738 and waves 26 and 27. Copy the rows inside each fence into the corresponding table in `docs/PLAN.md`. Copy the phase heading and sections before section 5. The [audit](NOTES.md) explains the gaps and scope boundaries. Run `python tools/plan_graph.py` once after combining the changes. No generated block belongs here.

## Item rows

```markdown
| 739 | Exchange native net chains with named signal paths | CI, PC | kicad_pcb, xsignal, native_plan, tests | 65, 136, 311, 408 | open |
| 740 | Keep package and series delay budgets through interactive retuning | CI, PC | length_match, xsignal, diff_channel_audit, protocol_compliance, pair_part_drag, tests | 69, 189, 408, 474, 600, 652 | open |
| 741 | Apply one stackup profile to routed width, pair gap and delay | CI, PC | stackup_dispersion, constraint_workbook, kicad_pcb, diff_pair_router, length_match, tests | 69, 71, 475, 650, 654, 660 | open |
| 742 | Preserve both backdrill cuts on one via through editing and verification | CI, PC | kicad_pcb, kicad_pcb_stream, via_spans, via_stubs, backdrill, tests | 66, 340, 574, 609, 658, 661 | open |
| 743 | Run routed signal integrity screens in live and batch design checks | CI, PC | board_audit, parallel_runs, verify, local_clearance, live_process_rules, dual_limit_drc, tests | 71, 338, 408, 542, 597, 655, 703 | open |
| 744 | Enforce regional layer stacks while routing across rigid and flex boundaries | CI, PC | rigid_flex_audit, stackup_dispersion, router_grid, router_search, rigid_flex_fold, tests | 514, 612, 650, 673 | open |
| 745 | Measure and gate shove and live rule latency on a dense ten-layer board | CI, PC | pns_shove, interactive_gloss, live_process_rules, local_clearance, gui_app, ab_bench, tests | 132, 597, 648, 655, 656 | open |
| 746 | Qualify assisted copper edits against real high-speed checks before approval | CI, PC | ai_copilot_controller, ai_remediation_loop, ai_autofix_studio_bridge, verification_scorecard, ai_provenance_ledger, tests | 408, 542, 652, 699, 724, 734, 736, 738 | open |
| 747 | Export a checked routed-board .hyp file for independent signal analysis | CI, PC | board_input, cross_format, pex_extract, cli, tests | 65, 403, 558 | open |
```

## Wave row

```markdown
| 28 | High-speed path exchange, electrical checks and dense-board editing | 739, 740, 741, 742, 743, 744, 745, 746, 747 | Phase CF (items 739 to 747). Preserve the production format gate and distinguish screening from sign-off. |
```

## Lane rows

```markdown
| Net chain exchange | `src/kicad_pcb.cpp`, `src/xsignal.cpp`, `src/native_plan.cpp`, `include/kr/xsignal.hpp` | **739** | Preserve passive hops and flag losses across file versions. |
| Path delay after edits | `src/length_match.cpp`, `src/xsignal.cpp`, `src/diff_channel_audit.cpp`, `src/protocol_compliance.cpp`, `src/pair_part_drag.cpp` | **740** | Reconcile pin data and recheck complete paths after editing. |
| Routing profile application | `src/stackup_dispersion.cpp`, `src/constraint_workbook.cpp`, `src/kicad_pcb.cpp`, `src/diff_pair_router.cpp`, `src/length_match.cpp` | **741** | Carry the chosen solution through rule resolution, routing and tuning. |
| Two-face barrel geometry | `include/kr/kicad_pcb.hpp`, `src/kicad_pcb.cpp`, `src/kicad_pcb_stream.cpp`, `src/via_spans.cpp`, `src/via_stubs.cpp`, `src/backdrill.cpp` | **742** | Keep both residual stubs and the surviving conductive interval. |
| Electrical design checks | `src/board_audit.cpp`, `src/parallel_runs.cpp`, `src/verify.cpp`, `src/local_clearance.cpp`, `src/live_process_rules.cpp`, `src/dual_limit_drc.cpp` | **743** | Give draft and saved copper the same electrical findings. |
| Regional routing stacks | `src/rigid_flex_audit.cpp`, `src/stackup_dispersion.cpp`, `src/router_grid.cpp`, `src/router_search.cpp`, `src/rigid_flex_fold.cpp` | **744** | Bind each zone to its physical foils and dielectric plies. |
| Dense interactive replay | `src/pns_shove.cpp`, `src/interactive_gloss.cpp`, `src/live_process_rules.cpp`, `src/local_clearance.cpp`, `src/gui_app.cpp`, `tools/ab_bench.py` | **745** | Time the entire gesture and verify the resulting revision. |
| Assisted edit qualification | `src/ai_copilot_controller.cpp`, `src/ai_remediation_loop.cpp`, `src/ai_autofix_studio_bridge.cpp`, `src/verification_scorecard.cpp`, `src/ai_provenance_ledger.cpp` | **746** | Prove the acceptance path with real dense-board faults. |
| Routed board exchange | `src/board_input.cpp`, `src/cross_format.cpp`, `src/pex_extract.cpp`, `src/cli.cpp` | **747** | Hand off a whole routed board with an explicit loss report. |
```

## Phase CF (Wave 28): High-speed path exchange, electrical checks and dense-board editing (items 739 to 747)

### 739. Exchange native net chains with named signal paths

**Status:** open

**Priority / Source.** `P1` (High-speed board review, 2026-12-29).

**Depends on.** 65, 136, 311, 408.

**Why.** Two tuned nets can survive interchange while the definition of the end-to-end signal disappears.

**Scope.** Use a version-gated adapter and independently saved version 11 fixtures to locate the authoritative chain records in the project, schematic or board. Map ordered endpoints, passive pins, nets, names and representable group and polarity metadata to existing named paths. Preserve unsupported constraints separately with explicit losses on export or downgrade. Keep decision 42 and the production reader gate unchanged.

**Tests.** Round-trip a capacitor pair, a series termination and two hops through the reference editor on copies. Compare pin order, connectivity and measured delay. Exercise reversed polarity, a branch, missing references, duplicate IDs and downgrade.

**Done when.** Independent reload recovers every representable chain and reports every unsupported field. A second export is stable and the reference version still rejects unsupported input.

**Kill criterion.** Stop if the adapter guesses an ambiguous path, silently loses a constraint, or requires relaxing the production version check.

### 740. Keep package and series delay budgets through interactive retuning

**Status:** open

**Priority / Source.** `P1` (High-speed board review, 2026-12-29).

**Depends on.** 69, 189, 408, 474, 600, 652.

**Why.** A pattern can still meet its stored length after a package change has broken the timing margin.

**Scope.** Resolve explicit endpoint overrides, per-pad time, length with a documented conversion and unknown values once. Preserve zero and distinguish estimated from declared time. Count each declared passive delay once. Bind editable patterns and pair previews to their path and timing target, remeasure the full path on edit and reopen, and require declared values where a protocol demands them. Show the contribution and source at each endpoint.

**Tests.** Compare a length-only pad, time-only pad, both fields, explicit zero, conflicting overrides, missing passive data and unequal pairs across measurement, preview, edit, undo and reload. Change only the package data on a saved path.

**Done when.** The same path and policy yield the same delay breakdown and pass status everywhere. A changed endpoint invalidates the preview and incomplete evidence never qualifies a protocol.

**Kill criterion.** Stop if estimated time becomes a declared value, a contribution is counted twice, or a length-only check can clear a failed time target.

### 741. Apply one stackup profile to routed width, pair gap and delay

**Status:** open

**Priority / Source.** `P1` (High-speed board review, 2026-12-29).

**Depends on.** 69, 71, 475, 650, 654, 660.

**Why.** The designer can solve a cross-section and still route with a different gap or tune against an unrelated velocity.

**Scope.** Bind a versioned profile to a class and layer with stack, reference, frequency, geometry, target and process grid. Invoke the existing solver with an explicit fixed dimension or deterministic permitted search. Re-evaluate rounded width and gap, resolve rule floors, preview affected nets and pass the accepted geometry and ps/mm to routing and tuning. Show optional weave bounds separately from nominal delay. Invalidate on material, rule or layer edits.

**Tests.** Route outer and inner single traces and pairs. Compare the effective rules, emitted geometry and time against independent recomputation after rounding, override, stack edit, reload and undo. Include an impossible target and a missing reference.

**Done when.** One profile selection drives all three quantities on reloaded copper within declared tolerances. Conflicts are visible before commit and unprofiled routes remain identical.

**Kill criterion.** Stop if an override silently loosens a floor, stale delay survives a geometry change, or an infeasible target appears satisfied.

### 742. Preserve both backdrill cuts on one via through editing and verification

**Status:** open

**Priority / Source.** `P1` (High-speed board review, 2026-12-29).

**Depends on.** 66, 340, 574, 609, 658, 661.

**Why.** Two drill files can be correct while the saved via describes only one end of the barrel.

**Scope.** Represent independent face, stop, tool and tolerance for each end. Establish the native encoding from reference saves, including any secondary operation. Preserve or explicitly refuse unrepresentable cases. Derive a single surviving span for connectivity, clearance, stub bounds, manufacturing readback and transition analysis. Retain the existing rejection of unsupported field geometry until the cut is modelled.

**Tests.** Read, edit, write and independently reload uncut, top, bottom and asymmetric two-face vias. Check both drill files, stub lengths, residual resonance and contact layers against a hand-computed stack. Reject overlapping cuts, unsafe tolerances and severed plane contacts.

**Done when.** Both cuts survive a native round trip on supported files. The verified span, both residual bounds and actual drill hits agree with the same geometry.

**Kill criterion.** Stop if a face is lost or reversed, a cut crosses protected copper, or a simulation of an intact barrel is credited to a drilled one.

### 743. Run routed signal integrity screens in live and batch design checks

**Status:** open

**Priority / Source.** `P1` (High-speed board review, 2026-12-29).

**Depends on.** 71, 338, 408, 542, 597, 655, 703.

**Why.** A clearance-clean trace can still contain a severe impedance step or couple into a nearby receiver.

**Scope.** Register impedance, reflection and aggressor coupling screens in the normal board check for constrained paths. Keep exact geometry checks independent. Use declared references, terminations and edge rates, show the impedance step and reflection coefficient or qualified network evidence, and label coupling bounds. Invalidate old and new neighbours, return paths and changed stack references. Publish revision-bound markers and explicit unassessed reasons. Keep expensive field solves outside the pointer loop.

**Tests.** Seed a neck-down, mismatched termination and parallel aggressor separately on clearance-clean boards. Compare each live result with a complete batch check after move, delete, undo, layer change and refill. Check signs against a known impedance step and compare a coupled coupon with network data.

**Done when.** Ordinary checks expose all three risks with matching stable IDs, locations, limits and evidence on draft and saved copper. Missing data cannot yield a clean electrical verdict.

**Kill criterion.** Stop if electrical screening changes geometric legality, skips an affected victim, accepts stale results or presents an estimate as sign-off.

### 744. Enforce regional layer stacks while routing across rigid and flex boundaries

**Status:** open

**Priority / Source.** `P1` (High-speed board review, 2026-12-29).

**Depends on.** 514, 612, 650, 673.

**Why.** A legal layer name can refer to copper that ends at the rigid island. A continuous foil can change impedance on the flex tail.

**Scope.** Bind each spatial zone to an existing material stack by stable ID. Resolve shared foil continuity, legal via spans and references. Restrict path search and edits to available layers and legal transition sites. Split crossing tracks and arcs for local impedance and flight time, then independently check the final copper. Keep an explicit sidecar and loss report where native regions cannot be represented.

**Tests.** Use two four-layer islands joined by a two-layer flex tail. Cross a boundary on a shared foil, attempt a disappearing layer and a straddling via, vary dielectric only, then test a boundary tangent, overlap, missing zone, undo and reload.

**Done when.** Search avoids absent copper. The independent check catches injected violations and reports piecewise impedance and delay matching separate cross-section calculations. Uniform boards retain their sessions.

**Kill criterion.** Stop if a missing foil conducts, ambiguous ownership defaults to the rigid stack, or export silently flattens a region.

### 745. Measure and gate shove and live rule latency on a dense ten-layer board

**Status:** open

**Priority / Source.** `P1` (High-speed board review, 2026-12-29).

**Depends on.** 132, 597, 648, 655, 656.

**Why.** Individual engine tests do not establish how long a designer waits for the correct marker or frame.

**Scope.** Use a redistributable routed ten-layer board with at least 1,125 placed components and contested escape channels. Record deterministic pointer events through the editor, shove, local copper and process checks and presentation. Measure input-to-frame and input-to-current-markers separately, including queueing, stale frames, work counts and complete-check fallbacks. Establish a repeatable reference and gate regressions. Optimize the measured bottleneck only after collecting the baseline.

**Tests.** Replay single and paired shove, a via cascade, a blocked drag, retrace, cancel and undo. Compare every settled revision with full checks and byte-identical replay. Use the exclusive PC protocol, warm-up, at least three interleaved rounds, raw samples, p50/p95/p99 and maximum plus required spread and ranges. Keep CI functional. Run the full board suites for any router speed claim.

**Done when.** Publish the fixture and event hashes, build and environment, distributions and a repeatability-derived regression threshold fixed before evaluating a change. Demonstrate detection of a seeded slowdown and zero marker differences.

**Kill criterion.** Discard timing from a shared machine or overlapping comparisons as evidence of improvement. Stop if a timer changes a routing decision or a skipped check improves the reported latency.

### 746. Qualify assisted copper edits against real high-speed checks before approval

**Status:** open

**Priority / Source.** `P1` (High-speed board review, 2026-12-29).

**Depends on.** 408, 542, 652, 699, 724, 734, 736, 738.

**Why.** An optional verifier callback or a passing clearance report alone cannot prove that a proposed edit preserves high-speed margins.

**Scope.** Exercise the production proposal-to-approval path on a routed ten-layer board with at least 1,125 parts. Derive required checks from trusted project constraints and affected paths, including coupled neighbours. Require fresh before/after clearance, connectivity, impedance, reflection, coupling and skew evidence tied to exact board, rules and model inputs. Permit review of incomplete proposals while blocking acceptance. Reuse existing approval, rollback and evidence records.

**Tests.** Use actual board checks on a harmless edit and independent clearance-clean faults for a discontinuity, aggressor move and package-adjusted skew. Add a short, disconnected path, stale digest, missing SI callback, omitted discipline and a change after approval. Reopen accepted copper and replay the evidence offline.

**Done when.** All seeded defects and incomplete checks block application before mutation. The legal edit needs explicit approval, passes independent readback and restores byte-for-byte on undo. Publish the evidence per path and revision.

**Kill criterion.** Stop if a model can narrow the required checks, a callback stub supplies the acceptance evidence, or an unverified revision is applied.

### 747. Export a checked routed-board .hyp file for independent signal analysis

**Status:** open

**Priority / Source.** `P2` (High-speed board review, 2026-12-29).

**Depends on.** 65, 403, 558.

**Why.** An external analyst may need the routed board and stack in a specific exchange format to reproduce a suspect result.

**Scope.** Document a clean-room, versioned subset from public format evidence. Export units, outline, ordered materials and copper, components, pads, nets, traces, arcs, planes and via spans. Report every approximation or omission with object IDs. Refuse an electrically ambiguous export. Reuse native geometry and the existing exchange checks.

**Tests.** Independently parse a known coupon and a multilayer board with non-ASCII names, voids, partial vias and series parts. Compare stack order, connectivity, lengths and dimensions. Corrupt units, a plane cutout and a via stop. Exercise unsupported machining.

**Done when.** A separate reader recovers the declared subset within stated quantization and exactly preserves connectivity. The export is deterministic and every unsupported feature has a reviewable disposition.

**Kill criterion.** Stop if there is no independently testable public subset, a proprietary dependency is required, or an electrical loss goes unreported.
