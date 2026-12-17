# PCB Route Quality: Metrics, Algorithms and Designer Acceptance

## Executive Summary

- **Acceptance is conditional, not a single score**: A board must preserve electrical and manufacturing intent, be connected as intended, and be understandable and economical to finish. A small 2019 interview study found that setup and repair costs discouraged autorouting, while interactive assistance was better received. This is qualitative evidence, not an industry-wide estimate. [1] (study)
- **Measure more than completion**: Altium explicitly identifies corners, segments, acute angles and length as route-quality measures. Add corridor spacing, bus ordering, pad exits and electrical-intent checks, but label new proxies as project-defined rather than established industry standards. [7] (Altium documentation)
- **Do not invent a human baseline**: The evidence reviewed does not establish typical human-routed values for bends, jogs, spacing variance or detour ratio across board classes. Collect paired human examples before setting acceptance thresholds. The 2024 entropy paper concerns local bus order and aggregation, not a universal aesthetic score. [15] (IEEE paper)
- **Repair cost is a first-class outcome**: A KiCad forum participant warned in 2024 that finishing and electromagnetic-compatibility cleanup after a nominally 95%-routed result can cost more than routing manually. Treat this as a reported experience, not a measured population result. [2] (discussion)
- **The safest first improvements are local and reviewable**: KiCad’s open PNS optimizer and Altium’s glossing describe segment and corner cleanup; neither establishes an expected gain for this router’s boards. Evaluate small, topology-preserving changes with deterministic rollback. [8] [7] (KiCad optimizer; Altium)
- **Protect intentional geometry**: In a 2026 Cadence community tip, smoothing is reported as capable of removing phase tuning. Preserve tuned regions, differential pairs and locked critical routes unless an operation understands their constraints. [11] (Cadence)
- **Give the designer a bounded job**: Altium describes ActiveRoute as guided routing of selected nets, not an autonomous whole-board router. Selected-net, corridor, fanout-only and tune-only workflows are better acceptance targets than a mandatory global polish. [16] (ActiveRoute documentation)
- **Prioritize evidence-generating passes**: First build a quality report and human-review protocol, then test conservative cleanup, pad exits and selected-corridor spreading. Estimates of effort, benefit and board applicability below are recommendations—not published performance measurements. [10] [2] (Cadence; KiCad discussion)

## Designer acceptance and measurable quality

**Main takeaway:** A designer accepts an automatically routed board when it satisfies the design’s actual intent and is easier to inspect and finish than the alternatives. DRC-clean geometry is a necessary gate for the specified project, but it is not proof of signal integrity, return-current quality or designer approval.

### What designers report

The following are individual experiences, not a representative survey. Each complaint maps to a check or review question; the mapping is this report’s proposal.

| Dated first-person evidence | Checkable complaint and metric mapping |
|---|---|
| **2025:** A KiCad user reported apparently unconnected ends; the discussion identified the pictured feature as a cosmetic copper overhang rather than necessarily an electrically disconnected trace. [4] (thread) | **M2, M7:** distinguish a true dangling branch from overlap inside a pad. Display both the graph and the visible geometry; do not automatically delete a feature merely because it looks like an antenna. |
| **2024:** A KiCad discussion warns that long tracks can cut a ground plane into pieces and distinguishes noisy digital from sensitive analog and high-current contexts. [3] (thread) | **M3, M14:** flag changed plane connectivity and crossings of user-designated return regions. A two-dimensional clearance check alone cannot establish return-current adequacy. |
| **2024:** A KiCad participant describes the last **5%** and subsequent cleanup as potentially more expensive than manual routing. [2] (thread) | **M1, M15:** record unfinished connections and timed repair effort, not just the percentage routed. Report where intervention is required. |
| **2023:** A Fusion Electronics user reported that a simple autoroute missed opportunities for straight paths. [5] (thread) | **M4–M6:** identify locally avoidable detours, bends and short jogs. An apparent straight path still has to pass the actual rule and topology checks. |
| **2023:** An EEVblog participant advised manual attention to power, bypass and other critical routing before letting automation handle less critical digital work. This is an opinion about a class of designs, not a controlled comparison. [6] (discussion) | **M3, M13–M14:** permit protected nets and explicitly verify widths, pad connections and return paths. Do not infer that all one- or two-layer autorouting is unsuitable. |

