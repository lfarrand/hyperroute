# Backplane: Technical and Clean-Room Engineering Assessment

**Assessment date: 27 December 2026.** This report concerns BackplaneWorks/Backplane. Unless otherwise dated, linked mutable repository material was observed at the assessment date; that is not necessarily its publication date. Project descriptions and self-reported results are identified as such. Engineering recommendations and cost estimates are judgments, not claims about Backplane.

## Executive Summary

- **Product boundary:** Backplane is an agent-oriented CAD workspace with deterministic viewers and a local hub. It is not evidence of a wholly deterministic, agent-free PCB toolkit. The proposed C++20/Python system is a separate scope. Project overview [7]
- **Version risk:** The fork describes a **KiCad 10.0.6** stable lineage, but its published **10.99.0-bp.17.3** package uses an upstream development revision. Compatibility with stock **10.0.9** has not been established; test the exact target. Fork; bp.17.3 release, 17 December [30] [25]
- **Fast-moving releases:** The latest stable Backplane release located was **0.17.3 on 21 December**; the **26 December 0.17.4 nightly** was a prerelease. Pin source, binaries and fixtures. Stable release; nightly [24] [27]
- **Layered licensing:** Core Backplane is **MIT**, the KiCad fork is predominantly **GPL-3.0-or-later**, and libraries, models and bundled dependencies have their own terms. Some custom library material has no separately selected general public license. Core license; fork terms; library attribution [3] [5] [6]
- **Local does not automatically mean offline:** The hub and KiCad processes can be local, while agent providers and supplier-data workflows may rely on external services. Make networking opt-in and exclude model-generated edits from the proposed core algorithms. Architecture; management [7] [31]
- **Verification has limits:** Backplane runs KiCad DRC/ERC around saved edits and reports an experimental Gerber-to-netlist witness. The latter has a bounded proof and modeling scope; it is not full DRC, impedance, stackup or fabrication sign-off. Edit checks; Gerber benchmark [12] [19] [19]
- **Simulation exists, but scope matters:** The fork release claims **openEMS FDTD on CPU or OpenCL GPU** and IPC access; Backplane also documents KiCad/ngspice circuit simulation. Those facts alone do not establish a complete validated SI/PI/thermal sign-off workflow. Fork release; simulation guide [25] [29]
- **Safety is conditional:** Snapshots, dirty-buffer protection, approval gates and rollback are useful, but the agent sandbox defaults to **Off** and some effects lie outside transaction rollback. A timeout can leave an unknown mutation outcome. Sandbox; edit guide [17] [12] [32]
- **Benchmarks are bounded:** Project PRs report substantial fixture-specific speedups; a third-party exercise reports two successful Backplane runs. Single runs, different agents and incomplete manufacturing validation prevent general superiority or reliability conclusions. Placement PR, 25 December; third-party exercise [21] [15] [15]

## Provenance, Releases, and Licensing

**Takeaway: an active public project spans separate code, fork and asset license boundaries.** The BackplaneWorks organization lists Backplane, KiStack, the KiCad fork, an enterprise repository and a companion library. The core MIT license names **i2cjak** in its 2026 copyright notice, and that account authored releases and changes. This does not establish a legal identity, sole ownership or a complete current maintainer roster. [2] [3] [24]

Dated public releases show stable **0.17.1 on 11 December**, **0.17.2 on 16 December** and **0.17.3 on 21 December**, followed by multiple nightlies including **26 December**. The main-branch history shows activity on 27 December; some sampled commits identify i2cjak and an AI co-author. These are examples, not an exhaustive changelog or a forecast of future cadence. [33] [34] [24] [27] [35]

| Component | Publicly stated license or status | Distribution implication |
|---|---|---|
| Backplane core | MIT | Preserve the required copyright and permission notices for covered material. |
| KiCad fork | Majority GPL-3.0-or-later; other third-party code also present | Review the combined binary and source obligations separately; the fork is not MIT. |
| KiCad Blood | Experimental port, GPL-3.0-or-later | Its license and maturity differ from the hub’s. |
| Release dependencies | Component-specific notices | Listed examples include GPUI Apache-2.0, OpenCascade LGPL-2.1 with exception, Bun and its components under MIT/LGPL terms, and a voice model under MIT. Check the exact archive. |
| Companion library | Mixed provenance | Some generated assets and STEP models retain CC BY-SA 4.0 with KiCad’s design-use exception; custom material and artwork require individual rights review. |

