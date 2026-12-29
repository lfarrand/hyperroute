# Offline PCB Authoring: Cross-Platform Gap Assessment

## Executive Summary

- **Prioritize editing transactions, not another router**: KiCad’s interactive router distinguishes shove, walkaround and collision-highlight modes; Altium additionally documents selected-route gloss and retrace. The opportunity beyond the stated baseline is predictable, reversible editing of *existing* copper with immediate explanations—not generic routing, pair routing or tuning. [1] [3]
- **Make schematic changes identity-safe**: Geographic reannotation, gate swaps, hierarchical interfaces and variants require stable component and sheet-instance identities. KiCad documents both geographic annotation and a gate-swap limitation; neither operation should be reduced to renaming text. [1] [1] [9]
- **Treat bundles as typed connectivity, not decoration**: Altium signal harnesses and Cadence System Capture interface ports illustrate reusable multi-signal interfaces. A deterministic implementation should validate member names, directions and instance bindings before expanding them into nets. [7] [37]
- **Separate stackup data from an impedance solver**: Altium documents integrated impedance profiles and material models; Siemens separately offers Z-planner and its solver. EasyEDA Pro documents physical stack information but says its displayed physical stack does not itself drive impedance calculation. [12] [14] [16]
- **Model fabrication operations explicitly**: Per-layer copper shapes are only part of a padstack. Cadence documents secondary drilling, including countersink and counterbore; the proposed local model must distinguish finished holes, drill operations, plating and output limitations. [46] [20]
- **Do not overstate import novelty**: KiCad already documents Altium schematic and library imports and EAGLE schematic import; Altium documents OrCAD import. These remain gaps in the *specified baseline*, not gaps across the industry. [25] [1] [24] [26]
- **Use the correct release boundary**: KiCad **10.0.9 is stable**; KiCad **11 RC1 and development-branch features are not a released 11.0 stable product**. The project describes frequency-dependent stackup models and OrCAD Capture import, including `.olb`, in its KiCad 11 development summary. [33] [34] [2] [2]
- **Build offline workflows around snapshots and explicit loss reports**: EasyEDA Pro offers an offline desktop mode with local projects and libraries, while online library access is a separate capability. A local implementation should preserve provenance and flag unavailable or untranslatable source objects rather than silently substituting them. [31] [30]

**Scope and confidence.** This assessment is as of **29 December 2026**. “Gap” means a capability not established by the supplied baseline, not proof that the baseline lacks every detail of the proposed implementation. Product features can depend on edition, license, version, installed extensions and services. Where the available documentation does not establish a particular workflow, the tables say so rather than treating silence as proof of absence. The implementation proposals are engineering recommendations, not claims about the internal algorithms of commercial tools.

## Interactive Routing and Post-Route Editing

**Takeaway:** The highest-value incremental capability is a stateful, explainable editing gesture over existing topology. The baseline already has routing, a group gesture, constrained drag, tuning and overlays; do not count those again as new features.

| Platform | Documented behavior relevant to daily work | Boundary or qualification |
|---|---|---|
| **KiCad 9 / 10** | Interactive shove, walkaround and collision-highlight modes; shove moves eligible tracks and vias while avoiding immovable obstacles. Posture can be switched during routing; pair routing and interactive tuning are available. [1] [1] [1] | The cited manual describes single tracks and differential pairs; do not infer a general arbitrary-width multi-trace router from pair support. Collision-highlight mode can allow violations when explicitly configured. [1] [1] |
| **Altium Designer** | Interactive conflict-resolution modes, Follow-Me, multi-routing and selected-route Gloss/Retrace provide different ways to place or refine copper. [3] | ActiveRoute is a guided, rule-driven automation workflow, not simply an ordinary mouse-following shove gesture. Gloss and retrace have documented geometry limitations; they are not a promise to refit every arc or via. [47] [48] |
| **Cadence OrCAD X / Allegro X** | Vendor material describes interactive group routing, high-speed visual feedback, and auto-interactive delay and phase tuning. [4] [49] | Confirm Slide, Dynamic Gloss and contour/bus options against the particular Allegro or OrCAD license; a platform datasheet does not establish availability in every edition. |
| **Siemens Xpedition / PADS Professional** | Siemens describes Real Trace routing with dynamic shove and automatic finishing, as well as sketch/hug-style routing and gloss-related editing. [5] [50] [51] | Confirm exact features by product and license. A Siemens demonstration distinguishes interactive any-angle plowing from its autorouter’s capabilities. [52] |
| **EasyEDA Standard / Pro** | Pro documents push, block, surround and ignore modes; its product comparison distinguishes Pro’s more capable multi-route workflows. [53] [54] | An EasyEDA Standard manual page explicitly labels its push mode as not yet developed; do not assume Standard has Pro’s router. [6] |
| **LibrePCB 1.x / 2.x** | Public documentation describes interactive trace drawing and routing-mode interaction. [55] | The evidence reviewed does not establish parity with the commercial shove, gloss or multi-route flows. LibrePCB **2.1.1** is the latest stable version identified here; do not infer 1.x behavior from 2.x. [36] |

