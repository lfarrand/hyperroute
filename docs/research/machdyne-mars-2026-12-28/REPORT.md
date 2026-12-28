# Mars PCB Router: Evidence and Clean-Room Experiments

## Executive Summary

- **Revision**: This report examines commit 599bf51, dated **27 December 2026, 14:43:07 UTC**. It is the first commit. The package version is **0.1.0**. [1] [2]
- **Target version**: Mars documents KiCad **7, 8 and 9** file support. It does not establish support for KiCad **10.0.9**. Treat that version as the HyperRoute test target, not as a verified Mars platform. [4] [25]
- **Job flow**: Python prepares a grid, a separate C process searches it, and Python writes tracks, arcs and vias. Mars then offers its own check. KiCad DRC is a separate step. [5] [26]
- **Main opportunity**: Test the *specific* methods for two-owner obstacle queries, local width transitions, pair launches and fillets. Do not reimplement negotiated congestion or pair routing merely because Mars has them. [5] [14]
- **Safety limit**: The C loop can stop with failed objects when there are no conflicts among the objects that did route. The command-line layer separately checks for unrouted objects. The output board is saved before that check. Use a separate output file. [9] [6] [26]
- **Verification limit**: The independent check does not use the route grid, but it has its own geometry and rule limits. It reports pair coupling without making it a pass/fail condition. It is not a substitute for KiCad DRC. [13] [13]
- **Reported measurement**: The README reports about **110 MB** peak core memory for its **70 × 60 mm**, **0.05 mm** grid, three-routing-layer demo. This is a project report, not a measurement made for this review or a speed comparison. [4]
- **Decision**: Run small, deterministic CPU experiments against the existing HyperRoute baseline. Accept an idea only if the specified tests pass and the measured benefit justifies its cost. No speed or quality gain is established here. [9] [16]

## Revision and Evidence Boundaries

**Takeaway:** The pinned source is available, but its stated support does not include the requested target version.

**Code.** The commit metadata identifies the full revision as `599bf51df465e65bcdc58751cec004b280740ed7`. The author and commit dates are both **2026-12-27 14:43:07 UTC**. The package metadata identifies version **0.1.0**. [1] [2]

**License.** The pinned license is the Lone Dynamics Open License. It permits use and redistribution, with or without changes, subject to retaining the specified notice and disclaimer in source redistributions. It includes an as-is warranty disclaimer. This is a description of the text, not a legal opinion. An independent team should implement the proposed experiments from its own requirements and tests, not copy Mars code. [3] [4]

**Documentation.** Mars names KiCad 7, 8 and 9 board files. KiCad itself has released 10.0.9. The release does not prove that Mars can read, write, or check every 10.0.9 board. Mars uses its own S-expression reader and writer; it does not use KiCad's native board model for this flow. [12] [30] [25]

**Measurements and proposals.** No Mars executable, test suite, KiCad DRC run, or physical board was run for this report. Source-level failure cases below are deductions or proposed tests, not observed failures. The experiment limits are proposed acceptance criteria. They are not results. The repository says that its examples and tests use synthetic boards and that real-design experience is limited. [4]

## Routing Pipeline and Rule Semantics

**Takeaway:** The job file controls a staged, file-based pipeline. Its rules are an approximation of KiCad rules, not a complete rule engine.

1. **Input.** A TOML job selects the `.kicad_pcb`, optional `.kicad_pro` and `.kicad_dru`, nets, layers, grid and output. Paths are relative to the job. Lengths are in **mm**. The normal grid is **0.05 mm**. The board parser uses KiCad coordinates, with Y increasing down the page. [7] [12]
2. **Preparation.** Python resolves classes and terminals. It samples pad, track, via, hole, edge and keepout geometry. Copper zones are not obstacles: the design expects a later refill. Existing tracks and vias on selected nets are removed by default. Unselected copper remains an obstacle. [8] [7]
3. **Python–C boundary.** Python writes a work directory. The format description lists text files for the grid, classes, terminals, paths and tuning targets. Binary arrays hold two distances, an owner, edge distance, keepout bits and zone indices. Distances are unsigned 16-bit **µm**, converted to mm by C; other binary fields include signed 32-bit owners and 8-bit masks. Distance values are rounded and capped at **65,535 µm**. The files have no stated portable byte-order contract; test that boundary if it is reused. Python starts `marscore` as a subprocess; it is not a Python extension call. [5] [8] [9] [6]
4. **Output.** C returns grid paths. Python makes straight runs, tangent arcs and vias, and can call C again for length tuning. It writes KiCad `segment`, `arc` and `via` items. It saves the board before the command-line independent check. A failed job can therefore leave a partial output, and the default removal of existing selected-net tracks makes a separate output file important. [6] [12] [26]