For older structured evidence, the 2019 *Beyond Schematic Capture* study included 15 participants with varied backgrounds. Only two reported using autorouting, and only for simple designs; participants also described the burden of configuring or fixing automated output. One participant said, “auto routers are terrible” but liked push-and-shove routing. This small qualitative sample cannot establish how often experienced designers reject a particular modern router. [1] [1] (paper)

### A compact measurement contract

The table contains **15 metrics**, including the conventional completion, length and via measures needed to interpret the requested additional ones. **Source-defined** means a source explicitly describes that kind of quantity; **proposed** means the precise definition below is an operational proxy for this project. None of the proposed thresholds is a claimed human baseline.

| ID and metric | Definition and interpretation |
|---|---|
| **M1. Unfinished connections** | Count required logical connections still unrouted; separately report net and board completion. Source-defined reporting category. An unfinished board is not equivalent to a complete board with attractive tracks. [20] |
| **M2. New violations and connectivity defects** | Count new DRC violations and lost required connections relative to the input; target **zero new errors** under the supplied hard gate. Also report true dangling copper separately. This is a project acceptance condition, not proof of electrical correctness. |
| **M3. Protected-intent regressions** | Count changes to locked routes or declared critical-net, width, return-region and electrical constraints. Where no intent is encoded, report **unknown**, not zero. Proposed. |
| **M4. Length and detour** | Per connection, report routed centerline length and the ratio to an explicitly stated lower bound, such as straight-line endpoint distance. For a zero-distance pair the ratio is undefined; for branches state the decomposition. A high ratio identifies a review candidate, not necessarily a bad route. Altium’s routed-length definition also includes vertical via traversal, so label whether that is included. [17] |
| **M5. Via transitions and regularity** | Count layer transitions per connection; separately report a local fanout’s via-to-pad distances and positional dispersion. The latter is proposed and meaningful only within comparable pad groups. Do not equate visual regularity with electrical correctness. |
| **M6. Bends and acute corners** | Count direction changes after merging collinear geometry; distinguish corner count from turn angle and flag acute copper geometry by a declared convention. Altium explicitly names corners and acute angles as gloss measures. [7] |
| **M7. Segments, jogs and stubs** | Count canonical segments; separately count short reversal or offset patterns using a declared scale tied to trace width. Count electrically dangling branches and their lengths. Keep manufacturing-useful or intentional stubs classified separately; a tuning pattern is not a disposable jog. Proposed decomposition; segment count is vendor-supported. [7] |
| **M8. Wrong-way distance** | Fraction of routed length contrary to a **user-declared** preferred direction for that layer or corridor. Mark not applicable if no preference exists. A wrong-way segment can be necessary; this is diagnostic, not a universal defect. Proposed. |
| **M9. Clearance margin and hugging** | For relevant parallel runs, sample actual edge-to-edge spacing minus required clearance; report minimum and distribution, plus length near the rule boundary. Separate obstacle hugging from pair-coupled spacing. More clearance is not always better. Proposed. |
| **M10. Channel spacing uniformity** | Within a declared group of comparable parallel tracks, report dispersion of adjacent gaps after excluding fanout and obstacle transitions. Cadence describes spreading lines within a channel; the dispersion statistic is proposed. [10] |
| **M11. Bus coherence** | For a declared bus and corridor, measure adjacent-order inversions, crossings or layer changes, and the fraction of length routed together. A 2024 paper proposes two-dimensional image entropy for local routing order and aggregation; it is not a substitute for net-aware electrical checks. [15] |
| **M12. Differential-pair symmetry** | Report per-pair length difference, separation excursions and asymmetry of transitions against the actual project rules. A source recommends end-to-end symmetry; a visually symmetric pair is not automatically impedance-correct. [18] |
| **M13. Tuning and meander preservation** | Report change in length or delay against each declared target, plus changes to protected tuning geometry. Do not minimize meander count indiscriminately: intentional length compensation may be necessary. The 2026 Cadence warning demonstrates the risk. [11] |
| **M14. Return path and plane impact** | Count or visualize declared return-region crossings and changes to plane connectivity after refill; flag locations for electrical review. This is a proposed proxy, not a field-solver or EMC verdict. [3] |
| **M15. Human finishing effort** | Blind or counterbalanced review: time to accepted board, number of interventions, reasons for rejection and reviewer confidence. Record board class and reviewer expertise. This is the outcome metric against which the other proxies should be validated. [2] |

