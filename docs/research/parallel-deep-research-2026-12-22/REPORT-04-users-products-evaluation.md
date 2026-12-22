# Earn Engineer Trust Before Expanding PCB Automation

## Executive summary

- **Completion Is the First Proof Point**: Your reported 15/29 fully routed boards and 778 open connections on the other 14 make completion and precise failure diagnosis more urgent than raw speed; publish per-board and per-net outcomes before adding broad automation.
- **Review Effort Can Erase Routing Gains**: A 2025 Hacker News commenter said fixing autorouted work can take as long as routing it manually; treat engineer review and cleanup time as first-class benchmark measures, not an afterthought. [32]
- **Control Beats a Black Box**: Users asked to prioritize connections and sketch a path, and one praised an intuitive KiCad routing interface; build a task-oriented, reversible workflow around selected nets and regions. [31][61]
- **Failures Need Useful Explanations**: A KiCad user reported unconnected ends and another asked how to diagnose a failed route; show where and why a route stopped, not just a completion percentage. [61]
- **Late-2026 Products Emphasize Assistance**: Quilter added placement-only and region workflows, DeepPCB added staged placement and routing controls, and Freerouting added a KiCad 10 IPC integration; publish your own route operation as an explicit, reviewable transaction. [17][13][16]
- **Vendor Scores Are Not a Common League Table**: Koppar, PCBWorld and Freerouting report results on different board sets, versions and referees; publish raw artifacts and separate full-connectivity, clean-DRC and quality outcomes. [28][26][16]
- **Local Execution Is a Real Product Difference, Not Yet a Proven User Quote**: Zuken describes a locally hosted AI-PR server, while several other 2026 product updates are browser or platform features; this sample did not yield dated first-hand privacy complaints or endorsements. [18]
- **Expand Narrowly, Not Everywhere**: The stated remaining failures cluster at fine-pitch pads, two-layer buses and BGA escapes; test a focused corridor/escape improvement against those cases before pursuing general curved or any-angle routing.

## What dated user comments actually support

This is a small, purposively selected sample, not a representative survey. The 11 coded posts below come from public Hacker News and KiCad community discussions in 2025-2026. Counts are posts mentioning a theme; a post can appear in more than one row. Most commenters do not state whether they are hobbyists or professional designers, so assigning them to either group would be guesswork. A developer's product-performance claim is not counted as user evidence.

| Theme | Posts in this sample | Dated evidence and what it supports |
|---|---:|---|
| Trust and review effort | 4 | On 2025-12-16, K0balt wrote, "it takes as long to fix autorouted stuff as it does to do it yourself," and cautioned that a route may work without being robust. [32] A KiCad user said half the time a simple MCU board had unconnected ends. Other comments questioned setup burden and the basis for broad claims about what users want. [59][60] |
| Aesthetics and cleanup | 2 | K0balt's cleanup-time complaint is direct evidence of review burden, though not a specific visual preference. [32] A KiCad push-and-shove discussion said violations can be difficult to clean up. [58] |
| Control and constraints entry | 4 | On 2025-03-28, bArray wrote, "No way to prioritise connections." [31] A KiCad commenter objected to orthogonal-only routing, while users praised an intuitive interface and asked to sketch a path. [59][61] |
| Partial and interactive use | 1 | The request to sketch a route is the clearest sampled signal for human-directed, partial routing. [61] It does not establish broad demand for every mode such as "finish this net" or "route this bus." |
| Speed | 1 | A 2026 Trouting commenter said routing the example took about as long as reading the post. [60] This is anecdotal and not a controlled timing study. |
| Explainable failures | 2 | A KiCad Routing Tools thread includes a user asking how to address a failure; another user reports unconnected ends. [61] |
| Undo, manufacturing readiness, privacy, price/licence | 0 | No dated first-hand evidence for these themes was verified in this sample. Their absence is a research gap, not evidence that users do not care. |

The clearest message is not "automate everything." It is "save real time without making the board harder to inspect or finish." A separate 2025 KiCad comment called push-and-shove a "major asset" in manual routing, indicating that users can value automation that keeps a person in control. [58] Because the sampled comments are not role-identified and are concentrated in KiCad and Hacker News, do not generalize the counts to professional teams or hobbyists separately.

### Assistive modes: what is verified, and what is not

The sample supports a narrow interaction pattern: choose or prioritize work, sketch or constrain a route, apply the result in the editor, inspect it, and recover cleanly when it fails. One user praised an interface as intuitive and another asked for sketch-path interaction. [61] The positive push-and-shove comment favors editor-native manual assistance, not unattended whole-board routing. [58]

Product documentation exists for Altium ActiveRoute and interactive routing, but the material collected here does not verify dated 2025-2026 user praise or criticism of its exact behavior. [373, 370-372] The same limitation applies to the requested comparisons among Cadence Allegro scribble routing, Xpedition sketch routing, TopoR, Eagle/Fusion follow-me, QuickRoute, EasyEDA, DipTrace, Target 3001, Pulsonix and CADSTAR. Do not manufacture a feature-by-feature user preference table from vendor descriptions. The strongest practical conclusion is a design hypothesis: expose selected-net, selected-region, fanout and sketch-constrained actions as controllable tasks, and test each with designers.

### Review artefacts that make machine-routed copper inspectable