The third-party notice inventory describes release-time notice generation. It is not a blanket license for all assets or legal advice. [4] [5] [6]

## Architecture and Local Execution

**Takeaway: a Rust hub supervises local processes and clients; it is not a single embedded C++ PCB kernel.** The host manifest lists workspace crates for bundled resources, platform services, KiCad core, profiling and placement. The GPUI manifest identifies the Rust desktop client. The native STEP helper is C++/OpenCascade; Python and other scripts also occur in the repository. [8] [9] [7]

The layout documentation describes HTTP and authenticated WebSocket interfaces, an event store, agent processes, watchers, desktop and mobile clients. The hub API describes RPC and change propagation. Files and caches are important; the evidence reviewed does not establish a universal production SQL database, so a database mentioned in a proposal should not be assumed implemented. The order server is explicitly described as private. [7] [36]

Browser status is inconsistent across documentation: the main README describes browser access, whereas an architecture note says there is no web client in the tree; a web directory and web-client source are nevertheless visible. Test the chosen release rather than asserting either description universally. An embedded Chromium pane is distinct from a remote browser client. [37] [38] [39] [40]

For KiCad, the IPC design describes one headless `kicad-cli api-server` per project, using nng and protobuf, with a maximum of two reused servers. When the project is open in a live editor, the hub can route IPC there. Some reads use an explicitly reported file fallback; interactive commands can be unavailable headlessly. Watchers surface external changes and conflicts rather than blindly reloading a dirty editor. An IPC disconnect can leave the preceding write’s outcome unknown. [10] [11] [41] [42] [32]

The STEP mesher uses native **OpenCascade 7.9.2**, per-solid parallelism, adaptive refinement, caching, streamed output and a **600,000-triangle** fitting threshold. The observed host board router is CPU-based; distinguish graphics rendering and the fork’s GPU-capable simulation from a GPU PCB autorouter. [14] [25]

## KiCad Integration and Engineering Workflows

**Takeaway: negotiate exact runtime and file capabilities rather than assuming that “KiCad 10” denotes one interchangeable format.** The fork README describes a 10.0.6 stable lineage. The bp.17.3 release, dated **17 December**, instead identifies upstream development revision `261e1b10f3e24282078273705a289f0c57aa6fd9` and KiCad 10.0.6 libraries. Its packages cover Linux and Windows x86-64 and Apple silicon on macOS 26 or later; the release points macOS 15 users to an older package. The installer source pins a Windows bp.17.3 artifact and checksum; that does not prove every platform or later build uses the same artifact. [30] [25] [28]

The separate KiCad Blood repository uses **bp.17.4** as a comparison reference, but that is not itself a dated public release of the ordinary fork. The newest dated ordinary fork release located was bp.17.3; its definitive latest status remains unverified. Blood is an experimental GPL port: its own README marks DRC, routing and desktop editing partial and recommends regular KiCad for production and fab checks. [20]

The fork IPC contract covers native `.kicad_pro`, `.kicad_pcb`, `.kicad_sch` and footprint documents. Board and schematic handlers share protobuf APIs with the desktop; headless ERC/DRC is run through the CLI rather than as an IPC command. Stackup updates are explicitly unavailable in the cited backport. High-level edit operations combine reading, editing, saving and checks; schematic-plan preflight and a **1.27 mm** plan grid are separately documented. [11] [12] [43]

A downgrade PR reports fixes for footprint rectangle/text-box corners, ordering and target generator metadata. Its **10.0.7** example produced a byte-identical round trip after the fix; that is neither a universal losslessness guarantee nor a **10.0.9** test. The proposed toolkit should produce explicit feature-loss reports and test semantic round trips with the exact installed target. [23]

