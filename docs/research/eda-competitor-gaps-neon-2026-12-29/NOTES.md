# Independent Competitor Gap Analysis: Six Major EDA Suites (29 December 2026)

## 1. Scope and Baseline

- **HyperRoute baseline:** commit `72600993363e01877592ef65d08e041e4d0439c3` (Merge Train 25, 594 plan items: 512 done, 63 in progress, 18 open, 1 blocked).
- **Merge Train 26 read-only log check (`0f631677a..8997b0ba2`):** inspected commits for items 96, 123, 146, 206, 211, 230, 249, 290, 292, 295, 384, 490, 536, 541, 546, 547 and 587. None of these commits closes the 14 new Phase BV gaps below.
- **Parallel CLI deep research (`ultra` processor, 29 December 2026):**
  - Run 1 (commercial enterprise EDA: Altium Designer, Cadence OrCAD X / Allegro X, Siemens EDA Xpedition / PADS Professional): run ID `trun_a9856c0370424028b83c267f4e553365`. Exact prompt: [PROMPT-01.txt](PROMPT-01.txt). Verbatim report: [REPORT-01.md](REPORT-01.md).
  - Run 2 (open-source and accessible mainstream EDA: KiCad 10.0.9 and 10.99/v11, LibrePCB 1.x/2.x, EasyEDA Standard and Pro): run ID `trun_a9856c03704240288b011d72c76b381c`. Exact prompt: [PROMPT-02.txt](PROMPT-02.txt). Verbatim report: [REPORT-02.md](REPORT-02.md).
- **Clean-room boundary:** We read only public documentation, release announcements, public standards summaries and public repositories. We copied zero code, zero rule decks, zero libraries and zero board assets from any competitor. We executed no competitor binary and made no speed or quality claim from vendor marketing material. Every new item in Phase BV (items 595 to 608) is strictly deterministic, local-first, offline, zero-telemetry and free of unverified AI edits inside placement, routing, copper pour or DRC loops.

## 2. Independent Primary-Source Verification

Each major competitor claim from `REPORT-01.md` and `REPORT-02.md` was checked against public official sources on 29 December 2026. The table below classifies the evidence level of each claim.