**Proposed incremental implementation.** Represent each editing session as a transaction over stable track, via, junction and net IDs. Keep a fixed anchor set, selected segments, permitted movable neighbors, locked objects, applicable rules and a deterministic ordering of candidate moves. For each pointer update, generate a local preview: attempt the requested posture; walk around fixed obstacles; propagate shove through the ordered collision graph; and reject or stop at the first unsatisfied constraint. Keep the original board untouched until commit. Show the affected objects, proposed via moves, clearance margin, first blocking object and whether a pair remains coupled. An explicit posture flip must not unexpectedly change fixed anchors.

Add **selection-scoped gloss** as a separate transaction: remove redundant bends, center within available clearance and reduce unnecessary detours while preserving net connectivity, locked objects and protected tuning regions. **Retrace** should explicitly choose whether to apply current widths, gaps and via rules; preview old versus new geometry and report unsupported shapes instead of silently modifying them. For a group gesture, persist lane order and spacing, and report fanout or endpoint-order conflicts rather than silently crossing members.

**Failure modes and acceptance tests.** A shove chain can oscillate, move a locked via, break a tuning pattern or produce a different result after reload. Require deterministic tie-breaking, bounded propagation and atomic rollback; replay the same recorded pointer events against the same snapshot and compare resulting geometry. Test narrow corridors, pair-to-via transitions, immovable obstacles, arcs and tuned sections. These are additions to the stated baseline only if its existing drag and group gestures do not already provide them.

Public references: KiCad 10 PCB Editor manual, “Routing tracks”; Altium Designer, “Interactive Routing”.

## Schematic Structure and Change Control

**Takeaway:** The hard problem is preserving electrical identity through reuse and change. A schematic viewer/editor and bidirectional KiCad synchronization do not, by themselves, establish safe multi-unit packaging, typed interfaces, variants or transactional reannotation.

| Platform | Relevant documented workflow | Decision-useful distinction |
|---|---|---|
| **Altium** | Signal harness connectors group multiple entries; variants have compiled and schematic-facing representations; parameter-set directives can attach information to nets. [7] [56] [44] | Keep a harness’s electrical membership distinct from its drawn bus-like representation. Project, document and component parameter precedence must be resolved explicitly. [57] |
| **KiCad 9 / 10 / 11 development** | Bus definitions, multi-unit symbols, board-to-schematic annotation and gate-swap workflows are documented. KiCad 9 supports review of backannotation; KiCad 10 documents a gate-swap constraint limitation. [8] [58] [9] | KiCad 10 introduced design variants. The development summary describes independent symbol-pin to footprint-pad mapping for KiCad 11; do not present that as a KiCad 9 or 10 stable guarantee. [2] [2] |
| **Cadence** | System Capture supports hierarchical blocks and interface ports, with checks for interface and wiring inconsistencies; OrCAD also documents reusable hierarchy and annotation workflows. [37] [38] [59] | System Capture and OrCAD Capture are related but distinct products. In a documented sheet-import workflow, some constraints and variants are not imported with the sheets. [60] |
| **Siemens** | Enterprise capture and library workflows support reusable design and component data. [29] | Exact Bus/Composite Net typing, gate-swap and variant-rendering behavior should be verified in the licensed Xpedition or PADS edition before committing to feature parity. |
| **EasyEDA** | Standard supports multiple sheets and global nets but its documentation distinguishes this from true hierarchical design; Pro documents buses and reusable hierarchical blocks. [11] [61] [62] | Do not treat the Standard and Pro schematic models or their conversions as interchangeable without a loss report. [32] |
| **LibrePCB** | The feature documentation describes flat schematic organization, assembly variants and automatically updated ERC. [10] [63] | Flat multi-sheet connectivity is not equivalent to reusable, instance-scoped hierarchy. Version-specific behavior should be tested against the chosen 1.x or 2.x release. |