**Typical values:** No defensible cross-board human-routed baseline was found for these metrics. A protocol-specific length-matching limit, where specified by a component vendor, is a design constraint—not a typical human-routing value. Likewise, Altium’s board and net reports describe counts and lengths, not a validated aesthetic grade. [20] [21] (Altium reporting documentation)

Use distributions and local annotations rather than one weighted score: a lower bend count cannot compensate for a broken connection or damaged tuning. Normalize counts by connection or routed length only alongside absolute values; otherwise a tiny board and a dense board can appear deceptively comparable.

## Geometry cleanup and clearance distribution

**Main takeaway:** Local glossing is well supported as a product feature; its benefit and safety on this project remain to be measured. Preserve connectivity and corridor topology first, and make more aggressive rerouting opt-in.

**KiCad PNS.** The open optimizer documentation and C++ implementation describe shortening and reducing corners, including merging obtuse segments and pad-related optimization. Its header names segment merging, smart pads and fanout cleanup. The routing code also uses corner modes; smart-pad behavior has mode-specific constraints. These are useful implementation references, not evidence that copying PNS wholesale will improve this router. Check KiCad’s license and integration boundary before reusing code. [8] [22] [9] [23]

**Altium Gloss versus Retrace.** Altium describes glossing in terms of fewer corners and segments, removal of acute angles and reduced length. Its current gloss panel also distinguishes ordinary cleanup of overlapping track segments from optional gloss effort. Retrace is the more rule-oriented operation, including adapting routing to changed rules; it should not be assumed identical to a conservative geometry-only gloss. The documentation supports the existence and intended objectives of these operations, not a measured designer-preference advantage on the present corpus. [7] [24] (gloss and retrace)

**Cadence and Specctra.** Cadence describes spreading clines across a channel bounded by pins or vias, a useful precedent for selected-area spacing rather than global equalization. The older Specctra tutorial describes **clean**, **spread** and **miter** operations: clean is not merely collinear merging, because it can rip up and reroute connections; spreading and corner conversion have different effects and should be independently selectable. The tutorial’s age limits what it proves about current products. [10] [12] (Cadence cleanup discussion)

**A 2026 research example.** A Scientific Reports paper describes an obstacle-aware wire-shape post-process for producing 135-degree geometry from rectilinear paths. In its experiments the authors report unchanged routability and via count, with a slight wirelength and runtime increase. This supports testing a local shape conversion; it does **not** establish that its underlying routing method should be adopted, nor that its experiment predicts results for these boards. [13] [13]

A practical conservative pass can canonicalize a selected chain, propose a shorter or less fragmented equivalent path in the same local corridor, and commit only after the existing exact verifier and connectivity checks accept it. Stable object ordering and deterministic tie-breaking are implementation requirements for this project. A rubber-band or pull-tight operation is a useful conceptual model—shorten a path while respecting obstacles—but the reviewed evidence did not establish a particular open implementation or a universally safe algorithm. Treat topological equivalence and tuned-region protection as explicit preconditions, not consequences of a prettier path.

Do not apply spreading everywhere. Hugging a boundary can reserve a useful corridor, maintain a controlled pair gap, or protect an area for later work. A selected-corridor experiment should preserve ordering and endpoints, compare minimum clearance **and** remaining usable space, and show the before/after overlay. Equal gaps are an aesthetic or manufacturability hypothesis, not a universal electrical rule.

## Fanout, buses and electrical intent

**Main takeaway:** A pass that improves a single line can damage a coupled structure. Fanouts, differential pairs, planes and tuning need group-level constraints and explicit exclusions.

