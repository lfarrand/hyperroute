# Building a Safer KiCad Router From Field Lessons

## Executive Summary

The useful contribution is a collection of failure cases and recovery procedures, not proof of general routing or electrical-design rules. The lessons concern one **95 x 60 mm, two-layer board**, using KiCad **10.0.8**, KiCAD-MCP-Server **2.9.0**, and Freerouting **2.5.0**. The pinned lessons file, rather than the README, is the starting point for this audit. [28]

- **A Width Is Not Necessarily A Minimum**: Freerouting's automatic pin neckdown can reduce a net-class width; the reported **0.10-0.15 mm** results remain a board-specific observation -> enforce manufacturable minimums separately from preferred widths. [39][28]
- **Eighteen Passes Is Not A Universal Limit**: v2.5.0 has an **8-pass** minimum and a **10-pass** stagnation limit, alongside other stopping conditions -> record the actual termination reason, not just the pass count. [43][37]
- **Incomplete Boards Can Bypass Optimization**: the v2.5.0 optimizer has an incomplete-connection preflight guard, but it can be disabled -> report this stage as skipped, not as an optimization failure. [35]
- **A Newer Router Already Predated The Lessons**: Freerouting **2.6.0 was published November 25, 2026**, before the November 29 workflow snapshot -> reproduce failures on the pinned version and a newer version before designing workarounds.
- **DRC Exit Handling Needs An Explicit Flag**: KiCad documents violation exit code **5** with `--exit-code-violations`; the unconditional nonzero-exit rule is inaccurate -> parse the report and distinguish violations from command failure.
- **Structural Routing Is Promising, Not Yet Proven Here**: the author reports **31 -> 13-15** open connections and later **102 -> 80** vias -> turn this example into an ablation benchmark rather than a universal route-first policy. [28]
- **DC Hotspots Are Not Temperature Predictions**: the companion describes a **0.1 mm** DC grid and an **IPC-2221, 20 C-rise** screening reference, while explicitly excluding a temperature model -> use it to identify bottlenecks, not certify ampacity. [49][24]
- **The Integration Landscape Has Moved**: KiCAD-MCP-Server's newest published release found is **2.10.0, December 3**, while its main branch has **December 22** commits -> distinguish released functionality from current development. [25]

**Evidence classes:** **A** = directly supported by inspected upstream code, official documentation, release notes, or a specifically identified official record; **B** = an author's observation, benchmark, or capability assertion without independent confirmation here; **C** = not established in the material examined. An open issue confirms that a report exists, not automatically that its diagnosis is correct. Source IDs below resolve to URLs, versions/commits, and dates in References. Where a publication or commit date was not obtained, that is stated rather than guessed. The research cutoff is **December 22, 2026**.


## 1. Freerouting: Separate Width Policy, Input Geometry, And Stopping Rules

### The five claims at v2.5.0

| Lesson claim | Evidence class and correction | Relevant input or setting | Source/version/date |
|---|---|---|---|
| Tracks narrow to 0.10-0.15 mm despite a 200 um DSN width | **A: the mechanism; B: these exact dimensions on this board.** `automatic_neckdown` explicitly permits lowering width at static pins when necessary. A net-class width is therefore not, by itself, evidence that all generated segments must retain that width. The author's 199 width errors are a reported outcome, not an independently repeated test. | Net-class/preferred width; pin geometry; `automatic_neckdown`. A separate opt-in `neck_width_um` retries failed connections at a narrower width; 0/absent disables that retry. Do not confuse the two mechanisms. | F1, F2; v2.5.0; W, November 29 snapshot. [39][28] |
| Copper zones are ignored as obstacles | **B as a description of the author's run; not confirmed as a blanket property of v2.5.0.** The source explicitly recognizes `ConductionArea`, identifies plane-connected items, and processes plane-net items before signal items. That contradicts the claim that the router has no plane awareness. It does not prove that this particular KiCad zone geometry survived export/import correctly. | What copper/plane geometry and keepouts actually reach the router matters. The exact failing DSN, its exported zone representation, and its correspondence with the board were not verified. Temporary keepouts are the author's workaround, not proof of the root cause. | F3; v2.5.0. W records the workaround. [43][28] |
| It stops after about 18 passes without improvement | **A: stagnation stopping; B: approximately 18 on this board.** Constants include `STOP_AT_PASS_MINIMUM = 8`, `STAGNATION_PASS_LIMIT = 10`, and `STAGNATION_SCORE_THRESHOLD = 0.5F`. This can explain the observation, but there is no universal 18-pass cap. | `autorouter.maxPasses`, timeout/cancellation, board-history restoration, and score stagnation all matter. `maxPasses = 0` means no configured pass-count limit, not that other termination criteria disappear. | F3, F4, F1; v2.5.0. [43][37][39] |
| One open connection prevents optimization | **A, with an important exception.** `evaluatePreFlightGuards()` returns a bypass reason when `stats.connections.incompleteCount > 0`; the batch loop then skips optimization. Explicitly setting `optimizer.enablePreflightGuards` to false bypasses that guard. | An optimizer setting, not a DSN width or net rule. Disabling a guard is not evidence that optimizing an incomplete board improves completion. | F5; v2.5.0. [35] |
| An entire net can be absent from SES | **B: the named-board observation; A: examine the session writer's conditions rather than treating SES as the original netlist.** The code-level finding is given immediately below. Absence of routed copper in an output session must not be equated with disappearance of the source connectivity requirement. | DSN/source net membership and pin connectivity versus exported routed objects. Check both, not only SES net names. | F6; v2.5.0. W names PWM_RL_HIP among missing routes. [28] |

The table's central distinction is between an input preference, an exported geometry omission, a routing decision, and a termination decision. A router integration should preserve enough artifacts to tell these apart.

**SES source detail, pinned to v2.5.0:**

`writeNetwork` iterates net numbers and calls `writeNet`; `writeNet` opens a `net` scope only when it encounters a `PolylineTrace`, `Via`, or signal-layer `ConductionArea`. It closes that scope only if `headerWritten` is true. Thus nets without those routed items are omitted from `network_out` [61]. This describes the implementation; it does not establish how DSN plane or keepout input is handled. The source contains no DSN input-handling code or statements about planes or keepouts [61].

Source: https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/io/specctra/SesWriter.java. Version: v2.5.0 [61]. Date or commit: not stated in the source [61].

For the narrowing case, issue **#978**, opened **October 12, 2026**, is useful counterevidence against treating `neck_width_um` as a guaranteed floor. Its author reports insertion retries at **75%, 60%, and 50%** of the current width, giving **112, 90, and 75 um** from a 150 um neck. However, the issue material examined did not establish a version, merged fix, or independently confirmed diagnosis. Treat those particulars as **B**, not as a verified v2.5.0 minimum-width contract.