| Competitor and topic | Claim checked | Evidence class | Primary-source verification note |
|---|---|---|---|
| **KiCad 10.0.9 and 11.0.0-rc1** | KiCad 10.0.9 is the current stable release (12 December 2026); KiCad 11.0.0-rc1 released 16 December 2026; SWIG `pcbnew` removal and headless IPC API expansion target v11. | **Verified primary-source fact** | Confirmed on `kicad.org/blog/2026/12/KiCad-10.0.9-Release`, `KiCad-Version-11.0.0-Release-Candidate-1-Available`, and `2026-End-of-Year-Fund-Drive`. Aligns with HyperRoute Decision 42 (stay on 10.0.9 until 11.0.0 releases). |
| **KiCad Jobsets, Design Blocks, Custom Rules and Padstacks** | `.kicad_jobset` runs multi-target outputs and checks via GUI or `kicad-cli`; KiCad 10 adds PCB Design Blocks; `.kicad_dru` uses S-expression rules in reverse file order; padstacks support Normal, Front/Inner/Back and Custom modes. | **Verified primary-source fact** | Confirmed in official `docs.kicad.org` 10.0 documentation for Jobsets, Design Blocks, Custom Rules and Padstacks. |
| **KiCad v11 stitching zones and microvia-stack checks** | Upstream v11 adds stitching/guard zones (Plain, Staggered, Poisson) and microvia-stack/aspect-ratio rules. | **Unverified or fast-moving prerelease detail** | Prerelease v11 behavior can change before stable release. HyperRoute tracks KiCad 11 migration separately in item 162. |
| **LibrePCB 2.x releases and five-layer library model** | LibrePCB 2.0.0 (28 January 2026), 2.1.0 (19 May 2026, Project Library Manager) and 2.1.1 (12 June 2026) are public releases. Library separates Symbol, Component, Package, Device and orderable Parts with UUID links, project-embedded library copies and Output Jobs. | **Verified primary-source fact** | Confirmed on `librepcb.org/blog/` release announcements and `librepcb.org` documentation for Library Concept and Output Jobs. |
| **LibrePCB gate/pin swap equivalence** | Current stable LibrePCB releases do not ship library-enforced gate/pin swap equivalence groups. | **Verified primary-source fact** | Confirmed by `REPORT-02.md` against `librepcb.discourse.group` discussion; no shipped spec found in LibrePCB 2.1 docs. |
| **EasyEDA Pro format generations** | EasyEDA Pro uses `.epro` V1/V2 ZIP archives (`SYMBOL`, `FOOTPRINT`, `INSTANCE`, `SHEET`, `PCB`, `POUR`) and transitioned to V3+ line-oriented incremental records (`.epro2`, `.eprj2`, `.eprj3`). | **Verified primary-source fact** | Confirmed on official GitHub repositories `easyeda/easyeda-file-format` and `easyeda/easyeda-file-format-v2` and `prodocs.easyeda.com`. |
| **EasyEDA Pro enhanced DFM (16 checks) and Advanced Panelize** | Pro documents 16 enhanced manufacturing checks and rotated/mirrored panelization, both restricted to private enterprise deployments; standard public panelization repeats one board. | **Vendor documentation claim** | Stated in `prodocs.easyeda.com` documentation. Offline behavior of private enterprise editions was not tested. |
| **JLCPCB/EasyEDA CPL zero-orientation mismatches** | Official assembly guidance notes that EDA zero orientations differ and parts can rotate 90 or 180 degrees relative to pick-and-place expectations. | **Vendor documentation claim** | Stated on `jlcpcb.com/help/article/how-to-check-and-confirm-parts-placement-before-assembly` and `pick-place-file-for-pcb-assembly`. |
| **Altium Designer Constraint Manager, Draftsman, OutJobs, Rooms, ActiveRoute, xSignals and Pin Package Delay** | Offline desktop Altium provides Constraint Manager matrices, Draftsman associative drawings (drill/stackup tables), OutJobs, Rooms channel copy, ActiveRoute (multi-layer without automatic via placement), via stitching/shielding unions, xSignals and user-entered Pin Package Delay. | **Vendor documentation claim** | Confirmed in `altium.com/documentation/altium-designer/` pages. File-based IDX is documented as IDX v2.0 only; IPC-2581 export is documented as Revision A/B (not C); CoDesigner requires a Workspace. |
| **Cadence OrCAD X / Allegro X Constraint Sets, Dynamic Shapes, Backdrill, NFP Suppression and DesignTrue DFM** | Constraint Manager separates ECSet, PCSet, SCSet and Region rules; Dynamic Shapes auto-void; Dynamic Unused Pad Suppression removes unconnected inner pads; Backdrill models entry side, must-not-cut layer and residual stub; DesignTrue DFM (SPB 25.1) covers mask slivers, paste-mask, acid traps, annular rings and package DFA. | **Vendor documentation claim / paywalled detail** | High-level workflows confirmed on `cadence.com` and `resources.pcb.cadence.com`. Exact per-tier license gating (OrCAD X vs Allegro X Venture/Enterprise) and full SKILL/DFM rule decks are paywalled. |
| **Siemens EDA Xpedition / PADS Pro CES, Sketch Router, HyperLynx DRC, Valor NPI and TestWay Express** | CES manages hierarchical constraint classes and Hazard Explorer; Sketch Router routes guided trace bundles; HyperLynx DRC screens reference splits, floating islands and decoupling; Valor NPI runs fabrication/assembly DFM (including Valor 2604 pad-perimeter copper balance); TestWay Express models ICT, flying probe and boundary scan. | **Vendor documentation claim / paywalled detail** | High-level features confirmed on `siemens.com` and `blogs.sw.siemens.com`. Valor NPI, HyperLynx DRC and TestWay Express are separate licensed products; PCBflow is a cloud service and does not establish offline rule availability. |
| **IPC-2581 Revision C and ProSTEP iViP IDX (EDMD)** | IPC-2581 Revision C (2020) is an open XML manufacturing standard adding bi-directional DFX/DFM exchange, rigid-flex and controlled-impedance intent. ProSTEP iViP IDX (v4.0/v4.5) defines incremental XML ECAD-MCAD propose/accept/reject exchange. | **Verified primary-source fact (full standard text paywalled for IPC)** | Confirmed via `ipc.org` / `ipc2581.com` and `ecad-mcad.org` (ProSTEP iViP). Full IPC-2581C and IPC-7525C texts require purchase; public XSD schemas and implementation guides define the interoperable structure. |
| **Third-party CAD comparisons and tutorials** | Community comparisons of multi-board workflows, Altium/Cadence/Siemens training summaries and forum threads. | **Third-party report** | Used only as background context. No HyperRoute requirement rests on a third-party claim alone. |