**Pad exits and via fanout.** Generate candidate pad-exit patterns from the pad’s geometry and legal approach directions; compare short local segments, acute entries and unnecessary direction changes while preserving the electrical connection and clearance. Within a repeated pad array, report via-to-pad offsets and alignments, then offer a selected-group cleanup. Regularity is helpful for inspection only when pad escape constraints and other nets permit it. KiCad’s smart-pad and fanout-cleanup identifiers are evidence that these are recognized optimization areas, not proof that a uniform template is always correct. [8] [9] (KiCad source)

**Bus tidying.** On an explicitly selected group, identify a shared channel, retain net order and endpoints, and propose parallelized runs or smoother transitions. Measure gap distribution and order inversions before and after. The 2024 IEEE work’s image-entropy approach captures local routing order and aggregation, but the available abstract does not establish electrical correctness or a human-quality threshold. Cadence’s channel-spreading feature is a closer product precedent for a bounded operation. [15] [10] (IEEE; Cadence)

**Differential pairs and tuning.** Treat the pair as one coupled object. Check both conductors’ lengths, gap and transition symmetry against the actual rule set, not a universal visual ideal. Preserve tuning zones and delay targets; the 2026 Cadence warning that smoothing can strip phase tuning is direct counterevidence to indiscriminate segment minimization. If delay, impedance or return-path information is unavailable, report that limitation and require review. [18] [11] (Cadence warning)

**Vias, stubs and layer changes.** A candidate removing two transitions can reduce manufacturing complexity and visual clutter, but only if connectivity, constraints and the intended return path survive. A via barrel stub is different from an unconnected copper branch: at high frequencies a barrel stub can cause reflections and resonance, and changing its fabrication treatment is not just a drawing cleanup. [25] A designer may intentionally retain a transition, a test feature or a length-matching structure. Flag uncertain cases rather than deleting them.

**Corners, RF and flex.** Altium documents miter and curve corner options; the 2026 geometry paper demonstrates one obstacle-aware corner transformation. [26] [13] (Altium panel; paper) For high-speed transmission lines, vendor guidance warns that right-angle bends can create impedance discontinuities; that is a signal-specific reason to investigate geometry, not proof that every 90-degree corner on a low-speed board is defective. [27] Flex routing also requires knowledge of the physical bend region: an attractive curved route in the layout is not automatically the right shape through a bend. Do not force arcs as a global aesthetic default.

## Designer-guided workflows and style

**Main takeaway:** The most credible interface is a constrained assistant: the designer chooses the scope and intent, inspects a proposal, and can reject it without losing work.

Altium’s ActiveRoute documentation, updated in 2026, explicitly calls the feature a guided interactive router for selected nets rather than an autorouter. Its route guide gives the user a way to specify a desired corridor. The same documentation describes separate gloss and retrace operations on completed routes. This separation makes a useful contract: **route**, **finish**, **clean**, and **change rules** should be distinguishable actions, not an opaque button. [16] [16]

KiCad documents manual and guided routing for individual tracks and differential pairs, including selected-connection completion. In the 2024 forum discussion, a user specifically requested routing selected tracks and another described KiCad’s selected finish action. These examples support integrating with familiar selection and preview conventions rather than assuming users want whole-board automation. [25] [2] (KiCad discussion)

Offer the following as **workflow targets**, not claims that all are already implemented or that every one requires a new routing algorithm:

1. **Selected nets or connections:** show what will and will not be modified; allow protected nets and a local undo.
2. **Sketch or corridor guide:** constrain a proposed bus or group to a designer-indicated region, with a clear failure result when it cannot fit.
3. **Fanout only:** stop after legal pad escapes or selected via placement; leave long routes for the designer.
4. **Tune only:** operate only on declared tuning regions and targets; show resulting length or delay and do not silently retune unrelated nets.
5. **Polish only:** generate a before/after diff and preserve topology and declared intent unless the user explicitly authorizes more.

For “route in the style of this board,” begin with **descriptive matching**, not a generative promise. Infer candidate direction frequencies, corner styles, common pad exits and spacing distributions from a designer-selected reference region. Show the inferred profile and apply it only as a tie-breaker among legal candidates. The reference may contain different net classes, deliberately tuned traces or inherited defects; copying it globally can reproduce errors. Research on GPCB claims to learn routing strategies from human experts, but the reviewed evidence does not demonstrate faithful style transfer or improved acceptance on this project’s designs. [19] Likewise, a future conference abstract on any-angle high-speed routing is not evidence that a post-processing style feature is ready for this project. [28]

