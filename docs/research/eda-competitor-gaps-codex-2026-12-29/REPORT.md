# Offline PCB Workflow Gaps and Acceptance Cases

## Executive Summary

- **Altium: check document freshness**: Draftsman requires a board-data update. Add a check that links each released drawing to its board revision. Do not add another drawing generator. [3]
- **KiCad: keep stable and development support separate**: The evidence identifies 10.0.9 as a stable release and version 11 as a release candidate. Do not use the 10.99 manual as the stable feature contract. [13] [18]
- **EasyEDA: check the actual offline boundary**: Pro documents a full offline mode. Standard's local-project mode still uses online libraries. Add a portable-project check, not a claim of equal offline support. [19] [20]
- **LibrePCB: check update impact**: Projects contain the library elements that they use. Library updates still need interface and dependency checks. Add a local update preview, not another archive function. [30] [27]
- **Cadence: expose constraint causes**: Constraint Manager already tracks formula dependencies. Add an explainable local constraint audit only where supported exports preserve the required data. [31]
- **Siemens: separate access from test coverage**: HyperLynx DRC, Valor NPI and TestWay serve different purposes. A local coverage map must not treat a probe point as proof of a functional test. [39] [41] [42]

**Decision basis:** Public evidence reviewed through **29 December 2026**. The tasks below are proposals for an offline tool. They are not claims that the vendor products lack these functions. The supplied plan screen supports a first duplicate check, not a complete item-by-item comparison with all 594 planned items.

Use local files and explicit user inputs. Keep each check deterministic. Produce a report and a proposed change set. Do not change the design without approval. Manuals establish documented operations. Release notes establish version status. Datasheets establish vendor claims, not measured performance or entitlement in every tier. Restricted details remain unconfirmed.

## Altium Designer

**Build a board-change-to-document check before more routing or drawing tools.**

### Documented baseline

The Constraint Manager covers design requirements, including physical and clearance constraints. Its cited page is version-specific. ActiveRoute is guided routing, not a general route-completion guarantee; its manual states that it cannot place vias. Treat xSignals, length tuning and phase matching as existing high-speed workflows, not new proposals. Sources: Constraint Manager and ActiveRoute. [1] [4]

Draftsman uses imported board data that the user can update. Altium also documents rigid-flex design, physical multi-board collision checks and harness validation. A folded-board collision checker or a generic harness error check would thus duplicate documented work. Sources: Setting Up a Draftsman Document, Designing a Rigid-Flex PCB, Creating the Physical Multi-board Assembly and Validating the Harness Design. [3] [5] [6]

Rooms, snippets, variants and component updates also belong in the baseline. Do not equate Workspace lifecycle services with a standalone local library. SI, PI-DC and the Keysight SI Analyzer are distinct flows; an extension, subscription or beta condition must remain attached to its claim. IDX support also has an extension and format-version scope. Sources: Design Variants, ECAD/MCAD Exchange, Signal Integrity Analysis and SI Analyzer by Keysight. [8] [9] [10] [12]

### Proposed addition: drawing freshness and change impact

- **Inputs:** Two board revisions, the drawing source, exported drawings and the chosen variant.
- **Operation:** Identify changed board objects. List dependent views, dimensions, notes and tables. Distinguish a confirmed dependency from an unknown link.
- **Outputs:** A local change report, affected-object list and release status.
- **Failure conditions:** Missing source revision, unresolved drawing links, wrong variant or an export older than its approved source.
- **Acceptance case:** Move a mounting hole and change one fitted part. The report must identify the affected view and assembly table. An unchanged sheet must not receive a false change mark.

**Reject** a generic PDF date comparison. Dates do not prove that a view contains current board data. Keep folded-assembly checks only as revision-bound test orchestration around an available geometry engine. Do not describe that as a new collision algorithm.

## KiCad

**Build resource closure and release checks on the stable toolchain.**

### Stable, development and planned functions

The official release evidence identifies **10.0.9**, dated **12 December 2026**. The 10.0 documentation identifies its manual basis as 10.0.8. This is not evidence that every point-release correction appears in the manual. The 10.99 manual is development documentation. Version 11 RC1 is a test release, not a stable version. Sources: KiCad 10.0.9 Release, 10.0 Manual: Version, Development Manual: Version and Version 11 Release Candidate 1. [13] [16] [14] [18]

Stable KiCad already has push-and-shove routing, zones, custom rules and teardrops. The manuals specify rule precedence and zone refill behaviour. Jobsets already generate multiple outputs. The stable CLI exports IPC-2581. Do not propose these as missing features. Sources: PCB Editor: Routing, Zones and Custom Rules, Project Manager: Jobsets and CLI: PCB export, IPC-2581. [53] [53] [53] [16] [54]

The IPC API documentation distinguishes stable GUI-based support from later headless work. Do not promise version 11 API or plot functions in 10.0.9. Circuit simulation uses ngspice and needs valid models; a successful netlist export does not prove a valid simulation. Sources: IPC API: Limitations and Schematic Editor: Simulator. [15] [55]

### Proposed addition: resource closure before release

- **Inputs:** Project files, library tables, embedded resources, models and jobsets.
- **Operation:** Resolve each required reference. Classify it as embedded, packaged, external or missing. Check model pin maps where the data permits a check.
- **Outputs:** A portable release bundle and a resource inventory. Record tool version, job settings and output identity.
- **Failure conditions:** Missing model, removed embedded file with a live reference, unresolved library variable or failed required job.
- **Acceptance case:** Remove an embedded model that an object still references. The check must fail before release. Copy a valid bundle to a clean offline environment and repeat the output jobs.

The manual explicitly warns that removal can leave invalid embedded-file references. This supports a closure check, not a claim that embedding is absent. [53]

**Reject** another job runner. Add input-to-output evidence and failure handling only if the existing release plan does not already cover them.

## EasyEDA Standard and Pro

**Prioritise supplier-file reconciliation and clear offline limits.**

### Documented baseline and limits

Pro documents full online, semi-offline and full offline modes. Standard's local-project mode does not make its online library local. Pro project export includes project library data, but that does not establish that every external service or file is included. Sources: Desktop Client FAQ: Introduction, Editor FAQ: Save and Backup and Export Project to Local. [19] [20] [21]

Both editions have manufacturing exports. Pro has a device model and explicit library-update operations. Panel support has scope limits; a panel export is not proof of a general mixed-board panel workflow. Pro price and stock calculations use an external interface. These values cannot be live and deterministic while offline. Sources: Device, Panelize and BOM Preview and Price Calculation. [22] [25] [23]

A product comparison marks Pro DFM support. The more specific API documentation says the DFM API is a **beta** and is available only in private-deployment builds. It also warns that results can be incomplete. Do not infer that the API runs in every Pro installation. Sources: PCB_Dfm Class and PCB_Dfm.checkDfm: Remarks. [48] [49]

### Proposed addition: reconcile a supplier placement revision

- **Inputs:** Native placement export, BOM, board side and origin definitions, polarity references, and the supplier's returned placement file.
- **Operation:** Match parts by reference. Normalise units and coordinate frames. Report position, side and rotation changes. Keep the original files unchanged.
- **Outputs:** A part-level difference report with explicit approval fields.
- **Failure conditions:** Duplicate references, unknown frame, missing parts, unexplained mirror operation or absent polarity evidence.
- **Acceptance case:** Include a bottom-side part and a polarised part with a 90-degree supplier change. Detect both. Do not silently correct either.

JLCPCB distinguishes its placement preview from its production placement file and requires review. This is a manufacturer-specific instruction, not a universal rotation convention. [56]

**Reject** automatic rotation repair from a web preview. Also reject live stock prediction. A supplier file can enter the workflow from outside; all comparison work can then remain offline. A local export is not proof that the whole project works offline.

## LibrePCB

**Build a reversible library-update preview, not a portability replacement.**

### Documented baseline

LibrePCB states that a project is self-contained, including the library elements it uses. It uses UUIDs for references. A copied element and a newly duplicated element have different identity consequences. The library documentation warns that interface changes can break dependent elements. Sources: Project Structure: Self-Contained, References in LibrePCB and Library Dependencies and Compatibility. [30] [26] [27]

Library dependencies are declared at library level. The cited specification does not provide per-element minimum-version tracking and advises users to update libraries together. This is a concrete reason to test an update as a set. It is not evidence that installed-library updates are absent. [27]

Output jobs already create production files and archives. Archive jobs run their dependent jobs first. The output workflow can overwrite generated data and detect untracked files. File-format versioning supports upgrades but rejects unsupported newer formats. Sources: Output Jobs, Archive and Project Data and File Format Versioning. [28] [28] [29]

### Proposed addition: local update impact preview

- **Inputs:** Installed library snapshots, a proposed replacement set and the project copies of used elements.
- **Operation:** Resolve dependency UUIDs. Compare signal, gate, package and pad interfaces. List every affected project instance. Test the complete proposed set without replacing the approved set.
- **Outputs:** A dependency report, compatibility status and a reversible update package.
- **Failure conditions:** Missing UUID, incompatible interface, ambiguous competing revision or unsupported format version.
- **Acceptance case:** Change a package-pad interface while a device still uses the old mapping. The preview must identify the device and affected project parts. A name-only change must not appear as a broken reference.

**Reject** a generic project-library packer. The project already carries the elements it uses. Reject automatic replacement based only on a higher version number. A higher version does not prove interface compatibility.

A second, lower-priority task is an immutable release wrapper around native jobs. It can prevent an approved release identifier from being reused with different outputs. Implement it only if the planned release system lacks that check. Do not call native archive creation a new feature.

## Cadence OrCAD X and Allegro X

**Separate a constraint evaluator from geometry and solver work.**

### Documented baseline and option limits

Constraint Manager supports formulas, tracks dependencies and marks calculated values stale when inputs change. Constraint sets and direct object constraints also support inheritance and overrides. A new formula engine is therefore a feature for the proposed independent tool, not a missing Cadence function. Source: Formulas in Constraint Manager. [31]

Dynamic copper controls already include global and shape-instance settings. The cited workflow includes layer-sensitive void controls. The Analog/RF Option documents parameterised RF etch-element generation. Do not infer that this option is part of every OrCAD X or Allegro X tier. Do not confuse geometric RF elements with filter synthesis in AWR. Sources: Modifying Copper Shapes and Analog/RF Option. [32] [33]

Pin delay affects relative-delay calculations when configured. HDI via structures, backdrill control, DFM and test-point operations also belong in the baseline. SI/PI analysis needs the relevant models and analysis products. A physical rule check is not a substitute for simulation or a functional test. Sources: Setting Up and Using Pin Delays, Backdrill Manufacturing Outputs and Important PCB Test Point Guidelines. [34] [35] [36]

### Proposed addition: explainable constraint evaluation

- **Inputs:** A documented constraint export, formula definitions, units, object identities and inheritance data.
- **Operation:** Build the dependency graph. Resolve effective values. Report stale inputs, unknown references, unit errors and cycles. Show the origin of each effective value.
- **Outputs:** A value report and a cause chain for each failed constraint.
- **Failure conditions:** Unsupported expressions, missing functions, unresolved objects or lost override scope. Never treat an unsupported expression as zero.
- **Acceptance case:** Change A in the chain A-to-B-to-C. Both dependent values must change. Add a cycle and an unknown reference. Both must fail explicitly.

### Conditional additions

Add a per-layer copper-control audit only if supported data exposes global values, overrides and fill status. Test two identical shapes with one deliberate layer override. Do not write new copper as part of the audit.

Add RF shape synthesis only with declared equations, units and validation fixtures. **Reject** claims of RF performance from geometry alone. Reject any design that depends on undocumented expressions, restricted implementation details or a tier that the user does not have.

## Siemens Xpedition and PADS Professional

**Build an explicit test-intent map; keep analysis and manufacturing checks separate.**

### Documented baseline and product boundaries

PADS Professional documents constraint formulas, net classes and area rules. Xpedition documents constraint-driven design. Sketch routing follows user guidance and is distinct from full autorouting. The cited PADS description places Sketch routing in **Professional Premium**; do not apply that entitlement to all tiers. Sources: PADS Professional Constraint Editor, How Does Sketch Routing Work? and PADS Professional Premium: Sketch Routing. [37] [46] [47]

HyperLynx DRC checks electrical layout conditions, including return-path concerns. Siemens states that it does not modify the design or provide corrective actions in the cited workflow. Valor NPI addresses manufacturing checks and handoff. TestWay Express models test and inspection strategies, including coverage. These are distinct products and claims, not one universal Xpedition entitlement. Sources: HyperLynx DRC, Automating PCB Verification with HyperLynx DRC, Valor NPI: Manufacturing Analysis and Why TestWay Express?. [39] [40] [42] [41]

The portfolio also documents system connectivity, rigid-flex and IDX mechanical exchange. IDX carries a change-proposal workflow, not just a static 3D picture. Library integrity and lifecycle checks already appear in Siemens library-management claims. Do not propose generic library validation as a new category. Sources: System Definition, Rigid-Flex Design Features, ECAD/MCAD: IDX and Library Data Management. [38] [44] [45] [50]

### Proposed addition: local test-intent coverage map

- **Inputs:** User-owned test requirements, net and component identities, declared test steps, probe access and explicit pass criteria.
- **Operation:** Link each requirement to its test stage, stimulus, observation point and acceptance criterion. Keep access coverage separate from claimed fault or functional coverage.
- **Outputs:** A coverage matrix with covered, uncovered and unknown states. Record the evidence for each state.
- **Failure conditions:** Missing observation point, inaccessible required node, obsolete net identity or an unsupported coverage claim.
- **Acceptance case:** Give one accessible net no test step. It must remain uncovered. Remove access from a required measurement point. The affected requirement must fail even if routing passes DRC.

**Reject** an automatic percentage derived only from test-point count. Do not duplicate TestWay's simulation claims without the required models. A simpler local matrix is useful only when its narrower meaning is explicit.

## Synthesis

**Start with release integrity and dependency evidence. Defer new solvers.**

The priority below is an engineering recommendation, not a vendor benchmark. Cost and benefit estimates need representative local projects.

| Priority | Addition | Required input | Main output | Reject when |
|---|---|---|---|---|
| 1 | Resource and library dependency closure | Project and approved local resources | Missing-reference and update-impact report | The planned dependency check already does this |
| 1 | Manufacturing-package consistency check | Export package and receiver requirements | Schema and cross-file error report | It only repeats an existing format exporter |
| 2 | Board-to-drawing freshness check | Traceable board and drawing revisions | Affected-view and release report | Object links cannot be established |
| 2 | Supplier placement reconciliation | Native and supplier placement files | Approved part-level difference report | Coordinate conventions remain unknown |
| 2 | Constraint dependency evaluation | Documented formulas and effective scope | Values, cause chains and errors | Required expression semantics are unavailable |
| 3 | Test-intent coverage map | Explicit requirements and test definitions | Evidence-linked coverage states | It infers function from probe access |

### Neutral manufacturing exchange

IPC-2581C defines manufacturing-description data. KiCad's stable CLI documents IPC-2581 export. These facts support a neutral-package validator, but not a claim that every receiver accepts every revision or field. Sources: IPC-2581C: Scope and KiCad CLI: PCB export, IPC-2581. [51] [54]

Use the receiver's declared revision and required data as inputs. Check the schema, identifiers, units, layer stack, drill spans, component references, placement and BOM consistency. Report omitted data as missing or unknown. Do not invent it from a plausible default. A syntactically valid file can still fail the agreed manufacturing requirements.

**Acceptance case:** Use a valid fixture, then remove a referenced layer, duplicate a component identifier and insert inconsistent units. Each defect must produce a distinct failure. Confirm the valid fixture with the intended receiver or an independent implementation before approving production use.

### Build conditions

Compare candidates on **data access, reproducibility and consequence of error**. Resource checks have clear negative fixtures and need no new field solver. Drawing checks need reliable object links. Formula checks need exact semantics. Test coverage needs test intent. RF and folded-mechanical analysis need validated physical models.

Release only when required checks pass and unknown states receive explicit review. Record the input revisions, tool versions, settings and output identities. Keep the original design unchanged. Do not count an existing router, native output job, generic DRC pass or successful export as a new contribution.

The strongest additions expose a specific failure that users can reproduce. Reject broad feature names until each has defined inputs, outputs, failure conditions and a passing and failing test case.

## References

1. *Defining Design Requirements Using the Constraint Manager | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/constraint-manager?version=24
2. *Designing a Rigid-Flex PCB | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/rigid-flex-design
3. *Setting Up a Draftsman Document | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/draftsman/setting-up
4. *ActiveRoute | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/routing/activeroute
5. *Creating the Physical Multi-board Assembly | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/multi-board-design/physical-assembly
6. *Validating the Harness Design | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/harness-design/validating
7. *Updating Components from Database and File-based Libraries | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/updating-components-footprints?version=22.0
8. *Design Variants | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/design-variants?version=21
9. *Mechanical Data Import-Export Support | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/design-tools-interfacing/mechanical-data-import-export
10. *Signal Integrity Analysis (by Altium) | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/analyzing-pcb/si-analysis/si-analyzer-altium?version=24
11. *Power Analyzer by Keysight | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/analyzing-pcb/pi-analysis/power-analyzer-keysight
12. *SI Analyzer by Keysight | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/analyzing-pcb/si-analysis/si-analyzer-keysight
13. *KiCad 10.0.9 Release*. https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release
14. *KiCad | master | English | Documentation*. https://docs.kicad.org/master/en/kicad/kicad.html
15. *For Add-on Developers | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/apis-and-binding/ipc-api/for-addon-developers/index.html
16. *KiCad | 10.0 | English | Documentation | KiCad*. https://docs.kicad.org/10.0/en/kicad/kicad.html
17. *2026 End of Year Fund Drive: The Year Our Contributors Doubled*. https://www.kicad.org/blog/2026/12/2026-End-of-Year-Fund-Drive-The-Year-Our-Contributors-Doubled
18. *KiCad Version 11.0.0 Release Candidate 1 Available | KiCad*. https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available
19. *Desktop Client FAQ | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/faq/client
20. *Editor FAQ | EasyEDA Std User Guide*. https://docs.easyeda.com/en/FAQ/Others/
21. *Export Project to Local | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/project/file-save-as-local
22. *device | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/schematic/place-device
23. *BOM Preview and Price Calculation | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/schematic/bom-preview-and-price
24. *JLCPCB SMT Selection Tool | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/pcb/tools-jlcpcb-smt-part-selection-tool
25. *Panelize | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/pcb/tools-panelize/index.html
26. *UUID References | LibrePCB Documentation*. https://librepcb.org/docs/user-manual/references
27. *LibrePCB Developers Documentation: Library Specification*. https://developers.librepcb.org/df/d4f/doc_library.html
28. *Output Jobs | LibrePCB Documentation*. https://librepcb.org/docs/user-manual/project-editor/output-jobs
29. *LibrePCB Developers Documentation: File Format Versioning*. https://developers.librepcb.org/d1/d69/doc_versioning.html
30. *File Format | LibrePCB*. https://librepcb.org/features/file-format/
31. *Constraint Manager User Guide - 08 - Customizing Constraint Manager*. https://resources.pcb.cadence.com/constraint-manager-user-guide/08-customizing-constraint-manager
32. *BoardSurfers: Training Insights: Creating and Managing Copper Shapes in Allegro PCB Editor - System, PCB, & Package Design - Cadence Blogs - Cadence Community*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/creating-managing-copper-shapes
33. *Allegro PCB Designer Analog/RF Option Datasheet | Cadence*. https://www.cadence.com/en_US/home/resources/datasheets/allegro-pcb-designer-analog-rf-option-ds.html
34. *BoardSurfers: Training Insights: Setting Up and Using Pin Delays in ...*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/setup-pin-delays-in-constraint-manager
35. *Managing Backdrilling from Library until Hand-off to Manufacturing*. https://www.cadence.com/content/dam/cadence-www/global/en_US/documents/tools/pcb-design-analysis/pcb-west-2016-40-managing-backdrill-cp.pdf
36. *Implementing PCB Test Point Guidelines With OrCAD X | Cadence*. https://resources.pcb.cadence.com/blog/2024-the-pcb-test-point-and-its-importance-to-circuit-board-manufacturing
37. *Layout automation using advanced PCB design techniques - Part 2 - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2019/07/23/layout-automation-using-advanced-pcb-design-techniques-part-2
38. *Multi-Board System Design | Siemens Software*. https://eda.sw.siemens.com/en-US/pcb/model-based-systems-engineering/multiboard-design
39. *HyperLynx Design Rule Check | Siemens*. https://www.siemens.com/en-us/products/pcb/hyperlynx/electrical-design-rule-check
40. *Automating PCB Verification with HyperLynx DRC*. https://support.sw.siemens.com/en-US/okba/KB000179960_EN_US/Automating-PCB-Verification-with-HyperLynx-DRC/index.html
41. *TestWay Express | Siemens*. https://www.siemens.com/en-us/products/pcb/valor/testway
42. *Xpedition design and manufacturing*. https://static.sw.cdn.siemens.com/siemens-disw-assets/public/7dnoiwavjuQ54p29EF37fn/en-US/Siemens%20SW%20Xpedition%20design%20and%20manufacturing%20Fact%20Sheet.pdf
43. *ECAD/MCAD Co-Design | Siemens*. https://www.siemens.com/en-us/products/pcb/digitally-integrated-and-optimized/ecad-mcad-codesign
44. *Rigid-flex PCB design | Siemens Software*. https://eda.sw.siemens.com/en-US/pcb/engineering-productivity-and-efficiency/advanced-design/rigid-flex-pcb-design
45. *Development of the ECAD/MCAD collaboration (IDX) standard - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2024/10/08/development-of-the-ecad-mcad-collaboration-idx-standard
46. *A Stroke Of Genius: Saving Time And Effort With Sketch Routing | Siemens*. https://resources.sw.siemens.com/en-US/white-paper-a-stroke-of-genius-saving-time-and-effort-with-sketch-routing
47. *Routing automation - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2022/12/09/routing-automation
48. *PCB_Dfm class | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/api/reference/pro-api.pcb_dfm.html
49. *PCB_Dfm.checkDfm() method | EasyEDA Pro User Guide*. https://prodocs.lceda.cn/en/api/reference/pro-api.pcb_dfm.checkdfm.html
50. *Library PCB Data Management | Siemens*. https://resources.sw.siemens.com/en-US/fact-sheet-library-data-management
51. *IPC-2581C table of contents*. https://www.electronics.org/TOC/IPC-2581C-toc.pdf
52. *IPC Releases IPC-2581 Revision C, Generic Requirements for Printed Board Assembly Products Manufacturing Description Data and Transfer Methodology | electronics.org*. https://www.ipc.org/news-release/ipc-releases-ipc-2581-revision-c-generic-requirements-printed-board-assembly-products
53. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
54. *Table of Contents*. https://docs.kicad.org/10.0/en/cli/cli.html
55. *Table of Contents*. https://docs.kicad.org/10.0/en/eeschema/eeschema.html
56. *How to Check and Confirm Parts Placement Before Assembly*. https://jlcpcb.com/help/article/how-to-check-and-confirm-parts-placement-before-assembly