**Model and workflow to add where absent.** Give every physical component a stable ID; each placed symbol unit has its own ID and sheet-instance path, but references the same physical component. Define each electrical pin separately from its displayed unit and map it to one or more physical pads. Declare swap groups and their legality: swapping two gates changes the unit-to-physical-pin assignment, not the net identity. Preview affected sheets and PCB pads, reject non-equivalent swaps, and commit as one undoable ECO. Test power units, FPGA banks and repeated instances on different sheets.

For a **typed interface**, define a versioned bundle schema containing member IDs, names, widths, directions and electrical types. Each port binds schema members to local nets; hierarchy instances bind child ports to parent ports. Expand deterministically to individual nets for ERC and PCB transfer. Flag missing members, incompatible widths and ambiguous renames. Keep bus aliases as a convenient view over explicit members rather than relying on text parsing alone. Reuse the baseline’s existing linked design blocks instead of recommending a second block system.

For **geographic reannotation**, sort physical components by a user-selected X/Y scan, side, origin and stable-ID tie-breaker. Produce a bijective old-to-new mapping and preview every affected unit, board footprint, BOM and variant reference. Validate no duplicates, apply board and schematic changes atomically, and reject stale previews if either design changes. Never use the current RefDes as the only durable key.

For **variants**, store a variant ID and per-component fitted state, alternate part and parameter overrides. Render DNP crosses and alternate values from the same model used for BOM and assembly outputs; the base schematic remains intact. For **live ERC**, incrementally recompute the affected connectivity neighborhood after each edit, with a full deterministic check available before release. A net tie should explicitly authorize copper contact between specified otherwise-distinct nets at a defined component/pad region; a star-ground waiver must not merge the entire nets or suppress unrelated shorts. Store directives and hierarchical parameters with explicit scope and precedence, show the resolved value and source, and report conflicts before PCB transfer.

Public references: KiCad 10 documentation; KiCad 2026 development summary.

## Stackup Materials and Impedance Modeling

**Takeaway:** A stackup table, a material model and a validated impedance solver are three separate deliverables. Storing a dielectric name or nominal Dk does not establish broadband accuracy or fabrication feasibility.

| Platform | Documented stackup capability | Important boundary |
|---|---|---|
| **Altium Designer** | Layer Stack Manager supports material properties, impedance profiles and integrated calculation; documentation describes wideband Debye material modeling and copper roughness. [12] [64] | Check the installed solver and license. A calculated profile is not automatically a fabricator-approved build. |
| **Cadence Allegro / OrCAD X** | Cross-section workflows cover materials, rigid-flex or multistack design and several transmission-line geometries. Material data can include frequency-related properties. [13] [65] | Specific calculator and constraint capabilities depend on product and configuration; a Cadence FAQ notes a cross-section width-setting limitation. [66] |
| **Siemens Xpedition / PADS** | Siemens offers stackup planning through **Z-planner Enterprise**, with impedance and solver integration, material data and roughness-related capabilities. [14] [67] | Z-planner is a distinct tool: do not equate its solver and material library automatically with the native Xpedition stack editor or every PADS license. |
| **KiCad 9 / 10** | Board Setup includes a physical stackup with copper, dielectric and mask information; KiCad also provides transmission-line calculation tools. [17] [68] | KiCad 11 development documentation describes frequency-dependent dielectric models. That is not evidence that the same model is shipped in stable 10.0.9. [2] |
| **EasyEDA Pro / Standard** | Pro documents physical layer properties and a stackup display. [15] | Pro’s documentation states that its displayed physical stack is recorded but not used there for impedance calculation. The same functionality should not be assumed in Standard. [16] |
| **LibrePCB** | The reviewed sources document board thickness, copper-layer configuration and multilayer support. [69] [70] | The reviewed evidence does not establish a comparable detailed dielectric-material stack editor or integrated impedance solver; this is a documentation boundary, not proof of nonexistence. |

**Proposed data model.** Represent a board as one or more named stack regions, each with an ordered layer sequence and region boundary. Each layer records type, nominal and tolerance thickness, copper weight or finished thickness, material revision and fabrication notes. Dielectric plies distinguish **core** from **prepreg** and optionally record glass style—such as 106, 1080, 2116, 3313 or 7628—ply count, resin content, cured thickness and source. Store solder-mask and flex coverlay layers independently, including their thickness and electrical properties when known. Glass style and resin percentage are manufacturing inputs, not sufficient evidence from which to invent an exact Dk/Df curve.