## Validation and synthesis

**Main takeaway:** Rank changes on three axes: safety and intent preservation, measured human finishing effort, and implementation cost. Visual simplification alone is not an acceptance result.

### Evaluation protocol

Use the supplied **29-board, 2–6-layer, 20–1,458-connection corpus** as the first paired regression set; these are project-provided characteristics, not independent findings. Preserve the existing exact continuous verifier and the **zero-new-DRC** hard gate. Do not count a cleaner incomplete board as a completed board. Record separately: routing completion, new errors, retained connectivity, each applicable metric, runtime, and number of changed objects. Freeze inputs and compare identical boards before and after each pass.

Test small and large cases separately. A pass can make an obvious improvement on a sparse two-layer board yet consume a critical corridor on a dense six-layer design. Include at least one example each of a pad array, a narrow channel, a protected tuned pair, a ground-sensitive area and a deliberate stub or test feature. Refill zones before comparing plane-related diagnostics. Where the board contains no encoded electrical intent, label that coverage gap rather than treating it as verified.

For determinism, run the same inputs across supported operating systems and available thread counts. Compare canonical serialized geometry, rule results and metric reports; investigate ordering differences even if both outputs are legal. Candidate generation, selection, rollback and reporting must all use stable ordering and tie-breaking. This is a proposed verification protocol, not a claim that any cited commercial product has the same determinism guarantee.

For acceptance, recruit experienced designers and disclose the small sample. Present matched before/after examples in counterbalanced order, ideally without product labels. Ask which they would ship, what must be changed, and how long it takes to finish. Preserve a human-routed comparator with comparable placement, stackup and rules where possible. A reduction in bends that increases finishing time is a failed quality hypothesis. The 2024 small-board comparison already illustrates that visually preferred orthogonal routing can trade off against longer paths and more vias; its example is not a universal baseline. [14] (Gulyás, 2024)

The 2025–2026 evidence is especially relevant to regression design: the 2025 apparent dangling-end report illustrates a visual-versus-connectivity distinction; the 2026 Cadence tip illustrates loss of intentional tuning; and the 2026 geometry study illustrates a measurable tradeoff rather than a free improvement. Older vendor documentation and the 2019 study establish precedents but should not be mistaken for current population estimates. [4] [11] [13]

### Ranked recommendations

**Cost and benefit labels below are the report’s estimates**, not measured project results. Low/medium/high refer to relative engineering effort or expected potential; board-size applicability is a hypothesis to test. Every mutating pass remains behind the existing verifier and must preserve explicitly protected intent.