**Rule precedence: documentation versus code.** The job reference gives job, supported DRU, then net class as the general order. In code, width and clearance largely follow that order. For via size and drill, however, the class override and job default are followed by the **net class before DRU**. Width uses a DRU `opt`; a global `min` alone does not set the route width. The first sorted member net supplies the representative net class and DRU lookup for a whole Mars class. A class that mixes KiCad classes can therefore get the wrong common values. [7] [10]

DRU parsing recognizes a limited set of condition forms. The code treats `A` and `B` alike; it recognizes object-type terms but does not retain them in the rule's applicability test. It stores a layer but does not use it in the shown value selection. Unsupported *conditions* are reported, but a recognized condition with an unused constraint need not be reported as ignored. KiCad's board-level minimums are absolute minimums, so a Mars override is not permission to go below them. Use KiCad's resolved rules and DRC as the authority. [11] [11] [11] [22]

**Width boundary risk.** The grid can use a smaller single-track width inside a region. During emission, however, a whole primitive that intersects the region can receive the smaller width. The checker also uses the minimum rule for an intersecting geometry. A long straight line that only partly crosses a neck-down region is therefore a useful test; a Mars pass alone does not prove that its outside portion has the required width. Pairs are explicitly not necked down in the grid class export. [14] [14] [13] [8]

## Search, Negotiation and Determinism

**Takeaway:** Mars combines a compact static obstacle model with soft congestion costs. Its seed does not establish reproducible output across systems.

**Obstacle model.** For each grid cell and routing layer, Mars stores the nearest copper distance and owner, plus the nearest distance belonging to a different owner. A routing object can ignore its own nearest copper without ignoring the next obstacle. Both sides of a pair have one owner. There are also fields for copper on any layer, holes and board edges. Dynamic routes use class-dependent stamped disks for track-to-track, track-to-via and via-to-via spacing. The larger of two routed classes' clearances is used in those disk calculations. Static geometry and keepouts are hard limits; occupancy of other routed objects is a soft cost. [5] [9]

**Search and cost.** The C core searches eight directions and permits through-via moves between allowed layers. It uses an octile-distance heuristic weighted by **1.15**. A cell cost combines layer cost, accumulated history and present occupancy. The nominal via cost is **1.5 mm** of track, scaled by the class. This weighted search is not a guarantee of a shortest route. A diagonal move also checks its two adjacent orthogonal cells. A search fails if its heap exceeds **40 million** entries. [9] [9]

**Order and termination.** Pairs get priority; other objects are ordered by a span measure. A multi-terminal object starts at its first terminal and adds other terminals in order of distance from that first terminal. Search first uses a bounding margin of **8 mm** and then retries over a wider area. The core smooths grid paths with legal octilinear shortcuts. Each negotiation iteration increases the present-cost factor by **1.35**; conflicting cells gain history cost. It reroutes failed or conflicting objects, while leaving conflict-free ones in place. [9] [9] [9]

The loop stops when the conflict count is zero, **even if some objects failed**. This is not by itself a false success from the normal CLI: the CLI also checks the unrouted list. It does mean that zero conflicts is not a completion test. Iteration and tuning limits can also leave a partial result. The parsed `max_vias` setting is not a via limit enforced by the shown core. [9] [26] [10]

**Determinism.** The job supplies a seed, default **1**. The code also uses C library random numbers and a sort whose equal-key order is not specified here. Floating-point and geometry-library behavior can vary. More decisively, the board writer creates random UUIDs, so byte-identical output is not guaranteed even if copper geometry repeats. Pair legality depends on the predecessor path, but the search stores one best state per cell and layer; a useful test is two arrivals at the same cell with different headings, where only one can make the required straight via transition. This is a completeness risk to test, not a demonstrated failure. [7] [9] [9] [9] [12]

## Pairs, Timing and Geometry

**Takeaway:** Mars has several precise pair constructions, but its fallback and checking paths do not prove that all emitted geometry is legal.