## 3. Competitor-by-Competitor Gap Matrix

Status key:
- **Implemented:** built and marked `done` in HyperRoute (`726009933`, items 1 to 594).
- **Planned:** tracked by an existing `open`, `in progress`, or `blocked` item in `docs/PLAN.md` (1 to 594).
- **New:** genuine gap added as a clean-room item in Phase BV (items 595 to 608).
- **Excluded:** outside HyperRoute's offline, deterministic, zero-telemetry clean-room scope.

### 3.1 Altium Designer

| Capability | Classification | HyperRoute status or Phase BV item |
|---|---|---|
| Named xSignals through series passives and differential pairs | **Implemented** | Items 141, 189, 408 (done). |
| Pin-package delay (`die_length`) and 3D Z-stack via delay in matching | **Implemented** | Items 69, 312, 408 (done). |
| Surface creepage and air clearance with isolation slots | **Implemented** | Items 246 to 253, 531 (done; item 249 in progress for router acceptance). |
| Guided bundle routing (ActiveRoute equivalent) | **Implemented** | Items 70, 278, 473, 511 (bus corridors, guide polylines, group route gesture, approved corridors). |
| Interactive trace drag, walkaround, bounded shove and topology lock | **Implemented** | Items 423, 436, 469, 500 (done). |
| Native `.PcbDoc` / `.PrjPcb` reader and copper write-back | **Implemented / Planned** | Item 165 (done); items 313, 536 (in progress). |
| Constraint Manager rule precedence trace and persistent change-sensitive waivers | **New — Item 595** | Items 67, 187, 374, 592 evaluate `.kicad_dru` rules but do not explain winning vs overridden candidates or track change-sensitive waivers. |
| Rooms and linked multi-channel layout/copper synchronization | **New — Item 597** | Item 195 handles placement arrays only; none synchronizes schematic, placement, copper, zones and teardrops across repeated channels with three-way conflict preview. |
| OutJob declarative multi-output release pipeline | **New — Item 598** | Items 270 and 488 build manifests for Gerber/BOM/CPL only; no unified DAG jobset runner. |
| IPC-2581 / ODB++ intelligent manufacturing output and verification | **New — Item 599** | Zero IPC-2581 or ODB++ support in items 1 to 594. |
| Draftsman associative fabrication and assembly drawings (drill/stackup/impedance tables, callouts) | **New — Item 600** | Item 450 checks text collisions only; no associative vector fabrication or assembly drawing generator. |
| Parametric via stitching grids and track-following RF via shielding fences | **New — Item 604** | Item 68 adds pour stitching only; no standalone parametric grid/fence union generator. |
| Incremental IDX mechanical exchange and 3D folded rigid-flex collision verification | **New — Item 605** | Item 443 checks static STEP; item 514 audits 2D rigid-flex zones only. |
| Direct board-to-board multi-board assemblies and mating connector propagation | **New — Item 606** | Items 457 and 458 check wired cables only; no direct mating connector geometry or 3D multi-board stack clearance. |
| Altium 365 cloud workspace, hosted CoDesigner server and online live part search | **Excluded** | Conflicts with item 286 (strictly offline, zero telemetry). |

### 3.2 KiCad (10.0.9 Stable and 10.99 / v11 Roadmap)

