# PCB design and production gaps

29 December 2026. This review adds [Phase BV](../../PLAN.md#4-the-items), items 595 to 614.
I recommend that the production review start with incomplete project files, obsolete job results and incorrect supplier data.
Each fault can reach a factory with a correct board netlist. The wave does not change the order of earlier work.

## Evidence and method

I read the repository brief, status, plan, user overview, architecture and research index at `72600993363e01877592ef65d08e041e4d0439c3`.
I checked all 594 item titles before the search. I then searched the full plan, source, tools and tests for each proposed operation.
I compared the inputs, the outputs and the failure cases. A shared product name or a similar menu command does not establish equivalence.

Parallel CLI ran the [request](PROMPT.txt) once with processor `ultra`.
Run [`trun_a9856c037042402892c8237006d43d23`](https://platform.parallel.ai/play/deep-research/trun_a9856c037042402892c8237006d43d23) produced the [report](REPORT.md) and [metadata](REPORT.json).
The archive uses LF line endings. The report text is unchanged. The service received a task description with a summary of prior work.

I checked the public sources separately. I did not run commercial tools or measure product performance.

The evidence codes apply to the external product. The status applies to HyperRoute. Rows without a code describe repository work only.

- **P** marks a verified primary source. A manual, specification or release notice describes the operation. This does not certify a binary.
- **V** marks a vendor claim from a product page, course, presentation or technical article. It does not establish license rights or accuracy.
- **T** marks a third-party report or a user account. The Parallel report also belongs here. It cannot establish a requirement alone.
- **U** marks information without public confirmation or with restricted access. No new item requires it.

**Implemented** means that the named operation exists at the base within the stated limits.
**Planned** includes open, blocked and incomplete work. Numbers refer to the [item table](../../PLAN.md#4-the-items).
**New** identifies a separate acceptance case in Wave 20. **Excluded** gives the reason to omit the rest.

The tests in the plan are proposals. This review makes no claim of product parity.

### Merge Train 26

I read `0f631677a..8997b0ba2d59cbd23b6d68ad3bfa20383103f59b` in the separate checkout.
These results do not change the base item states. The table records the observed work to prevent duplicate tasks.

| Work in the log | Status at the base | Evidence in the train |
|---|---|---|
| Work counts, estimates and rule costs | Planned 123, 206, 290, 292 | `ed56bf505`, `377523e9c`, `c64433c22`, `0167ea87c`, `7f468cb60` cover options, counts, memory and rule lookup. |
| Route explanations and array power | Planned 211, 230 | `9c210f4b6`, `5880920f2` and `8ef7adddb` cover repeatability and the retained-pour failures. |
| Native masks, insulation and board input | Planned 249, 384 | `916a19c1e`, `9edde0aac`, `7cccdeb5f` and `6b339534a` extend cases and checks. |
| Local workers, search and advice | Planned 295, 418, 587 | `9aa384265`, `981552da6`, `e11fe2305`, `26f839e36` and `3bacc458d` cover the worker, index and selection. |
| Native copper copies and Blender | Planned 490, 536 | `5c35ce2aa` and `ce2510a58` cover board output and scene import. Neither supplies mechanical change decisions. |
| Thermal, extraction and RF checks | Planned 96, 405, 541, 546 | `e2790687c`, `7fa35f3b8`, `b602b4d87` and `7ee91eeea` cover solvers and verification. |
| Mutation checks and router comparison | Planned 146, 547 | `16a785188` and `f40a82e34` cover these tasks. |
| Browser check | Implemented 535 | `8997b0ba2` adjusts the framebuffer for CI. |

## Altium Designer

| Operation and source | Status | HyperRoute boundary |
|---|---|---|
| P [Constraint Manager](https://www.altium.com/documentation/altium-designer/sch-pcb/constraint-manager) and [clearances](https://www.altium.com/documentation/altium-designer/pcb/design-rule-types/electrical) | Implemented 67, 374, 398, 426, 429, 499 | Class, area, minimum and nominal rules and revision comparisons. |
| P [ActiveRoute guides](https://www.altium.com/documentation/altium-designer/pcb/routing/activeroute) and [interactive routing](https://www.altium.com/documentation/altium-designer/pcb/routing) | Implemented 70, 275, 278, 423, 436, 469, 471, 473, 474 | Select nets, guide a group, move tracks, add vias and keep selected paths. |
| P [xSignals](https://www.altium.com/documentation/altium-designer/pcb/high-speed-design/xsignals) and [length adjustment](https://www.altium.com/documentation/altium-designer/pcb/high-speed-design/length-tuning) | Implemented 58, 60, 69, 141, 312, 366, 408, 569, 570, 571 | Signed local skew, delay, series paths, pair geometry and strobe offsets. |
| P [Via shields](https://www.altium.com/documentation/altium-designer/pcb/via-stitching-via-shielding) | New 597 | Two rows can follow a signal through a bend. A board edge fence has a different reference path. |
| P [Rooms](https://www.altium.com/documentation/altium-designer/pcb/rooms) and [local snippets](https://www.altium.com/documentation/altium-designer/schematic/design-reuse/snippets) | Implemented 101, 195, 348, 428, 586 | Group placement, reference poses and approved examples. |
| P [Reusable blocks](https://www.altium.com/documentation/altium-designer/schematic/design-reuse/reuse-blocks-snippets) | New 600 | Transfer local copper with the port map for each instance. |
| P [Variants](https://www.altium.com/documentation/altium-designer/variant-manager) and [component updates](https://www.altium.com/documentation/knowledge-base/altium-designer/update-variant-parts-from-library) | Implemented 165, 199, 433, 443, 485, 488 | Imported variants, part status, explicit edits and separate release packages. |
| P [Draftsman refresh](https://www.altium.com/documentation/altium-designer/draftsman/setting-up), [views](https://www.altium.com/documentation/altium-designer/draftsman/views) and [tables](https://www.altium.com/documentation/altium-designer/draftsman/tables) | New 604 | Refresh dependent dimensions and drill rows. Item 450 locates text collisions. |
| P [Rigid-flex regions](https://www.altium.com/documentation/altium-designer/pcb/rigid-flex-design) | Implemented 514 | Stack regions, coverlay, bend limits and stiffeners. |
| P [Fold order](https://www.altium.com/documentation/altium-designer/pcb/rigid-flex-design/advanced) and [assembly mates](https://www.altium.com/documentation/altium-designer/multi-board-design/physical-assembly/mates) | New 610, 611 | A swept volume and a constrained board pose need separate checks. |
| P [Harness documents](https://www.altium.com/documentation/altium-designer/harness-design) | Implemented 456, 457, 458 | Plug travel, bend radius, cable connectivity and assembly steps. |
| P [Wire totals](https://www.altium.com/documentation/altium-designer/harness-design) | New 613 | Use actual branch dimensions for wire cuts. |
| P [Signal analysis](https://www.altium.com/documentation/altium-designer/analyzing-pcb/si-analysis/si-analyzer-altium?version=24) and [power analysis](https://www.altium.com/documentation/altium-designer/analyzing-pcb/pi-analysis/power-analyzer-keysight) | Implemented 45, 188, 338, 343, 404, 407, 476, 477, 480 | Local analyses with explicit models. No equivalence to a named solver. |
| P [Mechanical exchange](https://www.altium.com/documentation/altium-designer/design-tools-interfacing/mechanical-data-import-export) | New 612 | Exchange individual decisions with a common base. |
| [Board input](../../ARCHITECTURE.md) | Implemented 165, 168 | Read supported board data and report limitations. |
| U Native editor acceptance | Planned 313, 536 | Copies in the train do not prove acceptance by each licensed editor. |
| U Workspace approvals and extension rights | Excluded | Hosted lifecycle, subscriptions and vendor databases need external services. |

## KiCad

The [10.0.9 notice](https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release/) gives 12 December 2026. The [11 RC1 notice](https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available/) gives 16 December.
The [development manual](https://docs.kicad.org/master/en/kicad/kicad.html) identifies 10.99 at revision `99698456`. The development URL can change.
The [IPC limits](https://dev-docs.kicad.org/en/apis-and-binding/ipc-api/for-addon-developers/) put headless operation, plots and additional editors in version 11.

The tool `tools/ipc_headless_check.py` starts a PCB editor with a virtual display. This still uses the GUI.

| Operation and source | Status | HyperRoute boundary |
|---|---|---|
| P [PCB routing modes](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.pdf) | Implemented 423, 436, 469, 473, 474, 500 | Checked track edits, obstacle avoidance, bounded interactive shove and protected topology. |
| Automatic recovery by the old shove experiment | Excluded | Items 129 and 233 removed the unsuccessful repair method. A completed experiment is not a shipped option. |
| P [Custom rules](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html), vias, zones and [teardrops](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html) | Implemented 65, 66, 67, 68, 71, 351, 365, 374, 424, 425, 448, 527, 582, 592 | Read, edit, refill and report unsupported cases. This is a subset of rule semantics. |
| Power pours and live zone changes | Planned 17, 92, 230 | Keep the integration and retained-pour problems with their present owners. |
| P [Editable patterns](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html) | New 596 | Keep member identity and edit parameters after a reload. |
| P [Jobsets](https://docs.kicad.org/10.0/en/kicad/kicad.html) | New 603 | Check required jobs and their evidence per destination. No general shell runner. |
| P [Embedded references](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html) | New 602 | A deleted resource can leave an invalid link. Verify each owner on a clean copy. |
| P [Project templates](https://docs.kicad.org/10.0/en/kicad/kicad.html) | Excluded | A general template gallery adds no distinct verification case. Item 602 checks required sheet files. |
| P [Design blocks](https://docs.kicad.org/10.0/en/eeschema/eeschema.html) | New 600 | Preserve the correspondence between a sheet instance and routed copper. |
| P [Schematic editor and models](https://docs.kicad.org/10.0/en/eeschema/eeschema.html) | Implemented 400, 404, 419, 420, 421, 422, 478, 479, 480, 484, 512, 513 | Edit, check, synchronize, simulate and inspect SPICE and IBIS data. |
| P [PCB editor](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html) | Implemented 415, 416, 427, 435, 452, 467, 468, 470 | Local history, layer controls, measurement, selection, placement and error locations. |
| Board search and editor sessions | Planned 7, 92, 418, 295 | The train adds indexed search and worker updates. |
| P [IPC checks](https://dev-docs.kicad.org/en/apis-and-binding/ipc-api/for-addon-developers/) and native route entry | Implemented 18, 63, 136, 311, 370, 466 | Check API calls and preview edits. Keep the 10.0.9 baseline. |
| Version transition | Planned 162 | Decision 42 and release checks control the change. |
| U Unreleased features as a stable interface | Excluded | A nightly manual and a candidate do not establish the next stable contract. |
| P [IPC-2581 export](https://docs.kicad.org/10.0/en/cli/cli.html) | New 605 | Check a supplied XML file against independent board and assembly facts. |
| P [ODB++ export](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html) | Excluded | Qualify one recipient format first. No additional recipient requirement justifies a second parser in this review. |

## EasyEDA Standard and Pro

| Operation and source | Status | HyperRoute boundary |
|---|---|---|
| P Standard [symbol wizard](https://docs.easyeda.com/en/SchematicLib/SchLib-Create/index.html), [footprint editor](https://docs.easyeda.com/en/PCBLib/PCBLib-Create/index.html) and [manager](https://docs.easyeda.com/en/Schematic/Footprint-Manager/index.html) | Implemented 400, 401, 443, 485 | Local creation, pin checks, footprint parameters and archive import. |
| P Standard [component updates](https://docs.easyeda.com/en/Schematic/Update-Components-from-Library/index.html) and Pro [device maps](https://prodocs.easyeda.com/en/schematic/tools-footprint-manager/) | New 601 | Check the complete update before a shared interface changes. |
| P Pro [board update](https://prodocs.easyeda.com/en/pcb/design-import-changes-from-schematic/index.html) and [reverse update](https://prodocs.easyeda.com/en/pcb/design-update-pcb-to-schematic/) | Implemented 198, 400, 422, 501 | Pro limits the reverse operation to attributes. HyperRoute checks parity and approved swaps in KiCad projects. |
| P Standard [parts list](https://docs.easyeda.com/en/Schematic/Export-BOM/index.html) and [position data](https://docs.easyeda.com/en/PCB/Export-Coordinate/index.html) | Implemented 199, 200, 488 | Separate parts lists and coordinates. Preserve the difference between anchor, centroid and first pad. |
| P Standard [panels](https://docs.easyeda.com/en/PCB/Panelize/index.html) and Pro [panels](https://prodocs.easyeda.com/en/pcb/tools-panelize/index.html) | Implemented 268, 487 | Panel edges, marks, tabs and score lines. No claim for unrestricted mixed panels. |
| P Standard [SMT order](https://docs.easyeda.com/en/PCB/Order-PCB/) and Pro [price and stock](https://prodocs.easyeda.com/en/schematic/bom-preview-and-price/) | Implemented 431, 432, 433, 463 | Exact parts and dated quantity prices. Use local snapshots for repeatable work. |
| P Pro [batch selection](https://prodocs.easyeda.com/en/schematic/side-panel-left-device-standardization/) and [JLCPCB tool](https://prodocs.easyeda.com/en/pcb/tools-jlcpcb-smt-part-selection-tool/) | New 606 | The tool documents a selection for BOM export. The proposed allocation must also prevent reuse of one stock quantity. |
| P Pro [placement import](https://prodocs.easyeda.com/en/pcb/file-import-pick-and-place-file/) and [JLCPCB review](https://jlcpcb.com/help/article/how-to-check-and-confirm-parts-placement-before-assembly) | New 607 | Require a returned production file or an explicit local transcription with provenance. The preview alone cannot settle orientation. |
| P [Part and board checks](https://prodocs.easyeda.com/en/schematic/tools-footprint-manager/) | Implemented 173, 201, 266, 329, 373, 414, 446 | Local process checks, tool access, pad balance and artwork checks. |
| P [DFM API limits](https://prodocs.lceda.cn/en/api/reference/pro-api.pcb_dfm.checkdfm.html) | Excluded | The beta method requires a private build. Its remarks allow incomplete results. Do not rely on it for a pass. |
| P [Standard local projects](https://docs.easyeda.com/en/FAQ/Client/index.html) and [Pro client modes](https://prodocs.easyeda.com/en/faq/client) | Implemented 286, 493 | Offline operation and local Standard input only. |
| U Native Pro database parity | Excluded | The Standard FAQ places the library in the cloud. I found no verified contract for the Pro database. |
| U Live stock, automatic purchase and factory approval | Excluded | External state and commercial decisions cannot form a deterministic local check. |

## LibrePCB

| Operation and source | Status | HyperRoute boundary |
|---|---|---|
| P [Library model](https://librepcb.org/docs/quickstart/create-library-elements/) and [device pinout](https://librepcb.org/docs/quickstart/create-library-elements/device/) | Implemented 400, 401, 443, 485 | HyperRoute has symbols, footprints and explicit pad maps. This covers one part at a time. |
| P [UUID contracts](https://developers.librepcb.org/df/d4f/doc_library.html) and [project library update](https://librepcb.org/blog/2026-05-19_release_2.1.0/) | New 601 | Separate the graphical symbol and logical component from the package and device map. Verify the whole dependency set. |
| P [Self-contained project](https://librepcb.org/features/file-format/) | New 602 | Include required files beyond local libraries. Check the copy without workstation defaults. |
| P [S-expressions](https://librepcb.org/blog/2017-10-30_librepcb_has_switched_to_s_expressions/) and [format versions](https://librepcb.org/features/file-format/) | Implemented 65, 109, 309, 389, 449 | Native facts, order checks and format checks. HyperRoute need not rewrite an entire KiCad file in canonical order. |
| P [ERC and DRC jobs](https://librepcb.org/docs/cli/open-project/) | Implemented 186, 198, 310, 420, 470, 512 | Electrical checks, geometry checks, sync and independent net comparisons. |
| P [Production files and ZIP output](https://librepcb.org/features/output-jobs/) | Implemented 270, 488, 508 | Per-variant files, manifests and freshness checks. |
| P [Output jobs](https://librepcb.org/docs/user-manual/project-editor/output-jobs) | New 603 | Require a current result from each required job. Keep obsolete files out of the approved set. |
| P [Local libraries](https://librepcb.org/docs/quickstart/create-local-library/) | Implemented 438, 449, 485 | Local revision restore, library link checks and explicit imports. |
| U Automatic compatibility of newer library elements | Excluded | A higher version alone cannot prove a stable electrical interface. No alternate project format is necessary. |

## Cadence OrCAD X and Allegro X

| Operation and source | Status | HyperRoute boundary |
|---|---|---|
| P [Constraint Manager](https://resources.pcb.cadence.com/constraint-manager-with-orcad-x-capture/05-working-with-constraint-objects), V [physical and same-net gaps](https://community.cadence.com/cadence_blogs_8/b/pcb/posts/using-constraint-sets-to-manage-design-constraints) | Implemented 67, 141, 358, 374, 391, 398, 426, 499 | Physical, electrical, class, area and hole rules for supported objects. Report unknown scope. |
| P [Derived limits](https://support1.cadence.com/public/docs/content/20418960.html) | New 595 | Calculate and explain dependent values. Do not execute SKILL or infer absent rules from board geometry. |
| V [Package and via delay](https://resources.pcb.cadence.com/high-speed-design/z-axis-and-package-pin-delay-4) and [OrCAD X pin delay](https://resources.pcb.cadence.com/video/how-to-use-the-new-pin-delay-feature-in-orcad-x-25-1) | Implemented 56, 58, 69, 141, 312, 366, 408, 571 | Pad-to-die length, actual barrel span, topology and delay targets where input data exists. |
| P [Topology guide](https://resources.pcb.cadence.com/constraint-manager-user-guide/04-phases-in-the-design-flow), V [Sigrity crosstalk](https://community.cadence.com/cadence_blogs_8/b/pcb/posts/coupling-analysis-crosstalk-mitigation), [return path](https://community.cadence.com/cadence_blogs_8/b/pcb/posts/return-path-analysis) and [PI](https://resources.pcb.cadence.com/blog/km-pre-tapeout-confidence-in-design-checks-for-power-integrity-in-allegro-x) | Implemented 140, 141, 188, 338, 341, 367, 403, 407, 476, 542 | Compare explicit topology and local SI and PI evidence. Do not claim SigXplorer or Sigrity interchange. |
| V [Dynamic shapes](https://community.cadence.com/cadence_blogs_8/b/pcb/posts/dynamic-shape-voiding) | Implemented 68, 191, 192, 198, 325, 424, 425, 448, 567 | Shape edits, fill checks, merged slots, pad contact and cutouts under pads. |
| V [Clearance](https://community.cadence.com/cadence_blogs_8/b/pcb/posts/creating-managing-copper-shapes) and [void expansion](https://community.cadence.com/cadence_blogs_8/b/pcb/posts/controlling-voids-around-critical-signals) | New 599 | Measure actual voids for a user rule by object and layer. No dependency on private shape settings. |
| T [Discussion of layer parameters](https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-pcb-editor/57099/how-do-you-manage-shapes-and-their-parameters-for-your-pcbs) | Excluded | A forum account cannot establish exact precedence across releases. |
| V [HDI rules](https://www.cadence.com/en_US/home/tools/pcb-design-and-analysis/allegro-x-design-platform.html) and V [backdrill practice](https://www.cadence.com/content/dam/cadence-www/global/en_US/documents/tools/pcb-design-analysis/pcb-west-2016-40-managing-backdrill-cp.pdf) | Implemented 66, 267, 340, 445, 574 | Via spans, via in pad, rings, protection and residual stubs. The [RF data sheet URL](https://www.cadence.com/en_US/home/resources/datasheets/allegro-pcb-designer-analog-rf-option-ds.html) led to the platform page during this review. |
| V [Backdrill handoff](https://www.cadence.com/content/dam/cadence-www/global/en_US/documents/tools/pcb-design-analysis/pcb-west-2016-40-managing-backdrill-cp.pdf) | New 614 | Derive the safe operation interval and check the returned data by face and depth. |
| V [DFx and test points](https://www.cadence.com/en_US/home/resources/datasheets/allegro-x-design-platform-ds.html) | Implemented 158, 190, 201, 265, 266, 329, 334, 397 | Fabrication, assembly tool access, pad balance, target addition and recovery access. |
| Test access and assembly limits | Planned 263, 264, 331, 333 | Process sources, probe coverage and assembler gaps need their original checks. |
| V [Circuit replication](https://www.cadence.com/en_US/home/resources/videos/tools/pcb-design-analysis/orcad/orcad-x-feature---circuit-replicate.html) and [hierarchy](https://resources.pcb.cadence.com/design-reuse-productivity/hierarchical-design-2) | New 600 | Transfer routed modules with a checked terminal map. |
| V [RF course](https://community.cadence.com/cadence_blogs_8/b/pcb/posts/mastering-rf_2d00_pcb-design-with-the-allegro-x-rf-pcb-course) and [shields](https://community.cadence.com/cadence_blogs_8/b/pcb/posts/optimizing-rf-routing-and-impedance-using-allegro-x-pcb-editor) | New 597, 598 | Generate a local structure and a path shield separately. No dependence on an optional RF library. |
| V [System capture](https://www.cadence.com/en_US/home/resources/datasheets/allegro-x-design-platform-ds.html) | Implemented 410, 457, 458 | Check interfaces and wires across board instances. System Capture describes top-level circuits and variants. This comparison covers interface checks only. |
| U Exact RF cell equations, SigXplorer files and multi-board license terms | Excluded | Public material does not establish a portable contract for vendor-specific exchange. |
| [Native import](../../ARCHITECTURE.md) | Implemented 166, 168 | Read supported board objects. No formula interpreter follows from a board reader. |
| U Native editor acceptance | Planned 313, 536 | Keep the external confirmation requirement for each format. |

## Siemens Xpedition and PADS Professional

| Operation and source | Status | HyperRoute boundary |
|---|---|---|
| V [Sketch Router](https://resources.sw.siemens.com/en-US/white-paper-a-stroke-of-genius-saving-time-and-effort-with-sketch-routing/) and [PADS Professional Premium](https://blogs.sw.siemens.com/electronic-systems-design/2022/12/09/routing-automation) | Implemented 70, 275, 278, 436, 473, 474 | Guides, selected groups, obstacle avoidance and connected moves. The Premium claim does not apply to all tiers. |
| V [Xpedition constraints](https://www.siemens.com/en-us/products/pcb/engineering-productivity-and-efficiency/constraint-driven-design/) and [PADS CES](https://blogs.sw.siemens.com/electronic-systems-design/2019/07/23/layout-automation-using-advanced-pcb-design-techniques-part-2) | Implemented 67, 69, 141, 368, 398, 429 | Physical and electrical classes, area rules, length, topology and leg limits. |
| V [Class formulas](https://blogs.sw.siemens.com/electronic-systems-design/2019/07/23/layout-automation-using-advanced-pcb-design-techniques-part-2) | New 595 | Track value dependencies and explain each effective limit. |
| V [HyperLynx DRC](https://www.siemens.com/en-us/products/pcb/hyperlynx/electrical-design-rule-check/), [return path](https://blogs.sw.siemens.com/electronic-systems-design/2019/04/18/automated-electrical-design-rule-checking-for-faster-time-to-market-part-2/) and [PI and thermal](https://training.plm.automation.siemens.com/mytraining/viewlibrary.cfm?memID=284074&memTypeID=284074&title=HyperLynx%20Power%20Integrity%20and%20Thermal%20Analysis&listFee=700.00&membershipType=odt) | Implemented 45, 140, 150, 188, 191, 247, 338, 341, 343, 406, 407, 476, 533 | SI, PI, thermal, insulation and EMI checks with declared assumptions. No compliance certificate. |
| V [Valor NPI](https://www.siemens.com/en-us/products/pcb/valor/valor-npi/) and [terminal contact](https://resources.sw.siemens.com/en-US/video-solder-validation/) | Implemented 173, 201, 266, 329, 373, 414, 446, 455 | Shop limits, pad checks and terminal geometry. Item 517 gives an illustrative solder image only. |
| V [Valor NPI 2510](https://blogs.sw.siemens.com/electronic-systems-design/2025/10/27/valor-npi-2510/) | New 608 | Measure paste release ratios with local stencil thickness. The vendor values do not set project limits. |
| V [TestWay Express](https://www.siemens.com/en-us/products/pcb/valor/testway/) | Planned 264 | Keep physical access distinct from inspection and production tests. |
| V [Test and inspection coverage](https://www.siemens.com/en-us/products/pcb/valor/testway/) | New 609 | Require a detection method and evidence for each fault. Do not attribute all TestWay functions to Valor NPI. |
| U Proprietary fault simulation and tester control | Excluded | No licensed models or validated test equipment are part of this review. |
| V [Block reuse](https://www.siemens.com/en-us/products/pcb/engineering-productivity-and-efficiency/design-reuse/) and [library controls](https://resources.sw.siemens.com/en-US/fact-sheet-library-data-management/) | New 600, 601 | Verify local hierarchical replicas and complete sets of library interfaces. |
| V [System definition](https://www.siemens.com/en-us/products/pcb/model-based-systems-engineering/multiboard-design/) | Implemented 199, 410, 457, 458, 482, 488 | Variant identity, board choices, cable connections and assembly documentation. |
| V [HDI](https://www.siemens.com/en-us/products/pcb/engineering-productivity-and-efficiency/advanced-design/high-density-interconnect/) and [flex zones](https://blogs.sw.siemens.com/electronic-systems-design/2022/09/15/meeting-rigid-flex-design-challenges-with-xpedition/) | Implemented 66, 70, 267, 514, 574 | Spans, escapes, protection and bend limits. No general substrate sign-off. |
| V [Substrate integration](https://resources.sw.siemens.com/en-US/fact-sheet-xpedition-substrate-integrator/) and die layout | Excluded | A PCB layer model does not establish package fabrication rules or a validation corpus. |
| V [Rigid-flex motion](https://blogs.sw.siemens.com/electronic-systems-design/2022/09/15/meeting-rigid-flex-design-challenges-with-xpedition/), [multi-board design](https://www.siemens.com/en-us/products/pcb/model-based-systems-engineering/multiboard-design/) and [IDX proposals](https://blogs.sw.siemens.com/electronic-systems-design/2024/10/08/development-of-the-ecad-mcad-collaboration-idx-standard/) | New 610, 611, 612 | Check fold order, mate constraints and individual decisions. Static enclosure fit remains in 443. |
| V [RF structures](https://blogs.sw.siemens.com/electronic-systems-design/2024/05/14/accelerating-rf-pcb-design-in-a-5g-world/) | New 598 | Generate port geometry independently of field analysis. |
| V [Managed reuse](https://www.siemens.com/en-us/products/pcb/engineering-productivity-and-efficiency/design-reuse/) and [ECAD and MCAD collaboration](https://www.siemens.com/en-us/products/pcb/digitally-integrated-and-optimized/ecad-mcad-codesign/) | Excluded | Exclude enterprise servers, hosted revision control and live synchronization. Keep local proposals only. |

## Duplicate checks by operation

I searched the original plan at `726009933` before each addition. The search included the item sections and the list of rejected work.
I checked the adjacent interfaces below against the same operations. Each row gives a way to distinguish the proposed test from its nearest prior test.

| New item | Search terms and nearest work | Source at the base | Distinct failure |
|---|---|---|---|
| 595 | formula, dependencies, precedence. 374, 398 | `src/dru_rules.cpp`, `tools/review_record.py` | A reference changes without an edit to the dependent rule text. |
| 596 | generator, pattern, profile. 60, 69, 497, 575 | `include/kr/length_match.hpp`, `src/length_match.cpp` | A stale member ID overwrites a manual edit after reload. |
| 597 | shield, via fence, arrays. 68, 140, 406 | `src/power_planes.cpp`, `src/emc_audit.cpp` | An internal signal bend lacks its adjacent row despite a correct perimeter. |
| 598 | RF cell, junction, stub, taper. 68, 475, 537, 558 | `src/layer_impedance_preview.cpp`, `src/em3d_contract.cpp` | A branch port moves when its width changes. |
| 599 | void, antipad, override. 191, 198, 567 | `include/kr/zone_signature.hpp` | Two exchanged voids preserve area and pad contacts. |
| 600 | replica, channel, port map. 101, 195, 512, 586 | `include/kr/placement_reuse.hpp` | An instance acquires the source channel net even with correct poses. |
| 601 | device, update, pin map. 443, 449, 485 | `include/kr/library_mech_audit.hpp`, `tools/part_archive_import.py` | A valid single edit breaks a second dependent device. |
| 602 | embedded, resource, file owner. 449, 453 | `src/scene_export.cpp`, `tools/project_save_check.py` | A valid URI in a model field has no payload in the owner. |
| 603 | jobset, destination, archive. 72, 270, 488, 508 | `tools/release_manifest.py`, `tools/gerber_freshness.py` | A required check never ran. The old plots still agree. |
| 604 | dimension, drill table, annotation. 450, 488, 508 | `tools/variant_fab_export.py` | New artwork accompanies an obsolete hole dimension. |
| 605 | IPC-2581, neutral exchange. 147, 270, 506 | `tools/fab_output_check.py` | A valid XML document refers to the wrong board side. |
| 606 | stock, batch, allocation. 433, 463 | `include/kr/variant_cost.hpp` | Two variant requests consume the same offer twice. |
| 607 | rotation, pickup, polarity. 197, 200, 201 | `src/pick_and_place_audit.cpp` | A correct KiCad anchor precedes a reversed factory orientation. |
| 608 | stencil, aperture ratio. 401, 446, 517 | `src/aperture_check.cpp` | A thicker foil changes a ratio without a change to the plot. |
| 609 | fault coverage, observation, probe. 264, 265, 397, 566 | `src/test_access_audit.cpp`, `tools/physics_verify_matrix.py` | No production step detects the declared fault on an accessible net. |
| 610 | fold order, bend, collision. 443, 456, 514 | `src/rigid_flex_audit.cpp` | The board hits an obstacle only between two valid poses. |
| 611 | mate, frame, insertion. 443, 456, 457 | `src/plug_cable_transit.cpp`, `tools/cable_check.py` | Two legal electrical connections require incompatible rigid poses. |
| 612 | IDX, mechanical proposal, response. 321, 412, 483 | `tools/review_anchors.py` | A response refers to the old position of a hole. |
| 613 | cut list, wire stock, allowance. 456, 457, 458 | `tools/cable_assembly.py` | The parts list counts a shared path once for two conductors. |
| 614 | depth interval, drill file, backdrill. 270, 340, 574 | `src/via_stubs.cpp`, `tools/release_manifest.py` | The diameter and layer pair agree but no safe depth interval exists. |

## Limits of the report

The report treats some competitor functions as reasons to reject work. HyperRoute is the reference for duplication.
For example, the base has no fold sequence check in item 514. A plug test on a fixed board cannot establish that clearance.

Item 603 checks evidence from jobs. It does not introduce a command interpreter.
Item 605 checks a documented subset. The [public contents](https://www.electronics.org/TOC/IPC-2581C-toc.pdf) do not supply a full schema.

Some Cadence links returned a script page or a redirect. For those pages I used public excerpts only.
The [formula description](https://support1.cadence.com/public/docs/content/20418960.html) establishes derived values. I did not verify a complete export grammar or a license matrix.
The exact defaults in third-party discussions, private device catalogs and release dates for future features remain unverified.
No proposal assumes access to a restricted manual, database or implementation.

Use local projects, authorized inputs and original fixtures. Exclude hosted services, license servers, telemetry and automatic AI edits.
Keep the exact CPU verdict for placement, routing, pours and design rules. Require explicit approval before an edit.
A missing model, incomplete job or unsupported rule cannot give a pass.