A material revision should record measurement frequency, temperature, Dk, Df, provenance, fit range and uncertainty. Support a named causal dispersion model such as Djordjevic–Sarkar/wideband Debye only with its required parameters and a stated validity range. Copper records should distinguish surface sides and the selected roughness model and parameters. Roughness and glass weave can materially affect high-frequency behavior; the cited literature describes distinct roughness models and weave-related dielectric variation. [42] [43]

An **impedance profile** should identify region, signal and reference layers, geometry, target, tolerance, frequency and solver/model version. Store the result and assumptions separately from the input. First implement transparent local single-ended and differential microstrip/stripline calculations for supported geometries; label them estimates, and reject unsupported broadside, coplanar, anisotropic or rigid-flex cases unless independently validated. Do not imply that a scalar Dk or a geometric rule is a broadband field solution.

**Failure modes and checks.** Warn about nonphysical thicknesses, missing reference planes, invalid via spans across region transitions, unsupported material models, out-of-range frequencies and unverified fabricator substitutions. Compare results against published reference cases and a fabricator-approved stackup; show input tolerances and sensitivity rather than presenting a single number as guaranteed impedance. The fabricator remains the authority on the final construction.

## Padstacks and Fabrication Semantics

**Takeaway:** The useful gap is not merely a custom pad outline; it is an editable and exportable contract spanning layer geometry, holes, plating, mask and secondary machining.

| Platform | Evidence | What not to infer |
|---|---|---|
| **Altium** | Documents custom copper, solder-mask and paste-mask pad shapes, thermal overrides and backdrilling. [18] [71] [72] | A pad editor’s geometry alone does not prove support for every press-fit or secondary-drill manufacturing workflow. |
| **Cadence** | Allegro padstacks describe layer-specific pad, thermal and antipad information; documented secondary drill definitions include counterbore and countersink. [19] [20] | Verify specific output and license support on the target version. |
| **Siemens** | Xpedition and PADS documentation describes user layers in padstacks and via-in-pad work in the cell editor. [21] [73] | The reviewed evidence is insufficient to certify every countersink, castellated-hole or press-fit workflow across both products. |
| **KiCad 10** | Padstack modes permit per-layer control; the documented pad properties include fabrication-related attributes. [1] [1] | A data-model enum or API field is not, by itself, proof that every machining operation has a complete stable GUI and manufacturing export. |
| **EasyEDA Pro / Standard** | Pro documents per-layer multilayer pad shapes and a rounded-rectangle drill option; Standard documents common pad shapes. [22] [74] [75] | Treat advanced drill and per-layer capabilities as edition-specific. |
| **LibrePCB** | Documentation covers package pads and custom solder-resist openings. [76] [77] | The evidence reviewed does not establish the same detailed per-layer machining model as Allegro. |

**Proposed model.** A reusable padstack revision contains, per applicable layer: pad geometry, antipad or clearance geometry, thermal connection policy, and mask/paste geometry or expansion rules. Geometry can be standard shapes or validated polygons; retain local coordinates and rotation. A hole is a separate object with shape, finished dimensions and tolerances, plating, span and optional offset. A manufacturing-operation list describes primary drilling or routing, backdrill, counterbore or countersink, with entry side, diameter, depth or stop layer and tolerance. A press-fit designation carries manufacturer-specified finished-hole requirements; it must not automatically replace them with an assumed drill diameter. A castellated pad records its intended board-edge intersection and plating requirement.

**Workflow and failure mode.** Provide a layer-by-layer preview, section view, hole table and rule-resolution display. Check annular ring, plating and span, local board-edge intersection, mask slivers, paste aperture and thermal connectivity. Reject impossible secondary-drill depths and flag when a selected manufacturing format cannot express an operation. A drawn circle in Gerber is not sufficient evidence that a controlled-depth hole will be manufactured. Export an explicit drill/secondary-operation schedule and require review when a downstream format loses tolerances or machining semantics. Test front/back mirroring, slots, inner-layer antipads, press-fit tolerances, edge castellations and region changes.

## Libraries, Releases and Cross-EDA Interoperability

**Takeaway:** Build on the baseline’s existing five-layer library identity, project snapshots and CSV pin tables. The incremental work is dependable creation, lifecycle review and import of the *remaining* schematic and library formats—not a duplicate library model or board reader.

