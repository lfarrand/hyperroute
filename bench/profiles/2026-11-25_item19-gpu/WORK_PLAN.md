# Item 19 work plan · 28 November 2026

The target on StudyPC is the identical complete video route in 41.997 s, with negotiation and second chance each taking at most half their reference time. This plan starts at `334d405`. It uses the 24 first-seed windows, the scalar edge oracle, and the 29-board release comparison already in progress. Numbers below identify experiments within project item 19. [Handover](HANDOVER.md) · [Whole-route budget](native-engines/phase-disk/studypc-whole-window-budget.md) · [First-seed captures](native-engines/phase-disk/m5-seed-edge-demand.zip)

Items sharing only a completed input can run concurrently. Each host runs one routing sequence at a time. StudyPC first belongs to the existing 348-trial release harness and its collector. The Mac can run a single new correctness route while other workers analyse archived bytes. Each analytical lane owns its named evidence and tests. The parent integrates their findings on draft PR #118. Later release measurements depend on the prototype reproducing scalar copper, the complete logical report and ordered work. An experiment can close with a documented shortfall or counterexample.

## Execution record

Items 1–12 started on 28 November. The parent owns the StudyPC timing sequence. Eleven GPT-6.2 Astra agents at high reasoning effort own items 2–12 and their first dependent tasks. Ten work on archived evidence and one owns the Mac routing sequence. The first 120 StudyPC journal rows reproduced the expected order, sessions, routing counts and device selections across all 29 boards.

Experiments 1 and 13 finished on 28 November. The release harness stopped during Windows process inventory after 132 trials. Recovery preserved the exact prefix, SHA-256 `dba4ba6059eac9a5bcb7195bde8325bd1892638bd8fea35090f3561f2febffab`, and completed all 348 rotated trials. The final journal SHA-256 is `93b63c1202c0d8fbed88097be2926034283790f9650e39357d887535ed65aab3`. Every timed session and logical report matched, and all 29 independent imports passed. The backward mask missed all three video targets in all six comparisons. HIP whole-video times were 136.528, 190.309 and 251.972 s. Rounds two and three had observed host overlap. [Release correctness](native-engines/phase-disk/studypc-via-lanes-checks.md) · [All measured trials and target gaps](native-engines/phase-disk/studypc-via-lanes-all-board-timings.md)

| Items | Result |
|---|---|
| 2, 15 | Both return formats reproduced 8,662 proposed pops and 24,549 offers. Sparse records occupied 408,856 bytes against 503,052 for length-coded records, including discarded rows. [Return codecs](native-engines/phase-disk/seed_return_codec.md) |
| 3, 16 | A 37-entry directed cache served one of 5,485 sampled requests. At 36 entries every request missed. [Directed requests](native-engines/phase-disk/seed_geometry_cache.md) |
| 4, 17 | Keeping 76 seed keys certified all 8,404 accepted pops. At 75 keys, window 13,982 reached the external floor on pop 82. [Queue replay](native-engines/phase-disk/seed_queue_codec.md) |
| 5, 18 | For the same 81 tiles, the alternative covered 294 more consecutive scalar rows in held-out negotiation and 99 fewer in second chance. [Tile use](native-engines/phase-disk/seed_tile_use.md) |
| 6, 19 | Both endpoints reconstructed every input at four capacities. A 1,024-slot dictionary saved 2.45% of full-tile bytes and 1.82% of ring bytes across the sampled windows. [Field retention](native-engines/phase-disk/seed_field_reuse.md) |
| 7, 20, 30 | The selector entered three of twelve held-out windows and retired 1,204 pops. Even granting instantaneous execution and free entry at all candidate windows, one 480-pop command per candidate leaves whole video at 99.450–105.982 s on the six StudyPC clocks. [Clock bounds](native-engines/phase-disk/seed_clock_coverage.md) · [Six-trial projections](native-engines/phase-disk/seed_selector_budget.md) |
| 8, 21 | Window 20,316 exhausted its queue after 348 accepted pops. Three independent successful scalar paths were reconstructed. Their device proposals reached tile boundaries before completion. [Exit records](native-engines/phase-disk/seed_complete_exit.md) |
| 9, 22 | The via mask skipped 186,344,178 visits. Even eliminating the entire affected block-grid interval leaves second chance 2.884–3.343 s above half on the six clocks. [Per-build attribution](native-engines/phase-disk/via_mask_attribution.md) |
| 10, 23 | With the observed host start cost, one causal command per selected window and a separate 2× block-grid improvement, the three HIP trials require 11.04×–17.07× faster eligible forward work. [Joint budget](native-engines/phase-disk/device_ownership_budget.md) |
| 11, 24 | The denial retained 222 of 480 rows and the forced rekey retained two of 343. Both certificates reproduced the observed boundaries. [Rollback cases](native-engines/phase-disk/seed_rollback.md) |
| 12, 25 | Packing masks saved 23,172 bytes across 24 complete proposals on the Mac. Scalar copper, the full logical report, all 22,410 ordered windows and a fresh KiCad import matched. [Route and packet evidence](native-engines/phase-disk/seed_request_packing.md) |

