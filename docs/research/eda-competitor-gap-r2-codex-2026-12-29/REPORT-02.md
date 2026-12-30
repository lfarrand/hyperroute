# Interactive PCB Design: Public Evidence Review

**Evidence cut-off: 29 December 2026.** This review compares the six named product-family clusters, including their specified editions and companions. It uses public vendor evidence, not proprietary source code or rule decks. It is **not a hands-on certification** of any product.

**Evidence limitation:** The matrix records the most specific operation supported by the reviewed material. Some material claims below have an evidence marker but their exact article-level URL could not be recovered for this report; direct primary URLs are included where available. Edition entitlements, particularly in Cadence and Siemens offerings, should be confirmed in the target installation.

## Executive Summary

- **Editable rules differ from rule inspection.** Altium documents a table-oriented Constraint Manager; EasyEDA Pro’s Chinese manual documents editing and bulk-changing clearance-table cells. KiCad 10 documents graphical rule forms and custom syntax, but the evidence reviewed does not establish an equivalent spreadsheet workflow. [1] [2] [3]
- **EasyEDA Standard explicitly does not support push routing** in the cited routing documentation. Its block and wrap modes are different operations. Altium and KiCad document shove-capable interactive routers. [4] [5] [6]
- **KiCad’s stable and development capabilities must be separated.** KiCad 10.0.9 is identified as stable; KiCad 11 RC1 is for testing. Development features must not be credited to stable KiCad 10 merely because they appear on an 11 roadmap. [7] [8] [9]
- **Path checking is not necessarily path tuning.** KiCad 10 documents From-To path matching, yet its interactive length tuner explicitly supports point-to-point rather than branched nets. Allegro’s documented dynamic phase checking is distinct from endpoint matching. [3] [3] [10]
- **DDR routing is not DDR training simulation.** HyperLynx documents DDR interface analysis and leveling; Cadence has separate Sigrity analysis and DDR5 verification offerings. A serpentine tool alone does not establish either training simulation or standards compliance. [11] [12] [13]
- **HDI placement is not fabrication approval.** Altium and Cadence document specific microvia and stacked/staggered workflows. Those claims do not establish that a particular any-layer build, filled via-in-pad, or stack is acceptable to a chosen fabricator. [14] [15]
- **Creepage, air clearance and 3D collision are different checks.** Documented surface-creepage paths and 3D object clearance do not, by themselves, prove a CTI-aware shortest-path solver around arbitrary insulating barriers. [16] [17] [18]
- **Companions and AI offerings are not interchangeable with editors.** Altium 365 Web Viewer is a review surface; Sigrity, HyperLynx and Valor NPI are analysis or manufacturing companions. Allegro X AI is a named offering, while Altium’s documented MCP interface is early access and schematic-focused. [19] [20] [11] [21] [22]

## Evidence Conventions and Feature Matrix

### Status key

- **E** — documented operation in the named shipping editor or version, limited to the description in the cell.
- **E\*** — documented for the named product/platform, but the exact current edition, entitlement or release needs confirmation.
- **O** — optional module or separate companion; named below.
- **T** — third-party extension.
- **A** — announced, development, release-candidate or early-access feature; not established here as generally shipping.
- **X** — explicitly unsupported for the stated operation.
- **?** — not established by the evidence reviewed. It does **not** mean absent.

`AD` = Altium Designer; `K9`/`K10` = KiCad stable generations; `ES`/`EP` = EasyEDA Standard/Pro; `LP` = LibrePCB 2.x. `OX` = OrCAD X; `AX` = Allegro/Allegro X; `XE` = Xpedition Enterprise; `PP` = PADS Professional.

A cell containing several operations establishes only the operations named. A route-length display, for example, is not automatically an editable timing rule. Cadence’s OrCAD X tier overview lists features across tiers, but the available extracted table does not reliably associate every feature with a tier. It is therefore not used here as a universal entitlement schedule. [23]

### Altium, KiCad, EasyEDA and LibrePCB

