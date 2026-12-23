# Executable Placement Intent for KiCad Automation

## Executive Summary

- **Make the diagram an interface, not the authority**: KiCad 10 distinguishes channel selection, reusable layout and DRC constraints. Preserve those distinctions in the placer’s internal model rather than treating every drawn region as an enforced placement fence. [8][8]
- **Add package-aware ports and orientation intent**: Cypress explicitly rotates pin locations when evaluating wirelength and conflicts; its legal component orientations are 0°, 90°, 180° and 270°. This supports optimizing the actual escape geometry, not merely block centers. It does not establish that manually drawn pin-group diagrams improve finished boards. [10][10]
- **Attach conditions to every numeric rule**: IPC-7351’s published scope explicitly ties its courtyard mounting conditions to reflow soldering and requires adjustments for other processes. A single universal block clearance is not justified. [5]
- **Keep geometry checks separate from electrical adequacy**: KiCad’s courtyard-clearance rule generates no errors for a footprint without a courtyard. Missing geometry must therefore be a separate validation failure in an automation pipeline. [8]
- **Use routed outcomes to validate heuristics**: NS-Place reports improvements on 14 PCB designs, but Cypress later documents legalization failures and cases where larger crossing scores accompany better routability. Neither HPWL nor crossings alone is a sufficient acceptance criterion. [11][11][9][9]
- **Treat LLM output as proposals**: OmniLayout’s September 2026 revision distinguishes relational preservation from agreement with an expert reference. That distinction is essential: matching one reference placement is not proof of electrical correctness. [14][14]

**Evidence labels used below:** **A** means a primary document directly confirms a feature, definition or stated requirement; **B** means an author or vendor reports a benefit without independent confirmation here; **C** means the requested capability, clause, format or measurement was not verified. Recommendations are explicitly identified as engineering proposals. This is a partial evidence assessment, not a completed conformance review of every named product or standard. Documentation without an established publication date is identified by its version or as undated; it should not be read as a verified introduction date.

## Standards and physical planning

**The useful extension is conditional, traceable physical intent—not a new supposedly universal placement-diagram standard.** IPC’s own checklist assigns component placement to the IPC-222X family and package-specific documents, while land-pattern work belongs to IPC-7351/7352. That establishes relevant standards families, not a mandatory block-and-pin-group notation. **A**, IPC checklist, February 2024. [1][1][1]

The publicly available scope and contents of **IPC-2221C, December 2023**, include component placement, orientation and accessibility. Its scope addresses electrical integrity, packaging, manufacturability and application requirements together. Its purpose says to use it with the applicable sectional standard; it is not an assembly acceptance document. **A**, official scope and contents. This argues for a typed requirement record containing the applicable assembly process, board technology, voltage/environment and source revision—not an unlabeled distance annotation. [2][2][2]

| Requested source | Confirmed scope or useful limitation | What remains unverified |
|---|---|---|
| IPC-2221C, December 2023 | Generic board design; placement, orientation, accessibility and multiple competing design concerns | A clause requiring a pre-layout block/pin-group diagram; current numeric placement clauses beyond the public excerpt |
| IPC-2222B, October 2020 | Official revision table identifies the rigid-organic-board sectional standard | Detailed floorplanning requirements and numeric clauses |
| IPC-7351, 2005 public scope | Land patterns and mounting conditions; courtyard guidance is process-dependent | A universal clearance applicable to all packages and assembly processes |
| IPC-D-325A, May 1995 | Official revision table says it is partially superseded; remaining documentation requirements continue to apply | A mandatory executable placement-plan representation |

The revision facts are from the official IPC revision table; the mounting-condition qualification is from IPC-7351’s public scope. **A**. [3][3][4][5]

A historical example illustrates the danger of stripping conditions: the **February 1998 IPC-2221** text recommends a **0.5 mm** placement grid, **0.05 mm** when necessary, and preferably **1.5 mm** component-to-edge separation for placement, soldering and test fixturing. These are historical, qualified recommendations, **not verified current IPC-2221C limits**. The original text also explicitly lists thermal, functional, electrical, manufacturing, vibration and test considerations that can compete. **A for historical wording only**, archived standard. [6][6][6]