**Developer decision:** retain the DSN, original project rules, imported board, SES, final native board, and termination log for each regression. I could not establish the exact DSN syntax-to-setting mapping used by KiCAD-MCP-Server 2.9.0 for every one of these behaviors; in particular, the supplied 200 um value does not by itself identify which native minimum-width constraints reached Freerouting.

### What changed after 2.5.0

The published newer release found is **2.6.0, November 25, 2026**. Its official notes describe KiCad project minimum-track-width handling and fallbacks, plane filling, clearance/fractured-zone handling, routing between disjoint planes, and a deterministic multilayer BGA/WLCSP escape router. These are **A as release-note changes**, not proof that every failure on this robot controller is fixed.

Its comparison reports clean boards increasing from **63.5% to 90.0%**, fully routed boards from **63.8% to 90.2%**, and average score from **955.3 to 991.7**. It also reports timeouts increasing from **0.3% to 1.2%** and corpus runtime from **6,457.4 s to 13,463.4 s**. These are upstream benchmark results, not independent replications. Do not splice them into the older v2.5.0 release table: that table reports **868/1,157 (75.0%)** for one v2.5.0 completion measure, a different baseline from the newer comparison. The material examined does not resolve that discrepancy. [64]

A later development item, **PR #1267, December 3**, changes optimizer stopping around increased versus normal ripup costs: a below-threshold increased-cost pass should hand over to normal costs rather than terminate immediately. The balanced-preset threshold mentioned is **2.5%**. Its merge status and inclusion in a published release were not established, so it must not be described as a shipped post-2.6 fix.


## 2. KiCad 10: Correct The Parser And State Model First

The strongest direct code checks here are against **10.0.8**, the version used by the workflow, plus the official **10.0.9 release of December 12, 2026**. They do not establish that every detail is identical in every release from 10.0.0 onward. [36][41][42]

| Claimed trap | Verdict | Consequence for a router developer | Source/version/date |
|---|---|---|---|
| `(locked yes)` appears between width and layer | **A, confirmed in the 10.0.8 serializer.** Width is written, then the optional locked field, then layer information. The native parser loops over tokens and switches on their meaning rather than requiring that order. | A fixed-order regex is defective. Parse balanced s-expressions and optional fields; do not unlock protected copper merely to accommodate a parser. | K1, K2; tag 10.0.8; publication date not retrieved. [36][41] |
| `A.Parent.Reference` fails but `A.memberOfFootprint()` works | **A for the documented type distinction; B for the author's particular failed rule.** `Parent` is a unique identifier, not an object whose `Reference` can be dereferenced. Use the documented footprint-membership predicate with its required argument, rather than an empty call. | Test the expression on the relevant item type and verify that the rule actually matches. A syntactically accepted rule is not evidence that its condition selects anything. | K3; 10.0 documentation; W's rule example. [28] |
| DRC always returns nonzero for errors, but still writes JSON | **Incorrect without qualification.** `--exit-code-violations` requests violation exit status; documentation specifies 0 or 5. JSON is a report-format choice. The workflow's report-after-nonzero observation is B; the flag-dependent exit semantics are A. | Request JSON and the flag explicitly. On a violation exit, read the report; on other command failures, do not assume a valid report exists. | K4, K5; 10.0.8 documentation/source. [40][28] |
| Saving the editor can overwrite disk edits | **A for the save-path/state hazard; B for this particular incident.** The inspected save implementation is detailed below. | Use one authoritative writer: edit the live board through its API, or close/reload around offline edits. Do not alternate uncoordinated disk writes and GUI saves. | K6; tag 10.0.8; W. [28] |
| Replacing a footprint loses symbol fields and fails parity | **B as an unconditional replacement rule.** A newly constructed replacement need not inherit all project-specific fields, but loss is not inevitable. The native parity provider supplies a concrete reason to preserve symbol-associated fields, as detailed below. | Transfer identity, symbol linkage, fields, pad-to-net mapping and relevant attributes explicitly, then run schematic parity. Do not copy only reference/value/geometry. | K7; tag 10.0.8; W reports MPN/Manufacturer restoration. [28] |

The failure is mostly at the integration boundary: parsing, ownership, and metadata preservation. More routing sophistication will not repair a board that the integration silently rewrites incorrectly.

**Official rule documentation detail:**

Source: https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html [6]

`memberOfFootprint('${Class:x}')` checks whether an object belongs to a footprint with the named component class. [6] The documentation also describes matching footprints by library identifier or component class. [6] It does not give a `memberOfFootprint()` expression for pads in J17, so one cannot be quoted from this source.

The `Parent` property is a string that returns the parent object's unique identifier; the documentation does not describe it as returning an object. [6] It says footprint children such as pads have the same `Reference` as their parent footprint. [6] Thus `A.Reference == 'J17'` is a candidate expression for matching a pad in J17, based on those documented statements, not an expression quoted from the source. [6]

The source is KiCad 10.0 documentation; no commit or date is stated in the source. [6] These are documentation statements, not implementation evidence.

**Save-path detail, 10.0.8:**

The supplied implementation is KiCad `pcbnew/files.cpp` at ref `10.0.8`; the corpus states no commit or date. [62] Save calls `SaveBoard` with the in-memory `GetBoard()` and the target file path; this shows the save path writes the board object, not a disk-merge operation. [62] The copy-save path also calls `SaveBoard` with `GetBoard()`. [62] The cited code does not establish schematic parity for custom fields or identify custom-rule function paths. [62]

Source: https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/files.cpp [62]

**Parity-provider detail, 10.0.8:**

## Schematic parity custom fields

**Implementation:** The parity checker compares custom fields on each schematic component with PCB footprint fields, excluding reference, value, component class, footprint, and other specified fields. It reports missing or differing fields as schematic-field parity violations. [59]

**Source:** https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/drc/drc_test_provider_schematic_parity.cpp [59] The corpus identifies version 10.0.8 but does not state a commit or date. [59]

The supplied evidence contains no information about save overwriting the in-memory board versus merging from disk, or custom rule function paths.

### Additional traps with direct evidence

The **10.0.9** release lists fixes to **Specctra DSN export pad sizing** and **rule-area export**, pointing to official records **25751** and **25959**. These are particularly relevant to an external autorouter: an export-side geometry problem can look like a routing-engine problem. The release listing confirms that these areas changed; the precise affected pad shapes, scope, and reproductions were not audited here. [42]