| Capability | Classification | HyperRoute status or Phase BV item |
|---|---|---|
| Native `.kicad_pcb`, `.kicad_sch`, `.kicad_pro`, `.kicad_dru` lossless I/O and routing without DSN | **Implemented** | Items 56, 65, 67, 370, 374, 400, 592 (done). |
| Differential pairs, concentric bends, total uncoupled length, strobe matching, teardrops | **Implemented** | Items 57, 58, 60, 71, 569, 570, 571, 582 (done). |
| IPC API plugin (`kicad-python`), live preview, undo and persistent engine session | **Planned** | Items 7, 92, 171, 295 (in progress; item 466 done). |
| Semantic board diff, 3-way merge and Git history trace | **Implemented / Planned** | Items 322, 413, 483, 557 (done); item 321 (in progress). |
| KiCad 11.0.0 release migration (SWIG removal, headless IPC API, v11 file format) | **Planned** | Item 162 (blocked until 11.0.0 stable release, Decision 42). |
| Rule precedence explanation and structured persistent waivers for `.kicad_dru` | **New — Item 595** | `.kicad_dru` reverse-order precedence and exclusions are not exposed as explainable traces or change-sensitive waivers. |
| Project-embedded library snapshot and validated logical-to-physical component model | **New — Item 596** | Item 449 detects broken links before save but does not embed self-contained library snapshots. |
| Linked schematic + PCB Design Blocks with three-way update preview | **New — Item 597** | No linked Design Block instance sync exists in items 1 to 594. |
| Declarative `.kicad_jobset`-class offline release DAG pipeline | **New — Item 598** | No declarative jobset DAG runner exists in items 1 to 594. |
| IPC-2581 and ODB++ export and round-trip verification | **New — Item 599** | Not present in items 1 to 594. |
| Drawing sheet / associative fabrication and assembly drawing output | **New — Item 600** | Not present in items 1 to 594. |
| Custom padstack unused inner-layer pad suppression (NFPs) | **New — Item 602** | Items 66, 340 and 574 verify spans and stubs but do not suppress non-functional inner pads. |
| Parametric via stitching grids (Plain/Staggered) and RF shielding fences | **New — Item 604** | Not present in items 1 to 594. |
| Shipping a forked KiCad binary (such as `Backplane_KiCad`) | **Excluded** | HyperRoute targets stock KiCad 10.0.9 as referee (Decision 42). |

### 3.3 EasyEDA (Standard and Pro)

| Capability | Classification | HyperRoute status or Phase BV item |
|---|---|---|
| Clean-room offline EasyEDA Standard JSON (`docType "3"`) reader | **Implemented** | Item 493 (done). |
| Parametric IPC-7351 footprints, teardrops and variant BOM/CPL checks | **Implemented** | Items 71, 199, 200, 401, 463, 488 (done). |
| Basic single-row panelization with tabs or score lines | **Implemented** | Item 487 (done). |
| Bulk CSV pin-table symbol/device validator and library workbench | **New — Item 596** | Items 400 and 443 lack bulk CSV pin-table import with signal-to-pad validation. |
| Linked Reuse Block synchronization with safe semantic ECO | **New — Item 597** | Item 422 syncs netlists; none synchronizes linked schematic+layout Reuse Blocks. |
| Solder-mask web/sliver, stencil aperture area ratio and passive thermal asymmetry DFM | **New — Item 601** | Item 446 compares apertures to pads only; no process-tolerance mask web or stencil release ratio check. |
| Suture/stitching via grid and track-following shielding fence generator | **New — Item 604** | Not present in items 1 to 594. |
| Offline EasyEDA Pro (`.epro`, `.epro2`, `.eprj2`, `.eprj3`) generation-aware reader | **New — Item 607** | Item 493 explicitly rejects EasyEDA Pro projects. |
| Heterogeneous/rotated 2D production panels, composite BOM/CPL, audited 90/180-degree CPL zero-orientation offsets and dated offline feeder/MOQ/attrition snapshots | **New — Item 608** | Item 487 supports single-row equal-height boards only; item 200 has no assembler orientation-offset transform database; item 463 lacks feeder/MOQ/attrition modeling. |
| Mandatory cloud storage, online LCSC/JLCPCB one-click ordering API and unverified live pricing | **Excluded** | Conflicts with item 286 (offline-first, zero telemetry, dated local snapshots only). |

### 3.4 LibrePCB (1.x and 2.x)

| Capability | Classification | HyperRoute status or Phase BV item |
|---|---|---|
| Deterministic S-expression preservation and canonical board facts | **Implemented** | Items 56, 109, 389, 400 (done). |
| Bidirectional cross-probing, themes and 3D shading | **Implemented** | Items 417, 421, 444, 517 (done). |
| IPC-D-356A, Gerber X2/X3, Excellon and STEP checks | **Implemented** | Items 107, 147, 167, 443, 506 (done). |
| Change-sensitive persistent ERC/DRC waivers keyed to object identity and rule revision | **New — Item 595** | No persistent structured waiver store exists in items 1 to 594. |
| Five-layer library identity model (`Symbol`, `Component`, `Package`, `Device`, `Part`), explicit signal-to-pad map, project-embedded library snapshots and semantic library update diffs | **New — Item 596** | HyperRoute uses KiCad loose string library links without embedded project snapshots or five-layer identity separation. |
| Declarative Output Jobs with dependency-ordered archives and variant binding | **New — Item 598** | No declarative output-job DAG exists in items 1 to 594. |
| PDF/SVG associative schematic and assembly drawing documentation jobs | **New — Item 600** | Not present in items 1 to 594. |

