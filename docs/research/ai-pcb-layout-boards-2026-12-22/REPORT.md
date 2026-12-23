# PCB Layout Evidence: Better Geometry, Unproven Hardware

## Executive Summary

- **Two New Commits**: The baseline is two commits behind the supplied main, with **165 added files, two modified files, and no removals**. The addition is an Opus 5.6 PD-hub experiment, not a new board family or starter kit. [10]
- **Better Pair Geometry, Not Proven Hardware**: Opus reports a worst pair mismatch of **0.166 mm**, versus Astra high's **0.56 mm**, but a nearby bypass capacitor connects through **32 mm of copper and six vias**. Prioritize electrical topology over visual proximity. [1]
- **Connectivity Is Not Readiness**: The new fabrication-file artifact says zero opens/shorts but explicitly says **geometry is not OK**. Preserve these as separate verdicts. [7]
- **Review Counts Are Not Scores**: The new reviews report three versus seven serious findings, but omit shared faults from Astra's count. Compare obligations and evidence, not totals. [1]
- **Earlier Failures Still Matter**: A fabrication-clean low-effort hub leaves both USB-A ports unpowered; prompt-start NVMe designs still need firmware. Neither problem is solved by better routing. [40][21]
- **Clean-Room Opportunity, Not Reuse Permission**: The tree has no license file and GitHub reports `license: null`. Implement independently; public visibility does not establish permission to copy artifacts. [5][27]

## 1. Exact Snapshot and Two-Commit Delta

**As of 22 December 2026**, the branch API resolves main to `68bce44b810a97944a72cc6066d5031468976ae1`. The comparison against `afedc4a3609ed79e24eb3a4a68dcc72a877f2152` is ahead by two commits and behind by none. [26][10]

Pinned comparison: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/compare/afedc4a3609ed79e24eb3a4a68dcc72a877f2152...68bce44b810a97944a72cc6066d5031468976ae1

| New commit | Commit time, UTC | Change |
|---|---|---|
| `db4ef131cba76137ed432bf729ea667126048d07` | 22 December, 00:44:45 | Adds the Opus 5.6 prompt-only KiCad hub, delivered outputs/scripts, checks, timing analysis, pictures, and fresh reviews of Opus and Astra high. [10] |
| `68bce44b810a97944a72cc6066d5031468976ae1` | 22 December, 00:59:35 | Labels the effort setting on pictures and adds Astra max-effort comparison context. [10] |

The added files are under `pd-hub/opus-5.6/`; the pre-existing modified files are `README.md` and `results.json`. Earlier board artifacts, shared judges, and starter kits are unchanged. Both recursive API trees report that they are not truncated. [10][5][6]

**Access limit:** GitHub API history/comparison/trees/branch metadata and the pinned raw files were accessible, including `pd-hub/opus-5.6/RESULTS.md` and every file beneath its `checks/` directory. The search-index repository description remains stale at two boards/21 layouts; the pinned README describes three original fixed-kit boards/23 layouts plus later experiments. No requested Opus results/check file remained unavailable. [41][3][5]

**Decision:** Treat this as one additional experiment and a richer evidence package, not a rerun of the benchmark.

## 2. Complete Inventory Without Mixing Experiment Types

All paths below refer to `68bce44b810a97944a72cc6066d5031468976ae1`. Counts describe stored layouts/states, not successful hardware.

| Category and paths | Runs, models, and constraints |
|---|---|
| Fixed-kit `buck/`, `buck/start/` | **11 layouts**; 24 V to 5 V/5 A synchronous buck, 25 parts, 45 x 33 mm, four layers. [3] |
| Fixed-kit `iox32/`, `iox32/start/` | **10 layouts**; 32-channel I2C expander, 115 parts, 215 connections; 68 x 34 mm, two layers, four fixed mounting holes. [3][28] |
| Fixed-kit `nvme/`, `nvme/start/` | **Two layouts**, Fable 5.2 and GPT-6.3 Astra; 58 parts, 110 x 28 mm, four layers, 10 Gb/s USB and PCIe pairs. [3] |
| Repeat passes `nvme/two-pass/` | **Four saved states**: Fable pass 1/2 and Astra pass 1/2, from fresh runs, not continuations of the original two submissions. Fable uses a review sub-agent in pass 2. [17] |
| Alternative implementation/export `nvme/tscircuit/` | **One Fable 5.2 layout**, tscircuit autorouter disabled; its own `start/` preserves the fixed circuit, footprints, outline, locks, and rules. Judged through KiCad export, not a prompt-only circuit design. [25] |
| Prompt-only `nvme/prompt-start/` | **Three Astra high runs**: scripted tscircuit, tscircuit built-in autorouter, and KiCad with an agent-written C++ router. Empty-folder design starts; 110 x 28 mm/four-layer target and 3 A rail requirement. [3][12] |
| Prompt-only `pd-hub/` | **Two Astra high runs**, tscircuit and KiCad. Target: 24 V input, two PD outputs up to 45 W each, two USB-A ports, SD, and 5 Gb/s links. [3][31] |
| Effort sweep `pd-hub/efforts/` | Astra low, medium, high, xhigh, max. **Four additional boards**: high is the existing `pd-hub/boards/astra-6.3_kicad` board, not another sample. [3][12] |
| New `pd-hub/opus-5.6/` | **One Opus 5.6 high-effort KiCad run**, performed 21 December from the same hub requirements. [1] |

