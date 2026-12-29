# HyperRoute compared with six EDA families

29 December 2026 · Independent second review · Research only

## Executive summary

**Start with constraint editing, manufacturing checks during edits and memory timing.** An engineer should be able to paste a class matrix, see which nets change, drag a footprint and see its mask violations, then locate the bit that limits a memory interface. The existing engine supplies rules, geometry, paths and waveforms for all three steps. Each step has a small test case that can disprove the implementation.

Across 100 comparisons I found **41 distinct candidate gaps**, 48 rows with an existing capability, one separately flagged work in progress, eight unresolved comparisons and two boundaries on scope. Some covered rows include narrower unfinished work. These are counts of user operations, not market scores. The [candidate list](proposed_plan_items.json) contains the 41 gaps in rank order. It assigns no plan numbers.

- **Where HyperRoute already competes.** Repeated layout blocks, interactive routing, constrained pairs, path delay including package pins, insulation checks, EM cutouts, checked fabrication packages, local collaboration and reversible model updates all have owners. Search determinism, exact clearance, offline review and the separation of proposed and applied edits are strengths. The source material gives no common benchmark on which to assert a speed or routing-quality lead.
- **Where the largest differences remain.** Altium connects requirements, part usage and managed releases. Cadence and Siemens take channel analysis beyond geometry and extend verification into mechanical and production workflows. KiCad and LibrePCB expose useful production exports. EasyEDA Pro can create a simple enclosure in the board workflow. These are different engineering outcomes, even where two products use the same feature name.
- **Where to exercise restraint.** A mask audit can support an interactive checker. A waveform does not by itself validate a DDR timing model. A board temperature field needs materials, mounts, fluid boundaries and independent correlation before it supports a mechanical prediction. Start those studies with reference problems and explicit refusal states.

## Baseline and method

I used [the plan](../../PLAN.md) at `9f5214c32466672582064fc78fe53c24151950f3` (574 done of 641), [architecture](../../ARCHITECTURE.md), [the project overview](../../../README.md) and the [first Codex](../eda-competitor-gaps-codex-2026-12-29/NOTES.md) and [Neon](../eda-competitor-gaps-neon-2026-12-29/NOTES.md) reviews. The current plan supersedes their provisional numbering. I read the item inventory across waves 1–22 and the additional solver wave, then checked overlapping acceptance criteria, exclusions and source operations. Open, blocked and partially qualified work is reserved. A closed experiment alone does not establish a shipping capability.

The second baseline is the supplied Merge Train 28 completion list, with local history inspected at `4e96c092e2c02bf9771ccbd7c08586b0bf8d6c05`. It covers 179, 279, 280, 316, 331, 532, 640 and 642–647. The latter cover typed board requests, the 74-entry catalog and synthesis, board generation, CLI edits, Studio and plugin UI, and qualification. The qualification record at `70721956b:bench/sweeps/2026-12-29_item647-prompt-to-pcb-10prompts/README.md` counts **eight original boards plus an edit** and a tenth refusal. It reports 262/262 connections and zero ERC errors or DRC violations across the generated cases. This is recorded evidence on that branch, with no rerun or claim about arbitrary prompts.

For each comparison I asked what the user supplies, what changes and what artifact proves success. A new editor command qualifies only when an existing operation cannot produce the requested outcome. I checked the following boundaries in particular.

| Existing work | Evidence that limits the proposed extension |
|---|---|
| 58, 141, 312, 408, 571 | [Path calculations](../../../src/xsignal.cpp) already add endpoint delay. The [pair inspector](../../../src/diff_pair_inspector.cpp) reports local mismatch even when bends cancel it. Read/write sampling windows and fabric-relative routing remain distinct. |
| 66, 267, 574, 595, 609 | Span, stack/stagger, protection, plating and backdrill checks preclude a generic HDI item. No confirmed arbitrary laser-build sequence or manufacturer qualification follows from these checks. |
| 343, 407, 555, 556 | Item 343 closed with a relative comparison. Item 407 adds cavity and load-step checks. A population optimizer needs qualified absolute limits for every evaluated rail. |
| 400, 401, 402, 602, 604 | The [schematic writer](../../../include/kr/schematic_writer.hpp) imports CSV pin tables. Footprint creation, solid generation and linked blocks already have items. Database field refresh and part requests have different acceptance tests. |
| 406, 480, 515, 538–568, 635–640 | [EMC analysis](../../../src/emc_audit.cpp) includes a conducted test plan. Buffer models, field responses, passive reductions and solver qualification do not supply active receiver models or measured receiver-port spectra. |
| 430–434, 463, 615 | [Stock checks](../../../tools/distributor_stock.py) and [part alternatives](../../../tools/part_alternatives.py) already handle authorized stock and lifecycle information. The new work concerns effects across builds and the provenance of declarations. |
| 436, 437, 446, 470, 597–601, 608 | Item 597 already compares incremental track and via clearance against a full result. The live proposal targets mask and legend changes that leave copper identical. Rule explanations and formula evaluation remain with 598/599. |
| 107, 147, 167, 488, 506, 605–610, 619 | [Fabrication checks](../../../tools/fab_output_check.py) invoke an external D-356 exporter and request CSV placement. X3 artwork attributes, IPC-2581C and ODB++ packages do not prove an X3 component writer or an independent D-356A writer. |
| 456–458, 612–614, 617 | [Harness inputs](../../../include/kr/harness_cut_list.hpp) require the dimensions. Fold, proposal and mate checks already exist. Inferring a branch route, flattening it to scale and propagating a child change require separate evidence. |
| 586–589, 620–634, 641–647 | Retrieval, local training, placement suggestions, verified routing portfolios and prompt generation are reserved. A command predictor would only reorder allowed suggestions. |

## Complete 7-tool feature comparison matrix

**D** means the plan records the cited operation as done within its limits. **W** means work is reserved or unfinished. **T** uses the follow-on baseline. **Partial** identifies the closest narrower operation. **?** means public evidence did not establish that particular operation. It never means a product lacks it. **Covered** credits the named core operation without implying equivalent breadth, licensing, accuracy or user interface. **Planned** flags a known shortfall already assigned. **Boundary** identifies a real external difference excluded from the count. **Unknown** records an unresolved comparison.

Every **Gap** points to a local rank below. High, medium and exploratory correspond to P1, P2 and P3. Product cells name the narrowest identified tool where possible. OX and AX mean OrCAD X and Allegro X. X and P mean Xpedition and PADS Professional. A named companion, server, beta or external tool requires separate verification. No blank cell or sum of product columns enters the count.