| Capability | AD | K9 | K10 | ES | EP | LP 2.x |
|---|---|---|---|---|---|---|
| Editable spreadsheet or clearance matrix | E: Constraint Manager | ? | E: forms; spreadsheet equivalence ? | ? | E: clearance table | ? |
| Ordinary rule setup and DRC | E | E | E | E | E | E |
| Same-net-specific check; live checks | E: both | ?: same-net; interactive checks E | ?: same-net; interactive checks E | ?: same-net; live DRC E | E: same-net hole spacing | ?: same-net; DRC E |
| Schematic ↔ PCB cross-probe | E | E | E | E | E | E: 2.1 |
| Linked 3D, waveform and BOM cross-probing | E: documented individual workflows | ?: complete chain | ?: complete chain | ?: complete chain | ?: complete chain | ?: complete chain |
| Forward update / ECO | E: comparator and ECO | E: update and options | E: update and options | ? | E: schematic-to-PCB update | ?: equivalent selectable ECO |
| Push-and-shove routing | E | E | E | **X** | ?: exact shove behavior | ?: native shove |
| Bundle / fanout / guided auto-route | E: multi-route and completion | ?: full set | ?: full set | E: autoroute; full set ? | E: multi-route and fanout | T: FreeRouting interchange |
| Differential route and length tuning | E | E | E | E: limited differential workflow | E | ? |
| Time-domain / relative delay tuning | E | ? | E: time-domain tuning; all relative cases ? | ? | ? | ? |
| Branched fly-by or T path-aware tuning | E: xSignal paths; all T cases ? | ? | E: path rule matching; **X** for branched interactive tuning | ? | ? | ? |
| DDR4/5 training analysis | ? | ? | ? | ? | ? | ? |
| Running phase and fiber-weave routing | ? | ? | ? | ? | ? | ? |
| Package pin delay in timing | E: user-entered package length/delay | ? | E: pad-to-die delay input; automatic extraction ? | ? | ? | ? |
| HDI spans / stack / stagger | E: microvia workflows | E: via types; full SBU ? | E: via types; full SBU ? | ? | E: blind/buried spans; full SBU ? | ? |
| Via-in-pad fabrication rules | ? | ? | ? | ? | ? | ? |
| Teardrops / fillets / neckdown | E: teardrops and neckdown | E: teardrops; other details ? | E: teardrops; other details ? | ? | E: teardrops and fillet/bevel | ? |
| Rigid-flex bend editing | E | ? | ? | ? | ? | ? |
| RF CPW / meander / coupled-line synthesis | E: CPW impedance setup; full synthesis ? | ? | ? | ? | ? | ? |
| Creepage / arbitrary CTI barrier in 3D | E: surface paths; arbitrary barrier ? | ? | E: creepage rule; arbitrary barrier ? | ? | ? | ? |
| AI constraint creation / placement / routing | A: schematic MCP; PCB operations ? | ? | ? | ? | ? | ? |

### Cadence and Siemens editors

| Capability | OX | AX | XE | PP |
|---|---|---|---|---|
| Editable constraint matrix | E\*: Constraint Manager; tier matters | E: Constraint Manager | E: Enterprise Constraint Manager | E\*: exact worksheet/edition to verify |
| Ordinary rule setup and DRC | E\* | E | E | E\* |
| Same-net checks / online DRC | ?: exact tier and rule | E\*: same-net via spacing and online checks | ?: exact same-net rule; interactive checks E\* | ?: exact same-net rule; interactive checks E\* |
| Schematic ↔ PCB / rule cross-probe | ?: exact workflow | ?: exact workflow | E\*: constraint cross-probing | ?: exact workflow |
| Waveform / 3D / BOM linked chain | O: Sigrity; complete chain ? | O: Sigrity; complete chain ? | O: HyperLynx / Valor; complete chain ? | O: HyperLynx / Valor; complete chain ? |
| Forward update / ECO | E\*: synchronized flow | E\*: synchronized flow | ?: exact operation | ?: exact operation |
| Push-and-shove / interactive route | E\*: tier-dependent | E | E\*: platform routing | E: documented shove |
| Sketch / bundle / fanout / guided auto-route | E\*: tier-dependent | E: interactive multi-line tools | E\*: platform routing | E: sketch/multi-trace; Premium automation |
| Delay and relative timing | ?: exact tier | E: package pin delay and relative propagation delay; license to verify | E\*: delay and target-length flow | E\*: high-speed constraints; exact ps controls ? |
| DDR fly-by / T topology tuning | ?: exact tier | E\*: timing/topology tools; every topology ? | E\*: topology constraints; exact T operation ? | E\*: DDR tuning; exact topology coverage ? |
| DDR4/5 training analysis | O: separate analysis/verification | O: separate analysis/verification | O: HyperLynx DDR | O: HyperLynx DDR |
| Local running phase / fiber-weave routing | ?: exact tier | E: documented dynamic phase and zigzag routing; historical version | ? | ? |
| Package pin delay | E\*: listed; tier unclear | E: Constraint Manager timing input | ? | ? |
| Stacked / staggered HDI | E\*: HDI listed; tier unclear | E\*: documented HDI via operations | ?: exact SBU workflow | ?: exact SBU workflow |
| Via-in-pad fabrication rules | ? | ? | ? | ? |
| Teardrops / fillets / neckdown | E\*: teardrops/tapers listed; tier unclear | E\*: route and neckdown tools; exact fillet ? | ? | ? |
| Rigid-flex bend editing | E\*: listed; tier unclear | E\*: exact edition | E: documented bend-area workflow | E\*: exact edition |
| RF planar / CPW / meander / coupled lines | ?: entitlement | O: Allegro Analog/RF Option; individual elements to verify | ? | O: integrated RF option; elements to verify |
| Creepage / arbitrary CTI barrier in 3D | E\*: 3D clearance; barrier ? | E\*: creepage and clearance; barrier ? | ? | ? |
| AI constraints / placement / routing | ?: entitlement | O: Allegro X AI; A: AuraStack availability qualified below | E: assistive AI; AI placement/routing ? | ?: entitlement |

Allegro is not a synonym for OrCAD X, and Xpedition Enterprise is not simply PADS Professional under another name. Some PADS routing evidence is historical; a present-day entitlement must be verified. [55] [24] [25]

## Constraint Editing, Online Checks and Cross-Probing

**The strongest comparisons are about user actions, not the presence of a “constraints” label.**

### Evidence ledger

| Product and status | Documented action and observable output | Primary evidence |
|---|---|---|
| **Altium Designer — E** | Edit physical, electrical and clearance constraints in Constraint Manager; inspect applicable routing rules. Online DRC can flag or prevent violations. | Constraint Manager and routing documentation. [1] [56] [26] |
| **KiCad 10 — E** | Create and manage graphical rules with form controls or custom syntax. This is editable, but the cited action is not a demonstrated equivalent of a spreadsheet. | KiCad 10 PCB Editor manual. [3] |
| **EasyEDA Pro — E** | Double-click a clearance-table cell to change it; use a heading to change values in bulk. The Chinese manual also describes same-net hole-spacing rules. | EasyEDA Pro Chinese design-rule manual. [2] [2] |
| **EasyEDA Standard — E** | Enable real-time DRC and inspect violation markers while editing; this does not establish Pro’s full rule-table behavior. | Standard DRC documentation. [57] |
| **LibrePCB 2.x — E** | Configure design rules and run DRC; 2.1 adds schematic/board cross-probing and net highlighting. | LibrePCB 2.1 release. [58] [27] |
| **Cadence / Siemens — E or E\*** | Cadence documents Constraint Manager and synchronized design flows. Xpedition Enterprise training describes constraint entry and cross-probing. Exact licensed worksheets require verification. | OrCAD X tiers; Siemens constraint-driven design. [59] [28] |

**Selection is not a universal five-view graph.** Altium Designer documents schematic/PCB cross-probing, while its signal-integrity workflow documents navigating analysis results. Altium 365’s Web Viewer lets a reviewer inspect and cross-probe supported schematic, PCB, 3D and BOM selections; the Web Viewer is not the full layout editor. KiCad documents schematic/PCB cross-probing and separately provides a schematic simulation probe, 3D viewer and BOM generation. Those separate features do not establish that any waveform point automatically selects a corresponding BOM row and 3D object. [29] [30] [19] [3] [31] [60]

For synchronization, Altium’s comparator and ECO workflow transfers reviewed changes between schematic and PCB. KiCad documents update and annotation operations with selectable changes. EasyEDA Pro documents PCB import/update from the schematic; the exact equivalent of every Altium ECO control remains unestablished. [32] [3] [61]

**EasyEDA simulation conflict:** an official edition comparison/FAQ associates simulation with Standard rather than Pro, while another Pro-facing page describes Pro simulation. The reviewed evidence does not reconcile build, region or date. Require a demonstration in the intended version instead of silently choosing one claim. [48] [33] [34]

## Routing, Timing and Signal-Integrity Workflows

**Route geometry, path identity, timing calculation and protocol verification are separate capabilities.** A tool can perform one without the others.

### Evidence ledger

| Product and status | Controllable operation and outcome | Primary evidence |
|---|---|---|
| **Altium Designer — E** | Select interactive routing modes, route individual or multiple connections and use completion; xSignals define selected endpoint paths, including a documented DDR fly-by example. Package length or propagation delay can contribute to timing. | Altium routing, xSignal and package-delay documentation. [5] [62] [63] |
| **KiCad 9/10 — E; branched tuning X** | Push/walkaround routing and differential routing are documented. KiCad 10 places persistent serpentine tuning shapes and supports From-To rule matching, but its tuner explicitly excludes branching nets. | KiCad 9 manual; KiCad 10 manual. [6] [3] [3] [3] |
| **EasyEDA Standard — X for push** | Select block or wrap behavior; the manual explicitly says push is not supported. Differential routing has additional documented limitations. | Standard routing documentation. [4] |
| **EasyEDA Pro — E** | Define differential pairs, perform equal-length operations and automatically fan out BGA pins. Check the exact build for simultaneous pair-tuning behavior: an older tutorial describes a limitation. | Pro fanout and tuning documentation. [35] [36] [37] [64] |
| **LibrePCB — T for autorouting** | Export DSN and import SES to exchange routing with the separate FreeRouting tool. Do not describe that as a built-in LibrePCB autorouter. | LibrePCB release documentation. [38] [65] |
| **Allegro — E\*** | Constraint-aware multi-line routing and timing controls; enter package pin delay for checks. Historical documentation distinguishes dynamic running phase from endpoint phase and describes zigzag geometry for fiber-weave mitigation. | Allegro X Design Platform; Cadence timing and routing documentation. [66] [67] [10] [42] |
| **PADS Professional / Xpedition — E or E\*** | PADS documents sketch, multi-trace and push/shove workflows; Premium describes routing automation. Xpedition Enterprise material describes target lengths and constraint-driven routing. | Siemens routing and training material. [39] [24] [25] [40] |

For **absolute versus relative timing**, ask whether a value is in length or picoseconds, whether it applies to an entire net or a named endpoint path, and whether package pin delay is included. For **phase**, ask whether the tool reports a running difference at intermediate route positions or only the final endpoint difference. Cadence’s distinction is material: equal endpoint lengths can hide excessive local skew. KiCad 10’s From-To rule matching is also materially different from its point-to-point-only interactive tuner. [67] [10] [41] [3] [3]

For **DDR4/5 and PCIe/SerDes**, require the actual topology, component models, package contribution, simulation method and reported limits. HyperLynx describes DDR timing and interface verification including leveling and deskew; Sigrity X describes DDR5 and high-speed SI/PI analysis. Cadence DDR5 verification IP is a separate protocol-verification product, not proof that a PCB router simulates controller training. These offerings do not establish that every standard revision or every fly-by/T topology passes automatically. [11] [43] [12] [13]

KiCad 10.0.9 is documented as stable; KiCad 11 RC1 is a testing release. The KiCad development discussion describes future work including constraint-driven and microvia-related features. Those are **A**, not stable-10 affirmatives. [7] [8] [9]

## HDI, Flex, RF and High-Voltage Geometry

**A geometry primitive is not evidence of a complete fabrication or safety workflow.**

### Evidence ledger

| Product and status | Documented operation / boundary | Primary evidence |
|---|---|---|
| **Altium Designer — E** | Define microvia types and layer spans; documentation discusses stacked/staggered microvias and sequential build-up. The fabricator must still approve the chosen stack and via-in-pad process. | Altium microvia documentation. [14] [44] [45] |
| **Allegro — E\*** | Add HDI vias including stacked and staggered structures. Exact present-day edition and manufacturing-rule entitlement remain to be verified. | Cadence HDI-via documentation. [15] |
| **EasyEDA Pro — E, limited** | Define blind/buried via spans and select a suitable via while routing. This is narrower than proof of a full any-layer SBU planner. | Chinese Pro rule manual; Chinese routing documentation. [2] [46] |
| **KiCad 10 — E, limited** | Edit via type and layer span, including documented microvia and blind/buried properties. Complete stack/stagger process planning is not established here. | KiCad 10 PCB Editor manual. [3] |
| **Altium / KiCad / EasyEDA Pro — E, limited** | Altium documents teardrops and a neckdown setting; KiCad documents teardrops; EasyEDA Pro documents teardrops and lists fillet/bevel. Creation, regeneration, removal and rule-controlled neckdown should be tested separately. | Product documentation and edition comparison. [68] [47] [3] [64] [48] |
| **Altium / Xpedition — E** | Define rigid-flex substacks and bend regions or bend areas; inspect the resulting geometry. This is not proof of fatigue-life simulation. | Rigid-flex documentation. [69] [70] |
| **Altium / Cadence / PADS — E or O** | Altium documents CPW impedance setup. Cadence’s named Allegro Analog/RF Option and Siemens’ optional PADS RF solution address integrated RF work. Verify the individual CPW, meander and coupled-line element and whether it produces parameterized copper. | Vendor RF documentation. [71] [49] [50] |

**High voltage requires three distinct questions:** What is the direct air clearance? What is the shortest permitted surface-creepage path around a slot or board edge? Does the solver account for the actual 3D insulating barrier and its material group? Altium documents surface paths around holes, cutouts and edges, with restrictions and separately discussed Z-axis functionality. Cadence documents creepage paths and a separate 3D object-clearance worksheet. The evidence reviewed does **not** establish arbitrary CTI-aware barrier handling or compliance with a specified safety standard. [16] [72] [51] [17] [18]

The practical procurement implication is to supply the intended board stack, bend, insulation model and fabricator rules to the vendor. Request an explainable path or violation, not just a green status indicator. Do not assume that a placed via-in-pad is filled, capped, reliable or approved for the intended process.

## AI, Product Boundaries and Acceptance Fixtures

**AI must be evaluated by the operation actually executed, the constraints it honors and where computation occurs.** Cadence describes Allegro X AI as a named application for placement, copper and routing-related automation. Its July 2026 AuraStack announcement describes an agentic platform, but does not alone prove general availability to every customer or offline operation. Altium’s documented Designer MCP interface is early access and schematic-focused; the cited interface does not establish PCB placement or routing. Siemens documents assistive AI and a staged HyperLynx agentic offering; this does not establish a specific generally available Xpedition AI place-and-route operation. [21] [52] [22] [53] [54]

**Companion boundaries:** Sigrity is an SI/PI analysis platform; HyperLynx provides analysis and verification; Valor NPI supplies fabrication/assembly-oriented manufacturability checks. They are not PCB layout editors. Ask for the exact import, model, revision and cross-probe flow: a companion’s ability to analyze a design does not automatically make its waveform or DFM violation a live native editor object. [20] [11] [73] [74]

### Small falsifiable offline fixtures

These are independently specified synthetic tests, not vendor rule decks. Record the product build, license, inputs, effective rule, geometry, violations, undo/redo and whether any network service was used. If a feature requires cloud processing, record **not executable offline** rather than claiming electrical failure.

| Fixture | Input and action | Observable pass condition |
|---|---|---|
| **Editable matrix and precedence** | Two nets; general clearance 0.20 mm; scoped exception 0.30 mm. Edit the exception to 0.40 mm and route at 0.35 mm. | The edited scoped value is inspectable and the route is blocked or flagged under that rule. A read-only report is not a pass. |
| **Same-net online DRC** | Two same-net holes 0.25 mm apart; synthetic same-net minimum 0.30 mm. Move one to 0.35 mm. | The specified violation appears and clears in the documented check mode. A different-net-only check is insufficient. |
| **Cross-probe and ECO** | One resistor and one named net in schematic, PCB, 3D and BOM. Select supported objects; change the schematic footprint and preview the board update. | Supported views identify the corresponding object. The change list identifies the footprint change before application. Test waveform selection separately with a simulated node. |
| **Shove versus walkaround** | Route across one movable track with a locked obstacle nearby; repeat in both modes. | Walkaround changes the new path; shove moves the permitted existing track without breaking connectivity or moving the locked obstacle. An impossible route is blocked or reported. |
| **Fanout and bundle** | Four nets and a 4 × 4 BGA; specify grid, allowed via and keepout. Request a corridor route and fanout. | Net identity, layer/via constraints and keepout are preserved; blocked pads remain explicitly unrouted. Count vias and unresolved connections. |
| **Absolute, relative and package delay** | Artificial uniform delay 6 ps/mm. Two 16 mm routes; add 5 ps package delay to one. Limits: 100 ps absolute and 3 ps relative. | Results are **101 ps** and **96 ps**. The first exceeds its absolute limit; the **5 ps** difference exceeds the relative limit. Disable package contribution and both become 96 ps. |
| **Running versus endpoint phase** | Two lanes each total 16 mm at 6 ps/mm. At an intermediate station, A has traveled 10 mm and B 6 mm; afterward A adds 6 mm and B 10 mm. Running limit: 10 ps. | Endpoint skew is **0 ps**, but intermediate skew is **24 ps** and is flagged if running-phase checking is claimed. Endpoint-only matching is not a pass. |
| **Fly-by and T branch** | One driver, two receivers on a trunk and a third on a branch; assign distinct segment lengths and define two endpoint pairs. | Each path report sums only the connected segments between its endpoints. If branch tuning is unsupported, the tool reports that rather than presenting a net-wide number as a path result. |
| **Fiber-weave geometry** | Apply a finite zigzag angle and amplitude to a differential pair near a keepout, then remove it. | Geometry changes within stated bounds; connectivity, pair spacing and keepouts are preserved or violations reported. This does not itself prove electrical mitigation. |
| **SBU and via-in-pad** | Four-layer synthetic stack; allow 1–2 and 2–3 microvias; impose 0.15 mm minimum center offset for a staggered case. Place stacked, staggered and pad-centered examples. | Layer spans and centers are inspectable; the synthetic rule distinguishes zero from 0.15 mm offset. Fill/cap approval remains a separate fabrication input. |
| **Teardrop, neckdown and RF** | Narrow track into a larger pad; constrained bottleneck; CPW cross-section and one requested coupled line or meander. | Dimensions and connectivity are inspectable; teardrop can be removed or regenerated. Report separately whether RF functionality calculates impedance, creates parameterized copper, or both. |
| **Flex and high voltage** | Rigid and flex substacks, explicit bend axis/radius, two conductors separated by a cutout, then a modeled insulating barrier and material group. | Bend edits remain consistent across views. Report air clearance and surface path separately. For a barrier claim, require an independently calculated reference path and visible material/path explanation. |
| **AI audit** | Tiny netlist, board outline, fixed connector, explicit keepout and clearance. Request proposed constraints, placement and one route. | Record proposed versus approved rules, fixed-object preservation, generated copper, DRC and local/remote execution. A text suggestion is not an executed placement or route. |

These fixtures test observable editor or analysis behavior. They do not establish fabrication yield, electromagnetic sign-off or regulatory compliance. Training verification requires controlled controller and memory models, not just a length-tuning fixture.

## Synthesis

**For a shortlist, compare three dimensions separately:** interactive editing, analysis depth, and deployment/entitlement. Altium has documented editor-centered constraint and path workflows plus a distinct browser review surface. KiCad and LibrePCB offer locally usable workflows, but KiCad’s branched-tuner boundary and LibrePCB’s external autorouting are material distinctions. EasyEDA Pro documents table editing and fanout; Standard’s explicit lack of push matters in congested layouts. [1] [19] [3] [38] [2] [4]

For high-speed systems, Allegro’s documented **running-phase and fiber-weave actions** are different from endpoint length matching. Siemens’ layout offerings can be paired with HyperLynx analysis; Cadence offers Sigrity and other verification companions. Valor NPI addresses a different manufacturing-review stage. Verify exact products, models and data exchange rather than assuming that a platform label includes every companion. [10] [42] [11] [20] [73]

**Recommendation:** run the fixtures against the exact version and licensed modules before choosing. Treat every **?** as an evidence gap, not a defect; every **E\***, **O** and **A** is an entitlement, integration or availability question. Require an actual branched-path report, local-phase demonstration if claimed, approved HDI stack and explainable high-voltage path where those outcomes are important. The public evidence reviewed does not justify a universal winner or an unqualified standards-compliance claim.

## References