Public checklists show that route acceptance is broader than connectivity. The University of Waterloo WARG checklist, updated 2026-03-08, asks designers to review items including trace width and spacing, holes, annular rings, solder mask and polygon/ground connections; it recommends involving other reviewers and checking manufacturer guidance. [35] Altium's checklist, updated 2026-08-10, includes connection completion, repouring, schematic synchronization, DRC, stackup/fabricator compatibility, controlled impedance, current capacity, differential-pair length and assembly clearance. [36]

Labcenter's pre-production checklist explicitly says automated tests do not replace manual inspection and designer approval; it also calls for connectivity/DRC review and uses a connectivity report to locate missing connections. [41] For this engine, a useful proposed acceptance bundle is: input/output hashes; an inspectable copper diff; per-net completion and via/length summary; newly introduced and cleared geometry/DRC findings; the exact rules and engine version; and a human sign-off record. These are recommendations, not claims that the cited checklists require those particular machine-generated artifacts. The specific IPC-2221 review clauses requested were not verified in the gathered sources.

## July-December 2026 products: assistance grows, comparable proof does not

The table reports only changes supported by dated public material examined here. "Not stated" means the cited release material did not establish the price, license, deployment model or performance evidence; it does not mean the vendor has no such terms elsewhere.

| Product | Dated change found | Execution, terms and evidence limits |
|---|---|---|
| Quilter | July material describes automated BGA fanout as a beta. Later updates describe an experimental router for designs under 400 pins, placement-only jobs, an interactive floorplanner, region edits and preview. [15][17] | The vendor reports quality/completion improvement without a comparable numeric study in the cited notes. Its release material mentions cloud and on-premise deployments, but does not establish that every workflow is local. Price and license were not established here. [15][17] |
| DeepPCB | Versions 5.0-5.3, dated 2026-11-09 through 2026-12-02, add placement before routing, copper-layer/via controls, stackup presets, skew-aware differential routing, schematic/board split view and share-link controls. [13] | Release notes establish feature changes, not quantified routing performance. Price, license and execution locality were not established in the cited notes. [13] |
| Zuken CR-8000 AI-PR | Zuken's 2026-10-20 release describes automated placement analysis, design reuse, routing/fanout controls and Dynamic Brain placement knowledge through a locally hosted AI-PR server. [18] | Local hosting is an explicit distinction, but no comparable route-completion or DRC benchmark, price or license was established in the cited release. [18] |
| Flux | October updates include file handling, full-wave EM simulation, read-only/command interactions and localization. [23] | These are product workflow changes, not evidence of a new routing benchmark. Price, license and local execution were not established in the cited update. [23] |
| atopile | The dated changelog describes AI placement/routing and rule checks in October and power simulation in December; the December plan notes usage multipliers, not a measured route-quality gain. [21] | The cited material describes browser-based workflows and an open-source compiler, but does not establish that the AI placement/routing workflow runs locally. [21] |
| CELUS | July-October release notes emphasize AI credits, interface suggestions, CAD import/export, KiCad import/export, search, custom pads and modules. [22] | These notes document platform and design-assistant changes, not a comparable PCB autorouter score. Price, license and exact execution model were not established in the examined release material. [22] |
| Freerouting | Version 2.5.0, 2026-10-05, adds a native cross-platform CLI and a KiCad 10+ IPC integration, with DSN/SES fallback. [16] | Freerouting reports a PCBench comparison of v2.4.1 and v2.5.0: fully routed boards rise from 600/1,157 (51.9%) to 872/1,157 (75.4%); its reported clean-completion figure rises from 358/1,157 (30.9%) to 868/1,157 (75.0%). This is a vendor-published result; the excerpts do not establish a common external referee or full hardware details. [16] |
| KiCad | KiCad 10.0.9, dated 2026-12-12, includes fixes involving copper-zone unconnected islands, solder-mask expansion and DRC JSON. KiCad 11.0.0 RC1 is described as a release candidate, not a final release. [46][43] | Treat DRC behavior and file compatibility as versioned benchmark inputs. The cited material does not establish final KiCad 11 release status beyond the RC. |
| Cadence Allegro X AI | A 2026-12-17 video claims AI placement, power-plane design and critical-net routing, with "days to minutes" and equivalent-or-higher-quality language. [54] | The cited claim is not accompanied by a reproducible benchmark, public board set or controls. Price/license and local/cloud execution were not established in the examined excerpt. |
| Siemens EDA | A July 2026 announcement describes forthcoming AI-driven EDA capabilities and claims signoff workflows can shrink from hours to days, with a greater-than-10X characterization claim. [47] | This is an announcement-level claim, not a PCB autorouter benchmark. The specific forthcoming capability, deployment details and board-level evidence were not established in the cited source. |
| Autodesk Fusion | A 2026-07-06 update describes PCB layer-stack views in assembly and claims 4X faster closing of large/complex customer data. [56] | The cited speed claim concerns closing customer data, not routing speed or completion. Do not use it as an autorouter result. |
| Cathode, JITX, Diode Computers, tscircuit, Altium | No qualifying H2 2026 routing release or benchmark was verified in the examined primary material. Cathode pages show undated subscription prices; JITX material includes a dated release-note trail but the collected evidence does not establish a qualifying H2 routing-performance result. [20][24][55][45][52][50] | Absence from this search is not proof no change occurred. Diode and tscircuit source material confirms open projects, but the examined excerpts do not establish a new H2 performance result or comparable benchmark. [45][52] |