### Capture, reuse, parts, governance and automation

[Report 01 and sources](REPORT-01.md) · See also the [KiCad 9 database library guide](https://docs.kicad.org/9.0/en/eeschema/eeschema.html), [LibrePCB assembly data](https://librepcb.org/docs/user-manual/project-editor/assembly-data), [Altium part requests](https://www.altium.com/documentation/altium-365/workflow-part-requests) and [Xpedition command prediction](https://resources.sw.siemens.com/en-US/technology-overview-process-prediction-explained-in-xpedition-layout).

| Feature Domain | Feature | HyperRoute (status & item #) | Altium | KiCad | EasyEDA | LibrePCB | Cadence OrCAD/Allegro X | Siemens Xpedition/PADS | Gap Severity |
|---|---|---|---|---|---|---|---|---|---|
| Capture | Hierarchy, repeated rooms | D 195/400/604 linked instances | channels + rooms | 9/10 repeated sheets | Std flat, Pro modules | flat pages | Capture hierarchy | X managed reuse | Covered |
| Capture | Assembly variants and fitted BOM | D 199/488/615 | variants + 365 BOM | 9 DNP, 10 variants | Pro replacements | variants + alternates | Capture variants | P variants | Covered |
| Capture | Paired sheet and layout reuse | D 101/604 sync | managed blocks | 9 sheets, 10 PCB blocks | Pro paired reuse | ? | AX managed reuse | X EDM, P physical reuse | Covered |
| Capture | Named nested signal interfaces | Partial 349/400 buses only | signal harness types | bus groups and aliases | Pro module pins | ? | ports and groups | signal groups | **Gap 11 · Medium** |
| Capture | Bank-aware programmable IO exchange | Partial 256–261 swaps | Pin Mapper beta | ? | Pro swaps | ? | separate planning | X IO Optimizer | **Gap 7 · High** |
| Capture | Simulation pin association | D 404/480/513 model mapping | component models | 9/10 mapper | ? | ? | PSpice | HyperLynx | Covered |
| Libraries | Symbol and pin table creation | D 400/443/602 CSV | library editor | 10 pin table | symbol editor | library editor | Librarian | P Premium templates | Covered |
| Libraries | Parametric land patterns | D 401 IPC-7351 subset | IPC wizard | wizards | Pro generator | editor | Librarian | P Premium IPC builder | Covered |
| Libraries | Parametric solid creation vs attachment | W 402 STEP/GLB, D 455 fit | package wizard | attach models | Pro attach, Std limited | STEP, external generator | 3D libraries | model libraries | **Planned** |
| Libraries | Device identities and upgrade checks | D 449/602/603 | managed models | library checks | supplier properties | typed entities + CLI | managed library | EDM | Covered |
| Libraries | Database-backed symbol fields | Partial 485/602 archives | database libraries | ODBC | supplier catalog | ? | CIS | EDM | **Gap 37 · Exploratory** |
| Libraries | New-part request and disposition | Partial 432/602 validate parts | 365 requests | ? | ? | ? | managed requests | creation service | **Gap 38 · Exploratory** |
| Sourcing | Attribute and exact part search | D 432/433 | manufacturer search | local fields | supplier library | MPN data | CIS and Live BOM | PartQuest | Covered |
| Sourcing | Live stock and alternatives | D 430–433 consent helper, 615 offline | 365 suppliers | ? | connected catalog | online parts | Live BOM | PartQuest | Covered |
| Sourcing | PCN or EOL impact across projects | Partial 433 lifecycle per part | 365 Parts in Use | ? | ? | lifecycle only | third-party PCN tools | EDM + lifecycle | **Gap 8 · High** |
| Sourcing | RoHS and REACH document status | Partial 432 general evidence | 365 provider | ? | ? | ? | Live BOM providers | PartQuest | **Gap 12 · Medium** |
| Sourcing | Conflict-mineral declaration chain | Unknown 432 general attributes | provider scope ? | ? | ? | ? | ? | ? | Unknown |
| Review | Schematic semantic and visual comparison | D 412/413/483/557 object diff, local history | graphical + logical | external, 11 development | Pro compare | text diff | version review | EDM compare | Covered |
| Review | Git and local revision restore | D 109/438/557 | external VCS | 10 manager | local export | text + CLI | collaboration server | EDM versions | Covered |
| Review | Selectable design synchronization | D 400/422/483 | ECO compare | PCB update | Pro update | linked design | Capture ECO | X synchronization | Covered |
| Review | Requirement links and verification | Partial 100/412/481/566 | 365 portal | ? | ? | ? | ? | X system flow | **Gap 6 · High** |
| Review | Approved PLM BOM change exchange | Partial 605/616 file reviews | 365 PLM | BOM only | BOM only | BOM jobs | Pulse / connectors | Teamcenter | **Gap 9 · High** |
| Review | Live ERP posting and serial effectivity | No verified connector 605 | PLM, ERP ? | ? | ? | ? | PLM, ERP ? | PLM, ERP ? | Unknown |
| Review | Concurrent local editing | D 483/516 leases + merge | workspace review | file workflow | team workflow | files | concurrent schematic | EDM | Covered |
| Review | Hosted stakeholder review | Partial 412/439/516 local | 365 | ? | cloud team | ? | collaboration server | EDM, P Premium | **Boundary** |
| Automation | Installable editor actions | Partial 7/409/645 client and CLI | scripting | 9/10 IPC, 11 broader | Pro CLI and API | CLI jobs | integrations | integrations | **Gap 36 · Exploratory** |
| AI | Capture and part advice | D 434/623/624, T 642–647 | MCP early access | ? | Pro agent bridge | ? | layout focus | CELUS integration by tier | Covered |
| AI | Placement, critical nets and route trials | D 627–631 ranked trials | ? | ? | ? | ? | AX AI placement and nets | assistive tools | Covered |
| AI | Predict the next editor command | Partial 440/519 palette | ? | ? | ? | ? | ? | X process prediction | **Gap 39 · Exploratory** |
| AI | Verified local advice and rollback | D 623/625/634, W 641 NPU | MCP preview | ? | external agent | ? | AI assistance | copilot | Covered |

### Rules, interactive layout, high-speed routing and flex

[Report 02 and sources](REPORT-02.md) · Compare [interactive checking](https://www.altium.com/documentation/altium-designer/tutorial/verifying-board-design), [manufacturing rules](https://www.altium.com/documentation/altium-designer/pcb/design-rule-types/manufacturing), [OrCAD X cross-selection](https://resources.pcb.cadence.com/blog/2024-cross-select-components-in-orcad-x) and [Allegro X AI](https://www.cadence.com/en_US/home/resources/videos/tools/pcb-design-analysis/automate-pcb-pr-tasks-with-allegro-x-ai-for-design-in-minutes.html).

| Feature Domain | Feature | HyperRoute (status & item #) | Altium | KiCad | EasyEDA | LibrePCB | Cadence OrCAD/Allegro X | Siemens Xpedition/PADS | Gap Severity |
|---|---|---|---|---|---|---|---|---|---|
| Rules | Custom and same-net spacing, precedence | D 67/358/374/598/599 | rules + same net | custom rules | Pro hole gap | DRC | AX same net | X constraints | Covered |
| Rules | Editable constraint worksheet | Partial 398/429/598 | Constraint Manager | 10 forms | Pro clearance table | ? | OX/AX workbook | X workbook | **Gap 1 · High** |
| Rules | Online track and via checks | D 423/436/470/597 | online | interactive | Std live | DRC | AX online | interactive | Covered |
| Rules | Live mask and silkscreen violations | Partial 446/450/608 batch | online rule set | batch DRC | live subset ? | ? | tier dependent | ? | **Gap 2 · High** |
| Review | Cross-probe sheet and PCB | D 421 pins and nets | linked | 9/10 | Std/Pro | 2.1 | OX cross-select | X cross-probe | Covered |
| Review | BOM, 3D and waveform navigation | D 413/421/478 separate links | linked views | probe to plot | Pro probes | 3D, waveform ? | PSpice + editor | AMS + editor | Covered |
| Review | Single selection bus across all five views | Partial 413/421/478 | full chain ? | ? | ? | ? | ? | ? | Unknown |
| Routing | Drag, walk around and shove | D 436/474 bounded | interactive shove | push and shove | Std no, Pro ? | ? | AX, OX by tier | P shove | Covered |
| Routing | Sketch and multi-line interactive routing | D 278/473 | multi-route | interactive | Pro multi-route | external router | AX multi-line | P sketch | Covered |
| Routing | Dense fanout and guided automatic route | D 55/70/72, W 94 | guided completion | manual tools | Pro fanout, Std auto | external router | AX automation | P Premium | Covered |
| Routing | Teardrops, fillets and neckdowns | D 67/71/243/582 | teardrop + neck | teardrop | Pro fillet and bevel | ? | AX taper options | ? | Covered |
| Timing | Fly-by, T, star, driver-to-load | D 141/366/408 | xSignals | 10 path rules, point tuner | ? | ? | AX topology | X topology | Covered |
| Timing | Phase, running skew and package delay in ps | D 58/189/312/408/571 | package delay | 10 pad delay and time | length tuning | ? | AX relative and dynamic | X delay | Covered |
| Timing | Editable meanders and matched pairs | D 57/60/497/570/600 | pairs + tuning | pairs + tuning | Pro tuning | ? | AX tune | P tune | Covered |
| Timing | Glass-weave avoidance geometry | Missing beyond 58/507 | ? | ? | ? | ? | Allegro historical zigzag | ? | **Gap 21 · Medium** |
| HDI | Blind, buried, stacked, staggered, via-in-pad | D 66/267/574/609 declared rules | microvia workflows | via spans | Pro spans | ? | AX HDI | exact build ? | Covered |
| HDI | Any-layer laser sequence and process qualification | Partial 66/595 spans | recipe ? | ? | ? | ? | recipe ? | ? | Unknown |
| Flex | Fold order, coverlay and collision checks | D 514/612 | bend model | ? | ? | ? | AX flex option | X bends | Covered |
| Flex | Edit a bend and inspect folded pose | Partial 514/612 audit | bend editor | ? | ? | ? | AX by tier | X bend areas | **Gap 20 · Medium** |
| RF | Impedance and coplanar design | D 71/475/611 selected structures | CPW impedance | calculator | ? | ? | Analog/RF option | P RF option | Covered |
| RF | Planar stubs, fences, meanders and couplers | D 497/611 explicit geometry | via shielding | tuning | tuning | ? | RF option | RF option | Covered |
| Safety | Creepage, clearance and isolation slots | D 246–248/250–253, W 249 | surface paths | 10 creepage | ? | ? | AX creepage | HyperLynx DRC | Covered |
| Safety | Arbitrary 3D CTI-dependent barrier surfaces | Partial 250/251 geometry limits | ? | ? | ? | ? | ? | ? | Unknown |

### Simulation, electrical validation and reliability

[Report 03 and sources](REPORT-03.md) · See the [SystemSI capabilities](https://www.cadence.com/en_US/home/resources/datasheets/sigrity-systemsi-signal-integrity-solutions-ds.html), [HyperLynx DDR flow](https://www.siemens.com/en-us/products/pcb/hyperlynx/signal-integrity/ddrx-interface-design-hyperlynx-ddr/), [PDN optimizer](https://www.siemens.com/en-us/products/pcb/hyperlynx/power-integrity/hyperlynx-pi-power-distribution-network-optimization/) and [FMEDA integration](https://resources.sw.siemens.com/en-US/white-paper-integration-of-xpedition-hyperlynx-ams-and-modelwise-paitron-for-automated/).

| Feature Domain | Feature | HyperRoute (status & item #) | Altium | KiCad | EasyEDA | LibrePCB | Cadence OrCAD/Allegro X | Siemens Xpedition/PADS | Gap Severity |
|---|---|---|---|---|---|---|---|---|---|
| Simulation | SPICE DC, AC, transient and noise | D 404/478/479, W 639, T 640 | MixedSim | ngspice | Std SPICE, Pro version dependent | external, integrated planned | PSpice | AMS option | Covered |
| Simulation | Coupled analog and digital events | Partial 404/635 | MixedSim | 10 digital models | Pro simulator | ? | PSpice mixed | HyperLynx AMS | **Gap 18 · Medium** |
| Simulation | Statistical tolerance yield | Partial 478/507/513 | Monte Carlo | custom directives | ? | ? | PSpice Advanced | AMS Monte Carlo | **Gap 10 · High** |
| Simulation | Time-dependent stress and derating | Partial 342/564 | ? | ? | ? | ? | PSpice Smoke | ? | **Gap 22 · Exploratory** |
| SI | Local IBIS buffers and receiver transients | D 476/480 | full scope ? | 9/10 buffers | Pro direct limited | ? | Sigrity | HyperLynx | Covered |
| SI | IBIS-AMI algorithmic models | Missing beyond 480 | ? | ? | ? | ? | SystemSI | HyperLynx SI | **Gap 17 · Medium** |
| SI | SerDes eye, BER, jitter, PCIe masks | Partial 476/515/563 | SI beta metrics | external extraction | ? | ? | SystemSI | HyperLynx compliance | **Gap 5 · High** |
| SI | DDR4/5 read and write windows | Partial 141/408/571 | ? | ? | ? | ? | Sigrity DDR | HyperLynx DDR | **Gap 3 · High** |
| SI | Actual controller training firmware execution | Unknown 571 timing only | ? | ? | ? | ? | VIP separate | simulation only | Unknown |
| Fields | S-parameters, Touchstone, 3D EM | D 479/515/538–545/558–563 fixture scope | external Ansys | 10 SP, external RFsim | ? | ? | PowerSI / Clarity | HyperLynx solvers | Covered |
| PI | DC IR, branch and load limits | D 45/117/188/306/477 | Power Analyzer | ? | ? | ? | Sigrity DC | DC Drop | Covered |
| PI | AC target breaches and droop | D 407/555, 343 relative | external PI | ? | ? | ? | PowerSI | AC Decoupling | Covered |
| PI | Discrete decoupling optimization | Partial 328/407/556 | ? | ? | ? | ? | OptimizePI | PDN Optimizer | **Gap 4 · High** |
| Thermal | Electrothermal placement and cooling | D 45/49/154/169, T 179 | external Icepak | ? | ? | ? | Celsius | HyperLynx + thermal | Covered |
| Thermal | Conjugate board and enclosure CFD | Partial 154/304 forced flow | external Icepak | ? | ? | ? | Celsius CFD | Simcenter | **Gap 19 · Medium** |
| Mechanics | Vibration and modal stress | Partial 334 risk only | external transfer | ? | ? | ? | ? | X DfR Virtual HALT | **Gap 23 · Exploratory** |
| Mechanics | Thermal deformation and warpage | Partial 269 symmetry | external Mechanical | ? | ? | ? | Celsius stress | Simcenter transfer | **Gap 24 · Exploratory** |
| Mechanics | Qualified drop shock and solder life | Unknown 334/612 | external solder fatigue | ? | ? | ? | drop ? | fatigue transfer, drop ? | **Boundary** |
| EMC | Conducted and radiated risk screens | D 406/543/564 | external EM | external solver | ? | ? | Sigrity EMI | HyperLynx DRC | Covered |
| EMC | Cable, LISN and receiver response | Partial 406 lab plan | external route ? | ? | ? | ? | system EM, LISN ? | Simcenter system study | **Gap 25 · Exploratory** |
| Safety | Operational failure analysis and diagnostics | Partial 566/610 | ? | ? | ? | ? | ? | X + AMS + Paitron | **Gap 40 · Exploratory** |
| System | Package bump to board continuity | Partial 602/614 | ? | ? | ? | ? | ? | Substrate Integrator | **Gap 41 · Exploratory** |

### Mechanical, harness and production workflows

[Report 04 and sources](REPORT-04.md) · See [EasyEDA Pro shell creation](https://prodocs.easyeda.com/en/pcb/place-3d-shell-outline/index.html), [LibrePCB production formats](https://librepcb.org/features/output-jobs/), [KiCad 10 board import and placement export](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html) and [Valor production engineering](https://resources.sw.siemens.com/en-US/fact-sheet-valor-process-preparation-complete-engineering-solution-for-pcb-assembly-test/).

| Feature Domain | Feature | HyperRoute (status & item #) | Altium | KiCad | EasyEDA | LibrePCB | Cadence OrCAD/Allegro X | Siemens Xpedition/PADS | Gap Severity |
|---|---|---|---|---|---|---|---|---|---|
| Mechanical | STEP models and IDX proposals | D 443/455/613 | STEP, IDX extension | STEP | Std OBJ, Pro STEP | STEP jobs | MCAD integration | X and P Premium IDX | Covered |
| Mechanical | Change review inside a connected MCAD host | Partial 613 file-based | CoDesigner | external FreeCAD StepUp | ? | ? | named integrations | X with NX | **Gap 32 · Exploratory** |
| Mechanical | Generate case from outline | Partial 443/456 | ? | ? | Pro shell editor | ? | ? | ? | **Gap 33 · Exploratory** |
| System | Board mates and 3D stack clearance | D 614 | multi-board | ? | Pro merge only | ? | AX systems | X multi-board | Covered |
| System | Propagate changes to daughter designs | Partial 457/614 | child updates | ? | ? | ? | AX system scope ? | X system flow | **Gap 13 · Medium** |
| Harness | Wiring, cut list, terminals and splice allowances | D 457/458/617 | harness drawings | external WireViz | ? | ? | ? | Capital | Covered |
| Harness | Bundle route, covering and splice placement | Partial 456/617 | CoDesigner routing | ? | ? | ? | ? | NX + Capital | **Gap 30 · Exploratory** |
| Harness | Shield groups and termination drawings | Partial 457/617 | shield objects | ? | ? | ? | ? | coverings | **Gap 31 · Exploratory** |
| Harness | Full-scale flattening and nailboard | Partial 458/617 | workbook | external diagrams | ? | ? | ? | Capital Formboard | **Gap 29 · Exploratory** |
| Harness | Machine-specific continuity tester file | Unknown 457 checklist | ? | ? | ? | ? | ? | ? | Unknown |
| Interchange | Legacy PADS ASCII layout import | Missing beyond 164/168 | ? | 10 importer | ? | ? | ? | BluePrint reader | **Gap 34 · Exploratory** |
| Fabrication | Gerber, drill and physical net check | D 147/167/506/595 | Gerber | Gerber | Std/Pro | Gerber | OX outputs | CAM tools | Covered |
| Fabrication | IPC-2581 and ODB++ packages | D 606 bounded export and verification | both | both | Pro ODB++, 2581C private | ? | OX both | BluePrint reads | Covered |
| Fabrication | Gerber X3 placement writer | Partial 167 attributes, 488 placements | ? | 10 placement | ? | placement | ? | ? | **Gap 16 · Medium** |
| Fabrication | Independent IPC-D-356A test writer | Partial 107/147 external D-356 | D-356A | D-356 | Pro D-356A | D-356A | D-356 | ? | **Gap 35 · Exploratory** |
| Production | Versioned jobs and associative drawings | D 605/607 | OutJob + Draftsman | jobsets | fab files | output jobs | Live DOC | BluePrint | Covered |
| Production | Panel construction and rotated placement | D 487/619 | arrays | external KiKit | Pro arrays, manual mix | ? | tier ? | BluePrint | Covered |
| Production | Optimize panel replication and utilization | Partial 619 supplied layout | arrays | external | Pro repeated | ? | ? | Process Preparation X | **Gap 15 · Medium** |
| Verification | Fabrication and assembly checks | D 200/329/596/608, T 331, W 333 | rules | DRC | separate JLC DFM | DRC | DFA/DFF | Valor NPI | Covered |
| Verification | Factory report return and disposition | Partial 412/414/616 | 365 comments | ? | JLC DFM report | ? | review tools | PCBflow | **Gap 14 · Medium** |
| Production | Generate compensated stencil | Partial 446/608 | paste output | paste output | ? | paste Gerber | ? | Valor tooling | **Gap 26 · Exploratory** |
| Production | SMT line and feeder assignment | Partial 596/619 | placement output | placement output | placement output | placement output | ? | Valor programming | **Gap 27 · Exploratory** |
| Test | Access, boundary scan and DFT evidence | D 264/265/610 | test points | DRC | test exports | ? | DFT checks | TestWay | Covered |
| Test | ICT and flying-probe program preparation | Partial 610 coverage | test reports | ? | ? | ? | ? | Valor test prep | **Gap 28 · Exploratory** |
| Production | Complete machine-specific factory simulation | Unknown 619 cost only | ? | ? | ? | ? | ? | separate products, exact scope ? | Unknown |

## Genuine Unplanned Gaps

Ranks are study identifiers only. I ranked likely escaped faults, number of affected designs and reuse of existing engines ahead of specialist workflows with a high validation cost. P1 is the first ten to investigate. P2 is narrower or needs additional model data. P3 requires a specialist workflow, external authority or lower-priority integration. The [JSON](proposed_plan_items.json) gives each proposal two test scenarios, acceptance and stop criteria, related plan dependencies and source URLs. Numerical targets in those tests are proposed engineering thresholds, never measurements of either product.

| Rank | Proposed capability and public evidence | Why it matters | Existing boundary |
|---:|---|---|---|
| 1 · P1 | [Edit rule matrices with a preview of every affected net](<https://www.altium.com/documentation/altium-designer/sch-pcb/constraint-manager>) | One pasted value can silently loosen isolation across a whole class. | 398 shows changes, 429 assigns classes and 598/599 resolve rules and formulas. |
| 2 · P1 | [Show fabrication-rule violations during unsaved layout edits](<https://www.altium.com/documentation/altium-designer/pcb/drc>) | Moving text or changing a mask opening can spoil a printable layer while every copper clearance stays legal. | 437 updates on save, 446/450/608 check process geometry and 597 incrementally rechecks track and via clearance. |
| 3 · P1 | [Verify read and write timing windows for each memory byte lane](<https://www.siemens.com/en-us/products/pcb/hyperlynx/signal-integrity/ddrx-interface-design-hyperlynx-ddr/>) | Matched lengths can still miss setup or hold at the sampled threshold. | 141/366 constrain paths, 408 includes package delay and 571 matches a strobe offset. |
| 4 · P1 | [Choose the least-cost capacitor population that meets rail limits](<https://www.siemens.com/en-us/products/pcb/hyperlynx/power-integrity/hyperlynx-pi-power-distribution-network-optimization/>) | Substitution or depopulation can create a narrow resonance even when total capacitance rises. | 328 places parts, 343 is relative, 407 checks droop, 555/556 model impedance and heating. |
| 5 · P1 | [Measure channel eye openings and error-rate margins after equalization](<https://www.siemens.com/en-us/products/pcb/hyperlynx/signal-integrity/>) | An isolated edge does not expose pattern-dependent closure or jitter sensitivity. | 476 plots receiver noise, 480 uses buffers, 515/563 supply channel responses. |
| 6 · P1 | [Trace design requirements through variants to verified results](<https://www.altium.com/documentation/altium-designer/requirements>) | A release can contain passing checks for an earlier version of a requirement. | 100 checks assertions, 412 anchors reviews, 481 links data sheets and 566 collects physics evidence. |
| 7 · P1 | [Reconcile programmable IO banks with the board pin assignment](<https://www.siemens.com/en-us/products/pcb/model-based-systems-engineering/fpga-pcb-codesign/>) | A legal board swap can violate an IO bank supply, clock role or differential pairing. | 256/258/261 constrain swaps and 410 compares interfaces. The plan excludes collecting proprietary pin databases. |
| 8 · P1 | [Find every released assembly affected by a part change](<https://www.altium.com/documentation/altium-365/parts-use>) | An end-of-life part can remain in an older fitted variant or a second product after a new design is fixed. | 431/433 show current stock and alternatives, 615 assigns one order. |
| 9 · P1 | [Reconcile engineering changes with the released product BOM](<https://www.altium.com/documentation/altium-365/plm-integration>) | An approved engineering change can be lost when production and engineering revise the same BOM. | 422/483 synchronize design edits and 605/616 compare release files and placement revisions. |
| 10 · P1 | [Estimate parametric yield with correlated component tolerances](<https://resources.pcb.cadence.com/pspiceuserguide/13-monte-carlo-and-sensitivity-worst-case-analyses>) | Worst-case bounds cannot say how often a production distribution misses a limit. | 478 sweeps parameters, 507 bounds five invariants and 513 measures waveforms. |
| 11 · P2 | [Define reusable typed signal bundles across sheet boundaries](<https://www.altium.com/documentation/altium-designer/schematic/buses-signal-harnesses>) | A repeated block can compile after one member is omitted or two channel indices are reversed. | 349 displays buses, 400 writes bus entries and 604 propagates block changes. |
| 12 · P2 | [Audit material declarations for each fitted assembly](<https://resources.altium.com/p/pcb-design-excellence-through-bom-management>) | A lifecycle label cannot establish which restricted-substance declaration applies to an ordered package. | 432 compares attributes and 615 allocates approved stock. |
| 13 · P2 | [Propagate reviewed connector changes through a multi-board system](<https://resources.altium.com/p/multi-board-design-basics-university-day>) | A corrected connector at one end can leave downstream board and harness revisions inconsistent. | 457/614 validate cables and mated assemblies, 483 merges design files. |
| 14 · P2 | [Track supplier DFM findings through correction and resubmission](<https://www.siemens.com/en-us/products/pcb/pcbflow/>) | A factory exception on a rotated panel may be fixed on the wrong board instance. | 412 binds reviews, 414 reads process limits and 616 compares placement files. |
| 15 · P2 | [Search legal panel layouts for order yield and material use](<https://www.siemens.com/en-us/products/tecnomatix/offerings/process-preparation-x-assembly-panel-design/>) | A valid mixed panel may waste laminate or produce the wrong sales mix. | 487/619 construct specified arrays and verify their transforms. |
| 16 · P2 | [Export and independently verify component placement layers](<https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html>) | A supplier using Gerber X3 placement data can receive a correct copper image with an incorrect bottom orientation. | 167 reads artwork attributes and 488/619 export variant placements and panel coordinates. |
| 17 · P2 | [Run approved algorithmic transmitter and receiver models in isolation](<https://www.siemens.com/en-us/products/pcb/hyperlynx/signal-integrity/>) | An equalized serial receiver can respond differently from a static buffer or fixed filter. | 480 handles table buffers and rejects external code. 563 provides passive networks. |
| 18 · P2 | [Co-simulate event-driven digital logic with analog nets](<https://resources.pcb.cadence.com/pspiceuserguide/15-mixed-analog-digital-simulation>) | A reset ramp crossing a digital threshold can change the next analog load during the same simulation. | 404 solves circuits and 635 compares completed transient operations. |
| 19 · P2 | [Couple routed-board losses to enclosure airflow and temperature](<https://www.siemens.com/en-us/products/simcenter/fluids-thermal-simulation/flotherm/>) | A fan rating does not reveal a stagnant pocket behind a tall component. | 154/169/179/304 use prescribed air, contacts and board feedback. |
| 20 · P2 | [Edit bend geometry with a live folded assembly preview](<https://www.altium.com/documentation/altium-designer/pcb/rigid-flex-design/advanced/defining-bending-lines>) | A designer cannot place a bend interactively by reading a final collision report. | 514 defines regions and 612 checks ordered folds. |
| 21 · P2 | [Preview a glass-weave avoidance pattern on a differential pair](<https://community.cadence.com/cadence_blogs_8/b/pcb/posts/what-39-s-good-about-allegro-pcb-editor-fiber-weave-effect-zig-zag-routing-new-capabilities-in-16-6-2015>) | Two equal-length legs may travel over different fractions of glass and resin. | 58/60/312 model skew and 507 bounds delay without controlled weave-relative route geometry. |
| 22 · P3 | [Compare simulated device stress with time-dependent operating limits](<https://www.cadence.com/en_US/home/resources/datasheets/pspice-advanced-circuit-simulation-ds.html>) | A brief pulse and sustained dissipation need different limits. | 342 checks passive ratings and 564 sweeps switch stress. |
| 23 · P3 | [Map vibration modes and support-sensitive stress onto components](<https://static.sw.cdn.siemens.com/siemens-disw-assets/public/1lxw4IihONRD7zvYV7IRZ5/en-US/Siemens%20SW%20Xpedition%20Design%20for%20Reliability%20(DfR)%20Virtual%20HALT%20FS%2082502%20C1.pdf>) | Moving a support can change resonances without changing a single clearance. | 334 flags local stress risks and 443 checks static enclosure geometry. |
| 24 · P3 | [Transfer temperature fields to a constrained board deformation model](<https://www.cadence.com/en_US/home/tools/system-analysis/thermal-solutions/celsius-thermal-solver.html?CMP=PR_CelsiusPLP_17_19.html>) | A valid cold clearance can disappear after differential expansion. | 150/179 solve heat and 269 reports layer symmetry. The plan excludes uncalibrated warp scores. |
| 25 · P3 | [Model a cable and measurement network for EMC pre-compliance](<https://static.sw.cdn.siemens.com/siemens-disw-assets/public/2DjXkNSk7W34y5CgJhj28T/en-US/Siemens-SW-Addressing-EMC_EMI-and-thermal-issues-in-electric-vehicles-White%20Paper.pdf>) | A geometry warning cannot predict the voltage at a receiver port. | 406 recommends a LISN sweep, 543 balances radiated power and 564 supplies switching cases. |
| 26 · P3 | [Generate a compensated stencil from selected process rules](<https://resources.sw.siemens.com/en-US/case-study-srxglobal/>) | Finding poor paste release leaves the production stencil unchanged. | 446/608 audit existing apertures and transfer ratios. |
| 27 · P3 | [Allocate feeders and generate a checked placement sequence](<https://resources.sw.siemens.com/en-US/fact-sheet-valor-process-preparation-complete-engineering-solution-for-pcb-assembly-test/>) | A valid placement file can still need unavailable slots, nozzles or feeder changes. | 200/596 audit pickups and 619 applies orientation and feeder cost snapshots. |
| 28 · P3 | [Generate a reviewable electrical test sequence from accessible nodes](<https://www.siemens.com/en-us/products/tecnomatix/offerings/process-preparation-x-advanced/>) | Access counts do not tell a test engineer how to use limited channels in sequence. | 264/265 place test points and 610 measures potential fault coverage. |
| 29 · P3 | [Flatten a harness into a dimensioned full-scale assembly drawing](<https://www.siemens.com/en-us/products/capital/offerings/formboard-designer/>) | A shop needs branch stations and bend locations at true scale. | 458 produces wiring steps and 617 calculates cuts from known dimensions. |
| 30 · P3 | [Route protected harness bundles and place splices inside an enclosure](<https://plm.sw.siemens.com/en-US/nx/cad-online/ecad-software/wire-harness-design?sa=X>) | A valid wire list may not fit clips, branches or protective sleeves. | 456 checks a cable transit and 617 consumes supplied dimensions. |
| 31 · P3 | [Represent cable shields and verify drain-wire terminations](<https://www.altium.com/documentation/altium-designer/harness-design?version=24>) | Ordinary net continuity does not describe where a shield starts or how it bonds to a shell. | 457 checks conductors and 617 counts terminals and wire lengths. |
| 32 · P3 | [Review paired changes inside a mechanical editor](<https://www.altium.com/documentation/altium-codesigner/installing-configuring?version=5.5>) | A file exchange does not maintain live object identity in the open mechanical assembly. | 443 imports mechanical geometry and 613 exchanges file proposals. |
| 33 · P3 | [Generate a simple enclosure from the board outline](<https://prodocs.easyeda.com/en/pcb/place-3d-shell-outline/index.html>) | A prototype needs a printable enclosure before a STEP case exists. | 402 builds component models, 443/456 inspect existing cases. |
| 34 · P3 | [Read a legacy ASCII layout with explicit conversion limits](<https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html>) | A legacy design cannot enter the same verification flow without external conversion. | 164/168 define input checks, 165/166/492/493/618 target other formats. Target the PADS Layout ASCII format. |
| 35 · P3 | [Write and validate an independent bare-board test netlist](<https://prodocs.easyeda.com/cn/pcb/export-ipcd356a>) | An independent IPC-D-356A deliverable is useful for imported designs without a source editor. | 107/147 consume a reference export and 506 certifies connectivity. |
| 36 · P3 | [Let approved local extensions propose undoable editor changes](<https://dev-docs.kicad.org/en/apis-and-binding/ipc-api/for-addon-developers/index.html>) | A team cannot register its own checked action against the current selection and uncommitted document. | 7 integrates an external editor, 409 is read-only, 415 owns undo and 645 edits generated projects. |
| 37 · P3 | [Refresh library fields from a versioned parts database](<https://docs.kicad.org/9.0/en/eeschema/eeschema.html>) | A new manufacturer rating can remain stale in hundreds of placed symbols. | 485 imports archives and 602 checks device identity and pin tables. |
| 38 · P3 | [Track a new component request through library acceptance](<https://www.altium.com/documentation/altium-365/workflow-part-requests>) | Two designers can create incompatible records for the same unapproved part. | 432 compares evidence, 485 imports archives and 602 verifies a library update. |
| 39 · P3 | [Suggest likely next commands from local editing history](<https://resources.sw.siemens.com/en-US/technology-overview-process-prediction-explained-in-xpedition-layout>) | Repeated editing sequences still require manual command discovery. | 440/519 expose commands and 623/633 cover design advice and preferences. |
| 40 · P3 | [Relate component faults to safety functions and diagnostic coverage](<https://resources.sw.siemens.com/en-US/white-paper-integration-of-xpedition-hyperlynx-ams-and-modelwise-paitron-for-automated/>) | Detecting an assembly fault does not establish that a field failure is detected in service. | 566 checks part physics and 610 scores production test coverage. |
| 41 · P3 | [Verify die-to-package-to-board terminal mappings](<https://static.sw.cdn.siemens.com/siemens-disw-assets/public/SphNCyPn2HyutN4mspP4Z/en-US/Siemens-SW-Xpedition-Substrate-Integrator-FS-82829-C2-.pdf>) | A correct board ball map can still terminate on the wrong die port after a package revision. | 602 maps symbols to board packages and 614 checks board mates. Neither follows internal bump redistribution. |

### How to test the first ten

| Rank | First discriminating experiment | Decision |
|---:|---|---|
| 1 | Paste mixed mil and mm values over a protected cell. Introduce a cycle and override one pair in a region. | All changed cells agree with fresh point queries and the affected-net diff matches a full rebuild. Undo restores the original rules. |
| 2 | Move a legend across an exposed pad without saving. Increase mask expansion while an older check is pending, then undo. | After each settled edit the marker set equals a full check of that draft. No superseded result becomes current. |
| 3 | Use a two-rank fixture with a known one-tap overlap. Reverse drivers, close the hold window on one bit and omit one corner. | For declared DDR4 and DDR5 fixtures the tap set matches enumeration and margins agree with hand crossings within 1 ps. |
| 4 | Enumerate four sites with three choices each. Remove the cheapest part and inject an antiresonance between initial samples. | Match exhaustive minimum feasible cost on the small case. Report rejected peaks, margins and residual search bounds on larger cases. |
| 5 | Check a through line and a known delayed echo. Inject deterministic jitter and change the sampling phase by half a unit interval. | Eye height and width match an independent reference within 2% on open eyes. The closed case fails and finite sample bounds accompany zero errors. |
| 6 | Tighten one limit without changing copper. Split a requirement, remove an object and exclude a variant. | Every applicable revision has current evidence or an explicit unresolved reason. Only affected links expire. |
| 7 | Swap same-bank signals and round-trip the mapping. Reject a fixed clock, a split pair and incompatible standards on a shared bank. | The legal case reimports with identical logical connectivity. Every injected violation names its pin and bank. |
| 8 | Use two projects with an alternate, DNP and a package suffix. Replay a notice, then supersede it with a corrected affected range. | Exact affected sets match the fixture after each event. Duplicate imports create no duplicate tasks. |
| 9 | Stage a concurrent quantity change and a renamed line. Import a partial acknowledgement twice and then revoke approval. | Independent changes merge once, conflicting lines remain open and a clean round trip makes an empty delta. |
| 10 | Compare a linear divider surrogate with a known normal probability. Use perfectly tracking resistors and force one convergence failure. | A fixed sample ledger replays identically. Reference probability lies inside a predeclared 99% interval and failures remain visible in the denominator. |

Use only original fixtures and authorized exports, models and limits. Keep all proposed integrations local and opt-in. Preserve exact CPU verification, no new KiCad DRC violations and deterministic output for edits. A solver can return unknown. A separate verification run must reproduce any claimed improvement. A missing support file, a stopped worker or a failed run cannot count as a pass.

### Evidence limits and exclusions

- **Versions.** [KiCad 9](https://www.kicad.org/blog/2025/02/Version-9.0.0-Released) introduced the initial IPC workflow. The [10 manual](https://docs.kicad.org/10.0/en/introduction/introduction.html) documents variants. [11 RC1](https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available) is pre-release evidence. Treat broader schematic APIs and diff/merge from the [development documentation](https://dev-docs.kicad.org/en/apis-and-binding/ipc-api/) and Report 01 as prospective. Item 162 already owns migration.
- **Edition conflicts.** The [dedicated Standard export guide](https://docs.easyeda.com/cn/PCB/Export-3D-File) describes OBJ. The [Pro guide](https://prodocs.easyeda.com/cn/pcb/export-3d-file) describes conditional STEP. Report 04 flags a conflicting general comparison. The [Pro IPC-2581C page](https://prodocs.easyeda.com/cn/pcb/export-ipc2581c) limits that export to private deployments. LibrePCB explicitly lists X3 and D-356A in its output features. The empty manufacturing-guide link in Report 04 carries no weight here.
- **MCAD.** [CoDesigner](https://www.altium.com/documentation/altium-codesigner/installing-configuring?version=5.5) object and version support varies. The [harness workflow](https://www.altium.com/documentation/altium-codesigner/synchronizing-harness-design-project?version=8.1) identifies SOLIDWORKS and Creo. [Xpedition and NX](https://www.siemens.com/en-us/products/designcenter/cad-software/workflows/electronics-cad) exchange proposals. [FreeCAD StepUp](https://www.kicad.org/external-tools/stepup) is external. The [Cadence FAQ](https://resources.pcb.cadence.com/orcad-x-pcb-design-resources/design-in-harmony-seamless-ecad-and-mcad-collaboration-faq) distinguishes Fusion via IDF from IDX integrations. Rank 32 starts with a single adapter. It makes no five-host compatibility claim.
- **Electrical.** Report 03 reference 31 returned HTTP 404 during checking. I used the [DDR4 setup](https://resources.pcb.cadence.com/sigrity-si-pi-simulation-training/understanding-simulation-analysis-parameters-for-ddr4-bus-systems-in-systemsi), [DDR5 material](https://www5.cadence.com/sigrity_ddr_signal_integrity_ebook.html) and [SystemSI data sheet](https://www.cadence.com/en_US/home/resources/datasheets/sigrity-systemsi-signal-integrity-solutions-ds.html) instead. A training window is a proposed observable, not evidence of execution of controller firmware. Rank 21 relies on a [historical 16.6 feature](https://community.cadence.com/cadence_blogs_8/b/pcb/posts/what-39-s-good-about-allegro-pcb-editor-fiber-weave-effect-zig-zag-routing-new-capabilities-in-16-6-2015). Its current entitlement and actual reduction of weave skew are unverified.
- **External boundaries.** Hosted review is a genuine difference. Item 286 and decision constraints reserve local routing and plugin operation. Items 430–434 allow separate consent-based helpers. No cloud service, automatic ordering or unrestricted extension execution is proposed. An [external solder-fatigue workflow](https://ansyshelp.ansys.com/public/Views/Secured/corp/v261/en/sherlock_ug/sherlock_ug_sfa_importing_icepak_results.html) does not establish a repeatable editor-to-drop-test workflow. Ranks 23–25 cover bounded studies only. The cited warpage example concerns a [package](https://www.cadence.com/en_US/home/resources/white-papers/thermal-warpage-simulation-of-a-temperature-wp.html), so board calibration remains a prerequisite. Rank 40 explicitly needs a partner workflow.
- **Negative evidence.** No general conclusion follows from missing documentation of conflict-mineral custody, ERP serial effectivity, full cross-view propagation, arbitrary CTI obstacles, laser lamination recipes, firmware training, harness tester posts or complete line simulation. Do not turn those eight unknowns into backlog. Ranks 7 and 41 depend on user-supplied maps. They do not reopen the excluded device-data collection or substrate fabrication projects.

## Research record

All four independent tasks ran through Parallel CLI with `--processor ultra --text` from the archived files. The prompts asked for public product evidence only. I compared the results locally with the repository and checked selected public documents independently. The reports and their CLI metadata are preserved as returned with Windows line endings normalized to LF. The SHA-256 digests below cover those exact archived bytes, without an added final newline. Raw reports may contain inconsistent references or broader claims than this synthesis. The comparison establishes documented workflows. No proprietary application was installed or exercised.

| Study | Parallel run | Files |
|---|---|---|
| Capture, reuse, parts, governance and automation | [`trun_a9856c0370424028a6776707635724a1`](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028a6776707635724a1) | [Prompt](PROMPT-01.txt) · [Report](REPORT-01.md) · [Metadata](REPORT-01.json) |
| Rules, interactive layout, high-speed routing and flex | [`trun_a9856c0370424028af3bf1190d0bdcaa`](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028af3bf1190d0bdcaa) | [Prompt](PROMPT-02.txt) · [Report](REPORT-02.md) · [Metadata](REPORT-02.json) |
| Simulation, electrical validation and reliability | [`trun_a9856c037042402885f021c64bc70c8c`](https://platform.parallel.ai/play/deep-research/trun_a9856c037042402885f021c64bc70c8c) | [Prompt](PROMPT-03.txt) · [Report](REPORT-03.md) · [Metadata](REPORT-03.json) |
| Mechanical, harness and production workflows | [`trun_a9856c0370424028a57d93738df0908a`](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028a57d93738df0908a) | [Prompt](PROMPT-04.txt) · [Report](REPORT-04.md) · [Metadata](REPORT-04.json) |

| File | SHA-256 |
|---|---|
| `PROMPT-01.txt` | `887896dce485c77496d2b63703aa4804994f19f78de355ac65807072a030d1f1` |
| `PROMPT-02.txt` | `52066ab5e14469cb256fff9b527509904a6a7dbe478972274310c70c2c51e9ae` |
| `PROMPT-03.txt` | `85d632d360e13f9e3e5fb99eabd63b07458a874aeb06e8ea3044757c5624487d` |
| `PROMPT-04.txt` | `00c5e3a4367509bc82619488d12b1967ca2544512d8fa2eb733a91ce1dff4439` |
| `REPORT-01.json` | `2e5401df07a66e4d812fae5b3256a7b23abcb121e5a4c0d47beeffdd7307fcf1` |
| `REPORT-01.md` | `a806f8f24bccf894c6c9107fb679827f7641c4bdbe0f8809cca6a8e1a1e7c388` |
| `REPORT-02.json` | `79718c79f9b3a18af70c7efe16ecadcaaa07c996c9f9f3e07bafb617ee158ab0` |
| `REPORT-02.md` | `5cce3449fb3189699298695f654c28875f599d7434c34666be70706bb8a44c31` |
| `REPORT-03.json` | `86cc6530fe212f1183c6772d3dcf7bd04d7fd26fe4172f781ac8664e1b24d48d` |
| `REPORT-03.md` | `a2a9abd0e3905c282f74197e23f5e096142e3bfbff0e0b5a40bdf1ccb9868a7f` |
| `REPORT-04.json` | `e1b9fc96f91caa282e51eb4e9d52b84d3afd1414bdcf6e6f47de134236c1649d` |
| `REPORT-04.md` | `02caa50b7eef2d5e6fa55bf5bd657b422625bccf315cbd095856224f5487cb69` |