Item 28 reproduced every retired scalar event for the 24 packed proposals and the original 44-byte denial certificate. Stopping at the first denial saved 58 speculative geometry checks. [Combined replay](native-engines/phase-disk/seed_geometry_rollback.md)

The next set of portable prototypes has reached the following checks.

| Items | Result |
|---|---|
| 27, 34 | Across 48 commands the combined format occupied 810,624 input bytes and 382,920 return bytes. The compiled sparse return matched the independent encoder, including every rejected row. The 24 full-tile returns fell from 2,635,796 to 349,796 bytes. [Command ledger](native-engines/phase-disk/seed_combined_wire.md) · [Portable return](native-engines/phase-disk/seed_portable_return.md) |
| 29, 36 | Training selected 128 seed keys and 81 tiles. In six held-out windows per phase, negotiation and second-chance ceilings rose to 2,288 and 2,369 rows. The archive contained 43–73 of the selected tiles. With those tiles the portable kernel verified 1,772 and 2,002 rows. [Selection and compiled replay](native-engines/phase-disk/seed_coupled_policy.md) |
| 35 | A retained-state replay matched all 91,858 retired journal events across 24 commands, including the denial and scalar continuation. The input dictionary saved 15,996 bytes through 9,266 evictions. [Retained-state evidence](native-engines/phase-disk/seed_retained_replay.md) |

The full-directory Mac route for item 36 retired 2,287 of 2,288 held-out negotiation rows and all 2,369 held-out second-chance rows. The remaining pop reached the goal and returned to the host. All 8,722 retired rows, 26,532 probes, 22,410 ordered windows, full logical report and scalar copper matched. Fresh KiCad 10.0.8 found zero new violations. [Complete correctness run](native-engines/phase-disk/seed_coupled_route.md)

Items 31 and 37 verified host handback for the complete empty search in window 20,316. The private portable build replayed its 99 geometry calls, accounted for 348 expansions and skipped 428 offer writes. The denial and rekey tests recovered the next scalar queue key. A later full Mac route returned the 55-node scalar path in window 16,982 after 269 prefix expansions and the goal pop. Every window digest, mode and path matched scalar. The fresh KiCad import found zero new violations. [Goal return](native-engines/phase-disk/seed_goal_handback.md) [Handback contracts and cases](native-engines/phase-disk/seed_host_handback.md)

Item 32 joined both suites to the closed journal. Of 348 trials, 109 had an active router sample with no observed competitor, 17 had observed overlap and 222 had no attributable active sample. Five board/engine comparisons had three observed clean pairs. Four whole-process ranges overlapped. On ulx3s HIP the mask took 9.788–19.065 s longer across the pairs, including 9.601–17.302 s outside endgame, second chance and cleanup. Thirteen boards made zero second-chance searches. Only video supplied diagnostic counts of skipped visits. [All 58 board and engine comparisons](native-engines/phase-disk/via_release_attribution.md)

The preselection build combines the sparse return, coupled tile selection and empty-queue handback under separate switches. It reproduced all 384 packet configurations. With the coupled directory, window 20,316 hands back after 334 expansions. Its original full directory completed the 348-pop search. The feature choice for item 38 still depends on release and native measurement. [Integrated packet replay](native-engines/phase-disk/seed_integration_readiness.md)

On the new 81-tile directories, increasing the command ceiling from 480 to 4,096 certified 3,415 additional scalar expansions and 13,292 improving offers against the existing oracle. Ten of the thirteen capped proposals reached missing neighbor tiles inside scalar coverage. Window 4,956 still retired 222 rows. Another 337 proposed rows fell beyond the existing oracle in two windows. [Long-prefix replay](native-engines/phase-disk/seed_coupled_long_prefix.md)