**Pair and pad code.** Mars pairs nets by configured suffix. It matches P and N pads by footprint and nearest pad. A pair is searched as one wide centreline. At each end, a pad-crowding test selects an open-side launch. The router stamps the fan-in area for other routes. A pair via is represented during search by a conservative wide via; straight approach and departure cells give the emitter space to place two vias. Centre via-in-pad can be used for pair ends. P must remain on the same side at both ends; there is no P/N swap. Only through vias are documented. [10] [8] [5] [4]

**Arcs and failure cases.** Mars rounds the centreline and offsets it to the two tracks. Concentric bends preserve the designed gap on that part of the route. The code reserves shared straight-leg length for adjacent fillets. It tries smaller radii when a candidate is blocked. But the small single-track fallback and the minimum pair-radius fallback are returned without another clearance test in those fallback branches. If a pair radius cannot fit the available legs, a corner can remain. Pad stubs and via joints are separate geometry and do not automatically have the same coupling as the main arc. Treat every final primitive as needing a full check. [14] [14] [14] [15]

For a **0.11 mm** track and **0.125 mm** gap, the pair pitch is **0.235 mm**. For one ideal 90° concentric bend, the outer arc is about **0.369 mm** longer than the inner arc. This is a geometric calculation for that bend, not an observed Mars measurement. A sequence of turns, pad stubs and vias must be measured as a complete connection. The checker reports P/N length difference; its default failure limit is **1.0 mm**, not a per-job electrical timing model. [19] [10] [13]

**Groups and strobe references.** The demo has **16 data nets**, two groups with **±2 mm** tolerance, two DQS strobe references and a clock pair. Mars measures track and arc lengths, excludes via-barrel length, and uses the mean of P and N for a pair. It fixes initial tuning targets for the passes. If a member is too long for its reference window, the code can raise the target and tune the reference too. Accordion teeth are placed on eligible straight runs and checked against grid occupancy and the object's other path. The default is at most **four** tuning passes; lack of room can leave a shortfall. These are length rules, not proof of delay, impedance, return-path quality or signal integrity. [4] [7] [6] [9] [6]

## Verification, Tooling and Limits

**Takeaway:** Use the independent check to find additional defects, then run a separately configured KiCad 10.0.9 DRC on the final, refilled board.

| Check | Mars independent checker | KiCad DRC implication |
|---|---|---|
| Copper and connectivity | Uses Shapely shapes and union-find on pads, tracks and vias; it is not the routing grid. Arc shapes are sampled as line segments for geometry operations. | Check all relevant board objects and the actual output with KiCad. The two implementations can disagree. [13] [12] |
| Clearance and width | Uses job-derived rules, with tolerances. Its copper candidate loop skips distances greater than **0.6 mm**. It does not include filled copper zones in its object list. | A **0.7 mm** gap with a **0.8 mm** requirement is a counterexample to test. KiCad can apply board and custom rules that Mars does not model. [13] [22] |
| Pair gap and coupling | Reports estimated uncoupled length from parallel segments and concentric arcs. Coupling is not in the checker's pass/fail list. | KiCad can check a configured maximum uncoupled length and gap range. Inspect the actual rule and severity. [13] [13] [22] |
| Length and skew | Sums tracks by net; group checks use the job. P/N skew uses a default threshold of **1 mm**. | A branched net, barrel delay or a different KiCad skew rule needs separate assessment. [13] [22] |
| Other rules | The checker has a selected set of checks. | KiCad can also check configured items such as creepage and physical clearance. Passing either tool is not a fabrication or signal-integrity certification. [13] [22] |

The Mars DRC wrapper invokes `kicad-cli pcb drc` with schematic parity, but does **not** request zone refill or violation-based exit status on its CLI path. It accepts a report if one exists. Put the matching project and DRU files beside the output board under the correct base name. For the HyperRoute test, explicitly request refill, select the required severities, retain the full report, and request a violation exit code. Save the refilled board when the test requires it. KiCad documents exit code **5** for violations with that option. Check other nonzero codes as execution failures. [20] [20] [21] [29]

**Tooling and hardware.** Mars requires Python **3.11+**, NumPy, Shapely **2.x** and a C compiler; Matplotlib is optional for rendering. The Makefile builds a CPU executable with native-machine optimization. The documented core needs no GPU. The reported **110 MB** figure is for the core on the stated demo only; Python, KiCad and total process memory are not included in that claim. Grid memory rises with area, layer count and the inverse square of pitch. The C declarations allow **16 classes**, **16 layers** and **seven explicit zones**. The 8-bit keepout mask reserves bit 7 for vias, so a layer at index 7 shares that bit and higher layer bits cannot be represented independently in that mask. Do not treat the declared layer maximum as proof of safe keepout behavior at that size. [2] [28] [4] [9] [8]