Placement and routing combine deterministic calculations with agent-directed work. The host implements a grid router using board geometry and clearances; the fork also has routing and zone-fill patches. Its floorplanner can propose groups and corridors, but only a person approves them for routing. Approval is not electrical sign-off. The toolkit can retain user-authored constraints and explicit approval without letting an LLM generate or mutate copper. [13]

The management panels expose BOM groups, missing manufacturer part numbers, checks and supplier-related information; some stock and lifecycle information requires external services. Design review separates deterministic DRC/ERC and fabrication-output comparisons from agent-judged datasheet review. KiCad/ngspice simulation is documented, and the fork release claims openEMS CPU/OpenCL simulation and IPC exposure. Neither claim establishes validated coverage of every SI, PI, thermal, DFM or mechanical requirement. STEP visualization and mechanical export should likewise not be mistaken for a complete mechanical clearance sign-off. [31] [18] [29] [25]

## Safety, Benchmarks, and Known Limits

**Takeaway: safeguards are useful, but neither arbitrary agent edits nor benchmark passes are automatically safe or complete.** The edit guide describes before/after saved-file DRC or ERC, readback and user-activity gates. The active commit can be rolled back on failure, but immediate settings changes, rules and refills can lie outside that rollback; completed commits may remain. Dirty-buffer protection and snapshots help recovery, not universal automatic reversal. [12] [12] [44] [45]

The agent sandbox defaults to **Off**. Linux can use Bubblewrap and Landlock, macOS uses Seatbelt, and Windows uses a restricted token; the documented Windows profile does not confine reads and Strict does not start there. The network is a separate switch. An independent toolkit should make its security mode explicit and fail closed when a promised isolation property is unavailable. [17]

The project’s Gerber-to-netlist checker combines Lean proofs and a Rust implementation on an integer-nanometre lattice. Its own report describes **12 synthetic cases, five real boards and 12 injected faults**; of the real boards, three were certified and two failed. The parser and the Rust-to-Lean correspondence are not fully proved. Arc chording, hole subtraction, X2 pad attributes and size limits constrain the result; clearance, mask, outline, impedance and stackup are outside the check. This is a project-reported experiment, not independent end-to-end certification. [19] [19] [19]

The project’s placement PR, **25 December**, reports **13.31 s to 1.43 s** on one 300-part generated-board setup, plus identity comparisons against the previous search. Its routing PR, also **25 December**, reports **50/50** connections versus **48–49/50** under a time limit on a 68-part example. The PR notes the router does not model copper text, so DRC can find resulting violations. A zone-fill PR, **14 December**, reports roughly **4×** refill improvement while noting geometric differences in some slivers. These are fixture-specific project results. [21] [22] [26]

A third-party public exercise reports Backplane/Claude runs passing its referee on a buck converter and I/O expander, respectively **29.9 minutes/$7.93** and **74.7 minutes/$17.16**. Each row is one run; tools use different agents or prompts, and newer-format boards were converted before KiCad 10.0 judging. A pass does not demonstrate that a board was fabricated or works. [15] [15]

Counterevidence: a Kestrel field report, opened **16 December**, records route-budget failures, stale commit state and schematic-plan errors on a four-layer board. Some problems were fixed or had proposed fixes; the report identifies others as unresolved or untraced. The project also documented a zone-DRC issue affecting earlier **bp.10–bp.12** builds and a subsequent fix/second-opinion path. These are failure modes to regress, not proof that every current build still has each defect. [16] [18]

## Clean-Room Engineering Opportunities

**Takeaway: contracts and independent verification come before performance.** The following extend—not replace—the proposed deterministic placement, routing, exact DRC and post-layout scope. Costs, benefits and tests are recommendations. Sources were observed **27 December 2026** unless a PR date is stated. Use independently written specifications and implementation, preserve provenance, and review licenses before reusing code or assets.