| Platform | Library and interchange evidence | Offline implication |
|---|---|---|
| **Altium** | Its PCB library workflow includes an IPC-7351B-based footprint wizard and local library files; the Import Wizard documents OrCAD files. [23] [78] [24] | Local document and library workflows are distinct from Altium 365 workspace import and collaboration. Do not promise offline access to cloud-managed content that has not been cached or exported. [79] |
| **KiCad** | Stable documentation lists schematic imports including Altium and EAGLE, plus supported footprint-library imports. [25] [1] | KiCad 11 development material announces additional importers, including OrCAD Capture and `.olb`; treat those as development/RC capabilities until a stable release establishes otherwise. [2] |
| **Cadence** | OrCAD X Capture CIS connects schematic work to a component-information database; newer Capture can open OrCAD schematic databases and libraries. [27] [28] | A local database can support offline work; distributor data, cloud services and particular CIS or wizard features may require separate infrastructure or entitlements. |
| **Siemens** | Xpedition’s central library organizes reusable symbols, cells, padstacks and metadata; PADS Professional also has cloud-oriented library services. [29] [80] [81] | Central governance and cloud access are separable from an offline, versioned library snapshot. |
| **EasyEDA** | Pro combines symbol, footprint, 3D model and attributes in its device workflow and offers a footprint wizard. It has local desktop modes and local library formats. [30] [82] [31] [83] | Standard-to-Pro conversion is not a guaranteed reversible round trip; retain original files and a conversion report. [32] |
| **LibrePCB** | Libraries use a bundle with distinct element identities; project and library data are human-readable and versioned. [41] [84] [85] | A `.lp` file is generally one element of a structured project or library, not necessarily a self-contained design. Import the enclosing bundle and dependencies. [40] [41] |

**Version boundary.** KiCad 10 added design variants and new board importers, including Allegro and PADS; the 2026 development summary describes additional KiCad 11 features. Stable **10.0.9**, **11 RC1** and development builds must be tested and labeled separately. LibrePCB **2.0** and **2.1** are released, with **2.1.1** identified as latest stable; avoid attributing all 2.x behavior to 1.x. [2] [33] [34] [35] [86] [36]

### Import priorities and loss boundaries

| Baseline-missing input | Import unit and required preservation | Principal risk |
|---|---|---|
| **Altium `.SchDoc`, `.SchLib`, `.PcbLib`** | Sheets, symbol units, pins, parameters, hierarchy, nets, library links and footprint/pad geometry. | Proprietary versions and unsupported directives or parameter semantics. KiCad already imports several of these, so this is not a market-wide missing feature. [87] |
| **OrCAD Capture `.DSN` and `.OLB`** | Design database, hierarchy, placed instances, multi-part symbols, pin numbers and library metadata. | Capture `.DSN` is not the same format as a Specctra routing `.dsn`; binary version coverage and licensing require explicit testing. KiCad 11’s announced importer is not a 10.0.9 claim. [2] [28] |
| **LibrePCB `.lp` project/library elements** | Project or library bundle, UUID relationships, component/device/package mappings and version metadata. | Importing a single file without referenced elements can create incomplete or incorrectly mapped devices. [40] [41] |
| **EAGLE XML `.sch`** | Sheets, devicesets, gates, symbol pins, package connections, instances and net segments. | Pin-to-pad mappings and multi-gate identity can be lost if symbols are flattened. KiCad and Altium already support documented EAGLE schematic imports; Altium specifies XML versions 6.4–9.4. [45] [26] |
| **EDIF 2.0.0** | Libraries, cells, views, instances, ports and nets; preserve schematic graphics and sheet information when present. | A logical netlist view is not necessarily an editable graphical schematic. Vendor dialects and omitted views require a capability and loss report. [39] [88] |

**Clean-room import pipeline.** Detect format and version from content rather than extension alone. Parse into a source-preserving intermediate representation with source object IDs, units, transforms, hierarchy and connectivity; resolve library references from explicitly supplied local inputs. Normalize into the existing library and design identities only after validation. Present an import preview with unsupported records, missing references, name collisions and electrical changes. Preserve the original source as an immutable attachment and make the conversion transactional.

For each importer, publish a versioned coverage matrix and fixtures for multi-unit symbols, repeated hierarchy, buses, variants, rotations, missing libraries and unusual characters. Compare connectivity as pin-to-net graphs, not just images; compare rendered geometry separately. Re-import the same input and settings and require identical canonical output and warnings. Unknown records must be retained as opaque data where safe or surfaced as loss; never silently fabricate a footprint, assign a pin or claim a round trip that has not been tested. Respect source-format licenses and use independently developed readers.