That is **38 unique stored layouts/states**, calculated from the inventory; `results.json` has 39 rows because Astra high appears in both hub tables. [3][12]

For both buck and IOX32, the complete model/tool roster is: plain KiCad scripting by **Opus 5.5, Fable 5.2, Gemini 4 Carbon, and Gemini 4 Neon**; Opus 5.5 runs with **KiCad MCP server, TraceMaker, Freerouting, Backplane, and Sprocket**; and **Cathode Pro/Cathode**. Buck additionally has **gpuroute**. Backplane, Sprocket, and Cathode use their own agent arrangements, limiting like-for-like comparisons. [3]

The kits include task/specification, schematic PDF, design JSON, unplaced KiCad board/project, and judges. Versions recorded for later experiments include **KiCad 10.0.8**, tscircuit **0.0.3362/3366/3368**, and Freerouting **2.6** in Astra's hub run. That run stopped tscircuit autorouting and used Freerouting; Astra's KiCad runs used their own C++ routers. New Opus tried Freerouting, abandoned it, and ran its own Python router 14 times. No new named EDA platform is introduced. [3][12][1]

**Decision:** Keep fixed-circuit layout quality, repeat-pass changes, export-mediated judging, and complete circuit design in separate result classes.

## 3. What the New Opus Evidence Actually Establishes

The principal record is `pd-hub/opus-5.6/RESULTS.md`, supported by `checks/pair_lengths_and_power.json`, `voltage_1v2.json`, `time_split.json`, and `gerber/gerber_check.json`. [1]

| Reported metric | Opus 5.6 high | Astra 6.3 high |
|---|---:|---:|
| Elapsed time; estimated token cost | 210.4 min; $25.79 | 35.4 min; $13.19 |
| Parts, including mounting holes; vias | 329; 1,394 | 305; 841 |
| Opens/shorts; JLCPCB limit categories missed | 0/0; 2 | 0/0; 2 |
| Pair mismatch, median/worst | 0.001/0.166 mm | 0.20/0.56 mm |
| High-speed track length on top; vias across 20 pair routes | 97%; 24 | 72%; 48 |
| Median capacitor-to-nearest-hub-supply-pin distance | 3.72 mm | 1.45 mm |
| Reported single-path bottleneck width, 3 A path | 0.15 mm | 0.25 mm |
| Same width measure, 24 V feed to 45 W converters | 0.5 mm | 0.3 mm |
| Calculated hub voltage at 0.683 A per chip | 1.189-1.192 V | 1.195-1.197 V |
| Fresh AI review: fatal/serious findings | 0/3 | 0/7 |

These are repository-reported metrics, not measurements on powered boards. Width is not a demonstrated current rating, and the voltage numbers are electrical estimates. [1][33][16]

Opus improves the reported pair geometry but exposes a placement metric failure: **U700/C704 is only 2.4 mm apart geometrically, yet the connecting copper travels approximately 32 mm through six vias**. The review identifies remote bypassing as a serious risk, not a demonstrated oscillation. This is a stronger router/placer lesson than the overall model ranking. [1][9]

Three discrepancies require explicit treatment:

1. **Agent report versus routes:** `output/REPORT.md` describes top-layer high-speed pairs; the checks find bottom-layer connector escapes. It also overstates USB data protection: the cited device clamps the fault but does not provide the claimed isolation from sustained VBUS contact. [29][1]
2. **Connectivity versus fabrication:** the Gerber JSON has `connectivity_ok: true`, `robust_connectivity_ok: true`, but `geometry_ok: false`. It records **34 component-hole-involved spacing violations**, minimum **0.2976 mm** against **0.45 mm**, plus a ground/sliver spacing failure. Thus "two limits missed" means two categories, not two defect locations. It also flags **82 holes beneath paste openings**, requiring filled/capped vias. [7]
3. **Review totals versus coverage:** both fresh reviews are Astra high, author-blinded but not human-checked line by line. Shared USB fault-protection and chip-pad issues are not counted consistently. Astra high's older Claude review had one serious concern; its fresh review lists seven despite the board being unchanged. That is reviewer/rubric sensitivity, not board regression. [9][1][35][40][10]