1. *Managing Design Changes between the Schematic & PCB | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/sch-pcb
2. *设计规则 | 嘉立创EDA专业版用户指南*. https://prodocs.easyeda.com/cn/pcb/design-design-rule/
3. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
4. *布线 | 嘉立创EDA标准版用户指南 - EasyEDA*. https://docs.easyeda.com/cn/PCB/Route
5. *Interactive Routing | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/routing/interactive?version=22.
6. *PCB Editor | 9.0 | English | Documentation | KiCad*. https://docs.kicad.org/9.0/en/pcbnew/pcbnew.html
7. *KiCad 10.0.9 Release*. https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release
8. *KiCad Version 11.0.0 Release Candidate 1 Available | KiCad*. https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available
9. *2026 End of Year Fund Drive: The Year Our Contributors Doubled*. https://www.kicad.org/blog/2026/12/2026-End-of-Year-Fund-Drive-The-Year-Our-Contributors-Doubled/
10. *Using Differential Pairs in Allegro PCB Editor - Parallel Systems*. https://www.parallel-systems.co.uk/wp-content/uploads/2020/02/diffpairs_Cadence_App_Note_165.pdf
11. *DDRx Design and Verification | Siemens Software*. https://eda.sw.siemens.com/en-US/eda-cloud-solutions/pcb/hyperlynx/signal-integrity/ddrx-interface-design-hyperlynx-ddr
12. *Sigrity X Platform | Power Integrity Analysis for PCB & IC Design | Cadence*. https://www.cadence.com/en_US/home/tools/sigrity-x.html
13. *Simulation VIP for DDR5 | Cadence*. https://www.cadence.com/en_US/home/tools/system-design-and-verification/verification-ip/simulation-vip/memory-models/dram/ddr5.html
14. *Blind, Buried & Micro Via Definition | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/defining-via-types?version=21
15. *What's Good About HDI Via Structures - Check out the SPB16.2 Release and See! - System, PCB, & Package Design - Cadence Blogs - Cadence Community*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/what-s-good-about-hdi-via-structures-check-out-the-spb16-2-release-and-see
16. *Electrical Rule Types | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb-electrical-rule-creepage-distance?version=21
17. *PCB Clearance and Spacing Rules in OrCAD X Presto PCB Editor | Cadence*. https://resources.pcb.cadence.com/blog/2020-pcb-clearance-between-layers-and-trace-spacing-rules
18. *Introduction to Creepage and Clearance rules in Electrical Constraints - Allegro X PCB Editor - PCB Design & IC Packaging (Allegro X) - Cadence Community*. https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-pcb-editor/58563/introduction-to-creepage-and-clearance-rules-in-electrical-constraints
19. *Web Viewer | Altium 365 Technical Documentation*. https://www.altium.com/documentation/altium-365/viewers/web-viewer?version=5
20. *Cadence Multiphysics System Analysis*. https://www.cadence.com/content/dam/cadence-www/global/en_US/documents/tools/system-analysis/multiphysics-analysis-brochure.pdf
21. *Allegro X Design Platform | PCB & System Design | Cadence*. http://www.cadence.com/en_US/home/tools/pcb-design-and-analysis/allegro-x-ai.html
22. *Altium Designer MCP | Altium Developer Center Technical Documentation*. https://www.altium.com/documentation/altium-developer-center/altium-designer/mcp?version=5
23. *OrCAD X Platform Offerings | Cadence*. https://www.cadence.com/en_US/home/resources/datasheets/orcad-x-platform-tiers.html
24. *Layout automation using advanced PCB design techniques - Part 3 - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2019/10/08/layout-automation-using-advanced-pcb-design-techniques-part-3
25. *Routing automation - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2022/12/09/routing-automation
26. *Setting Up & Running a DRC | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/setting-up-running-pcb-design-rule-check
27. *LibrePCB 2.1.0 Released | LibrePCB Blog*. https://librepcb.org/blog/2026-05-19_release_2.1.0
28. *How to Master the Game of Setting Rules: Constraint Manager - Siemens Xcelerator Academy*. https://blogs.sw.siemens.com/xcelerator-academy/2023/03/27/how-to-master-the-game-of-setting-rules-constraint-manager
29. *Cross-Probing & Selecting | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/sch-pcb/cross-probing-selecting
30. *Working with Signal Integrity Analysis Results | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/analyzing-pcb/si-analysis/si-analyzer-altium/results
31. *Schematic Editor | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/eeschema/eeschema.html
32. *Keeping the Schematics & PCB Synchronized | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/keeping-schematics-pcb-synchronized?version=22
33. *EasyEDA Std Simulation FAQ | EasyEDA Std User Guide*. https://docs.easyeda.com/en/FAQ/Simulation
34. *Introduction | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/introduction/introduction
35. *扇出布线 | 嘉立创EDA专业版用户指南*. https://prodocs.easyeda.com/cn/pcb/route-fanout-routing
36. *Equal Length Tunning | EasyEDA Pro User Guide*. https://prodocs.lceda.cn/en/pcb/route-equal-length-tuning
37. *Differential Pair Equal Length Tuning | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/pcb/route-differential-pair-equal-length-tuning
38. *LibrePCB 1.2.0 Released | LibrePCB Blog*. https://librepcb.org/blog/2024-12-01_release_1.2.0
39. *Reduce Design Time Using Routing Automation – Part 2 - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2019/04/05/reduce-design-time-using-routing-automation-part-2
40. *Constraint Management in the Xpedition Flow (Modern UX)*. https://training.plm.automation.siemens.com/ilt/iltdescription.cfm?pID=298975-US_____EDA__2510___1197
41. *Using Differential Pairs in Allegro PCB Editor*. https://cdn.pathfactory.com/assets/preprocessed/11262/a2bbb774-6834-4572-804d-610543531b0e/a2bbb774-6834-4572-804d-610543531b0e.29a7be77-d01a-46d9-adf3-260fd1c1b7a7
42. *What's Good About Allegro PCB Editor Fiber Weave Effect—Zig-Zag Routing? New Capabilities in 16.6-2015! - System, PCB, & Package Design - Cadence Blogs - Cadence Community*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/what-39-s-good-about-allegro-pcb-editor-fiber-weave-effect-zig-zag-routing-new-capabilities-in-16-6-2015
43. *DDRx Design and Verification - HyperLynx*. https://www.siemens.com/en-us/products/pcb/hyperlynx/signal-integrity/ddrx-interface-design-hyperlynx-ddr
44. *Defining the Via Types for Use with Your Board | Altium Designer 19.0 Technical Documentation*. https://www.altium.com/documentation/altium-designer/defining-via-types?version=18.0
45. *Advanced High Density PCB Layout and Design in Altium*. https://resources.altium.com/p/advanced-hdi-design-using-altium-designer
46. *单路布线 | 嘉立创EDA专业版用户指南*. https://prodocs.easyeda.com/cn/pcb/route-single-routing
47. *Routing Rule Types | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/design-rule-types/routing
48. *Function comparison between EasyEDA Standard Edition and EasyEDA Professional Edition | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/introduction/std-vs-pro/
49. *Allegro PCB Designer Analog/RF Option Datasheet | Cadence*. https://www.cadence.com/en_US/home/resources/datasheets/allegro-pcb-designer-analog-rf-option-ds.html
50. *PADS Professional RF Option*. https://mostec.com.tw/wp-content/uploads/2021/04/PADS_PP_DS_Advanced_RF_Desing_Option.pdf
51. *How to Analyze Creepage and Clearance in a PCB Design | EMA Design Automation*. https://www.ema-eda.com/how-to-page/how-to-analyze-creepage-and-clearance-in-a-pcb-design
52. *Cadence Introduces AuraStack AI Super Agent, the World’s First Agentic AI Platform for PCB and Advanced Packaging | Cadence*. https://www.cadence.com/en_US/home/company/newsroom/press-releases/pr/2026/cadence-introduces-aurastack-ai-super-agent-the-worlds-first.html
53. *The intersection of AI and PCB design | Siemens*. https://www.siemens.com/en-us/products/pcb/ai-pcb-design-intersection/
54. *HyperLynx brings physics-validated agentic AI | Siemens*. https://news.siemens.com/en-us/siemens-hyperlynx-agentic-toolkit
55. *OrCAD X and Allegro X | Cadence*. https://resources.pcb.cadence.com/in-design-analysis/2024-orcad-x-and-allegro-x
56. *Interactive Routing | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/routing/interactive?check_logged_in=1
57. *Design Rule Check (DRC) | EasyEDA Std User Guide*. https://docs.easyeda.com/en/PCB/Design-Rule-Check/index.html
58. *librepcb-documentation.pdf*. https://librepcb.org/docs/librepcb-documentation.pdf
59. *OrCAD X – Unified PCB Design Without Compromise | Cadence*. https://www.cadence.com/en_US/home/resources/datasheets/orcad-x-pcb-design-platform-ds.html
60. *Getting Started in KiCad | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/getting_started_in_kicad/getting_started_in_kicad.html
61. *EasyEDA Pro Quick Start | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/quick-start.html
62. *Defining High Speed Signal Paths with xSignals | Altium Designer 25, 24 and 23 Technical Documentation*. https://www.altium.com/documentation/altium-designer/defining-high-speed-signal-paths-with-xsignals-ad
63. *Pin Package Delay | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/high-speed-design/xsignals/pin-package-delay
64. *EasyEDA Pro Tutorial FAQ*. https://image.easyeda.com/files/EasyEDA-Pro-Tutorial_v1.8.45.pdf
65. *LibrePCB 2.1.1 Released | LibrePCB Blog*. https://librepcb.org/blog/2026-06-12_release_2.1.1
66. *Allegro X Design Platform | PCB & System Design | Cadence*. https://www.cadence.com/en_US/home/tools/pcb-design-and-analysis/allegro-x-design-platform.html
67. *BoardSurfers: Training Insights: Setting Up and Using Pin Delays in ...*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/setup-pin-delays-in-constraint-manager
68. *Removing Unused Pads & Adding Teardrops | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/removing-unused-pads-adding-teardrops?gt=
69. *Designing a Rigid-Flex PCB | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/designing-rigid-flex-pcb
70. *Rigid-flex PCB design | Siemens*. https://www.siemens.com/en-us/products/pcb/engineering-productivity-and-efficiency/advanced-design/rigid-flex-pcb-design
71. *How to Design Coplanar Waveguide with Ground in Your PCB*. https://www.altium.com/solution/coplanar-waveguide-with-ground
72. *Defining Design Requirements Using the Constraint Manager | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/constraint-manager?version=24
73. *Valor NPI - Siemens*. https://static.sw.cdn.siemens.com/siemens-disw-assets/public/ZT28akbCCWheCWzbLUVfi/en-US/Siemens-SW-ValorNPI-FS-83749-C1%2BAK.pdf
74. *Valor NPI Cross-Probe (EDA Sync) with Allegro® Workaround*. https://support.sw.siemens.com/en-US/okba/KB000180487_EN_US/Valor-NPI-Cross-Probe-EDA-Sync-with-Allegror-Workaround/index.html