### 3.5 Cadence OrCAD X / Allegro X

| Capability | Classification | HyperRoute status or Phase BV item |
|---|---|---|
| Native Allegro `.brd` reader and copper write-back | **Implemented / Planned** | Item 166 (done); items 313, 536 (in progress). |
| xNets (`xSignals`), relative/strobe delay matching, pin-package delay and dynamic pair checks | **Implemented** | Items 58, 69, 141, 189, 408, 569, 571 (done). |
| Dynamic power planes, priority-nested zones, island bridging and return-via repair | **Implemented / Planned** | Items 68, 192, 237, 367, 425 (done); item 17 (in progress). |
| Reusable Constraint Sets (ECSet/PCSet/SCSet), inheritance trace and waivers | **New — Item 595** | No reusable constraint-set inheritance model or precedence trace exists in items 1 to 594. |
| Reuse modules (`.mdd`) with hierarchical channel replication and conflict preview | **New — Item 597** | Not present in items 1 to 594. |
| IPC-2581 Revision C and ODB++ export and round-trip verification | **New — Item 599** | Not present in items 1 to 594. |
| DesignTrue-class DFM/DFA (mask slivers/registration, stencil aperture ratios, passive thermal asymmetry, wave-solder shadows) | **New — Item 601** | Not present in items 1 to 594. |
| Dynamic Unused Pad Suppression (NFPs) and controlled-depth backdrill plan/NC output with worst-case depth-tolerance stub checks | **New — Item 602** | Items 66, 340 and 574 verify nominal spans/stubs only; no NFP suppression or backdrill drill-pair plan and NC output. |
| Testprep-class fixture access with probe grids, no-probe regions and approach cones | **New — Item 603** | Items 264 and 265 cover basic reach and insertion without probe-grid, approach-cone or boundary-scan coverage models. |
| Analog/RF planar primitives (tapers, mitered/curved bends, coupled lines, Wilkinson/branch-line couplers) and RF via fences | **New — Item 604** | Item 537 audits feeds only; no parametric planar RF copper generator with stackup-bound back-annotation. |
| ProSTEP iViP IDX (EDMD) incremental ECAD-MCAD change exchange | **New — Item 605** | Not present in items 1 to 594. |
| Direct board-to-board multi-board system assembly verification | **New — Item 606** | Not present in items 1 to 594. |
| Proprietary SKILL scripting engine and Cadence Cloud / license server | **Excluded** | Proprietary vendor runtime and cloud infrastructure. |

### 3.6 Siemens EDA (Xpedition / PADS Professional / HyperLynx / Valor NPI)

| Capability | Classification | HyperRoute status or Phase BV item |
|---|---|---|
| Guided bundle routing (Sketch Router equivalent) | **Implemented** | Items 70, 278, 473, 511 (bus corridors, guide polylines, group route gesture, approved corridors). |
| Reference-plane split, return-path, floating-metal, PDN decoupling, crosstalk and 3D EM escalation | **Implemented / Planned** | Items 140, 191, 308, 338, 341, 343, 367, 403, 406, 407, 476, 537 to 546, 558 to 568 (items 541, 546, 560, 561 in progress; all others done). |
| CES constraint classes, precedence explanation and persistent waivers | **New — Item 595** | Not present in items 1 to 594. |
| Managed blocks with three-way channel sync | **New — Item 597** | Not present in items 1 to 594. |
| IPC-2581 / ODB++ manufacturing package export and verification | **New — Item 599** | Not present in items 1 to 594. |
| Valor NPI-class DFM/DFA (mask web/registration, stencil area ratio, Valor 2604 pad-perimeter copper balance for tombstoning, wave shadowing) | **New — Item 601** | Not present in items 1 to 594. |
| TestWay Express-class combined IEEE 1149.1 BSDL boundary-scan, ICT and flying-probe coverage model | **New — Item 603** | Not present in items 1 to 594. |
| ProSTEP iViP IDX incremental ECAD-MCAD co-design | **New — Item 605** | Not present in items 1 to 594. |
| Direct board-to-board multi-board system verification | **New — Item 606** | Not present in items 1 to 594. |
| Uncalibrated automatic copper thieving and board-warp predictor | **Excluded** | Previously excluded in `docs/PLAN.md` section 1 ("Automatic copper thieving and a warp value. REPORT-05 found no calibrated public model."). Revisit only when a calibrated public model exists. |
| Cloud PCBflow, proprietary Valor Parts Library data and Capital enterprise server | **Excluded** | Conflicts with offline clean-room and zero-telemetry requirements (item 286). |