Astra max is context, not an effort-matched opponent: **53.9 minutes, $23.69, 0.02 mm worst pair mismatch, zero checked fabrication-limit failures**; no Opus max run exists. Runtime also mixes execution and inference: approximately 60/150 minutes working/waiting for Opus versus 28/7 for Astra; contention is estimated to cost Opus 13-26 minutes. Different agent programs and possible access to already-public comparison material further limit causal interpretation. [1]

**Decision:** Prefer the artifact-level findings; neither faster execution nor tighter matching establishes the better functioning hub.

## 4. Judge Boundaries and Earlier Failures Worth Retaining

| Evidence layer | What it establishes | What does not follow |
|---|---|---|
| Fixed-kit referees and same-rules DRC | Circuit/land-pattern identity, mechanical invariants, completed-layout conditions and reported rule/connectivity compliance. [18][13] | Analog performance, return-current quality, signal integrity, or operation. |
| IOX32 score | Total copper-track length, then via count; overlapping tracks count separately. [15] | Lower inductance, better current distribution, or superior hardware. |
| Fabrication-file judge | Copper/hole geometry and connectivity against the supplied intended netlist; robust connectivity after removing narrow copper. Includes seeded-fault and gerbonara cross-check facilities. [23][39] | Correctness of the intended circuit, protection behavior, firmware, or process qualification. |
| Circuit reviews | Datasheet-based AI judgments, with fatal/serious/minor categories and explicit uncertainty. [31] | Independent laboratory validation or calibrated probabilities of success. |

Every original fixed-kit layout and the repeat/export-mediated layouts reports PASS and zero violations/unconnected items. However, the NVMe kit's class patterns miss the leading slash in signal names, leaving intended high-speed classes unmatched. Correcting the patterns still gives zero DRC because clearances coincide; PASS therefore does not prove that intended class-specific obligations applied. [3][32]

The tscircuit fixed-kit run additionally needs judge-side repairs to two turned-pad drill offsets and two rounded plated-pad shapes before KiCad checking. Some other submissions were downgraded to KiCad 10.0 format before judging. These are normalization qualifications, not native-tool equivalence evidence. [25][3]

Earlier prompt-only failures are more instructive than more zero-DRC rows. The Astra effort sweep has fabrication-limit counts **0/3/2/1/0** for low/medium/high/xhigh/max, yet the low board's USB-A ports receive no power. The earlier tscircuit hub has zero checked fabrication-limit failures but its review estimates hub supplies around **0.91-0.98 V** and **0.84-0.87 V** at the stated load, outside the cited operating range. [12][40][20]

The prompt NVMe reviews identify a nonexistent inductor part, a flash/package mismatch, missing firmware, and quiet clock routing near switching circuitry. These are unresolved circuit, procurement, and coupling questions, not routing completion failures. Buck's task itself requests loop-inductance, ringing, and thermal/drop assessments, whereas its inspected referee does not compute those physical results. [24][22][21][30][18]

**Decision:** Separate missing circuit prerequisites from geometric optimization, and require a witness that each intended constraint actually bound something.

## 5. Seven Clean-Room, Falsifiable Development Ideas

These are **proposals, not implemented or validated repository results**. Use local C++20 geometry/graph kernels and Python fixtures, explicit component semantics, canonical ordering/tie-breaking, fixed operation/memory budgets, and conservative "unknown" results. No runtime models, cloud services, or copied repository artifacts are needed. Every test below is an original synthetic fixture; `+` must be accepted and `-` rejected or flagged.