| Rank and source | Problem and local implementation | Expected benefit; cost and risk | Falsification test |
|---|---|---|---|
| **1. Version capability manifest** — downgrade PR | Track reader/writer versions and unsupported constructs; fail closed or issue a loss report before export. | Less silent format loss; **medium** cost. Risk: inventory drifts from actual serializers. | Round-trip adversarial fixtures through stock **10.0.9** and compare semantic graphs; every unsupported feature must be flagged. |
| **2. Crash-safe edit protocol** — IPC, edit guide | Stage locally with snapshots, preconditions, idempotency keys, readback and an explicit unknown-outcome state. | Safer recovery; **medium–high** cost. Risk: outside editors can mutate independently. | Kill processes at each transaction boundary and inject concurrent writes; no acknowledged success without readback or silent retry after an unknown outcome. |
| **3. Independent Gerber connectivity witness** — project benchmark | Compare exported copper and plated-hole connectivity with the intended netlist; explicitly reject unsupported geometry. | Post-export protection beyond board DRC; **high** cost. Risk: parser or model assumptions invalidate a pass. | Inject shorts, opens, drills and arc edge cases; detect each supported fault or return unsupported, never an unqualified pass. |
| **4. Schematic-plan preflight** — plan format | Validate user-authored references, pins, nets, sheet context and grid before applying changes. | Earlier deterministic diagnostics; **medium** cost. Risk: preflight diverges from editor/ERC semantics. | Seed wrong-sheet, duplicate-reference and pin/net faults; compare with independent ERC after application. |
| **5. Approval-bound corridors** — floorplanner | Bind a person’s approved layer, region and net constraints to a board/version hash; invalidate on changes. The local solver produces geometry. | Inspectable routing intent; **medium** cost. Risk: stale approval or over-constrained corridors. | Change an obstacle or approved constraint and verify the previous approval cannot authorize the new route. |
| **6. Conservative incremental pour** — zone-fill PR, 14 December | Track dirty regions and dependency halos; recompute locally, reconcile boundaries and fall back to full fill where dependencies are uncertain. | Faster iterations; **high** cost. Risk: slivers, priorities and thermal reliefs can differ. | Randomize edits and tile boundaries; compare exact geometry and connectivity with a full recomputation. |
| **7. Placement pruning with equivalence tests** — placement PR, 25 December | Specify independently when covered candidate sites may be skipped; retain deterministic tie-breaking and final legality checks. | Potential speedup; **medium** cost. Risk: incorrect pruning removes a valid or best site. | Exhaustively compare optimized and unpruned solvers on small boards and differential-test randomized ties and keepouts. |
| **8. Goal-distance routing heuristic** — routing PR, 25 December | Use an admissible target-distance bound in deterministic local A*, with exact collision checks and stable tie-breaking. | Less search work under the same cost model; **medium** cost. Risk: inadmissibility or omitted obstacles. | Compare legality and cost with Dijkstra on exhaustive small grids, then independently DRC exported copper. |
| **9. Bounded STEP visualization** — mesher design | Cache locally generated meshes with declared tolerances, per-part reuse and a triangle budget; retain exact geometry for clearance checks. | Faster desktop review; **medium–high** cost. Risk: meshing variability, visual loss and dependency-license obligations. | Compare deviation and transforms with exact CAD references and verify that critical clearance checks never rely only on the display mesh. |

Start with **1–3**: they protect compatibility, edit recovery and fabricated connectivity across workflows. Pursue the optimizations only against a stable reference implementation. None requires cloud services, supplier APIs or unverified AI edits in placement, routing, pours or DRC. [10] [19] [26]

## Synthesis

**Decision:** use Backplane as a source of public architectural and testing ideas, not as proof that the proposed local deterministic toolkit already exists. Across **control**, the local hub and human approval pattern are useful, while agent orchestration is optional. Across **correctness**, KiCad checks, circuit/FDTD simulation and a Gerber connectivity witness address different questions and have distinct limits. Across **portability and licensing**, exact version tests and per-component rights review precede distribution. Overview; checks; license inventory [7] [12] [4]

**Sequence:** establish a reproducible local corpus and a stock-KiCad-10.0.9 interoperability gate; add transactional change control and an independent fabrication-output witness; then optimize placement, routing and pours against reference semantics. Require deterministic seeds and ordering, pinned dependencies, preserved originals, explicit unsupported results, independent checks and human approval of final diffs. Downgrade PR; router PR; Gerber limitations [23] [22] [19]

**Searched for but not established in the public material reviewed:**

- A complete current individual maintainer roster or definitive newest ordinary fork release after bp.17.3; the Blood comparison’s bp.17.4 reference is not that release.
- A reproducible guarantee of compatibility with **stock KiCad 10.0.9**, or lossless conversion of every feature.
- A complete rights determination for every custom footprint, model and binary in every release archive; the companion library expressly identifies mixed provenance.
- Internals of the private ordering server or a complete inventory of private services.
- A demonstrated comprehensive, validated local SI, PI, thermal and EMC sign-off workflow. This is not a denial of the documented ngspice and openEMS capabilities.
- Independent reproduction of the project’s placement, zone-fill and formal Gerber benchmarks, or statistically representative production-board reliability results.
- A GPU-backed **board autorouter** in the inspected routing path. This does not rule out GPU rendering or the documented OpenCL simulation.

These are limits of the evidence reviewed, not proof that the missing artifacts or capabilities do not exist. Fork release; asset attribution; simulation guide [25] [6] [29]

## References

1. *GitHub - BackplaneWorks/Backplane: Agentic hardware development with KiCad, written in Rust*. https://github.com/BackplaneWorks/Backplane
2. *Backplane · GitHub*. https://github.com/BackplaneWorks
3. *BackplaneWorks/Backplane/LICENSE*. https://github.com/BackplaneWorks/Backplane/blob/main/LICENSE
4. *Backplane/deploy/licenses/README.md at main · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/blob/main/deploy/licenses/README.md
5. *BackplaneWorks/Backplane_KiCad/LICENSE.README*. https://github.com/BackplaneWorks/Backplane_KiCad/blob/main/LICENSE.README
6. *Backplane_KiCad_Library/LICENSES.md at main · BackplaneWorks/Backplane_KiCad_Library · GitHub*. https://github.com/BackplaneWorks/Backplane_KiCad_Library/blob/main/LICENSES.md
7. *BackplaneWorks/Backplane/AGENTS.md*. https://github.com/BackplaneWorks/Backplane/blob/main/AGENTS.md
8. *BackplaneWorks/Backplane/native/host/Cargo.toml*. https://github.com/BackplaneWorks/Backplane/blob/main/native/host/Cargo.toml
9. *BackplaneWorks/Backplane/native/gpui/Cargo.toml*. https://github.com/BackplaneWorks/Backplane/blob/main/native/gpui/Cargo.toml
10. *BackplaneWorks/Backplane/docs/kicad-ipc.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/kicad-ipc.md
11. *BackplaneWorks/Backplane_KiCad/BACKPLANE_IPC.md*. https://github.com/BackplaneWorks/Backplane_KiCad/blob/main/BACKPLANE_IPC.md
12. *Backplane/docs/kicad-edit.md at main · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/kicad-edit.md
13. *BackplaneWorks/Backplane/docs/floorplanner.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/floorplanner.md
14. *BackplaneWorks/Backplane/docs/step-mesher.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/step-mesher.md
15. *GitHub - mgwalkerjr95/ai-pcb-layout-boards: Finished boards from a test of AI agents doing PCB layout in KiCad: two test boards, 21 layouts, the starting kit and the judge. · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards
16. *Kestrel: field reports from a day of agent-driven board work (kicad_edit, route, plan_apply, timeouts) · BackplaneWorks/Backplane#2545*. https://github.com/BackplaneWorks/Backplane/issues/2545
17. *Backplane/docs/SANDBOX.md at main · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/SANDBOX.md
18. *BackplaneWorks/Backplane/docs/design-review.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/design-review.md
19. *BackplaneWorks/Backplane/docs/CERTIFIED_GERBER_NETLIST_BENCHMARK.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/CERTIFIED_GERBER_NETLIST_BENCHMARK.md
20. *GitHub - BackplaneWorks/kicad-blood: Experimental port of KiCad's board and schematic engine to Blood, with a desktop editor in Rust · GitHub*. https://github.com/BackplaneWorks/kicad-blood
21. *perf(placement): make contact sites outward and skip covered runs (9x at 300 parts, same result) by i2cjak · Pull Request #2830 · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/pull/2830
22. *perf(host): the board router heads for the nearest pad instead of flooding a net's box by i2cjak · Pull Request #2837 · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/pull/2837
23. *fix(downgrade): preserve fp_rect/fp_text_box corners, legacy order, and target generator_version by i2cjak · Pull Request #40 · BackplaneWorks/Backplane_KiCad · GitHub*. https://github.com/BackplaneWorks/Backplane_KiCad/pull/40
24. *Release Backplane 0.17.3 · BackplaneWorks/Backplane*. https://github.com/BackplaneWorks/Backplane/releases/tag/v0.17.3
25. *Release Backplane KiCad 10.99.0-bp.17.3 · BackplaneWorks/Backplane_KiCad*. https://github.com/BackplaneWorks/Backplane_KiCad/releases/tag/backplane-kicad-v10.99.0-bp.17.3
26. *Port robbederks/kicad-source #1–#4: PNS walkaround/multi-via drag fixes and tiled zone fill (~4× faster refill) by i2cjak · Pull Request #45 · BackplaneWorks/Backplane_KiCad · GitHub*. https://github.com/BackplaneWorks/Backplane_KiCad/pull/45
27. *Release v0.17.4-nightly.20261226.1 · BackplaneWorks/Backplane*. https://github.com/BackplaneWorks/Backplane/releases/tag/v0.17.4-nightly.20261226.1
28. *BackplaneWorks/Backplane/native/host/src/kicad/install.rs*. https://github.com/BackplaneWorks/Backplane/blob/main/native/host/src/kicad/install.rs
29. *Backplane/docs/kicad-sim.md at main · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/kicad-sim.md
30. *GitHub - BackplaneWorks/Backplane_KiCad: KiCad release-based fork with IPC support for Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane_KiCad
31. *BackplaneWorks/Backplane/docs/MANAGEMENT.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/MANAGEMENT.md
32. *BackplaneWorks/Backplane/native/host/crates/bp-kicad-core/src/kipc.rs*. https://github.com/BackplaneWorks/Backplane/blob/main/native/host/crates/bp-kicad-core/src/kipc.rs
33. *Release Backplane 0.17.1 · BackplaneWorks/Backplane*. https://github.com/BackplaneWorks/Backplane/releases/tag/v0.17.1
34. *Release Backplane 0.17.2 · BackplaneWorks/Backplane*. https://github.com/BackplaneWorks/Backplane/releases/tag/v0.17.2
35. *Commits · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/commits/main/
36. *Backplane/docs/HUB-API.md at main · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/HUB-API.md
37. *BackplaneWorks/Backplane/README.md*. https://github.com/BackplaneWorks/Backplane/blob/main/README.md
38. *Backplane/web at main · BackplaneWorks/Backplane · GitHub*. https://github.com/BackplaneWorks/Backplane/tree/main/web
39. *BackplaneWorks/Backplane/web/src/viewers/browser.ts*. https://github.com/BackplaneWorks/Backplane/blob/main/web/src/viewers/browser.ts
40. *BackplaneWorks/Backplane/docs/browser-gpui-cef.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/browser-gpui-cef.md
41. *BackplaneWorks/Backplane/docs/embedded-editors.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/embedded-editors.md
42. *BackplaneWorks/Backplane/native/host/src/kicad/reload.rs*. https://github.com/BackplaneWorks/Backplane/blob/main/native/host/src/kicad/reload.rs
43. *BackplaneWorks/Backplane/deploy/skills/kicad-schematic-capture/references/plan-format.md*. https://github.com/BackplaneWorks/Backplane/blob/main/deploy/skills/kicad-schematic-capture/references/plan-format.md
44. *BackplaneWorks/Backplane/native/host/src/agents/snapguard.rs*. https://github.com/BackplaneWorks/Backplane/blob/main/native/host/src/agents/snapguard.rs
45. *BackplaneWorks/Backplane/docs/kicad-coedit.md*. https://github.com/BackplaneWorks/Backplane/blob/main/docs/kicad-coedit.md