The extended scalar trace certified the remaining 337 rows and all 589 improving offers. Window 20,068 stopped at a missing neighbor tile and window 20,830 at its first excluded queue key. All 24 commands now have 12,474 certified expansions. Eagerly taking the union of the two observed directories reached 13,342 certified expansions for 137,288 more upload bytes. The three previously chosen starts gained 29 rows. [Independent extended oracle](native-engines/phase-disk/seed_long_oracle.md) · [Directory union](native-engines/phase-disk/seed_union_tiles.md)

On the six StudyPC clocks, giving away the first 8,192 expansions in every window and halving block-grid backward work still leaves whole video at 93.817–100.137 s. Even with free, instantaneous forward execution, meeting all three targets requires further savings after pop 8,192 in at least 1,369–1,595 distinct windows per trial. The new sparse native return reduced occupied bytes in emulation. Its effect on physical device clocks remains to be measured. [Minimum deep windows](native-engines/phase-disk/seed_deep_ownership.md) · [Native return emulation](native-engines/phase-disk/seed_native_sparse_emit.md)

One on-demand tile refill was available from independent captures in seven windows. It retained the interrupted expansion and added 593 scalar-certified rows. The replies cost 75,348 bytes. In a separate native-interface emulation, a guarded receipt transported the full 55-node goal path and the empty-queue result. Pending price work keeps the original scalar polling sequence. [Refill replay](native-engines/phase-disk/seed_resident_first_refill.md) · [Native receipt and price guard](native-engines/phase-disk/seed_native_goal_receipt.md)

A selector evaluated at expansion 8,193 admits 6,866 video searches across four modes. With the preceding CPU work charged and block-grid work halved, the six StudyPC trials require 9.72–16.87× faster execution of the selected suffixes even with free handoffs. The same four modes qualified on round three after selection on rounds one and two. At the current 480-pop command limit, charging the previously observed preparation costs alone exceeds the whole-process budget by 203–206 s. The next adaptive correctness case is second-chance window 19,903, where two independent field rebuilds are already recorded. [Selection, clocks and captured searches](native-engines/phase-disk/seed_deep_selection.md)

The integrated native interface combines coupled selection, sparse returns and guarded goal or empty-queue completion. A clean archive build reproduced 116 source hashes and 384 emulated command results, including the 55-node goal path and the denied-edge rollback. The independent switches and price guard are available for correctness comparisons. Physical execution and the choice for item 38 still depend on release and native measurements. [Native interface replay](native-engines/phase-disk/seed_native_integration.md)

A complete Mac route exercised that interface with native Metal pricing and synchronous CPU execution of the prefix kernel. Eight commands returned 133,304 bytes and retired 2,975 expansions. Pending prices kept the other 16 on scalar, including the goal in window 16,982. All 22,410 windows, paths, scalar copper and logical report matched. A fresh KiCad 10.0.8 import found zero new violations. This qualifies whole-route behavior for the shallow integration candidate under those switches. [Full-route verification](native-engines/phase-disk/seed_abi_route.md)

The Radeon seed diagnostic follows the release comparison on StudyPC. The item 33 reader relates each of the 24 measured entries to the three HIP trial allowances and leaves unobserved refill cost open. [Native cost comparisons](native-engines/phase-disk/seed_native_envelope.md)

Two checks narrow the resident-search experiment. In window 19,903 both adaptive activations reproduced all 87,440 replacement priorities from the recorded fields. Across 6,498 selected checkpoints with known sizes, compacting the labels reduces the modeled one-way upload from 3.208 GB to 2.467 GB. At a hypothetical 20× suffix speed and the pooled observed HIP transfer rates, uploading those bytes alone exceeds the whole-process integration allowance on four of six video trials. The other two allow 0.192 s and 0.481 s for the remaining 368 crossings and all other costs. [Adaptive queue replay](native-engines/phase-disk/seed_deep_rekey.md) · [Transfer costs and assumptions](native-engines/phase-disk/seed_deep_transfer.md)

The targeted CPU oracle now follows window 19,903 to its goal. Replay matched 223,692 accepted suffix pops, 158,529 stale pops, 667,483 improving offers, both rekeys, the exit heap and the 498-node path. The full route and fresh KiCad import matched scalar. The capture records the final occupancy of 24,468 sites written only by nested backward work. Reproducing those individual writes remains open. [Continuous suffix evidence](native-engines/phase-disk/seed_adaptive_crossing.md)