## 4. Workflow-by-Workflow Summary of New Phase BV Items (595 to 608)

| Workflow domain | New item | Title | Primary competitor sources |
|---|---|---|---|
| Rules and Verification | **595** | Explain effective constraint precedence and manage change-sensitive rule waivers | Altium CM, Cadence CM, Siemens CES, KiCad `.kicad_dru`, LibrePCB approvals |
| Library and Data Model | **596** | Separate logical component, physical package, device mapping and orderable part identities with project library snapshots | LibrePCB 2.1, Altium local libraries, EasyEDA Pro device/CSV pin tables |
| Hierarchical Reuse | **597** | Synchronize linked schematic and layout design blocks across repeated channels with three-way conflict preview | Altium Rooms, KiCad 10 Design Blocks, Cadence `.mdd`, Siemens Managed Blocks, EasyEDA Pro Reuse Blocks |
| Release Orchestration | **598** | Execute declarative offline release jobsets with dependency graphs and reproducibility manifests | KiCad `.kicad_jobset`, Altium OutJobs, LibrePCB Output Jobs |
| Intelligent CAM Interchange | **599** | Export and validate IPC-2581 Revision C and ODB++ intelligent manufacturing packages | Cadence Allegro/OrCAD, Siemens Xpedition/Valor, Altium, KiCad 10 |
| Manufacturing Documentation | **600** | Generate associative fabrication and assembly drawings with drill, stackup and impedance tables | Altium Draftsman, KiCad `.kicad_wks`, LibrePCB PDF jobs |
| Process DFM and DFA | **601** | Audit solder-mask registration, stencil aperture transfer ratios, passive thermal asymmetry and wave-solder shadows | Cadence DesignTrue DFM, Siemens Valor NPI 2604, EasyEDA Pro DFM |
| HDI Fabrication Intent | **602** | Suppress non-functional inner-layer pads and generate controlled-depth backdrill plans with worst-case stub verification | Cadence Allegro NFP & Backdrill, KiCad 10 padstacks, Altium/Siemens HDI |
| Design for Test (DFT) | **603** | Model combined boundary-scan, ICT and flying-probe test coverage with fixture approach cones | Siemens Valor TestWay Express, Cadence Testprep, Altium Testpoint rules |
| RF and EMI Copper Structures | **604** | Generate parametric via-stitching grids, track-following RF via fences and planar RF layout primitives | Altium Via Stitching/Shielding, Cadence Analog/RF Option, KiCad 11 stitching zones, EasyEDA Pro suture vias |
| ECAD-MCAD and 3D Rigid-Flex | **605** | Exchange incremental mechanical design proposals via ProSTEP iViP IDX (EDMD) and verify 3D folded rigid-flex clearances | Cadence IDX, Siemens IDX, Altium IDX & Rigid-Flex 3D fold |
| Multi-Board Systems | **606** | Verify board-to-board multi-board assemblies with mating connector propagation and 3D stack clearance | Altium Multi-Board `.PrjMbd`, Cadence Multi-Board, Siemens Xpedition Multi-Board |
| Cross-Format Import | **607** | Read EasyEDA Pro archives and incremental project records offline through the common input contract | EasyEDA Pro (`.epro`, `.epro2`, `.eprj2`, `.eprj3`) |
| Production Panels and SMT Assembly | **608** | Support heterogeneous rotated production panels and audited assembler CPL orientation transforms | EasyEDA Pro Advanced Panelize, JLCPCB/LCSC CPL rotation & feeder rules, Valor NPI panels |

## 5. What Was Not Checked

- We did not install, run, or benchmark Altium Designer, Cadence OrCAD X / Allegro X, Siemens EDA Xpedition / PADS Professional / Valor NPI / HyperLynx, LibrePCB, EasyEDA Pro, or KiCad 11.0.0-rc1.
- We did not purchase or inspect paywalled full texts of IPC-2581C, IPC-7525C, IPC-2226A, IEC 60664-1, IEC 61000-4-2, or IEEE 1149.1.
- We compiled no C++ code and routed or timed no board for this research update.