The inspected 10.0.8 parser also accepts multiple track fields, including UUID/timestamp and locked state, and rejects a track on a non-copper layer by returning no track. That makes successful file writing a weaker check than successful native loading and object-count verification. [41]

For implementation, add preservation tests for UUIDs, net assignments, stackup/layers, rule areas, existing locked copper, footprint properties, and zone definitions. Rebuild/refill and run native DRC plus `--schematic-parity` before accepting the result. These are recommended acceptance controls, not a claim that each item is a newly discovered KiCad 10 bug. The source does document the parity option, and the workflow's own field-loss incident explains why an ordinary clearance-only DRC is insufficient. [28]

**Developer decision:** make board editing transactional: snapshot, apply a semantic change, load with the target KiCad version, regenerate dependent geometry, check invariants, and only then replace the user's board. I did not verify a full 10.0.0-10.0.9 regression matrix, every IPC mutator's undo behavior, or a comprehensive list of track/via/zone bugs across that release range.


## 3. Structural Routes: Use Topology And Electrical Priority, Then Measure

The robot-controller case is suggestive: locked hand routes reportedly reduce open connections from **31 to 13-15**, and the eventual workflow reduces vias from **102 to 80**. Both are **B**. The record also describes removing optional/DNP circuitry, so the final outcome is not a controlled experiment isolating structural-net selection. [28]

The general idea is not new, but the word "structural" bundles different problems: protecting a scarce crossing corridor, escaping an interior pad, maintaining bus order, and preserving a Kelvin measurement point. Those objectives should not be collapsed into one length-based ranking.

| Selection mechanism | What to route or reserve first | Published or public evidence | Main limitation |
|---|---|---|---|
| **Maximum Planar Subset (MPS)** | Prefer nets with fewer active crossing conflicts; break ties with shorter routing-aware distance. | KiCadRoutingTools documents MPS as its default ordering and describes the greedy conflict rule. **A for the documented algorithm; no isolated speedup or completion gain established here.** | A geometric conflict estimate is not a proof of detailed routability. |
| **Inside-out escape ordering** | Route nets nearer a BGA center before outer nets; non-BGA nets follow. | KRT's documented Inside-Out strategy. **A for the strategy description.** | Package-escape priority is not a universal board-level priority. |
| **Shortest-first net ordering** | Use ascending half-perimeter wirelength as a baseline. | The CU-GR study compares seven orderings using ICCAD'19 circuits, single-threaded. Ascending HPWL gives the fewest vias in its tests. **A for the paper's reported result.** [12] | IC global routing, not a two-layer KiCad detailed-routing trial. |
| **Dynamic topological routing** | Allow pushing, reordering and rerouting to recover from a poor initial order. | Liu and colleagues' package-substrate work starts from shortest-distance ordering and uses dynamic pushing and reordering. **A for the published method.** | Package substrates have different geometric constraints from this PCB. |
| **Electrical-priority routing** | Preserve the sensing topology at the device terminal, before allowing a high-current path to consume that connection point. | TI recommends the VDRAIN Kelvin connection directly to the external MOSFET drain, with a nearby net tie. **A for device-specific guidance, not an automatic selector.** [32] | Requires semantic/device information that a ratsnest alone does not provide. |

The strongest design is a hybrid: electrical constraints define protected connection points, topology identifies scarce corridors, and congestion feedback allows low-priority decisions to be revised. That is an engineering proposal, not a published result for this robot board.

### Quantitative evidence and its boundaries

The CU-GR study uses **six circuits**, each in **5- and 9-layer** versions, and evaluates estimated wirelength, vias, and nets requiring ripup/reroute. The full results compare ordering choices under the same router, rather than comparing unrelated products. Its table reports descending-HPWL ordering increasing vias by **4.90%-6.86%** relative to ascending HPWL, while wirelength changes range from **-0.54% to +0.56%**. This is evidence that ordering can materially affect vias even when wirelength barely moves; it is not evidence that shortest-first will win on a two-layer motor controller. [12]

The package-substrate study provides a different mechanism and test regime:

The paper does not identify Cadence Allegro; its comparison is with BKM, described as the current best-known method, and an industrial tool. [8] [8] [8]

Across nine industrial designs (6,100 nets), the proposed algorithm had 212 failed nets versus BKM's 936, and reduced average wirelength by 13.9% (table averages: 8.76E+03 vs. 1.02E+04 micrometers). [8] [8] The paper reports dynamic pushing reduced failed nets by roughly 75%, and flexible via-staggering by roughly 25%; these are reported results, not per-testcase table measurements. [8] The table gives runtime per testcase, but no aggregate runtime comparison: proposed/BKM seconds are case 1 11.33/2.06, case 2 5.34/1.90, case 3 16.86/13.81, case 4 8.46/6.90, case 5 13.65/2.60, case 6 26.62/9.95, case 7 26.14/5.91, case 8 1.51/15.24, and case 9 110.93/95.17. [8] The algorithm was implemented in C++ and integrated into an industrial package design tool set; the paper does not state a version, commit, or date. [8] Source: https://shenghua-liu.github.io/assets/pdf/papers/dac2008-topologicalrouting.pdf [8]

A PCB-specific global-routing paper supplies another relevant comparison:

The net-ordering method is the Comp-Star decomposition algorithm: it identifies critical components to prioritize, reducing congestion and wire crossover [56]. In the PCB5 example, the component is selected as the component star, and the shortest net from its left-side pads is routed first; 12 adjacent nets can then be routed simultaneously [56]. No numeric reduction values for congestion, crossover, or design-rule violations are stated in the cited text [56][56].

The comparison baseline is routing without the ordering method; the authors say this baseline had random net selection, dispersed endpoints, greater time overhead, reduced routability, and more design-rule violations [56]. Comparison with FreeRouting and Cadence Allegro used their default settings, identical input designs and design rules, and boards selected for separated components to facilitate bus routing [56]. The authors assert their algorithm outperforms those routers on routability, runtime, and violations, but provide no numeric outcomes in these sentences [56].

Implementation: C++ on a single machine with an Intel Core 3.40 GHz CPU and 16 GB RAM [56]. Source: https://www.mdpi.com/2079-9292/12/24/4942 [56][56]. The cited text states no version, commit, or publication date [56][56].

**Recommended experiment:** run the same placed board, rules, locked geometry, zone treatment, time budget and random seeds with no protected routes, length-only ordering, MPS/conflict ordering, and a semantic/topological selector. Measure final native-DRC-clean completion, unconnected pad components, vias, route length, runtime, corridor congestion, and manual cleanup. Report failed cases and seeds, not only the best candidate. For power and Kelvin nets, also measure DC drop and whether the intended sensing endpoints and return paths survive.

A permanent lock should be the final commitment, not the default representation of an early heuristic. The tension is clear: the author's locks protect useful corridors, whereas dynamic topological and negotiated-congestion methods gain flexibility by revisiting previous choices. I found no controlled published result that validates the exact **31 -> 13-15** improvement or automatically identifies the same structural nets on this board.


## 4. Two-Layer Ground And Power: Replace Universal Rules With Constraints

### Four lessons, four different levels of support

| Proposed rule | Evidence-based verdict | Numeric guidance that was actually found | Source/version/date |
|---|---|---|---|
| Every SMD ground pin needs its own placement-planned via | **B as a universal rule.** Planning low-inductance ground access is sensible, but the material examined does not establish a one-via-per-pin requirement. TI recommends multiple vias for low-impedance power/ground connections; exposed-pad thermal-via guidance is not the same as a per-signal-ground-pin rule. | TI motor-driver guidance recommends thermal vias beneath the thermal pad with **20 mil diameter and 8 mil hole**. Those dimensions are application guidance, not a universal SMD ground-via count. | W; P1, SLVA959B, revised October 2021. [28][32] |
| A wide power pour must occupy only one layer | **B as a rule from this layout; contradicted as a universal prohibition.** The author's opposing columns blocked crossings. TI instead explicitly discusses low-impedance interlayer power/ground connections using multiple vias. The right choice depends on current capacity, return paths, and routing channels. | The author's retained B.Cu column is **9.8 mm** wide. That is a design choice, not a standard minimum or maximum. | W; P1. [28][32] |
| A ground tie must be a stub shorter than 10 mm | **B as a script policy; C as a general numeric electrical limit.** Short return and Kelvin connections are supported, but no universal 10 mm boundary was found in the examined vendor guidance or IPC material. | The workflow rejects ground ties **over 10 mm** and uses single-layer routing. TI says to place the Kelvin net tie close to the MOSFET drain, without supplying that 10 mm threshold. | W; P1. [28][32] |
| Thermal spokes on a high-current pad are a hotspot | **Supported as a bottleneck mechanism, not an unconditional failure.** Narrow copper concentrates resistance and current. TI explicitly advises against thermal relief on thermal vias because it constricts heat flow; that does not mean every electrically loaded solder pad must use solid connection. The trade-off includes assembly heating. | The workflow's **30 A** pad warning is B. No universal safe spoke width/current combination was established. TI's no-thermal-relief recommendation specifically concerns thermal vias. | W; P1, revised October 2021. [28][32] |

The actionable distinction is between electrical return access, thermal extraction, and DC current capacity. A via pattern that improves one can still be inadequate for another.

### A vendor measurement is stronger than a layer-count slogan

TI's **AN-1520, revision B, revised April 2013**, reports thermal resistance of **25 C/W** on its high-performance multilayer PCB versus **43.4 C/W** on its two-layer PCB, at **2 W**. It recommends thermal vias connecting the exposed-pad landing area to internal/bottom ground and large top and bottom ground planes. Those results support evaluating the full copper-and-via structure, not prohibiting copper on a second layer. They are package-thermal results, not a 30 A trace qualification. [11]

The same note recommends **0.33 mm** vias where possible and discusses a possible **15%-25%** reduction in junction-to-ambient thermal resistance in the relevant exposed-pad context. Its numerical examples cannot be transferred to an arbitrary motor connector or narrow thermal spoke without their boundary conditions. [11]

Analog Devices' **May 16, 2012** high-power-layout article likewise uses multiple vias and top/bottom copper in a battery-simulator example. It cites an older **IPC-2221** width rule of roughly **10-30 mil per amp for 1 oz copper and a 10 C rise**. That is the article's guideline, not an IPC-2152 result and not a reliable universal scaling rule for wide pours. [1]

### IPC-2152 and what the companion actually establishes

The official IPC source identifies **IPC-2152, Standard for Determining Current Carrying Capacity in Printed Board Design**. I located its official contents document, but did not inspect the complete normative standard or establish a clause giving any of the four proposed universal rules. Consequently, I cannot give an IPC-2152-certified numeric via, stub, layer or spoke limit for this board. **That remains C, not permission to substitute an IPC-2221 calculator.** Source P4 gives the official URL; its publication/revision date was not established in this audit.

The companion's pinned skill document describes copper sheet resistance using **1.72e-8 ohm m**, copper-weight-derived thickness, a **0.1 mm** grid, both copper layers and **25 um** via plating. It explicitly excludes temperature, connectors, solder joints, inner layers, skin effect and AC ripple. Its coarser **0.2 mm** option is claimed to run **4-8 times** faster with voltage drop/loss within about **5%**, while underestimating peaks. These are **B model/accuracy assertions from the author**, not independently validated measurements. [49]

The useful lesson is to analyze the filled copper, including spokes and via transitions, rather than just nominal track width. But a DC sheet-resistance solver predicts electrical loss under its assumptions; it does not establish final temperature. No independent mesh-convergence study, measured current distribution, thermal calibration, or IPC-2152 validation of `current_check.py` was verified. Its own description calls the outputs computed rather than measured and uses an **IPC-2221 outer-layer, 20 C-rise** screening reference. [49][24]

**Developer decision:** expose current/load cases, copper thickness, plating, temperature assumptions, and mesh sensitivity alongside the result. Use hotspots to drive rerouting or widening, and reserve thermal/ampacity sign-off for a model and test appropriate to the actual board.


## 5. Public-Code Changes From November 29 To December 22

The following projects have either dated changes within the requested interval or a creation date within it. "Last commit" is not replaced with a release date or repository creation date when that field was not obtained. Capabilities described only in project documentation are labeled B rather than presented as independently tested.

| Public project | License | Last commit date established | In-window evidence and version/commit | Concrete addition relative to the reviewed workflow |
|---|---|---|---|---|
| **mixelpixx/KiCAD-MCP-Server** | **MIT**. [27] | **2026-12-22**, `7ce2188caaccb16209a495b88ce9b9f5cc55cc65`. [25] | Newest published release found: **v2.10.0, 2026-12-03**, release commit `069e08bf48f44dc8ff648841eb76273d059b7e5d`. The later main-branch work includes live-board pad queries and SWIG-removal work. **A: release/history.** [25] | v2.10.0 adds assembly-variant operations and `check_schematic_legibility`, including overlap/wire-through-text checks. These are additions beyond the workflow's pinned 2.9.0 dependency. **A: release notes.** |
| **halbritt/kicad-route** | **MIT**. [44] | **2026-12-22**; latest SHA not extracted. [22] | December 22 history includes acute-bend cleanup, preserving branch contacts, copper-net preservation through save/refill, and redundant-via-loop removal. **A: dated history.** [22] | A separately graded candidate-board workflow: isolated copies, unchanged source rules, and preservation checks for outline, stackup, footprints, zones and existing copper. This is a stronger explicit acceptance contract than a route-and-DRC script. **B: repository-described capability; implementation not independently exercised.** |
| **TommyHolt/trouting** | **MIT**. [51] | **2026-12-17**, `f50ea5e500d20b94543009ae3616775456657c9c`. [21] | In-window v0.5.0/v0.5.1 history includes KiCad 11 IPC support, custom `.kicad_dru` handling, plane-layer costs and benchmark updates. **A: history.** [21] | An integrated negotiated-congestion router with predicted zone fills, pour stitching and thermal-relief checks, rather than the workflow's Freerouting-plus-repair sequence. **B: documented capability and self-benchmarks.** |
| **robdobsn/KicadSanity** | **MIT**. [55] | **Not established**; do not mistake its **2026-12-13 creation date** for the last commit. [55] | New public KiCad 10 consistency-check/safe-fix project in the requested interval. **A: repository metadata; B: stated checking scope.** [55] | Project-and-library consistency checking/safe fixes, a broader consistency focus than this board-specific routing workflow. Exact incremental rule coverage and latest commit remain unverified. **B/C.** |
| **oaslananka/kicad-mcp-pro** | Changelog states **AGPL-3.0-only for new project-authored distributions**, preserving historical MIT grants. Do not label the entire current distribution simply MIT. [50] | **Not established**; latest changelog entry examined is not a last-commit timestamp. | **v4.32.3, 2026-12-19**, associated entry references `a845ce79d2f73dbc68f349db9a1a8c61374c78f8`. In-window entries include workspace-confinement and read-only acceptance changes. **A: changelog statement; packaging scope needs care.** [50] | A semantic EDA intermediate representation with parsing, lint and diff exposed through MCP, rather than only board-specific scripts. **B: changelog-described capability.** [50] |

The most immediately reusable ideas are independent grading, explicit preservation contracts, and topology/congestion-aware routing. The table does not establish a head-to-head quality ranking, and the two missing last-commit dates remain genuine gaps.

### A relevant DC-analysis change is a proposal, not a confirmed shipped feature

KiCAD-MCP-Server **PR #605** was created **November 30** and closed **December 19**. It describes `analyze_copper_resistance`: rasterize copper, connect layers through vias/plated holes, solve a Laplace system, and report resistance, voltage drop and loss, including neckdowns and thermal spokes. It also proposes `check_track_widths`. The record examined says closed; it does not establish that the PR was merged or included in v2.10.0. **B for the proposed implementation and tests; C for release inclusion.** [53]

That distinction matters because the workflow already has current-checking material. A second tool is not automatically a new capability merely because it uses MCP; its additional value would have to come from verified integration, model fidelity, inputs or acceptance tests. The companion itself predates the requested update window: its history includes a **November 28** initial commit, so it is not counted as a newly appearing December project. [20]

**Developer decision:** inspect licenses and pin code, not just package names. For the projects above, dated activity is stronger evidence than a roundup article; self-reported completion rates are not interchangeable with independent native-DRC validation.


## Synthesis

The approaches differ along at least three important dimensions: **when they intervene**, **what they optimize**, and **what can invalidate their result**.

| Approach | Intervention and scope | Evidence or success measure | Principal trade-off |
|---|---|---|---|
| Workflow structural routes | Protect selected geometry before general routing. | One author's board, 31 -> 13-15 open connections; eventual via reduction. [28] | Protects a good decision but can permanently preserve a bad one. |
| KRT MPS ordering | Choose the next net using crossing-conflict structure. | Public documented greedy ordering; isolated gain not established here. | Cheap prioritization, but only an approximation to detailed geometric feasibility. |
| Dynamic/congestion-aware routing | Revise routes as other nets compete for space. | Published substrate method and Trouting's documented negotiated congestion. | Greater flexibility; results still depend on geometric/rule fidelity and runtime. |
| Independent candidate grading | Reject unacceptable output after routing. | Native DRC, parity and preservation checks described by kicad-route. | Detects bad candidates; does not itself discover a better route. |
| DC copper analysis | Evaluate current distribution after geometry exists. | Author-described electrical model, explicitly no temperature model. [49] | Reveals electrical bottlenecks, but cannot alone establish thermal safety. |

The non-obvious tension is that **locking improves local predictability while negotiated congestion improves global reversibility**. A useful router can support both: hard electrical constraints, softer corridor reservations, and revocable geometric preferences. That is a proposed architecture, not a measured result from the repository.

A second tension is that better completion may increase runtime or hide weaker constraints. Freerouting's 2.6.0 release comparison reports both better completion and longer corpus runtime; kicad-route's preservation contract addresses the separate risk of apparently improving a result by changing the problem. Treat routing quality, contract preservation and electrical validity as separate acceptance axes.

### Findings ranked by value for a router developer

| Priority | Finding and action | Evidence class | Largest uncertainty |
|---|---|---|---|
| **1** | Build a semantic, transactional editing layer before improving routing heuristics; field-order regexes demonstrably miss valid locked-track syntax. [36][41] | **A** | Coverage of all 10.0.x syntax and future file versions. |
| **2** | Grade native-board output against preserved rules and schematic parity, independently of the backend's success flag. | **A** for KiCad parity; **B** for the comparative grading implementation | Whether every invariant is actually enforced by each integration. |
| **3** | Separate preferred widths from hard manufacturable/current limits; automatic neckdown is real. [39] | **A** mechanism; **B** exact board outcome | Which minimum-width constraints survived this specific export/import path. |
| **4** | Benchmark structural-net selection using MPS/topology and semantic criticality, not only longest-first or shortest-first. [32] | **A** component methods; proposed combination | No controlled result identifies the optimal structural subset for this board. |
| **5** | Preserve and explain incomplete connections and optimizer bypasses instead of hiding them behind pass counts or SES parsing. [35][37] | **A** | Exact missing-net artifact and its exporter/integrator contribution. |
| **6** | Retest before building a workaround around old behavior: v2.6.0 predates the workflow freeze. | **A** release facts | Whether any specific robot-board failure is fixed. |
| **7** | Analyze filled power copper and via transitions, but never relabel the companion's DC/IPC-2221 screen as IPC-2152 thermal validation. [49][24] | **B** model claims; **C** thermal validation | Measurement correlation and sensitivity of hotspot peaks to mesh and fabrication assumptions. |
| **8** | Treat one-via-per-pin, one-power-layer, and 10 mm ground ties as contextual heuristics, not universal design rules. [28][32] | **B** heuristics; **C** universal numeric limits | Device-specific EMI, return-current and thermal requirements. |
| **9** | Track release, branch, PR and license separately when borrowing newer code. v2.10.0, December main-branch changes, and closed PR #605 are different evidence. [25][53] | **A** metadata; **C** unverified merge/release inclusion | Exact adoption status and license scope of individual modules. |

**What remains unverified:** a reproduction of the original board results; the original failing DSN/SES pair and every DSN-to-MCP setting mapping; a confirmed fix for issue #978; merge/release status of optimizer PR #1267 and analysis PR #605; behavior across every KiCad release from 10.0.0 to 10.0.9; complete normative IPC-2152 numeric limits for this layout; independent electrical/thermal validation of the companion; and the latest commit dates for KicadSanity and kicad-mcp-pro. None of these gaps should be read as evidence that the relevant feature or fix does not exist.


## References

Dates below are publication/commit dates where established. Otherwise the source is identified by its pinned version and was examined for this **December 22, 2026** report; an examination date is not a release date.

### Workflow and companion

- **W - Pinned lessons and implementation context:** https://github.com/hminhphi/kicad-pcb-workflow/blob/7d457ccd2f8246f9cb9e9ef71db79e9de0bae45d/skills/pcb-design-workflow/references/lessons.md - commit `7d457ccd2f8246f9cb9e9ef71db79e9de0bae45d`, November 29, 2026 snapshot. [28]
- **Workflow routing skill:** https://github.com/hminhphi/kicad-pcb-workflow/blob/main/skills/pcb-routing/SKILL.md - unchanged snapshot context; the numerical workflow outcomes cited are author observations.
- **Power companion model:** https://github.com/hminhphi/kicad-power/blob/12bd2987/skills/pcb-current-check/SKILL.md - commit `12bd2987`; that commit's date not established. [49]
- **Power companion history/license:** https://github.com/hminhphi/kicad-power/commits/main/ and https://github.com/hminhphi/kicad-power/blob/12bd2987/LICENSE - November 28 initial-history entry; MIT. [20][48]

### Freerouting

- **F1 - Width/settings:** https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/settings/RouterSettings.java - tag v2.5.0; tag publication date not established. [39]
- **F2 - Narrower-than-neck report:** https://github.com/freerouting/freerouting/issues/978 - opened October 12, 2026; affected version not established.
- **F3 - Batch routing:** https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/autoroute/pipeline/BatchAutorouter.java - tag v2.5.0; publication date not established. [43]
- **F4 - Stopping loop:** https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/autoroute/pipeline/AutorouteBatchLoop.java - tag v2.5.0; publication date not established. [37]
- **F5 - Optimizer guard:** https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/autoroute/pipeline/BatchOptimizer.java - tag v2.5.0; publication date not established. [35]
- **F6 - SES export:** https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/io/specctra/SesWriter.java - tag v2.5.0; publication date not established. [61]
- **Release comparisons:** https://github.com/freerouting/freerouting/releases/tag/v2.5.0 and https://github.com/freerouting/freerouting/releases/tag/v2.6.0 - v2.6.0 published November 25, 2026; v2.5.0 publication date not established here. [64]
- **Optimizer development:** https://github.com/freerouting/freerouting/pull/1267 - December 3, 2026; merge/shipped version not established. [17]

### KiCad

- **K1 - Serializer:** https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.cpp - tag 10.0.8; publication date not established. [36]
- **K2 - Parser:** https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr_parser.cpp - tag 10.0.8; publication date not established. [41]
- **K3 - Rule documentation:** https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html - 10.0 documentation; revision date not established.
- **K4 - CLI documentation:** https://docs.kicad.org/10.0/en/cli/cli.html - documentation based on 10.0.8, revision `8acc7624`; revision date not established. [10]
- **K5 - DRC command implementation:** https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/kicad/cli/command_pcb_drc.cpp - tag 10.0.8; publication date not established. [40]
- **K6 - Save implementation:** https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/files.cpp - tag 10.0.8; publication date not established. [62]
- **K7 - Parity implementation:** https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/drc/drc_test_provider_schematic_parity.cpp - tag 10.0.8; publication date not established. [59]
- **10.0.9 changes:** https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release - December 12, 2026; linked export records https://gitlab.com/kicad/code/kicad/-/work_items/25751 and https://gitlab.com/kicad/code/kicad/-/issues/25959. [42]

### Ordering and physical-design evidence

- **KRT net ordering:** https://github.com/drandyhaas/KiCadRoutingTools/blob/main/docs/net-ordering.md - main as examined; exact commit/date not established. [7]
- **Bianco et al., The Effects of Net Ordering in Global Routing:** https://sbmicro.org.br/sforum-eventos/sforum2020/The%20Effects%20of%20Net%20Ordering%20in%20Global%20Routing.pdf - 2020 symposium paper; conference August 26-28. [12]
- **Liu et al., Topological Routing to Maximize Routability for Package Substrate:** https://shenghua-liu.github.io/assets/pdf/papers/dac2008-topologicalrouting.pdf - 2008 paper. [8]
- **A Novel Global Routing Algorithm for Printed Circuit Boards Based on Triangular Grid:** https://www.mdpi.com/2079-9292/12/24/4942 - Electronics 12(24), article 4942; source publication details in the cited paper.
- **P1 - TI motor-driver layout:** https://www.ti.com/lit/an/slva959b/slva959b.pdf - SLVA959B, November 2018, revised October 2021. [32]
- **P2 - TI exposed-pad thermal study:** https://www.ti.com/lit/an/snva183b/snva183b.pdf - AN-1520/SNVA183B, September 2006, revised April 2013. [11]
- **P3 - Analog Devices high-power layout:** https://www.analog.com/en/resources/technical-articles/layout-considerations-for-highpower-circuits.html - May 16, 2012. [1]
- **P4 - IPC-2152 official contents:** https://www.electronics.org/TOC/IPC-2152.pdf - full normative text and revision date not verified in this audit.

### Newer public-code projects and changes