Experiments 14, 26 and 33 finished on the RX 9070 XT. All 24 first-seed commands reproduced the portable bytes and scalar cuts, including 222 accepted rows before the sole denial. All 22,410 window records and the full logical report matched. A fresh same-export KiCad import found zero new violations. The diagnostic took 109.500 s in negotiation, 27.295 s in second chance and 165.004 s overall. Three of 13 active-router polls saw concurrent work. The 24 starts cost 935.070 ms through the dense audit and host mirror, including 820.059 ms for execution through receipt of the header. Gather alone exceeded every allocated allowance. Even with 3× remaining forward speed, 2× block-grid speed and free remaining handoffs, the whole-process shortfall is 8.184–15.647 s. Experiments 1–37 now have completion evidence. [Measured clocks, constraints and correctness](native-engines/phase-disk/seed_native_envelope.md)

## Dependencies and completion evidence

| Item | Depends on | Work and completion evidence |
|---:|---|---|
| 1 | — | Finish the live backward via-mask comparison. Reopen all 348 ordered trials, four arms and 29 fresh imports. Publish per-board ranges and an overlap audit. |
| 2 | — | Encode the returned first-seed expansion rows using actual offer counts. Decode every proposed row, including the rejected suffix, and account for input, return and directory bytes. |
| 3 | — | Quantify reuse of directed terminal and near-obstacle answers in the new scalar edge trace. Test the key boundaries across nets, layers, directions and windows. |
| 4 | — | Reconstruct the initial priority queue from seed node IDs and ordered priority words. Test an exact compact layout on all captured queues, including the truncated floor. |
| 5 | — | Measure which staged tiles the first-seed proposals actually touch, including rejected work. Reconstruct committed label and offer locations and distinguish the unobserved reads. |
| 6 | — | Split the first-seed dense input by field lifetime. Reproduce the packet layout and measure how many exact vectors could be retained across windows under bounded storage. |
| 7 | — | Join the cold entries to original native per-window clocks. Quantify what fraction of each sampled window and of its measured eligible time the actual prefixes could cover. Give defensible bounds where per-pop clocks are absent. |
| 8 | — | Reconstruct the 348-pop empty-queue exit. Determine the minimal host-visible work accounting and effects for that complete failed window from scalar records. |
| 9 | — | Find where the backward rejection mask saves work across all 1,182 traced builds. Separate density, phase and geometry effects using archived per-build counts. |
| 10 | — | Price longer device ownership at 480, 1,024, 4,096, 16,384 and unbounded pops using actual window boundaries. Report trial-specific per-phase and whole-route ceilings. |
| 11 | — | Replay the denied edge in window 4,956. Derive a compact rollback certificate and verify that the first 222 rows survive, the rejected row and suffix cannot retire, and a corrupt certificate fails. |
| 12 | — | Build an exact portable first-seed proposal with a smaller return for geometry requests. Run one complete Mac correctness route, verify its ordered outcomes against the published full arm and run fresh KiCad. |
| 13 | 1 | Compare release CPU and HIP results against each of the three video targets, state the per-board outcomes and account for host overlap. |
| 14 | 1 | Run the prepared full-tile seed-edge diagnostic on the actual Radeon, recording upload, execution, return and validation intervals alongside all 24 packets. |
| 15 | 2 | Test a second return format which preserves scalar node state via sparse changes from each offered record. Count literals and worst-case expansion against the exact length-coded format. |
| 16 | 3 | Bound a net-scoped geometry cache at fixed capacities and count real queries avoided, misses and denials over the complete sampled oracle. |
| 17 | 4 | Reconstruct cold-start queue floors after dropping different numbers of seed keys. Identify windows for which a shorter queue can still certify the recorded prefix. |
| 18 | 5 | Compare predicted spatial growth from initial keys with actual accepted and offered tile addresses. Score an alternative tile selection on held-apart chronological strata. |
| 19 | 6 | Split first-use and retained-vector transfers by field under a changed net or generation, including metadata and invalidations. Verify the retained reconstruction. |
| 20 | 7 | Test an entry selector using only earlier windows and seed-queue facts. Report its held-apart decisions, including short predictions and intervals outside the sample. |
| 21 | 8 | Replay another complete eligible window where evidence permits. Compare success and failure handback requirements, and identify missing records if a complete successful search cannot be reconstructed. |
| 22 | 9 | Compare the backward scan saving with the portion of each StudyPC phase that could benefit. Bound how much of either phase the mask alone can recover. |
| 23 | 10 | Derive a per-window entry and refill cost envelope that would simultaneously allow 3× whole video and both half-phase targets on each measured HIP trial. |
| 24 | 11 | Exercise a denial on the first requested edge and on the last proposed row, plus a rekey before retirement, using deterministic negative replay cases. |
| 25 | 12 | Compare the compact geometry-return candidate with the earlier full masks for every proposal, including actual returned bytes, host replay work and largest packet. |
| 26 | 14 | Match native proposed rows and cut positions to the portable and independent scalar traces. Verify GPU identity, full route, fresh KiCad and the three native conditional allowances per handoff. |
| 27 | 2, 4, 6 | Assemble an exact wire model combining the independent queue, immutable input and output encodings. Count every header once and round-trip a complete sampled command. |
| 28 | 3, 11, 12 | Combine request-only geometry and the rollback certificate in offline replay. Identify when the host can stop validation early without losing a scalar side effect. |
| 29 | 5, 17, 18 | Choose a coupled tile and seed-key budget on training strata. Verify that clipped tiles, equal keys and external minima still force exact fallback. |
| 30 | 7, 10, 20 | Score the selector under all six whole-route clocks and expose the optimistic assumptions about entries not captured. |
| 31 | 8, 21, 24 | Specify and test the host contract for complete success, complete failure, rejected proposal and rekey. Reconcile counters, caches and returned path state. |
| 32 | 1, 9, 22 | Explain the 29-board backward timing result against actual phase shares and iteration counts. Identify residual unexplained variation. |
| 33 | 14, 23, 26 | Charge the measured native entry and return costs against the per-window envelope. Identify which costs prevent each target and the size of the gap. |
| 34 | 15, 25, 27 | Implement the selected packed return in the portable diagnostic. Verify structural equivalence and encode/decode bounds before routing. |
| 35 | 16, 19, 28 | Implement the selected retained state in a replay prototype. Test a net change, changed occupancy, evictions and a rejected prefix. |
| 36 | 17, 18, 29 | Implement the chosen seed policy in the portable diagnostic, with a deterministic return to scalar at the first unsupported read. |
| 37 | 21, 24, 31 | Implement the complete-window handback for the proven exit cases and exercise partial retirement separately. |
| 38 | 30, 32, 33 | Select the integrated experiment using complete-process cost, phase coverage and evidence from the two board suites. Record which measured bottleneck it addresses. |
| 39 | 34, 35, 36, 37, 38 | Integrate the selected features in one diagnostic image, preserve independent feature controls and pin the sources. |
| 40 | 39 | Run the integrated full video diagnostic on the Mac with the scalar oracle, compare ordered pops, offers, geometry requests, caches, full report and copper. |
| 41 | 39 | Exercise synthetic queue ties, empty masks, denials, invalidation, stale generation and early exits with focused offline tests. |
| 42 | 40, 41 | Re-import the integrated video session with KiCad 10.0.8. Verify project rules, tracks, vias, connectivity and violations against scalar. |
| 43 | 26, 39, 42 | Build and run the integrated correctness image on the actual Radeon. Retain source, compiler, runtime, module and input pins and device logs. |
| 44 | 43 | Reopen the complete native report, scalar session, ordered audit and fresh KiCad import, including both phases and every fallback. |
| 45 | 44 | Prepare the release build without the diagnostic copies and trace output. Show exact settings, device evidence and identical scalar work. |
| 46 | 45 | Measure interleaved release video trials with scalar and native controls on StudyPC. Compute each trial’s phase sum and compare its whole time to 41.997 s. |
| 47 | 45 | Prepare and validate the full 29-board manifests, rotated order, journal recovery and host ownership checks for the same images. |
| 48 | 46, 47 | Qualify the release candidate on all 29 boards on StudyPC and run fresh same-export KiCad imports. Preserve all per-trial outputs and logs. |
| 49 | 48 | Report all board medians and full ranges, all within-trial phase sums, host interference, correctness, memory costs and the three video target decisions. |
| 50 | 13, 26, 32, 49 | Reconcile the evidence with the project go/no-go. Update the handover and draft PR with reproduced results, remaining gaps and the next test justified by the measurements. |

If a prototype fails its correctness or performance screen, record the evidence at that item before choosing a revised candidate for downstream qualification. A failed screen cannot establish a 29-board speed verdict.