| Rank | Pass or capability; evidence and requirements | Expected benefit; applicable boards; build cost and principal risk | Cheapest falsifying experiment |
|---|---|---|---|
| **1** | **Quality report and review harness.** Implement M1–M15 where data exists, with unknowns explicit; vendor metrics and the cleanup-cost complaint motivate it. [7] [2] | High decision value across **all 29 boards**; **medium** cost. Risk: proxies reward attractive but electrically inferior routes. | Score one sparse and one dense board and have two designers identify whether flagged locations correspond to real work. |
| **2** | **Transactional local segment cleanup.** Merge duplicate/collinear geometry and test bounded corner simplification; PNS and Altium provide precedents. [8] [24] | Potentially high on fragmented routes of **any size**; **low–medium** cost. Risk: changing junctions or intentional features. | Apply to one fragmented net and one branched net; reject if connectivity, DRC or protected geometry changes. |
| **3** | **Protected-region and tuning guard.** Exclude locked, tuned and critical structures unless their rules are available; motivated by Cadence’s 2026 warning. [11] | High safety value, especially **dense/high-speed boards**; **medium** cost. Risk: incomplete intent metadata gives false confidence. | Smooth a deliberately tuned sample and check that geometry and target remain unchanged; verify an unlabelled region is reported unknown. |
| **4** | **Pad-entry and fanout cleanup.** Compare legal local exits and optionally regularize a selected pad group; use PNS smart-pad ideas, not a blanket template. [8] [9] | Medium potential on **fine-pitch or repeated arrays**, modest on simple boards; **medium** cost. Risk: damaged escape space or pair geometry. | Test one connector and one fine-pitch array; ask a designer whether the preferred result actually reduces edits. |
| **5** | **Selected-channel spread and bus tidy.** Preserve net order and endpoints; compare spacing and usable corridor. Cadence describes channel spreading. [10] | Medium potential on **bus-heavy medium/large boards**; **medium–high** cost. Risk: spending reserved space or disturbing coupling. | Spread one selected corridor; reject if minimum clearance, order, or a protected neighbor regresses, or reviewers prefer the original. |
| **6** | **Remove demonstrably needless transitions.** Propose a local same-layer replacement, with topology and intent checks. Specctra’s older clean operation supplies precedent but is more aggressive than this proposal. [12] | Medium potential where repeated transitions occur, especially **multilayer boards**; **medium–high** cost. Risk: a needed return path or tuning change. | Find one two-transition detour and attempt a verified replacement; retain the original if a designer cannot confirm its intent. |
| **7** | **Selected shape conversion.** Offer 45-degree/miter or arc treatment only for compatible net classes and with exact geometry checking; 2026 work reports a wirelength tradeoff. [13] [13] | Low–medium general benefit; potentially higher for **declared RF or flex cases**; **medium** cost. Risk: impedance, bend-region or clearance regression. | Convert one low-speed corner and one protected high-speed example; confirm that the latter is excluded absent appropriate rules. |
| **8** | **Guided, selected-scope preview.** Expose route, fanout, polish and tune as separate bounded actions with before/after review; ActiveRoute is a workflow precedent. [16] | High trust potential across **all sizes**; **medium–high** UI/integration cost. Risk: interface complexity or misleading preview. | User-test a mockup on one partial board; reject the design if users cannot identify changed and protected nets. |
| **9** | **Reference-style tie-breaker.** Describe local angle and spacing patterns from a selected reference; use only after legality and intent. Human-expert-learning research is exploratory evidence, not a proven style-transfer result. [19] | Uncertain benefit, chiefly on **boards with a suitable reference**; **high** cost. Risk: reproducing defects or conflating net classes. | Blindly compare two legal candidate routes with and without a reference-derived tie-breaker; stop if reviewers cannot reliably prefer the match. |

### Searched for but not established

- **Human baselines:** representative numerical distributions for bends, jogs, detour ratios, spacing uniformity and via regularity by board class and designer experience were not established. No universal acceptance threshold should be inferred.
- **Recent user research:** a representative 2022–2026 survey linking specific route metrics to experienced-designer acceptance was not found in the reviewed evidence. Forum comments and the older 15-person study are useful hypotheses, not substitutes.
- **Outlet coverage:** the retained, quotable examples are strongest for KiCad, EEVblog and Autodesk/Fusion. Equivalent dated, first-person complaints were not established here for every requested Reddit, Hackaday, Stack Exchange, Altium and Cadence community; absence from this report is not evidence of absence from those communities.
- **TopoR and pull-tight:** a sufficiently detailed primary account of TopoR’s arc-smoothing implementation, and a directly comparable open rubber-band implementation with measured designer outcomes, were not established. Do not infer their algorithms from product appearance.
- **Electrical validation:** no source establishes that the project’s geometric verifier alone proves impedance, EMC, power integrity, flex life or return-current quality. Those remain dependent on encoded rules and appropriate specialist analysis.
- **Project-specific gains:** no published before/after result was found for these proposed passes on the supplied 29-board corpus. The ranked benefits, costs and experiments are explicitly estimates until tested.

## References