**Examples and tests.** The demo generator creates a synthetic **12 × 12**, **1.0 mm pitch**, **0.45 mm ball** BGA, a connector, decouplers and mounting holes. Its example rules include **0.45/0.20 mm** via diameter/drill and a **0.10 mm** data neck-down. These are example assumptions, not a fabrication approval. Confirm via-in-pad, drill, spacing, mask and assembly requirements with the chosen fabricator. [19] [19]

The repository has parser, rule and geometry unit tests, plus a one-byte end-to-end synthetic test. The latter checks routing and the Mars report. Its KiCad test skips when `pcbnew` is unavailable and filters the pair-uncoupled violation category. The existence of those tests is not evidence that they passed on 10.0.9 or on real boards. [27] [16] [17] [18]

## Research Links and Clean-Room Experiments

**Takeaway:** The best candidates are narrow mechanisms with clear failure tests. HyperRoute already has the broad features, so compare each candidate with its existing implementation.

**Direct technical links.** Mars explicitly calls its congestion method PathFinder-style. The primary PathFinder paper by McMurchie and Ebeling describes negotiated routing for FPGAs. This is an algorithm link, not evidence that Mars copied that paper's code or that FPGA results apply to PCB routing. KiCad is the board and DRC dependency; Shapely is a geometry dependency used by Mars. No separate companion router or real companion board is identified in the examined Mars repository. Similar names, a common author, or use of PathFinder alone do not establish such a link. [5] [23] [23] [13] [24]

**Experiment protocol — proposal.** Use the same selected nets, input board, rules, CPU, time limit and KiCad **10.0.9** for baseline and variant. Keep input files unchanged. Refill zones and compare the complete DRC report with the input baseline. Require no new error-level DRC violations and no newly unconnected requested pads. Record wall time, peak total and core memory, completion, via count, length, skew, uncoupled length and exact failure reasons. Use both synthetic counterexamples and licensed real boards. Record all results, including failures. [26] [21]

| Candidate | Small counterexample and acceptance test | Reason to reject |
|---|---|---|
| **1. Two-owner distance query** | At a candidate cell, own-net copper is nearest but foreign copper is only **0.199 mm** from a track centre. For a **0.10 mm** track and **0.15 mm** clearance, reject it; test **0.201 mm** as the other side of the threshold. Include rotated pads, holes and a larger foreign-class clearance. Compare each decision with an independent geometry oracle. Require zero unsafe accepts in the test set. [5] [9] | Reject if the existing spatial index is simpler or uses less time or memory at equal correctness. Do not inherit Mars's quantization without an error budget. |
| **2. Split at width-rule boundaries** | Route a straight line through a courtyard with **0.10 mm** inside width and **0.15 mm** outside width. Require output primitives to split at the boundary, with each part satisfying the applicable KiCad rule. Repeat with overlapping regions and a curved boundary. Require zero rule mismatches and zero new KiCad errors. [14] [14] | Reject if native rule resolution and the current emitter already do this, or if reliable boundary splitting costs more than it saves. Never use a whole-line minimum as proof of local compliance. |
| **3. Pair launch and via transition** | Place a pad pair beside a third-net pad; force one layer change. Try both launch sides and two arrivals at the same cell with different headings. Require both pads connected, correct P/N orientation, legal copper and hole spacing, and straight entry and exit where the design calls for them. An impossible swap must return an explicit failure. [8] [9] | Reject if the extra state or conservative wide-via model blocks valid routes often, or if the existing pair router already passes the cases at lower cost. Do not claim a general BGA improvement from one example. |
| **4. Checked concentric fillets** | Use the **0.11/0.125 mm** pair at a 90° bend. Require **0.125 ± 0.002 mm** gap on the coupled arc and **0.369 ± 0.002 mm** outer-minus-inner arc length. Add an obstacle that blocks every allowed radius. Require a clear failure or a separately verified legal alternative; do not accept an unchecked tiny fallback. [14] [17] | Reject if exact checks or extra arc primitives add cost without reducing failures, or if the necessary radius cannot fit. Coupled arcs alone do not solve pad escapes or total skew. |
| **5. Frozen strobe target with feedback** | Start with a **10 mm** strobe reference and a **15 mm** data member, with **±1 mm** tolerance and room to tune. Allow the reference to grow; require the final measured difference to be at most **1 mm**, with legal copper and acceptable P/N skew. With a locked or space-limited reference, require an explicit unmet-constraint result. [6] [9] | Reject if the existing length adjustment already achieves the result, if reference growth violates a design constraint, or if added length harms the electrical budget. Include via delay separately when required. |
| **6. Explicit completion and replay** | Give one net a legal path and enclose another with a hard keepout. Require a partial/failure result, never a complete result, even when routed-object conflict count is zero. Repeat a fixed input **100 times** on each of two supported CPU environments; compare canonical copper and status. If byte reproducibility is required, also require stable identifiers and file hashes. [9] [12] | Reject any proposed replay scheme that changes design semantics, hides a failure, or has unacceptable cost. A fixed seed alone is not the acceptance test. |