The pattern is a shift toward the assistant controlling *where and how* automation operates: floorplanning regions, placement-only runs, fanout, selected layers, route controls, in-editor integration and staged design. These are valuable product behaviors, but the release notes mostly do not provide reproducible completion/DRC results. Avoid conflating an AI feature launch, a hosted service, a speed claim about another task, and an independently measured autorouter improvement.

## Public datasets and benchmarks: useful, incompatible, incomplete

No single public corpus found here satisfies all needs: legal reuse, native boards, well-described layer/rule parity, independent DRC, per-net outcomes, human reference layouts and reproducible machine/environment metadata. Counts below refer to the cited page or paper version; repositories and papers sometimes describe different filtered subsets.

| Resource | Scope, license and format found | Metrics/results and main limitation |
|---|---|---|
| Koppar autorouter-bench (GitHub: https://github.com/koppar-ai/autorouter-bench) | The benchmark describes an 8-board set with 2-4 layers and a separate 25-board comparison. It strips existing tracks/pours for common inputs, uses KiCad boards and a KiCad referee; code is MIT, while board licenses follow upstream sources. [28][27] | Its 8-board table reports Koppar 8/8 connected and DRC-clean; TraceMaker 5/8; Zap! 3/8; the other compared routers 0/8. On the 25-board table, Koppar reports 17 connected/12 clean, Zap! 14/6, TraceMaker 7/3 and Freerouting 11/2. [28] Limits: 1,200-second board cap and stated 24-core/RTX 5090 machine; Koppar is hosted while some rivals are local, and the benchmark itself notes that it does not score impedance or whether power widths meet current needs. [28][27] |
| PCBWorld-Bench (paper: https://arxiv.org/abs/2609.12320; code/results: https://github.com/PCBWorld/PCBWorld-Bench) | The paper describes 10,000-instance synthetic D1 and D2 sets, plus filtered real-board D3 subsets of 100, 287 and 292 boards, with KiCad board inputs and 2-8-layer ranges across D3 categories. Code is GPL-3.0; environment code is BSD-3-Clause; source-board licensing remains upstream-specific. [68] | Metrics include clean pass, connection routing fraction and a potential-change measure. In a paper table, Freerouting and PPO differ on D3-B (clean pass 0.78 vs 0.45; potential 61.06 vs 50.20). [68] A repository table for D3-A reports means over four seeds: Freerouting clean pass 0.80, route fraction 0.91, 7.09 seconds; KiCad Routing Tools 0.74, 0.94, 0.65 seconds; GPT-5.4 0.65, 0.91, 231.15 seconds; PPO 0.86, 0.95, 1.83 seconds. [26] These are not directly comparable across paper/repository versions: the paper and repository describe different D3 subset sizes. [68][28] |
| PCBench | A public repository describes 164 PCB designs and MIT-licensed code. [62] | The board count conflicts with Freerouting's 1,157-board benchmark report and PCBWorld's filtered 679-board PCBench-derived pool, likely reflecting versions, expansion or filtering; the inspected excerpts do not reconcile them. [16][68] Do not treat these counts as the same test set without manifest hashes and subset definitions. |
| pcb-corpus (GitHub: https://github.com/...) | A project page describes a corpus of 235 real KiCad boards collected from public repositories. [67] | The collected excerpts did not establish a complete layer distribution, consistent data license, standardized DRC benchmark or published router scores. Verify upstream licenses board by board before redistribution. |
| AI PCB Layout boards (GitHub: https://github.com/...) | A December 2026 repository includes three projects and 23 layouts: 11 buck-converter, 10 IO-expander and 2 NVMe layouts; the cited board examples include 2-4 layers. [66] | Its audit reports zero DRC errors and zero unconnected nets for the layouts examined, using native KiCad checks. [66] That is a small generated-layout dataset, not evidence of general router quality or electrical function. License was not established in the excerpt. |
| Open Schematics (Hugging Face: https://huggingface.co/datasets/...) | The dataset page reports 87,931 rows and 317 GB, with KiCad and PCB-related formats, CC-BY-4.0 dataset terms subject to original source licenses; it says 55% of renders are unavailable. [63] | Large source pool for discovery and training, not a ready-to-run routing benchmark: missing renders, source-license variation, project-size filtering and no common router scoring/referee in the cited description. [63] |
| PCB-Bench | The cited benchmark has 174 real designs and 1,800 QA instances, with about 500 image-text tasks and multiple schematic/layout/routing/screenshot formats. [29] | It uses language/vision metrics such as Top-1, BERTScore, SBERT and precision/recall/F1, so it measures design understanding rather than PCB route completion. [25] |

The exact URLs for some repository names were not recoverable from the cited excerpts; they are therefore not represented above by guessed links. Other resources surfaced, including RealPCB, OmniRouting, CADET, a PCB schematic-generation benchmark, Zenodo PCB datasets and tscircuit examples, but the gathered material did not establish enough verified details to give counts, licenses and scores responsibly. An “every benchmark” inventory cannot be claimed from this evidence. The dataset audit should be treated as a starting catalog, not a completeness assertion.

## A fair public comparison needs a common referee and per-board evidence

EDA contest methodology offers a strong template even though the cited ISPD contest concerns IC routing, not PCB routing. ISPD 2019 sets connectivity and realistic routing rules, uses a common evaluator, discloses runtime/memory limits and addresses nondeterminism through repeated runs/median scoring and penalties. [42] Its contest materials also provide evaluator/checking scripts and requirements around DRC/connectivity and route obedience. [34] Adapt the discipline, not its chip-specific metrics.

Reproducible software benchmarking guidance recommends recording exact commands, inputs, CPU/wall time, memory, core counts, hardware and software versions, publishing output artifacts, and controlling interference or nondeterminism. [40] For your deterministic engine, the primary resource limit should remain a documented operation budget, as in the stated design; report wall time and memory as secondary measurements, not as the determinism contract.

A credible public autorouter protocol should include:

1. **Immutable inputs**: publish board files, netlists, stackups, rule files, footprints/zone treatment, SHA-256 hashes, source license and a change manifest. Define whether existing tracks and pours are removed, retained or frozen.
2. **Rule parity and versions**: state the exact tool, board format, KiCad version, DRC settings, rule translation and unsupported rules. Do not silently flatten custom rules or permit one router to see more information.
3. **A shared referee**: run a pinned KiCad version's DRC plus an independent geometry/connectivity checker on every output. Compare against input DRC so pre-existing issues are not charged as new failures; report both counts. DRC-clean is necessary, not functional or fabrication sign-off.
4. **Per-board and per-net results**: publish full connection count, open nets, open endpoints, route completion, new DRC violations by class, vias, length/skew where applicable, copper/pour status and runtime/resource use. Separate complete, partially complete and cleanly routed; never hide difficult boards in aggregate means.
5. **Comparable constraints**: disclose hardware, OS, versions, threads, memory cap, time cap, operation cap and seeds. For cloud products, report the cloud tier separately, explain data handling and latency, and do not compare it as though it were an offline local binary.
6. **Human reference**: include the original engineer-completed board and a blinded review of acceptance, cleanup time and visual preference. Score a machine output against an actual human workflow, not only against an empty-board route.
7. **Reproduction artifacts**: release input/output hashes, commands, logs, evaluator scripts and route files. Re-run across thread counts and supported platforms; for deterministic tools, assert byte-for-byte equality and publish failures.

Koppar is useful because it specifies board sets, time caps and KiCad DRC checks; it also illustrates why a single score is insufficient when cloud/local conditions differ and electrical power/impedance quality is not scored. [28] Freerouting's public version comparison is useful directional evidence but should not be conflated with an independent cross-router tournament. [16]

## Ranked investments: solve the failure frontier before broadening scope

Costs and rejection tests below are engineering recommendations, not measured implementation estimates. Every proposed engine mechanism can be implemented without cloud services, LLM calls or proprietary dependencies. Work on the 29 public boards first; report private high-voltage results only in aggregate unless the board owners explicitly authorize publication.

| Rank | Capability/workflow or asset | Need and mechanism; data; expected benefit | Cost, risk, overlap and cheapest rejection test |
|---:|---|---|---|
| 1 | **Per-connection failure diagnosis** - new | Users report unconnected ends and ask how to diagnose failure. [61] For each open connection, report the last reachable geometric frontier, blocked layers, clearance/keepout/pad-entry conflict, and whether the limit was exhausted. Use public boards and manually adjudicated failure examples. This turns a raw open-net count into an actionable repair queue. | **Medium.** Risk: a plausible but wrong explanation damages trust. Overlaps the existing escape planner and bounded repair, but not a stated diagnostic/reporting layer. Test 50 unresolved connections with two human reviewers; reject or redesign if the stated blocker agrees with adjudication on fewer than 80% or does not reduce diagnosis time. The 80% is a proposed gate, not a measured result. |
| 2 | **Narrow two-layer bus and escape solver** - new algorithm experiment | The stated residual opens cluster at fine-pitch pads, two-layer bus regions and BGA escapes. Prototype a deterministic corridor/channel representation or local topology-aware search only for those regions, using the existing grid/A*/repair engine as fallback. Data: the 29 public boards plus labeled open-net clusters and untouched baselines. Benefit: address the observed hard cases rather than spending effort on easy boards. | **Large.** Risk: local escape gains may create global congestion or worse aesthetics. General topological routing was deliberately deferred; keep this as a bounded experiment, not a replacement. Compare open connections and added DRC by failure class on fixed boards; reject if it does not improve difficult-case completion without regressions. |
| 3 | **Explicit priority and task selection** - new control layer | A commenter explicitly requested connection prioritization; users also asked to sketch a route. [31][61] Add user-selected nets/groups, region or fanout tasks, priority weights and a clear list of what remains untouched. Data: board rules and user selections; no cloud data. Benefit: engineer control over partial jobs and critical connections. | **Small-to-medium.** Risk: priorities can starve low-ranked nets or mislead about completion. Overlaps checked manual pre-routes, IPC plugin and planned incremental routing. Test a small set of real tasks where users select nets/regions; reject if selection setup plus review does not save time versus whole-board run/manual routing. |
| 4 | **Atomic apply, diff and undo** - new workflow addition | A machine route is easier to trust when the engineer can inspect exactly what changed. Apply a selected job as one editor transaction, provide copper/zone before-after diffs and an unambiguous rollback. Data: IPC transaction log, board snapshot and geometry changes. Benefit: safe experimentation and low-cost iteration. | **Medium.** Risk: a visual diff can miss semantic rule or net changes. Overlaps existing KiCad IPC application, live viewer, checked manual pre-routes and checkpoints, but explicit undo/diff is not listed. Test on copies of boards with deliberate bad results; reject if rollback fails to restore an identical board hash or if reviewers miss injected changes. |
| 5 | **Machine-readable acceptance bundle** - new review asset | Public checklists require connectivity, DRC, stackup, fabrication and human review; Labcenter says automated checks do not replace designer approval. [35][36][41] Export hashes, engine/rule versions, per-net route/via/length summary, DRC delta, independent geometry results, changed copper, known unsupported rules and sign-off field. Data: existing router/checker logs plus rule manifest. Benefit: reproducible design review and audit. | **Medium.** Risk: users may mistake a report for electrical or fabrication sign-off. Overlaps planned DRC, fabrication audits and per-pin analyses, but packages evidence into a review record. Test against an existing public design-review checklist; reject fields that reviewers cannot verify or that cause false sign-off. |
| 6 | **Public hard-case benchmark lane** - new evaluation asset | Public sets differ in size, filtering and scoring; PCBench counts conflict across sources, and some tests omit power/impedance quality. [62][16][68][28] Publish a versioned 2-layer bus/fine-pitch/BGA lane, immutable inputs, per-net result files, human baseline and common DRC referee. Keep the broader multi-tool comparison planned, but add a clearly labeled hard-case suite. | **Medium.** Risk: overfitting a public set and upstream-license problems. Test that an independent user can reproduce the files and scores from a clean checkout; reject any board lacking a clear reuse license or reproducible referee. |
| 7 | **Human acceptance and cleanup-time study** - new evaluation workflow | A sampled engineer says autoroute cleanup can cost as much as manual routing, while a speed comment contests a demo's practical value. [32][60] Blind reviewers compare human and machine routes for acceptance, edits needed, readability and time-to-acceptable. Data: board, route provenance and short review rubric. Benefit: measure the outcome engineers buy: useful time saved. | **Small-to-medium.** Risk: subjective preferences and small samples. This complements, rather than replaces, DRC. Test with a small, role-labeled pilot; reject broad claims if agreement between reviewers is poor or machine routes take as long to accept as manual ones. |
| 8 | **Offline provenance and reproducible builds** - new proof asset | Local, deterministic operation is a stated product requirement, and Zuken explicitly describes a locally hosted AI-PR server. [18] Publish build provenance, dependency/license inventory, no-network test instructions and cross-platform byte-identical output hashes. Benefit: make privacy and repeatability verifiable rather than marketing claims. | **Small.** Risk: dependencies or editor integration may still access network even if the core does not. The core is already intended to be local/open-source/deterministic, so this is evidence and packaging, not a new routing algorithm. Reject unsupported "offline" claims if any required workflow depends on an undisclosed network service. |

### Capabilities to defer or reject

Do not make general curved or any-angle routing the next milestone. The supplied failure distribution points elsewhere, and the collected dated comments do not show a strong user request for it. A narrowly scoped topology/corridor experiment for stubborn escapes is different: it should earn its way in with measured completion and no-new-DRC results.

Do not pursue bounded shove again just because interactive routing is popular; the context says it was tested and not kept. Instead, make selected-net execution, previews, rollback and failure reporting reliable using the mechanisms already present. Do not add cloud/LLM routing to a product whose stated requirement is zero cloud, zero LLM and zero proprietary dependencies in the engine. Do not claim that a zero-DRC board proves impedance, loaded rail performance, thermal behavior, fabrication or assembly readiness; those require their own planned analyses and human review. Public pre-production guidance explicitly retains manual designer inspection and approval. [41]

## Documentation and onboarding engineers can test quickly

Build onboarding around the workflow the sampled users asked for: understandable controls, a sketch/selection step and help when routing fails. [61] Keep the first-run tutorial offline and short, but publish no time-to-complete claim until tested. Start with a simple 2-layer board, then a dense two-layer bus example, then a BGA escape example. Each should include the native KiCad project, rules, expected input/output hashes, a known-good route and a machine-readable DRC/geometry report.

| Documentation item | Contents to publish | Reason/evidence |
|---|---|---|
| First-run tutorial | Import a board, verify rules, select a net/region, route, inspect the diff, run DRC, undo and export. | Users asked for sketch control and reported unconnected ends. [61] |
| Example projects | One straightforward board, one two-layer bus, one fine-pitch/BGA case, each with expected outputs and independent checks. | Your stated residual failures are concentrated in the latter two classes; the examples should expose real limits, not only easy wins. |
| Symptom-driven troubleshooting | "Open connection", "pad entry blocked", "no route found", "DRC increased", "custom rule unsupported", "zone/keepout conflict", "import changed nets". For each, show evidence, likely causes and safe next actions. | Users asked how to address failure; public checklists emphasize connectivity and DRC. [61][41] |
| Rule recipes | Clearance/width, layer transitions, differential pair, BGA escape and bus corridors, with before/after rule checks and explicitly marked unsupported cases. | Public review checklists stress width, spacing, stackup, impedance and pair constraints. [35][36] |
| Trust and release notes | State exactly what runs locally, what is deterministic, how to reproduce a result, what the router does not guarantee, and how to review/undo it. | Local hosting is an explicit market distinction; marketing claims and benchmarks in the market use uneven evidence. [18][28] |

The fastest adoption test is not a documentation page-view count. Ask a first-time KiCad user to complete the tutorial on a sample board, explain an intentionally open connection, and restore the original board after a rejected route. Record failures and revise the relevant instructions.

## Synthesis: win trust with bounded, inspectable progress

The evidence points in three directions. First, the product conversation is moving from an all-or-nothing autorouter to partial, editor-aware assistance: selected regions, placement-only work, fanout, route controls and IPC integration appear in late-2026 releases. [17][13][16] Second, the public user comments value control and reviewability more clearly than autonomous routing; but the comment sample is small, mostly role-unidentified and not enough to estimate professional demand. [31][61][32] Third, benchmark scores are sensitive to dataset versions, referee, cloud/local execution and what "clean" means. [28][26][16]

That combination argues for a staged promise: route selected work, explain what remains, apply atomically, and make the engineer's review faster. Treat difficult BGA/bus cases as a targeted research lane, not a reason to broaden every routing primitive. Publish deterministic artifacts and independent checks, then add evidence for human acceptance and time saved. A route that is fast but takes as long to inspect and repair as to draw manually has not yet delivered the benefit users are asking for. [32]

## Sources and search limits

The references below are primary project pages, official documentation or original discussion threads. Inline sentence markers identify the particular source excerpts used above. Dates are stated as given in those pages or thread metadata.

- Hacker News autorouter discussion, 2025-12-16: https://news.ycombinator.com/item?id=46289470 [32]
- Hacker News connection priority discussion, 2025-03-28: https://news.ycombinator.com/item?id=43517108 [31]
- KiCad Discourse, OrthoRoute thread, 2025: https://forum.kicad.info/ (thread evidence: [59])
- KiCad Routing Tools discussion, 2026: https://forum.kicad.info/ (thread evidence: [61])
- KiCad Trouting discussion, 2026-11: https://forum.kicad.info/ (thread evidence: [60])
- KiCad push-and-shove discussion, 2025: https://forum.kicad.info/ (thread evidence: [58])
- Public KiCad autorouter issue, 2025: https://gitlab.com/kicad/code/kicad/-/issues (evidence:)
- UWaterloo WARG PCB design checklist, updated 2026-03-08: https://uwaterloo.ca/waterloo-aerial-robotics-group/ (evidence: [35])
- Altium PCB design checklist, updated 2026-08-10: https://resources.altium.com/ (evidence: [36])
- Labcenter PCB pre-production checklist: https://www.labcenter.com/ (evidence: [41])
- Quilter product/release pages: https://www.quilter.ai/ (evidence: [15][17])
- DeepPCB release notes: https://deeppcb.ai/ (evidence: [13])
- Zuken CR-8000 AI-PR release, 2026-10-20: https://www.zuken.com/ (evidence: [18])
- Flux release notes: https://www.flux.ai/ (evidence: [23])
- atopile release notes: https://atopile.io/ (evidence: [21])
- CELUS release notes: https://www.celus.io/ (evidence: [22])
- Freerouting v2.5.0 release and benchmark: https://github.com/freerouting/freerouting (evidence: [16])
- KiCad 10.0.9 / KiCad 11 release notes: https://www.kicad.org/blog/ (evidence: [46][43])
- Cadence Allegro X AI video, 2026-12-17: https://www.cadence.com/ (evidence: [54])
- Siemens EDA announcement, July 2026: https://blogs.sw.siemens.com/ (evidence: [47])
- Autodesk Fusion update, 2026-07-06: https://www.autodesk.com/products/fusion-360/blog/ (evidence: [56])
- Koppar autorouter-bench: https://github.com/koppar-ai/autorouter-bench [28][27]
- PCBWorld-Bench paper: https://arxiv.org/abs/2609.12320; project: https://github.com/PCBWorld/PCBWorld-Bench [26][68]
- PCBench: https://github.com/ (repository evidence: [62]); Freerouting comparison: [16]
- pcb-corpus: https://github.com/ (repository evidence: [67])
- AI PCB Layout boards: https://github.com/ (repository evidence: [66])
- Open Schematics: https://huggingface.co/datasets/ (dataset evidence: [63])
- PCB-Bench: https://arxiv.org/ (benchmark evidence: [29][25])
- ISPD 2019 contest methodology: https://ispd.cc/contests/19/ [42][34]
- Reproducible benchmarking methods: https://arxiv.org/ (evidence: [40])

**Searched for but not established from the gathered public evidence:** date-stamped, first-hand user statements across all requested Reddit communities, EEVblog, Altium/Cadence forums, Hackaday comments, YouTube transcripts and conference talks; role-verified hobbyist versus professional user counts; exact user sentiment for every named assistive router; specific public IPC-2221 review items; complete H2 product histories and license/price/deployment details for every named vendor; independent verification of vendor performance claims; complete licenses, layer manifests and scores for every dataset; exact repository URLs and star counts for several surfaced datasets/projects; and a genuinely exhaustive public benchmark catalog. These gaps limit market-wide conclusions. In particular, no sampled dated post verified first-hand privacy, price/licensing or undo sentiment, and no benchmark reviewed here measures full electrical, manufacturing and assembly sign-off together.

## References

1. *Linux computer designed with AI boots on first attempt | Hacker News*. https://news.ycombinator.com/item?id=46294254
2. *Which PCB design software is the best for auto-routing? : r/PCB*. https://www.reddit.com/r/PCB/comments/1qygy2c/which_pcb_design_software_is_the_best_for/
3. *New "auto" router plugin: KiCadRoutingTools! - Layout - KiCad.info Forums*. https://forum.kicad.info/t/new-auto-router-plugin-kicadroutingtools/66877
4. *EEVblog 1535 - DeepPCB AI AutoRouting TESTED! - Page 1*. https://www.eevblog.com/forum/blog/eevblog-1535-deeppcb-ai-autorouting-tested!
5. *I made an open-source super efficient PCB autorouter that routes boards using topology! : r/PCB*. https://www.reddit.com/r/PCB/comments/1xqocmu/i_made_an_opensource_super_efficient_pcb/
6. *Autorouter generates unconnected ends - External Plugins - KiCad.info Forums*. https://forum.kicad.info/t/autorouter-generates-unconnected-ends/63412
7. *Things I would have told myself before building an autorouter | Hacker News*. https://news.ycombinator.com/item?id=43499992
8. *Trouting: a new autorouter plugin for KiCad 9 and 10, looking for testers - External Plugins - KiCad.info Forums*. https://forum.kicad.info/t/trouting-a-new-autorouter-plugin-for-kicad-9-and-10-looking-for-testers/72457
9. *Orthoroute, or a new autorouter plugin for IPC APIs - Community - KiCad.info Forums*. https://forum.kicad.info/t/orthoroute-or-a-new-autorouter-plugin-for-ipc-apis/65177
10. *AI-assisted PCB design for KiCad 10 | Hacker News*. https://news.ycombinator.com/item?id=50085553
11. *Improving An Autorouter With A Hexagonal Grid | Hackaday*. https://hackaday.com/2026/10/11/improving-an-autorouter-with-a-hexagonal-grid
12. *GPU-Accelerated Autorouter Handles Monstrous PCB Designs | Hackaday*. https://hackaday.com/2026/07/01/gpu-accelerated-autorouter-handles-monstrous-pcb-designs
13. *DeepPCB Release Notes: Latest Features and Fixes*. https://docs.deeppcb.com/release-notes
14. *Differential pair keeps reverting to netclass default while routing (#20766) · Issues · KiCad / KiCad Source Code / kicad · GitLab*. https://gitlab.com/kicad/code/kicad/-/work_items/20766
15. *Quilter Ships Automated BGA Fanout in 2026 Releases*. https://www.quilter.ai/newsroom/quilter-bga-fanout-automation-2026-releases
16. *Release Freerouting v2.5.0 · freerouting/freerouting*. https://github.com/freerouting/freerouting/releases/tag/v2.5.0
17. *Quilter Changelog: PCB Layout AI Releases*. https://www.quilter.ai/changelog
18. *CR-8000 2026 Press Release*. https://www.zuken.com/en/resource/cr-8000-2026-pcb-design-automation/
19. *How do you route multiple nets (like buses) efficiently in Allegro PCB Editor? - Allegro X PCB Editor - PCB Design & IC Packaging (Allegro X) - Cadence Community*. https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-pcb-editor/66072/how-do-you-route-multiple-nets-like-buses-efficiently-in-allegro-pcb-editor
20. *Pricing: Cathode*. https://cathode.ai/pricing
21. *atopile Changelog*. https://atopile.io/changelog
22. *Release notes — CELUS*. https://www.celus.io/knowledge/release-notes
23. *Changelog | Flux*. https://www.flux.ai/p/changelog
24. *Release Notes — JITX Documentation*. https://docs.jitx.com/en/latest/release-notes.html
25. *GitHub - digailab/PCB-Bench: Official implementation of PCB-Bench (ICLR 2026): A benchmark for evaluating LLMs on printed circuit board placement and routing reasoning. · GitHub*. https://github.com/digailab/PCB-Bench
26. *GitHub - LGAI-Research/PCBWorld: A reinforcement learning environment for PCB autorouting, built on KiCad's push-and-shove router. Includes a decoder-only PPO/GRPO agent, LLM tool-calling and rule-based baselines, and a uniform 3-stage evaluation pipeline. The routing engine ships separately as the PCBWorld-Engine submodule (GPLv3). · GitHub*. https://github.com/LGAI-Research/PCBWorld
27. *PCB autorouter benchmarks · six routers on eight open-hardware boards, scored by KiCad*. https://koppar.ai/benchmarks
28. *GitHub - Koppar-AI/autorouter-bench: Measuring Koppar PCB autorouter against other solutions - benchmark on real open-hardware boards, scored by KiCad · GitHub*. https://github.com/Koppar-AI/autorouter-bench
29. *PCB-B : B LLM P C B P R*. https://proceedings.iclr.cc/paper_files/paper/2026/file/051f3997af1dd65da8e14397b6a72f8e-Paper-Conference.pdf
30. *hn.algolia.com*. https://hn.algolia.com/api/v1/items/50085553
31. *hn.algolia.com*. https://hn.algolia.com/api/v1/items/43499992
32. *hn.algolia.com*. https://hn.algolia.com/api/v1/items/46294254
33. *Reddit - The heart of the internet*. https://www.reddit.com/r/KiCad/comments/1ml793m/question_about_trace_routing
34. *Initial Detailed Routing Contest at ISPD 2019*. http://www.ispd.cc/contests/19/index.htm
35. *WARG*. https://uwarg-docs.atlassian.net/wiki/spaces/EL/pages/2173501609/PCB+Layout+Review+Checklists
36. *PCB Design Review Checklist | Blog | Altium*. http://resources.altium.com/p/pcb-design-and-review-checklist
37. *Our WIKI has an excellent write-up about the present state of AI electronics design: pros, cons, guides, pitfalls, and gotchas. : r/electronics*. https://www.reddit.com/r/electronics/comments/1xh9agp/our_wiki_has_an_excellent_writeup_about_the?sort=new
38. *AI-designed PCB? How do I double check this? : r/AskElectronics*. https://www.reddit.com/r/AskElectronics/comments/1mtwumo/aidesigned_pcb_how_do_i_double_check_this
39. *Reddit - The heart of the internet*. https://www.reddit.com/r/PrintedCircuitBoard/comments/1qyaaye/autorouter_in_altium_or_pads
40. *Reliable benchmarking: requirements and solutions | International Journal on Software Tools for Technology Transfer | Springer Nature Link*. https://link.springer.com/article/10.1007/s10009-017-0469-y
41. *Pre Production Checklist*. https://www.labcenter.com/documentation/mergedProjects/PCB%20Layout%20Manual/OUTPUT_FOR_MANUFACTURE/Pre_Production_Checklist.htm
42. *Introduction of ISPD19 Contest Problem*. http://www.ispd.cc/contests/19/Introduction_of_ISPD19_Contest_Problem.pdf
43. *KiCad Version 11.0.0 Release Candidate 1 Available*. https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available
44. *Diode*. https://www.diode.computer/
45. *GitHub - diodeinc/pcb: PCB tooling by Diode Computers, Inc. · GitHub*. https://github.com/diodeinc/pcb
46. *KiCad 10.0.9 Release*. https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release
47. *Siemens advances self-verifying AI workflows for EDA | Siemens*. https://news.siemens.com/en-us/siemens-nvidia-dac-2026/
48. *Cathode: Design your circuit board with AI*. https://cathode.ai/
49. *KiCad 10.0.8 Release*. https://www.kicad.org/blog/2026/10/KiCad-10.0.8-Release
50. *Public Release Notes | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/historical-release-notes
51. *Flux - Pricing for Build, Pro, Teams, and Enterprise Plans*. https://www.flux.ai/pricing
52. *GitHub - tscircuit/tscircuit: Create real electronics with Typescript and React · GitHub*. https://github.com/tscircuit/tscircuit
53. *Quilter: Physics-Driven AI for PCB Design and Layout*. https://www.quilter.ai/
54. *Automate PCB P&R Tasks with Allegro X AI for Design in Minutes | Cadence*. https://www.cadence.com/en_US/home/resources/videos/tools/pcb-design-analysis/automate-pcb-pr-tasks-with-allegro-x-ai-for-design-in-minutes.html
55. *JITX - Software-defined electronics*. https://www.jitx.com/
56. *July 2026 Major Product Update – What’s New - Fusion Blog*. https://www.autodesk.com/products/fusion-360/blog/july-2026-major-product-update-whats-new
57. *AI PCB Routing for Engineering Teams | DeepPCB*. https://deeppcb.com/
58. *Any Info On Push And Shove Upgrade*. https://forum.kicad.info/t/any-info-on-push-and-shove-upgrade/60022.json
59. *Orthoroute Or A New Autorouter Plugin For Ipc Apis*. https://forum.kicad.info/t/orthoroute-or-a-new-autorouter-plugin-for-ipc-apis/65177.json
60. *Trouting A New Autorouter Plugin For Kicad 9 And 10 Looking For Testers*. https://forum.kicad.info/t/trouting-a-new-autorouter-plugin-for-kicad-9-and-10-looking-for-testers/72457.json
61. *New Auto Router Plugin Kicadroutingtools*. https://forum.kicad.info/t/new-auto-router-plugin-kicadroutingtools/66877.json
62. *GitHub - PCBench/PCBench · GitHub*. https://github.com/PCBench/PCBench
63. *bshada/open-schematics · Datasets at Hugging Face*. https://huggingface.co/datasets/bshada/open-schematics
64. *GitHub - esunalabs/realpcb: RealPCB: a benchmark for AI agents laying out real production circuit boards. Public tasks (Harbor format) and grader. · GitHub*. https://github.com/esunalabs/realpcb
65. *OmniEDA/OmniRouting · Datasets at Hugging Face*. https://huggingface.co/datasets/OmniEDA/OmniRouting
66. *GitHub - mgwalkerjr95/ai-pcb-layout-boards: Finished boards from a test of AI agents doing PCB layout in KiCad: two test boards, 21 layouts, the starting kit and the judge. · GitHub*. https://github.com/mgwalkerjr95/ai-pcb-layout-boards
67. *GitHub - punkfab/pcb-corpus: 235 real KiCad boards from open-source hardware repositories, prepared as a placement and routing benchmark · GitHub*. https://github.com/punkfab/pcb-corpus
68. *PCBWorld: A Benchmark Environmentfor Engine-Grounded PCB Design Automation*. https://arxiv.org/html/2607.05915v4
69. *Hzou9/PCBSchemaGen-Benchmarks · Datasets at Hugging Face*. https://huggingface.co/datasets/Hzou9/PCBSchemaGen-Benchmarks