| Idea and repository evidence | Missing algorithm and explicit inputs | Small synthetic controls | Reason to reject or limit it |
|---|---|---|---|
| **1. Bypass-loop-aware placement and escape reservation.** Opus's nearby C704 has a 32 mm/six-via electrical detour. [9] | Optimize the closed supply-and-return loop, not nearest-component distance. Inputs: capacitor/load terminal roles, copper/return geometry, stackup, via parasitic bounds, edge spectrum and permitted loop impedance. Reserve a feasible loop during placement. | Two layouts put a capacitor 1 mm from a toy load. **+** Direct feed and adjacent return meet a declared loop-impedance budget. **-** A return slot forces a long detour while ordinary connectivity and component distance remain identical. | Reject as a performance predictor if its parasitic bounds are uncalibrated; a geometric proxy alone must not certify stability. |
| **2. Quiet-route corridors before noisy routing.** The NVMe review places XTAL_O near switching nodes and notes switching copper between capacitor pads. [24] | Role-aware placement/routing exclusion or coupling cost, including interlayer shielding. Inputs: aggressor edge/current envelope, victim susceptibility, stackup, reference copper, coupling budget and allowed corridor. | Both fixtures have equal-length oscillator routes. **+** A continuous grounded shield separates victim and aggressor. **-** Unshielded parallel overlap exceeds an explicitly supplied coupling limit. | Reject if susceptibility or shielding assumptions are missing; blanket spacing rules can consume area without establishing noise immunity. |
| **3. Power-state voltage-domain constraints.** Astra's converter controls can exceed their local supply during startup/shutdown. [8] | Propagate interval voltages through permitted startup, shutdown and unpowered states; detect impossible rating constraints before routing. Inputs: rail/time envelopes, driver states, pulls, clamp behavior, absolute limits and sequencing contracts. | Toy input limit is local rail +0.3 V. **+** Driver stays low until the local rail is valid. **-** A separate 3.3 V domain drives it while its rail is zero. Normal steady-state wiring is identical. | Reject any "safe" conclusion based on unknown internal startup or clamp behavior. Return unknown or require characterization, not an invented device model. |
| **4. Sustained connector-fault containment.** Opus's ESD clamps do not establish protection against VBUS-to-data contact. [9] | Fault-state reachability with voltage/current/energy envelopes, distinguishing series isolation from shunt clamping. Inputs: declared fault pairs, source/current-limit envelope, clamp I-V bounds, switch behavior, fuse response and protected-device limits. | Synthetic 12 V contact fault, protected-device limit 6 V. **+** A modeled rated series disconnect limits voltage/energy within contract. **-** A shunt-only device clamps at 8 V under that source. | Reject if a surge rating is substituted for sustained-fault behavior. A router must report an infeasible protection contract, not pretend copper changes fix it. |
| **5. Reference-transfer graphs, not ordinary pair audits.** Astra has GND-to-power-reference transitions; Opus also has bottom escapes and reference voids. [8][9] | Track the return-reference network along all fast signals and across transitions. Inputs: plane polygons/antipads, stackup, stitching/bypass impedances, edge spectrum and maximum transfer impedance. | Identical matched signal routes cross two reference regions. **+** A local declared low-impedance transfer path satisfies the budget. **-** Only a remote reference connection exists. Pair length and connectivity remain unchanged. | Reject binary "bad reference = failed link" claims; plane capacitance and distributed effects can invalidate an overly local approximation. |
| **6. Paste-to-barrel process constraints.** The new check flags 82 holes under paste openings. [7] | Detect solder-accessible cavities and bind them to the ordered fabrication process, beyond copper DRC. Inputs: paste/mask apertures, drills/barrels, pad geometry, fill/cap specification and assembly process limits. | Two geometrically identical via-in-pad coupons. **+** The barrel is explicitly filled and capped. **-** It remains open beneath paste, even if tented on the opposite side. | Reject a predicted solder-joint failure without process evidence. Initially use this as a required-process/unknown gate, not a solder-flow simulator. |
| **7. Non-vacuous constraint witnesses and an evidence ledger.** Unmatched NVMe classes coexist with PASS; Opus connectivity passes while geometry fails. [32][7] | Require each obligation to record its matched objects, input hashes, rule version, evaluator and separate verdict. Inputs: independent obligation list, bindings, artifact identities, applicability rules and acceptance policy. | **+** A toy rule binds two intended nets and produces valid witnesses. **-** A pattern binds zero nets but reports success. Separately, a fabricated summary saying overall PASS when its required geometry result is false must fail reconciliation. | Reject completeness claims if the obligation list comes only from the submitted design. Hash-consistent artifacts can still describe the wrong intended circuit. |

The highest-priority placer/router work is **1 and 5**: both target demonstrated blind spots that remain after proximity, pair matching, and connectivity checks. **3, 4, and 7** should gate optimization so an infeasible or unevaluated design cannot win on geometric metrics.

## 6. Synthesis and Verification Limits

| Experiment class | Main mechanism/scope | Strongest available evidence | Principal trade-off |
|---|---|---|---|
| Fixed kits, repeats, tscircuit reimplementation | Layout under a supplied circuit and mechanical contract | Identity checks and reported DRC; some explicit geometric scores | Better comparability, narrower electrical assurance. [18][15][17][25] |
| Astra prompt-only designs and effort sweep | Circuit selection plus placement/routing; high/max are different effort samples | Fabrication artifacts, estimates and AI reviews | Broader autonomy exposes missing power, protection, firmware and procurement obligations. [40][21] |
| New Opus high hub | Same prompt target, different agent/runtime and Python routing workflow | Better reported pair geometry plus newly detailed checks | More time/vias, remote bypassing, process exceptions, no demonstrated functional advantage. [1] |