**C:** This assessment does not establish a textbook mandate, a complete semiconductor-vendor numeric-rule inventory, or a controlled measurement demonstrating the benefit of Reilly-style block/pin-group planning itself. Do not turn advice to group by function into a hard prohibition on interleaving circuitry. The defensible implementation is a requirement with provenance, applicability and an explicit override—not a claim of universal IPC compliance.

## KiCad storage and checking

**Use KiCad’s native objects where their semantics match, and retain a separate semantic model where they do not.** The following distinguishes documented behavior from exact introduction history. Source: KiCad 10 PCB Editor documentation and version-10 board writer, versioned but otherwise undated here.

| Intent/object | Storage or identity | Consumer and limitation | Version evidence |
|---|---|---|---|
| Placement rule area | A board `zone` with placement settings; writer/parser evidence identifies `placement`, `enabled`, `sheetname`, `component_class` and `group` | Selects a multichannel circuit region; do not equate source membership with a universal inside/outside DRC fence | Confirmed in 10; sheet/class behavior also documented in 9; exact first introduction not established |
| Repeat layout | Reference/target channel relationship using sheets, classes or named groups | Copies layout between matching channels; it is a reuse operation, not a general intent solver | Documented in 9 and 10; group-source introduction not established |
| Component class | Named classification assigned to schematic symbols or board footprints | Can scope actual DRC constraints; class membership alone is not a geometric restriction | KiCad 9 release announces component classes |
| Group | Named board object with UUID-member identities | Useful for collective editing and channel identification; not inherently an electrical or placement rule | Present in 10; exact addition version not established |
| Courtyard | Footprint shapes on `F.Courtyard` / `B.Courtyard` | DRC geometry, with missing/malformed definitions handled separately | Confirmed in 10; first introduction not established |
| Custom rule | Project `.kicad_dru`, including `condition` and `constraint` expressions | Enforced only through supported predicates and constraint types | Confirmed in 10; individual predicate introduction dates not established |
| Footprint-owned rule area | Embedded footprint keepout/rule-area geometry | Must remain attached to footprint transforms; exact version and all checker interactions not established here | Incomplete verification |
| Design block with layout | Reusable schematic/layout content | Do not confuse a reusable layout with a general placement-intent contract | KiCad 10 documentation includes board design blocks; exact tokens not verified here |
| Drawing/user layers | Graphical board content | Useful presentation surface; no verified automatic interpretation of arbitrary drawn block/pin-group semantics | No semantic contract established |

The board writer directly emits `sheetname` for a placement-area source; KiCad 10 explicitly defines each channel as a sheet, class or group. **A**. The complete nested syntax should be taken from the version-matched writer/parser, not reconstructed from the abbreviated table above. [7][8][44][45]

There is a useful concrete native DRC example: KiCad 10 documents `A.hasComponentClass('Analog') && B.hasComponentClass('Digital')` with `courtyard_clearance (min 2mm)`. **The 2 mm is an example, not a recommended analog/digital separation.** More importantly, the reference says this constraint produces no errors if a footprint lacks courtyard geometry. The default missing-courtyard violation is listed as Ignore, whereas malformed courtyards are errors. **A**. [8][8][8]

**Recommendation:** implement a semantic-to-native compilation report. For each requested restriction, report **native DRC enforced**, **external checker enforced**, **optimizer preference**, **repeat-layout metadata**, or **display only**. On readback, preserve UUIDs, source selection and unknown fields; reject silent downgrades. Test saves and reloads through the target KiCad version, including mirrored footprints and embedded areas. These are proposed interoperability safeguards, not documented KiCad guarantees.

**C:** Exact addition versions for every token, full design-block serialization and a verified inventory of currently open KiCad issues remain unresolved. Third-party checker bugs are not sufficient evidence of a KiCad defect. Do not advertise full KiCad-10 placement-intent interoperability until those gaps are closed.

## Commercial and programmable tools

**The strongest transferable pattern is the separation of grouping, enforceable regions, routing topology and reusable implementation.** A vendor’s feature description is **A** evidence that the feature is documented, but only **B** evidence of its claimed productivity or board-quality benefit. Undated pages below have no release-specific guarantee.

| Tool | Publicly described intent input | Read/write and pin-group/topology evidence | Assessment |
|---|---|---|---|
| Altium Designer | Rooms and component classes; rooms can constrain components inside/outside regions on a surface layer | Room geometry is stronger than a decorative block; no public neutral room/pin-group roundtrip contract verified | A for room semantics; May 20, 2025 documentation [20][21] |
| Cadence Allegro / Allegro X AI | The requested Constraint Manager, Design Planning/Interconnect Flow Planner, bundles/flows and AI workflow were not sufficiently verified | No verified exact intent format or pin-side contract in this assessment | C; do not substitute Altium Constraint Manager evidence |
| Siemens Xpedition | Schematic clusters and hierarchical placement planning; sketch routing is a separate operation | No verified public semantic floorplan format or automatic pin-side assignment contract | A for described planning features; benefit unmeasured [22][46] |
| Zuken CR-8000 | System Planner functional/physical planning; Scenario EX supports early topology planning | Describes point-to-point, flyby and daisy-chain planning; distinguish System Planner from Design Force execution | A for documented features; B for promotional benefit [23][24] |
| Quilter | Uploaded board/schematic, placement regions and placement controls | Documentation describes native-design input/output and KiCad region association; no generic editable-diagram interchange standard established | A for workflow; B for quality claims [25][26] |
| DeepPCB product | Supported-format FAQ surfaced | Placement-intent semantics and pin-group model not verified; unrelated to the similarly named December 2026 benchmark | C beyond format statement [27] |
| Flux | Conversational placement instructions and functional grouping | Imports are documented; no verified edited placement-diagram reimport or pin-side schema | A for documented interface; C for roundtrip [28][29] |
| JITX | Code-defined physical placement and hierarchical kinematic relationships | Group movement/rotation is a useful model; no verified diagram-import accuracy or neutral intent exchange | A for code-based model; versioned 4.x documentation [30][31] |
| atopile | Not sufficiently established in the retained evidence | No verified constraint roundtrip or supported pin-group contract | C |
| tscircuit | Groups, relative positioning and geometric constraints | Executable source relationships are more precise than freehand graphics; automatic layout is explicitly beta in the cited documentation | A for documented interfaces; no production-quality inference [32][33][34] |
| Circuit Mind | Not sufficiently established in the retained evidence | No verified placement-diagram input/output or measured benefit | C |

The product evidence should not be inflated into a common exchange format. Relevant source destinations include Altium Rooms, Zuken System Planner, JITX kinematic-tree documentation, version 4.4. For entries whose exact source URL or release was not retained in a reliable form, the feature remains a lead rather than an implementation dependency.

**Exchange formats are related but not interchangeable.** IDF exchanges board/component mechanical information, including outlines and keep-in/keep-out information; it is not established here as a semantic bus/pin-group planning language. IDX is XML-based incremental ECAD/MCAD messaging based on ProSTEP EDMD. IPC-2581C, **November 2020**, is a manufacturing-description/data-transfer standard. ODB++ documents component and restriction attributes, but that does not prove lossless roundtrip of an arbitrary functional diagram. **A for these definitions; C for a universal intent contract.** [35][36][37][38]

**Recommendation:** support mechanical restrictions through explicit import adapters, while defining and testing a capability matrix for semantic intent. Exporting a room, manufacturing file or mechanical envelope must never be reported as preserving signal-flow order, bus endpoint order or allowed pin-side assignment unless a field-level mapping is demonstrated.

## Placement research and routability

**Research supports package-aware optimization and legalization, but not accepting an attractive abstract diagram as proof of routability.** The most decision-relevant comparison is between reported routed measurements and proxies.

| Work | Inputs/representation and constraints | Reported evidence and conditions | Transfer limit |
|---|---|---|---|
| NS-Place, ASP-DAC 2022 | Maximum-margin separation between nets; seed proposals, coordinate descent and MILP legalization | Authors report **14 PCB designs**, routed wirelength improvement up to **25%**, vias up to **50%** lower, DRVs **79%** lower against manual/wirelength-minimal placements | B: reported maxima, not universal expectations [11][11] |
| Cypress, ISPD 2025 | PCB netlist with preassigned sides, fixed critical/mechanical parts, spacing/nonoverlap, pin-aware rotations; DREAMPlace/AutoDMP-derived optimization | **10 small + 5 large** benchmarks; Freerouting **1.9.0**, two free copper layers, default settings; routability means routed pin-pair percentage | B: study-specific, not SI/PI/thermal validation [10][10] |
| Complex-constraint PCB placement, DAC 2024 late-breaking paper | Force-directed placement, power-flow anchor points, annealing-based pad alignment and legalization | Abstract supports explicit shapes, spacing and wire-area treatment | C for numerical routed improvement and reusable code/license here [12][12] |
| Hier-RTLMP / RTL-MP | Hierarchical macro/cluster planning and dataflow affinity | Chip-placement research supports the representation idea | No PCB routed benefit established [42][43] |
| PCBAgent, ASP-DAC 2025 | RL placement plus LLM interaction; hard overlap/boundary/spacing constraints | Authors report **17 industrial tasks**; paper excerpt reports approximately **1.04 HPWL** and **0.94 NSLW** relative metrics | Not evidence of a hand-edited block-diagram roundtrip [18][19] |

For Cypress, the paper and conference slides, March 2025 are unusually useful because they expose evaluation conditions. Against human placement on the small suite, the authors report mean HPWL improvement of **54.2%** and **1.5×** shorter track length with equal routability. But these results concern the authors’ benchmark and movable-component assumptions, not an experiment isolating the value of block diagrams. [9][9]

The counterevidence matters more than the headline. Cypress reports net-crossing change versus NS-Place ranging from **963% worse to 69.4% better**, despite higher routability. Its enhanced NS-Place legalizer increased wirelength **1.7×** and crossing **6.3×**, yet improved routability **1.6×**. Unresolved overlaps and legalization timeouts explain part of the baseline difference. Thus one cannot attribute the routed gain solely to a better abstract objective. [9][9][9]

### Which early metrics are defensible?

Use **HPWL = Σₙ[(max xₙ − min xₙ) + (max yₙ − min yₙ)]** as an inexpensive geometric proxy once endpoints have positions. It has no congestion, layer-capacity or obstacle term. Before any positions exist, it is not a measured property of the board; estimates based on block regions must be labeled assumptions or bounds.

Cypress’s differentiable crossing surrogate uses source–sink segments and smoothed intersection parameters; its crossing values are explicitly noninteger. Therefore its reported score is **not interchangeable with an integer bus-airline crossing count**. The authors also show that adding the crossing objective alone can worsen wirelength, while orientation optimization improves the combined result. [9][10][10]

**Engineering proposal, not a validated published formula:** estimate channel load as **demand/capacity**, with demand the required width-plus-clearance of assigned conductors and capacity the usable channel width summed over eligible routing layers. Add endpoint escape occupancy, permitted-layer restrictions and obstacles. Report sensitivity to endpoint placement and layer assignment rather than a single certainty score. No correlation coefficient, calibrated threshold or sample size validating this proposed pre-coordinate metric was established here.

The Cypress repository publicly provides build/run instructions and code. Public availability is not a verified redistribution license. **C:** license details, NS-Place/SA-PCB license compatibility, a complete sequence-pair/B*-tree/MCM comparison, analog symmetry/signal-flow methods and DREAMPlace-extension PCB measurements remain unresolved. Treat sequence pairs, B*-trees and constraint graphs as candidate internal representations, not evidence that all requested constraints are already supported. [13][13]

## Diagram roundtrip and inference

**A useful diagram must preserve identity and distinguish explicit edits from inferred suggestions.** The public evidence supports several partial approaches, but not a verified universal read–edit–reimport pipeline for Reilly-style diagrams.

| Approach | Supported conclusion | Missing proof |
|---|---|---|
| Netlist/schematic-derived functional visualization | A useful presentation and grouping aid; this alone is not new executable placement intent | Automatic recovery of correct package-pin grouping and user intent |
| Quilter floorplan/regions | Documentation describes automatically proposed regions and placement controls | Independent grouping accuracy, field-level export/reimport agreement and a neutral edited-diagram format [39][40] |
| JITX / tscircuit | Code relationships can be evaluated deterministically and rendered | Lossless arbitrary SVG or hand-drawing interpretation [30][41] |
| ModuPlace, DAC 2026 | LLM-generated hierarchical constraint graphs are an explicit research direction | Verified complete accuracy figures, public license and edited-picture roundtrip here [17][16] |
| Hand-drawn/image input | No sufficiently verified production contract in this assessment | Identity resolution, dimensional accuracy, ambiguity handling and human agreement |