The table's numeric limits are **proposed test criteria**. They are not claims that Mars, HyperRoute or KiCad has passed them. Use deterministic input generation, stable ordering and a fixed toolchain for the first comparison. Then vary the toolchain to test portability. Record whether a difference is in copper geometry, status, item identifiers or only serialization.

## Synthesis

**Takeaway:** Start with correctness at the rule boundary, then test geometry, then decide whether the added cost is justified.

Across **correctness**, local width splitting and an independently checked pair transition address specific risks that a general clearance verifier can miss if it receives the wrong rule or geometry. Across **reproducibility**, explicit completion status and stable output are more useful than relying on a seed. Across **resource cost**, the two-owner field may reduce repeated obstacle work, but it consumes grid memory and has quantization limits; measure it against HyperRoute's existing index. [10] [8] [9] [8]

Prioritize the six experiments only where the named mechanism is absent or insufficient in HyperRoute. Require KiCad 10.0.9 checks on the final board and retain failures for review. Do not replace native board access, negotiated congestion, differential-pair support, length adjustment or existing DRC checks merely to match Mars. Mars provides useful mechanisms and counterexamples; the available evidence does not establish that adopting them will improve speed, completion or electrical quality. [4] [16]

## References

1. *api.github.com*. https://api.github.com/repos/machdyne/mars/commits/599bf51df465e65bcdc58751cec004b280740ed7
2. *mars/pyproject.toml at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/pyproject.toml
3. *mars/LICENSE.md at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/LICENSE.md
4. *mars/README.md at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/README.md
5. *mars/docs/design.md at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/docs/design.md
6. *mars/mars/route.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/route.py
7. *mars/docs/job-format.md at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/docs/job-format.md
8. *mars/mars/prep.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/prep.py
9. *mars/core/marscore.c at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/core/marscore.c
10. *mars/mars/job.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/job.py
11. *mars/mars/rules.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/rules.py
12. *mars/mars/board.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/board.py
13. *mars/mars/check.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/check.py
14. *mars/mars/emit.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/emit.py
15. *mars/mars/geom.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/geom.py
16. *mars/tests/test_demo.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/tests/test_demo.py
17. *mars/tests/test_geom.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/tests/test_geom.py
18. *mars/tests/test_rules.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/tests/test_rules.py
19. *mars/examples/gen_demo.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/examples/gen_demo.py
20. *mars/mars/kicad_drc.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/kicad_drc.py
21. *KiCad Command-Line Interface | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/cli/cli.html
22. *PCB Editor | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
23. *PathFinder | Proceedings of the 1995 ACM third international symposium on Field-programmable gate arrays*. https://dl.acm.org/doi/10.1145/201310.201328
24. *GitHub - shapely/shapely: Manipulation and analysis of geometric objects · GitHub*. https://github.com/Shapely/Shapely
25. *KiCad 10.0.9 Release*. https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release/
26. *mars/mars/cli.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/cli.py
27. *mars/tests at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/tree/599bf51df465e65bcdc58751cec004b280740ed7/tests
28. *mars/Makefile at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/Makefile
29. *kicad-source-mirror/kicad/cli/command_pcb_drc.cpp at 10.0.9 · KiCad/kicad-source-mirror · GitHub*. https://github.com/KiCad/kicad-source-mirror/blob/10.0.9/kicad/cli/command_pcb_drc.cpp
30. *mars/mars/sexpr.py at 599bf51df465e65bcdc58751cec004b280740ed7 · machdyne/mars · GitHub*. https://github.com/machdyne/mars/blob/599bf51df465e65bcdc58751cec004b280740ed7/mars/sexpr.py

<!-- Parallel CLI | run_id: trun_a9856c0370424028a045484d5ae3c07d | processor: ultra -->