1. *Beyond Schematic Capture*. https://dl.acm.org/doi/fullHtml/10.1145/3290605.3300513
2. *An alternative freerouting plugin - External Plugins - KiCad.info Forums*. https://forum.kicad.info/t/an-alternative-freerouting-plugin/52736
3. *Does the freerouting plugin do all the work? - External Plugins - KiCad.info Forums*. https://forum.kicad.info/t/does-the-freerouting-plugin-do-all-the-work/54080
4. *Autorouter generates unconnected ends - External Plugins - KiCad.info Forums*. https://forum.kicad.info/t/autorouter-generates-unconnected-ends/63412
5. *Auto Routing Not Ideal - Autodesk Community*. https://forums.autodesk.com/t5/fusion-electronics-forum/auto-routing-not-ideal/td-p/12332687
6. *EEVblog 1535 - DeepPCB AI AutoRouting TESTED! - Page 2*. https://www.eevblog.com/forum/blog/eevblog-1535-deeppcb-ai-autorouting-tested!/25
7. *Re-routing & Rearranging Existing Routes | NEXUS Client 3.2 Technical Documentation*. https://www.altium.com/documentation/altium-nexus/rerouting-rearranging-existing-routes-pcb?version=3.2
8. *KiCad PCB EDA Suite: PNS::OPTIMIZER Class Reference*. https://docs.kicad.org/doxygen/classPNS_1_1OPTIMIZER.html
9. *KiCad/kicad-source-mirror/pcbnew/router/pns_optimizer.h*. https://github.com/KiCad/kicad-source-mirror/blob/master/pcbnew/router/pns_optimizer.h
10. *IC Packagers: Routing Clean-Up Prior to Manufacturing - System, PCB, & Package Design - Cadence Blogs - Cadence Community*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/routing-clean-up-prior-to-manufacturing
11. *Tip: Smooth Your Clines Without Breaking Phase Tuning - Allegro X PCB Editor - PCB Design & IC Packaging (Allegro X) - Cadence Community*. https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-pcb-editor/66003/tip-smooth-your-clines-without-breaking-phase-tuning
12. *SPECCTRA Tutorial*. https://www.eltm.ru/old/store/tutorial.pdf
13. *3D LineExplore: a 3D line exploration method for multi-layer PCB geometric routing | Scientific Reports*. https://www.nature.com/articles/s41598-026-36925-0
14. *Evaluating the Effectiveness of Autorouting in PCB Design*. https://www.mdpi.com/2673-4591/79/1/60
15. *ieeexplore.ieee.org*. https://ieeexplore.ieee.org/document/10652716
16. *ActiveRoute | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/routing/activeroute
17. *Understanding Connectivity on Your PCB | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/understanding-connectivity
18. *3.6. PCB Traces - 2026-06-12*. https://docs.altera.com/r/docs/821801/current/pcb-design-guidelines-hssi-emif-mipi-true-differential-pdn-user-guide/pcb-traces
19. *GPCB Routing: Generative Pre-Trained Transformers Based Printed Circuit Board Routing Method*. https://gc.sjtu.edu.cn/~wkqian/papers/Chen_Tu_Wang_Zheng_Liu_Bai_He_Qian_GPCB_Routing_Generative_Pre-Trained_Transformers_Based_Printed_Circuit_Board_Routing_Method.pdf
20. *Reports | Altium CircuitMaker Technical Documentation*. https://www.altium.com/documentation/altium-circuitmaker/generate-reports-from-pcb?version=4.0
21. *Board Report | NEXUS Client 4, 3.2, 3.1 and 3.0 Technical Documentation*. https://www.altium.com/documentation/altium-nexus/pcb-dlg-reportformboard-report-ad?version=4
22. *KiCad/kicad-source-mirror/pcbnew/router/pns_optimizer.cpp*. https://github.com/KiCad/kicad-source-mirror/blob/master/pcbnew/router/pns_optimizer.cpp
23. *KiCad/kicad-source-mirror/pcbnew/router/pns_line_placer.cpp*. https://github.com/KiCad/kicad-source-mirror/blob/master/pcbnew/router/pns_line_placer.cpp
24. *Interactive Routing | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/gloss-and-retrace-panel
25. *Table of Contents*. https://docs.kicad.org/master/en/pcbnew/pcbnew.html
26. *Interactive Routing | Altium Designer Technical Documentation*. https://altium.com/documentation/altium-designer/modifying-the-routing-ad?version=20.0
27. *5.1.5.6.4. Right-Angle Bends Related to a Transmission Path - 2025-12-16*. https://docs.altera.com/r/docs/683073/current/an-958-board-design-guidelines/right-angle-bends-related-to-a-transmission-path
28. *Program for Monday, January 25th, 2027*. https://easychair.org/smart-program/ASP-DAC2027/2027-01-25.html