The central tension is that **better geometric scores can coexist with worse local electrical topology**, while stronger fabrication results can coexist with an incomplete circuit. A useful deterministic tool should preserve independent circuit, state, return-path, manufacturing, and evidence obligations rather than compress them into one PASS.

**Not verified:** no board has been fabricated or powered according to the repository; the new hub comparison has no signal simulation or bench validation. Stored checks were inspected, not rerun here. USB compliance, thermal operation, protection transients, startup behavior and manufacturing yield remain unproved. The Opus package omits downloaded datasheets/part data, some 3D assets, STEP output and the Freerouting program, limiting independent reconstruction of the original environment. The reviews themselves are AI outputs without line-by-line human validation. [3][1][8][9]

**Recommendation:** Build the seven checks against independently authored toy fixtures first. Treat repository findings as test motivations, not training data, reusable implementations, or hardware ground truth.

## References

1. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/RESULTS.md
2. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/afedc4a3609ed79e24eb3a4a68dcc72a877f2152/README.md
3. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/README.md
4. *GitHub - mgwalkerjr95/ai-pcb-layout-boards at 68bce44b810a97944a72cc6066d5031468976ae1 · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/68bce44b810a97944a72cc6066d5031468976ae1
5. *Ai Pcb Layout Boards*. https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards/git/trees/68bce44b810a97944a72cc6066d5031468976ae1?recursive=1
6. *Ai Pcb Layout Boards*. https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards/git/trees/afedc4a3609ed79e24eb3a4a68dcc72a877f2152?recursive=1
7. *Gerber Check*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/gerber/gerber_check.json
8. *Review Astra 6.3 High*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/review_astra-6.3_high.md
9. *Review Opus 5.6*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/review_opus-5.6.md
10. *Ai Pcb Layout Boards*. https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards/compare/afedc4a3609ed79e24eb3a4a68dcc72a877f2152...68bce44b810a97944a72cc6066d5031468976ae1
11. *Ai Pcb Layout Boards*. https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards/commits?sha=68bce44b810a97944a72cc6066d5031468976ae1
12. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/results.json
13. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/nvme/start/judge/referee.py
14. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/efforts/RESULTS.md
15. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/iox32/start/judge/score.py
16. *Voltage 1V2*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/voltage_1v2.json
17. *Two Pass*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/nvme/two-pass/RESULTS.md
18. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/buck/start/judge/referee.py
19. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/efforts/checks/phases/RUBRIC.md
20. *Review Tscircuit*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/checks/review_tscircuit.md
21. *Prompt Start*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/nvme/prompt-start/RESULTS.md
22. *Review Tscircuit*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/nvme/prompt-start/checks/review_tscircuit.md
23. *Judge Gerber*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/nvme/prompt-start/checks/judge_gerber/README.md
24. *Review Kicad*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/nvme/prompt-start/checks/review_kicad.md
25. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/nvme/tscircuit/RESULTS.md
26. *Ai Pcb Layout Boards*. https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards/branches/main
27. *Ai Pcb Layout Boards*. https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards
28. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/iox32/start/TASK.md
29. *Opus 5.6 Kicad*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/boards/opus-5.6_kicad/output/REPORT.md
30. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/buck/start/TASK.md
31. *Review Brief*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/checks/REVIEW_BRIEF.md
32. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/nvme/RESULTS.md
33. *Pair Lengths And Power*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/pair_lengths_and_power.json
34. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/gerber/netlists/opus-5.6.json
35. *Review Kicad*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/checks/review_kicad.md
36. *Time Split*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/time_split.json
37. *Ai Pcb Layout Boards*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/gerber/manifest.json
38. *Same Rules Drc*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/nvme/start/judge/same_rules_drc.py
39. *Judge Gerber*. https://raw.githubusercontent.com/mgwalkerjr95/ai-pcb-layout-boards/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/checks/judge_gerber/judge.py
40. *ai-pcb-layout-boards/pd-hub/efforts/RESULTS.md at 68bce44b810a97944a72cc6066d5031468976ae1 · mgwalkerjr95/ai-pcb-layout-boards · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/efforts/RESULTS.md
41. *GitHub - mgwalkerjr95/ai-pcb-layout-boards: Finished boards from a test of AI agents doing PCB layout in KiCad: two test boards, 21 layouts, the starting kit and the judge. · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards
