# Placement Objectives, Routability Evidence, and Intent Formats

**Evidence labels:** **(a)** primary-source confirmation, including a paper’s own measurements; **(b)** an individual author’s report, not independently confirmed; **(c)** not verified in the available evidence. A primary paper confirms what its authors tested—not general effectiveness on other designs. Publication dates below are distinguished from documentation access dates. Undated documentation is identified as such; access date: **2026-12-23**.

## 1. Pin-group side and signal order as placement inputs

### What is actually demonstrated

| Method; source, version and date | Input or objective actually confirmed | Ablation and limitations | Code and license |
|---|---|---|---|
| **Cypress**, ISPD paper, conference edition, March 16–19, 2025. **(a)** | Rotates individual pin offsets when evaluating wirelength and net crossings. This accounts for which way package pins face **implicitly**; it is not an explicit pin-group-side-to-neighbour alignment penalty. Its top/bottom component assignment is predetermined. | Genuine incremental comparison of wirelength+density, then crossings, then orientation. Only placement proxies—not routed completion, vias or circuit performance—are reported in this large-design ablation. | NVlabs/Cypress is the identified repository; exact license and paper-matching commit **(c)**, not verified. |
| **Hier-RTLMP**, journal paper, TCAD journal version, current version April 23, 2024; issue May 2024. **(a)** | Boundary-segment **bundled pins** preserve boundary affinity. Bitwidth and sequential distance generate weighted indirect connections. Macro locations and orientations are optimized within clusters. These are not a designer-specified left-to-right signal-path ordering constraint. | Its reported parameter studies vary boundary segmentation and peripheral bias; a clean dataflow-off, bundled-pins-off or orientation-off routed ablation was **not verified (c)**. Whole-tool comparisons must not be attributed to those terms individually. | Paper identifies OpenROAD implementation and MacroPlacement experiment infrastructure, calling the release permissively open source. Exact repository revision and license text **(c)**, not verified. |
| **Effective Analog/Mixed-Signal Circuit Placement Considering System Signal Flow**, ICCAD paper, 2020 conference edition. **(a)** | Ordered pin-to-pin paths enter an angle-based straightness objective. A separate current-flow penalty discourages non-monotonic supply-to-ground placement. | Genuine system-signal-flow on/off comparison on the ADC cases below. This isolates the signal-flow objective, **not** the current-flow penalty. | Paper explicitly identifies krzhu/IdeaPlaceEx. License and experiment commit **(c)**, not verified. |
| **Joint Placement Optimization for Hierarchical Analog/Mixed-Signal Circuits**, ICCAD paper, October 27–31, 2024. **(a)** | Signal/power flows are sequences of pin-to-pin connections; a cross-product objective penalizes self-crossing paths. | The inspected comparison removes hierarchy, not the signal-flow term. An isolated flow-term ablation and its routed metrics **(c)**, not verified. | Repository and license **(c)**, not verified. |
| **Bus-pin-aware bus-driven floorplanning**, GLSVLSI paper, 2010 conference edition. **(a)** | Explicitly uses bus-pin position and orientation during bus-driven floorplanning. This is stronger evidence for bus-pin geometry than ordinary net weighting. | Abstract reports a comparison against another floorplanner, **not** an isolated term ablation. Full experimental inventory and per-term results **(c)**, not verified. | Repository and license **(c)**, not verified. |
| **Chiplet3D**, preprint, v1, July 2026 identifier; exact posting day not verified. **(a)** | Exact pin positions under rotations and flips enter chiplet wirelength minimization. | Combined pin-aware/thermal method comparisons are reported; an isolated pin-side or orientation-term ablation **(c)**, not verified. Do not treat its headline gains as that ablation. | Repository and license **(c)**, not verified. |

Sources for the distinctions above: Cypress’s formulation and fixed side assignment [1][1]; Hier-RTLMP’s bundled-pin definition, boundary segmentation, indirect connections and macro optimization [3][3][3][3]; the analog signal-flow formulations [2][4]; bus-pin geometry [5]; chiplet pin geometry [6].

**Important counterevidence to imposing a globally straight path — (a).** The 2024 analog paper states: “In general cases, we observe that taking a Z shape or a semi-circular shape … does not necessarily degrade performance.” Its concern is self-crossing, not every change in direction. Source/version/date: the ICCAD 2024 paper linked above. [4]

### Cypress: the actual orientation/crossing ablation

**(a), source/version/date:** Cypress Table 5, ISPD 2025 conference edition. Each numeric cell below reproduces the corresponding source row; entries are **HPWL / smoothed net-crossing cost**, retaining the paper’s K/M notation, not physical length units.

| Quoted source row | Wirelength+density | Add crossing term | Also add orientation |
|---|---:|---:|---:|
| “B1 2.87M 100.7K 3.04M 31.4K 2.87M 15.3K” | 2.87M / 100.7K | 3.04M / 31.4K | 2.87M / 15.3K |
| “B2 6.53M 84.1K 6.53M 15.6K 6.53M 15.3K” | 6.53M / 84.1K | 6.53M / 15.6K | 6.53M / 15.3K |
| “B3 1.33M 91.5K 1.36M 33.5K 1.33M 37.4K” | 1.33M / 91.5K | 1.36M / 33.5K | 1.33M / 37.4K |
| “B4 6.58M 78.9K 7.20M 9.7K 6.57M 16.8K” | 6.58M / 78.9K | 7.20M / 9.7K | 6.57M / 16.8K |
| “B5 5.24M 89.9K 7.25M 46.4K 6.28M 34.0K” | 5.24M / 89.9K | 7.25M / 46.4K | 6.28M / 34.0K |

The source says “Table 5 presents the results … on five large benchmark circuits.” Orientation does **not** improve crossing cost in every row. No routed benefit can be inferred from this table alone. [1][1]

### Analog signal flow: the clean performance ablation

**(a), source/version/date:** ICCAD 2020 paper, Tables 5–6. The quoted table heading specifies ADC sampling frequency and bandwidth: “ADC1/ADC2 has sampling frequency of 320/1000 MHz and bandwidth of 2.5/6.25 MHz.” [2]

| Circuit | Routed wirelength, µm: without → with SSF | Vias: without → with | DRVs: without → with | SNDR, dB: without → with |
|---|---:|---:|---:|---:|
| ADC1 | 2909 → 3154 | 247 → 255 | 0 → 0 | 61.4 → 63.6 |
| ADC2 | 3004 → 3580 | 217 → 193 | 0 → 0 | 59.6 → 66.3 |

Supporting source rows, with columns ordered **area, HPWL, routed wirelength, vias, DRVs, runtime**:

> ADC1, Without SSF: “10720 2401 2909 247 0 10.65 2.74”; With SSF: “11170 2691 3154 255 0 10.51 2.70”.
>
> ADC2, Without SSF: “23620 3032 3004 217 0 0.85 0.64”; With SSF: “27670 3415 3580 193 0 1.05 0.68”.
>
> ADC1: “SNDR (dB) 66.2 61.4 63.6”; ADC2: “SNDR (dB) 67.1 59.6 66.3”, ordered schematic / without SSF / with SSF. [2][2][2][2]

This is evidence that signal-path geometry can improve circuit performance **while worsening routed wirelength**. The authors state that the integrated block-level circuits are identical between variants; parasitics were extracted with Calibre PEX and performance evaluated with Spectre. It is silicon evidence, not a PCB experiment. [2]

**Other confirmed formulations, but missing requested ablations:** *Performance-driven analog placement considering monotonic current paths*, ICCAD, published November 5, 2012, explicitly introduces monotonic current-path constraints **(a)**. *Simultaneous analog placement and routing with current flow and current density considerations*, DAC 2013, models them in an enhanced B*-tree **(a)**. The 2016 current-flow/current-density paper, journal edition dated September 2016, also explicitly forces monotonic routing **(a)**. Their isolated on/off numbers, repositories and licenses remain **(c)**. [7][8][9]

**Explicit gaps — (c):** no verified PCB method here has a distinct cost of “the outward normal of this named pin group should point toward that connected block.” Exact pin-coordinate optimization is not equivalent evidence. No qualifying multi-chip-module ablation, or chiplet bus-side/order ablation, was verified. Likewise, sequence-pair or B*-tree use alone does not establish that designer-specified signal order is accepted.

## 2. Early PCB routability measures

### NS-Place: useful direct comparisons, not a correlation study

**(a), source/version/date:** NS-Place, ASP-DAC 2022 method, archived manuscript dated October 25, 2022; structured rendering of the same manuscript. The paper reports: “In an extensive study on 14 PCB designs …”. Tables compare manual, MILP, wirelength-oriented GDMILP, and NS-Place, using FreeRouting and KiCad. The inspected evidence does not establish the router version or the complete per-board layer inventory; those fields remain **(c)** rather than being borrowed from Cypress. [10][12]

The best-supported aggregate comparison is:

> “Although the HPWL of NS-Place solutions increase 9% on average compared to GDMILP …”
>
> “NS-Place additionally reduces the routed wirelength by 10% and 6% on average compared to manual and GDMILP respectively and reduces the #Vias by 18% and 39%.” [10][10]

Thus lower HPWL is not a sufficient ranking rule. These are method comparisons, not a reported Pearson/Spearman correlation or necessarily a perfectly controlled single-term experiment.

**Failure cases, with quoted rows — (a):** pre-route columns below are manual / MILP / GDMILP / NS-Place; routed columns use the same order.

| Case | Quoted early-measure row | Quoted routed row | Interpretation |
|---|---|---|---|
| PCB2 | HPWL: “362.70 291.10 … 294.32 … 296.18”; net-separation objective: “497.50 497.40 499.30 493.10” | Routed length, mm: “354.00 632 … 507.00 … 421.00”; vias: “3 6 8 5”; combined DRVs + unrouted nets: “13 26 24 23” | NS-Place improves both reported early measures over manual, yet all listed routed outcomes worsen. |
| PCB12 | Separation objective: “10.73 11.31 11.47 36.92” | Routed length, mm: “1790.00 1960.00 … 1930.00 … 1720.00”; vias: “49 62 54 45”; combined violations: “4 9 8 0” | The reported separation cost worsens while routing improves. The manuscript itself marks the largest separation value as best; this apparent inconsistency should not be silently corrected. |

Sources: Table II and Table III, same NS-Place manuscript family. [11][11][12][12]

### Cypress: crossing cost can rank an illegal placement favourably

**(a), source/version/date:** Cypress Table 4 and experimental setup, ISPD 2025 edition. Setup quote:

> “To assess routability and routed track length, we utilize FreeRouting v1.9.0 … For all designs, we assume the board has two free copper layers for routing. Routability is defined as the ratio of successfully routed pin pairs to the total number of pin pairs reported by FreeRouting.” [1]

The paper states that Table 4 covers “10 small benchmarks.” Its S4 row includes these quoted segments, ordered HPWL / crossing cost / routability / track length:

- **SA-PCB:** “12.9K / 8.2 100.0% / 0.9K”.
- **NS-Place:** “4.8K / 0.6 17.8% / 0.1K”.
- **NS-Place+:** “5.8K / 11.1 77.5% / 0.5K”.
- **Cypress:** “1.8K / 6.2 100.0% / 0.2K”. [1][1]

The low crossing cost does not guarantee completion. However, the authors attribute NS-Place’s poor routability partly to unresolved overlaps; this is **not** a controlled proof that crossings fail among equally legal placements. Routed track length from an incomplete route is also not comparable to the length of a completed route. The same paper notes that its crossing values are continuous costs, not literal integer counts. [1][1]

**What remains unverified — (c):** no paper in the retained evidence reports a PCB correlation coefficient for named pin-group alignment or block-to-block channel demand. Nor is there a verified validation of bundled-airline crossings before exact component positions exist. The Cypress and NS-Place evidence concerns concrete placements. A correlation claim in a third-party code repository is not substituted for the requested published-paper evidence.

## 3. Objects that store block-level intent

The table separates a placement action from a persistent containment rule. **“Quickplace puts it inside” does not establish “DRC flags it whenever it leaves.”** Undated pages below were accessed December 23, 2026; a release number is marked unverified where the source does not identify one.

| Tool; source, version/date and class | Intent object and representation | What is actually enforced; outside-region behaviour |
|---|---|---|
| **Allegro rooms / Quickplace**. Cadence placement article, documentation links reference **17.2-2016**; article date unverified. **(a)**. ROOM-property forum explanation, version/date unverified, **(b)**. | Component `ROOM` property contains a room name; a matching room outline supplies geometry. Quickplace supports placing by room. Exact on-disk room schema, interchange serialization and third-party read/write contract **(c)**. | Cadence says Quickplace places parts “outside the board outline or inside their designated rooms” and designers then move them interactively. A persistent wrong-room containment DRC is **(c)**. An older forum claim about missing ROOM properties causing a DRC does not establish that behaviour. |
| **Allegro Design Planning / Interconnect Flow Planner**. EMA tutorial, **25.1**, updated **June 23, 2026**, **(a)** for the demonstrated product workflow. | Explicit **bundle** created from selected ratsnest connections; Flow Planning exposes flow-line and flow-via display parameters. Exact `plan line` / `flow via` persistent object schema and public exchange format **(c)**. | Demonstrated routing-plan visualization is not evidence that component placement must obey a bundle, or that an outside-room component is rejected. Those semantics **(c)**. A complete account of the separately named Design Planning product was not verified. |
| **Allegro X AI**. Cadence white paper, undated, release unverified. **(a)**. | Room/rule restrictions influence graph clustering; component groups are placed internally and then globally while preserving their structure. The engine uses important components’ pin structure for cluster alignment. Public external cluster serialization **(c)**. | Source explicitly says it “adheres to manufacturing rules such as rooms, minimum clearances, and maximum propagation delays.” It does not specify the diagnostic, repair or failure outcome if room constraints cannot be satisfied: **(c)**. |
| **atopile layout reuse**. Official layout guide and plugin README, rolling documentation/main branch; exact release and change date unverified. **(a)**. | Module/class build association in `ato.yaml`; documented `.layouts.json` maps module addresses to layout files. Native KiCad groups identify related objects. Source code reads footprint property `atopile_address` and synchronizes group membership. Public Python implementation and native files can be inspected by another program; a stable versioned interchange contract is not established. | Pull Group copies source placement/routing with net remapping. A group is not demonstrated to be a keep-in polygon. No outside-region rejection or containment DRC verified: **(c)**. |
| **Quilter placement regions / Floorplan beta**. Placement-region documentation, undated rolling documentation, beta/build version unverified. **(a)** for imported regions. | Uses native ECAD polygons and component associations. For KiCad, documentation instructs creating a named rule area on a board side and **deselecting all keepout items**. Thus the documented import convention is not simply “read KiCad’s native placement-source membership.” The polygon in `.kicad_pcb` is accessible to other programs; public serialization of subsequent Quilter-side membership edits **(c)**. | Documentation describes region-bound containment during compilation. Exact behaviour for infeasible regions or returned candidates with out-of-region parts **(c)**. KiCad association instructions are ambiguous in the retained excerpt: the KiCad workflow requires manual association, whereas shared text describes automatic association. Do not implement membership inference from that shared sentence alone. |
| **KiCad placement rule areas**. 9.0 manual, 10.0 manual, versioned rolling manuals; exact page dates unverified. **(a)**. | Native S-expression rule-area `zone`; placement selectors are `sheetname`, `component_class`, and, in the newer parser, `group`, under `placement`. Public parser: pcb_io_kicad_sexpr_parser.cpp. Another program can parse/write these files, subject to version compatibility. | Manuals confirm selection of footprints for multichannel Repeat Layout, not a general keep-in containment check. Exact outside-area DRC semantics **(c)**. Footprint keepouts are a separate exclusion mechanism, not proof of containment of associated members. |

Supporting passages: Cadence Quickplace [13], ROOM association [14], flow-bundle workflow [15], X AI room and group semantics [16]; atopile mapping and synchronization [17][17][18]; Quilter’s KiCad import convention [19]; KiCad channel selection and generated source records [20][20].

### KiCad release introduction and tracker status: what can—and cannot—be claimed

**First writer release — partly verified, not resolved exactly.** The **9.0 manual** already documents generation from hierarchical sheets and component classes; the **10.0 manual** additionally documents named groups. These establish documented availability in those release families **(a)**, but do **not** prove the first release that wrote each token. First-writing commit/tag, exact introduction date, and whether a development build preceded the stable release remain **(c)**. Do not present “added in KiCad 10” for sheet-name and component-class sources. [21][20]

**Relevant tracker items and disposition:**

- **Duplicate source associations:** issue 22318 reports Repeat Layout damage when rule areas share names or sheet associations. **(b)** for reported symptoms; affected exact build, report date and current open/closed status **(c)**. The report requests warning/error handling; that request is not evidence that a safeguard exists. [22]
- **Generated area geometry:** issue 19068 reports self-intersecting shapes and omitted footprints. **(b)**; exact affected version/date and present status **(c)**. [23]
- **Rule-area DRC regression:** the official 10.0.2 release notes, **May 9, 2026**, list “Report DRC violations for items inside rule areas,” linking issue 23911. **(a)** for that release-note fix; not evidence that placement-source keep-in checking was added. [24]
- **Nested multichannel sources:** the official 10.0.6 release notes, **August 29, 2026**, list “Allow nested sheets and groups as multichannel placement areas,” linking issue 24964. **(a)** for the fix, not an unresolved open issue. [25]

**Quilter Floorplan beta gap — (c):** the supplied previous-research excerpts describe generated schematic regions and free versus pinned groups, but a dated, version-pinned beta specification and its infeasibility behaviour were not independently established here. Those claims should not be elevated into an exact file-format contract.

## Synthesis

1. **Use actual pin geometry before inventing a pin-group-direction penalty — (a).** Cypress, ISPD 2025 supplies a real orientation ablation. **Largest uncertainty:** its large-board table measures placement proxies, not routed improvement. [1]
2. **Keep electrical performance separate from wirelength — (a).** The ICCAD 2020 analog study isolates signal flow and shows performance/length trade-offs. **Largest uncertainty:** transfer to PCB signal integrity has not been measured by these experiments. [2][2]
3. **Require legal placement before using proxy rankings — (a).** Cypress Table 4 and NS-Place Tables II–III show that shorter or apparently better-separated placements need not route better. **Largest uncertainty:** neither supplies the requested general correlation model under controlled legal placements. [1][12]
4. **Separate native grouping, reusable layout, imported regions and enforced rooms — (a).** KiCad 10 documentation, atopile’s plugin, and Quilter’s importer describe different contracts. **Largest uncertainty:** outside-region/infeasibility behaviour is incompletely documented, especially across tool boundaries. [20][17][19]
5. **Do not claim exact compatibility or reproducibility yet — (c).** First-writing KiCad tags, current open tracker status, exact research-code licenses/commits, proprietary planning serialization, and several requested term ablations remain unverified. These are explicit gaps, not findings that the features or results do not exist.

## References

1. *Cypress: VLSI-Inspired PCB Placement with GPU Acceleration*. https://www.csl.cornell.edu/~zhiruz/pdfs/cypress-ispd2025.pdf
2. *Effective Analog/Mixed-Signal Circuit Placement Considering System Signal Flow*. https://baloneymath.github.io/files/ICCAD20_ap.pdf
3. *<italic>Hier-RTLMP</italic>: A Hierarchical Automatic Macro Placer for Large-Scale Complex IP Blocks*. https://vlsicad.ucsd.edu/Publications/Journals/j144.pdf
4. *Joint Placement Optimization for Hierarchical Analog/Mixed-Signal Circuits*. https://zhywhite.github.io/paper/ANALOG_ICCAD2024_Gao.pdf
5. *Bus-pin-aware bus-driven floorplanning | Proceedings of the 20th symposium on Great lakes symposium on VLSI*. https://dl.acm.org/doi/10.1145/1785481.1785489
6. *Chiplet3D: Pin- and Thermal-Aware 3D Chiplet Floorplanning via Convolution-Embedded MILP*. https://arxiv.org/html/2607.09742
7. *Performance-driven analog placement considering monotonic current paths | Proceedings of the International Conference on Computer-Aided Design*. https://dl.acm.org/doi/10.1145/2429384.2429516
8. *Simultaneous analog placement and routing with current flow and current density considerations | Proceedings of the 50th Annual Design Automation Conference*. https://dl.acm.org/doi/10.1145/2463209.2488739
9. *Current-flow and current-density-aware multi-objective optimization of analog IC placement - ScienceDirect*. https://www.sciencedirect.com/science/article/abs/pii/S0167926016300219
10. *Net Separation-Oriented Printed Circuit Board Placement via Margin Maximization*. https://arxiv.org/pdf/2210.14259
11. *Net Separation-Oriented Printed Circuit Board Placement via Margin Maximization*. https://cseweb.ucsd.edu/classes/fa23/cse248-a/papers/placement/PCBPlacement.pdf
12. *Net Separation-Oriented Printed Circuit Board Placement via Margin Maximization*. https://arxiv.org/html/2210.14259v1
13. *BoardSurfers: PCB Electronics - Component Placement - Get Set and Go! - System, PCB, & Package Design - Cadence Blogs - Cadence Community*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/component-placement-and-shapes
14. *https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-pcb-editor/62437/how-to-use-the-place-by-room-in-the-quickplace-tab*. https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-pcb-editor/62437/how-to-use-the-place-by-room-in-the-quickplace-tab
15. *How to Plan Routing on a PCB with Allegro X | EMA Design Automation*. https://www.ema-eda.com/how-to-page/how-to-plan-routing-on-a-pcb-with-allegro-x
16. *Allegro X AI for Generative System Design White Paper | Cadence*. https://www.cadence.com/en_US/home/resources/white-papers/allegro-x-ai-for-generative-system-design-wp.html
17. *atopile/atopile/src/atopile/kicad_plugin/README.md*. https://github.com/atopile/atopile/blob/main/src/atopile/kicad_plugin/README.md
18. *atopile/atopile/src/faebryk/exporters/pcb/layout/layout_sync.py*. https://github.com/atopile/atopile/blob/main/src/faebryk/exporters/pcb/layout/layout_sync.py
19. *Placement regions | Quilter*. https://docs.quilter.ai/design-parameters/placement-regions
20. *PCB Editor | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
21. *PCB Editor | 9.0 | English | Documentation | KiCad*. https://docs.kicad.org/9.0/en/pcbnew/pcbnew.html
22. *PCBnew: Repeat layout: No guarding against multiple placement zones with the same properties (#22318) · Issues · KiCad / KiCad Source Code / kicad · GitLab*. https://gitlab.com/kicad/code/kicad/-/issues/22318
23. *multichannel tool-->automatically generate rule areas: to complicated? (#19068) · Issues · KiCad / KiCad Source Code / kicad · GitLab*. https://gitlab.com/kicad/code/kicad/-/work_items/19068
24. *KiCad 10.0.2 Release*. https://www.kicad.org/blog/2026/05/KiCad-10.0.2-Release
25. *KiCad 10.0.6 Release | KiCad*. https://www.kicad.org/blog/2026/08/KiCad-10.0.6-Release