- **KiCAD-MCP-Server:** https://github.com/mixelpixx/KiCAD-MCP-Server ; release https://github.com/mixelpixx/KiCAD-MCP-Server/releases/tag/v2.10.0 ; history https://github.com/mixelpixx/KiCAD-MCP-Server/commits/main/ - MIT; release December 3, latest observed commit December 22, 2026. [27][25]
- **DC-analysis proposal:** https://github.com/mixelpixx/KiCAD-MCP-Server/pull/605 - created November 30, closed December 19, 2026; merge/release inclusion not established. [53]
- **kicad-route:** https://github.com/halbritt/kicad-route ; history https://github.com/halbritt/kicad-route/commits/main/ ; license https://github.com/halbritt/kicad-route/blob/main/LICENSE - MIT; December 22, 2026 latest observed history. [44][22]
- **Trouting:** https://github.com/TommyHolt/trouting ; history https://github.com/TommyHolt/trouting/commits/main/ ; license https://github.com/TommyHolt/trouting/blob/main/LICENSE - MIT; latest observed commit December 17, 2026. [51][21]
- **KicadSanity:** https://github.com/robdobsn/KicadSanity - MIT; created December 13, 2026; latest commit date not established. [55]
- **KiCad MCP Pro:** https://github.com/oaslananka/kicad-mcp-pro/blob/main/CHANGELOG.md - v4.32.3 entry December 19, 2026; AGPL-3.0-only distribution statement with historical MIT grants preserved; latest commit date not established. [50]

## References