**Library creation and lifecycle.** Where the baseline lacks them, add parameterized package-family wizards with explicit dimensions, tolerances, density assumptions and editable previews; record generator version and inputs with the generated package. Validate pin/pad mapping and show a 2D/3D review before publishing a new immutable revision. Keep local approval state, provenance and project-pinned revisions. Existing CSV import, component identities and snapshots remain the foundation, not new recommendations.

Public references: KiCad 10 PCB Editor manual; KiCad 2026 development summary; LibrePCB 2.0 release notes; OrCAD X Capture CIS User Guide 25.1.

## Synthesis

**Recommended order:**

1. **Identity-safe schematic ECOs and import validation.** These address correctness and migration risk across all projects. Start with multi-unit identity, previewable reannotation and pin-to-net graph comparison; add typed interfaces and variants using the same stable IDs. KiCad’s annotation and Cadence’s interface checks show why reviewable change propagation matters. [1] [38]
2. **Interactive shove and selection-scoped cleanup.** Add the transactional preview, blocker explanation and deterministic replay around the existing router and drag capabilities. This yields daily usability gains without duplicating the baseline’s autorouting, pair, guide, tuning or group-routing features. [1] [3]
3. **Fabrication-aware padstack and stackup authoring.** Deliver explicit layer, drill, mask and material records first; introduce calculated impedance only for validated geometries with visible assumptions. Cadence’s secondary drill support and the separation between EasyEDA’s stack display and calculation illustrate why data and downstream manufacturing semantics must be checked independently. [20] [16]
4. **Incremental format coverage and library automation.** Prioritize imports by actual customer files and measured loss, not extension count. Preserve source data and unsupported semantics; do not reimplement baseline board readers or library identity. Existing KiCad and Altium import support provides useful interoperability benchmarks, not a reason to claim universal compatibility. [25] [24]

Across **engineering fidelity**, the principal risk is silently treating nominal data as manufacturing truth; across **workflow speed**, it is disruptive or irreversible edits; across **portability**, it is loss of connectivity or identity. The common architectural answer is versioned local data, explicit provenance, previewable atomic changes, deterministic validation and honest loss reporting. Commercial suite parity should be claimed only for a specified version, edition and tested workflow; gaps in the public evidence above remain verification tasks, not negative feature claims.

## References

1. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
2. *2026 End of Year Fund Drive: The Year Our Contributors Doubled*. https://www.kicad.org/blog/2026/12/2026-End-of-Year-Fund-Drive-The-Year-Our-Contributors-Doubled
3. *Interactive Routing | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/routing/interactive-multi?version=23
4. *Allegro X Design Platform | Cadence*. https://www.cadence.com/en_US/home/resources/datasheets/allegro-x-design-platform-ds.html
5. *PCB Routing Solutions: New Interactive Routing Styles - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2015/01/09/pcb-routing-solutions-new-interactive-routing-styles
6. *Route Tracks | EasyEDA Std User Guide*. https://docs.easyeda.com/en/PCB/Route
7. *Bundling Multiple Nets into Buses & Signal Harnesses | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/buses-signal-harnesses
8. *Schematic Editor | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/eeschema/eeschema.html
9. *Introduction | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/introduction/introduction.html
10. *Schematic Editor | LibrePCB*. https://librepcb.org/features/schematic-editor
11. *Multi-Sheet | EasyEDA Std User Guide*. https://docs.easyeda.com/en/Schematic/Multi-Sheet
12. *Configuring the Layer Stack for Controlled Impedance Routing | Altium Designer 19.1 and 19.0 Technical Documentation*. https://www.altium.com/documentation/altium-designer/configuring-layer-stack-controlled-impedance-routing?version=19.0
13. *Define Layer Stackup Details in Cross-section Editor - System, PCB, & Package Design - Cadence Blogs - Cadence Community*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/specifying-layer-info-multilayer-rigid-flex-stackups
14. *Release highlights for Z-planner Enterprise 2409 | Siemens Software*. https://eda.sw.siemens.com/en-US/pcb/valor/stackup-design-high-speed/release-highlights-2409
15. *TLayerPhys | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/format/primitives/pcb/layer_phys
16. *Layer Manager | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/pcb/tools-layer-manager
17. *PCB Editor*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.pdf
18. *Customizing a Pad Stack | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/custom-pad-stack?version=17.1
19. *Padstacks and Allegro SKILL - Cadence Design Systems*. https://community.cadence.com/cfs-file/__key/communityserver-discussions-components-files/137/MakePadstackInAllegroSkill.pdf
20. *https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-pcb-editor/58515/how-to-define-counterbore-countersink-from-either-top-or-bottom-side-of-board*. https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-pcb-editor/58515/how-to-define-counterbore-countersink-from-either-top-or-bottom-side-of-board
21. *Adding User Layers to a Padstack*. https://support.sw.siemens.com/en-US/okba/KB000153975_EN_US/Adding-User-Layers-to-a-Padstack/index.html
22. *Pad Layer Size | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/footprint/pad-layer-size
23. *Creating a PCB Footprint | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/components-libraries/creating-pcb-footprint?version=24
24. *Importing a Design from OrCAD | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/orcad-import?version=21.0
25. *KiCad | 10.0 | English | Documentation | KiCad*. https://docs.kicad.org/10.0/en/kicad/kicad.html
26. *Interfacing to Other Design Tools | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/interfacing-to-other-design-tools-overview
27. *03 - How to Set up OrCAD X Capture CIS*. https://resources.pcb.cadence.com/orcad-x-capture-cis-user-guide-25-1/03-how-to-set-up-orcad-x-capture-cis
28. *OrCAD X and PSpice FAQ | Cadence*. https://www.cadence.com/en_US/home/tools/pcb-design-and-analysis/orcad/faqs.html
29. *Xpedition Enterprise – Library data management*. https://static.sw.cdn.siemens.com/siemens-disw-assets/public/82431/en-US/Siemens-SW-Xpedition-Library-Data-Management-FS-82431-D3.pdf
30. *Library FAQs | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/faq/library
31. *Desktop Client FAQ | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/faq/client
32. *Import EasyEDA Standard Edition | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/import-export/import-easyeda
33. *KiCad 10.0.9 Release*. https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release
34. *KiCad Version 11.0.0 Release Candidate 1 Available | KiCad*. https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available
35. *LibrePCB 2.0.0 Released | LibrePCB Blog*. http://librepcb.org/blog/2026-01-28_release_2.0.0
36. *Download | LibrePCB*. https://librepcb.org/download
37. *Why to use Allegro System Capture – Creating a Hierarchical Block - Allegro X System Capture (EE Cockpit) - PCB Design & IC Packaging (Allegro X) - Cadence Community*. https://community.cadence.com/cadence_technology_forums/pcb-design/f/system-capture/51418/why-to-use-allegro-system-capture-creating-a-hierarchical-block
38. *Why to use Allegro System Capture – Packaging on the fly - Allegro X System Capture (EE Cockpit) - PCB Design & IC Packaging (Allegro X) - Cadence Community*. https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-system-capture/52367/why-to-use-allegro-system-capture-packaging-on-the-fly
39. *EDIF netlist primer - Agni*. https://panyam.github.io/agni/reference/edif-primer
40. *LibrePCB Developers Documentation: Project Specification*. https://developers.librepcb.org/d5/d75/doc_project.html
41. *LibrePCB Developers Documentation: Library Specification*. https://developers.librepcb.org/df/d4f/doc_library.html
42. *Unified approach to interconnect conductor surface ... Simberian https://www.simberian.com › AppNotes › Unifie...*. https://www.simberian.com/AppNotes/Unified_RCC_EPEPS2017_rev2.pdf
43. *Roughness Characterization for Signal Integrity Analysis*. https://www.simberian.com/AppNotes/FiberWeaveEffect_emc2014_final.pdf
44. *Working with Directives on a Schematic | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/schematic/directives?version=18.0
45. *Eagle | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/import-formats/eagle/index.html
46. *Why Move Up to Allegro 17.2-2016? New Padstack Editor – More Than Just a New GUI (Reason 3 of 10) - System, PCB, & Package Design - Cadence Blogs - Cadence Community*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/why-move-up-to-allegro-17-2-2016-new-padstack-editor-more-than-just-a-new-gui-reason-3-of-10
47. *ActiveRoute | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/routing/activeroute
48. *Interactive Routing | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/routing/interactive?check_logged_in=1
49. *Three Ways that Allegro TimingVision Environment Speeds Up Timing Closure of High-Speed PCB Interfaces White Paper | Cadence*. https://www.cadence.com/en_US/home/resources/white-papers/three-ways-that-allegro-timingvision-environment-speeds-up-timing-closure-of-high-speed-pcb-interfaces-wp.html
50. *PCB routing: art + automation - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2023/07/19/pcb-routing
51. *Xpedition enables interactive PCB routing aids | Siemens*. https://resources.sw.siemens.com/en-US/product-demo-interactive-pcb-routing-aids
52. *Auto Routing Methodologies and Best Practices webinar*. https://support.sw.siemens.com/en-US/okba/KB000112900_EN_US/Auto-Routing-Methodologies-and-Best-Practices-webinar/index.html
53. *Routing Mode | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/pcb/route-routing-mode
54. *Function comparison between EasyEDA Standard Edition and EasyEDA Professional Edition | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/introduction/std-vs-pro/
55. *librepcb-documentation.pdf*. https://librepcb.org/docs/librepcb-documentation.pdf
56. *Design Variants | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/design-variants?version=16.0
57. *Working with Design Object Parameters | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/schematic-parameter-properties?version=20.0
58. *Table of Contents*. https://docs.kicad.org/9.0/ca/pcbnew/pcbnew.html
59. *Cadence Schematic Capture Datasheet | Cadence*. https://www.cadence.com/en_US/home/resources/datasheets/cadence-schematic-capture-ds.html
60. *Reusing Schematic Designs in Allegro System Capture - System, PCB, & Package Design - Cadence Blogs - Cadence Community*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/reusing-designs-in-allegro-system-capture
61. *bus | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/schematic/place-bus
62. *Editor | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/faq/editor/index.html
63. *Create Schematics | LibrePCB Documentation*. https://librepcb.org/docs/quickstart/create-project/schematics
64. *Controlled Impedance Routing | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/high-speed-design/interactively-routing-controlled-impedance
65. *BoardSurfers: Managing Materials Using A Single Material File for PCB, Package, and Simulation - System, PCB, & Package Design - Cadence Blogs - Cadence Community*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/single-material-file
66. *High-Speed Layout in OrCAD X – It's Simpler Than You Think FAQ*. https://resources.pcb.cadence.com/high-speed-design-resources/high-speed-layout-in-orcad-x-its-simpler-than-you-think-faq
67. *What’s New in Z-planner V2023.1 - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2023/05/30/whats-new-in-z-planner-v2023-1
68. *PCB Editor | 9.0 | English | Documentation | KiCad*. https://docs.kicad.org/9.0/en/pcbnew/pcbnew.html
69. *LibrePCB/LibrePCB/libs/librepcb/editor/project/board/boardsetupdialog.cpp*. https://github.com/LibrePCB/LibrePCB/blob/master/libs/librepcb/editor/project/board/boardsetupdialog.cpp
70. *Board Editor | LibrePCB*. http://librepcb.org/features/board-editor
71. *Working with Pads & Vias | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb-pad-properties?version=20.2
72. *Controlled Depth Drilling (Back Drilling) | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/high-speed-design/configuring-stackup-controlled-depth-drilling-back-drilling
73. *Adding Vias to Pin/Pad in Cell Editor*. https://support.sw.siemens.com/en-US/okba/MG593109/Adding-Vias-to-Pin/Pad-in-Cell-Editor/index.html
74. *Pad Drill Shape | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/footprint/pad-drill-shape
75. *PCB Tools | EasyEDA Std User Guide*. https://docs.easyeda.com/en/PCB/PCB-Tools
76. *Package | LibrePCB Documentation*. https://librepcb.org/docs/quickstart/create-library-elements/package
77. *Layers | LibrePCB Documentation*. https://librepcb.org/docs/user-manual/layers
78. *File-based Component Libraries | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/components-libraries/file-based-libraries
79. *Importing Existing Libraries to Your Connected Workspace | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/components-libraries/importing-existing-libraries-workspace
80. *Library*. https://static.support.sw.siemens.com/public/adoption-center/en-US/1835444727/ProductIntro%20-%20Library.pdf
81. *Part research and creation for PADS Professional Premium | Siemens*. https://resources.sw.siemens.com/en-US/technology-overview-part-research-and-creation-for-pads-professional-premium
82. *EasyEDA Pro Quick Start | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/quick-start.html
83. *Introduction | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/introduction/introduction
84. *Library Concept | LibrePCB*. http://librepcb.org/features/library-concept
85. *File Format | LibrePCB*. https://librepcb.org/features/file-format/
86. *LibrePCB 2.1.0 Released | LibrePCB Blog*. http://librepcb.org/blog/2026-05-19_release_2.1.0
87. *Altium | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/import-formats/altium
88. *EDIF schematic primer - Agni*. https://panyam.github.io/agni/reference/edif-schematic-primer