The ModuPlace paper, April 2026 motivates a comprehensive constraint graph because direct LLM placement-file generation can hallucinate and coarse mixed graphs inadequately express relative location and rotation. This is **B**, an author-supported architectural direction—not a demonstrated ability to decode arbitrary placement sketches. [16][16]

Evaluation must separate three questions: **Was the intended constraint extracted? Was it satisfied geometrically? Did the routed board meet engineering requirements?** OmniLayout v3, September 29, 2026 contains **1,681** schematic-coupled layouts and explicitly calls reference-layout agreement an auxiliary diagnostic. Earlier versions used stronger electrical-functionality language and different dataset totals; these must not be mixed with v3’s counts. The v3 results still report more than **five overlap errors** for all evaluated models and consistent single-side placement. **B**, not independent validation. [14][14][14]

Likewise, PCB-Bench, ICLR 2026 distinguishes roughly **3,700** expert-annotated text instances, **500** image/text problems and **170+** complete projects. High multiple-choice accuracy is not a placement-intent parser’s exact-match accuracy and should not be advertised as one. [15][15]

**Recommended read/write contract:**

1. Read diagram elements by stable IDs linked to component and pad UUIDs, not OCR labels alone. Model package-local coordinates separately from board coordinates.
2. Represent a port as a set of actual pads with an ordered or unordered interpretation, permitted escape sides, legal transforms and provenance. Distinguish a bus bundle from an electrical net.
3. Write proposed changes as a typed patch: add/delete constraint, change priority, change endpoint order, change orientation allowance. Do not infer a hard rule from every line or incidental visual alignment.
4. Reimport with a preview of semantic changes, unresolved references and conflicts. Preserve source references and distinguish human-confirmed constraints from model proposals.
5. Evaluate extraction precision/recall and exact parameter agreement against independently annotated intent; then evaluate legal placement and routed results separately. Report annotator disagreement rather than assuming one expert layout is the only valid answer.

These are engineering recommendations. **C:** no verified accuracy or agreement rate for a complete hand-drawn placement-diagram-to-KiCad-intent pipeline was found in the retained evidence.

## Synthesis

**Build a typed, package-aware intent layer first; postpone claims of automatic sketch understanding and universal routability prediction.** Across the evidence, three dimensions remain distinct: **semantic fidelity** (what the designer meant), **enforceability** (which checker actually evaluates it) and **physical outcome** (whether a legal routed implementation works). KiCad’s native class-scoped courtyard rule addresses enforceability; Cypress addresses selected placement/routing outcomes; OmniLayout addresses reasoning and reference relationships. None alone supplies all three. [8][9][14]

The following are the prioritized development findings—limited to ten. “Proposal” identifies a recommended design decision rather than an externally verified capability.

| Priority | Finding and action | Evidence class/source and version/date | Biggest uncertainty |
|---|---|---|---|
| 1 | **Compile intent to explicit enforcement categories.** Never present repeat-layout metadata as DRC enforcement. | A basis: KiCad 10 channel and DRC documentation; proposal for compiler [8][8] | Complete predicate/version compatibility |
| 2 | **Add pad-resolved ports, endpoint order and permitted escape sides.** Optimize legal footprint transforms, not just block centers. | B basis: Cypress, ISPD 2025; proposal for port model [10] | Benefit attributable specifically to pin-group diagrams |
| 3 | **Make missing/invalid physical geometry a gate.** A pass on absent courtyard data is not safety. | A: KiCad 10 courtyard semantics [8][8] | Legacy/custom footprint quality |
| 4 | **Store rule provenance and applicability.** Separate assembly, electrical, thermal and mechanical motivations. | A basis: IPC-2221C December 2023; IPC-7351 2005 scope [2][5] | Access to current full normative clauses |
| 5 | **Benchmark finalists through the same router and rules.** Measure completion, length, vias and violations; isolate legalizer effects. | B: NS-Place 2022 and Cypress 2025 [11][9] | Router dependence and representativeness |
| 6 | **Add capacity/escape analysis with uncertainty bounds.** Do not replace one scalar proxy with another uncalibrated score. | Proposal; counterevidence from Cypress 2025 [9] | No validated pre-coordinate correlation here |
| 7 | **Use semantic patches for diagram editing.** Require confirmation of inferred hard intent. | Proposal; B motivation: ModuPlace 2026 [16] | User effort and ambiguity resolution |
| 8 | **Make exchange adapters declare information loss.** Mechanical/manufacturing exchange is not proof of semantic intent roundtrip. | A definitions: IDF, IDX/EDMD, IPC-2581C November 2020 [35][36][37] | Exact field-level vendor interoperability |
| 9 | **Treat LLM assistance as constrained suggestion generation.** Score extraction separately from geometry and reference agreement. | B: OmniLayout v3 September 2026; PCB-Bench 2026 [14][15] | Generalization and independently reproduced accuracy |
| 10 | **Close evidence gaps before advertising compatibility.** Verify Cadence flows, atopile, Circuit Mind, licenses and all KiCad token introduction dates. | C: unresolved in this assessment | Public documentation availability and proprietary semantics |

The practical release condition should be a reproducible roundtrip and enforcement test suite—not the presence of a convincing picture. A first release can offer deterministic, human-confirmed semantic edits and package-aware optimization. Automatic image understanding should remain experimental until its extraction errors, ambiguity handling and downstream board consequences are measured. No verified source in this assessment establishes a universal placement-diagram standard or a general numerical benefit from the diagram notation itself.

## References

1. *IPC CHECKLIST*. https://www.electronics.org/media/8964/download
2. *IPC=2221C-table of contents*. https://www.electronics.org/TOC/IPC-2221C-TOC.pdf
3. *IPC Standards Revision Table - Global Electronics Association*. https://www.electronics.org/ipc-document-revision-table
4. *IPC Standards Revision Table | electronics.org*. https://www.ipc.org/ipc-document-revision-table
5. *IPC-7351 Table of Contents*. https://www.electronics.org/TOC/IPC-7351.pdf
6. *IPC-2221*. http://users.encs.concordia.ca/~eceweb/capstone/Hardware/docs/IPC-2221_PCB_design_standard.pdf
7. *Pcb Writer V10 8Cpp Source*. https://docs.kicad.org/doxygen/pcb__writer__v10_8cpp_source.html
8. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
9. *Cypress: VLSI-Inspired PCB Placement with GPU Acceleration*. https://www.csl.cornell.edu/~zhiruz/pdfs/cypress-ispd2025.pdf
10. *Cypress: VLSI-Inspired PCB Placement with GPU Acceleration*. https://ispd.cc/slides/2025/protected/3_1_slides.pdf
11. *Net Separation-Oriented Printed Circuit Board Placement via Margin Maximization | Proceedings of the 27th Asia and South Pacific Design Automation Conference*. https://dl.acm.org/doi/10.1109/ASP-DAC52403.2022.9712480
12. *Late Breaking Results: Modern Automatic PCB Placement with Complex Constraints | Proceedings of the 61st ACM/IEEE Design Automation Conference*. https://dl.acm.org/doi/10.1145/3649329.3663495
13. *GitHub - NVlabs/Cypress · GitHub*. https://github.com/NVlabs/Cypress
14. *OmniLayout: A Schematic-Coupled Multimodal Benchmark for Constraint-Aware Geometric Reasoning in PCB Layout*. https://arxiv.org/html/2607.03261v3
15. *PCB-B : BENCHMARKING LLMS FOR PRINTED C B PLACEMENT AND ROUTING*. https://proceedings.iclr.cc/paper_files/paper/2026/file/051f3997af1dd65da8e14397b6a72f8e-Paper-Conference.pdf
16. *ModuPlace: LLM-Assisted Modular PCB Placement via Preference-Optimized Constraint Graph Generation*. https://han-0107.github.io/PDFs/ModuPlace_paper.pdf
17. *ModuPlace: LLM-Assisted Modular PCB Placement via Preference-Optimized Constraint Graph Generation | Proceedings of the 63rd ACM/IEEE Design Automation Conference*. https://dl.acm.org/doi/10.1145/3770743.3803892
18. *PCBAgent: An Agent-based Framework for High-Density Printed Circuit Board Placement | Proceedings of the 30th Asia and South Pacific Design Automation Conference*. https://dl.acm.org/doi/10.1145/3658617.3697736
19. *PCBAgent: An Agent-based Framework for High-Density Printed Circuit Board Placement*. http://www.cse.cuhk.edu.hk/~byu/papers/C247-ASPDAC2025-PCBAgent.pdf
20. *Working with Rooms on a PCB | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/rooms
21. *Placement Rule Types | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb-placement-rule-room-definition?version=18
22. *Design automation | Siemens Software*. https://eda.sw.siemens.com/en-US/pcb/engineering-productivity-and-efficiency/design-automation
23. *Hardware System Architecture | System Planner | Zuken EN*. https://www.zuken.com/en/product/cr-8000/system-planner
24. *PCB Topology | Simulation and Analysis | Scenario EX | Zuken EN*. https://www.zuken.com/en/product/cr-8000/signal-topology-constraining
25. *Placement regions | Quilter*. https://docs.quilter.ai/design-parameters/placement-regions
26. *Upload your design files*. https://docs.quilter.ai/using-quilter/upload-your-design-files
27. *Frequently Asked Questions About DeepPCB AI Routing*. https://docs.deeppcb.com/faq
28. *PCB placement - Flux - Documentation*. https://docs.flux.ai/flux/reference/pcb-placement
29. *Import Designs, Parts, and CAD Files into Flux - Flux - Documentation*. https://docs.flux.ai/flux/reference/reference-import-designs
30. *Kinematic Tree — JITX Documentation*. https://docs.jitx.com/en/latest/essentials/physical_design/kinematic-tree.html
31. *Physical Design — JITX Documentation*. https://docs.jitx.com/en/4.4/essentials/physical_design/index.html
32. *Using Groups for PCB Layout | tscircuit docs*. https://docs.tscircuit.com/guides/tscircuit-essentials/using-groups-for-pcb-layout
33. *<constraint /> | tscircuit docs*. https://docs.tscircuit.com/footprints/constraint
34. *Automatic PCB Layout | tscircuit docs*. https://docs.tscircuit.com/guides/automatic-pcb-layout
35. *IDF - 2027 - SOLIDWORKS Design Help*. https://help.solidworks.com/2027/english/SolidWorks/circuitworks/c_idf_overview.htm
36. *About the IDX Format*. https://support.ptc.com/help/creo/creo_pma/r12/usascii/electrical_design/ecad/About_the_IDX_Format.html
37. *IPC-2581C table of contents*. https://www.electronics.org/TOC/IPC-2581C-toc.pdf
38. *ODB++Design Format Specification - ODB++ Home*. https://odbplusplus.com/wp-content/uploads/sites/2/2024/08/odb_spec_user.pdf
39. *Floorplan (Beta)*. https://docs.quilter.ai/using-quilter/floorplan-beta
40. *Quickstart Guide - Quilter*. https://docs.quilter.ai/guides/quickstart-guide
41. *Relative Positioning | tscircuit docs*. https://docs.tscircuit.com/guides/tscircuit-essentials/relative-positioning
42. *https://ieeexplore.ieee.org/document/9309318*. https://ieeexplore.ieee.org/document/9309318
43. *<italic>Hier-RTLMP</italic>: A Hierarchical Automatic Macro Placer for Large-Scale Complex IP Blocks*. https://vlsicad.ucsd.edu/Publications/Journals/j144.pdf
44. *KiCad PCB EDA Suite: pcb_io_kicad_sexpr_parser.cpp Source File*. https://docs.kicad.org/doxygen/pcb__io__kicad__sexpr__parser_8cpp_source.html
45. *S-Expression Format | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/file-formats/sexpr-intro
46. *Xpedition*. https://www.innofour.com/static/default/files/documents/pdf/Siemens%20SW%20Xpedition%20E-book.pdf