1. *Layout Considerations for High-Power Circuits | Analog Devices*. http://analog.com/en/resources/technical-articles/layout-considerations-for-highpower-circuits.html
2. *GitHub - hminhphi/kicad-power at 12bd2987d01d7bef9e8dcd7c3278f41fb1554d87 · GitHub*. https://github.com/hminhphi/kicad-power/tree/12bd2987
3. *Releases · mixelpixx/KiCAD-MCP-Server · GitHub*. https://github.com/mixelpixx/KiCAD-MCP-Server/releases
4. *Traces narrower than neck_width_um after the necked retry · Issue #978 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/issues/978
5. *Release v2.10.0 · mixelpixx/KiCAD-MCP-Server*. https://github.com/mixelpixx/KiCAD-MCP-Server/releases/tag/v2.10.0
6. *PCB Editor | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
7. *KiCadRoutingTools/docs/net-ordering.md at main · drandyhaas/KiCadRoutingTools · GitHub*. https://github.com/drandyhaas/KiCadRoutingTools/blob/main/docs/net-ordering.md
8. *Topological Routing to Maximize Routability for Package Substrate*. https://shenghua-liu.github.io/assets/pdf/papers/dac2008-topologicalrouting.pdf
9. *GitHub - hminhphi/kicad-pcb-workflow: Agent skills (Claude Code, Codex, OpenCode, Antigravity) for PCB design with KiCad + the KiCad MCP server: workflow, scripts, self-routing, verification, current check, fab export, lessons learned · GitHub*. https://github.com/hminhphi/kicad-pcb-workflow
10. *KiCad Command-Line Interface | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/cli/cli.html
11. *AN-1520 A Guide to Board Layout for Best Thermal Resistance for Exposed Packages (Rev. B)*. https://www.ti.com/lit/an/snva183b/snva183b.pdf
12. *The Effects of Net Ordering in Global Routing*. https://sbmicro.org.br/sforum-eventos/sforum2020/The%20Effects%20of%20Net%20Ordering%20in%20Global%20Routing.pdf
13. *GitHub - TommyHolt/trouting: Autorouter for KiCad PCBs: routes all nets at once (negotiated congestion), stitches GND pours, checks the result with KiCad's DRC · GitHub*. https://github.com/TommyHolt/trouting
14. *Release Freerouting v2.6.0 · freerouting/freerouting*. https://github.com/freerouting/freerouting/releases/tag/v2.6.0
15. *GitHub - halbritt/kicad-route: Agent-driven KiCad PCB routing (KRT, Freerouting) graded by KiCad's own DRC · GitHub*. https://github.com/halbritt/kicad-route
16. *kicad-pcb-workflow/skills/pcb-routing/SKILL.md at main · hminhphi/kicad-pcb-workflow · GitHub*. https://github.com/hminhphi/kicad-pcb-workflow/blob/main/skills/pcb-routing/SKILL.md
17. *fix(optimizer): judge the threshold on normal ripup costs and stop cycling without gain · freerouting/freerouting#1267*. https://github.com/freerouting/freerouting/pull/1267
18. *kicad-pcb-workflow/skills/pcb-design-workflow/scripts at 7d457ccd2f8246f9cb9e9ef71db79e9de0bae45d · hminhphi/kicad-pcb-workflow · GitHub*. https://github.com/hminhphi/kicad-pcb-workflow/tree/7d457ccd2f8246f9cb9e9ef71db79e9de0bae45d/skills/pcb-design-workflow/scripts
19. *KiCad MCP comparison — 7 servers, source code and tests | pcbkit*. https://pcbkit.com/notes/kicad-mcp-comparison/
20. *Commits · hminhphi/kicad-power · GitHub*. https://github.com/hminhphi/kicad-power/commits/main/
21. *Commits · TommyHolt/trouting · GitHub*. https://github.com/TommyHolt/trouting/commits/main/
22. *Commits · halbritt/kicad-route · GitHub*. https://github.com/halbritt/kicad-route/commits/main/
23. *freerouting/src/main/java/app/freerouting/autoroute at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/tree/v2.5.0/src/main/java/app/freerouting/autoroute
24. *GitHub - hminhphi/kicad-power: Agent skill (Claude Code, Codex, OpenCode, Antigravity): DC current / IR-drop check of KiCad power copper · GitHub*. https://github.com/hminhphi/kicad-power
25. *Commits · mixelpixx/KiCAD-MCP-Server · GitHub*. https://github.com/mixelpixx/KiCAD-MCP-Server/commits/main/
26. *Releases · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/releases
27. *GitHub - mixelpixx/KiCAD-MCP-Server: KiCAD MCP is a Model Context Protocol (MCP) implementation that enables Large Language Models (LLMs) like Claude to directly interact with KiCAD for printed circuit board design. · GitHub*. https://github.com/mixelpixx/KiCAD-MCP-Server
28. *kicad-pcb-workflow/skills/pcb-design-workflow/references/lessons.md at 7d457ccd2f8246f9cb9e9ef71db79e9de0bae45d · hminhphi/kicad-pcb-workflow · GitHub*. https://github.com/hminhphi/kicad-pcb-workflow/blob/7d457ccd2f8246f9cb9e9ef71db79e9de0bae45d/skills/pcb-design-workflow/references/lessons.md
29. *PCB Layout Guidelines for Dialog PMICs AN-PM-010*. https://www.renesas.com/en/document/apn/pcb-layout-guidelines-dialog-pmics-pm-010
30. *Board File Format | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/file-formats/sexpr-pcb/
31. *kicad/cli/command_pcb_drc.cpp · 10.0.8 · KiCad / KiCad Source Code / kicad · GitLab*. https://gitlab.com/kicad/code/kicad/-/blob/10.0.8/kicad/cli/command_pcb_drc.cpp
32. *Best Practices for Board Layout of Motor Drivers (Rev. B)*. https://www.ti.com/lit/an/slva959b/slva959b.pdf
33. *kicad-power/skills/pcb-current-check at 12bd2987d01d7bef9e8dcd7c3278f41fb1554d87 · hminhphi/kicad-power · GitHub*. https://github.com/hminhphi/kicad-power/tree/12bd2987/skills/pcb-current-check
34. *freerouting/src/main/java/app/freerouting/io at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/tree/v2.5.0/src/main/java/app/freerouting/io
35. *freerouting/src/main/java/app/freerouting/autoroute/pipeline/BatchOptimizer.java at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/autoroute/pipeline/BatchOptimizer.java
36. *kicad-source-mirror/pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.cpp at 10.0.8 · KiCad/kicad-source-mirror · GitHub*. https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.cpp
37. *freerouting/src/main/java/app/freerouting/autoroute/pipeline/AutorouteBatchLoop.java at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/autoroute/pipeline/AutorouteBatchLoop.java
38. *kicad-source-mirror/pcbnew/footprint.cpp at 10.0.8 · KiCad/kicad-source-mirror · GitHub*. https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/footprint.cpp
39. *freerouting/src/main/java/app/freerouting/settings/RouterSettings.java at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/settings/RouterSettings.java
40. *kicad-source-mirror/kicad/cli/command_pcb_drc.cpp at 10.0.8 · KiCad/kicad-source-mirror · GitHub*. https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/kicad/cli/command_pcb_drc.cpp
41. *kicad-source-mirror/pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr_parser.cpp at 10.0.8 · KiCad/kicad-source-mirror · GitHub*. https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr_parser.cpp
42. *KiCad 10.0.9 Release*. https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release
43. *freerouting/src/main/java/app/freerouting/autoroute/pipeline/BatchAutorouter.java at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/autoroute/pipeline/BatchAutorouter.java
44. *kicad-route/LICENSE at main · halbritt/kicad-route · GitHub*. https://github.com/halbritt/kicad-route/blob/main/LICENSE
45. *kicad-power/skills/pcb-current-check/scripts at 12bd2987d01d7bef9e8dcd7c3278f41fb1554d87 · hminhphi/kicad-power · GitHub*. https://github.com/hminhphi/kicad-power/tree/12bd2987/skills/pcb-current-check/scripts
46. *freerouting/src/main/java/app/freerouting/settings/OptimizerSettings.java at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/settings/OptimizerSettings.java
47. *freerouting/src/main/java/app/freerouting/autoroute/path at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/tree/v2.5.0/src/main/java/app/freerouting/autoroute/path
48. *kicad-power/LICENSE at 12bd2987d01d7bef9e8dcd7c3278f41fb1554d87 · hminhphi/kicad-power · GitHub*. https://github.com/hminhphi/kicad-power/blob/12bd2987/LICENSE
49. *kicad-power/skills/pcb-current-check/SKILL.md at 12bd2987d01d7bef9e8dcd7c3278f41fb1554d87 · hminhphi/kicad-power · GitHub*. https://github.com/hminhphi/kicad-power/blob/12bd2987/skills/pcb-current-check/SKILL.md
50. *oaslananka/kicad-mcp-pro/CHANGELOG.md*. https://github.com/oaslananka/kicad-mcp-pro/blob/main/CHANGELOG.md
51. *trouting/LICENSE at main · TommyHolt/trouting · GitHub*. https://github.com/TommyHolt/trouting/blob/main/LICENSE
52. *freerouting/src/main/java/app/freerouting/io/specctra at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/tree/v2.5.0/src/main/java/app/freerouting/io/specctra
53. *New tools: analyze_copper_resistance, check_track_widths · mixelpixx/KiCAD-MCP-Server#605*. https://github.com/mixelpixx/KiCAD-MCP-Server/pull/605
54. *GitHub - jvanderberg/kicad-skills: Claude Code skills and tools for designing, reviewing and sourcing KiCad PCBs (hobby boards, JLCPCB) · GitHub*. https://github.com/jvanderberg/kicad-skills
55. *GitHub - robdobsn/KicadSanity: Consistency checks and safe fixes for KiCad 10 projects and libraries · GitHub*. https://github.com/robdobsn/KicadSanity
56. *A Novel Global Routing Algorithm for Printed Circuit Boards Based on Triangular Grid*. https://www.mdpi.com/2079-9292/12/24/4942
57. *KiCad MCP source code and tests | pcbkit*. https://pcbkit.com/kicad-mcp/source/
58. *freerouting/src/main/java/app/freerouting/io/specctra/parser at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/tree/v2.5.0/src/main/java/app/freerouting/io/specctra/parser
59. *kicad-source-mirror/pcbnew/drc/drc_test_provider_schematic_parity.cpp at 10.0.8 · KiCad/kicad-source-mirror · GitHub*. https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/drc/drc_test_provider_schematic_parity.cpp
60. *GitHub - oaslananka/kicad-mcp-pro: MCP server for KiCad, connecting AI agents to schematic and PCB workflows, ERC/DRC validation, DFM checks, BOM analysis, and manufacturing preparation—with controlled edits and human-gated release workflows. · GitHub*. https://github.com/oaslananka/kicad-mcp-pro
61. *freerouting/src/main/java/app/freerouting/io/specctra/SesWriter.java at v2.5.0 · freerouting/freerouting · GitHub*. https://github.com/freerouting/freerouting/blob/v2.5.0/src/main/java/app/freerouting/io/specctra/SesWriter.java
62. *kicad-source-mirror/pcbnew/files.cpp at 10.0.8 · KiCad/kicad-source-mirror · GitHub*. https://github.com/KiCad/kicad-source-mirror/blob/10.0.8/pcbnew/files.cpp
63. *GitHub - santanu-p/kicad-agent: End-to-end KiCad MCP server + skills bundle for AI agents — spec → schematic → PCB → simulation → autorouting → visual verification → 3D enclosure → manufacturing package. 143 tools, zero dependencies, headless by design, fail-closed gates. Run with npx -y github:santanu-p/kicad-agent. · GitHub*. https://github.com/santanu-p/kicad-agent
64. *Release Freerouting v2.5.0 · freerouting/freerouting*. https://github.com/freerouting/freerouting/releases/tag/v2.5.0
